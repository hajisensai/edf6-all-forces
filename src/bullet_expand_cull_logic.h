// The bullets' broadphase group expansion cut to the parts the sweep can reach (bullet_expand_cull.cpp;
// tests/bullet_expand_cull_test.cpp runs the hooks on a private EDF.dll mapping against the stock addBody;
// docs/re/bullet-expand-cull-re.md). Addresses: EDF.dll TimeDateStamp 0x678CCB46.
#pragma once
#include <emmintrin.h>
#include <intrin.h>
#include <malloc.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <vector>

namespace crew::expand_cull {
// ---- stock EDF.dll ----
constexpr unsigned kAddBody=0x109DA0,kAddBodyEnd=0x10A002;        // hit_query::NpTargetCollector::addBody(this, body id)
constexpr std::uint64_t kAddBodyFnv=0x4cfbba1b6be3fbd5ull;          // FNV-1a over [kAddBody, kAddBodyEnd)
constexpr unsigned kAppend=0x11A9EC0,kAppendEnd=0x11A9F30;          // the collector's list append(this, id)
constexpr std::uint64_t kAppendFnv=0xd95186e44c367004ull;
// addBody's group walk: `mov rdi,[rdi+0A0h]; mov rbx,[rdi]; cmp rbx,rdi; je 109FEDh` and the loop after it. rbp the
// collector, rdi the group, esi the overlapped body's id; 0x109FED the epilogue (restores rbx / rbp / rsi).
constexpr unsigned kWalk=0x109F6F,kResume=0x109FED;
constexpr unsigned char kWalkStock[]{0x48,0x8B,0xBF,0xA0,0x00,0x00,0x00,0x48,0x8B,0x1F,0x48,0x3B,0xDF,0x74,0x6F};
// addBody's unwind info; the cave's: the same codes at offset 0, no prolog (it runs in addBody's frame as it is).
constexpr unsigned kAddBodyUnwind=0x1D2C420;
constexpr unsigned char kAddBodyUnwindStock[]{0x01,0x14,0x08,0x00,0x14,0x64,0x0B,0x00,0x14,0x54,0x0A,0x00,0x14,0x34,0x09,
                                              0x00,0x14,0x52,0x10,0x70};
constexpr unsigned char kCaveUnwind[]{0x01,0x00,0x08,0x00,0x00,0x64,0x0B,0x00,0x00,0x54,0x0A,0x00,0x00,0x34,0x09,
                                      0x00,0x00,0x52,0x00,0x70};
static_assert(sizeof(kCaveUnwind)==sizeof(kAddBodyUnwindStock));
// xgs World::CastShape(collector, world, &from, &to, &extent): the box of half size extent swept from -> to through
// the broadphase, each overlapped body to the collector's addBody. Only the two barrier casts are hooked here:
// type 0 enters CastBulletSweep through the walk instead. All three originate in step 1, driven by the batch
// step 0x237CF0. Each core's ray (0x8A0 -> 0x8B0) and its step-3 sphere (radius 0xBE0 = the extent) lie in that box.
constexpr unsigned kCast=0x11A70B0;
constexpr unsigned kCastCalls[]{0x234334,0x234982};
// The batch step's only call (0x704EB0): one step of every bullet. The box cache's generation goes up per call.
constexpr unsigned kStep=0x237CF0,kStepCall=0x704ED4;
// The step-3 command build (core, the 0xB0-byte command) and its only call, for the debug shadow check.
constexpr unsigned kBuild=0x231720,kBuildCall=0x2382B6;
constexpr unsigned kShapeBatch=0x11A8E40;     // the narrowphase batch (world, commands, n)
constexpr unsigned kSystem=0x20B2958;         // the xgs System (+0x10 the world)
constexpr unsigned kAabbTable=0x20F1930;      // the shape types' function table (+type*0x100+0x18: calcAabb)
// The damage settle (core+0x6E0 the queue: +8 its 0xA0-byte entries, +0x18 their count; each sent to its target's
// slots 10 / 9 / 11, where a death is handled, synchronously) and its only call inside step 1: 0x23426F, move type 1,
// before that type's cast 0x234334 (the other settles of the step, 0x2321B0's from 0x23832D, come after every cast).
// A settle with entries may change bodies (a death: removed, re-added, moved, another shape): the box cache's
// generation goes up after it. Chained at the load's end (damagestats redirects the same call).
constexpr unsigned kSettle=0x543920,kSettleCall=0x23426F;
constexpr std::size_t kQueueCount=0x18;
// The ray command build (core, the 0x70-byte command: core+0x8C0 on and 0x8D0 ids at 0x8C8, the collector inline at
// core+0x8F0 with its count at +0xC and the closest hit at +0x30) and its only call, in the batch step right after
// each bullet's step 1; the commands' batch 0x11A7AC0 (world, commands, n) after every bullet's, then each command's
// hits read (0x238700: the hit body +0x48; 0x234D20: the count, core+0x920 to the ray's end). For the shadow check.
constexpr unsigned kRayBuild=0x231840,kRayBuildCall=0x238014,kRayBatch=0x11A7AC0;
constexpr std::size_t kCoreRayOn=0x8C0,kCoreRayIds=0x8C8,kCoreRayCount=0x8D0,kCoreRayHits=0x8F0,kCoreRayBest=0x920;
constexpr std::size_t kRayCommandBytes=0x70;

struct Fingerprint { unsigned begin,end; std::uint64_t fnv; };
// FNV-1a over [begin, end) of the stock code the cut rests on.
constexpr Fingerprint kFingerprints[]{
    {kAddBody,kAddBodyEnd,kAddBodyFnv},
    {kAppend,kAppendEnd,kAppendFnv},
    {0x231720,0x231839,0x5124e22565d3bcf3ull},   // the step-3 build: no box test, the list's bodies as they are
    {0x11AA620,0x11AA64C,0xa48660fd22e41482ull}, // the bodies' fetch (reader slot 0x80 per id)
    {0x11A8A90,0x11A8E37,0x7280951b6ac02ad2ull}, // CastShapeToBodies: each body's shape in its transform
    {0x11A8E40,0x11A9261,0x1d731dc397d98e2full}, // the narrowphase batch
    {0x2359C0,0x235AD5,0xc3d39767abcb1d19ull},   // the step-1 filter: an empty list -> no cast; 0x8C8 / 0x8D8 from 0x818
    {0x238286,0x2382E2,0x873472f412a15c86ull},   // the batch's step-3 loop and its 0x11A8E40 call
    {0x233C39,0x233C47,0x2e751e5799d11c8aull},   // step 1 clears core+0x8C1 every step
    {0x2321F8,0x232240,0xd15176f36bd07a35ull},   // the hit handling: collector slot 3 the hits, +0xC the count, 0x70 each
    {0xDAB170,0xDAB183,0x40943da61589fbf8ull},   // hknpWorld reader slot 0x80 getBody: bodies + (id & 0xFFFFFF) * 0xB0
    {0xDAC200,0xDAC234,0x52b86e4e8bfbccceull},   // slot 0x68 isValid: index in range, flags & 3, +0x50 == id (int 0 / 1)
    {0x234250,0x23427C,0x35488a59917b0ebbull},   // step 1 type 1: the settle 0x543920 (rcx core+0x6E0) or the queue cleared
    {0x543920,0x54396C,0x9cbf22e249abefc8ull},   // the settle's head: the entries +8, their count +0x18 (0: no loop)
    {0x231840,0x2318DF,0x96c38df7a8a77646ull},   // the ray build: 0x8C0 / 0x8D0, the ids at 0x8C8 fetched as they are
    {0x237FF0,0x2380AF,0x8a5b473701efeb0full},   // the batch: step 1, the ray build per bullet; the rays' batch; their hits
    {0x234D20,0x234D49,0xce61e3362f498030ull},   // the ray's hit: core+0x8FC the count, core+0x920 the closest
};

// ---- SweepIndex: the group lists' writers ----
// The group list's writers (the closed set, docs/re/bullet-sweep-index-re.md), each called once from these sites with the
// group in rcx: the constructor, the destructor, Init, Clear (two sites), AddInstance.
struct WriterSite { unsigned site,target; };
constexpr WriterSite kWriterSites[]{{0x6E3C0A,0x109220},{0x6E3EBA,0x1093E0},{0x6E8C21,0x109750},
                                    {0x6E3E40,0x109900},{0x6EC7A6,0x109900},{0x6E8DCD,0x109470}};
// Copies trusted between writes are still checked against the live list on every kVerifyEvery'th use (debug or
// not); one found changed without a write ends the trust for the session (every use checked, as ExpandCull alone).
constexpr unsigned kVerifyEvery=64;

// The collector (core+0x800), the group, its nodes (a std::list: +0 next), the node's object.
constexpr std::size_t kCollectorCore=0x800;   // the bullet's collector is core+0x800
constexpr std::size_t kCollectorList=0x18,kCollectorCount=0x20,kCollectorCapacity=0x24;
constexpr unsigned kCapacityMask=0x3FFFFFFF;
constexpr std::size_t kCollectorFilter=0x80;  // a functor (vtable +0x10: bool(functor, unsigned* id)) or null
constexpr std::size_t kGroupList=0xA0;
constexpr std::size_t kNodeBody=0x10,kNodeOn=0xA0;
constexpr std::size_t kBodyId=0xF0;
// The bullet core.
constexpr std::size_t kCoreIds=0x8D8,kCoreCount=0x8E0,kCoreFlags=0xAF4,kCoreHits=0x990;
constexpr unsigned kFlagBlast=0x1000;         // set at the bullet's setup only (0x231D70); its 0x8D8 list the blast's query
// The command (0xB0): the body pointers' hkArray at +0x30, rewritten by every build.
constexpr std::size_t kCommandBytes=0xB0,kCommandBodies=0x30,kCommandBodiesEnd=0x40;
// The world (the cast's rdx, System+0x10): +0x58 the hknpWorld, its reader interface at +0x20 (vtable 0x18BC9C0).
constexpr std::size_t kWorldHknp=0x58,kHknpReader=0x20;
constexpr unsigned kReaderValidSlot=0x68/8;   // int isValid(id): the filter 0x1079D0 asks it before the fetch
constexpr unsigned kReaderBodySlot=0x80/8;    // hknpBody* (id)
constexpr std::size_t kBodyShape=0x78,kShapeType=0x18,kAabbStride=0x100,kAabbEntry=0x18;
// The hit collector: vtable slot 3 the hits, +0xC their count; a hit 0x70 bytes.
constexpr unsigned kHitsSlot=0x18/8;
constexpr std::size_t kHitCount=0xC,kHitBytes=0x70;
// The hit fields the game reads (0x2321B0 / 0x230CA0 / 0x238700): the position xyz, the normal xyz, the fraction, the
// hit body's id. 0x230CA0 copies the two vectors whole (w too); no reader of the copies' w was found.
constexpr std::size_t kHitPos=0x00,kHitNormal=0x10,kHitFraction=0x20,kHitBody=0x48;
constexpr std::size_t kHitReadDwords[]{0,1,2,4,5,6,8,0x12};
// A ray's closest hit (core+0x920) also picks the struck face's material: 0x1082E0 -> 0x11A9B60 reads its shape key
// +0x4C and its u16 material id +0x58. The step-3 hits' call passes 0 instead (0x23237D).
constexpr std::size_t kHitShapeKey=0x4C,kHitMaterial=0x58;
// The bits of a hit's dword the game reads; the rest is padding or never read.
constexpr unsigned HitReadBits(std::size_t dw,bool ray) noexcept {
    for(const std::size_t r:kHitReadDwords)if(r==dw)return ~0u;
    if(ray && dw==kHitShapeKey/4)return ~0u;
    if(ray && dw==kHitMaterial/4)return 0xFFFFu;
    return 0;
}

// A body whose world box (its shape's calcAabb in its transform) is farther from the swept segment than the extent
// plus this cannot be hit by the ray or the sphere (the cast's accuracy 0.001; 10 km floats 0.001 apart).
constexpr double kMargin=0.1;

template<class T> inline T Rd(const void* p,std::size_t off) noexcept { T v;std::memcpy(&v,static_cast<const unsigned char*>(p)+off,sizeof(T));return v; }

// The cast's sweep: the segment from -> to swept by a cube of half size e = max |extent| + kMargin (a superset of the
// box the broadphase sweeps, of the ray and of the step-3 sphere). Touches: the boxes overlap and the slab test (in
// doubles, the reciprocals once a cast).
struct Sweep {
    double lo[3],hi[3];        // the swept box: min(from, to) - e .. max(from, to) + e
    float flo[3],fhi[3];       // the same rounded outward to floats: the first, cheap test
    float finv[3],fseLo[3],fseHi[3],fslack[3];   // conservative float slab pre-filter (never rejects what Exact keeps)
    double s[3],inv[3];
    bool flat[3];
    bool fslab[3];
    bool anyFslab;
    double e;
    // Take the inputs before the native cast. It can run nested casts and
    // modify the passed arrays, and many casts never expand a single group.
    struct Input {
        float from[3],to[3];
        double radius;
        bool Capture(const float a[3],const float b[3],const float extent[3]) noexcept {
            double m=0;
            for(int k=0;k<3;++k) {
                if(!std::isfinite(a[k]) || !std::isfinite(b[k]) || !std::isfinite(extent[k]))return false;
                from[k]=a[k];to[k]=b[k];
                const double r=std::fabs(static_cast<double>(extent[k]));
                if(r>m)m=r;
            }
            radius=m+kMargin;
            return true;
        }
    };
    void Prepare(const Input& in) noexcept {
        e=in.radius;
        anyFslab=false;
        for(int k=0;k<3;++k) {
            const double a=in.from[k],b=in.to[k];
            lo[k]=(a<b ? a : b)-e;hi[k]=(a>b ? a : b)+e;
            s[k]=a;
            const double d=b-a;
            flat[k]=d==0.0;
            inv[k]=flat[k] ? 0.0 : 1.0/d;
            flo[k]=static_cast<float>(lo[k]);
            if(static_cast<double>(flo[k])>lo[k])flo[k]=std::nextafter(flo[k],-std::numeric_limits<float>::infinity());
            fhi[k]=static_cast<float>(hi[k]);
            if(static_cast<double>(fhi[k])<hi[k])fhi[k]=std::nextafter(fhi[k],std::numeric_limits<float>::infinity());
            fslab[k]=false;finv[k]=fseLo[k]=fseHi[k]=fslack[k]=0.0f;
            if(!flat[k]) {
                const double absA=std::fabs(a),absB=std::fabs(b);
                const double span=(absA>absB ? absA : absB)+e;
                const double err=16.0*1.1920929e-7*span*std::fabs(inv[k]);
                const float fi=static_cast<float>(inv[k]);
                if(std::isfinite(err) && err<0.05 && std::isfinite(fi) && fi!=0.0f) {
                    fslab[k]=true;
                    anyFslab=true;
                    finv[k]=fi;
                    fseLo[k]=static_cast<float>(a+e);
                    fseHi[k]=static_cast<float>(a-e);
                    fslack[k]=static_cast<float>(err)+1.0e-5f;
                }
            }
        }
    }
    bool Set(const float from[3],const float to[3],const float extent[3]) noexcept {
        Input in;
        if(!in.Capture(from,to,extent))return false;
        Prepare(in);
        return true;
    }
    bool Touches(const float blo[3],const float bhi[3]) const noexcept {
        // The boxes' overlap in floats (flo <= lo, fhi >= hi: never refuses what the doubles keep); most parts end here.
        if(!((blo[0]<=fhi[0]) & (bhi[0]>=flo[0]) & (blo[1]<=fhi[1]) & (bhi[1]>=flo[1]) & (blo[2]<=fhi[2]) & (bhi[2]>=flo[2])))return false;
        return Exact(blo,bhi);
    }
    // Scalar and packed paths have already done the same six float comparisons.
    bool Exact(const float blo[3],const float bhi[3]) const noexcept {
        for(int k=0;k<3;++k)
            if(!(static_cast<double>(blo[k])<=hi[k] && static_cast<double>(bhi[k])>=lo[k]))return false;
        double t0=0.0,t1=1.0;
        for(int k=0;k<3;++k) {
            if(flat[k])continue;   // the overlap above: s within [blo - e, bhi + e]
            double u=(static_cast<double>(blo[k])-e-s[k])*inv[k],v=(static_cast<double>(bhi[k])+e-s[k])*inv[k];
            if(u>v){const double w=u;u=v;v=w;}
            if(u>t0)t0=u;
            if(v<t1)t1=v;
            if(t0>t1)return false;
        }
        return true;
    }
};

// One generation's body boxes on one thread (a step's, up to a damage settle): direct-mapped by the body index (id & 0xFFFFFF), tagged with the whole id and
// the generation (0 never one). An unbounded box (-inf .. +inf: no shape, no calcAabb, not a box) is kept by
// every sweep.
struct BoxEntry { float lo[3]; unsigned id; float hi[3]; unsigned gen; };
static_assert(sizeof(BoxEntry)==32);
class BoxCache {
public:
    static constexpr unsigned kBits=17,kSlots=1u<<kBits;
    explicit BoxCache(BoxEntry* storage) noexcept : slots(storage) {}   // kSlots zeroed entries
    // The id's slot: its box this step when Current, else to be filled (Fill).
    BoxEntry& Slot(unsigned id) noexcept { return slots[id&(kSlots-1)]; }
    static bool Current(const BoxEntry& s,unsigned id,unsigned gen) noexcept { return s.gen==gen && s.id==id; }
    // `ok` false: unbounded (kept by every sweep).
    static void Fill(BoxEntry& s,unsigned id,unsigned gen,bool ok) noexcept { if(!ok)Unbounded(s);s.id=id;s.gen=gen; }
    static void Unbounded(BoxEntry& s) noexcept {
        const float inf=std::numeric_limits<float>::infinity();
        s.lo[0]=s.lo[1]=s.lo[2]=-inf;s.hi[0]=s.hi[1]=s.hi[2]=inf;
    }
private:
    BoxEntry* slots;
};

struct Stats {
    unsigned long long casts=0,culling=0,blast=0,off=0;   // bullet casts; of them cut / a blast bullet / ExpandCull=0 or no world
    unsigned long long walks=0,parts=0,kept=0,culled=0,keptOne=0;   // the cut walks: their active parts, kept, culled, kept to stay non-empty
    unsigned long long lookups=0,misses=0,unbounded=0;    // the box cache
    unsigned long long walkTicks=0,boxTicks=0;            // TSC: the cut walks (the box computes in them)
    unsigned long long outside=0,filtered=0;              // walks as stock: outside a bullet cast / with a filter functor
    unsigned long long sampled=0,shadowed=0,mismatches=0,unreadDiffs=0;
    unsigned unreadMask=0;                                // the 0x70-byte hits' dwords that differed but no reader reads
    unsigned long long unarmed=0;                         // casts left whole: the settle not chained (yet)
    unsigned long long rechecked=0,stale=0;               // a body's box filled again after a settle in the step; changed
    unsigned long long settleSampled=0,settleShadowed=0,settleMismatches=0;   // samples: the first cast after a settle
    unsigned long long spanShadowed=0,spanMismatches=0;   // samples with a settle between the cast and the step-3 build
    unsigned long long rayShadowed=0,rayMismatches=0,unmatched=0;   // the ray list's check; a list not the record's
    // The flat copies: cut walks off a copy made earlier this generation; copies made (a group's first walk this
    // generation, or its slot another's); copies made again because the live list was not the copy's (a node, its
    // body or its on byte changed in the generation); walks skipped wholesale by the group's union box; debug:
    // sampled walks checked against the copy's cut, differing.
    unsigned long long flatHits=0,flatBuilds=0,flatChanged=0,flatGroupCulled=0,flatChecked=0,flatMismatches=0;
    // SweepIndex: copies trusted between writes (hits without the full list check), checked anyway (every
    // kVerifyEvery'th use), changed without a write (the trust ended); copies made again after a write.
    unsigned long long trusted=0,verified=0,unannounced=0,rewritten=0;
};

// One node of a group's live list as Same() checks it, packed in a single sequential stream.
struct FlatNode {
    const unsigned char* node;
    const unsigned char* body;
    unsigned id;          // body id when `on` != 0, else 0
    unsigned char on;
    unsigned char pad[3];
};
static_assert(sizeof(FlatNode)==24);

// A group's list flattened for one generation on one thread: its nodes in list order with the fields stock's walk
// reads (the next link, the body, the on byte), and the active ones' ids and boxes (the cache's, this generation) in
// rows of `stride` floats (lo x, lo y, lo z, hi x, hi y, hi z; the active count rounded up to 4, the pad lanes lo +inf,
// hi -inf: no sweep touches them), plus the union box of all active parts inline in the slot for a one-check group
// reject. All variable-sized arrays live in a single contiguous 16-byte-aligned buffer to minimize cache misses.
bool AvxSupported() noexcept;
unsigned CutAvxChunk(const Sweep& sw,const float* b,unsigned stride,unsigned active,unsigned& at,
                     unsigned* outIdx,unsigned maxOut) noexcept;

// Reserve single contiguous 32-byte-aligned storage for recs, ids, and 8-wide SoA boxes.
struct FlatGroup {
    const unsigned char* group=nullptr;
    const unsigned char* head=nullptr;
    unsigned gen=0,nodeCount=0,active=0,stride=0;
    float groupLo[3]{},groupHi[3]{};   // union AABB of all active parts (inline in the slot header)
    FlatNode* recs=nullptr;            // nodeCount entries (live-list verification stream)
    unsigned* ids=nullptr;             // active entries (active part body ids)
    float* box=nullptr;                // 6 * stride floats, 32-byte aligned (SoA boxes)
    unsigned char* buf=nullptr;        // single contiguous owning allocation backing recs, ids, box
    std::size_t bufCap=0;
    // SweepIndex: the group's list write counter when the copy was made (groupStamps: a write through one of the
    // list's writers, or of a part's on byte by the ragdoll, since makes it stale).
    unsigned stamp=0;
    unsigned long long globalWrites=0;

