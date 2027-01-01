// Fire that cannot hurt its target (wasted_fire.h, hit_predict.h; docs/feedback/feedback-2026-10-12-ai-targeting.md). The damage
// hook (damagestats.cpp DamageHook) reports each hit it settles; the AI (npcai.cpp, heli.cpp, jet_combat.cpp, ground.cpp)
// asks WastedFire / HoldFire before it takes a target or pulls a trigger, and WeakAim where to aim.
//
// How the game decides whether a hit counts (EDF.dll 0x678CCB46, static, H): the damage function 0x547C30 asks the
// target's vtable slot 16 about the hit (0x54808A; skipped when +0x380 has 0x800) and then slot 17 (0x5480A2); a no from
// either leaves the HP alone (0x5480C7 -> 0x548625) unless the hit's GameDamageInfo +0x60 has 0x40. Before that, +0x380
// bit 0 (0x5480F8) is the invincible flag every class shares. Of the 150 GameObjectBase classes (RTTI walk), 21 override
// slot 16 and 15 override slot 17 (docs/feedback/feedback-2026-10-12-ai-targeting.md lists them). The prediction works per
// override, never per enemy name:
//  - kAccept: the overrides whose answer depends only on the target's state and the hit's position / body, with no side
//    effects (their code reads, the helpers 0x6EA430 / 0x6BB5A0 / 0x6BB4A0 / 0x71810 read; nothing written, nothing sent):
//    the plugin asks them about a predicted hit (a one-hit GameDamageInfo built from a layer-11 ray, heli.cpp ObjectRay):
//      0x54AA40 / 0x4BC8A0 always yes; 0x3EE2F0 (EDF6_TimeShip) always no; 0x4F7190 (UfoCarrier / UfoCarrier508 /
//      DropBoat512) only the core part (+0xD8C) while its damage window +0xD85 is open; 0x3F6970 (EDF6_TimeShip_Anchor)
//      a hit inside its box (+0x1128) while no living ship shields it; 0x401200 (GeneratorPoll) a hit inside its box
//      (+0xCA0); 0x4D1790 (MovingFortress parts) unless invincible.
//  - every other override (the mothership and its parts, the moving fortress body, the shield bearer, the grandmother,
//    soldiers...): side effects (network messages, state writes) or not read through: not asked; the feedback
//    (wasted_fire.h: 4 hits in a row that hurt nothing hold that shooter's fire 6 s) covers them.
// The windows (hit_predict.h): the invincible flag for all; a ship's damage window (+0xD85) and its hatch timer (+0xD84
// open, +0xD90 frames left: UfoCarrier_CloseInterval counting down, 0x4F8507); an anchor while a living ship shields it.
#include "edf_layout.h"
#include "plugin_log.h"
#include "scene.h"
#include "heli.h"
#include "damagestats.h"
#include "npcai.h"
#include "hit_predict.h"
#include "memo_epoch.h"
#include "memory.h"
#include "origin_shift.h"
#include "edf/step_objects.h"
#include "wasted_fire.h"
#include "edf/hash_index.h"
#include "edf/host.h"
#include <atomic>
#include <new>
#include <vector>

namespace crew {
namespace {
// --- The game's hit-acceptance overrides (slot 16) the plugin may ask ---
constexpr std::size_t kSlotAccept=16,kSlotFalse12=12;
constexpr std::uintptr_t kAcceptYes=0x54AA40,kAcceptMonster=0x4BC8A0,kAcceptTimeShip=0x3EE2F0,kAcceptCarrier=0x4F7190,
                         kAcceptAnchor=0x3F6970,kAcceptGenerator=0x401200,kAcceptFortressPart=0x4D1790,kConstFalse=0x266BE0;
constexpr std::size_t kObjFlags=0x380;
constexpr std::uint32_t kInvincible=0x1,kNoHitFilter=0x800;
constexpr std::size_t kCarrierHatch=0xD84,kCarrierDamageOpen=0xD85,kCarrierCloseLeft=0xD90;
constexpr std::size_t kAnchorShip=0x1160,kAnchorShipCtrl=0x1168,kAnchorFree=0x1106,kAnchorFlags=0x10A8;
constexpr float kFrameMs=1000.0f/60.0f;
// Each override's first bytes (the version's gate: a different EDF.dll asks none of them).
struct AcceptSig { std::uintptr_t rva; unsigned char bytes[8]; };
const AcceptSig kAcceptSigs[]={
    {kAcceptYes,{0xB0,0x01,0xC3,0xCC,0xCC,0xCC,0xCC,0xCC}},
    {kAcceptMonster,{0xB0,0x01,0xC3,0xCC,0xCC,0xCC,0xCC,0xCC}},
    {kAcceptTimeShip,{0x32,0xC0,0xC3,0xCC,0xCC,0xCC,0xCC,0xCC}},
    {kAcceptCarrier,{0x40,0x55,0x48,0x83,0xEC,0x50,0x80,0xB9}},
    {kAcceptAnchor,{0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x48}},
    {kAcceptGenerator,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C}},
    {kAcceptFortressPart,{0x48,0x83,0xEC,0x28,0xF6,0x81,0x80,0x03}},
    {kConstFalse,{0x32,0xC0,0xC3,0xCC,0xCC,0xCC,0xCC,0xCC}},
};
constexpr unsigned kBodyObject=0x108260;   // body id -> its scene object (jet_hooks.cpp, shield.cpp)
using BodyObjectFn=const void*(__fastcall*)(std::uint32_t);
BodyObjectFn bodyObject=nullptr;   // image+kBodyObject once checked (tests/hit_accept_native_test.cpp stands one in)
const unsigned char kBodyObjectSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x05};
int acceptOk=0;   // 0 unchecked, 1 the overrides are the known code, -1 not
bool AcceptOk() noexcept {
    if(!acceptOk) {
        bool ok=Matches(kBodyObject,kBodyObjectSig,sizeof(kBodyObjectSig));
        for(const auto& s:kAcceptSigs)ok=ok && Matches(s.rva,s.bytes,sizeof(s.bytes));
        acceptOk=ok ? 1 : -1;
        if(ok && !bodyObject)bodyObject=reinterpret_cast<BodyObjectFn>(image+kBodyObject);
        Log("WASTEDFIRE hit prediction: %s",ok ? "the hit-acceptance overrides are the known code" : "EDF.dll differs: feedback only");
    }
    return acceptOk>0;
}

