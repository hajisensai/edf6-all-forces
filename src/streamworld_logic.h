// The streamed world's pure logic (docs/re/streamworld-re.md §2, §7, §9.2): no Windows, no game, standard library only.
//  - coordinates: world positions are doubles; a block is 1024 m (ix, iz); the physics window's coordinate is the world's
//    minus the origin;
//  - Height(wx, wz): the base ground (Ground: with the level areas, what everything reads), a deterministic procedural noise. Integer hashes and fixed-point interpolation, so
//    it is the same bit for bit on every machine (no <random>, no libm, no float rounding mode in the way; the sum of the
//    octaves is an integer count of 2^-16 m, converted by one exact multiply). It is the test range's ground; a real place's
//    is a Terrain (streamworld_site.h SiteTerrain), carried by the edit table (Edits::SetBase) so that whatever reads
//    the final ground reads the same one;
//  - the block grid: 257 x 257 samples 4 m apart; neighbours' shared edges are the same world points, so the same bits;
//    the u16 height-field quantisation (heightOffset -500, heightScale 4000/65535, terraindig::Quantize);
//  - Edits: the sparse table of digs keyed by world block, the final height (base - digs), a stable hash for the room's
//    reconciliation, and its bytes (fixed little-endian) for a guest who joins late. A dig's depth at a point is the
//    event's depth times terraindig::Falloff (the stock crater's profile), rounded to 2^-16 m, summed as integers, so the
//    order the events arrived in never matters;
//  - Plan(): which block each of the pool's slots holds this frame (priority, pinning, hysteresis, per-frame cap, budget);
//  - PredictImpact(): where a ballistic shell meets the ground;
//  - FarShellCall() / FarShells: a bursting shell landing outside the physics window taken over (deleted before it leaves
//    the Havok world or lands where there is no ground), its crater dug by the host when it would have landed.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <limits>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "terrain_destruct_logic.h"

namespace crew::streamworld {

// ---------------------------------------------------------------------------------------------------- coordinates
constexpr double kBlock=1024.0;                // m, a block's side
constexpr double kCell=4.0;                    // m, the sample spacing
constexpr int kCells=256;                      // cells per side
constexpr int kSamples=kCells+1;               // 257 samples per side
constexpr int kPoolSlots=100;                  // full 10 x 10 window at BigWorld=6000
constexpr int kFleetPoolSlots=144;            // extra simultaneous ordnance corridors on Steel Tide
constexpr int kSmallPoolSlots=30;             // installed compact range
constexpr double kRangeOriginY=45875.0/65536.0-0.8;  // authored apron and mission spawn, identical on every peer
constexpr float kHeightOffset=-500.0f;         // u16 storage: height = q * scale + offset
constexpr float kHeightScale=4000.0f/65535.0f;
constexpr double kHeightMin=-500.0,kHeightMax=3500.0;

struct BlockKey {
    std::int32_t x=0,z=0;
    bool operator==(const BlockKey& o) const noexcept { return x==o.x && z==o.z; }
    bool operator!=(const BlockKey& o) const noexcept { return !(*this==o); }
    bool operator<(const BlockKey& o) const noexcept { return x!=o.x ? x<o.x : z<o.z; }
};
inline std::int32_t BlockIndex(double w) noexcept { return static_cast<std::int32_t>(std::floor(w/kBlock)); }
inline BlockKey BlockOf(double wx,double wz) noexcept { return {BlockIndex(wx),BlockIndex(wz)}; }
inline double BlockOriginX(const BlockKey& k) noexcept { return static_cast<double>(k.x)*kBlock; }
inline double BlockOriginZ(const BlockKey& k) noexcept { return static_cast<double>(k.z)*kBlock; }
inline double BlockCentreX(const BlockKey& k) noexcept { return BlockOriginX(k)+kBlock*0.5; }
inline double BlockCentreZ(const BlockKey& k) noexcept { return BlockOriginZ(k)+kBlock*0.5; }

// The physics window's origin: local = world - origin.
struct Origin { double x=0,y=0,z=0; };
inline void ToLocal(const Origin& o,const double w[3],double out[3]) noexcept { out[0]=w[0]-o.x;out[1]=w[1]-o.y;out[2]=w[2]-o.z; }
inline void ToWorld(const Origin& o,const double l[3],double out[3]) noexcept { out[0]=l[0]+o.x;out[1]=l[1]+o.y;out[2]=l[2]+o.z; }
inline Origin Shifted(const Origin& o,double dx,double dy,double dz) noexcept { return {o.x+dx,o.y+dy,o.z+dz}; }

// ---------------------------------------------------------------------------------------------------- the base ground
namespace detail {
constexpr std::uint32_t kSeed=0x5EED0EDFu;
inline std::uint32_t Mix(std::uint32_t h) noexcept {   // murmur3 finalizer
    h^=h>>16;h*=0x85EBCA6Bu;h^=h>>13;h*=0xC2B2AE35u;h^=h>>16;return h;
}
// A lattice value in [-2^23, 2^23).
inline std::int64_t Lattice(std::int64_t ix,std::int64_t iz,std::uint32_t octave) noexcept {
    std::uint32_t h=kSeed+octave*0x9E3779B1u;
    h=Mix(h^static_cast<std::uint32_t>(ix)*0x27D4EB2Fu);
    h=Mix(h^static_cast<std::uint32_t>(iz)*0x165667B1u);
    h=Mix(h^static_cast<std::uint32_t>(ix>>32)*0x85EBCA77u^static_cast<std::uint32_t>(iz>>32)*0xC2B2AE3Du);
    return static_cast<std::int64_t>(h>>8)-(1<<23);
}
// Arithmetic shift right that rounds toward zero (so it is defined and symmetric for negative values).
inline std::int64_t Shr(std::int64_t v,int s) noexcept { return v>=0 ? (v>>s) : -((-v)>>s); }
// The quintic fade 6t^5 - 15t^4 + 10t^3 in 16.16 fixed point, t in [0, 65536].
inline std::int64_t Fade(std::int64_t t) noexcept {
    const std::int64_t t2=(t*t)>>16,t3=(t2*t)>>16;
    const std::int64_t a=6*t-15*65536;
    const std::int64_t b=Shr(t*a,16)+10*65536;
    return (t3*b)>>16;
}
inline std::int64_t Lerp(std::int64_t a,std::int64_t b,std::int64_t s) noexcept { return a+Shr((b-a)*s,16); }
// Value noise in [-2^23, 2^23] at lattice units (u, v); cell is a power of two so u = w * (1/cell) is exact.
inline std::int64_t Noise(double wx,double wz,double invCell,std::uint32_t octave) noexcept {
    const double u=wx*invCell,v=wz*invCell;
    const double fu=std::floor(u),fv=std::floor(v);
    const std::int64_t iu=static_cast<std::int64_t>(fu),iv=static_cast<std::int64_t>(fv);
    const std::int64_t su=Fade(static_cast<std::int64_t>((u-fu)*65536.0)),sv=Fade(static_cast<std::int64_t>((v-fv)*65536.0));
    const std::int64_t a=Lerp(Lattice(iu,iv,octave),Lattice(iu+1,iv,octave),su);
    const std::int64_t b=Lerp(Lattice(iu,iv+1,octave),Lattice(iu+1,iv+1,octave),su);
    return Lerp(a,b,sv);
}
struct Octave { double invCell; std::int64_t amp16; };   // amp16: amplitude in 2^-16 m
constexpr Octave kOctaves[]={
    {1.0/4096.0,100ll*65536},{1.0/1024.0,38ll*65536},{1.0/256.0,12ll*65536},   // hills, within +-150 m
    {1.0/64.0,2ll*65536},{1.0/16.0,1ll*65536},                                  // small relief, within +-3 m
};
}  // namespace detail

constexpr double kHillsAmplitude=150.0,kReliefAmplitude=3.0;
// The base ground height at a world point (m). Deterministic; |Height| <= kHillsAmplitude + kReliefAmplitude.
inline std::int64_t Height16(double wx,double wz) noexcept {   // the same in 2^-16 m
    std::int64_t sum=0;
    std::uint32_t oct=0;
    for(const detail::Octave& o:detail::kOctaves) {
        sum+=detail::Shr(detail::Noise(wx,wz,o.invCell,oct)*o.amp16,23);
        ++oct;
    }
    return sum;
}
inline double Height(double wx,double wz) noexcept { return static_cast<double>(Height16(wx,wz))*(1.0/65536.0); }

// ---------------------------------------------------------------------------------------------------- level areas
// A rectangle of the world (x0..x1, z0..z1) levelled to y: inside it the ground is y, over `feather` m outside it the
// ground eases back to the base (smoothstep on the farther axis's distance, a square feather), past that untouched.
// Airfields and mission sites stand on them (the test range's are below; real elevation data later keeps the same need).
// Bit for bit on every machine: the weight is IEEE + - * / on the inputs (no libm), truncated to 2^-16 once, and the
// blend is integer arithmetic on the 2^-16 m heights; areas apply in table order (a later one over an earlier one).
struct LevelArea { double x0,z0,x1,z1,feather; std::int64_t y16; };
// The test range (IG_HEIGEN601, docs/re/streamworld-re.md §11.2), both at the y the mission's points were made for, so the
// origin's y (the ground under the spawning player = the player's y) stays near 0 and the game's y near the world's:
//  - the rear airfield (combined_arms_logic.h: runway centre (0, -1240), ends +-400, the CSAR pad (280, -1320) at a
//    hard-coded y 12): the field at 12;
//  - the player's spawn (-252, 225, y 0.7) and the retreat / rally points round it: at 0.7 (45875 / 65536).
constexpr LevelArea kLevelAreas[]={
    {-440.0,-1400.0,440.0,-1160.0,200.0,12ll*65536},
    {-1060.0,-720.0,405.0,615.0,190.0,45875},
};
// The area's weight at a point in 2^-16 (65536: fully levelled, 0: untouched).
inline std::int64_t LevelWeight16(const LevelArea& a,double wx,double wz) noexcept {
    const double dx=std::max(a.x0-wx,wx-a.x1),dz=std::max(a.z0-wz,wz-a.z1),d=std::max(dx,dz);
    if(d<=0.0)return 65536;
    if(!(d<a.feather))return 0;
    const double t=1.0-d/a.feather,s=t*t*(3.0-2.0*t);
    return static_cast<std::int64_t>(s*65536.0);
}
inline std::int64_t Level16(std::int64_t h,double wx,double wz) noexcept {
    for(const LevelArea& a:kLevelAreas) {
        const std::int64_t w=LevelWeight16(a,wx,wz);
        if(w)h+=detail::Shr((a.y16-h)*w,16);
    }
    return h;
}
// The ground before any edit: the base with the level areas (Sample, FinalGrid, the impact prediction all read this).
inline double Ground(double wx,double wz) noexcept {
    return static_cast<double>(Level16(Height16(wx,wz),wx,wz))*(1.0/65536.0);
}

// A map's own ground in place of the test range's (Ground): world heights in m, the same bit for bit on every machine,
// immutable (the block worker and the game thread read one object).
class Terrain {
public:
    virtual ~Terrain()=default;
    virtual double At(double wx,double wz) const noexcept=0;
    // Mixed areas keep one edit owner per sample. The precise DSTR
    // surface, including its craters, belongs to the original map.
    virtual bool Native(double,double) const noexcept {return false;}
    // A native mission keeps its own interior floor. Its surrounding
    // height field has to pass below that floor at the overlap.
    virtual double Deck(double wx,double wz) const noexcept {return At(wx,wz);}
    // Presentation and collision can translate their 4 km height field
    // together without changing any actor, mission or navigation coordinate.
    virtual double HeightShift() const noexcept {return 0.0;}
    virtual double BlockLift(const BlockKey&) const noexcept {return HeightShift();}
};
inline double GroundOf(const Terrain* t,double wx,double wz) noexcept { return t ? t->At(wx,wz) : Ground(wx,wz); }

// ---------------------------------------------------------------------------------------------------- quantisation
inline std::uint16_t Quantize(double h) noexcept { return terraindig::Quantize(static_cast<float>(h),kHeightScale,kHeightOffset); }
inline float Dequantize(std::uint16_t q) noexcept { return static_cast<float>(q)*kHeightScale+kHeightOffset; }

// The block's samples, row-major (index = j * kSamples + i, sample (i, j) at world (originX + i*4, originZ + j*4)).
inline void BaseGrid(const BlockKey& k,std::vector<double>& out) {
    out.resize(static_cast<std::size_t>(kSamples)*kSamples);
    const double ox=BlockOriginX(k),oz=BlockOriginZ(k);
    for(int j=0;j<kSamples;++j)
        for(int i=0;i<kSamples;++i)out[static_cast<std::size_t>(j)*kSamples+i]=Ground(ox+i*kCell,oz+j*kCell);
}
inline void QuantizeGrid(const std::vector<double>& h,std::vector<std::uint16_t>& out) {
    out.resize(h.size());
    for(std::size_t n=0;n<h.size();++n)out[n]=Quantize(h[n]);
}

// ---------------------------------------------------------------------------------------------------- the edit table
constexpr double kMaxEditRadius=1000.0;
constexpr std::uint8_t kOpening=1u;
constexpr std::uint8_t kRidge=2u; // same bit as a placed terrain TDIG event
constexpr std::uint8_t kReuse=8u; // repeated breaches specify absolute depth, not the remaining cut
struct Event {
    std::uint32_t seq=0;     // the host's running number (applied in this order, never twice)
    std::uint8_t shape=0;    // terraindig opening / ridge / paving / reuse bits
    double x=0,z=0;          // world centre
    double radius=0,depth=0; // m; depth at the centre
};
// Same four-layer cap and nearest quarter metre as a raised column in
// terraindig::DigGrid. A later bank never fills a hole or stacks on an
// earlier bank. All normal (lowering) event depths retain their old bits.
inline double RidgeHeight(double add) noexcept {
    const int layers=std::clamp(static_cast<int>(static_cast<float>(add)/terraindig::kVoxelHeight+.5f),0,4);
    return static_cast<double>(layers)*terraindig::kVoxelHeight;
}
constexpr std::size_t kEventBytes=4+1+8*4;
constexpr char kEditMagic[4]={'S','W','E','D'};
constexpr std::uint32_t kEditVersion=2;

namespace detail {
inline void PutU32(std::vector<unsigned char>& b,std::uint32_t v) { for(int s=0;s<32;s+=8)b.push_back(static_cast<unsigned char>(v>>s)); }
inline void PutF64(std::vector<unsigned char>& b,double d) { std::uint64_t v;std::memcpy(&v,&d,8);for(int s=0;s<64;s+=8)b.push_back(static_cast<unsigned char>(v>>s)); }
inline std::uint32_t GetU32(const unsigned char* p) noexcept { return static_cast<std::uint32_t>(p[0])|static_cast<std::uint32_t>(p[1])<<8|static_cast<std::uint32_t>(p[2])<<16|static_cast<std::uint32_t>(p[3])<<24; }
inline double GetF64(const unsigned char* p) noexcept { std::uint64_t v=0;for(int s=0;s<8;++s)v|=static_cast<std::uint64_t>(p[s])<<(8*s);double d;std::memcpy(&d,&v,8);return d; }
}  // namespace detail

inline bool ValidEvent(const Event& e) noexcept {
    if((e.shape&~15u) || ((e.shape&kReuse) && (!(e.shape&kOpening) || (e.shape&kRidge))))return false;
    return e.seq>0 && std::isfinite(e.x) && std::isfinite(e.z) && std::isfinite(e.radius) && std::isfinite(e.depth) &&
           e.radius>0.0 && e.radius<=kMaxEditRadius && e.depth>0.0 && e.depth<=std::max(8.0,2.0*e.radius) &&
           std::fabs(e.x)<1e9 && std::fabs(e.z)<1e9;
}

// Only the ordered room ledger owns all events. Readers (terrain, air,
// route and fire prediction) receive a small immutable projection of it.
// Copying a view copies at most 32 region handles. On the next write,
// detach only the changed path. Jobs in flight keep their original samples.
class GroundState {
    using List=std::vector<Event>;
    static constexpr unsigned kSplit=16; // 64 m subcells
    static constexpr double kWidth=kBlock/kSplit;
    // What one event list takes off the ground at one point. Integers and
    // a maximum: any order of the same events gives the same bits.
    struct Cut {
        std::int64_t sum=0,mouth=0;
        double bank=0;
        void Add(const Event& e,double x,double z) noexcept {
            const double dx=x-e.x,dz=z-e.z;
            if(std::fabs(dx)>e.radius || std::fabs(dz)>e.radius)return;
            const double t=std::sqrt(dx*dx+dz*dz)/e.radius;
            if(!(t<1.0))return;
            const double d=e.depth*static_cast<double>(terraindig::Falloff(static_cast<float>(t)));
            if(e.shape&kRidge){bank=(std::max)(bank,RidgeHeight(d));return;}
            const auto q=static_cast<std::int64_t>(std::llround(d*65536.0));
            if(e.shape&kReuse)mouth=(std::max)(mouth,q);
            else sum+=q;
        }
        double Depth() const noexcept {
            const auto cut=sum+mouth;
            return !cut && bank>0 ? -bank : static_cast<double>(cut)*(1.0/65536.0);
        }
    };
    static constexpr int kSide=kCells/static_cast<int>(kSplit);
    static_assert(kSide*kCell==kWidth,"the edit index must align with the height grid");
    // The local (not broad) events' cut at every 4 m sample of a subcell,
    // kept as each event lands. The ground is asked at its four nearest
    // samples (SurfaceY) hundreds of times a step: walking every crater of
    // a shelled subcell for each cost more the longer a battle lasted.
    struct Samples {Cut at[kSide][kSide];};
    struct Row {
        std::shared_ptr<List> cells[kSplit];
        std::shared_ptr<Samples> samples[kSplit];
    };
    struct Tile {
        std::shared_ptr<Row> rows[kSplit];
        std::shared_ptr<List> broad;
        double largest=0;
    };
    using Region=std::map<BlockKey,std::shared_ptr<Tile>>;
    std::shared_ptr<Region> regions_[32];
    std::shared_ptr<const Terrain> base_;
    std::size_t count_=0;

