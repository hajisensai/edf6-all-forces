// Mission interior + streaming outskirts, including the same geometry builders
// as the loader and the room's existing edit serialization.
#include "streamworld_surface.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace {
namespace sw=crew::streamworld;
namespace fg=sw::fringe;
namespace sf=sw::surface;
unsigned checks=0;
void Check(bool good,const char* name) {
    ++checks;
    if(!good) {
        std::fprintf(stderr,"FAIL %s (%u)\n",name,checks);
        std::exit(1);
    }
}
fg::Profile City() {
    fg::Profile p{};
    p.kind=fg::Kind::City;p.seed=0x456137u;
    p.x0=-368;p.x1=240;p.z0=-192;p.z1=400;
    p.west={40,48,42};p.east={32,35,37};
    p.south={40,24,32};p.north={42,35,37};
    return p;
}
fg::Profile Survey() {
    auto p=City();p.kind=fg::Kind::Plain;
    p.x0=-512;p.z0=-512;p.x1=512;p.z1=512;
    p.east.clear();p.west.clear();p.south.clear();p.north.clear();
    p.cols=p.rows=257;
    for(unsigned j=0;j<p.rows;++j)for(unsigned i=0;i<p.cols;++i) {
        p.core.push_back(static_cast<float>(i+j)*.25f);
    }
    return p;
}
void Inputs() {
    Check(!fg::Landscape({}).Valid(),"no usable footprint");
    auto p=City();
    p.east.clear();Check(!fg::Landscape(p).Valid(),"missing edge");
    p=City();p.z1=p.z0;Check(!fg::Landscape(p).Valid(),"zero span");
    p=City();p.kind=static_cast<fg::Kind>(5);Check(!fg::Landscape(p).Valid(),"no surface generator for caves");
    p=City();p.south[1]=std::numeric_limits<float>::quiet_NaN();
    Check(!fg::Landscape(p).Valid(),"invalid sampled edge");
    p=City();p.streamedCore=true;Check(!fg::Landscape(p).Valid(),"a full streamed map requires real samples");
    p=Survey();p.core.pop_back();Check(!fg::Landscape(p).Valid(),"truncated core");
    p=Survey();p.mask={1,0};Check(!fg::Landscape(p).Valid(),"truncated mask");
    p.mask.assign(p.core.size(),0);Check(!fg::Landscape(p).Valid(),"empty mask");
    p.mask.assign(p.core.size(),1);p.mask[31]=3;Check(!fg::Landscape(p).Valid(),"invalid class in mask");
    const fg::Landscape land(City());
    Check(land.At(INFINITY,0)==0 && land.Deck(1e35,0)==0,"bad coordinates do not reach lattice casts");
}
void Rim() {
    auto p=City();
    const fg::Landscape city(p);
    Check(city.Valid() && city.Native(12,55) && !city.Native(241,100),"ordinary core");
    Check(city.At(-368,104)==48 && city.At(240,104)==35 && city.At(-64,-192)==24 &&
          city.At(-64,400)==35,"all sampled edge directions preserved");
    Check(city.Deck(-368,104)==48 && city.Deck(-369,104)==city.At(-369,104),"deck lip matches perimeter");
    Check(city.At(0,0)-city.Deck(0,0)>160,"deck passes below original city");
    Check(std::fabs(city.At(160,0)-city.DeckFor(160,0,128.))<.13 &&
          std::fabs(city.At(224,0)-city.DeckFor(224,0,32.))<.13,"first inside sample preserved at every horizon LOD");
    for(int j=-192;j<=400;j+=4) {
        Check(std::fabs(city.At(-368.001,j)-city.At(-368,j))<.001,"approach west");
        Check(std::fabs(city.At(240.001,j)-city.At(240,j))<.001,"approach east");
    }
    for(int i=-368;i<=240;i+=4) {
        Check(std::fabs(city.At(i,-192.001)-city.At(i,-192))<.001,"approach south");
        Check(std::fabs(city.At(i,400.001)-city.At(i,400))<.001,"approach north");
    }
    p=Survey();
    p.streamedCore=true;
    const fg::Landscape full(p);
    Check(full.Valid() && full.Inside(0,0) && !full.Native(0,0),"full stream does not duplicate native ownership");
    for(unsigned j=0;j<p.rows;++j)for(unsigned i=0;i<p.cols;++i) {
        const auto x=p.x0+i*4.,z=p.z0+j*4.;
        Check(full.At(x,z)==p.core[std::size_t(j)*p.cols+i] && full.Deck(x,z)==full.At(x,z),"core sample retained");
    }
    Check(full.At(1,2)==64.1875,"same triangle fold as collider");
    Check(std::fabs(full.At(516,0)-full.At(512,0)-.25)<.03,"measured slope carried over edge");
    Check(full.Lots({0,0}).size()>0,"new outside terrain beyond mission");
    p.kind=fg::Kind::City;p.streamedCore=false;
    // L-shaped edge and a protected inlet (for example a tunnel mouth).
    p.mask.assign(p.core.size(),1);
    for(unsigned j=90;j<p.rows;++j)for(unsigned i=90;i<p.cols;++i) {
        const bool hole=i>169 && i<191 && j>169 && j<191;
        p.mask[std::size_t(j)*p.cols+i]=hole ? 1 : 0;
    }
    const fg::Landscape irregular(p);
    Check(irregular.Valid() && irregular.Native(-200,-200) && !irregular.Inside(0,0),"cut out apron");
    Check(irregular.Native(208,208) && irregular.Deck(208,208)<irregular.At(208,208)-150,"preserve tunnel in cutout");
    Check(fg::WhollyNative(&irregular,208,208,17.) && !fg::WhollyNative(&irregular,208,208,60.),
          "only wholly covered blasts bypass stream checks");
    Check(irregular.Deck(0,0)==irregular.At(0,0),"real exterior cells inside bounding box");
    Check(irregular.Deck(-156,0)==irregular.At(-156,0),"mask boundary lip exact");
    Check(std::fabs(irregular.Deck(-152,0)-irregular.Deck(-156,0))<.5,"mask transition continuous");
    bool road=false;
    for(const auto& a:irregular.Roads({0,0}))for(double t=a.lo;t<a.hi;t+=4.) {
        const double x=a.alongX ? t : a.axis,z=a.alongX ? a.axis : t;
        Check(!irregular.Native(x,z),"irregular core clears roads");
        if(x>0 && x<512 && z>0 && z<512)road=true;
    }
    Check(road,"suburban road enters valid cutout");
}
void Buildings() {
    const auto p=City();
    const fg::Landscape map(p),peer(p);
    unsigned lots=0,houses=0,plants=0,farms=0;
    for(const sw::BlockKey k:std::vector<sw::BlockKey>{{-2,-1},{0,0},{-1,1},{2,2},{-15,-19},{150000,-90000}}) {
        const auto a=map.Lots(k),b=peer.Lots(k);
        Check(a.size()==b.size() && a.size()<=120,"bounded reproducible rows");
        std::uint32_t last=0;
        for(std::size_t i=0;i<a.size();++i) {
            ++lots;
            const auto& l=a[i];
            Check(l.id>last && l.id<=120 && b[i].id==l.id && b[i].x==l.x && b[i].z==l.z &&
                  l.use==b[i].use && l.yaw==b[i].yaw,"persistent record identity");
            last=l.id;
            Check(sw::BlockOf(l.x-l.radius,l.z-l.radius)==k && sw::BlockOf(l.x+l.radius,l.z+l.radius)==k,
                  "single block footprint");
            for(std::size_t j=0;j<i;++j) {
                const double dx=l.x-a[j].x,dz=l.z-a[j].z,r=l.radius+a[j].radius;
                Check(dx*dx+dz*dz>r*r,"disjoint parcels");
            }
            if(l.use==fg::Use::Tree)++plants;
            else {
                ++houses;
                if(l.use==fg::Use::Farm)++farms;
            }
            for(double dx:{-l.radius,0.,l.radius})for(double dz:{-l.radius,0.,l.radius}) {
                Check(!map.Native(l.x+dx,l.z+dz) && !map.Paint(l.x+dx,l.z+dz).road,"no core or street overlap");
                if(l.use!=fg::Use::Tree)
                    Check(map.At(l.x+dx,l.z+dz)==map.At(l.x,l.z),"level footprint");
            }
        }
        for(const auto& r:map.Roads(k))for(double t=r.lo;t<=r.hi;t+=8.) {
            const double x=r.alongX ? t : r.axis,z=r.alongX ? r.axis : t;
            Check(!map.Native(x,z),"road outside original town");
        }
    }
    Check(houses>20 && farms>0 && plants>20,"mixed suburban neighbourhoods and farms");
    auto q=p;++q.seed;
    Check(map.At(-8200,3940)!=fg::Landscape(q).At(-8200,3940),"seed changes distant ground");
    std::printf("six blocks: %u placed, %u buildings (%u farms), %u trees\n",lots,houses,farms,plants);
}
std::size_t Triangles(const sf::Dressing& d,int kind) {
    std::size_t n=0;
    for(const auto& leaf:d.leaf) {
        n+=leaf.index[kind].size()/3;
        for(auto i:leaf.index[kind])Check(i<sw::kLeafVerts+leaf.verts.size(),"valid generated surface index");
    }
    return n;
}
void Seams() {
    auto land=std::make_shared<const fg::Landscape>(City());
    sw::Edits ed;ed.SetBase(land);
    Check(ed.Apply({9,0,-1024,-408,32,6}),"crater over seam");
    sw::BlockBuild first,next;
    const auto start=std::chrono::steady_clock::now();
    sw::BuildBlock(ed,{-2,-1},0,first);
    auto dressed=std::make_unique<sf::Dressing>();
    sf::Dress(ed,nullptr,{-2,-1},0,first,*dressed,land.get());
    const double took=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    const auto pavement=Triangles(*dressed,sf::kMeshAsphalt),paint=Triangles(*dressed,sf::kMeshPaint);
    Check(pavement && paint && !dressed->dropped,"draped urban roads and markings");
    sw::BuildBlock(ed,{-1,-1},0,next);
    for(int j=0;j<sw::kSamples;++j) {
        const auto row=std::size_t(j)*sw::kSamples;
        Check(first.q[row+sw::kCells]==next.q[row],"bit-identical collider seam");
    }
    for(int leaf=0;leaf<sw::kLeavesPerSide;++leaf)for(int j=0;j<sw::kLeafSide;++j) {
        const auto i=std::size_t(leaf)*sw::kLeavesPerSide*sw::kLeafVerts+std::size_t(j)*sw::kLeafSide;
        const auto& a=first.verts[i+(sw::kLeavesPerSide-1)*sw::kLeafVerts+sw::kLeafCells];
        const auto& b=next.verts[i];
        Check(a.p[1]==b.p[1] && std::memcmp(a.n,b.n,sizeof(a.n))==0,"seam heights and normals match");
    }
    const auto bytes=ed.Serialize();
    sw::Edits joined;joined.SetBase(land);
    Check(joined.Deserialize(bytes.data(),bytes.size()),"replay edits");
    sw::BuildBlock(joined,{-2,-1},0,next);
    Check(first.q==next.q,"same ground after eviction and replay");
    std::printf("city block with crater: %.2f ms, %zu pavement and %zu paint triangles\n",took,pavement,paint);
}
void EditsAndUploads() {
    sw::Edits edits;
    // Both sides of a boundary, the 4 m ring, 64 m edit buckets, broad
    // events, coincident ridges and craters, and the native city floor.
    edits.SetBase(std::make_shared<const fg::Landscape>(City()));
    for(const auto& ev:std::initializer_list<sw::Event>{
            {14,sw::kRidge,-1024,64,64,1.5},{13,0,-1024.5,63.5,64.001,2.4},
            {87,0,-4,1028,.001,5},{90,0,1028,-4,1.,1.5},{41,0,-4,0,60.,2.},
            {51,0,0,0,1000.,2.},{3,sw::kRidge,-68,-64,340.,1.2},
            {20,sw::kRidge,1024,1024,5.,.45},{6,0,1024,1024,1.,.0000001},
            {4,0,999999996.,-999999996.,8.,4.}})Check(edits.Apply(ev),"accepted edit grid fixture");
    const sw::GroundState before=edits;
    Check(edits.Apply({35,0,1024.,1024.,11.,2.}),"later event registered");
    constexpr int side=sw::kSamples+2;
    std::vector<double> depths;
    auto agrees=[&](const sw::GroundState& state,sw::BlockKey key) {
        state.BlockDepths(key,depths);
        if(depths.size()!=side*side)return false;
        for(int j=0;j<side;++j)for(int i=0;i<side;++i) {
            const auto x=sw::BlockOriginX(key)+(i-1)*sw::kCell;
            const auto z=sw::BlockOriginZ(key)+(j-1)*sw::kCell;
            if(depths[static_cast<std::size_t>(j)*side+i]!=state.Dig(x,z))return false;
        }
        return true;
    };
    for(auto key:std::initializer_list<sw::BlockKey>{{-2,0},{-1,-1},{-1,0},{0,-1},{0,0},{1,1},
                                                  sw::BlockOf(999999996.,-999999996.)})
        Check(agrees(edits,key),"block and point edits agree including the entire normal ring");
    Check(agrees(before,{0,0}),"a waiting worker retains its old edit table");
    sw::Edits clear;
    clear.BlockDepths({0,0},depths);
    Check(depths.empty(),"old depths cannot leak to an unedited mission");

    sf::UploadScratch reusable;
    const terraindig::Vertex* storage=nullptr;
    for(int pass=0;pass<4;++pass) {
        sw::BlockBuild staged,reference;
        sf::Dressing a,b;
        const auto& state=pass==3 ? clear : edits;
        const auto* land=dynamic_cast<const fg::Landscape*>(state.BaseTerrain().get());
        reusable.Exchange(staged,a);
        if(pass==1) {
            const auto tile=sf::FarAt(0,-512,1152);
            sf::BuildFar(state,nullptr,tile,0.,staged,a,land);
            sf::BuildFar(state,nullptr,tile,0.,reference,b,land);
        } else {
            const sw::BlockKey key{pass-2,0};
            sw::BuildBlock(state,key,0.,staged,reusable.samples);
            sf::Dress(state,nullptr,key,0.,staged,a,land,&reusable.samples);
            sw::BuildBlock(state,key,0.,reference);
            sf::Dress(state,nullptr,key,0.,reference,b,land);
        }
        if(!storage)storage=staged.verts.data();
        Check(storage==staged.verts.data(),"worker retains the upload allocation for near and far jobs");
        Check(staged.q==reference.q && staged.verts.size()==reference.verts.size() &&
              std::memcmp(staged.verts.data(),reference.verts.data(),reference.verts.size()*sizeof(terraindig::Vertex))==0,
              "reused vertices match a fresh block including all normals");
        Check(a.splat==b.splat && std::memcmp(a.mixed,b.mixed,sizeof(a.mixed))==0,"same ground material bytes");
        reusable.Exchange(staged,a);
        Check(staged.verts.empty() && a.splat.empty() && staged.q==reference.q,
              "only staging arrays return to the worker, collision remains with the publisher");
    }
}
void Biomes() {
    auto p=City();p.kind=fg::Kind::Plain;const fg::Landscape plain(p);
    p.kind=fg::Kind::Mountain;const fg::Landscape mountain(p);
    double low=1.e9,high=-1.e9;
    for(double x=-8500;x<8500;x+=64.) {
        const double y=mountain.At(x,3000);
        low=(std::min)(y,low);high=(std::max)(y,high);
        Check(std::fabs(plain.At(x,3000)-39.)<26,"gentle open plain");
    }
    Check(high-low>150 && mountain.Roads({-3,9}).empty(),"distinct terrain profiles");
    p.kind=fg::Kind::Coast;p.sea=28;
    p.east={-12,-7,-14};p.south={40,33,-12};p.north={42,30,-14};
    auto land=std::make_shared<const fg::Landscape>(p);
    Check(land->At(244,104)<28 && land->At(-372,104)>28,"wet and dry edges continue");
    Check(land->Paint(2500,160).water && !land->Paint(-2500,160).water,"coast orientation");
    for(const auto& l:land->Lots({1,0}))
        Check(l.use==fg::Use::Tree && land->At(l.x,l.z)>land->Sea(),"no lot in surf");
    sw::Edits ed;ed.SetBase(land);
    sw::BlockBuild b;sw::BuildBlock(ed,{2,0},0,b);
    auto d=std::make_unique<sf::Dressing>();
    sf::Dress(ed,nullptr,{2,0},0,b,*d,land.get());
    Check(Triangles(*d,sf::kMeshSplat)>5000 && !d->dropped,"exterior coastal water mesh");
    Check(!d->leaf[0].verts.empty(),"sea level vertices");
    for(const auto& v:d->leaf[0].verts)
        Check(v.p[1]+sw::kBodyY==p.sea,"water above sea bed");
    d=std::make_unique<sf::Dressing>();
    sf::BuildFar(ed,nullptr,{2,0,32},0,b,*d,land.get());
    Check(b.verts[0].p[1]+sw::kBodyY==p.sea,"far and near water agree");
    p.urbanCoast=true;
    const fg::Landscape port(p);
    unsigned houses=0,streets=0;
    for(int x=-2;x<=2;++x) {
        const sw::BlockKey k{x,0};
        for(const auto& a:port.Roads(k)) {
            ++streets;
            for(double t=a.lo;t<=a.hi;t+=2.)for(double off=-a.width*.5;off<=a.width*.5;off+=2.) {
                const double u=a.alongX ? t : a.axis+off,v=a.alongX ? a.axis+off : t;
                Check(!port.Native(u,v) && port.At(u,v)>port.Sea(),"coastal street stops before surf");
            }
        }
        for(const auto& l:port.Lots(k)) {
            if(l.use!=fg::Use::Tree)++houses;
            for(double dx=-l.radius;dx<=l.radius;dx+=4.)for(double dz=-l.radius;dz<=l.radius;dz+=4.)
                Check(port.At(l.x+dx,l.z+dz)>port.Sea(),"coastal lot on land");
        }
    }
    Check(houses && streets,"port has suburbs on its inland side");
}
void Geographical() {
    struct Summit final : sw::Terrain {
        double At(double x,double) const noexcept override {return x<0. ? 0. : 3312.;}
        double HeightShift() const noexcept override {return 1600.;}
    };
    auto atlas=std::make_shared<sf::Surface>();
    atlas->blocks.resize(sf::kNearBlocks*sf::kNearBlocks);
    atlas->farWater.assign(sf::kFarNodes*sf::kFarNodes,1);
    atlas->farRgb.assign(atlas->farWater.size()*3,80);
    sw::Edits ed;
    ed.SetBase(std::make_shared<sf::SurfaceTerrain>(std::make_shared<Summit>(),atlas));
    Check(ed.HeightShift()==1600.,"cover forwards high-altitude storage datum");
    sw::BlockBuild b;
    const auto check=[&](int x,sf::Class expected) {
        const sw::BlockKey k{x,0};
        sw::BuildBlock(ed,k,0.,b);
        sf::Dressing d;
        sf::Dress(ed,atlas.get(),k,0.,b,d);
        std::uint32_t tag=0;
        std::memcpy(&tag,d.splat.data(),sizeof(tag));
        Check(tag==static_cast<std::uint32_t>(sf::ListIndex(expected,expected)),"actual geographic cover, never range noise");
        Check(std::fabs(double(b.verts.front().p[1])+sw::kBodyY+b.heightShift-ed.Base(x*sw::kBlock,0.))<.04,
              "geographic ground storage does not clip");
    };
    check(8,sf::kWater);   // observed far colour/land cover is authoritative here
    check(32,sf::kGrass); // beyond the atlas: no repetition of its last wet pixel
    check(-32,sf::kWater);
    sf::Dressing d;
    sf::BuildFar(ed,atlas.get(),{32,0,128},0.,b,d);
    Check(b.heightShift==0. && b.verts[0].p[1]+sw::kBodyY==3312.,"far tile carries no quantization offset");
}
void BoundaryBlasts() {
    struct Slot {
        sw::BlockKey at{};
        const std::uint16_t* storage=nullptr;
        bool live=false;
        float bodyY=float(sw::kBodyY);
    };
    const fg::Landscape city(City());
    std::vector<std::uint16_t> samples(std::size_t(sw::kSamples)*sw::kSamples,sw::QuantizeNear(12.));
    const double datum=13.,y=datum+sw::StoredLocal(samples.front());
    Slot blocks[]={{{0,0},samples.data(),true}};
    Check(!fg::ReachesPool(blocks,&city,datum,128.,y,16.,9.),"native-only burst leaves lowered floor untouched");
    Check(fg::ReachesPool(blocks,&city,datum,239.,y,16.,6.),"inner blast reaches first outer height sample");
    Check(!fg::ReachesPool(blocks,&city,datum,239.,y+4.,16.,6.),"horizontal overlap alone does not dig outside");
    samples[4*sw::kSamples+61]=sw::QuantizeNear(-9.);
    Check(!fg::ReachesPool(blocks,&city,datum,239.,y,16.,6.),"subsequent blast tests the live crater floor");
    Check(fg::ReachesPool(blocks,&city,datum,244.,datum-9.,16.,1.),"explicit storage datum applied exactly once");
    blocks[0].live=false;
    Check(!fg::ReachesPool(blocks,&city,datum,244.,datum-9.,16.,1.),"evicted block cannot claim a blast");
    blocks[0].live=true;blocks[0].storage=nullptr;
    Check(!fg::ReachesPool(blocks,&city,datum,244.,datum-9.,16.,1.),"unloaded block cannot claim a blast");
    // Same physical edge, two independently translated height fields.
    // First the centre's side is absent. Then it is lower (a crater).
    // Neither situation can hide or vertically move the neighbouring tile.
    for(const double sea:{8053.,-21.125,0.})for(const double shift:{-220160.,0.,245760.}) {
        const double x=-1023.,z=-512.;
        const auto centre=sw::BlockOf(x,z);
        const sw::BlockKey west{-2,-1};
        const float high=sea>0. ? 1731.257f : -1500.75f;
        const float low=sea>0. ? 921.5f : -1210.5f;
        const double height=sea+(sea>0. ? 1900. : .25);
        const auto encode=[&](float y,double h){return sw::QuantizeNear(h-sea-double(y)+sw::kBodyY);};
        std::vector<std::uint16_t> a(samples.size(),encode(high,height)),b(samples.size(),encode(low,height-24.));
        Slot patch[]={{west,a.data(),true,high},{centre,b.data(),false,low}};
        sw::FarShell round{x,z,6.,1.,0,height,10.f,1};
        const sw::Origin at{shift,sea,-shift};
        float local[4];sw::FarCentre(round,at,local);
        const auto reaches=[&](double y){
            return fg::ReachesPool(patch,nullptr,at.y,local[0]+at.x,y,local[2]+at.z,round.radius);
        };
        Check(reaches(local[1]+at.y),"a shot centred in an unloaded negative tile reaches a translated neighbouring body");
        Check(!reaches(sea+low+sw::Dequantize(a.front())),"the centre lift cannot create a spurious contact");
        patch[1].live=true;
        Check(reaches(height),"a crater under the centre does not hide a neighbouring peak");
        Check(!reaches(height+12.),"height is tested on each side of the seam");
        patch[0].bodyY=std::numeric_limits<float>::quiet_NaN();
        Check(!reaches(height),"a nonfinite live pose does not own a blast");
        patch[0].bodyY=high;
        std::fill(b.begin(),b.end(),encode(low,height));
        Check(reaches(height),"both valid height fields can see this blast");
        sw::Edits edits;
        const sw::Event e{1,0,x,z,6.,1.};
        if(reaches(height))Check(edits.Apply(e),"one event for all touched grids");
        const auto* left=edits.EventsIn(west);
        const auto* right=edits.EventsIn(centre);
        Check(left && right && left->size()==1 && right->size()==1 &&
              left->front().seq==right->front().seq && edits.Count()==1 && edits.Dig(x,z)==1.,
              "both halves keep the same event, without stacking the crater");
    }
}
// The cut kept at each height sample against every event of the ledger, bit for bit: bowls, openings, banks and
// repeated breaches, wider than a subcell or not, over block seams and out of the host's order.
double EveryEvent(const sw::Edits& edits,double x,double z) {
    std::int64_t sum=0,mouth=0;double bank=0;
    for(const auto& kv:edits.All()) {
        const auto& e=kv.second;
        const double dx=x-e.x,dz=z-e.z,t=std::sqrt(dx*dx+dz*dz)/e.radius;
        if(!(t<1.))continue;
        const double d=e.depth*static_cast<double>(terraindig::Falloff(static_cast<float>(t)));
        if(e.shape&sw::kRidge){bank=(std::max)(bank,sw::RidgeHeight(d));continue;}
        const auto q=static_cast<std::int64_t>(std::llround(d*65536.));
        if(e.shape&sw::kReuse)mouth=(std::max)(mouth,q);else sum+=q;
    }
    const auto cut=sum+mouth;
    return !cut && bank>0 ? -bank : static_cast<double>(cut)/65536.;
}
void KeptSamples() {
    std::uint32_t state=0x12345678u;
    const auto random=[&](double low,double high){state^=state<<13;state^=state>>17;state^=state<<5;return low+(high-low)*(state/4294967296.);};
    std::vector<sw::Event> events;
    constexpr std::uint8_t shapes[]={0,0,0,sw::kOpening,sw::kRidge,sw::kOpening|sw::kReuse};
    for(std::uint32_t n=1;n<=300;++n) {
        const double radius=n%37==0 ? random(64.5,180.) : n%11==0 ? 64. : random(1.5,24.);
        sw::Event e{n,shapes[n%6],random(-90.,90.),random(-80.,100.),radius,random(.1,radius*.4)};
        if(n%5==0){e.x=std::floor(e.x/4.)*4.;e.z=std::floor(e.z/64.)*64.;}   // centres on the samples and the seams
        events.push_back(e);
    }
    for(std::size_t n=0;n+3<events.size();n+=4)std::swap(events[n],events[n+3]);
    sw::Edits edits;
    sw::GroundState before;std::vector<double> shown,grid;
    for(std::size_t n=0;n<events.size();++n) {
        if(n==150){before=edits;before.BlockDepths({-1,-1},shown);}
        Check(edits.Apply(events[n]),"every event applies once");
    }
    before.BlockDepths({-1,-1},grid);
    Check(grid==shown,"a reader's view keeps the samples it was given");
    unsigned dug=0;
    for(const sw::BlockKey key:{sw::BlockKey{-1,-1},{0,-1},{-1,0},{0,0}}) {
        edits.BlockDepths(key,grid);
        const double ox=sw::BlockOriginX(key),oz=sw::BlockOriginZ(key);
        for(int j=-1;j<=sw::kSamples;++j)for(int i=-1;i<=sw::kSamples;++i) {
            const double x=ox+i*sw::kCell,z=oz+j*sw::kCell,want=EveryEvent(edits,x,z);
            const double kept=grid[static_cast<std::size_t>(j+1)*(sw::kSamples+2)+(i+1)];
            if(edits.Dig(x,z)!=want || kept!=want)Check(false,"kept sample against the ledger");
            dug+=want!=0.;
        }
    }
    Check(dug>1000,"the ground was dug");
    for(int n=0;n<4000;++n) {
        const double x=random(-260.,260.),z=random(-260.,260.);
        if(edits.Dig(x,z)!=EveryEvent(edits,x,z))Check(false,"between the samples: the events themselves");
    }
    const auto native=std::make_shared<fg::Landscape>(City());
    edits.SetBase(native);
    Check(native->Native(0,0) && edits.Dig(0,0)==0. && edits.Dig(1.5,0)==0.,"the original map's own ground keeps its craters");
    edits.Clear();
    Check(edits.Dig(0,0)==0. && edits.Dig(-4,8)==0.,"cleared with the ledger");
}
}
int main() {
    Inputs();Rim();Buildings();Seams();EditsAndUploads();KeptSamples();Biomes();Geographical();BoundaryBlasts();
    std::printf("streaming outskirts: %u checks passed\n",checks);
    return 0;
}
