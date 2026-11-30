// Terrain destruction, the pure part (src/terrain_destruct.cpp drives it in the game; tests/terrain_destruct_test.cpp
// checks it offline). No game, no Windows: everything a crater is made of is a function of the map's data (the
// installed FMB / DESTRUCT / collision, the same bytes on every member of a room) and of the dig events in their order,
// so a room that applies the same events in the same order gets the same ground on every machine.
//  - DESTRUCT (docs/destruct-format.md, tools/make_destruct_data.py): Parse checks magic / version / every section's
//    bounds / the FNV-1a 64 of every byte but the hash's own (FileHash); NoDig: outside the dig rectangle (the boundary ring, nothing else);
//    HardFootprint: inside a building's footprint box (it digs as hardness 3); Hardness: 0..3 of a piece's layer (out
//    of range: 3, the hardest); GroundGap: how far one instance of a piece's ground compound lies over the underlay
//    field (+inf: unknown), the runtime hands an instance to the field only when it lies on it (kGapMost).
//  - A blast (Blast, in the piece's model space) digs CentreDepth = scale x radius x min(1, damage / damageRef) /
//    (1 + hardness) at its centre, Falloff((distance from the centre to the ground point) / radius) around it; each
//    grid point's total is capped at kMaxDepth (1 m) and a no-dig point never moves (Dig).
//  - The dig grid is the ground underlay's height field grid (A3v2, pylib/map_underlay.py: model x = x0 + i sx,
//    z = z0 + j sz), so the collision's samples and the render's subdivision use the same points: Rebuild cuts every
//    render triangle that touches a dug grid point by the grid's lines and one diagonal per quad (kFold), sinks each
//    new vertex by the depth interpolated on that grid triangle, and recomputes the normals of the new vertices. A
//    triangle away from every dug point keeps its indices and vertices as they were.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <unordered_map>
#include <vector>