// A one-hit GameDamageInfo as the overrides read it: type +0x20 (0: a round; 4 skips the generator's box), the hit point
// +0x30, the hits +0x78 (array of 0x30-byte entries: point +0, body +0x20) and their count +0x88, flags +0x60.
struct alignas(16) Gdi { unsigned char raw[0x100]; };
struct alignas(16) GdiHit { float at[4]; unsigned char pad[0x10]; std::uint32_t body; unsigned char pad2[0xC]; };
static_assert(sizeof(GdiHit)==0x30,"a GameDamageInfo hit entry");

enum class Kind : std::uint8_t { none, yes, no, carrier, anchor, generator, fortressPart };
Kind KindOfSlot(const unsigned char* const* vt) noexcept {
    const auto f=reinterpret_cast<std::uintptr_t>(vt[kSlotAccept])-reinterpret_cast<std::uintptr_t>(image);
    switch(f) {
    case kAcceptYes: case kAcceptMonster: return Kind::yes;
    case kAcceptTimeShip: return Kind::no;
    case kAcceptCarrier: return Kind::carrier;
    case kAcceptAnchor: return Kind::anchor;
    case kAcceptGenerator: return Kind::generator;
    case kAcceptFortressPart: return Kind::fortressPart;
    default: return Kind::none;
    }
}
Kind KindOf(const unsigned char* o) noexcept {
    const auto vt=At<const unsigned char* const*>(o,0);
    return edf::InImage(image,vt,(kSlotAccept+1)*8) || Readable(vt,(kSlotAccept+1)*8) ? KindOfSlot(vt) : Kind::none;
}
// The same for an object the game's own walk handed over (live): its vtable taken as the image's when it points into
// it, no Readable ask (WatchTarget runs on every enemy each frame).
Kind KindOfLive(const unsigned char* o) noexcept {
    const auto vt=At<const unsigned char* const*>(o,0);
    const auto at=reinterpret_cast<const unsigned char*>(vt);
    return at>=image && at+(kSlotAccept+1)*8<=image+edf::kImageSize ? KindOfSlot(vt) : Kind::none;
}
// The bytes of `o` the plan reads for kind `k`.
std::size_t ReachOf(Kind k) noexcept {
    switch(k) {
    case Kind::carrier: return kCarrierCloseLeft+4;
    case Kind::anchor: return kAnchorShipCtrl+8;
    case Kind::generator: return 0xCA8;
    default: return kObjFlags+4;
    }
}
// Whether `o`'s slot 12 is the stock const false (what the anchor and fortress part overrides call).
bool Slot12False(const unsigned char* o) noexcept {
    const auto vt=At<const unsigned char* const*>(o,0);
    return (edf::InImage(image,vt,(kSlotFalse12+1)*8) || Readable(vt,(kSlotFalse12+1)*8)) && vt[kSlotFalse12]==image+kConstFalse;
}
// The ship an anchor hangs from, alive (its weak reference's uses), else nullptr.
const unsigned char* AnchorShip(const unsigned char* o) noexcept {
    const auto ctrl=At<const unsigned char*>(o,kAnchorShipCtrl);
    if(!ctrl)return nullptr;
    const auto ship=At<const unsigned char*>(o,kAnchorShip);
    const bool trusted=ship && stepobj::ControlOf(ship)==ctrl;   // this frame's ship, by this very reference
    if(!trusted && !Readable(ctrl,0x10))return nullptr;
    if(At<std::int32_t>(ctrl,8)<=0)return nullptr;
    return trusted || Readable(ship,kObjFlags+4) ? ship : nullptr;
}

