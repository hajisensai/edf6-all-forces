// NPC jets: what the jet files share (docs/plans/jet-plan.md, docs/re/jet-model-re.md).
//   jet.cpp         the table of jets (identity, lifecycle: crewing, reaping, the mission's reset) and the
//                   frame that runs each jet's flight and weapon off its kind's table row
//   jet_flight.cpp  flight: the wing's guidance and attitude, rotor craft (Hover), ground, ceiling, walls
//   jet_combat.cpp  targets, the guns' and missiles' attack runs and their fire gate
//   jet_carrier.cpp the carrier and its drones (launch, recovery, the blast / doll charges, the dolls)
//   jet_bay.cpp     IndirectFireControl users: a bomber's bomb bay, the gunship's shells, impact charges
//   jet_spawn.cpp   the bodies (SGOs), their preload, spawning, the body's fix-ups and far rendering
//   jet_hooks.cpp   the 506 physics step (body506.cpp hands it here), the bullets' pass-through, install
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#pragma once
#include "fixed_wing.h"
#include "edf_layout.h"
#include "scene.h"
#include "heli.h"
#include "jet.h"
#include "payload.h"
#include "mapcmd.h"
#include "npcai.h"
#include "body506.h"
#include "memory.h"
#include "scene_object.h"
#include "airbound.h"
#include "aircraft_obstacle_logic.h"
#include "ferry_line.h"
#include "air_chase.h"
#include "sortie_plan.h"
#include "strike_path.h"
#include "drone_strafe_logic.h"
#include "support_aircraft.h"
#include "jet_escort.h"
#include "jet_logic.h"
#include "flight_plan.h"
#include <cmath>

