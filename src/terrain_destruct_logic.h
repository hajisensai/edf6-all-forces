// Terrain destruction, the pure part (src/terrain_destruct.cpp drives it in the game; tests/terrain_destruct_test.cpp
// checks it offline). No game, no Windows: everything a crater is made of is a function of the map's data (the
// installed FMB / DESTRUCT / collision, the same bytes on every member of a room) and of the dig events in their order,
// so a room that applies the same events in the same order gets the same ground on every machine.
//  - DESTRUCT (docs/notes/destruct-format.md, tools/make_destruct_data.py): Parse checks magic / version / every section's
//    bounds / the FNV-1a 64 of every byte but the hash's own (FileHash); NoDig: outside the dig rectangle (the boundary ring, nothing else);
//    HardFootprint: inside a building's footprint box (it digs as hardness 3); Hardness: 0..3 of a piece's layer (out
//    of range: 3, the hardest); GroundGap: how far one instance of a piece's ground compound lies over the underlay
//    field (false: the installer measured no such instance), the runtime hands an instance to the field only when it lies on it (kGapMost); Covered:
//    other ground lies over a placement's sample under a blast's sphere top (the ray from over the blast meets that
//    ground first: the piece under it is not dug; pylib/dig_cover.py measures it at install time).
//  - The excavatable ground consists of quarter-metre voxels below each original surface sample. A blast spends
//    work on successive exposed voxels. Deeper strata need more work, and damaged voxels keep that damage across hits.
//    The tops of the surviving columns feed both the collision field and the visible mesh.
//  - The dig grid is the ground underlay's height field grid (A3v2, pylib/map_underlay.py: model x = x0 + i sx,
//    z = z0 + j sz), so the collision's samples and the render's subdivision use the same points: Rebuild cuts every
//    render triangle that touches a dug grid point by the grid's lines and the collision's diagonal per quad (kFold), sinks each
//    new vertex by the depth interpolated on that grid triangle, and recomputes the normals of the new vertices. Given
//    the installed field (FieldHeights), it also pulls the ground near a dug point onto the field (CarvedY: the
//    collision once its instances are off), drops a layer over the ground there, and leaves a triangle standing more
//    than kGapMost off the field (its instance stays on) as it was. A triangle away from every dug point keeps its
//    indices and vertices as they were.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "building_structure_data.h"

namespace terraindig {
constexpr float kVoxelHeight=0.25f;
// One sparse counter per column, regardless of depth. The collision field and
// the distance to pinned edges determine available depth at each sample.
constexpr std::uint16_t kColumnCapacity=UINT16_MAX;
inline std::uint16_t AvailableLayers(float height,float floor) noexcept {
    return static_cast<std::uint16_t>(std::clamp((height-floor)/kVoxelHeight,0.0f,static_cast<float>(kColumnCapacity)));
}
// When something that was not found is looked for again, by the game's frames: half a second after, then ever later, up to every ten.
class LookAgain {
public:
    bool Due(std::uint64_t frame) const noexcept { return !wait_ || frame>=next_; }
    bool Failed(std::uint64_t frame) noexcept {         // true: the first time
        const bool first=!wait_;
        wait_=first ? 30 : (std::min)(wait_*2,std::uint64_t{600});
        next_=frame+wait_;
        return first;
    }
private:
    std::uint64_t next_=0,wait_=0;
};
constexpr float kExitGrade=0.70f;  // rise/run a crater wall may add to the ground's own slope, about 35 degrees
constexpr std::uint32_t kMaxVertices=65535;   // maximum count accepted from a stock u16 leaf

// ---------------------------------------------------------------------------------------------------- DESTRUCT
constexpr char kMagic[4]={'D','S','T','R'};
constexpr std::uint32_t kVersion=13;  // 13: one hardness record per MDX mesh. 12: the props a crater takes (rocks, the FMB's grown models) and the field samples they stand on; 11: a ground gap list carries each instance's xz box too; 10: building contacts carry their kind (bearing / side / attachment) and area
constexpr std::size_t kHeader=0x80;
constexpr std::size_t kHashAt=0x10;   // u64, the FNV-1a 64 of [0, 0x10) then [0x18, end)
// Piece::field: the model's underlay field as the installer wrote it (tools/make_destruct_data.py ground_fields): its
// first sample's x / z and its steps in the model's space, its samples (resX 0: the piece has none and is not dug).
struct Field { float x0,z0,sx,sz; std::uint32_t resX,resZ; };
struct Piece { std::uint32_t nameOff,firstLeaf,leafCount,hardFirst,hardCount,firstGap; float lo[3],hi[3]; std::uint32_t kind,flags; Field field; };
struct Instance { std::uint32_t piece,record; float pos[3],rot[3],wlo[3],whi[3]; std::uint32_t flags,cover; };   // cover: kNoCover or a covers word
struct Leaf { std::uint32_t chunk,verts; float lo[3],hi[3]; };
struct Box { float cx,cz,hx,hz,c,s; std::uint32_t record; std::uint16_t category,kind; };
struct Hard { std::uint16_t slice; std::uint8_t hardness,source; };
// A model block's mesh (Piece::kind kPieceBlock: its leaves are these): which MDB mesh, what identifies its build at run
// time (counts, stride, the decoded position bounds in the mesh's own space), and the mesh's space into the model's:
// model = x * m[0..2] + y * m[3..5] + z * m[6..8] + m[9..11].
struct MeshLeaf { std::uint32_t object,mesh,verts,indices,stride,topology; float lo[3],hi[3]; float m[12]; };
static_assert(sizeof(Piece)==0x50 && sizeof(MeshLeaf)==0x60 && sizeof(Instance)==0x40 && sizeof(Leaf)==0x20 && sizeof(Box)==0x20 && sizeof(Hard)==4,
              "DESTRUCT records");
constexpr std::uint32_t kPieceFmb=0,kPieceBlock=1;   // Piece::kind: an FMB ground tile, an mdx model block
constexpr std::uint32_t kTopologyList=4,kTopologyStrip=5;   // MeshLeaf::topology (the mesh record's +0x60)
constexpr std::uint32_t kInstanceTilted=1;   // Instance::flags bit 0: x / z tilt (its world box is a bounding sphere's)
constexpr std::uint32_t kNoGaps=0xFFFFFFFFu;  // Piece::firstGap: the piece has no ground gap list
constexpr float kGapMost=2.0f;   // m an instance of the ground compound may lie over the field and still be turned off (pylib/map_underlay.GAP_MOST: rocks, kerbs, low relief; the render is flattened with it, Carve)
constexpr std::uint32_t kNoCover=0xFFFFFFFFu;   // Instance::cover: nothing lies over the placement's ground
// A placement's covered field samples (Instance::cover, docs/notes/destruct-format.md covers): runs along x, each `n` samples
// from sample index `at` (= j * resX + i0, all in one row), their ceilings (model y of the lowest other ground over
// the piece's surface) the covers words from `first` on; ascending, apart.
struct CoverRun { std::uint32_t at,n,first; };
// A prop standing on a dug placement's ground (docs/notes/destruct-format.md props): a decorative rock placed by the map
// (kPropRock: its mapb record) or a model the FMB grows on the placement (kPropGrown: the placement's mapb record and
// the model's ordinal among the kind-1 models GrowObjects places for it, in its order). `anchor`: where it stands
// (world; a rock's mapb position, a grown model's root). It goes (Taken) as soon as a field sample it stands on is dug:
// keys [firstKey, firstKey + keyCount) of Destruct::propKeys, Key(i, j) on the instance's field.
struct Prop { std::uint32_t instance,kind,record,ordinal; float anchor[3]; std::uint32_t firstKey,keyCount,flags; };
static_assert(sizeof(Prop)==0x28,"DESTRUCT prop");
constexpr std::uint32_t kPropRock=0,kPropGrown=1;
struct Cover { std::uint32_t resX=0,resZ=0; std::vector<CoverRun> runs; };

struct Destruct {
    buildingdata::Catalog buildings;
    std::uint64_t hash=0;
    std::uint32_t kind=0;
    float dig[4]={};   // min x, min z, max x, max z (all zero: nothing on the map may be dug)
    std::vector<Piece> pieces;
    std::vector<Instance> instances;
    std::vector<Leaf> leaves;
    std::vector<MeshLeaf> meshes;   // the model blocks' leaves
    std::vector<Box> boxes;
    std::vector<Hard> hard;
    std::vector<char> strings;
    std::vector<std::uint32_t> gaps;   // per piece at firstGap: lists; list: count n, n f32 gaps, 4n f32 boxes (min x, min z, max x, max z)
    std::vector<std::uint32_t> coverWords;   // per covered instance at cover: resX, resZ, runs; run: at, n, n f32 bit patterns
    std::vector<Cover> covers;   // per instance (Parse): its runs read out of coverWords (resX 0: none)
    std::vector<Prop> props;     // by instance, then kind, record, ordinal
    std::vector<std::uint32_t> propKeys;   // Key(i, j) of the field samples the props stand on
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
       !Section(p,n,0x58,out.gaps) || !Section(p,n,0x60,out.meshes) || !Section(p,n,0x68,out.coverWords) ||
       !Section(p,n,0x70,out.props) || !Section(p,n,0x78,out.propKeys))
        return Load::range;
    for(const Prop& q:out.props)
        if(q.instance>=out.instances.size() || q.kind>kPropGrown || !q.keyCount ||
           static_cast<std::uint64_t>(q.firstKey)+q.keyCount>out.propKeys.size())return Load::range;
    for(const Piece& c:out.pieces) {
        const std::size_t leaves=c.kind==kPieceFmb ? out.leaves.size() : c.kind==kPieceBlock ? out.meshes.size() : 0;
        if((c.kind==kPieceBlock && c.hardCount!=c.leafCount) || c.kind>kPieceBlock || c.nameOff>=out.strings.size() ||
           static_cast<std::uint64_t>(c.firstLeaf)+c.leafCount>leaves ||
           static_cast<std::uint64_t>(c.hardFirst)+c.hardCount>out.hard.size())return Load::range;
        if(c.firstGap==kNoGaps)continue;
        if(c.firstGap>=out.gaps.size())return Load::range;
        std::uint64_t at=static_cast<std::uint64_t>(c.firstGap)+1;
        for(std::uint32_t k=0;k<out.gaps[c.firstGap];++k) {
            if(at>=out.gaps.size())return Load::range;
            at+=1+5*static_cast<std::uint64_t>(out.gaps[at]);
            if(at>out.gaps.size())return Load::range;
        }
    }
    for(const Instance& i:out.instances)if(i.piece>=out.pieces.size())return Load::range;
    out.covers.resize(out.instances.size());
    for(std::size_t k=0;k<out.instances.size();++k) {
        const std::uint32_t at=out.instances[k].cover;
        if(at==kNoCover)continue;
        const std::vector<std::uint32_t>& w=out.coverWords;
        if(static_cast<std::uint64_t>(at)+3>w.size())return Load::range;
        Cover& c=out.covers[k];
        c.resX=w[at];c.resZ=w[at+1];
        const std::uint32_t runs=w[at+2];
        // measured on its piece's field: the one the run time digs (FindField matches Piece::field)
        const Field& f=out.pieces[out.instances[k].piece].field;
        if(c.resX!=f.resX || c.resZ!=f.resZ || c.resX<2 || c.resZ<2 || c.resX>0x10000 || c.resZ>0x10000 || !runs)return Load::range;
        const std::uint64_t samples=static_cast<std::uint64_t>(c.resX)*c.resZ;
        std::uint64_t q=static_cast<std::uint64_t>(at)+3,next=0;
        for(std::uint32_t r=0;r<runs;++r) {
            if(q+2>w.size())return Load::range;
            const std::uint32_t s=w[q],cnt=w[q+1];
            if(!cnt || s<next || s+static_cast<std::uint64_t>(cnt)>samples || s%c.resX+static_cast<std::uint64_t>(cnt)>c.resX ||
               q+2+cnt>w.size())return Load::range;
            c.runs.push_back({s,cnt,static_cast<std::uint32_t>(q+2)});
            next=s+static_cast<std::uint64_t>(cnt);
            q+=2+static_cast<std::uint64_t>(cnt);
        }
    }
    if(FileHash(p,n)!=out.hash)return Load::hash;
    std::uint32_t buildingAt=0;
    std::memcpy(&buildingAt,p+0x0c,4);
    if(buildingAt && (buildingAt<kHeader || buildingAt>=n ||
       !buildingdata::Parse(p+buildingAt,n-buildingAt,out.buildings)))return Load::range;
    return Load::ok;
}