namespace terraindig {
constexpr float kMaxDepth=1.0f;   // m a ground point sinks at most, all blasts summed
constexpr std::uint32_t kMaxVertices=65535;   // u16 indices: a leaf's vertex buffer at most

// ---------------------------------------------------------------------------------------------------- DESTRUCT
constexpr char kMagic[4]={'D','S','T','R'};
constexpr std::uint32_t kVersion=3;   // 3: the hash covers the whole file but itself (2: [0x60, end) alone)
constexpr std::size_t kHeader=0x60;
constexpr std::size_t kHashAt=0x10;   // u64, the FNV-1a 64 of [0, 0x10) then [0x18, end)
struct Piece { std::uint32_t nameOff,firstLeaf,leafCount,hardFirst,hardCount,firstGap; float lo[3],hi[3]; };
struct Instance { std::uint32_t piece,record; float pos[3],rot[3],wlo[3],whi[3]; std::uint32_t flags,zero; };
struct Leaf { std::uint32_t chunk,verts; float lo[3],hi[3]; };
struct Box { float cx,cz,hx,hz,c,s; std::uint32_t record; std::uint16_t category,kind; };
struct Hard { std::uint16_t slice; std::uint8_t hardness,source; };
static_assert(sizeof(Piece)==0x30 && sizeof(Instance)==0x40 && sizeof(Leaf)==0x20 && sizeof(Box)==0x20 && sizeof(Hard)==4,
              "DESTRUCT records");
constexpr std::uint32_t kInstanceTilted=1;   // Instance::flags bit 0: x / z tilt (its world box is a bounding sphere's)
constexpr std::uint32_t kNoGaps=0xFFFFFFFFu;  // Piece::firstGap: the piece has no ground gap list
constexpr float kGapMost=0.15f;   // m an instance of the ground compound may lie over the field and still be turned off

struct Destruct {
    std::uint64_t hash=0;
    std::uint32_t kind=0;
    float dig[4]={};   // min x, min z, max x, max z (all zero: nothing on the map may be dug)
    std::vector<Piece> pieces;
    std::vector<Instance> instances;
    std::vector<Leaf> leaves;
    std::vector<Box> boxes;
    std::vector<Hard> hard;
    std::vector<char> strings;
    std::vector<std::uint32_t> gaps;   // per piece at firstGap: lists; list: count, then count f32 bit patterns
};
enum class Load : std::uint8_t { ok, size, magic, version, range, hash };
inline const char* LoadName(Load l) noexcept {
    switch(l){case Load::ok:return "ok";case Load::size:return "too short";case Load::magic:return "not DSTR";
              case Load::version:return "other version";case Load::range:return "a section out of the file";
              case Load::hash:return "hash mismatch";}
    return "?";
}

inline std::uint64_t Fnv1a64(const unsigned char* p,std::size_t n,std::uint64_t h=0xCBF29CE484222325ull) noexcept {
    for(std::size_t i=0;i<n;++i)h=(h^p[i])*0x100000001B3ull;
    return h;
}
// A DESTRUCT's hash: every byte of the file (header, dig rectangle, kind, flags, section table, payload) but the hash's
// own 8 (n >= kHeader).
inline std::uint64_t FileHash(const unsigned char* p,std::size_t n) noexcept {
    return Fnv1a64(p+kHashAt+8,n-kHashAt-8,Fnv1a64(p,kHashAt));
}

template<class T>
bool Section(const unsigned char* p,std::size_t n,std::size_t at,std::vector<T>& out) noexcept {
    std::uint32_t count=0,offset=0;
    std::memcpy(&count,p+at,4);std::memcpy(&offset,p+at+4,4);
    const std::uint64_t end=static_cast<std::uint64_t>(offset)+static_cast<std::uint64_t>(count)*sizeof(T);
    if(count && (offset<kHeader || end>n))return false;
    out.resize(count);
    if(count)std::memcpy(out.data(),p+offset,static_cast<std::size_t>(count)*sizeof(T));
    return true;
}

inline Load Parse(const unsigned char* p,std::size_t n,Destruct& out) {
    out=Destruct{};
    if(!p || n<kHeader)return Load::size;
    if(std::memcmp(p,kMagic,4)!=0)return Load::magic;
    std::uint32_t version=0;std::memcpy(&version,p+4,4);
    if(version!=kVersion)return Load::version;
    std::memcpy(&out.kind,p+8,4);
    std::memcpy(&out.hash,p+kHashAt,8);
    std::memcpy(out.dig,p+0x18,16);
    if(!Section(p,n,0x28,out.pieces) || !Section(p,n,0x30,out.instances) || !Section(p,n,0x38,out.leaves) ||
       !Section(p,n,0x40,out.boxes) || !Section(p,n,0x48,out.hard) || !Section(p,n,0x50,out.strings) ||
       !Section(p,n,0x58,out.gaps))
        return Load::range;
    for(const Piece& c:out.pieces) {
        if(c.nameOff>=out.strings.size() || static_cast<std::uint64_t>(c.firstLeaf)+c.leafCount>out.leaves.size() ||
           static_cast<std::uint64_t>(c.hardFirst)+c.hardCount>out.hard.size())return Load::range;
        if(c.firstGap==kNoGaps)continue;
        if(c.firstGap>=out.gaps.size())return Load::range;
        std::uint64_t at=static_cast<std::uint64_t>(c.firstGap)+1;
        for(std::uint32_t k=0;k<out.gaps[c.firstGap];++k) {
            if(at>=out.gaps.size())return Load::range;
            at+=1+static_cast<std::uint64_t>(out.gaps[at]);
            if(at>out.gaps.size())return Load::range;
        }
    }
    for(const Instance& i:out.instances)if(i.piece>=out.pieces.size())return Load::range;
    if(FileHash(p,n)!=out.hash)return Load::hash;
    return Load::ok;
}

// A piece's name (lower case, no extension), "" when it runs off the strings.
inline const char* PieceName(const Destruct& d,const Piece& c) noexcept {
    if(c.nameOff>=d.strings.size())return "";
    for(std::size_t i=c.nameOff;i<d.strings.size();++i)if(d.strings[i]==0)return d.strings.data()+c.nameOff;
    return "";
}

inline bool InBox(const Box& b,float x,float z) noexcept {
    const float dx=x-b.cx,dz=z-b.cz;
    const float u=dx*b.c-dz*b.s,v=dx*b.s+dz*b.c;
    return std::fabs(u)<=b.hx && std::fabs(v)<=b.hz;
}
// World (x, z) that must not be dug: outside the dig rectangle, the map's boundary ring (an all-zero one keeps the
// whole map). A building's footprint digs (HardFootprint).
inline bool NoDig(const Destruct& d,float x,float z) noexcept {
    if(!(d.dig[2]>d.dig[0]) || !(d.dig[3]>d.dig[1]))return true;
    return !(x>=d.dig[0] && x<=d.dig[2] && z>=d.dig[1] && z<=d.dig[3]);
}
// World (x, z) under a building's footprint: the ground there digs as hardness 3 whatever its layer.
inline bool HardFootprint(const Destruct& d,float x,float z) noexcept {
    for(const Box& b:d.boxes)if(InBox(b,x,z))return true;
    return false;
}
// The gap (m) instance `index` of the piece's ground compound of `count` instances lies over the underlay field;
// +inf when the data has no such compound (no list of that count) or no such index.
inline float GroundGap(const Destruct& d,std::uint32_t piece,std::uint32_t count,std::uint32_t index) noexcept {
    if(piece>=d.pieces.size() || d.pieces[piece].firstGap==kNoGaps)return INFINITY;
    std::size_t at=d.pieces[piece].firstGap;
    const std::uint32_t lists=d.gaps[at++];
    for(std::uint32_t k=0;k<lists;++k) {
        const std::uint32_t n=d.gaps[at];
        if(n==count) {
            if(index>=n)return INFINITY;
            float g;std::memcpy(&g,&d.gaps[at+1+index],4);
            return g;
        }
        at+=1+static_cast<std::size_t>(n);
    }
    return INFINITY;
}
// 0..3 of the piece's FMB layer `layer` (its index in the FMB's layer table); 3 for anything out of range.
inline int Hardness(const Destruct& d,std::uint32_t piece,std::uint32_t layer) noexcept {
    if(piece>=d.pieces.size())return 3;
    const Piece& c=d.pieces[piece];
    if(layer>=c.hardCount)return 3;
    const int h=d.hard[c.hardFirst+layer].hardness;
    return h>3 ? 3 : h;
}

// The layer that weighs most in one 1 m splat record (FMB mesh, docs/fmb-format.md: four 16-byte groups at +0x10..+0x4F,
// the RGBA8 weights of the cell's four corners per slot), through the mesh's layer map (16 bytes: the global layer of
// each slot, 0xFF unused). 0xFF when no slot has weight. Ties go to the lower slot.
inline std::uint8_t DominantLayer(const unsigned char* record,const unsigned char* layerMap,std::uint32_t layerMapCount) noexcept {
    unsigned sum[16]={};
    for(int corner=0;corner<4;++corner)
        for(int s=0;s<16;++s)sum[s]+=record[0x10+corner*16+s];
    int best=-1;unsigned most=0;
    const int slots=layerMapCount ? 16 : 0;
    for(int s=0;s<slots;++s)
        if(sum[s]>most && layerMap[s]!=0xFF){most=sum[s];best=s;}
    return best<0 ? std::uint8_t{0xFF} : layerMap[best];
}

// ---------------------------------------------------------------------------------------------------- the crater
struct Params {
    float scale=0.08f;        // m of depth at the centre per m of blast radius, at full damage on the softest ground
    float damageRef=1000.0f;  // damage that digs the full depth (less digs in proportion)
    float minRadius=0.5f;     // a blast smaller than this digs nothing (a bullet's splash)
};
struct Blast { float centre[3]; float radius,damage; };   // in the piece's model space

inline float CentreDepth(const Blast& b,const Params& p,int hardness) noexcept {
    if(!(b.radius>=p.minRadius) || !std::isfinite(b.radius) || !(b.damage>0.0f) || !(p.damageRef>0.0f))return 0.0f;
    const float power=std::min(1.0f,b.damage/p.damageRef);
    const int h=hardness<0 ? 0 : hardness>3 ? 3 : hardness;
    return std::min(kMaxDepth,p.scale*b.radius*power/(1.0f+static_cast<float>(h)));
}
// (1 - t^2)^2 inside the radius: 1 at the centre, flat at the rim.
inline float Falloff(float t) noexcept {
    if(!(t<1.0f))return 0.0f;
    const float u=1.0f-t*t;
    return u*u;
}

// The dig grid: model x = x0 + i sx, z = z0 + j sz, i in [0, nx), j in [0, nz).
struct Grid { float x0=0,z0=0,sx=1,sz=1; std::int32_t nx=0,nz=0; };
inline std::uint32_t Key(std::int32_t i,std::int32_t j) noexcept {
    return (static_cast<std::uint32_t>(j)<<16)|static_cast<std::uint32_t>(i&0xFFFF);
}
inline bool InGrid(const Grid& g,std::int32_t i,std::int32_t j) noexcept { return i>=0 && j>=0 && i<g.nx && j<g.nz && g.nx<=0x10000 && g.nz<=0x10000; }

// Every point's depth so far (m, > 0), keyed by Key(i, j).
using Depths=std::unordered_map<std::uint32_t,float>;
inline float DepthOf(const Depths& d,std::int32_t i,std::int32_t j) noexcept {
    const auto it=d.find(Key(i,j));
    return it==d.end() ? 0.0f : it->second;
}

struct Changed { std::int32_t i0=0,j0=0,i1=-1,j1=-1; int points=0; float deepest=0.0f; };

// One blast on the grid. `ground(x, z, &y)`: the ground's height at a model point (false: no ground there);
// `noDig(x, z)`: a model point that must not move. The depth added at a point is centre x Falloff(distance / radius)
// (distance from the blast centre to the point on the ground, before this blast), the total capped at kMaxDepth.
// Points are visited in (j, i) order, so the result depends on nothing but the inputs.
template<class Ground,class NoDigFn>
Changed Dig(Depths& depths,const Grid& g,const Blast& b,float centreDepth,Ground ground,NoDigFn noDig) {
    Changed c{};
    if(!(centreDepth>0.0f) || !(b.radius>0.0f) || g.nx<=0 || g.nz<=0)return c;
    const std::int32_t i0=std::max<std::int32_t>(0,static_cast<std::int32_t>(std::ceil((b.centre[0]-b.radius-g.x0)/g.sx)));
    const std::int32_t i1=std::min<std::int32_t>(g.nx-1,static_cast<std::int32_t>(std::floor((b.centre[0]+b.radius-g.x0)/g.sx)));
    const std::int32_t j0=std::max<std::int32_t>(0,static_cast<std::int32_t>(std::ceil((b.centre[2]-b.radius-g.z0)/g.sz)));
    const std::int32_t j1=std::min<std::int32_t>(g.nz-1,static_cast<std::int32_t>(std::floor((b.centre[2]+b.radius-g.z0)/g.sz)));
    for(std::int32_t j=j0;j<=j1;++j)
        for(std::int32_t i=i0;i<=i1;++i) {
            const float x=g.x0+static_cast<float>(i)*g.sx,z=g.z0+static_cast<float>(j)*g.sz;
            float y=0.0f;
            if(!ground(x,z,&y) || noDig(x,z))continue;
            const float before=DepthOf(depths,i,j);
            const float dx=x-b.centre[0],dy=(y-before)-b.centre[1],dz=z-b.centre[2];
            const float add=centreDepth*Falloff(std::sqrt(dx*dx+dy*dy+dz*dz)/b.radius);
            if(!(add>0.0f))continue;
            const float after=std::min(kMaxDepth,before+add);
            if(!(after>before))continue;
            depths[Key(i,j)]=after;
            if(c.points==0){c.i0=c.i1=i;c.j0=c.j1=j;}
            c.i0=std::min(c.i0,i);c.i1=std::max(c.i1,i);c.j0=std::min(c.j0,j);c.j1=std::max(c.j1,j);
            ++c.points;
            c.deepest=std::max(c.deepest,after);
        }
    return c;
}

// The grid state's digest, independent of the map's iteration order: what two machines compare.
inline std::uint64_t DepthsHash(const Depths& d) {
    std::vector<std::pair<std::uint32_t,float>> v(d.begin(),d.end());
    std::sort(v.begin(),v.end(),[](const auto& a,const auto& b){ return a.first<b.first; });
    std::uint64_t h=0xCBF29CE484222325ull;
    for(const auto& e:v) {
        unsigned char b[8];std::memcpy(b,&e.first,4);std::memcpy(b+4,&e.second,4);
        for(unsigned char x:b)h=(h^x)*0x100000001B3ull;
    }
    return h;
}

// A height field sample of a height: floor((h - offset) / scale) in [0, 65535] (never over the height asked).
inline std::uint16_t Quantize(float h,float scale,float offset) noexcept {
    if(!(scale>0.0f) || !std::isfinite(h))return 0;
    float q=std::floor((h-offset)/scale);
    if(q<0.0f)q=0.0f;
    if(q>65535.0f)q=65535.0f;
    std::uint32_t s=static_cast<std::uint32_t>(q);
    while(s>0 && static_cast<float>(s)*scale+offset>h)--s;
    return static_cast<std::uint16_t>(s);
}

// ---------------------------------------------------------------------------------------------------- the render mesh
struct Vertex { float p[3],n[3]; };
static_assert(sizeof(Vertex)==0x18,"FMB vertex stride");

// Which diagonal each quad of the grid is cut by: (i, j) - (i + 1, j + 1). Collision and render use the same one.
constexpr bool kFold=true;

// The ground's height at (x, z) on a triangle list, false off every triangle (the highest when several cover it).
inline bool SurfaceOn(const std::vector<Vertex>& v,const std::vector<std::uint16_t>& idx,float x,float z,float* y) noexcept {
    bool any=false;
    for(std::size_t t=0;t+2<idx.size();t+=3) {
        if(idx[t]>=v.size() || idx[t+1]>=v.size() || idx[t+2]>=v.size())continue;
        const float* a=v[idx[t]].p;const float* b=v[idx[t+1]].p;const float* c=v[idx[t+2]].p;
        const float d=(b[0]-a[0])*(c[2]-a[2])-(c[0]-a[0])*(b[2]-a[2]);
        if(std::fabs(d)<1e-12f)continue;
        const float u=((x-a[0])*(c[2]-a[2])-(c[0]-a[0])*(z-a[2]))/d;
        const float w=((b[0]-a[0])*(z-a[2])-(x-a[0])*(b[2]-a[2]))/d;
        const float e=-1e-5f;
        if(u<e || w<e || u+w>1.0f-e)continue;
        const float h=a[1]+u*(b[1]-a[1])+w*(c[1]-a[1]);
        if(!any || h>*y){*y=h;any=true;}
    }
    return any;
}

namespace detail {
struct P2 { float x,z; };
inline float Cross(const P2& o,const P2& a,const P2& b) noexcept { return (a.x-o.x)*(b.z-o.z)-(a.z-o.z)*(b.x-o.x); }
// Sutherland-Hodgman: `poly` clipped to the convex `win` (either orientation). The subject's orientation is kept.
inline void Clip(std::vector<P2>& poly,const P2* win,int nwin) {
    float area=0.0f;
    for(int k=0;k<nwin;++k)area+=Cross(win[0],win[k],win[(k+1)%nwin]);
    const float s=area>=0.0f ? 1.0f : -1.0f;
    std::vector<P2> in;
    for(int k=0;k<nwin && !poly.empty();++k) {
        const P2 a=win[k],b=win[(k+1)%nwin];
        in.swap(poly);poly.clear();
        for(std::size_t m=0;m<in.size();++m) {
            const P2 p=in[m],q=in[(m+1)%in.size()];
            const float dp=s*Cross(a,b,p),dq=s*Cross(a,b,q);
            if(dp>=0.0f)poly.push_back(p);
            if((dp>=0.0f)!=(dq>=0.0f)) {
                const float t=dp/(dp-dq);
                poly.push_back({p.x+t*(q.x-p.x),p.z+t*(q.z-p.z)});
            }
        }
    }
}
}  // namespace detail

// The leaf rebuilt over the dug points: `verts` (one vertex buffer) and its meshes' index lists. Out: `outVerts`
// starts with `verts` as they were; a triangle with no dug grid corner under its box keeps its indices; every other
// one is replaced by its pieces on the grid triangles, their vertices appended (welded by position to 1 mm) and sunk
// by the depth interpolated on the grid triangle, their normals the area-weighted normals of the new triangles.
// `toModel` is nothing (the leaf's vertices are in the piece's model space, as the grid). False: over kMaxVertices.
inline bool Rebuild(const std::vector<Vertex>& verts,const std::vector<std::vector<std::uint16_t>>& meshes,const Grid& g,
                    const Depths& depths,std::vector<Vertex>& outVerts,std::vector<std::vector<std::uint16_t>>& outMeshes) {
    using detail::P2;
    outVerts=verts;
    outMeshes.assign(meshes.size(),{});
    const std::size_t firstNew=verts.size();
    std::map<std::pair<std::int64_t,std::int64_t>,std::uint32_t> weld;
    std::vector<float> acc;   // normals of the new vertices, 3 a vertex
    auto vertexAt=[&](float x,float z,float y)->std::int64_t {
        const std::pair<std::int64_t,std::int64_t> k{std::llround(static_cast<double>(x)*1000.0),std::llround(static_cast<double>(z)*1000.0)};
        if(auto it=weld.find(k);it!=weld.end())return it->second;
        if(outVerts.size()>=kMaxVertices)return -1;
        const std::uint32_t at=static_cast<std::uint32_t>(outVerts.size());
        outVerts.push_back(Vertex{{x,y,z},{0.0f,1.0f,0.0f}});
        acc.insert(acc.end(),{0.0f,0.0f,0.0f});
        weld.emplace(k,at);
        return at;
    };
    auto dugNear=[&](std::int32_t i0,std::int32_t i1,std::int32_t j0,std::int32_t j1) {
        for(std::int32_t j=j0;j<=j1;++j)for(std::int32_t i=i0;i<=i1;++i)if(DepthOf(depths,i,j)>0.0f)return true;
        return false;
    };
    for(std::size_t m=0;m<meshes.size();++m) {
        const std::vector<std::uint16_t>& idx=meshes[m];
        std::vector<std::uint16_t>& out=outMeshes[m];
        for(std::size_t t=0;t+2<idx.size();t+=3) {
            const std::uint16_t ia=idx[t],ib=idx[t+1],ic=idx[t+2];
            if(ia>=verts.size() || ib>=verts.size() || ic>=verts.size()){out.insert(out.end(),{ia,ib,ic});continue;}
            const float* A=verts[ia].p;const float* B=verts[ib].p;const float* C=verts[ic].p;
            const float minx=std::min({A[0],B[0],C[0]}),maxx=std::max({A[0],B[0],C[0]});
            const float minz=std::min({A[2],B[2],C[2]}),maxz=std::max({A[2],B[2],C[2]});
            const std::int32_t ci0=static_cast<std::int32_t>(std::floor((minx-g.x0)/g.sx)),ci1=static_cast<std::int32_t>(std::floor((maxx-g.x0)/g.sx));
            const std::int32_t cj0=static_cast<std::int32_t>(std::floor((minz-g.z0)/g.sz)),cj1=static_cast<std::int32_t>(std::floor((maxz-g.z0)/g.sz));
            const float det=(B[0]-A[0])*(C[2]-A[2])-(C[0]-A[0])*(B[2]-A[2]);
            if(std::fabs(det)<1e-9f || !dugNear(ci0,ci1+1,cj0,cj1+1)){out.insert(out.end(),{ia,ib,ic});continue;}
            auto planeY=[&](float x,float z) {
                const float u=((x-A[0])*(C[2]-A[2])-(C[0]-A[0])*(z-A[2]))/det;
                const float w=((B[0]-A[0])*(z-A[2])-(x-A[0])*(B[2]-A[2]))/det;
                return A[1]+u*(B[1]-A[1])+w*(C[1]-A[1]);
            };
            for(std::int32_t cj=cj0;cj<=cj1;++cj)
                for(std::int32_t ci=ci0;ci<=ci1;++ci) {
                    const float x0=g.x0+static_cast<float>(ci)*g.sx,z0=g.z0+static_cast<float>(cj)*g.sz;
                    const float x1=x0+g.sx,z1=z0+g.sz;
                    // the quad's two triangles; corners (i, j) offsets with their depths
                    const float d00=DepthOf(depths,ci,cj),d10=DepthOf(depths,ci+1,cj),d01=DepthOf(depths,ci,cj+1),d11=DepthOf(depths,ci+1,cj+1);
                    struct Tri { P2 p[3]; float d[3]; };
                    const Tri tris[2]={kFold ? Tri{{{x0,z0},{x1,z0},{x1,z1}},{d00,d10,d11}} : Tri{{{x0,z0},{x1,z0},{x0,z1}},{d00,d10,d01}},
                                       kFold ? Tri{{{x0,z0},{x1,z1},{x0,z1}},{d00,d11,d01}} : Tri{{{x1,z0},{x1,z1},{x0,z1}},{d10,d11,d01}}};
                    for(const Tri& w:tris) {
                        std::vector<P2> poly={{A[0],A[2]},{B[0],B[2]},{C[0],C[2]}};
                        detail::Clip(poly,w.p,3);
                        if(poly.size()<3)continue;
                        float area=0.0f;
                        for(std::size_t k=1;k+1<poly.size();++k)area+=detail::Cross(poly[0],poly[k],poly[k+1]);
                        if(std::fabs(area)<1e-6f)continue;
                        const float wd=detail::Cross(w.p[0],w.p[1],w.p[2]);
                        std::vector<std::int64_t> ids;
                        for(const P2& q:poly) {
                            const float l1=detail::Cross(w.p[0],q,w.p[2])/wd;         // weight of p[1]
                            const float l2=detail::Cross(w.p[0],w.p[1],q)/wd;         // weight of p[2]
                            const float l0=1.0f-l1-l2;
                            const float depth=l0*w.d[0]+l1*w.d[1]+l2*w.d[2];
                            const std::int64_t id=vertexAt(q.x,q.z,planeY(q.x,q.z)-depth);
                            if(id<0)return false;
                            if(ids.empty() || ids.back()!=id)ids.push_back(id);
                        }
                        if(ids.size()>1 && ids.front()==ids.back())ids.pop_back();
                        for(std::size_t k=1;k+1<ids.size();++k) {
                            const std::int64_t a=ids[0],b=ids[k],c=ids[k+1];
                            if(a==b || b==c || a==c)continue;
                            out.insert(out.end(),{static_cast<std::uint16_t>(a),static_cast<std::uint16_t>(b),static_cast<std::uint16_t>(c)});
                            const float* pa=outVerts[static_cast<std::size_t>(a)].p;const float* pb=outVerts[static_cast<std::size_t>(b)].p;
                            const float* pc=outVerts[static_cast<std::size_t>(c)].p;
                            const float e1[3]={pb[0]-pa[0],pb[1]-pa[1],pb[2]-pa[2]},e2[3]={pc[0]-pa[0],pc[1]-pa[1],pc[2]-pa[2]};
                            float n[3]={e1[1]*e2[2]-e1[2]*e2[1],e1[2]*e2[0]-e1[0]*e2[2],e1[0]*e2[1]-e1[1]*e2[0]};
                            if(n[1]<0.0f){n[0]=-n[0];n[1]=-n[1];n[2]=-n[2];}
                            for(const std::int64_t v:{a,b,c})
                                for(int q=0;q<3;++q)acc[static_cast<std::size_t>(v-static_cast<std::int64_t>(firstNew))*3+q]+=n[q];
                        }
                    }
                }
        }
    }
    for(std::size_t v=firstNew;v<outVerts.size();++v) {
        float* n=&acc[(v-firstNew)*3];
        const float l=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
        if(l>1e-12f){outVerts[v].n[0]=n[0]/l;outVerts[v].n[1]=n[1]/l;outVerts[v].n[2]=n[2]/l;}
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------- the events
// A dig as the room shares it: which placed piece (its DESTRUCT instance), where (world), how big, how deep at its
// centre, in the host's order of that piece (terrain_destruct_net.h: the room's ledger). The depth is the host's
// (CentreDepth with its ini and the ground's hardness there), so a guest never computes it from ini values of its own:
// every machine digs the same.
struct Event {
    std::uint32_t seq=0;         // the host's running number of this piece in this mission (applied in this order)
    std::uint32_t instance=0;    // DESTRUCT instance index
    float centre[3]={};          // world
    float radius=0.0f,damage=0.0f;
    float depth=0.0f;            // m at the centre (CentreDepth), <= kMaxDepth
};
constexpr std::size_t kEventBytes=4+4+12+4+4+4;
inline void PutEvent(const Event& e,unsigned char* out) noexcept {
    std::memcpy(out,&e.seq,4);std::memcpy(out+4,&e.instance,4);std::memcpy(out+8,e.centre,12);
    std::memcpy(out+20,&e.radius,4);std::memcpy(out+24,&e.damage,4);std::memcpy(out+28,&e.depth,4);
}
inline bool GetEvent(const unsigned char* in,std::size_t n,Event& e) noexcept {
    if(n<kEventBytes)return false;
    std::memcpy(&e.seq,in,4);std::memcpy(&e.instance,in+4,4);std::memcpy(e.centre,in+8,12);
    std::memcpy(&e.radius,in+20,4);std::memcpy(&e.damage,in+24,4);std::memcpy(&e.depth,in+28,4);
    return std::isfinite(e.centre[0]+e.centre[1]+e.centre[2]+e.radius+e.damage+e.depth) && e.radius>0.0f &&
           e.radius<1000.0f && e.depth>0.0f && e.depth<=kMaxDepth && e.seq>0;
}

// ------------------------------------------------------------------------------------------- Havok shape trees
// The game merges the bodies of one model into an hknpCompoundShape when it builds them (0x142C40 -> 0x181420, more
// than one shape: docs/map-redesign-re-underlay-crash.md §2.5; the TRAINCITY dump's body 1 a compound of 2 instances,
// instance 1 the underlay field). So a terrain piece's underlay (its own body `<model>.<node>_edf6underlay0` in the
// MAD) is in the world as one instance of a compound next to the piece's ground compound, not as a body of its own:
// the field is found by walking each body's shape tree (FindLeaves), and a ray's shape key is followed down the same
// tree (KeyToInstance), so the instance turned off is the ground mesh's in its own compound, never the field nor the
// whole ground compound the merged compound holds.
// hknpShape: type u8 +0x18, dispatch type u8 +0x19 (0xEBCE6D), numShapeKeyBits u8 +0x14. hknpCompoundShape: instances
// an hkRelArray at +0x48 (i64 from +0x48), count i32 +0x50. hknpShapeInstance (0x40, the child walk 0xDC5760): rotation
// quaternion xyzw +0x00 (0xDC5B3D), translation +0x10 (0xDC5B2A), scale +0x20 (0xDC5D6A), flags u8/u16 +0x1E (0x40
// enabled 0xDC5816, 0x04 rotated, 0x08 scaled 0xDC5AED, 0x01 a free slot), the child shape an i64 relative pointer at
// +0x30 (from +0x30, 0 = none: 0xDC59B3..0xDC59CA). A shape key: the compound's instance in its top numShapeKeyBits
// bits, the child's key in the bits below, shifted up (the caller's convention since the first single-level version).
// `readable(p, n)`: whether n bytes at p may be read (the game's memory; a test's own buffers).
namespace hk {
constexpr std::size_t kShapeKeyBits=0x14,kShapeType=0x18,kShapeDispatch=0x19,kCompoundRel=0x48,kCompoundCount=0x50,
                      kCompoundHead=0x58,kInstanceSize=0x40,kInstanceQuat=0x00,kInstancePos=0x10,kInstanceScale=0x20,
                      kInstanceFlags=0x1E,kInstanceShape=0x30;
constexpr std::uint8_t kTypeCompound=11,kDispatchComposite=3;
constexpr std::uint16_t kInstanceEnabled=0x40,kInstanceFree=0x01,kInstanceScaled=0x08;
constexpr int kMostDepth=4;   // compounds in compounds walked at most
constexpr std::int32_t kMostInstances=0x10000;

// A shape's place in the world: r[c*4+e] the image of axis c (a body's own layout at body+0), t its origin.
struct Pose { float r[12]={1,0,0,0, 0,1,0,0, 0,0,1,0}; float t[3]={}; bool scaled=false; };

template<class T> T Rd(const unsigned char* p,std::size_t off) noexcept { T v;std::memcpy(&v,p+off,sizeof v);return v; }

// The compound's instances (first, count, numShapeKeyBits), or false when `shape` is not a well-formed compound.
template<class R> bool Instances(const unsigned char* shape,R&& readable,const unsigned char** first,std::int32_t* count,
                                 unsigned* bits) noexcept {
    if(!shape || !readable(shape,kCompoundHead))return false;
    if(Rd<std::uint8_t>(shape,kShapeType)!=kTypeCompound || Rd<std::uint8_t>(shape,kShapeDispatch)!=kDispatchComposite)
        return false;
    const std::int32_t n=Rd<std::int32_t>(shape,kCompoundCount);
    const std::int64_t rel=Rd<std::int64_t>(shape,kCompoundRel);
    const unsigned b=Rd<std::uint8_t>(shape,kShapeKeyBits);
    if(n<=0 || n>kMostInstances || !rel || b==0 || b>16 || (static_cast<std::uint32_t>(n)>>b)!=0)return false;
    const unsigned char* f=shape+kCompoundRel+rel;
    if(!readable(f,static_cast<std::size_t>(n)*kInstanceSize))return false;
    *first=f;*count=n;*bits=b;
    return true;
}
// An instance's child shape (its relative pointer), null for none.
inline const unsigned char* Child(const unsigned char* inst) noexcept {
    const std::int64_t rel=Rd<std::int64_t>(inst,kInstanceShape);
    return rel ? inst+kInstanceShape+rel : nullptr;
}
// The child's pose: the parent's after the instance's rotation and translation.
inline Pose Compose(const Pose& parent,const unsigned char* inst) noexcept {
    float q[4],tr[3];
    std::memcpy(q,inst+kInstanceQuat,16);std::memcpy(tr,inst+kInstancePos,12);
    const float x=q[0],y=q[1],z=q[2],w=q[3];
    const float m[3][3]={{1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w)},     // the instance's image of x
                         {2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w)},     // of y
                         {2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y)}};    // of z
    const auto turn=[&](const float* v,float* out) {
        for(int e=0;e<3;++e)out[e]=v[0]*parent.r[e]+v[1]*parent.r[4+e]+v[2]*parent.r[8+e];
    };
    Pose c;
    for(int a=0;a<3;++a){turn(m[a],c.r+a*4);c.r[a*4+3]=0.0f;}
    turn(tr,c.t);
    for(int e=0;e<3;++e)c.t[e]+=parent.t[e];
    c.scaled=parent.scaled || (Rd<std::uint16_t>(inst,kInstanceFlags)&kInstanceScaled)!=0;
    return c;
}
// f(shape, pose) for every shape of the tree under `shape` that is not a compound (the top itself when it is none),
// through enabled instances only.
template<class R,class F> void FindLeaves(const unsigned char* shape,const Pose& pose,R&& readable,F&& f,int depth=0) {
    const unsigned char* first=nullptr;
    std::int32_t n=0;
    unsigned bits=0;
    if(!Instances(shape,readable,&first,&n,&bits)) {
        if(shape)f(shape,pose);
        return;
    }
    if(depth>=kMostDepth)return;
    for(std::int32_t k=0;k<n;++k) {
        const unsigned char* inst=first+static_cast<std::size_t>(k)*kInstanceSize;
        const std::uint16_t flags=Rd<std::uint16_t>(inst,kInstanceFlags);
        if(!(flags&kInstanceEnabled) || (flags&kInstanceFree))continue;
        if(const unsigned char* child=Child(inst))FindLeaves(child,Compose(pose,inst),readable,f,depth+1);
    }
}
// The instance a ray's shape key names under `top`: the innermost compound's instance whose child is not a compound
// (the ground mesh), with that compound's count and the index. False when the key leaves the tree, names a free slot or
// a turned-off compound on the way, or ends on `field` (the underlay is never turned off) or on a shape that is no
// compound's child (a body of one mesh: nothing to turn off).
struct KeyHit { unsigned char* inst=nullptr; std::uint32_t count=0,index=0; };
template<class R> bool KeyToInstance(unsigned char* top,std::uint32_t key,const unsigned char* field,R&& readable,
                                     KeyHit* out) noexcept {
    const unsigned char* shape=top;
    for(int depth=0;depth<kMostDepth;++depth) {
        const unsigned char* first=nullptr;
        std::int32_t n=0;
        unsigned bits=0;
        if(shape==field || !Instances(shape,readable,&first,&n,&bits))return false;
        const std::uint32_t index=key>>(32-bits);
        if(index>=static_cast<std::uint32_t>(n))return false;
        const unsigned char* inst=first+static_cast<std::size_t>(index)*kInstanceSize;
        const std::uint16_t flags=Rd<std::uint16_t>(inst,kInstanceFlags);
        if(flags&kInstanceFree)return false;
        const unsigned char* child=Child(inst);
        if(!child || child==field)return false;
        const unsigned char* f2=nullptr;
        std::int32_t n2=0;
        unsigned b2=0;
        if(Instances(child,readable,&f2,&n2,&b2)) {
            if(!(flags&kInstanceEnabled))return false;
            key<<=bits;
            shape=child;
            continue;
        }
        out->inst=const_cast<unsigned char*>(inst);out->count=static_cast<std::uint32_t>(n);out->index=index;
        return true;
    }
    return false;
}
}  // namespace hk

// One blast's identity, so the two paths a bullet's blast takes into 0x542860 in one frame dig once.
struct Seen { const void* gdi=nullptr; float centre[3]={}; std::uint64_t frame=0; };
inline bool Same(const Seen& a,const Seen& b) noexcept {
    return a.gdi==b.gdi && a.frame==b.frame && a.centre[0]==b.centre[0] && a.centre[1]==b.centre[1] && a.centre[2]==b.centre[2];
}
}  // namespace terraindig
