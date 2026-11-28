// The CarBase vehicles' AI target: a tactical pick (src/tactical_target.h; the user, 2026-11-29,
// docs/feedback-1129-tactical-target.md), in place of the stock's nearest enemy.
//
// The stock (docs/ground-ai-re.md): object update 0x54BE40 asks the vehicle's slot 14 for a target every +0x514 frames
// and stores it at +0x518, where the AI action 0x661440 aims and fires on it (0x65F6F0: only within the weapon's own
// reach +0x224 and its aim tolerance +0x2600, and never when the wanted angle had to be clamped to an axis' stop).
// CarBase's slot 14 0x630890 takes the single nearest enemy (0x54C4B0: the team walk 0x5E0F20 with no range limit, its
// distance times the enemy's +0x47C when the vehicle's +0x4A0 is set) and, with +0xE04 set (CarBase's constructor
// 0x629450 sets it, 0x6295E7), keeps it only when 0x62DE60 passes: one of its weapons reaches it (speed x alive), the
// round's arc can meet it and the map ray to it is clear; otherwise no target at all. Two faults came of it:
//  - a nearest enemy behind a building or a hill: no target while others stood in reach (2026-10-28, #29: the PzH 2000
//    without a target for a minute, then firing only at 29-99 m);
//  - a nearest enemy the gun cannot be laid on: 0x62DE60 never looks at the stops, so an ant under the depression stop
//    or through the hull inside the barrel's length (the line from the muzzle pointing back over the turret) stayed the
//    target, the seat aim slewed after it and vetoed every shot (the players, 2026-11-28: 「原版载具NPC被近身就疯狂转火
//    一枪不开了」「原版敌人贴脸穿模到炮管后面，载具就不攻击了」).
// The hook makes the whole pick, with the same walk and the same 0x62DE60:
//  - each of the nearest kMaxEnemies (the stock's score) is put to the seat 0 guns' mounts (tactic::GunReach: the pitch
//    stops, the barrel) and, for a gun whose rounds hurt friends, to the friends near where it lands (BlastAmongFriends);
//    one no gun can take is out, and a close one (tactic::kHelpNear) out by the mounts is called for help
//    (tactical.h RaiseHelp: the soldiers, the gunner seats and the other vehicles take it first);
//  - the rest are ranked by tactic::Score (distance over its kind's threat, its bites, a help call; plus the turn) and
//    put to 0x62DE60 best first, kTries of them; the held one is kept a while (tactic::KeepHeld).
// The reach, the arc and the ray stay the stock's; nothing here decides a range of its own.
#include "edf_layout.h"
#include "config.h"
#include "layout.h"
#include "plugin_log.h"
#include "memory.h"
#include "scene.h"
#include "tactical.h"
#include "edf/weapon.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

namespace crew {
namespace {
constexpr std::size_t kSlotSearch=14;
constexpr unsigned kSearch=0x630890,kInReach=0x62DE60,kVisitEnemies=0x5E0F20,kTeams=0x20B2978;
constexpr unsigned char kSearchSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xF9,0xE8,0x0E,0xBC};
constexpr unsigned char kInReachSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
constexpr unsigned char kVisitSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x56,0x57,0x41,0x55,0x41,0x56};
// Every class whose slot 14 is 0x630890 and whose AI action (slot 72) is CarBase's 0x661440 (scanned off .rdata:
// 402, 403, 404, 503, 505, 507, 510, 511, 601, 603, 607, 60X, Car and the bases).
constexpr unsigned kVtables[]={0x17D8B50,0x17D8FA0,0x17D9458,0x17DA508,0x17DADB0,0x17DB590,0x17DB9D8,0x17DBDF8,0x17DC250,
                               0x17DC620,0x17DCAB0,0x17DCFB8,0x17DFDC8,0x17E01B0,0x17E0A80,0x17E1828};
constexpr int kVt=static_cast<int>(sizeof(kVtables)/sizeof(kVtables[0]));
constexpr std::size_t kCheckReach=0xE04,kWeighted=0x4A0;
constexpr std::size_t kObjPos=0x90,kObjState=0x39C,kObjWeight=0x47C,kObjBones=0x368,kObjBoneCount=0x378,kObjKind=0x08;
constexpr int kMaxEnemies=128;   // enemies a walk keeps (the nearest by score; more than any map holds near a vehicle)
constexpr int kTries=8;          // the best ranked put to the stock check (each casts its rays)
constexpr int kMostGuns=8;       // seat 0's weapons judged (a seat holds at most 16; the stock lays its first)
constexpr std::uint64_t kMostMuzzles=16;

using SearchFn=void*(__fastcall*)(void*);
using InReachFn=bool(__fastcall*)(void*,const float*);
SearchFn nextSearch[kVt]{};
bool ready=false;

