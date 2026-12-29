// NPC jets (docs/plans/jet-plan.md). The game has no fighter, so a jet is a Vehicle506_Helicopter body (rigid
// body and .cas collision, HP, weapons on the "body" bone, the stock crash and wreck) spawned from a
// derived SGO (testrange/gen.py: edf6tr_jet_*, tools/make_jets.py: EDF6VC_JET_*), told apart by its speed gain k
// (veh+0x162C), which the derived SGO sets to its body's mark (jet_internal.h kBodies, 7001-7011: no stock heli is
// anywhere near; body506.cpp's range table hands those to jet.cpp). Its NPC pilot does nothing; the plugin flies it
// in two stages a frame:
//  - input (slot 55, from HeliFrame: JetFrame here): the target, the guidance step (a wing: JetSteer, lift along
//    the body's up, at most its kind's maxG, so it banks before it turns; a rotor craft: Hover), the fire bytes
//    slot 57 reads (0x2020 both guns, 0x2021 the missile; vehicle_weapon_setting puts them along the body's nose),
//    and a bomber's bay (BayFrame);
//  - physics (slot 57, after the stock code wrote the heli's velocity and spin, body506.cpp -> JetBodyStep): the
//    body's linear velocity (0x11B18F0) and an angular velocity (0x11B1760) that turns the nose onto that
//    velocity, banked into the turn.
// What a jet does is its kind's table row (jet_internal.h kKinds): how it flies (wing, rotor), what it fights
// with (guns and missiles, shells, drones, a charge), the bones it poses. Roles: strike (ground targets first;
// JetLaunchBomber's bombers first fly the stock bomber's run and drop its bombs), fighter and interceptor
// (flying targets first; the interceptor faster, higher, farther out, its missiles from farther), multirole (the
// nearest target, either), carrier (jet_carrier.cpp: the V508 transport's four nacelles; it circles a station and
// sends its drones), drone (from its carrier), blast and doll (a blast or doll carrier's drones: rotor drones that
// blow up next to the enemy, the doll one carrying a singing, dancing hololive doll), gunship (jet_bay.cpp: it
// shells ground targets and fires its side cannon at them from its orbit). With missiles a jet stands off
// (Missile): it fires them from its role's missileRange and turns away, and closes in with the guns only once
// they are spent. None reloads; out of ammo, out of fuel (Cfg().jetFuelSec times its role's fuel, a launched
// sortie Cfg().jetSortieSec) or below kWithdrawHp of its HP it flies off and is deleted out of the player's sight.
// Two ways in: a mission places one (the test range's CreateFriend: it guards the player), or the plugin makes one
// at run time (jet_spawn.cpp: the support aircraft, the drones, the airstrike takeovers, airstrike.cpp).
// Time is the plugin's game clock (GameMs): wall time that stops while no vehicle updates (pause menu,
// loading), so a pause neither burns fuel nor makes a jet look gone.
// A table entry belongs to one object (Jet::ref): its address and the control block of its weak-this (object
// +0x30), on which the entry holds a weak reference, so the block outlives the object: a jet destroyed is told
// by the block's use count, and no new object takes over the entry of an old one at its address. An entry goes
// only when its jet is gone or dead (JetReap, once a frame), never because it was not flown for a while; and
// all of them at the mission's start (ResetJets), with nothing of the last mission's touched.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "arrival_frame.h"
#include "origin_shift.h"
#include "jet_internal.h"
#include "plugin_work_probe.h"
#include "combined_arms.h"
#include "mission_crew_support.h"
#include "flight_plan.h"
#include "online_authority.h"
#include "support_aircraft.h"
#include "pvp.h"
#include "support_drone.h"
#include <intrin.h>
#include "plugin_log.h"
#include "edf/hash_index.h"
#include "edf/step_objects.h"
#include "plugin_body.h"
#include "booster.h"
#include "playerjet.h"
#include "missile.h"
#include "lockon.h"
#include "view.h"
#include <initializer_list>

namespace crew {
namespace jet {
Jet jets[kMaxJets]{};
// The room's origin moved: where each was, where it goes and the lines it flies move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Jet& j:jets) {
        for(float* p:{j.anchor,j.m.prevPos,j.m.obstAt,j.t.tgtPrev,j.t.outAt,j.carrier.evadeTo,j.carrier.order,j.primer.last,
                      j.primer.frameStart,j.primer.diveTo,j.primer.bloodAt,j.m.escape.start,j.t.aim,j.bay.bombAt,j.sortie.shotPoint,
                      j.sortie.mark,j.sortie.line.at,j.ferryLine.at,j.followAt,j.escortTrack.last,j.cmd.at})AddOffset(p,off);
        if(j.m.obstHasBox){AddOffset(j.m.obstBox,off);AddOffset(j.m.obstBox+3,off);}
        if(j.primer.hunt==2)AddOffset(j.primer.dartTo,off);   // a point only while darting; at hunt 3 an axis (primer.cpp)
        for(auto& p:j.primer.trail)AddOffset(p,off);
        for(auto& s:j.carrier.transaction)AddOffset(s.order,off);
        for(int k=0;k<2;++k){j.m.arrive.lo[k]+=off[2*k];j.m.arrive.hi[k]+=off[2*k];}
    }
});
static edf::PtrSlots<kMaxJets> jetSlots{};