// A piece's name (lower case, no extension), "" when it runs off the strings.
inline const char* PieceName(const Destruct& d,const Piece& c) noexcept {
    if(c.nameOff>=d.strings.size())return "";
    for(std::size_t i=c.nameOff;i<d.strings.size();++i)if(d.strings[i]==0)return d.strings.data()+c.nameOff;
    return "";
}

// The model a resource holder's name names, as a piece names it: lower case (ASCII), without its last dot and what
// follows ("Fld_A_edf6dig2.mdb" -> "fld_a_edf6dig2"). A block placed several times is one model per placement
// (pylib/map_clone.py), so the name is what tells the copies of one block's meshes apart.
inline std::string ModelName(const std::wstring& holder) {
    std::string out;
    out.reserve(holder.size());
    for(const wchar_t ch:holder)out.push_back(static_cast<char>(ch>=L'A' && ch<=L'Z' ? ch-L'A'+L'a' : ch));
    const std::size_t dot=out.rfind('.');
    if(dot!=std::string::npos)out.resize(dot);
    return out;
}

// A copied mesh of a model block (its model's name, vertex / index count, stride and positions' box) is the piece's
// mesh leaf `ml`: the model is the piece's, the counts and the stride are the leaf's, the box is the leaf's within 1 cm.
inline bool BlockMeshMatches(const char* piece,const std::string& model,std::uint32_t verts,std::size_t indices,
                             std::uint32_t stride,const float lo[3],const float hi[3],const MeshLeaf& ml) noexcept {
    if(model!=piece || verts!=ml.verts || indices!=ml.indices || stride!=ml.stride)return false;
    for(int a=0;a<3;++a)if(!(std::fabs(ml.lo[a]-lo[a])<=1e-2f && std::fabs(ml.hi[a]-hi[a])<=1e-2f))return false;
    return true;
}