struct Candidate { const unsigned char* obj; float score; };
struct Walk { const void* const* vtable; const unsigned char* self; float from[3]; bool weighted; int n; Candidate c[kMaxEnemies]; };
using VisitFn=void(__fastcall*)(void*,std::int32_t,Walk*);

// The stock walk's per-object step (0x54A3B0): an active enemy (+0x39C none but bit 1), its score its distance from
// the vehicle, times its weight when the vehicle weighs them. (The stock also divides the score of the object its
// +0x548 handle resolves to by +0x538, a held target's bonus, through 0x30C0F0; the hold here is tactic::KeepHeld.)
void Consider(Walk& w,const unsigned char* o) noexcept {
    if(!o || o==w.self || !Readable(o,kObjWeight+4) || (At<std::uint32_t>(o,kObjState)&~2u))return;
    const float* p=reinterpret_cast<const float*>(o+kObjPos);
    const float d[3]={p[0]-w.from[0],p[1]-w.from[1],p[2]-w.from[2]};
    float score=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    if(w.weighted)score*=At<float>(o,kObjWeight);
    if(!std::isfinite(score))return;
    if(w.n<kMaxEnemies){w.c[w.n++]={o,score};return;}
    Candidate* worst=std::max_element(w.c,w.c+w.n,[](const Candidate& a,const Candidate& b){return a.score<b.score;});
    if(score<worst->score)*worst={o,score};
}
void __fastcall WalkNone(Walk*) noexcept {}
void __fastcall WalkStep(Walk* w,const unsigned char* object) noexcept {
    __try { Consider(*w,object); } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
const void* const kWalkVtable[]={reinterpret_cast<const void*>(&WalkNone),reinterpret_cast<const void*>(&WalkStep)};

// Where the stock check aims at `o` (0x6308B3): its first bone's position when it has bones, else its own.
const float* LockPoint(const unsigned char* o) noexcept {
    if(At<std::uint64_t>(o,kObjBoneCount)==0)return reinterpret_cast<const float*>(o+kObjPos);
    const auto bones=At<const unsigned char* const*>(o,kObjBones);
    if(!Readable(bones,8) || !Readable(bones[0],0x20))return nullptr;
    return reinterpret_cast<const float*>(bones[0]+0x10);
}

// --- A seat's guns, as the seat aim lays them ---
// Each weapon of the seat (seat 0 the one the stock AI aims, 0x661440 -> 0x65F6F0 with 0; a gunner's its own index): its muzzles' mean and direction
// (edf::MeanMuzzle, as the shot leaves), its pivot (the weapon's own matrix, weapon+0x150: row 3 its origin), its round
// (speed m/frame +0x894, drop from AmmoGravityFactor +0x8E0 and the world's gravity along the vehicle's down). The mount:
// the seat's pitch axis' stops (negative up) and the barrel, the pivot to the muzzle across the vehicle's ground.
struct Gun { const unsigned char* w;float muzzle[3],dir[3],pivot[3];double speed,drop;tactic::Mount mount; };
struct Guns { int n;Gun g[kMostGuns];float right[3],up[3],ahead[3]; };
inline float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }

void ReadGuns(const unsigned char* v,unsigned index,Guns& out) noexcept {
    out.n=0;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    std::memcpy(out.right,m,12);std::memcpy(out.up,m+4,12);std::memcpy(out.ahead,m+8,12);
    if(index>=SeatCount(v))return;
    const unsigned char* const seat=SeatAt(const_cast<unsigned char*>(v),index);
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(!count || count>16 || !Readable(holders,count*8))return;
    const unsigned char* const pitch=seat+kSeatAim+kAimAxes+kAxisStride;
    const float lo=At<float>(pitch,kAxisMin),hi=At<float>(pitch,kAxisMax);
    const bool known=std::isfinite(lo) && std::isfinite(hi) && hi>lo;
    float g[3]={0.0f,-9.8f,0.0f};
    const bool gravity=edf::WorldGravity(image,g);
    for(std::uint64_t k=0;k<count && out.n<kMostGuns;++k) {
        if(!Readable(holders[k],kHolderWeapon+8))continue;
        const auto w=At<const unsigned char*>(holders[k],kHolderWeapon);
        if(!Readable(w,edf::kWeaponAmmoGravity+4) || !Readable(w+edf::kWeaponMatrix,0x40))continue;
        Gun& gun=out.g[out.n];
        if(!edf::MeanMuzzle(w,kMostMuzzles,gun.muzzle,gun.dir))continue;
        gun.w=w;
        gun.speed=At<float>(w,edf::kWeaponAmmoSpeed);
        const float factor=At<float>(w,edf::kWeaponAmmoGravity);
        gun.drop=gravity && std::isfinite(factor) ? factor*-Dot(g,out.up)/3600.0 : 0.0;
        if(!std::isfinite(gun.speed) || !std::isfinite(gun.drop))continue;
        std::memcpy(gun.pivot,w+edf::kWeaponMatrix+0x30,12);
        const float d[3]={gun.muzzle[0]-gun.pivot[0],gun.muzzle[1]-gun.pivot[1],gun.muzzle[2]-gun.pivot[2]};
        const float across=Dot(d,out.right),ahead=Dot(d,out.ahead);
        float barrel=std::sqrt(across*across+ahead*ahead);
        if(!std::isfinite(barrel) || barrel>20.0f)barrel=0.0f;   // an unreadable / wrong pivot: the barrel not judged
        gun.mount=tactic::Mount{-hi,-lo,known,barrel};
        ++out.n;
    }
}

