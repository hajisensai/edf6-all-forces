// NPC jets' fighting (jet.cpp): the target a jet picks, its guns' and missiles' attack runs (Strike, Chase,
// Missile) and the fire gate every weapon of a jet goes through (WeaponsFree).
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "jet_internal.h"
#include "rounds.h"
#include "edf/enemy_points.h"
#include "lockon.h"
#include "salvo_volley.h"
#include "config.h"
#include "plugin_log.h"
#include "mapbounds.h"
#include "damagestats.h"
#include "edf/step_objects.h"
#include <unordered_map>

namespace crew {
namespace jet {
namespace {
constexpr std::size_t kSeatWeapons=0xC8,kSeatWeaponCount=0xD8,kHolderWeapon=0x10;
constexpr std::size_t kWeaponLockon=0x6B0,kWeaponSpeed=0x894,kWeaponAlive=0x898,kWeaponGravity=0x8E0,kWeaponAmmo=0xBE8;
constexpr std::int32_t kHoming=1;
// The homing weapon's lock-on (Weapon_VehicleShoot: its lock tick 0x6963A0 runs for AI riders too; the
// test 0x22DF30 wants the target within LockonRange and LockonAngle of the arms bone); unlocked, its rounds fly
// straight on (MissileBullet01 mode 1 steers only at a target the lock list gave it). The jets' missile
// (pylib/vcobjects.py STORES) sets its own range, cone and lock time; a jet fires it within that
// range (MissileReach) only once the game has a target in its lock list (kWeaponLocked), which it keeps
// HoldTime (600 frames) nose or not. (Until 2026-10-04 the plugin raised the stock 500 m lock at run time to
// each role's missileRange: the weapon's own settings said one thing and the jets did another.)
constexpr std::size_t kWeaponLockRange=0x6D0,kWeaponLocked=0xC68,kWeaponInterval=0x36C;   // FireInterval, frames
constexpr std::size_t kWeaponBlast=0x830+0x80;   // AmmoExplosion (InitParam +0x80; core +0xA20 = 0x9A0 + 0x80)
// The guns are seat weapons 0 and 1 (what 0x2020 fires, testrange/gen.py); after the missile gen.py puts
// the 506's fuel tank (v_fuel01, its "ammo" ~1e6 burnt by the throttle), which is no gun.
constexpr std::uint64_t kGunWeapons=2;
// Strike: approach at alt; from diveStart out with the target within kDiveCone of the nose, dive onto the
// gun's lead point (alt over diveStart: ~15-20 deg), guns from gunOpen in to gunClose; pull out under
// pullAlt over the target or gunClose from it, climb back, fly on extendOut and turn in.
// kDiveCone: the heading off the target it may roll in with (11 deg). At 30 deg (until 2026-10-05) jets of a flight
// arriving together rolled in from 350-550 m with the nose 15-30 deg off and pulled out before it came on: only the
// one lined up from 700 m fired. Not lined up, it turns on toward the target, or flies out and comes round.
constexpr float kDiveCone=0.19f;
// kDiveSlope: the steepest it rolls in at straight from its arrival (Entering), height over its target per metre of its
// window out (22 deg; the kinds' alt over diveStart is 13-18 deg). Steeper it cannot bring its nose down onto the point before it is past it: the Arsenal Bird's M101s, let go
// at its 300 m and coming straight on at that height (Entering), dived from some 280 m over at 300-500 m out, 35-45 deg,
// and in 2390 gun gates their noses were 36-120 deg off (the game log read 2026-11-30): 13 bursts, no missile. Too high for its window it
// comes down to its kind's height first (Approach). Only the arrival: a dive after a pass rolls in as ever (a slope on
// every dive left jet_strike_room's runs one pass each, never coming round again).
constexpr float kDiveSlope=0.4f;
constexpr float kGunCone=0.035f,kHitRadius=4.0f;   // rad (2 deg), or what puts kHitRadius on the target
// The guns fire only flying where the nose points (cos 10 deg off): never flank first. And never with the
// player along the rounds' path, or a wingman when its rounds cannot pass through (FriendInLine); other
// friends are hit as the stock game hits them.
constexpr float kBombSafe=100.0f;
constexpr float kGunSlip=0.985f;
// Missiles (Missile, Fire): fired with the nose within kMissileCone of the target (its lock point, not
// the guns' lead) for kLockMs (the weapon's LockonTime, 30 frames, and a margin), from kMissileMin out to
// the role's missileRange; kSalvoMs later (a salvo is 4 rounds 10 frames apart) it cranks kCrankAngle off
// the line for kCrankMs, and closer than kStandoffIn of its range it turns away (kTurnAwayAngle) the same.
// (Until 2026-10-03 the fighter fired only inside 500 m, the nose on the guns' lead point, while flying a
// gun pass at the target: the missiles went at 430 m and it closed in to 120 m all the same.)
constexpr float kMissileCone=0.15f,kMissileMin=150.0f,kStandoffIn=0.45f,kCrankAngle=1.2f,kTurnAwayAngle=2.6f;
// A crossing fighter at 200 m/s needs ~12 degrees of gun lead at 960 m/s.
// Stay inside even the long AAM's 0.30 rad cone while tracking that lead.
constexpr float kAirCone=0.26f;
// kLockMs: the nose held on the target this long before a missile goes (the user, 2026-10-05: the lock should take
// longer; it was 0.7 s): the player hears the lock warning (playerjet.cpp ThreatTone) that long first.
constexpr ULONGLONG kMissileMs=2500,kLockMs=2500,kSalvoMs=900,kCrankMs=4500,kPullMs=7000,kExtendMs=12000;
// Missiles with no lock: once the game has had nothing in the missile's lock list for kNoLockMs while
// the jet stood off, it goes in with the guns for kGunSpellMs, then tries the missiles again.
constexpr ULONGLONG kNoLockMs=10000,kGunSpellMs=15000;
// Fighter: lead pursuit at the target's speed plus chaseOver; closer than overrun it breaks off
// (extends kRunOutMs) so it does not ram or sit on its tail. With the lead more than kCornerFrom off the nose it
// turns at its corner speed (kCornerShare of the way from minSpeed to attack): the same g turns it faster and
// tighter there (a fighter at 235 m/s pulls 5 g on a 1150 m circle, 12 deg/s; two of them circled each other
// with the lead 52 deg off the nose, 2 gun bursts in 409 looks, 2026-10-05).
constexpr ULONGLONG kRunOutMs=3000;
constexpr float kCornerFrom=0.35f,kCornerShare=0.45f;
// A flyer: its root (object+kPosition: a walker's feet, however tall it is) more than kFlyerClear over the
// ground found by a ray from kFlyerProbe over it. (By its lock point the queen ant, whose lock points
// are high on its body, flew: fighters made gun passes at it, back and forth over it, 2026-10-03.)
constexpr float kFlyerClear=15.0f,kFlyerProbe=30.0f;
// The ray looks this far down for the ground under a target: past the game's 1200 m ceiling (CeilingY), so a flyer high
// up has the ground under it found too. 400 m until 2026-10-10: a flyer higher than that had no ground under it, which
// made it a flyer all the same.
constexpr float kFlyerDepth=2000.0f;
constexpr ULONGLONG kFlyerMemoMs=500;
// The current target counts as kKeepScale of its distance less kKeepTarget: another must be much nearer
// to take its place (a fighter switched every 11 s among 32 in one fight, turning hard each time).
constexpr float kKeepScale=0.6f,kKeepTarget=100.0f;
// A dogfight (Attack) once begun goes on out to this many times the guns' reach.
constexpr float kDogfightKeep=1.5f;
// The target: as the role prefers (Kind::prefer), nearest to the jet among those within `range` of
// `anchor`, the current one counting nearer (kKeepScale, kKeepTarget).
constexpr float kSweepLocked=1e6f;   // m: an air sweep's locked enemy before the rest (VisitTarget)
constexpr float kOtherRoleCost=2000.f;
template<unsigned Bits>
inline unsigned PilotBucket(const void* ptr) noexcept {
    return static_cast<unsigned>((reinterpret_cast<std::uintptr_t>(ptr)*0x9E3779B97F4A7C15ull)>>(64-Bits));
}

// Index only this pass's flight claims. A hash collision costs another
// exact comparison. Links use one-based indices so only heads need clearing.
class ClaimList {
    static_assert(kMaxJets<=255);
    const void* item[kMaxJets];
    unsigned char link[kMaxJets];
    static constexpr unsigned kBits=6;
    unsigned char heads[1u<<kBits];
    int count;
public:
    ClaimList() noexcept:heads{},count(0){}
    void Add(const void* object) noexcept {
        auto& head=heads[PilotBucket<kBits>(object)];
        item[count]=object;link[count]=head;
        head=static_cast<unsigned char>(++count);
    }
    int Count(const void* object) const noexcept {
        int mates=0;
        for(int i=heads[PilotBucket<kBits>(object)];i;i=link[i-1])mates+=item[i-1]==object;
        return mates;
    }
};
struct Pick { Jet* j; const float* pos; const float* anchor; float range; ULONGLONG ms; bool charges;
             const void* best; float score,aim[3]; bool flyer,focus,focusSeen;
             ClaimList claims; airbound::Box box{},held{};   // its flight-mates' targets (flight_spread.h Claims)
             const Arms* sweepArms=nullptr;   // an air sweep's stores (Arms::sweepLock), else null
             bool sweep=false; Prefer prefer=Prefer::any;
             bool inRangeLock=false; };   // the best accepted candidate has a lock inside the launch window

// Native locks can outlive a pass. Only these distances can produce a
// release, even if a store retains a lock closer in or farther out.
bool InMissileWindow(const Kind& kind,float lockRange,float distance) noexcept {
    return distance>kMissileMin && distance<kind.missileRange && distance<lockRange;
}

// Whether `object` (lock point `p`) flies: its root more than kFlyerClear over the ground, or no ground
// under it (see kFlyerProbe); one ray per object per kFlyerMemoMs, shared by every jet.
// A set of four slots thrashed on repeated sweeps of the same formation.
// Keep every observed identity through the entire sampling interval. No
// retained game pointer is dereferenced: the lock list gives the live entry.
struct FlyerMemo { const void* control; ULONGLONG at; bool flyer; };
std::unordered_map<const void*,FlyerMemo> flyerMemo;
// Every pilot considers much the same roster. Keep one direct index
// into the existing 500 ms memo. Pruning, replacement and world resets
// still use that memo; a collision only costs the original lookup.
// Unordered map nodes stay put when buckets grow. Clear every slot
// before either erasure site so no entry can outlive its backing node.
struct FlyerSlot { const void* object; const FlyerMemo* entry; };
constexpr unsigned kFlyerBits=10;
FlyerSlot recentFlyers[1u<<kFlyerBits]{};
ULONGLONG nextPrune=0;
const FlyerMemo& Probe(const void* object,const float* p,ULONGLONG ms) noexcept {
    if(ms>=nextPrune) {
        std::memset(recentFlyers,0,sizeof recentFlyers);
        for(auto it=flyerMemo.begin();it!=flyerMemo.end();)
            if(ms-it->second.at>4*kFlyerMemoMs)it=flyerMemo.erase(it);
            else ++it;
        nextPrune=ms+2*kFlyerMemoMs;
    }
    const auto control=At<const void*>(object,kSelfCtrl);
    auto& slot=recentFlyers[PilotBucket<kFlyerBits>(object)];
    if(slot.object==object) {
        const auto& recent=*slot.entry;
        if(recent.control==control && ms-recent.at<kFlyerMemoMs)return recent;
    }
    auto [it,inserted]=flyerMemo.try_emplace(object);
    auto& m=it->second;
    slot={object,&m};
    const bool first=inserted || m.control!=control;
    if(!first && ms-m.at<kFlyerMemoMs)return m;
    const auto o=static_cast<const unsigned char*>(object);
    const float* root=stepobj::Reads(o,kPosition+12) ? reinterpret_cast<const float*>(o+kPosition) : p;
    const float off[3]={root[0]-p[0],root[1]-p[1],root[2]-p[2]};
    if(!std::isfinite(Dot(off,off)) || Dot(off,off)>300.0f*300.0f)root=p;   // not where its lock point is
    const float top[3]={root[0],root[1]+kFlyerProbe,root[2]},bottom[3]={root[0],root[1]-kFlyerDepth,root[2]};
    float hit[3];
    const bool ground=MapFixedRay(top,bottom,hit)>=0.0f;
    m={control,ms,!ground || root[1]-hit[1]>kFlyerClear};
    if(first && Cfg().debug)Log("JET target %p: root y=%.0f, lock point y=%.0f, ground %s: %s",object,root[1],p[1],
                              ground ? "under it" : "none seen",m.flyer ? "flies" : "on the ground");
    return m;
}

bool Flies(const void* object,const float* p,ULONGLONG ms) noexcept { return Probe(object,p,ms).flyer; }

// Whether jet `j` sends charge drones at its targets: a charge drone itself, or a carrier launching them (LaunchOne:
// jet_internal.h CarrierDrone). They fly at the target and have to touch it: one out of their range is let go.
bool Charges(const Jet& j) noexcept {
    const Kind& k=KindOf(j);
    return k.weapon==Weapon::charge ||
        (k.weapon==Weapon::drones && KindOf(Row(CarrierDrone(j.carrier.drones,j.carrier.gunDrone)).role).weapon==Weapon::charge);
}

void VisitTarget(void* ctx,const void* object,const float* p) noexcept {
    auto& k=*static_cast<Pick*>(ctx);
    // The map's focus order (Jet::focus): this one, before any other and past its order's range; out past the play
    // area's walls (where no jet goes) it waits for it, the others fought meanwhile.
    if(k.j->focus.Is(object)) {
        k.focusSeen=true;
        if(!airbound::Inside(k.box,p))return;
        k.focus=true;k.best=object;k.score=-1e30f;std::memcpy(k.aim,p,12);k.flyer=Flies(object,p,k.ms);
        return;
    }
    if(k.focus || !airbound::Inside(k.held,p))return;
    if(k.j->spentStores && k.j->sortie.pass==SortiePass::none)return;
    const float d[3]={p[0]-k.anchor[0],p[1]-k.anchor[1],p[2]-k.anchor[2]};
    // An air sweep (jet_sortie.cpp airSweep) takes the flyers about its mark alone (sortie_plan.h SweepTakes), the one it
    // fights as well: it never chases one out of there, never goes for the ground.
    const Sortie& run=k.j->sortie;
    const bool sweep=k.sweep;
    if(sweep && !sortie::SweepWithin(run.mark,p))return;
    // A map order bounds the current target too; an uncommanded jet keeps its ordinary pursuit, but a charge drone (or its
    // carrier) is bound by its range always: it does not chase one it cannot catch out of it.
    if(!sweep && (object!=k.j->t.target || k.j->cmd.order!=Order::none || k.charges) && Dot(d,d)>k.range*k.range)return;
    const float f[3]={p[0]-k.pos[0],p[1]-k.pos[1],p[2]-k.pos[2]};
    const float distance=Len(f);
    float score=distance;
    if(object==k.j->t.target)score=score*kKeepScale-kKeepTarget;
    // An attack run at a ground target (Strike: its dive, pull and extend round to come at it again) is that target's to the
    // end: another nearer once it pulled out and flew out (the extend's 700 m) began the M101s' approach over and over, a
    // new one every few seconds, never a dive (the game log read 2026-11-30).
    if(object==k.j->t.target && !k.j->t.flyer && (k.j->mode==Mode::dive || k.j->mode==Mode::pull || k.j->mode==Mode::extend))
        score=-1e29f;
    const Prefer prefer=k.prefer;
    // #132: a held lock still earns its pursuit preference, but cannot
    // outrank a second lock inside Fire's strict distance limits. Check
    // all matching stores: a longer-range one can cover the shorter's edge.
    bool inRangeLock=false;
    if(k.sweepArms) {
        bool tracking=false;
        for(int i=0;i<k.sweepArms->storeCount;++i) {
            if(k.sweepArms->sweepLock[i]!=object)continue;
            const float reach=k.sweepArms->stores[i].lockRange;
            if(distance<=reach)tracking=true;
            if(InMissileWindow(KindOf(*k.j),reach,distance)){inRangeLock=true;break;}
        }
        if(tracking)score-=kSweepLocked;
        if(k.inRangeLock && !inRangeLock)return;
    }
    const bool comparable=k.best && k.inRangeLock==inRangeLock;
    // Claims, role mismatch and a previous strike can only add cost.
    // Prune before a terrain ray or a scan of the flight's claim list.
    if(comparable && score>=k.score)return;
    const bool flyer=Flies(object,p,k.ms);
    if(sweep && !sortie::SweepTakes(run.mark,p,flyer))return;
    const bool mismatch=prefer!=Prefer::any && flyer!=(prefer==Prefer::air);
    // A gunless jet cannot hit the other class. For the rest its penalty
    // alone can rule out a point. Winners still add all terms in the original
    // floating-point order (previous strike, claims, mismatch).
    if(mismatch && ((k.j->gunless && run.pass==SortiePass::none) || (comparable && score+kOtherRoleCost>=k.score)))return;
    if(run.struckCount && SortieStruck(*k.j,object))score+=4000.0f;
    // One a flight-mate is on counts farther (flight_spread.h): each its own while there are others to go round.
    const int mates=k.claims.Count(object);
    score+=spread::ClaimScore(mates);
    if(mismatch)score+=kOtherRoleCost;
    // Only a candidate which can win needs a native damage-window
    // query. A fortress can contribute hundreds of lock points.
    if(comparable && score>=k.score)return;
    if(HoldFire(k.j->Vehicle(),object))return;
    k.inRangeLock=inRangeLock;
    k.best=object;k.score=score;std::memcpy(k.aim,p,12);k.flyer=flyer;
}

// Whether `at` lies inside the circle the jet turns on toward it (level, at its kind's g, at its speed):
// it cannot bring the nose onto it without flying out first.
bool InsideTurn(const Jet& j,const float* pos,const float* at) noexcept {
    const Kind& k=KindOf(j);
    const float s=Len(j.m.vel),r=s*s/(kG*std::sqrt(k.maxG*k.maxG-1.0f));
    float v[3]={j.m.vel[0],0,j.m.vel[2]};
    if(!Normalize(v))return false;
    const float to[3]={at[0]-pos[0],0,at[2]-pos[2]};
    const float side=to[0]*v[2]-to[2]*v[0]>=0.0f ? 1.0f : -1.0f;   // the target off the (v.z,-v.x) side or not
    const float c[3]={pos[0]+v[2]*side*r-at[0],0,pos[2]-v[0]*side*r-at[2]};
    return Dot(c,c)<r*r;
}

// The room out from `at` along `u` (unit, level) to the soft box's edge (0 outside it).
float RoomAlong(const airbound::Box& soft,const float* at,const float* u) noexcept {
    float t=1e9f;
    const float p[2]={at[0],at[2]},d[2]={u[0],u[2]};
    for(int i=0;i<2;++i) {
        if(d[i]>1e-4f)t=std::fmin(t,(soft.hi[i]-p[i])/d[i]);
        else if(d[i]<-1e-4f)t=std::fmin(t,(soft.lo[i]-p[i])/d[i]);
    }
    return t>0.0f ? t : 0.0f;
}

// m/s: the most a ground attack run flies at. In a play area too small for its turns at its attack speed (TightSpeed
// below attack: a stock map's ground for every wing) it flies the run at its least speed: its turn there is a quarter of
// the area's, and its run in from the turn back to the target several seconds long (at TightSpeed the run in was 3-4 s
// and the nose seldom settled within the gun's 2 deg: offline, jet_obstacle_sim --strike-room-suite). Its attack speed
// where the area holds that (the open map: as before).
constexpr float kStrikeSlow=1.0f;
float StrikeSpeed(const Kind& k) noexcept {
    return TightSpeed(k,airbound::HalfOf(PlayBox()))<k.attack ? k.minSpeed*kStrikeSlow : k.attack;
}

// Strike's way out to come round on the target `lead` again. Where the soft box holds it (the open map), as before: its
// flight path on out to extendOut (j.t.out, j.t.outRun) and round. In a box too small for that (a stock map's soft box
// is some +-960 m against a 2300 m extend) the extend ran into the soft edge, which turned it in while the extend
// steered it out again until kExtendMs ran out, pass after pass (2026-10-09 log: 481 extend lines, no gun fired); and
// flown straight out and round, the turn back puts it two turn radii beside the line through the target, so it lined up
// a few hundred metres out, too close to dive from its height (offline, jet_obstacle_sim --strike-room-suite). There it
// flies a teardrop: out to j.t.outAt, kTearSide turn radii beside the line out from the target and outRun along it, so
// the turn back from there ends on that line outRun out with its nose on the target. Of the ways out (kExtendWays, and
// both sides), the one with the longest run in (up to diveStart: it dives from there), the one nearest its way ahead.
//
// Where an extend ends is measured from where it begins. Until 2026-11-26 a teardrop ended once the jet was outRun out
// from the target along j.t.out, wherever it was across that way: Approach plans one wherever the target is inside its
// turn, often some 1000 m out already, and the way it picked (the one nearest its way ahead) it was past already, so
// the extend ended the next frame and Approach planned it again (2026-11-26 perfrun log, a fighter on the range map: 245
// approach / extend flips and "extend: teardrop" lines in a minute; offline, jet_obstacle_sim --extend-flip-suite). A
// teardrop now ends abreast of its turn point along the leg it flies to it (j.t.outLeg), the turn back from there as the
// plan has it; a straight one already past its outRun is no way out: PlanExtend returns false and Approach turns in.
constexpr float kTearSide=2.0f,kTearAlign=150.0f;   // turn radii beside; m of run in a way straight ahead is worth
constexpr int kExtendWays=16;
bool PlanExtend(Jet& j,const float* pos,const float* lead,const float* vdir) noexcept {
    const Kind& k=KindOf(j);
    const airbound::Box soft=JetSoftBox(j);
    const float r=TurnRadiusOf(k,j.burden.mass,StrikeSpeed(k));
    const float dh=HorizDist(pos,lead);
    j.t.outTear=false;
    std::memcpy(j.t.out,vdir,12);j.t.out[1]=0.0f;
    if(RoomAlong(soft,lead,vdir)-r-airbound::kSlack>=k.extendOut){j.t.outRun=k.extendOut;return dh<j.t.outRun;}
    const airbound::Box box=airbound::Inset(soft,airbound::kSlack);
    const float want=std::fmin(k.extendOut,k.diveStart),least=k.gunClose*3.0f;
    float bestScore=-1e9f;
    constexpr float kSides[2]={1.0f,-1.0f};
    for(int i=0;i<kExtendWays;++i)for(const float side:kSides) {
        const float a=2.0f*kPi*static_cast<float>(i)/static_cast<float>(kExtendWays);
        const float u[3]={std::cos(a),0.0f,std::sin(a)},w[3]={u[2]*side,0.0f,-u[0]*side};
        const float base[3]={lead[0]+w[0]*kTearSide*r,lead[1],lead[2]+w[2]*kTearSide*r};
        if(!airbound::Inside(box,base))continue;
        const float run=std::fmin(k.extendOut,RoomAlong(box,base,u)-r);   // its turn's reach past outAt inside
        if(run<least)continue;
        const float at[3]={base[0]+u[0]*run,lead[1],base[2]+u[2]*run};
        float go[3]={at[0]-pos[0],0.0f,at[2]-pos[2]};
        if(!Normalize(go))continue;   // at its turn point already: no leg to fly
        const float score=std::fmin(run,want)+kTearAlign*Dot(go,vdir);
        if(score<=bestScore)continue;
        bestScore=score;
        std::memcpy(j.t.out,u,12);std::memcpy(j.t.outAt,at,12);std::memcpy(j.t.outLeg,go,12);j.t.outRun=run;j.t.outTear=true;
    }
    // No teardrop fits (a box little wider than its turn): straight out as far as the box leaves its turn back.
    if(!j.t.outTear) {
        j.t.outRun=std::fmax(0.0f,RoomAlong(soft,lead,vdir)-r-airbound::kSlack);
        if(dh>=j.t.outRun)return false;
    }
    if(Cfg().debug)Log("JET v=%p extend: %s (%.2f,%.2f) %.0f m out from (%.0f,%.0f), turn point (%.0f,%.0f), turn radius %.0f m",
                       j.Vehicle(),j.t.outTear ? "teardrop" : "straight",j.t.out[0],j.t.out[2],j.t.outRun,lead[0],lead[2],
                       j.t.outTear ? j.t.outAt[0] : 0.0f,j.t.outTear ? j.t.outAt[2] : 0.0f,r);
    return true;
}

// The extend's steering: to the teardrop's turn point, or out along j.t.out.
void FlyExtend(const Jet& j,const float* pos,float height,float* want) noexcept {
    if(!j.t.outTear){Level(pos,j.t.out,height,want);return;}
    const float toAt[3]={j.t.outAt[0]-pos[0],0.0f,j.t.outAt[2]-pos[2]};
    Level(pos,toAt,height,want);
}

// Where to steer for the guns: the nose onto `lead`, not the flight path. The guns fire along the nose, which rides
// the angle of attack above the path (JetSteer); steering the path at the lead kept the nose that far off it (a
// strike dive held 2.0-2.4 deg off with the gate at 2 deg: half its bursts, 2026-10-05). The path is aimed under
// the line to the lead by the nose's offset from it now.
void GunToward(const Jet& j,const float* pos,const float* nose,const float* lead,float* want) noexcept {
    Toward(pos,lead,want);
    float path[3]={j.m.vel[0],j.m.vel[1],j.m.vel[2]};
    if(!Normalize(path))return;
    float aimed[3];
    for(int i=0;i<3;++i)aimed[i]=want[i]-(nose[i]-path[i]);
    if(Normalize(aimed))std::memcpy(want,aimed,12);
    if(!j.t.flyer && Dot(j.t.tgtVel,j.t.tgtVel)<1.0f)return;
    const float d[3]={lead[0]-pos[0],lead[1]-pos[1],lead[2]-pos[2]};
    const float dist=Len(d);
    // Feed forward the sight line's angular motion over the roll/steer response time.
    // Fire still tests the actual bore against the unmodified ballistic solution.
    if(Dot(nose,d)>dist*std::cos(kCornerFrom) && dist>1.0f) {
        const float rel[3]={j.t.tgtVel[0]-j.m.vel[0],j.t.tgtVel[1]-j.m.vel[1],j.t.tgtVel[2]-j.m.vel[2]};
        const float radial=Dot(rel,d)/(dist*dist);
        for(int i=0;i<3;++i)want[i]+=Clamp(0.65f*(rel[i]-d[i]*radial)/dist,-0.10f,0.10f);
        Normalize(want);
    }
}

// The lead point seen from `pos`: nothing standing between (a building's face, a ridge) more than kSightSlack short
// of it. A dive at one behind a building was a dive into the building.
constexpr float kSightSlack=30.0f;
bool InSight(const float* pos,const float* lead) noexcept {
    float hit[3];
    if(MapFixedRay(pos,lead,hit)<0.0f)return true;
    const float d[3]={hit[0]-lead[0],hit[1]-lead[1],hit[2]-lead[2]};
    return Len(d)<kSightSlack;
}

// Strike attack (see kDiveCone). Returns whether the guns may fire (diving at the lead point).
bool Strike(Jet& j,const Arms& arms,const float* pos,const float* nose,const float* lead,float height,ULONGLONG ms,float* want,float* speed) noexcept {
    const Kind& k=KindOf(j);
    const float dh=HorizDist(pos,lead),over=pos[1]-lead[1];
    const float to[3]={lead[0]-pos[0],0,lead[2]-pos[2]};
    float vdir[3]={j.m.vel[0],0,j.m.vel[2]};
    if(!Normalize(vdir)){vdir[0]=to[0];vdir[2]=to[2];Normalize(vdir);}
    float toN[3]={to[0],0,to[2]};Normalize(toN);
    const float off=std::acos(Clamp(Dot(vdir,toN),-1.0f,1.0f));
    *speed=k.attack;
    switch(j.mode) {
    case Mode::dive:
        if(over<k.pullAlt || dh<k.gunClose*0.7f || Len(to)<k.gunClose){SetMode(j,Mode::pull,ms);break;}
        GunToward(j,pos,nose,lead,want);
        return true;
    case Mode::pull:
        if(pos[1]>=height-20.0f || ms-j.modeAt>kPullMs) {
            if(!PlanExtend(j,pos,lead,vdir)){SetMode(j,Mode::approach,ms);break;}
            SetMode(j,Mode::extend,ms);FlyExtend(j,pos,height,want);
            return false;
        }
        want[0]=vdir[0];want[1]=0.7f;want[2]=vdir[2];Normalize(want);
        return false;
    case Mode::extend:
        if(j.t.outTear) {
            // The teardrop: to its turn point; abreast of it along its leg, the turn back (Approach) lines it up.
            const float toAt[3]={j.t.outAt[0]-pos[0],0.0f,j.t.outAt[2]-pos[2]};
            if(Dot(toAt,j.t.outLeg)<=0.0f || ms-j.modeAt>kExtendMs){SetMode(j,Mode::approach,ms);break;}
        } else if(dh>j.t.outRun || ms-j.modeAt>kExtendMs){SetMode(j,Mode::approach,ms);break;}
        FlyExtend(j,pos,height,want);
        return false;
    default:
        if(j.mode!=Mode::approach)SetMode(j,Mode::approach,ms);
        break;
    }
    // Approach: at the target at height; dive once in the window with the lead in sight, else fly out and come round.
    // Arriving (Entering) it comes straight on at the height it came at (or the one ALTITUDE gave it since: heightOrdered)
    // and its attack speed, never flying out first.
    // Its arrival ends where it cannot come straight on: the target inside its turn (it would circle it), or too low to
    // dive (the height it came at kept, it never would): the approach's climb and fly-out as ever.
    bool entering=Entering(j,ms);
    // Too high to dive anywhere in its window (kDiveSlope) ends it too: it comes down to its kind's height.
    if(entering && ((off>kDiveCone && InsideTurn(j,pos,lead)) || over<=k.pullAlt+30.0f || over>k.diveStart*kDiveSlope)) {
        j.entered=true;entering=false;
    }
    // A bomb retains the aircraft's velocity. On the inbound leg aim the flight
    // path at the target's position when we overfly it, not the much shorter
    // cannon lead. StoreLands remains authoritative for release (terrain, rack).
    const bool bombsOnly=arms.bombs>0 && arms.guns<=0 && arms.rocket<0 && arms.missiles<=0;
    if(arms.bombs>0 && over>=kBombSafe && off<0.6f && dh>k.gunClose) {
        const float speedNow=std::fmax(k.minSpeed,std::hypot(j.m.vel[0],j.m.vel[2]));
        const float fall=std::sqrt(2*over/kGravity);
        const float travel=Clamp(dh/speedNow,0.0f,15.0f);
        const float track[3]={j.t.aim[0]+j.t.tgtVel[0]*travel-pos[0],0,
                              j.t.aim[2]+j.t.tgtVel[2]*travel-pos[2]};
        // A missed release must not carry a mixed load past its gun window.
        if(bombsOnly || (dh>speedNow*fall*0.94f && (!j.t.bombAt || j.t.bombAt<j.modeAt))) {
            Level(pos,track,entering && !j.heightOrdered ? pos[1] : height,want);
            *speed=entering ? k.attack : k.cruise;
            return false;
        }
    }
    if(bombsOnly && (dh<=k.gunClose || over<kBombSafe)) {
        SetMode(j,Mode::pull,ms);
        Level(pos,vdir,height,want);
        return false;
    }
    if(!bombsOnly && dh<=k.diveStart && dh>k.gunClose*2.0f && off<kDiveCone && over>k.pullAlt+30.0f && InSight(pos,lead)) {
        j.entered=true;SetMode(j,Mode::dive,ms);GunToward(j,pos,nose,lead,want);return true;
    }
    if(!entering && off>kDiveCone && InsideTurn(j,pos,lead)) {
        if(PlanExtend(j,pos,lead,vdir)){SetMode(j,Mode::extend,ms);FlyExtend(j,pos,height,want);return false;}
    }
    Level(pos,to,entering && !j.heightOrdered ? pos[1] : height,want);
    *speed=entering ? k.attack : k.cruise;
    return false;
}

// Air-to-air: lead pursuit; breaks off when it overruns.
bool Chase(Jet& j,const float* pos,const float* nose,const float* lead,ULONGLONG ms,float* want,float* speed) noexcept {
    const Kind& k=KindOf(j);
    const float d[3]={lead[0]-pos[0],lead[1]-pos[1],lead[2]-pos[2]};
    if(j.mode==Mode::runOut) {
        if(ms-j.modeAt<kRunOutMs){std::memcpy(want,j.t.out,12);*speed=k.attack;return false;}
        SetMode(j,Mode::chase,ms);
    }
    if(j.mode!=Mode::chase)SetMode(j,Mode::chase,ms);
    if(Len(d)<k.overrun) {
        float dir[3]={j.m.vel[0],j.m.vel[1]+Len(j.m.vel)*0.3f,j.m.vel[2]};
        if(!Normalize(dir)){dir[0]=0;dir[1]=0.3f;dir[2]=1;Normalize(dir);}
        std::memcpy(j.t.out,dir,12);SetMode(j,Mode::runOut,ms);
        std::memcpy(want,dir,12);*speed=k.attack;return false;
    }
    GunToward(j,pos,nose,lead,want);
    const float dist=Len(d),off=dist>1.0f ? std::acos(Clamp(Dot(d,nose)/dist,-1.0f,1.0f)) : 0.0f;
    // Against a slow flyer we must first fit the turn. Pulling straight at a low
    // target drives the ground guard into a climb just as the target passes under us.
    const float targetSpeed=Len(j.t.tgtVel);
    if(targetSpeed<k.minSpeed && off>kCornerFrom) {
        *speed=k.minSpeed;
        // If already past the merge, make space for the nose to settle before turning back.
        const float ahead=Dot(nose,d);
        if(ahead<0 && Len(d)<k.gunOpen && ms-j.modeAt<8000)
            Level(pos,j.m.vel,lead[1],want);
        else Level(pos,d,lead[1],want);
        want[1]=Clamp(want[1],-0.25f,0.25f);
        Normalize(want);
        return true;
    }

    const float corner=k.minSpeed+(k.attack-k.minSpeed)*kCornerShare;
    *speed=off>kCornerFrom ? corner : Clamp(Len(j.t.tgtVel)+k.chaseOver,k.minSpeed+20.0f,k.attack);
    return true;
}

// Missiles from standoff at a flying target (see kMissileCone; a ground target is Strike's: Attack): the nose on it,
// which Fire locks and fires on; once its salvo is away (kSalvoMs), or inside the break distance, it
// cranks: level at its height, kCrankAngle (kTurnAwayAngle) off the line to the target on the side it flies, for
// kCrankMs, and comes round again.
void Missile(Jet& j,const float* pos,float range,bool guns,ULONGLONG ms,float* want,float* speed) noexcept {
    const Kind& k=KindOf(j);
    const float d[3]={j.t.aim[0]-pos[0],j.t.aim[1]-pos[1],j.t.aim[2]-pos[2]};
    const float dist=Len(d),level=j.t.aim[1];
    *speed=k.attack;
    if(j.mode==Mode::crank && ms-j.modeAt<kCrankMs){Level(pos,j.t.out,level,want);return;}
    if(j.mode!=Mode::missile)SetMode(j,Mode::missile,ms);
    const bool fired=j.t.missileAt>=j.modeAt && ms-j.t.missileAt>kSalvoMs;
    // A missile-only fighter would otherwise turn away every time a flyer entered the inner
    // 45% of its range, even with a native lock. Leave room to break off before overrunning.
    const float turnAt=range*kStandoffIn;
    const bool close=dist<(guns || fired ? turnAt : std::fmin(turnAt,std::fmax(kMissileMin,k.overrun)));
    if(fired || close) {
        float to[3]={d[0],0.0f,d[2]};
        if(!Normalize(to)){to[0]=0;to[2]=1;}
        const float side=j.m.vel[0]*to[2]-j.m.vel[2]*to[0]>=0.0f ? 1.0f : -1.0f;   // flying off the (to.z,-to.x) side or not
        const float a=close ? kTurnAwayAngle : kCrankAngle,c=std::cos(a),s=std::sin(a)*side;
        j.t.out[0]=to[0]*c+to[2]*s;j.t.out[1]=0.0f;j.t.out[2]=to[2]*c-to[0]*s;
        SetMode(j,Mode::crank,ms);
        Level(pos,j.t.out,level,want);
        return;
    }
    Toward(pos,j.t.aim,want);
}
}  // namespace

// Aircraft with the same loadout share their SGO nodes. Batch the first set
// of each holder count per Readable tick, so a row of drones doesn't keep
// warming the same pages. A count is only a prefetch hint, never an identity.
static __forceinline bool BatchStores(unsigned count) noexcept {
    if(count<3)return false;
    static_assert(kStoreHolderLimit<32);
    static thread_local struct { ULONGLONG tick; unsigned seen; } batch{};
    const auto now=GetTickCount64();
    if(now!=batch.tick)batch={now,0};
    const unsigned bit=1u<<count;   // checked against kStoreHolderLimit in ReadArms
    if(batch.seen&bit)return false;
    batch.seen|=bit;
    return true;
}

Arms ReadArms(unsigned char* v) noexcept {
    Arms a{};
    a.gunSpeed=240.0f;a.gunRange=400.0f;a.pick=-1;
    if(SeatCount(v)==0)return a;
    const auto seat=SeatAt(v,0);
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
    // Same native holder bound as ReadStores and lockon.cpp. The six
    // deck cells, guns, secondary store and fuel use ten distinct slots.
    static_assert(kNpcStores==kStoreHolderLimit);
    if(count>kStoreHolderLimit || !Readable(holders,count*8))return a;
    const bool batch=BatchStores(static_cast<unsigned>(count));
    unsigned char* weapons[kNpcStores];
    int used=0;
    for(std::uint64_t i=0;i<count;++i) {
        if(!Readable(holders[i],kHolderWeapon+8))continue;
        const auto w=At<unsigned char*>(holders[i],kHolderWeapon);
        // Vehicle weapons are themselves System objects. A live holder
        // names the weapon; use this step's strong-list copy only for its
        // own fields. ReadCheckedStore still checks the external node/key.
        if(!stepobj::Reads(w,kWeaponLocked+8))continue;
        if(batch)weapons[used++]=w;
        else if(ReadCheckedStore(w,a.stores[a.storeCount]))++a.storeCount;
        const std::int32_t ammo=At<std::int32_t>(w,kWeaponAmmo);
        if(At<std::int32_t>(w,kWeaponLockon)==kHoming) {
            a.hasMissile=true;a.missiles+=ammo>0 ? ammo : 0;
            const auto locked=At<std::uint64_t>(w,kWeaponLocked);
            a.locked+=locked<64 ? static_cast<std::int32_t>(locked) : 0;
            const float lock=At<float>(w,kWeaponLockRange);
            if(std::isfinite(lock) && lock>a.missileRange)a.missileRange=lock;
            continue;
        }
        const float speed=At<float>(w,kWeaponSpeed)*60.0f,reach=At<float>(w,kWeaponSpeed)*static_cast<float>(At<std::int32_t>(w,kWeaponAlive));
        if(i>=kGunWeapons || !std::isfinite(speed) || speed<=1.0f)continue;
        a.guns+=ammo>0 ? ammo : 0;
        a.gunHeld=a.gunHeld || w[0x13A]!=0;
        if(!a.hasGun || speed>a.gunSpeed) {
            a.hasGun=true;a.gunSpeed=speed;
            const float g=At<float>(w,kWeaponGravity);
            a.gunGravity=std::isfinite(g) && g>0.0f ? g : 0.0f;
            a.gunRange=std::isfinite(reach) && reach>0.0f ? reach : 400.0f;
        }
    }
    if(used)a.storeCount=ReadFlightStores(weapons,used,a.stores);
    a.rocket=-1;
    for(int i=0;i<a.storeCount;++i) {
        if(a.stores[i].spec->role==StoreRole::bomb)a.bombs+=a.stores[i].ammo;
        if(a.stores[i].spec->role==StoreRole::rocket)a.hasRocket=true;
        if(a.stores[i].spec->role==StoreRole::rocket && a.stores[i].ammo>0 && a.rocket<0)a.rocket=i;
    }
    return a;
}

void PickStore(Arms& a,bool flyer,float dist,const void* sweepTarget) noexcept {
    if(a.storeCount==0)return;   // no stores known: every homing weapon, the 506's own fire byte
    const StoreRole want=flyer ? StoreRole::air : StoreRole::ground;
    int best=-1;
    for(int i=0;i<a.storeCount;++i) {
        const Store& s=a.stores[i];
        if(s.spec->role!=want || s.ammo<=0 || s.lockRange<=0.0f)continue;
        if(best<0){best=i;continue;}
        const Store& b=a.stores[best];
        const bool reaches=s.lockRange>dist,bestReaches=b.lockRange>dist;
        if(sweepTarget) {
            const bool ready=reaches && a.sweepLock[i]==sweepTarget;
            const bool bestReady=bestReaches && a.sweepLock[best]==sweepTarget;
            if(ready!=bestReady){if(ready)best=i;continue;}
        }
        if(reaches!=bestReaches) {
            if(reaches)best=i;
        } else if(reaches && (s.locked>0)!=(b.locked>0)) {
            if(s.locked>0)best=i;
        } else if(reaches ? s.lockRange<b.lockRange : s.lockRange>b.lockRange)best=i;
    }
    a.pick=best;
    a.missiles=best<0 ? 0 : a.stores[best].ammo;
    a.locked=best<0 || (sweepTarget && a.sweepLock[best]!=sweepTarget) ? 0 : a.stores[best].locked;
    a.missileRange=best<0 ? 0.0f : a.stores[best].lockRange;
    a.hasMissile=best>=0;
}

// Where to point the guns to hit `aim` moving at `tv` from `from` (round flight time and drop). Farther
// than the guns reach it leads by their reach's flight time only: at 900 m the rounds' 3.75 s times the
// target's speed (as noisy as its lock point bobs) swung the jet's heading from side to side.
void Lead(const float* from,const float* aim,const float* tv,const Arms& a,float* out) noexcept {
    std::memcpy(out,aim,12);
    const int passes=Dot(tv,tv)>80.0f*80.0f ? 4 : 2;
    for(int pass=0;pass<passes;++pass) {
        const float d[3]={out[0]-from[0],out[1]-from[1],out[2]-from[2]};
        const float l=Len(d),t=(l<a.gunRange ? l : a.gunRange)/a.gunSpeed;
        for(int i=0;i<3;++i)out[i]=aim[i]+tv[i]*t;
        out[1]+=0.5f*a.gunGravity*kGravity*t*t;
    }
}

void PickTarget(Jet& j,unsigned char* v,const float* pos,const float* anchor,float range,float dt,ULONGLONG ms,const Arms* sweepArms) noexcept {
    Pick pick{&j,pos,anchor,range,ms,Charges(j),nullptr,0.0f,{},false,false,false};
    pick.box=PlayBox();pick.held=j.m.edgeBack ? JetHeldBox(j) : pick.box;pick.sweepArms=sweepArms;
    const bool hostile=j.hostileBody;   // a mission's placed flight holds both sides: only its own side's claims
    for(const Jet& o:jets)
        if(&o!=&j && o.flight==j.flight && o.t.target && Flown(o,ms) && !jetphase::Leaving(o.phase) && o.hostileBody==hostile)
            pick.claims.Add(o.t.target);
    const bool sweep=j.sortie.pass==SortiePass::airSweep && !j.sortie.done;
    // Every point visited here sees the same order and loadout.
    pick.sweep=sweep;
    pick.prefer=sweep ? Prefer::air : j.sortie.pass!=SortiePass::none ? Prefer::ground :
                  j.loadSet ? j.loadPrefer : KindOf(j).prefer;
    // The filter prunes by distance against the best score: not for a sweep with locks, where a farther locked one wins.
    static const void* const unranked=nullptr;
    VisitFlightEnemies(v,&VisitTarget,&pick,{pos,sweep ? nullptr : anchor,range*range,j.t.target,j.focus.obj,
                                             sweepArms ? &unranked : &pick.best,&pick.score});
    if(j.focus && !pick.focusSeen) {
        Log("JET v=%p focus target %p no longer among the enemies: back to its order",j.Vehicle(),j.focus.obj);
        j.focus={};
    }
    Aim& t=j.t;
    if(!pick.best){t.target=nullptr;t.lockAt=t.lockSeen=0;return;}
    // The velocity from the target's move over one frame (`dt`, this frame's game step) only: a call after skipped frames
    // (a gun's gate, a phase its caller sits out) divided several frames' move by one (CrewShell's half second: 30 times
    // too fast), a second call in a frame a move of 0. Either keeps the velocity it had; a new target starts it at 0.
    const bool same=pick.best==t.target;
    if(!same || t.flyer!=pick.flyer)t.lockAt=t.lockSeen=0;
    const ULONGLONG frame=GameFrame();
    const bool step=same && t.trackFrame+1==frame;
    for(int i=0;i<3;++i) {
        const float raw=(pick.aim[i]-t.tgtPrev[i])/dt;
        // A crossing fighter cruises at 200-245 m/s. Keep the tighter jitter filter on ground lock points.
        if(step)t.tgtVel[i]=std::fabs(raw)<(pick.flyer ? 400.0f : 80.0f) ? t.tgtVel[i]+(raw-t.tgtVel[i])*0.2f : 0.0f;
        else if(!same)t.tgtVel[i]=0.0f;
    }
    if(!same || t.trackFrame!=frame){std::memcpy(t.tgtPrev,pick.aim,12);t.trackFrame=frame;}   // a frame's first sample
    std::memcpy(t.aim,pick.aim,12);
    t.target=pick.best;t.flyer=pick.flyer;t.seenTarget=ms;
}

// A target on the ground is attacked on the strike's run (Strike: in at its height, a shallow dive onto it, pull out), its
// air-to-ground missiles fired from the dive once the game has locked (Fire: within MissileReach, the nose on it
// kLockMs): the dive is what puts the nose on a ground target. Until 2026-10-06 any jet with missiles left stood off
// with them first (Missile): at a ground target that is a climb to its kind's height over it (450 m for the strike jet)
// and, inside missileRange, the nose pushed 34 deg and more down onto it, which it rolled inverted to do and overflew
// before the lock came; the user's log read 2026-10-06 has 5 Mavericks fired in 1857 s of it (none by a strike jet, 66 "no
// missile lock" and its 15 s of guns after it). A called strike jet's arrival (Entering) is in Strike only, so it never
// came: of 21 called strike jets 9 first fired their guns or rockets 60-91 s after they came, 12 never (bombs aside).
// Air targets: the standoff as ever.
void Attack(Jet& j,const Arms& arms,const float* pos,const float* nose,const float* lead,float height,ULONGLONG ms,float* want,
            float* speed,bool* gunsOk,bool* missileOk) noexcept {
    const Kind& kind=KindOf(j);
    Aim& t=j.t;
    const float reach=MissileReach(kind,arms);
    if(t.target && !t.flyer) {
        t.lockSeen=0;
        *gunsOk=Strike(j,arms,pos,nose,lead,height,ms,want,speed);
        *speed=std::fmin(*speed,StrikeSpeed(kind));
        *missileOk=*gunsOk && arms.missiles>0 && reach>0.0f;
        return;
    }
    // A flyer in its guns' reach is a dogfight (Chase: the guns, and the missiles whenever they lock with the nose on it):
    // the standoff (Missile) is for one out past the guns. Until 2026-10-12 any jet with missiles left stood off at every
    // flyer and turned away from one nearer than kStandoffIn of the missile's range (some 500 m): EDF's flyers swarm at a
    // few hundred metres, so it cranked away from them over and over, its guns never free (the 17:09-17:10 log: three
    // multirole jets on flyers 22-760 m off, fire=0/0 throughout; the user: 「战斗机对空能力甚至不如直升机」). Once in the
    // dogfight it stays in it out to kDogfightKeep times that reach, so it does not flip between the two at the edge.
    const float d[3]={t.aim[0]-pos[0],t.aim[1]-pos[1],t.aim[2]-pos[2]};
    const bool fighting=j.mode==Mode::chase || j.mode==Mode::runOut;
    // Do not accelerate into a standoff run while still turning back from a missed pass.
    const float distance=Len(d);
    const bool turning=fighting && Len(t.tgtVel)<kind.minSpeed && Dot(nose,d)<distance*std::cos(kCornerFrom);
    const bool dogfight=arms.guns>0 && (turning || distance<GunReach(kind,arms)*(fighting ? kDogfightKeep : 1.0f));
    if(arms.missiles>0 && reach>0.0f && ms>=t.gunsUntil && !dogfight) {
        if(!t.lockSeen || arms.locked>0)t.lockSeen=ms;
        // A jet with no gun (Jet::gunless) has no guns to turn to: it keeps on its standoff run.
        if(ms-t.lockSeen>kNoLockMs && arms.guns<=0)t.lockSeen=ms;
        if(ms-t.lockSeen>kNoLockMs) {
            Log("JET v=%p no missile lock in %.0f s: guns for %.0f s",j.Vehicle(),static_cast<float>(kNoLockMs)*0.001f,
                static_cast<float>(kGunSpellMs)*0.001f);
            t.gunsUntil=ms+kGunSpellMs;t.lockSeen=0;
            if(j.mode==Mode::missile || j.mode==Mode::crank)SetMode(j,Mode::patrol,ms);
        }
        Missile(j,pos,reach,arms.guns>0,ms,want,speed);
        *missileOk=j.mode==Mode::missile;
        return;
    }
    *gunsOk=Chase(j,pos,nose,lead,ms,want,speed);
    *missileOk=*gunsOk && arms.missiles>0 && reach>0.0f;   // Fire: the nose on it kLockMs, a lock, past kMissileMin
}

bool WeaponsFree(const Jet& j) noexcept {
    return Cfg().jetPilot && (j.t.target || j.sortie.strafing) && !jetphase::Leaving(j.phase) &&
           j.mode!=Mode::takeoff;
}

// The carrier's store list is stable across lock loss and changes of target.
// Each cell owns its reload. A rejected trigger consumes no reload time.
void VlsFire(Jet& j,const Kind& k,const float* pos,const Arms& a,ULONGLONG ms) noexcept {
    const Aim& t=j.t;
    if(k.missileRange<=0.f)return;
    for(int i=0;i<a.storeCount && i<kNpcStores;++i) {
        const Store& s=a.stores[i];
        if(!IsSalvoStore(s.spec))continue;
        auto& cell=j.cells[i];
        if(cell.weapon!=s.weapon)cell={s.weapon,j.bornAt+5000ull,0};
        if(cell.pending && s.ammo<cell.pending) {
            cell.pending=0;
            const ULONGLONG reload=salvo::ReloadMs(At<std::int32_t>(s.weapon,kWeaponInterval));
            cell.ready=ms+reload;
            if(Cfg().debug)Log("JET v=%p VLS cell %d fired, %d left, again in %llu s",j.Vehicle(),i,s.ammo,reload/1000);
        }
        if(ms<j.nextCell || ms<cell.ready || s.ammo<=0 || s.locked<=0 || !t.target || !WeaponsFree(j))continue;
        const float to[3]={t.aim[0]-pos[0],t.aim[1]-pos[1],t.aim[2]-pos[2]};
        const float dist=Len(to);
        if(dist<kMissileMin || dist>k.missileRange || dist>s.lockRange)continue;
        cell.pending=s.ammo;
        j.nextCell=ms+600ull;
        TriggerStore(s);
    }
}

// Bombs (stores.h StoreRole::bomb) at a target on the ground: let go once where one would hit (StoreLands: as the game
// flies the round, the world's 14.7 m/s^2 x its factor onto the ground under it; it reckoned 9.8 onto the target's
// height before and fell short, the user, 2026-11-27: 「炸弹也很难投中」), the target moved on over its fall, is within
// kBombHit of its blast radius of the target, and the jet is kBombSafe over it (its own blast); one every kBombMs.
// Rockets (StoreRole::rocket) in a strafing run: a ripple (the store's burst) every kRocketMs while the guns' lead is
// within kRocketCone of the nose, from kRocketOpen in to kRocketClose times the guns' closest; then the guns go on.
constexpr float kRocketOpen=1400.0f,kRocketClose=2.5f,kRocketCone=0.026f;   // m, x gunClose, rad (1.5 deg)
constexpr ULONGLONG kRocketMs=sortie::kRocketGapMs;
constexpr float kBombHit=1.0f;
constexpr ULONGLONG kBombMs=400;
void Bomb(Jet& j,unsigned char* v,const float* pos,const Arms& a,ULONGLONG ms) noexcept {
    const Aim& t=j.t;
    if(j.sortie.pass==SortiePass::gunRun)return;   // SortieFire owns the line and its release spacing
    if(!t.target || t.flyer || a.bombs<=0 || ms-t.bombAt<kBombMs)return;
    const float over=pos[1]-t.aim[1];
    if(over<kBombSafe)return;
    for(int i=0;i<a.storeCount;++i) {
        const Store& s=a.stores[i];
        if(s.spec->role!=StoreRole::bomb || s.ammo<=0 || !s.weapon)continue;
        float at[3],fall=0.0f;
        const rounds::AimWindow window{t.aim,t.tgtVel,At<float>(s.weapon,kWeaponBlast)*kBombHit};
        if(!StoreLands(s,kBombReach,at,&fall,&window))continue;
        const float dx=at[0]-(t.aim[0]+t.tgtVel[0]*fall),dz=at[2]-(t.aim[2]+t.tgtVel[2]*fall);
        const float miss=std::sqrt(dx*dx+dz*dz),hit=At<float>(s.weapon,kWeaponBlast)*kBombHit;
        if(!(miss<hit))continue;
        if(HoldFire(v,t.target,pos,At<float>(s.weapon,kWeaponSpeed)*60.0f,At<float>(s.weapon,kWeaponGravity)*kGravity))continue;
        TriggerStore(s);
        j.t.bombAt=ms;
        if(Cfg().debug)Log("JET v=%p bomb: %s, %.0f m over the target, falls %.1f s, %.0f m off (%d left)",v,s.spec->name,over,fall,miss,
                         s.ammo-1);
        return;
    }
}

// The fire bytes: guns while the nose is on the lead point within reach; the missile (`missileOk`: on its
// standoff run) once the nose has been on the target itself kLockMs, inside MissileReach.
void Fire(Jet& j,unsigned char* v,const float* pos,const float* nose,const float* lead,bool gunsOk,bool missileOk,const Arms& a,
          ULONGLONG ms) noexcept {
    bool gun=false,missile=false;
    Aim& t=j.t;
    if(!missileOk)t.lockAt=0;
    if(WeaponsFree(j)) {
        const float d[3]={lead[0]-pos[0],lead[1]-pos[1],lead[2]-pos[2]};
        const float dist=Len(d);
        const float miss=dist>1.0f ? std::acos(Clamp(Dot(d,nose)/dist,-1.0f,1.0f)) : 0.0f;
        const float wide=dist>1.0f ? std::atan(kHitRadius/dist) : 1.0f;
        const Kind& k=KindOf(j);
        const bool markedDrone=j.drone.runSet && j.sortie.strafing;
        const float reach=markedDrone ? a.gunRange : GunReach(k,a);
        const float path[3]={pos[0]+nose[0]*a.gunRange,pos[1]+nose[1]*a.gunRange,pos[2]+nose[2]*a.gunRange};
        float flight[3]={j.m.vel[0],j.m.vel[1],j.m.vel[2]};
        // The nose rides aoa above the path (JetSteer): the slip allowed is past that.
        const bool straight=Normalize(flight) && Dot(flight,nose)>std::cos(std::acos(kGunSlip)+std::fabs(j.m.aoa));
        const bool friendly=FriendInLine(pos,path,v);
        gun=gunsOk && straight && a.guns>0 && dist<reach && dist>k.gunClose*0.8f && miss<(wide>kGunCone ? wide : kGunCone) && !friendly;
        if(gun && t.target)gun=!HoldFire(v,t.target,pos,a.gunSpeed,a.gunGravity*kGravity);
        if(gun && j.drone.observation.active && !j.drone.observation.barrelLogged)
            j.drone.observation.barrelLogged=JetBarrelLog(v,pos);
        if(gunsOk && straight && !t.flyer && a.rocket>=0 && dist<kRocketOpen && dist>k.gunClose*kRocketClose && miss<kRocketCone &&
           !friendly && ms-t.rocketAt>kRocketMs &&
           (!t.target || !HoldFire(v,t.target,pos,At<float>(a.stores[a.rocket].weapon,kWeaponSpeed)*60.0f,
                                  At<float>(a.stores[a.rocket].weapon,kWeaponGravity)*kGravity))) {
            TriggerStore(a.stores[a.rocket]);
            t.rocketAt=ms;
            if(Cfg().debug)Log("JET v=%p rockets: %s, %.0f m, %.1f deg off (%d left)",v,a.stores[a.rocket].spec->name,dist,
                             miss*180.0f/kPi,a.stores[a.rocket].ammo);
        }
        if(Cfg().debug && dist<reach && ms-t.gateAt>250) {
            t.gateAt=ms;
            Log("JET v=%p gun gate: %s mode=%s dist=%.0f miss=%.1f cone=%.1f deg slip=%.3f friend=%d aimed=%d",v,gun ? "FIRE" : "hold",
                kModeNames[static_cast<int>(j.mode)],dist,miss*180.0f/kPi,(wide>kGunCone ? wide : kGunCone)*180.0f/kPi,
                Dot(flight,nose),friendly,gunsOk);
        }
        const float to[3]={t.aim[0]-pos[0],t.aim[1]-pos[1],t.aim[2]-pos[2]};
        const float tdist=Len(to),off=tdist>1.0f ? std::acos(Clamp(Dot(to,nose)/tdist,-1.0f,1.0f)) : 0.0f;
        const float cone=t.flyer && a.pick>=0 ? kAirCone : kMissileCone;
        if(!missileOk || off>cone)t.lockAt=0;
        else if(!t.lockAt)t.lockAt=ms;
        // On a sweep the native store has already completed its lock on this enemy.
        // Its own LockonTime and hold window govern that lock throughout the pass.
        const bool sweepLocked=j.sortie.pass==SortiePass::airSweep && !j.sortie.done && a.pick>=0 &&
                               t.target && a.sweepLock[a.pick]==t.target;
        const bool held=sweepLocked || (t.lockAt && ms-t.lockAt>=SortieLockMs(j,kLockMs));
        missile=missileOk && a.missiles>0 && a.locked>0 && held && InMissileWindow(k,a.missileRange,tdist) &&
                ms-t.missileAt>SortieMissileGapMs(j,kMissileMs) && !FriendInLine(pos,t.aim,v);
        if(missile && a.pick>=0)
            missile=!HoldFire(v,t.target,pos,At<float>(a.stores[a.pick].weapon,kWeaponSpeed)*60.0f,
                              At<float>(a.stores[a.pick].weapon,kWeaponGravity)*kGravity);
        if(missile) {
            t.missileAt=ms;
            if(Cfg().debug)Log("JET v=%p missiles: %s, %.0f m, %.1f deg off the nose, held %.1f s, %d locked",v,
                             a.pick>=0 ? a.stores[a.pick].spec->name : "stock",tdist,off*180.0f/kPi,
                             t.lockAt ? static_cast<float>(ms-t.lockAt)*0.001f : 0.0f,a.locked);
            if(a.pick>=0){TriggerStore(a.stores[a.pick]);missile=false;}   // its own trigger, not holder 2's byte
        }
        Bomb(j,v,pos,a,ms);
    }
    v[kFireGun]=gun;v[kFireMissile]=missile;
}

void JetLog(const Jet& j,const unsigned char* v,const float* pos,const Arms& a,float speed,float clear,ULONGLONG ms) noexcept {
    const float hp=At<float>(v,kHp),hpMax=At<float>(v,kHpMax);
    const float* aim=j.t.aim;
    const float d=j.t.target ? std::sqrt((aim[0]-pos[0])*(aim[0]-pos[0])+(aim[1]-pos[1])*(aim[1]-pos[1])+(aim[2]-pos[2])*(aim[2]-pos[2])) : 0.0f;
    Log("JET v=%p %s %s y=%.0f clear=%.0f ceil=%.0f spd=%.0f/%.0f real=%.0f vy=%.1f bank=%.0f target=%p%s dist=%.0f ty=%.0f guns=%d msl=%d hp=%.0f/%.0f fuel=%.0fs fire=%d/%d at=(%.0f,%.0f) soft=%.0f%s",
        v,KindOf(j).name,kModeNames[static_cast<int>(j.mode)],pos[1],clear,CeilingY(),Len(j.m.vel),speed,j.m.real,j.m.vel[1],
        std::acos(Clamp(At<float>(v,kMatrix+0x14)/std::sqrt(1.0f-At<float>(v,kMatrix+0x24)*At<float>(v,kMatrix+0x24)+1e-6f),-1.0f,1.0f))*180.0f/kPi,
        j.t.target,j.t.flyer ? "(air)" : "",d,j.t.target ? aim[1] : 0.0f,a.guns,a.missiles,hp,hpMax,
        static_cast<float>(j.fuelMs)*0.001f-static_cast<float>(ms-j.bornAt)*0.001f,v[kFireGun],v[kFireMissile],pos[0],pos[2],
        airbound::Depth(JetSoftBox(j),pos),j.m.arriving ? j.m.edgeBack ? " arriving back" : " arriving" : j.m.edgeBack ? " back" : "");
}

// Each weapon's barrel against the nose (the guns must point where the nose does): true once there were weapons to log.
// Fixed to the airframe, so jet.cpp logs it once a jet; written with every JetLog line until 2026-10-12, it was 18 672
// of the 58 835 lines of the testers' report #6.
bool JetBarrelLog(const unsigned char* v,const float* pos) noexcept {
    if(SeatCount(v)==0)return false;
    const auto seat=SeatAt(const_cast<unsigned char*>(v),0);
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(count>8 || !Readable(holders,count*8))return false;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    bool any=false;
    for(std::uint64_t i=0;i<count;++i) {
        if(!Readable(holders[i],kHolderWeapon+8))continue;
        const auto w=At<const unsigned char*>(holders[i],kHolderWeapon);
        float at[3],dir[3];
        if(!w)continue;
        any=true;
        if(!GunBarrel(v,w,at,dir)){Log("JET v=%p gun %llu: no barrel frame",v,static_cast<unsigned long long>(i));continue;}
        Log("JET v=%p gun %llu: dir=(%.2f,%.2f,%.2f) nose=(%.2f,%.2f,%.2f) dot=%.2f at=(%.1f,%.1f,%.1f) from the body",v,
            static_cast<unsigned long long>(i),dir[0],dir[1],dir[2],m[8],m[9],m[10],dir[0]*m[8]+dir[1]*m[9]+dir[2]*m[10],
            at[0]-pos[0],at[1]-pos[1],at[2]-pos[2]);
    }
    return any;
}

// A new mission: the flyer memo's objects were the last mission's.
void ResetTargets() noexcept {
    std::memset(recentFlyers,0,sizeof recentFlyers);
    flyerMemo.clear();nextPrune=0;
}
}  // namespace jet
}  // namespace crew
