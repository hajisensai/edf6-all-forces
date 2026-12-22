// What covers the streamed ground, offline (src/streamworld_surface.h), driven by tests/test_streamworld_surface.py (which makes the packs)
// and pylib/worldsurface_preview.py (which draws the very buffers the game would be given):
//   streamworld_surface_check mix CLASS R G B ...                    the four weights and the colour they show, a line each triple
//   streamworld_surface_check load SURFACE PLACE E0 N0               "loaded BYTES HASH"
//   streamworld_surface_check fingerprint SURFACE
//   streamworld_surface_check depth SURFACE PLACE E0 N0 GX GZ NX NZ OUT        i64 2^-16 m at the 4 m grid points
//   streamworld_surface_check block SITE STREAM SURFACE BX BZ OUT [X Z R D ...]     a near block with the craters: Dump below
//   streamworld_surface_check far SITE STREAM SURFACE N PX PZ OUT [X Z R D ...]     far tile N round the player
//   streamworld_surface_check range BX BZ OUT [X Z R D ...]                     the test range's block
//   streamworld_surface_check time SITE STREAM SURFACE                          ms and bytes of every near block and far tile
// Exit 0 done, 1 refused (the reason on stdout), 2 usage.
#define _CRT_SECURE_NO_WARNINGS
#include "streamworld_surface.h"
#include <chrono>
#include <cstdlib>
#include <string>

namespace {
using namespace crew::streamworld;
namespace sf=surface;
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
struct Out {
    FILE* f;bool ok;
    explicit Out(const char* path) : f(std::fopen(path,"wb")),ok(f!=nullptr) {}
    ~Out(){ if(f)std::fclose(f); }
    Out(const Out&)=delete;
    Out& operator=(const Out&)=delete;
    void Put(const void* p,std::size_t n) { ok=ok && (!n || std::fwrite(p,1,n,f)==n); }
    template<class T> void One(T v) { Put(&v,sizeof v); }
};
// i32 cells, f64 cell, f64 x, y, z of the block's corner in the world, the ground's vertices (64 x 1089 x 6 f32), the splat,
// 64 x u8 mixed, 64 x (f32 lo, hi), then per leaf: u32 vertices, 4 x u32 indices, the vertices, the indices (u16).
bool Dump(const char* path,double ox,double oy,double oz,const BlockBuild& b,const sf::Dressing& d) {
    Out o(path);
    if(!o.ok)return false;
    o.One<std::int32_t>(d.cells);o.One(d.cell);o.One(ox);o.One(oy);o.One(oz);
    o.Put(b.verts.data(),b.verts.size()*sizeof b.verts[0]);
    o.Put(d.splat.data(),d.splat.size());
    for(int k=0;k<kLeaves;++k)o.One<std::uint8_t>(d.mixed[k]);
    for(int k=0;k<kLeaves;++k){o.One(b.lo[k]);o.One(b.hi[k]);}
    for(int k=0;k<kLeaves;++k) {
        const sf::LeafMesh& m=d.leaf[k];
        o.One(static_cast<std::uint32_t>(m.verts.size()));
        for(const auto& i:m.index)o.One(static_cast<std::uint32_t>(i.size()));
        o.Put(m.verts.data(),m.verts.size()*sizeof(terraindig::Vertex));
        for(const auto& i:m.index)o.Put(i.data(),i.size()*2);
    }
    return o.ok;
}
bool Digs(Edits& ed,char** a,int n) {
    if(n%4)return false;
    std::uint32_t seq=0;
    for(int k=0;k<n;k+=4) {
        Event e;
        e.seq=++seq;e.x=std::atof(a[k]);e.z=std::atof(a[k+1]);e.radius=static_cast<float>(std::atof(a[k+2]));e.depth=static_cast<float>(std::atof(a[k+3]));
        if(!ed.Apply(e))return false;
    }
    return true;
}
struct Place { PlaceBinding bind;std::shared_ptr<const Terrain> ground;std::shared_ptr<const sf::Surface> cover;std::string why; };
Place Open(const char* site_,const char* stream,const char* cover) {
    Place p;
    File s(stream);
    std::vector<unsigned char> raw(static_cast<std::size_t>(s.size));
    StreamFile place;
    const char* why="cannot be read";
    if(!s.f || !s.Read()(0,raw.size(),raw.data()) || !ParseStream(raw.data(),raw.size(),place,&why) || place.kind!=kStreamPlace) {
        p.why=std::string("the place file: ")+why;
        return p;
    }
    p.bind=place.place;
    File g(site_);
    auto l=site::LoadSite(g.Read(),g.size,p.bind);
    if(!l.terrain){p.why=l.why;return p;}
    File c(cover);
    auto v=sf::Load(c.Read(),c.size,p.bind.place,p.bind.e0,p.bind.n0);
    if(!v.surface){p.why=v.why;return p;}
    p.cover=v.surface;
    p.ground=std::make_shared<sf::SurfaceTerrain>(l.terrain,v.surface);
    return p;
}
}  // namespace