    FlatGroup() noexcept=default;
    ~FlatGroup() { _aligned_free(buf); }
    FlatGroup(const FlatGroup&)=delete;
    FlatGroup& operator=(const FlatGroup&)=delete;

    // Whether the live list from `liveHead` is the copy's: the head, and each node's next link, body and on byte, and each
    // active node's body's id (the fields stock's walk reads, all of them). A node is read only after the link before it
    // named it (the live list reaches it), a body only after its node named it and its on byte is set (as stock reads
    // it); the loads do not wait on each other (the addresses are the copy's), unlike the walk's chase.
    bool Same(const unsigned char* liveHead) const noexcept {
        if(liveHead!=head)return false;
        const std::size_t n=nodeCount;
        if(Rd<const unsigned char*>(head,0)!=(n ? recs[0].node : head))return false;
        for(std::size_t i=0;i<n;++i) {
            const FlatNode& r=recs[i];
            const unsigned char* const node=r.node;
            if(Rd<const unsigned char*>(node,0)!=(i+1<n ? recs[i+1].node : head))return false;
            if((Rd<const unsigned char*>(node,kNodeBody)!=r.body) | (node[kNodeOn]!=r.on))return false;
            if(r.on && Rd<unsigned>(r.body,kBodyId)!=r.id)return false;
        }
        return true;
    }

