// What covers the streamed ground, pure part (docs/notes/streamworld-data.md section 10, docs/re/streamworld-re.md section 13): no Windows,
// no game, so tools/streamworld_surface_check.cpp drives all of it.
//  - Surface: a real place's cover (EDF6VehicleCrew.worldsurface.bin, pylib/worldsurface.py): class, water depth, imagery
//    colour, roads; the test range has none (RangeCorner stands in);
//  - SurfaceTerrain: the place's heights with the water's bed under them;
//  - Dress: a near block's splat grid, water, roads (what the stock terrain shader draws them with);
//  - BuildFar: the ground past the near blocks, on coarse cells, the edit table's craters in it.
//
// The stock terrain shader (MAP_FIELD_RENDER<n>_1_14_*) takes, per cell of a mesh's splat grid, the index of a layer list and
// the four corners' weights in it; a layer is a colour slice x a multiplier slice. Our layers: each detail class with four
// tints (kTint: black, white, two hues); a corner's four weights mix them into the imagery's colour, so any colour is had
// without a texture of the place. A list holds two classes' eight layers; a leaf whose cells hold one class each needs the
// first four only and is drawn with the 4 layer shader.
#pragma once
#include "streamworld_site.h"
#include "streamworld_fringe.h"

#include <array>
#include <unordered_map>