// --- The target's window now: open or not, and the time it stays open (ms, <0 not readable) ---
struct WindowNow { bool known,open; float leftMs; };
WindowNow WindowOf(const unsigned char* o,Kind k) noexcept {
    const std::uint32_t flags=At<std::uint32_t>(o,kObjFlags);
    if(flags&kInvincible)return WindowNow{true,false,-1.0f};
    switch(k) {
    case Kind::carrier: {
        if(flags&kNoHitFilter)return WindowNow{true,true,-1.0f};
        const bool open=o[kCarrierDamageOpen]!=0;
        const float left=o[kCarrierHatch] ? static_cast<float>(At<std::int32_t>(o,kCarrierCloseLeft))*kFrameMs : -1.0f;
        return WindowNow{true,open,open ? left : -1.0f};
    }
    case Kind::anchor: {
        const unsigned char* ship=AnchorShip(o);
        const bool shut=(ship && !o[kAnchorFree]) || (At<std::uint32_t>(o,kAnchorFlags)&4) ||
                        (ship && ((At<std::uint32_t>(ship,kObjFlags)&kInvincible) || !Slot12False(ship)));
        return WindowNow{true,!shut,-1.0f};
    }
    default: return WindowNow{true,true,-1.0f};   // only the invincible flag opens and shuts it
    }
}

// Whether the game would take a hit on `o` at `at` on body `body` (the override asked; the window checked first).
bool Accepts(unsigned char* o,Kind k,const float* at,std::uint32_t body) noexcept {
    if(k==Kind::no)return !(At<std::uint32_t>(o,kObjFlags)&kNoHitFilter) ? false : true;
    if(k==Kind::yes || k==Kind::none)return true;
    if(At<std::uint32_t>(o,kObjFlags)&kNoHitFilter)return true;
    if(k==Kind::fortressPart)return Slot12False(o) && !(At<std::uint32_t>(o,kObjFlags)&kInvincible);
    if(k==Kind::anchor) {   // its override calls the ship's slot 12: asked only when that is the stock const false
        const unsigned char* ship=AnchorShip(o);
        if(ship && !Slot12False(ship))return false;
    }
    Gdi g{};
    GdiHit h{};
    std::memcpy(h.at,at,12);h.at[3]=1.0f;h.body=body;
    GdiHit* hits=&h;
    std::memcpy(g.raw+0x30,h.at,16);
    std::memcpy(g.raw+0x78,&hits,8);
    const std::uint64_t one=1;
    std::memcpy(g.raw+0x88,&one,8);
    __try {
        using AcceptFn=bool(__fastcall*)(void*,void*);
        return reinterpret_cast<AcceptFn>(image+(k==Kind::carrier ? kAcceptCarrier : k==Kind::anchor ? kAcceptAnchor : kAcceptGenerator))(o,&g);
    } __except(EXCEPTION_EXECUTE_HANDLER){return true;}   // not answered: the feedback decides
}

// --- The watch: each target's window and motion, each shooter-target pair's last plan ---
// Rows by key, as many as the battle asks for (a fortress's hundred parts, a crowd's shooter-target pairs: fixed 64 / 128
// tables thrashed, each miss a new ray and a target's learnt window lost), a row unused for `forget` ms given up at the
// next sweep (one pass every `forget` ms: linear in the rows). Game thread.
template<class K,class Row> struct Rows {
    std::vector<Row> row;
    edf::HashIndex<K> index;
    std::vector<int> free;
    std::uint64_t sweptAt=0;
    Row* Find(const K& key) noexcept { const int i=index.Find(key);return i<0 ? nullptr : &row[static_cast<std::size_t>(i)]; }
    // A new row for `key` (not in the table), its fields default.
    template<class Unused> Row& Make(const K& key,std::uint64_t ms,std::uint64_t forget,Unused unused) {
        if(ms-sweptAt>forget) {
            sweptAt=ms;
            for(std::size_t i=0;i<row.size();++i)
                if(row[i].used && unused(row[i])){index.Erase(row[i].key);row[i]=Row{};free.push_back(static_cast<int>(i));}
        }
        int at;
        if(!free.empty()){at=free.back();free.pop_back();}
        else {at=static_cast<int>(row.size());row.emplace_back();}
        Row& r=row[static_cast<std::size_t>(at)];
        r=Row{};r.key=key;r.used=true;
        index.Set(key,at);
        return r;
    }
    void Clear() noexcept { row.clear();index.Clear();free.clear();sweptAt=0; }
};