// An FMB's chunks are piece `c`'s: each of its leaves has its chunk copied (`copyOf(chunk, &verts, lo, hi)`, false for
// a chunk past the FMB's or not copied) with the leaf's vertex count, its box the leaf's within 1 cm. The position of an
// Fmex does not tell its piece: IG_HEIGEN507's five FMBs (the ground and four horizon tiles) are all placed at 0 0 0
// and the first of them took every Fmex (live 2026-12-02: "256 of 256 leaves without their copy").
template<class CopyOf>
bool FmbIsPiece(const Destruct& d,const Piece& c,CopyOf copyOf) {
    if(c.kind!=kPieceFmb || !c.leafCount || c.firstLeaf>d.leaves.size() || c.leafCount>d.leaves.size()-c.firstLeaf)return false;
    for(std::uint32_t k=0;k<c.leafCount;++k) {
        const Leaf& l=d.leaves[c.firstLeaf+k];
        std::uint32_t verts=0;
        float lo[3],hi[3];
        if(!copyOf(l.chunk,&verts,lo,hi) || verts!=l.verts)return false;
        for(int a=0;a<3;++a)if(!(std::fabs(l.lo[a]-lo[a])<=1e-2f && std::fabs(l.hi[a]-hi[a])<=1e-2f))return false;
    }
    return true;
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
// The gap (m) instance `index` of the piece's ground compound of `count` instances lies over the underlay field, in
// *gap (+inf: the installer found part of it off the field, map_underlay.instance_gap). False when the installer measured no such instance (no such piece, no list of that count, no such index):
// nothing is known of how it stands, *gap untouched.
inline bool GroundGap(const Destruct& d,std::uint32_t piece,std::uint32_t count,std::uint32_t index,float* gap) noexcept {
    if(piece>=d.pieces.size() || d.pieces[piece].firstGap==kNoGaps)return false;
    std::size_t at=d.pieces[piece].firstGap;
    const std::uint32_t lists=d.gaps[at++];
    for(std::uint32_t k=0;k<lists;++k) {
        const std::uint32_t n=d.gaps[at];
        if(n==count) {
            if(index>=n)return false;
            std::memcpy(gap,&d.gaps[at+1+index],4);
            return true;
        }
        at+=1+5*static_cast<std::size_t>(n);
    }
    return false;
}
// The instance's xz box in the piece's model space as the installer measured it (min x, min z, max x, max z; an
// empty instance: min > max), false as GroundGap. The runtime turns off the instances whose box meets a dug quad.
inline bool GroundBox(const Destruct& d,std::uint32_t piece,std::uint32_t count,std::uint32_t index,float* box) noexcept {
    if(piece>=d.pieces.size() || d.pieces[piece].firstGap==kNoGaps)return false;
    std::size_t at=d.pieces[piece].firstGap;
    const std::uint32_t lists=d.gaps[at++];
    for(std::uint32_t k=0;k<lists;++k) {
        const std::uint32_t n=d.gaps[at];
        if(n==count) {
            if(index>=n)return false;
            std::memcpy(box,&d.gaps[at+1+n+4*static_cast<std::size_t>(index)],16);
            return true;
        }
        at+=1+5*static_cast<std::size_t>(n);
    }
    return false;
}
// Whether a ray shot down from model height `top` (a blast's sphere top) over sample (i, j) of instance `instance`'s
// field meets other ground before the piece: the installer's ceiling there lies under `top`. An instance with no cover,
// or a sample outside its runs, is open.
inline bool Covered(const Destruct& d,std::uint32_t instance,std::int32_t i,std::int32_t j,float top) noexcept {
    if(instance>=d.covers.size())return false;
    const Cover& c=d.covers[instance];
    if(!c.resX || i<0 || j<0 || static_cast<std::uint32_t>(i)>=c.resX || static_cast<std::uint32_t>(j)>=c.resZ)return false;
    const std::uint32_t at=static_cast<std::uint32_t>(j)*c.resX+static_cast<std::uint32_t>(i);
    const auto it=std::upper_bound(c.runs.begin(),c.runs.end(),at,[](std::uint32_t a,const CoverRun& r){ return a<r.at; });
    if(it==c.runs.begin())return false;
    const CoverRun& r=*(it-1);
    if(at-r.at>=r.n)return false;
    float ceiling;std::memcpy(&ceiling,&d.coverWords[r.first+(at-r.at)],4);
    // Ignore -FLT_MAX prop/root pins baked by dig_cover.keep_support so bombed terrain does not leave
    // isolated full-height spikes across craters; real overhanging ceilings (bridges, streets) have finite Y.
    if(ceiling<-1e30f)return false;
    return ceiling<top;
}
// Whether a field found at run time is the piece's (Piece::field): its first sample at (x0, z0) of the model within
// kFieldAt, the same steps (kFieldStep) and samples. A piece with no field matches none.
constexpr float kFieldAt=0.05f,kFieldStep=1e-4f;
inline bool FieldIs(const Field& want,float x0,float z0,float sx,float sz,std::int32_t resX,std::int32_t resZ) noexcept {
    return want.resX!=0 && static_cast<std::int64_t>(want.resX)==resX && static_cast<std::int64_t>(want.resZ)==resZ &&
           std::fabs(x0-want.x0)<=kFieldAt && std::fabs(z0-want.z0)<=kFieldAt && std::fabs(sx-want.sx)<=kFieldStep &&
           std::fabs(sz-want.sz)<=kFieldStep;
}

// The debug keys (terrain_destruct.cpp DebugKey / DesyncKey), read once a game frame. A press is the key going down
// between two reads, whatever else holds: one not taken says why (KeyRead), never nothing. `down` the key now, `front`
// the game the foreground window, `mapHolds` the map holding the input (map.h); `wasDown` the last read's `down`.
enum class KeyRead { Up, Held, Pressed, NotFront, MapHolds };
inline KeyRead ReadKey(bool down,bool front,bool mapHolds,bool& wasDown) noexcept {
    const bool edge=down && !wasDown;
    wasDown=down;
    if(!edge)return down ? KeyRead::Held : KeyRead::Up;
    if(!front)return KeyRead::NotFront;
    return mapHolds ? KeyRead::MapHolds : KeyRead::Pressed;
}

// Where the debug key's blast goes: the first ground along the crosshair within kDebugReach; with none (an aim level
// or above the horizon meets no ground on open land however far it goes) the ground straight under the eye within
// kDebugDrop, the spot the player stands at, which always has ground on a map; None when neither has (out over the
// map's void). `ray(a, b, hit)` is the map's ray (heli.h MapRay: the fraction of a -> b, < 0 none), `hit` the point.
enum class AimFrom { Crosshair, UnderEye, None };
constexpr float kDebugReach=500.0f;   // m along the crosshair
constexpr float kDebugDrop=2000.0f;   // m down from the eye
template<class Ray>
AimFrom DebugAim(const float* eye,const float* dir,Ray&& ray,float* hit) noexcept {
    const float reach[3]={eye[0]+dir[0]*kDebugReach,eye[1]+dir[1]*kDebugReach,eye[2]+dir[2]*kDebugReach};
    if(ray(eye,reach,hit)>=0.0f)return AimFrom::Crosshair;
    const float below[3]={eye[0],eye[1]-kDebugDrop,eye[2]};
    if(ray(eye,below,hit)>=0.0f)return AimFrom::UnderEye;
    return AimFrom::None;
}
// 0..3 of the piece's FMB layer `layer` (its index in the FMB's layer table); 3 for anything out of range.
inline int Hardness(const Destruct& d,std::uint32_t piece,std::uint32_t layer) noexcept {
    if(piece>=d.pieces.size())return 3;
    const Piece& c=d.pieces[piece];
    if(layer>=c.hardCount)return 3;
    const int h=d.hard[c.hardFirst+layer].hardness;
    return h>3 ? 3 : h;
}

// The layer that weighs most in one 1 m splat record (FMB mesh, docs/notes/fmb-format.md: four 16-byte groups at +0x10..+0x4F,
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
// GameDamageInfo +0x60, set by the projectile after applying its weapon overrides (docs/re/drill-re.md, section 3).
constexpr std::uint16_t kBreakBuilding=0x01;
constexpr std::uint16_t kForceBreakBuilding=0x04;
inline unsigned DemolitionStrength(std::uint16_t flags) noexcept {
    if(flags & kForceBreakBuilding)return 2;
    return flags & kBreakBuilding ? 1u : 0u;
}

struct Blast {
    float centre[3];   // piece model space
    float radius,damage;
    std::uint16_t demolitionFlags=kBreakBuilding;
    bool opening=false,ridge=false,reuse=false; // DigGrid keeps its own loose-layer rules regardless of reuse
};

inline float CentreDepth(const Blast& b,const Params& p,int hardness) noexcept {
    if(!(b.radius>=p.minRadius) || !std::isfinite(b.radius) || !(b.damage>0.0f) || !(p.damageRef>0.0f))return 0.0f;
    const float power=std::min(1.0f,b.damage/p.damageRef);
    const int h=hardness<0 ? 0 : hardness>3 ? 3 : hardness;
    const float strength=static_cast<float>(DemolitionStrength(b.demolitionFlags));
    return p.scale*b.radius*power*strength/(1.0f+static_cast<float>(h));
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

// The native collision can publish one upper surface per column. Only its exposed voxel can be excavated, so the
// empty voxels are a single run [0, removed), followed by the damaged solid voxel and then untouched solid ones.
struct VoxelColumn {
    std::uint16_t removed=0,fracture=0;  // fraction of the next voxel's work already done, in 256ths
    std::uint8_t loose=0;  // removed by an ant, collapsible without undoing the pre-existing pit
    std::uint8_t raised=0; // displaced soil on intact ground, in quarter metres
    int Layers() const noexcept { return static_cast<int>(removed)-raised; }
    float Depth() const noexcept { return Layers()*kVoxelHeight; }
    std::uint8_t SurfaceByte() const noexcept {
        return raised ? static_cast<std::uint8_t>(0x80u|raised) : loose;
    }
    bool operator==(const VoxelColumn& other) const noexcept { return removed==other.removed && fracture==other.fracture && loose==other.loose && raised==other.raised; }
    bool operator!=(const VoxelColumn& other) const noexcept { return !(*this==other); }
};
using Depths=std::unordered_map<std::uint32_t,VoxelColumn>;
inline float DepthOf(const Depths& d,std::int32_t i,std::int32_t j) noexcept;
// Whether a crater took prop q: one of the field samples it stands on is dug (the same depths on every machine of a
// room: the same props go everywhere, in the same event).
inline bool Taken(const Destruct& d,const Prop& q,const Depths& depths) noexcept {
    for(std::uint32_t k=0;k<q.keyCount;++k) {
        const std::uint32_t key=d.propKeys[q.firstKey+k];
        if(DepthOf(depths,static_cast<std::int32_t>(key&0xFFFF),static_cast<std::int32_t>(key>>16))>0.0f)return true;
    }
    return false;
}
inline float DepthOf(const Depths& d,std::int32_t i,std::int32_t j) noexcept {
    const auto it=d.find(Key(i,j));
    return it==d.end() ? 0.0f : it->second.Depth();
}

// Which diagonal each quad of the grid is cut by. The underlay's height field folds every quad by its geometry's one
// `fold` word (+0x38, getQuad 0xDFD0F0; pylib/hkheightfield.py writes 0): 0 cuts (i + 1, j) - (i, j + 1), triangles
// (00, 10, 01) and (11, 01, 10) (the triangle builders 0xE365DA, 0xE37D15, 0xE39D99). The render cuts the same way
// (false); true would be (i, j) - (i + 1, j + 1), which the collision never uses.
constexpr bool kFold=false;
// A value on the grid quad's corners v00 (i, j), v10 (i + 1, j), v01 (i, j + 1), v11 (i + 1, j + 1) at fractions
// (u, w) in [0, 1] of it, linear on the triangle of the fold holding the point (the collision's surface).
inline float FoldLerp(float u,float w,float v00,float v10,float v01,float v11) noexcept {
    if(kFold) {
        return u>=w ? v00+u*(v10-v00)+w*(v11-v10) : v00+w*(v01-v00)+u*(v11-v01);
    }
    return u+w<=1.0f ? v00+u*(v10-v00)+w*(v01-v00) : v11+(1.0f-u)*(v01-v11)+(1.0f-w)*(v10-v11);
}

// The underlay field as installed (before any dig) at the grid's points, h[j nx + i] (the grid's nx, nz), in the
// piece's model space: where the runtime turned the ground compound's instances off over a crater, the collision is
// this field minus the depths. The render is flattened onto it there (Carve), so what is seen is what is stood on.
struct FieldHeights {
    std::int32_t nx=0,nz=0;
    std::vector<float> h;
    bool At(std::int32_t i,std::int32_t j,float* y) const noexcept {
        if(i<0 || j<0 || i>=nx || j>=nz || h.size()!=static_cast<std::size_t>(nx)*static_cast<std::size_t>(nz))return false;
        *y=h[static_cast<std::size_t>(j)*static_cast<std::size_t>(nx)+static_cast<std::size_t>(i)];
        return std::isfinite(*y);
    }
};
// Whether a dug point is among a grid point's 3 x 3.
inline bool NearDug(const Depths& d,std::int32_t i,std::int32_t j) noexcept {
    for(std::int32_t b=j-1;b<=j+1;++b)for(std::int32_t a=i-1;a<=i+1;++a)if(DepthOf(d,a,b)!=0.0f)return true;
    return false;
}
// Missing ground is also an edge inside a rectangular grid (e.g. a 3 m basement clearance in a city).
// A quad straddling that edge must have no movable corners, even on the diagonal, or the adjoining
// stock triangles end at a different height. The same stencil guards the render's relief flattening.
template<class Present>
bool InteriorSample(int i,int j,Present present) {
    for(int z=j-1;z<=j+1;++z)for(int x=i-1;x<=i+1;++x)
        if(!present(x,z))return false;
    return true;
}
// What the render is flattened onto: the installed field, and the grid points under a ground mesh instance the run
// time turned off (its xz box, MarkBox): there the collision is the field minus the depths, and so is the render.
// A point flat (Flat): under a turned-off instance or next to a dug point; its render follows the field fully there,
// the mesh elsewhere, linear between (over one quad).
// With a measured rim, use the local mask in place of rejecting a whole ground triangle if one corner
// is over a basement. A triangle sharing the rest of its edge must follow the same local depths.
struct Carve {
    const FieldHeights* field=nullptr;
    const std::unordered_set<std::uint32_t>* closed=nullptr;   // Key(i, j)
    const std::unordered_set<std::uint32_t>* rim=nullptr;   // untouched edge even if an instance box crosses it
    bool Pinned(std::int32_t i,std::int32_t j) const noexcept { return rim && rim->count(Key(i,j)); }
    bool Closed(std::int32_t i,std::int32_t j) const noexcept { return closed && i>=0 && j>=0 && closed->count(Key(i,j)); }
    bool Flat(const Depths& d,std::int32_t i,std::int32_t j) const noexcept { return field && !Pinned(i,j) && (Closed(i,j) || NearDug(d,i,j)); }
    // a layer over the ground here goes with its instance
    bool Gone(const Depths& d,std::int32_t i,std::int32_t j) const noexcept { return field && !Pinned(i,j) && (Closed(i,j) || DepthOf(d,i,j)!=0.0f); }
};
// The grid points inside box (min x, min z, max x, max z, model space) added to `out` (Carve::closed).
inline void MarkBox(const Grid& g,const float* box,std::unordered_set<std::uint32_t>& out) {
    if(!(box[0]<=box[2] && box[1]<=box[3]) || !(g.sx>0.0f) || !(g.sz>0.0f))return;
    const std::int32_t i0=std::max(0,static_cast<std::int32_t>(std::ceil((box[0]-g.x0)/g.sx-1e-4f)));
    const std::int32_t i1=std::min(g.nx-1,static_cast<std::int32_t>(std::floor((box[2]-g.x0)/g.sx+1e-4f)));
    const std::int32_t j0=std::max(0,static_cast<std::int32_t>(std::ceil((box[1]-g.z0)/g.sz-1e-4f)));
    const std::int32_t j1=std::min(g.nz-1,static_cast<std::int32_t>(std::floor((box[3]-g.z0)/g.sz+1e-4f)));
    for(std::int32_t j=j0;j<=j1;++j)for(std::int32_t i=i0;i<=i1;++i)out.insert(Key(i,j));
}
// The field's surface at model (x, z) (FoldLerp on its quad, the collision's own triangles), false off it.
inline bool FieldSurface(const FieldHeights& f,const Grid& g,float x,float z,float* y) noexcept {
    const float fx=(x-g.x0)/g.sx,fz=(z-g.z0)/g.sz;
    if(!std::isfinite(fx) || !std::isfinite(fz))return false;
    std::int32_t i=static_cast<std::int32_t>(std::floor(fx)),j=static_cast<std::int32_t>(std::floor(fz));
    if(i==f.nx-1)--i;   // on the last line: its quad is the one before
    if(j==f.nz-1)--j;
    float v00,v10,v01,v11;
    if(!f.At(i,j,&v00) || !f.At(i+1,j,&v10) || !f.At(i,j+1,&v01) || !f.At(i+1,j+1,&v11))return false;
    *y=FoldLerp(std::clamp(fx-static_cast<float>(i),0.0f,1.0f),std::clamp(fz-static_cast<float>(j),0.0f,1.0f),v00,v10,v01,v11);
    return true;
}
// How far triangle a b c lies over the field at its corners and centroid, the most (infinity: partly off it).
inline float TriangleGap(const FieldHeights& f,const Grid& g,const float* a,const float* b,const float* c) noexcept {
    const float m[3]={(a[0]+b[0]+c[0])/3.0f,(a[1]+b[1]+c[1])/3.0f,(a[2]+b[2]+c[2])/3.0f};
    float most=-INFINITY;
    for(const float* p:{a,b,c,static_cast<const float*>(m)}) {
        float y=0.0f;
        if(!FieldSurface(f,g,p[0],p[2],&y))return INFINITY;
        most=std::max(most,p[1]-y);
    }
    return most;
}
// A render point's height after the dig. `planeY`: the source triangle's height there; the point lies on the grid
// triangle with corners (i[k], j[k]) at barycentric weights l[k]. Sunk by the depth interpolated there, and pulled
// onto the field by the weight of its flat corners: y = planeY - depth - sum l_k flat_k (planeY - F_k), which where
// every corner is flat is the field minus the depth, the collision exactly. No carve: sunk by the depth only.
inline float CarvedY(const Depths& d,const Carve* c,const std::int32_t* i,const std::int32_t* j,const float* l,
                     float planeY) noexcept {
    float y=planeY;
    for(int k=0;k<3;++k) {
        y-=l[k]*DepthOf(d,i[k],j[k]);
        float fy=0.0f;
        if(c && c->Flat(d,i[k],j[k]) && c->field->At(i[k],j[k],&fy))y-=l[k]*(planeY-fy);
    }
    return y;
}

struct Changed {
    std::int32_t i0=0,j0=0,i1=-1,j1=-1;
    int points=0,beyond=0,full=0;
    float deepest=0.0f,nearestSq=INFINITY;
    std::uint64_t digestDelta=0;
    std::vector<std::uint32_t> keys,surfaceKeys;   // all state changes; only columns which lost at least one voxel
};

// A column's contribution to the order-independent room digest. Mix the coordinate together with both layer
// fields (SplitMix64 finalizer); replacing a column XORs out its old contribution and XORs in the new one.
inline std::uint64_t ColumnHash(std::uint32_t key,const VoxelColumn& c) noexcept {
    if(!c.removed && !c.fracture && !c.raised)return 0;
    std::uint64_t h=(static_cast<std::uint64_t>(key)<<32)|(static_cast<std::uint32_t>(c.removed)<<16)|(static_cast<std::uint32_t>(c.SurfaceByte())<<8)|c.fracture;
    h=(h^(h>>30))*0xbf58476d1ce4e5b9ull;
    h=(h^(h>>27))*0x94d049bb133111ebull;
    return h^(h>>31);
}

// Neighbouring columns share a patch of material. Its deterministic resistance gives the worn rim an irregular
// profile and the layer term makes each deeper voxel in the same column harder to break.
inline unsigned VoxelCost(std::uint32_t key,std::uint16_t layer) noexcept {
    const std::uint32_t patch=Key(static_cast<std::int32_t>(key&0xFFFFu)/2,static_cast<std::int32_t>(key>>16)/2);
    std::uint32_t h=patch*0x9e3779b9u;
    h=(h^(h>>16))*0x85ebca6bu;
    return 224u+((h^(h>>13))&127u)+24u*std::min<unsigned>(layer,32u);
}

inline VoxelColumn Excavate(VoxelColumn column,std::uint32_t key,float work,std::uint16_t limit) noexcept {
    if(!(work>0.0f))return column;
    unsigned budget=static_cast<unsigned>(std::min(work,static_cast<float>(kColumnCapacity))*(256.0f/kVoxelHeight)+0.5f);
    while(budget && column.removed<limit) {
        const unsigned cost=VoxelCost(key,column.removed);
        const unsigned left=((256u-column.fracture)*cost+255u)/256u;
        if(budget<left) {
            column.fracture+=static_cast<std::uint16_t>(std::max(1u,budget*256u/cost));
            break;
        }
        budget-=left;
        ++column.removed;
        column.fracture=0;
    }
    return column;
}

// The crater's walls stand at most kExitGrade (rise / run) steeper than the ground had them, between every pair of
// neighbouring columns (the 4 sides and both diagonals): a crater can always be walked out of, whichever side. A blast
// first spends its work on the exposed voxels inside its radius; then a wall left too steep slumps (its high side
// loses whole voxels, no work spent) over the affected slope, so a crater deepens by widening. A column
// that cannot move (outside the dig rectangle, a field edge, past the slump reach) bounds how deep its neighbours may
// go instead, and a cliff the ground already had (a rise over kExitGrade) is kept: only the dug part is graded.
// In voxel counts: the pair c, n holds when D_n <= D_c + Allowance(c -> n), a whole number of voxels >= 0, so the
// untouched ground (every D 0) always holds and every machine gets the same columns.
inline std::int32_t Allowance(float yFrom,float yTo,float run) noexcept {
    const float rise=std::max(kExitGrade*run,std::fabs(yFrom-yTo));
    return static_cast<std::int32_t>(std::floor((rise-(yFrom-yTo))/kVoxelHeight+1e-3f));
}
template<class Ground,class NoDigFn>
Changed DigGrid(Depths& depths,const Grid& g,const Blast& b,float centreDepth,Ground ground,NoDigFn noDig,
                float floor=-INFINITY) {
    Changed c{};
    if(!(centreDepth>0.0f) || !std::isfinite(centreDepth) || !(b.radius>0.0f) || !InGrid(g,0,0) || !(g.sx>0) || !(g.sz>0) ||
       !std::isfinite(b.centre[0]+b.centre[1]+b.centre[2]+b.radius+g.x0+g.z0+g.sx+g.sz))return c;
    const auto first=[&](float centre,float reach,float origin,float step,int count) {
        return static_cast<int>(std::clamp(std::ceil((centre-reach-origin)/step),0.0f,static_cast<float>(count)));
    };
    const auto last=[&](float centre,float reach,float origin,float step,int count) {
        return static_cast<int>(std::clamp(std::floor((centre+reach-origin)/step),-1.0f,static_cast<float>(count-1)));
    };
    // the blast's box, and the window: the slump reach and one ring more (columns that only bound)
    const int bi0=first(b.centre[0],b.radius,g.x0,g.sx,g.nx),bi1=last(b.centre[0],b.radius,g.x0,g.sx,g.nx);
    const int bj0=first(b.centre[2],b.radius,g.z0,g.sz,g.nz),bj1=last(b.centre[2],b.radius,g.z0,g.sz,g.nz);
    if(bi1<bi0 || bj1<bj0)return c;
    // Include the existing pit as well as this event. An estimate using
    // only the new work would eventually pin the rim of a repeated hit.
    float dug=0.0f;
    for(int j=bj0;j<=bj1;++j)for(int i=bi0;i<=bi1;++i)
        dug=std::max(dug,DepthOf(depths,i,j));
    const float reach=b.ridge ? b.radius : std::max(std::nextafter(b.radius*std::sqrt(2.0f),INFINITY),b.radius+(dug+centreDepth*(256.0f/224.0f)+kVoxelHeight)/kExitGrade);
    const int i0=std::max(0,first(b.centre[0],reach,g.x0,g.sx,g.nx)-1),i1=std::min(g.nx-1,last(b.centre[0],reach,g.x0,g.sx,g.nx)+1);
    const int j0=std::max(0,first(b.centre[2],reach,g.z0,g.sz,g.nz)-1),j1=std::min(g.nz-1,last(b.centre[2],reach,g.z0,g.sz,g.nz)+1);
    const int w=i1-i0+1,h=j1-j0+1;
    struct Cell { float y=0.0f; VoxelColumn before{},after{}; std::int32_t cap=0,low=0; bool ground=false,dig=false; };
    std::vector<Cell> cells(static_cast<std::size_t>(w)*static_cast<std::size_t>(h));
    const auto at=[&](int i,int j)->Cell&{ return cells[static_cast<std::size_t>(j-j0)*static_cast<std::size_t>(w)+static_cast<std::size_t>(i-i0)]; };
    for(int j=j0;j<=j1;++j)for(int i=i0;i<=i1;++i) {
        Cell& e=at(i,j);
        const float x=g.x0+i*g.sx,z=g.z0+j*g.sz;
        float y=0.0f;
        if(!ground(i,j,x,z,&y) || !std::isfinite(y))continue;
        e.ground=true;e.y=y;
        const auto found=depths.find(Key(i,j));
        if(found!=depths.end())e.before=found->second;
        e.after=e.before;
        // Neighbouring placements have independent collision fields; their shared rim must meet even if only one
        // placement received the blast (the grid's high end rounds outwards): the outer two rings never move.
        const float dx=x-b.centre[0],dz=z-b.centre[2];
        e.dig=!(i==0 || j==0 || i>=g.nx-2 || j>=g.nz-2) && dx*dx+dz*dz<=reach*reach && !noDig(x,z);
        e.cap=e.dig ? std::max<int>(AvailableLayers(y,floor),e.before.removed) : e.before.Layers();
    }
    // The grid's rectangular outer ring alone misses boundaries inside a block. Preserve the last
    // valid row as a fixed slope constraint instead of allowing the slump pass to lower it into the void.
    for(int j=j0+1;j<j1;++j)for(int i=i0+1;i<i1;++i) {
        Cell& e=at(i,j);
        if(e.dig && !InteriorSample(i,j,[&](int x,int z){return at(x,z).ground;})) {
            e.dig=false;
            e.cap=e.before.Layers();
        }
    }
    static constexpr int kNear[8][2]={{1,0},{-1,0},{0,1},{0,-1},{1,1},{-1,-1},{1,-1},{-1,1}};
    const float diagonal=std::sqrt(g.sx*g.sx+g.sz*g.sz);
    const auto run=[&](int k){ return k<2 ? g.sx : k<4 ? g.sz : diagonal; };
    // Relax `value` over the window in a fixed order until it holds (the same steps on every machine). Each sweep
    // takes min (or max) over the neighbours; a cell's bound comes from the cells that cannot move, never from outside.
    const auto relax=[&](bool upper) {
        for(int pass=0;pass<w+h+8;++pass) {
            bool moved=false;
            for(int dir=0;dir<2;++dir)
                for(int jj=0;jj<h;++jj)for(int ii=0;ii<w;++ii) {
                    const int i=dir ? i1-ii : i0+ii,j=dir ? j1-jj : j0+jj;
                    Cell& e=at(i,j);
                    if(!e.ground || !e.dig)continue;
                    for(int k=0;k<8;++k) {
                        const int ni=i+kNear[k][0],nj=j+kNear[k][1];
                        if(ni<i0 || nj<j0 || ni>i1 || nj>j1)continue;
                        const Cell& n=at(ni,nj);
                        if(!n.ground)continue;
                        if(upper) {   // D_e <= D_n + Allowance(n -> e)
                            const std::int32_t bound=n.cap+Allowance(n.y,e.y,run(k));
                            const std::int32_t next=std::max<std::int32_t>(bound,e.before.Layers());
                            if(next<e.cap){e.cap=next;moved=true;}
                        } else {      // D_e >= D_n - Allowance(e -> n)
                            const std::int32_t bound=std::min(e.cap,n.low-Allowance(e.y,n.y,run(k)));
                            if(bound>e.low){e.low=bound;moved=true;}
                        }
                    }
                }
            if(!moved)break;
        }
    };
    if(!b.ridge)relax(true);
    // the blast's work on the exposed voxels inside its radius, each column within the bound its neighbours set
    for(int j=bj0;j<=bj1;++j)for(int i=bi0;i<=bi1;++i) {
        Cell& e=at(i,j);
        if(!e.ground || !e.dig)continue;
        const float x=g.x0+i*g.sx,z=g.z0+j*g.sz;
        const float dx=x-b.centre[0],dy=e.y-e.before.Depth()-b.centre[1],dz=z-b.centre[2];
        const float distanceSq=dx*dx+dy*dy+dz*dz;
        c.nearestSq=std::min(c.nearestSq,distanceSq);
        const float add=centreDepth*Falloff(std::sqrt(distanceSq)/b.radius);
        if(!(add>0.0f)){++c.beyond;continue;}
        if(b.ridge) {
            // Never fill an existing hole, or stack a new bank on an older one.
            if(!e.before.removed) {
                const int lift=std::clamp(static_cast<int>(add/kVoxelHeight+.5f),0,4);
                e.after.raised=static_cast<std::uint8_t>(std::max<int>(lift,e.before.raised));
            }
            continue;
        }
        if(e.before.raised)e.after.raised=0;
        if(e.before.loose) {
            // Reuse a mouth instead of stacking excavations. Only a blast
            // fills it; plume heat is not a blast. The slope pass follows.
            if(b.opening)continue;
            if(b.damage>0.f) {
                e.after={static_cast<std::uint16_t>(e.before.removed-e.before.loose),0};
                continue;
            }
        }
        if(e.before.removed>=e.cap){++c.full;continue;}
        e.after=Excavate(e.after,Key(i,j),add,static_cast<std::uint16_t>(e.cap));
    }
    // the walls left too steep slump
    // Bank around the mouth, with undisturbed clearance beyond it.
    if(b.opening)for(int j=j0;j<=j1;++j)for(int i=i0;i<=i1;++i) {
        Cell& e=at(i,j);
        if(!e.dig || e.after.removed || std::fabs(e.y-b.centre[1])>b.radius)continue;
        const float x=g.x0+i*g.sx-b.centre[0],z=g.z0+j*g.sz-b.centre[2];
        const float edge=std::fabs(std::sqrt(x*x+z*z)-b.radius);
        if(edge<.42f*b.radius)e.after.raised=std::max<std::uint8_t>(e.after.raised,edge<.22f*b.radius ? 2 : 1);
    }
    for(Cell& e:cells)e.low=e.after.Layers();
    relax(false);
    for(int j=j0;j<=j1;++j)for(int i=i0;i<=i1;++i) {
        Cell& e=at(i,j);
        if(!e.ground || !e.dig)continue;
        if(e.low>e.after.Layers()) {
            if(e.low<=0)e.after.raised=static_cast<std::uint8_t>(-e.low);
            else e.after=VoxelColumn{static_cast<std::uint16_t>(e.low),0};
        }
        if(b.opening && e.after.removed>e.before.removed)
            e.after.loose=static_cast<std::uint8_t>(std::min(255,e.after.removed-e.before.removed+e.before.loose));
        if(e.after==e.before)continue;
        const std::uint32_t key=Key(i,j);
        if(e.after.Layers() || e.after.fracture)depths[key]=e.after;
        else depths.erase(key);
        c.digestDelta^=ColumnHash(key,e.before)^ColumnHash(key,e.after);
        c.keys.push_back(key);
        if(e.after.Layers()!=e.before.Layers())c.surfaceKeys.push_back(key);
        if(c.points==0){c.i0=c.i1=i;c.j0=c.j1=j;}
        c.i0=std::min(c.i0,i);c.i1=std::max(c.i1,i);c.j0=std::min(c.j0,j);c.j1=std::max(c.j1,j);
        ++c.points;
        c.deepest=std::max(c.deepest,e.after.Depth());
    }
    return c;
}

// Coordinate-only callers can sample an analytic surface without needing the field indices.
template<class Ground,class NoDigFn>
Changed Dig(Depths& depths,const Grid& g,const Blast& b,float centreDepth,Ground ground,NoDigFn noDig) {
    return DigGrid(depths,g,b,centreDepth,[&](int,int,float x,float z,float* y){return ground(x,z,y);},noDig);
}

// The grid state's digest, independent of the map's iteration order: what two machines compare.
inline std::uint64_t DepthsHash(const Depths& d) noexcept {
    std::uint64_t h=0;
    for(const auto& e:d)h^=ColumnHash(e.first,e.second);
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

// The height at (x, z) of triangle a b c seen from above, false off it (a vertical one: off).
inline bool OnTriangle(const float* a,const float* b,const float* c,float x,float z,float* h) noexcept {
    const float d=(b[0]-a[0])*(c[2]-a[2])-(c[0]-a[0])*(b[2]-a[2]);
    if(std::fabs(d)<1e-12f)return false;
    const float u=((x-a[0])*(c[2]-a[2])-(c[0]-a[0])*(z-a[2]))/d;
    const float w=((b[0]-a[0])*(z-a[2])-(x-a[0])*(b[2]-a[2]))/d;
    const float e=-1e-5f;
    if(u<e || w<e || u+w>1.0f-e)return false;
    *h=a[1]+u*(b[1]-a[1])+w*(c[1]-a[1]);
    return true;
}
// The ground under a point is the LOWEST triangle over it: the installer lays the field CLEAR under the lowest
// collision surface (pylib/map_underlay.py), so of a cave's floor, its upper ledges and its ceiling (IG_CAVE01: up to
// four layers over one point, live 2026-12-02) only the floor is the field's; the highest is a ceiling 15 m and more
// over it, never within kFieldMismatch of the field (none of 25 058 multi-layer samples of IG_CAVE01's block is).
// The ground's height at (x, z) on a triangle list, false off every triangle (the lowest when several cover it).
inline bool SurfaceOn(const std::vector<Vertex>& v,const std::vector<std::uint16_t>& idx,float x,float z,float* y) noexcept {
    bool any=false;
    for(std::size_t t=0;t+2<idx.size();t+=3) {
        if(idx[t]>=v.size() || idx[t+1]>=v.size() || idx[t+2]>=v.size())continue;
        float h=0.0f;
        if(!OnTriangle(v[idx[t]].p,v[idx[t+1]].p,v[idx[t+2]].p,x,z,&h))continue;
        if(!any || h<*y){*y=h;any=true;}
    }
    return any;
}

// A placement may have hundreds of leaves. Bin their padded boxes as well as the triangles inside each leaf.
// Large overlapping leaves are kept once; an index stores at most 16 entries per leaf regardless of its extent.
struct LeafBounds {
    float x0,z0,x1,z1;
    bool Valid() const noexcept { return std::isfinite(x0) && std::isfinite(z0) && std::isfinite(x1) && std::isfinite(z1) && x0<=x1 && z0<=z1; }
    bool Contains(float x,float z) const noexcept { return x>=x0 && z>=z0 && x<=x1 && z<=z1; }
};
// Blasts can revisit the same grid coordinates hundreds of times. Cache only undeformed render heights, including
// misses. Tile collisions discard cached work and have no effect on the returned height. At most 16 KiB of heights.
class GridSurfaceCache {
    static constexpr unsigned side=8,capacity=64;
    struct Tile { std::uint32_t id=UINT32_MAX;std::array<float,side*side> heights{}; };
    std::vector<Tile> slots;
    std::uint32_t pitch=0;
    bool direct=false;
public:
    void Reset(const Grid& g) {
        pitch=(static_cast<unsigned>(g.nx)+side-1)/side;
        const unsigned rows=(static_cast<unsigned>(g.nz)+side-1)/side;
        const unsigned count=pitch*rows;
        direct=count<=capacity;
        slots.assign(std::min(capacity,count),Tile{});
    }
    template<class Read> float At(int i,int j,Read read) {
        const auto x=static_cast<unsigned>(i),z=static_cast<unsigned>(j);
        const unsigned tx=x/side,tz=z/side,id=tz*pitch+tx;
        Tile& tile=slots[direct ? id : (tx+tz*17u)%capacity];
        if(tile.id!=id){tile.id=id;tile.heights.fill(NAN);}
        float& h=tile.heights[(z%side)*side+x%side];
        if(std::isnan(h))h=read();
        return h;
    }
};
class LeafBoundsIndex {
    std::vector<LeafBounds> boxes;
    std::vector<std::vector<std::size_t>> bins;
    std::vector<std::size_t> wide;
    LeafBounds extent{INFINITY,INFINITY,-INFINITY,-INFINITY};
    float scaleX=0,scaleZ=0;
    int nx=0,nz=0;
    static int Cell(float v,float origin,float scale,int count) noexcept {
        return static_cast<int>(std::clamp((v-origin)*scale,0.0f,static_cast<float>(count-1)));
    }
public:
    explicit LeafBoundsIndex(std::vector<LeafBounds> bounds):boxes(std::move(bounds)) {
        if(boxes.empty())return;
        for(const auto& b:boxes) {
            if(!b.Valid())continue;
            extent.x0=std::min(extent.x0,b.x0);extent.z0=std::min(extent.z0,b.z0);
            extent.x1=std::max(extent.x1,b.x1);extent.z1=std::max(extent.z1,b.z1);
        }
        if(boxes.size()<=8 || !extent.Valid())return;
        const double dx=std::max(1e-3,static_cast<double>(extent.x1)-extent.x0);
        const double dz=std::max(1e-3,static_cast<double>(extent.z1)-extent.z0);
        const double count=static_cast<double>(boxes.size());
        nx=static_cast<int>(std::clamp(std::ceil(std::sqrt(count*dx/dz)),1.0,64.0));
        nz=static_cast<int>(std::clamp(std::ceil(std::sqrt(count*dz/dx)),1.0,64.0));
        scaleX=static_cast<float>(nx/dx);scaleZ=static_cast<float>(nz/dz);
        bins.resize(static_cast<std::size_t>(nx*nz));
        for(std::size_t k=0;k<boxes.size();++k) {
            const auto& b=boxes[k];
            if(!b.Valid())continue;
            const int i0=Cell(b.x0,extent.x0,scaleX,nx),i1=Cell(b.x1,extent.x0,scaleX,nx);
            const int j0=Cell(b.z0,extent.z0,scaleZ,nz),j1=Cell(b.z1,extent.z0,scaleZ,nz);
            if((i1-i0+1)*(j1-j0+1)>16){wide.push_back(k);continue;}
            for(int j=j0;j<=j1;++j)for(int i=i0;i<=i1;++i)bins[j*nx+i].push_back(k);
        }
    }
    template<class Visit> void At(float x,float z,Visit visit) const {
        if(!extent.Contains(x,z))return;
        const auto check=[&](std::size_t k){if(boxes[k].Contains(x,z))visit(k);};
        if(bins.empty()) {
            for(std::size_t k=0;k<boxes.size();++k)check(k);
            return;
        }
        const int i=Cell(x,extent.x0,scaleX,nx),j=Cell(z,extent.z0,scaleZ,nz);
        for(auto k:bins[j*nx+i])check(k);
        for(auto k:wide)check(k);
    }
};

// A leaf's triangles (every mesh's) bucketed on a uniform x / z grid, so the height under a point looks at the few
// triangles over its cell, not at every triangle of the leaf (a city block's ground mesh has ~24 000 of them and spans
// the map: the dig asked each one for each sample, live round 4 2026-12-01: 15..188 ms a blast). A triangle goes in
// every cell its x / z box meets, the box widened past OnTriangle's edge tolerance, so At gives exactly SurfaceOn's
// answer over all the meshes (the same triangles hold the point, the same arithmetic, the lowest taken).
struct SurfaceIndex {
    struct Ref { std::uint32_t mesh,at; };   // meshes[mesh][at..at+2]
    float x0=0.0f,z0=0.0f,cx=1.0f,cz=1.0f;
    std::int32_t nx=0,nz=0;
    std::vector<std::uint32_t> first;   // cell (i, j) = j * nx + i: refs [first[c], first[c + 1])
    std::vector<Ref> refs;

    static constexpr std::int32_t kMostCells=1024;   // a side at most
    // The widening of a triangle's box: OnTriangle takes a point up to 1e-5 of the triangle's size past its edges.
    static float Pad(float size) noexcept { return 1e-3f+1e-4f*size; }
    // The cell of a coordinate, clamped to the grid (floor is monotonic: a point inside a triangle's widened box falls
    // in one of the box's cells).
    static std::int32_t Cell(float v,float o,float c,std::int32_t n) noexcept {
        const float f=std::floor((v-o)/c);
        return f<0.0f ? 0 : f>=static_cast<float>(n-1) ? n-1 : static_cast<std::int32_t>(f);
    }

    void Build(const std::vector<Vertex>& v,const std::vector<std::vector<std::uint16_t>>& meshes) {
        *this=SurfaceIndex{};
        struct Box { float lo[2],hi[2]; Ref r; };
        std::vector<Box> boxes;
        float lo[2]={INFINITY,INFINITY},hi[2]={-INFINITY,-INFINITY};
        for(std::size_t m=0;m<meshes.size();++m) {
            const std::vector<std::uint16_t>& idx=meshes[m];
            for(std::size_t t=0;t+2<idx.size();t+=3) {
                if(idx[t]>=v.size() || idx[t+1]>=v.size() || idx[t+2]>=v.size())continue;
                const float* a=v[idx[t]].p;const float* b=v[idx[t+1]].p;const float* c=v[idx[t+2]].p;
                if(std::fabs((b[0]-a[0])*(c[2]-a[2])-(c[0]-a[0])*(b[2]-a[2]))<1e-12f)continue;   // never OnTriangle
                Box x{};
                x.lo[0]=std::min({a[0],b[0],c[0]});x.hi[0]=std::max({a[0],b[0],c[0]});
                x.lo[1]=std::min({a[2],b[2],c[2]});x.hi[1]=std::max({a[2],b[2],c[2]});
                if(!std::isfinite(x.lo[0]+x.hi[0]+x.lo[1]+x.hi[1]))continue;
                const float pad=Pad(std::max(x.hi[0]-x.lo[0],x.hi[1]-x.lo[1]));
                for(int k=0;k<2;++k){x.lo[k]-=pad;x.hi[k]+=pad;lo[k]=std::min(lo[k],x.lo[k]);hi[k]=std::max(hi[k],x.hi[k]);}
                x.r={static_cast<std::uint32_t>(m),static_cast<std::uint32_t>(t)};
                boxes.push_back(x);
            }
        }
        if(boxes.empty())return;
        // about one triangle a cell, the cells as square as the box allows
        const float ex=std::max(hi[0]-lo[0],1e-3f),ez=std::max(hi[1]-lo[1],1e-3f);
        const double side=std::sqrt(static_cast<double>(boxes.size())/(static_cast<double>(ex)*static_cast<double>(ez)));
        nx=static_cast<std::int32_t>(std::clamp<double>(std::ceil(static_cast<double>(ex)*side),1.0,kMostCells));
        nz=static_cast<std::int32_t>(std::clamp<double>(std::ceil(static_cast<double>(ez)*side),1.0,kMostCells));
        x0=lo[0];z0=lo[1];cx=ex/static_cast<float>(nx);cz=ez/static_cast<float>(nz);
        const std::size_t cols=static_cast<std::size_t>(nx);
        std::vector<std::uint32_t> at(cols*static_cast<std::size_t>(nz)+1,0);
        for(const Box& b:boxes)
            for(std::int32_t j=Cell(b.lo[1],z0,cz,nz);j<=Cell(b.hi[1],z0,cz,nz);++j)
                for(std::int32_t i=Cell(b.lo[0],x0,cx,nx);i<=Cell(b.hi[0],x0,cx,nx);++i)
                    ++at[static_cast<std::size_t>(j)*cols+static_cast<std::size_t>(i)+1];
        for(std::size_t c=1;c<at.size();++c)at[c]+=at[c-1];
        first=at;
        refs.resize(at.back());
        for(const Box& b:boxes)
            for(std::int32_t j=Cell(b.lo[1],z0,cz,nz);j<=Cell(b.hi[1],z0,cz,nz);++j)
                for(std::int32_t i=Cell(b.lo[0],x0,cx,nx);i<=Cell(b.hi[0],x0,cx,nx);++i)
                    refs[at[static_cast<std::size_t>(j)*cols+static_cast<std::size_t>(i)]++]=b.r;
    }
    // The lowest of the leaf's triangles over (x, z) (SurfaceOn over every mesh), false off them all.
    bool At(const std::vector<Vertex>& v,const std::vector<std::vector<std::uint16_t>>& meshes,float x,float z,
            float* y) const noexcept {
        if(!nx || !std::isfinite(x) || !std::isfinite(z))return false;
        const std::size_t c=static_cast<std::size_t>(Cell(z,z0,cz,nz))*static_cast<std::size_t>(nx)+
                            static_cast<std::size_t>(Cell(x,x0,cx,nx));
        bool any=false;
        for(std::uint32_t k=first[c];k<first[c+1];++k) {
            const Ref& r=refs[k];
            const std::vector<std::uint16_t>& idx=meshes[r.mesh];
            float h=0.0f;
            if(!OnTriangle(v[idx[r.at]].p,v[idx[r.at+1]].p,v[idx[r.at+2]].p,x,z,&h))continue;
            if(!any || h<*y){*y=h;any=true;}
        }
        return any;
    }
};

// Whether triangle a b c is the ground the field lies under, not a layer over it (a ledge, a ceiling, a roof over a
// tunnel): at its centroid nothing is lower than it. `lowest(x, z, &y)`: the lowest triangle over a point of all the
// placement's ground meshes (Surface). Only the ground is sunk by a rebuild: the field is dug under the lowest layer,
// and a layer over it sunk with it would open a hole in a ceiling over an undug floor.
constexpr float kSameLayer=1e-2f;   // m a triangle may lie over the lowest at its centroid and still be it (rounding)
template<class Lowest>
bool IsGround(const float* a,const float* b,const float* c,Lowest lowest) {
    const float x=(a[0]+b[0]+c[0])/3.0f,y=(a[1]+b[1]+c[1])/3.0f,z=(a[2]+b[2]+c[2])/3.0f;
    float low=0.0f;
    return !lowest(x,z,&low) || y<=low+kSameLayer;
}
struct EveryTriangle { bool operator()(const float*,const float*,const float*) const noexcept { return true; } };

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
// `ground(a, b, c)` (IsGround) picks the triangles to sink: any other one keeps its indices. The leaf's vertices are in
// the piece's model space, as the grid. The stock inputs are u16, the render output can use native u32 indices.
template<class Index,class OnGround>
bool Rebuild(const std::vector<Vertex>& verts,const std::vector<std::vector<std::uint16_t>>& meshes,const Grid& g,
             const Depths& depths,std::vector<Vertex>& outVerts,std::vector<std::vector<Index>>& outMeshes,
             OnGround ground,const Carve* carve=nullptr) {
    using detail::P2;
    outVerts=verts;
    outMeshes.assign(meshes.size(),{});
    const std::size_t firstNew=verts.size();
    std::map<std::pair<std::int64_t,std::int64_t>,std::uint32_t> weld;
    std::vector<float> acc;   // normals of the new vertices, 3 a vertex
    auto vertexAt=[&](float x,float z,float y)->std::int64_t {
        const std::pair<std::int64_t,std::int64_t> k{std::llround(static_cast<double>(x)*1000.0),std::llround(static_cast<double>(z)*1000.0)};
        if(auto it=weld.find(k);it!=weld.end())return it->second;
        if(outVerts.size()>=std::numeric_limits<Index>::max())return -1;
        const std::uint32_t at=static_cast<std::uint32_t>(outVerts.size());
        outVerts.push_back(Vertex{{x,y,z},{0.0f,1.0f,0.0f}});
        acc.insert(acc.end(),{0.0f,0.0f,0.0f});
        weld.emplace(k,at);
        return at;
    };
    const FieldHeights* field=carve ? carve->field : nullptr;
    // the points of [i0, i1] x [j0, j1]: any dug (no field) / flat (Carve::Flat); any a layer goes at (Carve::Gone)
    auto touched=[&](std::int32_t i0,std::int32_t i1,std::int32_t j0,std::int32_t j1) {
        for(std::int32_t j=j0;j<=j1;++j)
            for(std::int32_t i=i0;i<=i1;++i)
                if(field ? carve->Flat(depths,i,j) : DepthOf(depths,i,j)>0.0f)return true;
        return false;
    };
    auto gone=[&](std::int32_t i0,std::int32_t i1,std::int32_t j0,std::int32_t j1) {
        for(std::int32_t j=j0;j<=j1;++j)for(std::int32_t i=i0;i<=i1;++i)if(carve->Gone(depths,i,j))return true;
        return false;
    };
    for(std::size_t m=0;m<meshes.size();++m) {
        const std::vector<std::uint16_t>& idx=meshes[m];
        auto& out=outMeshes[m];
        for(std::size_t t=0;t+2<idx.size();t+=3) {
            const std::uint16_t ia=idx[t],ib=idx[t+1],ic=idx[t+2];
            if(ia>=verts.size() || ib>=verts.size() || ic>=verts.size()){out.insert(out.end(),{ia,ib,ic});continue;}
            const float* A=verts[ia].p;const float* B=verts[ib].p;const float* C=verts[ic].p;
            const float minx=std::min({A[0],B[0],C[0]}),maxx=std::max({A[0],B[0],C[0]});
            const float minz=std::min({A[2],B[2],C[2]}),maxz=std::max({A[2],B[2],C[2]});
            const std::int32_t ci0=static_cast<std::int32_t>(std::floor((minx-g.x0)/g.sx)),ci1=static_cast<std::int32_t>(std::floor((maxx-g.x0)/g.sx));
            const std::int32_t cj0=static_cast<std::int32_t>(std::floor((minz-g.z0)/g.sz)),cj1=static_cast<std::int32_t>(std::floor((maxz-g.z0)/g.sz));
            const float det=(B[0]-A[0])*(C[2]-A[2])-(C[0]-A[0])*(B[2]-A[2]);
            if(std::fabs(det)<1e-9f || !touched(ci0,ci1+1,cj0,cj1+1) ||
               (field && !carve->rim && !(TriangleGap(*field,g,A,B,C)<=kGapMost))){out.insert(out.end(),{ia,ib,ic});continue;}
            if(!ground(A,B,C)) {   // a layer over the ground: its instance is turned off over a crater, so it goes with it
                if(!field || !(TriangleGap(*field,g,A,B,C)<=kGapMost) || !gone(ci0,ci1+1,cj0,cj1+1))out.insert(out.end(),{ia,ib,ic});
                continue;
            }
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
                    struct Tri { P2 p[3]; std::int32_t i[3],j[3]; };
                    const std::int32_t i1=ci+1,j1=cj+1;
                    const Tri tris[2]={kFold ? Tri{{{x0,z0},{x1,z0},{x1,z1}},{ci,i1,i1},{cj,cj,j1}} : Tri{{{x0,z0},{x1,z0},{x0,z1}},{ci,i1,ci},{cj,cj,j1}},
                                       kFold ? Tri{{{x0,z0},{x1,z1},{x0,z1}},{ci,i1,ci},{cj,j1,j1}} : Tri{{{x1,z0},{x1,z1},{x0,z1}},{i1,i1,ci},{cj,j1,j1}}};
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
                            const float l[3]={1.0f-l1-l2,l1,l2};
                            const std::int64_t id=vertexAt(q.x,q.z,CarvedY(depths,carve,w.i,w.j,l,planeY(q.x,q.z)));
                            if(id<0)return false;
                            if(ids.empty() || ids.back()!=id)ids.push_back(id);
                        }
                        if(ids.size()>1 && ids.front()==ids.back())ids.pop_back();
                        for(std::size_t k=1;k+1<ids.size();++k) {
                            const std::int64_t a=ids[0],b=ids[k],c=ids[k+1];
                            if(a==b || b==c || a==c)continue;
                            out.insert(out.end(),{static_cast<Index>(a),static_cast<Index>(b),static_cast<Index>(c)});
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
template<class Index>
bool Rebuild(const std::vector<Vertex>& verts,const std::vector<std::vector<std::uint16_t>>& meshes,const Grid& g,
             const Depths& depths,std::vector<Vertex>& outVerts,std::vector<std::vector<Index>>& outMeshes) {
    return Rebuild(verts,meshes,g,depths,outVerts,outMeshes,EveryTriangle{});
}

// ------------------------------------------------------------------------------------- model block meshes (MDB)
// A city block's ground mesh as its MDB has it (docs/re/map-redesign-re-mdxground.md): vertices of `stride` bytes laid
// out by the layout's elements, a u16 triangle list. The run time copies it while the game builds it (0x1106050) and
// uploads RebuildMdb's bytes as they are, so every element the shader reads survives the cut.
namespace mdb {
constexpr std::uint32_t kFloat4=1,kFloat3=4,kHalf4=7,kFloat2=12,kUbyte4=21;
enum Role : std::uint8_t { kOther,kPosition,kNormal,kTangent,kBinormal };
struct Elem { std::uint32_t format=0,offset=0; Role role=kOther; };
template<class Index>
struct IndexedMesh {
    std::uint32_t stride=0;
    std::vector<Elem> elems;
    std::vector<unsigned char> bytes;   // vertices * stride
    std::vector<Index> tris;
    std::uint32_t Verts() const noexcept { return stride ? static_cast<std::uint32_t>(bytes.size()/stride) : 0; }
};
using Mesh=IndexedMesh<std::uint16_t>;
using RenderMesh=IndexedMesh<std::uint32_t>;
// The element's size in bytes, 0 for a format this code does not know.
inline std::uint32_t Size(std::uint32_t format) noexcept {
    switch(format){case kFloat4:return 16;case kFloat3:return 12;case kHalf4:return 8;case kFloat2:return 8;case kUbyte4:return 4;default:return 0;}
}
// The role a layout name gives (any case: the stock files write both "position" and "POSITION").
inline Role RoleOf(const char* name) noexcept {
    char s[16]={};
    for(int k=0;k<15 && name[k];++k)s[k]=static_cast<char>(name[k]>='A' && name[k]<='Z' ? name[k]-'A'+'a' : name[k]);
    if(!std::strcmp(s,"position"))return kPosition;
    if(!std::strcmp(s,"normal"))return kNormal;
    if(!std::strcmp(s,"tangent"))return kTangent;
    if(!std::strcmp(s,"binormal"))return kBinormal;
    return kOther;
}
inline float HalfToFloat(std::uint16_t h) noexcept {
    const std::uint32_t sign=static_cast<std::uint32_t>(h&0x8000u)<<16,e=(h>>10)&0x1Fu,m=h&0x3FFu;
    std::uint32_t bits;
    if(e==0) {
        const float f=static_cast<float>(m)*(1.0f/16777216.0f);   // m x 2^-24, exact
        std::memcpy(&bits,&f,4);
        bits|=sign;
    } else if(e==31)bits=sign|0x7F800000u|(m<<13);
    else bits=sign|((e+112u)<<23)|(m<<13);
    float f;
    std::memcpy(&f,&bits,4);
    return f;
}
// Round to nearest, ties to even (numpy's float16, what the installer's bounds come from).
inline std::uint16_t FloatToHalf(float f) noexcept {
    std::uint32_t x;
    std::memcpy(&x,&f,4);
    const std::uint32_t sign=(x>>16)&0x8000u,ax=x&0x7FFFFFFFu;
    if(ax>0x7F800000u)return static_cast<std::uint16_t>(sign|0x7E00u);   // NaN
    if(ax>=0x477FF000u)return static_cast<std::uint16_t>(sign|0x7C00u);  // rounds past 65504: infinity
    std::uint32_t out,rem,half;
    if(ax<0x38800000u) {                                                // under 2^-14: a subnormal (or 0)
        if(ax<0x33000000u)return static_cast<std::uint16_t>(sign);
        const std::uint32_t e=ax>>23,m=(ax&0x7FFFFFu)|0x800000u,sh=126u-e;   // value / 2^-24 = m >> (126 - e)
        out=m>>sh;rem=m&((1u<<sh)-1u);half=1u<<(sh-1u);
    } else {
        out=(((ax>>23)-112u)<<10)|((ax&0x7FFFFFu)>>13);
        rem=ax&0x1FFFu;half=0x1000u;
    }
    if(rem>half || (rem==half && (out&1u)))++out;   // a carry into the exponent is right
    return static_cast<std::uint16_t>(sign|out);
}
// The element's numbers (up to 4, the rest 0); false for one not blended (ubyte4: blend indices / weights).
inline bool Read(const unsigned char* v,const Elem& e,float out[4]) noexcept {
    out[0]=out[1]=out[2]=out[3]=0.0f;
    const unsigned char* p=v+e.offset;
    switch(e.format) {
    case kFloat4:std::memcpy(out,p,16);return true;
    case kFloat3:std::memcpy(out,p,12);return true;
    case kFloat2:std::memcpy(out,p,8);return true;
    case kHalf4:
        for(int k=0;k<4;++k){std::uint16_t h;std::memcpy(&h,p+2*k,2);out[k]=HalfToFloat(h);}
        return true;
    default:return false;
    }
}
inline void Write(unsigned char* v,const Elem& e,const float in[4]) noexcept {
    unsigned char* p=v+e.offset;
    switch(e.format) {
    case kFloat4:std::memcpy(p,in,16);break;
    case kFloat3:std::memcpy(p,in,12);break;
    case kFloat2:std::memcpy(p,in,8);break;
    case kHalf4:
        for(int k=0;k<4;++k){const std::uint16_t h=FloatToHalf(in[k]);std::memcpy(p+2*k,&h,2);}
        break;
    default:break;
    }
}
template<class Index>
const Elem* Find(const IndexedMesh<Index>& m,Role r) noexcept {
    for(const Elem& e:m.elems)if(e.role==r)return &e;
    return nullptr;
}
// A layout RebuildMdb can cut: a float3 / half4 position, every element of a known format inside the stride, whole
// vertices, indices inside them.
inline bool Cuttable(const Mesh& m) noexcept {
    const Elem* pos=Find(m,kPosition);
    if(!pos || (pos->format!=kFloat3 && pos->format!=kHalf4) || !m.stride || m.bytes.size()%m.stride || m.tris.size()%3)return false;
    for(const Elem& e:m.elems)if(!Size(e.format) || e.offset+Size(e.format)>m.stride)return false;
    const std::uint32_t n=m.Verts();
    for(std::uint16_t i:m.tris)if(i>=n)return false;
    return true;
}
// p (mesh-local) -> model by MeshLeaf::m: model = x m[0..2] + y m[3..5] + z m[6..8] + m[9..11].
inline void ToModel(const float* t,const float* p,float* out) noexcept {
    for(int k=0;k<3;++k)out[k]=p[0]*t[k]+p[1]*t[3+k]+p[2]*t[6+k]+t[9+k];
}
// Every vertex in the model's space (positions by ToModel, normals by the 3x3 part), what Surface and FindField read.
inline std::vector<Vertex> ModelVertices(const Mesh& m,const float* t) {
    std::vector<Vertex> out(m.Verts());
    const Elem* pos=Find(m,kPosition);
    const Elem* nor=Find(m,kNormal);
    if(!pos)return {};
    for(std::size_t v=0;v<out.size();++v) {
        const unsigned char* b=m.bytes.data()+v*m.stride;
        float p[4],n[4]={0.0f,1.0f,0.0f,0.0f};
        Read(b,*pos,p);
        if(nor)Read(b,*nor,n);
        ToModel(t,p,out[v].p);
        for(int k=0;k<3;++k)out[v].n[k]=n[0]*t[k]+n[1]*t[3+k]+n[2]*t[6+k];
    }
    return out;
}
// The inverse of MeshLeaf::m's 3x3 part, row-major (local = inv x (model - m[9..11])); false when singular.
inline bool Invert(const float* t,float* inv) noexcept {
    const double a=t[0],b=t[3],c=t[6],d=t[1],e=t[4],f=t[7],g=t[2],h=t[5],i=t[8];   // row-major M: model = M local
    const double det=a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g);
    if(!(std::fabs(det)>1e-12))return false;
    const double r[9]={(e*i-f*h)/det,(c*h-b*i)/det,(b*f-c*e)/det,
                       (f*g-d*i)/det,(a*i-c*g)/det,(c*d-a*f)/det,
                       (d*h-e*g)/det,(b*g-a*h)/det,(a*e-b*d)/det};
    for(int k=0;k<9;++k)inv[k]=static_cast<float>(r[k]);
    return true;
}
}  // namespace mdb

namespace detail {
// `poly` clipped to the half plane a x + b z <= c, its orientation kept.
inline void ClipHalf(std::vector<P2>& poly,float a,float b,float c) {
    std::vector<P2> in;
    in.swap(poly);
    for(std::size_t k=0;k<in.size();++k) {
        const P2 p=in[k],q=in[(k+1)%in.size()];
        const float dp=a*p.x+b*p.z-c,dq=a*q.x+b*q.z-c;
        if(dp<=0.0f)poly.push_back(p);
        if((dp<=0.0f)!=(dq<=0.0f)) {
            const float s=dp/(dp-dq);
            poly.push_back({p.x+s*(q.x-p.x),p.z+s*(q.z-p.z)});
        }
    }
}
inline float Area(const std::vector<P2>& poly) noexcept {
    float a=0.0f;
    for(std::size_t k=1;k+1<poly.size();++k)a+=Cross(poly[0],poly[k],poly[k+1]);
    return a;
}
}  // namespace detail

// A model block's mesh rebuilt over the dug points. `model`: src's vertices in the model's space (mdb::ModelVertices
// with `t` = MeshLeaf::m); the grid and depths are the model's. Out: `out` starts with src's vertices as they were; a
// triangle with no dug grid corner under its box keeps its indices; any other is cut in two parts. Inside R (the box
// of the grid cells its range covers that have a dug corner): its pieces on the grid triangles, sunk by the depth
// interpolated there. Outside R: at most four convex pieces (x <= R's left, x >= R's right, the middle band below /
// above R), left where they were. A new vertex carries every element interpolated on the source triangle (ubyte4: the
// nearest corner's), its position written back in the mesh's own space; vertices are welded per source triangle by
// position (1 mm). A sunk vertex's normal is the area-weighted normal of the sunk triangles at its position (all
// source triangles together), its tangent / binormal made orthogonal to it. The list is padded with degenerate
// triangles to src's length at least, so a swapped draw's count only grows. `ground(a, b, c)` (IsGround, on the
// model's positions) picks the triangles to cut: any other one keeps its indices. False: the output index range, a layout
// mdb::Cuttable refuses, or a singular `t`.
template<class Index,class OnGround>
bool RebuildMdb(const mdb::Mesh& src,const std::vector<Vertex>& model,const float* t,const Grid& g,
                const Depths& depths,mdb::IndexedMesh<Index>& out,OnGround ground,const Carve* carve=nullptr) {
    using detail::P2;
    float inv[9];
    if(!mdb::Cuttable(src) || model.size()!=src.Verts() || !mdb::Invert(t,inv))return false;
    out.stride=src.stride;
    out.elems=src.elems;
    out.bytes=src.bytes;
    out.tris.clear();
    const mdb::Elem* pos=mdb::Find(src,mdb::kPosition);
    const mdb::Elem* nor=mdb::Find(src,mdb::kNormal);
    const std::size_t stride=src.stride;
    using Key2=std::pair<std::int64_t,std::int64_t>;
    auto keyOf=[](float x,float z){ return Key2{std::llround(static_cast<double>(x)*1000.0),std::llround(static_cast<double>(z)*1000.0)}; };
    std::vector<std::uint32_t> sunkVerts;
    std::map<Key2,std::array<float,3>> normals;   // model xz -> the sunk triangles' summed normal
    const FieldHeights* field=carve ? carve->field : nullptr;
    // the points of [i0, i1] x [j0, j1]: any dug (no field) / flat (Carve::Flat); any a layer goes at (Carve::Gone)
    auto touched=[&](std::int32_t i0,std::int32_t i1,std::int32_t j0,std::int32_t j1) {
        for(std::int32_t j=j0;j<=j1;++j)
            for(std::int32_t i=i0;i<=i1;++i)
                if(field ? carve->Flat(depths,i,j) : DepthOf(depths,i,j)>0.0f)return true;
        return false;
    };
    auto gone=[&](std::int32_t i0,std::int32_t i1,std::int32_t j0,std::int32_t j1) {
        for(std::int32_t j=j0;j<=j1;++j)for(std::int32_t i=i0;i<=i1;++i)if(carve->Gone(depths,i,j))return true;
        return false;
    };
    for(std::size_t tri=0;tri<src.tris.size();tri+=3) {
        const std::uint16_t ia=src.tris[tri],ib=src.tris[tri+1],ic=src.tris[tri+2];
        const float* A=model[ia].p;
        const float* B=model[ib].p;
        const float* C=model[ic].p;
        const float minx=std::min({A[0],B[0],C[0]}),maxx=std::max({A[0],B[0],C[0]});
        const float minz=std::min({A[2],B[2],C[2]}),maxz=std::max({A[2],B[2],C[2]});
        const std::int32_t ci0=static_cast<std::int32_t>(std::floor((minx-g.x0)/g.sx)),ci1=static_cast<std::int32_t>(std::floor((maxx-g.x0)/g.sx));
        const std::int32_t cj0=static_cast<std::int32_t>(std::floor((minz-g.z0)/g.sz)),cj1=static_cast<std::int32_t>(std::floor((maxz-g.z0)/g.sz));
        const float det=(B[0]-A[0])*(C[2]-A[2])-(C[0]-A[0])*(B[2]-A[2]);
        if(std::fabs(det)<1e-9f || !touched(ci0,ci1+1,cj0,cj1+1) ||
           (field && !carve->rim && !(TriangleGap(*field,g,A,B,C)<=kGapMost))) {   // a wall (no xz extent), away from the dug points, or high over the field
            out.tris.insert(out.tris.end(),{ia,ib,ic});
            continue;
        }
        if(!ground(A,B,C)) {   // a layer over the ground: its instance is turned off over a crater, so it goes with it
            if(!field || !(TriangleGap(*field,g,A,B,C)<=kGapMost) || !gone(ci0,ci1+1,cj0,cj1+1))out.tris.insert(out.tris.end(),{ia,ib,ic});
            continue;
        }
        std::int32_t di0=ci1,di1=ci0,dj0=cj1,dj1=cj0;
        for(std::int32_t cj=cj0;cj<=cj1;++cj)
            for(std::int32_t ci=ci0;ci<=ci1;++ci)
                if(touched(ci,ci+1,cj,cj+1)){di0=std::min(di0,ci);di1=std::max(di1,ci);dj0=std::min(dj0,cj);dj1=std::max(dj1,cj);}
        const float rx0=g.x0+static_cast<float>(di0)*g.sx,rx1=g.x0+static_cast<float>(di1+1)*g.sx;
        const float rz0=g.z0+static_cast<float>(dj0)*g.sz,rz1=g.z0+static_cast<float>(dj1+1)*g.sz;
        const unsigned char* va=src.bytes.data()+ia*stride;
        const unsigned char* vb=src.bytes.data()+ib*stride;
        const unsigned char* vc=src.bytes.data()+ic*stride;
        std::map<Key2,std::uint32_t> weld;
        auto planeY=[&](float x,float z) {
            const float u=((x-A[0])*(C[2]-A[2])-(C[0]-A[0])*(z-A[2]))/det,w=((B[0]-A[0])*(z-A[2])-(x-A[0])*(B[2]-A[2]))/det;
            return A[1]+u*(B[1]-A[1])+w*(C[1]-A[1]);
        };
        auto vertexAt=[&](float x,float z,float y,bool sunk)->std::int64_t {
            const Key2 k=keyOf(x,z);
            if(auto it=weld.find(k);it!=weld.end())return it->second;
            const std::size_t at=out.bytes.size()/stride;
            if(at>=std::numeric_limits<Index>::max())return -1;
            const float u=((x-A[0])*(C[2]-A[2])-(C[0]-A[0])*(z-A[2]))/det;   // weight of B
            const float w=((B[0]-A[0])*(z-A[2])-(x-A[0])*(B[2]-A[2]))/det;   // weight of C
            const float l=1.0f-u-w;
            out.bytes.resize(out.bytes.size()+stride);
            unsigned char* v=out.bytes.data()+at*stride;
            std::memcpy(v,l>=u && l>=w ? va : u>=w ? vb : vc,stride);   // what is not blended: the nearest corner's
            for(const mdb::Elem& e:src.elems) {
                float a[4],b[4],c[4],r[4];
                if(!mdb::Read(va,e,a))continue;
                mdb::Read(vb,e,b);
                mdb::Read(vc,e,c);
                for(int q=0;q<4;++q)r[q]=l*a[q]+u*b[q]+w*c[q];
                if(&e==pos) {
                    const float d[3]={x-t[9],y-t[10],z-t[11]};
                    for(int q=0;q<3;++q)r[q]=inv[q*3]*d[0]+inv[q*3+1]*d[1]+inv[q*3+2]*d[2];
                }
                mdb::Write(v,e,r);
            }
            if(sunk)sunkVerts.push_back(static_cast<std::uint32_t>(at));
            weld.emplace(k,static_cast<std::uint32_t>(at));
            return static_cast<std::int64_t>(at);
        };
        // the polygon's vertices (false: outside the chosen index range), consecutive repeats dropped
        // `ci` / `cj`: the grid triangle's corners (null: outside R, left where it was)
        auto idsOf=[&](const std::vector<P2>& poly,const std::int32_t* ci,const std::int32_t* cj,const P2* win,float wd,bool sunk,
                       std::vector<std::int64_t>& ids) {
            ids.clear();
            for(const P2& q:poly) {
                float y=planeY(q.x,q.z);
                if(ci) {
                    const float l1=detail::Cross(win[0],q,win[2])/wd,l2=detail::Cross(win[0],win[1],q)/wd;
                    const float l[3]={1.0f-l1-l2,l1,l2};
                    y=CarvedY(depths,carve,ci,cj,l,y);
                }
                const std::int64_t id=vertexAt(q.x,q.z,y,sunk);
                if(id<0)return false;
                if(ids.empty() || ids.back()!=id)ids.push_back(id);
            }
            if(ids.size()>1 && ids.front()==ids.back())ids.pop_back();
            return true;
        };
        std::vector<std::int64_t> ids;
        auto fan=[&](bool sunk) {
            for(std::size_t k=1;k+1<ids.size();++k) {
                const std::int64_t abc[3]={ids[0],ids[k],ids[k+1]};
                if(abc[0]==abc[1] || abc[1]==abc[2] || abc[0]==abc[2])continue;
                for(std::int64_t i:abc)out.tris.push_back(static_cast<Index>(i));
                if(!sunk)continue;
                float p3[3][3];
                for(int q=0;q<3;++q) {
                    float lp[4];
                    mdb::Read(out.bytes.data()+static_cast<std::size_t>(abc[q])*stride,*pos,lp);
                    mdb::ToModel(t,lp,p3[q]);
                }
                const float e1[3]={p3[1][0]-p3[0][0],p3[1][1]-p3[0][1],p3[1][2]-p3[0][2]};
                const float e2[3]={p3[2][0]-p3[0][0],p3[2][1]-p3[0][1],p3[2][2]-p3[0][2]};
                float n[3]={e1[1]*e2[2]-e1[2]*e2[1],e1[2]*e2[0]-e1[0]*e2[2],e1[0]*e2[1]-e1[1]*e2[0]};
                if(n[1]<0.0f)for(float& c:n)c=-c;   // ground faces up whichever way the source winds
                for(int q=0;q<3;++q) {
                    std::array<float,3>& acc=normals[keyOf(p3[q][0],p3[q][2])];
                    for(int r=0;r<3;++r)acc[static_cast<std::size_t>(r)]+=n[r];
                }
            }
        };
        // outside R
        constexpr float kInf=3.0e38f;
        struct Band { float x0,x1,z0,z1; };
        const Band bands[4]={{-kInf,rx0,-kInf,kInf},{rx1,kInf,-kInf,kInf},{rx0,rx1,-kInf,rz0},{rx0,rx1,rz1,kInf}};
        for(const Band& k:bands) {
            std::vector<P2> poly={{A[0],A[2]},{B[0],B[2]},{C[0],C[2]}};
            if(k.x0>-kInf)detail::ClipHalf(poly,-1.0f,0.0f,-k.x0);
            if(k.x1<kInf)detail::ClipHalf(poly,1.0f,0.0f,k.x1);
            if(k.z0>-kInf)detail::ClipHalf(poly,0.0f,-1.0f,-k.z0);
            if(k.z1<kInf)detail::ClipHalf(poly,0.0f,1.0f,k.z1);
            if(poly.size()<3 || std::fabs(detail::Area(poly))<1e-6f)continue;
            if(!idsOf(poly,nullptr,nullptr,nullptr,1.0f,false,ids))return false;
            fan(false);
        }
        // inside R: the grid triangles of every cell
        for(std::int32_t cj=dj0;cj<=dj1;++cj)
            for(std::int32_t ci=di0;ci<=di1;++ci) {
                const float x0=g.x0+static_cast<float>(ci)*g.sx,z0=g.z0+static_cast<float>(cj)*g.sz;
                const float x1=x0+g.sx,z1=z0+g.sz;
                struct Tri { P2 p[3]; std::int32_t i[3],j[3]; };
                const std::int32_t i1=ci+1,j1=cj+1;
                const Tri cell[2]={kFold ? Tri{{{x0,z0},{x1,z0},{x1,z1}},{ci,i1,i1},{cj,cj,j1}} : Tri{{{x0,z0},{x1,z0},{x0,z1}},{ci,i1,ci},{cj,cj,j1}},
                                   kFold ? Tri{{{x0,z0},{x1,z1},{x0,z1}},{ci,i1,ci},{cj,j1,j1}} : Tri{{{x1,z0},{x1,z1},{x0,z1}},{i1,i1,ci},{cj,j1,j1}}};
                for(const Tri& w:cell) {
                    std::vector<P2> poly={{A[0],A[2]},{B[0],B[2]},{C[0],C[2]}};
                    detail::Clip(poly,w.p,3);
                    if(poly.size()<3 || std::fabs(detail::Area(poly))<1e-6f)continue;
                    if(!idsOf(poly,w.i,w.j,w.p,detail::Cross(w.p[0],w.p[1],w.p[2]),true,ids))return false;
                    fan(true);
                }
            }
    }
    if(nor) {
        for(std::uint32_t at:sunkVerts) {
            unsigned char* v=out.bytes.data()+static_cast<std::size_t>(at)*stride;
            float lp[4],mp[3];
            mdb::Read(v,*pos,lp);
            mdb::ToModel(t,lp,mp);
            const auto it=normals.find(keyOf(mp[0],mp[2]));
            if(it==normals.end())continue;
            float n[3];
            for(int q=0;q<3;++q)n[q]=t[q*3]*it->second[0]+t[q*3+1]*it->second[1]+t[q*3+2]*it->second[2];   // M^T n
            const float len=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
            if(!(len>1e-12f))continue;
            for(float& c:n)c/=len;
            float old[4];
            mdb::Read(v,*nor,old);
            const float nn[4]={n[0],n[1],n[2],old[3]};
            mdb::Write(v,*nor,nn);
            for(const mdb::Elem& e:src.elems) {
                float a[4];
                if((e.role!=mdb::kTangent && e.role!=mdb::kBinormal) || !mdb::Read(v,e,a))continue;
                const float d=a[0]*n[0]+a[1]*n[1]+a[2]*n[2];
                float o[4]={a[0]-d*n[0],a[1]-d*n[1],a[2]-d*n[2],a[3]};
                const float lo=std::sqrt(o[0]*o[0]+o[1]*o[1]+o[2]*o[2]);
                if(!(lo>1e-6f))continue;
                for(int q=0;q<3;++q)o[q]/=lo;
                mdb::Write(v,e,o);
            }
        }
    }
    while(out.tris.size()<src.tris.size())out.tris.push_back(0);
    return true;
}
template<class Index>
bool RebuildMdb(const mdb::Mesh& src,const std::vector<Vertex>& model,const float* t,const Grid& g,
                const Depths& depths,mdb::IndexedMesh<Index>& out) {
    return RebuildMdb(src,model,t,g,depths,out,EveryTriangle{});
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
    float depth=0.0f;            // excavation work for this event, independent of accumulated depth
    bool opening=false,ridge=false,paving=false,reuse=false;
};
constexpr std::size_t kEventBytes=4+4+12+4+4+4+1;
inline void PutEvent(const Event& e,unsigned char* out) noexcept {
    std::memcpy(out,&e.seq,4);std::memcpy(out+4,&e.instance,4);std::memcpy(out+8,e.centre,12);
    std::memcpy(out+20,&e.radius,4);std::memcpy(out+24,&e.damage,4);std::memcpy(out+28,&e.depth,4);
    out[32]=static_cast<unsigned char>((e.opening ? 1 : 0)|(e.ridge ? 2 : 0)|(e.paving ? 4 : 0)|(e.reuse ? 8 : 0));
}
inline bool GetEvent(const unsigned char* in,std::size_t n,Event& e) noexcept {
    if(n<kEventBytes)return false;
    std::memcpy(&e.seq,in,4);std::memcpy(&e.instance,in+4,4);std::memcpy(e.centre,in+8,12);
    std::memcpy(&e.radius,in+20,4);std::memcpy(&e.damage,in+24,4);std::memcpy(&e.depth,in+28,4);
    e.opening=(in[32]&1)!=0;e.ridge=(in[32]&2)!=0;e.paving=(in[32]&4)!=0;e.reuse=(in[32]&8)!=0;
    if((in[32]&~15u) || (e.reuse && !e.opening) || (e.opening && e.ridge) || (e.paving && !(e.opening || e.ridge)) ||
       e.damage<0 || (in[32] && e.damage!=0) || (e.ridge && e.depth>1.f))return false;
    return std::isfinite(e.centre[0]+e.centre[1]+e.centre[2]+e.radius+e.damage+e.depth) && e.radius>0.0f &&
           e.radius<1000.0f && e.depth>0.0f && e.depth<=std::max(8.0f,2.0f*e.radius) && e.seq>0;
}

// ------------------------------------------------------------------------------------------- Havok shape trees
// The game merges the bodies of one model into an hknpCompoundShape when it builds them (0x142C40 -> 0x181420, more
// than one shape: docs/re/map-redesign-re-underlay-crash.md §2.5; the TRAINCITY dump's body 1 a compound of 2 instances,
// instance 1 the underlay field). So a terrain piece's underlay (its own body `<model>.<node>_edf6underlay0` in the
// MAD) is in the world as one instance of a compound next to the piece's ground compound, not as a body of its own:
// the field is found by walking each body's shape tree (FindLeaves), and a ray's shape key is followed down the same
// tree (KeyToInstance), so the instance turned off is the ground mesh's in its own compound, never the field nor the
// whole ground compound the merged compound holds.
// hknpShape: type u8 +0x18, dispatch type u8 +0x19 (0xEBCE6D), numShapeKeyBits u8 +0x1C (the collector 0xDC5877, the
// compound ctor 0xDC3DC7: the bit length of the instance count; +0x10 is the qword 1 of the base ctor 0xDFBDF1, so +0x14
// is always 0: read there, every compound was a leaf and no field was ever found, live round 3 2026-12-01).
// hknpCompoundShape: instances an hkRelArray at +0x48 (i64 from +0x48), count i32 +0x50. hknpShapeInstance (0x40, the child walk 0xDC5760): rotation
// quaternion xyzw +0x00 (0xDC5B3D), translation +0x10 (0xDC5B2A), scale +0x20 (0xDC5D6A), flags u8/u16 +0x1E (0x40
// enabled 0xDC5816, 0x02 translated 0xDCBF89, 0x04 rotated, 0x08 scaled 0xDC5AED, 0x01 a free slot), the child shape an i64 relative pointer at
// +0x30 (from +0x30, 0 = none: 0xDC59B3..0xDC59CA). A shape key: the compound's instance in its top numShapeKeyBits
// bits, the child's key in the bits below, shifted up (the caller's convention since the first single-level version).
// `readable(p, n)`: whether n bytes at p may be read (the game's memory; a test's own buffers).
namespace hk {
constexpr std::size_t kShapeKeyBits=0x1C,kShapeType=0x18,kShapeDispatch=0x19,kCompoundRel=0x48,kCompoundCount=0x50,
                      kCompoundHead=0x58,kInstanceSize=0x40,kInstanceQuat=0x00,kInstancePos=0x10,kInstanceScale=0x20,
                      kInstanceFlags=0x1E,kInstanceShape=0x30;
constexpr std::uint8_t kTypeCompound=11,kDispatchComposite=3;
constexpr std::uint16_t kInstanceEnabled=0x40,kInstanceFree=0x01,kInstanceTranslated=0x02,kInstanceRotated=0x04,kInstanceScaled=0x08;
constexpr int kMostDepth=4;   // compounds in compounds walked at most
constexpr std::int32_t kMostInstances=0x10000;

// A shape's place in the world: r[c*4+e] the image of axis c (a body's own layout at body+0), t its origin.
struct Pose { float r[12]={1,0,0,0, 0,1,0,0, 0,0,1,0}; float t[3]={}; bool scaled=false; };

template<class T> T Rd(const unsigned char* p,std::size_t off) noexcept { T v;std::memcpy(&v,p+off,sizeof v);return v; }

// hknpWorld (0xDAC200). Enumeration may recover a full ID from a
// slot. Every lookup using a saved ID must match the whole generation.
constexpr std::size_t kBodySize=0xB0,kBodyId=0x50,kBodyFlags=0x54,kBodyShape=0x78;
constexpr std::uint32_t kSlotMask=0xFFFFFFu,kInvalidBody=0xFFFFFFFFu;
inline std::uint32_t BodyIdAtSlot(const unsigned char* b,std::uint32_t slot) noexcept {
    if(!b || slot>=kSlotMask || !(Rd<std::uint32_t>(b,kBodyFlags)&3u))return kInvalidBody;
    const auto id=Rd<std::uint32_t>(b,kBodyId);
    return (id&kSlotMask)==slot ? id : kInvalidBody;
}
inline bool SameBody(const unsigned char* b,std::uint32_t saved,const void* shape=nullptr) noexcept {
    return saved!=kInvalidBody && BodyIdAtSlot(b,saved&kSlotMask)==saved &&
           (!shape || Rd<const void*>(b,kBodyShape)==shape);
}
// MapObject_Trees::Hit (0x14AB20) looks up a 24-bit key. Validate
// the ray ID before converting it to that map's key, never after.
template<class Live> inline std::uint32_t TreeSlot(std::uint32_t hit,Live live) noexcept {
    const auto slot=hit&kSlotMask;
    return slot!=kSlotMask && live(hit) ? slot : kInvalidBody;
}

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
    const auto flags=Rd<std::uint16_t>(inst,kInstanceFlags);
    float q[4]={0,0,0,1},tr[3]={};
    if(flags&kInstanceRotated)std::memcpy(q,inst+kInstanceQuat,sizeof q);
    if(flags&(kInstanceRotated|kInstanceTranslated))std::memcpy(tr,inst+kInstancePos,sizeof tr);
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
    c.scaled=parent.scaled || (flags&kInstanceScaled)!=0;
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
// f(inst, count, index) for every ground mesh instance under `top` (KeyToInstance's ends: an instance whose child is
// no compound and not `field`, in a compound reached through enabled instances), turned off or not.
template<class R,class F> void GroundInstances(unsigned char* top,const unsigned char* field,R&& readable,F&& f,int depth=0) {
    const unsigned char* first=nullptr;
    std::int32_t n=0;
    unsigned bits=0;
    if(depth>=kMostDepth || top==field || !Instances(top,readable,&first,&n,&bits))return;
    for(std::int32_t k=0;k<n;++k) {
        unsigned char* inst=const_cast<unsigned char*>(first)+static_cast<std::size_t>(k)*kInstanceSize;
        const std::uint16_t flags=Rd<std::uint16_t>(inst,kInstanceFlags);
        if(flags&kInstanceFree)continue;
        const unsigned char* child=Child(inst);
        if(!child || child==field)continue;
        const unsigned char* f2=nullptr;
        std::int32_t n2=0;
        unsigned b2=0;
        if(Instances(child,readable,&f2,&n2,&b2)) {
            if(flags&kInstanceEnabled)GroundInstances(const_cast<unsigned char*>(child),field,readable,f,depth+1);
            continue;
        }
        f(inst,static_cast<std::uint32_t>(n),static_cast<std::uint32_t>(k));
    }
}
}  // namespace hk

// One blast's identity, so the two paths a bullet's blast takes into 0x542860 in one frame dig once.
struct Seen { const void* gdi=nullptr; float centre[3]={}; std::uint64_t frame=0; };
inline bool Same(const Seen& a,const Seen& b) noexcept {
    return a.gdi==b.gdi && a.frame==b.frame && a.centre[0]==b.centre[0] && a.centre[1]==b.centre[1] && a.centre[2]==b.centre[2];
}
}  // namespace terraindig