    static unsigned Group(BlockKey k) noexcept {
        return (static_cast<unsigned>(k.x)*7u+static_cast<unsigned>(k.z)*19u)&31u;
    }
    static unsigned CellOf(double offset) noexcept {
        return static_cast<unsigned>(std::clamp(offset/kWidth,0.,double(kSplit-1)));
    }
    const Tile* Find(BlockKey k) const noexcept {
        const auto* group=regions_[Group(k)].get();
        if(!group)return nullptr;
        const auto it=group->find(k);
        return it==group->end() ? nullptr : it->second.get();
    }
    template<class T> static T& Write(std::shared_ptr<T>& ref) {
        if(!ref)ref=std::make_shared<T>();
        else if(ref.use_count()!=1)ref=std::make_shared<T>(*ref);
        return *ref;
    }
    static void Insert(std::shared_ptr<List>& bucket,const Event& e) {
        auto& v=Write(bucket);
        if(v.empty() || v.back().seq<e.seq)v.push_back(e);
        else v.insert(std::upper_bound(v.begin(),v.end(),e,[](const Event& a,const Event& b){return a.seq<b.seq;}),e);
    }
    // The block's samples the event's circle can hold, rounded outwards and
    // clipped to 0..kCells-1: the exact test stays Cut::Add's.
    struct Span {int x0,x1,z0,z1;};
    static Span Reached(const Event& e,double ox,double oz,int low,int high) noexcept {
        return {(std::max)(low,static_cast<int>(std::floor((e.x-ox-e.radius)/kCell))),
                (std::min)(high,static_cast<int>(std::ceil((e.x-ox+e.radius)/kCell))),
                (std::max)(low,static_cast<int>(std::floor((e.z-oz-e.radius)/kCell))),
                (std::min)(high,static_cast<int>(std::ceil((e.z-oz+e.radius)/kCell)))};
    }
    static void Accumulate(Tile& t,const Event& e,double ox,double oz) {
        const auto s=Reached(e,ox,oz,0,kCells-1);
        if(s.x0>s.x1)return;
        for(int j=s.z0/kSide*kSide;j<=s.z1;j+=kSide) {
            auto& row=Write(t.rows[j/kSide]);
            for(int i=s.x0/kSide*kSide;i<=s.x1;i+=kSide) {
                auto& at=Write(row.samples[i/kSide]).at;
                for(int z=(std::max)(j,s.z0);z<=(std::min)(j+kSide-1,s.z1);++z)
                    for(int x=(std::max)(i,s.x0);x<=(std::min)(i+kSide-1,s.x1);++x)
                        at[z-j][x-i].Add(e,ox+x*kCell,oz+z*kCell);
            }
        }
    }
    template<class Visit>
    static void Ordered(const List* narrow,const List* broad,Visit&& visit) noexcept {
        if(!narrow || !broad) {
            for(const auto& e:*(narrow ? narrow : broad))visit(e);
            return;
        }
        auto a=narrow->begin(),b=broad->begin();
        while(a!=narrow->end() && b!=broad->end()) {
            if(a->seq<b->seq)visit(*a++);
            else visit(*b++);
        }
        while(a!=narrow->end())visit(*a++);
        while(b!=broad->end())visit(*b++);
    }
protected:
    void ResetIndex() noexcept {
        count_=0;
        for(auto& region:regions_)region.reset();
    }
    void IndexEvent(const Event& e) {
        // A far vertex with half-spacing h considers only craters with
        // radius >= h and samples them out to radius+h. Twice the radius
        // therefore covers both levels of detail and both sides of a seam.
        const double reach=2.*e.radius;
        const auto first=BlockOf(e.x-reach,e.z-reach),last=BlockOf(e.x+reach,e.z+reach);
        for(int bx=first.x;bx<=last.x;++bx)for(int bz=first.z;bz<=last.z;++bz) {
            const BlockKey key{bx,bz};
            auto& t=Write(Write(regions_[Group(key)])[key]);
            t.largest=(std::max)(e.radius,t.largest);
            if(e.radius>kWidth) {Insert(t.broad,e);continue;}
            const double x=e.x-BlockOriginX(key),z=e.z-BlockOriginZ(key);
            const unsigned x0=CellOf(x-reach),x1=CellOf(x+reach);
            const unsigned z0=CellOf(z-reach),z1=CellOf(z+reach);
            for(unsigned j=z0;j<=z1;++j) {
                auto& row=Write(t.rows[j]);
                for(unsigned i=x0;i<=x1;++i)Insert(row.cells[i],e);
            }
            Accumulate(t,e,BlockOriginX(key),BlockOriginZ(key));
        }
        ++count_;
    }
public:
    void SetBase(std::shared_ptr<const Terrain> t) noexcept {base_=std::move(t);}
    const std::shared_ptr<const Terrain>& BaseTerrain() const noexcept {return base_;}
    double HeightShift() const noexcept {return base_ ? base_->HeightShift() : 0.0;}
    double BlockLift(const BlockKey& key) const noexcept {return base_ ? base_->BlockLift(key) : 0.0;}
    double Base(double wx,double wz) const noexcept {return GroundOf(base_.get(),wx,wz);}
    std::size_t Count() const noexcept {return count_;}
    bool MayHaveEdits(BlockKey k) const noexcept {return Find(k)!=nullptr;}
    // One candidate per sequence at a point. Merge large and local edits
    // in host order so the floating sum for distant tiles is bit-stable.
    template<class Visit>
    void Near(double x,double z,double minRadius,Visit visit) const noexcept {
        if(!count_)return;
        const auto key=BlockOf(x,z);
        const auto* t=Find(key);
        if(!t || t->largest<minRadius)return;
        const auto* row=t->rows[CellOf(z-BlockOriginZ(key))].get();
        const auto* narrow=row ? row->cells[CellOf(x-BlockOriginX(key))].get() : nullptr;
        const auto* broad=t->broad.get();
        if((!narrow && !broad) || (base_ && base_->Native(x,z)))return;
        Ordered(narrow,broad,visit);
    }
    double Dig(double wx,double wz) const noexcept {
        Cut cut;
        if(!count_)return 0.;
        const auto key=BlockOf(wx,wz);
        const double gx=(wx-BlockOriginX(key))/kCell,gz=(wz-BlockOriginZ(key))/kCell;
        const int i=static_cast<int>(gx),j=static_cast<int>(gz);
        if(i==gx && j==gz && i>=0 && i<kCells && j>=0 && j<kCells) {   // a height sample: kept
            const auto* t=Find(key);
            if(!t)return 0.;
            const auto* row=t->rows[j/kSide].get();
            const auto* kept=row ? row->samples[i/kSide].get() : nullptr;
            if((!kept && !t->broad) || (base_ && base_->Native(wx,wz)))return 0.;
            if(kept)cut=kept->at[j%kSide][i%kSide];
            if(t->broad)for(const auto& e:*t->broad)cut.Add(e,wx,wz);
            return cut.Depth();
        }
        Near(wx,wz,0.,[&](const Event& e){cut.Add(e,wx,wz);});
        return cut.Depth();
    }
    // The near block needs one extra sample on each side for normals. Visit
    // the same kept samples as Dig once per 64 m cell, including the cells
    // across the four seams. Each grid point belongs to just one such cell.
    void BlockDepths(BlockKey key,std::vector<double>& depths) const {
        if(!count_){depths.clear();return;}
        constexpr int stride=kSamples+2,side=kSide;
        depths.assign(stride*stride,0.);
        const double ox=BlockOriginX(key),oz=BlockOriginZ(key);
        for(int row=-side;row<=kCells;row+=side)for(int col=-side;col<=kCells;col+=side) {
            const int left=(std::max)(col,-1),right=(std::min)(col+side-1,kSamples);
            const int top=(std::max)(row,-1),bottom=(std::min)(row+side-1,kSamples);
            const double x=ox+left*kCell,z=oz+top*kCell;
            const auto k=BlockOf(x,z);
            const auto* t=Find(k);
            if(!t)continue;
            const auto* r=t->rows[CellOf(z-BlockOriginZ(k))].get();
            const auto* kept=r ? r->samples[CellOf(x-BlockOriginX(k))].get() : nullptr;
            if(!kept && !t->broad)continue;
            Samples cells;
            if(kept)cells=*kept;
            if(t->broad)for(const auto& e:*t->broad) {
                // Round outwards. The exact double-precision circle test is
                // shared with scalar queries even right next to the rim.
                const auto s=Reached(e,ox,oz,-1,kSamples);
                for(int j=(std::max)(top,s.z0);j<=(std::min)(bottom,s.z1);++j)
                    for(int i=(std::max)(left,s.x0);i<=(std::min)(right,s.x1);++i)
                        cells.at[j-row][i-col].Add(e,ox+i*kCell,oz+j*kCell);
            }
            for(int j=top;j<=bottom;++j)for(int i=left;i<=right;++i) {
                const double d=cells.at[j-row][i-col].Depth();
                if(d!=0. && (!base_ || !base_->Native(ox+i*kCell,oz+j*kCell)))
                    depths[static_cast<std::size_t>(j+1)*stride+(i+1)]=d;
            }
        }
    }
    double Sample(double wx,double wz) const {return Base(wx,wz)-Dig(wx,wz);}
};

class Edits : public GroundState {
public:
    // Registers the event in every block its box touches. False (nothing done) when invalid or its seq was applied.
    bool Apply(const Event& e) {
        if(!ValidEvent(e) || all_.count(e.seq))return false;
        all_.emplace(e.seq,e);
        IndexEvent(e);
        const std::int32_t x0=BlockIndex(e.x-e.radius),x1=BlockIndex(e.x+e.radius),z0=BlockIndex(e.z-e.radius),z1=BlockIndex(e.z+e.radius);
        for(std::int32_t bx=x0;bx<=x1;++bx)
            for(std::int32_t bz=z0;bz<=z1;++bz) {
                std::vector<Event>& v=byBlock_[BlockKey{bx,bz}];
                v.insert(std::upper_bound(v.begin(),v.end(),e,[](const Event& a,const Event& b){return a.seq<b.seq;}),e);
            }
        return true;
    }
    // Every event in seq order; the highest seq (0: none).
    const std::map<std::uint32_t,Event>& All() const noexcept { return all_; }
    std::uint32_t Head() const noexcept { return all_.empty() ? 0u : all_.rbegin()->first; }
    bool Has(std::uint32_t seq) const { return all_.count(seq)!=0; }
    void Clear() { all_.clear();byBlock_.clear();ResetIndex(); }
    const std::vector<Event>* EventsIn(const BlockKey& k) const {
        const auto it=byBlock_.find(k);
        return it==byBlock_.end() ? nullptr : &it->second;
    }
    void FinalGrid(const BlockKey& k,std::vector<double>& out) const {
        out.resize(static_cast<std::size_t>(kSamples)*kSamples);
        const double ox=BlockOriginX(k),oz=BlockOriginZ(k);
        for(int j=0;j<kSamples;++j)
            for(int i=0;i<kSamples;++i)out[static_cast<std::size_t>(j)*kSamples+i]=Sample(ox+i*kCell,oz+j*kCell);
    }
    // Fixed little-endian bytes, events in seq order: "SWED", version, count, then per event seq u32, shape u8, x z radius depth f64.
    std::vector<unsigned char> Serialize() const {
        std::vector<unsigned char> b;
        b.reserve(12+all_.size()*kEventBytes);
        b.insert(b.end(),kEditMagic,kEditMagic+4);
        detail::PutU32(b,kEditVersion);detail::PutU32(b,static_cast<std::uint32_t>(all_.size()));
        for(const auto& kv:all_) {
            const Event& e=kv.second;
            detail::PutU32(b,e.seq);b.push_back(e.shape);
            detail::PutF64(b,e.x);detail::PutF64(b,e.z);detail::PutF64(b,e.radius);detail::PutF64(b,e.depth);
        }
        return b;
    }
    // Adds the events of a serialised table. False (and nothing added) on a malformed buffer.
    bool Deserialize(const unsigned char* p,std::size_t n) {
        if(n<12 || std::memcmp(p,kEditMagic,4)!=0 || detail::GetU32(p+4)!=kEditVersion)return false;
        const std::uint32_t count=detail::GetU32(p+8);
        if((n-12)/kEventBytes!=count || (n-12)%kEventBytes!=0)return false;
        std::vector<Event> evs;
        for(std::uint32_t i=0;i<count;++i) {
            const unsigned char* q=p+12+static_cast<std::size_t>(i)*kEventBytes;
            Event e;e.seq=detail::GetU32(q);e.shape=q[4];e.x=detail::GetF64(q+5);e.z=detail::GetF64(q+13);e.radius=detail::GetF64(q+21);e.depth=detail::GetF64(q+29);
            if(!ValidEvent(e))return false;
            evs.push_back(e);
        }
        for(const Event& e:evs)Apply(e);
        return true;
    }
    // A stable 64-bit hash of the event set (FNV-1a over the serialised bytes); equal sets hash alike on any machine.
    std::uint64_t Hash() const {
        const std::vector<unsigned char> b=Serialize();
        return terraindig::Fnv1a64(b.data(),b.size());
    }
private:
    std::map<std::uint32_t,Event> all_;
    std::map<BlockKey,std::vector<Event>> byBlock_;
};

// ---------------------------------------------------------------------------------------------------- the physics window
// The blocks that may be live: wholly inside the Havok world's square, `margin` m in from its edge, in local terms.
struct Window { Origin origin; double half=3000.0,margin=100.0; };
inline bool InWindow(const Window& w,const BlockKey& k) noexcept {
    const double x0=BlockOriginX(k)-w.origin.x,z0=BlockOriginZ(k)-w.origin.z,in=w.half-w.margin;
    return x0>=-in && x0+kBlock<=in && z0>=-in && z0+kBlock<=in;
}
// hknpWorld's array is indexed by 24 low bits. Its body lookup (slot
// 13, 0xDAC200) compares the full ID including the generation at +0x50.
// The added check at 0xDAC150 additionally tests +0x88.
constexpr std::uint32_t kNoBodyId=0xFFFFFFFFu;
constexpr std::uint32_t ActiveBodyId(std::uint32_t index,std::uint32_t id,std::uint32_t flags,bool added) noexcept {
    return index<0xFFFFFFu && (id&0xFFFFFFu)==index && (flags&3u) && added ? id : kNoBodyId;
}
// ---------------------------------------------------------------------------------------------------- the block ring
enum Priority : int { kFooting=-1,kPlayer=0,kLive=1,kShell=2,kCamera=3 };
struct Focus { double x=0,z=0,radius=0; int priority=kPlayer; };
// Mission actors keep their actual floor independently of the camera, AI ownership
// and targetability. Deduplicate by block, not actor: a swarm can have thousands.
struct Occupancy {
    std::set<BlockKey> actors,players;
    void Add(const Window& window,double x,double z,bool player) {
        if(!std::isfinite(x) || !std::isfinite(z) || std::fabs(x-window.origin.x)>window.half ||
           std::fabs(z-window.origin.z)>window.half)return;
        const BlockKey k=BlockOf(x,z);
        if(!InWindow(window,k))return;
        actors.insert(k);
        if(player)players.insert(k);
    }
    void Append(std::vector<Focus>& foci,std::set<BlockKey>& held,std::vector<BlockKey>& standing) const {
        for(const auto& k:actors) {
            const double x=BlockCentreX(k),z=BlockCentreZ(k);
            foci.push_back({x,z,0.0,kFooting});
            held.insert(k);
            if(std::find(standing.begin(),standing.end(),k)==standing.end())standing.push_back(k);
            // Preload adjoining ground before a remote rider crosses a seam.
            if(players.count(k))foci.push_back({x,z,kBlock,kPlayer});
        }
    }
};
// An invocation-local buffer for the two pre-physics visits and the
// shared update. Compact a dense crowd before constructing any sorted
// sets. The very rare overflow still visits every block via Occupancy.
struct FootingScan {
    struct Cell {BlockKey key;bool player;};
    static constexpr unsigned kRows=64;
    std::uint8_t slots[128]{};
    Cell rows[kRows]{};
    unsigned count=0;
    void Add(Occupancy& excess,const Window& window,double x,double z,bool player) {
        if(!(std::fabs(x-window.origin.x)<=window.half && std::fabs(z-window.origin.z)<=window.half))return;
        const auto k=BlockOf(x,z);
        unsigned pos=(static_cast<unsigned>(k.x)*31u+static_cast<unsigned>(k.z))&127u;
        while(slots[pos]) {
            auto& cell=rows[slots[pos]-1];
            if(cell.key==k) {cell.player|=player;return;}
            pos=(pos+1)&127u;
        }
        if(!InWindow(window,k))return;
        if(count==kRows) {
            excess.actors.insert(k);
            if(player)excess.players.insert(k);
            return;
        }
        rows[count]={k,player};
        slots[pos]=static_cast<std::uint8_t>(++count);
    }
    template<class HasBlock> bool AllLive(const Occupancy& extra,HasBlock live) const noexcept {
        if(!extra.actors.empty())return false;
        for(unsigned i=0;i<count;++i)if(!live(rows[i].key))return false;
        return true;
    }
    void Materialize(Occupancy& to) const {
        for(unsigned i=0;i<count;++i) {
            to.actors.insert(rows[i].key);
            if(rows[i].player)to.players.insert(rows[i].key);
        }
    }
};
// A real place's core: the 4 x 4 blocks round its origin (+-2048 m), where a mission's points and its navigation mesh are
// (pylib/placenav.py HALF, tools/bigworld_mission.py). Laid with the player's block and never recycled, so what a script
// creates there has ground under it from its first physics step, whoever's machine it is and wherever the players are.
constexpr std::int32_t kCoreLo=-2,kCoreHi=1;
inline void AppendCore(std::vector<Focus>& foci,std::set<BlockKey>& held,std::vector<BlockKey>* standing) {
    for(std::int32_t x=kCoreLo;x<=kCoreHi;++x)
        for(std::int32_t z=kCoreLo;z<=kCoreHi;++z) {
            const BlockKey k{x,z};
            foci.push_back({BlockCentreX(k),BlockCentreZ(k),0.0,kLive});
            held.insert(k);
            if(standing && std::find(standing->begin(),standing->end(),k)==standing->end())standing->push_back(k);
        }
}
// The navigation files' names come from the map's path. A place runs on its base map, so `path` of that map becomes the
// place's own ("app:/Map/AF_PLACE_X.mac"); any other map's (a map pack's) stays: false.
inline bool PlaceNavigationPath(const std::wstring& path,const std::wstring& base,const std::wstring& place,std::wstring& out) {
    const std::size_t cut=path.find_last_of(L"\\/:"),at=cut==std::wstring::npos ? 0 : cut+1,dot=path.find_last_of(L'.');
    if(place.empty() || base.empty() || dot==std::wstring::npos || dot<at || dot-at!=base.size())return false;
    for(std::size_t i=0;i<base.size();++i)
        if(std::towupper(path[at+i])!=std::towupper(base[i]))return false;
    out=path.substr(0,at)+place+path.substr(dot);
    return true;
}
struct Slot { bool used=false; BlockKey key; };
struct PlanParams {
    int maxOps=2;               // slot changes per frame
    double hysteresis=512.0;    // m past a focus's radius a block is kept (not recycled for lack of need)
};
struct Op { int slot=0; bool hadOld=false; BlockKey from,to; };
struct PlanResult {
    std::vector<Op> ops;          // do these now (slot s: from -> to)
    std::vector<BlockKey> unmet;  // wanted, and no slot can be freed for them (the caller sleeps units)
    std::vector<BlockKey> deferred;  // wanted, a slot is free for them, held back only by the per-frame cap
};

namespace detail {
struct Rank {
    int priority=0,notUnder=1;
    double nearest=0,centre=0;
    BlockKey key;
    bool operator<(const Rank& o) const noexcept {
        if(priority!=o.priority)return priority<o.priority;
        if(notUnder!=o.notUnder)return notUnder<o.notUnder;
        if(nearest!=o.nearest)return nearest<o.nearest;
        if(centre!=o.centre)return centre<o.centre;
        return key<o.key;
    }
};
inline double NearestSquared(const Focus& f,const BlockKey& k) noexcept {
    const double x0=BlockOriginX(k),z0=BlockOriginZ(k);
    const double dx=f.x<x0 ? x0-f.x : f.x>x0+kBlock ? f.x-(x0+kBlock) : 0.0;
    const double dz=f.z<z0 ? z0-f.z : f.z>z0+kBlock ? f.z-(z0+kBlock) : 0.0;
    return dx*dx+dz*dz;
}
inline double NearestDistance(const Focus& f,const BlockKey& k) noexcept {
    return std::sqrt(NearestSquared(f,k));
}
inline double CentreDistance(const Focus& f,const BlockKey& k) noexcept {
    const double dx=f.x-BlockCentreX(k),dz=f.z-BlockCentreZ(k);
    return std::sqrt(dx*dx+dz*dz);
}
}  // namespace detail

// The blocks a focus's circle touches (nearest point of the block within its radius).
inline std::vector<BlockKey> BlocksFor(const Focus& f) {
    std::vector<BlockKey> out;
    if(!std::isfinite(f.x) || !std::isfinite(f.z) || !(f.radius>=0.0) || f.radius>1e6)return out;
    const std::int32_t x0=BlockIndex(f.x-f.radius),x1=BlockIndex(f.x+f.radius),z0=BlockIndex(f.z-f.radius),z1=BlockIndex(f.z+f.radius);
    for(std::int32_t bx=x0;bx<=x1;++bx)
        for(std::int32_t bz=z0;bz<=z1;++bz)
            if(detail::NearestDistance(f,{bx,bz})<=f.radius)out.push_back({bx,bz});
    return out;
}

namespace detail {
// Index a snapshot of the assigned slots, including negative world keys.
// A collision probes the next bucket, so blocks sixteen tiles apart no
// longer evict one another. Unusually large test pools use a linear lookup.
class SlotIndex {
    static constexpr unsigned kBuckets=512;
    static_assert(kFleetPoolSlots<kBuckets/2);
    const std::vector<Slot>& slots_;
    std::uint16_t rows_[kBuckets]{};
    static unsigned Hash(BlockKey k) noexcept {
        return (static_cast<unsigned>(k.x)*0x9E3779B9u+static_cast<unsigned>(k.z)*0x85EBCA77u)>>23;
    }
public:
    explicit SlotIndex(const std::vector<Slot>& slots) noexcept:slots_(slots) {
        if(slots.size()>kBuckets/2)return;
        for(std::size_t s=0;s<slots.size();++s)if(slots[s].used) {
            unsigned i=Hash(slots[s].key);
            while(rows_[i])i=(i+1)&(kBuckets-1);
            rows_[i]=static_cast<std::uint16_t>(s+1);
        }
    }
    bool Has(BlockKey k) const noexcept {
        if(slots_.size()>kBuckets/2) {
            for(const auto& s:slots_)if(s.used && s.key==k)return true;
            return false;
        }
        for(unsigned i=Hash(k);rows_[i];i=(i+1)&(kBuckets-1))
            if(slots_[rows_[i]-1].key==k)return true;
        return false;
    }
};

inline bool AllCovered(const std::vector<Focus>& foci,const SlotIndex& slots,const Window* window) noexcept {
    for(const auto& f:foci) {
        if(!std::isfinite(f.x) || !std::isfinite(f.z) || !(f.radius>=0.0 && f.radius<=4*kBlock))return false;
        const auto under=BlockOf(f.x,f.z);
        if(f.radius==0.) {
            if(!slots.Has(under) && (!window || InWindow(*window,under)))return false;
            continue;
        }
        const auto x0=BlockIndex(f.x-f.radius),x1=BlockIndex(f.x+f.radius);
        const auto z0=BlockIndex(f.z-f.radius),z1=BlockIndex(f.z+f.radius);
        for(std::int64_t x=x0;x<=x1;++x)for(std::int64_t z=z0;z<=z1;++z) {
            const BlockKey k{static_cast<std::int32_t>(x),static_cast<std::int32_t>(z)};
            if(slots.Has(k) || (window && !InWindow(*window,k)))continue;
            if(k==under || NearestDistance(f,k)<=f.radius)return false;
        }
    }
    return true;
}

// Empty slots are used first. For occupied slots the ordering is independent
// of which request we are processing. A requested block may only be recycled
// for a strictly better request. Stable ties go to the lowest slot number.
struct Reclaim {
    int slot;
    bool keep;
    double distance;
    const Rank* wanted;
    // All zero-radius requests have the same keep threshold. Taking
    // sqrt on their minimum squared distance preserves rounding and ties.
    void Measure(BlockKey key,const std::vector<Focus>& foci,double hysteresis) noexcept {
        double point2=std::numeric_limits<double>::infinity();
        bool point=false;
        for(const auto& f:foci) {
            if(f.radius==0.) {
                point2=(std::min)(point2,NearestSquared(f,key));
                point=true;
            } else {
                const double d=NearestDistance(f,key);
                distance=(std::min)(distance,d);
                if(d<=f.radius+hysteresis)keep=true;
            }
        }
        if(point) {
            const double d=std::sqrt(point2);
            distance=(std::min)(distance,d);
            if(d<=hysteresis)keep=true;
        }
    }
    bool operator<(const Reclaim& b) const noexcept {
        if(wanted || b.wanted) {
            if(!wanted || !b.wanted)return !wanted;
            if(*wanted<*b.wanted)return false;
            if(*b.wanted<*wanted)return true;
        } else {
            if(keep!=b.keep)return !keep;
            if(distance!=b.distance)return distance>b.distance;
        }
        return slot<b.slot;
    }
};
} // namespace detail

inline bool Covered(const std::vector<Focus>& foci,const std::vector<Slot>& slots,const Window* window) noexcept {
    if(foci.empty() || slots.empty())return foci.empty();
    return detail::AllCovered(foci,detail::SlotIndex(slots),window);
}

// Make one plan from the initial slots. Reserving a slot for a deferred
// move also consumes it. Keep all distance comparisons in metres, including
// the rounding at exact hysteresis and priority ties.
inline PlanResult Plan(const std::vector<Focus>& foci,const std::vector<Slot>& slots,const std::set<BlockKey>& pinned,const PlanParams& pp,
                       const Window* window=nullptr) {
    using detail::Rank;
    PlanResult res;
    if(foci.empty())return res;
    const detail::SlotIndex assigned(slots);
    if(detail::AllCovered(foci,assigned,window))return res;
    std::vector<Rank> need;
    need.reserve(foci.size()+32);
    for(const Focus& f:foci) {
        if(!std::isfinite(f.x) || !std::isfinite(f.z))continue;
        const BlockKey under=BlockOf(f.x,f.z);
        const auto request=[&](BlockKey k,double distance) {
            if(window && !InWindow(*window,k))return;
            const Rank r{f.priority,k==under ? 0 : 1,distance,detail::CentreDistance(f,k),k};
            need.push_back(r);
        };
        // BlocksFor plus the block under the focus, without a temporary
        // vector for each subject. Even an invalid radius keeps its centre.
        if(!(f.radius>0. && f.radius<=1.e6)) {
            request(under,detail::NearestDistance(f,under));
            continue;
        }
        const auto a=BlockOf(f.x-f.radius,f.z-f.radius),b=BlockOf(f.x+f.radius,f.z+f.radius);
        for(std::int64_t x=a.x;x<=b.x;++x)for(std::int64_t z=a.z;z<=b.z;++z) {
            const BlockKey k{static_cast<std::int32_t>(x),static_cast<std::int32_t>(z)};
            const double distance=detail::NearestDistance(f,k);
            if(distance<=f.radius || k==under)request(k,distance);
        }
    }
    // First per key is its highest priority request. The vector stays
    // fixed from here on, so resident ranks can be referenced directly.
    std::sort(need.begin(),need.end(),[](const Rank& a,const Rank& b) {
        return a.key==b.key ? a<b : a.key<b.key;
    });
    need.erase(std::unique(need.begin(),need.end(),[](const Rank& a,const Rank& b){return a.key==b.key;}),need.end());
    std::vector<Rank> order;
    order.reserve(need.size());
    for(const auto& r:need)if(!assigned.Has(r.key))order.push_back(r);
    std::sort(order.begin(),order.end());
    std::size_t freeSlot=0,next=0;
    bool ranked=false;
    std::vector<detail::Reclaim> reclaim;
    for(std::size_t i=0;i<order.size();++i) {
        const auto& m=order[i];
        while(freeSlot<slots.size() && slots[freeSlot].used)++freeSlot;
        int pick;
        if(freeSlot<slots.size())pick=static_cast<int>(freeSlot++);
        else {
            if(!ranked) {
                ranked=true;
                reclaim.reserve(slots.size());
                for(std::size_t s=0;s<slots.size();++s) {
                    const auto& slot=slots[s];
                    if(!slot.used || pinned.count(slot.key))continue;
                    const auto it=std::lower_bound(need.begin(),need.end(),slot.key,
                        [](const Rank& a,BlockKey key){return a.key<key;});
                    detail::Reclaim row{static_cast<int>(s),false,std::numeric_limits<double>::infinity(),
                                        it==need.end() || it->key!=slot.key ? nullptr : &*it};
                    // A resident request is compared only by rank. For the
                    // other blocks compute the closest focus once per plan.
                    if(!row.wanted)row.Measure(slot.key,foci,pp.hysteresis);
                    reclaim.push_back(row);
                }
                const auto take=(std::min)(reclaim.size(),order.size()-i);
                std::partial_sort(reclaim.begin(),reclaim.begin()+take,reclaim.end());
            }
            // Once the best remaining slot is ineligible, all subsequent
            // (lower-priority) requests will be ineligible as well.
            if(next>=reclaim.size() || (reclaim[next].wanted && !(m<*reclaim[next].wanted))) {
                res.unmet.push_back(m.key);
                continue;
            }
            pick=reclaim[next++].slot;
        }
        if(static_cast<int>(res.ops.size())>=pp.maxOps){res.deferred.push_back(m.key);continue;}
        const auto& prior=slots[static_cast<std::size_t>(pick)];
        res.ops.push_back({pick,prior.used,prior.key,m.key});
    }
    return res;
}
inline void ApplyOps(std::vector<Slot>& slots,const std::vector<Op>& ops) {
    for(const Op& o:ops) {slots[static_cast<std::size_t>(o.slot)].used=true;slots[static_cast<std::size_t>(o.slot)].key=o.to;}
}

// ---------------------------------------------------------------------------------------------------- impact prediction
struct Impact { bool hit=false; double t=0,x=0,y=0,z=0; };
// p + v t + a t^2 / 2 against the final ground (Edits::Sample): marched in steps of at most `step` s and 16 m, then
// bisected. No hit within tMax: hit=false. Starting at or under the ground: hit at t=0.
inline Impact PredictImpact(const GroundState& ed,const double p[3],const double v[3],const double a[3],double tMax,double step=0.1) {
    Impact out;
    if(!(tMax>0.0) || !(step>0.0))return out;
    const auto pos=[&](double t,double q[3]) { for(int i=0;i<3;++i)q[i]=p[i]+v[i]*t+0.5*a[i]*t*t; };
    const auto above=[&](double t,double q[3]) { pos(t,q);return q[1]-ed.Sample(q[0],q[2]); };
    double q[3];
    if(above(0.0,q)<=0.0) {out.hit=true;out.t=0.0;out.x=q[0];out.y=q[1];out.z=q[2];return out;}
    const double speed=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
    const double dt=speed>1e-9 ? std::min(step,16.0/speed) : step;
    double t0=0.0;
    while(t0<tMax) {
        const double t1=std::min(tMax,t0+dt);
        if(above(t1,q)<=0.0) {
            double lo=t0,hi=t1;
            for(int it=0;it<60;++it) {
                const double mid=0.5*(lo+hi);
                if(above(mid,q)<=0.0)hi=mid;else lo=mid;
            }
            above(hi,q);
            out.hit=true;out.t=hi;out.x=q[0];out.y=q[1];out.z=q[2];
            return out;
        }
        t0=t1;
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------- the runtime's ground
// (src/streamworld.cpp, docs/re/streamworld-re.md §9.4). Local = world - origin; a live block's body and render piece both
// sit at (block origin - origin.x, kBodyY, block origin z - origin.z): its box, kBodyY + [-500, 3500], inside the stock
// +-3000 physics world (y 0 would put its top at 3500, past it). A sample stores the local height less kBodyY, rounded to
// the nearest step (the dig's terraindig::Quantize floors: up to a whole step under; the streamed ground is judged
// against half a step), and the render vertex's model y is that sample's own float value, so render and collision are
// one surface.
constexpr double kBodyY=-1500.0;
constexpr double kHalfStep=static_cast<double>(kHeightScale)*0.5;
inline std::uint16_t QuantizeNear(double local) noexcept {
    const double s=(local-kBodyY-static_cast<double>(kHeightOffset))/static_cast<double>(kHeightScale);
    if(!(s>0.0))return 0;
    if(s>=65535.0)return 65535;
    return static_cast<std::uint16_t>(std::floor(s+0.5));
}
// The sample's local height as the height field computes it (float q * scale + offset, then the body's y).
inline double StoredLocal(std::uint16_t q) noexcept { return static_cast<double>(Dequantize(q))+kBodyY; }

// One cell's surface (the height field's fold 0, and the render's index order a,b,c,d,c,b): A (c, r), B (c+1, r),
// C (c, r+1), D (c+1, r+1); fx, fz in [0, 1] across the cell. Triangle ABC where fx + fz <= 1, else DCB.
inline double FoldHeight(double a,double b,double c,double d,double fx,double fz) noexcept {
    if(fx+fz<=1.0)return a+fx*(b-a)+fz*(c-a);
    return d+(1.0-fx)*(c-d)+(1.0-fz)*(b-d);
}
// The streamed ground's world height at (wx, wz) as a ray finds it: the four samples around (each the final ground,
// stored as the block stores it under this origin's y), the cell's fold. The samples are on the world's 4 m grid.
inline double SurfaceY(const GroundState& ed,double originY,double wx,double wz) {
    originY+=ed.BlockLift(BlockOf(wx,wz));
    const double gx=std::floor(wx/kCell),gz=std::floor(wz/kCell);
    const double x0=gx*kCell,z0=gz*kCell;
    const auto at=[&](double x,double z) { return StoredLocal(QuantizeNear(ed.Sample(x,z)-originY))+originY; };
    return FoldHeight(at(x0,z0),at(x0+kCell,z0),at(x0,z0+kCell),at(x0+kCell,z0+kCell),(wx-x0)/kCell,(wz-z0)/kCell);
}

// The window's blocks' rectangle in local coordinates (the ground's edge); false when no block fits.
inline bool WindowRect(const Window& w,double lo[2],double hi[2]) noexcept {
    const double in=w.half-w.margin;
    if(!(in>=kBlock*0.5))return false;
    const double o[2]={w.origin.x,w.origin.z};
    for(int a=0;a<2;++a) {
        const double first=std::ceil((-in+o[a])/kBlock),last=std::floor((in+o[a])/kBlock)-1.0;   // block indices
        if(last<first)return false;
        lo[a]=first*kBlock-o[a];hi[a]=(last+1.0)*kBlock-o[a];
    }
    return true;
}
// ---------------------------------------------------------------------------------------------------- shells leaving the window
// docs/re/streamworld-re.md §7.4, §11.14. The window's ground is WindowRect; past it there is no collision (no block is laid
// outside the window), so a shell landing there would fly on through where the ground is until its life ends: no burst, no
// crater. Take over the shell until arrival, when its physical owner is
// looked up again. A rebase or a new district may bring it back in range.
enum class FarCall : int { kLeave,kWait,kTake };
// A bursting shell at local `p` (m) with velocity `v` (m/s), `im` its predicted impact (world, PredictImpact against the
// final ground), `tick` s the frame's step:
//  - kLeave: no impact predicted, or it lands on the ground of this window or of another member's (`others`) (the game bursts it there: the stock damage, the dig
//    of terrain_destruct's blast);
//  - kTake: it lands outside, and either within this step (where there is no ground to stop it) or its next position is
//    past the Havok world's side (|x| or |z| over w.half: before it leaves);
//  - kWait: it lands outside, later: it flies on in the window (it may hit something on the way, the game's).
inline bool LandsInside(const Window& w,double x,double z) noexcept {
    double lo[2],hi[2];
    if(!WindowRect(w,lo,hi))return false;
    x-=w.origin.x;z-=w.origin.z;
    return x>=lo[0] && x<=hi[0] && z>=lo[1] && z<=hi[1];
}
// `others`: the room's other windows now (the members' that have not taken the last origin shift yet, each at the origin it still
// has): a shell landing on ground one of them has bursts there, for that member, as the game does it.
inline FarCall FarShellCall(const Window& w,const double p[3],const double v[3],const Impact& im,double tick,
                            const Window* others=nullptr,std::size_t count=0) noexcept {
    if(!im.hit || LandsInside(w,im.x,im.z))return FarCall::kLeave;
    for(std::size_t i=0;i<count;++i)if(LandsInside(others[i],im.x,im.z))return FarCall::kLeave;
    if(im.t<=tick)return FarCall::kTake;
    const double nx=p[0]+v[0]*tick,nz=p[2]+v[2]*tick;
    if(!(std::fabs(nx)<w.half) || !(std::fabs(nz)<w.half))return FarCall::kTake;
    return FarCall::kWait;
}
// The far probe's shot (streamworld.cpp FarStart): lobbed along +x to `dist` m from the player at (x, z), at least 1.5 km past
// the window's side, from over the player or, in a window too wide for that, 3.5 km inside the side: what it is to show (a
// shell that comes down past the window's ground is taken and digs) is all at the side, and a flat shot across the whole
// window runs into its hills. Started as high as the first path that comes down past the ground. !ok: none up to kFarTop.
struct FarLob { bool ok=false;double p[3]{},v[3]{},a[3]{},target[2]{}; };
constexpr double kFarFlightS=10.0,kFarTop=3000.0;
inline FarLob LobPast(const GroundState& ed,const Window& w,double x,double z,double dist) {
    FarLob f;
    const double side=w.half+w.origin.x,t=kFarFlightS;
    f.target[0]=std::max(x+dist,side+1500.0);f.target[1]=z;
    f.p[0]=std::max(x,side-3500.0);f.p[2]=z;
    f.a[1]=-9.8;
    f.v[0]=(f.target[0]-f.p[0])/t;
    const double from=ed.Sample(f.p[0],z),to=ed.Sample(f.target[0],z);
    for(double up=300.0;up<=kFarTop && !f.ok;up+=300.0) {
        f.p[1]=from+up;f.v[1]=(to-f.p[1]+0.5*9.8*t*t)/t;
        const Impact im=PredictImpact(ed,f.p,f.v,f.a,2.0*t,0.25);
        f.ok=im.hit && im.t>0.0 && !LandsInside(w,im.x,im.z);
    }
    return f;
}
// A taken shell's crater: world (x, z), the blast's radius and centre depth (terraindig::CentreDepth), when it would have
// landed (ms, the caller's clock).
struct FarShell {
    double x=0,z=0,radius=0,depth=0;
    std::uint64_t due=0;
    double y=0;
    float damage=0;
    std::uint16_t flags=0;
};
// A round can leave one physics window and land in another after a
// player flight or a host expansion. Use the landing *epoch*, not the
// point's local coordinates at departure. No owner or damage pointer
// from a published native entity is used by this calculation.
inline bool Reentered(const FarShell& f,const Window& w,bool source,bool loaded) noexcept {
    return source && loaded && f.damage>0 && f.radius>0 && f.radius<=kMaxEditRadius &&
           std::isfinite(f.y) && LandsInside(w,f.x,f.z);
}
inline void FarCentre(const FarShell& f,const Origin& o,float local[4]) noexcept {
    local[0]=static_cast<float>(f.x-o.x);local[1]=static_cast<float>(f.y-o.y);
    local[2]=static_cast<float>(f.z-o.z);local[3]=1.f;
}
// One ordered node per accepted shell. The game can sustain more than
// 1024 concurrent rounds. Expiry is O(1) when no shot is due and arrivals
// with the same timestamp retain their capture order. Reserve the entire
// delivery batch before removing anything, so OOM leaves the queue intact.
template<class Shot> class FarQueue {
public:
    bool Push(Shot f) {
        if(!std::isfinite(f.x+f.y+f.z+f.radius+f.depth+f.damage) ||
           !(f.radius>0.0) || f.depth<0 || f.damage<0 || !(f.depth>0 || f.damage>0))return false;
        const auto due=f.due;
        q_.emplace(due,std::move(f));
        return true;
    }
    std::vector<Shot> TakeDue(std::uint64_t now) {
        std::vector<Shot> due;
        if(q_.empty() || q_.begin()->first>now)return due;
        const auto end=q_.upper_bound(now);
        due.reserve(static_cast<std::size_t>(std::distance(q_.begin(),end)));
        for(auto it=q_.begin();it!=end;++it)due.push_back(std::move(it->second));
        q_.erase(q_.begin(),end);
        return due;
    }
    std::size_t Size() const noexcept {return q_.size();}
    void Clear() noexcept {q_.clear();}
private:
    std::multimap<std::uint64_t,Shot> q_;
};
using FarShells=FarQueue<FarShell>;
// ---------------------------------------------------------------------------------------------------- the STREAM file
// pylib/streamworld.py (docs/re/streamworld-re.md §11, docs/notes/streamworld-data.md §4.10), two kinds behind one 40-byte header
// '<4sIIIffIffHH' (the version the kind's own, the last word the kind):
//  - kPool, a map's own: 112 bytes a slot '<32s64s3fI', the ground the test range's;
//  - kPlace, a real place: no slots; the base map whose pool and files it uses, the hi-res pack's site, the place's world origin
//    in the site's frame, the origin's height, the hash of the site's data, the coarse grid's polynomials.
// The version is the kind's own. A pool's is 3 (2026-12-24): parked under y -1000, where no spawn ray reaches (kSpawnRayEnd); one of 2 parks
// at -600 and is an old install. A place's file comes with the published packs and has not changed: 2.
constexpr std::uint32_t kPoolVersion=3,kPlaceVersion=2;
constexpr std::uint16_t kStreamPool=0,kStreamPlace=1;
constexpr int kGeoTerms=15;
constexpr std::size_t kStreamHeader=40,kStreamSlotBytes=112,kPlaceBindingBytes=360;
struct PlaceBinding {
    char base[33]={},site[33]={},place[33]={};
    std::int32_t e0=0,n0=0;
    double originY=0;
    std::uint64_t dataHash=0;
    double col[kGeoTerms]={},row[kGeoTerms]={};
};
// Where the ray ends with which the game stands what a script creates on the ground (0x1DC870: from 1 m over its point down to this
// y; CreatePlayer 0x1DC4D7 and two more creators). It is cast before the pool is laid, so a slot parked over it is the ground it finds.
constexpr float kSpawnRayEnd=-1000.0f;
// A soldier stands under the ground with the feet more than this under it: put on it as it is laid (StandOnLaid).
constexpr double kSunkFeet=0.05,kPutOver=0.1;
// The height (the feet, the surface's own frame) to put one at whose ground was only laid now, or NaN: on it or over it already.
inline double StandOnLaid(double feet,double surface) noexcept {
    return std::isfinite(feet) && std::isfinite(surface) && feet<surface-kSunkFeet ? surface+kPutOver : std::numeric_limits<double>::quiet_NaN();
}
// Where the game puts one it creates (0x1DC870's answer) on a streamed map. Its ray finds only the ground laid by then: none at a
// mission's start, none where a later wave comes up far from everyone, and then a group's members are not made at all (0x1D8B40).
// `hit`, `hitY`: the ray's; `surface`: the streamed ground there (NaN: none, the game's own answer stands). What the ray found on the
// ground or over it (a roof, a bridge) stays; nothing found, or something under the ground, is the ground. `ours`: not the game's answer.
constexpr double kSpawnUnder=1.0,kSpawnLift=0.01;   // m; the second: the game's own over what it hit
struct SpawnPut { bool stands=false; double y=0; bool ours=false; };
inline SpawnPut SpawnOn(bool hit,double hitY,double surface) noexcept {
    if(!std::isfinite(surface) || (hit && hitY>=surface-kSpawnUnder))return {hit,hitY,false};
    return {true,surface+kSpawnLift,true};
}
struct StreamSlot { char model[33]={},body[65]={}; float park[3]={}; };
struct StreamFile {
    std::uint32_t version=0,count=0,ring=0,samples=0;
    std::uint16_t kind=kStreamPool;
    PlaceBinding place;   // kStreamPlace
    float block=0,cell=0,offset=0,scale=0;
    std::uint16_t flatQ=0;
    std::vector<StreamSlot> slots;
};
namespace detail {
inline float GetF32(const unsigned char* p) noexcept { const std::uint32_t v=GetU32(p);float f;std::memcpy(&f,&v,4);return f; }
}
// False (and `why` says which) when the bytes are not a STREAM file this runtime's blocks match.
inline bool ParseStream(const unsigned char* p,std::size_t n,StreamFile& out,const char** why) {
    const auto fail=[&](const char* w){ if(why)*why=w;return false; };
    if(!p || n<kStreamHeader)return fail("shorter than its header");
    if(std::memcmp(p,"EDSW",4)!=0)return fail("not EDSW");
    StreamFile f;
    f.version=detail::GetU32(p+4);f.count=detail::GetU32(p+8);f.ring=detail::GetU32(p+12);
    f.block=detail::GetF32(p+16);f.cell=detail::GetF32(p+20);f.samples=detail::GetU32(p+24);
    f.offset=detail::GetF32(p+28);f.scale=detail::GetF32(p+32);
    f.flatQ=static_cast<std::uint16_t>(p[36]|p[37]<<8);
    f.kind=static_cast<std::uint16_t>(p[38]|p[39]<<8);
    if(f.kind>kStreamPlace)return fail("neither a pool's nor a place's");
    if(f.version!=(f.kind==kStreamPool ? kPoolVersion : kPlaceVersion))return fail("version is not the runtime's: an old install, install again");
    if(f.kind==kStreamPool && ((f.count!=kPoolSlots && f.count!=kSmallPoolSlots && f.count!=kFleetPoolSlots) || f.ring>f.count))return fail("slot count is not the runtime's");
    if(f.block!=static_cast<float>(kBlock) || f.cell!=static_cast<float>(kCell) || f.samples!=static_cast<std::uint32_t>(kSamples))
        return fail("block / cell / samples are not the runtime's");
    if(f.offset!=kHeightOffset || f.scale!=kHeightScale)return fail("height quantisation is not the runtime's");
    if(f.kind==kStreamPlace) {
        if(f.count || f.ring || n!=kStreamHeader+kPlaceBindingBytes)return fail("a place's file has another size or slots");
        const unsigned char* q=p+kStreamHeader;
        PlaceBinding& b=f.place;
        char* const names[3]={b.base,b.site,b.place};
        for(int k=0;k<3;++k) {
            std::memcpy(names[k],q+32*k,32);
            if(!names[k][0])return fail("a place's file without its base map, site or place");
            for(const char* c=names[k];*c;++c)
                if(!((*c>='A' && *c<='Z') || (*c>='a' && *c<='z') || (*c>='0' && *c<='9') || *c=='_'))return fail("a place's file with a name that is not one");
        }
        b.e0=static_cast<std::int32_t>(detail::GetU32(q+96));b.n0=static_cast<std::int32_t>(detail::GetU32(q+100));
        b.originY=detail::GetF64(q+104);
        b.dataHash=static_cast<std::uint64_t>(detail::GetU32(q+112))|static_cast<std::uint64_t>(detail::GetU32(q+116))<<32;
        for(int k=0;k<kGeoTerms;++k){b.col[k]=detail::GetF64(q+120+8*k);b.row[k]=detail::GetF64(q+120+8*(kGeoTerms+k));}
        if(!(std::fabs(b.originY)<=10000.0))return fail("a place's origin height is not usable");
        for(int k=0;k<kGeoTerms;++k)if(!std::isfinite(b.col[k]) || !std::isfinite(b.row[k]))return fail("a place's map polynomial is not usable");
        out=std::move(f);
        return true;
    }
    if(n!=kStreamHeader+static_cast<std::size_t>(f.count)*kStreamSlotBytes)return fail("size is not header + slots");
    for(std::uint32_t i=0;i<f.count;++i) {
        const unsigned char* s=p+kStreamHeader+static_cast<std::size_t>(i)*kStreamSlotBytes;
        StreamSlot sl;
        std::memcpy(sl.model,s,32);std::memcpy(sl.body,s+32,64);
        for(int k=0;k<3;++k)sl.park[k]=detail::GetF32(s+96+4*k);
        if(!sl.model[0] || !std::isfinite(sl.park[0]) || !std::isfinite(sl.park[1]) || !std::isfinite(sl.park[2]))
            return fail("a slot without a model or a parking place");
        if(sl.park[1]>=kSpawnRayEnd)return fail("a slot parked where the game would stand the player on it (over y -1000)");
        for(const StreamSlot& o:f.slots)
            if(std::fabs(o.park[0]-sl.park[0])<1.0f && std::fabs(o.park[1]-sl.park[1])<1.0f && std::fabs(o.park[2]-sl.park[2])<1.0f)
                return fail("two slots parked on one place");
        f.slots.push_back(sl);
    }
    out=std::move(f);
    return true;
}

// ---------------------------------------------------------------------------------------------------- a block's build
// The pool's render piece (pylib/fmb_build.py leaf_blob, fold_bc): 8 x 8 leaves of 33 x 33 vertices, leaf (lc, lr)
// covering samples [lc*32, lc*32+32] x [lr*32, lr*32+32], its vertex r*33 + c at model (x, z) = ((lc*32+c)*4,
// (lr*32+r)*4). Normals from the final ground's central differences (neighbour blocks' samples at the edges).
constexpr int kLeafCells=32,kLeafSide=kLeafCells+1,kLeavesPerSide=kCells/kLeafCells,kLeaves=kLeavesPerSide*kLeavesPerSide;
constexpr int kLeafVerts=kLeafSide*kLeafSide;
struct BlockBuild {
    BlockKey key;
    double heightShift=0.0;                       // Y offset of the whole block, shared by all its leaves and body
    std::vector<std::uint16_t> q;                 // kSamples^2, row-major (j * kSamples + i): the height field's storage
    std::vector<terraindig::Vertex> verts;        // kLeaves * kLeafVerts, leaf lr*8+lc first
    float lo[kLeaves]={},hi[kLeaves]={};          // each leaf's model y range
};
struct BlockScratch {
    std::vector<double> heights,depths;
};
// A borrowed immutable layer from the worker's bounded hot-block cache.
// The job holds the corresponding terrain while this view is consumed.
struct BlockBase {
    BlockKey key{};
    const Terrain* terrain=nullptr;
    std::vector<double> y;
};
inline void BuildBlock(const GroundState& ed,const BlockKey& k,double originY,BlockBuild& out,BlockScratch& work,
                       const BlockBase* base=nullptr) {
    out.key=k;
    out.heightShift=ed.BlockLift(k);
    originY+=out.heightShift;
    constexpr int kRing=kSamples+2;   // one sample more on each side for the normals
    auto& h=work.heights;
    h.resize(static_cast<std::size_t>(kRing)*kRing);
    ed.BlockDepths(k,work.depths);
    const auto* land=ed.BaseTerrain().get();
    const auto* deck=base && land && base->key==k && base->terrain==land && base->y.size()==kRing*kRing ?
        base->y.data() : nullptr;
    const double ox=BlockOriginX(k),oz=BlockOriginZ(k);
    for(int j=0;j<kRing;++j)
        for(int i=0;i<kRing;++i)
        {
            const double x=ox+(i-1)*kCell,z=oz+(j-1)*kCell;
            const auto at=static_cast<std::size_t>(j)*kRing+i;
            const double dig=work.depths.empty() ? 0. : work.depths[at];
            h[at]=(deck ? deck[at] : land ? land->Deck(x,z) : ed.Base(x,z))-dig-originY;
        }
    out.q.resize(static_cast<std::size_t>(kSamples)*kSamples);
    for(int j=0;j<kSamples;++j)
        for(int i=0;i<kSamples;++i)
            out.q[static_cast<std::size_t>(j)*kSamples+i]=QuantizeNear(h[static_cast<std::size_t>(j+1)*kRing+i+1]);
    out.verts.resize(static_cast<std::size_t>(kLeaves)*kLeafVerts);
    for(int lr=0;lr<kLeavesPerSide;++lr)
        for(int lc=0;lc<kLeavesPerSide;++lc) {
            const int leaf=lr*kLeavesPerSide+lc;
            float lo=std::numeric_limits<float>::infinity(),hi=-lo;
            for(int r=0;r<kLeafSide;++r)
                for(int c=0;c<kLeafSide;++c) {
                    const int i=lc*kLeafCells+c,j=lr*kLeafCells+r;
                    terraindig::Vertex& v=out.verts[static_cast<std::size_t>(leaf)*kLeafVerts+static_cast<std::size_t>(r)*kLeafSide+c];
                    const float y=Dequantize(out.q[static_cast<std::size_t>(j)*kSamples+i]);
                    v.p[0]=static_cast<float>(i*kCell);v.p[1]=y;v.p[2]=static_cast<float>(j*kCell);
                    const double dx=(h[static_cast<std::size_t>(j+1)*kRing+i+2]-h[static_cast<std::size_t>(j+1)*kRing+i])/(2.0*kCell);
                    const double dz=(h[static_cast<std::size_t>(j+2)*kRing+i+1]-h[static_cast<std::size_t>(j)*kRing+i+1])/(2.0*kCell);
                    const double len=std::sqrt(dx*dx+1.0+dz*dz);
                    v.n[0]=static_cast<float>(-dx/len);v.n[1]=static_cast<float>(1.0/len);v.n[2]=static_cast<float>(-dz/len);
                    lo=std::min(lo,y);hi=std::max(hi,y);
                }
            out.lo[leaf]=lo;out.hi[leaf]=hi;
        }
}
inline void BuildBlock(const GroundState& ed,const BlockKey& k,double originY,BlockBuild& out) {
    BlockScratch work;
    BuildBlock(ed,k,originY,out,work);
}
// A leaf's place in the block from its model box (the chunk's L+0x10 centre, +0x20 half): -1 when it is not one.
inline int LeafOf(float cx,float cz,float hx,float hz) noexcept {
    const float side=static_cast<float>(kLeafCells*kCell);
    if(!(std::fabs(2.0f*hx-side)<0.5f) || !(std::fabs(2.0f*hz-side)<0.5f))return -1;
    const float fc=(cx-hx)/side,fr=(cz-hz)/side;
    const int lc=static_cast<int>(std::floor(fc+0.5f)),lr=static_cast<int>(std::floor(fr+0.5f));
    if(lc<0 || lr<0 || lc>=kLeavesPerSide || lr>=kLeavesPerSide || std::fabs(fc-lc)>0.01f || std::fabs(fr-lr)>0.01f)return -1;
    return lr*kLeavesPerSide+lc;
}

// The umbra object box (fieldshare.cpp CopyChunk, the game's own): rows k = half k * world row k, row 3 = centre over
// the world matrix + w (the constant at EDF+0x1765B90) * its row 3. False when any value is not finite or past
// `most` (umbra's space library is ruined by a wild box: docs/feedback/feedback-2026-10-25-greymap.md).
inline bool ObbOf(const float centre[3],const float half[3],const float world[16],const float w[4],float obb[16],float most=1e6f) noexcept {
    for(int i=0;i<4;++i) {
        obb[i]=half[0]*world[i];
        obb[4+i]=half[1]*world[4+i];
        obb[8+i]=half[2]*world[8+i];
        obb[12+i]=centre[0]*world[i]+centre[1]*world[4+i]+centre[2]*world[8+i]+w[i]*world[12+i];
    }
    for(int i=0;i<16;++i)if(!std::isfinite(obb[i]) || std::fabs(obb[i])>most)return false;
    return true;
}

// ---------------------------------------------------------------------------------------------------- the probe's track
// The racetrack the probe's focus flies (tests/autopilot/streamworld_run.py): the rectangle x in [-xh, xh], z in
// [-zh, zh] (local), counter-clockwise from (-xh, -zh); `s` m along it.
inline void TrackAt(double xh,double zh,double s,double* x,double* z) noexcept {
    const double lap=4.0*(xh+zh);
    double t=std::fmod(s,lap);
    if(t<0.0)t+=lap;
    if(t<2.0*xh){*x=-xh+t;*z=-zh;return;}
    t-=2.0*xh;
    if(t<2.0*zh){*x=xh;*z=-zh+t;return;}
    t-=2.0*zh;
    if(t<2.0*xh){*x=xh-t;*z=zh;return;}
    t-=2.0*xh;
    *x=-xh;*z=zh-t;
}

// The autopilot's `probe streamworld ...` (src/streamworld.cpp, tests/autopilot/streamworld_run.py):
//   status                       the slot table, the ground under the player, the last frame's cost
//   dig X Z [RADIUS] [DEPTH]     one edit event at world (X, Z) (default 20 m, 6 m)
//   racetrack [dist=M] [speed=M/S] [alt=M] [xh=M] [zh=M] [r=M] [slots=N] [digs=N]
//                                a focus flown round the rectangle |x| <= xh, |z| <= zh (local) for dist m at speed,
//                                its radius r, the pool capped at `slots` (so blocks are recycled), `digs` events far
//                                ahead of it on the track; then a tank parked on the first dig's block for 10 s.
//   straight [dist=M] [speed=M/S] [alt=M] [shiftat=M]
//                                the soldier warped along +x from where it stands for dist m, the room's origin moved each
//                                time it is shiftat m from it (the players' own rule, streamworld_origin.h, with a nearer
//                                threshold), a parked tank left at the start; then it comes down and lands
//   stop                         whatever runs is over (SWRUN stop: asked), or nothing does (SWRUN idle)
//   far [DIST]                   a shell lobbed from over the player to DIST m along +x, or past the window if that is farther:
//                                taken over, its crater in the edit table when it lands, and in its block's build
struct ProbeRequest {
    enum Kind : int { kNone,kStatus,kDig,kTrack,kFar,kAway,kStraight,kWin,kStop } kind=kNone;
    double x=0,z=0,radius=20.0,depth=6.0;
    double dist=50000.0,speed=400.0,alt=150.0,xh=1700.0,zh=1000.0,r=600.0;
    int slots=9,digs=3;
    double hold=10.0;   // s at least the focus holds still on its filled ring before it flies (then till the memory settles)
    double shiftAt=8192.0;   // straight
    static constexpr double kAxisMetres=516000.,kJourneyMetres=5000000.;
    bool journey=false;         // unoccupied geographic range, independent of named rear battles
    unsigned angle=0;          // degrees from positive world X towards Z
    bool roundSync=false;      // offline, observe a naturally fired round through a one-block rebase
    bool returnTrip=false;     // after the complete observation, revisit the same living squad
    double dirX=1.,dirZ=0.;
    bool terrainOnly=false;   // ordinary missions have no range vehicle placement service
    bool battle=false,hit=false,engage=false,reserve=false,pressure=false,projectiles=false,seam=false; // offline resident, contact or strictly passive combat test
    int tow=0;          // 1: the player's soldier is towed round the track (its velocity written, as the parachute's): the
                        // foci are the game's own (the player and its 3 s look-ahead), the camera and the move area
                        // follow a real object
    int outer=0;        // 1: first the bodies at the far corners of the physics worlds (streamworld_outer.h)
};
// The `win` probe's waves (streamworld.cpp WinStep), looked at every tick. The foes that come together (no more of them for quietMs) are
// one arrival: a wave when nobody but the struck was there, landed on the standing wave otherwise (what a transport drops). A wave stands
// standMs from its first foe, then all are struck down; one that lives through it is struck again alone, every hitMs. The script makes the
// next wave as soon as the last one fell, in the very memory its foes left (run 7 of 2026-12-23: 8 of 32): `Ref` tells an object from
// another later at its address (`Is`), as crew::WeakRef does.
template<class Ref> struct WinWaves {
    struct Arrival { int wave=0; std::size_t foes=0; bool landed=false; };
    int n=0;
    std::uint64_t since=0,cameAt=0,hitAt=0;   // of the wave's first foe, the last one that came, the last strike
    std::vector<Ref> known,struck;            // the living of the last look; the last strike's
    Arrival coming;
    // `came`: the foes not there before; `targets`: those to strike now. True: `over` is an arrival now over.
    template<class T,class Make> bool Look(std::uint64_t now,std::uint64_t standMs,std::uint64_t quietMs,std::uint64_t hitMs,const std::vector<T*>& living,
                                           Make make,std::vector<T*>& came,std::vector<T*>& targets,Arrival& over) {
        came.clear();targets.clear();
        const auto in=[](const std::vector<Ref>& of,const T* o){return std::any_of(of.begin(),of.end(),[o](const Ref& r){return r.Is(o);});};
        std::vector<Ref> seen;
        bool others=false;   // one not struck, there before
        for(T* o:living) {
            if(!in(known,o))came.push_back(o);
            else {
                if(in(struck,o))targets.push_back(o);
                else others=true;
            }
            seen.push_back(make(o));
        }
        known=std::move(seen);
        if(!came.empty()) {
            if(!coming.foes) {
                coming.landed=others;
                if(!others){++n;since=now;}
                coming.wave=n;
            }
            coming.foes+=came.size();
            cameAt=now;
        }
        const bool closed=coming.foes && now-cameAt>=quietMs;
        if(closed){over=coming;coming=Arrival{};}
        if(hitAt && now-hitAt<hitMs)targets.clear();
        else if(targets.empty() && others && !coming.foes && now-since>=standMs) {
            targets=living;
            struck=known;
        }
        if(!targets.empty())hitAt=now;
        return closed;
    }
};
inline bool ParseProbe(const char* args,ProbeRequest& out,const char** why) {
    const auto fail=[&](const char* w){ if(why)*why=w;return false; };
    if(!args)return fail("no arguments");
    while(*args==' ')++args;
    ProbeRequest r;
    const auto word=[&](const char* w) {
        const std::size_t n=std::strlen(w);
        if(std::strncmp(args,w,n)!=0 || (args[n]!=0 && args[n]!=' '))return false;
        args+=n;return true;
    };
    const auto number=[&](double* v) {
        while(*args==' ')++args;
        if(!*args)return false;
        char* end=nullptr;
        const double d=std::strtod(args,&end);
        if(end==args || !std::isfinite(d) || (*end!=0 && *end!=' '))return false;
        *v=d;args=end;return true;
    };
    if(word("status"))r.kind=ProbeRequest::kStatus;
    else if(word("dig")) {
        r.kind=ProbeRequest::kDig;
        if(!number(&r.x) || !number(&r.z))return fail("dig wants X Z [RADIUS] [DEPTH]");
        if(number(&r.radius))number(&r.depth);
        Event e;e.seq=1;e.x=r.x;e.z=r.z;e.radius=r.radius;e.depth=r.depth;
        if(!ValidEvent(e))return fail("dig: not a valid event (radius 0..1000, depth 0..max(8, 2 radius))");
    } else if(word("far")) {
        r.kind=ProbeRequest::kFar;
        r.dist=5000.0;
        if(number(&r.dist) && !(r.dist>=100.0 && r.dist<=100000.0))return fail("far: DIST out of range (100..100000)");
    } else if(word("away")) {
        r.kind=ProbeRequest::kAway;
    } else if(word("stop")) {
        r.kind=ProbeRequest::kStop;
    } else if(word("win")) {
        r.kind=ProbeRequest::kWin;
    } else if(word("straight")) {
        r.kind=ProbeRequest::kStraight;
        r.alt=30.0;
        for(;;) {
            while(*args==' ')++args;
            if(!*args)break;
            const char* eq=std::strchr(args,'=');
            if(!eq)return fail("straight options are key=value");
            const std::string key(args,static_cast<std::size_t>(eq-args));
            args=eq+1;
            double v=0;
            if(!number(&v))return fail("straight: a value is not a number");
            if(key=="dist")r.dist=v;else if(key=="speed")r.speed=v;else if(key=="alt")r.alt=v;else if(key=="shiftat")r.shiftAt=v;
            else if(key=="terrain" && (v==0. || v==1.))r.terrainOnly=v!=0.;
            else if(key=="journey" && (v==0. || v==1.))r.journey=v!=0.;
            else if(key=="battle" && (v==0. || v==1.))r.battle=v!=0.;
            else if(key=="hit" && (v==0. || v==1.))r.hit=v!=0.;
            else if(key=="engage" && (v==0. || v==1.))r.engage=v!=0.;
            else if(key=="reserve" && (v==0. || v==1.))r.reserve=v!=0.;
            else if(key=="pressure" && (v==0. || v==1.))r.pressure=v!=0.;
            else if(key=="projectiles" && (v==0. || v==1.))r.projectiles=v!=0.;
            else if(key=="seam" && (v==0. || v==1.))r.seam=v!=0.;
            else if(key=="roundsync" && (v==0. || v==1.))r.roundSync=v!=0.;
            else if(key=="return" && (v==0. || v==1.))r.returnTrip=v!=0.;
            else if(key=="angle" && v>=0. && v<360. && std::floor(v)==v)r.angle=static_cast<unsigned>(v);
            else return fail("straight: unknown option (dist speed alt shiftat angle terrain journey battle hit engage return roundsync reserve pressure projectiles seam)");
        }
        if(r.seam && !r.projectiles)return fail("straight: seam requires the isolated paired projectile test");
        const int tests=int(r.reserve)+int(r.pressure)+int(r.projectiles);
        if(tests && (!r.terrainOnly || r.battle || r.hit || r.engage || r.dist!=54000. || tests!=1))
            return fail("straight: each floor probe requires a separate 54 km offline terrain test");
        if(r.hit && !r.battle)return fail("straight: the damage check requires a battle crossing");
        if(r.engage && (!r.battle || !r.terrainOnly || r.hit || r.dist<180000.))
            return fail("straight: engage needs a 180 km terrain battle crossing with no test hit");
        if(r.roundSync && (!r.returnTrip || r.dist<320000.))return fail("straight: roundsync requires a 320 km or longer passive return trip");
        if(r.journey && (!r.terrainOnly || !r.returnTrip || r.battle || r.hit || r.engage || r.roundSync ||
                         tests || r.seam || r.dist<=ProbeRequest::kAxisMetres))
            return fail("straight: journey needs a separate long geographic return trip without a battle");
        if(r.returnTrip && !r.engage && !r.journey)return fail("straight: return requires a passive battle or an empty-range journey");
        if(r.angle && ((!r.battle && !r.journey) || !r.terrainOnly))
            return fail("straight: route angles require a geographic crossing");
        const double radians=double(r.angle)*(3.14159265358979323846/180.);
        r.dirX=r.angle==90 || r.angle==270 ? 0. : std::cos(radians);
        r.dirZ=r.angle==0 || r.angle==180 ? 0. : std::sin(radians);
        const double axial=(std::max)(std::fabs(r.dirX),std::fabs(r.dirZ));
        const double farthest=r.journey ? ProbeRequest::kJourneyMetres : r.battle ? (r.terrainOnly ? 728000. : 200000.) : r.terrainOnly ? 120000. : 60000.;
        // Preserve the proven per-axis speed and the contact margin.
        // 728 km is a diagonal route, never 728 km along a single axis.
        if(!r.journey && r.dist*axial>ProbeRequest::kAxisMetres+.0001)return fail("straight: route exceeds 516 km on a horizontal axis");
        const double fastest=r.journey ? 8000. : r.engage ? (r.dist>ProbeRequest::kAxisMetres ? 8000./axial : r.dist>=320000. ? 8000. : 4000.) : 800.;
        if(!(r.dist>0 && r.dist<=farthest) || !(r.speed>0 && r.speed<=fastest) || !(r.alt>=2 && r.alt<=2000) || !(r.shiftAt>=2048 && r.shiftAt<=32768))
            return fail("straight: invalid distance, speed, altitude or shift threshold");
    } else if(word("racetrack")) {
        r.kind=ProbeRequest::kTrack;
        for(;;) {
            while(*args==' ')++args;
            if(!*args)break;
            const char* eq=std::strchr(args,'=');
            if(!eq)return fail("racetrack options are key=value");
            const std::string key(args,static_cast<std::size_t>(eq-args));
            args=eq+1;
            double v=0;
            if(!number(&v))return fail("racetrack: a value is not a number");
            if(key=="dist")r.dist=v;else if(key=="speed")r.speed=v;else if(key=="alt")r.alt=v;
            else if(key=="xh")r.xh=v;else if(key=="zh")r.zh=v;else if(key=="r")r.r=v;
            else if(key=="slots")r.slots=static_cast<int>(v);else if(key=="digs")r.digs=static_cast<int>(v);
            else if(key=="hold")r.hold=v;
            else if(key=="tow"){if(v!=0.0 && v!=1.0)return fail("racetrack: tow is 0 or 1");r.tow=static_cast<int>(v);}
            else if(key=="outer"){if(v!=0.0 && v!=1.0)return fail("racetrack: outer is 0 or 1");r.outer=static_cast<int>(v);}
            else return fail("racetrack: unknown option (dist speed alt xh zh r slots digs hold tow outer)");
        }
        if(!(r.dist>0 && r.dist<=1e6) || !(r.speed>0 && r.speed<=2000) || !(r.alt>=0 && r.alt<=2000) || !(r.xh>=100) ||
           !(r.zh>=100) || !(r.r>=0 && r.r<=4096) || r.slots<2 || r.slots>kPoolSlots || r.digs<0 || r.digs>8 ||
           !(r.hold>=0 && r.hold<=120))
            return fail("racetrack: a value out of range");
    } else return fail("expected status, dig, far, away, win, straight or racetrack");
    while(*args==' ')++args;
    if(*args)return fail("trailing words");
    out=r;
    return true;
}

}  // namespace crew::streamworld