// A target's window and motion, observed once a frame (See: `frame` the memo epoch it was observed in), whoever asks
// and however often: PickTarget / GunnerVisit ask only of a would-be best (npc_logic.h, enemy_points.h), so observing
// on the ask left a ship that never ranked first unwatched until it did, its window unknown (skip, not wait) and its
// velocity taken over seconds. WatchTarget (every enemy each frame: npcai.cpp Gather, heli.cpp's side copy) observes;
// a plan (Assess) only reads.
struct Watched { const void* key; bool used; std::uint64_t at,frame; float pos[3],vel[3]; hitpredict::Window w; };
constexpr std::uint64_t kWatchForgetMs=60000;   // a target not seen for a minute: its window learnt again
Rows<const void*,Watched> watched;
Watched& Watch(const void* target) {
    if(Watched* w=watched.Find(target))return *w;
    const std::uint64_t ms=GameMs();
    return watched.Make(target,ms,kWatchForgetMs,[ms](const Watched& w) noexcept { return ms-w.at>kWatchForgetMs; });
}
// A plan's key: the shooter, its target and its round (the same pair planned for the eye's straight line and for the
// muzzle's round are two plans); where it fired from is checked on a hit, not keyed (it moves every frame).
struct PlanKey {
    const void* shooter=nullptr;
    const void* target=nullptr;
    float speed=0.0f,gravity=0.0f;
    bool operator==(const PlanKey& o) const noexcept { return shooter==o.shooter && target==o.target && speed==o.speed && gravity==o.gravity; }
};
std::uint64_t HashOf(const PlanKey& k) noexcept {
    std::uint32_t s,g;std::memcpy(&s,&k.speed,4);std::memcpy(&g,&k.gravity,4);
    return edf::HashOf(edf::PtrPair{k.shooter,k.target})^edf::HashMix((static_cast<std::uint64_t>(s)<<32)|g);
}
struct Plan { PlanKey key; bool used; const void* shooter; const void* target; std::uint64_t at; hitpredict::Verdict verdict; float aim[3];
              bool aimSet; float from[3],speed,gravity; };
constexpr std::uint64_t kPlanMs=150;   // a pair's plan holds this long (rays a pair at most ~7 a second)
constexpr std::uint64_t kPlanSweepMs=1000;
Rows<PlanKey,Plan> plans;
// Whether a layer-11 ray has met a body of an object yet this mission: until then a miss says nothing about the target.
bool rayMeetsObjects=false;

wastedfire::Book book{};
planlog::Gate planLog{};   // the WASTEDFIRE plan lines (a shooter and target kind every 3 s, 4 a second in all)
planlog::HeldGate heldLog{};   // per target, independent of prediction logs, protected by lock
SRWLOCK lock=SRWLOCK_INIT;
// book.latestHold as stored under the lock, for Feedback to read without it: past it no pair is held and the answer is
// no, without the lock and the 256-pair scan (the AI asks a shooter and lock point at a time; nearly always no hold runs).
// Apart from the book because it is reset by assignment (an atomic cannot be).
std::atomic<std::uint64_t> latestHoldMirror{0};
std::atomic<std::uint64_t> peekVersion{1};   // WastedFireVersion

// Snapshot the first four valid points in registry order, with no native pointers to the point storage retained.
struct Points {
    float p[4][3]{};
    int n=0;
    void Add(const float* aim) noexcept {
        if(n<4)std::memcpy(p[n++],aim,sizeof(p[0]));
    }
};

Points ScanPoints(const void* target) noexcept {
    struct Request { const void* target; Points points; } request{target,{}};
    VisitLockPoints([](void* ctx,const void* object,const float* aim) {
        auto& request=*static_cast<Request*>(ctx);
        if(object==request.target)request.points.Add(aim);
    },&request);
    return request.points;
}

// The first request of a scene step indexes the whole registry once; every later target of the step reads its row.
// Each target keeps its sample until the native scene step changes.
class TargetPointCache {
public:
    Points Read(const void* target) noexcept {
        const SceneStep step=SceneStepNow();
        if(!step.scene) {
            if(step_.scene)Clear();
            return ScanPoints(target);
        }
        if(step_.scene!=step.scene || step_.count!=step.count || step_.mission!=step.mission) {
            Clear();
            step_=step;
        }
        const bool builtNow=state_==State::empty;
        if(builtNow)Build();
        if(state_==State::indexed) {
            const int i=rows_.Find(target);
            if(i>=0)return points_[static_cast<std::size_t>(i)];
            if(builtNow)return {};
        }
        // An absent object may register a lock point later in the same step.
        return ScanPoints(target);
    }

