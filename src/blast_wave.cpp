// The unified explosion model, phase 1: every area blast becomes a shock wave travelling out from its centre (the user,
// 2026-12-16; docs/plans/plan-2026-12-16-explosion-model.md, docs/re/explosion-re.md). A target is reached when the wave arrives
// (Kinney-Graham's arrival for the charge the stock radius is), takes the damage the pressure-impulse criterion gives
// it (the stock damage at half the stock radius on open ground, more nearer up to a cap, less further and behind cover:
// blast_physics_logic.h), and is pushed by the wave's reflection and wind for its mass, area and drag instead of the
// stock knock-back. No chain detonation; nothing else of the stock explosion changes (its query, its filters, its
// flags, its sounds and effects, the online settling rule).
//
// Where (all RVAs into EDF.dll 0x678CCB46):
//  - Every damaging explosion enumerates its targets in 0x542860 (from 0x542670 AmmoExplosion, 0x542490 with a given
//    radius, and the direct hit 0x23250E) and puts each in a local queue with 0x541FF0 at 0x542FD4: rcx the queue
//    (rbp-0x70), rdx the target's weak_ptr {obj, ctrl} (rsp+0x58), r8 the function's own GDI copy (rbp+0x50, its hit
//    record +0x78[0] rewritten per target: the point on it, +0x20 the body). The radius is in xmm8 (0x5428A3 movaps
//    xmm8,xmm3, callee-saved, untouched until then). 0x543920(queue, flag, hitSet) at 0x54301D settles the queue: per
//    target the hitSet test (0x2822B0 inserts, already there: skipped), then slots 10 / 9 / 11 (ApplyDamage 0x547C30
//    inside slot 9), and clears the queue (0x236EB0).
//  - Here 0x542FD4 is chained (sidecar.cpp redirects it for the sidecar's pass-through; its thunk is `next`) through a
//    stub that hands xmm8 on as the fourth argument. A blast's target (GDI+0x60 bit 1, or GDI+0x58 > 0; not the direct
//    hit, not a burning area's tick: their calls 0x23250E / 0x24097A are chained to mark the thread) is not queued: the
//    GDI is deep-copied (the game's own copy constructor 0x114210: the attacker's weak count taken, the hit records
//    copied) into this invocation's wave. 0x54301D is chained to close the wave: its hitSet takes each target as the
//    stock settle would (0x2822B0), a target already in it is dropped.
//  - Each frame (game thread) a target the wave has reached is settled as the stock does it, late: its GDI copies get
//    the P-I damage (+0x50), radius 0 (+0x58: the human's blow 0x5717D0 compares it with 1e-6 at 0x571D51, the insect's
//    slot 47 0x40AA60 with 1e-6 at 0x40AA8A: at 0 both flinch, neither launches) and no impulse (+0x40 xyz: the downed
//    human's ragdoll push 0x57231D reads its length), go through `next` into this module's own queue and 0x543920
//    (its flag a local; no hitSet: the wave's close did that test). ApplyDamage's online refusal applies as for any
//    damage (docs/re/explosion-re.md §4).
//  - The flag 0x543920 writes (0 first, then OR of each settled entry's GDI+0x13) for a wave's targets is the local one
//    here, not the caller's: no caller of 0x542670 / 0x542490 / 0x5432E0 / 0x542860 reads its flag after the call
//    (docs/re/explosion-re.md §7), so the targets the wave holds back need not set it.
//  - Threads: every caller of 0x542860's entries is an object's slot 4 / 5 update or a settle from one (game thread);
//    Havok's contact callbacks only queue damage (0x541FF0) for those settles (docs/re/explosion-re.md §7).
//  - The push (gravity.h): only on the machine that settles the damage, as the stock knock-back (§4): a player, a
//    vehicle (and a player's ride) on its own machine, anything else on its attacker's. The bodies' mass, area and
//    drag: blast_physics_logic.h (vehicles their total mass, ragdolls and props the physics', characters by family).
//    Everything a target of the game's own blast is pushed; a building (no dynamic body) keeps the stock GDI and
//    takes no push.
//
// Lifetime. A wave's GDI copies each hold the attacker's weak count; each target is a WeakRef (its own weak count):
// none of them keeps an object alive or reads one freed. At its arrival a target no longer present (objref::ExistsHeld)
// is dropped, its copies freed. A new mission drops every wave. The model switched off settles what is travelling at
// once (stock damage rules then: the GDI as captured).
#include "blast_wave.h"
#include "ammo_ballistics.h"
#include "building_structure_runtime.h"
#include "blast_effects.h"
#include "blast_physics_logic.h"
#include "blast_propagation.h"
#include "blast_fragments.h"
#include "config.h"
#include "edf_layout.h"
#include "memory.h"
#include "gravity.h"
#include "heli.h"
#include "scene.h"
#include "sound.h"
#include "host_settings.h"
#include "online_authority.h"
#include "netprobe.h"
#include "objref.h"
#include "blast_shift.h"
#include "plugin_log.h"
#include <Windows.h>
#include <intrin.h>
#include <malloc.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace crew {
namespace {
constexpr unsigned kArea=0x542860;            // the explosion's per-target pass
constexpr unsigned kEnqueue=0x541FF0;         // (queue, const weak_ptr*, const GDI*)
constexpr unsigned kEnqueueSite=0x542FD4;
constexpr unsigned kSettle=0x543920;          // (queue, bool* flag, hitSet*)
constexpr unsigned kCloseSite=0x54301D;
constexpr unsigned kDirectSite=0x23250E;      // the round's sized direct hit -> 0x542860
constexpr unsigned kAreaGiven=0x542490;
constexpr unsigned kEffectSite=0x24097A;      // EfsBullet_HitAreaEffect::DamageEffect -> 0x542490: a burning area's tick
constexpr unsigned kRadiusSave=0x5428A3;      // movaps xmm8,xmm3
constexpr unsigned kGdiCopy=0x114210;         // GDI copy constructor (dst, src) -> dst
constexpr unsigned kHitsFree=0x11E9D0;        // the hit-record vector's free (GDI+0x70)
constexpr unsigned kSetInsert=0x2822B0;       // hitSet insert (set, {node, bool inserted}*, Object** key)

// The code as read (each the bytes before its call; the call itself may be another module's redirect).
constexpr unsigned char kEnqueueSig[]={0x4C,0x8D,0x45,0x50,0x48,0x8D,0x54,0x24,0x58,0x48,0x8D,0x4D,0x90};   // 0x542FC7
constexpr unsigned char kCloseSig[]={0x4C,0x8B,0x75,0x80,0x49,0x8B,0xD6,0x48,0x8D,0x4D,0x90};               // 0x543012
constexpr unsigned char kDirectSig[]={0x48,0x8D,0x55,0x67,0x48,0x8D,0x8F,0x30,0x07,0x00,0x00};              // 0x232503
constexpr unsigned char kEffectSig[]={0xF3,0x0F,0x10,0x9F,0xB0,0x00,0x00,0x00,0x45,0x33,0xC0,0x48,0x8D,0x54,0x24,0x50,
                                      0x48,0x8D,0x4F,0x20};                                                   // 0x240966
constexpr unsigned char kRadiusSig[]={0x44,0x0F,0x28,0xC3};                                                   // 0x5428A3

// The GDI (GameDamageInfo, 0x90 bytes; docs/re/explosion-re.md §1).
constexpr std::size_t kGdiSize=0x90,kGdiAttacker=0x10,kGdiAttackerCtrl=0x18,kGdiTeam=0x24,kGdiCentre=0x30,kGdiImpulse=0x40,
                      kGdiDamage=0x50,kGdiRadius=0x58,kGdiFlags=0x60,kGdiHits=0x70,kGdiHitData=0x78,kGdiHitCount=0x88;
constexpr std::size_t kHitBody=0x20;
constexpr std::uint16_t kFlagExplosive=0x02;
// The stock queue (0x542860's rbp-0x70): a vector of 0xA0-byte entries (+8 data, +0x10 capacity, +0x18 count) and the
// CRITICAL_SECTION 0x541FF0 takes at +0x20.
constexpr std::size_t kQueueSize=0x20+sizeof(CRITICAL_SECTION),kQueueLock=0x20;

// A blast smaller than this (m) is left stock: a spark's, not a charge's.
constexpr float kLeastRadius=0.5f;
// The frame a capture was made in: its wave is that old at the first tick that sees it (s).
constexpr double kFirstAge=1.0/60.0;
// Waves kept at most (a frame of rockets on a horde: each holds its targets' GDI copies): past it the oldest settles now.
constexpr std::size_t kMostWaves=512;

using EnqueueFn=void(__fastcall*)(void* queue,const void* target,const unsigned char* gdi);
using SettleFn=void*(__fastcall*)(void* queue,bool* flag,void* hitSet);
using AreaFn=void*(__fastcall*)(unsigned char* gdi,void* flag,void* hitSet,float radius,std::uint32_t frame,void* ignore,void* list);
using AreaGivenFn=void*(__fastcall*)(unsigned char* gdi,void* flag,void* hitSet,float radius,std::uint32_t filter,void* ignore);
using GdiCopyFn=void*(__fastcall*)(void* dst,const void* src);
using HitsFreeFn=void(__fastcall*)(void* hits);
struct InsertResult { void* node; bool inserted; };
using SetInsertFn=InsertResult*(__fastcall*)(void* set,InsertResult* out,const void* const* key);

EnqueueFn enqueueNext=nullptr;
SettleFn closeNext=nullptr;
AreaFn directNext=nullptr;
AreaGivenFn effectNext=nullptr;
bool installed=false;
std::atomic<bool> armed{false};   // the tick's: installed, in a mission, the model in effect

// This module's settle queue (game thread only: the tick).
alignas(16) unsigned char queue[kQueueSize]{};

// A deep copy of a GDI (the game's own constructor; the hit records in the game's heap), freed as the game frees one.
struct GdiCopy {
    unsigned char* p=nullptr;
    GdiCopy() noexcept=default;
    explicit GdiCopy(unsigned char* made) noexcept : p(made) {}   // one MakeCopy made
    GdiCopy(const GdiCopy&)=delete;
    GdiCopy& operator=(const GdiCopy&)=delete;
    GdiCopy(GdiCopy&& o) noexcept : p(o.p) { o.p=nullptr; }
    GdiCopy& operator=(GdiCopy&& o) noexcept { if(this!=&o){Free();p=o.p;o.p=nullptr;} return *this; }
    ~GdiCopy() { Free(); }
    void Free() noexcept {
        if(!p)return;
        reinterpret_cast<HitsFreeFn>(image+kHitsFree)(p+kGdiHits);
        objref::Release(At<const void*>(p,kGdiAttackerCtrl));
        _aligned_free(p);
        p=nullptr;
    }
};

// One target of a wave: every record the blast queued for it (0x541FF0 merges them into one damage, its hit records the
// parts hit), the point the wave reaches it at (the nearest record's), and its wave once sampled.
struct Group {
    WeakRef target;
    std::vector<GdiCopy> gdis;
    float point[3]{};
    float range=0.0f;
    std::uint32_t body=0xFFFFFFu;
    bool sampled=false,settled=false,pushing=false,dropped=false;
    bool isHuman=false,humanInitialDone=false;
    std::uint8_t humanEchoDone=0;
    blast::Wave wave{};
    blast::Body shape{};
    blast::Vec3 dir{};
    blast::LaterWaves later{};   // the echoes parted from the first wave (blast_propagation.h)
    blast::HumanPushPlan humanPlan{};
    gravity::Target mover{};
    double pushedTo=0.0;   // the push given up to this age (s)
    double dvGiven=0.0;    // m/s given so far (blast_physics_logic.h CapPushDv: at most MostPushDv for its kind)
    float pending[3]{};    // a dying target's push waiting for its ragdoll (gravity::Launch)
    blastfrag::Hit frag{}; // its armour and the pieces that reach it (blast_fragments.h), sampled with the wave
    double fragDealt=0.0;  // the pieces' damage settled ahead of the shock (against the burst's whole cap: TotalWithin)
};
// Active grounded stagger/shove slide on a standing human (applied via walk+0x60 without detaching, decayed by friction).
struct HumanSlide {
    gravity::Target mover;
    blast::Vec3 vel{};
};
struct Wave {
    void* stockQueue=nullptr;   // the invocation it came from (open while that one runs)
    std::uint32_t gen=0;        // the tick generation it was opened in
    bool open=true;
    ULONGLONG born=0;           // GameMs at the first tick that saw it closed (0: not yet)
    float centre[3]{};
    float radius=0.0f;
    std::vector<Group> groups;
    blastprop::TraceRef trace;   // the propagation over the real ground, begun when it closes
    blastfrag::Burst frag{};    // the round that burst (blast_fragments.h): its case, axis and ammunition
    Wave() noexcept=default;
    Wave(const Wave&)=delete;
    Wave& operator=(const Wave&)=delete;
    ~Wave() { blastprop::Drop(trace); }   // settled, flushed or evicted: its trace, if still unanswered, goes with it
};

SRWLOCK lock=SRWLOCK_INIT;
std::vector<std::unique_ptr<Wave>> waves;   // under lock
std::vector<HumanSlide> humanSlides;        // game thread only
ULONGLONG lastSlideMs=0;                    // game thread only
// Its trace is of the old places (blast_propagation.cpp drops them all): begun again at the new ones by the next tick, for the
// targets it had not answered yet.
OriginShiftHook originShift([](const float* off) noexcept {
    AcquireSRWLockExclusive(&lock);
    for(auto& w:waves) {
        blastshift::MoveWave(*w,off);
        blastprop::Drop(w->trace);
        w->trace.reset();
    }
    for(auto& s:humanSlides)AddOffset(s.mover.lastAt,off);
    ReleaseSRWLockExclusive(&lock);
});
std::uint32_t generation=1;                 // under lock: the tick's count

// The waves this thread has open (nested invocations: a kill in one settle sets off another), by the stock queue.
// An entry is followed only while its generation is the current one: a wave is freed only once closed (its entry gone,
// or its generation past) or at a reset (which moves the generation on).
struct Open { void* stockQueue; Wave* wave; std::uint32_t gen; };
thread_local std::vector<Open> openHere;
thread_local int notBlast=0;   // inside a direct hit or a burning area's tick

bool Captures(const unsigned char* gdi,float radius) noexcept {
    if(!armed.load(std::memory_order_relaxed) || notBlast>0)return false;
    if(!(radius>=kLeastRadius) || !std::isfinite(radius))return false;
    const bool explosive=(At<std::uint16_t>(gdi,kGdiFlags)&kFlagExplosive)!=0 || At<float>(gdi,kGdiRadius)>0.0f;
    const float damage=At<float>(gdi,kGdiDamage);
    return explosive && damage>0.0f && std::isfinite(damage);
}

// The storeys probe's trace (TraceBuildingCollapse): what becomes of each target of a blast, so a building its blast reached that
// nothing came of says where it stopped.
void Trace(const char* what,const Group& g,float radius,double damage) {
    if(BuildingCollapseTraced())
        Log("BLAST target=%p r=%.2f range=%.3f at=(%.2f,%.2f,%.2f) body=0x%x hits=%zu damage=%.1f: %s",g.target.ObjPtr(),radius,g.range,
            g.point[0],g.point[1],g.point[2],g.body,g.gdis.size(),damage,what);
}

// The wave this invocation (its stock queue) adds to, opened on its first target. Under lock.
Wave* OpenWave(void* stockQueue,const float* centre,float radius) {
    for(auto it=openHere.rbegin();it!=openHere.rend();++it)
        if(it->stockQueue==stockQueue && it->gen==generation && it->wave->open)return it->wave;
    auto w=std::make_unique<Wave>();
    w->stockQueue=stockQueue;w->gen=generation;w->radius=radius;
    std::memcpy(w->centre,centre,12);
    Wave* raw=w.get();
    waves.push_back(std::move(w));
    openHere.push_back(Open{stockQueue,raw,generation});
    return raw;
}

// What 0x541FF0 is handed, read (under the caller's __try): the target, the blast's centre, the point it was hit at.
struct Seen { const void* obj=nullptr; const void* ctrl=nullptr; float centre[3]{},point[3]{}; std::uint32_t body=0xFFFFFFu; };
bool Read(const void* target,const unsigned char* gdi,float radius,Seen* out) noexcept {
    if(!target || !Captures(gdi,radius))return false;
    out->obj=static_cast<const void* const*>(target)[0];
    out->ctrl=static_cast<const void* const*>(target)[1];
    if(!out->obj || !out->ctrl)return false;
    std::memcpy(out->centre,gdi+kGdiCentre,12);
    std::memcpy(out->point,out->centre,12);
    if(At<std::uint64_t>(gdi,kGdiHitCount)>0) {
        const auto* rec=At<const unsigned char*>(gdi,kGdiHitData);
        std::memcpy(out->point,rec,12);
        out->body=At<std::uint32_t>(rec,kHitBody);
    }
    return true;
}
bool ReadGuarded(const void* target,const unsigned char* gdi,float radius,Seen* out) noexcept {
    __try { return Read(target,gdi,radius,out); } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// A GDI deep-copied by the game's own constructor (0x114210: the attacker's weak count taken, the hit records in the
// game's heap). Null: no memory, or the source not readable.
unsigned char* MakeCopy(const unsigned char* gdi) noexcept {
    auto* p=static_cast<unsigned char*>(_aligned_malloc(kGdiSize,16));
    if(!p)return nullptr;
    std::memset(p,0,kGdiSize);
    __try { reinterpret_cast<GdiCopyFn>(image+kGdiCopy)(p,gdi); }
    __except(EXCEPTION_EXECUTE_HANDLER){_aligned_free(p);return nullptr;}
    return p;
}

// Adds the target to its wave (the copy made outside the lock: nothing under it reads game memory).
void Add(void* stockQueue,const Seen& seen,float radius,GdiCopy&& copy,const blastfrag::Burst& burst) {
    const float d[3]={seen.point[0]-seen.centre[0],seen.point[1]-seen.centre[1],seen.point[2]-seen.centre[2]};
    const float range=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    AcquireSRWLockExclusive(&lock);
    Wave* w=OpenWave(stockQueue,seen.centre,radius);
    if(!w->frag.read && burst.read) {
        w->frag=burst;
        if(burst.charge!=blastfx::Charge::tnt || burst.isDelay)
            BlastEffectsSetMeta(seen.centre,radius,burst.charge,burst.isDelay,burst.delayBurialRatio,burst.delayBuildingScale);
    }
    Group* g=nullptr;
    for(auto& each:w->groups)if(each.target.ObjPtr()==seen.obj){g=&each;break;}
    if(!g) {
        w->groups.emplace_back();
        g=&w->groups.back();
        objref::Retain(seen.ctrl);   // the caller holds one: the block is there
        g->target=WeakRef::Adopt(seen.obj,seen.ctrl);
    }
    if(g->gdis.empty() || range<g->range){g->range=range;std::memcpy(g->point,seen.point,12);g->body=seen.body;}
    g->gdis.push_back(std::move(copy));
    ReleaseSRWLockExclusive(&lock);
}

void __fastcall Enqueue(void* stockQueue,const void* target,const unsigned char* gdi,float radius) {
    Seen seen;
    if(ReadGuarded(target,gdi,radius,&seen)) {
        const blastfrag::Burst burst=blastfrag::ReadBurst(blastfrag::SourceGdi(_AddressOfReturnAddress()),radius);
        if(unsigned char* made=MakeCopy(gdi)){Add(stockQueue,seen,radius,GdiCopy(made),burst);return;}
    }
    enqueueNext(stockQueue,target,gdi);
}

void TraceDropped(const Wave& w) {
    for(const auto& g:w.groups)if(g.dropped)Trace("skipped, this blast's earlier pass had hit it",g,w.radius,0.0);
}
// The invocation's settle: its wave closed, each target through the hitSet as the stock settle would test it.
void* __fastcall Close(void* stockQueue,bool* flag,void* hitSet) {
    Wave* closing=nullptr;
    for(auto it=openHere.begin();it!=openHere.end();) {
        if(it->stockQueue==stockQueue){closing=it->wave;it=openHere.erase(it);} else ++it;
    }
    if(closing) {
        AcquireSRWLockExclusive(&lock);
        bool live=false;
        for(const auto& w:waves)if(w.get()==closing){live=true;break;}
        if(live && closing->open) {
            if(hitSet) {
                __try {
                    for(auto& g:closing->groups) {
                        const void* key=g.target.ObjPtr();
                        InsertResult r{nullptr,false};
                        reinterpret_cast<SetInsertFn>(image+kSetInsert)(hitSet,&r,&key);
                        if(!r.inserted)g.dropped=true;   // hit already by this blast's earlier pass: the stock skips it
                    }
                } __except(EXCEPTION_EXECUTE_HANDLER){}
                TraceDropped(*closing);
            }
            closing->open=false;
        }
        ReleaseSRWLockExclusive(&lock);
    }
    return closeNext(stockQueue,flag,hitSet);
}

void* __fastcall Direct(unsigned char* gdi,void* flag,void* hitSet,float radius,std::uint32_t frame,void* ignore,void* list) {
    ++notBlast;
    void* r=directNext(gdi,flag,hitSet,radius,frame,ignore,list);
    --notBlast;
    return r;
}
void* __fastcall Effect(unsigned char* gdi,void* flag,void* hitSet,float radius,std::uint32_t filter,void* ignore) {
    ++notBlast;
    void* r=effectNext(gdi,flag,hitSet,radius,filter,ignore);
    --notBlast;
    return r;
}

// Points the call at `rva` to `hook` over whatever it calls now: the stock function, or another module's near thunk
// (mov rax,imm64; jmp rax) that ends in it. `*next` gets that target.
bool Chain(unsigned rva,unsigned stock,void* hook,void** next) noexcept {
    __try {
        unsigned char* const site=image+rva;
        if(!Readable(site,5) || site[0]!=0xE8)return false;
        std::int32_t rel=0;std::memcpy(&rel,site+1,sizeof(rel));
        unsigned char* const now=site+5+rel;
        const bool thunk=now!=image+stock && Readable(now,12) && now[0]==0x48 && now[1]==0xB8 && now[10]==0xFF && now[11]==0xE0;
        if(now!=image+stock && !thunk)return false;
        *next=now;
        bool changed=false;
        if(RedirectCall(site,now,hook,changed,edf::Claim::kLayered) || changed)return changed;
        *next=nullptr;
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// ---- the tick ----------------------------------------------------------------------------------------------------

bool IsHumanObject(const void* o) noexcept {
    if(!o)return false;
    __try { return gravity::IsA(o,0x2016A98); } __except(EXCEPTION_EXECUTE_HANDLER){return false;}   // HumanBase
}
bool IsDeadObject(const void* o) noexcept {
    if(!o)return false;
    __try {
        const auto* p=static_cast<const unsigned char*>(o);
        return Readable(p,kDead+1) && p[kDead]!=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

blast::Body ShapeFor(const gravity::Target& t) noexcept {
    using gravity::Kind;
    const auto* o=static_cast<const unsigned char*>(t.obj.obj);
    if(t.kind==Kind::cling && o) {
        blast::Shape s=blast::Shape::insect;
        if(t.family==::gravmath::Family::berserker) {
            blast::Body b=blast::HumanBody(t.kg);
            b.push=blast::PushClass::insect;
            return b;
        }
        __try {
            if(gravity::IsA(o,0x2039D60))s=blast::Shape::ant;              // GiantAnt
            else if(gravity::IsA(o,0x203AED8) || gravity::IsA(o,0x2040380))s=blast::Shape::spider;   // GiantSpider, Nephila
            else if(gravity::IsA(o,0x203A7A0))s=blast::Shape::flyer;       // GiantBee
        } __except(EXCEPTION_EXECUTE_HANDLER){}
        return blast::InsectBody(s,t.radius);
    }
    if(IsHumanObject(o))return blast::SoldierBody(t.kg);
    if(t.kind==Kind::walk) {
        blast::Body b=blast::HumanBody(t.kg);   // alien humanoid / monster / walker
        b.push=blast::PushClass::body;
        return b;
    }
    bool vehicle=false;
    __try { vehicle=o && gravity::IsA(o,0x2006480); } __except(EXCEPTION_EXECUTE_HANDLER){}   // VehicleBase
    return blast::MassBody(t.kg,vehicle);
}

void AddHumanSlide(const gravity::Target& mover,blast::Vec3 incoming) noexcept {
    const float mag2=incoming.x*incoming.x+incoming.z*incoming.z;
    if(!(mag2>1e-6f) || !std::isfinite(mag2))return;
    for(HumanSlide& s:humanSlides) {
        if(s.mover.obj.obj==mover.obj.obj && s.mover.obj.ctrl==mover.obj.ctrl) {
            s.mover=mover;
            s.vel=blast::MergeHumanSlide(s.vel,incoming);
            return;
        }
    }
    if(humanSlides.size()>=64)humanSlides.erase(humanSlides.begin());
    humanSlides.push_back(HumanSlide{mover,blast::MergeHumanSlide(blast::Vec3{},incoming)});
}

void StepHumanSlides(double dt) noexcept {
    if(humanSlides.empty())return;
    for(std::size_t i=0;i<humanSlides.size();) {
        HumanSlide& s=humanSlides[i];
        if(gravity::Update(s.mover)!=gravity::Liveness::live || s.mover.kind!=gravity::Kind::walk ||
           gravity::IsAttachedHuman(s.mover.obj.obj) || !gravity::Landed(s.mover)) {
            humanSlides.erase(humanSlides.begin()+static_cast<std::ptrdiff_t>(i));
            continue;
        }
        const float v[3]={s.vel.x,0.0f,s.vel.z};
        gravity::ShoveWalk(s.mover,v);
        s.vel=blast::DecayHumanSlide(s.vel,dt);
        if(!(s.vel.x*s.vel.x+s.vel.z*s.vel.z>1e-6f)) {
            humanSlides.erase(humanSlides.begin()+static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }
}

// Whether the push is this machine's: the stock knock-back's rule (docs/re/explosion-re.md §4).
bool PushesHere(const Group& g,const gravity::Target& t,const unsigned char* gdi) noexcept {
    if(!InSession())return true;
    if(gravity::IsPlayerOrRidden(t))return IsOnlineAuthority(t.obj.obj);
    __try {
        if(t.obj.obj && gravity::IsA(t.obj.obj,0x2006480))return IsOnlineAuthority(t.obj.obj);   // VehicleBase
        const ObjRef attacker{At<const void*>(gdi,kGdiAttacker),At<const void*>(gdi,kGdiAttackerCtrl)};
        if(objref::ExistsHeld(attacker))return IsOnlineAuthority(attacker.obj);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    return IsOnlineAuthority(g.target.ObjPtr());   // the attacker gone: the target's own machine
}

// A target due: its damage set, its stock knock-back taken off (when the model pushes it), queued.
struct Due { WeakRef target; std::vector<GdiCopy> gdis; };

void Queue(std::vector<Due>& due) noexcept {
    if(due.empty())return;
    std::size_t n=0;
    for(auto& d:due) {
        if(!objref::ExistsHeld(d.target))continue;   // gone since: its copies go with it
        const void* pair[2]={d.target.ObjPtr(),d.target.Ctrl()};
        for(auto& c:d.gdis) {
            if(!c.p)continue;
            __try { enqueueNext(queue,pair,c.p);++n; } __except(EXCEPTION_EXECUTE_HANDLER){}
        }
    }
    if(n) {
        bool any=false;
        __try { reinterpret_cast<SettleFn>(image+kSettle)(queue,&any,nullptr); } __except(EXCEPTION_EXECUTE_HANDLER){}
    }
    due.clear();   // the copies freed (the queue took its own)
}

// Settles every wave now (the model switched off, or too many): their GDIs as captured, no push.
void FlushAll() noexcept {
    std::vector<Due> due;
    AcquireSRWLockExclusive(&lock);
    for(auto& w:waves) {
        if(w->open)continue;
        for(auto& g:w->groups)if(!g.settled && !g.dropped)due.push_back(Due{std::move(g.target),std::move(g.gdis)});
        w->groups.clear();
    }
    waves.erase(std::remove_if(waves.begin(),waves.end(),[](const std::unique_ptr<Wave>& w){return !w->open;}),waves.end());
    ReleaseSRWLockExclusive(&lock);
    Queue(due);
}

void ApplyHumanPush(Group& g,const blast::HumanPushPlan& plan) noexcept {
    if(plan.tier==blast::HumanTier::brace)return;
    const gravity::Liveness l=gravity::Update(g.mover);
    if(l==gravity::Liveness::gone || gravity::IsAttachedHuman(g.mover.obj.obj)){g.pushing=false;return;}
    if(l==gravity::Liveness::settling) {
        const blast::Vec3 want=plan.tier==blast::HumanTier::knockdown ? plan.vel : plan.slideVel;
        const float v[3]={want.x,want.y,want.z};
        if(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]>1e-6f)gravity::Launch(g.mover,v);
        return;
    }
    if(g.mover.kind==gravity::Kind::ragdoll) {
        // Knocked down, already downed, or killed corpse: apply bounded low-angle ragdoll velocity without stacking.
        float nowV[3]={0.0f,0.0f,0.0f};
        gravity::Velocity(g.mover,nowV);
        const blast::Vec3 vNow{nowV[0],nowV[1],nowV[2]};
        const blast::Vec3 want=plan.tier==blast::HumanTier::knockdown ? plan.vel : plan.slideVel;
        const blast::Vec3 dv=blast::BoundHumanBlastDv(vNow,want,blast::kMostDvHuman,blast::kHumanMaxUpSpeed);
        const float add[3]={dv.x,dv.y,dv.z};
        if(add[0]*add[0]+add[1]*add[1]+add[2]*add[2]>1e-6f)gravity::AddVelocity(g.mover,add);
        return;
    }
    if(g.mover.kind==gravity::Kind::walk) {
        if(gravity::Landed(g.mover)) {
            // Standing grounded stagger (Tier 1, or Tier 2 when game refused knockdown due to immunity/FF):
            // grounded friction slide via walk+0x60 without detaching into ballistic flight.
            AddHumanSlide(g.mover,plan.slideVel);
            return;
        }
        // Already airborne (e.g. flying Wing Diver / jumping Ranger) and not knocked down: bounded midair nudge.
        float nowV[3]={0.0f,0.0f,0.0f};
        gravity::Velocity(g.mover,nowV);
        const blast::Vec3 vNow{nowV[0],nowV[1],nowV[2]};
        const double maxH=plan.tier==blast::HumanTier::knockdown ? blast::kHumanRefusedAirMax : blast::kHumanAirNudgeMax;
        const double maxUp=plan.tier==blast::HumanTier::knockdown ? 2.5 : 2.0;
        const blast::Vec3 dv=blast::BoundHumanBlastDv(vNow,plan.vel,maxH,maxUp);
        const float add[3]={dv.x,dv.y,dv.z};
        if(add[0]*add[0]+add[1]*add[1]+add[2]*add[2]>1e-6f)gravity::AddVelocity(g.mover,add);
    }
}

void Push(Group& g,double age) noexcept {
    if(g.isHuman) {
        if(!g.humanInitialDone) {
            g.humanInitialDone=true;
            ApplyHumanPush(g,g.humanPlan);
        }
        bool anyLeft=false;
        for(int i=0;i<g.later.n;++i) {
            const std::uint8_t bit=static_cast<std::uint8_t>(1u<<i);
            if((g.humanEchoDone&bit)!=0)continue;
            if(age<g.later.w[i].ta){anyLeft=true;continue;}
            g.humanEchoDone|=bit;
            const gravity::Liveness l=gravity::Update(g.mover);
            if(l==gravity::Liveness::gone || gravity::IsAttachedHuman(g.mover.obj.obj)){g.pushing=false;return;}
            const void* obj=g.mover.obj.obj;
            const bool dead=IsDeadObject(obj);
            const bool downed=!dead && g.mover.kind==gravity::Kind::ragdoll;
            const bool grounded=g.mover.kind==gravity::Kind::walk && gravity::Landed(g.mover);
            const double dvPeak=blast::PeakPushDv(g.later.w[i],g.shape);
            const blast::HumanPushPlan echoPlan=blast::PlanHumanPush(dvPeak,g.later.dir[i],grounded,downed,dead);
            ApplyHumanPush(g,echoPlan);
        }
        if(!anyLeft)g.pushing=false;
        return;
    }
    const double tail=blast::TrainTail(g.wave,g.later);   // every wave that reaches it, each along its own wind
    const double from=g.pushedTo,to=(std::min)(age,tail);
    if(!(to>from)){if(age>=tail)g.pushing=false;return;}
    g.pushedTo=to;
    const gravity::Liveness l=gravity::Update(g.mover);
    if(l==gravity::Liveness::gone){g.pushing=false;return;}
    float nowV[3]={0.0f,0.0f,0.0f};
    if(l==gravity::Liveness::live)gravity::Velocity(g.mover,nowV);
    const blast::Vec3 vNow{nowV[0],nowV[1],nowV[2]};
    const blast::Vec3 raw=blast::TrainPushStepDv(g.wave,g.dir,g.later,g.shape,vNow,from,to);
    if(age>=tail)g.pushing=false;
    const float rawSpeed=std::sqrt(raw.x*raw.x+raw.y*raw.y+raw.z*raw.z);
    if(!(rawSpeed>1e-4f) || !std::isfinite(rawSpeed))return;
    // Cap both per-burst total and target-side velocity across overlapping salvos.
    const double cap=blast::MostPushDv(g.shape.push);
    const blast::Vec3 dvBurst=blast::CapPushDv(raw,cap,&g.dvGiven);
    const blast::Vec3 dv=blast::BoundTargetPushDv(vNow,dvBurst,cap);
    const float v[3]={dv.x,dv.y,dv.z};
    const float speed=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
    if(!(speed>1e-4f))return;
    if(l==gravity::Liveness::live) {
        if(g.pending[0]!=0.0f || g.pending[1]!=0.0f || g.pending[2]!=0.0f) {
            for(int k=0;k<3;++k)g.pending[k]+=v[k];
            gravity::AddVelocity(g.mover,g.pending);
            g.pending[0]=g.pending[1]=g.pending[2]=0.0f;
        } else {
            gravity::AddVelocity(g.mover,v);
        }
        return;
    }
    // Settling (killed by this blast, its ragdoll not on yet): the corpse leaves with what the wave gave it.
    for(int k=0;k<3;++k)g.pending[k]+=v[k];
    gravity::Launch(g.mover,g.pending);
}
}  // namespace

bool InstallBlastWave() noexcept {
    if(installed)return true;
    if(!Matches(kEnqueueSite-sizeof(kEnqueueSig),kEnqueueSig,sizeof(kEnqueueSig)) ||
       !Matches(kCloseSite-sizeof(kCloseSig),kCloseSig,sizeof(kCloseSig)) ||
       !Matches(kDirectSite-sizeof(kDirectSig),kDirectSig,sizeof(kDirectSig)) ||
       !Matches(kEffectSite-sizeof(kEffectSig),kEffectSig,sizeof(kEffectSig)) ||
       !Matches(kRadiusSave,kRadiusSig,sizeof(kRadiusSig))) {
        Log("BLASTWAVE the explosion code is not as read: every explosion stays the stock one");
        return false;
    }
    // The enqueue's stub: the radius (xmm8, 0x5428A3) as the fourth argument, then the hook.
    unsigned char stub[16]={0x41,0x0F,0x28,0xD8,   // movaps xmm3,xmm8
                            0x48,0xB8,0,0,0,0,0,0,0,0,   // mov rax,Enqueue
                            0xFF,0xE0};                // jmp rax
    void* const hook=reinterpret_cast<void*>(&Enqueue);
    std::memcpy(stub+6,&hook,sizeof(hook));
    void* const code=AllocateNearCode(image+kEnqueueSite,stub,sizeof(stub));
    if(!code){Log("BLASTWAVE no code page near EDF.dll: every explosion stays the stock one");return false;}
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(queue+kQueueLock));
    void* next=nullptr;
    // The marks first (a blast captured before them would take a direct hit for one), the close before the enqueue.
    if(!Chain(kDirectSite,kArea,reinterpret_cast<void*>(&Direct),&next)){Log("BLASTWAVE 0x%X not chained",kDirectSite);return false;}
    directNext=reinterpret_cast<AreaFn>(next);
    if(!Chain(kEffectSite,kAreaGiven,reinterpret_cast<void*>(&Effect),&next)){Log("BLASTWAVE 0x%X not chained",kEffectSite);return false;}
    effectNext=reinterpret_cast<AreaGivenFn>(next);
    if(!Chain(kCloseSite,kSettle,reinterpret_cast<void*>(&Close),&next)){Log("BLASTWAVE 0x%X not chained",kCloseSite);return false;}
    closeNext=reinterpret_cast<SettleFn>(next);
    if(!Chain(kEnqueueSite,kEnqueue,code,&next)){Log("BLASTWAVE 0x%X not chained",kEnqueueSite);return false;}
    enqueueNext=reinterpret_cast<EnqueueFn>(next);
    installed=true;
    Log("BLASTWAVE installed: area blasts travel as shock waves (ini ExplosionModel)");
    return true;
}

void BlastWaveTick() noexcept {
    if(!installed)return;
    const bool on=gravity::Ready() && ExplosionModelInEffect();
    armed.store(on,std::memory_order_relaxed);
    AcquireSRWLockExclusive(&lock);
    ++generation;
    for(auto& w:waves)if(w->open && w->gen!=generation)w->open=false;   // its close never came: closed now, untested
    const bool any=!waves.empty() || !humanSlides.empty();
    ReleaseSRWLockExclusive(&lock);
    float ear[3];
    if(on && ListenerAt(ear))SetBlastListener(ear);   // every trace begun takes the listener as a point (the sound, the shake)
    blastprop::Step();   // the traces' casts (game thread), within the frame's share
    if(!any)return;
    if(!on){humanSlides.clear();lastSlideMs=0;FlushAll();return;}

    const ULONGLONG now=GameMs();
    const double slideDt=lastSlideMs && now>lastSlideMs ? (std::min)(static_cast<double>(now-lastSlideMs)*0.001,0.05) : kFirstAge;
    lastSlideMs=now;
    StepHumanSlides(slideDt);
    std::vector<Due> due;
    AcquireSRWLockExclusive(&lock);
    // Too many travelling: the oldest closed ones settle now, stock (an open one is a pass still running: never taken).
    for(auto it=waves.begin();waves.size()>kMostWaves && it!=waves.end();) {
        if((*it)->open){++it;continue;}
        for(auto& g:(*it)->groups)if(!g.settled && !g.dropped)due.push_back(Due{std::move(g.target),std::move(g.gdis)});
        it=waves.erase(it);
    }
    for(auto& wp:waves) {
        Wave& w=*wp;
        if(w.open)continue;
        if(!w.born) {
            const ULONGLONG base=now>static_cast<ULONGLONG>(kFirstAge*1000.0) ? now-static_cast<ULONGLONG>(kFirstAge*1000.0) : 1;
            const ULONGLONG delayMs=w.frag.isDelay && w.frag.delaySeconds>0.0 ? static_cast<ULONGLONG>(w.frag.delaySeconds*1000.0) : 0;
            w.born=base+delayMs;
        }
        if(now<w.born)continue;
        const double age=static_cast<double>(now-w.born)*0.001;
        const bool shaped=w.frag.isShapedCharge && w.frag.fuze!=static_cast<std::uint8_t>(ammo::Fuze::airburst);
        const void* primary=shaped ? w.frag.primaryTarget : nullptr;
        if(shaped && !primary) {
            float bestR=0.8f;
            for(const auto& each:w.groups)if(!each.dropped && each.range<bestR){bestR=each.range;primary=each.target.ObjPtr();}
        }
        // (again after the origin moved: only for the targets not answered yet)
        if(!w.trace && std::any_of(w.groups.begin(),w.groups.end(),[](const Group& g){return !g.dropped && !g.sampled;})) {
            std::vector<const float*> points;
            for(const auto& g:w.groups)if(!g.dropped && !g.sampled)points.push_back(g.point);
            w.trace=blastprop::Begin(w.centre,w.radius,points.data(),points.size());
        }
        for(auto& g:w.groups) {
            if(g.settled || g.dropped)continue;
            if(!g.sampled) {
                blast::Arrivals a;
                int sight=-1;   // the straight line from the burst, as the trace tested it (the pieces' line of sight)
                // Still traced (the front still near the centre): asked again next frame, for at most
                // blast::prop::kMostWaitSeconds, then the stand-in (the free field, the shadow's past cover).
                if(!blastprop::SampleAt(w.trace,g.point,&a,&sight))continue;
                if(!a.n){Trace("skipped, no path of the wave reaches it",g,w.radius,0.0);g.dropped=true;g.gdis.clear();continue;}   // no path reaches it (a bullet's burst, both blocked)
                // A buried charge: every path's wave is its air blast's, the part of the yield the ground let out.
                for(int i=0;i<a.n;++i)a.s[i]=BlastGroundCoupled(w.centre,w.radius,g.range,a.s[i]);
                g.wave=blast::Apply(blast::FreeField(g.range,w.radius),a.s[0]);
                g.dir=a.s[0].wind_dir;
                g.later=blast::Later(g.range,w.radius,a);
                if(w.frag.charge==blastfx::Charge::thermobaric) {
                    const blastfx::Fireball fb=blastfx::FireballOf(blast::CubeRootYield(w.radius),blastfx::Charge::thermobaric);
                    const double scale=blastfx::ThermobaricImpulseScale(g.range,fb.radius);
                    g.wave.impulse*=scale;g.wave.td*=scale;
                    for(int i=0;i<g.later.n;++i){g.later.w[i].impulse*=scale;g.later.w[i].td*=scale;}
                }
                g.sampled=true;
                const bool held=objref::ExistsHeld(g.target) && !g.gdis.empty() && g.gdis.front().p;
                g.frag=blastfrag::Sample(w.frag,w.centre,w.radius,held ? g.target.ObjPtr() : nullptr,g.body,g.point,g.range,
                                         held ? At<float>(g.gdis.front().p,kGdiDamage) : 0.0,sight);
            }
            // The pieces outrun the shock: they land on their own, as a hit of their damage that knocks nothing back.
            const bool isPrimary=shaped && primary && g.target.ObjPtr()==primary;
            const double splashMult=(shaped && !isPrimary) ? w.frag.splashShare : 1.0;
            if(!isPrimary && g.frag.due && g.frag.strike.at<g.wave.ta && age>=g.frag.strike.at) {
                g.frag.due=false;
                unsigned char* c=objref::ExistsHeld(g.target) && !g.gdis.empty() && g.gdis.front().p ? MakeCopy(g.gdis.front().p) : nullptr;
                if(c) {
                    const double effStock=At<float>(c,kGdiDamage)*splashMult;
                    const blast::DamageParts d=blast::TotalWithin(blast::DamageParts{0.0,g.frag.strike.damage*splashMult},effStock,0.0);
                    g.fragDealt=d.fragments;
                    Put<float>(c,kGdiDamage,static_cast<float>(blast::TotalDamage(d)));
                    Put<float>(c,kGdiRadius,0.0f);
                    Put<float>(c,kGdiImpulse,0.0f);Put<float>(c,kGdiImpulse+4,0.0f);Put<float>(c,kGdiImpulse+8,0.0f);
                    std::vector<GdiCopy> pieces;
                    pieces.push_back(GdiCopy(c));
                    due.push_back(Due{g.target,std::move(pieces)});
                }
            }
            if(age<g.wave.ta)continue;
            g.settled=true;
            if(!objref::ExistsHeld(g.target)){g.gdis.clear();continue;}
            // What moves it: a downed soldier's ragdoll, else what gravity makes of it (a body the physics moves).
            const void* obj=g.target.ObjPtr();
            const bool attached=gravity::IsAttachedHuman(obj);
            gravity::Target t;
            const bool movable=!attached && (gravity::DownedTarget(obj,&t) || gravity::TargetOf(obj,g.body,&t));
            const bool human=movable && IsHumanObject(obj);
            const unsigned char* first=g.gdis.empty() ? nullptr : g.gdis.front().p;
            if(movable && first && PushesHere(g,t,first)) {
                g.mover=t;g.shape=ShapeFor(t);g.isHuman=human;g.pushedTo=0.0;
                if(human) {
                    const bool dead=IsDeadObject(obj);
                    const bool downed=!dead && t.kind==gravity::Kind::ragdoll;
                    const bool grounded=t.kind==gravity::Kind::walk && gravity::Landed(t);
                    const blast::CombinedPush init=blast::TrainInitialHumanPush(g.wave,g.dir,g.later,g.shape);
                    g.humanEchoDone=init.mergedMask;
                    g.humanPlan=blast::PlanHumanPush(init.dvPeak,init.dir,grounded,downed,dead);
                    const std::uint8_t allEchoes=g.later.n>0 ? static_cast<std::uint8_t>((1u<<g.later.n)-1u) : 0u;
                    g.pushing=g.humanPlan.tier!=blast::HumanTier::brace || g.humanEchoDone!=allEchoes;
                } else {
                    g.pushing=g.shape.kg>0.0f;
                }
            }
            bool spallQueued=false;
            for(auto& c:g.gdis) {
                if(!c.p)continue;
                const double stock=At<float>(c.p,kGdiDamage);
                double total=0.0;
                if(isPrimary) {
                    // Shaped-charge jet / hit-to-kill primary strike: bypasses the blast 1.4x multiplier, checks RHA.
                    ammo::Profile prof;
                    prof.isShapedCharge=true;prof.penMm=w.frag.penMm;prof.heatJetShare=w.frag.jetShare;
                    prof.weakMultiplier=w.frag.weakMultiplier;prof.noPenFloor=w.frag.noPenFloor;
                    prof.spallShare=w.frag.spallShare;prof.spallRadius=w.frag.spallRadius;prof.spallCos=w.frag.spallCos;
                    const double cosA=std::fabs(w.frag.motion.axis.x*w.frag.primaryNormal[0]+
                                                w.frag.motion.axis.y*w.frag.primaryNormal[1]+
                                                w.frag.motion.axis.z*w.frag.primaryNormal[2]);
                    const ammo::StrikeResult res=ammo::ResolveHeatJet(prof,g.frag.armour,cosA>1e-3 ? cosA : 1.0);
                    total=stock*res.damageScale;
                    g.frag.due=false;
                    if(Cfg().debug)Log("AMMO heat primary arm=%u cos=%.2f out=%u stock=%.1f dealt=%.1f",
                                       static_cast<unsigned>(g.frag.armour),cosA>1e-3 ? cosA : 1.0,
                                       static_cast<unsigned>(res.outcome),stock,total);
                    if(res.outcome==ammo::Outcome::noPen)AmmoNoteNoPenHit(obj);
                    if(res.spawnSpall && !spallQueued && total>0.0) {
                        spallQueued=true;
                        const float dir[3]={w.frag.motion.axis.x,w.frag.motion.axis.y,w.frag.motion.axis.z};
                        AmmoQueueSpall(g.point,dir,static_cast<float>(total*w.frag.spallShare),
                                       static_cast<float>(w.frag.spallRadius),static_cast<float>(w.frag.spallCos),
                                       At<std::int32_t>(c.p,kGdiTeam),At<const void*>(c.p,kGdiAttacker),
                                       At<const void*>(c.p,kGdiAttackerCtrl),obj);
                    }
                } else {
                    const double effStock=stock*splashMult;
                    double peakPs=g.wave.ps,totalImp=g.wave.impulse;
                    for(int i=0;i<g.later.n;++i){peakPs=(std::max)(peakPs,g.later.w[i].ps);totalImp+=g.later.w[i].impulse;}
                    blast::DamageParts d=blast::TrainBlastDamage(effStock,g.wave,g.later,w.radius);
                    const double af=blastfrag::AbsoluteBlastFactor(g.frag.armour,peakPs,totalImp);
                    d.blast*=af;
                    if(g.frag.due){d.fragments=g.frag.strike.damage*splashMult;g.frag.due=false;}
                    d=blast::TotalWithin(d,effStock,g.fragDealt);
                    total=blast::TotalDamage(d);
                    if(Cfg().debug && (af<0.99 || w.frag.isDelay || w.frag.charge!=blastfx::Charge::tnt))
                        Log("AMMO blast arm=%u r=%.1f af=%.2f stock=%.1f dealt=%.1f delay=%d chg=%u",
                            static_cast<unsigned>(g.frag.armour),w.radius,af,effStock,total,
                            w.frag.isDelay?1:0,static_cast<unsigned>(w.frag.charge));
                    if(af<=blastfrag::kBlastNoPenFloor+1e-6 && blastfrag::ArmourOf(g.frag.armour).blastPc>0.0 &&
                       d.fragments<=0.0 && total>0.0)AmmoNoteNoPenHit(obj);
                }
                Put<float>(c.p,kGdiDamage,static_cast<float>(total));
                if(movable) {   // the model pushes it: stock knock-back off (except native zero-speed knockdown trigger for severe human blasts)
                    const float gdiRad=(human && g.humanPlan.requestKnockdown) ? blast::kHumanKnockdownGdiRadius : 0.0f;
                    Put<float>(c.p,kGdiRadius,gdiRad);
                    Put<float>(c.p,kGdiImpulse,0.0f);Put<float>(c.p,kGdiImpulse+4,0.0f);Put<float>(c.p,kGdiImpulse+8,0.0f);
                }
            }
            Trace("settled",g,w.radius,g.gdis.empty() || !g.gdis.front().p ? 0.0 : At<float>(g.gdis.front().p,kGdiDamage));
            due.push_back(Due{g.target,std::move(g.gdis)});
        }
    }
    ReleaseSRWLockExclusive(&lock);
    Queue(due);   // the settle may set off other blasts (a kill's explosion): they capture into new waves meanwhile

    AcquireSRWLockExclusive(&lock);
    for(auto& wp:waves) {
        Wave& w=*wp;
        if(w.open || !w.born)continue;
        const double age=static_cast<double>(now-w.born)*0.001;
        for(auto& g:w.groups)if(g.settled && g.pushing)Push(g,age);
        w.groups.erase(std::remove_if(w.groups.begin(),w.groups.end(),[](const Group& g){return g.dropped || (g.settled && !g.pushing);}),
                       w.groups.end());
    }
    waves.erase(std::remove_if(waves.begin(),waves.end(),[](const std::unique_ptr<Wave>& w){return !w->open && w->groups.empty();}),
                waves.end());
    ReleaseSRWLockExclusive(&lock);
}

int BlastWavesTravelling() noexcept {
    AcquireSRWLockShared(&lock);
    const int n=static_cast<int>(waves.size());
    ReleaseSRWLockShared(&lock);
    return n;
}
bool BlastWaveCaptures(const unsigned char* gdi) noexcept {
    __try { return gdi && Captures(gdi,At<float>(gdi,kGdiRadius)); } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
blast::Body BlastWaveShape(const gravity::Target& t) noexcept { return ShapeFor(t); }
void BlastWaveNotBlastBegin() noexcept { ++notBlast; }
void BlastWaveNotBlastEnd() noexcept { --notBlast; }

void ResetBlastWave() noexcept {
    AcquireSRWLockExclusive(&lock);
    ++generation;    // any thread's open entry is stale now: never followed to a wave freed here
    waves.clear();   // every target's weak count and every GDI copy released
    humanSlides.clear();
    lastSlideMs=0;
    ReleaseSRWLockExclusive(&lock);
    openHere.clear();
    blastprop::Reset();
    blastfrag::ResetFragments();
}
}  // namespace crew