namespace crew {
// A fault caught in the plugin's jets or airstrikes (__except filter): logged once per `where` every few
// seconds with its code and address, then handled.
int FaultLog(const char* where,const EXCEPTION_POINTERS* e) noexcept;
// booster.cpp: drops the boosters of carriers gone or dead; from the per-frame reap (JetReap), so a carrier
// that went (the last one, the mission's end) leaves no flame behind.
void BoosterSweep(ULONGLONG ms) noexcept;

namespace jet {
// --- Layout ---
constexpr std::size_t kBody=0x1650;
constexpr std::size_t kFireGun=0x2020,kFireMissile=0x2021;
constexpr std::size_t kHpMax=0x2F4,kHp=0x2F8;
constexpr std::size_t kObjFlags=0x18;
constexpr unsigned char kObjDeleted=4;
constexpr unsigned kDelete=scene::kDeleteObject,kCreateObject=scene::kCreateObject,kInitParamVtable=scene::kInitParamBaseVtable;   // SetTeam: edf_layout.h kSetTeam
constexpr std::size_t kObjectMgr=0x20B2958;
constexpr std::int32_t kTeamFriend=2;
constexpr std::int32_t kTeamEnemy=1;   // the game's team relations: 0 (player) and 2 (friends) are both hostile to 1
// InitParamBase as DemoAirStrike's ctor builds it on its stack (0x5B433A): the vtable, the rest zero.
struct alignas(16) InitParam { const void* vtable; unsigned char rest[0x28]; };
using CreateObjectFn=unsigned char*(*)(void*,const float*,const wchar_t*,InitParam*);
using SetTeamFn=void(*)(void*,std::int32_t,bool);
using DeleteFn=void(*)(void*);

constexpr float kPi=3.14159265f,kG=9.8f,kGravity=14.7f;
constexpr float kBombReach=4000.0f;   // m a bomb's path is followed for where it lands (StoreLands; the carpet's: ~1.6 km from 260 m)
// m/s no jet is commanded past (see jet_flight.cpp JetSteer and jetprops.cpp).
constexpr float kBodyTop=250.0f;
constexpr float kMinAlt=25.0f;         // never lower over the ground than this
constexpr float kTakeoffClear=30.0f;   // m over the ground: done taking off
constexpr float kCeilingGap=12.0f;
// Game ms a jet not flown this long is no longer flown (its position and command stale): left out of the
// spatial checks (other jets near, in a burst's way, a drone docking). Not its identity: that is its ObjRef.
constexpr ULONGLONG kStaleMs=1500;
constexpr unsigned kPlacedFlight=1;    // the jets a mission places (see jet_hooks.cpp, flights)

// --- Roles and their kinds ---
// Flight, per role (Kind). Speeds m/s, heights m above the target (or the anchor: the player, or where
// it first flew). The stock bombers fly 3 m a frame (180 m/s): the strike jet attacks at that, the fighter
// is faster and pulls harder. Every distance of an attack scales with the turn radius v^2/(n g).
enum class Role { strike, fighter, interceptor, multirole, carrier, drone, blast, doll, gunship, primer, centipede,
                  dragonfly, arsenal, hawkmoth, emperor, butterfly };
constexpr int kRoleCount=static_cast<int>(Role::butterfly)+1;
// What a role goes for first: ground or flying targets (the other only with none of its own), or either.
enum class Prefer { ground, air, any };
// How it flies: a wing (JetSteer: lift along its up, it banks to turn) or a rotor craft (Hover: it goes
// where it wants at any speed and hovers still).
enum class FlightModel { wing, rotor };
// What it fights with: guns and missiles (it flies at its targets: Strike, Chase, Missile), shells from where
// it flies (the gunship: GunshipFire), drones it launches (the carrier: LaunchDrones), or a charge it carries
// into the enemy (the blast and doll drones: Detonate), or the Primer creatures' own (primer.cpp: enemies).
enum class Weapon { guns, shells, drones, charge, primer };
// The bones it moves: elevons (Elevons), the carrier's nacelles (Thrusters), the Primer fighter's wings (Flap), the
// Arsenal Bird's propellers (SpinProps: on every machine, whoever flies it), or none.
enum class Pose { none, elevons, thrusters, flap, props };
// How a rotor craft shows its thrust: `pitchShare` of the fore-and-aft part leans its body (1: all, as a
// drone's rotors; the carrier's nacelles take the rest, kCarrierPitchShare), and `drag` m/s^2 per m/s of its
// speed is the thrust that would hold that speed (kThrustDrag; 0: none shown). `respond`: s its velocity takes
// to close on the one wanted (0: at once, at its thrust), and `jerk` m/s^3 its acceleration changes at most
// (0: no limit), so a heavy one swings into a move and out of it instead of sliding; `maxLean` rad it tilts;
// `bank` times the sideways thrust it rolls by (1: as the thrust; more: it heels into its turns).
struct Lean { float pitchShare,drag,respond,jerk,maxLean,bank; };
constexpr float kHoverLean=0.35f;      // rad: the most a rotor craft tilts
// Its flight has no drag (the plugin sets the velocity), so the thrust a real one needs to hold its speed,
// kThrustDrag per m/s, is added for the look (the carrier's nacelles).
constexpr float kThrustDrag=0.12f;
// The carrier's fuselage leans only this share of the fore-and-aft thrust (the nacelles take it); sideways,
// which the nacelles cannot vector, it rolls as before. (0.25 until 2026-10-04: it looked to float, the body
// level whatever it did; then half, its acceleration eased: see kCarrierLean; still floating, so 0.8, and it
// banks kCarrierBank times its turn: a heavy craft heels into its orbit instead of sliding round it level.)
constexpr float kCarrierPitchShare=0.8f,kCarrierBank=2.5f;
inline constexpr Lean kRotorLean{1.0f,0.0f,0.0f,0.0f,kHoverLean,1.0f};
inline constexpr Lean kCarrierLean{kCarrierPitchShare,kThrustDrag,2.5f,1.2f,0.3f,kCarrierBank};

// The bodies a jet flies in (and the helis the Air Raider calls): the SGO, its file in Mods/OBJECT, the mark its
// mission_setup writes into the speed gain k (veh+0x162C; body506.cpp's range 7001-7099 for jets), and what that
// mark makes it. The mark is the one source of what a jet is: an entry made again for a jet (JetFrame) reads it.
enum class Body { strike, fighter, bomber401, bomber501_2, interceptor, multirole, carrier, drone, blast, doll, heli410, heli506,
                  gunship, blastCarrier, dollCarrier, enemyFighter, primerFighter, centipede, dragonfly, heliMedic,
                  heliTransport, transportPlane, dnFighter, dnDefender, dnBomber, dnInterceptor, xmFighter, xmAttack,
                  xmHeavyAttack, xmBomber, supStrike, supFighter, supInterceptor, supMultirole, c130Gunship, supCarrier,
                  supBlastCarrier, supDollCarrier, arsenalCarrier, m101Drone, hawkmoth, emperor, butterfly };
constexpr int kBodyCount=static_cast<int>(Body::butterfly)+1;
struct BodyRow {
    Body body;
    const wchar_t* sgo;
    const wchar_t* file;
    float mark;                     // 0: a heli (no jet mark)
    Role role;
    Role drones;                    // a carrier's: what it launches (blast, doll; else the gun drone)
    const char* name;
    bool hostile=false;             // the enemy's: on first sight it joins the enemy team (CrewPlaced) and hunts the
                                    // player's side round the player, as a friendly one guards them
    bool crewless=false;            // flown with no one in it whatever its role (Unmanned): the Dreadnought's fighters,
                                    // which its hangar launches (dreadnought_hangar.inc) and the player may board
    Body gunDrone=Body::drone;      // a carrier's gun drone (what it launches when not its own charge drones, and the
                                    // online SupportDroneKind::gun of a carrier of this mark: jet_spawn.cpp GunDroneOf)
};
// The strike jets that take over a BOMBER401 or BOMBER501_2 fly that bomber's own model with the strike jet's
// mark; tools/make_jets.py writes them all (testrange/gen.py JETS has the marks of the mission-placed ones).
inline constexpr BodyRow kBodies[kBodyCount]={
    {Body::strike,L"app:/object/edf6vc_jet_strike.sgo",L"EDF6VC_JET_STRIKE.SGO",7001.0f,Role::strike,Role::drone,"strike"},
    {Body::fighter,L"app:/object/edf6vc_jet_fighter.sgo",L"EDF6VC_JET_FIGHTER.SGO",7002.0f,Role::fighter,Role::drone,"fighter"},
    {Body::bomber401,L"app:/object/edf6vc_bomber401.sgo",L"EDF6VC_BOMBER401.SGO",7001.0f,Role::strike,Role::drone,"bomber401"},
    {Body::bomber501_2,L"app:/object/edf6vc_bomber501_2.sgo",L"EDF6VC_BOMBER501_2.SGO",7001.0f,Role::strike,Role::drone,"bomber501_2"},
    {Body::interceptor,L"app:/object/edf6vc_jet_interceptor.sgo",L"EDF6VC_JET_INTERCEPTOR.SGO",7003.0f,Role::interceptor,Role::drone,
     "interceptor"},
    {Body::multirole,L"app:/object/edf6vc_jet_multirole.sgo",L"EDF6VC_JET_MULTIROLE.SGO",7004.0f,Role::multirole,Role::drone,"multirole"},
    {Body::carrier,L"app:/object/edf6vc_jet_carrier.sgo",L"EDF6VC_JET_CARRIER.SGO",7005.0f,Role::carrier,Role::drone,"carrier"},
    {Body::drone,L"app:/object/edf6vc_jet_drone.sgo",L"EDF6VC_JET_DRONE.SGO",7006.0f,Role::drone,Role::drone,"drone"},
    {Body::blast,L"app:/object/edf6vc_jet_blast.sgo",L"EDF6VC_JET_BLAST.SGO",7007.0f,Role::blast,Role::drone,"blast"},
    {Body::doll,L"app:/object/edf6vc_jet_doll.sgo",L"EDF6VC_JET_DOLL.SGO",7008.0f,Role::doll,Role::drone,"doll"},
    {Body::heli410,L"app:/object/edf6vc_heli_410.sgo",L"EDF6VC_HELI_410.SGO",0.0f,Role::fighter,Role::drone,"heli410"},
    {Body::heli506,L"app:/object/edf6vc_heli_506.sgo",L"EDF6VC_HELI_506.SGO",0.0f,Role::fighter,Role::drone,"heli506"},
    {Body::gunship,L"app:/object/edf6vc_jet_gunship.sgo",L"EDF6VC_JET_GUNSHIP.SGO",7011.0f,Role::gunship,Role::drone,"gunship"},
    {Body::blastCarrier,L"app:/object/edf6vc_jet_blast_carrier.sgo",L"EDF6VC_JET_BLAST_CARRIER.SGO",7009.0f,Role::carrier,Role::blast,
     "blastCarrier"},
    {Body::dollCarrier,L"app:/object/edf6vc_jet_doll_carrier.sgo",L"EDF6VC_JET_DOLL_CARRIER.SGO",7010.0f,Role::carrier,Role::doll,
     "dollCarrier"},
    // The enemy fighter (testrange/gen.py: the interceptor's dark bomber501_2 model, a dogfighter's role).
    {Body::enemyFighter,L"app:/object/edf6vc_jet_enemy_fighter.sgo",L"EDF6VC_JET_ENEMY_FIGHTER.SGO",7020.0f,Role::fighter,Role::drone,
     "enemyFighter",true},
    // The Primers' fighter (pylib/primer_fighter_model.py: a pod of their new ship with two of its hatch petals for wings),
    // the enemy's, flapping (Role::primer, Pose::flap).
    {Body::primerFighter,L"app:/object/edf6vc_jet_primer_fighter.sgo",L"EDF6VC_JET_PRIMER_FIGHTER.SGO",7030.0f,Role::primer,
     Role::drone,"primerFighter",true},
    // The Primer creatures (primer.cpp, docs/plans/primer-plan.md), enemies a mission places.
    {Body::centipede,L"app:/object/edf6vc_centipede.sgo",L"EDF6VC_CENTIPEDE.SGO",7012.0f,Role::centipede,Role::drone,"centipede",true},
    {Body::dragonfly,L"app:/object/edf6vc_dragonfly.sgo",L"EDF6VC_DRAGONFLY.SGO",7013.0f,Role::dragonfly,Role::drone,"dragonfly",true},
    // The medic heli (tools/make_jets.py MEDIC_HELI_FILE): the 410 with healing door guns (heli.cpp Medic).
    {Body::heliMedic,L"app:/object/edf6vc_heli_medic.sgo",L"EDF6VC_HELI_MEDIC.SGO",0.0f,Role::fighter,Role::drone,"heliMedic"},
    // The transports (transport.cpp): the 410 with ten passenger seats more (tools/make_jets.py TRANSPORT_HELI_*), and the
    // model pack's C-130 with twelve behind its pilot (tools/make_c130.py; a mark of its own, the strike jet's role and arms:
    // flown as a strike jet that attacks nothing, jet.cpp JetFerry). Only with the model pack installed: without, the plane
    // is not deployed.
    {Body::heliTransport,L"app:/object/edf6vc_heli_transport.sgo",L"EDF6VC_HELI_TRANSPORT.SGO",0.0f,Role::fighter,Role::drone,"heliTransport"},
    {Body::transportPlane,L"app:/object/edf6vc_c130_transport.sgo",L"EDF6VC_C130_TRANSPORT.SGO",7066.0f,Role::strike,Role::drone,"transportPlane"},
    // The Dreadnought's fighters (tools/make_dreadnought.py, pylib/vcobjects.py DREADNOUGHT_FIGHTERS): the Dreadnought game's
    // fighters' models, crewless (its hangar launches them), each flying its role's way.
    {Body::dnFighter,L"app:/object/edf6vc_dn_fighter.sgo",L"EDF6VC_DN_FIGHTER.SGO",7041.0f,Role::fighter,Role::drone,"dnFighter",false,true},
    {Body::dnDefender,L"app:/object/edf6vc_dn_defender.sgo",L"EDF6VC_DN_DEFENDER.SGO",7042.0f,Role::fighter,Role::drone,"dnDefender",false,true},
    {Body::dnBomber,L"app:/object/edf6vc_dn_bomber.sgo",L"EDF6VC_DN_BOMBER.SGO",7043.0f,Role::strike,Role::drone,"dnBomber",false,true},
    {Body::dnInterceptor,L"app:/object/edf6vc_dn_interceptor.sgo",L"EDF6VC_DN_INTERCEPTOR.SGO",7044.0f,Role::interceptor,Role::drone,
     "dnInterceptor",false,true},
    // The X-Morph jets (pylib/vcobjects.py XM_JETS, pylib/xm_units.py family jet): X-Morph: Defense's human air units in
    // their own models (the model pack's), each flying its role's way; the Air Raider requests them to fly.
    {Body::xmFighter,L"app:/object/edf6vc_xm_medium_fighter_aa.sgo",L"EDF6VC_XM_MEDIUM_FIGHTER_AA.SGO",7051.0f,Role::fighter,
     Role::drone,"xmFighter"},
    {Body::xmAttack,L"app:/object/edf6vc_xm_medium_gunship_aa.sgo",L"EDF6VC_XM_MEDIUM_GUNSHIP_AA.SGO",7052.0f,Role::multirole,
     Role::drone,"xmAttack"},
    {Body::xmHeavyAttack,L"app:/object/edf6vc_xm_large_gunship_aa.sgo",L"EDF6VC_XM_LARGE_GUNSHIP_AA.SGO",7053.0f,Role::multirole,
     Role::drone,"xmHeavyAttack"},
    {Body::xmBomber,L"app:/object/edf6vc_xm_large_bomber_core.sgo",L"EDF6VC_XM_LARGE_BOMBER_CORE.SGO",7054.0f,Role::strike,
     Role::drone,"xmBomber"},
    // The support calls' aircraft (kLaunchRows; tools/make_real_jets.py, pylib/vcobjects.py SUPPORT_JETS): each kind's arms and
    // durability in a real aircraft of that kind (the user, 2026-12-11: 「召唤的飞机换成现实的那种飞机，不要用无畏舰的那几个」):
    // the strike jet an A-10, the fighter a J-20, the interceptor a MiG-31, the multirole a J-16; crewed as the support
    // deployment brings it. Only with the model pack installed: without, the support is not deployed. Marks 7061-7064 (the
    // Dreadnought fighters they wore until then) are not reused: a mark names one model (docs/plans/feature-support-jet-models.md §6.3).
    {Body::supStrike,L"app:/object/edf6vc_realjet_support_strike.sgo",L"EDF6VC_REALJET_SUPPORT_STRIKE.SGO",7073.0f,Role::strike,
     Role::drone,"supStrike"},
    {Body::supFighter,L"app:/object/edf6vc_realjet_support_fighter.sgo",L"EDF6VC_REALJET_SUPPORT_FIGHTER.SGO",7074.0f,Role::fighter,
     Role::drone,"supFighter"},
    {Body::supInterceptor,L"app:/object/edf6vc_realjet_support_interceptor.sgo",L"EDF6VC_REALJET_SUPPORT_INTERCEPTOR.SGO",7075.0f,
     Role::interceptor,Role::drone,"supInterceptor"},
    {Body::supMultirole,L"app:/object/edf6vc_realjet_support_multirole.sgo",L"EDF6VC_REALJET_SUPPORT_MULTIROLE.SGO",7076.0f,
     Role::multirole,Role::drone,"supMultirole"},
    // The support's gunship (kLaunchRows: the gunship calls, guarding / following, and the guided strike) in the model pack's
    // AC-130 (tools/make_c130.py, pylib/vcobjects.py C130_JETS; the maintainer, 2026-11-10: 「没有模型来源的支援机型 直接去网站上
    // 拿呗」): the gunship's arms, durability and side gunner under a mark of its own, so its rounds leave off its own airframe
    // (jet_bay.cpp GunshipMuzzle: gunmuzzle.h kC130Gunship). Body::gunship stays its requested twin's mark (the bomber401).
    {Body::c130Gunship,L"app:/object/edf6vc_c130_gunship.sgo",L"EDF6VC_C130_GUNSHIP.SGO",7065.0f,Role::gunship,Role::drone,
     "c130Gunship"},
    // The support's air carrier and its blast / doll drone carriers (kLaunchRows: the carrier calls, guarding / following,
    // and the support deployment) in the model pack's Helicarrier (tools/make_helicarrier.py, pylib/vcobjects.py
    // HELICARRIER_JETS; docs/plans/feature-support-jet-models.md §6): each its carrier kind's arms, durability and drones under a
    // mark of its own, its four lift fans the thrusters (jet_flight.cpp Thrusters: the same bone names, their reach over the
    // ground nacelle_reach.h kHelicarrier, by these marks). Body::carrier / blastCarrier / dollCarrier stay the requested /
    // parked twins' (the V508). Only with the model pack installed: without, these supports are not deployed.
    {Body::supCarrier,L"app:/object/edf6vc_helicarrier.sgo",L"EDF6VC_HELICARRIER.SGO",7067.0f,Role::carrier,Role::drone,"supCarrier"},
    {Body::supBlastCarrier,L"app:/object/edf6vc_helicarrier_blast.sgo",L"EDF6VC_HELICARRIER_BLAST.SGO",7068.0f,Role::carrier,
     Role::blast,"supBlastCarrier"},
    {Body::supDollCarrier,L"app:/object/edf6vc_helicarrier_doll.sgo",L"EDF6VC_HELICARRIER_DOLL.SGO",7069.0f,Role::carrier,
     Role::doll,"supDollCarrier"},
    // The Arsenal Bird (the maintainer, 2026-11-28: 「合并，删出击…照原版实现」, docs/feedback/feedback-2026-11-28-arsenal-bird.md):
    // a carrier of its own kind (Role::arsenal: AC7's, slow and high, never hovering, its drones in pairs from the bays under
    // its wing, half of them its escort: kArsenalCarrier) firing its own vertical-launch missiles from over its wing as it
    // goes (pylib/vcobjects.py ARSENAL_CARRIER_JET: jet.cpp Arm), launching the M101s instead of the gun drone (M101_JET;
    // tools/make_jets.py salvo_files). It has no lift fans: Thrusters finds none and leaves it be. Only with the model pack
    // installed (pylib/salvo_model.py): without, neither is there.
    {Body::arsenalCarrier,L"app:/object/edf6vc_jet_arsenal_carrier.sgo",L"EDF6VC_JET_ARSENAL_CARRIER.SGO",7071.0f,
     Role::arsenal,Role::drone,"arsenalCarrier",false,false,Body::m101Drone},
    {Body::m101Drone,L"app:/object/edf6vc_jet_m101.sgo",L"EDF6VC_JET_M101.SGO",7072.0f,Role::drone,Role::drone,"m101Drone"},
    {Body::hawkmoth,L"app:/object/edf6vc_hawkmoth.sgo",L"EDF6VC_HAWKMOTH.SGO",7031.0f,Role::hawkmoth,Role::drone,"hawkmoth",true},
    {Body::emperor,L"app:/object/edf6vc_emperor.sgo",L"EDF6VC_EMPEROR.SGO",7032.0f,Role::emperor,Role::drone,"emperor",true},
    {Body::butterfly,L"app:/object/edf6vc_butterfly.sgo",L"EDF6VC_BUTTERFLY.SGO",7033.0f,Role::butterfly,Role::drone,"butterfly",true},
};
constexpr bool BodiesInOrder() noexcept {
    for(int i=0;i<kBodyCount;++i)if(static_cast<int>(kBodies[i].body)!=i)return false;
    return true;
}
static_assert(BodiesInOrder(),"kBodies is indexed by Body");
// No two jet bodies of different roles share a mark (the bodies of one role may: the bomber takeovers).
constexpr bool MarksUnique() noexcept {
    for(int i=0;i<kBodyCount;++i)
        for(int k=i+1;k<kBodyCount;++k)
            if(kBodies[i].mark>0.0f && kBodies[i].mark==kBodies[k].mark &&
               (kBodies[i].role!=kBodies[k].role || kBodies[i].drones!=kBodies[k].drones))return false;
    return true;
}
static_assert(MarksUnique(),"a mark names one role");
constexpr const BodyRow& Row(Body b) noexcept { return kBodies[static_cast<int>(b)]; }
// A carrier's gun drone is a drone (jet_carrier.cpp LaunchOne flies it as one).
constexpr bool GunDronesAreDrones() noexcept {
    for(const auto& b:kBodies)if(Row(b.gunDrone).role!=Role::drone)return false;
    return true;
}
static_assert(GunDronesAreDrones(),"a gun drone's body is a drone's");

struct Kind {
    Role role;
    const char* name;
    Prefer prefer;
    FlightModel flight;
    Weapon weapon;
    Pose pose;
    const Lean* lean;               // a rotor craft's (FlightModel::rotor), else nullptr
    float cruise,attack,minSpeed;   // m/s
    float thrust,brake;             // m/s^2 toward the wanted speed (gravity along the path comes on top)
    float maxG;                     // lift: at most this many g
    float roll;                     // rad/s: how fast it rolls (and pitches) its body round
    float alt;                      // m over the target or the anchor it cruises at
    float diveStart,pullAlt,extendOut;   // Strike
    float gunOpen,gunClose;         // m: the guns fire from gunOpen (or their reach) in to gunClose
    float patrol,patrolStep;        // m: patrol circle, plus this per jet of its flight
    float overrun,chaseOver;        // Chase
    float range;                    // m from the anchor it takes targets in
    float missileRange;             // m: it fires its missiles from here in, standing off (0: never), and never farther
                                    // than its missile locks (Arms::missileRange: the weapon's own LockonRange)
    float fuel;                     // its time in the air, times Cfg().jetFuelSec
    float trigger;                  // a charge's: m from its target it goes off (see kBlastTrigger), else 0
    bool doll;                      // it carries a hololive doll (DollMake)
    Body body;                      // the body it flies in when launched as itself
    float blast=0.0f;               // a charge's: m its charge's blast reaches (pylib/vcobjects.py jet_guns' AmmoExplosion of
                                    // EDF6VC_BLAST_CHARGE / EDF6VC_DOLL_CHARGE), else 0: held off its target it goes off only
                                    // within this (JetFrame, airchase::Step)
};
// Blast and doll drones (Weapon::charge: a blast or doll carrier's): rotor drones that fly at their target
// (Hover; no guns) and, within their trigger of it (or held off it by its body within kTriggerHeld times that),
// fire their one charge (weapon 2, testrange/gen.py JET_BLAST_FILES: a grenade that bursts two frames on, where
// the drone is) and are deleted kBlastMs later (Blast). The blast's damage is filtered by team (GameDamageInfo,
// docs/re/decoy-blast-re.md 1.1): no friend is hurt.
constexpr float kBlastTrigger=8.0f,kDollTrigger=6.0f;
// A doll hangs kDollBelow under its drone (jet_carrier.cpp DollPose), never under the ground beneath it; a doll drone
// charging comes in kDollRide over the ground under its target at least, so its doll is not pressed into its body.
constexpr float kDollBelow=4.0f,kDollRide=kDollBelow+1.0f;
inline constexpr Kind kKinds[kRoleCount]={
    // 2026-10-04: faster (750-900 km/h at the attack; own motion properties lift the 200 m/s cap), higher, about 5 g at most.
    // 2026-10-05: strafing runs open fire from 1000 m (the guns' reach caps it) and pull out lower (80-100 m over the
    // target): about 4 s of fire a pass, as a real gun run, not 2.
    {Role::strike,"strike",Prefer::ground,FlightModel::wing,Weapon::guns,Pose::elevons,nullptr, 190.0f,215.0f,85.0f, 10.0f,15.0f, 5.0f,1.4f,
     450.0f, 1500.0f,80.0f,2200.0f, 1000.0f,120.0f, 1000.0f,120.0f, 120.0f,30.0f, 1200.0f, 800.0f,1.0f, 0.0f,false,Body::strike},
    {Role::fighter,"fighter",Prefer::air,FlightModel::wing,Weapon::guns,Pose::elevons,nullptr, 210.0f,235.0f,110.0f, 15.0f,20.0f, 5.0f,2.4f,
     550.0f, 1700.0f,90.0f,2500.0f, 1000.0f,120.0f, 1400.0f,150.0f, 160.0f,40.0f, 1800.0f, 1100.0f,1.0f, 0.0f,false,Body::fighter},
    {Role::interceptor,"interceptor",Prefer::air,FlightModel::wing,Weapon::guns,Pose::elevons,nullptr, 220.0f,245.0f,120.0f, 25.0f,20.0f,
     5.0f,2.0f, 600.0f, 1900.0f,100.0f,2800.0f, 1000.0f,130.0f, 1500.0f,150.0f, 220.0f,50.0f, 2600.0f, 1600.0f,1.0f, 0.0f,false,
     Body::interceptor},
    {Role::multirole,"multirole",Prefer::any,FlightModel::wing,Weapon::guns,Pose::elevons,nullptr, 200.0f,225.0f,100.0f, 12.0f,18.0f,
     5.0f,2.0f, 500.0f, 1600.0f,90.0f,2300.0f, 1000.0f,120.0f, 1200.0f,130.0f, 150.0f,35.0f, 1500.0f, 1000.0f,1.0f, 0.0f,false,
     Body::multirole},
    // Over its anchor, its drones do the reaching (2026-10-03: 1300 m out).
    {Role::carrier,"carrier",Prefer::any,FlightModel::rotor,Weapon::drones,Pose::thrusters,&kCarrierLean, 60.0f,60.0f,40.0f, 4.0f,4.0f,
     1.3f,0.35f, 150.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 450.0f,80.0f, 0.0f,0.0f, 1800.0f, 0.0f,4.0f, 0.0f,false,Body::carrier},
    {Role::drone,"drone",Prefer::any,FlightModel::wing,Weapon::guns,Pose::elevons,nullptr, 140.0f,160.0f,60.0f, 25.0f,25.0f, 8.0f,3.5f,
     120.0f, 500.0f,35.0f,700.0f, 350.0f,30.0f, 300.0f,40.0f, 50.0f,20.0f, 1800.0f, 0.0f,1.0f, 0.0f,false,Body::drone},
    // Rotor drones (Hover): cruise is the most they fly at, thrust what they turn with; no gun ever fires.
    {Role::blast,"blast",Prefer::any,FlightModel::rotor,Weapon::charge,Pose::none,&kRotorLean, 70.0f,70.0f,0.0f, 30.0f,30.0f, 8.0f,3.5f,
     20.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 1800.0f, 0.0f,1.0f, kBlastTrigger,false,Body::blast,15.0f},
    {Role::doll,"doll",Prefer::any,FlightModel::rotor,Weapon::charge,Pose::none,&kRotorLean, 25.0f,25.0f,0.0f, 12.0f,12.0f, 4.0f,2.0f,
     10.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 1800.0f, 0.0f,1.0f, kDollTrigger,true,Body::doll,25.0f},
    // The gunship (JetRole::gunship): the bomber401 body (its own SGO, mark 7011) circling its anchor wide and
    // slow, never diving; it shells ground targets in reach from where it flies and fires its side cannon at them
    // from further out (GunshipFire; TargetRange: its range grows with the cannon).
    {Role::gunship,"gunship",Prefer::ground,FlightModel::wing,Weapon::shells,Pose::elevons,nullptr, 120.0f,120.0f,70.0f, 3.0f,3.0f, 2.0f,0.3f,
     350.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 600.0f,80.0f, 0.0f,0.0f, 1500.0f, 0.0f,3.0f, 0.0f,false,Body::gunship},
    // The Primer fighter: a flapping dogfighter, slower than ours and nimbler (its wings beat it round: Flap), guns only.
    {Role::primer,"primer",Prefer::air,FlightModel::wing,Weapon::guns,Pose::flap,nullptr, 170.0f,195.0f,80.0f, 18.0f,22.0f, 7.0f,3.0f,
     450.0f, 1400.0f,90.0f,2000.0f, 900.0f,100.0f, 1200.0f,120.0f, 120.0f,35.0f, 1800.0f, 0.0f,1.0f, 0.0f,false,
     Body::primerFighter},
    // The Primer creatures (primer.cpp flies them; only cruise, thrust, brake, roll and the lean are read): rotor
    // craft, the centipede steady, the dragonfly quick to dart.
    {Role::centipede,"centipede",Prefer::any,FlightModel::rotor,Weapon::primer,Pose::none,&kRotorLean, 35.0f,35.0f,0.0f, 18.0f,18.0f,
     2.0f,1.6f, 45.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 1500.0f, 0.0f,1.0f, 0.0f,false,Body::centipede},
    {Role::dragonfly,"dragonfly",Prefer::air,FlightModel::rotor,Weapon::primer,Pose::none,&kRotorLean, 145.0f,175.0f,0.0f, 115.0f,110.0f,
     6.0f,4.0f, 60.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 1500.0f, 0.0f,1.0f, 0.0f,false,Body::dragonfly},
    // The Arsenal Bird (Body::arsenalCarrier, 200 m across): AC7's flies slow and high on its beat and never hovers (its
    // CarrierSpec flies it on round its circle, nose first), powered from the ground (microwaves): 15 times the fuel, the
    // mission long. Its own missiles (its VLS: pylib/vcobjects.py STORES['VLS']) from missileRange in; its drones reach
    // the rest (range).
    {Role::arsenal,"arsenal",Prefer::any,FlightModel::rotor,Weapon::drones,Pose::props,&kCarrierLean, 45.0f,45.0f,25.0f, 4.0f,4.0f,
     1.0f,0.25f, 300.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 450.0f,80.0f, 0.0f,0.0f, 2200.0f, 3000.0f,15.0f, 0.0f,false,Body::arsenalCarrier},
    {Role::hawkmoth,"hawkmoth",Prefer::ground,FlightModel::rotor,Weapon::primer,Pose::none,&kRotorLean, 105.0f,105.0f,0.0f, 64.0f,64.0f,
     3.0f,2.0f, 60.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 1500.0f, 0.0f,1.0f, 0.0f,false,Body::hawkmoth},
    {Role::emperor,"emperor",Prefer::ground,FlightModel::rotor,Weapon::primer,Pose::none,&kRotorLean, 46.0f,46.0f,0.0f, 26.0f,26.0f,
     3.0f,2.0f, 60.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 1500.0f, 0.0f,1.0f, 0.0f,false,Body::emperor},
    {Role::butterfly,"butterfly",Prefer::ground,FlightModel::rotor,Weapon::primer,Pose::none,&kRotorLean, 92.0f,92.0f,0.0f, 56.0f,56.0f,
     3.0f,2.0f, 60.0f, 0.0f,0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 0.0f,0.0f, 1500.0f, 0.0f,1.0f, 0.0f,false,Body::butterfly},
};
constexpr bool KindsInOrder() noexcept {
    for(int i=0;i<kRoleCount;++i) {
        const Kind& k=kKinds[i];
        if(static_cast<int>(k.role)!=i || Row(k.body).role!=k.role)return false;
        if((k.flight==FlightModel::rotor)!=(k.lean!=nullptr) || (k.weapon==Weapon::charge)!=(k.trigger>0.0f) ||
           (k.weapon==Weapon::charge)!=(k.blast>k.trigger))return false;
    }
    return true;
}
static_assert(KindsInOrder(),"kKinds is indexed by Role, each row's body is of its role, rotor craft lean, charges trigger and blast");
constexpr const Kind& KindOf(Role r) noexcept { return kKinds[static_cast<int>(r)]; }
// The one drone body a carrier launches: its own charge drones (blast, doll) when its mark names them, else its gun
// drone (BodyRow::gunDrone: the Arsenal Bird's M101, every other carrier's the drone). Launch (jet_carrier.cpp
// LaunchOne), the mission's preload (jet_spawn.cpp AddSupportAircraftItems) and the readiness checks all take this
// one body: a carrier whose drone is not there this mission launches none, it does not swap in another.
constexpr Body CarrierDrone(Role drones,Body gunDrone) noexcept {
    return KindOf(drones).weapon==Weapon::charge ? KindOf(drones).body : gunDrone;
}
constexpr Body CarrierDrone(const BodyRow& r) noexcept { return CarrierDrone(r.drones,r.gunDrone); }
static_assert(CarrierDrone(Row(Body::carrier))==Body::drone && CarrierDrone(Row(Body::supCarrier))==Body::drone &&
              CarrierDrone(Row(Body::blastCarrier))==Body::blast && CarrierDrone(Row(Body::supBlastCarrier))==Body::blast &&
              CarrierDrone(Row(Body::dollCarrier))==Body::doll && CarrierDrone(Row(Body::supDollCarrier))==Body::doll &&
              CarrierDrone(Row(Body::arsenalCarrier))==Body::m101Drone,
              "each carrier launches one drone body (preload_set_logic.h kReach's carrier rows say the same)");

// The roles a launch asks for (jet.h JetRole) and the body each flies in. The blast and doll carriers are
// carriers whose own bodies' marks name their drones. The support deployment's strike jet, fighter, interceptor and
// multirole fly their kinds' real-aircraft bodies, its carriers the Helicarrier ones and its gunship the AC-130; the
// Arsenal Bird's M101 carrier, in a model of its own
// (Body::sup*, Body::c130Gunship; the plain bodies stay the player's parked / requested twins' and the test range's).
struct LaunchRow { JetRole as; Body body; };
inline constexpr LaunchRow kLaunchRows[]={
    {JetRole::strike,Body::supStrike},{JetRole::fighter,Body::supFighter},{JetRole::interceptor,Body::supInterceptor},
    {JetRole::multirole,Body::supMultirole},{JetRole::carrier,Body::supCarrier},{JetRole::blastCarrier,Body::supBlastCarrier},
    {JetRole::dollCarrier,Body::supDollCarrier},{JetRole::gunship,Body::c130Gunship},
    {JetRole::arsenalCarrier,Body::arsenalCarrier},
};
constexpr int kLaunchCount=static_cast<int>(sizeof(kLaunchRows)/sizeof(kLaunchRows[0]));
constexpr bool LaunchRowsInOrder() noexcept {
    for(int i=0;i<kLaunchCount;++i)if(static_cast<int>(kLaunchRows[i].as)!=i || Row(kLaunchRows[i].body).mark<=0.0f)return false;
    return true;
}
static_assert(kLaunchCount==static_cast<int>(JetRole::arsenalCarrier)+1,"a launch row per JetRole");
static_assert(LaunchRowsInOrder(),"kLaunchRows is indexed by JetRole, each a jet body");

// --- A jet's state ---
// How it flies this frame (its tactic). Its mission phase (withdrawing, recovering to its carrier, a ferry) is Jet::phase
// (jet_logic.h), not a Mode: on its way out the phase flies it (Guide: Away / Recover) and its mode stays patrol.
enum class Mode { takeoff, patrol, approach, dive, pull, extend, chase, runOut, bomb, missile, crank };
inline const char* const kModeNames[]={"takeoff","patrol","approach","dive","pull","extend","chase","runOut","bomb","missile",
                                       "crank"};

// Bones the plugin hinges along their local X (elevons, thrusters): their records, bind locals, angles.
constexpr int kMaxSurfaces=4;
struct Surfaces {
    const unsigned char* model;   // the bone array they were looked up in (null: not looked yet)
    unsigned char* rec[kMaxSurfaces];   // null: not in this model
    float bind[kMaxSurfaces][16],at[kMaxSurfaces],set[kMaxSurfaces][16];
    int count;                    // all `count` found, else 0
    bool fresh,written,logged;    // fresh: the first pose snaps to the angle wanted
};

// The carrier and its drones (LaunchDrones, Recover): see jet_carrier.cpp. Every carrier has kCarrierDrones places;
// its kind's CarrierSpec says how many it uses.
constexpr int kCarrierDrones=12;
constexpr ULONGLONG kDroneOut=~0ull;
// A carrier's ammo: this many drone launches (a hovering carrier's; CarrierSpec::sorties). With none left and every
// drone back (docked or lost) it withdraws "out of drones", as a jet out of ammo does.
constexpr int kCarrierSorties=18;
// A carrier's drones and flight, by its kind (CarrierOf): `places` drones out at once (places 0..places-1), `sorties`
// launches, `perLaunch` leaving together; its bays `below` m under it, a pair each side of it from `bayIn` m out along
// its span, each pair `bayStep` further (0: all under its middle); its drones docked within `dock` m of the point
// `dockBelow` m under it; its orbit (radius, m/s) round its station, which `shift` m toward its target but `standoff` m off
// it (0: its anchor); whether it hovers (holds still for a drone docking, sidesteps hits, slows to launch, faces its
// target, its drones leave toward their target; one that never hovers flies Cruise and its drones leave along its
// nose) and whether its odd places escort it (jet_carrier.cpp EscortsMother). `below` and `dockBelow` are from its
// position, which is its model's box centre: its airframe compound's points are about that centre (pylib/
// aircraft_collision.py airframe), so its airframe reaches half its model's height under it.
struct CarrierSpec {
    int places,sorties,perLaunch;
    float below,bayIn,bayStep,dock,dockBelow,orbit,orbitSpeed,shift,standoff;
    bool hovers,escorts;
};
inline constexpr CarrierSpec kHoverCarrier{6,kCarrierSorties,1, 25.0f,0.0f,0.0f,25.0f,15.0f, 260.0f,15.0f, 500.0f,700.0f, true,false};
// The Arsenal Bird (Role::arsenal, 200 m across): AC7's MQ-101s in their dozens from bays all along under its wing,
// launched in pairs, half kept round it; it flies its beat (no shift) wide and slow, never stopping. Its collision is its
// airframe all along its 200 m span (pylib/aircraft_collision.py cells): its fuselage 14 m under its position (its box
// centre; its model 27.9 m high), its wing 7-16 m over its bottom. Its drones are let go 20 m under it along its nose,
// under every cell over their bays (the game log read 2026-11-30: let go 10 m under it they were born inside its fuselage's cells,
// the pair at 15 m out along its span, and Havok drove the two apart: the carrier shoved to 76 m/s against its 25 and down
// 200 m, "stopping" in its orbit, its drones knocked off their way; 2026-11-29: sent sideways under the wing they climbed
// into it), and come back to a point 45 m under it, docking within 25 m of it, all under its airframe (the Helicarrier's
// 15 m and 30 m reach into it). tests/arsenal_bay_test.py measures both against its model's cells.
inline constexpr CarrierSpec kArsenalCarrier{12,80,2, 20.0f,15.0f,15.0f,25.0f,45.0f, 600.0f,25.0f, 0.0f,0.0f, false,true};
constexpr const CarrierSpec& CarrierOf(Role r) noexcept { return r==Role::arsenal ? kArsenalCarrier : kHoverCarrier; }
static_assert(kHoverCarrier.places<=kCarrierDrones && kArsenalCarrier.places<=kCarrierDrones && kArsenalCarrier.places%2==0 &&
              kArsenalCarrier.bayIn+static_cast<float>(kArsenalCarrier.places/2-1)*kArsenalCarrier.bayStep<100.0f,
              "a carrier's places fit its table; the Arsenal Bird's bays in pairs, under its 200 m wing");

// The flight a wing flies (JetSteer, Guard, Sense): what the physics stage writes, and what it learned.
struct Motion {
    float vel[3],omega[3];   // what the physics stage writes
    bool ready;              // vel/omega hold this frame's command
    float flap;              // the Primer fighter's wing-beat phase (rad, Flap)
    float aoa;               // a wing's angle of attack (rad, nose above the path; see kAoaPerG)
    float top;               // m/s it never goes past: its kind's, or a faster bomber's speed
    float prevPos[3];        // where the body was at prevAt (Sense)
    ULONGLONG prevAt,blockedFor;
    obstacle::Escape escape;
    float real;              // m/s the body really flies (game time, smoothed): against Len(vel), what it is told
    float groundY;           // the surface under it when a ray last found one (groundSeen): off the map's
    bool groundSeen;         // terrain no ray finds any, and that is where it is held over (Guard, HoldOffGround)
    ULONGLONG floorLogAt;    // when HoldOffGround last logged it (once a second)
    float thrust[3];         // a rotor craft's (Hover): the thrust its flight asks for, world, m/s^2
    float acc[3];            // a rotor craft's eased acceleration (see Lean::respond)
    float power;             // its engine, 0..1: a rotor craft's share of its full thrust `thrust` takes (Hover); a wing's
                             // lever, following the thrust its speed command takes (JetSteer, wing_engine.h)
    float bank;              // a cruising carrier's bank (rad, + into a turn the x->z way round; Cruise)
    float along;             // ...its eased acceleration along its track (m/s^2; Cruise)
    ULONGLONG thrustLogAt;   // Thrusters' last log
    std::uint8_t sweep;      // Ahead's close cadence (low bit), or RotorAvoid's step
    std::uint8_t outer;      // Ahead's next distant or envelope stretch
    float obstTop,obstAt[3]; // the highest thing Ahead found on its track: its top, where its face was hit
    float obstBox[6];        // full 3D world AABB [min x,y,z, max x,y,z] when obstHasBox is set (origin-shifted)
    const void* obstOwner;   // owner identity of the tracked hull obstacle (never dereferenced)
    ULONGLONG obstUntil;     // ...kept till then (0: none), or till the jet is past it or off its track
    std::int8_t obstSide;    // ...too steep to climb / side detour: +1 / -1, picked once (0 none)
    obstacle::DetourMode obstMode; // remembered 3D detour mode for hysteresis
    bool obstHull;           // ...it is a body (an aircraft, a giant), not the map: never on a run's planned profile
    bool obstHasBox;         // ...obstBox holds a valid 3D world AABB
    bool impactPending;      // solver detected rigid surface impact since last JetFrame (JetBodyStep)
    float impactNormal[3];   // unit outward normal away from struck surface (vector)
    float impactClosing;     // m/s normal speed lost on impact
    ULONGLONG impactAt;      // GameMs of last solver impact
    float rotorSent[3];      // last commanded velocity for rotor-craft solver contact detection
    bool rotorSentValid;
    ULONGLONG rotorSentFrame;
    float rotorEscapeDir[3]; // outward pull-away direction after rotor hull impact
    ULONGLONG rotorEscapeUntil;
    bool edgeBack;           // past its soft edge (its arrival box, arriving): flying back in first (airbound.h KeepIn),
                             // its targets out there let be
    signed char edgeTurn;    // ...turning back from it: the side it turns on (KeepIn: +1 left, -1 right, 0 none)
    // Its arrival (airbound.h ArriveBox / Arrive): made past its soft edge (a call's, off the map), it keeps inside
    // `arrive`, drawn in after it as it flies in, until that is its soft box; `edgeSeen` once SoftEdge first saw it.
    bool edgeSeen,arriving;
    airbound::Box arrive;
};
// What it goes for (Pick, Lead) and its guns' and missiles' state (Fire, Missile).
struct Aim {
    const void* target;
    bool flyer;
    float aim[3],tgtPrev[3],tgtVel[3];
    ULONGLONG trackFrame;    // GameFrame of tgtPrev (PickTarget: the velocity from one frame's move only)
    ULONGLONG seenTarget;    // game ms it last had a target
    float out[3];            // extend / run-out / crank direction
    float outRun;            // m from the target its extend flies out to (Strike: PlanExtend, the room it has)
    float outAt[3];          // a teardrop extend's turn point (outTear): beside the line out, outRun along it
    float outLeg[3];         // a teardrop extend's leg: level, from where it was planned to outAt (its end: abreast of outAt)
    bool outTear;            // its extend is a teardrop to outAt (a box too small to fly straight out and round)
    ULONGLONG missileAt;     // its last missile salvo
    ULONGLONG lockAt;        // game ms the nose came onto the target within kMissileCone (0: not on it)
    ULONGLONG lockSeen;      // standing off with missiles: game ms the lock list last held a target (0: not)
    ULONGLONG gunsUntil;     // no lock came (kNoLockMs): guns only until then
    ULONGLONG gateAt;        // the last gun gate log (Fire)
    ULONGLONG bombAt;        // its last bomb (Fire)
    ULONGLONG rocketAt;      // its last rocket ripple (Fire)
    airchase::Closing closing;   // a charge drone's run at its target (JetFrame: airchase::Step)
};
// A carrier's work (CarrierGoal, LaunchDrones): hit (hpSeen fell) it sidesteps to evadeTo until evadeUntil, and
// not again before evadeAgain; it holds still while a drone docks (docking); its station follows its target.
struct CarrierState {
    Role drones;             // what it launches (blast, doll; else the drone): its body's mark's
    Body gunDrone=Body::drone;   // ...its gun drone (BodyRow::gunDrone): its body's mark's (NewEntry)
    float hpSeen,evadeTo[3];
    ULONGLONG evadeUntil,evadeAgain;
    bool docking;
    const void* stationFor;
    ULONGLONG dock[kCarrierDrones];   // its drones: game ms each is ready (kDroneOut: out)
    struct Slot { std::uint64_t token=0,lastToken=0;bool pending=false,ordered=false;float order[3]{}; } transaction[kCarrierDrones];
    ULONGLONG launchAt;      // its last launch
    ULONGLONG latchAt=0,latchUntil=0,releaseCueUntil=0;
    bool latchPosed=false;
    int sorties;             // its launches left (kCarrierSorties)
    float order[3];          // the player flying it sent its drones here (PlayerLaunchDrone): they work round it,
    bool ordered;            // ...within kOrderRange, instead of round the carrier
};
// A carrier's drone: its carrier (the carrier entry's control block; nullptr once that entry is gone) and its
// place on it. `carried` stays: a drone whose carrier is gone withdraws ("carrier lost").
struct DroneState {
    const void* mother;
    bool carried;
    bool wingsPosed=false,recoveryCue=false;
    int slot;
    ULONGLONG blastAt;       // a charge: game ms it went (0: not yet)
    std::uint64_t token=0; // carrier slot's exact all-peer child transaction
    // An Arsenal Bird's M101 strafing its mother's line while she circles (jet_sortie.cpp DroneStrafe,
    // src/drone_strafe_logic.h): on it (set), its leg, its lead (held once its strafe begins), the runs it made.
    bool runSet=false;
    dronestrafe::Leg runLeg=dronestrafe::Leg::open;
    float runLead=0.0f;
    int runs=0;
    dronestrafe::PassObservation observation;
};
// The Primer creatures' (primer.cpp). A centipede: the ones ahead of it and behind it in a long one (their
// entries' control blocks, nullptr: none), the tail it makes for to join, the trail it leaves (kPrimerTrail samples
// kTrailStep apart, newest at trailHead-1), its ground orbit. A dragonfly: its hunt (0 hunting, 1 striking,
// 2 darting off) and where it darts to. Both: their moving parts' bone records and bind locals (Pose), the
// legs' phase, the abdomen's curl.
constexpr int kPrimerTrail=24,kPrimerParts=18;
struct PrimerState {
    bool provoked,unfurled;
    ULONGLONG angerAt;
    bool init;
    const void* ahead;
    const void* behind;
    const void* joining;
    ULONGLONG lookAt;        // its last look for a tail to join
    float trail[kPrimerTrail][3],last[3];
    int trailCount,trailHead;
    ULONGLONG trailFrame;
    float frameStart[3];
    float orbit,seed;
    float diveTo[3];
    ULONGLONG nextCast[2];
    int hunt;
    ULONGLONG huntAt;
    float dartTo[3];
    const unsigned char* poseModel;
    unsigned char* poseRec[kPrimerParts];
    float poseBind[kPrimerParts][16];
    bool posed;              // every part found (its moving parts, then its aimed mounts: Pose)
    float phase,curl;
    ULONGLONG logAt;
    ULONGLONG regrowAt;      // a split's new front: game ms its head began to grow back (0: not growing)
    ULONGLONG tailAt;        // ...a split's new end: game ms its tail began to grow back (0: not growing)
    float writheFace[3];     // writhing: the way it pointed when it began (Writhe swings it about that)
    float bloodAt[3],bloodDamage;   // hits since its last frame (PrimerMessage): the last one's point, their damage
    float headShown,tailShown;   // how much of its head / tail showed last frame (a corpse keeps them)
    const char* what;        // what it did this frame, and what it fired (Debug, Trace: 1 spit, 2 stinger, 4 barbs)
    int fired;
    ULONGLONG traceAt;
};
// The bomb bay of a jet that takes over a bomber (jet_bay.cpp).
struct BayState {
    unsigned char* ifc;      // the bomb bay (see kIfcCtor), or nullptr
    float bombAt[3],bombDir[3],bombAlt,bombSpeed,fireDist,reach;
    bool bombing;            // the bay is open
    float bayFrom;           // m along the line (from the target, + past it) where the bay opened
    std::int32_t baySteps;   // steps of the open bay: its drop point is bayFrom+reach+baySteps x speed a frame
    ULONGLONG bayOpenAt;     // game ms the bay opened
    const void* hold;        // the stock bomber kept (hidden) while the bay is there: its call's marker stays up
    const void* bombOwner;   // whose bombs the bay drops (the caller: the bomb rounds' owner)
    ULONGLONG bombClear;     // game ms until which the owner's rounds still pass its flight (0: bay open)
};
// The gunship's side guns besides its shells (jet_bay.cpp kSideGuns, in this order): the 40 mm long-range cannon and the
// 25 mm gatling (an AC-130's three guns with the shells).
enum class SideGun : int { cannon, gatling, count };
// A side gun's own clock (jet_bay.cpp GunShot / GunAtTarget).
struct GunClock {
    ULONGLONG at;            // its last round
    int shots;               // ...and how many it has fired (the gatling's spread pattern counts on it)
    ULONGLONG lookAt;        // the NPCs' last look along its line (GunAtTarget: a ray a gap at the most)
    int held;                // ...and how many found the map in the way (logged every tenth)
    int ownHeld;             // ...and how many would have crossed the gunship's own airframe (gunmuzzle.h Clears)
    ULONGLONG ownHeldAt;     // ...the last such logged
};
// The gunship's shells and its side guns (GunshipFire): three guns, each with its own gap.
struct ShellState {
    ULONGLONG gunAt;         // its last shell
    int gunShots;            // ...and how many it has fired
    int shellHeld;           // ...and how many were held off its own airframe (gunmuzzle.h Clears)
    ULONGLONG shellHeldAt;   // ...the last such logged
    GunClock guns[static_cast<int>(SideGun::count)];
};

// The targets a jet goes for by what its stores can strike (the user, 2026-10-09: loads made before the battle, "飞机可以
// 全带炸弹，或者全带导弹"): carrying only air-to-air stores, flying targets first; only ground ones (air-to-ground
// missiles, bombs, rockets), ground targets first; mixed or empty: its kind's own.
constexpr Prefer LoadoutPrefer(Prefer kind,int airRounds,int groundRounds) noexcept {
    return airRounds>0 && groundRounds<=0 ? Prefer::air : groundRounds>0 && airRounds<=0 ? Prefer::ground : kind;
}
// A sortie call's jet (jet_sortie.cpp, docs/plans/plan-2026-10-25-strikes.md §1.2): its pass, its line through the mark
// (sortie_plan.h), how far it is (phase: the gun run's dive begun, the hit and run's climb), what it let go (fired, its
// last bomb at bombAt; its last missile seen, missileSeen) and at whom (struck: each missile another target), a lap.
struct Sortie {
    SortiePass pass=SortiePass::none;
    bool done=false;
    sortie::Line line{};
    float runHalf=0.0f;
    float shotPoint[3]{};
    bool strafing=false;
    const void* bombWeapon=nullptr;
    int bombAmmo=0;
    ULONGLONG begun=0,phaseAt=0,bombAt=0,missileSeen=0;
    int phase=0,fired=0;
    const void* struck[8]{};
    int struckCount=0;
    sortie::Lap lap{};
    // A marked strafe's (gunRun with runHalf): the lead its window opens at and the lead it closes to as its point walks
    // the line (sortie_plan.h ClosingLead / ClosingFor, from its height until its strafe begins, then held; a level bomb
    // run's both its bombs' throw) and its leg (src/strike_path.h: in, strafe, over; never back).
    float strafeLead=0.0f,strafeClose=0.0f;
    strike::Leg leg=strike::Leg::in;
    spread::Place place{};   // its slot in its call's formation (flight_spread.h: its lane, its break)
    // Its run planned once before it starts (flight_plan.h; jet_sortie.cpp PlanRun): level (bombs only) or a dive, the
    // lowest it comes to over the mark (floorOver: its lane's ground and buildings, its bombs' blast, its pull-out), the
    // level run's height (levelOver), its layer over its formation; locked: on its strafe / bomb leg, where neither its
    // formation nor a building's aside turn moves it (planned clear) -- the ground's hard floor still holds.
    bool planned=false,level=false,locked=false;
    float floorOver=sortie::kStrafeFloor,levelOver=0.0f,layer=0.0f;
    // An air sweep's (airSweep: jet_sortie.cpp): the mark it was called on (its line's point is its lane's, beside it), the
    // flyers about which it fights (jet_combat.cpp VisitTarget: sortie_plan.h SweepTakes), and how far it is (SweepStep).
    float mark[3]{};
    sortie::Sweep sweep{};
};
constexpr int kNpcStores=16; // native holder limit, independent of player loadouts
struct Jet {
    fixedwing::Solver flightSolver{};
    ObjRef ref;              // the vehicle: address and weak-this control block, on which a weak reference is
                             // held while the entry is (HoldRef): the block outlives the object, so a destroyed
                             // jet is told by its use count and no other object can take its block's address
    Role role;
    Mode mode;
    ULONGLONG bornAt,seen,modeAt,loggedAt;
    ULONGLONG lastStep;   // GameMs of the last frame step (GameStep)
    float anchor[3];         // where it patrols when there is no player
    bool reap;               // withdrawn: delete from another object's update (JetReap)
    bool loadSet;            // loadPrefer read this frame from its stores (jet.cpp; else its kind's preference)
    Prefer loadPrefer;       // LoadoutPrefer of its stores
    bool gunless;            // known stores, no gun rounds to fall back on
    bool spentStores;        // autonomous gun jet with no usable rounds
    const char* why;         // why it withdrew
    ULONGLONG emptyFrame;    // the game frame its rider was put off for the reap (JetReap: the delete waits for it), 0 none
    bool launched;           // made at run time (jet_spawn.cpp: a call's, a drone): anchor is its strike point
    // Body properties are fixed for this entry's retained vehicle.
    // Use them for each pair, but read the live position and phase.
    flightplan::Size trafficSize=flightplan::Size::light;
    bool hostileBody=false;
    bool crewless=false;     // its body's BodyRow::crewless (NewEntry)
    bool liftFans=false;     // its body is the support's Helicarrier (LiftFanJet, NewEntry): its thrusters reach as
                             // nacelle_reach.h kHelicarrier, not the V508's pods (jet_flight.cpp Thrusters)
    bool supportMetadata=false; // remote carrier metadata alone never drives native input
    bool supportDrone=false,supportPending=false; // staged network drone: no AI/fire before every peer activates
    bool entered;            // ...its first attack run begun: its arrival over (Entering)
    bool escort;             // ...or the player, while seen (a call's follow variant; anchor: where they were last)
    unsigned flight;         // its rounds pass through the other jets of this flight (kPlacedFlight)
    int wing;                // its place in its flight: its patrol ring, a carrier's way round its orbit
    ULONGLONG fuelMs;
    bool farOff;             // its render node is not the one FarRender knows: far rendering left alone
    Motion m;
    Aim t;
    struct Cell { const void* weapon{}; ULONGLONG ready{}; int pending{}; };
    Cell cells[kNpcStores]{};
    ULONGLONG nextCell{};
    Surfaces surf;           // its elevons, or a carrier's thrusters (Elevons, Thrusters)
    CarrierState carrier;
    DroneState drone;
    BayState bay;
    ShellState shells;
    Burden burden{1.0f,0.0f};   // what its stores weigh (BurdenOf; JetSteer)
    // A thrown drone (JetLaunchThrown): no carrier, it works round where its bomb landed, taking targets within
    // `reach` of it (0: its kind's range; the carrier's drones reach as far as their carrier sends them), and a
    // charge out of fuel goes off there instead of flying away (jet.cpp Leave).
    bool thrown=false;
    float reach=0.0f;
    int flares=4;               // flare pairs left (jet.cpp NpcFlares)
    bool barrelsLogged=false;   // its guns' barrels against its nose logged (JetBarrelLog: once a jet, they do not move)
    ULONGLONG flareAt=0,flareLook=0;   // its last pair; its last look for a missile coming
    // The map's Broken Arrow orders (JetCommand): DECOY a pair of its flares dropped next frame (NpcFlares), ALTITUDE high
    // (kind.alt times mapcmd::kJetHighShare), SPRINT its afterburner until burnUntil (game ms; mapcmd::kAfterburnerSpeed).
    // `heightOrdered` once an ALTITUDE order came: arriving (Entering) it flies that, not the height it came at.
    bool flareNow=false,high=false,heightOrdered=false;
    ULONGLONG burnUntil=0;
    PrimerState primer;
    bool cmdMoving=false;       // reach a new map order before taking another target
    Command cmd{};              // a map command (JetCommand, mapcmd.cpp): what it works round instead (jet.cpp JetFrame)
    // A map focus order's target (JetCommand: the enemy the player marked, as a squad's focus takes it): attacked before
    // any other, wherever in the play area, past its order's range and its way to its order's point; let go once it is no
    // longer among the enemies (dead, gone: PickTarget) or another order comes. Its point and its order stay as they were.
    ObjRef focus{};
    // A ferry (JetFerry, transport.cpp: the paratroop plane): kFerryAlt m over its drop point, taking no target at all on
    // the way or after (it carries soldiers, not bombs). Its passes (Ferry, ferry_line.h): along `ferryLine`, the straight
    // line from off the map through the point to off the map past it, either way in turn (`ferryPass`) until its stick is
    // out (JetFerryDone); past the end of that pass: deleted there (Ferry sets reap), off the map.
    // Its mission phase (jet_logic.h: fly / ferry / recover / withdraw), changed only by EnterPhase (jet_flight.cpp), and
    // the game ms it entered it (Away's kWithdrawStuckMs).
    jetphase::Phase phase=jetphase::Phase::fly;
    ULONGLONG phaseAt=0;
    // Held by a Dreadnought's hangar (JetHangarHold: on its lift, being brought in, launched off its deck): the hangar's
    // velocity and spin are its motion (m.vel / m.omega), whoever sits in it; fresh while heldFrame is this frame or the last.
    bool held=false;
    ULONGLONG heldFrame=0;
    support::PassLine ferryLine{};
    ferry::Pass ferryPass{};
    Sortie sortie{};            // a sortie call's one pass (jet_sortie.cpp)
    // A follow order another machine's player gave it (JetCommand's requester; online the order is run here, where the
    // jet flies): held weakly (HoldRef) until another order; `followAt` where they are this frame, `followSeen` while
    // they are there (JetFrame). This machine's player's follow order holds none: player.pos is theirs.
    ObjRef followBy{};
    float followAt[3]{};
    bool followSeen=false;
    // Flying escort on the player it follows this frame (JetFrame; jet_escort.h): no target, its guns' weapon, the
    // anchor the player (a follow order, a call's follow variant); `escortTrack` their motion.
    bool escorting=false;
    jetescort::Track escortTrack{};
    unsigned char* Vehicle() const noexcept { return static_cast<unsigned char*>(const_cast<void*>(ref.obj)); }
};
// Two airborne carriers, their two complements, the deck drones and both
// flights of mission aircraft can coexist with player support calls.
constexpr int kMaxJets=128,kPatrolRings=6;
extern Jet jets[kMaxJets];
inline const Kind& KindOf(const Jet& j) noexcept { return KindOf(j.role); }
// The plugin's drones (drone, blast, doll): no one sits in them. One the plugin launched (Launch: a carrier's, the
// submarine carrier's, a thrown one) is flown by JetFrame with its seats empty (heli.cpp HeliFrame, JetFliesItself):
// since the real crews (2026-10-08) no soldier can walk aboard a drone made in the air, and none is made in it
// (docs/notes/real-npc-crew.md), so a drone that waited for a pilot fell from where it was launched (2026-10-09 log: six
// doll drones driver=0, seats=[-], falling through the ground). Every crewed body comes with its real crew instead
// (support_dispatch.cpp: made inside it, seated at spawn); Launch makes no crewed one.
constexpr bool Unmanned(Role r) noexcept { return r==Role::drone || r==Role::blast || r==Role::doll; }
constexpr bool Unmanned(const BodyRow& b) noexcept { return Unmanned(b.role) || b.crewless; }
inline bool FliesItself(const Jet& j) noexcept { return j.launched && (Unmanned(j.role) || j.crewless); }
inline int IndexOf(const Jet& j) noexcept { return static_cast<int>(&j-jets); }

// Retargeting abandons an old attack but preserves ammunition cooldowns and lifecycle flight modes.
inline void ApplyMapCommand(Jet& j,const Command& cmd,ULONGLONG ms) noexcept {
    j.cmd=cmd;j.cmdMoving=cmd.order!=Order::none;j.focus={};
    j.t.target=nullptr;j.t.trackFrame=0;j.t.lockAt=0;j.t.lockSeen=0;
    j.carrier.stationFor=nullptr;j.carrier.evadeUntil=0;
    if(!jetphase::Leaving(j.phase) && j.mode!=Mode::takeoff && j.mode!=Mode::bomb)
        {j.mode=Mode::patrol;j.modeAt=ms;}
}

// A map focus order: `target` attacked first (Jet::focus); the order and the point it works round are kept. The attack it
// flew is abandoned as a new order's is (ApplyMapCommand).
inline void ApplyMapFocus(Jet& j,const ObjRef& target,ULONGLONG ms) noexcept {
    j.focus=target;
    j.t.target=nullptr;j.t.trackFrame=0;j.t.lockAt=0;j.t.lockSeen=0;
    j.carrier.stationFor=nullptr;j.carrier.evadeUntil=0;
    if(!jetphase::Leaving(j.phase) && j.mode!=Mode::takeoff && j.mode!=Mode::bomb)
        {j.mode=Mode::patrol;j.modeAt=ms;}
}

// Patrol flies a ring rather than the centre. Arrival must include that ring, including outer wing slots;
// the wider leash also includes its attack's extension so an ordinary pass can finish.
// A gunship (Weapon::shells) fights from its circle out to `range` (TargetRange: its cannon's reach): it has arrived
// once inside that, not only on its 600 m ring (2026-11-08 「炮艇机要盘旋一会才能参战」: it spiralled in from 1800 m without
// taking a target). The leash stays 100 m past it, so the boundary does not alternate.
inline bool MapCommandMoving(Jet& j,const float* pos,const float* anchor,float range) noexcept {
    const Kind& k=KindOf(j);
    const float ring=k.patrol+k.patrolStep*static_cast<float>(j.wing%kPatrolRings);
    const float arrive=std::fmax(40.0f,k.weapon==Weapon::shells ? std::fmax(ring+40.0f,range) : ring+40.0f);
    const float leash=std::fmax(range,std::fmax(arrive+100.0f,k.extendOut));
    return AirCommandTransit(j.cmd,j.cmdMoving,pos,anchor,arrive,leash);
}

// What a jet works round under a map command (mapcmd.cpp): the point it was sent to guard, the player it was told to
// follow (while they are seen), else `own` (its call's strike point, the player it escorts, where it was placed).
inline const float* CommandAnchor(const Jet& j,bool follow,const float* own) noexcept {
    if(j.cmd.order==Order::guard)return j.cmd.at;
    if(j.cmd.order==Order::follow && j.followBy.ctrl)return j.followSeen ? j.followAt : own;   // another machine's player
    if(j.cmd.order==Order::follow && follow)return player.pos;
    return own;
}

// A called jet on its way to `target` (support_aircraft.h SupportEntry): its own arrival (MapCommandMoving cleared
// cmdMoving on its ring, a gunship's inside its reach), never a distance the dispatcher picks. A focus order the player
// gave it meanwhile takes it at its enemy first: still flying in.
inline SupportEntry SupportEntryOf(const Jet& j,const float* target) noexcept {
    if(j.reap || jetphase::Leaving(j.phase))return SupportEntry::gone;
    if(j.sortie.pass!=SortiePass::none)return SupportEntry::sortie;   // its one pass, then away (jet_sortie.cpp)
    if(j.cmd.order!=Order::guard || j.cmd.at[0]!=target[0] || j.cmd.at[1]!=target[1] || j.cmd.at[2]!=target[2])
        return SupportEntry::superseded;
    return j.cmdMoving || j.focus ? SupportEntry::flying : SupportEntry::arrived;
}

// --- Math ---
inline float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline float Len(const float* a) noexcept { return std::sqrt(Dot(a,a)); }
inline float Clamp(float v,float lo,float hi) noexcept { return v<lo ? lo : v>hi ? hi : v; }
inline void Cross(const float* a,const float* b,float* out) noexcept {
    const float c[3]={a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
    std::memcpy(out,c,12);
}
// Scales `a` to unit length; false (and `a` untouched) when it is too short.
inline bool Normalize(float* a) noexcept {
    const float l=Len(a);
    if(!std::isfinite(l) || l<1e-4f)return false;
    a[0]/=l;a[1]/=l;a[2]/=l;
    return true;
}
inline float HorizDist(const float* a,const float* b) noexcept {
    const float dx=a[0]-b[0],dz=a[2]-b[2];
    return std::sqrt(dx*dx+dz*dz);
}

// --- jet.cpp: the table ---
// Identity (see Jet::ref): the object `r` names is still there (its use count, not deleted). Read under the
// caller's __try.
bool Alive(const ObjRef& r) noexcept;
// The entry flying `v` (the same object), or nullptr.
Jet* FindJet(const unsigned char* v) noexcept;
// A new entry for jet `v` (what it is comes from its mark), or nullptr: not a jet, or kMaxJets entries of live
// jets (logged at most every few seconds; the jet is not taken over).
Jet* NewEntry(unsigned char* v,ULONGLONG ms) noexcept;
bool SlotFree() noexcept;                 // NewEntry would find an entry (logged when not, at most every few seconds)
void JoinFlight(Jet& j,unsigned flight) noexcept;   // its flight and its place in it
bool IsJetVehicle(const unsigned char* v,Role* role,Role* drones) noexcept;
bool HostileJet(const unsigned char* v) noexcept;   // a jet body of the enemy's (BodyRow::hostile)
bool CrewlessJet(const unsigned char* v) noexcept;  // a jet body flown with no one in it (BodyRow::crewless)
Body GunDroneOf(const void* v) noexcept;           // the gun drone a carrier `v` launches (BodyRow::gunDrone by its
                                                   // mark; Body::drone for anything else: the submarine carrier)
bool LiftFanJet(const unsigned char* v) noexcept;   // the support's Helicarrier (Body::supCarrier ..): its lift fans tilt
void SetJetTeam(unsigned char* v,std::int32_t team) noexcept;   // jet_spawn.cpp: SetTeam, registered with the team manager
// Whether jet `o` is flown: in the table and flown within kStaleMs (its position and command are current).
inline bool Flown(const Jet& o,ULONGLONG ms) noexcept {
    if(!o.ref || o.supportPending || o.supportMetadata)return false;
    // Registered remote support is updated by native replication, not our flight step's seen clock.
    // NewEntry holds the weak reference through Release. Check live
    // use count, identity, removal and death even within a single pass.
    return o.supportDrone ? !o.reap && objref::ExistsHeld(o.ref) && !o.Vehicle()[kDead] : ms-o.seen<=kStaleMs;
}

// A called jet's arrival (the user, 2026-10-05: "有些入场情况，可以一开始就进入攻击状态"): launched by a call, kEntryMs
// at most, until its first attack run begins (entered). Strike flies it in at its attack speed and the height it came
// at, turning onto its target, where it used to climb to its attack height and, the target off its nose, fly out up
// to 2.2 km and 12 s first to come round.
constexpr ULONGLONG kEntryMs=15000;
inline bool Entering(const Jet& j,ULONGLONG ms) noexcept { return j.launched && !j.entered && ms-j.bornAt<kEntryMs; }

// --- jet_flight.cpp ---
void SetMode(Jet& j,Mode m,ULONGLONG ms) noexcept;
// Its mission phase's one way of changing (jetphase::Transition): false, unchanged, for an illegal one. Into or out of
// recover / withdraw its mode goes to patrol at `ms` (as SetMode to the old Mode::withdraw / recover, and back, did).
bool EnterPhase(Jet& j,jetphase::Event e,ULONGLONG ms) noexcept;
void Withdraw(Jet& j,const char* why,ULONGLONG ms) noexcept;
// Withdrawing it climbs kWithdrawClimb over `viewer` and flies away from them (a bomber on along its run) at full speed,
// off the map, and is deleted only out there (never in front of the player): ArrivalAircraftGone (past their draw distance,
// or in a cloud), or kWithdrawNear once past
// its soft edge (or held by a wall, or after kWithdrawStuckMs of withdrawing).
constexpr float kWithdrawNear=900.0f,kWithdrawClimb=300.0f;   // (kWithdrawFar 1600: support_arrival.h ArrivalAircraftGone since 2026-12-12)
constexpr ULONGLONG kWithdrawStuckMs=60000;
// The soft edge (airbound.h: SoftEdge for a wing, Hover's goal for a rotor) holds every NPC jet in but one withdrawing:
// that one leaves the map (the user, 2026-10-26: 「空中支援不会退场」). Held in, a withdrawal never got kWithdrawNear from a
// player in the middle of a map whose soft box is under ~900 m a side of them (a stock map's ground ~1500 m: soft +-750
// m), and flew round inside it under RTB for the rest of the mission.
inline bool SoftEdgeHolds(const Jet& j) noexcept { return j.phase!=jetphase::Phase::withdraw; }
// A sortie's straight pass (a gun run or a missile pass: jet_sortie.cpp) is flown on its line from off the map, down it
// and off the map again (Away): it never turns round inside the ground, so neither the soft edge bends it (SoftEdge, as
// a ferry's line) nor a small ground's turn holds its speed down (Wing's TightSpeed): it flies its kind's attack speed.
// Held to TightSpeed a DN fighter's gun run on a stock map flew 138 m/s for its 235 (the user, 2026-12-10: 「他完全不像
// 一个正常的飞机支援」), its whole plan (leads, turns, floor) made for 235. A gunship's lap circles the mark: held.
inline bool StraightSortie(const Jet& j) noexcept {
    return j.sortie.pass==SortiePass::gunRun || j.sortie.pass==SortiePass::missilePass;
}
// Withdrawing: its guidance (`want`, `speed`) away from `viewer`, and its reap once out of sight (ArrivalAircraftGone). `walled`:
// Sense found it held by a wall this frame.
void Away(Jet& j,const Kind& kind,const float* pos,const float* nose,const float* viewer,bool walled,ULONGLONG ms,float* want,
          float* speed) noexcept;
// Clearance / Ceiling / the body part / the attitude command are the 506 body's shared tools (body506.h:
// GroundClearance, CeilingY, FixBodyPart506, BodyAttitude), the same for the carrier and the player jets.
void Toward(const float* pos,const float* goal,float* out) noexcept;
void Level(const float* pos,const float* dir,float height,float* out) noexcept;
bool Sense(Jet& j,const float* pos,ULONGLONG ms) noexcept;
bool NearWall(const Jet& j,const float* pos,float range,ULONGLONG ms) noexcept;
// `clear`: GroundClearance(pos) this frame (the frame step has it: no second ray).
void Guard(Jet& j,const float* pos,float clear,float* want,ULONGLONG ms) noexcept;
// Trend-based 3D obstacle avoidance & impact pull-away for rotor/cruising NPC craft (carriers, Arsenal Bird, drones).
void RotorAvoid(Jet& j,const Kind& k,const Jet* mother,const float* pos,float clear,float* goal,float* speed,
                ULONGLONG ms) noexcept;
// The soft edge (airbound.h) a jet of its kind keeps inside: the play edge (world.h PlayEdge) less its band (ini
// AirSoftEdge / AirSoftTurns: at least that many of its full-speed turn diameters); `band` gets the band's width.
airbound::Box JetSoftBox(const Jet& j,float* band=nullptr) noexcept;
// The box its edge holds it in now: its arrival box while it is arriving (Motion::arriving), else its soft box.
inline airbound::Box JetHeldBox(const Jet& j) noexcept { return j.m.arriving ? j.m.arrive : JetSoftBox(j); }
// m/s: the most a wing of kind `k` flies inside a play area of half size `half` (turns that fit it; jet_flight.cpp).
float TightSpeed(const Kind& k,float half) noexcept;
// m: its turn's radius at `speed` with its stores' `mass` (the g its thrust holds, kTurnWide).
float TurnRadiusOf(const Kind& k,float mass,float speed) noexcept;
// m/s: the most of `speed` it holds with its stores' drag (drag ~ v^2: the root of 1 + their share; JetSteer).
inline float HeldSpeed(const Burden& b,float speed) noexcept { return speed/std::sqrt(1.0f+(b.drag>0.0f ? b.drag : 0.0f)); }
// A call's jet made in the air: flying along `nose` (unit) at its kind's cruise as its stores (j.burden) let it hold.
void AirborneStart(Jet& j,const Kind& k,const float* nose) noexcept;
// The anchor it works round, put inside its soft box less its patrol circle (`room` holds the copy when it moved).
const float* SoftAnchor(const Jet& j,const float* anchor,float* room) noexcept;
void HoldOffGround(Jet& j,const float* pos,float clear,float dt,ULONGLONG ms,float rest=0.0f) noexcept;
float Patrol(const Jet& j,const float* pos,const float* anchor,float height,float* want) noexcept;
// A ferry's passes along its line (Jet::ferry, the paratroop plane; ferry_line.h), `height` over it. Returns the speed to fly
// it at (FerrySpeed: its slowest loiter, the stick jumps over the point); past its last pass's end sets reap.
float Ferry(Jet& j,const float* pos,float height,float* want) noexcept;
// m/s a ferry of kind `k` flies at, and m: its turn's radius there (the room its line's ends keep: support_entry.h PassEnd).
float FerrySpeed(const Kind& k) noexcept;
float FerryTurn(const Kind& k) noexcept;
// The bombing run's line (jet_bay.cpp BombRun): level at `height` toward the point `lead` m on along the line through `at`
// (unit horizontal `dir`) from where it is, as Ferry follows its line; BombLead: that lead at `speed`, its turn's radius at
// kBombG (at least ferry::kLeadLeast): the lead no shorter than the turn, the turn onto the line never overshoots it.
void BombLine(const float* pos,const float* at,const float* dir,float lead,float height,float* want) noexcept;
float BombLead(float speed) noexcept;
// `lift`: m/s^2 of vertical acceleration apart from the kind's thrust (hover_lift.h: the player's); 0, one budget (the NPCs').
// `npcGoal`: clamp autonomous goals to the NPC soft band; player control and its hail pass false.
void Hover(Jet& j,const Kind& k,const unsigned char* v,const float* pos,const float* goal,const float* face,float speed,float climb,
           float dt,float lift=0.0f,bool npcGoal=true) noexcept;
// A carrier that never hovers (CarrierSpec::hovers false: the Arsenal Bird) along its track toward `goal` at `speed`:
// banked turns, eased speed and climb (jet_flight.cpp; its numbers here: tools/jet_obstacle_sim.cpp --cruise-suite holds
// a flight to them): the bank at most kCruiseBank (rad), its turn onto the goal in kCruiseTurnTau s, its bank onto that in
// kCruiseBankTau s; its climb kCruiseClimbGain of the height to go a second, at most kCruiseClimbShare of its speed, the
// vertical speed changed at most kCruiseVyAcc m/s^2.
inline constexpr float kCruiseBank=0.35f,kCruiseTurnTau=6.0f,kCruiseBankTau=1.5f;
inline constexpr float kCruiseClimbGain=0.1f,kCruiseClimbShare=0.2f,kCruiseVyAcc=0.6f;
void Cruise(Jet& j,const Kind& k,const unsigned char* v,const float* pos,const float* goal,float speed,float climb,float dt) noexcept;
// A wing's step toward `want` at `speed`: the path, the body's attitude onto it, its pose (elevons).
void Wing(Jet& j,const Kind& k,unsigned char* v,const float* pos,float clear,const float* nose,float* want,float speed,float dt,
          ULONGLONG ms) noexcept;
// `clear`: the bottom's clearance over the ground (playerjet FloorClear); near it the nacelles keep over it
// (nacelle_reach.h). The NPCs' carriers keep kMinAlt * 2 over the ground: none.
void Thrusters(Jet& j,const Kind& k,unsigned char* v,float dt,ULONGLONG ms,float clear=1e9f) noexcept;
// The Arsenal Bird's propellers turned to where game time `ms` has them (jet_flight.cpp kPropNames): v any copy of it, run
// here or on another machine, an NPC's or a player's (crew::JetPropellers, from HeliFrame).
void SpinProps(unsigned char* v,ULONGLONG ms) noexcept;
bool PoseArsenalWings(unsigned char* v,float folded) noexcept;
bool PoseArsenalRack(unsigned char* v,float extension) noexcept;
void ArsenalPose(Jet& j,ULONGLONG ms) noexcept;
void ArsenalDockSound(const float* pos,bool capture) noexcept;
// --- jet_hooks.cpp ---
// The Arsenal Bird or an M101 (any copy, any machine: crew::JetPropellers): its flight body into the family's collision group.
void ArsenalFamily(unsigned char* v) noexcept;
void ResetWalls() noexcept;
constexpr float kHoverClimb=12.0f;     // m/s up or down at the most
constexpr float kHoverLeave=500.0f;    // m: leaving, it heads this far along its way out

// --- jet_combat.cpp ---
// The pilot's seat weapons: guns (straight, fastest round speed for the lead), the homing missile.
// What its weapons are, as their SGOs set them: the guns' speed, drop and reach (AmmoSpeed x AmmoAlive), the
// homing weapons' lock range (LockonRange); rounds left, targets locked. Its stores (stores.h) besides: until
// PickStore the missile counts are every homing weapon's; after it, the one store picked for the target's (pick).
struct Arms {
    float gunSpeed,gunGravity,gunRange,missileRange;
    std::int32_t guns,missiles,locked,bombs;
    bool hasGun,hasMissile,hasRocket;   // hasRocket: a rocket store (StoreRole::rocket), spent or not
    bool gunHeld;   // a gun's native weapon update actually latched its trigger on the last frame
    Store stores[kNpcStores];
    const void* sweepLock[kNpcStores]{};  // first live enemy locked by each air store on this sweep frame
    int storeCount,pick;     // pick: the missile store PickStore chose (-1: none, or no stores: the stock fire byte)
    int rocket;              // the rocket store with rounds left (StoreRole::rocket), or -1
};
Arms ReadArms(unsigned char* v) noexcept;
inline void SetLoadPreference(Jet& j,const Kind& kind,const Arms& arms) noexcept {
    int air=0,ground=0;
    for(int i=0;i<arms.storeCount;++i) {
        const Store& s=arms.stores[i];
        if(s.ammo<=0)continue;
        const auto role=s.spec->role;
        if(role==StoreRole::air)++air;
        else if(role==StoreRole::ground || role==StoreRole::bomb || role==StoreRole::rocket)++ground;
    }
    j.loadSet=true;
    j.loadPrefer=LoadoutPrefer(kind.prefer,air,ground);
    j.gunless=arms.guns<=0 && air+ground>0;
    j.spentStores=kind.weapon==Weapon::guns && arms.storeCount>0 && arms.guns<=0 && air+ground==0;
}
inline float GunReach(const Kind& k,const Arms& a) noexcept { return a.gunRange<k.gunOpen ? a.gunRange : k.gunOpen; }
// The missile for the target: of the stores of its kind (air-to-air at a flyer, else air-to-ground) with rounds,
// prefer a native lock in range, then the shortest store reaching beyond `dist`,
// else the longest. The arms' missile counts become that store's.
// During an air sweep an in-range store already locked on sweepTarget takes precedence.
void PickStore(Arms& a,bool flyer,float dist,const void* sweepTarget=nullptr) noexcept;
// The distance a jet fires its missiles from: its role's standoff, within what its missile locks (0: never).
inline float MissileReach(const Kind& k,const Arms& a) noexcept {
    return k.missileRange<a.missileRange ? k.missileRange : a.missileRange;
}
void Lead(const float* from,const float* aim,const float* tv,const Arms& a,float* out) noexcept;
// The target as the role prefers among the enemies within `range` of `anchor` (the current one counting nearer):
// j.t gets it and its motion, or none.
void PickTarget(Jet& j,unsigned char* v,const float* pos,const float* anchor,float range,float dt,ULONGLONG ms,const Arms* sweepArms=nullptr) noexcept;
// The guns' and missiles' attack (Weapon::guns, with a target): `want`, `speed`; whether the guns and the
// missile may fire this frame.
void Attack(Jet& j,const Arms& arms,const float* pos,const float* nose,const float* lead,float height,ULONGLONG ms,float* want,float* speed,
            bool* gunsOk,bool* missileOk) noexcept;
// Whether a jet may use its weapons now (every weapon of every kind: guns, missiles, shells): flown by the
// plugin (JetPilot), a target, and not taking off, going back or leaving.
bool WeaponsFree(const Jet& j) noexcept;
void Fire(Jet& j,unsigned char* v,const float* pos,const float* nose,const float* lead,bool gunsOk,bool missileOk,const Arms& a,
          ULONGLONG ms) noexcept;
// A carrier's own missiles (the Arsenal Bird's VLS, Kind::missileRange > 0): see jet_combat.cpp.
void VlsFire(Jet& j,const Kind& k,const float* pos,const Arms& a,ULONGLONG ms) noexcept;

// --- jet_sortie.cpp ---
// A sortie's start (ActivateSupportAircraft): its pass at `mark`, its line the lane of its `place` in its flight
// (flight_spread.h LaneLine) along the way it flies.
void SortieBegin(Jet& j,SortiePass pass,const float* mark,const float* pos,const float* heading,ULONGLONG ms,
                 const sortie::RunSpec& run={},const spread::Place& place={}) noexcept;
// Its way out after its pass (Away): its lane's break (flight_spread.h BreakAway).
// Inline: the flight code (jet_flight.cpp) calls it, and it is all the lane's own geometry (no sortie state machine).
inline void SortieAway(const Jet& j,float* away) noexcept { spread::BreakAway(j.sortie.line,j.sortie.place,away); }
// Its guidance this frame (Guide, before its kind's): true when it set `want` / `speed` (and the fire gates); false: its
// kind's own (the gunship's circle) or done.
// An Arsenal Bird's M101 (not one of her escorts) on its straight strafe down her line while her lap goes on: false
// when it is not one, or she is not circling (its usual guidance then).
bool DroneStrafe(Jet& j,const Kind& kind,const Arms& arms,const Jet& mother,const float* pos,const float* nose,
                 float* want,float* speed,bool* gunsOk,bool* missileOk) noexcept;
bool SortieGuide(Jet& j,const Kind& kind,const Arms& arms,const float* pos,const float* nose,float height,
                 ULONGLONG ms,float* want,float* speed,bool* gunsOk,bool* missileOk) noexcept;
// Its bombs (the carpet's, the hit and run's), after the fire step.
void SortieFire(Jet& j,const unsigned char* v,const float* pos,const Arms& arms,ULONGLONG ms) noexcept;
bool SortieStruck(const Jet& j,const void* object) noexcept;      // a target one of its missiles went at already
ULONGLONG SortieLockMs(const Jet& j,ULONGLONG stock) noexcept;    // Fire's lock hold and missile gap for a sortie's pass
ULONGLONG SortieMissileGapMs(const Jet& j,ULONGLONG stock) noexcept;
void JetLog(const Jet& j,const unsigned char* v,const float* pos,const Arms& a,float speed,float clear,ULONGLONG ms) noexcept;
bool JetBarrelLog(const unsigned char* v,const float* pos) noexcept;
void ResetTargets() noexcept;

// --- jet_carrier.cpp ---
// Metadata gathered for a carrier owned elsewhere may become an autonomous
// carrier after its actual native pilot/authority changes.
bool CarrierMetadataReady(Jet& carrier,ULONGLONG ms) noexcept;
constexpr float kTriggerHeld=4.0f;
constexpr ULONGLONG kDroneSortieMs=30000,kIdleMs=4000,kKamikazeSortieMs=90000;
Jet* MotherOf(const Jet& d) noexcept;
// Whether drone `d` keeps round its carrier `mother` instead of where it was sent (CarrierSpec::escorts: its odd places).
bool EscortsMother(const Jet& d,const Jet& mother) noexcept;
bool Recover(const Jet& d,const Jet& mother,const float* pos,float* want,float* speed) noexcept;
void Dock(Jet& d,Jet& mother,ULONGLONG ms) noexcept;
void CarrierGoal(Jet& c,const Kind& k,const float* pos,const float* anchor,float height,float hp,float hpMax,ULONGLONG ms,
                 float* goal,float* face,float* speed) noexcept;
void LaunchDrones(Jet& c,const float* pos,const float* nose,ULONGLONG ms) noexcept;
bool OutOfDrones(const Jet& c) noexcept;
void Detonate(Jet& j,Jet* mother,float dist,ULONGLONG ms) noexcept;
void Blast(Jet& j,unsigned char* v,ULONGLONG ms) noexcept;
bool DollMake(int i,const unsigned char* v,DWORD lifeSec) noexcept;
bool DollReady() noexcept;
void DollFree(int i) noexcept;
void DollsFollow() noexcept;              // once a frame (Sweep): every doll kDollBelow under its drone, whoever moves it
void DollVoices(ULONGLONG ms) noexcept;   // ...then the plugin's dolls' lines (doll_logic.h), heard where each doll is
void ResetDolls() noexcept;                // the mission's end: forgotten, not deleted (they went with it)
bool PreloadDolls(void* mgr,bool dollBody) noexcept;   // the dolls' SGOs with the doll drone's body: whether
bool InstallDolls() noexcept;
// The player's carrier (playerjet_board.inc): a drone launched now at `at` (its drones then work round that point, within
// kOrderRange; false: none ready, the gap since the last not passed, the table full), its drones called back (how
// many), its launches left.
constexpr float kOrderRange=400.0f;
bool PlayerLaunchDrone(unsigned char* carrier,const float* at,ULONGLONG ms) noexcept;
int RecallDrones(unsigned char* carrier,ULONGLONG ms) noexcept;
int DronesLeft(const unsigned char* carrier) noexcept;

// --- jet_bay.cpp ---
void BombRun(Jet& j,const float* pos,ULONGLONG ms,float* want,float* speed) noexcept;
void BayFrame(Jet& j,const float* pos) noexcept;
void BayFree(unsigned char*& ifc) noexcept;
void GunshipFire(Jet& j,const unsigned char* v,const float* pos,ULONGLONG ms) noexcept;
bool InstallBay(bool spawnOk) noexcept;
void PreloadShells(void* mgr,bool gunship) noexcept;   // the gunship's shells (with its body), the impact charges
void ResetShells() noexcept;
// The player's aircraft (playerjet_board.inc): a bay's bombs left (0: no bay, or it is open already); the bay opened
// with its first bomb on `at`, the carpet laid along `vel` at its speed (false: none); a frame of the open bay; the
// gunship's shell fired at `at` (false: not ready, out of reach, not preloaded); whether its shells are there at all.
int BayLeft(const unsigned char* v) noexcept;
bool PlayerOpenBay(unsigned char* v,const float* at,const float* vel) noexcept;
void PlayerBayFrame(unsigned char* v,const float* pos) noexcept;
bool PlayerShell(unsigned char* v,const float* at,ULONGLONG ms) noexcept;
bool ShellsReady() noexcept;
// The gunship's crew (playerjet_crew.inc): its NPC gunner's shell under a player pilot (its own target round the
// gunship; false: none, not ready); the gun's wait before the next shell (s, 0: ready); a shell's reach (m).
bool CrewShell(unsigned char* v,float dt,ULONGLONG ms) noexcept;
float ShellWait(const unsigned char* v,ULONGLONG ms) noexcept;
float ShellReach() noexcept;
// Its side guns (jet_bay.cpp kSideGuns: the long-range cannon, the gatling): a round of gun `g` from the player at `at`
// (false: not ready, out of reach, no such gun this mission); whether the gun is there at all (its SGO installed and
// preloaded: an install from before has none); its wait before the next round (s, 0: ready); its reach (m).
bool PlayerSideGun(unsigned char* v,SideGun g,const float* at,ULONGLONG ms) noexcept;
bool SideGunReady(SideGun g) noexcept;
float SideGunWait(const unsigned char* v,SideGun g,ULONGLONG ms) noexcept;
float SideGunReach(SideGun g) noexcept;
// How far from its anchor kind `k` takes targets (its range; a gunship's further with its cannon: jet.cpp PickTarget).
float TargetRange(const Kind& k) noexcept;

// --- jet_spawn.cpp ---
// Rows right, up, forward, position, as BombingPlane_Init builds its matrix (right = up x forward).
void Facing(const float* heading,const float* at,float* m) noexcept;
// Whether body `b`'s SGO was preloaded this mission (PreloadJets): only those are spawned.
bool Preloaded(Body b) noexcept;
// CreateFriend's steps (CreateObject, SetTeam(team), RideAi(true)): the vehicle, or nullptr.
unsigned char* SpawnJet(Body b,const float* m,std::int32_t team=kTeamFriend) noexcept;
unsigned NewFlight() noexcept;   // a flight number no jet has (the Primer creatures')
bool ModFileThere(const wchar_t* file) noexcept;   // Mods/OBJECT (next to the game's exe) holds `file`
// A jet launched now from `source`, flying `b` along `heading` at `speed` to work round `target`: its entry
// (role from its mark), or nullptr (not preloaded, JetPilot off, the game failed to build it, kMaxJets). It starts
// at least `clear` over the ground under `from` (kLaunchClear: a jet's; a thrown drone starts off its bomb's spot).
constexpr float kLaunchClear=100.0f;
Jet* Launch(Body b,const float* from,const float* heading,const float* target,DWORD fuelSec,float speed,const void* source,
            float clear=kLaunchClear) noexcept;
void FarRender(Jet& j,unsigned char* v) noexcept;
// jet.cpp: a jet the player flew or called down handed back to its NPC pilot (playerjet_board.inc), flying at `vel`.
void ResumeNpc(unsigned char* v,const float* vel) noexcept;
// jet.cpp: the entry of one of ours the player boarded, made now if a mission placed it empty (nullptr: none).
Jet* Adopt(unsigned char* v) noexcept;
bool SpawnReady() noexcept;
void ReleaseEntry(Jet& j) noexcept;
void ResetSupportDrones() noexcept;
bool InstallSpawn() noexcept;
bool InstallFarRender() noexcept;
void ResetFlights() noexcept;

// --- primer.cpp ---
inline bool IsMoth(Role r) noexcept { return r==Role::hawkmoth || r==Role::emperor || r==Role::butterfly; }
inline bool IsPrimerRole(Role r) noexcept { return r==Role::centipede || r==Role::dragonfly || IsMoth(r); }
inline bool IsPrimer(const Jet& j) noexcept { return IsPrimerRole(j.role); }
// Its dummy pilot and then itself on the enemy's team (a vehicle's team is its riders': primer.cpp's head).
void PrimerTeam(unsigned char* v,int team=kTeamEnemy) noexcept;
// A centipede lost the one ahead of it (`front`: it is a front again) or the one behind it, shot down: its head (or
// tail) grows back from now on (primer.cpp). From its own frame, or from Release when the other's entry goes first.
void PrimerUnlinked(Jet& j,bool front,ULONGLONG ms) noexcept;
// A centipede's entry let go of because it was shot down: its body is posed on as it falls (true: the corpse
// took a reference on its control block); each physics step of a dead jet poses its corpse; a new mission
// forgets them.
bool PrimerDied(const Jet& j) noexcept;
bool PrimerCorpseStep(unsigned char* v,float* lin,float* ang) noexcept;
void ResetCorpses() noexcept;
void HoldRef(const ObjRef& r) noexcept;   // jet.cpp: a weak reference on an object's control block
void DropRef(const ObjRef& r) noexcept;
// A Primer creature's frame (from JetFrame, which has set the stock input aside and the clock).
void PrimerFrame(Jet& j,unsigned char* v,const float* pos,float dt,ULONGLONG ms) noexcept;

// --- jet_hooks.cpp ---
// The read-only copy of who is in which flight the bullets' pass-through reads (any thread): published by
// the game thread once a frame and whenever an entry comes or goes.
void Publish(bool force) noexcept;
bool PassThrough() noexcept;   // a jet's rounds pass through its wingmen (the addBody hook is in)
bool HooksOk() noexcept;       // InstallJets succeeded: jets are flown
}  // namespace jet
}  // namespace crew