    void Clear() noexcept {
        step_={};
        state_=State::empty;
        rows_.Clear();
        points_.clear();
    }

private:
    enum class State { empty,indexed,failed };
    void Add(const void* object,const float* aim) {
        const int i=rows_.Find(object);
        if(i>=0) {
            points_[static_cast<std::size_t>(i)].Add(aim);
            return;
        }
        const auto next=static_cast<int>(points_.size());
        points_.emplace_back().Add(aim);
        rows_.Set(object,next);
    }
    void Build() noexcept {
        state_=State::failed;
        struct BuildState { TargetPointCache& owner; bool complete; } build{*this,true};
        if(VisitLockPoints([](void* ctx,const void* object,const float* aim) {
            auto& build=*static_cast<BuildState*>(ctx);
            if(!build.complete)return;
            try { build.owner.Add(object,aim); }
            catch(const std::bad_alloc&) { build.complete=false; }
        },&build) && build.complete)state_=State::indexed;
    }

    SceneStep step_{};
    State state_=State::empty;
    edf::PtrIndex rows_;
    std::vector<Points> points_;
};

TargetPointCache targetPoints;

// The room's origin moved (origin_shift.h): the targets' last places, the plans' ends (a plan's `aim` zero: not set) and
// this step's lock points, read again. Game thread, as the rows.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Watched& w:watched.row)if(w.used && w.at)AddOffset(w.pos,off);
    for(Plan& p:plans.row)if(p.used) {
        if(p.aimSet)AddOffset(p.aim,off);
        AddOffset(p.from,off);
    }
    targetPoints.Clear();
});

// Observed this frame (`frame`: the memo epoch) unless it was already: its velocity over the time since it was last
// seen, its position, its window (hitpredict::Observe). The one writer of a Watched. Null when unreadable.
const Watched* See(const void* target,Kind k,std::uint64_t frame) {
    auto o=static_cast<const unsigned char*>(target);
    if(!stepobj::Reads(o,ReachOf(k)))return nullptr;   // a Trusted object of kind k is that long (its class)
    Watched& w=Watch(target);
    if(w.frame==frame)return &w;
    w.frame=frame;
    const std::uint64_t ms=GameMs();
    const float* root=reinterpret_cast<const float*>(o+kPosition);
    if(w.at && ms>w.at)for(int i=0;i<3;++i)w.vel[i]=(root[i]-w.pos[i])*1000.0f/static_cast<float>(ms-w.at);
    std::memcpy(w.pos,root,12);w.at=ms;
    hitpredict::Observe(w.w,WindowOf(o,k).open,ms);
    return &w;
}

// The plan for `shooter` firing from `from` (rounds of `speed` m/s, `gravity` m/s^2; 0: unknown, taken as a straight line)
// at `target`, as `w` (See, this frame) has watched it: fire / wait / skip and the point to aim at (its lock point whose
// predicted hit the game would take). Reads the watch, never writes it.
Plan Assess(const void* shooter,const void* target,const float* from,float speed,float gravity,const Watched& w) noexcept {
    Plan p{};p.shooter=shooter;p.target=target;p.verdict=hitpredict::Verdict::fire;
    std::memcpy(p.from,from,12);p.speed=speed;p.gravity=gravity;
    auto o=static_cast<unsigned char*>(const_cast<void*>(target));
    const Kind k=KindOf(o);
    if(!stepobj::Reads(o,ReachOf(k)))return p;
    const std::uint64_t ms=GameMs();
    const float* root=reinterpret_cast<const float*>(o+kPosition);
    const WindowNow now=WindowOf(o,k);
    Points pts=o[edf::kDead] ? Points{} : targetPoints.Read(target);
    if(!pts.n){std::memcpy(pts.p[0],root,12);pts.n=1;}
    // The first lock point whose predicted hit the game takes: its aim point; none: the first one's, not accepted.
    bool accepted=false;float flightMs=0.0f;
    int rays=0,met=0,onTarget=0;std::uint32_t lastBody=0xFFFFFF;   // for the log line
    for(int i=0;i<pts.n && !accepted;++i) {
        float aim[3];
        const float t=hitpredict::Intercept(from,pts.p[i],w.vel,speed,gravity,aim);
        if(i==0){std::memcpy(p.aim,aim,12);flightMs=t*1000.0f;}
        bool ok=true;
        if(k==Kind::carrier || k==Kind::anchor || k==Kind::generator || k==Kind::no || k==Kind::fortressPart) {
            float d[3]={aim[0]-from[0],aim[1]-from[1],aim[2]-from[2]};
            const float len=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
            if(len<1.0f)continue;
            const float past=(len+20.0f)/len;   // on through the lock point (inside the body) 20 m
            const float end[3]={from[0]+d[0]*past,from[1]+d[1]*past,from[2]+d[2]*past};
            float hit[3];std::uint32_t body=0xFFFFFF;
            const float r=ObjectRay(from,end,hit,&body);
            const void* by=nullptr;
            if(r>=0.0f) {
                __try { by=bodyObject ? bodyObject(body) : nullptr; }
                __except(EXCEPTION_EXECUTE_HANDLER){by=nullptr;}
                if(by)rayMeetsObjects=true;
            }
            ++rays;met+=by!=nullptr;onTarget+=by==target;lastBody=body;
            if(by==target)ok=Accepts(o,k,hit,body);
            else if(by)ok=false;                                   // another body first: this one is not where the round goes
            else ok=rayMeetsObjects ? false : Accepts(o,k,aim,0xFFFFFF) || k==Kind::carrier;   // no ray answer: the state only
            if(ok){std::memcpy(p.aim,aim,12);flightMs=t*1000.0f;}
        }
        accepted=ok;
    }
    p.aimSet=accepted;
    p.verdict=hitpredict::Decide(&w.w,ms,flightMs,accepted,now.leftMs);
    // One line a shooter and target kind every planlog::kEveryMs (src/wasted_fire.h): what the ray met and what the game's
    // override said (the evidence a player's log gives of the prediction: the layer-11 ray meeting these bodies, their ids
    // the override takes), and how many plans since it stands for.
    int quiet=0;
    if(k!=Kind::none && k!=Kind::yes && planlog::Pass(planLog,shooter,static_cast<int>(k),ms,&quiet)) {
        static const char* const kNames[]={"none","yes","never","ship","anchor","generator","fortress part"};
        Log("WASTEDFIRE plan %p -> %p (%s): window %s left %.0f ms, %d point(s), rays %d met %d on it %d (body %u), "
            "accepted %d, flight %.0f ms: %s (+%d plan(s) since)",shooter,target,kNames[static_cast<int>(k)],now.open ? "open" : "shut",
            static_cast<double>(now.leftMs),pts.n,rays,met,onTarget,lastBody,accepted,static_cast<double>(flightMs),
            p.verdict==hitpredict::Verdict::fire ? "fire" : p.verdict==hitpredict::Verdict::wait ? "wait" : "skip",quiet);
    }
    return p;
}

