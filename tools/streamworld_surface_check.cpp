// What covers the streamed ground, offline (src/streamworld_surface.h), driven by tests/test_streamworld_surface.py (which makes the packs)
// and pylib/worldsurface_preview.py (which draws the very buffers the game would be given):
//   streamworld_surface_check earthlocal EDWG EDWS LAT LON [WORLDHIRES BX BZ | --catalogue]
//   streamworld_surface_check worldclass RASTER LAT LON ...
//   streamworld_surface_check earthsurvey SITE PHOTO COVER LAT LON ...
//   streamworld_surface_check earthtrack SITE PHOTO COVER [RASTER] LAT LON [WORLDX WORLDZ ORIGINX ORIGINZ ...]
//   streamworld_surface_check placetrack SITE PHOTO COVER STREAM [WORLDX WORLDZ ORIGINX ORIGINZ ...]
//   streamworld_surface_check classat COVER PLACE E0 N0 X Z ...
//   streamworld_surface_check mix CLASS R G B ...                    the four weights and the colour they show, a line each triple
//   streamworld_surface_check load SURFACE PLACE E0 N0               "loaded BYTES HASH"
//   streamworld_surface_check fingerprint SURFACE
//   streamworld_surface_check depth SURFACE PLACE E0 N0 GX GZ NX NZ OUT        i64 2^-16 m at the 4 m grid points
//   streamworld_surface_check block SITE STREAM SURFACE BX BZ OUT [X Z R D ...]     a near block with the craters: Dump below
//   streamworld_surface_check far SITE STREAM SURFACE N PX PZ OUT [X Z R D ...]     far tile N round the player
//   streamworld_surface_check range BX BZ OUT [X Z R D ...]                     the test range's block
//   streamworld_surface_check time SITE STREAM SURFACE                          ms and bytes of every near block and far tile
//   streamworld_surface_check raster TRIS VIEW W H OUT                          the preview's picture: Raster below
// Exit 0 done, 1 refused (the reason on stdout), 2 usage.
#define _CRT_SECURE_NO_WARNINGS
#include "streamworld_surface.h"
#include "streamworld_packs.h"
#include "streamworld_props_logic.h"
#include "streamworld_earth_win.h"
#include "wind_ground_stream.h"
#include <filesystem>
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
    // A distant ETOPO miss can outlive this function on any test.
    auto g=std::make_shared<File>(site_);
    auto l=site::LoadSite([g](std::uint64_t off,std::size_t n,unsigned char* bytes){
        return g->Read()(off,n,bytes);
    },g->size,p.bind);
    if(!l.terrain){p.why=l.why;return p;}
    File c(cover);
    auto v=sf::Load(c.Read(),c.size,p.bind.place,p.bind.e0,p.bind.n0);
    if(!v.surface){p.why=v.why;return p;}
    p.cover=v.surface;
    p.ground=std::make_shared<sf::SurfaceTerrain>(l.terrain,v.surface);
    return p;
}
// TRIS: triangles of 3 x (f32 x, y, z, r, g, b), wound counter-clockwise from outside (the others are not drawn); VIEW: 13 f64,
// the eye, the right / up / forward axes, the focal length in pixels. OUT: W x H x (f32 r, g, b, distance), the distance 0 where
// nothing is.
int Raster(const char* tris,const char* view,int w,int h,const char* out) {
    File f(tris),v(view);
    double c[13];
    if(!f.f || !v.f || w<1 || h<1 || w>8192 || h>8192 || f.size%72 || v.size!=sizeof c || !v.Read()(0,sizeof c,reinterpret_cast<unsigned char*>(c)))
        return Refused("no triangles or view");
    struct Px { float r,g,b,d; };
    std::vector<Px> img(static_cast<std::size_t>(w)*static_cast<std::size_t>(h),Px{0,0,0,0});
    struct P { double x,y,z,c[3]; };
    float raw[18];
    std::setvbuf(f.f,nullptr,_IOFBF,1<<20);
    std::fseek(f.f,0,SEEK_SET);
    constexpr double kNearCut=0.5;
    while(std::fread(raw,sizeof raw,1,f.f)==1) {
        P p[3];
        for(int k=0;k<3;++k) {
            const double d[3]={raw[6*k]-c[0],raw[6*k+1]-c[1],raw[6*k+2]-c[2]};
            p[k]={d[0]*c[3]+d[1]*c[4]+d[2]*c[5],d[0]*c[6]+d[1]*c[7]+d[2]*c[8],d[0]*c[9]+d[1]*c[10]+d[2]*c[11],
                  {raw[6*k+3],raw[6*k+4],raw[6*k+5]}};
        }
        P q[4];int n=0;
        for(int k=0;k<3;++k) {
            const P &a=p[k],&b=p[(k+1)%3];
            if(a.z>=kNearCut)q[n++]=a;
            if((a.z>=kNearCut)!=(b.z>=kNearCut)) {
                const double t=(kNearCut-a.z)/(b.z-a.z);
                P m{a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,kNearCut,{}};
                for(int i=0;i<3;++i)m.c[i]=a.c[i]+(b.c[i]-a.c[i])*t;
                q[n++]=m;
            }
        }
        for(int k=2;k<n;++k) {
            const P* t[3]={&q[0],&q[k-1],&q[k]};
            double sx[3],sy[3];
            for(int i=0;i<3;++i){sx[i]=w*0.5+c[12]*t[i]->x/t[i]->z;sy[i]=h*0.5-c[12]*t[i]->y/t[i]->z;}
            const double area=(sx[1]-sx[0])*(sy[2]-sy[0])-(sx[2]-sx[0])*(sy[1]-sy[0]);
            if(!(area<-1e-9))continue;
            const int x0=std::max(0,static_cast<int>(std::floor(std::min({sx[0],sx[1],sx[2]})))),y0=std::max(0,static_cast<int>(std::floor(std::min({sy[0],sy[1],sy[2]}))));
            const int x1=std::min(w-1,static_cast<int>(std::ceil(std::max({sx[0],sx[1],sx[2]})))),y1=std::min(h-1,static_cast<int>(std::ceil(std::max({sy[0],sy[1],sy[2]}))));
            for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x) {
                double e[3];bool in=true;
                for(int i=0;i<3 && in;++i) {
                    const int a=(i+1)%3,b=(i+2)%3;
                    e[i]=((sx[b]-sx[a])*(y+0.5-sy[a])-(sy[b]-sy[a])*(x+0.5-sx[a]))/area;
                    in=e[i]>=0;
                }
                if(!in)continue;
                double iz=0,col[3]={0,0,0};
                for(int i=0;i<3;++i){const double k_=e[i]/t[i]->z;iz+=k_;for(int j=0;j<3;++j)col[j]+=k_*t[i]->c[j];}
                const double d=1.0/iz;
                Px& o=img[static_cast<std::size_t>(y)*static_cast<std::size_t>(w)+static_cast<std::size_t>(x)];
                if(o.d>0 && o.d<=d)continue;
                o={static_cast<float>(col[0]*d),static_cast<float>(col[1]*d),static_cast<float>(col[2]*d),static_cast<float>(d)};
            }
        }
    }
    Out o(out);
    o.Put(img.data(),img.size()*sizeof img[0]);
    return o.ok ? 0 : 2;
}
// Exercise the same parsed table, reserved identity and SWPS replay as
// the runtime. Only in-memory test states are changed.
int LocalCatalogue(const sf::Surface& layer,const std::filesystem::path& folder) {
    namespace sp=crew::swprops;
    std::vector<packs::File> entries;
    if(!packs::ReadList((folder/L"AF_PLACE_EARTHLOCAL.PACKS").wstring(),entries) ||
       !sf::LocalFilesMatch(entries,layer))return Refused("incomplete local catalogue");
    const auto crc=[&](const std::string& name,std::uint64_t* size,std::uint32_t* sum) {
        return packs::FileCrc((folder/name).wstring(),size,sum);
    };
    if(packs::Bad(entries,crc))return Refused("local catalogue bytes changed");
    const auto load=[&]() -> std::shared_ptr<sp::Table> {
        site::image_detail::File file((folder/L"AF_PLACE_EARTHLOCAL.PROPS").c_str());
        const auto size=file.Size();
        if(!size || size>(1ull<<28))return {};
        std::vector<unsigned char> data(static_cast<std::size_t>(size));
        const char* why=nullptr;
        auto t=std::make_shared<sp::Table>();
        if(!file.Read(0,data.size(),data.data()) || !t->Parse(std::move(data),&why) ||
           !t->Reproject(sf::LocalSurvey{}))return {};
        return t;
    };
    auto first=load();
    if(!first || !first->Props())return Refused("invalid local projection");
    std::vector<sp::Prop> source;
    for(std::size_t i=0;i<first->Props();++i) {
        const auto& p=first->PropAt(i);
        const auto id=sp::Table::EarthId(sf::LocalSurvey{}.Ordinal(),i);
        if(first->PropNamed(id)<0 || std::strncmp(first->Template(p.tpl).Name(),"bd_",3))return Refused("lost property");
        source.push_back(p);
    }
    const auto fars=first->Fars();
    sp::States damaged;
    const sp::StateEvent hit{1,source.front().id,sp::EventKind::kDestroyed,0.f,0};
    if(!damaged.Apply(hit) || damaged.Apply(hit))return Refused("event identity");
    const auto history=damaged.Serialize();
    damaged.Clear();
    first.reset();
    for(int lap=0;lap<2;++lap) {
        const auto table=load();
        sp::States restored;
        if(!table || table->Props()!=source.size() || table->Fars()!=fars ||
           !restored.Deserialize(history.data(),history.size()) || restored.Count()!=1)return Refused("lost local state");
        for(const auto& before:source) {
            const auto id=table->PropNamed(before.id);
            if(id<0)return Refused("lost local object");
            const auto& p=table->PropAt(static_cast<std::size_t>(id));
            const auto build=sp::BuildFor(table->Template(p.tpl),restored.Of(p.id));
            if(before.x!=p.x || before.z!=p.z || before.dy!=p.dy || before.yaw!=p.yaw ||
               before.tpl!=p.tpl || before.group!=p.group || build.destroyed!=(p.id==hit.id))
                return Refused("local placement or damage changed");
        }
    }
    std::printf("objects=%zu groups=%zu destroyed=%llu returns=2\n",source.size(),fars,
                static_cast<unsigned long long>(hit.id));
    return 0;
}
}  // namespace