namespace {
constexpr std::size_t kInLateral=0x1540,kInThrottle=0x1544,kInForward=0x1548,kInW=0x154C,kInYaw=0x1550;
constexpr float kThrownHover=12.0f;    // m a thrown charge drone hovers over where its bomb landed, waiting (Rotor)
// Below this share of its HP it withdraws (Leave; the way out and the delete: jet_flight.cpp Away).
constexpr float kWithdrawHp=0.25f;
constexpr float kFerryAlt=150.0f;   // m over its point a ferry (the paratroop plane) flies: the stick under canopies ~25 s
// The map's edge (docs/re/map-edge-re.md): the heli input (slot 55, 0x6543A0) clamps the body into the
// mission's move area shrunk by veh+kAreaInset (0x5A9E50) and teleports it back, every frame, so a jet at
// the edge stopped dead and slid flank first. A jet's inset is set to kNoInset (the box grown 1e6 m: no
// clamp; the stock bombers are never clamped either). Out there the Havok broadphase ends at 3000 m a
// side: walls at the play edge (world.h PlayEdge, with its buffer) keep the jets in, and one past kWorldGoneIn of it is deleted.
constexpr std::size_t kAreaInset=0xE00;
// kWorldGoneIn: m inside the world's edge (WorldHalf): 2950 stock. It was 300: a jet chasing past the walls
// (then 600 m in) at 200 m/s turns on a radius of some 500 m, and one in its turn was deleted 300 m past the wall
// (2026-10-05 11:43, the user: "do the NPCs vanish at the edge?"). Now the whole of a turn fits between them.
constexpr float kNoInset=-1.0e6f,kWorldGoneIn=50.0f;
// A wingman within kJetSpan of a burst's path is in its way when the rounds cannot pass through (JetInLine).
constexpr float kJetSpan=20.0f;
constexpr ULONGLONG kFullLogMs=5000;   // wall ms between "the table is full" lines
using KickFn=void(*)(void*,void*);
using CtrlFn=void(*)(void*);

// An entry of this mission let go of: its bay and doll torn down, its drones told their carrier is gone, the
// reference dropped.
void Release(Jet& j) noexcept {
    PvpForgetSupportObject(j.ref);
    BayFree(j.bay.ifc);
    DollFree(IndexOf(j));
    for(auto& d:jets) {
        if(d.ref && d.drone.mother==j.ref.ctrl)d.drone.mother=nullptr;
        // A centipede linked to it: the link goes (the part behind gets a front of its own).
        if(d.ref && d.primer.ahead==j.ref.ctrl)PrimerUnlinked(d,true,GameMs());
        if(d.ref && d.primer.behind==j.ref.ctrl)PrimerUnlinked(d,false,GameMs());
        if(d.ref && d.primer.joining==j.ref.ctrl)d.primer.joining=nullptr;
    }
    if(IsPrimer(j))PrimerDied(j);   // a shot-down centipede's body is posed on as it falls (its own reference)
    DropRef(j.followBy);
    DropRef(j.ref);
    jetSlots.Bind(static_cast<std::size_t>(IndexOf(j)),nullptr);
    j=Jet{};
}

// Whether entry `j`'s jet is gone (deleted, destroyed) or shot down: its entry may go.
bool Finished(const Jet& j) noexcept { return !Alive(j.ref) || j.Vehicle()[kDead]; }

void TableFull() noexcept {
    static ULONGLONG loggedAt=0;
    const ULONGLONG now=GetTickCount64();
    if(now-loggedAt>kFullLogMs){loggedAt=now;Log("JET table full: %d jets flying, no new one is taken over or launched",kMaxJets);}
}

// An empty entry, else one whose jet is finished (let go of first); nullptr when every entry flies a live jet.
Jet* FreeSlot() noexcept {
    for(auto& j:jets)if(!j.ref)return &j;
    for(auto& j:jets)if(Finished(j)){Release(j);return &j;}
    TableFull();
    return nullptr;
}

// A jet a mission placed, seen for the first time (its pilot just seated): it guards the player; an enemy's jet
// (HostileJet) joins the enemy team first, so the same flight round the player hunts the player's side: its targets
// are whatever its team is hostile to (VisitEnemies), its friends the enemy's.
Jet* CrewPlaced(unsigned char* v,const float* pos,ULONGLONG ms) noexcept {
    Jet* const j=NewEntry(v,ms);
    if(!j)return nullptr;
    if(HostileJet(v)) {
        SetJetTeam(v,kTeamEnemy);
        Log("JET v=%p is the enemy's: team %d",v,At<std::int32_t>(v,kTeam));
    }
    std::memcpy(j->anchor,pos,12);j->mode=Mode::takeoff;
    if(SteelTideActive()) {
        // A placed squadron has a sector even when the pilot starts 9 km away.
        // Retain its lateral station. Do not add cruising altitude to spawn Y.
        j->anchor[1]=0.f;
        j->anchor[2]=j->role==Role::arsenal ? -1350.f : 390.f;
    }
    JoinFlight(*j,kPlacedFlight);
    j->fuelMs=static_cast<ULONGLONG>(static_cast<float>(Cfg().jetFuelSec+CombinedArmsTransitSeconds())*KindOf(*j).fuel*1000.0f);
    Log("JET v=%p crewed: %s, hp=%.0f, ceiling=%.0f",v,KindOf(*j).name,At<float>(v,kHp),CeilingY());
    Publish(true);
    return j;
}

// Why it leaves (fuel, damage, ammo, its carrier lost, out of drones), or a drone's way back to its carrier.
void Leave(Jet& j,const Kind& kind,const Arms& arms,Jet* mother,float hp,float hpMax,ULONGLONG ms) noexcept {
    const char* why=ms-j.bornAt>j.fuelMs ? "fuel" : hpMax>0.0f && hp<hpMax*kWithdrawHp ? "damaged" :
                    arms.guns<=0 && arms.missiles<=0 && arms.bombs<=0 && arms.rocket<0 && (arms.hasGun || arms.hasMissile || arms.hasRocket)
                        ? "out of ammo" : nullptr;
    // A drone goes back to its carrier instead, and after kDroneSortieMs, half its HP gone, the carrier
    // leaving, or kIdleMs with nothing to attack; with the carrier gone it withdraws.
    if(j.drone.carried && !mother && !why)why="carrier lost";
    // A thrown charge (JetLaunchThrown) has nowhere to go back to: out of fuel (no enemy came), badly hit or spent,
    // it goes off where it is (Blast, from the next frame) instead of flying off armed.
    if(why && j.thrown && kind.weapon==Weapon::charge) {
        Log("JET v=%p thrown %s: %s, blows up where it is",j.Vehicle(),kind.name,why);
        Detonate(j,nullptr,0.0f,ms);
        return;
    }
    if(!why && kind.weapon==Weapon::drones) {
        if(OutOfDrones(j))why="out of drones";
    } else if(mother) {
        if(!jetphase::Leaving(j.phase)) {
            const ULONGLONG sortie=kind.weapon==Weapon::charge ? kKamikazeSortieMs : kDroneSortieMs;
            const char* back=why ? why : ms-j.bornAt>sortie ? "sortie over" : hpMax>0.0f && hp<hpMax*0.5f ? "damaged" :
                             mother->phase==jetphase::Phase::withdraw ? "carrier leaving" :
                             ms-(j.t.seenTarget ? j.t.seenTarget : j.bornAt)>kIdleMs ? "nothing to attack" : nullptr;
            if(back && EnterPhase(j,jetphase::Event::recover,ms))
                Log("JET v=%p back to carrier %p: %s",j.Vehicle(),mother->Vehicle(),back);
        }
        why=nullptr;
    }
    if(why)Withdraw(j,why,ms);
}

// What it does with no target of its own to attack, or with a weapon that does not fly at targets: it circles.
void Circle(Jet& j,const float* pos,const float* anchor,float height,ULONGLONG ms,float* want,float* speed) noexcept {
    if(j.mode!=Mode::patrol)SetMode(j,Mode::patrol,ms);
    j.t.lockSeen=0;
    *speed=Patrol(j,pos,anchor,height,want);
}

// With no target of its own, escorting the player it follows (Jet::escorting): their slot, or the racetrack round them
// (jet_escort.h), never Patrol's ring round where they stood.
void Escort(Jet& j,const Kind& k,const float* pos,const float* anchor,float height,ULONGLONG ms,float* want,float* speed) noexcept {
    if(j.mode!=Mode::patrol)SetMode(j,Mode::patrol,ms);
    j.t.lockSeen=0;
    jetescort::Params p{k.minSpeed,k.cruise,k.attack>k.cruise ? k.attack : k.cruise,0.0f,k.patrolStep};
    p.turn=TurnRadiusOf(k,1.0f,jetescort::LoiterSpeed(p));
    const jetescort::Steer s=jetescort::Fly(j.escortTrack,p,pos,anchor,j.wing);
    Level(pos,s.dir,height,want);
    *speed=s.speed;
}

// The guidance (`want`, `speed`) its mode and its kind's weapon ask for this frame.
void Guide(Jet& j,const Kind& kind,const Arms& arms,Jet* mother,const float* pos,const float* nose,const float* anchor,
           const float* viewer,const float* lead,float height,float clear,bool walled,ULONGLONG ms,float* want,float* speed,
           bool* gunsOk,bool* missileOk) noexcept {
    // On its way out its phase flies it (jet_logic.h), whatever its mode was when it began.
    if(j.phase==jetphase::Phase::recover) {
        if(mother && Recover(j,*mother,pos,want,speed))Dock(j,*mother,ms);
        return;
    }
    if(j.phase==jetphase::Phase::withdraw){Away(j,kind,pos,nose,viewer,walled,ms,want,speed);return;}
    switch(j.mode) {
    case Mode::takeoff:
        want[0]=nose[0];want[1]=0.6f;want[2]=nose[2];Normalize(want);
        if(clear>kTakeoffClear || clear==kNoGround)SetMode(j,Mode::patrol,ms);
        return;
    case Mode::bomb:
        BombRun(j,pos,ms,want,speed);
        return;
    default:
        break;
    }
    if(j.sortie.pass!=SortiePass::none && SortieGuide(j,kind,arms,pos,nose,height,ms,want,speed,gunsOk,missileOk))return;
    if(mother && DroneStrafe(j,kind,arms,*mother,pos,nose,want,speed,gunsOk,missileOk))return;
    if(j.phase==jetphase::Phase::ferry) {   // the paratroop plane: passes along its line over its point (Ferry), never Patrol's ring round it
        if(j.mode!=Mode::patrol)SetMode(j,Mode::patrol,ms);
        *speed=Ferry(j,pos,height,want);
        return;
    }
    switch(kind.weapon) {
    case Weapon::charge: {   // at its target, else under its carrier (Hover)
        const Mode at=j.t.target ? Mode::approach : Mode::patrol;
        if(j.mode!=at)SetMode(j,at,ms);
        return;
    }
    case Weapon::guns:
        if(j.t.target){Attack(j,arms,pos,nose,lead,height,ms,want,speed,gunsOk,missileOk);return;}
        if(j.escorting){Escort(j,kind,pos,anchor,height,ms,want,speed);return;}
        Circle(j,pos,anchor,height,ms,want,speed);
        return;
    case Weapon::shells:
    case Weapon::drones:
        Circle(j,pos,anchor,height,ms,want,speed);
        return;
    case Weapon::primer:   // flown by PrimerFrame, never here (its kind has no patrol circle)
        return;
    }
}

// Its flight-mates kept off (flight_spread.h Separate): every other wing of its flight on its side flown here, its `want`
// turned off where it would pass one nearer than kSepWant and its speed eased behind one it closes on. Before the ground
// guard (Wing: Guard), which has the last word. A mate's table index orders who gives way (its wing may repeat after a
// loss).
// Two of a formation both on their planned run (PlannedRun: their lanes kLaneGun apart, every other a layer up, made
// where their lanes start: flight_plan.h) are kept apart by the plan and never dodge each other (the user, 2026-11-30:
// 「一批次的飞机同时投弹竟然会互相躲避」); on its locked leg (Sortie::locked) none of its formation moves it. Every
// other aircraft (another flight, the other side; the Arsenal Bird) is traffic: kept off by both their sizes
// (flight_plan.h TrafficWant; the user, 2026-11-30: 「飞机不会自动避让实体，他会直接撞上去」), locked or not.
namespace {
bool PlannedRun(const Jet& j) noexcept {
    return !j.sortie.done && (j.sortie.pass==SortiePass::gunRun || j.sortie.pass==SortiePass::missilePass);
}
// By its body (its mark: jet_internal.h kBodies), so the C-130 transport (a strike role) has its own; anything not a
// plugin jet body (a player's stock helicopter, a plugin helicopter) is light.
flightplan::Size SizeOf(const unsigned char* v) noexcept {
    const float k=v ? BodyMark(v) : 0.0f;
    const PluginBody body=BodyFromMark(k);
    if(body!=PluginBody::jet && body!=PluginBody::playerJet)return flightplan::Size::light;
    if(k>0.0f && k==Row(Body::transportPlane).mark)return flightplan::Size::transport;
    for(const auto& b:kBodies) {
        if(b.mark<=0.0f || k!=b.mark)continue;
        switch(b.role) {
        case Role::arsenal: return flightplan::Size::arsenal;
        case Role::carrier: return flightplan::Size::carrier;
        case Role::gunship: return flightplan::Size::gunship;
        default: return flightplan::Size::light;
        }
    }
    return flightplan::Size::light;
}
bool Traffic(const Kind& k) noexcept {
    if(k.role==Role::drone || k.role==Role::blast || k.role==Role::doll)return false;   // a carrier's swarm: its own
    return k.flight==FlightModel::wing || k.role==Role::arsenal;
}
// The other aircraft in the air not in the jets' table (NoteAirTraffic, from HeliFrame on every machine for every copy):
// the plugin's NPC helicopters and every aircraft a player flies, this machine's or another's (the decision board,
// 2026-11-30). Only kept off: a player's controls are never touched. Each noted this game frame: its position, and its
// velocity measured between two notes; one not noted this frame or the last is gone.
struct AirCraft { const void* v; float pos[3],vel[3]; ULONGLONG at,frame; flightplan::Size size; };
constexpr int kMaxAirTraffic=24;
AirCraft airTraffic[kMaxAirTraffic]{};
OriginShiftHook airTrafficShift([](const float* off) noexcept { for(AirCraft& a:airTraffic)if(a.v)AddOffset(a.pos,off); });
bool AirTrafficLive(const AirCraft& a,ULONGLONG frame) noexcept { return a.v && a.frame+1>=frame; }
}  // namespace
void FlightSeparation(const Jet& j,const float* pos,float* want,float* speed,ULONGLONG ms) noexcept {
    spread::Separation pass(pos,j.m.vel,static_cast<int>(&j-jets));
    const bool hostile=j.hostileBody;
    const bool planned=PlannedRun(j),locked=j.sortie.locked && !j.sortie.done;
    const flightplan::Size mine=j.trafficSize;
    for(int i=0;i<kMaxJets;++i) {
        const Jet& o=jets[i];
        if(&o==&j || !Flown(o,ms))continue;
        const Kind& ok=KindOf(o);
        const bool mate=o.flight==j.flight && o.hostileBody==hostile;
        float room=spread::kSepWant;
        if(mate) {
            if(ok.flight!=FlightModel::wing || locked || (planned && PlannedRun(o)))continue;
        } else {
            if(!Traffic(ok))continue;
            room=flightplan::TrafficWant(mine,o.trafficSize);
        }
        const float* p=reinterpret_cast<const float*>(o.Vehicle()+kPosition);
        pass.Consider(p,o.m.vel,i,room);
    }
    // The helicopters and the players' aircraft: traffic, kept off by both sizes; below every jet's wing, so it gives way
    // in full (Separate's share).
    const ULONGLONG frame=GameFrame();
    for(const auto& a:airTraffic) {
        if(!AirTrafficLive(a,frame) || a.v==j.ref.obj)continue;
        pass.Consider(a.pos,a.vel,-1,flightplan::TrafficWant(mine,a.size));
    }
    float share=1.0f;
    if(pass.Finish(want,&share))*speed*=share;
}

// s a charge drone leads its target by (Rotor): 1 / Hover's vertical gain (its wantV[1]: half the gap a second).
constexpr float kChargeLead=2.0f;

// A rotor craft's step (FlightModel::rotor): kind.alt over its anchor, facing its target: a carrier about its
// station, a charge at its target; leaving, along `want` (Away's way out, climbing). A carrier's nacelles follow
// its thrust; the Arsenal Bird's propellers turn (Props).
void Rotor(Jet& j,const Kind& kind,unsigned char* v,Jet* mother,const float* pos,const float* anchor,const float* want,float height,
           float clear,float hp,float hpMax,float dt,ULONGLONG ms) noexcept {
    float goal[3]={anchor[0],height,anchor[2]},face[3];
    float climb=kHoverClimb,speed=kind.cruise;
    bool faced=false;
    if(j.phase==jetphase::Phase::withdraw)for(int i=0;i<3;++i)goal[i]=pos[i]+want[i]*kHoverLeave;
    else if(kind.weapon==Weapon::charge) {
        // At its target, at the carrier's dock when recalled, or hovering above the assigned area while waiting.
        // At a flyer it climbs as fast as it flies: at half that (12.5 m/s, a doll drone) the flyers it chased kept above
        // it, climbing with it to the game's ceiling, and it never reached them (2026-10-10 log: y 483 -> 985 m in 46 s,
        // 28-110 m under its target; the user: the drones and their carrier are to attack the flyers).
        climb=j.t.target && j.t.flyer ? kind.cruise : kind.cruise*0.5f;
        const float* mp=mother ? reinterpret_cast<const float*>(mother->Vehicle()+kPosition) : nullptr;
        if(j.phase==jetphase::Phase::recover && mp){goal[0]=mp[0];goal[1]=mp[1]-CarrierOf(mother->role).dockBelow;goal[2]=mp[2];}
        else if(j.t.target) {
            // Where the target will be kChargeLead on (its velocity, PickTarget): Hover closes on its goal at half the gap a
            // second, which behind a target moving at v stays 2v off it (26 m under a flyer climbing 13 m/s, outside even
            // the held reach of its charge: Step); led by 1 / that gain it closes in, and over the ground it flies to meet it.
            for(int i=0;i<3;++i)goal[i]=j.t.aim[i]+j.t.tgtVel[i]*kChargeLead;
            // A doll drone comes in kDollRide over the ground there (still within kDollTrigger of a target on it).
            const float under=GroundClearance(goal);
            if(under!=kNoGround && kind.doll && under<kDollRide)goal[1]+=kDollRide-under;
        }
        else{goal[0]=anchor[0];goal[1]=anchor[1]+kThrownHover;goal[2]=anchor[2];}
    } else {
        // The carrier: about its station (CarrierGoal), kMinAlt*2 over the ground there at least.
        faced=kind.weapon==Weapon::drones;
        if(faced)CarrierGoal(j,kind,pos,anchor,height,hp,hpMax,ms,goal,face,&speed);
        const float top[3]={goal[0],goal[1]+600.0f,goal[2]},bottom[3]={goal[0],goal[1]-1500.0f,goal[2]};
        float hit[3];
        if(MapRay(top,bottom,hit)>=0.0f && goal[1]<hit[1]+kMinAlt*2.0f)goal[1]=hit[1]+kMinAlt*2.0f;
    }
    RotorAvoid(j,kind,mother,pos,clear,goal,&speed,ms);
    if(!faced)std::memcpy(face,j.t.target ? j.t.aim : goal,12);
    // A carrier that never hovers (the Arsenal Bird) flies along its track, banking into its turns (Cruise), leaving too.
    if(kind.weapon==Weapon::drones && !CarrierOf(kind.role).hovers)Cruise(j,kind,v,pos,goal,speed,climb,dt);
    else Hover(j,kind,v,pos,goal,face,speed,climb,dt);
    if(kind.pose==Pose::thrusters)Thrusters(j,kind,v,dt,ms);
}

// The weapon its kind fights with, this frame: the fire bytes (only the guns' weapon sets them), and the
// shells and the cannon (GunshipFire) or the drone launches.
void Arm(Jet& j,const Kind& kind,unsigned char* v,const float* pos,const float* nose,const float* lead,bool gunsOk,bool missileOk,
         const Arms& arms,ULONGLONG ms) noexcept {
    if(kind.weapon==Weapon::guns){Fire(j,v,pos,nose,lead,gunsOk,missileOk,arms,ms);return;}
    v[kFireGun]=0;v[kFireMissile]=0;
    if(kind.weapon==Weapon::shells)GunshipFire(j,v,pos,ms);
    else if(kind.weapon==Weapon::drones){LaunchDrones(j,pos,nose,ms);VlsFire(j,kind,pos,arms,ms);}
}

// Once a game frame (JetReap): every entry whose jet is finished is let go of; with JetPilot turned off, every
// jet still flown is deleted (unflown, it would hover on its dummy pilot where it was); the dolls follow their drones.
void Sweep(ULONGLONG ms) noexcept {
    const bool off=!Cfg().jetPilot;
    bool changed=false;
    int left=0;
    for(auto& j:jets) {
        if(!j.ref)continue;
        if(Finished(j)){Release(j);changed=true;continue;}
        if(off && !j.reap){j.reap=true;j.why="JetPilot off";++left;}
    }
    if(left)Log("JET JetPilot off: %d jets deleted",left);
    if(changed)Publish(true);
    DollsFollow();   // after the finished ones went (Release deletes their dolls)
    DollVoices(ms);  // ...heard where they were just posed
    BoosterSweep(ms);
}
}  // namespace

