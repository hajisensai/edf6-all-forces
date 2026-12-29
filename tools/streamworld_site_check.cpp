// The real places' ground offline (src/streamworld_site.h), driven by tests/test_streamworld_site.py, which makes the pack and the
// place files with the Python reference and compares:
//   streamworld_site_check grid PACK STREAM GX GZ NX NZ STEP OUT   the ground at the 4 m grid points (GX + i*STEP, GZ + j*STEP),
//                                                                  i64 2^-16 m, row by row; "loaded BYTES HASH" on stdout
//   streamworld_site_check dem PACK EDWG LAT LON [LAT LON ...]    centre source weights and actual quantised height
//   streamworld_site_check demtrace PACK EDWG LAT LON X Z ...     one retained map and one tile cache across all visits
//   streamworld_site_check demblock PACK EDWG LAT LON BX BZ       full tile and two shared collision edges
//   streamworld_site_check at PACK STREAM X Z [X Z ...]            Edits::Sample at world points, %.17g a line
//   streamworld_site_check seams PACK STREAM BX BZ                 BuildBlock's samples of block (BX, BZ) and its east and north
//                                                                  neighbours: the shared edges' largest difference
//   streamworld_site_check up NODES W H PX PY NX NY OUT            Upsample (u16) on a raw u16 grid
//   streamworld_site_check inflate IN SIZE OUT                     a zlib stream
//   streamworld_site_check fingerprint PACK
//   streamworld_site_check tiles PACK STREAM       check every tile and interpolation halo, including cold tiles
// Exit 0 done, 1 refused (the reason on stdout), 2 usage.
#define _CRT_SECURE_NO_WARNINGS
#include "streamworld_site.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
using namespace crew::streamworld;
std::vector<unsigned char> Slurp(const char* path) {
    std::vector<unsigned char> b;
    if(FILE* f=std::fopen(path,"rb")) {
        std::fseek(f,0,SEEK_END);
        b.resize(static_cast<std::size_t>(std::ftell(f)));
        std::fseek(f,0,SEEK_SET);
        if(std::fread(b.data(),1,b.size(),f)!=b.size())b.clear();
        std::fclose(f);
    }
    return b;
}
bool Spill(const char* path,const void* p,std::size_t n) {
    FILE* f=std::fopen(path,"wb");
    if(!f)return false;
    const bool ok=std::fwrite(p,1,n,f)==n;
    return std::fclose(f)==0 && ok;
}
struct File {
    FILE* f=nullptr;std::uint64_t size=0;
    explicit File(const char* path) : f(std::fopen(path,"rb")) {
        if(f){_fseeki64(f,0,SEEK_END);size=static_cast<std::uint64_t>(_ftelli64(f));}
    }
    ~File(){ if(f)std::fclose(f); }
    File(const File&)=delete;
    File& operator=(const File&)=delete;
    site::Reader Read() { return [this](std::uint64_t off,std::size_t n,unsigned char* out) {
        return f && _fseeki64(f,static_cast<long long>(off),SEEK_SET)==0 && std::fread(out,1,n,f)==n; }; }
};
int Refused(const std::string& why){std::printf("refused: %s\n",why.c_str());return 1;}
}  // namespace