// What seat 0's guns make of a point `p` of `enemy`: the turn (rad) of the gun nearest to laid among those that can take
// it (none: false), and whether every gun was kept off it by its mount (not by friends): a help call's case.
struct Verdict { bool ok;bool mountBlocked;float turn; };
Verdict Judge(const unsigned char* v,const Guns& guns,const float* p) noexcept {
    if(guns.n==0)return Verdict{true,false,0.0f};   // no gun read: the stock check alone, as before
    Verdict out{false,true,1e30f};
    const std::int32_t team=At<std::int32_t>(v,kTeam);
    for(int i=0;i<guns.n;++i) {
        const Gun& g=guns.g[i];
        const float d[3]={p[0]-g.muzzle[0],p[1]-g.muzzle[1],p[2]-g.muzzle[2]};
        const float across=Dot(d,guns.right),up=Dot(d,guns.up),ahead=Dot(d,guns.ahead);
        const float flat=std::sqrt(across*across+ahead*ahead);
        // The point's distance from the pivot across the ground: within the barrel's length the gun cannot be laid on it.
        const float q[3]={p[0]-g.pivot[0],p[1]-g.pivot[1],p[2]-g.pivot[2]};
        const float qa=Dot(q,guns.right),qb=Dot(q,guns.ahead);
        const float fromPivot=std::sqrt(qa*qa+qb*qb);
        float elevation=tactic::LineElevation(up,flat),frames=0.0f;
        if(g.speed>0.0 && !edf::BallisticArc(flat,up,g.speed,g.drop,false,elevation,frames))
            elevation=tactic::LineElevation(up,flat);   // out of the low arc's reach: the stock check says so
        if(tactic::GunReach(g.mount,elevation,fromPivot)!=tactic::Reach::ok)continue;
        out.mountBlocked=false;
        if(tactical::BlastAmongFriendsAt(v,team,g.w,p))continue;
        const float len=std::sqrt(Dot(d,d));
        const float c=len>0.01f ? Dot(d,g.dir)/len : 1.0f;
        const float turn=std::acos(c<-1.0f ? -1.0f : c>1.0f ? 1.0f : c);
        out.ok=true;
        if(turn<out.turn)out.turn=turn;
    }
    return out;
}

// --- The held target of each vehicle ---
constexpr int kHolds=64;
struct HoldSlot { const void* v;tactic::Held held;std::uint64_t seen; };
HoldSlot holds[kHolds]{};
// More vehicles than slots: the one searched longest ago gives its slot up (it only holds a while less). The pointers
// are only compared, never followed: a held object is kept only when this walk found it again, so a slot left over
// from a vehicle (or a mission) gone needs no reset.
HoldSlot& HoldOf(const void* v,std::uint64_t now) noexcept {
    HoldSlot* spare=nullptr;
    for(HoldSlot& h:holds) {
        if(h.v==v)return h;
        if(!spare || (spare->v && (!h.v || h.seen<spare->seen)))spare=&h;
    }
    *spare=HoldSlot{v,tactic::Held{nullptr,0},now};
    return *spare;
}

struct Ranked { const unsigned char* obj;float score;float at[4]; };