// The weak reference an entry holds on its object's control block (MSVC _Ref_count_base: uses +8, weaks +0xC,
// vtable slot 1 deletes the block; booster.cpp holds its boosters' the same way).
void HoldRef(const ObjRef& r) noexcept { objref::Retain(r.ctrl); }
void DropRef(const ObjRef& r) noexcept { objref::Release(r.ctrl); }

// Still in the scene (objref.h Exists); dead or not: a shot-down jet's wreck is still its entry's (Finished asks kDead).
bool Alive(const ObjRef& r) noexcept { return objref::Exists(r) && Readable(r.obj,kSeats+8); }

// Where the player `r` a follow order came from is (JetCommand's requester), while they are: their object not deleted,
// not dead; else nullptr.
static const float* FollowedAt(const ObjRef& r) noexcept {
    if(!r.obj || !r.ctrl || !Readable(r.ctrl,0x10) || At<long>(r.ctrl,8)<=0)return nullptr;
    const auto o=static_cast<const unsigned char*>(r.obj);
    if(!Readable(o,kPosition+12) || !Readable(o,kDead+1) || At<const void*>(o,kSelfCtrl)!=r.ctrl || (o[kObjFlags]&kObjDeleted) || o[kDead])
        return nullptr;
    return reinterpret_cast<const float*>(o+kPosition);
}