const Plan& PlanFor(const void* shooter,const void* target,const float* from,float speed,float gravity,
                    const Watched& w) noexcept {
    const std::uint64_t ms=GameMs();
    const PlanKey key{shooter,target,speed,gravity};
    Plan* p=plans.Find(key);
    if(p && std::memcmp(p->from,from,12)==0 && ms-p->at<kPlanMs)return *p;
    const Plan fresh=Assess(shooter,target,from,speed,gravity,w);
    if(!p)p=&plans.Make(key,ms,kPlanSweepMs,[ms](const Plan& q) noexcept { return ms-q.at>=kPlanMs; });
    *p=fresh;p->key=key;p->used=true;p->at=ms;
    return *p;
}
// The shooter's eye: a soldier's 1.5 m over its feet, a vehicle's 2 m over its root.
void EyeOf(const void* shooter,float* eye) noexcept {
    const auto s=static_cast<const unsigned char*>(shooter);
    const float* p=reinterpret_cast<const float*>(s+kPosition);
    eye[0]=p[0];eye[1]=p[1]+(IsSoldierClass(s) ? 1.5f : 2.0f);eye[2]=p[2];
}
// GameMs read once a game frame for Feedback: it is asked per shooter and target (thousands a frame in a crowd) and
// GameMs reads the pause flag each time; holds last seconds, so a frame's lag changes nothing. Game thread only, as
// GameMs. WastedFireHit keeps the exact GameMs (a hold's start).
ULONGLONG feedbackFrame=0,feedbackMs=0;
ULONGLONG FeedbackMs() noexcept {
    const ULONGLONG frame=GameFrame();
    if(frame!=feedbackFrame){feedbackFrame=frame;feedbackMs=GameMs();}
    return feedbackMs;
}
bool Feedback(const void* shooter,const void* target) noexcept {
    const ULONGLONG ms=FeedbackMs();
    if(ms>=latestHoldMirror.load(std::memory_order_relaxed))return false;
    AcquireSRWLockShared(&lock);
    const bool wasted=wastedfire::Wasted(book,shooter,target,ms);
    ReleaseSRWLockShared(&lock);
    return wasted;
}
// What a target is this frame, apart from who shoots at it: whether it is readable, its kind, and for an ordinary enemy
// the whole verdict. Every NPC gunner asks of every enemy each frame (npc::PickTarget, GunnerVisit): with 300 ants and
// a dozen gunners that was ~60,000 memory asks a frame, ~3 ms of the game thread (perfrun blast, 2026-11-07). The
// answers are the same for every gunner within a frame, so each target is looked at once a frame. Game thread only, as
// the plans are.
// Keyed by memoepoch::Clock (src/memo_epoch.h): once a frame, not once per wall-clock step.
memoepoch::Clock memoClock;
struct TargetMemo { bool readable; Kind kind; hitpredict::Verdict verdict; };
// Every target of the epoch keeps its answer (memo_epoch.h Table: open addressing, no slot shared). The direct-mapped
// 4096 slots it replaces lost a quarter to a third of 4000 targets each frame (bench:4000, 2026-11-28): each ask of
// one re-read it, and the peek found it missing.
memoepoch::Table<TargetMemo> targetMemo;
struct ShooterMemo { const void* shooter; ULONGLONG frame; bool readable; } shooterMemo{};
// The prime's epoch and clock (WastedFirePrime): what a peek reads the memo under.
ULONGLONG primedEpoch=0,primedMs=0;
TargetMemo TargetThisFrame(const void* target,ULONGLONG frame) noexcept {
    if(const TargetMemo* m=targetMemo.Find(target,frame))return *m;
    TargetMemo m{stepobj::Reads(target,kObjFlags+4),Kind::none,hitpredict::Verdict::fire};
    if(m.readable) {
        const auto o=static_cast<const unsigned char*>(target);
        m.kind=AcceptOk() ? KindOf(o) : Kind::none;
        // An ordinary enemy (its override always takes a hit, or one the plugin does not ask): only the invincible flag.
        if(m.kind==Kind::none || m.kind==Kind::yes)
            m.verdict=At<std::uint32_t>(o,kObjFlags)&kInvincible ? hitpredict::Verdict::skip : hitpredict::Verdict::fire;
    }
    try { targetMemo.Make(target,frame)=m; } catch(const std::bad_alloc&) {}   // no room: answered, not kept
    return m;
}
// The plan (from the shooter's own eye when `from` is null).
hitpredict::Verdict VerdictOf(const void* shooter,const void* target,const float* from,float speed,float gravity,float* aim) noexcept {
    if(!shooter || !target)return hitpredict::Verdict::fire;
    const ULONGLONG frame=memoClock.Epoch(GameFrame(),WallMs());
    if(shooterMemo.shooter!=shooter || shooterMemo.frame!=frame)
        shooterMemo={shooter,frame,stepobj::Reads(shooter,kPosition+12)};
    if(!shooterMemo.readable)return hitpredict::Verdict::fire;
    const TargetMemo t=TargetThisFrame(target,frame);
    if(!t.readable)return hitpredict::Verdict::fire;
    const Kind k=t.kind;
    if(k==Kind::none || k==Kind::yes)return t.verdict;
    // Seen this frame already when WatchTarget ran (every enemy, each frame); else now (a target outside those walks,
    // or a frame without them): once a frame either way, the asks after it add nothing.
    const Watched* w=See(target,k,frame);
    if(!w)return hitpredict::Verdict::fire;
    float eye[3];
    if(!from){EyeOf(shooter,eye);from=eye;}
    const Plan& p=PlanFor(shooter,target,from,speed,gravity,*w);
    if(aim && p.aimSet)std::memcpy(aim,p.aim,12);
    return p.verdict;
}
}  // namespace