void* TacticalPick(unsigned char* v) noexcept {
    const auto teams=At<void*>(image,kTeams);
    if(!teams)return nullptr;
    Walk w;   // about 2 KB on this hook's own frame (c[] is filled up to n, never read past it)
    w.vtable=kWalkVtable;w.self=v;std::memcpy(w.from,v+kObjPos,12);w.weighted=v[kWeighted]!=0;w.n=0;
    reinterpret_cast<VisitFn>(image+kVisitEnemies)(teams,At<std::int32_t>(v,kTeam),&w);
    const std::uint64_t now=GameMs();
    Guns guns;ReadGuns(v,0,guns);
    HoldSlot& hold=HoldOf(v,now);hold.seen=now;
    Ranked r[kMaxEnemies];int n=0;
    int heldAt=-1;
    for(int i=0;i<w.n;++i) {
        const unsigned char* const o=w.c[i].obj;
        const float* p=LockPoint(o);
        if(!p || !std::isfinite(p[0]+p[1]+p[2]))continue;
        const Verdict verdict=Judge(v,guns,p);
        if(!verdict.ok) {
            const float* q=reinterpret_cast<const float*>(o+kObjPos);
            const float d[3]={q[0]-w.from[0],q[1]-w.from[1],q[2]-w.from[2]};
            if(verdict.mountBlocked && std::sqrt(Dot(d,d))<=tactic::kHelpNear)tactical::RaiseHelp(o,v,p,now);
            continue;
        }
        const tactic::Threat t=tactical::ThreatOf(o,At<const void*>(o,kObjKind),v,now);
        Ranked& e=r[n];
        e.obj=o;e.score=tactic::Score(w.c[i].score,t,verdict.turn);std::memcpy(e.at,p,12);e.at[3]=0.0f;
        if(o==hold.held.object)heldAt=n;
        ++n;
    }
    const auto inReach=reinterpret_cast<InReachFn>(image+kInReach);
    const bool heldValid=heldAt>=0 && inReach(v,r[heldAt].at);
    const float heldScore=heldValid ? r[heldAt].score : 1e30f;
    const int tries=n<kTries ? n : kTries;
    std::partial_sort(r,r+tries,r+n,[](const Ranked& a,const Ranked& b){return a.score<b.score;});
    // The best the stock check passes, among those ranked over the held one (the rest cannot take it from it).
    const unsigned char* best=nullptr;float bestScore=1e30f;
    for(int i=0;i<tries;++i) {
        if(r[i].obj==hold.held.object)continue;   // judged above
        if(heldValid && r[i].score>=heldScore)break;
        if(inReach(v,r[i].at)){best=r[i].obj;bestScore=r[i].score;break;}
    }
    if(tactic::KeepHeld(hold.held,heldValid,heldScore,bestScore,now))return const_cast<void*>(hold.held.object);
    if(!best && heldValid)return const_cast<void*>(hold.held.object);
    hold.held=tactic::Held{best,now};
    return const_cast<unsigned char*>(best);
}

}  // namespace

// A gunner seat's say on a point (npcai.cpp NpcGunnersInput, the same rule as seat 0's here).
tactical::GunLay SeatLays(const unsigned char* v,unsigned seat,const float* p) noexcept {
    __try {
        Guns guns;ReadGuns(v,seat,guns);
        const Verdict verdict=Judge(v,guns,p);
        return verdict.ok ? tactical::GunLay::ok : verdict.mountBlocked ? tactical::GunLay::mounts : tactical::GunLay::friends;
    } __except(EXCEPTION_EXECUTE_HANDLER){return tactical::GunLay::ok;}
}

namespace {
template<int I> void* __fastcall SearchHook(void* vehicle) {
    auto* const v=static_cast<unsigned char*>(vehicle);
    // Without +0xE04 the stock checks nothing (every CarBase has it: 0x6295E7); the switch off: the stock's own.
    if(!Cfg().enabled || !v[kCheckReach])return nextSearch[I](vehicle);
    __try {
        return TacticalPick(v);
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}
template<int... I> constexpr auto Hooks(std::integer_sequence<int,I...>) {
    return std::array<void*,sizeof...(I)>{reinterpret_cast<void*>(&SearchHook<I>)...};
}
const auto kHooks=Hooks(std::make_integer_sequence<int,kVt>{});
}  // namespace

bool InstallVehicleTargetSearch() noexcept {
    if(ready)return true;
    bool matches=false;
    __try {
        matches=edf::Matches(image,kSearch,kSearchSig,sizeof(kSearchSig)) &&
                edf::Matches(image,kInReach,kInReachSig,sizeof(kInReachSig)) &&
                edf::Matches(image,kVisitEnemies,kVisitSig,sizeof(kVisitSig));
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    if(!matches){Log("VEHTARGET off: the stock target search / reach check / enemy walk differ");return false;}
    int hooked=0;
    for(int i=0;i<kVt;++i) {
        auto slot=reinterpret_cast<void**>(image+kVtables[i])+kSlotSearch;
        if(edf::ChainVtableSlot(slot,kHooks[i],reinterpret_cast<void**>(&nextSearch[i])))++hooked;
    }
    ready=hooked>0;
    Log("VEHTARGET CarBase target search hooked %d/%d: the tactical pick (gun stops and barrel, threat, hold, help)",hooked,kVt);
    return ready;
}
}  // namespace crew
