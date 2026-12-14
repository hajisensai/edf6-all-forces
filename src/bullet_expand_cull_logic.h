// The bullets' broadphase group expansion cut to the parts the sweep can reach (bullet_expand_cull.cpp;
// tests/bullet_expand_cull_test.cpp runs the hooks on a private EDF.dll mapping against the stock addBody;
// docs/bullet-expand-cull-re.md). Addresses: EDF.dll TimeDateStamp 0x678CCB46.
#pragma once
#include <emmintrin.h>
#include <intrin.h>
#include <malloc.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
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
// the broadphase, each overlapped body to the collector's addBody. The bullet step's three calls (rcx = core+0x800):
// 0x234334 (move type 1), 0x234982 (2), 0x234B98 (3); all under the step 1 0x233BD0, whose only call is in the batch
// step 0x237CF0. Each core's ray (0x8A0 -> 0x8B0) and its step-3 sphere (radius 0xBE0 = the extent) lie in that box.
constexpr unsigned kCast=0x11A70B0;
constexpr unsigned kCastCalls[]{0x234334,0x234982,0x234B98};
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
    // The sweep index's skip rests on these (docs/bullet-sweep-index-re.md): the broadphase hit callback (the world
    // filter, then the collector's addBody, false), the bullets' addBody (reads only, then 0x109DA0) and the xgs body
    // fetch (isValid, the 0x8001 property).
    {0x11AA760,0x11AA79C,0x0e30c0a12786f759ull},
    {0x232AA0,0x232E72,0x98f30590651a01b4ull},
    {0x11AD2E0,0x11AD340,0xd69f3a18130c4667ull},
};

// ---- the sweep index's hooks ----
// xgs::havok::internal::myBroadphaseAABBHitCollector (vtable 0x1AE2B08; the cast 0x11A70B0 builds one on its stack):
// slot 6 0x11AA760 is called for each body the broadphase overlaps (r9 the hknpBody, +0x50 its id): the world's filter
// (+0x28) asked, then the xgs collector's (+0x50) addBody (its vtable slot 0) with the id; it returns false (no
// narrowphase in the cast). Its only addBody call.
constexpr unsigned kBroadphaseVtable=0x1AE2B08,kBroadphaseSlot=6,kBroadphaseHit=0x11AA760;
constexpr std::size_t kBroadphaseCollector=0x50,kHknpBodyId=0x50;
// addBody's walk is reached only with the collector's +0x29 set (else 0x109FC4 appends the overlapped id itself).
constexpr std::size_t kCollectorWalks=0x29;
// The stock group lookup (0x11AD2E0, then addBody's): the reader's isValid, its property (id, key, size): key 0x8001
// the xgs body (its +0x100 world, +0xF0 hknp id), key 1 of that id the instance group.
constexpr unsigned kReaderPropertySlot=0xE8/8;
constexpr unsigned kPropertyXgsBody=0x8001,kPropertyGroup=1;
constexpr std::size_t kXgsWorld=0x100;
// The group list's writers (the closed set, docs/bullet-sweep-index-re.md), each called once from these sites with the
// group in rcx: the constructor, the destructor, Init, Clear (two sites), AddInstance.
struct WriterSite { unsigned site,target; };
constexpr WriterSite kWriterSites[]{{0x6E3C0A,0x109220},{0x6E3EBA,0x1093E0},{0x6E8C21,0x109750},
                                    {0x6E3E40,0x109900},{0x6EC7A6,0x109900},{0x6E8DCD,0x109470}};