// Entry `j` follows `who` (another machine's player; empty: none, or this machine's player): the old one let go.
static void SetFollow(Jet& j,const ObjRef& who) noexcept {
    DropRef(j.followBy);
    j.followBy=who;
    j.followSeen=false;
    j.escortTrack=jetescort::Track{};
    if(!who.ctrl)return;
    HoldRef(who);
    if(const float* at=FollowedAt(who)){std::memcpy(j.followAt,at,12);j.followSeen=true;}
}

Jet* FindJet(const unsigned char* v) noexcept {
    if(!v)return nullptr;
    const void* const ctrl=At<const void*>(v,kSelfCtrl);
    // The index is maintained by the game thread. Non-game callers
    // and transitions outside a scene period retain the original walk.
    if(stepobj::Period()) {
        const int i=jetSlots.Find(v,[v,ctrl](int slot) {
            return jets[slot].ref.obj==v && jets[slot].ref.ctrl==ctrl;
        });
        return i>=0 ? &jets[i] : nullptr;
    }
    for(auto& j:jets)if(j.ref.obj==v && j.ref.ctrl==ctrl)return &j;
    return nullptr;
}

bool SlotFree() noexcept {
    for(const auto& j:jets)if(!j.ref || Finished(j))return true;
    TableFull();
    return false;
}

void ReleaseEntry(Jet& j) noexcept { Release(j); }

Jet* NewEntry(unsigned char* v,ULONGLONG ms) noexcept {
    Role role=Role::fighter,drones=Role::drone;
    const ObjRef ref=ObjRef::Of(v);
    if(!ref.ctrl || !IsJetVehicle(v,&role,&drones))return nullptr;
    Jet* const j=FreeSlot();
    if(!j)return nullptr;
    *j=Jet{};
    j->ref=ref;jetSlots.Bind(static_cast<std::size_t>(IndexOf(*j)),v);HoldRef(ref);
    j->role=role;j->carrier.drones=drones;j->carrier.gunDrone=GunDroneOf(v);j->carrier.sorties=CarrierOf(role).sorties;j->drone.slot=-1;
    j->trafficSize=SizeOf(v);j->hostileBody=HostileJet(v);
    j->crewless=CrewlessJet(v);
    j->liftFans=LiftFanJet(v);
    j->bornAt=j->modeAt=j->seen=ms;
    j->lastStep=0;   // the first step is a frame long (GameStep)
    return j;
}

void JoinFlight(Jet& j,unsigned flight) noexcept {
    j.flight=flight;j.wing=0;
    for(const auto& o:jets)if(o.ref && &o!=&j && o.flight==flight)++j.wing;
}

bool IsJetVehicle(const unsigned char* v,Role* role,Role* drones) noexcept {
    const float k=BodyMark(v);
    if(BodyFromMark(k)!=PluginBody::jet)return false;
    for(const auto& b:kBodies) {
        if(b.mark<=0.0f || k!=b.mark)continue;
        if(role)*role=b.role;
        if(drones)*drones=b.drones;
        return true;
    }
    return false;
}
bool CrewlessJet(const unsigned char* v) noexcept {
    const float k=BodyMark(v);
    if(BodyFromMark(k)!=PluginBody::jet)return false;
    for(const auto& b:kBodies)if(b.mark>0.0f && k==b.mark)return b.crewless;
    return false;
}
Body GunDroneOf(const void* v) noexcept {
    const auto* const p=static_cast<const unsigned char*>(v);
    const float k=p ? BodyMark(p) : 0.0f;
    if(BodyFromMark(k)!=PluginBody::jet)return Body::drone;
    for(const auto& b:kBodies)if(b.mark>0.0f && k==b.mark)return b.gunDrone;
    return Body::drone;
}
bool LiftFanJet(const unsigned char* v) noexcept {
    const float k=BodyMark(v);
    if(BodyFromMark(k)!=PluginBody::jet)return false;
    for(const Body b:{Body::supCarrier,Body::supBlastCarrier,Body::supDollCarrier})if(k==Row(b).mark)return true;
    return false;
}
bool HostileJet(const unsigned char* v) noexcept {
    const float k=BodyMark(v);
    if(BodyFromMark(k)!=PluginBody::jet)return false;
    for(const auto& b:kBodies)if(b.mark>0.0f && k==b.mark)return b.hostile;
    return false;
}
}  // namespace jet

using namespace jet;

void NoteAirTraffic(const unsigned char* v,bool npcHeli) noexcept {
    if(!v || v[kDead])return;
    if(!npcHeli && !(SeatCount(v)>0 && AnyPlayerIn(SeatAt(const_cast<unsigned char*>(v),0))))return;
    const ULONGLONG ms=GameMs(),frame=GameFrame();
    for(const auto& j:jets)if(j.ref.obj==v && Flown(j,ms))return;   // an NPC jet's: the table's own
    AirCraft* slot=nullptr;
    for(auto& a:airTraffic)if(a.v==v){slot=&a;break;}
    const float* const pos=reinterpret_cast<const float*>(v+kPosition);
    if(slot && AirTrafficLive(*slot,frame)) {
        const float dt=static_cast<float>(ms-slot->at)*0.001f;
        if(dt>0.0f)for(int i=0;i<3;++i)slot->vel[i]=(pos[i]-slot->pos[i])/dt;
    } else {
        if(!slot)for(auto& a:airTraffic)if(!AirTrafficLive(a,frame)){slot=&a;break;}
        if(!slot)return;
        *slot=AirCraft{};slot->v=v;
    }
    if(slot->frame==frame && slot->at==ms)return;   // noted already this frame
    std::memcpy(slot->pos,pos,12);slot->at=ms;slot->frame=frame;slot->size=SizeOf(v);
}

int FaultLog(const char* where,const EXCEPTION_POINTERS* e) noexcept {
    // Any thread (the bullets' pass-through may not be the game thread's): the throttle table under a lock.
    static SRWLOCK lock=SRWLOCK_INIT;
    static struct { const char* where; ULONGLONG at; } seen[32]{};
    const ULONGLONG now=GetTickCount64();
    AcquireSRWLockExclusive(&lock);
    decltype(&seen[0]) s=nullptr;
    for(auto& x:seen)if(x.where==where || !x.where){s=&x;break;}   // its slot, else the first free one
    if(!s)s=&seen[0];   // more sites than slots: the first one is shared
    if(s->where!=where){s->where=where;s->at=0;}
    const bool quiet=s->at && now-s->at<5000;
    if(!quiet)s->at=now;
    ReleaseSRWLockExclusive(&lock);
    if(quiet)return EXCEPTION_EXECUTE_HANDLER;
    const auto r=e->ExceptionRecord;
    const auto at=static_cast<const unsigned char*>(r->ExceptionAddress);
    Log("FAULT in %s: %08lX at %p (EDF+%llX)",where,r->ExceptionCode,at,static_cast<unsigned long long>(at-image));
    return EXCEPTION_EXECUTE_HANDLER;
}

// The NPC jets' flares (the user, 2026-10-05: the NPC jets drop them too): every kNpcFlareLookMs a jet with a missile
// homing on it (missile.cpp MissileHoming) drops a pair with kNpcFlareReact, at most one every kNpcFlareGapMs, while it
// has pairs (Jet::flares); its burning flares are drawn (booster.cpp FlareFlames).
constexpr ULONGLONG kNpcFlareLookMs=500,kNpcFlareGapMs=1500;
constexpr float kNpcFlareReact=0.6f,kNpcFlareRadius=20.0f,kNpcFlareBack=8.0f,kNpcFlareSide=12.0f,kNpcFlareKeep=0.6f;
// A map DECOY order (Jet::flareNow, JetCommand) drops a pair the next frame, missile or not, while it has pairs.
void NpcFlares(Jet& j,unsigned char* v,const float* pos,const float* nose,ULONGLONG ms) noexcept {
    static unsigned seed=0x85EBCA6Bu;
    const bool ordered=j.flareNow && j.flares>0;
    j.flareNow=false;
    if(ordered || (j.flares>0 && ms-j.flareLook>=kNpcFlareLookMs && ms-j.flareAt>=kNpcFlareGapMs)) {
        j.flareLook=ms;
        seed=seed*1664525u+1013904223u;
        if(ordered || (MissileHoming(pos,kNpcFlareRadius) && static_cast<float>(seed>>8)/16777216.0f<kNpcFlareReact)) {
            j.flares--;j.flareAt=ms;
            const float* m=reinterpret_cast<const float*>(v+kMatrix);
            float right[3]={m[0],m[1],m[2]};
            Normalize(right);
            for(int side=-1;side<=1;side+=2) {
                float at[3],vel[3];
                for(int i=0;i<3;++i){at[i]=pos[i]-nose[i]*kNpcFlareBack;vel[i]=j.m.vel[i]*kNpcFlareKeep+right[i]*kNpcFlareSide*static_cast<float>(side);}
                FlareDrop(v,at,vel,nose,side<0);
            }
            if(ordered)Log("JET v=%p flares by a map order (%d pairs left)",v,j.flares);
            else if(Cfg().debug)Log("JET v=%p flares at a missile (%d pairs left)",v,j.flares);
        }
    }
    float at[8][3],vel[8][3];
    const int n=FlaresOf(v,at,vel,8);
    if(n || j.flares<4)FlareFlames(v,at,vel,n,ms);
}