int main(int argc,char** argv) {
    const std::string cmd=argc>1 ? argv[1] : "";
    const auto n=[&](int k){ return std::atoi(argv[k]); };
    if(cmd=="mix" && argc>=6 && (argc-3)%3==0) {
        for(int k=3;k<argc;k+=3) {
            const std::uint8_t c[3]={static_cast<std::uint8_t>(n(k)),static_cast<std::uint8_t>(n(k+1)),static_cast<std::uint8_t>(n(k+2))};
            const auto w=sf::Mix(c,n(2));
            double s[3];
            sf::Shown(w,n(2),s);
            std::printf("%d %d %d %d %.2f %.2f %.2f\n",w[0],w[1],w[2],w[3],s[0],s[1],s[2]);
        }
        return 0;
    }
    if((cmd=="load" && argc==6) || (cmd=="depth" && argc==11)) {
        File f(argv[2]);
        const auto l=sf::Load(f.Read(),f.size,argv[3],n(4),n(5));
        if(!l.surface)return Refused(l.why);
        std::printf("loaded %llu %016llX\n",static_cast<unsigned long long>(l.bytes),static_cast<unsigned long long>(l.surface->hash));
        if(cmd=="load")return 0;
        Out o(argv[10]);
        for(int z=0;z<n(9);++z)for(int x=0;x<n(8);++x)o.One(l.surface->Depth16(n(6)+x,n(7)+z));
        return o.ok ? 0 : 2;
    }
    if(cmd=="fingerprint" && argc==3) {
        File f(argv[2]);
        std::uint64_t v=0;
        if(!sf::PackFingerprint(f.Read(),f.size,&v))return Refused("no EDWS tables");
        std::printf("%016llX\n",static_cast<unsigned long long>(v));
        return 0;
    }
    const bool range=cmd=="range";
    if(!((range && argc>=5) || (cmd=="block" && argc>=8) || (cmd=="far" && argc>=9) || (cmd=="time" && argc==5)))return 2;
    Edits ed;
    Place p;
    double originY=0;
    if(!range) {
        p=Open(argv[2],argv[3],argv[4]);
        if(!p.ground)return Refused(p.why);
        ed.SetBase(p.ground);
        originY=p.bind.originY;
    }
    const int digs=range ? 5 : cmd=="block" ? 8 : 9;
    if(cmd!="time" && !Digs(ed,argv+digs,argc-digs))return 2;
    BlockBuild b;
    if(cmd=="time") {
        double most=0,sum=0;std::size_t bytes=0,top=0;int dropped=0;
        for(int z=-6;z<6;++z)for(int x=-6;x<6;++x) {
            const auto t0=std::chrono::steady_clock::now();
            BuildBlock(ed,BlockKey{x,z},originY,b);
            sf::Dressing d;
            sf::Dress(ed,p.cover.get(),BlockKey{x,z},originY,b,d);
            const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
            std::size_t own=d.splat.size();
            for(const auto& m:d.leaf){own+=m.verts.size()*24;for(const auto& i:m.index)own+=i.size()*2;}
            most=std::max(most,ms);sum+=ms;bytes+=own;top=std::max(top,own);dropped+=d.dropped;
        }
        std::printf("blocks 144 ms mean %.1f max %.1f bytes %zu max %zu dropped %d\n",sum/144,most,bytes,top,dropped);
        for(int k=0;k<sf::kFarTiles;++k) {
            const auto t0=std::chrono::steady_clock::now();
            sf::Dressing d;
            sf::BuildFar(ed,p.cover.get(),sf::FarAt(k,0,0),originY,b,d);
            std::printf("far %d ms %.1f\n",k,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count());
        }
        return 0;
    }
    sf::Dressing d;
    if(cmd=="far") {
        const sf::FarTile t=sf::FarAt(n(5),std::atof(argv[6]),std::atof(argv[7]));
        sf::BuildFar(ed,p.cover.get(),t,originY,b,d);
        return Dump(argv[8],t.x*kBlock,originY+kBodyY,t.z*kBlock,b,d) ? 0 : 2;
    }
    const BlockKey k=range ? BlockKey{n(2),n(3)} : BlockKey{n(5),n(6)};
    BuildBlock(ed,k,originY,b);
    sf::Dress(ed,range ? nullptr : p.cover.get(),k,originY,b,d);
    std::printf("dropped %d\n",d.dropped);
    return Dump(argv[range ? 4 : 7],BlockOriginX(k),originY+kBodyY,BlockOriginZ(k),b,d) ? 0 : 2;
}