    // Reserve 32-byte-aligned storage for `n` nodes and `act` active parts (8-wide padded SoA boxes).
    bool Prepare(std::size_t n,std::size_t act) noexcept {
        const std::size_t st=(act+7u)&~std::size_t{7};
        const std::size_t recsBytes=n*sizeof(FlatNode);
        const std::size_t idsOff=(recsBytes+3u)&~std::size_t{3};
        const std::size_t idsBytes=act*sizeof(unsigned);
        const std::size_t boxOff=(idsOff+idsBytes+31u)&~std::size_t{31};
        const std::size_t total=boxOff+st*6*sizeof(float);
        if(total>bufCap) {
            const std::size_t alloc=total<256 ? 256 : total;
            auto* const mem=static_cast<unsigned char*>(_aligned_malloc(alloc,32));
            if(!mem)return false;
            _aligned_free(buf);
            buf=mem;
            bufCap=alloc;
        }
        nodeCount=static_cast<unsigned>(n);
        active=static_cast<unsigned>(act);
        stride=static_cast<unsigned>(st);
        recs=n ? reinterpret_cast<FlatNode*>(buf) : nullptr;
        ids=act ? reinterpret_cast<unsigned*>(buf+idsOff) : nullptr;
        box=st ? reinterpret_cast<float*>(buf+boxOff) : nullptr;
        return true;
    }