int main(int argc,char** argv) {
    const std::string cmd=argc>1 ? argv[1] : "";
    const auto n=[&](int k){ return std::atoll(argv[k]); };
    if(cmd=="inflate" && argc==5) {
        const auto in=Slurp(argv[2]);
        std::vector<unsigned char> out(static_cast<std::size_t>(n(3)));
        if(!site::Inflate(in.data(),in.size(),out.data(),out.size()))return Refused("not a zlib stream of that size");
        return Spill(argv[4],out.data(),out.size()) ? 0 : 2;
    }
    if(cmd=="up" && argc==10) {
        const auto raw=Slurp(argv[2]);
        const std::int32_t w=static_cast<std::int32_t>(n(3)),h=static_cast<std::int32_t>(n(4));
        if(raw.size()!=static_cast<std::size_t>(w)*h*2)return 2;
        std::vector<std::uint16_t> out;
        for(long long y=0;y<n(8);++y)for(long long x=0;x<n(7);++x)
            out.push_back(site::Upsample(reinterpret_cast<const std::uint16_t*>(raw.data()),w,h,n(5)+x,n(6)+y));
        return Spill(argv[9],out.data(),out.size()*2) ? 0 : 2;
    }
    if(cmd=="fingerprint" && argc==3) {
        File f(argv[2]);
        std::uint64_t v=0;
        if(!site::PackFingerprint(f.Read(),f.size,&v))return Refused("no EDWH tables");
        std::printf("%016llX\n",static_cast<unsigned long long>(v));
        return 0;
    }
    if(argc<4)return 2;
    File pack(argv[2]);
    if(cmd=="demtrace" && argc>=8 && !(argc&1)) {
        File extra(argv[3]);
        const auto dem=site::WorldDem::Open(extra.Read(),extra.size);
        if(!dem)return Refused("invalid EDWG archive");
        const double lat0=std::atof(argv[4]),lon0=std::atof(argv[5]);
        double datum=0;
        const auto world=site::EarthRange(pack.Read(),pack.size,lat0,lon0,datum,{},dem);
        if(!world)return Refused("invalid geographic origin");
        GroundState state;state.SetBase(world);
        Origin origin{0.,datum,0.};
        for(int at=6;at<argc;at+=2) {
            const double target[3]={std::atof(argv[at]),datum,std::atof(argv[at+1])};
            origin=Shifted(origin,std::floor(target[0]/kBlock)*kBlock-origin.x,0.,
                           std::floor(target[2]/kBlock)*kBlock-origin.z);
            double relative[3]{},restored[3]{};
            ToLocal(origin,target,relative);
            relative[0]=float(relative[0]);relative[2]=float(relative[2]);
            ToWorld(origin,relative,restored);
            double lat=0,lon=0;
            const auto x=restored[0],z=restored[2];
            if(!world->Geo(x,z,lat,lon))return Refused("invalid travel coordinate");
            const auto base=state.Base(x,z),surface=SurfaceY(state,datum,x,z);
            const auto q=dem->Sample(lat,lon);
            const auto warmed=dem->Sample(lat,lon,false);
            if(q.weight!=warmed.weight || q.height!=warmed.height || q.covered!=warmed.covered)
                return Refused("warmed geographic sample disagrees");
            std::printf("x=%.4f z=%.4f lat=%.10f lon=%.10f ground=%.7f collision=%.7f raw=%.7f weight=%.7f loaded=%u bad=%u\n",
                        x,z,lat,lon,base,surface,double(q.height)/65536.,double(q.weight)/65536.,dem->Loaded(),dem->Bad());
            if(!std::isfinite(base+surface) || std::abs(surface-base)>.032)return 1;
        }
        return 0;
    }
    if((cmd=="dem" && argc>=6 && !(argc&1)) || (cmd=="demblock" && argc==8)) {
        File extra(argv[3]);
        auto dem=site::WorldDem::Open(extra.Read(),extra.size);
        if(!dem && extra.f)dem=site::WorldDem::Rejected();
        for(int at=4;at<argc;at+=2) {
            double datum=0;
            const double lat=std::atof(argv[at]),lon=std::atof(argv[at+1]);
            const auto ground=site::EarthRange(pack.Read(),pack.size,lat,lon,datum,{},dem);
            if(!ground)return Refused("invalid global origin");
            site::LogWorldDem(*ground,lat,lon,datum,&std::printf);
            GroundState state;state.SetBase(ground);
            const double floor=SurfaceY(state,datum,0,0);
            std::printf(" collision=%.6f\n",floor);
            if(!std::isfinite(floor) || std::abs(floor-datum)>.032)return 1;
            if(cmd=="demblock") {
                const BlockKey key{int(n(6)),int(n(7))};
                BlockBuild first,other;
                BuildBlock(state,key,datum,first);
                double error=0.,seam=0.;
                unsigned clipped=0;
                const auto height=[&](const BlockBuild& b,int i,int j) {
                    return StoredLocal(b.q[std::size_t(j)*kSamples+i])+b.heightShift+datum;
                };
                for(int j=0;j<kSamples;++j)for(int i=0;i<kSamples;++i) {
                    const auto q=first.q[std::size_t(j)*kSamples+i];
                    clipped+=q==0 || q==65535;
                    const double source=ground->At(BlockOriginX(key)+i*kCell,BlockOriginZ(key)+j*kCell);
                    error=(std::max)(error,std::abs(source-height(first,i,j)));
                }
                BuildBlock(state,{key.x+1,key.z},datum,other);
                for(int j=0;j<kSamples;++j)
                    seam=(std::max)(seam,std::abs(height(first,kSamples-1,j)-height(other,0,j)));
                BuildBlock(state,{key.x,key.z+1},datum,other);
                for(int i=0;i<kSamples;++i)
                    seam=(std::max)(seam,std::abs(height(first,i,kSamples-1)-height(other,i,0)));
                std::printf("clipped=%u error=%.8f seam=%.8f loaded=%u bad=%u\n",clipped,error,seam,
                            dem ? dem->Loaded() : 0u,dem ? dem->Bad() : 0u);
                return clipped==0 && error<.032 && seam<.001 ? 0 : 1;
            }
        }
        return 0;
    }
    if(cmd=="origin" && argc==5) {
        double datum=0;
        const auto ground=site::EarthRange(pack.Read(),pack.size,std::atof(argv[3]),std::atof(argv[4]),datum);
        if(!ground)return Refused("invalid global origin");
        GroundState state;state.SetBase(ground);
        const double at=ground->At(0,0),floor=SurfaceY(state,datum,0,0);
        const double shifted=ground->At(100000,0);
        std::printf("%.9f %.9f %.9f %.9f\n",datum,at,floor,shifted);
        return std::abs(at-datum)<.001 && std::abs(floor-at)<.032 && std::isfinite(shifted) ? 0 : 1;
    }
    const auto stream=Slurp(argv[3]);
    StreamFile place;
    const char* why="";
    if(!ParseStream(stream.data(),stream.size(),place,&why) || place.kind!=kStreamPlace)return Refused(std::string("the place file: ")+why);
    const auto t0=std::chrono::steady_clock::now();
    const site::Loaded got=site::LoadSite(pack.Read(),pack.size,place.place);
    if(!got.terrain)return Refused(got.why);
    const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    if(cmd=="earth" && argc==6) {
        const auto& earth=got.terrain->earth;
        std::int64_t h=0;
        if(!earth || !earth->Sample(std::atof(argv[4]),std::atof(argv[5]),h))return Refused("global sample unavailable");
        std::printf("%lld\n",static_cast<long long>(h));
        return 0;
    }
    if(cmd=="regional" && argc>=6 && !(argc&1)) {
        const auto& t=*got.terrain;
        for(int i=4;i<argc;i+=2)
            std::printf("%lld\n",static_cast<long long>(t.Regional16(t.e0-n(i),t.n0+n(i+1))));
        return 0;
    }
    if(cmd=="travel" && argc==6) {
        const auto& t=*got.terrain;
        if(!t.earth)return Refused("global sample unavailable");
        const double x=double(n(4)),z=double(n(5));
        double lat=0,lon=0;
        t.earth->Coordinates(t.e0-x,t.n0+z,lat,lon);
        const auto block=BlockOf(x,z);
        GroundState state;
        state.SetBase(got.terrain);
        BlockBuild build;
        BuildBlock(state,block,place.place.originY,build);
        const int i=int((x-BlockOriginX(block))/kCell),j=int((z-BlockOriginZ(block))/kCell);
        const auto h=StoredLocal(build.q[j*kSamples+i])+place.place.originY+build.heightShift;
        const auto query=SurfaceY(state,place.place.originY,x,z);
        std::printf("%.12f %.12f %.6f %.6f %.6f\n",lat,lon,t.At(x,z),h,query);
        return std::abs(h-query)<.001 && std::abs(h-t.At(x,z))<.032 ? 0 : 1;
    }
    if(cmd=="tiles" && argc==4) {
        int failed=0;
        if(!got.terrain->CheckTiles(true,failed)) {
            std::printf("tile %d could not be decoded or neighbouring nodes disagree\n",failed);
            return 1;
        }
        std::printf("tiles %zu warm %d shift %.6f\n",got.terrain->tiles.size(),got.terrain->warmed,got.terrain->HeightShift());
        return 0;
    }
    if(cmd=="grid" && argc==10) {
        std::vector<std::int64_t> out;
        for(long long j=0;j<n(7);++j)for(long long i=0;i<n(6);++i)out.push_back(got.terrain->Grid16(n(4)+i*n(8),n(5)+j*n(8)));
        std::printf("loaded %zu %016llX %.0f\n",got.bytes,static_cast<unsigned long long>(got.terrain->hash),ms);
        return Spill(argv[9],out.data(),out.size()*8) ? 0 : 2;
    }
    Edits ed;
    ed.SetBase(got.terrain);
    if(cmd=="at") {
        for(int k=4;k+1<argc;k+=2)std::printf("%.17g\n",ed.Sample(std::atof(argv[k]),std::atof(argv[k+1])));
        return 0;
    }
    if(cmd=="seams" && argc==6) {
        const BlockKey a{static_cast<std::int32_t>(n(4)),static_cast<std::int32_t>(n(5))};
        BlockBuild b[3];
        const auto t1=std::chrono::steady_clock::now();
        BuildBlock(ed,a,place.place.originY,b[0]);
        const double build=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t1).count();
        BuildBlock(ed,{a.x+1,a.z},place.place.originY,b[1]);BuildBlock(ed,{a.x,a.z+1},place.place.originY,b[2]);
        // Compare the actual contact heights in quantisation steps.
        // Adjacent Himalayan blocks need not have the same body datum.
        const auto delta=[&](int i){return int(std::llround((b[i].heightShift-b[0].heightShift)/kHeightScale));};
        const int east=delta(1),north=delta(2);
        int worst=0,clamped=0;
        for(int k=0;k<kSamples;++k) {
            worst=std::max(worst,std::abs(b[0].q[static_cast<std::size_t>(k)*kSamples+kCells]-east-b[1].q[static_cast<std::size_t>(k)*kSamples]));
            worst=std::max(worst,std::abs(b[0].q[static_cast<std::size_t>(kCells)*kSamples+k]-north-b[2].q[static_cast<std::size_t>(k)]));
        }
        double off=0;
        for(int j=0;j<kSamples;++j)for(int i=0;i<kSamples;++i) {
            const std::uint16_t q=b[0].q[static_cast<std::size_t>(j)*kSamples+i];
            clamped+=q==0 || q==65535;
            off=std::max(off,std::fabs(StoredLocal(q)+b[0].heightShift+place.place.originY-ed.Sample(BlockOriginX(a)+i*kCell,BlockOriginZ(a)+j*kCell)));
        }
        std::printf("seam %d clamped %d stored %.4f build %.1f\n",worst,clamped,off,build);
        return 0;
    }
    return 2;
}