void WatchTarget(const void* target) noexcept {
    if(!target || !AcceptOk())return;
    __try {
        const Kind k=KindOfLive(static_cast<const unsigned char*>(target));
        if(k==Kind::none || k==Kind::yes)return;   // nothing to watch: only the invincible flag, read on the ask
        See(target,k,memoClock.Epoch(GameFrame(),WallMs()));
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

bool WastedOnEveryShooter(const void* target) noexcept {
    if(!target)return false;
    __try {
        const TargetMemo m=TargetThisFrame(target,memoClock.Epoch(GameFrame(),WallMs()));
        return m.readable && (m.kind==Kind::none || m.kind==Kind::yes) && m.verdict==hitpredict::Verdict::skip;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return false;
}

void WastedFireHit(const void* shooter,const void* target,bool hurt,
                   std::int32_t shooterTeam,std::int32_t targetTeam,std::uint32_t flags) noexcept {
    const ULONGLONG ms=GameMs();
    AcquireSRWLockExclusive(&lock);
    const bool held=wastedfire::Hit(book,shooter,target,hurt,ms);
    unsigned quiet=0;
    const bool report=held && heldLog.Pass(target,ms,quiet);
    latestHoldMirror.store(book.latestHold,std::memory_order_relaxed);
    peekVersion.fetch_add(1,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&lock);
    if(report)Log("WASTEDFIRE %p: %d hits on %p hurt nothing: its fire at it held %.0f s, "
                  "teams %d on %d, flags %08X, %u more held since",shooter,wastedfire::kWastedHits,target,
                  static_cast<double>(wastedfire::kWastedHoldMs)*0.001,shooterTeam,targetTeam,flags,quiet);
}

bool WastedFire(const void* shooter,const void* target) noexcept {
    if(!target)return false;
    __try {
        if(VerdictOf(shooter,target,nullptr,0.0f,0.0f,nullptr)==hitpredict::Verdict::skip)return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return Feedback(shooter,target);
}

bool HoldFire(const void* shooter,const void* target,const float* from,float speed,float gravity,float* aim) noexcept {
    if(!target)return false;
    __try {
        if(VerdictOf(shooter,target,from,speed,gravity,aim)!=hitpredict::Verdict::fire)return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return Feedback(shooter,target);
}

void ResetWastedFire() noexcept {
    AcquireSRWLockExclusive(&lock);
    book=wastedfire::Book{};
    heldLog=planlog::HeldGate{};
    latestHoldMirror.store(0,std::memory_order_relaxed);
    peekVersion.fetch_add(1,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&lock);
    watched.Clear();
    plans.Clear();
    targetPoints.Clear();
    targetMemo.Clear();
    shooterMemo=ShooterMemo{};
    memoClock.Reset();   // epochs only grow: no cleared memo's key comes back
    planLog=planlog::Gate{};
    rayMeetsObjects=false;
    feedbackFrame=feedbackMs=0;
    primedEpoch=0;primedMs=0;
}

namespace {
void PrimeOne(const void* target,ULONGLONG epoch) noexcept {
    __try { TargetThisFrame(target,epoch); } __except(EXCEPTION_EXECUTE_HANDLER){}
}
}  // namespace
void WastedFirePrime(const void* const* targets,int count) noexcept {
    primedEpoch=memoClock.Epoch(GameFrame(),WallMs());
    primedMs=FeedbackMs();
    try { targetMemo.Reserve(static_cast<std::size_t>(count>0 ? count : 0)+targetMemo.Size()); } catch(const std::bad_alloc&) {}
    for(int i=0;i<count;++i)if(targets[i])PrimeOne(targets[i],primedEpoch);
    peekVersion.fetch_add(1,std::memory_order_relaxed);
}
namespace {
// Feedback at the frame's clock (FeedbackMs, read by the prime).
int PeekFeedback(const void* shooter,const void* target) noexcept {
    if(primedMs>=latestHoldMirror.load(std::memory_order_relaxed))return 0;
    AcquireSRWLockShared(&lock);
    const bool wasted=wastedfire::Wasted(book,shooter,target,primedMs);
    ReleaseSRWLockShared(&lock);
    return wasted ? 1 : 0;
}
// The pair's last plan for a round of `speed` / `gravity` made on the game thread (PlanFor), while it holds at the
// prime's clock (kPlanMs), from wherever it was made: a step late at most (PlanFor itself makes a new one only once the
// eye has moved). Null: none.
const Plan* PeekPlan(const void* shooter,const void* target,float speed,float gravity) noexcept {
    const Plan* p=plans.Find(PlanKey{shooter,target,speed,gravity});
    return p && p->used && primedMs>=p->at && primedMs-p->at<kPlanMs ? p : nullptr;
}
}  // namespace
FirePeek WastedFirePeekFor(const void* shooter,const void* target,float speed,float gravity) noexcept {
    FirePeek r{0,0,false,{}};
    if(!target || !shooter)return r;   // VerdictOf's fire, and Feedback has no shooter's hits to hold
    const TargetMemo* const found=targetMemo.Find(target,primedEpoch);
    if(!found){r.wasted=r.hold=-1;return r;}
    const TargetMemo& m=*found;
    if(m.readable && m.kind!=Kind::none && m.kind!=Kind::yes) {   // its plan: the game thread's last one (PlanFor)
        const Plan* w=PeekPlan(shooter,target,0.0f,0.0f);
        const Plan* h=speed==0.0f && gravity==0.0f ? w : PeekPlan(shooter,target,speed,gravity);
        const int fed=w || h ? PeekFeedback(shooter,target) : 0;
        r.wasted=!w ? -1 : w->verdict==hitpredict::Verdict::skip ? 1 : fed;
        r.hold=!h ? -1 : h->verdict!=hitpredict::Verdict::fire ? 1 : fed;
        if(h && h->aimSet){r.aimSet=true;std::memcpy(r.aim,h->aim,12);}
        return r;
    }
    if(m.readable && m.verdict==hitpredict::Verdict::skip){r.wasted=r.hold=1;return r;}
    r.wasted=r.hold=PeekFeedback(shooter,target);
    return r;
}
bool WastedFirePrimed() noexcept {
    return primedEpoch!=0 && primedEpoch==memoClock.Epoch(GameFrame(),WallMs());
}
int WastedFirePeek(const void* shooter,const void* target) noexcept {
    return WastedFirePeekFor(shooter,target,0.0f,0.0f).wasted;
}
std::uint64_t WastedFireVersion() noexcept { return peekVersion.load(std::memory_order_relaxed); }
}  // namespace crew