    // Fill SoA boxes, pad lanes, and inline union AABB from a per-index BoxEntry supplier.
    template<class BoxAt> void FillBoxes(BoxAt&& boxAt) noexcept {
        const std::size_t act=active,st=stride;
        const float inf=std::numeric_limits<float>::infinity();
        __m128 lower=_mm_set1_ps(inf),upper=_mm_set1_ps(-inf);
        const __m128 xyz=_mm_castsi128_ps(_mm_set_epi32(0,-1,-1,-1));
        for(std::size_t i=0;i<act;++i) {
            const BoxEntry& e=boxAt(i);
            static_assert(sizeof(BoxEntry)==32 && offsetof(BoxEntry,hi)==16);
            __m128 a,b;
            std::memcpy(&a,&e,16);
            std::memcpy(&b,reinterpret_cast<const unsigned char*>(&e)+16,16);
            lower=_mm_min_ps(_mm_and_ps(a,xyz),lower);
            upper=_mm_max_ps(_mm_and_ps(b,xyz),upper);
            box[i]=e.lo[0];box[st+i]=e.lo[1];box[2*st+i]=e.lo[2];
            box[3*st+i]=e.hi[0];box[4*st+i]=e.hi[1];box[5*st+i]=e.hi[2];
        }
        std::memcpy(groupLo,&lower,sizeof(groupLo));
        std::memcpy(groupHi,&upper,sizeof(groupHi));
        for(std::size_t i=act;i<st;++i) {
            box[i]=box[st+i]=box[2*st+i]=inf;
            box[3*st+i]=box[4*st+i]=box[5*st+i]=-inf;
        }
    }