namespace crew::streamworld::surface {

// ---------------------------------------------------------------------------------------------------- the layers
// pylib/worldsurface.py CLASSES, pylib/streamworld_layers.py: the pool FMB's layer table and lists.
enum Class : std::uint8_t { kTree,kShrub,kGrass,kCrop,kBuilt,kBare,kSnow,kWater,kWetland,kMoss,kAsphalt,kPaint,kClasses };
constexpr int kTints=4;                                // layers a class
constexpr int kLists=kClasses*(kClasses+1)/2;          // every pair a <= b
inline int ListIndex(int a,int b) noexcept { return a*kClasses-a*(a-1)/2+(b-a); }
// The multiplier slices' colours as BC1 stores them: black, white, orange, green, and water's blue for its orange.
struct Rgb { double r,g,b; };
constexpr Rgb kOrange{1.0,138.0/255.0,49.0/255.0},kGreen{115.0/255.0,1.0,66.0/255.0},kBlue{90.0/255.0,178.0/255.0,1.0};
// The detail slices' mean (each channel's), and what the game's light makes of an upward face's albedo on the screen
// (pylib/building_gen.py: the stock ground's (32, 30, 19) shows as (70, 67, 43)).
constexpr double kDetailMean=0.42,kGroundLit=2.2;
using Weights=std::array<std::uint8_t,kTints>;
// The four weights (sum 255) whose mix of the class's tints shows as `c` (display 0..255). Colours the tints cannot mix come
// out as the nearest of the solver's edges.
inline Weights Mix(const std::uint8_t c[3],int cls) noexcept {
    const Rgb& p=cls==kWater ? kBlue : kOrange;
    const Rgb& q=kGreen;
    const double s=1.0/(255.0*kDetailMean*kGroundLit);
    const double t[3]={std::min(c[0]*s,1.0),std::min(c[1]*s,1.0),std::min(c[2]*s,1.0)};
    // t = w (1,1,1) + a p + b q
    const auto det=[](const double m[3][3]) {
        return m[0][0]*(m[1][1]*m[2][2]-m[1][2]*m[2][1])-m[0][1]*(m[1][0]*m[2][2]-m[1][2]*m[2][0])+m[0][2]*(m[1][0]*m[2][1]-m[1][1]*m[2][0]);
    };
    const double P[3]={p.r,p.g,p.b},Q[3]={q.r,q.g,q.b};
    double v[3]={};
    double full[3][3];
    for(int i=0;i<3;++i){full[i][0]=1.0;full[i][1]=P[i];full[i][2]=Q[i];}
    const double d=det(full);
    for(int k=0;k<3;++k) {
        double m[3][3];
        std::memcpy(m,full,sizeof m);
        for(int i=0;i<3;++i)m[i][k]=t[i];
        v[k]=det(m)/d;
    }
    // a negative share: left out, the other two the least squares of the rest
    const auto two=[&](int x,int y) {
        double xx=0,xy=0,yy=0,xt=0,yt=0;
        for(int i=0;i<3;++i) {
            const double a=full[i][x],b=full[i][y];
            xx+=a*a;xy+=a*b;yy+=b*b;xt+=a*t[i];yt+=b*t[i];
        }
        const double e=xx*yy-xy*xy;
        double a=(xt*yy-yt*xy)/e,b=(yt*xx-xt*xy)/e;
        if(a<0.0){a=0.0;b=yt/yy;}
        if(b<0.0){b=0.0;a=xt/xx;}
        v[x]=std::max(a,0.0);v[y]=std::max(b,0.0);v[3-x-y]=0.0;
    };
    int least=0;
    for(int k=1;k<3;++k)if(v[k]<v[least])least=k;
    if(v[least]<0.0)two(least==0 ? 1 : 0,least==2 ? 1 : 2);
    const double sum=v[0]+v[1]+v[2];
    if(sum>1.0)for(double& x:v)x/=sum;
    Weights w{};
    int left=255;
    for(int k=0;k<3;++k) {
        const int n=std::clamp(static_cast<int>(v[k]*255.0+0.5),0,left);
        w[static_cast<std::size_t>(k)+1]=static_cast<std::uint8_t>(n);left-=n;
    }
    w[0]=static_cast<std::uint8_t>(left);
    return w;
}
// The colour (display 0..255) the shader makes of weights over a detail slice's mean.
inline void Shown(const Weights& w,int cls,double out[3]) noexcept {
    const Rgb& p=cls==kWater ? kBlue : kOrange;
    const double k=255.0*kDetailMean*kGroundLit/255.0;
    out[0]=k*(w[1]+w[2]*p.r+w[3]*kGreen.r);
    out[1]=k*(w[1]+w[2]*p.g+w[3]*kGreen.g);
    out[2]=k*(w[1]+w[2]*p.b+w[3]*kGreen.b);
}

// ---------------------------------------------------------------------------------------------------- the place's data
constexpr std::uint32_t kPackVersion=1;
constexpr std::size_t kHeadBytes=64,kPlaceBytes=72,kEntryBytes=24;
constexpr int kNode=8,kNodes=kCells*static_cast<int>(kCell)/kNode+1;          // 129 a side
constexpr int kTintNode=32,kTintNodes=kCells*static_cast<int>(kCell)/kTintNode+1;   // 33
constexpr int kNearFirst=-6,kNearBlocks=12;
constexpr int kFarNode=64,kFarHalf=24576,kFarNodes=2*kFarHalf/kFarNode+1;
constexpr double kRoadUnit=1.0/16.0;
constexpr double kMaxDepth=1.2;
enum RoadKind : std::uint8_t { kRoadAsphalt=0,kRoadDirt=1 };
enum RoadFlag : std::uint8_t { kBridge=1,kLine=2 };
using Road=site::EarthRoad;
struct Cover {
    std::vector<std::uint8_t> cls,depth,tint;   // kNodes^2, kNodes^2 (cm), kTintNodes^2 x 3
    std::vector<Road> roads;
};
class Surface {
public:
    std::vector<Cover> blocks;                  // kNearBlocks^2, z rows of x
    std::vector<std::uint8_t> farWater,farRgb;  // kFarNodes^2; x 3
    std::uint64_t hash=0;
    std::uint64_t localBytes=0;
    unsigned localCrc=0,localRoads=0,localWet=0,localBuilt=0;
    bool localProps=false;
    const Cover* At(const BlockKey& k) const noexcept {
        const int i=k.x-kNearFirst,j=k.z-kNearFirst;
        return i<0 || j<0 || i>=kNearBlocks || j>=kNearBlocks ? nullptr : &blocks[static_cast<std::size_t>(j)*kNearBlocks+i];
    }
    // The water's depth at the world's 4 m grid point, 2^-16 m (integers: the same on every machine).
    std::int64_t Depth16(std::int64_t gx,std::int64_t gz) const noexcept {
        const std::int32_t bx=static_cast<std::int32_t>(std::floor(static_cast<double>(gx)/kCells)),bz=static_cast<std::int32_t>(std::floor(static_cast<double>(gz)/kCells));
        const Cover* c=At(BlockKey{bx,bz});
        if(!c)return 0;
        const int i=static_cast<int>(gx-static_cast<std::int64_t>(bx)*kCells),j=static_cast<int>(gz-static_cast<std::int64_t>(bz)*kCells);
        const auto d=[&](int a,int b) { return static_cast<std::int64_t>(c->depth[static_cast<std::size_t>(b)*kNodes+a]); };
        const std::int64_t q=d(i>>1,j>>1)+d((i+1)>>1,j>>1)+d(i>>1,(j+1)>>1)+d((i+1)>>1,(j+1)>>1);
        return q*16384/100;
    }
    double Depth(double wx,double wz) const noexcept {
        const double gx=std::floor(wx/kCell),gz=std::floor(wz/kCell),fx=wx/kCell-gx,fz=wz/kCell-gz;
        const auto x=static_cast<std::int64_t>(gx),z=static_cast<std::int64_t>(gz);
        const auto at=[&](std::int64_t a,std::int64_t b) { return static_cast<double>(Depth16(a,b))*(1.0/65536.0); };
        if(fx==0.0 && fz==0.0)return at(x,z);
        return FoldHeight(at(x,z),at(x+1,z),at(x,z+1),at(x+1,z+1),fx,fz);
    }
};
// The place's ground: its heights, the water's bed under them.
class SurfaceTerrain final : public Terrain {
public:
    SurfaceTerrain(std::shared_ptr<const Terrain> heights,std::shared_ptr<const Surface> cover) noexcept
        : heights_(std::move(heights)),cover_(std::move(cover)) {}
    double BlockLift(const BlockKey& key) const noexcept override {return heights_ ? heights_->BlockLift(key) : 0.;}
    double HeightShift() const noexcept override {return heights_ ? heights_->HeightShift() : 0.0;}
    const site::SiteTerrain* Site() const noexcept {return dynamic_cast<const site::SiteTerrain*>(heights_.get());}
    double At(double wx,double wz) const noexcept override { return GroundOf(heights_.get(),wx,wz)-cover_->Depth(wx,wz); }
private:
    std::shared_ptr<const Terrain> heights_;
    std::shared_ptr<const Surface> cover_;
};

struct Loaded { std::shared_ptr<const Surface> surface; std::string why; std::uint64_t bytes=0; };
using Reader=site::Reader;
namespace detail {
inline std::uint64_t U64(const unsigned char* p) noexcept { return static_cast<std::uint64_t>(streamworld::detail::GetU32(p))|static_cast<std::uint64_t>(streamworld::detail::GetU32(p+4))<<32; }
inline std::uint16_t U16(const unsigned char* p) noexcept { return static_cast<std::uint16_t>(p[0]|p[1]<<8); }
inline bool Roads(const unsigned char* p,std::size_t n,std::vector<Road>& out) {
    if(n<2)return false;
    const int count=U16(p);
    std::size_t at=2;
    for(int k=0;k<count;++k) {
        if(n-at<6)return false;
        Road r;
        r.kind=p[at];r.flags=p[at+1];r.width=U16(p+at+2)*0.01;
        const std::size_t pts=U16(p+at+4);
        at+=6;
        if(r.kind>kRoadDirt || r.width<1.0 || r.width>50.0 || pts<2 || (n-at)/4<pts)return false;
        r.pts.resize(pts);
        for(std::size_t i=0;i<pts;++i,at+=4)
            r.pts[i]={static_cast<std::int16_t>(U16(p+at)),static_cast<std::int16_t>(U16(p+at+2))};
        out.push_back(std::move(r));
    }
    return at==n;
}
}  // namespace detail
// The place's cover out of the pack; `why` when it cannot be had. e0 / n0: the place's origin its heights were made for.
inline Loaded Load(const Reader& read,std::uint64_t size,const char* place,std::int32_t e0,std::int32_t n0,
                   unsigned localCrc=0,std::uint64_t localBytes=0) {
    Loaded r;
    char text[192];
    const auto fail=[&](const char* f,int a=0,int b=0) { std::snprintf(text,sizeof text,f,a,b);r.why=std::string("the real places' cover (EDF6VehicleCrew.worldsurface.bin): ")+text;r.surface.reset();return r; };
    const auto take=[&](std::uint64_t off,std::uint64_t n,std::vector<unsigned char>& b) {
        if(n>(1u<<26) || off>size || n>size-off)return false;
        b.resize(static_cast<std::size_t>(n));
        r.bytes+=n;
        return read(off,b.size(),b.data());
    };
    std::vector<unsigned char> h,recs,table,packed,raw;
    if(!take(0,kHeadBytes,h) || std::memcmp(h.data(),"EDWS",4)!=0 || streamworld::detail::GetU32(h.data()+4)!=kPackVersion ||
       detail::U64(h.data()+40)!=size)return fail("not an EDWS v1 file, or cut short");
    const std::uint32_t n=streamworld::detail::GetU32(h.data()+8);
    if(n>4096 || !take(detail::U64(h.data()+16),n*kPlaceBytes,recs))return fail("its place table cannot be read");
    char name[32]={};
    std::snprintf(name,sizeof name,"%s",place);
    const unsigned char* rec=nullptr;
    for(std::uint32_t k=0;k<n && !rec;++k)if(std::memcmp(recs.data()+k*kPlaceBytes,name,32)==0)rec=recs.data()+k*kPlaceBytes;
    if(!rec)return fail("this place is not in it");
    const auto i32=[&](int at) { return static_cast<std::int32_t>(streamworld::detail::GetU32(rec+at)); };
    if(i32(32)!=e0 || i32(36)!=n0)return fail("it was made for another origin of this place (%d, %d)",i32(32),i32(36));
    if(i32(40)!=kNearFirst || i32(44)!=kNearFirst || i32(48)!=kNearBlocks || i32(52)!=kFarNodes)return fail("its grids are not this layout's");
    constexpr int kBlobs=kNearBlocks*kNearBlocks+1;
    if(!take(detail::U64(rec+56),kBlobs*kEntryBytes,table))return fail("its block table cannot be read");
    auto s=std::make_shared<Surface>();
    s->blocks.resize(kBlobs-1);
    std::uint64_t v=site::Fnv(14695981039346656037ull,rec,kPlaceBytes-16);
    constexpr std::size_t kGrid=static_cast<std::size_t>(kNodes)*kNodes,kTint=static_cast<std::size_t>(kTintNodes)*kTintNodes*3,
                          kFar=static_cast<std::size_t>(kFarNodes)*kFarNodes;
    for(int k=0;k<kBlobs;++k) {
        const unsigned char* e=table.data()+k*kEntryBytes;
        const std::uint32_t bytes=streamworld::detail::GetU32(e+12);
        v=site::Fnv(v,e+12,8);
        if(bytes>(1u<<24) || !take(detail::U64(e),streamworld::detail::GetU32(e+8),packed))return fail("blob %d cannot be read",k);
        raw.resize(bytes);
        if(!site::Inflate(packed.data(),packed.size(),raw.data(),raw.size()) || site::Crc32(raw.data(),raw.size())!=streamworld::detail::GetU32(e+16))
            return fail("blob %d is damaged",k);
        if(k==kBlobs-1) {
            if(bytes!=4*kFar)return fail("its far grid has another size");
            s->farWater.assign(raw.begin(),raw.begin()+kFar);
            s->farRgb.resize(3*kFar);
            for(std::size_t i=0;i<kFar;++i)for(std::size_t c=0;c<3;++c)s->farRgb[3*i+c]=raw[(c+1)*kFar+i];
            break;
        }
        Cover& c=s->blocks[static_cast<std::size_t>(k)];
        if(bytes<2*kGrid+kTint+2)return fail("block %d is cut short",k);
        c.cls.assign(raw.begin(),raw.begin()+kGrid);
        c.depth.assign(raw.begin()+kGrid,raw.begin()+2*kGrid);
        c.tint.assign(raw.begin()+2*kGrid,raw.begin()+2*kGrid+kTint);
        for(std::size_t i=0;i<kGrid;++i)if(c.cls[i]>=kClasses || c.depth[i]>kMaxDepth*100.0+0.5)return fail("block %d has a class or a depth that is none",k);
        if(!detail::Roads(raw.data()+2*kGrid+kTint,bytes-2*kGrid-kTint,c.roads))return fail("block %d's roads cannot be read",k);
    }
    if(v!=detail::U64(rec+64))return fail("its data is not what its place table says");
    if(localBytes) {
        s->localBytes=localBytes;s->localCrc=localCrc;s->localProps=name[14]=='B';
        for(int j=0;j<kNearBlocks;++j)for(int i=0;i<kNearBlocks;++i) {
            const auto& c=s->blocks[std::size_t(j)*kNearBlocks+i];
            s->localRoads+=static_cast<unsigned>(c.roads.size());
            for(const auto& road:c.roads)
                if(road.flags&~unsigned(kLine|kBridge))return fail("unsupported local road flags");
            for(int y=0;y<kNodes;++y)for(int x=0;x<kNodes;++x) {
                const auto at=std::size_t(y)*kNodes+x;
                const auto kind=c.cls[at];
                if((kind && kind!=kWater && kind!=kAsphalt && kind!=kPaint && kind!=kBuilt) || (kind==kWater)!=(c.depth[at]>0))
                    return fail("invalid local road or water mask");
                if(kind==kWater && x<kNodes-1 && y<kNodes-1)++s->localWet;
                if(kind==kBuilt && x<kNodes-1 && y<kNodes-1)++s->localBuilt;
                if((!x && i) || (!y && j)) {
                    const auto& prev=s->blocks[std::size_t((!x && i) ? j*kNearBlocks+i-1 : (j-1)*kNearBlocks+i)];
                    const auto k=(!x && i) ? at+kNodes-1 : at+kNodes*(kNodes-1);
                    if(prev.cls[k]!=kind || prev.depth[k]!=c.depth[at])return fail("discontinuous local mask");
                }
            }
        }
    }
    s->hash=v;
    r.surface=std::move(s);
    return r;
}
#include "streamworld_earth_local.inc"
// The pack's tables in one number (every place's hash is in them): the room's data fingerprint. False: not an EDWS file.
inline bool PackFingerprint(const Reader& read,std::uint64_t size,std::uint64_t* out) {
    unsigned char h[kHeadBytes];
    if(size<kHeadBytes || !read(0,kHeadBytes,h) || std::memcmp(h,"EDWS",4)!=0 || streamworld::detail::GetU32(h+4)!=kPackVersion)return false;
    const std::uint64_t n=streamworld::detail::GetU32(h+8),at=detail::U64(h+16);
    if(n>4096 || at>size || n*kPlaceBytes>size-at)return false;
    std::vector<unsigned char> b(static_cast<std::size_t>(n)*kPlaceBytes);
    if(!b.empty() && !read(at,b.size(),b.data()))return false;
    *out=site::Fnv(site::Fnv(14695981039346656037ull,h,8),b.data(),b.size());
    return true;
}

#include "streamworld_earth_cover.inc"
#include "streamworld_worldcover.inc"

// ---------------------------------------------------------------------------------------------------- the splat grid
// One 0x50 record a cell: the list's index, 12 unused bytes, the corners (i, j), (i+1, j), (i, j+1), (i+1, j+1), 16 weights each.
constexpr std::size_t kSplatRecord=0x50;
constexpr int kSplatCells=kNodes-1;              // 128 cells of 8 m on a near block
constexpr int kFarSplatCells=kCells;             // a cell a cell on a far tile
struct Corner { std::uint8_t cls=kGrass; Weights w{}; };
// `corners` (cells + 1)^2 into records; `mixed[leaf]` set where a cell of it holds two classes. A cell of three classes keeps
// its two commonest: the third's corner has the first's detail in its own colour.
inline void Splat(const std::vector<Corner>& corners,int cells,std::vector<std::uint8_t>& out,bool mixed[kLeaves]) {
    out.assign(static_cast<std::size_t>(cells)*cells*kSplatRecord,0);
    std::fill(mixed,mixed+kLeaves,false);
    const int side=cells+1,per=cells/kLeavesPerSide;
    for(int j=0;j<cells;++j)
        for(int i=0;i<cells;++i) {
            const Corner* c[4]={&corners[static_cast<std::size_t>(j)*side+i],&corners[static_cast<std::size_t>(j)*side+i+1],
                                &corners[static_cast<std::size_t>(j+1)*side+i],&corners[static_cast<std::size_t>(j+1)*side+i+1]};
            int count[kClasses]={};
            for(const Corner* q:c)++count[q->cls];
            int a=c[0]->cls,b=-1;
            for(int k=0;k<kClasses;++k)if(count[k]>count[a] || (count[k]==count[a] && k<a))a=k;
            for(int k=0;k<kClasses;++k)if(k!=a && count[k] && (b<0 || count[k]>count[b]))b=k;
            const bool two=b>=0;
            if(!two)b=a;
            if(a>b)std::swap(a,b);
            unsigned char* rec=out.data()+(static_cast<std::size_t>(j)*cells+i)*kSplatRecord;
            const auto list=static_cast<std::uint32_t>(ListIndex(a,b));
            std::memcpy(rec,&list,4);
            for(int k=0;k<4;++k) {
                const int slot=two && c[k]->cls==b ? kTints : 0;
                std::memcpy(rec+16+16*k+slot,c[k]->w.data(),kTints);
            }
            if(two)mixed[(j/per)*kLeavesPerSide+i/per]=true;
        }
}

// ---------------------------------------------------------------------------------------------------- a leaf's own meshes
// Drawn with the leaf's vertices (its grid's kLeafVerts, then `verts`).
enum MeshKind : int { kMeshSplat=0,kMeshAsphalt,kMeshDirt,kMeshPaint,kMeshKinds };   // kMeshSplat: the block's splat (water, a far tile's skirt)
struct LeafMesh {
    std::vector<terraindig::Vertex> verts;
    std::vector<std::uint16_t> index[kMeshKinds];
    bool Empty() const noexcept { return verts.empty(); }
};
struct Dressing {
    std::vector<std::uint8_t> splat;             // records
    int cells=0;                                 // a side
    double cell=0;                               // m
    bool mixed[kLeaves]={};
    LeafMesh leaf[kLeaves];
    int dropped=0;                               // polygons a leaf had no index left for
};

// CPU staging only. The worker uploads the vertices and material records
// synchronously, then keeps these allocations for its next job. Published
// height storage, leaf bounds and render resources never enter the cache.
struct UploadScratch {
    BlockScratch samples;
    std::vector<terraindig::Vertex> vertices;
    std::vector<std::uint8_t> splat;
    void Exchange(BlockBuild& b,Dressing& d) noexcept {
        b.verts.swap(vertices);
        d.splat.swap(splat);
    }
};

// ---------------------------------------------------------------------------------------------------- the corners' look
constexpr double kCraterDeep=0.3;                // m dug: bare earth from here on
constexpr double kSteep=0.75;                    // rise over run: a slope no plant holds
inline std::uint8_t Blend(double a,double b,double t) noexcept { return static_cast<std::uint8_t>(std::clamp(a+(b-a)*t+0.5,0.0,255.0)); }
inline Corner Look(int cls,const std::uint8_t rgb[3],double dug,double slope) noexcept {
    std::uint8_t c[3]={rgb[0],rgb[1],rgb[2]};
    const auto to=[&](double r,double g,double b,double t) { c[0]=Blend(c[0],r,t);c[1]=Blend(c[1],g,t);c[2]=Blend(c[2],b,t); };
    if(cls==kAsphalt)to(80,80,82,0.75);
    else if(cls==kWater)to(52,84,98,0.5);
    else if(slope>kSteep && (cls==kTree || cls==kShrub || cls==kGrass || cls==kCrop || cls==kMoss)){cls=kBare;to(118,110,98,0.35);}
    if(std::fabs(dug)>kCraterDeep && cls!=kWater){cls=kBare;to(104,84,62,0.8);}
    Corner k;
    k.cls=static_cast<std::uint8_t>(cls);k.w=Mix(c,cls);
    return k;
}
// The test range has no place's data: grass and bare patches out of the ground's own noise.
inline void RangeLook(double wx,double wz,int* cls,std::uint8_t rgb[3]) noexcept {
    const double n=static_cast<double>(streamworld::detail::Noise(wx,wz,1.0/96.0,11))*(1.0/8388608.0);
    *cls=n>0.35 ? kBare : n<-0.45 ? kShrub : kGrass;
    const double t=std::clamp(0.5+0.8*n,0.0,1.0);
    rgb[0]=Blend(84,122,t);rgb[1]=Blend(98,108,t);rgb[2]=Blend(56,78,t);
}
inline void TintAt(const Cover& c,double x,double z,std::uint8_t rgb[3]) noexcept {   // block frame, bilinear
    const double u=std::clamp(x/kTintNode,0.0,static_cast<double>(kTintNodes-1)),v=std::clamp(z/kTintNode,0.0,static_cast<double>(kTintNodes-1));
    const int i=std::min(static_cast<int>(u),kTintNodes-2),j=std::min(static_cast<int>(v),kTintNodes-2);
    const double fx=u-i,fz=v-j;
    const std::uint8_t* a=c.tint.data()+3*(static_cast<std::size_t>(j)*kTintNodes+i);
    const std::uint8_t* b=a+3*kTintNodes;
    for(int k=0;k<3;++k)rgb[k]=Blend((a[k]*(1-fx)+a[3+k]*fx)*(1-fz)+(b[k]*(1-fx)+b[3+k]*fx)*fz,0,0);
}

// ---------------------------------------------------------------------------------------------------- roads on the ground
constexpr double kRoadLift=0.06,kPaintLift=0.09;
constexpr double kPaintWide=0.16,kDash=5.0,kGap=5.0;
constexpr double kWaterDrop=0.15;                // the water stands this far under its bank's edge
struct P2 { double x,z; };
// The convex polygon cut by a x + b z <= c.
inline void Clip(std::vector<P2>& p,std::vector<P2>& tmp,double a,double b,double c) {
    tmp.clear();
    const std::size_t n=p.size();
    for(std::size_t i=0;i<n;++i) {
        const P2& s=p[i];
        const P2& e=p[(i+1)%n];
        const double ds=a*s.x+b*s.z-c,de=a*e.x+b*e.z-c;
        if(ds<=0.0)tmp.push_back(s);
        if((ds<0.0 && de>0.0) || (ds>0.0 && de<0.0)) {
            const double t=ds/(ds-de);
            tmp.push_back({s.x+(e.x-s.x)*t,s.z+(e.z-s.z)*t});
        }
    }
    p.swap(tmp);
}
// Lays convex polygons (block frame) on the block's ground: cut along the cells and their folds, so every piece lies in one
// of the ground's triangles, `lift` over it.
class Draper {
public:
    Draper(const std::vector<terraindig::Vertex>& ground,Dressing& out) : g_(ground),out_(out) {}
    void Lay(const P2* q,std::size_t n,double lift,MeshKind kind) {
        poly_.assign(q,q+n);
        Clip(poly_,tmp_,-1,0,0);Clip(poly_,tmp_,1,0,kBlock);Clip(poly_,tmp_,0,-1,0);Clip(poly_,tmp_,0,1,kBlock);
        if(poly_.size()<3)return;
        double area=0;
        for(std::size_t i=0;i<poly_.size();++i){const P2& a=poly_[i];const P2& b=poly_[(i+1)%poly_.size()];area+=a.x*b.z-b.x*a.z;}
        if(area<0.0)std::reverse(poly_.begin(),poly_.end());   // the ground's winding: A (0,0), B (1,0), C (0,1) in (x, z)
        double z0=1e30,z1=-1e30;
        for(const P2& p:poly_){z0=std::min(z0,p.z);z1=std::max(z1,p.z);}
        const int j0=Cell(z0),j1=Cell(z1);
        for(int j=j0;j<=j1;++j) {
            row_=poly_;
            Clip(row_,tmp_,0,-1,-j*kCell);Clip(row_,tmp_,0,1,(j+1)*kCell);
            if(row_.size()<3)continue;
            double x0=1e30,x1=-1e30;
            for(const P2& p:row_){x0=std::min(x0,p.x);x1=std::max(x1,p.x);}
            for(int i=Cell(x0),e=Cell(x1);i<=e;++i) {
                cell_=row_;
                Clip(cell_,tmp_,-1,0,-i*kCell);Clip(cell_,tmp_,1,0,(i+1)*kCell);
                if(cell_.size()<3)continue;
                const double fold=(i+j+1)*kCell;                  // x + z on the cell's diagonal B-C
                half_=cell_;Clip(half_,tmp_,1,1,fold);Emit(half_,i,j,lift,kind);
                half_=cell_;Clip(half_,tmp_,-1,-1,-fold);Emit(half_,i,j,lift,kind);
            }
        }
    }
private:
    static int Cell(double v) noexcept { return std::clamp(static_cast<int>(std::floor(v/kCell)),0,kCells-1); }
    void Emit(const std::vector<P2>& p,int i,int j,double lift,MeshKind kind) {
        if(p.size()<3)return;
        double area=0;
        for(std::size_t k=0;k<p.size();++k){const P2& a=p[k];const P2& b=p[(k+1)%p.size()];area+=a.x*b.z-b.x*a.z;}
        if(area<2e-3)return;                                      // a sliver
        const int leaf=(j/kLeafCells)*kLeavesPerSide+i/kLeafCells,c=i%kLeafCells,r=j%kLeafCells;
        LeafMesh& m=out_.leaf[leaf];
        if(kLeafVerts+m.verts.size()+p.size()>65535){++out_.dropped;return;}
        const terraindig::Vertex* v=g_.data()+static_cast<std::size_t>(leaf)*kLeafVerts+static_cast<std::size_t>(r)*kLeafSide+c;
        const terraindig::Vertex* q[4]={v,v+1,v+kLeafSide,v+kLeafSide+1};
        std::uint16_t at[20];
        // A projected quad can additionally be cut by the four source
        // survey edges before entering this block and its cell folds.
        const std::size_t n=std::min<std::size_t>(p.size(),20);
        for(std::size_t k=0;k<n;++k) {
            // corners on 1/256 m, and one vertex for all the pieces that meet in it
            const auto qx=static_cast<std::int64_t>(std::floor(p[k].x*256.0+0.5)),qz=static_cast<std::int64_t>(std::floor(p[k].z*256.0+0.5));
            const auto put=seen_[leaf].try_emplace(static_cast<std::uint64_t>(qx)<<24|static_cast<std::uint64_t>(qz)<<4|static_cast<std::uint64_t>(kind),
                                                   static_cast<std::uint16_t>(kLeafVerts+m.verts.size()));
            at[k]=put.first->second;
            if(!put.second)continue;
            const P2 s{static_cast<double>(qx)/256.0,static_cast<double>(qz)/256.0};
            const double fx=std::clamp(s.x/kCell-i,0.0,1.0),fz=std::clamp(s.z/kCell-j,0.0,1.0);
            terraindig::Vertex o;
            o.p[0]=static_cast<float>(s.x);o.p[2]=static_cast<float>(s.z);
            o.p[1]=static_cast<float>(FoldHeight(q[0]->p[1],q[1]->p[1],q[2]->p[1],q[3]->p[1],fx,fz)+lift);
            for(int a=0;a<3;++a)o.n[a]=static_cast<float>(FoldHeight(q[0]->n[a],q[1]->n[a],q[2]->n[a],q[3]->n[a],fx,fz));
            m.verts.push_back(o);
        }
        for(std::size_t k=2;k<n;++k)
            if(at[0]!=at[k-1] && at[k-1]!=at[k] && at[k]!=at[0])
                for(const std::uint16_t w:{at[0],at[k-1],at[k]})m.index[kind].push_back(w);
    }
    const std::vector<terraindig::Vertex>& g_;
    Dressing& out_;
    std::vector<P2> poly_,row_,cell_,half_,tmp_;
    std::unordered_map<std::uint64_t,std::uint16_t> seen_[kLeaves];
};
template<class Target> inline void LayRoad(const Road& r,Target& d) {
    const std::size_t n=r.pts.size();
    std::vector<P2> p(n);
    for(std::size_t k=0;k<n;++k)p[k]={r.pts[k][0]*kRoadUnit,r.pts[k][1]*kRoadUnit};
    const auto dir=[&](std::size_t k) {   // unit, of segment k
        const double x=p[k+1].x-p[k].x,z=p[k+1].z-p[k].z,l=std::sqrt(x*x+z*z);
        return l>0.0 ? P2{x/l,z/l} : P2{1,0};
    };
    // The strip's half cross-section at point k as segment s has it: the joint's mitre, or square to s where the turn is too
    // sharp for one (the two segments' ends overlap there: one surface, one height, no seam).
    const auto side=[&](std::size_t k,std::size_t s) {
        const P2 a=dir(s);
        const P2 na{-a.z,a.x};
        const std::size_t o=k==s ? s-1 : s+1;
        if((k==s && s==0) || (k!=s && s+2>=n))return na;
        const P2 b=dir(o);
        const P2 sum{na.x-b.z,na.z+b.x};
        const double l=sum.x*sum.x+sum.z*sum.z,dot=sum.x*na.x+sum.z*na.z;
        if(l<1.0 || dot<=0.0)return na;                          // over 120 degrees
        return P2{sum.x/dot,sum.z/dot};
    };
    const double h=r.width*0.5;
    for(std::size_t k=0;k+1<n;++k) {
        const P2 a=side(k,k),b=side(k+1,k);
        const P2 q[4]={{p[k].x-a.x*h,p[k].z-a.z*h},{p[k+1].x-b.x*h,p[k+1].z-b.z*h},{p[k+1].x+b.x*h,p[k+1].z+b.z*h},{p[k].x+a.x*h,p[k].z+a.z*h}};
        d.Lay(q,4,kRoadLift,r.kind==kRoadDirt ? kMeshDirt : kMeshAsphalt);
        if(!(r.flags&kLine))continue;
        const P2 t=dir(k);
        const double len=std::sqrt((p[k+1].x-p[k].x)*(p[k+1].x-p[k].x)+(p[k+1].z-p[k].z)*(p[k+1].z-p[k].z));
        const int dashes=static_cast<int>(len/(kDash+kGap));     // set evenly in the segment: both blocks of an edge lay the same ones
        const double step=dashes ? len/dashes : 0.0,w=kPaintWide*0.5;
        for(int i=0;i<dashes;++i) {
            const double s0=(i+0.5)*step-kDash*0.5,s1=s0+kDash;
            const P2 u{p[k].x+t.x*s0,p[k].z+t.z*s0},v{p[k].x+t.x*s1,p[k].z+t.z*s1};
            const P2 dash[4]={{u.x+t.z*w,u.z-t.x*w},{v.x+t.z*w,v.z-t.x*w},{v.x-t.z*w,v.z+t.x*w},{u.x-t.z*w,u.z+t.x*w}};
            d.Lay(dash,4,kPaintLift,kMeshPaint);
        }
    }
}

// EDWS stores each road run in every 1 km source block it touches,
// including the neighbouring segments required to form a miter join.
// Clip the original ribbon and paint to *that* block before reprojecting.
// This preserves dash phase and widths without drawing overlaps twice.
class ProjectedRoads {
    const site::DetailAtlas::Frame& frame_;
    Draper& destination_;
    double ox_,oz_,sourceX_=0,sourceZ_=0;
    std::vector<P2> polygon_,scratch_;
public:
    ProjectedRoads(const site::DetailAtlas::Frame& frame,Draper& target,double ox,double oz)
        : frame_(frame),destination_(target),ox_(ox),oz_(oz) {}
    void Lay(const P2* q,std::size_t n,double lift,MeshKind kind) {
        polygon_.assign(q,q+n);
        Clip(polygon_,scratch_,-1,0,0);Clip(polygon_,scratch_,1,0,kBlock);
        Clip(polygon_,scratch_,0,-1,0);Clip(polygon_,scratch_,0,1,kBlock);
        if(polygon_.size()<3)return;
        for(auto& p:polygon_) {
            double x=0,z=0;
            if(!frame_.ToWorld(sourceX_+p.x,sourceZ_+p.z,x,z))return;
            p={x-ox_,z-oz_};
        }
        destination_.Lay(polygon_.data(),polygon_.size(),lift,kind);
    }
    void Read(const site::EarthCover& cover) {
        double x0=1.e30,x1=-1.e30,z0=1.e30,z1=-1.e30;
        for(int j=0;j<=2;++j)for(int i=0;i<=2;++i) {
            double x=0,z=0;
            frame_.ToLocal(ox_+.5*i*kBlock,oz_+.5*j*kBlock,x,z);
            if(!(std::abs(x)<1.e6 && std::abs(z)<1.e6))return;
            x0=(std::min)(x0,x);x1=(std::max)(x1,x);
            z0=(std::min)(z0,z);z1=(std::max)(z1,z);
        }
        // Include a small margin for the curvature of projected edges.
        const auto lo=BlockOf(x0-1.,z0-1.),hi=BlockOf(x1+1.,z1+1.);
        std::vector<Road> roads;
        for(int j=(std::max)(lo.z,kNearFirst);j<=hi.z && j<kNearFirst+kNearBlocks;++j)
            for(int i=(std::max)(lo.x,kNearFirst);i<=hi.x && i<kNearFirst+kNearBlocks;++i) {
                if(!cover.Roads(frame_.CoverId(),i,j,roads))continue;
                sourceX_=i*kBlock;sourceZ_=j*kBlock;
                for(const auto& road:roads)LayRoad(road,*this);
            }
    }
};
inline void GeographicRoads(const site::SiteTerrain& data,const BlockKey& key,Draper& target) {
    if(!data.earth || !data.details || !data.imagery || !data.imagery->Cover())return;
    const double x=BlockCentreX(key),z=BlockCentreZ(key);
    const auto frame=data.details->Nearest(*data.earth,x,z,data.e0,data.n0,data.LocalSheet(x,z),
                                           (-kNearFirst+1)*kBlock,true);
    if(!frame)return;
    ProjectedRoads(frame,target,BlockOriginX(key),BlockOriginZ(key)).Read(*data.imagery->Cover());
}

// ---------------------------------------------------------------------------------------------------- a near block
// The water's surface at a block's 8 m nodes, world m: over a wet node its heights less kWaterDrop, over a dry one the lowest
// wet neighbour's (so the sheet runs level into its bank and is lost in it). NaN: no water near.
inline void WaterLevel(const GroundState& ed,const Surface& s,const BlockKey& k,std::vector<double>& out) {
    constexpr int side=kNodes+2;
    const double ox=BlockOriginX(k),oz=BlockOriginZ(k);
    std::vector<double> wet(static_cast<std::size_t>(side)*side,std::numeric_limits<double>::quiet_NaN());
    for(int j=0;j<side;++j)
        for(int i=0;i<side;++i) {
            const double x=ox+(i-1)*kNode,z=oz+(j-1)*kNode,d=s.Depth(x,z);
            if(d>0.0)wet[static_cast<std::size_t>(j)*side+i]=ed.Base(x,z)+d-kWaterDrop;
        }
    out.assign(static_cast<std::size_t>(kNodes)*kNodes,std::numeric_limits<double>::quiet_NaN());
    for(int j=0;j<kNodes;++j)
        for(int i=0;i<kNodes;++i) {
            const std::size_t at=static_cast<std::size_t>(j+1)*side+i+1;
            double v=wet[at];
            if(std::isnan(v))
                for(int a=-1;a<=1;++a)for(int b=-1;b<=1;++b) {
                    const double q=wet[at+a*side+b];
                    if(!std::isnan(q) && (std::isnan(v) || q<v))v=q;
                }
            out[static_cast<std::size_t>(j)*kNodes+i]=v;
        }
}
// Ordinary maps use the existing surface's layer numbers and road draper.
// No synthetic site pack, bounded array of block addresses or render-only
// ground is needed for their outskirts.
inline void FringeLook(const fringe::Cover& c,int* cls,std::uint8_t rgb[3]) noexcept {
    constexpr Class classes[]={kTree,kShrub,kGrass,kCrop,kBuilt,kBare,kWater,kAsphalt};
    *cls=classes[static_cast<unsigned>(c.material)];
    std::copy(c.rgb.begin(),c.rgb.end(),rgb);
}
inline void LayAvenue(const fringe::Avenue& a,double ox,double oz,Draper& draper) {
    Road r;
    r.width=a.width;
    r.flags=static_cast<std::uint8_t>(a.main ? kLine : 0);
    for(double t:{a.lo,a.hi}) {
        const double x=(a.alongX ? t : a.axis)-ox,z=(a.alongX ? a.axis : t)-oz;
        // The maximum span is one intersection past either end of the
        // block. Dashes are placed before clipping along the block edge.
        r.pts.push_back({static_cast<std::int16_t>(std::floor(x/kRoadUnit+.5)),
                         static_cast<std::int16_t>(std::floor(z/kRoadUnit+.5))});
    }
    LayRoad(r,draper);
}
inline void FarLook(const Surface* s,double wx,double wz,int cell,int* cls,std::uint8_t rgb[3],
                    const site::SiteTerrain* data=nullptr,bool allowIO=false) noexcept;
// The real colour atlas stops at its edge, the elevation data continues.
// Keep a neutral land material in the latter and identify sea using the
// unedited height. A crater inland does not reclassify a site as ocean.
inline void ElevationLook(double ground,int* cls,std::uint8_t rgb[3]) noexcept {
    const bool wet=ground<=0.;
    *cls=wet ? kWater : kGrass;
    rgb[0]=wet ? 52 : 110;rgb[1]=wet ? 84 : 113;rgb[2]=wet ? 98 : 89;
}
inline bool InAtlas(double x,double z) noexcept {
    return std::fabs(x)<=kFarHalf && std::fabs(z)<=kFarHalf;
}
inline const site::SiteTerrain* WorldData(const GroundState& ground) noexcept {
    const auto* p=ground.BaseTerrain().get();
    if(const auto* covered=dynamic_cast<const SurfaceTerrain*>(p))return covered->Site();
    return dynamic_cast<const site::SiteTerrain*>(p);
}
// Beyond the authored ESA/OSM atlas, retain the actual NASA colour.
// These are coarse visual material estimates, never buildings or roads.
// The signed ETOPO bed survives decoding so a zero-height coastal plain
// does not become an ocean just because the pack rounds to 4 m steps.
inline int EarthMaterial(const std::uint8_t rgb[3],double ground,std::int64_t signedBed) noexcept {
    const int r=rgb[0],g=rgb[1],b=rgb[2];
    const int low=(std::min)({r,g,b}),high=(std::max)({r,g,b});
    if(ground<=0. && (b>r+6 && (b+6>=g || g>r+15)))return kWater;
    if(ground<=0. && signedBed<0 && (b>=r || high<35))return kWater;
    if(low>=160 && high-low<=45)return kSnow;
    if(g>r+7 && g>b+8)return g<85 ? kTree : kShrub;
    if(r>g+10 && g>=b+8)return kBare;
    if(ground>3000. && high-low<24)return kBare;
    return kGrass;
}
inline void WorldLook(const site::SiteTerrain* data,const Surface* cover,double x,double z,double ground,
                      int* cls,std::uint8_t rgb[3],bool allowIO) noexcept {
    ElevationLook(ground,cls,rgb);
    if(!data || !data->earth)return;
    double lat=0,lon=0;
    if(!data->Geo(x,z,lat,lon))return;
    // ETOPO retains negative bathymetry, GLO also measures exposed
    // land below sea level. A signed coarse bed alone cannot flood
    // the latter. Explicit water classes and blue imagery still win.
    const bool depression=ground<0. && data->BelowSea(x,z,lat,lon,allowIO);
    if(depression)ElevationLook(1.,cls,rgb);
    if(!data->imagery) {
        if(data->local)LocalLook(*data->local,x,z,cls);
        return;
    }
    const bool global=data->imagery->Sample(lat,lon,rgb,allowIO);
    int measured=-1;
    const bool precise=data->details && data->details->Paint(*data->earth,*data->imagery,data->e0-x,data->n0+z,
                                                            lat,lon,rgb,allowIO,&measured,data->LocalSheet(x,z));
    if(measured<0)measured=data->imagery->WorldClass(lat,lon,allowIO);
    if(!global && !precise && measured<0) {
        if(data->local)LocalLook(*data->local,x,z,cls);
        return;
    }
    std::int64_t bed=0;
    if(measured<0 && ground<=0. && !depression && !data->earth->Sample(lat,lon,bed,true)){ElevationLook(ground,cls,rgb);return;}
    *cls=measured>=0 && measured<kClasses ? measured : EarthMaterial(rgb,ground,bed);
    if(data->local)LocalLook(*data->local,x,z,cls);
    if(!cover)return;
    const double outside=(std::max)(std::abs(x),std::abs(z))-kFarHalf;
    if(outside>=2048.)return;
    int oldClass=kGrass;
    std::uint8_t old[3]{};
    FarLook(cover,x,z,kFarNode,&oldClass,old);
    const double weight=double(site::FeatherWeight(std::int64_t(outside),2048))/65536.;
    for(int k=0;k<3;++k)rgb[k]=Blend(old[k],rgb[k],weight);
    if(weight<.5 && measured<0 && oldClass!=kWater && *cls!=kWater)*cls=oldClass;
}
// Wind and collision-related material requests use only already decoded
// pixels. They must not wait for a worker to read/decode another JPEG.
inline void WorldLook(const GroundState& ed,const Surface* cover,double x,double z,double ground,
                      int* cls,std::uint8_t rgb[3]) noexcept {
    WorldLook(WorldData(ed),cover,x,z,ground,cls,rgb,false);
}
// The near block's splat, water and roads over its built ground. Both
// optional inputs null: the procedural range. A real site takes precedence.
inline void Dress(const GroundState& ed,const Surface* s,const BlockKey& k,double originY,const BlockBuild& b,Dressing& out,
                  const fringe::Landscape* land=nullptr,const BlockScratch* work=nullptr) {
    if(s || (land && !land->Valid()))land=nullptr;
    originY+=b.heightShift;
    const Cover* c=s ? s->At(k) : nullptr;
    site::EarthImage::DecodeBatch imageryBatch;
    const auto* siteData=WorldData(ed);
    const bool siteWithoutAtlas=!s && siteData;
    const bool coastal=land && land->Data().kind==fringe::Kind::Coast;
    std::vector<std::uint8_t> wetMask;
    if(coastal)wetMask.resize(static_cast<std::size_t>(kNodes)*kNodes);
    const double ox=BlockOriginX(k),oz=BlockOriginZ(k);
    const bool dug=ed.MayHaveEdits(k);
    out.cells=kSplatCells;out.cell=kNode;
    std::vector<Corner> corners(static_cast<std::size_t>(kNodes)*kNodes);
    for(int j=0;j<kNodes;++j)
        for(int i=0;i<kNodes;++i) {
            const double x=ox+i*kNode,z=oz+j*kNode;
            int cls=kGrass;
            std::uint8_t rgb[3];
            const int gi=std::min(i*2,kCells-1),gj=std::min(j*2,kCells-1),leaf=(gj/kLeafCells)*kLeavesPerSide+gi/kLeafCells;
            const terraindig::Vertex& v=b.verts[static_cast<std::size_t>(leaf)*kLeafVerts+static_cast<std::size_t>(j*2-(gj/kLeafCells)*kLeafCells)*kLeafSide+(i*2-(gi/kLeafCells)*kLeafCells)];
            if(c){cls=c->cls[static_cast<std::size_t>(j)*kNodes+i];TintAt(*c,i*kNode,j*kNode,rgb);}
            else if(land) {
                const auto cover=land->Paint(x,z,double(v.p[1])+originY+kBodyY);
                FringeLook(cover,&cls,rgb);
                if(coastal)wetMask[static_cast<std::size_t>(j)*kNodes+i]=cover.water ? 1 : 0;
            } else if(s && InAtlas(x,z))FarLook(s,x,z,kFarNode,&cls,rgb,siteData,true);
            else if(s || siteWithoutAtlas)WorldLook(siteData,s,x,z,ed.Base(x,z),&cls,rgb,true);
            else RangeLook(x,z,&cls,rgb);
            const double ny=v.n[1],slope=ny>0.0 ? std::sqrt(std::max(0.0,1.0-ny*ny))/ny : 10.0;
            // an edge's node reads the crater of either block: Dig looks the point's own block up, whose events reach it
            const double depth=work ? (work->depths.empty() ? 0. :
                work->depths[static_cast<std::size_t>(j*2+1)*(kSamples+2)+(i*2+1)]) :
                (dug || i==kNodes-1 || j==kNodes-1 ? ed.Dig(x,z) : 0.0);
            corners[static_cast<std::size_t>(j)*kNodes+i]=Look(cls,rgb,depth,slope);
        }
    Splat(corners,out.cells,out.splat,out.mixed);
    if(!c && !land && !siteData)return;
    Draper draper(b.verts,out);
    const auto* wetSurface=s;
    const auto* layer=c;
    if(!c && !land && siteData) {
        GeographicRoads(*siteData,k,draper);
        wetSurface=siteData->local.get();
        if(!wetSurface || !(layer=wetSurface->At(k)))return;
    }
    if(layer)for(const Road& r:layer->roads)LayRoad(r,draper);
    if(land)for(const auto& a:land->Roads(k))LayAvenue(a,ox,oz,draper);
    if(!layer && !coastal)return;
    std::vector<double> level;
    if(layer)WaterLevel(ed,*wetSurface,k,level);
    else level.assign(wetMask.size(),land->Sea());
    const auto& depth=layer ? layer->depth : wetMask;
    constexpr int per=kLeafCells/2;
    for(int leaf=0;leaf<kLeaves;++leaf) {
        const int lc=leaf%kLeavesPerSide,lr=leaf/kLeavesPerSide;
        LeafMesh& m=out.leaf[leaf];
        int at[(per+1)*(per+1)];
        std::fill(std::begin(at),std::end(at),-1);
        const auto node=[&](int i,int j) {
            int& n=at[j*(per+1)+i];
            if(n<0) {
                terraindig::Vertex v;
                const int gi=lc*per+i,gj=lr*per+j;
                v.p[0]=static_cast<float>(gi*kNode);v.p[2]=static_cast<float>(gj*kNode);
                v.p[1]=static_cast<float>(level[static_cast<std::size_t>(gj)*kNodes+gi]-originY-kBodyY);
                v.n[0]=0;v.n[1]=1;v.n[2]=0;
                n=static_cast<int>(kLeafVerts+m.verts.size());
                m.verts.push_back(v);
            }
            return static_cast<std::uint16_t>(n);
        };
        for(int j=0;j<per;++j)
            for(int i=0;i<per;++i) {
                const auto wet=[&](int a,int d) { return depth[static_cast<std::size_t>(lr*per+j+d)*kNodes+lc*per+i+a]>0; };
                if(!wet(0,0) && !wet(1,0) && !wet(0,1) && !wet(1,1))continue;
                if(land && land->Native(ox+(lc*per+i+.5)*kNode,oz+(lr*per+j+.5)*kNode))continue;
                if(m.verts.size()+kLeafVerts+4>65535){++out.dropped;continue;}
                const std::uint16_t a=node(i,j),b1=node(i+1,j),c1=node(i,j+1),d=node(i+1,j+1);
                for(const std::uint16_t n:{a,b1,c1,d,c1,b1})m.index[kMeshSplat].push_back(n);
            }
    }
}
// The leaves' boxes over their own meshes too.
inline void Cover3(BlockBuild& b,const Dressing& d) noexcept {
    for(int k=0;k<kLeaves;++k)
        for(const terraindig::Vertex& v:d.leaf[k].verts){b.lo[k]=std::min(b.lo[k],v.p[1]);b.hi[k]=std::max(b.hi[k],v.p[1]);}
}

// ---------------------------------------------------------------------------------------------------- the far ground
// Five of the pool's pieces, drawn by the near camera (the far camera's pass draws no FMB: docs/re/streamworld-re.md section 13):
// four of 8192 m on 32 m cells round the player, one of 32768 m on 128 m cells. A tile's leaf is hidden where finer ground
// lies over it: a 32 m tile's leaf is one near block, the 128 m tile's leaf 4 x 4 of the 32 m tiles' leaves.
constexpr int kFarTiles=5,kFarMid=4;
constexpr double kFarSnap=4096.0;                // the set's centre moves in these steps
struct FarTile {
    std::int32_t x=0,z=0;                        // its corner, blocks
    std::int32_t cell=32;                        // m
    double Side() const noexcept { return static_cast<double>(cell)*kCells; }
    int LeafBlocks() const noexcept { return cell*kLeafCells/static_cast<int>(kBlock); }   // blocks a leaf's side
    bool operator==(const FarTile& o) const noexcept { return x==o.x && z==o.z && cell==o.cell; }
    bool operator!=(const FarTile& o) const noexcept { return !(*this==o); }
    BlockKey Leaf(int k) const noexcept { const int n=LeafBlocks();return {x+(k%kLeavesPerSide)*n,z+(k/kLeavesPerSide)*n}; }   // its first block
};
// Tile n round a player at world (px, pz): 0..3 the 32 m ones, 4 the 128 m one.
inline FarTile FarAt(int n,double px,double pz) noexcept {
    const auto snap=[](double v) { return static_cast<std::int32_t>(std::floor(v/kFarSnap+0.5)*(kFarSnap/kBlock)); };
    const std::int32_t cx=snap(px),cz=snap(pz);
    FarTile t;
    if(n<kFarMid){t.cell=32;t.x=cx-8+8*(n&1);t.z=cz-8+8*(n>>1);}
    else {t.cell=128;t.x=cx-16;t.z=cz-16;}
    return t;
}
// The dig a coarse vertex shows: the deepest its half cell reaches, craters under half a cell across left out (a few pixels).
inline double FarDig(const GroundState& ed,double wx,double wz,double cell) noexcept {
    double sum=0,mouth=0,bank=0;
    ed.Near(wx,wz,cell*.5,[&](const Event& e) {
        if(e.radius<cell*0.5)return;
        const double dx=wx-e.x,dz=wz-e.z;
        if(std::fabs(dx)>e.radius+.5*cell || std::fabs(dz)>e.radius+.5*cell)return;
        const double d=std::max(0.0,std::sqrt(dx*dx+dz*dz)-cell*0.5)/e.radius;
        if(!(d<1.0))return;
        const double add=e.depth*static_cast<double>(terraindig::Falloff(static_cast<float>(d)));
        if(e.shape&kRidge)bank=(std::max)(bank,RidgeHeight(add));
        else if(e.shape&kOpening)mouth=(std::max)(mouth,add);
        else sum+=add;
    });
    sum+=mouth;
    return !sum && bank>0 ? -bank : sum;
}
inline bool FarTouched(const FarTile& t,const Event& e) noexcept {
    const double x0=t.x*kBlock,z0=t.z*kBlock,s=t.Side(),r=e.radius+2.0*t.cell;
    return e.radius>=t.cell*0.5 && e.x+r>x0 && e.x-r<x0+s && e.z+r>z0 && e.z-r<z0+s;
}
inline void FarLook(const Surface* s,double wx,double wz,int cell,int* cls,std::uint8_t rgb[3],
                    const site::SiteTerrain* data,bool allowIO) noexcept {
    *cls=kGrass;
    if(!s){int c;RangeLook(wx,wz,&c,rgb);return;}
    const bool mapped=data && data->imagery && data->imagery->HasWorldCover();
    if(cell<kFarNode || mapped)
        if(const Cover* c=s->At(BlockOf(wx,wz))) {
            const BlockKey k=BlockOf(wx,wz);
            const double x=wx-BlockOriginX(k),z=wz-BlockOriginZ(k);
            TintAt(*c,x,z,rgb);
            const auto nearKind=c->cls[static_cast<std::size_t>(z/kNode)*kNodes+static_cast<std::size_t>(x/kNode)];
            if(mapped || nearKind==kWater)*cls=nearKind;
            return;
        }
    const int i=std::clamp(static_cast<int>(std::floor((wx+kFarHalf)/kFarNode+0.5)),0,kFarNodes-1);
    const int j=std::clamp(static_cast<int>(std::floor((wz+kFarHalf)/kFarNode+0.5)),0,kFarNodes-1);
    const std::size_t at=static_cast<std::size_t>(j)*kFarNodes+i;
    std::memcpy(rgb,s->farRgb.data()+3*at,3);
    if(s->farWater[at]){*cls=kWater;return;}
    // The EDWS outer grid stores only water and colour. Fill its
    // remaining land classes from the native geographic cover atlas.
    double lat=0,lon=0;
    if(mapped && data->Geo(wx,wz,lat,lon)) {
        const int kind=data->imagery->WorldClass(lat,lon,allowIO);
        if(kind>=0 && kind<kClasses)*cls=kind;
    }
}
// The tile's ground: BlockBuild's vertices on the tile's cells (heights not quantised: it has no collision; the water's own
// surface where there is water), its splat a record a cell, and a skirt round every leaf (kMeshSplat: a cell's depth down,
// both ways round), so finer ground beside it shows no gap.
inline void BuildFar(const GroundState& ed,const Surface* s,const FarTile& t,double originY,BlockBuild& b,Dressing& out,
                     const fringe::Landscape* land=nullptr) {
    if(s || (land && !land->Valid()))land=nullptr;
    b.heightShift=0.;
    site::EarthImage::DecodeBatch imageryBatch;
    const auto* siteData=WorldData(ed);
    const bool siteWithoutAtlas=!s && siteData;
    const double ox=t.x*kBlock,oz=t.z*kBlock,cell=t.cell;
    constexpr int ring=kSamples+2;
    std::vector<double> h(static_cast<std::size_t>(ring)*ring),dug(h.size());
    std::vector<int> cls(h.size());
    std::vector<std::uint8_t> rgb(h.size()*3);
    for(int j=0;j<ring;++j)
        for(int i=0;i<ring;++i) {
            const std::size_t at=static_cast<std::size_t>(j)*ring+i;
            const double x=ox+(i-1)*cell,z=oz+(j-1)*cell;
            dug[at]=FarDig(ed,x,z,cell);
            if(land) {
                const double bed=land->DeckFor(x,z,cell)-dug[at];
                const auto c=land->Paint(x,z,bed);
                h[at]=(c.water ? land->Sea() : bed)-originY-kBodyY;
                FringeLook(c,&cls[at],&rgb[3*at]);
            } else {
                const double ground=ed.Base(x,z);
                h[at]=ground+(s ? s->Depth(x,z) : 0.0)-dug[at]-originY-kBodyY;
                if(siteWithoutAtlas || (s && !InAtlas(x,z))) {
                    WorldLook(siteData,s,x,z,ground,&cls[at],&rgb[3*at],true);
                    // EDWS may describe a high lake or reservoir. Its
                    // unedited water surface is at the DEM, not sea level.
                    if(cls[at]==kWater)h[at]=ground+(siteData && siteData->local ? siteData->local->Depth(x,z) : 0.)-originY-kBodyY;
                } else FarLook(s,x,z,t.cell,&cls[at],&rgb[3*at],siteData,true);
            }
        }
    b.key=BlockKey{t.x,t.z};
    b.q.clear();
    b.verts.resize(static_cast<std::size_t>(kLeaves)*kLeafVerts);
    out.cells=kFarSplatCells;out.cell=cell;
    std::vector<Corner> corners(static_cast<std::size_t>(kSamples)*kSamples);
    const auto slope=[&](std::size_t at,double* dx,double* dz) {
        *dx=(h[at+1]-h[at-1])/(2.0*cell);*dz=(h[at+ring]-h[at-ring])/(2.0*cell);
    };
    for(int j=0;j<kSamples;++j)
        for(int i=0;i<kSamples;++i) {
            const std::size_t at=static_cast<std::size_t>(j+1)*ring+i+1;
            Corner k=Look(cls[at],&rgb[3*at],dug[at],0.0);
            if(!siteData && k.cls!=kWater && k.cls!=kGrass)k.cls=kGrass;
            corners[static_cast<std::size_t>(j)*kSamples+i]=k;
        }
    Splat(corners,out.cells,out.splat,out.mixed);
    for(int leaf=0;leaf<kLeaves;++leaf) {
        const int lc=leaf%kLeavesPerSide,lr=leaf/kLeavesPerSide;
        float lo=std::numeric_limits<float>::infinity(),hi=-lo;
        terraindig::Vertex* v=b.verts.data()+static_cast<std::size_t>(leaf)*kLeafVerts;
        for(int r=0;r<kLeafSide;++r)
            for(int c=0;c<kLeafSide;++c,++v) {
                const int i=lc*kLeafCells+c,j=lr*kLeafCells+r;
                const std::size_t at=static_cast<std::size_t>(j+1)*ring+i+1;
                double dx,dz;
                slope(at,&dx,&dz);
                const double len=std::sqrt(dx*dx+1.0+dz*dz);
                v->p[0]=static_cast<float>(i*cell);v->p[1]=static_cast<float>(h[at]);v->p[2]=static_cast<float>(j*cell);
                v->n[0]=static_cast<float>(-dx/len);v->n[1]=static_cast<float>(1.0/len);v->n[2]=static_cast<float>(-dz/len);
                lo=std::min(lo,v->p[1]);hi=std::max(hi,v->p[1]);
            }
        LeafMesh& m=out.leaf[leaf];
        const terraindig::Vertex* g=b.verts.data()+static_cast<std::size_t>(leaf)*kLeafVerts;
        const int last=kLeafSide-1;
        for(int e=0;e<4;++e) {
            const auto on=[&](int n) { return e==0 ? n : e==1 ? last*kLeafSide+n : e==2 ? n*kLeafSide : n*kLeafSide+last; };
            const auto first=static_cast<int>(kLeafVerts+m.verts.size());
            for(int n=0;n<kLeafSide;++n){terraindig::Vertex q=g[on(n)];q.p[1]-=static_cast<float>(cell);m.verts.push_back(q);}
            for(int n=0;n<last;++n) {
                const int a=on(n),c=on(n+1),d=first+n,f=first+n+1;
                for(const int w:{a,c,d,f,d,c,a,d,c,f,c,d})m.index[kMeshSplat].push_back(static_cast<std::uint16_t>(w));
            }
        }
        b.lo[leaf]=lo-static_cast<float>(cell);b.hi[leaf]=hi;
    }
}
}  // namespace crew::streamworld::surface