namespace {
// The player at the gunship's gun (playerjet_crew.inc): held for them as a jet the player flies is (jet::ResumeNpc,
// playerjet_board.inc Held): its fuel clock stands (the frame's time added to its birth, as ResumeNpc adds a held
// stretch), it does not withdraw (Leave not asked; a withdrawal begun before they boarded called off) and is not
// deleted (JetReap); its NPC pilot flies on.
void GunnerHold(Jet& j,ULONGLONG ms) noexcept {
    if(j.seen && ms>j.seen)j.bornAt+=ms-j.seen;
    if(j.phase!=jetphase::Phase::withdraw)return;
    j.reap=false;j.why=nullptr;
    EnterPhase(j,jetphase::Event::resume,ms);
    Log("JET v=%p withdrawal called off: the player is at its gun",j.Vehicle());
}

// The gunner's pylon turn: round the point they last shelled, else the call's own point (a launched one's strike point),
// else where they boarded (a placed or following one works round the player, and the player is aboard).
const float* GunnerAnchor(const Jet& j,const GunnerOrder& o) noexcept {
    return o.centred ? o.at : j.launched ? j.anchor : o.home;
}

constexpr ULONGLONG kCommandSeenMs=500;   // game ms: a jet JetFrame stepped this recently is flown by the plugin now

// A jet a map command reaches: the friendly side's, flown by the plugin's NPC now (JetFrame stamped it just now: not one
// the player flies or that is called down for them), not withdrawing or being deleted, not a
// carrier's drone (its carrier sends it) nor a Primer creature.
bool Commandable(const Jet& j,ULONGLONG ms) noexcept {
    if(!j.ref || j.reap || j.supportPending || j.supportMetadata || !Alive(j.ref) || IsPrimer(j) || MotherOf(j))return false;
    // A ferry takes none: its point is its drop's (transport.cpp keeps the stick's), a new one would carry the soldiers off.
    // Nor one withdrawing (MotherOf: a carrier's drone, the only one that recovers, is out already).
    if(j.phase!=jetphase::Phase::fly || ms-j.seen>kCommandSeenMs)return false;
    const unsigned char* v=j.Vehicle();
    return CommandVehicleLive(j.ref) && !HostileJet(v) && !PlayerJetHolds(v);
}
}  // namespace