// Copies trusted between writes are still checked against the live list every kVerifyEvery'th use (every use with
// debug); one found changed without a write ends the trust for the session (every use checked, as ExpandCull alone).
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
    double s[3],inv[3];
    bool flat[3];
    double e;
    // False (do not cut) for a non-finite input.
    bool Set(const float from[3],const float to[3],const float extent[3]) noexcept {
        double m=0;
        for(int k=0;k<3;++k) {
            if(!std::isfinite(from[k]) || !std::isfinite(to[k]) || !std::isfinite(extent[k]))return false;
            m=(std::fmax)(m,std::fabs(static_cast<double>(extent[k])));
        }
        e=m+kMargin;
        for(int k=0;k<3;++k) {
            const double a=from[k],b=to[k];
            lo[k]=(std::fmin)(a,b)-e;hi[k]=(std::fmax)(a,b)+e;
            s[k]=a;
            const double d=b-a;
            flat[k]=d==0.0;
            inv[k]=flat[k] ? 0.0 : 1.0/d;
            flo[k]=static_cast<float>(lo[k]);
            if(static_cast<double>(flo[k])>lo[k])flo[k]=std::nextafter(flo[k],-std::numeric_limits<float>::infinity());
            fhi[k]=static_cast<float>(hi[k]);
            if(static_cast<double>(fhi[k])<hi[k])fhi[k]=std::nextafter(fhi[k],std::numeric_limits<float>::infinity());
        }
        return true;
    }
    bool Touches(const float blo[3],const float bhi[3]) const noexcept {
        // The boxes' overlap in floats (flo <= lo, fhi >= hi: never refuses what the doubles keep); most parts end here.
        if(!((blo[0]<=fhi[0]) & (bhi[0]>=flo[0]) & (blo[1]<=fhi[1]) & (bhi[1]>=flo[1]) & (blo[2]<=fhi[2]) & (bhi[2]>=flo[2])))return false;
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
    // The sweep index: casts queried / refused (the sweep over too many cells, the grid full); entries visited, parts
    // touched; broadphase hits in cut casts, skipped before addBody, not skipped (no group / a functor / an empty list
    // / a touched part); walks served from the query, cut on their own (a copy made after the query, the query
    // spoiled by a nested cast); copies trusted between writes (hits without the list check), checked anyway,
    // changed without a write (the trust ended); copies made again after a write; debug: decisions checked against
    // the box test, differing.
    unsigned long long idxCasts=0,idxRefused=0,idxVisited=0,idxTouched=0,handed=0,skipped=0,passed=0,viaIndex=0,
                       ownCut=0,trusted=0,verified=0,unannounced=0,rewritten=0,idxChecked=0,idxMismatches=0;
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
struct FlatGroup {
    const unsigned char* group=nullptr;
    const unsigned char* head=nullptr;
    unsigned gen=0,nodeCount=0,active=0,stride=0;
    float groupLo[3]{},groupHi[3]{};   // union AABB of all active parts (inline in the slot header)
    FlatNode* recs=nullptr;            // nodeCount entries (live-list verification stream)
    unsigned* ids=nullptr;             // active entries (active part body ids)
    float* box=nullptr;                // 6 * stride floats, 16-byte aligned (SoA boxes)
    unsigned char* buf=nullptr;        // single contiguous owning allocation backing recs, ids, box
    std::size_t bufCap=0;
    // The sweep index (SweepIndex): the group's list writes counter when the copy was made (GroupStamps: a write
    // through one of the list's writers since makes it stale), the slot's copies made (the grid's entries carry it:
    // an entry of an earlier copy is not this one's), the thread's copy serial at the make (a copy made after a
    // cast's grid query is not in its result), whether its parts are all in the grid, the uses since the last check
    // of the live list; the innermost cast whose query touched a part of it and the touched list's head.
    unsigned stamp=0,version=0,verifyTick=0,hitHead=0;
    unsigned long long serial=0,hitCast=0;
    bool indexed=false;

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

    // Reserve single contiguous 16-byte-aligned storage and populate recs, ids, SoA boxes, and inline union AABB.
    // Returns false on allocation failure.
    bool Build(const std::vector<FlatNode>& inRecs,const std::vector<unsigned>& inIds,const std::vector<float>& boxes) noexcept {
        const std::size_t n=inRecs.size();
        const std::size_t act=inIds.size();
        const std::size_t st=(act+3u)&~std::size_t{3};
        const std::size_t recsBytes=n*sizeof(FlatNode);
        const std::size_t idsOff=(recsBytes+3u)&~std::size_t{3};
        const std::size_t idsBytes=act*sizeof(unsigned);
        const std::size_t boxOff=(idsOff+idsBytes+15u)&~std::size_t{15};
        const std::size_t total=boxOff+st*6*sizeof(float);
        if(total>bufCap) {
            const std::size_t alloc=total<256 ? 256 : total;
            auto* const mem=static_cast<unsigned char*>(_aligned_malloc(alloc,16));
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
        if(n)std::memcpy(recs,inRecs.data(),recsBytes);
        if(act)std::memcpy(ids,inIds.data(),idsBytes);
        const float inf=std::numeric_limits<float>::infinity();
        groupLo[0]=groupLo[1]=groupLo[2]=inf;
        groupHi[0]=groupHi[1]=groupHi[2]=-inf;
        for(unsigned i=0;i<active;++i) {
            const float* const p=boxes.data()+static_cast<std::size_t>(i)*6;
            for(int k=0;k<3;++k) {
                if(p[k]<groupLo[k])groupLo[k]=p[k];
                if(p[3+k]>groupHi[k])groupHi[k]=p[3+k];
            }
        }
        for(unsigned r=0;r<6;++r) {
            float* const row=box+static_cast<std::size_t>(r)*stride;
            for(unsigned i=0;i<active;++i)row[i]=boxes[static_cast<std::size_t>(i)*6+r];
            for(unsigned i=active;i<stride;++i)row[i]=r<3 ? inf : -inf;
        }
        return true;
    }

    // Coarse union-box test inline in the slot header (never rejects a group with an overlapping or unbounded part).
    bool GroupTouches(const Sweep& sw) const noexcept {
        return active!=0 &&
               ((groupLo[0]<=sw.fhi[0]) & (groupHi[0]>=sw.flo[0]) &
                (groupLo[1]<=sw.fhi[1]) & (groupHi[1]>=sw.flo[1]) &
                (groupLo[2]<=sw.fhi[2]) & (groupHi[2]>=sw.flo[2]));
    }

    // The active parts the sweep touches, in order, each to `out(id)`; the count kept. Touches' first test (the float
    // overlap, the same comparisons) 4 boxes at a time, then Touches itself on each box that passes it: the same parts.
    template<class Out> unsigned Cut(const Sweep& sw,Out&& out,bool* groupRejected=nullptr) const {
        if(!GroupTouches(sw)) {
            if(groupRejected && active)*groupRejected=true;
            return 0;
        }
        const float* const b=box;
        const std::size_t st=stride;
        const __m128 flo0=_mm_set1_ps(sw.flo[0]),flo1=_mm_set1_ps(sw.flo[1]),flo2=_mm_set1_ps(sw.flo[2]);
        const __m128 fhi0=_mm_set1_ps(sw.fhi[0]),fhi1=_mm_set1_ps(sw.fhi[1]),fhi2=_mm_set1_ps(sw.fhi[2]);
        unsigned kept=0;
        for(unsigned at=0;at<stride;at+=4) {
            __m128 m=_mm_and_ps(_mm_cmple_ps(_mm_load_ps(b+at),fhi0),_mm_cmple_ps(flo0,_mm_load_ps(b+3*st+at)));
            m=_mm_and_ps(m,_mm_and_ps(_mm_cmple_ps(_mm_load_ps(b+st+at),fhi1),_mm_cmple_ps(flo1,_mm_load_ps(b+4*st+at))));
            m=_mm_and_ps(m,_mm_and_ps(_mm_cmple_ps(_mm_load_ps(b+2*st+at),fhi2),_mm_cmple_ps(flo2,_mm_load_ps(b+5*st+at))));
            for(unsigned long bits=static_cast<unsigned long>(_mm_movemask_ps(m));bits;bits&=bits-1) {
                unsigned long k=0;
                _BitScanForward(&k,bits);
                const unsigned i=at+static_cast<unsigned>(k);
                const float lo[3]{b[i],b[st+i],b[2*st+i]},hi[3]{b[3*st+i],b[4*st+i],b[5*st+i]};
                if(sw.Touches(lo,hi)){out(ids[i]);++kept;}
            }
        }
        return kept;
    }
};

// ---- the sweep index (SweepIndex) ----
// A group list's writers (the closed set in docs/bullet-sweep-index-re.md) bump the counter of the group's slot here,
// before and after the write; a flat copy made with the counter as it is now is the live list's until the next write.
// Collisions only make copies again.
constexpr unsigned kStampBits=12,kStampSlots=1u<<kStampBits;
inline unsigned StampSlot(const void* group) noexcept {
    return static_cast<unsigned>((static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(group)>>4)*0x9E3779B97F4A7C15ull)>>(64-kStampBits));
}

// One part's box in the grid: its flat copy's slot and version (an entry of an earlier copy of the slot is skipped),
// the part's position among the copy's active parts, the next entry of the cell.
struct GridEntry { float lo[3]; unsigned slot; float hi[3]; unsigned version; unsigned part; unsigned next; };
static_assert(sizeof(GridEntry)==40);

// The parts of one generation's flat copies on one thread in a uniform grid of kCell metre cubes (a hash of the cells
// touched, chains of entries in insertion order). A part in every cell its float box overlaps (the cell of a coordinate
// floor(x / kCell), exact: kCell a power of two; clamped to +-2^20, monotone), so a sweep whose float box (Sweep::flo /
// fhi) overlaps the part's has a cell in common with it: Query visits every entry whose box Touches can keep (and
// others, and a part once per common cell). A part over more than kMostPartCells cells, or unbounded, is in the big
// list every query visits. Full (half the cell table used): no more insertions this generation (the caller notes the
// copy as not indexed).
class SweepGrid {
public:
    static constexpr float kCell=4.0f,kInvCell=0.25f;
    static constexpr unsigned kBits=17,kSlots=1u<<kBits,kMostCells=kSlots/2;
    static constexpr long long kMostPartCells=27,kMostQueryCells=4096,kPruneOver=8;
    static constexpr float kSlack=0.01f;   // the cells' boxes grown by this for the query's prune (rounding)
    static constexpr int kClamp=1<<20;
    static constexpr unsigned kNone=0xFFFFFFFFu;

    // A new generation empties it (the cells by their tag). False: no table (allocation failed).
    bool Begin(unsigned g) {
        if(cells.empty()) {
            try { cells.assign(kSlots,Cell{}); } catch(const std::bad_alloc&) { return false; }
        }
        if(g!=gen) {
            gen=g;used=0;full=false;
            entries.clear();big.clear();
        }
        return true;
    }
    unsigned Generation() const noexcept { return gen; }
    bool Full() const noexcept { return full; }
    std::size_t Entries() const noexcept { return entries.size()+big.size(); }

    static int CellOf(float x) noexcept {
        const float c=std::floor(x*kInvCell);
        if(!(c>=-static_cast<float>(kClamp)))return -kClamp;   // also -inf
        if(!(c<=static_cast<float>(kClamp-1)))return kClamp-1;
        return static_cast<int>(c);
    }
    static bool Bounded(const float lo[3],const float hi[3]) noexcept {
        for(int k=0;k<3;++k)if(!std::isfinite(lo[k]) || !std::isfinite(hi[k]))return false;
        return true;
    }
    // The part's entries. False: the grid is full (nothing of the part kept: the copy is not indexed).
    bool Insert(unsigned slot,unsigned version,unsigned part,const float lo[3],const float hi[3]) {
        if(full)return false;
        GridEntry e{};
        std::memcpy(e.lo,lo,sizeof(e.lo));std::memcpy(e.hi,hi,sizeof(e.hi));
        e.slot=slot;e.version=version;e.part=part;e.next=kNone;
        int a[3],b[3];
        long long n=1;
        const bool bounded=Bounded(lo,hi);
        if(bounded)
            for(int k=0;k<3;++k){a[k]=CellOf(lo[k]);b[k]=CellOf(hi[k]);n*=static_cast<long long>(b[k])-a[k]+1;}
        try {
            if(!bounded || n>kMostPartCells){big.push_back(e);return true;}
            for(int x=a[0];x<=b[0];++x)
                for(int y=a[1];y<=b[1];++y)
                    for(int z=a[2];z<=b[2];++z) {
                        Cell* const c=Find(x,y,z,true);
                        if(!c){full=true;return false;}
                        e.next=c->head;
                        c->head=static_cast<unsigned>(entries.size());
                        entries.push_back(e);
                    }
        } catch(const std::bad_alloc&) {
            full=true;
            return false;
        }
        return true;
    }
    // Every entry in a cell the sweep's float box overlaps, and the big list's, to `visit(entry)`. False (nothing
    // visited) when the box spans more than kMostQueryCells cells or the grid is full. Over kPruneOver cells (a long or
    // diagonal sweep), a cell the sweep does not Touch (its box grown by kSlack) is passed over: a part the sweep
    // Touches has a point within the sweep's reach, in one of the part's cells, which the sweep then Touches too
    // (not when a cell index was clamped: its box is not the coordinates').
    template<class Visit> bool Query(const Sweep& sw,Visit&& visit) {
        if(full || cells.empty())return false;
        int a[3],b[3];
        long long n=1;
        bool clamped=false;
        for(int k=0;k<3;++k) {
            a[k]=CellOf(sw.flo[k]);b[k]=CellOf(sw.fhi[k]);n*=static_cast<long long>(b[k])-a[k]+1;
            clamped=clamped || a[k]<=-kClamp || b[k]>=kClamp-1;
        }
        if(n>kMostQueryCells)return false;
        const bool prune=n>kPruneOver && !clamped;
        for(int x=a[0];x<=b[0];++x)
            for(int y=a[1];y<=b[1];++y)
                for(int z=a[2];z<=b[2];++z) {
                    if(prune) {
                        const float lo[3]{static_cast<float>(x)*kCell-kSlack,static_cast<float>(y)*kCell-kSlack,static_cast<float>(z)*kCell-kSlack};
                        const float hi[3]{static_cast<float>(x+1)*kCell+kSlack,static_cast<float>(y+1)*kCell+kSlack,static_cast<float>(z+1)*kCell+kSlack};
                        if(!sw.Touches(lo,hi))continue;
                    }
                    if(const Cell* const c=Find(x,y,z,false))
                        for(unsigned i=c->head;i!=kNone;i=entries[i].next)visit(entries[i]);
                }
        for(const GridEntry& e:big)visit(e);
        return true;
    }

private:
    struct Cell { std::uint64_t key; unsigned gen; unsigned head; };
    static std::uint64_t Key(int x,int y,int z) noexcept {
        const auto u=[](int v) noexcept { return static_cast<std::uint64_t>(static_cast<unsigned>(v+kClamp)&0x1FFFFFu); };
        return u(x)|(u(y)<<21)|(u(z)<<42);
    }
    Cell* Find(int x,int y,int z,bool add) noexcept {
        const std::uint64_t key=Key(x,y,z);
        unsigned i=static_cast<unsigned>((key*0x9E3779B97F4A7C15ull)>>(64-kBits));
        for(;;i=(i+1)&(kSlots-1)) {
            Cell& c=cells[i];
            if(c.gen!=gen) {
                if(!add || used>=kMostCells)return nullptr;
                ++used;
                c.key=key;c.gen=gen;c.head=kNone;
                return &c;
            }
            if(c.key==key)return &c;
        }
    }
    std::vector<Cell> cells;
    std::vector<GridEntry> entries,big;
    unsigned gen=0,used=0;
    bool full=false;
};
}  // namespace crew::expand_cull