    // Reserve single contiguous 32-byte-aligned storage and populate recs, ids, SoA boxes, and inline union AABB.
    // Returns false on allocation failure.
    bool Build(const std::vector<FlatNode>& inRecs,const std::vector<BoxEntry>& boxes) noexcept {
        const std::size_t n=inRecs.size();
        const std::size_t act=boxes.size();
        if(!Prepare(n,act))return false;
        if(n)std::memcpy(recs,inRecs.data(),n*sizeof(FlatNode));
        for(std::size_t i=0;i<act;++i)ids[i]=boxes[i].id;
        FillBoxes([&](std::size_t i) noexcept -> const BoxEntry& { return boxes[i]; });
        return true;
    }

    // Coarse union-box test inline in the slot header (never rejects a group with an overlapping or unbounded part).
    bool GroupTouches(const Sweep& sw) const noexcept {
        return active!=0 &&
               ((groupLo[0]<=sw.fhi[0]) & (groupHi[0]>=sw.flo[0]) &
                (groupLo[1]<=sw.fhi[1]) & (groupHi[1]>=sw.flo[1]) &
                (groupLo[2]<=sw.fhi[2]) & (groupHi[2]>=sw.flo[2]));
    }

    // The active parts the sweep touches, in order, each to `out(id)`; the count kept. Runs 8-wide AVX + conservative
    // float slab pre-filter when AVX is supported, else 4-wide SSE2, then double Exact() on every surviving box.
    template<class Out> unsigned Cut(const Sweep& sw,Out&& out,bool* groupRejected=nullptr) const {
        if(!GroupTouches(sw)) {
            if(groupRejected && active)*groupRejected=true;
            return 0;
        }
        const float* const b=box;
        const std::size_t st=stride;
        unsigned kept=0;
        if(AvxSupported()) {
            unsigned at=0;
            unsigned cand[64];
            while(at<stride) {
                const unsigned n=CutAvxChunk(sw,b,stride,active,at,cand,64);
                for(unsigned j=0;j<n;++j) {
                    const unsigned i=cand[j];
                    const float lo[3]{b[i],b[st+i],b[2*st+i]},hi[3]{b[3*st+i],b[4*st+i],b[5*st+i]};
                    if(sw.Exact(lo,hi)){out(ids[i]);++kept;}
                }
            }
            return kept;
        }
        const __m128 flo0=_mm_set1_ps(sw.flo[0]),flo1=_mm_set1_ps(sw.flo[1]),flo2=_mm_set1_ps(sw.flo[2]);
        const __m128 fhi0=_mm_set1_ps(sw.fhi[0]),fhi1=_mm_set1_ps(sw.fhi[1]),fhi2=_mm_set1_ps(sw.fhi[2]);
        for(unsigned at=0;at<stride;at+=4) {
            __m128 m=_mm_and_ps(_mm_cmple_ps(_mm_load_ps(b+at),fhi0),_mm_cmple_ps(flo0,_mm_load_ps(b+3*st+at)));
            m=_mm_and_ps(m,_mm_and_ps(_mm_cmple_ps(_mm_load_ps(b+st+at),fhi1),_mm_cmple_ps(flo1,_mm_load_ps(b+4*st+at))));
            m=_mm_and_ps(m,_mm_and_ps(_mm_cmple_ps(_mm_load_ps(b+2*st+at),fhi2),_mm_cmple_ps(flo2,_mm_load_ps(b+5*st+at))));
            for(unsigned long bits=static_cast<unsigned long>(_mm_movemask_ps(m));bits;bits&=bits-1) {
                unsigned long k=0;
                _BitScanForward(&k,bits);
                const unsigned i=at+static_cast<unsigned>(k);
                if(i>=active)break;   // a sweep rounded to +/-infinity can overlap padding
                const float lo[3]{b[i],b[st+i],b[2*st+i]},hi[3]{b[3*st+i],b[4*st+i],b[5*st+i]};
                if(sw.Exact(lo,hi)){out(ids[i]);++kept;}
            }
        }
        return kept;
    }
};

// ---- SweepIndex: the group lists' write counters ----
// A group list's writers (the closed set in docs/re/bullet-sweep-index-re.md) bump the counter of the group's slot here,
// before and after the write; a flat copy made with the counter as it is now is the live list's until the next write.
// Collisions only make copies again.
constexpr unsigned kStampBits=12,kStampSlots=1u<<kStampBits;
inline unsigned StampSlot(const void* group) noexcept {
    return static_cast<unsigned>((static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(group)>>4)*0x9E3779B97F4A7C15ull)>>(64-kStampBits));
}