int main(int argc,char** argv) {
    const std::string cmd=argc>1 ? argv[1] : "";
    const auto n=[&](int k){ return std::atoi(argv[k]); };
    if(cmd=="earthlocal" && (argc==6 || (argc==7 && !std::strcmp(argv[6],"--catalogue")) || argc==9)) {
        File input(argv[2]);
        const auto dem=site::WorldDem::Open(input.Read(),input.size);
        const auto lat=double(float(std::atof(argv[4]))),lon=double(float(std::atof(argv[5])));
        const auto layer=sf::OpenEarthLocal(std::filesystem::path(argv[3]).wstring(),lat,lon,dem.get());
        if(!layer)return Refused("missing or mismatched local OSM and EDWG");
        std::printf("roads=%u wet=%u buildings=%d hash=%016llX\n",layer->localRoads,layer->localWet,
                    layer->localProps ? 1 : 0,static_cast<unsigned long long>(layer->hash));
        if(layer->localBuilt)std::printf("outline_nodes=%u\n",layer->localBuilt);
        if(argc==6)return 0;
        if(argc==7)return LocalCatalogue(*layer,std::filesystem::path(argv[3]).parent_path());
        File globe(argv[6]);
        double datum=0.;
        const auto earth=site::EarthRange(globe.Read(),globe.size,lat,lon,datum,{},dem,layer);
        if(!earth || !earth->local)return Refused("binding excluded by installed survey");
        Edits ground;
        ground.SetBase(std::make_shared<sf::SurfaceTerrain>(earth,layer));
        const BlockKey key{n(7),n(8)};
        const auto failures=site::Earth::Failures();
        BlockBuild build;
        sf::Dressing out;
        BuildBlock(ground,key,datum,build);
        sf::Dress(ground,nullptr,key,datum,build,out);
        if(out.dropped)return Refused("a local terrain leaf exceeded its index range");
        unsigned windWet=0;
        const auto* tile=layer->At(key);
        if(tile)for(int j=0;j<sf::kNodes-1;++j)for(int i=0;i<sf::kNodes-1;++i) {
            if(!tile->depth[std::size_t(j)*sf::kNodes+i])continue;
            const double x=BlockOriginX(key)+i*sf::kNode,z=BlockOriginZ(key)+j*sf::kNode;
            crew::windground::Cell cell{};
            if(crew::windground::StreamCell(ground,nullptr,datum,x,z,cell)!=crew::windground::Result::found ||
               !cell.known || cell.roughness!=crew::windground::CoverDrag(sf::kWater) ||
               std::abs(cell.y-(earth->At(x,z)-datum-sf::kWaterDrop))>.001)
                return Refused("wind floor does not coincide with the local water surface");
            ++windWet;
        }
        std::printf("wind_water=%u\n",windWet);
        std::size_t count[sf::kMeshKinds]{};
        for(const auto& leaf:out.leaf)for(int i=0;i<sf::kMeshKinds;++i) {
            for(const auto index:leaf.index[i])if(index<kLeafVerts || index>=kLeafVerts+leaf.verts.size())
                return Refused("invalid local mesh index");
            count[i]+=leaf.index[i].size();
        }
        std::printf("datum=%.6f water=%zu asphalt=%zu dirt=%zu paint=%zu\n",
                    datum,count[0],count[1],count[2],count[3]);
        return failures==site::Earth::Failures() && !dem->Bad() ? 0 : 1;
    }
    if(cmd=="worldclass" && argc>=5 && (argc&1)) {
        File g(argv[2]);
        const auto raster=sf::WorldCover::Open(g.Read(),g.size);
        if(!raster)return Refused("invalid EDWC directory");
        for(int at=3;at<argc;at+=2) {
            const auto lat=std::atof(argv[at]),lon=std::atof(argv[at+1]);
            const int before=raster->ClassAt(lat,lon,false);
            const int kind=raster->ClassAt(lat,lon,true);
            if(raster->ClassAt(lat,lon,false)!=kind)return Refused("cached WorldCover sample changed");
            std::printf("%d %d\n",kind,before);
        }
        return 0;
    }
    if(cmd=="classat" && argc>=8 && !(argc&1)) {
        File s(argv[2]);
        const auto cover=sf::EarthCoverFile::Open(s.Read(),s.size);
        if(!cover)return Refused("invalid EDWS index");
        unsigned char name[32]{};
        if(std::strlen(argv[3])>=sizeof name)return 2;
        std::memcpy(name,argv[3],std::strlen(argv[3]));
        const auto id=cover->Bind(name,n(4),n(5));
        if(id<0)return Refused("wrong EDWS origin");
        for(int at=6;at<argc;at+=2) {
            const int x=int(std::round(std::atof(argv[at])*256.)),z=int(std::round(std::atof(argv[at+1])*256.));
            std::uint8_t kind=0,check=0;
            const bool cold=cover->ClassAt(id,x,z,false,check);
            if(!cover->ClassAt(id,x,z,true,kind))return Refused("invalid EDWS class block");
            if(!cover->ClassAt(id,x,z,false,check) || check!=kind)return Refused("missing warmed EDWS block");
            std::printf("%d %d\n",kind,cold ? 1 : 0);
        }
        return 0;
    }
    if(cmd=="earthtrack" || cmd=="placetrack") {
        const bool named=cmd=="placetrack";
        const bool native=(argc-(named ? 6 : 7))%4==1;
        const int arg=native ? 6 : 5,first=arg+(named ? 1 : 2);
        if(argc<first+4 || (argc-first)%4)return 2;
        File g(argv[2]);
        const auto photo=site::OpenImageFile(std::filesystem::path(argv[3]).c_str(),std::filesystem::path(argv[4]).c_str(),
                                             native ? std::filesystem::path(argv[5]).c_str() : nullptr);
        if(!photo)return Refused("invalid EDWM imagery index");
        std::shared_ptr<const site::SiteTerrain> world;
        double datum=0;
        if(named) {
            File stream(argv[arg]);
            if(!stream.size || stream.size>(1u<<20))return Refused("invalid stream size");
            std::vector<unsigned char> raw(static_cast<std::size_t>(stream.size));
            StreamFile place;
            const char* why="cannot be read";
            if(!stream.Read()(0,raw.size(),raw.data()) || !ParseStream(raw.data(),raw.size(),place,&why) ||
               place.kind!=kStreamPlace)return Refused("invalid named stream");
            world=site::LoadSite(g.Read(),g.size,place.place,photo).terrain;
            datum=place.place.originY;
        } else world=site::EarthRange(g.Read(),g.size,std::atof(argv[arg]),std::atof(argv[arg+1]),datum,photo);
        if(!world || !world->earth || !world->details)return Refused("invalid global origin");
        GroundState edits;edits.SetBase(world);
        const auto failed=site::Earth::Failures();
        site::EarthImage::DecodeBatch batch;
        Origin origin{0,datum,0};
        for(int at=first;at<argc;at+=4) {
            const double ox=std::atof(argv[at+2]),oz=std::atof(argv[at+3]);
            origin=Shifted(origin,ox-origin.x,0.,oz-origin.z);
            const double target[3]={std::atof(argv[at]),datum,std::atof(argv[at+1])};
            double local[3]{},absolute[3]{};
            ToLocal(origin,target,local);
            local[0]=float(local[0]);local[2]=float(local[2]);
            ToWorld(origin,local,absolute);
            const double x=absolute[0],z=absolute[2];
            double lat=0,lon=0;
            if(!world->Geo(x,z,lat,lon))return Refused("invalid track coordinate");
            const double h=edits.Base(x,z),collision=SurfaceY(edits,datum,x,z);
            std::uint8_t rgb[3]{},again[3]{},test[3]{};
            int kind=0,cached=0,measured=-1;
            sf::WorldLook(world.get(),nullptr,x,z,h,&kind,rgb,true);
            sf::WorldLook(edits,nullptr,x,z,h,&cached,again);
            if(cached!=kind || std::memcmp(again,rgb,3))return Refused("cached material disagrees");
            const bool detail=world->details->Paint(*world->earth,*photo,world->e0-x,world->n0+z,lat,lon,test,false,&measured,
                                                    world->LocalSheet(x,z));
            if(measured<0)measured=photo->WorldClass(lat,lon,false);
            std::printf("%.9f %.9f %.10f %.10f %.8f %.8f %d %d %d %d %d %d %u\n",x,z,lat,lon,h,collision,
                        kind,rgb[0],rgb[1],rgb[2],detail ? 1 : 0,measured,photo->Decoded());
        }
        return failed==site::Earth::Failures() ? 0 : 1;
    }
    if((cmd=="earthprops" || cmd=="earthspawn") && argc==8) {
        File g(argv[2]);
        double datum=0;
        const auto world=site::EarthRange(g.Read(),g.size,std::atof(argv[4]),std::atof(argv[5]),datum);
        if(!world || !world->details)return Refused("invalid Earth range");
        const auto x=std::atof(argv[6]),z=std::atof(argv[7]);
        const auto frame=world->details->Nearest(*world->earth,cmd=="earthspawn" ? 0. : x,
                                                 cmd=="earthspawn" ? 0. : z,0.,0.,-1,4096.,false);
        if(!frame){std::puts("outside");return 0;}
        const auto path=std::filesystem::path(argv[3])/frame.MapName();
        File stream((path.string()+".STREAM").c_str()),props((path.string()+".PROPS").c_str());
        StreamFile binding;
        const char* why=nullptr;
        unsigned char record[kStreamHeader+kPlaceBindingBytes]{};
        if(stream.size!=sizeof record || !stream.Read()(0,sizeof record,record) ||
           !ParseStream(record,sizeof record,binding,&why) || !frame.Matches(binding.place))return Refused("wrong survey binding");
        if(!props.size || props.size>(1ull<<28))return Refused("no installed props");
        std::vector<unsigned char> bytes(std::size_t(props.size));
        auto table=std::make_shared<crew::swprops::Table>();
        if(!props.Read()(0,bytes.size(),bytes.data()) || !table->Parse(std::move(bytes),&why))return Refused("invalid props");
        std::vector<crew::swprops::Prop> before;
        for(std::size_t i=0;i<table->Props();++i)before.push_back(table->PropAt(i));
        const auto farCount=table->Fars();
        if(!table->Reproject(frame) || table->Props()!=before.size() || table->Fars()!=farCount)return Refused("lost a model");
        std::vector<unsigned> counts(farCount);
        std::size_t buildings=0;
        double maxError=0;
        for(std::size_t i=0;i<before.size();++i) {
            const auto& p=before[i];
            const auto id=table->PropNamed(crew::swprops::Table::EarthId(frame.Ordinal(),i));
            if(id<0)return Refused("lost a stable building id");
            const auto& q=table->PropAt(std::size_t(id));
            const auto bucket=table->Find(table->Owner(q));
            if(id<bucket.first || id>=bucket.first+bucket.count || q.tpl!=p.tpl || q.scale!=p.scale || q.dy!=p.dy)
                return Refused("invalid projected model bucket");
            if(q.group) {
                const auto fb=table->FarsOf(bucket.key);
                if(q.group<=fb.first || q.group>fb.first+fb.count)return Refused("split near and far models");
                ++counts[q.group-1];
            }
            if(!std::strncmp(table->Template(q.tpl).Name(),"bd_",3))++buildings;
            double u=0,v=0;
            frame.ToLocal(q.x,q.z,u,v);
            maxError=(std::max)(maxError,std::hypot(p.x-u,p.z-v));
        }
        for(std::size_t i=0;i<farCount;++i)
            if(counts[i]!=table->FarAt(i).members)return Refused("far membership changed");
        if(cmd=="earthspawn") {
            namespace sp=crew::swprops;
            sp::OpenGround open(table);
            GroundState edits;edits.SetBase(world);
            double qx=x,qz=z;
            const bool cleared=open.Of(x,z,qx,qz);
            const double surface=SurfaceY(edits,datum,qx,qz);
            const auto put=SpawnOn(false,0.,surface-datum);
            std::printf("spawn %.6f %.6f %.6f cleared %d to %.6f %.6f %.6f surface %.6f datum %.6f\n",
                        x,z,SurfaceY(edits,datum,x,z),cleared ? 1 : 0,qx,qz,put.y+datum,surface,datum);
            open.Nearby(x,z,sp::kBodyRadius,[&](const sp::Prop& p,const sp::TemplateView& t){
                if(!sp::ShutsIn(t,p,edits.Base(p.x,p.z)+p.dy,x,SurfaceY(edits,datum,x,z),z))return;
                const auto source=before[std::size_t(p.id&(sp::kMostProps-1))].id;
                std::printf("obstacle %llu %s %.4f %.4f\n",static_cast<unsigned long long>(source),t.Name(),p.x,p.z);
            });
            double rx=qx,rz=qz;
            return put.ours && !open.Of(qx,qz,rx,rz) && std::abs(put.y+datum-surface)<.02 ? 0 : 1;
        }
        std::printf("%s %zu %zu %zu %zu %.6f %.6f\n",frame.Name().c_str(),buildings,table->Props(),farCount,
                    table->Buckets().size(),table->Spill(),maxError);
        return maxError<.002 ? 0 : 1;
    }
    if(cmd=="earthblock" && argc>=8 && argc<=11) {
        File g(argv[2]);
        const bool local=!std::strcmp(argv[3],"-");
        auto image=site::OpenImageFile(local ? nullptr : std::filesystem::path(argv[3]).c_str(),
                                       argc>=9 ? std::filesystem::path(argv[8]).c_str() : nullptr,
                                       argc>=10 ? std::filesystem::path(argv[9]).c_str() : nullptr,local);
        if(!image)return Refused("invalid EDWM imagery index");
        const auto lat=std::atof(argv[4]),lon=std::atof(argv[5]);
        double datum=0;
        const auto dem=argc==11 ? site::OpenWorldDem(std::filesystem::path(argv[10]).wstring()) : nullptr;
        const auto world=site::EarthRange(g.Read(),g.size,lat,lon,datum,image,dem);
        if(!world)return Refused("invalid Earth range");
        Edits edits;edits.SetBase(world);
        const auto origin=std::chrono::steady_clock::now();
        BlockBuild build;
        sf::Dressing dressing;
        const BlockKey key{n(6),n(7)};
        const auto bad=site::Earth::Failures();
        BuildBlock(edits,key,datum,build);
        sf::Dress(edits,nullptr,key,datum,build,dressing);
        double error=0;
        int clipped=0;
        for(int y=0;y<kSamples;y+=8)for(int x=0;x<kSamples;x+=8) {
            const auto q=build.q[y*kSamples+x];
            const auto actual=StoredLocal(q)+build.heightShift+datum;
            error=(std::max)(error,std::abs(actual-world->At(BlockOriginX(key)+x*kCell,BlockOriginZ(key)+y*kCell)));
            clipped+=q==0 || q==65535;
        }
        const auto end=std::chrono::steady_clock::now();
        const double elapsed=std::chrono::duration<double,std::milli>(end-origin).count();
        std::size_t roads=0,paint=0;
        for(const auto& leaf:dressing.leaf) {
            roads+=(leaf.index[sf::kMeshAsphalt].size()+leaf.index[sf::kMeshDirt].size())/3;
            paint+=leaf.index[sf::kMeshPaint].size()/3;
        }
        std::printf("origin %.6f block_ms %.3f clipped %d error %.6f photos %u splat %zu roads %zu paint %zu dropped %d\n",
                    datum,elapsed,clipped,error,image->Decoded(),dressing.splat.size(),roads,paint,dressing.dropped);
        if(argc==11) {
            std::uint8_t rgb[3]{};
            int cls=sf::kGrass;
            sf::WorldLook(world.get(),nullptr,0.,0.,datum,&cls,rgb,true);
            std::printf("dem_ready=%d class=%d r=%u g=%u b=%u\n",world->Incremental() ? 1 : 0,
                        cls,unsigned(rgb[0]),unsigned(rgb[1]),unsigned(rgb[2]));
        }
        return bad==site::Earth::Failures() && !clipped && error<.032 ? 0 : 1;
    }
    if(cmd=="earthpaint" || cmd=="earthsurvey") {
        const int first=cmd=="earthpaint" ? 4 : 5;
        if(argc<first+2 || (argc-first)%2)return 2;
        File g(argv[2]);
        const auto photo=site::OpenImageFile(std::filesystem::path(argv[3]).c_str(),
                                             first==5 ? std::filesystem::path(argv[4]).c_str() : nullptr);
        if(!photo)return Refused("invalid EDWM imagery index");
        site::EarthImage::DecodeBatch batch;
        for(int at=first;at<argc;at+=2) {
            const auto lat=std::atof(argv[at]),lon=std::atof(argv[at+1]);
            double datum=0;
            const auto world=site::EarthRange(g.Read(),g.size,lat,lon,datum,photo);
            if(!world)return Refused("invalid origin");
            std::uint8_t rgb[3]{},check[3]{};
            if(!photo->Sample(lat,lon,rgb))return Refused("invalid EDWM imagery payload");
            int cls=0;
            sf::WorldLook(world.get(),nullptr,0,0,datum,&cls,check,true);
            int measured=-1;
            const bool detail=world->details && world->details->Paint(*world->earth,*photo,0,0,lat,lon,rgb,true,&measured);
            for(int j=0;j<3;++j)if(std::abs(int(check[j])-int(rgb[j]))>1)return Refused("origin image mismatch");
            std::printf("%.7f %.7f %.6f %d %d %d %d %u %d",lat,lon,datum,cls,rgb[0],rgb[1],rgb[2],photo->Decoded(),detail ? 1 : 0);
            if(first==5)std::printf(" %d",measured);
            std::printf("\n");
        }
        return 0;
    }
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
    if(cmd=="raster" && argc==7)return Raster(argv[2],argv[3],n(4),n(5),argv[6]);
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
    return Dump(argv[range ? 4 : 7],BlockOriginX(k),originY+kBodyY+b.heightShift,BlockOriginZ(k),b,d) ? 0 : 2;
}
