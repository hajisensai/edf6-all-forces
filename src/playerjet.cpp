// Player-flown jets (docs/re/player-jet-re.md). A player jet is, like the NPC jets (jet.cpp), a Vehicle506_Helicopter
// body from a derived SGO (testrange/gen.py 'edf6tr_pjet_*', tools/make_jets.py EDF6VC_PJET_*.SGO) told apart by
// its mark (body506.cpp BodyOf: PluginBody::playerJet; kKinds, 7201-7202). The plugin never crews it (crew.cpp
// Crew): it stands empty until the player boards it with the stock board button; then, while the player holds
// seat 0, the plugin flies it as a fixed-wing arcade plane, in two stages a frame like jet.cpp:
//  - input (slot 55, after the stock step, from crew.cpp InputHook): the stock heli inputs are read off the
//    seat (the left and right sticks and the ascend trigger, as the stock heli reads them), the heli's own
//    input block is zeroed (no rotor lift, no heli steering), and the flight step runs: on the ground it
//    taxis and rolls along its nose, accelerates with the throttle and lifts off at its rotate speed; in the
//    air it flies as a wing does (Air): its lift grows with the square of its speed (slow, it cannot hold itself
//    up: it sinks, a stall), along the plane's own up (banked or inverted, gravity is no longer held off), the
//    engine pulls against a drag that grows with speed and with the g it pulls (climbs and hard turns cost
//    speed, dives gain it); Ace Combat's controls: the right stick / mouse turns (it banks into the turn and
//    pulls to hold its height) and pitches, the left stick's sideways rolls it about its nose, let go it levels
//    and its flight control holds a little under 1 g (it settles into a shallow sink). On the keyboard and mouse
//    (the seat's pad flag off) the mouse moves an aim in the world (heading and elevation: AimSteer) the plane
//    banks and pulls toward, W / ascend pull up, S pushes down, A / D roll (held, they fly it by hand and the
//    aim follows the nose), the boost and brake keys (ini) work the throttle; touching down gently
//    it lands and rolls out, hitting the ground (or a building, or anything else in its way) hard it is damaged,
//    destroyed at 0 HP; what it rams takes damage too (ImpactDamage);
//  - physics (506 slot 57, body506.cpp -> PlayerJetBodyStep): its linear and angular velocity, as jet.cpp writes
//    them. Parked, the contacts set its resting attitude and carry its weight.
// Every step is in the game's time (body506.h GameStep): the game moves a body 1/60 s of its velocity a frame
// however long the frame took, so a slow frame is neither a faster plane nor a wall it was held back by.
// Water is not ground for it: the 506's ditching (twice its HP in damage every frame, body506.cpp's message hook)
// never reaches it; touching the water is a crash in the plugin's own model, and afloat it breaks up.
// The primary trigger fires the two guns as the stock 506 does (holders 0 and 1, fire byte 0x2020). The secondary
// fires the store picked (stores.h: its missiles and bombs, one holder each; the switch key or LB cycles them):
// the stock fire byte 0x2021 (holder 2) is taken and that store's own trigger pulled (Stores). What it carries
// weighs on its flight (Burden: thrust, lift and drag) and, a bomb picked, the cockpit shows where it would hit.
// The fighter HUD's symbols (Sight: the gun sight and the lead; Threats: the missiles and locks on it) are gathered
// here each frame for hud.cpp FighterHud (docs/re/hud-re.md §5); the stock gun aim lines are hidden (crew.cpp AimLines).
// Every other aircraft of the plugin (the NPC jets, carriers, drones, the gunship, the bombers: playerjet_kinds.h) is
// boarded and flown through this same record and these steps; what is theirs alone is in playerjet_board.inc.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "pad_hold.h"
#include "origin_shift.h"
#include "preload_set.h"
#include "body506.h"
#include "aircraft_class.h"
#include "ground_snap.h"
#include "lockon.h"
#include "edf/weapon.h"
#include "gear.h"
#include "heliaim.h"
#include "hover_lift.h"
#include "jetaudio.h"
#include "jetsound_state.h"
#include "layout.h"
#include "far_object.h"
#include "memory.h"
#include "online_authority.h"
#include "playarea.h"
#include "sight.h"
#include "vehicleram.h"
#include "playerjet_kinds.h"
#include "sightzoom.h"
#include "turretcam.h"
#include "pjet_catch.h"
#include "pjet_handling.h"
#include "fixed_wing.h"
#include "flight_wind.h"
#include "hail_glide.h"
#include "vecmath.h"
#include "warn.h"
#include <cmath>
#include <cstring>
#include <cwchar>
#include "edf/input_source.h"
#include "plugin_log.h"
#include "bay_rounds.h"
#include "boarding.h"
#include "local_rider.h"
#include "plugin_body.h"
#include "booster.h"
#include "dreadnought.h"
#include "hud.h"
#include "launchers.h"
#include "map.h"
#include "missile.h"
#include "shield.h"
#include "sightzoom_api.h"
#include "world.h"
#include "vhud.h"