// ---- SweepIndex: the parts' on bytes written outside the list's writers ----
// A ragdoll part record (stride 0xC0, the ragdoll's array at +0x78) keeps the node AddInstance made for it at +0xB0
// (0x6E8DD5: the only store of the node anywhere) and its group at +0xB8 (the ragdoll's +0x110). The ragdoll's mode
// switches write the node's on byte (node+0xA0) through it directly, not through the list's writers: each site
// `mov rax,[base+0B0h]` (the node) then `mov byte [rax+0A0h],x`, guarded by `cmp [base+0B8h],0`. Every such site in
// EDF.dll (docs/re/bullet-sweep-index-re.md 2.1: all the loads of a record's +0xB0 and all the byte writes at +0xA0):
//   0x6E4A00 (0x6E49D0, on = 1), 0x6E4A3A (0x6E4A20, mode 4, on = 0), 0x6EC833 (0x6EC810, on = 0),
//   0x6ED4EC / 0x6ED537 / 0x6ED5E2 (0x6ED480 the mode switch: 1 / 0 / 0),
//   0x6E3E01 / 0x6EC770 (the ragdoll's teardown loops over its records, on = 0, the group's Clear right after).
// Each write instruction (7 bytes) becomes a jump to a cave: the group's counter and the write count bumped, the write
// as it was, bumped again (as the writers' hooks: before, a check of a copy that sees the new byte sees the bump too, so
// it is taken for a counted write, not an unannounced one; after, a copy made from the list before the write is stale).
struct OnByteSite {
    unsigned load;                 // `mov rax,[base+0B0h]`, the node; the write right after it
    unsigned char loadSize;        // 7 (rbx / rcx base) or 8 (rdi+r14)
    unsigned char loadBytes[8];
    unsigned char write[7];        // `mov byte [rax+0A0h],imm8` / `mov [rax+0A0h],r15b`
    unsigned Write() const noexcept { return load+loadSize; }
};
constexpr OnByteSite kOnByteSites[]{
    {0x6E49F9,7,{0x48,0x8B,0x83,0xB0,0x00,0x00,0x00},{0xC6,0x80,0xA0,0x00,0x00,0x00,0x01}},
    {0x6E4A33,7,{0x48,0x8B,0x81,0xB0,0x00,0x00,0x00},{0xC6,0x80,0xA0,0x00,0x00,0x00,0x00}},
    {0x6EC82C,7,{0x48,0x8B,0x83,0xB0,0x00,0x00,0x00},{0xC6,0x80,0xA0,0x00,0x00,0x00,0x00}},
    {0x6ED4E5,7,{0x48,0x8B,0x83,0xB0,0x00,0x00,0x00},{0xC6,0x80,0xA0,0x00,0x00,0x00,0x01}},
    {0x6ED530,7,{0x48,0x8B,0x83,0xB0,0x00,0x00,0x00},{0xC6,0x80,0xA0,0x00,0x00,0x00,0x00}},
    {0x6ED5DB,7,{0x48,0x8B,0x83,0xB0,0x00,0x00,0x00},{0xC6,0x80,0xA0,0x00,0x00,0x00,0x00}},
    {0x6E3DF9,8,{0x4A,0x8B,0x84,0x37,0xB0,0x00,0x00,0x00},{0xC6,0x80,0xA0,0x00,0x00,0x00,0x00}},
    {0x6EC768,8,{0x4A,0x8B,0x84,0x37,0xB0,0x00,0x00,0x00},{0x44,0x88,0xB8,0xA0,0x00,0x00,0x00}},
};
constexpr std::size_t kOnByteWriteSize=7,kOnByteCaveMax=160;