int JetCommandUnits(CommandUnit* out,int most) noexcept {
    int n=0;
    __try {
        const ULONGLONG ms=GameMs();
        for(const auto& j:jets)
            if(n<most && Commandable(j,ms) &&
               ReadCommandUnit(j.ref,KindOf(j).name,j.focus ? Command{Order::focus,{0.0f,0.0f,0.0f}} : j.cmd,true,&out[n])) {
                out[n].high=j.high;
                out[n].sprints=KindOf(j).flight!=FlightModel::rotor;   // a wing's afterburner (a rotor carrier has none)
                out[n].decoys=j.flares>0;
                out[n].withdraws=j.launched;   // a call's (jet_spawn.cpp): WITHDRAW flies it off (SupportWithdrawVehicle)
                ++n;
            }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return n;
}

bool JetFliesItself(const void* vehicle) noexcept {
    const Jet* const j=FindJet(static_cast<const unsigned char*>(vehicle));
    // The range can create these AI creatures without a seated rider. The
    // first frame creates the jet record, so the mark must work before FindJet.
    return (j && FliesItself(*j)) || (Cfg().primer && IsPrimerVehicle(vehicle));
}

namespace {
// Whether `focus` is among the enemies of jet `v` now (a focus order's target, as npcai.cpp checks a squad's).
struct FocusSeen { ObjRef focus; bool seen; };
void SeeFocus(void* ctx,const void* object,const float*) noexcept {
    auto& f=*static_cast<FocusSeen*>(ctx);
    if(f.focus.Is(object))f.seen=true;
}
}  // namespace

// The map's orders (mapcmd.cpp Give). guard / follow / release: ApplyMapCommand. focus: `focus` (the enemy the player
// marked) attacked first, its order kept (ApplyMapFocus); refused when that is no enemy of it now.
// A ferry (transport.cpp, the paratroop plane): its command point `at` (ApplyMapCommand's guard), flown at kFerryAlt over
// it, no target taken (jetphase::Phase::ferry), in passes along the straight line through it along `heading` (the heading its plan
// brought it in on), each end off the map (support_entry.h MakePassLine, ferry_line.h). Its stick jumps over the point
// (transport.cpp); JetFerryDone then lets it fly on to the end of that pass, where it is deleted (JetFrame reaps it; its
// crew first: support_dispatch.cpp Retire). The same point again (the deployment's Assign after BoardAirborne): kept as
// it is.
bool JetFerry(const void* vehicle,const float* at,const float* heading) noexcept {
    __try {
        Jet* const j=FindJet(static_cast<const unsigned char*>(vehicle));
        if(!j || !at || !heading || j->reap)return false;
        if(j->phase==jetphase::Phase::ferry && j->ferryLine.at[0]==at[0] && j->ferryLine.at[1]==at[1] && j->ferryLine.at[2]==at[2])
            return true;
        const ArrivalFrame frame=FrameFor(at,NearDrawDistance());
        support::PassLine line;
        if(!support::MakePassLine(frame.area,frame.reach,at,heading,FerryTurn(KindOf(*j)),line)) {
            Log("JET v=%p ferry to (%.0f,%.0f,%.0f): no line along (%.2f,%.2f) with room to turn off the map at both ends",vehicle,
                at[0],at[1],at[2],heading[0],heading[2]);
            return false;
        }
        // On its way out (withdrawing, recovering) it takes none (it used to set its ferry flag, which its way out overrode).
        if(!EnterPhase(*j,jetphase::Event::ferry,GameMs())) {
            Log("JET v=%p ferry to (%.0f,%.0f,%.0f): %s, not a ferry",vehicle,at[0],at[1],at[2],jetphase::Name(j->phase));
            return false;
        }
        j->ferryLine=line;j->ferryPass=ferry::Pass{};
        ApplyMapCommand(*j,Command{Order::guard,{at[0],at[1],at[2]}},GameMs());
        Log("JET v=%p ferry to (%.0f,%.0f,%.0f), %.0f m over it: passes along (%.2f,%.2f) from %.0f to %.0f m of it",vehicle,at[0],at[1],
            at[2],kFerryAlt,line.dir[0],line.dir[2],line.lo,line.hi);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool JetFerryDone(const void* vehicle) noexcept {
    __try {
        Jet* const j=FindJet(static_cast<const unsigned char*>(vehicle));
        if(!j || j->phase!=jetphase::Phase::ferry || j->reap)return false;
        if(!j->ferryPass.done)Log("JET v=%p ferry: stick out, on along the line (%+d) to its end off the map",vehicle,j->ferryPass.dir);
        j->ferryPass.done=true;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool JetWithdrawNow(const void* vehicle,const char* why) noexcept {
    __try {
        Jet* const j=FindJet(static_cast<const unsigned char*>(vehicle));
        if(!j || j->reap)return false;
        if(j->phase!=jetphase::Phase::withdraw)Withdraw(*j,why ? why : "ordered",GameMs());
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// A Dreadnought's hangar (dreadnought_hangar.inc) holds one of its fighters: this frame's motion is the hangar's.
bool JetHangarHold(unsigned char* v,const float* vel,const float* omega) noexcept {
    __try {
        Jet* const j=FindJet(v);
        if(!j || j->reap || v[kDead])return false;
        if(!j->held)Log("JET v=%p held by its hangar",v);
        const ULONGLONG ms=GameMs();
        if(j->held && j->seen && ms>j->seen)j->bornAt+=ms-j->seen;   // no fuel spent while held (GunnerHold's way)
        j->held=true;j->heldFrame=GameFrame();j->seen=ms;
        for(int i=0;i<3;++i){j->m.vel[i]=vel[i];j->m.omega[i]=omega[i];}
        j->m.ready=true;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// ...lets it go: it flies on from its motion now (its own flight, an escort; a player's as they fly it).
void JetHangarRelease(unsigned char* v) noexcept {
    __try {
        Jet* const j=FindJet(v);
        if(!j || !j->held)return;
        j->held=false;j->escort=true;
        if(jetphase::Leaving(j->phase))EnterPhase(*j,jetphase::Event::resume,GameMs());
        j->modeAt=GameMs();
        Log("JET v=%p let go by its hangar at %.0f m/s",v,Len(j->m.vel));
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
// ...takes it in: deleted where it is (down its lift, out of sight), as a reaped jet is (JetReap).
void JetHangarStow(unsigned char* v) noexcept {
    __try {
        Jet* const j=FindJet(v);
        if(!j || j->reap)return;
        j->reap=true;j->why="stowed in its hangar";
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
// Its velocity as its flight (or its hangar) last sent it.
bool JetMotion(const void* vehicle,float* vel) noexcept {
    __try {
        const Jet* const j=FindJet(static_cast<const unsigned char*>(vehicle));
        if(!j || !std::isfinite(j->m.vel[0]+j->m.vel[1]+j->m.vel[2]))return false;
        std::memcpy(vel,j->m.vel,12);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// Whether it is on its way out (withdrawing: its fuel, its hull or its stores gone; or recovering).
bool JetLeaving(const void* vehicle) noexcept {
    __try {
        const Jet* const j=FindJet(static_cast<const unsigned char*>(vehicle));
        return j && !j->reap && jetphase::Leaving(j->phase);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool JetCommand(const void* vehicle,const Command& c,const ObjRef& focus,const ObjRef& requester) noexcept {
    __try {
        Jet* const j=FindJet(static_cast<const unsigned char*>(vehicle));
        if(!j || !Commandable(*j,GameMs()))return false;
        // Follow whom: another machine's player (online, the order run here) held; this machine's player none (player.pos).
        const bool remote=c.order==Order::follow && requester.obj && requester.obj!=PlayerHuman();
        if(remote && !FollowedAt(requester))return false;
        if(c.order==Order::focus) {
            FocusSeen seen{focus,false};
            if(!focus || !VisitEnemies(j->Vehicle(),&SeeFocus,&seen) || !seen.seen)return false;
            ApplyMapFocus(*j,focus,GameMs());
            Log("JET v=%p map command: focus %p",vehicle,focus.obj);
            return true;
        }
        // The Broken Arrow states (mapcmd_logic.h): each its own, the order it works round kept.
        if(c.order==Order::altitude) {
            if(c.param>mapcmd::kAltitudeHigh)return false;
            j->high=c.param==mapcmd::kAltitudeHigh;j->heightOrdered=true;
            Log("JET v=%p map command: altitude %s",vehicle,j->high ? "high" : "low");
            return true;
        }
        if(c.order==Order::sprint) {
            if(KindOf(*j).flight==FlightModel::rotor)return false;
            j->burnUntil=GameMs()+mapcmd::kSprintMs;
            Log("JET v=%p map command: afterburner for %llu ms",vehicle,static_cast<unsigned long long>(mapcmd::kSprintMs));
            return true;
        }
        if(c.order==Order::decoy) {
            if(j->flares<=0)return false;
            j->flareNow=true;
            return true;
        }
        if(c.order!=Order::none && c.order!=Order::guard && c.order!=Order::follow)return false;
        ApplyMapCommand(*j,c,GameMs());
        SetFollow(*j,remote ? requester : ObjRef{});
        Log("JET v=%p map command: %s%s (%.0f,%.0f,%.0f)",vehicle,c.order==Order::guard ? "guard" : c.order==Order::follow ? "follow" : "release",
            remote ? " (another machine's player)" : "",c.at[0],c.at[1],c.at[2]);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

#include "jet_dispatch.inc"

void JetVehicle(unsigned char* v) noexcept {
    if(!HooksOk() || !Heli506Vtable(At<const void*>(v,0)))return;
    if(!Cfg().perfProbe || !perfprobe::work::gameThread){JetPilotStep(v);return;}
    static unsigned seed=46283;
    seed=seed*1664525u+1013904223u;
    const bool was=perfprobe::work::sampleAir;
    perfprobe::work::sampleAir=(seed>>29)==0;
    __try {JetPilotStep(v);} __finally {perfprobe::work::sampleAir=was;}
}

void JetFrame(unsigned char* v) noexcept {
    using perfprobe::work::Air;
    perfprobe::work::AirClock timer;
    if(!HooksOk())return;
    Jet* const staged=FindJet(v);
    if(staged && staged->supportDrone && staged->supportPending) {
        v[kFireGun]=0;v[kFireMissile]=0;staged->m.ready=false;staged->seen=GameMs();return;
    }
    // Its hangar holds it (dreadnought_hangar.inc): no flight, no fire of its own.
    if(staged && staged->held && staged->heldFrame+1>=GameFrame()) {
        v[kFireGun]=0;v[kFireMissile]=0;staged->seen=GameMs();staged->m.ready=true;
        Put<float>(v,kInLateral,0.0f);Put<float>(v,kInForward,0.0f);Put<float>(v,kInYaw,0.0f);
        Put<float>(v,kInThrottle,1.0f);Put<float>(v,kInW,1.0f);
        return;
    }
    // A metadata parent never owns a real local player's control; playerjet.cpp flies that player's carrier.
    if(PlayerJetHolds(v)){JetPilotOff(v);return;}
    if(staged && ((staged->supportMetadata && !CarrierMetadataReady(*staged,GameMs())) ||
                  (staged->supportDrone && !OnlineRunsHere(v)))) {
        // Registered remote copies keep native network physics and no local AI or latched fire.
        v[kFireGun]=0;v[kFireMissile]=0;staged->m.ready=false;staged->seen=GameMs();return;
    }
    const ULONGLONG ms=GameMs();
    Publish(false);
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    Jet* j=FindJet(v);
    if(!j)j=CrewPlaced(v,pos,ms);
    if(!j)return;   // kMaxJets flying: this one is not taken over (FreeSlot logged it)
    // The player at the gunship's gun, its NPC pilot flying on (playerjet_crew.inc): held for them as the pilot seat
    // is (GunnerHold), its pylon turn round the point they shell (GunnerAnchor), its own gun theirs.
    GunnerOrder crewOrder{};
    const bool gunner=PlayerGunnerOrder(v,&crewOrder);
    if(gunner)GunnerHold(*j,ms);
    j->seen=ms;
    FarRender(*j,v);
    Put<float>(v,kAreaInset,kNoInset);
    const float gone=WorldHalf()-kWorldGoneIn;
    if(std::fabs(pos[0])>gone || std::fabs(pos[2])>gone) {
        if(!j->reap)Log("JET v=%p at the world's edge (%.0f,%.0f): deleting",v,pos[0],pos[2]);
        j->reap=true;
    }
    const float dt=GameStep(j->lastStep ? ms-j->lastStep : 0);   // a slow frame moves the world no more than 1/60 s
    j->lastStep=ms;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    float nose[3]={m[8],m[9],m[10]};
    if(!Normalize(nose)){nose[0]=0;nose[1]=0;nose[2]=1;}
    // The stock input stays out of it: rotor spinning, no stick.
    Put<float>(v,kInLateral,0.0f);Put<float>(v,kInForward,0.0f);Put<float>(v,kInYaw,0.0f);
    Put<float>(v,kInThrottle,1.0f);Put<float>(v,kInW,1.0f);
    if(j->drone.blastAt){Blast(*j,v,ms);return;}
    if(IsPrimer(*j)){PrimerFrame(*j,v,pos,dt,ms);return;}   // the Primer creatures: enemies, flown by primer.cpp

    const Kind& kind=KindOf(*j);
    timer.Mark(Air::JetStart);
    Arms arms=ReadArms(v);
    j->burden=BurdenOf(BodyMark(v),arms.stores,arms.storeCount,SeatedCrewMass(v));
    SetLoadPreference(*j,kind,arms);
    timer.Mark(Air::Stores);
    const bool follow=player.at && ms-player.at<10000;
    // A drone works round its launch assignment, a launched jet round its strike point, a placed one guards the
    // player. Each withdraws away from the player (`viewer`), so it is deleted out of their sight.
    Jet* const mother=MotherOf(*j);
    if(j->escort && follow && !gunner)std::memcpy(j->anchor,player.pos,12);   // the player aboard: player.pos is its own
    if(j->followBy.ctrl) {   // another machine's player it was told to follow: where they are, while they are
        const float* at=FollowedAt(j->followBy);
        j->followSeen=at!=nullptr;
        if(at)std::memcpy(j->followAt,at,12);
    }
    // The player's carrier sends its drones to a point (PlayerLaunchDrone): they work round that.
    const bool ordered=mother && mother->carrier.ordered;
    // The Arsenal Bird's escorts (EscortsMother) work round it, wherever it flies.
    const float* anchor=gunner ? GunnerAnchor(*j,crewOrder) : ordered ? mother->carrier.order :
                        mother ? (EscortsMother(*j,*mother) ? reinterpret_cast<const float*>(mother->Vehicle()+kPosition) : j->anchor) :
                        CommandAnchor(*j,follow,follow && !j->launched && !SteelTideActive() ? player.pos : j->anchor);
    const float* viewer=follow ? player.pos : mother ? reinterpret_cast<const float*>(mother->Vehicle()+kPosition) : anchor;
    // Worked round from inside its soft edge (airbound.h): a strike point, a guard post or a commanded point out past it
    // is taken in by its patrol circle, so the circle and the fight round it stay in.
    float anchorIn[3];
    anchor=SoftAnchor(*j,anchor,anchorIn);
    // Escorting the player it follows (jet_escort.h): a follow order's player while seen, or its call's follow variant's
    // once handed back (support_dispatch.cpp AirArrival: Order::none); a winged jet's guns alone (a gunship's shells and a
    // carrier's drones keep their circle round the point they work).
    j->escorting=!gunner && !mother && kind.weapon==Weapon::guns && kind.flight==FlightModel::wing &&
                 (j->cmd.order==Order::follow ? (j->followBy.ctrl ? j->followSeen : follow) : j->cmd.order==Order::none && j->escort && follow);
    if(j->escorting)jetescort::Observe(j->escortTrack,anchor,ms);
    const float hp=At<float>(v,kHp),hpMax=At<float>(v,kHpMax);
    if(!gunner)Leave(*j,kind,arms,mother,hp,hpMax,ms);   // held for the player at the gun: no withdrawal
    const float was[3]={j->m.vel[0],j->m.vel[1],j->m.vel[2]};
    const bool walled=Sense(*j,pos,ms);
    if(walled)LogImpact("JET",v,pos,was);   // what held it back (impact.cpp)

    timer.Mark(Air::Orders);
    // The target and its motion.
    const float targetRange=ordered ? kOrderRange : j->reach>0.0f ? j->reach : TargetRange(kind);
    float runAnchor[3]{};
    const float* targetAnchor=anchor;
    if(j->sortie.runHalf>0.0f) {
        const auto& line=j->sortie.line;
        // Its targets where its nose is on the line (the strafe's lead ahead), not under it: those its guns, rockets and
        // missiles can reach.
        const float along=Clamp(sortie::Along(line,pos)+j->sortie.strafeLead,-j->sortie.runHalf,j->sortie.runHalf);
        for(int i=0;i<3;++i)runAnchor[i]=line.at[i]+line.dir[i]*along;
        targetAnchor=runAnchor;
    }
    const bool moving=j->sortie.pass==SortiePass::none && !j->focus && MapCommandMoving(*j,pos,anchor,targetRange);
    const bool sweep=j->sortie.pass==SortiePass::airSweep && !j->sortie.done;
    if(sweep) {
        for(int i=0;i<arms.storeCount;++i) {
            const Store& store=arms.stores[i];
            if(store.spec->role==StoreRole::air && store.ammo>0 && store.locked>0)
                arms.sweepLock[i]=WeaponLockObject(store.weapon);
        }
    }
    if(!moving && j->phase==jetphase::Phase::fly && j->mode!=Mode::takeoff)
        PickTarget(*j,v,pos,targetAnchor,targetRange,dt,ms,sweep ? &arms : nullptr);
    else j->t.target=nullptr;
    if(j->t.target) {
        const float to[3]={j->t.aim[0]-pos[0],j->t.aim[1]-pos[1],j->t.aim[2]-pos[2]};
        PickStore(arms,j->t.flyer,Len(to),sweep ? j->t.target : nullptr);
    }
    if(kind.weapon==Weapon::charge && j->t.target && !jetphase::Leaving(j->phase)) {
        // Its run at the target (airchase::Step): within its trigger it goes off; held off it (by its body, from any side)
        // within its charge's blast, as well; farther out it keeps after it.
        const float to[3]={j->t.aim[0]-pos[0],j->t.aim[1]-pos[1],j->t.aim[2]-pos[2]};
        const float d=Len(to),held=std::fmin(kind.trigger*kTriggerHeld,kind.blast);
        const airchase::Verdict verdict=airchase::Step(j->t.closing,j->t.target,d,kind.trigger,held,walled,ms);
        if(verdict==airchase::Verdict::detonate){Detonate(*j,mother,d,ms);Blast(*j,v,ms);return;}
    }
    float lead[3];
    if(j->t.target)Lead(pos,j->t.aim,j->t.tgtVel,arms,lead);
    else std::memcpy(lead,pos,12);

    // Guidance, then the flight its kind flies.
    timer.Mark(Air::Select);
    const float clear=GroundClearance(pos);
    timer.Mark(Air::Clearance);
    const float base=j->t.target && !j->t.flyer ? j->t.aim[1] : anchor[1];
    const float height=base+(j->phase==jetphase::Phase::ferry ? kFerryAlt : mapcmd::JetOver(kind.alt,j->high));
    float want[3]={nose[0],0,nose[2]},speed=kind.cruise;
    bool gunsOk=false,missileOk=false;
    Guide(*j,kind,arms,mother,pos,nose,anchor,viewer,lead,height,clear,walled,ms,want,&speed,&gunsOk,&missileOk);
    timer.Mark(Air::Guidance);
    if(kind.flight==FlightModel::wing && j->mode!=Mode::takeoff)FlightSeparation(*j,pos,want,&speed,ms);   // its mates kept off
    timer.Mark(Air::Formation);
    // SPRINT (the map's Z): its afterburner -- the speed it asks for raised past its saturated thrust (Wing: JetFlames burns).
    if(ms<j->burnUntil && kind.flight!=FlightModel::rotor)speed*=mapcmd::kAfterburnerSpeed;
    if(kind.flight==FlightModel::rotor)Rotor(*j,kind,v,mother,pos,anchor,want,height,clear,hp,hpMax,dt,ms);
    else Wing(*j,kind,v,pos,clear,nose,want,speed,dt,ms);
    HoldOffGround(*j,pos,clear,dt,ms);
    timer.Mark(Air::JetMotion);
    j->m.ready=true;
    BayFrame(*j,pos);
    // HOLD FIRE (the map's H; mapcmd.h UnitHoldsFire): it flies and aims as ever, and nothing of its own leaves it until
    // it is hurt -- guns, missiles, rockets, bombs, shells, drones, a sortie's stores.
    const bool holding=!gunner && UnitHoldsFire(v);
    if(gunner || holding){j->t.lockAt=0;v[kFireGun]=0;v[kFireMissile]=0;}   // the gun is the player's (playerjet_crew.inc GunnerFire)
    else Arm(*j,kind,v,pos,nose,j->sortie.strafing ? j->sortie.shotPoint : lead,gunsOk,missileOk,arms,ms);
    if(!gunner && !holding && j->phase!=jetphase::Phase::withdraw)SortieFire(*j,v,pos,arms,ms);   // a sortie's bombs (jet_sortie.cpp)
    NpcFlares(*j,v,pos,nose,ms);
    timer.Mark(Air::JetEnd);
    if(Cfg().debug && ms-j->loggedAt>1000) {
        j->loggedAt=ms;
        JetLog(*j,v,pos,arms,speed,clear,ms);
        if(!j->barrelsLogged)j->barrelsLogged=JetBarrelLog(v,pos);
    }
}

// A reaped jet's NPC pilot is put off and the jet deleted only once the game has taken it as empty: its team then
// 5 (nobody's vehicle, the stock emptied-vehicle step: 0x118A4B0 state, then SetTeam(5, registered), 0x5E6548 /
// 0x5E7AE3), or kReapSettleFrames after the kick. The delete (0x118A1B0) takes the object out of its team's set
// (vtable +0x40, 0x54A290: team -1) while it lives on until the manager frees it; a kick in the same frame had the
// emptied step run after it and register the deleted jet in team 5's set again, where its address stayed once it
// was freed: the next walk of team 5 (the on-foot board prompt) read freed memory (crash 2026-10-05 00:19, a jet
// deleted at the world's edge).
constexpr ULONGLONG kReapSettleFrames=30;

namespace {
// Who is aboard: the player in any seat, else an NPC in any, else nobody.
Rider Aboard(unsigned char* v) noexcept {
    Rider r=Rider::none;
    for(unsigned i=0;i<SeatCount(v);++i) {
        const Rider s=SeatRider(SeatAt(v,i));
        if(AnyPlayerIn(SeatAt(v,i)))return Rider::player;   // a player of any machine: never deleted under them
        if(s==Rider::dummy)r=s;
        else if(s==Rider::other)return s; // a real soldier aboard must never be deleted with the aircraft
    }
    return r;
}
}  // namespace

void JetReap(const void* self) noexcept {
    const ULONGLONG ms=GameMs();
    static ULONGLONG frame=~0ull;
    const ULONGLONG f=GameFrame();
    // Reap once per step. The current input owner is never deleted here;
    // revisit only that owner on the next vehicle if its retirement is due.
    static const void* deferred=nullptr;
    const bool sweepAll=f!=frame;
    if(sweepAll){frame=f;Publish(false);Sweep(ms);deferred=nullptr;}
    else if(!deferred || deferred==self)return;
    const void* only=deferred;
    deferred=nullptr;
    bool changed=false;
    for(auto& j:jets) {
        if(!j.ref || !j.reap || (!sweepAll && j.ref.obj!=only))continue;
        if(j.ref.obj==self){deferred=self;continue;}
        // Only the same object, still there: one destroyed meanwhile is the game's (its entry just goes).
        unsigned char* const v=j.Vehicle();
        if(Alive(j.ref) && !v[kDead] && crew::BodyOf(v)==PluginBody::jet) {
            // A support deployment's (its real crew with it) is retired by the dispatcher that made them
            // (support_dispatch.cpp Retire, from SupportAircraftLeft); its entry stays until that delete.
            if(j.supportDrone || SupportAircraftOwned(v))continue;
            // Its riders off first (the gunship's gunner too), the delete only once the jet has taken itself as empty
            // (see kReapSettleFrames); never with the player in any of its seats.
            const Rider aboard=Aboard(v);
            if(aboard!=Rider::none) {
                if(aboard==Rider::other && SteelTideActive() && j.phase==jetphase::Phase::withdraw &&
                   RetireFlightCrew(v)) {
                    j.emptyFrame=f;
                    if(Cfg().debug)Log("JET v=%p retired mission crew, waiting for empty hull",v);
                }
                if(aboard==Rider::dummy && !j.emptyFrame) {
                    for(unsigned i=0;i<SeatCount(v);++i)
                        if(SeatRider(SeatAt(v,i))==Rider::dummy)reinterpret_cast<KickFn>(image+kSeatKick)(v,SeatAt(v,i));
                    j.emptyFrame=f;
                }
                continue;   // a player aboard (or the NPC not off yet): no delete under them
            }
            if(j.emptyFrame && At<std::int32_t>(v,kTeam)!=kTeamVehicle && f-j.emptyFrame<kReapSettleFrames)continue;
            PvpForgetSupportObject(j.ref);
            reinterpret_cast<DeleteFn>(image+kDelete)(v);
            Log("JET v=%p gone (deleted%s%s)",v,j.why ? ": " : "",j.why ? j.why : "");
        }
        Release(j);
        changed=true;
    }
    if(changed)Publish(true);
}

// The jet handed back to its NPC pilot (playerjet_board.inc: the player left it in the air, the catch or the hail ran
// out), flying at `vel`. Its flight starts afresh from there; its fuel clock stood while the plugin did not fly it (the
// time since it last did is added to its birth: fuel, a sortie's time and a drone's sortie count on), so it goes back
// to its call with what it had, under its own rules (Leave: low on fuel or HP, out of ammo, it withdraws); its drones'
// orders are dropped (they work round the carrier again); a bomber whose run is not over flies it again. Mode: as it
// was when withdrawing, bombing or going back to its carrier, else patrol (takeoff off the ground).
void jet::ResumeNpc(unsigned char* v,const float* vel) noexcept {
    // Its real pilot aboard, or a drone of the plugin's (no one sits in it: FliesItself); run here either way.
    const bool piloted=NpcDriver(v) && SeatRider(SeatAt(v,0))==Rider::other;
    if((!piloted && !JetFliesItself(v)) || !OnlineRunsHere(v))return;
    const ULONGLONG ms=GameMs();
    Jet* const j=FindJet(v);
    if(!j)return;   // its first frame with its pilot makes the entry (CrewPlaced)
    if(j->supportMetadata && !CarrierMetadataReady(*j,ms))return;
    if(ms>j->seen)j->bornAt+=ms-j->seen;
    j->seen=ms;j->lastStep=0;
    std::memcpy(j->m.vel,vel,12);
    std::memset(j->m.omega,0,12);std::memset(j->m.acc,0,12);
    j->m.ready=false;j->m.prevAt=0;j->m.blockedFor=0;
    j->t.target=nullptr;j->t.lockAt=0;j->t.lockSeen=0;
    j->carrier.ordered=false;
    if(!jetphase::Leaving(j->phase) && j->mode!=Mode::bomb) {
        const float clear=GroundClearance(reinterpret_cast<const float*>(v+kPosition));
        SetMode(*j,clear!=kNoGround && clear<kTakeoffClear ? Mode::takeoff : Mode::patrol,ms);
    }
    Log("JET v=%p back to its NPC pilot: %s, %.0f m/s, %.0f s of its fuel flown",v,
        jetphase::Leaving(j->phase) ? jetphase::Name(j->phase) : kModeNames[static_cast<int>(j->mode)],Len(vel),
        static_cast<float>(ms-j->bornAt)*0.001f);
    Publish(true);
}

// One of ours the player boarded that has no entry: a mission placed it empty (testrange/gen.py plan.vehicles), so no
// NPC pilot ever sat in it and JetFrame never made one (CrewPlaced runs on its pilot's first frame). What the player's
// flight reads off the entry was missing: a rotor craft's hover (playerjet_board.inc HoverStep: no entry, it never
// lifted), a carrier's drones (DronesLeft 0), and a jet left in the air came back to an NPC in takeoff mode at 200 m/s.
// Made now as a placed jet's (its fuel clock stands while the player holds it: ResumeNpc). nullptr: not one of our jets,
// JetPilot off (Sweep would delete it at once), kMaxJets.
jet::Jet* jet::Adopt(unsigned char* v) noexcept {
    if(Jet* j=FindJet(v))return j;
    if(!HooksOk() || !Cfg().jetPilot)return nullptr;
    Jet* const j=CrewPlaced(v,reinterpret_cast<const float*>(v+kPosition),GameMs());
    if(j)Log("JET v=%p: its entry made for the player who boarded it empty",v);
    return j;
}

// A new mission (mission.cpp MissionStart): every entry, doll and learned wall of the last one is forgotten.
// Its objects are not touched (their bays' destructors, their Delete): they went with that mission. The weak
// reference each entry holds is dropped: it is what kept the control block alive (HoldRef), so the block is
// still there to drop it from, and keeping it would leak the block every mission.
void ResetJets() noexcept {
    ResetSupportDrones();
    for(auto& j:jets){
        PvpForgetSupportObject(j.ref);DropRef(j.followBy);DropRef(j.ref);
        jetSlots.Bind(static_cast<std::size_t>(IndexOf(j)),nullptr);j=Jet{};
    }
    ResetCorpses();
    ResetDolls();
    ResetWalls();
    ResetTargets();
    ResetFlights();
    ResetShells();
    Publish(true);
}

// Whether a jet has `target` in its missile lock now: its nose came onto it within the missile cone (Aim::lockAt, set
// by jet_combat.cpp Fire). Only enemies make the player's jet their target: the player's lock warning (playerjet.cpp).
bool jet::LockingOn(const void* target) noexcept {
    if(!target)return false;
    for(const auto& j:jets)if(j.ref && j.t.target==target && j.t.lockAt && Alive(j.ref))return true;
    return false;
}

int jet::LockersOf(const void* target,float (*at)[3],int most) noexcept {
    int n=0;
    if(!target)return 0;
    for(const auto& j:jets)
        if(n<most && j.ref && j.t.target==target && j.t.lockAt && Alive(j.ref))std::memcpy(at[n++],j.Vehicle()+kPosition,12);
    return n;
}

int jet::BreakLocks(const void* target,float chance) noexcept {
    static unsigned seed=0x9E3779B9u;
    int broke=0;
    for(auto& j:jets) {
        if(!j.ref || j.t.target!=target || !j.t.lockAt || !Alive(j.ref))continue;
        seed=seed*1664525u+1013904223u;
        if(static_cast<float>(seed>>8)/16777216.0f<chance){j.t.lockAt=0;++broke;}   // the lock starts over
    }
    return broke;
}

bool IsJet(const void* vehicle) noexcept {
    return IsJetVehicle(static_cast<const unsigned char*>(vehicle),nullptr,nullptr);
}

void JetPropellers(unsigned char* vehicle) noexcept {
    Role role{};
    if(!IsJetVehicle(vehicle,&role,nullptr))return;
    const bool carrier=KindOf(role).pose==Pose::props;
    if(carrier || BodyMark(vehicle)==Row(Body::m101Drone).mark) {
        const ULONGLONG ms=GameMs();
        if(carrier)SpinProps(vehicle,ms);
        if(Jet* j=FindJet(vehicle))ArsenalPose(*j,ms);
        ArsenalFamily(vehicle);   // jet_hooks.cpp
    }
}

bool IsPrimerVehicle(const void* vehicle) noexcept {
    Role role=Role::fighter;
    return IsJetVehicle(static_cast<const unsigned char*>(vehicle),&role,nullptr) && IsPrimerRole(role);
}

bool JetFlying(const void* vehicle,const void* ctrl) noexcept {
    if(!vehicle)return false;
    for(const auto& j:jets)
        if(j.ref.obj==vehicle && j.ref.ctrl==ctrl && !j.reap && j.phase!=jetphase::Phase::withdraw && Alive(j.ref) && !j.Vehicle()[kDead])return true;
    return false;
}

bool JetHolds(const void* hold) noexcept {
    if(!hold)return false;
    for(const auto& j:jets)if(j.ref && j.bay.hold==hold && j.bay.ifc)return true;
    return false;
}

// Only without the pass-through (jet_hooks.cpp): a wingman of `self`'s flight by the segment.
bool JetInLine(const float* from,const float* to,const void* self) noexcept {
    if(PassThrough())return false;
    const ULONGLONG ms=GameMs();
    const Jet* me=nullptr;
    for(const auto& o:jets)if(o.ref.obj==self)me=&o;
    if(!me)return false;
    for(const auto& o:jets)
        if(&o!=me && o.flight==me->flight && o.m.prevAt && Flown(o,ms) && NearLine(from,to,o.m.prevPos,kJetSpan))return true;
    return false;
}

bool JetHud(const void* vehicle,JetHudInfo* out) noexcept {
    const ULONGLONG ms=GameMs();
    const Jet* const j=FindJet(static_cast<const unsigned char*>(vehicle));
    if(!j)return false;
    const ULONGLONG flown=ms-j->bornAt;
    out->role=KindOf(*j).name;
    out->fuelSec=j->drone.carried ? -1.0f : j->fuelMs>flown ? static_cast<float>(j->fuelMs-flown)*0.001f : 0.0f;
    out->drones=KindOf(*j).weapon==Weapon::drones ? j->carrier.sorties : -1;
    out->leaving=j->phase==jetphase::Phase::withdraw;
    return true;
}
}  // namespace crew