namespace crew {
namespace {
using vec::Clamp;using vec::Cross;using vec::Dot;using vec::Len;using vec::Normalize;
constexpr std::size_t kBody=0x1650;
constexpr std::size_t kInLateral=0x1540,kInThrottle=0x1544,kInForward=0x1548,kInW=0x154C,kInYaw=0x1550;
constexpr std::size_t kObjFlags=0x18,kCtrlUses=8;   // the HP: layout.h
constexpr unsigned char kObjDeleted=4;
// The seat's stick block (docs/re/heli-input-re.md §4): left stick, right stick, the ascend trigger (the heli's
// collective: analog 0..1 on a pad, 0 or 1 on the keyboard).
constexpr std::size_t kSeatLX=0x2C0,kSeatLY=0x2C4,kSeatRX=0x2D0,kSeatRY=0x2D4,kSeatAscend=0x2E0;
constexpr std::size_t kSeatPad=0x2B0;   // 1: the rider plays on a pad, 0: the keyboard and mouse (heli-input-re.md §4)
constexpr std::size_t kSeatButtons=0x2E8;   // word: pad A B X Y LB RB L3 R3 (docs/re/stores-re.md §4)
constexpr std::uint16_t kButtonLB=0x10,kButtonX=0x04;
constexpr std::size_t kFireStore=0x2021;    // the 506's secondary fire byte (holder 2)
// The bomb's fall (Impact): at most kFallMost s with no weapon to read its life off; muzzles averaged, at most this many.
constexpr float kFallMost=40.0f;
constexpr std::uint64_t kMostBombMuzzles=8;
constexpr std::size_t kAreaInset=0xE00;   // jet.cpp kAreaInset: the move-area clamp's inset
constexpr float kNoInset=-1.0e6f;
constexpr float kG=9.8f;

struct Kind {
    const char* name;
    int mark;            // its SGO's mark (testrange/gen.py JETS; body506.cpp names the range)
    float minAir;        // m/s: the speed the engine at idle holds in level flight (slower is kStallFloor's)
    float rotate;        // m/s: it can lift off from here (on its own kAutoRotate faster)
    float top;           // m/s at full throttle (the body's own motion properties lift Havok's 200 m/s: jetprops.cpp)
    float thrust;        // m/s^2: the engine at full throttle (as much as the drag at `top`: Air)
    float brake;         // m/s^2: the airbrake (the stick back) at `top`, less as the square of the speed below it
    float maxG;          // the most lift, in g...
    float corner;        // m/s: ...from this speed up; below, maxG * (speed / corner)^2 (1 g at corner / sqrt(maxG))
    float roll;          // rad/s: how fast the body turns onto its attitude
    float landMax;       // m/s: the fastest it can touch down without damage
    float ram;           // m: its ram's blast radius, half its model's width (the fighter's model is 16 m across, the strike jet's 25 m)
    float cruise;        // m/s: what the lever let go (military power) levels at
    const aero::Airframe* air;   // the real aircraft it flies as (aero.h): its thrust, drag and Vne (Air)
};
// The player's own jets (2026-11-30, playerjet_kinds.h AeroWing): the fighter an F-16C, the strike jet an A-10C.
constexpr pjet::Perf kPlayerFighter=pjet::AeroWing("fighter",7201.0f,aero::kF16,2.6f,8.0f);
constexpr pjet::Perf kPlayerStrike=pjet::AeroWing("strike",7202.0f,aero::kA10,1.6f,12.0f);
constexpr Kind KindOfPerf(const pjet::Perf& p) noexcept {
    return Kind{p.name,p.mark,p.minAir,p.rotate,p.top,p.thrust,p.brake,p.maxG,p.corner,p.roll,p.landMax,p.ram,p.cruise,p.air};
}
constexpr Kind kKinds[]={KindOfPerf(kPlayerFighter),KindOfPerf(kPlayerStrike)};
// Every other aircraft of the plugin the player can board (playerjet_kinds.h, the NPC's own performance): their Kinds.
#include "playerjet_kinds.inc"
constexpr float kAutoRotate=20.0f;     // m/s over rotate: it lifts off without the stick...
constexpr float kAutoThrottle=0.6f;    // ...with the throttle at least this open (not rolling out a landing)
constexpr float kLiftOffClimb=5.0f;    // m/s up the moment it lifts off
constexpr ULONGLONG kLiftOffGraceMs=1000;   // ...and its wheels' contact this long after, climbing, is not a touchdown (kTouch at
                                            // kLiftOffClimb: 0.6 s)
constexpr float kThrottleRate=1.0f;    // the throttle lever's travel a second (closed to open in 1 s)
// In the air the throttle is Ace Combat's: held forward (or ascend) it boosts to full, held back it closes and brakes,
// let go it returns to kCruiseThrottle; on the ground it stays where the stick left it (taxi, hold, roll out).
constexpr float kCruiseThrottle=0.55f;
static_assert(kCruiseThrottle==handling::kCruiseThrottle,"pjet_handling.h's cruise is the throttle let go");
static_assert(kCruiseThrottle==aero::kLever,"aero.h's military power is the throttle let go");
constexpr float kAirThrottleRate=1.5f;
constexpr float kDeadZone=0.08f;
constexpr float kTaxiTurn=0.8f;        // rad/s: the slowest taxi turn rate (the nose wheel), less fast
constexpr float kTaxiFull=25.0f;       // ...from this ground speed on (rate times kTaxiFull / speed)
constexpr float kGroundBrake=12.0f;    // m/s^2 rolling with the throttle closed
constexpr float kParkSpeed=0.5f;       // below this, throttle closed: parked (held still on its contacts: GroundContact)
constexpr float kBellyBrake=10.0f;     // m/s^2 sliding on its belly (gear.cpp: landed with the gear not down)
// The plane's own up (PJet::up), carried along its path: the roll rotates it about the nose at its kind's PathRoll; let go
// it returns to the bank the turn stick asks for (its kind's TurnBank at full, a coordinated turn: Air), at most
// kLevelRate, unless the pitch stick is held (kLevelPull: pulled through the top it loops, as in Ace Combat) or it points
// within kVertical of straight up or down (no "level" there: it keeps its up). The rates, the bank and the body's cap per
// kind: pjet_handling.h (until 2026-10-06 kRollRate 4.2 and a 69 deg bank for every kind, the body capped at Kind::roll).
using handling::kLevelRate;
using handling::kMinBankCos;   // a turn's hold (its lift / cos bank) at most 5 g of it
constexpr float kRollDead=0.08f;       // the roll stick under this is let go
constexpr float kLevelPull=0.15f;      // ...and it levels only with the pitch stick under this (held, it loops)
constexpr float kVertical=0.97f;       // sine of the climb past which there is no level to return to
// The lift with the stick let go (Air Hold): the flight control holds kHold of what keeps the path from bending
// (g * cos(climb), along the plane's up), so level flight starts to sink; the nearer the sink to kSettleSink the
// more it holds, all of it there: level flight settles into a sink of kSettleSink (over ~13 s), a climb bends
// slowly over, a dive is held. Never more than the wing gives at its speed.
constexpr float kHold=0.988f,kSettleSink=1.5f;   // m/s
constexpr float kPush=0.5f;            // the stick forward: down to kPush of the most lift, negative
// The thrust and the drag (Air): the kind's real airframe's (aero.h: its engines, its Cd0 and transonic rise, its
// induced drag at the lift it pulls, its airbrake), War Thunder's way.
constexpr float kStallWarn=1.05f;
// The mouse's aim (AimSteer): its heading turns kAimPerUnit rad per unit of a frame's mouse X (the seat's right stick
// on the keyboard: the frame's movement, at most 1), times ini PlayerJetMouseSpeed, its elevation likewise; the mouse
// takes it no farther than aim::kMaxEl from level (an aim already past, the nose's when W was let go, stays). The plane
// turns its path toward it at kSteer times the angle off (rad/s), the lift for that and for holding the path up (Hold)
// along its up. Turning it banks toward that lift at handling::AimRoll (its PathRoll kAimRollFull off, easing to kLevelRate
// on the aim: a step at kAimTurnFrom before 2026-10-06), the sideways demand eased in near the aim (handling::AimShare,
// times ini PlayerJetAimGain); on the aim it only levels its wings, and not at all climbing or diving steeper than
// kAimSteep (sine): letting W go in a steep climb or over the top of a loop keeps the attitude it has (it snapped upright
// at the full roll rate before,
// 2026-10-04). Under kAimBankMin g of lift it keeps its bank.
constexpr float kMouseMoved=0.02f;    // a frame's mouse movement past this hands the plane to the aim
constexpr float kAimPerUnit=aim::kPerUnit,kSteer=1.6f,kAimBankMin=0.3f,kAimTurnFrom=0.09f,kAimSteep=0.77f;
// The mouse's aim stays on the screen: its mark (kAimMark ahead) within kAimOnScreen of the screen's half size
// (the user, 2026-10-05: the aim ran off the screen and the jet turned on after it, unseen). A frame's mouse that
// would take it out is not taken; one the camera's turn left outside is drawn back toward the flight path.
constexpr float kAimOnScreen=0.85f;
constexpr float kAimMark=800.0f;       // m: the readout's aim and path points ahead of the plane      // the readout's STALL: the most lift under this many times what holds the path
// Angle of attack (jet.cpp kAoaPerG): the nose rides this far above the path per g pulled at the middle of
// the speed range, more as it slows (lift ~ aoa * speed^2), kAoaMin to kAoaMax, eased over kAoaTau s. Only
// pitch, along the body's up: the nose never slips sideways off the path.
constexpr float kAoaPerG=0.026f,kAoaMin=-0.05f,kAoaMax=0.2f,kAoaTau=0.3f;
constexpr float kAttGain=6.0f;         // 1/s: the body closes on its attitude this fast (jet.cpp kAttGain)
// The least speed in the air: its wing gives next to nothing there (6% of 1 g for the fighter), so a plane
// slowed this far (pulled up too long) has its path fall through: the nose drops and it dives out, a stall.
constexpr float kStallFloor=25.0f;
// m/s: the most any flies (each its own Vne first, aero.h; jetprops.cpp lifts Havok's cap to 600). 450 until the air by
// height (2026-12-14): its Vne's sea level's 411 at most, but high up its true speed passes that (an F-16 levels at 459 m/s
// at 10 km, its Mach 2.05 limit is 607 m/s at 11 km), so just under Havok's.
constexpr float kBodyTop=580.0f;
// The walls where the map's ground ends (playarea.h, WallTurn): a path out through one is turned along it and kWallIn
// back in, so the plane never stops at the wall and never flies out over the void.
constexpr float kWallIn=0.3f;   // past a wall, at least this share of the path points back in
constexpr float kAreaWarn=kEdgeBuffer+500.0f;   // m: heading out at a wall this near, the cockpit's AREA caution
// The ground (Clear): the body's origin rests on the ground (the models are grounded and the boxes measured off
// them, pylib/jet_models.py grounded / vcobjects.on_origin), so under kTouch it is on it; over kOffGround in the air.
constexpr float kTouch=3.0f,kOffGround=6.0f;
constexpr float kFloorGap=1.0f,kFloorSweep=3.0f,kUnderClimb=40.0f;
// Touching down: at most kLandSink m/s down, the wings within kLandBank (cosine of the up row's y), the nose
// no lower than kLandNose (sine), on ground (water is no runway): a landing; else a crash: kCrashBase of its max
// HP plus kCrashPerSink per m/s over kLandSink and kCrashPerSpeed per m/s over landMax (at most kCrashMax), and one
// more at most every kCrashMs (scraping along the ground is one crash; afloat it is one a kCrashMs: it breaks up).
constexpr float kLandSink=10.0f,kLandBank=0.77f,kLandNose=-0.26f;
constexpr float kCrashBase=0.2f,kCrashPerSink=0.04f,kCrashPerSpeed=0.01f,kCrashMax=1.5f,kBankCrash=0.3f;
constexpr ULONGLONG kCrashMs=1000;
// Blocked (a building, an enemy, the map's own walls): for kBlockedMs it made less than kBlockedPart of the way
// it was sent, at kBlockedMin m/s or more in the air, kRollBlockedMin rolling; a crash at the speed it lost (and
// the same share of its max HP, times Cfg().playerJetRamDamage, to the enemies round the impact); in the air it bounces back
// off at minAir, rolling it stops.
constexpr float kBlockedPart=0.5f,kBlockedMin=40.0f,kRollBlockedMin=20.0f;
constexpr ULONGLONG kBlockedMs=150;
// Flown into an enemy (EnemyRam; the user, 2026-10-07: "飞机撞到怪什么反应没有，我觉得应该有爆炸"): an enemy is pushed
// aside rather than holding the jet back, so Blocked never sees it. The airframe's box (Kind::ram each way across and
// along, kRamBoxHeight of it up and down round kRamBoxHeight of it over the origin: the model rests on its origin)
// grown kRamBodyPad, against each enemy's body (vehicleram.h Touches, the ground vehicles' contact): closing on it at
// kEnemyRamLeast m/s or more, its blast on the body (ImpactDamage, RamDamage at that closing speed), one an enemy a
// kEnemyRamGapMs. The jet takes kEnemyRamBase of its max HP plus kEnemyRamPerSpeed per m/s over landMax, at most
// kEnemyRamMost, at most one a kEnemyRamSelfMs (a swarm flown through is one blow a half second, not one an ant).
constexpr float kRamBoxHeight=0.3f,kRamBodyPad=2.0f,kEnemyRamLeast=20.0f;
constexpr float kEnemyRamBase=0.03f,kEnemyRamPerSpeed=0.001f,kEnemyRamMost=0.25f;
constexpr ULONGLONG kEnemyRamGapMs=1000,kEnemyRamSelfMs=500;
constexpr int kEnemyRamHits=16,kEnemyRamContacts=8;
constexpr ULONGLONG kLogMs=2000;
// Elevons (jet.cpp Elevons): bones elevon_L/R of the jet model, hinged along their local X.
// The elevons follow the pilot (2026-10-05, the user: the control surfaces should visibly move with the controls): the
// keys' or a pad's pitch and roll stick as they are, else (the mouse's aim) kElevonGain times the turn's share of its
// most; up to kElevonMax (~29 deg), kElevonRate rad/s.
constexpr float kElevonMax=0.5f,kElevonRate=4.0f,kElevonGain=3.0f;
const wchar_t* const kElevonNames[2]={L"elevon_L",L"elevon_R"};

struct EnemyHit { ObjRef target; ULONGLONG at; };
enum class Phase { parked, rolling, air };
const char* const kPhaseNames[]={"parked","rolling","air"};

struct PJet {
    fixedwing::Solver flightSolver{};
    WeakRef ref;                 // the airframe and the pilot both outlive a single input frame
    LocalRider pilot;
    unsigned char* vehicle;
    const Kind* kind;
    bool driven;                 // the player holds seat 0
    bool active;                 // slot 57 writes vel / omega this frame
    bool autopilot;              // flown by the catch's autopilot, no one aboard (AutoFly)
    bool bodyFixed;
    Phase phase;
    float throttle;              // 0..1, the lever the stick moves; a rotor craft's: its engine (HoverDone)
    float turnIn,pitchIn;        // the stick's turn and pitch, smoothed (SmoothStick)
    float yawIn,rollIn;          // ...the air's turn (right stick) and roll (left stick sideways), smoothed
    float up[3];                 // the plane's own up in the air (see kLevelPull, pjet_handling.h)
    bool hasUp;
    float throttleIn;            // the stick's throttle command last frame (-1, 0, +1): a change is logged
    float clear,climb;           // its height over the floor and climb last frame (the cockpit readout)
    float load;                  // the g it pulled last frame (the cockpit readout)
    float aim[3];                // the mouse's aim, a world direction (AimSteer); hasAim: set
    bool hasAim;
    bool keys;                   // flown on the keyboard and mouse last frame
    bool mouseFlies;             // ...by the mouse's aim: it moved since a key was last pressed (Air)
    int flier;                   // who flew it last frame: 0 the keys, 1 the mouse's aim, 2 a pad (FlightWatch)
    float parkY{},parkTilt{},parkDy{},parkSpin{};
    unsigned parkSamples{};
    float watchBank,watchHead;   // its bank and heading kWatchMs ago (FlightWatch), rad
    ULONGLONG watchAt,watchLogAt;
    int store;                   // the store the secondary fires (an index into ReadStores' list)
    bool switchHeld;             // the switch key / LB down last frame
    Burden burden;               // what its stores weigh (BurdenOf)
    int stores;                  // what it carries, for the cockpit
    const char* storeName[kMostStores];
    int storeRounds[kMostStores];
    int storeRole[kMostStores];
    bool bomb,hasImpact;         // the store picked is a bomb; where it would hit now (Impact)
    float impact[3];
    bool targetHeld;             // the target key / X down last frame
    int lock;                    // the picked store's lock (WeaponLock), for the cockpit
    const unsigned char* lockWeapon; // ...and the store's weapon it is of (the Q mark marks its target: PlayerJetMarkTarget)
    float gearPadSec;            // the gear's pad buttons held so far (s; PilotGear)
    float lockAt[3],lockProgress;
    bool stall;                  // ...and whether all its wing gives is too little to hold its path (kStallWarn)
    float stallShare;            // ...the share of all its wing gives its path needs, kStallWarn over (>= 1: stall)
    Gpws gpws;                   // the ground-proximity warning (Proximity), impactIn s to the impact (<0: none)
    float impactIn;
    int area;                    // the cockpit's AREA state (WallTurn): 2 turned back by a wall, 1 heading out near one
    float vel[3],omega[3];
    float prev[3];               // its position last frame
    bool havePrev;
    float measured[3];           // how fast it went last frame (m/s of game time)
    bool fresh;                  // ...measured this frame
    float sent[3];               // the velocity it was sent with last frame
    bool impactPending;          // solver reported a rigid surface impact since last Fly step
    float impactNormal[3];       // unit outward normal away from struck surface (vector)
    float impactSent[3];         // pre-impact velocity (vector)
    float impactClosing;         // m/s normal speed lost on impact
    float rotorSent[3];          // last commanded velocity for player rotor-craft solver contact detection
    bool rotorSentValid;
    ULONGLONG rotorSentFrame;
    float aoa;                   // the nose above the path (rad, see kAoaPerG)
    atmo::Air air=atmo::kSeaLevel;   // the air at its height, its last flight step's (Air; aero.h takes it everywhere)
    float savedInset;
    bool insetSaved;
    ULONGLONG lastMs,logAt,crashAt,blockedSince;
    ULONGLONG liftOffAt;         // game ms it last lifted off its runway (Ground; ReconcileGround's kLiftOffGraceMs)...
    bool liftedOff;              // ...if it has
    int threat;                  // 2 a missile homing on it, 1 an enemy's missile lock on it, 0 none (StoresStep)
    int flares;                  // flare pairs left (Cfg().playerJetFlares when the entry is made)
    bool flareHeld;
    ULONGLONG flareAt;           // game ms of its last pair
    ULONGLONG frame;             // GameFrame of its last flight step
    ULONGLONG wetFrame;          // GameFrame of the last water message (0: none)
    bool dieLogged;
    EnemyHit enemyHits[kEnemyRamHits];   // the enemies it flew into, a kEnemyRamGapMs each (EnemyRam)
    ULONGLONG enemyRamAt;        // game ms it last took an enemy ram's damage itself
    const unsigned char* model;  // the bone array the elevons were found in
    unsigned char* elevon[2];
    float elevonBind[2][16],elevonSet[2][16],elevonAt[2];
    float targetWas[3],targetVel[3];   // the picked store's target last frame, its velocity (TrackTarget)
    bool targetSeen;
    PlayerJetSymbols sym;        // the fighter HUD's (Sight, Threats)
    // Any other aircraft of the plugin the player boards (playerjet_board.inc): its row (nullptr: a player jet).
    const pjet::Boardable* board;
    bool steered;                // the plugin steers it by `aim` this frame (the gunship's pylon turn): Air as the autopilot's
    bool keep;                   // left on the ground by the player: it waits there for them (no NPC takes it back)
    float yaw;                   // a rotor craft's heading (rad, the nose at (sin, 0, cos))
    aim::Hold hover;             // ...its mouse-aim flight's setpoint and height held (heliaim.h, HoverStep), its top speed
    aim::HoverMode hoverMode;
    float hoverTop;
    ULONGLONG blastAt;           // a charge drone's charge fired (game ms; 0: not)
    bool specialHeld;            // the target key / X down last frame (a special store's own action)
    bool orbiting;               // the gunship's pylon turn round orbitAt (orbitR m out, at the height orbitAlt)
    float orbitAt[3],orbitR,orbitAlt;
    float sight[3];              // where the camera's centre looks (the shells' and drones' aim), hasSight: found
    bool hasSight;
    struct Hail {                // called down for the player (HailTick): its approach, landing and wait
        int phase;               // HailPhase
        ULONGLONG at;            // game ms the phase began
        float stop[3],dir[3],touch[3];   // a wing's strip: where it stops, its heading, where it touches down
        int tries;               // a wing's approaches flown
        bool spot;               // a rotor craft's spot (stop) picked
        int cand;                // the strip search's next candidate
        float best;              // ...the best one's cost so far (0: none)
        float bestStop[3],bestDir[3];
        hail::Pattern pattern,bestPattern;
        bool cramped;            // a strip was found but its approach did not fit the map (the hand-back's reason)
    } hail;
};
// playerjet_board.inc (any of the plugin's aircraft under the player): what the flight steps above call.
void Boarded(PJet& j,unsigned char* v,const float* pos,float clear) noexcept;
struct Bailout;
void Left(PJet& j,unsigned char* v,float clear,bool alive,Bailout* eject) noexcept;
void HandBack(PJet& j,unsigned char* v,const char* why) noexcept;
jet::Jet* CatchChoice(const float* pos) noexcept;
// Whether it flies on its own here (the hail, the catch, the hand-back): its real NPC pilot at the stick, or a drone of
// the plugin's, which no one sits in (jet_internal.h Unmanned).
bool CrewedPilot(const unsigned char* v) noexcept {
    if(!v || SeatCount(v)==0 || !OnlineRunsHere(v))return false;
    return (SeatRider(SeatAt(const_cast<unsigned char*>(v),0))==Rider::other && NpcDriver(v)) || JetFliesItself(v);
}

float RestOver(const unsigned char* v,const float* pos) noexcept;
float FloorClear(const PJet& j,const unsigned char* v,const float* pos,float clear) noexcept;
void Forget(const unsigned char* v) noexcept;
int SpecialRoom(const PJet& j) noexcept;
int SpecialStore(PJet& j,const unsigned char* v,Store* out) noexcept;
void FireSpecial(PJet& j,unsigned char* v,const Store& st,const float* pos) noexcept;
bool FallsAsBomb(const Store& st) noexcept;
constexpr int kMaxJets=16;
PJet jets[kMaxJets]{};
// The room's origin moved: where each was last frame moves with it (else it flew kilometres in a frame).
OriginShiftHook originShift([](const float* off) noexcept {
    for(PJet& j:jets)
        for(float* p:{j.prev,j.targetWas,j.orbitAt,j.hail.stop,j.hail.touch,j.hail.bestStop})AddOffset(p,off);
});

bool flyOk=false;
bool FlightFor(const unsigned char* v) noexcept {
    if(!v || !flyOk)return false;
    return aircraft::OwnTable(At<const void*>(v,0)) ? aircraft::FlightReady() : Body506Ok();
}

float Axis(const unsigned char* seat,std::size_t at) noexcept {
    const float x=At<float>(seat,at);
    if(!std::isfinite(x) || std::fabs(x)<kDeadZone)return 0.0f;
    return Clamp(x,-1.0f,1.0f);
}

const Kind* KindOf(const unsigned char* v) noexcept {
    if(BodyOf(v)==PluginBody::jet)return BoardKindOf(v);   // an NPC aircraft the player may board
    if(BodyOf(v)!=PluginBody::playerJet)return nullptr;
    const float mark=BodyMark(v);
    for(const auto& kind:kKinds)if(mark==static_cast<float>(kind.mark))return &kind;
    return nullptr;
}

// Whether the entry's object is there and alive (subcarrier.cpp Live).
bool Live(const PJet& j) noexcept {
    return j.vehicle && j.ref.obj==j.vehicle && objref::Alive(j.ref) && Readable(j.vehicle,kTeam+4);
}
PJet* Find(const unsigned char* v) noexcept {
    for(auto& j:jets)if(j.vehicle==v && j.ref.Is(v))return &j;
    return nullptr;
}
// A new entry for `v`: a free one, or one whose jet is dead or gone. nullptr: kMaxJets live (said once).
PJet* Make(unsigned char* v,const Kind* kind) noexcept {
    for(auto& j:jets) {
        if(j.vehicle && (j.driven || Live(j)))continue;   // a lost pilot still needs Leave at the next tick
        j=PJet{};j.ref=ObjRef::Of(v);
        if(!j.ref)return nullptr;
        j.vehicle=v;j.kind=kind;j.flares=Cfg().playerJetFlares;
        return &j;
    }
    static const void* refused=nullptr;
    if(refused!=v)Log("PJET v=%p: %d player jets known already: not flown",v,kMaxJets);
    refused=v;
    return nullptr;
}

// Metres over what is under `p`: the ground or the water's surface, the higher (map rays see the seabed under the
// sea, docs/re/water-re.md), a void within the walls floored (see below); kNoGround with neither. `water`: it is the water.
float Clear(const float* p,bool* water) noexcept {
    // A void within the walls (the big map's seams) floored at the area's lowest ground (playarea.h FloorClear): a map
    // ray finds nothing there, and with no floor the jet sank on into it uncrashed.
    const float ground=area::FloorClear(MapPlayArea(),p,GroundClearance(p),kNoGround);
    float surface=0.0f;
    *water=false;
    if(SeaAt(p[0],p[2],&surface)!=Sea::water)return ground;
    const float over=p[1]-surface;
    if(ground!=kNoGround && ground<over)return ground;   // a ship's deck, a pier: over the water
    *water=true;
    return over;
}

// The elevons after the body's turn (jet.cpp Elevons): both up pitch the nose up, opposite they roll.
void Elevons(PJet& j,unsigned char* v,float stickPitch,float stickRoll,float dt) noexcept {
    const unsigned char* inst=v+kModelInst506;
    const auto bones=At<const unsigned char*>(inst,kInstBones506);
    if(!bones)return;
    if(bones!=j.model) {
        j.model=bones;
        for(int i=0;i<2;++i) {
            j.elevon[i]=BoneRecord506(inst,kElevonNames[i]);
            if(j.elevon[i])std::memcpy(j.elevonBind[i],j.elevon[i]+kBoneLocal506,64);
            j.elevonAt[i]=0.0f;
        }
        if(Cfg().debug)Log("PJET v=%p elevons: %s",v,j.elevon[0] && j.elevon[1] ? "found" : "none in this model");
    }
    if(!j.elevon[0] || !j.elevon[1])return;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float* r=m;const float* u=m+4;const float* f=m+8;
    float c[3];
    Cross(j.omega,f,c);const float pitch=Dot(c,u);
    Cross(j.omega,r,c);const float roll=-Dot(c,u);
    const float speed=Len(j.vel),pitchMax=j.kind->maxG*kG/(speed>j.kind->minAir ? speed : j.kind->minAir);
    float p=Clamp(kElevonGain*pitch/pitchMax,-1.0f,1.0f),q=Clamp(kElevonGain*roll/j.kind->roll,-1.0f,1.0f);
    if(std::fabs(stickPitch)>=kRollDead)p=Clamp(stickPitch,-1.0f,1.0f);   // the stick held: the surfaces where it puts them
    if(std::fabs(stickRoll)>=kRollDead)q=Clamp(stickRoll,-1.0f,1.0f);
    const float want[2]={Clamp((p-q)*kElevonMax,-kElevonMax,kElevonMax),Clamp((p+q)*kElevonMax,-kElevonMax,kElevonMax)};
    for(int i=0;i<2;++i) {
        j.elevonAt[i]+=Clamp(want[i]-j.elevonAt[i],-kElevonRate*dt,kElevonRate*dt);
        HingePose(j.elevonBind[i],j.elevonAt[i],j.elevonSet[i]);
        std::memcpy(j.elevon[i]+kBoneLocal506,j.elevonSet[i],64);
    }
}

// The pilot's stick, read as the stock heli reads it (docs/re/player-jet-re.md §2). turn > 0: right (the stock
// yaw is -RX and turns the heading right for RX > 0; the stock lateral -LX moves it right for LX > 0); pitch
// > 0: nose up (stick back / mouse up: the right stick's Y is negative pushed up, as LY is for forward);
// throttle: +1 forward stick or ascend, -1 back stick. turn: either stick sideways (the ground's nose wheel); in the
// air yaw (the right stick: turn) and roll (the left stick's sideways: roll > 0 rolls right) are apart.
// keys (the keyboard and mouse) are War Thunder's (the user, 2026-10-25: 「W/S 加减油门 空格和ctrl俯仰」): throttle from
// W / the ini's boost key (+1) and S (-1), moving a lever that stays where they leave it (lever); pitch from ascend (SPACE,
// +1) and the ini's brake key (-1); no yaw: the mouse (aimX, aimY: the frame's movement, no dead zone; aimY > 0 up) moves
// the aim instead. boost: the ini's boost (+1) and brake (-1) keys as they read, a rotor craft's cruise and descend
// (HoverStep: its W / S set its speed).
struct Stick { float turn,pitch,throttle,yaw,roll; float lx,ly,rx,ry,ascend; bool keys; float aimX,aimY; bool switchStore,nextTarget,flare;
               bool lever; float boost; };

// Whether the virtual key `vk` is down while the game has the foreground (0: never).
bool KeyDown(int vk) noexcept {
    if(vk<=0 || MapHoldsKeys())return false;   // the map view holds the player's keys (map.cpp)
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId() && (edf::AsyncKey(vk)&0x8000)!=0;
}
float Raw(const unsigned char* seat,std::size_t at) noexcept {
    const float x=At<float>(seat,at);
    return std::isfinite(x) ? Clamp(x,-1.0f,1.0f) : 0.0f;
}

Stick ReadStick(const unsigned char* seat,bool first) noexcept {
    Stick s{};
    s.lx=Axis(seat,kSeatLX);s.ly=Axis(seat,kSeatLY);s.rx=Axis(seat,kSeatRX);s.ry=Axis(seat,kSeatRY);
    const float a=At<float>(seat,kSeatAscend);
    s.ascend=std::isfinite(a) ? Clamp(a,0.0f,1.0f) : 0.0f;
    s.turn=Clamp(s.rx+s.lx,-1.0f,1.0f);
    s.roll=s.lx;
    s.keys=first && At<unsigned char>(seat,kSeatPad)==0;
    s.switchStore=s.keys ? KeyDown(Cfg().playerJetSwitchKey) : (At<std::uint16_t>(seat,kSeatButtons)&kButtonLB)!=0;
    s.nextTarget=s.keys ? KeyDown(Cfg().playerJetTargetKey) : (At<std::uint16_t>(seat,kSeatButtons)&kButtonX)!=0;
    s.flare=first && KeyDown(Cfg().playerJetFlareKey);   // the keyboard's (a pad's buttons are the game's)
    if(s.keys) {
        // The mouse steers only with ini PlayerJetMouseFlight; off, the keys fly the plane alone (SPACE pull, the brake
        // key push, A / D roll, let go it levels) and the mouse is left to the camera (the user's ask, 2026-10-04).
        if(!Cfg().playerJetMouseFlight)s.turn=s.lx;
        s.aimX=Raw(seat,kSeatRX);
        s.aimY=Cfg().playerJetInvertPitch ? Raw(seat,kSeatRY) : -Raw(seat,kSeatRY);
        const bool boost=KeyDown(Cfg().playerJetBoostKey),brake=KeyDown(Cfg().playerJetBrakeKey);
        s.boost=(boost ? 1.0f : 0.0f)-(brake ? 1.0f : 0.0f);
        s.pitch=(s.ascend>0.5f ? 1.0f : 0.0f)-(brake ? 1.0f : 0.0f);
        s.throttle=(s.ly<-0.3f || boost ? 1.0f : 0.0f)-(s.ly>0.3f ? 1.0f : 0.0f);
        s.lever=true;
        return s;
    }
    s.yaw=s.rx;
    s.pitch=Cfg().playerJetInvertPitch ? s.ry : -s.ry;
    s.throttle=s.ascend>0.5f || s.ly<-0.3f ? 1.0f : s.ly>0.3f ? -1.0f : 0.0f;
    return s;
}

// The stick's turn and pitch through a first-order lag of kStickTau (game time). The mouse reaches the heli's
// right stick as each frame's movement: a run of frames reads 1, 0, 0.6, 0, ... while the hand moves evenly, and
// fed straight to the flight that shook the plane frame to frame. The lag turns it into the even command the
// hand meant; a pad's stick, already even, only gains kStickTau of response time.
constexpr float kStickTau=0.12f;
void SmoothStick(PJet& j,Stick& s,float dt) noexcept {
    const float k=1.0f-std::exp(-dt/kStickTau);
    j.turnIn+=(s.turn-j.turnIn)*k;
    j.pitchIn+=(s.pitch-j.pitchIn)*k;
    j.yawIn+=(s.yaw-j.yawIn)*k;
    j.rollIn+=(s.roll-j.rollIn)*k;
    s.turn=j.turnIn;s.pitch=j.pitchIn;s.yaw=j.yawIn;s.roll=j.rollIn;
}

// The right of a path along `dir`, level: the way a right turn bends it (a heading angle a has its nose at
// (sin a, 0, cos a) and a right turn lowers a; docs/re/player-jet-re.md §2).
void RightOf(const float* dir,float* right) noexcept {
    right[0]=-dir[2];right[1]=0.0f;right[2]=dir[0];
    if(!Normalize(right)){right[0]=-1.0f;right[1]=0.0f;right[2]=0.0f;}
}

// The walls (playarea.h): where the map's ground ends, kVoidMargin inside it (until 2026-10-06 the play edge, world.h
// PlayEdge: the physics world's square, km out over the void on a stock map). From kEdgeBuffer m in the share of the
// path allowed out at a wall falls from all of it to none at the wall, and past it the path must point back in by
// kWallIn: the plane is bent round smoothly along it, its heading never flipped (a hard turn at the wall flipped its
// sense between frames: the heading snapped +-17 deg every few seconds along it). Returns the cockpit's AREA state
// (area::EdgeState: 2 turned back by a wall this frame or past one, 1 heading out at one within kAreaWarn m, 0 neither).
int WallTurn(const float* pos,float* dir) noexcept {
    const PlayArea a=MapPlayArea();
    float was[3]={dir[0],dir[1],dir[2]};
    const bool bent=area::EdgeTurn(a,pos,dir,kEdgeBuffer,kWallIn);
    return bent ? 2 : area::EdgeState(a,pos,was,kAreaWarn);
}
// A rotor craft's velocity asked for (HoverStep) bent off the walls as a wing's path is, its speed kept (it hovers: a
// velocity under kWallSlow is left as it is). The same AREA state.
constexpr float kWallSlow=0.5f;
int WallTurnVelocity(const float* pos,float* vel) noexcept {
    const float flat=std::sqrt(vel[0]*vel[0]+vel[2]*vel[2]);
    float dir[3]={vel[0],0.0f,vel[2]};
    if(flat<kWallSlow){dir[0]=0.0f;dir[2]=0.0f;return area::EdgeState(MapPlayArea(),pos,dir,kAreaWarn);}
    dir[0]/=flat;dir[2]/=flat;
    const int state=WallTurn(pos,dir);
    vel[0]=dir[0]*flat;vel[2]=dir[2]*flat;
    return state;
}

// Its death (see body506.h Die506). Without that path it is kept at 1 HP: alive and flying, the next hit the
// game's own death; never 0 HP and still in the air.
void Kill(PJet& j,unsigned char* v,const char* why) noexcept {
    j.active=false;
    if(Die506(v)){Log("PJET v=%p destroyed: %s",v,why);return;}
    Put<float>(v,kHp,1.0f);
    if(!j.dieLogged)Log("PJET v=%p would be destroyed (%s) but the death message is off on this EDF.dll: kept at 1 HP",v,why);
    j.dieLogged=true;
}

// What it rammed (Blocked): where (its nose), and how fast it closed on it along the contact's normal (the speed lost
// along the way it was sent: what the obstacle stopped).
struct RamHit { float at[3]; float closing; };

// The ram's damage to what it hit (the user, 2026-10-05: "the blast of a plane should not only go by its speed but by
// its mass too"): the kinetic energy of the closing speed, E = 1/2 m v^2, with m the aircraft's mass now (its kind's
// clean mass, stores.inc kJetMasses, times what its stores add: Burden) and v the closing speed along the normal; in the
// game's damage at 287 kJ a point (vehicleram.h ram::Damage, the one formula the ground vehicles' ram takes too), scaled
// by the tier the game gave this aircraft (its max HP over its SGO durability: the same factor scales a weapon's damage,
// so the ram keeps pace with the mission's difficulty), times ini PlayerJetRamDamage. A 19.3 t fighter ramming at 200 m/s
// (386 MJ) hits as about 9/10 of a Mk 82, at 100 m/s a quarter of that. A kind without a mass deals nothing. The blast is
// the kind's size (Kind::ram, half its model's width), never the damage's: the damage already carries mass and speed.
// The aircraft's mass now (kg; 0: its kind has none).
float RamMass(const PJet& j,const unsigned char* v) noexcept {
    if(j.flightSolver.kilograms>0)return j.flightSolver.kilograms;
    const JetMass* const kind=JetMassOf(BodyMark(v));
    return kind ? kind->mass*(j.burden.mass>1.0f ? j.burden.mass : 1.0f) : 0.0f;
}
float RamDamage(const PJet& j,const unsigned char* v,float closing) noexcept {
    const JetMass* const kind=JetMassOf(BodyMark(v));
    if(!kind || !(closing>0.0f))return 0.0f;
    const float kg=RamMass(j,v);
    const float hpMax=At<float>(v,kHpMax);
    const float tier=kind->durability>0.0f && hpMax>0.0f ? hpMax/kind->durability : 1.0f;
    return ram::Damage(kg,closing,tier,Cfg().playerJetRamDamage);
}

void Ram(const PJet& j,unsigned char* v,const RamHit& hit) noexcept {
    const float damage=RamDamage(j,v,hit.closing);
    const bool dealt=damage>0.0f && ImpactDamage(v,hit.at,damage,j.kind->ram);
    Log("PJET v=%p rammed at (%.0f,%.0f,%.0f), closing %.0f m/s, %.0f t: %.0f damage within %.0f m%s",v,hit.at[0],hit.at[1],hit.at[2],
        hit.closing,RamMass(j,v)*0.001f,damage,j.kind->ram,dealt ? "" : " (not dealt: no charge this mission, or no mass for this kind)");
}

// The speed a touch at `speed` m/s has past what its kind takes (kCrashPerSpeed's): over its landMax.
float PastLanding(const PJet& j,float speed) noexcept { return speed>j.kind->landMax ? speed-j.kind->landMax : 0.0f; }

// A hard hit: `sink` m/s into the ground, `speed` m/s it went, `past` m/s of that over what it takes (a touch: PastLanding;
// a ram: the closing speed, all of it), `banked` wings too steep. Damage (see kCrashBase). `ram`: what it rammed (not the
// ground, not the water): the enemies round it take RamDamage within its kind's reach. At most one a kCrashMs.
// Until 2026-10-09 a ram passed closing + landMax as its `speed`: the damage was the closing speed's, but the log said
// "speed 158 m/s" for a 33 m/s hit (the multirole's landMax 125).
void Crash(PJet& j,unsigned char* v,float sink,float speed,float past,bool banked,ULONGLONG ms,const RamHit* ram) noexcept {
    if(ms-j.crashAt<kCrashMs)return;
    j.crashAt=ms;
    const float hpMax=At<float>(v,kHpMax),hp=At<float>(v,kHp);
    const float share=Clamp(kCrashBase+kCrashPerSink*(sink>kLandSink ? sink-kLandSink : 0.0f)+kCrashPerSpeed*past+
                            (banked ? kBankCrash : 0.0f),kCrashBase,kCrashMax);
    const float taken=share*(hpMax>0.0f ? hpMax : 1000.0f),left=hp-taken;
    Log("PJET v=%p crash: sink %.1f m/s, speed %.0f m/s, %.0f m/s past what it takes%s: %.0f%% of max HP, hp %.0f -> %.0f",v,sink,
        speed,past,banked ? ", banked" : "",share*100.0f,hp,left>0.0f ? left : 0.0f);
    if(ram && Cfg().playerJetRamDamage>0.0f)Ram(j,v,*ram);
    if(left<=0.0f){Kill(j,v,"crashed");return;}
    Put<float>(v,kHp,left);
}

// The throttle lever, moved by the stick. On the keys (Stick::lever) it stays where W / S leave it, in the air too.
void Lever(PJet& j,const unsigned char* v,const Stick& s,float dt) noexcept {
    if(s.lever)j.throttle=Clamp(j.throttle+s.throttle*(j.phase==Phase::air ? kAirThrottleRate : kThrottleRate)*dt,0.0f,1.0f);
    else if(j.phase==Phase::air) {
        const float want=s.throttle>0.0f ? 1.0f : s.throttle<0.0f ? 0.0f : kCruiseThrottle;
        const float step=kAirThrottleRate*dt;
        j.throttle=j.throttle<want ? (j.throttle+step<want ? j.throttle+step : want) : (j.throttle-step>want ? j.throttle-step : want);
    } else j.throttle=Clamp(j.throttle+s.throttle*kThrottleRate*dt,0.0f,1.0f);
    if(s.throttle!=j.throttleIn) {   // what the throttle keys read as, each time it changes: the controls' evidence
        Log("PJET v=%p throttle %s (LY %.2f ascend %.2f): lever %.2f",v,s.throttle>0.0f ? "up" : s.throttle<0.0f ? "down" : "held",
            s.ly,s.ascend,j.throttle);
        j.throttleIn=s.throttle;
    }
}

// On the ground: it rolls along its nose (along the plane its wheels stand on), turns at the nose wheel's rate, speeds up
// with the throttle and brakes with it closed; it lifts off at its rotate speed with the stick back, or kAutoRotate
// faster. Its velocity along the ground and its yaw are the plugin's; across the ground and its pitch and roll its
// contacts' (PlayerJetBodyStep, pjet_handling.h GroundContact): parked it is held still on them.
void Ground(PJet& j,const unsigned char* v,const Stick& s,float clear,float dt) noexcept {
    const Kind& k=*j.kind;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    float nose[3]={m[8],0.0f,m[10]};
    if(!Normalize(nose)){nose[0]=0.0f;nose[2]=1.0f;}
    // The plane its wheels stand on is the body's own up (its contacts set its pitch and roll).
    float up[3]={m[4],m[5],m[6]},ahead[3],along[3];
    if(!Normalize(up) || up[1]<0.5f){up[0]=0.0f;up[1]=1.0f;up[2]=0.0f;}
    if(!handling::AlongPlane(nose,up,ahead))std::memcpy(ahead,nose,12);
    float speed=handling::RollSpeed(j.vel,ahead);   // along that plane, as it was sent (not along the level nose)
    if(speed<0.0f)speed=0.0f;
    const float want=j.throttle*k.top;
    const bool belly=!GearDown(v);   // on its belly (gear.cpp): it slides to a stop, no thrust, no steering, no takeoff
    if(j.throttle<0.02f || belly)speed-=(belly ? kBellyBrake : kGroundBrake)*dt;
    else speed+=Clamp(want-speed,-k.brake*dt,k.thrust*dt/j.flightSolver.Load(j.burden.mass));
    if(speed<0.0f)speed=0.0f;
    // The nose wheel: kTaxiTurn at taxi speeds, less from kTaxiFull on.
    const float rate=belly ? 0.0f : kTaxiTurn*(speed>kTaxiFull ? kTaxiFull/speed : 1.0f)*(speed>0.5f || s.throttle>0.0f ? 1.0f : 0.0f);
    const float a=-s.turn*rate*dt,co=std::cos(a),si=std::sin(a);
    const float turned[3]={nose[0]*co+nose[2]*si,0.0f,nose[2]*co-nose[0]*si};
    if(!handling::AlongPlane(turned,up,along))std::memcpy(along,turned,12);   // its nose along that plane
    const float yaw=a/dt;   // the turn about the up (a heading angle a grows about +Y: turned = nose turned by a)
    for(int i=0;i<3;++i){j.vel[i]=along[i]*speed;j.omega[i]=up[i]*yaw;}
    const float eas=(!belly && j.throttle>0.02f) ?
        fixedwing::CurrentAir(m+12).Runway(speed,along,atmo::AtWorld(m[13]).root) : 0.f;
    if(eas>=k.rotate && j.throttle>0.02f && !belly && (s.pitch>0.2f || (eas>=k.rotate+kAutoRotate && j.throttle>=kAutoThrottle))) {
        j.phase=Phase::air;j.vel[1]=kLiftOffClimb;j.hasAim=false;
        j.liftOffAt=GameMs();j.liftedOff=true;   // its wheels' contact for kLiftOffGraceMs is not a landing (ReconcileGround)
        Log("PJET v=%p takeoff at %.0f m/s (throttle %.2f, stick %.2f)",v,speed,j.throttle,s.pitch);
        return;
    }
    // Rolled off an edge fast enough to fly (pjet_handling.h RollsIntoAir); slower it stays on its contacts and falls.
    if(handling::RollsIntoAir(clear,kNoGround,kOffGround,speed,kStallFloor)) {
        j.phase=Phase::air;j.hasAim=false;
        if(j.fresh)j.vel[1]=j.measured[1];   // its path's rise or fall is the body's (the contacts'), not its wheels' plane's
        Log("PJET v=%p off the ground at %.0f m/s (%.0f m over it)",v,speed,clear);
        return;
    }
    j.phase=speed<kParkSpeed && j.throttle<0.02f ? Phase::parked : Phase::rolling;
}

// The transition to ground control: an uncommanded air cruise setting must not power the rollout. An explicit boost
// remains a touch-and-go request; the keys' lever (Stick::lever) is the player's own setting and stays where it is.
// No air lift/aim/warning state survives a supported landing.
void Landed(PJet& j) noexcept {
    j.phase=Phase::rolling;j.vel[1]=0.0f;
    if(!j.keys && j.throttleIn<=0.0f)j.throttle=0.0f;
    j.hasUp=false;j.hasAim=false;j.mouseFlies=false;j.aoa=0.0f;
    j.stall=false;j.stallShare=0.0f;j.load=1.0f;j.gpws=Gpws::none;j.impactIn=-1.0f;
}

// A landing with the gear not down and locked (gear.cpp): a crash (Crash's damage for its sink and speed), then it slides
// on its belly to a stop (Ground) until the gear is down.
void BellyLanding(PJet& j,unsigned char* v,float sink,float speed,ULONGLONG ms) noexcept {
    Log("PJET v=%p belly landing at %.0f m/s, sink %.1f m/s: the gear is not down",v,speed,sink);
    Crash(j,v,sink,speed,PastLanding(j,speed),false,ms,nullptr);
    Landed(j);
}

// Touching the ground in the air: a landing (it rolls on) or a crash. Touching the water is always a crash.
void Touch(PJet& j,unsigned char* v,float speed,bool water,ULONGLONG ms) noexcept {
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float sink=j.vel[1]<0.0f ? -j.vel[1] : 0.0f;
    const float dirY=speed>1.0f ? j.vel[1]/speed : 0.0f;
    const bool banked=m[5]<kLandBank;
    if(!water && sink<=kLandSink && !banked && dirY>=kLandNose && speed<=j.kind->landMax) {
        if(!GearDown(v)){BellyLanding(j,v,sink,speed,ms);return;}
        Landed(j);
        Log("PJET v=%p landed at %.0f m/s, sink %.1f m/s",v,speed,sink);
        return;
    }
    if(water)Log("PJET v=%p hit the water at %.0f m/s, sink %.1f m/s",v,speed,sink);
    Crash(j,v,sink,speed,PastLanding(j,speed),banked,ms,nullptr);
}

// Native ground support in the air (veh+0x1580 bit 1 within kTouch): a touchdown, even rebounding, except its own wheels
// leaving the runway in the kLiftOffGraceMs after Ground lifted it off while it climbs (pjet_handling.h OwnLiftOffContact).
void ReconcileGround(PJet& j,unsigned char* v,float clear,bool water,bool wet,ULONGLONG ms) noexcept {
    if(handling::OwnLiftOffContact(j.liftedOff,ms-j.liftOffAt,kLiftOffGraceMs,j.vel[1]))return;
    if(j.phase==Phase::air && !water && !wet && (v[0x1580]&2)!=0 && clear!=kNoGround && clear<=kTouch)
        Touch(j,v,Len(j.vel),false,ms);
}

// `v` turned `angle` about the unit `axis` (toward axis x v).
void Turn(float* v,const float* axis,float angle) noexcept {
    float c[3];Cross(axis,v,c);
    const float co=std::cos(angle),si=std::sin(angle),a=Dot(axis,v)*(1.0f-co);
    for(int i=0;i<3;++i)v[i]=v[i]*co+c[i]*si+axis[i]*a;
}

// `u` made across the unit `dir` and unit; false when it lay along it.
bool Across(float* u,const float* dir) noexcept {
    const float a=Dot(u,dir);
    for(int i=0;i<3;++i)u[i]-=dir[i]*a;
    return Normalize(u);
}

// The kind's handling (pjet_handling.h): its path's roll rate (times ini PlayerJetRollScale), its body's rate cap, the
// bank of a full turn stick.
float PathRoll(const Kind& k) noexcept { return handling::PathRoll(k.roll,Cfg().playerJetRollScale); }
float BodyCap(const Kind& k) noexcept { return handling::BodyCap(k.roll,k.maxG,k.corner,Cfg().playerJetRollScale); }
// Its corner speed (true, m/s) in the air it flies in (PJet::air): the same equivalent airspeed, sea level's (Kind's)
// over sqrt(sigma).
float CornerHere(const PJet& j) noexcept { return j.kind ? j.kind->corner/j.air.root : 1.0f; }
// The sky's hard top for whatever the player flies (world.h FlyerTop: the physics world's top less its margin; how
// high a wing gets under it is its engine's and wing's in the thin air, aero.h): a path climbing so it would reach
// it within kSkyLook s has its climb cut to that (it eases up to the top and levels there), its speed kept. Over it
// (a frame's overshoot) it is held level.
constexpr float kSkyLook=2.0f;
void SkyTop(const float* pos,float speed,float* dir) noexcept {
    if(!(dir[1]>0.0f) || !(speed>0.0f))return;
    const float room=FlyerTop()-pos[1],most=room>0.0f ? std::fmin(room/(speed*kSkyLook),1.0f) : 0.0f;
    if(dir[1]<=most)return;
    const float flat=std::sqrt(dir[0]*dir[0]+dir[2]*dir[2]),keep=std::sqrt(1.0f-most*most);
    if(flat>1e-4f){dir[0]*=keep/flat;dir[2]*=keep/flat;}
    else{dir[0]=0.0f;dir[2]=keep;}
    dir[1]=most;
}
// A rotor craft's climb asked (HoverStep) under the same top.
float SkyClimb(float y,float vz) noexcept { return std::fmin(vz,(FlyerTop()-y)/kSkyLook); }
float TurnBank(const Kind& k) noexcept { return handling::TurnBank(k.maxG,k.corner,k.cruise); }

// The plane's up for this step (see kLevelPull): the roll stick turns it about the path, let go it returns toward the
// bank the turn stick asks for. `level`: the world's up off the path (valid unless `vertical`).
// The plane's up across `dir`: newly in the air, the body's own up.
void EnsureUp(PJet& j,const unsigned char* v,const float* dir,const float* level,bool vertical) noexcept {
    if(j.hasUp && Across(j.up,dir))return;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    j.up[0]=m[4];j.up[1]=m[5];j.up[2]=m[6];
    if(!Across(j.up,dir))std::memcpy(j.up,vertical ? m+8 : level,12);
    if(!Across(j.up,dir)){j.up[0]=0.0f;j.up[1]=1.0f;j.up[2]=0.0f;Across(j.up,dir);}
    j.hasUp=true;
}

// `up` (across `dir`) turned about `dir` toward `want` (across it too), at most `most` rad.
void BankToward(float* up,const float* dir,const float* want,float most) noexcept {
    float c[3];Cross(up,want,c);
    Turn(up,dir,Clamp(std::atan2(Dot(c,dir),Dot(up,want)),-most,most));
    Across(up,dir);
}

void Roll(PJet& j,const unsigned char* v,const Stick& s,const float* dir,const float* level,bool vertical,float dt) noexcept {
    EnsureUp(j,v,dir,level,vertical);
    if(std::fabs(s.roll)>kRollDead) {
        Turn(j.up,dir,s.roll*PathRoll(*j.kind)*dt);   // dir x up is the right: a right roll tips the up toward it
    } else if(!vertical && std::fabs(s.pitch)<kLevelPull) {   // pulling through the top: a loop, not a half roll
        float want[3];std::memcpy(want,level,12);
        Turn(want,dir,Clamp(s.yaw,-1.0f,1.0f)*TurnBank(*j.kind));
        BankToward(j.up,dir,want,std::fmin(kLevelRate,PathRoll(*j.kind))*dt);
    }
    Across(j.up,dir);
}

// The flight's own record of who flies it and of its attitude jumping (the user, 2026-10-05: "flying, it reset my
// direction again"; the 2 s air lines are too coarse to see it): every handover between the keys, the mouse's aim
// and a pad is logged, and so is a bank or heading change of more than kWatchJump in kWatchMs, with the inputs then.
constexpr ULONGLONG kWatchMs=200,kWatchLogMs=500;
constexpr float kWatchJump=0.52f;   // rad (30 deg)
constexpr float kWatchPi=3.14159265f;
const char* const kFliers[]={"keys","mouse aim","pad"};

float BankOf(const float* dir,const float* up) noexcept {
    float level[3]={-dir[0]*dir[1],1.0f-dir[1]*dir[1],-dir[2]*dir[1]};
    if(!Normalize(level))return 0.0f;
    float right[3];Cross(dir,level,right);
    return std::atan2(Dot(up,right),Dot(up,level));
}

void FlightWatch(PJet& j,const unsigned char* v,const Stick& s,const float* dir,int flier) noexcept {
    const ULONGLONG ms=GameMs();
    if(flier!=j.flier) {
        Log("PJET v=%p flown by: %s -> %s (pitch %.2f roll %.2f mouse %.3f,%.3f)",v,kFliers[j.flier],kFliers[flier],s.pitch,s.roll,
            s.aimX,s.aimY);
        j.flier=flier;
    }
    const float bank=BankOf(dir,j.up),head=std::atan2(dir[0],dir[2]);
    if(!j.watchAt){j.watchAt=ms;j.watchBank=bank;j.watchHead=head;return;}
    if(ms-j.watchAt<kWatchMs)return;
    const float db=std::remainder(bank-j.watchBank,2.0f*kWatchPi),dh=std::remainder(head-j.watchHead,2.0f*kWatchPi);
    if((std::fabs(db)>kWatchJump || (std::fabs(dir[1])<0.9f && std::fabs(dh)>kWatchJump)) && ms-j.watchLogAt>kWatchLogMs) {
        j.watchLogAt=ms;
        Log("PJET v=%p attitude jump in %.0f ms: bank %.0f -> %.0f deg, heading %.0f -> %.0f deg, climb %.0f deg; flown by %s "
            "(pitch %.2f roll %.2f mouse %.3f,%.3f keys %d)",v,static_cast<float>(ms-j.watchAt),j.watchBank*180.0f/kWatchPi,bank*180.0f/kWatchPi,
            j.watchHead*180.0f/kWatchPi,head*180.0f/kWatchPi,std::asin(Clamp(dir[1],-1.0f,1.0f))*180.0f/kWatchPi,kFliers[flier],s.pitch,s.roll,s.aimX,
            s.aimY,s.keys);
    }
    j.watchAt=ms;j.watchBank=bank;j.watchHead=head;
}

// The mouse's aim moved by this frame's mouse (see kAimPerUnit; heliaim.h Move): its heading about the world's up, its
// elevation.
void MoveAim(PJet& j,const Stick& s) noexcept { aim::Move(j.aim,s.aimX,s.aimY,kAimPerUnit*Cfg().playerJetMouseSpeed); }

// See kAimOnScreen (heliaim.h KeepOnScreen): the aim as it was (`was`) when this frame's mouse took it off the screen;
// still off (the camera turned), toward the flight path `dir` until it is on.
void KeepAimOnScreen(PJet& j,const unsigned char* v,const float* dir,const float* was) noexcept {
    if(j.autopilot || j.steered)return;   // the catch's autopilot (the pylon turn) aims off the player's screen
    float vp[16];
    if(!LastViewProj(vp))return;
    aim::KeepOnScreen(vp,reinterpret_cast<const float*>(v+kPosition),j.aim,was,dir,kAimMark,kAimOnScreen);
}

// The lift (along the plane's up, as Air's pitch) that turns its path toward the mouse's aim (kSteer) and holds it
// up (`hold`, Hold's: the same slight sag as the stick let go); the plane banked toward where that lift points. Too
// slow for it, the wing gives what it can (a turn too tight for it is wider, a climb too steep sinks).
float AimSteer(PJet& j,const unsigned char* v,const Stick& s,const float* dir,const float* level,bool vertical,float speed,
               float most,float hold,const float* gPerp,float dt,float* side) noexcept {
    side[0]=side[1]=side[2]=0.0f;
    EnsureUp(j,v,dir,level,vertical);
    if(!j.hasAim){std::memcpy(j.aim,dir,12);j.hasAim=true;}
    float was[3];std::memcpy(was,j.aim,12);
    MoveAim(j,s);
    KeepAimOnScreen(j,v,dir,was);
    const float c=Clamp(Dot(j.aim,dir),-1.0f,1.0f);
    float toward[3]={j.aim[0]-dir[0]*c,j.aim[1]-dir[1]*c,j.aim[2]-dir[2]*c};
    if(!Normalize(toward)) {   // dead ahead: no turn; dead behind: round to the right
        if(c>0.0f)toward[0]=toward[1]=toward[2]=0.0f;
        else RightOf(dir,toward);
    }
    const float off=std::acos(c),across=Len(gPerp);
    const float turn=kSteer*Cfg().playerJetAimGain*handling::AimShare(off)*off*handling::AimSpeed(speed,CornerHere(j));
    float lift[3];
    for(int i=0;i<3;++i)lift[i]=toward[i]*turn-(across>1e-4f ? gPerp[i]/across*hold : 0.0f);
    // The rudder first (handling::RudderShare, after MouseAimFlight): near the aim the turn's part across the wings is
    // flown flat; only what it leaves is banked into and pulled.
    const float rudder=handling::RudderShare(off);
    if(rudder>0.0f) {
        float wingwise[3];Cross(dir,j.up,wingwise);   // the wings' line (either hand: only the part along it is taken)
        if(Normalize(wingwise)) {
            const float t=Clamp(turn*Dot(toward,wingwise)*rudder,-handling::kRudderG*kG,handling::kRudderG*kG);
            for(int i=0;i<3;++i){side[i]=wingwise[i]*t;lift[i]-=side[i];}
        }
    }
    if(s.keys && !j.autopilot && !j.steered && !vertical) {
        float horizontal[3];Cross(dir,level,horizontal);
        const float lateral=turn*Dot(toward,horizontal)*(1.f-rudder);
        const float bank=handling::MouseBank(lateral,hold,most);
        const float cBank=std::cos(bank),sBank=std::sin(bank);
        float want[3];
        for(int i=0;i<3;++i)want[i]=level[i]*cBank+horizontal[i]*sBank;
        BankToward(j.up,dir,want,(std::min)(1.65f,handling::AimRoll(PathRoll(*j.kind),off))*dt);
        return Clamp(Dot(lift,j.up),-kPush*most,most);
    }
    float want[3];std::memcpy(want,lift,12);
    const bool turning=off>=kAimTurnFrom,steep=vertical || std::fabs(dir[1])>kAimSteep;
    if(Len(lift)>kAimBankMin*kG && (turning || !steep) && Across(want,dir))
        BankToward(j.up,dir,want,handling::AimRoll(PathRoll(*j.kind),off)*dt);
    return Clamp(Dot(lift,j.up),-kPush*most,most);
}

// The lift (m/s^2, along the plane's up) its flight control asks for with the pitch stick let go (see kHold):
// `across` the gravity across the path, `sink` m/s down. A turn stick held asks for a coordinated turn: that over
// the cosine of its bank (its height held as it banks), by how far the stick is over.
float Hold(const PJet& j,const Stick& s,const float* level,bool vertical,float across,float sink) noexcept {
    float lift=across*Clamp(1.0f-(1.0f-kHold)*(1.0f-sink/kSettleSink),kHold,1.0f);
    if(vertical || std::fabs(s.yaw)<kRollDead)return lift;
    const float bank=Dot(j.up,level);
    if(bank<=kMinBankCos)return lift;
    return lift*(1.0f+std::fabs(Clamp(s.yaw,-1.0f,1.0f))*(1.0f/bank-1.0f));
}

// In the air (see the file comment): at least kStallFloor. Its lift, along the plane's own up (Roll), at most
// maxG * (speed / corner)^2 g: the pitch stick let go Hold's, pulled more toward the most, pushed toward kPush of
// it below 0; gravity acts on the path whole (banked it sinks, inverted it falls, a roll costs a little height).
// Its speed: the engine (the throttle's share of thrust, kept where the parasitic drag levels it off at the
// throttle's speed), less the drag and the airbrake, less gravity along the path.
void Air(PJet& j,unsigned char* v,const Stick& s,const float* pos,float clear,bool water,float dt,ULONGLONG ms) noexcept {
    const Kind& k=*j.kind;
    j.air=atmo::AtWorld(pos[1]);   // the air it flies in (atmosphere.h): its lift, thrust, drag and Vne all take it
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const auto airMotion=fixedwing::CurrentAir(pos);
    float dir[3];airMotion.Relative(j.vel,dir);
    float speed=Len(dir);
    if(!Normalize(dir)){dir[0]=m[8];dir[1]=m[9];dir[2]=m[10];if(!Normalize(dir)){dir[0]=0;dir[1]=0;dir[2]=1;}}
    if(speed<kStallFloor)speed=kStallFloor;
    float up[3]={-dir[0]*dir[1],1.0f-dir[1]*dir[1],-dir[2]*dir[1]};   // world up off the path
    const bool vertical=!Normalize(up) || std::fabs(dir[1])>kVertical;
    if(vertical){up[0]=0;up[1]=1;up[2]=0;}
    // The mouse's aim steers unless W / S / A / D fly it by hand (the aim then follows the nose).
    // Who flies it on the keyboard and mouse: the keys while one is down, and on after they are let go (it levels its
    // wings) until the mouse moves; from then the mouse's aim, starting on the nose, until a key is pressed again. So
    // letting a key go hands nothing to an aim the player never touched.
    const bool keyDown=std::fabs(s.pitch)>=kRollDead || std::fabs(s.roll)>=kRollDead;
    if(keyDown)j.mouseFlies=false;
    else if(std::fabs(s.aimX)+std::fabs(s.aimY)>kMouseMoved)j.mouseFlies=true;
    const bool aiming=j.autopilot || j.steered || (s.keys && Cfg().playerJetMouseFlight && j.mouseFlies && !keyDown);
    if(!aiming)Roll(j,v,s,dir,up,vertical,dt);
    // Its wing by its equivalent airspeed (the dynamic pressure): high up the same true speed lifts sigma as much.
    const float eas=speed*j.air.root,wing=eas<k.corner ? (eas/k.corner)*(eas/k.corner) : 1.0f;
    const float mass=j.flightSolver.Load(j.burden.mass);   // its mass over clean: the same wing lifts less g
    const float most=k.maxG*kG*wing/mass;   // all the wing gives at this speed
    const float g0=j.air.g;   // gravity at its height
    const float gPerp[3]={dir[0]*g0*dir[1],-g0+dir[1]*g0*dir[1],dir[2]*g0*dir[1]};   // gravity across the path
    const float across=Len(gPerp);   // g * cos(climb)
    const float hold=Clamp(Hold(j,s,up,vertical,across,-dir[1]*speed),0.0f,most);
    float side[3]={0.0f,0.0f,0.0f};   // AimSteer's rudder: across the wings
    const float pitch=aiming ? AimSteer(j,v,s,dir,up,vertical,speed,most,hold,gPerp,dt,side)
                             : s.pitch>=0.0f ? hold+s.pitch*(most-hold) : hold+s.pitch*(hold+kPush*most);
    float lift[3];
    for(int i=0;i<3;++i)lift[i]=j.up[i]*pitch+side[i];
    j.stall=most<kStallWarn*across;
    j.stallShare=most>1e-6f ? kStallWarn*across/most : 2.0f;
    float next[3];
    for(int i=0;i<3;++i)next[i]=dir[i]+(lift[i]+gPerp[i])*dt/speed;
    if(!Normalize(next))std::memcpy(next,dir,12);
    j.area=WallTurn(pos,next);
    SkyTop(pos,speed,next);   // the physics world's top (world.h FlyerTop): how high it gets below it is the air's
    Across(j.up,next);   // carried along the new path
    if(!aiming){std::memcpy(j.aim,next,12);j.hasAim=s.keys;}
    FlightWatch(j,v,s,next,!s.keys ? 2 : aiming ? 1 : 0);
    float bodyUp[3];std::memcpy(bodyUp,j.up,12);
    const float g=pitch/kG;
    j.load=g;
    // On the keys' lever S brakes once the lever is closed (War Thunder's airbrake); else the stick held back does.
    const bool airbrake=s.throttle<0.0f && !(s.lever && j.throttle>0.0f);
    auto air=*k.air;
    if(j.flightSolver.clean>0)air.mass=j.flightSolver.clean;
    speed+=aero::Along(air,speed,j.throttle,g,mass,j.burden.drag+GearDragShare(v),airbrake,next[1],j.air)*dt;
    const float vne=aero::Vne(air,j.air);   // its Vne's equivalent airspeed or its limiting Mach, here
    speed=Clamp(speed,kStallFloor,vne<kBodyTop ? vne : kBodyTop);   // never past its Vne
    airMotion.World(next,speed,kBodyTop,j.vel);
    // The nose above the path by what the wing needs (its equivalent airspeed's), pitched about the body's right only.
    const float easNow=speed*j.air.root,mid=0.5f*(k.minAir+k.top),past=mid/(easNow>1.0f ? easNow : 1.0f);
    const float aoaWant=Clamp(kAoaPerG*g*past*past,kAoaMin,kAoaMax);
    j.aoa+=(aoaWant-j.aoa)*(dt<kAoaTau ? dt/kAoaTau : 1.0f);
    float nose[3]={next[0],next[1],next[2]};
    const float along=Dot(bodyUp,nose);
    for(int i=0;i<3;++i)bodyUp[i]-=nose[i]*along;
    if(Normalize(bodyUp)){const float c=std::cos(j.aoa),sn=std::sin(j.aoa);
        for(int i=0;i<3;++i){const float n=nose[i],u=bodyUp[i];nose[i]=n*c+u*sn;bodyUp[i]=u*c-n*sn;}}
    else std::memcpy(bodyUp,up,12);
    BodyAttitude(v,nose,bodyUp,kAttGain,BodyCap(k),j.omega);
    // The floor (ground or water): under it, out (it went through); touching it or about to within kFloorSweep
    // frames, a landing or a crash, its descent cut to stop kFloorGap over it (jet.cpp HoldOffGround).
    if(clear==kNoGround)return;
    // `clear` is its bottom's (FloorClear): through the ground is its position under the surface, not its wheels a
    // few cm into a bump as it touches down (that is Touch's; jet_flight.cpp HoldOffGround).
    const float rest=RestOver(v,pos);
    if(clear< -rest){j.vel[1]=j.vel[1]>kUnderClimb ? j.vel[1] : kUnderClimb;return;}
    float floorY=pos[1]-clear;
    if(j.vel[1]<0.0f && !water) {
        const float from[3]={pos[0],pos[1]-rest,pos[2]};
        const float end[3]={pos[0]+j.vel[0]*dt*kFloorSweep,from[1]+j.vel[1]*dt*kFloorSweep-kFloorGap,pos[2]+j.vel[2]*dt*kFloorSweep};
        float hit[3];
        if(MapRay(from,end,hit)>=0.0f && hit[1]+rest>floorY && hit[1]<from[1])floorY=hit[1]+rest;
    }
    const float need=(floorY+kTouch-pos[1])/dt;
    if(j.vel[1]>=0.0f || j.vel[1]>=need)return;
    Touch(j,v,speed,water,ms);
    if(j.phase==Phase::air && j.vel[1]<need)j.vel[1]=need<0.0f ? need : 0.0f;
}

// What its airframe touches this frame (the enemy walk only collects: a charge is an object, not made inside the walk).
struct EnemyContact { const void* object; float at[3],closing; };
struct EnemyScan { const unsigned char* v; const EnemyHit* hits; ULONGLONG ms; float centre[3],vel[3]; ram::Box box; EnemyContact found[kEnemyRamContacts]; int count; };

void SeeRammed(void* ctx,const void* object,const float* lock) noexcept {
    auto& sc=*static_cast<EnemyScan*>(ctx);
    if(sc.count>=kEnemyRamContacts)return;
    const float* root=reinterpret_cast<const float*>(static_cast<const unsigned char*>(object)+kPosition);
    if(!std::isfinite(root[0]+root[1]+root[2]))root=lock;
    const float* m=reinterpret_cast<const float*>(sc.v+kMatrix);
    EnemyContact& c=sc.found[sc.count];
    if(!ram::Touches(m,sc.centre,sc.box,kRamBodyPad,root,lock,c.at))return;
    c.closing=ram::Closing(sc.centre,sc.vel,c.at);
    if(c.closing<kEnemyRamLeast)return;
    // Cooling contacts must not consume the bounded batch: later enemies need their turn next frame.
    if(ram::CooldownSlot(sc.hits,kEnemyRamHits,sc.ms,kEnemyRamGapMs,[object](const ObjRef& t){return t.Is(object);})<0)return;
    c.object=object;
    ++sc.count;
}

// Flown into an enemy (see kEnemyRamLeast): the blast on each one touched, and the jet's own damage.
void EnemyRam(PJet& j,unsigned char* v,const float* pos,ULONGLONG ms) noexcept {
    if(j.phase==Phase::parked || !j.fresh || !(Cfg().playerJetRamDamage>0.0f) || v[kDead])return;
    if(Len(j.measured)<kEnemyRamLeast)return;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float r=j.kind->ram,h=r*kRamBoxHeight;
    EnemyScan sc{};
    sc.v=v;sc.hits=j.enemyHits;sc.ms=ms;
    for(int i=0;i<3;++i){sc.centre[i]=pos[i]+m[4+i]*h;sc.vel[i]=j.measured[i];}
    sc.box=ram::Box{{0.0f,0.0f,0.0f},{r,h,r}};
    VisitEnemies(v,&SeeRammed,&sc);
    bool hit=false;
    float hardest=0.0f;
    for(int i=0;i<sc.count;++i) {
        const EnemyContact& c=sc.found[i];
        const void* const object=c.object;
        const int slot=ram::CooldownSlot(j.enemyHits,kEnemyRamHits,ms,kEnemyRamGapMs,[object](const ObjRef& t){return t.Is(object);});
        if(slot<0)continue;
        j.enemyHits[slot]=EnemyHit{ObjRef::Of(object),ms};
        const float damage=RamDamage(j,v,c.closing);
        const bool dealt=damage>0.0f && ImpactDamage(v,c.at,damage,r);
        Log("PJET v=%p flew into enemy %p at (%.0f,%.0f,%.0f), closing %.0f m/s: %.0f damage within %.0f m%s",v,object,c.at[0],c.at[1],c.at[2],
            c.closing,damage,r,dealt ? "" : " (not dealt: no charge this mission, or no mass for this kind)");
        hit=true;
        if(c.closing>hardest)hardest=c.closing;
    }
    if(!hit || ms-j.enemyRamAt<kEnemyRamSelfMs)return;
    j.enemyRamAt=ms;
    const float hpMax=At<float>(v,kHpMax),hp=At<float>(v,kHp);
    const float over=hardest>j.kind->landMax ? hardest-j.kind->landMax : 0.0f;
    const float share=Clamp(kEnemyRamBase+kEnemyRamPerSpeed*over,kEnemyRamBase,kEnemyRamMost);
    const float left=hp-share*(hpMax>0.0f ? hpMax : 1000.0f);
    Log("PJET v=%p enemy ram: closing %.0f m/s: %.0f%% of max HP, hp %.0f -> %.0f",v,hardest,share*100.0f,hp,left>0.0f ? left : 0.0f);
    if(left<=0.0f){Kill(j,v,"rammed an enemy");return;}
    Put<float>(v,kHp,left);
}

// Held back by what it flew or rolled into (see kBlockedPart): a crash (what it rammed takes damage too); in the
// air it bounces off, rolling it stops.
void Blocked(PJet& j,unsigned char* v,const float* pos,ULONGLONG ms) noexcept {
    // Immediate rigid hull contact from the physics solver (PlayerJetBodyStep / fixedwing::Couple):
    // deflects cleanly off the hull normal and deals real crash/ram damage instead of sliding smoothly along the shell.
    if(j.impactPending) {
        j.impactPending=false;
        j.blockedSince=0;
        if(j.phase==Phase::air) {
            const float sentSpeed=Len(j.impactSent);
            const float closing=j.impactClosing;
            Log("PJET v=%p hull impact: sent %.0f m/s, closing %.0f m/s, normal (%.2f,%.2f,%.2f)",v,sentSpeed,closing,
                j.impactNormal[0],j.impactNormal[1],j.impactNormal[2]);
            LogImpact("PJET",v,pos,j.impactSent);
            j.hasAim=false;
            if(closing>=15.0f) {
                RamHit ram{};
                for(int i=0;i<3;++i)ram.at[i]=pos[i]-j.impactNormal[i]*j.kind->ram;
                ram.closing=closing;
                const bool rammedEnemy=j.enemyRamAt && ms-j.enemyRamAt<kCrashMs;
                Crash(j,v,0.0f,sentSpeed,closing,false,ms,rammedEnemy ? nullptr : &ram);
                if(!j.active || v[kDead])return;
            }
            const float* n=j.impactNormal;
            const float vOut=Dot(j.vel,n);
            if(vOut<15.0f)for(int i=0;i<3;++i)j.vel[i]+=n[i]*(15.0f-vOut);
            const float spd=Len(j.vel);
            if(spd>1.0f && spd<j.kind->minAir*0.85f) {
                const float scale=(j.kind->minAir*0.85f)/spd;
                for(int i=0;i<3;++i)j.vel[i]*=scale;
            }
            return;
        }
    }
    const float sent=Len(j.sent);
    const float least=j.phase==Phase::air ? kBlockedMin : kRollBlockedMin;
    if(j.phase==Phase::parked || !j.fresh || sent<least || Dot(j.measured,j.sent)>=kBlockedPart*sent*sent){j.blockedSince=0;return;}
    if(!j.blockedSince){j.blockedSince=ms;return;}
    if(ms-j.blockedSince<kBlockedMs)return;
    j.blockedSince=0;
    const float made=Dot(j.measured,j.sent)/sent;
    Log("PJET v=%p blocked %s: sent %.0f m/s, made %.0f",v,kPhaseNames[static_cast<int>(j.phase)],sent,made);
    LogImpact("PJET",v,pos,j.sent);   // what it ran into (impact.cpp)
    // Where it hit: its nose (half its size, Kind::ram, ahead) along the way it was sent; how fast it closed: what it
    // lost of that way. The blast round the nose, its radius the same half size (Ram): what the airframe ran into.
    RamHit ram{};
    for(int i=0;i<3;++i)ram.at[i]=pos[i]+j.sent[i]/sent*j.kind->ram;
    ram.closing=sent-made;
    // Held back by an enemy it just flew into (EnemyRam): that one already took its blast.
    const bool rammedEnemy=j.enemyRamAt && ms-j.enemyRamAt<kCrashMs;
    Crash(j,v,0.0f,sent,ram.closing,false,ms,rammedEnemy ? nullptr : &ram);
    if(!j.active)return;
    // Rolling it stops: the whole of its velocity (Ground's lies along its wheels' plane: kept, its rise on a slope would
    // be read back next frame as speed along that plane, pjet_handling.h RollSpeed).
    if(j.phase!=Phase::air){j.vel[0]=j.vel[1]=j.vel[2]=0.0f;return;}
    for(int i=0;i<3;i+=2)j.vel[i]=-j.vel[i];
    float dir[3]={j.vel[0],0.2f*Len(j.vel),j.vel[2]};
    if(!Normalize(dir))return;
    for(int i=0;i<3;++i)j.vel[i]=dir[i]*j.kind->minAir;
}

// Where a bomb let go now would hit, as the game flies it (the user's CCIP: it used 9.8 m/s^2, the world's is 14.7):
// from the store's muzzle, at the jet's velocity (AmmoOwnerMove 1) plus its eject along the muzzle (AmmoSpeed, m a
// frame), falling at the world's gravity x its AmmoGravityFactor, stepped a frame at a time for its life (RoundImpact).
// No weapon (the bomb bay of a bomber taken over, playerjet_board.inc): the jet's position, factor 1, no eject.
bool Impact(const PJet& j,const float* pos,const unsigned char* weapon,float* hit) noexcept {
    float g[3],from[3]={pos[0],pos[1],pos[2]},dir[3]={0.0f,0.0f,0.0f};
    if(!edf::WorldGravity(image,g))return false;
    float factor=1.0f,eject=0.0f;
    std::int32_t frames=static_cast<std::int32_t>(kFallMost*60.0f);
    if(weapon) {
        factor=At<float>(weapon,edf::kWeaponAmmoGravity);eject=At<float>(weapon,edf::kWeaponAmmoSpeed);
        frames=At<std::int32_t>(weapon,edf::kWeaponAmmoAlive);
        if(!std::isfinite(factor) || !std::isfinite(eject) || frames<=0)return false;
        if(!edf::MeanMuzzle(weapon,kMostBombMuzzles,from,dir))std::memcpy(from,pos,12);
    }
    const float vel[3]={j.vel[0]/60.0f+dir[0]*eject,j.vel[1]/60.0f+dir[1]*eject,j.vel[2]/60.0f+dir[2]*eject};
    const float drop[3]={g[0]*factor/3600.0f,g[1]*factor/3600.0f,g[2]*factor/3600.0f};
    float took=0.0f;
    return RoundImpact(from,vel,drop,frames,hit,&took);
}

// Its stores (stores.h): the switch (key or LB, on its press) moves to the next with rounds left; one emptied, the
// next; the secondary fire (the stock fire byte, taken so the 506 does not fire holder 2 itself) pulls the picked
// one's trigger; what they weigh; the cockpit's list and, a bomb picked, where it would hit.
// Flares (the user, 2026-10-05): the flare key drops a pair, one either side behind the jet, at most one pair every
// kFlareGapMs, while it has pairs left (missile.cpp FlareDrop: the missiles coming for it may take one); its burning
// flares drawn every frame (booster.cpp FlareFlames).
constexpr ULONGLONG kFlareGapMs=1000;
constexpr float kFlareBack=6.0f,kFlareSide=12.0f,kFlareDown=4.0f,kFlareKeep=0.6f;   // m behind; m/s out, down; share of its speed
constexpr int kFlaresDrawn=8;
constexpr float kFlareBreakLock=0.6f;   // each enemy jet locking on to it loses its lock with this, a drop
void Flares(PJet& j,unsigned char* v,const Stick& s,const float* pos) noexcept {
    const ULONGLONG ms=GameMs();
    const bool press=s.flare && !j.flareHeld;
    j.flareHeld=s.flare;
    if(press && j.phase==Phase::air && j.flares>0 && ms-j.flareAt>=kFlareGapMs) {
        j.flares--;j.flareAt=ms;
        const float* m=reinterpret_cast<const float*>(v+kMatrix);
        float right[3]={m[0],m[1],m[2]},nose[3]={m[8],m[9],m[10]};
        Normalize(right);Normalize(nose);
        for(int side=-1;side<=1;side+=2) {
            float at[3],vel[3];
            for(int i=0;i<3;++i) {
                at[i]=pos[i]-nose[i]*kFlareBack;
                vel[i]=j.vel[i]*kFlareKeep+right[i]*kFlareSide*static_cast<float>(side);
            }
            vel[1]-=kFlareDown;
            FlareDrop(v,at,vel,nose,side<0);
        }
        const int broke=jet::BreakLocks(v,kFlareBreakLock);
        Log("PJET v=%p flares (%d pairs left)%s",v,j.flares,broke ? ": an enemy lost its lock" : "");
    }
    float at[kFlaresDrawn][3],vel[kFlaresDrawn][3];
    const int n=FlaresOf(v,at,vel,kFlaresDrawn);
    FlareFlames(v,at,vel,n,ms);
}

// A missile's lock point this close to the jet is a missile coming for it (missile.cpp MissileHoming).
constexpr float kThreatRadius=20.0f;

bool AircraftSwitchHeld(unsigned char* v,bool sampled) noexcept {
    if(!MapHoldsKeys())return sampled;
    const auto seat=SeatAt(v,0);
    if(At<unsigned char>(seat,kSeatPad)!=0)return (At<std::uint16_t>(seat,kSeatButtons)&kButtonLB)!=0;
    const int key=Cfg().playerJetSwitchKey;
    return key>0 && (edf::AsyncKey(key)&0x8000)!=0; // drain physical edge while the map owns input
}

int ApplyAircraftPayloadChoice(PJet& j,unsigned char* v,const Store* st,int n) noexcept {
    const int selected=AircraftPayloadChoice(v,st,n,j.store);
    if(selected>=0 && selected!=j.store) {
        if(j.store>=0 && j.store<n)ClearWeaponLock(st[j.store].weapon);
        ClearWeaponLock(st[selected].weapon);j.store=selected;
    }
    return selected;
}

void Stores(PJet& j,unsigned char* v,const Stick& s,const float* pos) noexcept {
    Store st[kMostStores];
    const int real=ReadStores(v,st,j.board ? kMostStores-SpecialRoom(j) : kMostStores);
    const int n=real+SpecialStore(j,v,st+real);   // the aircraft's own weapons as more stores (playerjet_board.inc)
    j.stores=n;j.bomb=j.hasImpact=false;j.lock=0;j.lockWeapon=nullptr;
    j.burden=BurdenOf(static_cast<float>(j.kind->mark),st,real,SeatedCrewMass(v));
    if(n==0){ForgetAircraftPayload(v);return;}   // no clickable aircraft stores
    if(j.store>=n || j.store<0)j.store=0;
    const bool held=AircraftSwitchHeld(v,s.switchStore);
    const bool press=!MapHoldsKeys() && held && !j.switchHeld;
    j.switchHeld=held;
    if(press || st[j.store].ammo<=0) {
        const int was=j.store;
        for(int k=1;k<=n;++k) {
            const int at=(j.store+k)%n;
            if(st[at].ammo>0 || k==n){j.store=at;break;}
        }
        if(j.store!=was){ClearWeaponLock(st[was].weapon);ClearWeaponLock(st[j.store].weapon);}   // no lock left on the store put away
        if(press)Log("PJET v=%p store: %s (%d left)",v,st[j.store].spec->name,st[j.store].ammo);
    }
    const int uiStore=ApplyAircraftPayloadChoice(j,v,st,n);
    const bool next=s.nextTarget && !j.targetHeld;
    j.targetHeld=s.nextTarget;
    const bool guided=st[j.store].weapon && (st[j.store].spec->role==StoreRole::air || st[j.store].spec->role==StoreRole::ground);
    if(next && guided){NextLockTarget(st[j.store].weapon);Log("PJET v=%p target: the next one",v);}
    j.lock=guided ? WeaponLock(st[j.store].weapon,j.lockAt,&j.lockProgress) : 0;
    j.lockWeapon=guided ? st[j.store].weapon : nullptr;
    audio::LockTone(j.lock,j.lockProgress,j.lockWeapon,j.lockWeapon ? WeaponLockTarget(j.lockWeapon,j.lock) : nullptr);
    // Being locked on (the user, 2026-10-05: "being locked on should sound a warning too"): a missile homing on it
    // (its lock point within kThreatRadius), else an enemy jet's missile lock on it.
    // Heard through warn.cpp WarnTick (from the threats Threats gathers), with every aircraft the player flies.
    j.threat=MissileHoming(pos,kThreatRadius) ? 2 : jet::LockingOn(v) ? 1 : 0;
    Flares(j,v,s,pos);
    for(int i=0;i<n;++i){j.storeName[i]=st[i].spec->name;j.storeRounds[i]=st[i].ammo;j.storeRole[i]=static_cast<int>(st[i].spec->role);}
    // The impact point before the trigger: the bomb bay opens on it (FireSpecial kBay). Only what falls as a bomb (a
    // bomb store, the bay); the shells' and drones' cross is their aim point (SpecialFrame), no fall to trace.
    j.bomb=st[j.store].spec->role==StoreRole::bomb;
    if(j.bomb && j.phase==Phase::air && FallsAsBomb(st[j.store]))j.hasImpact=Impact(j,pos,st[j.store].weapon,j.impact);
    else if(st[j.store].spec->role==StoreRole::rocket && st[j.store].weapon) {
        RoundModel model{};float from[3],dir[3],seconds=0.0f;
        const unsigned char* const weapon=st[j.store].weapon;
        if(ReadRound(weapon,&model) && edf::MeanMuzzle(weapon,kMostBombMuzzles,from,dir) && Normalize(dir))
            j.hasImpact=RoundLands(weapon,model,from,dir,3000.0f,j.impact,&seconds);
    }
    const bool fire=!MapHoldsKeys() && uiStore<0 && v[kFireStore]!=0;
    v[kFireStore]=0;
    if(fire && st[j.store].weapon)TriggerStore(st[j.store]);
    else if(fire)FireSpecial(j,v,st[j.store],pos);
}

// The gun sight (the user, 2026-10-05: "the stock gun's two red lines: delete them, make our own"; crew.cpp AimLines
// hides them, ini PlayerJetGunSight). The guns (seat 0's holders 0 and 1, the two the primary fires) fire along the
// body's nose; a round flies at its weapon's AmmoSpeed (+0x894, m a frame) for AmmoAlive frames (+0x898), falling at its
// gravity factor (+0x8E0) times kRoundGravity (the jet guns' is 0: a straight line), and it does not take the
// aircraft's velocity (their AmmoOwnerMove is the stock gatling's 0, pylib/vcobjects.py jet_guns; docs/re/stores-re.md:
// a round's velocity is its direction x AmmoSpeed + the shooter's x AmmoOwnerMove). So a round fired now is at
// sight::RoundAt(pos, nose, speed, drop, t): the pipper is that point at the time of flight to the picked store's
// target, led (sight::Intercept with the target's velocity: put the pipper on the lead mark and the rounds meet it), or
// at kPipperRange (or the rounds' reach, the nearer) with none. The target's velocity is measured off its lock point
// frame to frame, smoothed over kTargetTau; a jump faster than kTargetMost is another target (no velocity yet).
constexpr float kRoundGravity=14.7f;   // m/s^2: the world's (heli.cpp kGravity, measured)
constexpr float kPipperRange=600.0f,kTargetTau=0.25f,kTargetMost=600.0f,kMovingSpeed=5.0f;
constexpr std::uint64_t kGunHolders=2;

// The guns' round: speed (m/s), fall (m/s^2), life (s); false with no gun (a missile in holders 0 and 1, or none).
bool GunRound(unsigned char* v,float* speed,float* drop,float* life) noexcept {
    if(SeatCount(v)==0)return false;
    const auto seat=SeatAt(v,0);
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(count>8 || !Readable(holders,count*8))return false;
    *speed=0.0f;
    for(std::uint64_t i=0;i<count && i<kGunHolders;++i) {
        if(!Readable(holders[i],kHolderWeapon+8))continue;
        const auto w=At<const unsigned char*>(holders[i],kHolderWeapon);
        if(!Readable(w,kWeaponAmmo+4) || At<std::int32_t>(w,kWeaponLockon)==kHoming)continue;
        const float s=At<float>(w,kWeaponSpeed)*60.0f,g=At<float>(w,kWeaponGravity);
        const std::int32_t alive=At<std::int32_t>(w,kWeaponAlive);
        if(!std::isfinite(s) || s<=*speed || alive<=0)continue;
        *speed=s;*drop=std::isfinite(g) && g>0.0f ? g*kRoundGravity : 0.0f;*life=static_cast<float>(alive)/60.0f;
    }
    return *speed>1.0f;
}

// The picked store's target's velocity (see kTargetTau), off its lock point (Stores: j.lock, j.lockAt).
void TrackTarget(PJet& j,float dt) noexcept {
    if(!j.lock || !(dt>0.0f)){j.targetSeen=false;return;}
    float v[3];
    for(int i=0;i<3;++i)v[i]=(j.lockAt[i]-j.targetWas[i])/dt;
    if(!j.targetSeen || !(Len(v)<=kTargetMost))std::memset(j.targetVel,0,12);
    else {
        const float k=1.0f-std::exp(-dt/kTargetTau);
        for(int i=0;i<3;++i)j.targetVel[i]+=(v[i]-j.targetVel[i])*k;
    }
    std::memcpy(j.targetWas,j.lockAt,12);j.targetSeen=true;
}

// The sight's symbols (PlayerJetSymbols) for this frame.
void Sight(PJet& j,unsigned char* v,const float* pos,float dt) noexcept {
    PlayerJetSymbols& y=j.sym;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    std::memcpy(y.pos,pos,12);
    y.nose[0]=m[8];y.nose[1]=m[9];y.nose[2]=m[10];
    if(!Normalize(y.nose)){y.nose[0]=0.0f;y.nose[1]=0.0f;y.nose[2]=1.0f;}
    std::memcpy(y.dir,j.vel,12);
    y.moving=Len(j.vel)>kMovingSpeed && Normalize(y.dir);
    TrackTarget(j,dt);
    float speed=0.0f,drop=0.0f,life=0.0f;
    y.gun=GunRound(v,&speed,&drop,&life);
    y.lead=y.leadInRange=false;
    if(!y.gun)return;
    y.gunRange=speed*life;
    float t=(kPipperRange<y.gunRange ? kPipperRange : y.gunRange)/speed;
    if(j.lock) {
        const float d[3]={j.lockAt[0]-pos[0],j.lockAt[1]-pos[1],j.lockAt[2]-pos[2]};
        const float hit=sight::Intercept(d,j.targetVel,speed);
        if(hit>0.0f) {
            t=hit;y.lead=true;y.leadInRange=hit<=life;y.leadRange=speed*hit;
            for(int i=0;i<3;++i)y.leadAt[i]=j.lockAt[i]+j.targetVel[i]*hit;
        }
    }
    sight::RoundAt(pos,y.nose,speed,drop,t,y.pipper);
}

// What threatens it, for the HUD's threat ring (the user, 2026-10-05: "locked on, it should show the direction"): the
// missiles coming for it (MissileHoming's, as the MISSILE! warning), then the enemy jets locking on to it (LockingOn's).
void Threats(PJet& j,const unsigned char* v,const float* pos) noexcept {
    PlayerJetSymbols& y=j.sym;
    int n=MissilesHomingAt(pos,kThreatRadius,y.threatAt,kMostThreats);
    if(n>kMostThreats)n=kMostThreats;
    for(int i=0;i<n;++i)y.threatKind[i]=2;
    const int locks=jet::LockersOf(v,y.threatAt+n,kMostThreats-n);
    for(int i=n;i<n+locks;++i)y.threatKind[i]=1;
    y.threats=n+locks;
}

// The ground-proximity warning (the user, 2026-10-05: "warn me to pull up when I'm about to hit the ground"; 2026-10-06:
// "more realistic"): warn.cpp ClosureIn looking kTerrainSeconds ahead, a real GPWS's modes (GpwsOf): PULL UP within
// kPullUpSeconds of the ground or what stands on it, TERRAIN / SINK RATE as a caution before. A landing (sinking no
// faster than the airframe lands: kLandSink for a wing, the kind's landMax for a rotor craft) raises nothing. In the air
// only; last frame's velocity and climb (one frame late, as the HUD shows them).
void Proximity(PJet& j,const float* pos,float clear) noexcept {
    j.gpws=Gpws::none;j.impactIn=-1.0f;
    if(j.phase!=Phase::air)return;
    const bool rotor=j.board && j.board->frame==pjet::Airframe::rotor;
    bool rising=false;
    j.impactIn=ClosureIn(pos,j.vel,j.climb,clear,rotor ? j.kind->landMax : kLandSink,kTerrainSeconds,&rising);
    j.gpws=GpwsOf(j.impactIn,rising);
}

// The catch's jet flying in (see kCatchAfterMs): the jet, and where its body makes for (its door on the parachuting
// player, led one physics step: pjet_catch.h CatchDoor). It flies there as the wing it is (AutoFly: Air), at its own
// speed; passing within pjet::kCaptureRange of the player it takes them aboard (Catch). No formation: until 2026-11-21
// its last kCatchHoming m wrote its velocity whole (the parachute's drift plus a closing term, its nose held on a fixed
// heading): a jet at 100+ m/s took a new speed and direction in one frame and slid sideways and down under the player
// (test hub #42, docs/feedback/feedback-2026-11-21-landing-slide.md).
// `extending`: going straight on to have room to turn in (pjet_catch.h CatchAim).
struct CatchFlight { const void* v; float target[3]; bool hasDoor=false,extending=false; };
void ReleaseCatch(const unsigned char* v) noexcept;
void FinishBoarding(const LocalRider& rider) noexcept;
// The board press is retried; a refusal says which of the stock button's gates holds (docs/re/rescue-re.md: +0x128
// bit 0, +0x5D0 bit 2, +0x39C) every kCatchSayMs.
constexpr ULONGLONG kCatchSayMs=2000;

// `measured` for a record with no frame of its own yet: the velocity jet.cpp's flight gave the airframe (m/s; none known:
// left as it is, at rest).
void SeedMeasured(PJet& j,const unsigned char* v) noexcept {
    const jet::Jet* const e=jet::FindJet(v);
    if(!e || !std::isfinite(e->m.vel[0]+e->m.vel[1]+e->m.vel[2]))return;
    std::memcpy(j.measured,e->m.vel,12);
}

// The seat carries the rider's own weak_ptr. Do not reconstruct it from a
// potentially recycled soldier address when the stock seat has gone stale.
ObjRef LocalSeat(const unsigned char* seat) noexcept {
    if(SeatRider(seat)!=Rider::player)return {};
    return {At<const void*>(seat,kSeatRider),At<const void*>(seat,kSeatRiderCtrl)};
}
void TakeControls(PJet& j,unsigned char* v) noexcept {
    if(!j.insetSaved){j.savedInset=At<float>(v,kAreaInset);j.insetSaved=true;}
    Put<float>(v,kInLateral,0.0f);Put<float>(v,kInForward,0.0f);Put<float>(v,kInYaw,0.0f);
    Put<float>(v,kInThrottle,0.0f);Put<float>(v,kInW,1.0f);
    Put<float>(v,kAreaInset,kNoInset);
}
void ReleaseControls(PJet& j,bool alive) noexcept {
    // The input block is supplied anew by stock before PlayerJetFrame. Never
    // replay old stick values over it. Only the persistent area clamp is ours.
    if(j.insetSaved && alive && j.vehicle && objref::Exists(j.ref) &&
       Readable(j.vehicle+kAreaInset,sizeof(float),true) && At<float>(j.vehicle,kAreaInset)==kNoInset)
        Put<float>(j.vehicle,kAreaInset,j.savedInset);
    j.insetSaved=false;
    j.active=j.driven=false;j.turnIn=j.pitchIn=j.yawIn=j.rollIn=0.0f;j.hasUp=j.hasAim=false;
    j.impactPending=false;j.rotorSentValid=false;
    j.gearPadSec=0;j.switchHeld=j.targetHeld=j.flareHeld=j.specialHeld=false;
    j.pilot=LocalRider{};
}

bool Board(PJet& j,unsigned char* v,const float* pos,float clear,const ObjRef& rider) noexcept {
    if(!j.pilot.Bind(rider))return false;
    FinishBoarding(j.pilot);
    j.driven=true;j.blockedSince=0;j.impactPending=false;j.rotorSentValid=false;
    // A record made this very frame has measured nothing yet (fresh false: Measure needs a frame before it). An NPC's
    // aircraft has no record until the player sits at its stick (Held / Forget), so taking one over in the air -- the
    // boarding gun's round, the gunship's seat key -- read 0 m/s and stalled it on the spot (the user, 2026-10-12:
    // "上npc飞机的时候，速度会清零"). Its motion up to now is the flight that flew it (jet.cpp's entry).
    if(!j.fresh)SeedMeasured(j,v);
    const float speed=Len(j.measured);
    const bool air=clear==kNoGround || clear>kOffGround;
    j.phase=air ? Phase::air : speed>kParkSpeed ? Phase::rolling : Phase::parked;
    j.hasUp=false;j.hasAim=false;
    std::memcpy(j.vel,j.measured,12);
    j.throttle=air ? 0.5f : 0.0f;
    if(j.autopilot) {   // the catch's jet: the player takes it over in flight, at the velocity its own flight left it
        std::memcpy(j.vel,j.sent,12);
        j.phase=Phase::air;j.throttle=1.0f;j.autopilot=false;
    }
    ReleaseCatch(v);
    j.autopilot=false;
    Boarded(j,v,pos,clear);   // any of the plugin's other aircraft: its own (playerjet_board.inc)
    Log("PJET v=%p boarded: %s, hp %.0f/%.0f, %s at (%.0f,%.0f,%.0f), %.0f m over the ground, %.0f m/s",v,j.kind->name,
        At<float>(v,kHp),At<float>(v,kHpMax),kPhaseNames[static_cast<int>(j.phase)],pos[0],pos[1],pos[2],clear,speed);
    return true;
}

// Getting out in the air (the user, 2026-10-05): the player is thrown up as by an ejection seat and comes down under a
// parachute (docs/re/player-jet-re.md §7). The soldier's own walk controller (human +0x680) carries its velocity in m/s
// (+0x6B0/+0x6B4/+0x6B8; in the air only y changes, by gravity each frame); the stock exit zeroes it as its ride
// state ends (0x57B11A), which also clears the riding bit (+0x380 0x80). Once that bit is clear the launch is the
// game's own jump request (+0x1294 speed, +0x1290 flag: consumed at 0x575A7A, sent to the other players), with
// kEjectCarry of the jet's horizontal velocity. Past the top the fall is held at kChuteSink m/s and the horizontal
// speed bleeds off (kChuteBleed a second, the walk's carried push +0x1210 and the damage shove +0x11F0 too) until
// the soldier stands (support +0x711 = 2), dies, is thrown as a ragdoll, or flies by itself (a Wing Diver's or
// Fencer's boost: its vertical speed rising).
constexpr std::size_t kHumanVel=0x6B0,kHumanSupport=0x711,kHumanFlags=0x380,kHumanAttach=0x39C;
constexpr std::size_t kJumpFlag=0x1290,kJumpSpeed=0x1294,kWalkPush=0x1210,kDamageShove=0x11F0;
constexpr std::uint32_t kRiding=0x80;
constexpr float kEjectUp=25.0f,kEjectCarry=0.3f,kEjectFrom=15.0f;   // m/s up; share of the jet's; m over the ground
constexpr float kChuteSink=6.0f,kChuteBleed=0.6f,kChuteBoost=3.0f;   // m/s down at most; a second; m/s up in a frame
constexpr ULONGLONG kEjectWaitMs=2000,kChuteMostMs=180000;
// The parachute ends on any ground contact (support 2 standing, 1 sliding down a slope: it hung on there) or within
// kChuteLand m of the ground, and when the player cuts it (ini PlayerJetChuteCutKey) after kChuteCutAfterMs (the
// user, 2026-10-05: it should go on landing, and I should be able to cut it in the air).
constexpr float kChuteLand=1.5f;
constexpr ULONGLONG kChuteCutAfterMs=500;
enum class Eject { none, pending, chute };
// The catch selects an already present friendly aircraft with a live real pilot and local authority.
// It guides that aircraft to the native boarding door; without one the existing parachute continues.
// Aircraft are never created in the air as a substitute for a missing pilot or rescue service.
constexpr ULONGLONG kCatchAfterMs=4000,kCatchMostMs=45000;
constexpr float kCatchClear=40.0f,kCatchBelow=2.0f,kCatchFloor=30.0f;
constexpr float kCatchHoming=250.0f;
constexpr float kCatchEase=150.0f;   // m of run over which its dive toward the player eases off onto kCatchFloor
struct Chute {
    WeakRef ref;
    bool tried;
    float face[2];
};
struct Bailout {
    LocalRider owner;
    CatchFlight flight;
    Chute canopy;
    ULONGLONG catchSaidAt,catchReachAt;
    Eject state; ULONGLONG at; float carry[2],vy;
    float heading[3],speed;          // the jet left: its nose, its speed (the catch)
    // The jet the catch makes (pjet::kCatchFiles, kCatchNone: none), why that one, and what was left (the log). Made
    // when nothing is coming for them (caught empty): the jet left comes back itself (playerjet_board.inc Left) only
    // when it can, and if it is lost on the way, this one is made after all (`self`).
    int catchWith=pjet::kCatchNone; const char* catchWhy; const char* left;
    bool self;                       // `caught` is the jet they left, flying back for them
    WeakRef caught; ULONGLONG caughtAt;
    bool open;                       // past the top: the parachute is open (the canopy shows: Chute)
    const char* why;                 // how it ended (state none), for the canopy's CHUTE line
    bool cutUp;                      // the cut key seen up since the ejection (see EjectTick)
};
Bailout bailouts[LocalRider::kCount]{};
OriginShiftHook catchShift([](const float* off) noexcept {
    for(auto& b:bailouts)if(b.flight.v)AddOffset(b.flight.target,off);
});

Bailout* RescueFor(const unsigned char* v) noexcept {
    for(auto& bail:bailouts)
        if(bail.flight.v==v && bail.caught.obj==v && objref::ExistsHeld(bail.caught.Ref()) &&
           bail.state!=Eject::none && bail.owner.Current())return &bail;
    return nullptr;
}
void DropCatch(Bailout& bail) noexcept {
    if(bail.caught)CancelBoardingFor(bail.owner,bail.caught.Ref());
    bail.flight=CatchFlight{};bail.caught.Reset();bail.self=false;
    bail.catchReachAt=bail.catchSaidAt=0;
}
void ReleaseCatch(const unsigned char* v) noexcept {
    for(auto& bail:bailouts)if(bail.flight.v==v && bail.caught.Is(v))DropCatch(bail);
}
void BailEnd(Bailout& bail,const char* why) noexcept {
    bail.state=Eject::none;bail.why=why;
    DropCatch(bail);
    bail.owner=LocalRider{};
}
// A new seat is conclusive, even before the old exit has cleared the
// riding bit. A short ride must not launch the old pending eject on exit.
void FinishBoarding(const LocalRider& rider) noexcept {
    auto& bail=bailouts[rider.index];
    if(bail.owner.Matches(rider.soldier.Ref()))BailEnd(bail,"boarded a new seat");
}
// The catch's SGOs (playerjet_kinds.h kCatchFiles), each preloaded for this mission (PreloadPlayerJets).
bool playerJetPreloaded[pjet::kCatchFileCount]{};
static_assert(pjet::kCatchFiles[pjet::kCatchPlayerFighter].mark==7201.0f && pjet::kCatchFiles[pjet::kCatchPlayerStrike].mark==7202.0f,
              "the player jets' catch SGOs carry kKinds' marks");

// The catch for the jet `j` left in the air: a player jet its own SGO (by its mark), one of the plugin's other aircraft
// its row's (playerjet_kinds.h catchWith); kCatchNone when there is none.
int CatchOf(const PJet& j,const char** why) noexcept {
    *why="its own SGO";
    if(j.board){*why=j.board->catchWhy;return j.board->catchWith;}
    if(!j.kind)return pjet::kCatchNone;
    for(int i=0;i<pjet::kCatchFileCount;++i)
        if(pjet::kCatchFiles[i].player && pjet::kCatchFiles[i].mark==static_cast<float>(j.kind->mark))return i;
    return pjet::kCatchNone;
}
constexpr unsigned kPreloadFn=0x7A3780;
constexpr std::size_t kPreloadMgrAt=0x20B29A8,kObjectMgrAt=0x20B2958;

void Catch(Bailout& bail,unsigned char* h,ULONGLONG ms) noexcept {
    if(!Cfg().playerJetCatch){DropCatch(bail);return;}
    auto& catchFlight=bail.flight;
    auto& catchReachAt=bail.catchReachAt;
    auto& catchSaidAt=bail.catchSaidAt;
    const float* p=reinterpret_cast<const float*>(h+kPosition);
    const float* hv=reinterpret_cast<const float*>(h+kHumanVel);
    if(!bail.caught) {
        if(!Cfg().playerJetCatch || ms-bail.at<kCatchAfterMs || bail.catchWith==pjet::kCatchNone)return;
        if(!BoardingReady()) {   // its capture is the boarding gun's way in (Catch below): without it no jet is sent
            bail.catchWith=pjet::kCatchNone;
            Log("PJET catch: the boarding hook is not in (no capture to take the player aboard); the parachute goes on");
            return;
        }
        const float clear=GroundClearance(p);
        if(clear!=kNoGround && clear<kCatchClear) {
            bail.catchWith=pjet::kCatchNone;
            Log("PJET catch: too low (%.0f m), the parachute goes on",clear);
            return;
        }
        // The rescue aircraft must already exist with a real pilot. No empty catch airframe is
        // materialized behind the player, and the abandoned pilot seat is never an AI controller.
        jet::Jet* const rescue=CatchChoice(p);
        bail.catchWith=pjet::kCatchNone;
        if(!rescue){Log("PJET catch: no existing crewed aircraft available; parachute continues");return;}
        unsigned char* const v=rescue->Vehicle();
        bail.caught=ObjRef::Of(v);
        if(!bail.caught)return;
        catchFlight=CatchFlight{v,{p[0],p[1]-kCatchBelow,p[2]}};
        catchReachAt=0;bail.caughtAt=ms;
        Log("PJET catch: existing crewed aircraft %p sent to the parachuting player",v);
        return;
    }
    auto* const v=bail.caught.Obj();
    if(!objref::Alive(bail.caught) || !CrewedPilot(v)) {
        Log("PJET catch: aircraft or real pilot unavailable; parachute continues");
        DropCatch(bail);
        return;
    }
    if(ms-bail.caughtAt>kCatchMostMs) {
        Log("PJET catch: given up, the player not aboard in %.0f s",static_cast<float>(kCatchMostMs)*0.001f);
        DropCatch(bail);bail.catchWith=pjet::kCatchNone;
        return;
    }
    // Only the native boarding point is a valid rendezvous: the body's target is where its door is on the player, one
    // physics step ahead of their relative motion (pjet_catch.h CatchDoor).
    const float* vp=reinterpret_cast<const float*>(v+kPosition);
    float seatAt[3],reach=0.0f;
    catchFlight.hasDoor=SeatPoint(v,0,seatAt,&reach) && reach>0.0f;
    if(!catchFlight.hasDoor) {
        // No door to read (its seats not set up yet, or unreadable): no boarding on a guess, but the
        // jet still flies (AutoFly's Air) for the player as it was made to: its body kCatchBelow under them.
        std::memcpy(catchFlight.target,p,12);
        catchFlight.target[1]-=kCatchBelow;
        return;
    }
    const PJet* j=Find(v);
    const float zero[3]={0.0f,0.0f,0.0f};
    pjet::CatchDoor(p,hv,vp,seatAt,j ? j->vel : zero,j ? j->omega : zero,GameStep(0),catchFlight.target);
    const float d[3]={p[0]-seatAt[0],p[1]-seatAt[1],p[2]-seatAt[2]};
    const float gap=Len(d);
    if(!pjet::CaptureDoor(gap,reach)) {
        if(ms-catchSaidAt>kCatchSayMs) {
            catchSaidAt=ms;
            Log("PJET catch: native door gap %.2f m (capture %.1f m), player y %.2f door y %.2f body y %.2f",gap,
                std::fmax(reach,pjet::kCaptureRange),p[1],seatAt[1],vp[1]);
        }
        return;
    }
    // Passing within its capture: the player is taken into its seat (boarding.cpp BoardingRequest: put on the seat's
    // riding point and the board button pressed, until seated or its try is out), the jet flying on as it flies.
    if(!catchReachAt){catchReachAt=ms;Log("PJET catch: the door passes %.1f m from the player (capture %.1f m): boarding",gap,
                                          std::fmax(reach,pjet::kCaptureRange));}
    if(!BoardingUnderwayFor(bail.owner) && !BoardingRequestFor(v,bail.owner)) {   // refused (logged by boarding.cpp): nothing will take them in
        Log("PJET catch: the capture was refused; the catch is off, the parachute goes on");
        DropCatch(bail);bail.catchWith=pjet::kCatchNone;
        return;
    }
    if(ms-catchReachAt>1000 && ms-catchSaidAt>kCatchSayMs) {
        catchSaidAt=ms;
        Log("PJET catch: not aboard yet, %.1f m from the seat; gates +0x128=%02x +0x5D0=%08x +0x39C=%d",gap,
            At<unsigned char>(h,0x128),At<std::uint32_t>(h,0x5D0),At<std::int32_t>(h,0x39C));
    }
}

// `alive`: the jet still there to read (a shot-down one may be deleted already: its kind and its path from the PJet).
void ChuteFree(Chute& chute,const char* why) noexcept;
Bailout* EjectStart(const PJet& j,const unsigned char* v,bool alive) noexcept {
    if(!Cfg().enabled || !Cfg().playerJet || !j.pilot.Current())return nullptr;
    auto& bail=bailouts[j.pilot.index];
    if(bail.state!=Eject::none && bail.owner.Current() && !bail.owner.Matches(j.pilot.soldier.Ref()))return nullptr;
    DropCatch(bail);
    if(bail.canopy.ref)ChuteFree(bail.canopy,"a new ejection");
    bail=Bailout{};bail.owner=j.pilot;
    bail.state=Eject::pending;bail.at=GameMs();bail.carry[0]=j.vel[0]*kEjectCarry;bail.carry[1]=j.vel[2]*kEjectCarry;
    bail.catchWith=CatchOf(j,&bail.catchWhy);
    bail.left=j.kind ? j.kind->name : nullptr;
    float nose[3]={j.vel[0],j.vel[1],j.vel[2]};
    if(alive){const float* m=reinterpret_cast<const float*>(v+kMatrix);nose[0]=m[8];nose[1]=m[9];nose[2]=m[10];}
    else if(!Normalize(nose)){nose[0]=0.0f;nose[1]=0.0f;nose[2]=1.0f;}
    std::memcpy(bail.heading,nose,12);
    bail.speed=Len(j.vel);
    return &bail;
}
void EjectTick(Bailout& bail) noexcept {
    if(bail.state==Eject::none)return;
    auto* const h=bail.owner.Current();
    const ULONGLONG ms=GameMs();
    if(!h || !Readable(h,kJumpSpeed+4,true) || !Readable(h+kHumanVehicleCtrl,8) ||
       At<std::int32_t>(h,kHumanAttach)!=0 || ms<bail.at) {
        BailEnd(bail,"pilot gone, attached or no longer local");return;
    }
    const bool aboard=(At<std::uint32_t>(h,kHumanFlags)&kRiding)!=0 || !HumanOnFoot(h);
    float* const vel=reinterpret_cast<float*>(h+kHumanVel);
    if(bail.state==Eject::pending) {
        if(aboard) {   // the stock exit not through yet
            if(ms-bail.at>kEjectWaitMs){BailEnd(bail,"the player never left the seat");Log("PJET ejection over: the player never left the seat");}
            return;
        }
        Put<float>(h,kJumpSpeed,kEjectUp);h[kJumpFlag]=1;
        vel[0]=bail.carry[0];vel[2]=bail.carry[1];
        bail.state=Eject::chute;bail.at=ms;bail.vy=kEjectUp;
        Log("PJET ejected: %.0f m/s up, %.0f m/s carried; the parachute opens past the top",kEjectUp,
            std::sqrt(bail.carry[0]*bail.carry[0]+bail.carry[1]*bail.carry[1]));
        return;
    }
    if(aboard) {
        BailEnd(bail,"the player boarded a vehicle");
        return;
    }
    const unsigned char support=h[kHumanSupport];
    const float clear=GroundClearance(reinterpret_cast<const float*>(h+kPosition));
    const bool landed=ms-bail.at>300 && (support!=0 || (clear!=kNoGround && clear<kChuteLand));
    // A press made after the ejection cuts it, not one held through it: the cut key is the flare key (X both), and X
    // held for flares through a bail-out under a missile cut the parachute 0.5 s in, the catch with it (the log of
    // 2026-10-05 22:35 has a cut 2.4 s into an ejection, before any catch: a held key is the likely one).
    const bool cutKey=bail.owner.First() && KeyDown(Cfg().playerJetChuteCutKey);
    if(!cutKey)bail.cutUp=true;
    const bool cut=ms-bail.at>kChuteCutAfterMs && bail.cutUp && cutKey;
    if(ms-bail.at>kChuteMostMs || landed || cut || vel[1]>bail.vy+kChuteBoost) {
        const char* const why=landed ? "landed" : cut ? "cut by the player" : vel[1]>bail.vy+kChuteBoost ? "flying by itself" : "too long";
        Log("PJET parachute: %s",why);
        BailEnd(bail,why);
        return;
    }
    if(!bail.open && vel[1]<=0.0f) {   // past the top: the canopy shows (ChuteTick)
        bail.open=true;
        Log("PJET parachute open, %.0f m/s carried",std::sqrt(vel[0]*vel[0]+vel[2]*vel[2]));
    }
    const float keep=1.0f-kChuteBleed/60.0f;
    if(vel[1]<-kChuteSink)vel[1]=-kChuteSink;
    if(vel[1]<0.0f) {
        vel[0]*=keep;vel[2]*=keep;
        float* const push=reinterpret_cast<float*>(h+kWalkPush);
        float* const shove=reinterpret_cast<float*>(h+kDamageShove);
        push[0]*=keep;push[2]*=keep;shove[0]*=keep;shove[2]*=keep;
    }
    bail.vy=vel[1];
    Catch(bail,h,ms);   // guide with the parachute's clamped velocity actually sent to the next physics step
}

// The parachute's canopy (the user, 2026-10-05: the parachute "only slows the fall, no model"): from the parachute's
// opening (past the top, bail.open) to its end, one object over the player, CHUTE lines when it is made and gone (and
// why). The object is a FarEventObject (docs/re/player-jet-re.md §8; tools/make_chute.py EDF6VC_CHUTE.SGO, the stock
// far-off plant's SGO with pylib/chute_model.py's dome and lines as its model, preloaded at the mission's start when the
// file is there: PreloadPlayerJets), made, moved and deleted as far_object.h says (the plain InitParamBase, its class
// checked by its vtable, the neutral team, nothing collides with it); deleted when the parachute ends, or forgotten at a
// mission's start (the mission's objects go with it). Upright, kChuteUp over the player's feet (the model's origin: pylib/chute_model.py
// CANOPY_UP), its front along the drift (the last one held while the drift is under kChuteTurnSpeed).
constexpr unsigned kFarEventVtable=farobj::kVtable,kFarEventUpdate=farobj::kUpdate;
constexpr std::size_t kVtableUpdate=5;
constexpr float kChuteUp=4.0f,kChuteTurnSpeed=0.5f;
const unsigned char kFarEventUpdateSig[]={0x40,0x53,0x48,0x83,0xEC,0x70,0x48,0x8B,0xD9,0xE8};
const wchar_t* const kChuteSgo=L"app:/object/edf6vc_chute.sgo";
const wchar_t* const kChuteFile=L"EDF6VC_CHUTE.SGO";
bool chuteOk=false,chutePreloaded=false;


// Its matrix: upright, kChuteUp over the feet at `p`, its front along the drift `v` (held when slow).
void ChutePose(Chute& chute,const float* p,const float* v,float* matrix) noexcept {
    float f[3]={v[0],0.0f,v[2]};
    if(Len(f)>=kChuteTurnSpeed && Normalize(f)){chute.face[0]=f[0];chute.face[1]=f[2];}
    const float x=chute.face[0],z=chute.face[1];
    const float pose[16]={z,0,-x,0, 0,1,0,0, x,0,z,0, p[0],p[1]+kChuteUp,p[2],1};
    std::memcpy(matrix,pose,sizeof(pose));
}

void ChuteMake(Bailout& bail,const unsigned char* h) noexcept {
    auto& chute=bail.canopy;
    chute.tried=true;
    if(!chuteOk || !chutePreloaded || !jet::PlayerSpawnReady() || !At<void*>(image,kObjectMgrAt)) {
        Log("CHUTE not made: %s",!chuteOk ? "FarEventObject profile mismatch" : !chutePreloaded ? "EDF6VC_CHUTE.SGO not preloaded (not installed?)" :
            "no object manager");
        return;
    }
    float f[3]={bail.heading[0],0.0f,bail.heading[2]};
    if(!Normalize(f)){f[0]=0.0f;f[2]=1.0f;}
    chute.face[0]=f[0];chute.face[1]=f[2];
    const float* p=reinterpret_cast<const float*>(h+kPosition);
    alignas(16) float matrix[16];
    ChutePose(chute,p,reinterpret_cast<const float*>(h+kHumanVel),matrix);
    farobj::Made why=farobj::Made::none;
    chute.ref=farobj::Make(kChuteSgo,matrix,&why);
    if(why==farobj::Made::faulted){chutePreloaded=false;Log("CHUTE not made: the game faulted building it: off this mission");return;}
    if(!chute.ref){Log("CHUTE not made: %s",farobj::MadeText(why));return;}
    Log("CHUTE made: %p over the player at (%.0f,%.0f,%.0f), team %d",chute.ref.obj,p[0],p[1],p[2],
        At<std::int32_t>(chute.ref.obj,kTeam));
}

void ChuteFree(Chute& chute,const char* why) noexcept {
    ObjRef ref=chute.ref.Ref();
    if(!objref::ExistsHeld(ref) || !farobj::Drop(ref))Log("CHUTE %p: already gone",chute.ref.obj);
    chute.ref.Reset();
    Log("CHUTE gone: %s",why ? why : "the ejection ended");
}

// A frame (after EjectTick): the canopy made at the parachute's opening, kept over the player while it is open,
// deleted once it is not.
void ChuteTick(Bailout& bail) noexcept {
    auto& chute=bail.canopy;
    const bool open=bail.state==Eject::chute && bail.open;
    if(!open) {
        if(chute.ref)ChuteFree(chute,bail.state==Eject::none ? bail.why : "a new ejection");
        if(bail.state!=Eject::chute)chute.tried=false;
        return;
    }
    const unsigned char* const h=bail.owner.Current();
    if(!h){BailEnd(bail,"pilot unavailable");if(chute.ref)ChuteFree(chute,bail.why);return;}
    if(!chute.ref) {
        if(!chute.tried)ChuteMake(bail,h);
        return;
    }
    if(!objref::ExistsHeld(chute.ref.Ref()) || !farobj::Live(chute.ref)){chute.ref=ObjRef{};Log("CHUTE gone: deleted by the game");return;}
    alignas(16) float matrix[16];
    __try { ChutePose(chute,reinterpret_cast<const float*>(h+kPosition),reinterpret_cast<const float*>(h+kHumanVel),matrix); }
    __except(EXCEPTION_EXECUTE_HANDLER){ChuteFree(chute,"the game faulted reading the player");return;}
    if(!farobj::Move(chute.ref,matrix))ChuteFree(chute,"the game faulted moving it");
}

// A mission's start: the last mission's canopy went with its objects.
void ChuteForget() noexcept {
    for(auto& bail:bailouts)bail=Bailout{};
}

// The player out of the jet: got out, or the jet destroyed under them (the user, 2026-10-05: "a shot-down one should
// eject too, high enough"). In the air over kEjectFrom (`clear`: now, or the last frame's for a jet gone) they are
// thrown up and come down under the parachute (EjectTick). `alive`: the jet still there to write back to.
void Leave(PJet& j,unsigned char* v,float clear,bool alive,const char* how) noexcept {
    // ...save a Dreadnought fighter's pilot put aboard their ship (its fighter held at its own bay's mouth by the hangar
    // putting them out onto the bridge: dreadnought.cpp DreadnoughtTakesBack, dreadnought_deck.h): no parachute. Anywhere
    // else, near or over it too, they eject.
    const bool home=alive && !v[kDead] && DreadnoughtTakesBack(v);
    Bailout* const eject=!home && j.phase==Phase::air && (clear==kNoGround || clear>kEjectFrom) ?
        EjectStart(j,v,alive) : nullptr;
    ReleaseControls(j,alive);
    Log("PJET v=%p left: %s (%s, %.0f m/s, %.0f m over the ground)%s",v,how,kPhaseNames[static_cast<int>(j.phase)],Len(j.vel),
        clear==kNoGround ? -1.0f : clear,eject ? ": ejected" : "");
    Left(j,v,clear,alive,eject);   // any of the plugin's other aircraft: parked, caught or handed back (playerjet_board.inc)
}

// Whether a local player sits in a seat of `v` other than `seat` (seatswitch.cpp moves them between the gunship's seats).
bool AboardElsewhere(unsigned char* v,unsigned seat,const LocalRider& who) noexcept {
    const unsigned count=SeatCount(v);
    for(unsigned i=0;i<count;++i)if(i!=seat && who.Matches(LocalSeat(SeatAt(v,i))) && who.Current())return true;
    return false;
}

// The player moved from the stick to another seat of the aircraft (seatswitch.cpp: the gunship's gun): not out of it, so
// no ejection and no catch; the flight given up as Leave gives it up, its NPC pilot flying on (HandBack: one seated by
// the stock RideAi when the gunner's EnsurePilot has not already).
void Moved(PJet& j,unsigned char* v) noexcept {
    ReleaseControls(j,true);
    Log("PJET v=%p the player moved to another seat (%s, %.0f m/s): no ejection",v,kPhaseNames[static_cast<int>(j.phase)],Len(j.vel));
    if(j.board)HandBack(j,v,"the player moved to another seat");
}

void Report(PJet& j,const unsigned char* v,const Stick& s,const float* pos,float clear,bool water,ULONGLONG ms) noexcept {
    if(!Cfg().debug || ms-j.logAt<kLogMs)return;
    j.logAt=ms;
    const float speed=Len(j.vel);
    Log("PJET v=%p %s %.0f m/s climb %.1f thr %.2f g %.2f%s pos=(%.0f,%.0f,%.0f) clear %.0f%s hp %.0f in(turn %.2f pitch %.2f "
        "roll %.2f) seat(LX %.2f LY %.2f RX %.2f RY %.2f asc %.2f)",v,kPhaseNames[static_cast<int>(j.phase)],speed,j.vel[1],j.throttle,
        j.load,j.stall ? " STALL" : "",pos[0],pos[1],pos[2],clear,water ? " (water)" : "",At<float>(v,kHp),s.turn,s.pitch,s.roll,
        s.lx,s.ly,s.rx,s.ry,s.ascend);
}

// How it moved since last frame (see GameStep): `measured`, and the game time the frame stepped.
float Measure(PJet& j,const float* pos,ULONGLONG ms) noexcept {
    const ULONGLONG since=j.lastMs ? ms-j.lastMs : 0;
    j.lastMs=ms;
    const float dt=GameStep(since);
    j.fresh=j.havePrev && since>0;
    if(j.fresh)for(int i=0;i<3;++i)j.measured[i]=(pos[i]-j.prev[i])/dt;
    std::memcpy(j.prev,pos,12);j.havePrev=true;
    return dt;
}

// The catch's jet with no one aboard (see kCatchAfterMs): the player jet's own flight (Air) with the mouse aim's
// steering at the target (where its door is on the player), the throttle full until kCatchHoming, then 0.7: a pass at
// them at its own speed, the player captured into its seat as it goes by (Catch), round again if it misses. Never under
// kCatchFloor over the ground. The flight all the way, its terrain, stall and crash with it: never a frame without one,
// and never a velocity it did not fly to (its first frame goes on from the velocity its NPC flight had, jet.cpp's entry).
void AutoFly(PJet& j,unsigned char* v,const float* pos,float dt,ULONGLONG ms,CatchFlight& catchFlight) noexcept {
    if(!CrewedPilot(v)){ReleaseControls(j,true);j.autopilot=false;return;}
    if(!j.autopilot) {
        j.autopilot=true;j.driven=false;j.phase=Phase::air;j.hasUp=false;
        // An NPC's aircraft: the velocity its flight gave it (a player jet the player just left keeps the one it flew).
        if(const jet::Jet* const e=jet::FindJet(v);e && std::isfinite(e->m.vel[0]+e->m.vel[1]+e->m.vel[2]))std::memcpy(j.vel,e->m.vel,12);
        j.throttle=1.0f;j.keys=true;j.mouseFlies=true;
        Log("PJET catch: v=%p on the autopilot at %.0f m/s",v,Len(j.vel));
    }
    bool water=false;
    const float clear=FloorClear(j,v,pos,Clear(pos,&water));
    float to[3]={catchFlight.target[0]-pos[0],catchFlight.target[1]-pos[1],catchFlight.target[2]-pos[2]};
    if(clear!=kNoGround && clear<kCatchFloor && to[1]<0.0f)to[1]=0.0f;   // not into the ground
    const float dist=Len(to);
    // Its pass planned on its tightest turn at its lift now (Air: maxG, less under its corner speed; pjet_catch.h
    // CatchAim: straight on while they are inside that turn, banked turns, no loops). Full throttle
    // only on its way straight at them from beyond kCatchHoming; turning, and its pass, at its corner speed (its
    // tightest turn: at full throttle a fighter ran up to 250 m/s, its turn 1 km across, and never came round).
    const float speed=Len(j.vel),share=j.kind ? std::fmin(1.0f,speed/CornerHere(j)) : 1.0f;
    const float radius=j.kind ? speed*speed/std::fmax(j.kind->maxG*kG*share*share,1.0f) : 0.0f;
    const bool onIt=pjet::CatchAim(j.vel,to,radius,&catchFlight.extending,j.aim);j.hasAim=true;
    if(clear!=kNoGround) {   // its floor: its dive eased off over kCatchEase m of run toward kCatchFloor, under it a climb
        const float run=std::hypot(j.aim[0],j.aim[2]),least=Clamp((kCatchFloor-clear)/kCatchEase,-pjet::kCatchSlope,pjet::kCatchSlope);
        if(run>1e-4f && j.aim[1]/run<least){j.aim[1]=least*run;Normalize(j.aim);}
    }
    // Turning, and its pass, the lever that holds its corner speed at the g it pulls (aero.h HoldLever: its airframe's
    // drag there, induced included). The lever that held it level at 1 g (2026-11-30, the first cut of the real
    // airframes) was near idle for a fighter: in the turn its induced drag bled it to half its corner speed, a third of
    // the lift there, and the F-16 left 500 m past its pilot was still coming round after 45 s.
    float corner=0.7f;
    if(j.kind && j.kind->air) {
        auto air=*j.kind->air;
        if(j.flightSolver.clean>0)air.mass=j.flightSolver.clean;
        corner=aero::HoldLever(air,CornerHere(j),speed,j.load,j.flightSolver.Load(j.burden.mass),j.burden.drag,j.air);
    }
    j.throttle=onIt && dist>kCatchHoming ? 1.0f : corner;
    Stick s{};
    s.keys=true;
    TakeControls(j,v);
    j.clear=clear;j.climb=j.vel[1];
    Air(j,v,s,pos,clear,water,dt,ms);
    j.active=!v[kDead];
    std::memcpy(j.sent,j.vel,12);
    Elevons(j,v,s.pitch,s.roll,dt);
    GearStep(v,true,dt,false);   // the catch's jet flies in with its gear up
    JetFlames(v,j.throttle,j.throttle>0.95f,ms);
}

// The landing gear (gear.cpp PlayerGear): the gear key (keyboard and mouse), or on a pad its XInput buttons (the d-pad down
// by default: the seat's button word has no d-pad) held kGearPadHoldSec, toggles it (plan §3.3 D: L3 is the free look's).
void PilotGear(PJet& j,unsigned char* v,float dt) noexcept {
    bool held=false;
    if(j.keys){held=KeyDown(Cfg().playerJetGearKey);j.gearPadSec=0.0f;}
    else {
        const std::uint16_t mask=static_cast<std::uint16_t>(Cfg().playerJetGearPad);
        std::uint16_t buttons=0;std::uint8_t lt=0,rt=0;
        const bool down=j.pilot.First() && mask && !MapHoldsKeys() && MapPadState(&buttons,&lt,&rt) && (buttons&mask)==mask;
        held=HeldLong(down,dt,&j.gearPadSec,kGearPadHoldSec);
    }
    PlayerGear(v,held,j.keys,j.phase==Phase::air,Len(j.vel),j.clear,j.climb,dt);
}
// Any of the plugin's other aircraft under the player (boarding, a rotor craft's flight, the special stores, the hail).
#include "playerjet_board.inc"
// The gunship's crew: its gunner seat (the player at the gun, an NPC at it under the player at the stick).
#include "playerjet_crew.inc"

void Fly(PJet& j,unsigned char* v,ULONGLONG ms) noexcept {
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    const float dt=Measure(j,pos,ms);
    const bool wet=j.wetFrame && j.wetFrame+1>=GameFrame();   // a water message this frame or the last
    const ObjRef rider=SeatCount(v) ? LocalSeat(SeatAt(v,0)) : ObjRef{};
    if(j.driven && (!j.pilot.Matches(rider) || !j.pilot.Current())) {
        if(AboardElsewhere(v,0,j.pilot))Moved(j,v);
        else Leave(j,v,FloorClear(j,v,pos,GroundClearance(pos)),true,"got out");
    }
    if(!rider) {
        if(auto* rescue=RescueFor(v)){AutoFly(j,v,pos,dt,ms,rescue->flight);return;}
        if(j.hail.phase!=kHailNone && CrewedPilot(v)){HailFly(j,v,pos,dt,ms);return;}
        if(j.autopilot){ReleaseControls(j,true);j.autopilot=false;if(j.board)HandBack(j,v,"the catch is over");}
        if(wet)Crash(j,v,0.0f,0.0f,0.0f,false,ms,nullptr);   // empty and afloat: it breaks up
        return;
    }
    bool water=false;
    const float clear=FloorClear(j,v,pos,Clear(pos,&water));   // every airframe's actual bottom, not its rigid-body centre
    if(!j.driven && !Board(j,v,pos,clear,rider))return;
    Stick s=ReadStick(SeatAt(v,0),j.pilot.First());
    SmoothStick(j,s,dt);
    j.keys=s.keys;
    Stores(j,v,s,pos);
    Sight(j,v,pos,dt);
    Threats(j,v,pos);
    Proximity(j,pos,clear);
    SpecialFrame(j,v,s,pos,ms);
    CrewGunner(j,v,dt,ms);   // the gunship's NPC gunner (playerjet_crew.inc)
    // The heli stays out of it: no rotor lift, no heli stick (docs/re/heli-input-re.md §2a).
    TakeControls(j,v);
    // Held by a Dreadnought's hangar (dreadnought_hangar.inc: at its bay's mouth, thrown off it, brought home): its
    // motion is the hangar's whole (jet.cpp JetHangarHold, body506.cpp JetHeldStep): no flight of its own, no crash test
    // against a motion it did not ask for, nothing mirrored back over the hangar's; its own flight takes over from that
    // motion when let go (PlayerJetLaunched).
    if(const jet::Jet* const e=jet::FindJet(v);e && e->held && e->heldFrame+1>=GameFrame()) {
        std::memcpy(j.vel,e->m.vel,12);std::memcpy(j.sent,e->m.vel,12);
        j.blockedSince=0;j.active=false;
        Report(j,v,s,pos,clear,water,ms);
        return;
    }
    if(j.board && j.board->frame==pjet::Airframe::rotor){HoverStep(j,v,s,pos,clear,water || wet,dt,ms);Report(j,v,s,pos,clear,water,ms);return;}
    EnemyRam(j,v,pos,ms);
    if(v[kDead]){j.active=false;return;}
    Blocked(j,v,pos,ms);
    if(v[kDead]){j.active=false;return;}
    Lever(j,v,s,dt);   // record this frame's command before touchdown decides whether this is a touch-and-go
    // A physics-supported airframe can be held just above the ray's old origin threshold, or rebound with upward
    // velocity. Reconcile that real contact before choosing air/ground motion; a nearby unit is not ground.
    ReconcileGround(j,v,clear,water,wet,ms);
    if(v[kDead]){j.active=false;return;}
    j.clear=clear;j.climb=j.vel[1];
    if(j.phase==Phase::air) {
        // In the water, though the surface probe saw none (off, unknown map): it touched it.
        if(wet && !water)Touch(j,v,Len(j.vel),true,ms);
        else Air(j,v,s,pos,clear,water,dt,ms);
    } else {
        Ground(j,v,s,clear,dt);
        if(water || wet)Crash(j,v,0.0f,Len(j.vel),PastLanding(j,Len(j.vel)),false,ms,nullptr);   // afloat: it breaks up, one crash a kCrashMs
    }
    // Parked too: held still on its contacts (the stock step pulled it level against its gear), as long as the solver's
    // velocity can be read (pjet_handling.h Drives).
    if(Cfg().debug && j.phase==Phase::parked) {
        const float tilt=At<float>(v,kMatrix+9*sizeof(float));
        if(j.parkSamples) {
            j.parkDy=(std::max)(j.parkDy,std::fabs(j.parkY-pos[1]));
            j.parkSpin=(std::max)(j.parkSpin,std::fabs(j.parkTilt-tilt));
        }
        j.parkY=pos[1];j.parkTilt=tilt;
        if(++j.parkSamples==120) {
            Log("PJET park v=%p 120 steps peak delta y=%.5f m pitch-sine=%.6f",v,j.parkDy,j.parkSpin);
            j.parkSamples=0;j.parkDy=j.parkSpin=0.f;
        }
    } else {j.parkSamples=0;j.parkDy=j.parkSpin=0.f;}
    j.active=!v[kDead] && handling::Drives(j.phase==Phase::parked,Body506ReadsSolver());
    std::memcpy(j.sent,j.vel,12);
    MirrorEntry(j,v);
    Elevons(j,v,s.pitch,s.roll,dt);
    PilotGear(j,v,dt);
    Report(j,v,s,pos,clear,water,ms);
    // The exhaust (booster.cpp JetFlames) with the throttle; the lever full forward is the afterburner.
    JetFlames(v,j.throttle,j.throttle>0.95f,ms);
}
}  // namespace

// Anyone's canopy (transport.cpp: the paratroopers; the user, 2026-10-09: "飞机就空降"): the player's parachute's object
// (ChuteMake: EDF6VC_CHUTE.SGO, a FarEventObject on the neutral team, nothing collides with it), made over `feet`, its
// front along `drift` (else +z), moved each frame (its front kept while the drift is slow), deleted when the jump ends.
namespace {
void CanopyPose(const float* feet,float x,float z,float* m) noexcept {
    const float pose[16]={z,0,-x,0, 0,1,0,0, x,0,z,0, feet[0],feet[1]+kChuteUp,feet[2],1};
    std::memcpy(m,pose,sizeof(pose));
}
}  // namespace
ObjRef ChuteCanopyMake(const float* feet,const float* drift) noexcept {
    if(!feet || !chuteOk || !chutePreloaded || !jet::PlayerSpawnReady() || !At<void*>(image,kObjectMgrAt))return {};
    float f[3]={drift ? drift[0] : 0.0f,0.0f,drift ? drift[2] : 1.0f};
    if(!Normalize(f)){f[0]=0.0f;f[2]=1.0f;}
    alignas(16) float m[16];CanopyPose(feet,f[0],f[2],m);
    farobj::Made why=farobj::Made::none;
    const ObjRef r=farobj::Make(kChuteSgo,m,&why);
    if(why==farobj::Made::faulted){chutePreloaded=false;Log("CHUTE (a paratrooper's) not made: the game faulted: off this mission");}
    return r;
}
bool ChuteCanopyMove(const ObjRef& canopy,const float* feet,const float* drift) noexcept {
    __try {
        if(!feet || !farobj::Live(canopy))return false;
        auto* o=static_cast<unsigned char*>(const_cast<void*>(canopy.obj));
        const float* was=reinterpret_cast<const float*>(o+kMatrix);
        float f[3]={was[8],0.0f,was[10]};
        if(drift){const float d[3]={drift[0],0.0f,drift[2]};if(Len(d)>=kChuteTurnSpeed){f[0]=d[0];f[2]=d[2];}}
        if(!Normalize(f)){f[0]=0.0f;f[2]=1.0f;}
        alignas(16) float m[16];CanopyPose(feet,f[0],f[2],m);
        std::memcpy(o+kMatrix,m,sizeof(m));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void ChuteCanopyFree(const ObjRef& canopy) noexcept {
    ObjRef c=canopy;
    farobj::Drop(c);
}

// The rope (EDF6VC_ROPE.SGO, pylib/chute_model.py rope(): its top at the object's origin, hanging down its -y), upright
// at `top`. Preloaded with the canopy (PreloadPlayerJets), when installed.
const wchar_t* const kRopeSgo=L"app:/object/edf6vc_rope.sgo";
const wchar_t* const kRopeFile=L"EDF6VC_ROPE.SGO";
bool ropePreloaded=false;
namespace {
void RopePose(const float* top,float* m) noexcept {
    const float pose[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, top[0],top[1],top[2],1};
    std::memcpy(m,pose,sizeof(pose));
}
}  // namespace
ObjRef RopeMake(const float* top) noexcept {
    if(!top || !chuteOk || !ropePreloaded || !jet::PlayerSpawnReady() || !At<void*>(image,kObjectMgrAt))return {};
    alignas(16) float m[16];RopePose(top,m);
    farobj::Made why=farobj::Made::none;
    const ObjRef r=farobj::Make(kRopeSgo,m,&why);
    if(why==farobj::Made::faulted){ropePreloaded=false;Log("ROPE not made: the game faulted: off this mission");}
    return r;
}
bool RopeMove(const ObjRef& rope,const float* top) noexcept {
    __try {
        if(!top || !farobj::Live(rope))return false;
        alignas(16) float m[16];RopePose(top,m);
        std::memcpy(static_cast<unsigned char*>(const_cast<void*>(rope.obj))+kMatrix,m,sizeof(m));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void RopeFree(const ObjRef& rope) noexcept {
    ObjRef r=rope;
    farobj::Drop(r);
}

// Dynamics and recoil belong to the airframe. PlayerJetAll and the
// boarding catalog govern who may pilot it, never which solver it uses.
// In particular, enemy fighters fly as wings but cannot be boarded.
bool fixedwing::Wing(const unsigned char* v) noexcept {
    const float mark=BodyMark(v);
    if(!(mark>0.f))return false;   // the stock helicopters have zero-mark catalog rows
    if(aircraft::PlayerMark(mark))return true;
    for(const auto& row:jet::kBodies)
        if(row.mark==mark)return jet::KindOf(row.role).flight==jet::FlightModel::wing;
    return false;
}

bool PlayerJetBodyStep(unsigned char* v,float* lin,float* ang) noexcept {
    PJet* j=Find(v);
    // Only what this frame's (or the last one's) flight step sent: a jet the step no longer runs for (the plugin
    // turned off) is the stock body's again.
    if(!Cfg().enabled || !Cfg().playerJet)return false;   // handed back to the stock step
    if(!j || !j->active || !(j->driven || j->autopilot) || v[kDead] || j->frame+1<GameFrame())return false;
    const auto body=At<void*>(v,kBody);
    if(!body)return false;
    JetMotionProps(body);
    // A shield hit as a building's (shield.cpp): its speed across the face gone, and the crash Blocked would give.
    if(const float lost=ShieldBlock(v,j->vel);lost>0.0f && j->phase==Phase::air)
        Crash(*j,v,0.0f,lost,lost,false,GameMs(),nullptr);
#if defined(EDF6VehicleCrew_EXPORTS)
    const bool nearGround=j->clear!=kNoGround && j->clear<kTouch+3.0f;
    if(fixedwing::Wing(v)) {
        const auto imp=fixedwing::Couple(j->flightSolver,v,body,j->burden.mass,j->phase==Phase::air,lin,ang,j->vel,j->omega,nearGround);
        if(j->phase==Phase::air && imp.contact) {
            j->impactPending=true;
            std::memcpy(j->impactNormal,imp.normal,12);
            std::memcpy(j->impactSent,imp.sent,12);
            j->impactClosing=imp.closing;
        }
    } else if(j->phase==Phase::air && Body506ReadsSolver()) {
        const ULONGLONG frame=GameFrame();
        if(j->rotorSentValid && frame-j->rotorSentFrame<=1) {
            const float fall=At<float>(static_cast<unsigned char*>(body),0x68)*(14.7f/60.0f);
            const auto rimp=fixedwing::DetectRotorImpact(j->rotorSent,lin,fall,nearGround,j->vel);
            if(rimp.contact) {
                j->impactPending=true;
                std::memcpy(j->impactNormal,rimp.normal,12);
                std::memcpy(j->impactSent,rimp.sent,12);
                j->impactClosing=rimp.closing;
            }
        }
        std::memcpy(j->rotorSent,j->vel,12);
        j->rotorSentValid=true;
        j->rotorSentFrame=frame;
    } else {
        j->rotorSentValid=false;
    }
#endif
    // On the ground its contacts keep the solver's motion across it and its pitch and roll (`lin` / `ang` come in as the
    // solver left them: body506.cpp PhysicsHook); in the air the flight's is the whole of it.
    if(j->phase!=Phase::air) {
        const float* m=reinterpret_cast<const float*>(v+kMatrix);
        if(Body506ReadsSolver()) {
            handling::GroundContact(m+4,j->vel,j->omega,lin,ang);
            if(j->phase==Phase::parked && j->clear!=kNoGround && j->clear<kTouch && std::fabs(lin[1])<.35f)
                handling::RestingSpin(ang);
        }
        else handling::GroundFallback(m+4,j->vel,j->omega,j->measured,lin,ang);   // rolling only: parked is the stock's
    } else for(int i=0;i<3;++i){lin[i]=j->vel[i];ang[i]=j->omega[i];}
    return true;
}

// The 506's messages to a player jet (body506.cpp): the water's taken whole (the 506 would take it as a heli
// ditching, twice its HP in damage every frame): the plugin's crash model has it (Fly).
bool PlayerJetMessage(unsigned char* v,std::uint32_t msg,void* data,MessageRestore* restore) noexcept {
    (void)data;(void)restore;
    if(msg!=kMsgWater || !Cfg().enabled || !Cfg().playerJet)return false;
    PJet* j=Find(v);
    if(!j || !j->driven)return false;   // parked or not flown by the plugin: the stock ditching stands
    j->wetFrame=GameFrame();
    return true;
}

namespace {
// Disabling or losing the physics path is a handoff, never an in-air exit.
// A mission reset has a different lifetime and must not touch the old scene.
void StopFlight(PJet& j) noexcept {
    const bool live=Live(j);
    if(live && j.board && (j.autopilot || j.hail.phase!=kHailNone || j.keep) && CrewedPilot(j.vehicle))
        jet::ResumeNpc(j.vehicle,j.vel);
    ReleaseControls(j,live);
    ForgetAircraftPayload(j.vehicle);
    j=PJet{};
}
void StopEjections() noexcept {
    for(auto& bail:bailouts) {
        if(!bail.owner.soldier && !bail.canopy.ref && !bail.caught)continue;
        BailEnd(bail,"player flight disabled");
        ChuteTick(bail);
        bail=Bailout{};
    }
    for(auto& gunner:gunners)if(gunner.ref)ForgetGunner(gunner);
}
}  // namespace

void PlayerEjectTick() noexcept {
    const auto& c=Cfg();
    if(c.enabled)FlaresStep();
    if(!flyOk || !c.enabled || !c.playerJet) {
        StopEjections();
        for(auto& j:jets)if(j.vehicle)StopFlight(j);
        return;
    }
    for(auto& j:jets)if(j.vehicle) {
        if(j.board && !c.playerJetAll){StopFlight(j);continue;}
        // The game can delete a wreck before its next input frame.
        if(!objref::Alive(j.ref)) {
            if(j.driven)Leave(j,j.vehicle,j.clear,false,"destroyed");
            j=PJet{};
        } else if(j.driven && !j.pilot.Current())StopFlight(j);
    }
    GunnerTick();
    for(auto& bail:bailouts) {
        EjectTick(bail);
        ChuteTick(bail);
    }
    HailTick();
}

// The catch's SGOs (pjet::kCatchFiles) for this mission: the player jets' whenever installed, the requested twins of the
// plugin's other aircraft only when the player may board those (PlayerJetAll) and the catch is on (PlayerJetCatch):
// ~10 KB of SGO each, their models the NPC bodies' (jet_spawn.cpp PreloadJets has them loaded already).
void PreloadPlayerJets() noexcept {
    const bool twins=Cfg().playerJetAll && Cfg().playerJetCatch;
    char line[256];
    int at=0;
    for(int i=0;i<pjet::kCatchFileCount;++i) {
        const pjet::CatchFile& f=pjet::kCatchFiles[i];
        playerJetPreloaded[i]=false;
        const auto mgr=At<void*>(image,kPreloadMgrAt);
        if((f.player || twins) && preload::Want(preload::Catch(i)) && mgr && jet::PlayerSpawnReady() && jet::ModFileThere(f.file)) {
            __try {
                reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreloadFn)(mgr,f.sgo,2,-1);
                playerJetPreloaded[i]=true;
            } __except(EXCEPTION_EXECUTE_HANDLER){}
        }
        const int n=sprintf_s(line+at,sizeof(line)-at,"%s%s=%d",i ? " " : "",f.name,playerJetPreloaded[i]);
        if(n>0)at+=n;
    }
    chutePreloaded=false;   // the parachute's canopy (ChuteMake), when installed
    if(const auto mgr=At<void*>(image,kPreloadMgrAt);chuteOk && preload::Want(preload::Item::chute) && mgr && jet::PlayerSpawnReady() && jet::ModFileThere(kChuteFile)) {
        __try {
            reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreloadFn)(mgr,kChuteSgo,2,-1);
            chutePreloaded=true;
        } __except(EXCEPTION_EXECUTE_HANDLER){}
    }
    ropePreloaded=false;   // a helicopter's rope (RopeMake: transport.cpp's rope descent), when installed
    if(const auto mgr=At<void*>(image,kPreloadMgrAt);chuteOk && preload::Want(preload::Item::rope) && mgr && jet::PlayerSpawnReady() && jet::ModFileThere(kRopeFile)) {
        __try {
            reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreloadFn)(mgr,kRopeSgo,2,-1);
            ropePreloaded=true;
        } __except(EXCEPTION_EXECUTE_HANDLER){}
    }
    ChuteForget();
    Log("PJET preload for the catch: %s (twins %s); the parachute's canopy=%d, the rope=%d",line,twins ? "on" : "off: PlayerJetAll / PlayerJetCatch",
        chutePreloaded,ropePreloaded);
}

// The guns' rounds for the cockpit's stores line (the stock gauge's gun panels gone, stockgauge.cpp): seat 0's weapons
// that are neither a store nor the fuel tank (pylib/vcobjects.py JETS: guns L / R first), how many, and the fewest rounds
// in one (the pair fires together: the first dry stops the burst's other half).
namespace {
void GunRounds(const unsigned char* v,PlayerJetReadout& r) noexcept {
    r.guns=0;r.gunRounds=0;
    const unsigned char* const seat=SeatAt(const_cast<unsigned char*>(v),0);
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(!n || n>8 || !Readable(holders,n*8))return;
    for(std::uint64_t i=0;i<n;++i) {
        if(!Readable(holders[i],kHolderWeapon+8))continue;
        const unsigned char* const w=At<const unsigned char*>(holders[i],kHolderWeapon);
        if(!Readable(w,kWeaponAmmo+4) || IsStoreWeapon(w) || IsFuelTank(w))continue;
        const std::int32_t ammo=At<std::int32_t>(w,kWeaponAmmo);
        r.gunRounds=r.guns++==0 || ammo<r.gunRounds ? ammo : r.gunRounds;
    }
}
}  // namespace

void PumpAircraftPayloadUi(unsigned char* v) noexcept {
    __try {
        PJet* const j=Find(v);
        if(!flyOk || !Cfg().enabled || !Cfg().playerJet || !j || !j->driven || !j->kind || !j->ref.Is(v) || v[kDead] ||
           SeatCount(v)==0 || !j->pilot.Matches(LocalSeat(SeatAt(v,0))) || !j->pilot.Current() || j->pilot.soldier.obj!=PlayerHuman()) {
            ForgetAircraftPayload(v);return;
        }
        if(MapHoldsKeys()){j->switchHeld=AircraftSwitchHeld(v,false);v[kFireStore]=0;}
        Store st[kMostStores]{};
        const int real=ReadStores(v,st,j->board ? kMostStores-SpecialRoom(*j) : kMostStores);
        const int n=real+SpecialStore(*j,v,st+real);
        if(!n){ForgetAircraftPayload(v);return;}
        if(j->store<0 || j->store>=n)j->store=0;
        ApplyAircraftPayloadChoice(*j,v,st,n);
        j->stores=n;
        for(int i=0;i<n;++i){j->storeName[i]=st[i].spec->name;j->storeRounds[i]=st[i].ammo;j->storeRole[i]=static_cast<int>(st[i].spec->role);}
    } __except(EXCEPTION_EXECUTE_HANDLER) { ForgetAircraftPayload(v); }
}

bool PlayerJetHud(PlayerJetReadout* out) noexcept {
    if(!flyOk || !Cfg().enabled || !Cfg().playerJet)return false;
    const auto* const human=PlayerHuman();
    if(!human)return false;
    for(const auto& j:jets) {
        if(!j.ref || !j.driven || !j.kind || j.pilot.Current()!=human)continue;
        const unsigned char* v=j.vehicle;
        __try {
            if(!j.ref.Is(v) || v[kDead])continue;
            const bool air=j.phase==Phase::air,ground=j.clear!=kNoGround;
            const float* pos=reinterpret_cast<const float*>(v+kPosition);
            PlayerJetReadout r{};
            r.speed=Len(j.vel);r.throttle=j.throttle;r.clear=ground ? j.clear : pos[1];r.climb=j.climb;
            r.hp=At<float>(v,kHp);r.hpMax=At<float>(v,kHpMax);r.load=air ? j.load : 1.0f;
            const Kind* const kind=KindOf(v);
            r.rotate=kind ? kind->rotate : 0.0f;
            r.air=air;r.stall=air && j.stall;r.ground=ground;r.pullUp=air && j.gpws==Gpws::pullUp;r.threat=j.threat;r.flares=j.flares;r.keys=j.keys;r.aiming=air && j.keys && j.hasAim && Cfg().playerJetMouseFlight && j.mouseFlies;
            float path[3]={j.vel[0],j.vel[1],j.vel[2]};
            if(!Normalize(path))std::memcpy(path,j.aim,12);
            for(int i=0;i<3;++i){r.aim[i]=pos[i]+j.aim[i]*kAimMark;r.path[i]=pos[i]+path[i]*kAimMark;}
            r.stores=j.stores;r.store=j.store;r.storeButton=kButtonLB;r.targetButton=kButtonX;
            for(int i=0;i<j.stores && i<kMostStores;++i){r.storeName[i]=j.storeName[i];r.storeRounds[i]=j.storeRounds[i];r.storeRole[i]=j.storeRole[i];}
            r.bomb=j.bomb;r.hasImpact=j.hasImpact;std::memcpy(r.impact,j.impact,12);
            r.lock=j.lock;std::memcpy(r.lockAt,j.lockAt,12);r.lockProgress=j.lockProgress;
            r.sym=j.sym;
            FuelGauge(v,&r.fuel);   // its 506 body's tank, which the stock FUEL gauge showed (stockgauge.cpp)
            GunRounds(v,r);
            r.gpws=air ? j.gpws : Gpws::none;r.impactIn=r.gpws!=Gpws::none ? j.impactIn : -1.0f;
            r.area=air ? j.area : 0;
            const bool rotor=j.board && j.board->frame==pjet::Airframe::rotor;
            r.liftShare=air && !rotor ? j.stallShare : 0.0f;
            if(rotor) {   // the helicopter HUD's (hud.cpp HeliHud)
                HeliFlight& f=r.heli;
                r.rotor=true;r.aiming=false;
                std::memcpy(f.vel,j.vel,12);
                f.speed=std::sqrt(j.vel[0]*j.vel[0]+j.vel[2]*j.vel[2]);f.clear=r.clear;f.ground=ground;f.climb=j.climb;
                f.hp=r.hp;f.hpMax=r.hpMax;f.keys=j.keys;f.landed=!air;
                f.aiming=j.keys && j.hasAim && Cfg().heliMouseAim;f.holding=j.hover.holding;f.hoverMode=j.hoverMode.on;
                f.setSpeed=j.hover.speed;f.top=j.hoverTop;std::memcpy(f.aim,r.aim,12);
                f.power=j.throttle;   // its engine (HoverDone)
                f.gpws=r.gpws;f.impactIn=r.impactIn;
            }
            *out=r;
            return true;
        } __except(EXCEPTION_EXECUTE_HANDLER){continue;}
    }
    return false;
}

bool PlayerJetHailHint(const float* from,float* at,float* distance,bool* coming) noexcept {
    if(!flyOk || !Cfg().enabled || !Cfg().playerJet || !Cfg().playerJetAll || !Cfg().playerJetHailKey)return false;
    __try {
        for(const auto& j:jets)
            if(j.vehicle && j.hail.phase!=kHailNone && Live(j)) {
                const float* p=reinterpret_cast<const float*>(j.vehicle+kPosition);
                std::memcpy(at,p,12);*distance=vec::Dist(p,from);*coming=true;
                return true;
            }
        float d=0.0f;
        const jet::Jet* const e=HailChoice(from,nullptr,&d);
        if(!e)return false;
        std::memcpy(at,e->Vehicle()+kPosition,12);*distance=d;*coming=false;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool PlayerJetBoardingSupported(const void* vehicle) noexcept {
    __try { return BoardingSupported(static_cast<const unsigned char*>(vehicle)); }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool PlayerJetBoardable(const void* vehicle) noexcept {
    __try { return BoardableNow(static_cast<const unsigned char*>(vehicle)); }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool GunshipCrewSeats(const void* vehicle) noexcept {
    if(!flyOk || !Cfg().enabled || !Cfg().playerJet || !Cfg().playerJetAll)return false;
    __try { return GunshipSeats(static_cast<const unsigned char*>(vehicle)); }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

unsigned GunshipBoardSeat() noexcept {
    return Cfg().gunshipBoardGunner!=KeyDown(Cfg().gunshipGunnerKey) ? kGunnerSeat : 0u;
}

bool PlayerGunnerOrder(const void* vehicle,GunnerOrder* out) noexcept {
    if(!Cfg().enabled || !Cfg().playerJet || !Cfg().playerJetAll)return false;
    for(const auto& gunner:gunners) {
        if(gunner.ref.obj!=vehicle || !objref::Alive(gunner.ref) || !gunner.owner.Current() || gunner.frame+1<GameFrame())continue;
        out->centred=gunner.centred;
        std::memcpy(out->at,gunner.centre,12);std::memcpy(out->home,gunner.home,12);
        return true;
    }
    return false;
}

// The camera hook's side of the gunner's view (playerjet_crew.inc GunnerLook). The eye stands out of the airframe along
// the view by the stock camera's own distance from its look-at (a distance the native rig keeps clear of the model), the
// look-at one radius further on: the screen's centre is the rider's direction, the gunship off it.
bool GunshipGunnerCamera(const unsigned char* seat,const float* stockEye,const float* stockLook,float* eye,float* look) noexcept {
    if(!seat || !Cfg().enabled || !Cfg().playerJet || !Cfg().playerJetAll)return false;
    GunnerView view{};
    AcquireSRWLockShared(&gunnerViewLock);
    for(const auto& candidate:gunnerViews)if(candidate.seat==seat){view=candidate;break;}
    ReleaseSRWLockShared(&gunnerViewLock);
    if(!view.seat || view.owner.index<0)return false;
    auto& gunnerRig=gunnerRigs[view.owner.index];
    if(view.frame+2<GameFrame() || !objref::Alive(view.ref) || !view.owner.Current() ||
       !view.owner.Matches(LocalSeat(seat))) {
        gunnerRig=GunnerRig{};return false;
    }
    const float* pos=reinterpret_cast<const float*>(view.vehicle+kMatrix)+12;   // the model's origin, as the stock camera
    if(gunnerRig.seat!=seat) {
        float d[3];
        for(int i=0;i<3;++i)d[i]=stockLook[i]-stockEye[i];
        const float out=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]),up=stockLook[1]-pos[1];
        if(!std::isfinite(out+up) || out<0.5f)return false;
        gunnerRig=GunnerRig{seat,out,up};
    }
    float dir[3];
    tcam::Dir(view.yaw,view.pitch,dir);
    for(int i=0;i<3;++i) {
        const float pivot=pos[i]+(i==1 ? gunnerRig.up : 0.0f);
        eye[i]=pivot+dir[i]*gunnerRig.out;
        look[i]=eye[i]+dir[i]*gunnerRig.out;
        if(!std::isfinite(eye[i]+look[i]))return false;
    }
    return true;
}

bool PlayerGunnerHud(GunnerReadout* out) noexcept {
    if(!Cfg().enabled || !Cfg().playerJet || !Cfg().playerJetAll)return false;
    const auto* const human=PlayerHuman();
    if(!human)return false;
    for(const auto& gunner:gunners) {
        if(!gunner.ref || gunner.frame+1<GameFrame() || gunner.owner.Current()!=human || !objref::Alive(gunner.ref))continue;
        *out=gunner.hud;
        out->zoom=SightZoomNow(gunner.vehicle);
        return true;
    }
    return false;
}

bool jetsound::PlayerState(const unsigned char* v,jetsound::State* out) noexcept {
    if(!flyOk || !Cfg().enabled || !Cfg().playerJet)return false;
    const PJet* const j=Find(v);
    if(!j || j->frame!=GameFrame())return false;
    // A record can survive getting out; its old phase/throttle must not start an empty engine.
    const bool controlled=j->driven || j->autopilot || j->hail.phase!=kHailNone || j->keep;
    if(!controlled)return false;
    *out={false,controlled,j->keep || j->phase==Phase::parked,
          j->board && j->board->frame==pjet::Airframe::rotor,j->throttle,Len(j->vel)};
    return true;
}

bool PlayerJetHolds(const void* vehicle) noexcept {
    if(!flyOk || !Cfg().enabled || !Cfg().playerJet)return false;
    __try { return BodyOf(vehicle)==PluginBody::jet && Held(static_cast<const unsigned char*>(vehicle)); }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void PlayerJetLaunched(unsigned char* v) noexcept {
    __try {
        PJet* const j=Find(v);
        const jet::Jet* const e=jet::FindJet(v);
        if(!j || !e || !std::isfinite(e->m.vel[0]+e->m.vel[1]+e->m.vel[2]))return;
        std::memcpy(j->vel,e->m.vel,12);std::memcpy(j->measured,e->m.vel,12);
        j->phase=Phase::air;j->throttle=1.0f;j->hasUp=false;j->hasAim=false;
        Log("PJET v=%p launched off its deck at %.0f m/s",v,Len(j->vel));
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

bool IsPlayerJet(const void* vehicle) noexcept {
    __try { return BodyOf(vehicle)==PluginBody::playerJet && KindOf(static_cast<const unsigned char*>(vehicle))!=nullptr; }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool PlayerRotorCraft(const void* vehicle) noexcept {
    __try {
        const pjet::Boardable* row=vehicle ? BoardRowOf(static_cast<const unsigned char*>(vehicle)) : nullptr;
        return row && row->frame==pjet::Airframe::rotor;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool PlayerJetMarkTarget(const unsigned char* human,const void** object,float* at) noexcept {
    *object=nullptr;
    if(!Cfg().enabled || !Cfg().playerJet || !human)return false;
    __try {
        for(const PJet& j:jets) {
            if(!j.driven || !j.vehicle || !Live(j) || j.pilot.Current()!=human || SeatCount(j.vehicle)==0)continue;
            const unsigned char* seat=SeatAt(j.vehicle,0);
            if(SeatRider(seat)!=Rider::player || At<const unsigned char*>(seat,kSeatRider)!=human)continue;
            if(j.lock==2 && j.lockWeapon){*object=WeaponLockObject(j.lockWeapon);std::memcpy(at,j.lockAt,12);}
            return true;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){*object=nullptr;}
    return false;
}

bool PlayerJetCraft(const void* vehicle) noexcept {
    __try { return vehicle && KindOf(static_cast<const unsigned char*>(vehicle))!=nullptr; }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool PlayerJetOwnSight(const void* vehicle) noexcept {
    // KindOf, not IsPlayerJet: the plugin's other aircraft the player boards fly this path too (playerjet_kinds.h).
    if(!flyOk || !Cfg().enabled || !Cfg().playerJet || !Cfg().playerJetGunSight)return false;
    __try {
        const auto* v=static_cast<const unsigned char*>(vehicle);
        return KindOf(v)!=nullptr && FlightFor(v);
    }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// The catch jet's frame turned away before its autopilot (debug, once a reason): its catch jet fell like a stone and
// no autopilot line came (2026-10-05 12:56).
void CatchWhy(const unsigned char* v,int why) noexcept {
    static const void* saidFor=nullptr;
    static int said=-1;
    if(!RescueFor(v) || (v==saidFor && why==said))return;
    saidFor=v;said=why;
    static const char* const kWhy[]={"no kind (mark %.0f, body %d)","dead","no table entry","to its flight"};
    char text[96];
    std::snprintf(text,sizeof(text),kWhy[why],BodyMark(v),static_cast<int>(BodyOf(v)));
    Log("PJET catch jet %p frame: %s",v,text);
}

void PlayerJetFrame(unsigned char* v) noexcept {
    if(!v)return;
    if(!Cfg().enabled || !Cfg().playerJet || !FlightFor(v)) {
        if(auto* old=Find(v))StopFlight(*old);
        return;
    }
    if(v[kDead] || SeatCount(v)==0 || SeatRider(SeatAt(v,0))!=Rider::player ||
       At<const void*>(SeatAt(v,0),kSeatRider)!=PlayerHuman())ForgetAircraftPayload(v);
    GunnerFrame(v);   // the gunship's gunner seat (playerjet_crew.inc): before Held, which taking the gun may end
    // An NPC aircraft is the player's only while they fly it, it comes down for them, catches them or waits for them
    // (Held); its entry let go of once it is not (playerjet_board.inc).
    if(BodyOf(v)==PluginBody::jet && !Held(v)){Forget(v);return;}
    const Kind* kind=KindOf(v);
    if(!kind){CatchWhy(v,0);return;}
    if(v[kDead]) {   // destroyed with the player in it: out they go (Leave)
        if(PJet* j=Find(v);j && j->driven)Leave(*j,v,j->clear,true,"destroyed");
        CatchWhy(v,1);
        return;
    }
    const ULONGLONG ms=GameMs();
    PJet* j=Find(v);
    if(!j && (j=Make(v,kind))!=nullptr)j->board=BoardRowOf(v);
    if(!j){CatchWhy(v,2);return;}
    CatchWhy(v,3);
    if(!j->bodyFixed){FixBodyPart506(v,"PJET");j->bodyFixed=true;}   // looked up once: logged when missing
    j->frame=GameFrame();
    Fly(*j,v,ms);
}

bool InstallPlayerJets() noexcept {
    flyOk=Body506Ok() || aircraft::FlightReady();
    if(!jet::PlayerSpawnReady())jet::CheckPlayerSpawn();
    if(!jet::SpawnReady())InstallJetProps(); // no NPC installer, still check player speed limits
    Log("HOOK player aircraft dedicated=%d legacy=%d preload=%d",aircraft::FlightReady(),Body506Ok(),jet::PlayerSpawnReady());
    if(!flyOk)Log("PJET: no aircraft dynamics available: player jets off");
    chuteOk=Matches(kFarEventUpdate,kFarEventUpdateSig,sizeof(kFarEventUpdateSig)) &&
            Readable(image+kFarEventVtable,(kVtableUpdate+1)*8) &&
            At<const void*>(image+kFarEventVtable,kVtableUpdate*8)==image+kFarEventUpdate;
    Log("HOOK player jets fly=%d water=%d die=%d bodyPart=%d chute=%d",flyOk,Body506MessageOk(),Die506Ok(),BodyPartOk(),chuteOk);
    for(int i=0;i<pjet::kBoardableCount && Cfg().debug;++i) {   // what each of the plugin's aircraft flies like under the player
        const Kind& k=kBoardKinds[i];
        Log("PJET boardable %s (%s%s%s): minAir %.0f rotate %.0f cruise %.0f top %.0f m/s, thrust %.1f, %.1f g, roll %.2f, land %.0f, ram %.0f m, "
            "ceiling %.0f m (the sky's top %.0f)",
            k.name,pjet::kBoardable[i].frame==pjet::Airframe::rotor ? "rotor" : "wing",k.air ? " as " : "",k.air ? k.air->type : "",k.minAir,
            k.rotate,k.cruise,k.top,k.thrust,k.maxG,k.roll,k.landMax,k.ram,k.air ? aero::Ceiling(*k.air) : -1.0f,FlyerTop());
    }
    return flyOk;
}

// A new mission (mission.cpp MissionStart): the last mission's jets are gone with it.
void ResetPlayerJets() noexcept {
    ForgetAircraftPayload();
    for(auto& j:jets)j=PJet{};
    for(auto& gunner:gunners)ForgetGunner(gunner);
    ChuteForget();
}
}  // namespace crew