// The cave for `s`: bump; `<the write>`; bump; `jmp [rip]` back. A bump: `pushfq; push rax; push rcx; mov rax,
// [base+0B8h]` (the group: the site's load with +0xB8; the stock `cmp` before the site read it just now); StampSlot
// (shr 4, imul by the constant, shr 64-kStampBits); `lock inc dword [stamps+slot*4]; lock inc qword [writes]; pop rcx;
// pop rax; popfq`: every register and flag as it was. No call, no rip-relative operand (it runs wherever it is put).
// The page has no unwind info: a fault in it (stock faults at the same write) or a stack walk through it stops there
// (taken as a leaf), the host's frames not shown. Its size, 0 when `cap` is short.
inline std::size_t BuildOnByteCave(unsigned char* out,std::size_t cap,const OnByteSite& s,const void* stamps,
                                   const void* writes,const void* back) noexcept {
    unsigned char b[kOnByteCaveMax];
    std::size_t k=0;
    const auto put=[&](std::initializer_list<unsigned char> bytes) noexcept {for(const auto x:bytes)b[k++]=x;};
    const auto put64=[&](std::uint64_t v) noexcept {std::memcpy(b+k,&v,8);k+=8;};
    const auto bump=[&]() noexcept {
        put({0x9C,0x50,0x51});                                // pushfq; push rax; push rcx
        std::memcpy(b+k,s.loadBytes,s.loadSize);
        b[k+s.loadSize-4]=0xB8;                               // disp32 +0xB0 -> +0xB8: the record's group
        k+=s.loadSize;
        put({0x48,0xC1,0xE8,0x04});                           // shr rax,4
        put({0x48,0xB9});put64(0x9E3779B97F4A7C15ull);        // mov rcx,imm64
        put({0x48,0x0F,0xAF,0xC1});                           // imul rax,rcx
        put({0x48,0xC1,0xE8,static_cast<unsigned char>(64-kStampBits)});   // shr rax,64-kStampBits
        put({0x48,0xB9});put64(reinterpret_cast<std::uintptr_t>(stamps));
        put({0xF0,0xFF,0x04,0x81});                           // lock inc dword [rcx+rax*4]
        put({0x48,0xB9});put64(reinterpret_cast<std::uintptr_t>(writes));
        put({0xF0,0x48,0xFF,0x01});                           // lock inc qword [rcx]
        put({0x59,0x58,0x9D});                                // pop rcx; pop rax; popfq
    };
    bump();
    std::memcpy(b+k,s.write,kOnByteWriteSize);k+=kOnByteWriteSize;
    bump();
    put({0xFF,0x25,0x00,0x00,0x00,0x00});put64(reinterpret_cast<std::uintptr_t>(back));
    if(k>cap)return 0;
    std::memcpy(out,b,k);
    return k;
}

}  // namespace crew::expand_cull
