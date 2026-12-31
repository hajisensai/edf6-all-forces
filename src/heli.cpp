// Helicopter pilot. EDF.dll has no helicopter flight AI (docs/re/heli-input-re.md): a heli with the
// stock NPC rider in seat 0 just sits there. So for every heli with an NPC pilot (crewed by this plugin
// or spawned with one by the mission), after the
// stock input (slot 55) has filled the input block, we overwrite it:
//   veh+0x1540 lateral  (+ = along heading row 0)     veh+0x1548 forward (+ = along heading row 2)
//   veh+0x1544 throttle (target rotor speed, 0..1)    veh+0x154C 1.0     veh+0x1550 yaw rate
//   byte veh+0x2020 both gatlings, byte veh+0x2021 missile (506 and 409; 410 fires per gunner seat)
// Slot 57 (physics + weapons) consumes them the same frame.
//
// Flight: every mode yields a wanted horizontal velocity, and the stick tracks it (Stick): the orbit
// round a standing player and the escort of a moving one are pure velocity tracking (they never stop,
// so they never brake); landing, holding and the attack station arrive at a point as fast as the heli
// can still stop there (Arrive). The stick works on the heading rows, so its signs are right by
// construction. Altitude = climb-rate loop on the rotor speed (the lift, which lags the throttle by
// seconds) with a throttle loop under it that drives the rotor there. The world sign of yaw was
// not provable statically, so it is learned online from how the heading actually turns.
// When the player stands still for heliLandMs it lands next to them and stays down while they are
// close, so they can walk up and bump the NPC pilot.
// With the player aboard (in a gunner seat) it does not follow: it attacks the enemies around itself.
// Attack: strafing runs (see Engage). It fires only when the 3D nose line is within the fire cone of
// the target's lead point and that is within the guns' reach (the 506 gatling's rounds die at 160 m);
// the 409's turret gun also fires on its own up close (see Loadout). Per type: the 506 (Eros, Heron)
// strafes; the 409 (Nereid) makes rocket runs and circles the target for its turret in between; the 410
// (Brute), whose guns are in its doors, circles the target and its door guns aim and fire (DoorGuns).
// Speed: see Tune.
// Called helis (HeliCalled: the Air Raider's call weapons, airstrike.cpp): a guard heli circles its call's
// marker (its post) Cfg().heliGuardRadius out, Cfg().heliHeight over it (GuardOrbit), and fights what comes
// within heliRange of it, never following nor landing; a follow heli flies like any NPC heli. Its weapons are not refilled: with every round fired,
// its fuel (HeliCalled's fuelSec) gone or below kLeaveHp of its HP it flies off away from the player
// (StartLeave), fighting no more, and is deleted (HeliReap) out of their sight (ArrivalAircraftGone) or kLeaveMaxMs after.
// What differs per type (reach, gun range, attack, circle, turret, how it fires) is one row of kHeliTypes.
// Per heli the module keeps a Heli, keyed by its ObjRef (a new object at an old address is a new heli),
// dropped at a new mission (ResetHelis, with the player's track and the rescue) and reused only once its heli
// has not been flown for kStaleMs: a full table takes on no new heli rather than drop a live one.
#include "edf/input_source.h"
#include "edf/step_objects.h"
#include "origin_shift.h"
#include "soldier_factory.h"
#include "step_fresh.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "plugin_body.h"
#include "aircraft_class.h"
#include "dreadnought.h"
#include "heli.h"
#include "insect_effects.h"
#include "combined_arms.h"
#include "continuous_laser.h"
#include "jet.h"
#include "map.h"
#include "missile.h"
#include "netprobe.h"
#include "sazabi.h"
#include "seats.h"
#include "subcarrier.h"
#include "vhud.h"
#include "mapbounds.h"
#include "payload.h"
#include "damagestats.h"
#include "mapcmd.h"
#include "scopereticle.h"
#include "map_floor.h"
#include "streamworld.h"
#include "body506.h"
#include "heliaim.h"
#include "heli_wt.h"
#include "airbound.h"
#include "rotor_clear.h"
#include "layout.h"
#include "memory.h"
#include "scene_object.h"
#include "online_authority.h"
#include "support_aircraft.h"
#include "npcai.h"
#include "npc_gunner_aim.h"
#include "roundaim.h"
#include "edf/weapon.h"
#include "warn.h"
#include "retired_loadout.h"
#include "support_aircraft.h"
#include "support_call.h"
#include "support_net.h"
#include "hudtext.h"
#include "rescue_logic.h"
#include "sortie_plan.h"
#include "helipad.h"
#include "log_once.h"
#include "profile_sigs.h"
#include "firstperson.h"
#include "gun_shake.h"
#include "gpufx/gpufx.h"
#include "aircraft_obstacle_logic.h"
#include "patches.h"
#include "scope_spread.h"
#include "edf/enemy_points.h"
#include "plugin_work_probe.h"
#include "edf/world_tables.h"
#include "npc_logic.h"
#include "support_arrival.h"
#include "support_arrival_logic.h"
#include "fp_view.h"
#include "heli_logic.h"
#include "store_burden.h"
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <vector>

namespace crew {
namespace {
// Input block, heading basis, contact byte, rotor speed
constexpr std::size_t kInLateral=0x1540,kInThrottle=0x1544,kInForward=0x1548,kInW=0x154C,kInYaw=0x1550;
constexpr std::size_t kFireGun=0x2020,kFireMissile=0x2021;
constexpr std::size_t kHeadRight=0x15C0,kHeadForward=0x15E0,kContact=0x1580,kRotor=0x1BF8;
constexpr unsigned char kContactGround=2;
// Lock-target registry and team relations: common/edf/world_tables.h (shared with EDF6AutoTurret).
constexpr std::size_t kNodeTarget=enemypoints::kNodeTarget;
constexpr std::size_t kTargetObject=enemypoints::kTargetObject,kTargetAim=enemypoints::kTargetAim;
constexpr std::size_t kTargetValid=enemypoints::kTargetValid;
constexpr std::int32_t kMaxTeam=enemypoints::kMaxTeam;
constexpr float kPi=3.14159265f;
constexpr std::size_t kLiftPerRotor=0x1610,kLiftMass=0x161C;
burden::HeliFlight FlightNow(const unsigned char* v) noexcept;
constexpr float kBoardRange=25.0f;   // a landed heli stays down while the player is this close
constexpr float kLandDistance=20.0f; // it lands this far from a player standing still
constexpr float kRotorGain=4.0f;     // throttle per unit the rotor is off the wanted rotor
// The flight controller's gains (once ini HeliMoveGain / HeliBrakeGain / HeliClimbGain / HeliHoverLearn: tuned
// against the logs, not settings to play with): stick per metre off a goal it arrives at (Arrive's settle),
// stick per m/s off the wanted velocity, rotor speed per m/s of climb-rate error, and how fast the rotor speed
// that holds height is learned.
constexpr float kMoveGain=0.04f,kBrakeGain=0.12f,kClimbGain=0.08f,kHoverLearn=0.03f;
constexpr aim::RotorGains kRotorGains{kClimbGain,kHoverLearn,kRotorGain};   // the throttle's (heliaim.h StockThrottle)
// Take-off: no horizontal stick on the ground and for kLiftOffMs after leaving it, so it climbs straight
// up. (With full forward stick before the rotor spun up, a heli slid along the ground into a tank and both
// blew up.)
constexpr ULONGLONG kLiftOffMs=1500;
// The 506 gatling's rounds live 40 frames at 4 m/frame (V_506HELI_GATLING01_*.SGO): 160 m. The 409 and
// 410 guns reach 480 m and 720 m, so for those heliRange is the limit.
constexpr float kGun506Range=150.0f;
constexpr float kBulletSpeed=240.0f; // m/s: a gun's round speed when its weapon cannot be read
// Speed. Slot 57 drives the horizontal velocity towards k * stick along the heading rows, and the nose
// pitches with the forward stick: the logs (14:33-14:45, VEH positions 5 s apart at fwd=1.00) show
// pitch = -35 deg * stick (lagging ~3 s) and the speed creeping up to 16-17 m/s over ~30 s, so
// kTopSpeed is the speed of full stick. Back stick from 15 m/s stops it at 1.5-2 m/s^2; kStopDecel
// leaves margin for the ~1.5 s (kStopLag) it travels before the nose comes up and the brake bites.
constexpr float kTopSpeed=17.0f;
constexpr float kStopDecel=1.2f,kStopLag=1.5f;
// Tune: slot 57 reads the flight params every frame (docs/re/aircraft-re.md): per frame the horizontal
// velocity goes v = d*(1-b)*v + b*k*stick, so full stick tops out at b*k/(1-d*(1-b)) and gets there with a
// time constant of 1/(1-d*(1-b)) frames (the 506: 18.5 m/s, 12.8 s, so ~1.3 m/s^2 at most: too slow to
// circle anything). With heliSpeed above that, b and k are rewritten for heliSpeed m/s with a
// heliAgility-second time constant, and the brake it plans with scales the same way (kStopShare of
// top/agility: 1.06 m/s^2 for the stock 506, close to the measured kStopDecel). The yaw rate limit is
// raised to heliYawRate where lower, and its smoothing to kTunedYawSmooth.
constexpr std::size_t kDamp=0x1614,kSpeedGain=0x162C,kBlend=0x1630,kMaxYaw=0x1634,kYawSmooth=0x1638;
// The vertical damping (heli_movement [0][2]), the tilt smoothing (vehicle_setup[1][6]) and the rotor's up / down rates
// (heli_roter [1] / [2], R+4 / R+8 of the rotor at +0x1BC8: 0x656744 / 0x656770), its idle (R+0xC, 0x651EE1):
// docs/re/aircraft-re.md §1.
constexpr std::size_t kVertDamp=0x1618,kTiltSmooth=0x1644,kRotorUp=0x1BCC,kRotorDown=0x1BD0,kRotorIdle=0x1BD4;
constexpr float kTunedYawSmooth=0.005f,kStopShare=0.8f;
// Attack: strafing runs. The guns are fixed along the nose, the nose dips 35 deg * forward stick, and
// steady forward stick s flies the heli at kTopSpeed * s, so the dip and the speed are one control. Hovering
// above the target and dipping just as far as it lies below (the old overwatch) crept along at a few m/s and
// swung the whole airframe after every ant: in the 15:28 round the nose missed by 27-85 deg (median) and
// six bursts were fired. A run keeps the heli heliFireHeight above the target and flies at it at full
// speed; from kRunAim out it aims (the stick holds the dip onto the lead point) and coasts in on its
// momentum, the dip and so the stick growing as it closes. Once the dip passes kMaxDip it breaks off past
// the target, extends kExtend metres out on a slant (kExtendTurn), turns back, and runs in again.
constexpr float kMaxTilt=0.61f;      // rad: nose dip at full forward stick (35 deg in the logs)
constexpr float kPitchGain=1.0f;     // extra dip asked per rad the nose lags the wanted dip (halves the ~3 s lag)
constexpr float kMaxDip=0.52f;       // rad (30 deg): the deepest dip it aims with; deeper, it breaks off
constexpr float kRunAim=160.0f;      // m: it aims from this close in (or the gun range, if less)
constexpr float kExtend=140.0f;      // m: after the break it flies on until this far from the target
constexpr float kExtendTurn=0.7f;    // rad: the extension slants this far off the way it broke
constexpr ULONGLONG kExtendMs=12000; // it turns back in after this long at most
constexpr float kRunStack=5.0f,kRunWing=3.0f;   // m: run height per flight and per wing
constexpr float kAimOff=0.6f;        // rad (35 deg): it aims only with the nose this near the target's bearing
// Engaged, the map must not be in the way (rays, see Avoid). Aiming, the forward stick holds the nose dip,
// so it cannot brake for a wall: a wall within kAimWall along the nose makes it break off instead, and like
// a target hidden behind terrain or a building (the line to it hits the map more than kLosSlack short),
// lifts its run kLosClimb m/s until it sees over (at most kLosMax), easing back down at kLosSink once
// clear. It does not fire at the wall.
constexpr float kAimWall=25.0f,kLosSlack=3.0f,kLosClimb=4.0f,kLosSink=1.5f,kLosMax=40.0f;
// Contact: veh+0x1580 bit 1 is set by any contact whose normal points up, not only the ground: a heli
// sitting on another one has it too, and slot 57 then ignores its tilt, yaw and horizontal input (see
// docs/re/heli-input-re.md 2a). In the 15:44 round a 506 and a 409 running in on one target at heights 3 m
// apart met at 30 m and hung there together for 45 s. So the runs stack like the formation (kGroupStep
// per flight, kWingLift per wing), targets are shared out (kShareTarget), and a heli in contact more than
// kGroundContact above the ground (a ray) is perched on another body: the higher of the two climbs
// kUnstick metres, the lower one sinks.
constexpr float kWingLift=4.0f,kGroundContact=4.0f,kUnstick=12.0f,kShareTarget=40.0f;
constexpr float kSidestep=6.0f;      // m/s around the target while its burst would pass the player
constexpr float kHitRadius=3.0f;     // m: the cone widens up close so a miss of this much at the target still fires
constexpr float kMissileCone=10.0f;  // deg: the missile homes (LockonType 1), so a rough aim is enough
// The weapons (seat 0's holders, see Loadout). A gun's lead uses its round speed and drop, read from the
// weapon (+0x894 m/frame, gravity factor +0x8E0 of kGravity). The 409's rockets fly straight (no
// LockonType) and accelerate: kRocketStart m/frame plus kRocketAccel per frame (V409 rocket SGO), so
// their lead takes the flight frames of that; they fire only kRocketCone off and within kRocketRange.
// The 409's gun sits in a turret that turns onto enemies within ~kTurretReach by itself (pitch 0..-90:
// below only), so there it fires when the barrel, wherever the nose is, points at the lead point. (It
// fired whenever a target was below in reach, and the turret cannot turn everywhere: 2026-10-03 it
// fired with the target 70-140 degrees off the nose, into the air.)
// (The weapon's offsets, the seat's holders and the vehicle's HP: layout.h.)
constexpr float kGravity=14.7f;      // m/s^2 (measured, autoturret re-notes)
constexpr float kRocketStart=0.5f,kRocketAccel=0.03f,kRocketCone=3.0f,kRocketRange=250.0f;
constexpr float kTurretReach=70.0f;
// No weapon of the helis reloads (ReloadTime -1), so like the AI's ground vehicles (whose _ai weapons do)
// an emptied one is refilled to what it held when first seen, kReloadGunMs / kReloadAltMs after it ran
// dry. Short of that the guns fire kBurstMs bursts with kBurstRest between.
constexpr ULONGLONG kReloadGunMs=8000,kReloadAltMs=15000,kBurstMs=2000,kBurstRest=1000;
constexpr float kMissileMin=50.0f;   // m: no missile closer than this
// The store: an unguided weapon on the missile byte (holder 2, docs/re/heli-input-re.md 2b) of a nose-gun heli that strafes:
// the N9 Eros Blaze's, Vulture ZA's and ZAM's twin napalm gun (V_506HELI_NAPALM01: a NapalmBullet01 at 3 m/frame,
// AmmoGravityFactor 1, FireAccuracy 0.2 rad, bursts of 6) and the Eros No. 6's napalm drop pod (V_506HELI_UNDER_NAPALM01:
// 0.1 m/frame along FireVector (0,-1,0), AmmoGravityFactor 2, AmmoOwnerMove 1). Until 2026-10-06 it was fired as if it
// were the homing missile: the nose within kMissileCone (10 deg) of the gun's lead (the gatling's 240 m/s straight line,
// no drop) anywhere from kMissileMin to HeliRange. The napalm falls 28 m over 350 m and the cone is 61 m wide there; the
// pod fell under the heli with the target 50-350 m ahead (the user, 2026-10-06: "npc直升机的烧夷弹好像射的非常不准").
// Now its own round is flown (roundaim.h, the bullet core's per-frame step): the nose is aimed so its muzzle's arc meets
// the target where it will be (a pod has no aim: it falls), and the store fires only while the arc from the muzzle as it
// points now passes within what the weapon's own scatter misses by anyway (roundaim::Worth, at least kHitRadius or its
// blast), its scatter at most kStoreSpread there (the napalm gun: 120 m), and not within kStoreClear of the player.
// The weapon's fields: FireVector (weapon+0x350, a float4 the SGO reader writes at 0x68CCFA only when the list is not
// empty: H; fire reads it at 0x691943, its frame there not traced: M, taken in the vehicle's frame, which a level heli
// does not tell apart from the world's) and AmmoExplosion (weapon+0x8B0, written at 0x68D82F: M).
constexpr std::uint64_t kStoreHolder=2;
constexpr std::size_t kWeaponFireVector=0x350,kWeaponExplosion=0x8B0;
constexpr float kStoreSpread=12.0f,kStoreClear=15.0f;
constexpr float kKeepTarget=30.0f;   // m: the current target counts this much nearer (less switching)
// The 410 circles its target (kGunshipRadius) and its door guns pick their own: the target is only the
// circle's centre, so it keeps it unless another is kCircleKeep nearer, and the turn (kTurnCost) does not
// count, as its heading goes round with the circle. With both, its velocity swinging round the circle
// re-ranked the enemies every second or two (2026-10-03: 8 targets in 20 s), each new centre 100 m and
// more off, and it swung its yaw and stick full left and right.
constexpr float kCircleKeep=150.0f;
// Target after target: the one it just broke off from counts kPassed farther for kPassedMs, and every
// target kTurnCost farther per rad its bearing is off the way the heli flies, so after a pass it takes the
// next one ahead. During the extension, a new target within kAhead of the way it flies and far enough out
// to aim at ends the extension at once (the 15:49 round: it flew out and round to come back to one ant).
constexpr float kPassed=200.0f,kTurnCost=50.0f,kAhead=0.87f;
constexpr ULONGLONG kPassedMs=6000;
// (kShareTarget: a target counts this much farther per other heli already on it)
constexpr float kTooClose=1000.0f;   // m: a target too close below to aim at counts this much farther
// Formation: the helis fly in flights of one type each (see FlightOf), so a flight shares one top speed
// and turn. A flight is a V, WingGap metres per place; flights escort kGroupGap apart and hover
// kGroupStep apart in height. All flown helis keep their reaches (Span) plus kClearAir apart, pushed by
// kSeparationGain m/s per metre of overlap (more than the pull onto a slot, so it wins).
// Reach: how far rotor, nose and tail go round the rotor shaft (the MDB bones' extents): the 410's rotor
// is 20 m across and its tail 13.6 m back; the 506's and 409's about 9 m. At 25 m apart (the old gap)
// the 410s' rotors overlapped and the others had 7 m between them (the 17:25 runs: pairs 9-16 m apart).
constexpr float kReach410=14.0f,kReachOther=9.0f,kClearAir=20.0f,kSeparationGain=0.8f;
constexpr float kGroupGap=110.0f,kGroupStep=10.0f;
// With no enemy: while the player travels (see kRoamSpan) the helis escort in a V on their flank,
// kEscortAhead metres forward: the player's velocity plus kSlotGain m/s per metre off the slot (at most
// kSlotCatch). Otherwise (standing, or moving about a small area) they fly an ellipse round where the
// player has been the last kTrackMs, heliFollow metres outside it, at kOrbitSpeed (more on a larger
// one): tangent speed plus kRadialGain m/s per metre off the ellipse; wingmen hold their share of it
// from the leader by speeding up or slowing down kPhaseGain of kOrbitSpeed per rad behind or ahead.
// A standing player's ellipse is a circle heliFollow out.
constexpr ULONGLONG kMovingMs=2000;
// The player's track: a sample every kTrackStepMs over the last kTrackMs (game clock). They travel once
// it spans more than kRoamSpan along its long axis and the net move is kRoamStraight of that span (one
// way, not back and forth); they stop travelling under kRoamKeep of either, or kMovingMs after their
// last step. moveDir is their net move over the last kDirMs.
constexpr ULONGLONG kTrackMs=10000,kTrackStepMs=250,kDirMs=3000;
constexpr int kTrackSize=static_cast<int>(kTrackMs/kTrackStepMs)+1;
constexpr float kRoamSpan=70.0f,kRoamStraight=0.7f,kRoamKeep=0.7f,kEllipseSpeedMax=2.5f;
constexpr float kEscortAhead=15.0f,kSlotGain=0.33f;   // the slot is caught at most at the heli's top speed
constexpr float kOrbitSpeed=10.0f,kRadialGain=0.3f,kPhaseGain=1.0f,kPhaseMax=0.5f;
constexpr float kFaceSpeed=3.0f;     // m/s: slower than this it faces the player instead of the way it flies
// Yaw input per rad/s of turn rate. Full yaw turns about 45-70 deg/s and the turn lags the input by about
// 0.8 s (the logs: 0.6 overshot by 38 deg), so it has to start easing off about 36 deg early.
// On a moving target the damping alone holds the nose rate/1.5 rad behind it (8 deg for an ant crossing
// 100 m out at 10 m/s, the 14:42 runs' |off| of 5-15 deg), so the target's bearing rate is fed forward:
// damping acts on the rate relative to it, plus kYawFeed input per rad/s of it.
constexpr float kYawDamp=1.2f,kYawFeed=1.1f;
// The 409 (Nereid): rocket runs, and after each break (or while its rockets are spent) kTurretCircleMs
// circling the target kTurretRadius out and kTurretHeight above at kTurretSpeed, where its turret gun
// (below only, kTurretReach) has it; then it extends and runs in again.
constexpr float kTurretRadius=40.0f,kTurretHeight=20.0f,kTurretSpeed=8.0f;
constexpr ULONGLONG kTurretCircleMs=10000;
// The 410 (Brute) has no forward gun, only the two door guns: it circles the target kGunshipRadius out
// and kGunshipHeight above at kGunshipSpeed, nose along its path, so the gun on the inside of the turn
// bears (a pylon turn). Its guns reach 720 m (V_410HELI_GATLING01: 6 m/frame for 120 frames).
constexpr float kGunshipRadius=90.0f,kGunshipHeight=40.0f,kGunshipSpeed=10.0f;

// The helicopter types, one row per vtable (IsHelicopter: a vtable in this table; crew.cpp kClasses crews the
// same layout.h vtables): its reach (see kReach410), its forward guns' reach (0: heliRange), how it attacks (the
// 506 strafes, the 409 makes rocket runs and circles for its turret, the 410 circles for its door guns), the
// circle it flies round a target, how far below it its turret gun fires on its own (0: no turret), and how it
// fires (the nose bytes veh+0x2020/0x2021, or the 410's door gun blocks), and its rotor's radius (rotor_clear.h: the
// walls it keeps its blades off).
// Rotor radii: the 506's disc 4.76 m (docs/re/player-jet-re.md, its ragdoll); the 410's 20 m across (kReach410); the 409's
// is not measured, taken a little over the 506's.
constexpr float kRotor506=4.8f,kRotor409=5.0f,kRotor410=10.0f;
// Its clean mass (store_burden.h kHeliMass*: what its stores weigh it against, HeliMass).
constexpr float kMass506=burden::kHeliMass506,kMass409=burden::kHeliMass409,kMass410=burden::kHeliMass410;
enum class Attack { strafe, rocketRun, gunship };
enum class Guns { nose, doors };
struct HeliType {
    unsigned vtable; const char* name;
    float reach,gunRange;
    Attack attack;
    float circleRadius,circleHeight,circleSpeed,turretReach;
    Guns guns;
    float rotor;
    float mass;
};
const HeliType kHeliTypes[]={
    {kVt506,"506",kReachOther,kGun506Range,Attack::strafe,0.0f,0.0f,0.0f,0.0f,Guns::nose,kRotor506,kMass506},
    {kVt409,"409",kReachOther,0.0f,Attack::rocketRun,kTurretRadius,kTurretHeight,kTurretSpeed,kTurretReach,Guns::nose,kRotor409,kMass409},
    {kVt410,"410",kReach410,0.0f,Attack::gunship,kGunshipRadius,kGunshipHeight,kGunshipSpeed,0.0f,Guns::doors,kRotor410,kMass410},
    {kVtHeliBase,"base",kReachOther,0.0f,Attack::strafe,0.0f,0.0f,0.0f,0.0f,Guns::nose,kRotor506,kMass506},
};
const HeliType* TypeOf(const void* vehicle) noexcept {
    if(!Readable(vehicle,8))return nullptr;
    const auto vtable=At<const unsigned char*>(vehicle,0);
    for(const auto& t:kHeliTypes)if(vtable==image+t.vtable) {
        // The separate wing table never matches. Old 7201/7202 aircraft
        // still use the 506 table and need the same rotor exclusion.
        if(t.vtable==kVt506 && aircraft::Dedicated(vehicle))return nullptr;
        return &t;
    }
    return nullptr;
}

// Keep the legacy 506 layout available to fuel, weapon and network
// readers. A marked hull has a different controller, including a custom
// hovering carrier whose pilot belongs to the jet registry.
const HeliType* PilotTypeOf(const void* vehicle) noexcept {
    const auto* t=TypeOf(vehicle);
    return t && t->vtable==kVt506 && BodyOf(vehicle)!=PluginBody::none ? nullptr : t;
}

// Two references to one object (both taken from it while it lived).
bool Same(const ObjRef& a,const ObjRef& b) noexcept { return a.obj==b.obj && a.ctrl==b.ctrl; }

using sigs::Signature;
using sigs::kHeliSignatures;   // profile_sigs.h
bool profileOk=false;
bool deleteOk=false;   // HeliReap may delete with the game's Delete (CheckHeliProfile)

// Obstacle avoidance casts rays at the map: terrain and buildings, never units (docs/re/raycast-re.md).
// EDF.dll's wrapper of the Havok ray cast takes the world wrapper *(image+kHavokGlobal)+0x10, the ray
// (filter 0x16: layer 22, the game's map layer) and a stack collector: count at +0x0C, point at +0x30,
// fraction of the segment at +0x50, flags at +0x9C. Layer 22 also meets other bodies (the 15:06 round:
// each heli's roof probe hit its wingman, and the pair climbed each other to 90 m), so like the game's
// own internal_GetGroundPosition it uses that function's collector, whose addHit (kGroundAdd) keeps only
// hits with flags & 2 and lets the ray go on past the rest. kHitVtbl, the plain nearest-hit collector,
// only feeds the log (what the filter skipped).
constexpr std::size_t kHavokGlobal=0x20B2958,kCastRay=0x11A7EE0,kHitVtbl=0x1768B78,kHitReset=0xFDF00;
constexpr std::size_t kHitSlot0=0x978880,kHitAdd=0xD93980,kGroundVtbl=0x179CBE8,kGroundAdd=0x208850;
const Signature kRaySignatures[]={
    {kCastRay,{0x40,0x53,0x56,0x57,0x48,0x81,0xEC,0xA0,0x00,0x00,0x00,0x48,0x8B,0x05,0x66,0x71},16},
    {kHitReset,{0x33,0xD2,0xB8,0xFF,0xFF,0x00,0x00,0x89,0x51,0x0C,0x0F,0x28,0x05,0x1F,0x4B,0xE8},16},
    {kHitAdd,{0xF3,0x0F,0x10,0x4A,0x20,0x0F,0x10,0x41,0x10,0x0F,0xC6,0xC9,0x00,0x0F,0x2E,0xC1},16},
    // test byte [rdx+0x6C],2; jne kHitAdd; ret
    {kGroundAdd,{0xF6,0x42,0x6C,0x02,0x0F,0x85,0x26,0xB1,0xB8,0x00,0xC3},11},
};
bool rayOk=false;
struct alignas(16) RayInput { float from[4],to[4]; std::uint32_t filter,unk24; std::uint64_t pad; };
static_assert(sizeof(RayInput)==0x30,"EdfRayInput");
struct alignas(16) RayHits { unsigned char raw[0xA0]; };

// The ground and object collectors use the same result layout.
inline float ReadRayHit(const RayHits& col,const float* a,const float* b,float* hit,std::uint32_t* flags,
                        float* normal,std::uint32_t* body) noexcept {
    if(*reinterpret_cast<const std::int32_t*>(col.raw+0x0C)==0)return -1.0f;
    const float f=*reinterpret_cast<const float*>(col.raw+0x50);
    if(!std::isfinite(f) || f<0.0f || f>1.0f)return -1.0f;
    if(hit)std::memcpy(hit,col.raw+0x30,12);
    if(flags)std::memcpy(flags,col.raw+0x9C,4);
    if(normal)std::memcpy(normal,col.raw+0x40,12);
    if(body)std::memcpy(body,col.raw+0x78,4);
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    return f*std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
}

// Metres along a->b to the nearest terrain/building, or -1 with none (or no physics world). `hit`
// receives the point. `any`: the nearest hit of any kind instead (log only); `flags` gets its flags.
// `filter`: the ray's collision filter (its layer; kMapLayer the game's map ray).
constexpr std::uint32_t kMapLayer=0x16;
constexpr std::uint32_t kObjectLayer=0x0B;   // the bullets' object layer (ObjectRay)
// `normal`: the hit's normal (collector +0x40; whose side it faces: map_floor.h Learn). `body`: the hit body's id
// (collector +0x78, docs/re/raycast-re.md §2.2).
constexpr std::size_t kWorldVtbl=0x18BC9C0,kWorldGetBody=0xDAB170,kBodyMotionType=0x11B19AD;
constexpr std::size_t kWorldBodies=0x18,kWorldBodyCount=0x20,kBodySize=0xB0,kBodyId=0x50,kBodyFlags=0x54;
constexpr std::size_t kWorldGetProp=0xDAB360,kPropLookup=0xE3E770,kFilterWrapperRva=0x20B2970;
const Signature kBodySignatures[]={
    // mov eax,edx; and eax,0xFFFFFF; imul rax,rax,0xB0; add rax,[rcx+0x18] (ret)
    {kWorldGetBody,{0x8B,0xC2,0x25,0xFF,0xFF,0xFF,0x00,0x48,0x69,0xC0,0xB0,0x00,0x00,0x00,0x48,0x03},16},
    {kWorldGetBody+16,{0x41,0x18,0xC3},3},
    // 0x11B1960 (a body's motion type): mov ecx,[rax+0x54]; test cl,1; je +4; xor eax,eax (static: 0)
    {kBodyMotionType,{0x8B,0x48,0x54,0xF6,0xC1,0x01,0x74,0x04,0x33,0xC0},10},
};
const unsigned char kWorldGetPropHead[]={
    0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x8B,0xDA,0x66,0x44,0x89,0x44,0x24,0x40,
    0x4C,0x8D,0x44,0x24,0x30,0x48,0xC7,0x44,0x24,0x30,0x00,0x00,0x00,0x00,0x48,0x8D,0x54,0x24,0x40,
    0x48,0x81,0xC1,0xB8,0x00,0x00,0x00,0x81,0xE3,0xFF,0xFF,0xFF,0x00,0x49,0x8B,0xF9,
    0xE8,0xD6,0x33,0x09,0x00,0x4C,0x8B,0x08,0x4D,0x85,0xC9,0x74,0x4A,0x41,0x39,0x59,0x18,
};
bool bodyOk=false;
bool hullPropOk=false;

// Cached Havok world pointers for the current stepobj period on the game thread, eliminating repeated
// Readable(g, 0x70) and Readable(holder+0x20, 0x24) checks across CastRay / BodySlot / BodyBoxOfId.
struct HavokGlobalCache { unsigned char* g=nullptr; unsigned char* world=nullptr; };
stepobj::PerPeriod<HavokGlobalCache> havokCache{};
HavokGlobalCache HavokNow() noexcept {
    return stepobj::Once(havokCache,[&]() noexcept -> HavokGlobalCache {
        HavokGlobalCache out{};
        const auto g=At<unsigned char*>(image,kHavokGlobal);
        if(!g || !Readable(g,0x70))return out;
        const auto holder=At<unsigned char*>(g,0x68);
        if(!holder)return out;
        out.g=g;
        if(bodyOk && Readable(holder+0x20,kWorldBodyCount+4) &&
           At<const unsigned char*>(holder+0x20,0)==image+kWorldVtbl)
            out.world=holder+0x20;
        return out;
    });
}

float CastRay(const float* a,const float* b,float* hit=nullptr,bool any=false,std::uint32_t* flags=nullptr,
              std::uint32_t filter=kMapLayer,float* normal=nullptr,std::uint32_t* body=nullptr) noexcept {
    if(!rayOk)return -1.0f;
    const HavokGlobalCache hc=HavokNow();
    if(!hc.g)return -1.0f;
    const RayInput in{{a[0],a[1],a[2],1.0f},{b[0],b[1],b[2],1.0f},filter,0,0};
    RayHits col{};
    *reinterpret_cast<const void**>(col.raw)=image+(any ? kHitVtbl : kGroundVtbl);
    reinterpret_cast<void(*)(void*)>(image+kHitReset)(&col);
    reinterpret_cast<void(*)(void*,void*,const RayInput*)>(image+kCastRay)(hc.g+0x10,&col,&in);
    return ReadRayHit(col,a,b,hit,flags,normal,body);
}

// A slot is only an address calculation. The ID at +0x50 also has
// generation bits (0xDAC200 compares the entire word).
const unsigned char* BodySlot(std::uint32_t index) noexcept {
    if(!bodyOk || index>=0xFFFFFFu)return nullptr;
    const HavokGlobalCache hc=HavokNow();
    if(!hc.world)return nullptr;
    const auto bodies=At<const unsigned char*>(hc.world,kWorldBodies);
    if(index>=At<std::uint32_t>(hc.world,kWorldBodyCount) || !bodies)return nullptr;
    const unsigned char* b=bodies+static_cast<std::size_t>(index)*kBodySize;
    return Readable(b,kBodySize) && (At<std::uint32_t>(b,kBodyFlags)&3u) ? b : nullptr;
}
// Never promote a saved hit to the object currently occupying its slot.
const unsigned char* FindBody(std::uint32_t id) noexcept {
    const auto b=BodySlot(id&0xFFFFFFu);
    return b && At<std::uint32_t>(b,kBodyId)==id ? b : nullptr;
}
mapfloor::Body BodyKind(std::uint32_t id) noexcept {
    const unsigned char* const b=FindBody(id);
    return b ? mapfloor::BodyOf(At<std::uint32_t>(b,kBodyFlags)) : mapfloor::Body::unknown;
}

// Water (docs/re/water-re.md): not map geometry (a layer-22 ray over the sea finds the seabed) but trigger
// bodies on layer 25 that the map load makes, one per water area, kept in MoveAreaManager's std::list at
// mgr+0x30 (mgr = *(image+kMoveAreas)-8; a node: +0 next, +0x10 the area; the area's body id at
// *(area+0x58)+0xF0). Each frame the game finds a soldier's water surface with a vertical ray cast against
// that one body (kCastRayBodies: wrapper, collector, ray with filter 0, body ids, count); the plugin asks
// the same way. kWaterSignatures: that function's entry and the manager getter 0x11BD90 (mov rax,[rip ->
// kMoveAreas]; test; jz; add rax,-8).
constexpr std::size_t kMoveAreas=0x20B2998,kCastRayBodies=0x11A7480;
const Signature kWaterSignatures[]={
    {kCastRayBodies,{0x4C,0x89,0x4C,0x24,0x20,0x4C,0x89,0x44,0x24,0x18,0x48,0x89,0x54,0x24,0x10,0x48},16},
    {0x11BD90,{0x48,0x8B,0x05,0x01,0x6C,0xF9,0x01,0x48,0x85,0xC0,0x74,0x05,0x48,0x83,0xC0,0xF8},16},
};
bool waterOk=false;

// One play's rays settle the unverified parts (the list's layout at run time, the surface heights): each different
// answer is logged once a mission (ResetHelis clears the table). Compared only with the answer before, as it was until
// 2026-10-12, a heli over a shore (its probe flipping water/land/water) wrote a line per flip: 26 363 of the 31 723
// lines of the testers' report #11, the rest pushed out of the 12 MB the installer sends back (log_once.h).
SeenOnce<32> seaSeen;
void LogSea(Sea sea,std::size_t areas,float y) noexcept {
    const auto half=static_cast<std::int32_t>(std::lround(sea==Sea::water ? y*2.0f : 0.0f));   // 0.5 m steps
    const std::uint64_t key=(static_cast<std::uint64_t>(sea)<<56)|(static_cast<std::uint64_t>(areas&0xFFFF)<<32)|
                            static_cast<std::uint32_t>(half);
    switch(seaSeen.Check(key)) {
    case SeenOnce<32>::Verdict::seen:return;
    case SeenOnce<32>::Verdict::full:Log("WATER: %zu different answers this mission, further ones not logged",seaSeen.Count());return;
    case SeenOnce<32>::Verdict::fresh:break;
    }
    if(sea==Sea::water)Log("WATER sea: %zu water area(s) on the map, surface y=%.1f",areas,y);
    else Log("WATER %s: %zu water area(s) on the map",sea==Sea::land ? "no water here" : "unknown",areas);
}

struct SeaAreaCache {
    std::uint64_t period=0;
    unsigned char* havokGlobal=nullptr;
    std::uint32_t ids[256]{};
    std::uint64_t count=0;
    bool valid=false;
    void Refresh() noexcept {
        valid=false;count=0;havokGlobal=nullptr;
        __try {
            const auto g=At<unsigned char*>(image,kHavokGlobal);
            const auto top=At<unsigned char*>(image,kMoveAreas);
            if(!Readable(g,0x70) || !At<const void*>(g,0x68) || !top)return;
            const auto mgr=top-8;
            if(!Readable(mgr+0x30,0x10))return;
            const auto head=At<unsigned char*>(mgr,0x30);
            const auto total=At<std::uint64_t>(mgr,0x38);
            if(!Readable(head,8) || total>256)return;
            std::uint64_t n=0,kept=0;
            for(auto node=At<unsigned char*>(head,0);node!=head && n<total;node=At<unsigned char*>(node,0),++n) {
                if(!Readable(node,0x18))return;
                const auto area=At<unsigned char*>(node,0x10);
                if(!Readable(area,0x60))continue;
                const auto holder=At<unsigned char*>(area,0x58);
                if(!Readable(holder,0xF4))continue;
                ids[kept++]=At<std::uint32_t>(holder,0xF0);
            }
            if(n!=total)return;
            havokGlobal=g;count=kept;valid=true;
            if(count==0)LogSea(Sea::land,0,0.0f);
        } __except(EXCEPTION_EXECUTE_HANDLER){valid=false;count=0;havokGlobal=nullptr;}
    }
};
SeaAreaCache seaAreaCache{};

Sea SeaProbe(float x,float z,float* surface) noexcept {
    if(!rayOk || !waterOk)return Sea::unknown;
    if(const std::uint64_t p=stepobj::Period()) {
        if(seaAreaCache.period!=p){seaAreaCache.period=p;seaAreaCache.Refresh();}
        if(!seaAreaCache.valid)return Sea::unknown;
        if(seaAreaCache.count==0)return Sea::land;
        __try {
            bool found=false;float best=0.0f;
            const RayInput in{{x,4000.0f,z,1.0f},{x,-4000.0f,z,1.0f},0,0,0};
            for(std::uint64_t i=0;i<seaAreaCache.count;++i) {
                RayHits col{};
                *reinterpret_cast<const void**>(col.raw)=image+kHitVtbl;
                reinterpret_cast<void(*)(void*)>(image+kHitReset)(&col);
                reinterpret_cast<void(*)(void*,void*,const RayInput*,const std::uint32_t*,int)>(image+kCastRayBodies)(
                    seaAreaCache.havokGlobal+0x10,&col,&in,&seaAreaCache.ids[i],1);
                if(*reinterpret_cast<const std::int32_t*>(col.raw+0x0C)==0)continue;
                const float y=*reinterpret_cast<const float*>(col.raw+0x34);
                if(!std::isfinite(y))continue;
                if(!found || y>best)best=y;
                found=true;
            }
            const Sea sea=found ? Sea::water : Sea::land;
            LogSea(sea,static_cast<std::size_t>(seaAreaCache.count),best);
            if(found && surface)*surface=best;
            return sea;
        } __except(EXCEPTION_EXECUTE_HANDLER){return Sea::unknown;}
    }
    __try {
        const auto g=At<unsigned char*>(image,kHavokGlobal);
        const auto top=At<unsigned char*>(image,kMoveAreas);
        if(!Readable(g,0x70) || !At<const void*>(g,0x68) || !top)return Sea::unknown;
        const auto mgr=top-8;
        if(!Readable(mgr+0x30,0x10))return Sea::unknown;
        const auto head=At<unsigned char*>(mgr,0x30);
        const auto count=At<std::uint64_t>(mgr,0x38);
        if(!Readable(head,8) || count>256)return Sea::unknown;
        bool found=false;float best=0.0f;
        std::uint64_t n=0;
        for(auto node=At<unsigned char*>(head,0);node!=head && n<count;node=At<unsigned char*>(node,0),++n) {
            if(!Readable(node,0x18))return Sea::unknown;
            const auto area=At<unsigned char*>(node,0x10);
            if(!Readable(area,0x60))continue;
            const auto holder=At<unsigned char*>(area,0x58);
            if(!Readable(holder,0xF4))continue;
            const std::uint32_t id=At<std::uint32_t>(holder,0xF0);
            const RayInput in{{x,4000.0f,z,1.0f},{x,-4000.0f,z,1.0f},0,0,0};
            RayHits col{};
            *reinterpret_cast<const void**>(col.raw)=image+kHitVtbl;
            reinterpret_cast<void(*)(void*)>(image+kHitReset)(&col);
            reinterpret_cast<void(*)(void*,void*,const RayInput*,const std::uint32_t*,int)>(image+kCastRayBodies)(g+0x10,&col,&in,&id,1);
            if(*reinterpret_cast<const std::int32_t*>(col.raw+0x0C)==0)continue;
            const float y=*reinterpret_cast<const float*>(col.raw+0x34);
            if(!std::isfinite(y))continue;
            if(!found || y>best)best=y;
            found=true;
        }
        if(n!=count)return Sea::unknown;
        const Sea sea=found ? Sea::water : Sea::land;
        LogSea(sea,static_cast<std::size_t>(count),best);
        if(found && surface)*surface=best;
        return sea;
    } __except(EXCEPTION_EXECUTE_HANDLER){return Sea::unknown;}
}

// One 410 door gun as DoorGun drives it (see there). Its weapon is known by its address and its holder's control
// block (identity only: never read through again); `ammo` is what DoorGun read through the trigger in frame
// `ammoFrame`.
struct Door {
    const unsigned char* weapon;
    const void* weaponCtrl;
    std::int32_t ammo;
    ULONGLONG ammoFrame;
    ObjRef target;
    float tgtPrev[3],tgtVel[3];
    float sign[2],axisPrev[2],barrelPrev[2];   // learned axis-vs-geometric sign per axis, and last frame's
    bool prevValid;
    float k[2],in[2];     // learned rad per frame per unit input, and the input given last frame
    ULONGLONG stuckAt[2];
    bool firing;
    std::int32_t full;
    ULONGLONG emptyAt,loggedAt;
};

struct Heli {
    ObjRef ref;
    const HeliType* type; // what its flight is made of
    ULONGLONG crewedAt,seen,loggedAt,missileAt,targetAt,groundAt;
    ULONGLONG seenFrame;  // the game frame it was last flown in (HeliReap deletes only a heli flown just now)
    float prev[3],vel[3];
    float hover;          // learned rotor speed that holds height
    float prevHeading,yawRate;
    int yawSign;    // +1: a positive yaw input increases atan2(fwd.x, fwd.z)
    bool started;
    ObjRef target;
    float hold[3];        // where it holds when it has nobody to follow
    float pos[3];         // last position, for the other helis' formation and separation
    bool extend;          // engaged: broke off a run, flying out to turn back in (see Engage)
    ULONGLONG extendAt;   // when it broke off
    float extendTo[3];    // where it extends to
    struct Arm { unsigned char* weapon; std::int32_t full; ULONGLONG emptyAt; } arms[4];   // weapon: identity only
    ULONGLONG burstAt,restUntil;   // the gun's current burst began / it rests until
    std::int32_t storeAmmo;        // the store's rounds last frame, and when a burst of it last left (see kStoreHolder)
    ULONGLONG storeShotAt;
    ObjRef passed;        // the target it last broke off from (see kPassedMs)
    ULONGLONG passedUntil;
    bool firing;
    float losLift;        // metres its engaged hover is raised to see over the map (see kAimWall)
    ObjRef tracked;       // the target tgtPrev/tgtVel belong to
    float tgtPrev[3],tgtVel[3];
    ULONGLONG playerAt;   // the player fix pVel was last updated from
    ULONGLONG enemyAt;    // game ms: an enemy was last within heliRange of whom it follows
    float pPrev[3],pVel[3];
    float top,stopDecel;  // m/s at full stick, and the braking it plans with (see Tune)
    bool edgeOut;         // past its soft edge (SoftEdge): logged once each way
    bool tuned;           // Fly writes params (k, b, max yaw, yaw smoothing) every frame
    float params[4];
    float stock[4];       // ...and the heli's own (Tune read them): put back when its NPC stops flying it (Restore)
    bool applied;         // params are on the heli now
    ULONGLONG circleUntil;// 409: circling for its turret until then (see kTurretCircleMs)
    Door doors[2];        // 410: left, right
    bool medic;           // its door guns heal (Medic): it aims at hurt friends, never at enemies
    // Its mission phase (heli_logic.h: follow / guard / ferry / leaving / gone, its duty under a ferry, its own duty before
    // the first map command): written only through Enter (heliphase::Transition). A called heli (HeliCalled, `called`): its
    // post (a guard's), when its sortie ends (game ms), leaving since leftAt (heliphase leaving), deleted from another
    // object's update once gone (HeliReap).
    heliphase::State mission;
    bool called;
    float post[3];
    ULONGLONG leaveAt,leftAt;
    // A guard heli's orbit (GuardOrbit): the centre it flies round (eased toward where it should be), whether
    // it orbits now (for the log of each change), and its last orbit log.
    float orbitCentre[3];
    bool orbitSet,orbiting,sector;
    ULONGLONG orbitLogAt;
    // A map command (HeliCommand, mapcmd.cpp) is the same post as a call's: guard / post / hold written as HeliCalled
    // writes them; what they were before the first command kept here to put back on its release.
    Command cmd;
    bool cmdMoving;
    bool high;            // ALTITUDE high (HeliCommand): it holds HeliHeightOf over its post / the player, kHeliHighShare up
    float ownPost[3],ownHold[3];   // its post and hold before the first command (its duty then: mission.own)
    // A map focus order's target (HeliCommand: the enemy the player marked): engaged before any other, wherever it is,
    // its post and order kept; let go once it is no longer among its targets (PickTarget) or another order comes.
    ObjRef focus;
    // A ferry (HeliFerry, transport.cpp: carrying a squad; heliphase ferry / ferryLand): to ferryAt, HeliHeight over it
    // (hold), and landing down on it (Mode::land there, staying down); it follows nobody and engages nothing meanwhile.
    // `grounded`: last frame's.
    bool grounded;
    float ferryAt[3];
    // A squad's transport (HeliKeep, transport.cpp): it stays theirs until WITHDRAW; out of fuel or ammo (its door guns
    // are the squad's to fire) it does not leave on its own, only badly damaged.
    bool keep;
    // A sortie (HeliSortie, docs/plans/plan-2026-10-25-strikes.md §1.2; SortieFly): its pass at the mark (sortieLine through it),
    // begun at sortieAt, at whom its missiles went (seen by holder 2's rounds, sortieMissileLeft last frame; struck: each
    // another), the circle counted (sortieLap, turning sortieTurn); this frame's nose point (sortieFace).
    SortiePass sortie;
    sortie::Line sortieLine;
    sortie::Lap sortieLap;
    ULONGLONG sortieAt;
    int sortieMissileLeft,sortieTurn,struckCount;
    ObjRef struck[8];
    bool sortieFace;
    float sortieFaceAt[3];
};
Heli helis[16]{};

// The mission phase's reads (heli_logic.h): what the six bools guard / ferry / ferryLand / leaving / reap / ownGuard said.
bool Guard(const Heli& h) noexcept { return heliphase::Guard(h.mission); }
bool Ferrying(const Heli& h) noexcept { return heliphase::Ferrying(h.mission); }
bool FerryLands(const Heli& h) noexcept { return heliphase::FerryLands(h.mission); }
bool Leaving(const Heli& h) noexcept { return heliphase::Leaving(h.mission); }
bool Gone(const Heli& h) noexcept { return heliphase::Gone(h.mission); }
// ...and its one write: the transition, or false (refused, the phase as it was).
bool Enter(Heli& h,heliphase::Event e) noexcept {
    const heliphase::Phase was=h.mission.phase;
    if(!heliphase::Transition(h.mission,e))return false;
    if(h.mission.phase!=was && Cfg().debug)
        Log("HELI v=%p phase %s -> %s",h.ref.obj,heliphase::Name(was),heliphase::Name(h.mission.phase));
    return true;
}
constexpr float kFerryLandNear=80.0f;   // m (level) from its landing point a ferry starts down
constexpr ULONGLONG kStaleMs=2000;   // a heli flown every frame; one not flown this long is gone (or not NPC-flown)
constexpr ULONGLONG kAliveFrames=8;  // frames since a heli was last flown that still count as now (HeliReap, the rescue)
ULONGLONG fullLoggedAt=0;
// The player's last move: they count as standing still once within 3 m of `still` since `stillAt`
// (game clock: a pause does not count as standing still).
// moveDir: see kDirMs.
float still[3]{},moveDir[3]{0,0,1};ULONGLONG stillAt=0;
// The player's position at the last track step: a jump past kTeleport from it (a teleport, a respawn, the
// next mission's start) starts the track afresh instead of reading a flight across the map into it.
constexpr float kTeleport=60.0f;
float trackLast[3]{};bool trackLastSet=false;

// Where the player has been (see kTrackMs), and the ellipse's area round it: centre (x, z), unit long
// axis u and w (u turned a right angle), the half spans along both, and the net move over the track.
struct TrackPoint { float x,z; ULONGLONG at; };
TrackPoint track[kTrackSize]{};int trackHead=0,trackCount=0;
struct Area { float centre[2],u[2],w[2],halfU,halfW,net; };
Area area{{0,0},{0,1},{1,0},0,0,0};
bool roaming=false;   // the player travels: the helis escort (else they fly the ellipse)

const TrackPoint& TrackAt(int back) noexcept { return track[(trackHead-1-back+2*kTrackSize)%kTrackSize]; }

// The player's track and everything made from it, as before the first step.
void ResetTrack() noexcept {
    std::memset(still,0,sizeof(still));stillAt=0;
    moveDir[0]=0.0f;moveDir[1]=0.0f;moveDir[2]=1.0f;
    trackHead=trackCount=0;
    area=Area{{0,0},{0,1},{1,0},0,0,0};
    roaming=false;trackLastSet=false;
}

// The area of the track: the long axis from the samples' covariance, centred on their extent.
Area AreaOf() noexcept {
    Area a{{player.pos[0],player.pos[2]},{moveDir[0],moveDir[2]},{moveDir[2],-moveDir[0]},0,0,0};
    if(trackCount<2)return a;
    float mx=0,mz=0;
    for(int i=0;i<trackCount;++i){mx+=TrackAt(i).x;mz+=TrackAt(i).z;}
    mx/=static_cast<float>(trackCount);mz/=static_cast<float>(trackCount);
    float cxx=0,cxz=0,czz=0;
    for(int i=0;i<trackCount;++i){const float dx=TrackAt(i).x-mx,dz=TrackAt(i).z-mz;cxx+=dx*dx;cxz+=dx*dz;czz+=dz*dz;}
    const float axis=0.5f*std::atan2(2.0f*cxz,cxx-czz);   // the major axis, from x toward z
    a.u[0]=std::cos(axis);a.u[1]=std::sin(axis);a.w[0]=a.u[1];a.w[1]=-a.u[0];
    float lo[2]={1e9f,1e9f},hi[2]={-1e9f,-1e9f};
    for(int i=0;i<trackCount;++i) {
        const float dx=TrackAt(i).x-mx,dz=TrackAt(i).z-mz;
        const float p[2]={dx*a.u[0]+dz*a.u[1],dx*a.w[0]+dz*a.w[1]};
        for(int k=0;k<2;++k){lo[k]=p[k]<lo[k] ? p[k] : lo[k];hi[k]=p[k]>hi[k] ? p[k] : hi[k];}
    }
    const float cu=0.5f*(lo[0]+hi[0]),cw=0.5f*(lo[1]+hi[1]);
    a.centre[0]=mx+a.u[0]*cu+a.w[0]*cw;a.centre[1]=mz+a.u[1]*cu+a.w[1]*cw;
    a.halfU=0.5f*(hi[0]-lo[0]);a.halfW=0.5f*(hi[1]-lo[1]);
    const TrackPoint& oldest=TrackAt(trackCount-1);
    a.net=std::sqrt((player.pos[0]-oldest.x)*(player.pos[0]-oldest.x)+(player.pos[2]-oldest.z)*(player.pos[2]-oldest.z));
    return a;
}

// The player's last step (stillAt), their track every kTrackStepMs, and from it moveDir, the area and
// whether they travel (see kRoamSpan).
void TrackPlayerStill() noexcept {
    const ULONGLONG ms=GameMs();
    const float j[3]={player.pos[0]-trackLast[0],player.pos[1]-trackLast[1],player.pos[2]-trackLast[2]};
    if(trackLastSet && j[0]*j[0]+j[1]*j[1]+j[2]*j[2]>kTeleport*kTeleport) {
        Log("HELI player track restarted: the player moved %.0f m at once",std::sqrt(j[0]*j[0]+j[1]*j[1]+j[2]*j[2]));
        ResetTrack();
    }
    std::memcpy(trackLast,player.pos,12);trackLastSet=true;
    const float d[3]={player.pos[0]-still[0],player.pos[1]-still[1],player.pos[2]-still[2]};
    if(!stillAt || d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>9.0f){std::memcpy(still,player.pos,12);stillAt=ms;}
    if(trackCount && ms-TrackAt(0).at<kTrackStepMs)return;
    while(trackCount && ms-TrackAt(trackCount-1).at>kTrackMs)--trackCount;
    track[trackHead]={player.pos[0],player.pos[2],ms};
    trackHead=(trackHead+1)%kTrackSize;
    if(trackCount<kTrackSize)++trackCount;
    const int back=static_cast<int>(kDirMs/kTrackStepMs)<trackCount-1 ? static_cast<int>(kDirMs/kTrackStepMs) : trackCount-1;
    const float mx=player.pos[0]-TrackAt(back).x,mz=player.pos[2]-TrackAt(back).z,len=std::sqrt(mx*mx+mz*mz);
    if(len>3.0f){moveDir[0]=mx/len;moveDir[1]=0;moveDir[2]=mz/len;}
    area=AreaOf();
    const float span=2.0f*area.halfU,keep=roaming ? kRoamKeep : 1.0f;
    roaming=ms-stillAt<kMovingMs && span>kRoamSpan*keep && area.net>span*kRoamStraight*keep;
}

Heli* Find(const void* vehicle) noexcept {
    for(auto& h:helis)if(h.ref.Is(vehicle))return &h;
    return nullptr;
}

float Dot2(const float* a,const float* b) noexcept { return a[0]*b[0]+a[2]*b[2]; }
float Clamp(float v,float lo,float hi) noexcept { return v<lo ? lo : v>hi ? hi : v; }
float Wrap(float a) noexcept { while(a>kPi)a-=2*kPi; while(a<-kPi)a+=2*kPi; return a; }

// Scales the horizontal part of `v` down to at most `limit` long.
void Limit2(float* v,float limit) noexcept {
    const float len=std::sqrt(Dot2(v,v));
    if(len>limit){v[0]*=limit/len;v[2]*=limit/len;}
}

// A horizontal unit vector from the heading basis row at `offset`, or false.
bool Row(const unsigned char* v,std::size_t offset,float* out) noexcept {
    const float* r=reinterpret_cast<const float*>(v+offset);
    const float len=std::sqrt(r[0]*r[0]+r[2]*r[2]);
    if(!std::isfinite(len) || len<0.1f)return false;
    out[0]=r[0]/len;out[1]=0;out[2]=r[2]/len;
    return true;
}

// The horizontal distance below which a target sits too steeply under a heli heliFireHeight above it.
float MinAimHoriz() noexcept { return Cfg().heliFireHeight/std::tan(kMaxDip); }

// Calls f(object, lock point) for every valid, lockable lock point of an enemy of `v`'s side (a vehicle
// nobody owns fights the player's enemies); an object can own several. False when the lock registry or
// the team relations cannot be read.
// The registry's list head, its node count and `team`'s relation row (kTeamVehicle: the player's side), or false.
bool EnemyRegistry(std::int32_t& team,const unsigned char*& head,const std::int32_t*& relation,
                   std::uint64_t& nodes) noexcept {
    if(team==kTeamVehicle)team=player.team;
    relation=edf::Relations(image,team);
    return relation && edf::LockList(image,head,nodes);
}
using enemypoints::StepPoints;
StepPoints stepPoints[kMaxTeam];
enemypoints::Trail lockTrail;   // the game thread's walks of the registry: the sides' copies and VisitLockPoints
// The side's copy for this step, or null: the step unreadable or the team out of the table (the live walk then).
StepPoints* SidePoints(std::int32_t team) noexcept {
    const SceneStep step=SceneStepNow();
    if(team==kTeamVehicle)team=player.team;
    if(!step.scene || team<0 || team>=kMaxTeam)return nullptr;
    StepPoints& s=stepPoints[team];
    s.Refresh(step.scene,step.count,step.mission,[&](auto& points) noexcept {
        const unsigned char* head=nullptr;
        const std::int32_t* relation=nullptr;
        std::uint64_t nodes=0;
        if(!EnemyRegistry(team,head,relation,nodes))return false;
        enemypoints::Collect(head,relation,points,nodes,&lockTrail);
        return true;
    });
    return &s;
}
template<bool Flight=false,class F> bool ForEachEnemyOf(std::int32_t team,const void* v,F&& f,const bool* stop=nullptr,
                                      const enemypoints::HelicopterFilter* flight=nullptr) noexcept {
    const unsigned char* head=nullptr;
    const std::int32_t* relation=nullptr;
    std::uint64_t nodes=0;
    const auto& cfg=Cfg();
    return perfprobe::work::MeasureWalk(cfg.debug && cfg.perfProbe,[&]() noexcept {
        // Workers and early-out queries retain the live walk. A short probe should not
        // force a complete collection. Full scans share the gunners' native-step key.
        if(sceneStepOwner && !stop) {
            if(auto* s=SidePoints(team)) {
                if(!s->ok)return false;
                if constexpr(Flight) {
                    if(flight && s->points.size()>=8) {
                        s->EnsurePacked();
                        enemypoints::FlightCandidates(s->points,s->blocks,v,*flight,static_cast<F&&>(f));
                        return true;
                    }
                }
                enemypoints::Visit(s->points,v,static_cast<F&&>(f));
                return true;
            }
        }
        if(!EnemyRegistry(team,head,relation,nodes))return false;
        enemypoints::Walk(head,relation,v,static_cast<F&&>(f),nodes,stop);
        return true;
    });
}
template<class F> bool ForEachEnemy(const unsigned char* v,F&& f,const bool* stop=nullptr) noexcept {
    return ForEachEnemyOf(At<std::int32_t>(v,kTeam),v,static_cast<F&&>(f),stop);
}

// ---- The medic heli (tools/make_jets.py MEDIC_HELI_FILE; the user, 2026-10-06: 「增加救护直升机，射的子弹射到队友会回血，
// 自瞄也是锁队友」) ----
// A heli whose door gun heals (its AmmoDamage, weapon +0x89C, negative: the stock Reverser's way) aims at hurt friends.
// Its PlasmaBullet blast also needs the native friendly-damage permission, restored before shooting below. It aims at feet
// and never at enemies: its pilot circles the most hurt one in its range (PickTarget: as a 410 circles an enemy), its
// gunners shoot the hurt friends they reach (DoorGun) and hold their fire while an enemy is near the line (the round would
// hit it first: a heal for the enemy, or nothing; not checked which).
// Friends: the soldiers (the four classes, the player's and the NPCs') of every team friendly to the heli's, through the
// game's own walk 0x5E11D0(team manager, team, functor): under the manager's lock (EnterCriticalSection: reentrant), slot 1
// (functor, object) for each object of each team whose relation to `team` is 1 (the board button's walk, docs/re/rescue-re.md).
// On foot only (a soldier in a vehicle takes no rounds, the vehicle does), alive, below kHurt of its HP (GameObjectBase
// +0x2F4 / +0x2F8, as a vehicle's). Walked once a frame for every medic (FriendsNow).
constexpr std::size_t kWeaponDamage=0x89C;   // AmmoDamage (the SGO reader 0x68A920 at 0x68D6E3, docs/re/boarding-re.md)
constexpr unsigned kVisitFriends=0x5E11D0;
const unsigned char kVisitFriendsSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57};
constexpr unsigned kSoldierVts[]={0x17CDF28,0x17D0FF8,0x17CF5B8,0x17CF100};   // Ranger, Wing Diver, Fencer, Air Raider
constexpr float kHurt=0.97f;        // below this share of its HP a friend is hurt
constexpr float kAimOver=0.3f;      // m over a soldier's origin (its feet) the gunners aim: the healing round bursts there
constexpr float kHurtWeight=200.0f; // m a friend counts farther per share of its HP it still has (the most hurt first)
constexpr float kEnemyClear=5.0f;   // m: no healing round passes this near an enemy's lock point (plus the round's blast)
constexpr std::size_t kWeaponBlast=0x8B0;   // AmmoExplosion, the blast radius (0x68D82F, docs/re/heli-input-re.md)
bool visitOk=false;                  // 0x5E11D0 is the walk read above (CheckHeliProfile)

struct Friend { const void* object; float aim[3]; float share; };
// Every hurt friend of the frame (a big battle's dozens: a fixed 64 dropped the rest in walk order, the most hurt among them);
// grown once, kept across frames.
struct FriendList { std::vector<Friend> f; int n=0; };
struct FriendVisitor { const void* const* vtable; FriendList* list; };
using VisitFriendsFn=void(__fastcall*)(void*,std::int32_t,FriendVisitor*);

bool IsSoldier(const unsigned char* o,bool held) noexcept {
    if(!held && !Readable(o,8))return false;
    const auto vt=At<const unsigned char*>(o,0);
    for(const auto r:kSoldierVts)if(vt==image+r)return true;
    return soldier::IsZwVtable(vt);   // classes 4 / 5 (their own vtables, src/soldier_factory.h)
}

void AddFriend(FriendList& l,const unsigned char* o) noexcept {
    // The System holds the soldier's own fields until the next release.
    // Check dead and HP threshold BEFORE touching the separate ride control
    // block so full-HP soldiers never trigger a working-set query.
    const bool held=stepobj::Trusted(o);
    if(!IsSoldier(o,held) || (!held && !Readable(o,kHumanVehicleCtrl+8)) || o[kDead])return;
    const float hp=At<float>(o,kHp),max=At<float>(o,kHpMax);
    if(!std::isfinite(hp) || !std::isfinite(max) || !(max>0.0f) || !(hp>0.0f) || hp>=max*kHurt)return;
    const auto ride=At<const unsigned char*>(o,kHumanVehicleCtrl);
    if(ride) {
        const auto vehicle=At<const void*>(o,kHumanVehicleCtrl-sizeof(void*));
        if((stepobj::ControlOf(vehicle)==ride || Readable(ride,0x10)) && At<std::int32_t>(ride,8)!=0)return;
    }
    const float* p=reinterpret_cast<const float*>(o+kPosition);
    if(!std::isfinite(p[0]+p[1]+p[2]))return;
    if(l.f.size()<=static_cast<std::size_t>(l.n))l.f.resize(l.f.empty() ? 64 : l.f.size()*2);
    Friend& f=l.f[static_cast<std::size_t>(l.n++)];
    f.object=o;f.aim[0]=p[0];f.aim[1]=p[1]+kAimOver;f.aim[2]=p[2];f.share=hp/max;
}

void __fastcall VisitorNone(FriendVisitor*) noexcept {}
void __fastcall VisitFriend(FriendVisitor* self,const unsigned char* object) noexcept {
    __try { AddFriend(*self->list,object); } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
const void* const kFriendVisitorVtable[]={reinterpret_cast<const void*>(&VisitorNone),reinterpret_cast<const void*>(&VisitFriend)};

struct FriendsCache { ULONGLONG frame; bool ok; FriendList list; };
FriendsCache friendsCache[kMaxTeam]{};

// This frame's hurt friends of `team` (walked once a frame per team), or nullptr when the walk is not there.
const FriendList* FriendsNow(std::int32_t team) noexcept {
    if(!visitOk || team<0 || team>=kMaxTeam)return nullptr;
    const ULONGLONG frame=GameFrame();
    auto& entry=friendsCache[team];
    if(entry.ok && entry.frame==frame)return &entry.list;
    entry.ok=false;entry.frame=frame;entry.list.n=0;
    const auto teams=At<void*>(image,edf::kTeamManager);
    if(!teams)return nullptr;
    FriendVisitor visitor{kFriendVisitorVtable,&entry.list};
    reinterpret_cast<VisitFriendsFn>(image+kVisitFriends)(teams,team,&visitor);
    entry.ok=true;
    return &entry.list;
}

// f(object, aim point, share of its HP) for every hurt friend of `v`'s side (a vehicle nobody owns: the player's).
template<class F> bool ForEachHurtFriend(const unsigned char* v,F&& f) noexcept {
    std::int32_t team=At<std::int32_t>(v,kTeam);
    if(team==kTeamVehicle)team=player.team;
    const FriendList* l=FriendsNow(team);
    if(!l)return false;
    for(int i=0;i<l->n;++i)f(l->f[i].object,l->f[i].aim,l->f[i].share);
    return true;
}

// Whether `weapon`'s rounds heal (a negative AmmoDamage).
bool HealingGun(const unsigned char* weapon) noexcept {
    if(!Readable(weapon,kWeaponDamage+4))return false;
    const float d=At<float>(weapon,kWeaponDamage);
    return std::isfinite(d) && d<0.0f;
}

constexpr std::size_t kWeaponFriendlyDamage=0x8B6;
constexpr unsigned kMedicShot=0x696FD0;
// Complete 15-byte prologue: mov rax,rsp; eight pushes, no relative instructions.
constexpr unsigned char kMedicShotSig[]={0x48,0x8B,0xC4,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
using MedicShotFn=void(__fastcall*)(unsigned char*,unsigned,void*,int*,bool);
MedicShotFn medicShotNext=nullptr;

void RestoreMedicPermission(unsigned char* weapon) noexcept {
    if(!HealingGun(weapon) || !Readable(weapon+kWeaponFriendlyDamage,1,true))return;
    const auto owner=At<const unsigned char*>(weapon,0x120);
    if(Readable(owner,8) && At<const unsigned char*>(owner,0)==image+kVt410)
        weapon[kWeaponFriendlyDamage]=1;
}

bool medicOn=false;   // CheckHeliProfile: the hook's medic and retired-loadout work (the first person needs only the entry)

// The local fire 0x690CC0: 0x698500 builds the muzzle entry's shot rows, the call at 0x690D3B to 0x694910 sends them
// (full mode only, a test it makes itself: rockets, grenades, shotguns; the remote machine spawns from the received
// rows, 0x692540), then 0x696FD0 spawns this machine's round from the same rows (fp-soldier-re.md §2.3). The first
// person turns the rows before the send (ShotSendHook), so the remote round leaves as this one does, and the shot
// entry right after takes that turn, not a second one (sentAim, one per thread: the send and the spawn are straight
// code on the firing thread). The rows are put back after the stock shot as before.
constexpr unsigned kShotSendCall=0x690D3B;
constexpr unsigned kShotSend=0x694910;
using ShotSendFn=void(__fastcall*)(unsigned char*,unsigned,unsigned,unsigned);
ShotSendFn shotSendNext=nullptr;   // the stock send, set before the call is redirected
struct SentAim { const unsigned char* weapon; unsigned muzzle; FpShotAim aim; };
thread_local SentAim sentAim{};

void __fastcall ShotSendHook(unsigned char* weapon,unsigned muzzle,unsigned shots,unsigned seed) {
    sentAim=SentAim{weapon,muzzle,{}};
    FirstPersonAimShot(weapon,muzzle,false,&sentAim.aim);
    __try { shotSendNext(weapon,muzzle,shots,seed); }
    __finally {
        if(AbnormalTermination()) {
            FirstPersonAimRestore(sentAim.aim);
            sentAim=SentAim{};
        }
    }
}

void __fastcall MedicShotHook(unsigned char* weapon,unsigned muzzle,void* overrideParam,int* counter,bool replay) {
    // RideAi 0x6330C9 and later script setup 0x632DA0 clear +8B6 even on healing guns. Both the blast filter
    // and HP handler need its GDI bit 0x20. The common local/replay shot entry repairs it before parameter copying.
    // Weapon semantics are independent of AI/aim settings and network ownership; positive guns stay untouched.
    if(medicOn)__try {
        // Old requests can survive a DLL-only upgrade. Reject the retired plugin
        // weapon before either local or replay fire sets native recoil +BD4.
        if(RetiredLoadout(weapon)){ReportRetiredLoadout();return;}
        RestoreMedicPermission(weapon);
    }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
    // The first person's round leaves the real muzzle toward the crosshair's point (a local round of the weapon in hand
    // only; its shot rows put back after the stock shot read them).
    // 0x690CC0's round was turned (or left native) by ShotSendHook before its send: that decision, taken once.
    FpShotAim aim{};
    if(!replay && sentAim.weapon==weapon && sentAim.muzzle==muzzle)aim=sentAim.aim;
    else FirstPersonAimShot(weapon,muzzle,replay,&aim);
    sentAim=SentAim{};
    // A local player's round of a scoped weapon: its cone by the scope (scope_spread.h; +0xE14 / +0x378 for this round
    // only, put back after the stock shot read them).
    ScopeShot scope{};
    ScopeSpreadShot(weapon,replay,&scope);
    gpufx::PendingShot shot{};
    gpufx::ShotBegin(weapon,muzzle,shot);
    const auto previous=BeginLaserShot(weapon,muzzle);
    // 0x696FD0 guards projectile creation with weapon+7F8. The common
    // tail still owns ammo consumption, recoil and shot state.
    constexpr std::size_t factoryAt=0x7F8,muzzleFxAt=0x480;
    void* factory=nullptr;
    void* muzzleFx=nullptr;
    __try {
        if(insects::FlameShot(weapon,muzzle,replay,static_cast<const float*>(overrideParam))) {
            factory=At<void*>(weapon,factoryAt);
            muzzleFx=At<void*>(weapon,muzzleFxAt);
            Put<void*>(weapon,factoryAt,nullptr);
            Put<void*>(weapon,muzzleFxAt,nullptr);
        }
        medicShotNext(weapon,muzzle,overrideParam,counter,replay);
    }
    __finally {
        if(factory) {
            Put<void*>(weapon,factoryAt,factory);
            Put<void*>(weapon,muzzleFxAt,muzzleFx);
        }
        EndLaserShot(previous);
        gpufx::ShotEnd(weapon,shot,!AbnormalTermination());
        ScopeSpreadRestore(scope);
        FirstPersonAimRestore(aim);
    }
    // The one shot entry of every weapon class: the first person's kick and recoil take each round here (the muzzle
    // flash it used to wait for is missing on many weapons). It reads only this machine's first-person state.
    FirstPersonShot(weapon);
    GunShakeShot(weapon);   // the player's own vehicle's gun: the picture's kick by calibre (gun_shake.h)
}

// The hook on the shot entry, shared: its own prologue check only, so the first person (InstallShotEntry) installs it
// whether or not the heli profile holds; the medic work runs only after CheckHeliProfile (medicOn).
bool InstallMedicPermission() noexcept {
    if(medicShotNext)return true;
    if(!Matches(kMedicShot,kMedicShotSig,sizeof(kMedicShotSig)))return false;
    unsigned char trampoline[sizeof(kMedicShotSig)+14];
    std::memcpy(trampoline,kMedicShotSig,sizeof(kMedicShotSig));
    const unsigned char jump[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(trampoline+sizeof(kMedicShotSig),jump,6);
    const auto back=reinterpret_cast<std::uintptr_t>(image+kMedicShot+sizeof(kMedicShotSig));
    std::memcpy(trampoline+sizeof(kMedicShotSig)+6,&back,8);
    void* const code=edf::AllocateNearCode(image+kMedicShot,trampoline,sizeof(trampoline));
    if(!code)return false;
    unsigned char patch[sizeof(kMedicShotSig)];std::memset(patch,0x90,sizeof(patch));
    std::memcpy(patch,jump,6);
    const auto hook=reinterpret_cast<std::uintptr_t>(&MedicShotHook);
    std::memcpy(patch+6,&hook,8);
    medicShotNext=reinterpret_cast<MedicShotFn>(code);
    if(edf::PatchCode(image+kMedicShot,kMedicShotSig,patch,sizeof(patch)))return true;
    medicShotNext=nullptr;VirtualFree(code,0,MEM_RELEASE);
    return false;
}

// Whether any of `v`'s weapons heals: a medic.
bool Medic(const unsigned char* v) noexcept {
    const auto holders=At<const unsigned char*>(v,kHolders);
    const std::uint64_t count=At<std::uint64_t>(v,kHolderCount);
    if(count==0 || count>8 || !Readable(holders,count*kHolderStride))return false;
    for(std::uint64_t i=0;i<count;++i)
        if(HealingGun(At<const unsigned char*>(holders+i*kHolderStride,kHolderWeapon)))return true;
    return false;
}

// What `h` aims at: f(object, lock point, extra score in m, held). A medic: the hurt friends, the most hurt counting nearest;
// any other: the enemies. held() says whether it is no target of its after all: an enemy its fire is wasted on
// (WastedFire). Asked by f only after its own cheap range checks: HoldFire costs region scans, a lock and maybe a
// plan's raycasts, and nearly every enemy is out of range.
template<class F> bool ForEachTarget(bool medic,const unsigned char* v,const enemypoints::HelicopterFilter& flight,F&& f) noexcept {
    if(medic)return ForEachHurtFriend(v,[&](const void* o,const float* a,float share) noexcept {
        f(o,a,share*kHurtWeight,[]() noexcept { return false; });
    });
    return ForEachEnemyOf<true>(At<std::int32_t>(v,kTeam),v,[&](const void* o,const float* a) noexcept {
        f(o,a,0.0f,[&]() noexcept { return HoldFire(v,o); });
    },nullptr,&flight);
}

// Would a healing round of `weapon` from `from` to `to` pass within kEnemyClear of an enemy, or burst with one in its blast?
bool EnemyInLine(const unsigned char* v,const unsigned char* weapon,const float* from,const float* to) noexcept {
    const float blast=At<float>(weapon,kWeaponBlast);
    const float clear=kEnemyClear+(std::isfinite(blast) && blast>0.0f && blast<50.0f ? blast : 0.0f);
    bool close=false;
    ForEachEnemy(v,[&](const void*,const float* p) noexcept { close=NearLine(from,to,p,clear); },&close);
    return close;
}

// One SenseFrame only. Landing uses horizontal distance to every enemy,
// even a held target or a point visited after a focus order was satisfied.
struct LandingCheck {
    bool checked=false,nearby=false;
    void Visit(const float* p) noexcept {
        if(nearby)return;
        const float d[3]={p[0]-player.pos[0],0,p[2]-player.pos[2]};
        const float range=Cfg().heliRange;
        nearby=Dot2(d,d)<range*range;
    }
};

// The enemy lock point to engage, among the enemies within `range` of `around` (a guard's post, the
// player it follows). Without a map command, the current target is chased beyond that range.
// The one nearest to `from` (the heli: the shortest turn and flight) wins, the current
// one counting kKeepTarget nearer and one too close below to aim at kTooClose farther. Returns false
// with none.
constexpr float kStruckCost=4000.0f;
bool PickTarget(Heli& h,const unsigned char* v,const float* around,const float* from,float range,float* aim,LandingCheck* landing) noexcept {
    const bool circler=h.type->attack==Attack::gunship;
    const float minHoriz=MinAimHoriz();
    const ULONGLONG now=GameMs();
    const float speed=std::sqrt(Dot2(h.vel,h.vel));
    float best=0.0f,bestAim[3]{};const void* bestObject=nullptr;
    bool focusSeen=false;
    // The other pilots' assignments cannot change during this one
    // visitor. Preserve duplicates and order for the additive score.
    ObjRef claimed[_countof(helis)];
    unsigned claims=0;
    for(const auto& o:helis)if(&o!=&h && o.ref && now-o.seen<2000 && o.target)claimed[claims++]=o.target;
    const bool turning=!circler && speed>3.0f;
    const float heading=turning ? std::atan2(h.vel[0],h.vel[2]) : 0.0f;
    const float landingRange=landing ? Cfg().heliRange : 0.0f;
    const enemypoints::HelicopterFilter flight{{from,around,range*range,h.target.obj,h.focus.obj,&bestObject,&best},
        player.pos,landingRange*landingRange,landing ? &landing->nearby : nullptr};
    const bool walked=ForEachTarget(h.medic,v,flight,[&](const void* object,const float* a,float extra,auto&& held) noexcept {
        if(landing)landing->Visit(a);
        if(focusSeen)return;
        // The map's focus order (Heli::focus): this one, past its post's range and before any other (a held one dropped).
        if(h.focus.Is(object)){if(held())return;focusSeen=true;bestObject=object;std::memcpy(bestAim,a,12);return;}
        const float d[3]={a[0]-around[0],a[1]-around[1],a[2]-around[2]};
        const bool current=h.target.Is(object);
        if((!current || h.sector || h.cmd.order!=Order::none) && d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>range*range)return;
        const float f[3]={a[0]-from[0],a[1]-from[1],a[2]-from[2]};
        float score=std::sqrt(f[0]*f[0]+f[1]*f[1]+f[2]*f[2])+extra;
        if(current)score-=circler ? kCircleKeep : kKeepTarget;
        // All remaining terms are non-negative. Only a candidate
        // which can still win needs turn, pass and sharing checks.
        if(bestObject && score>=best)return;
        if(now<h.passedUntil && h.passed.Is(object))score+=kPassed;
        for(int i=0;i<h.struckCount;++i)if(h.struck[i].Is(object))score+=kStruckCost;   // a sortie's missile went at it
        if(turning && Dot2(f,f)>1.0f)
            score+=kTurnCost*std::fabs(Wrap(std::atan2(f[0],f[2])-heading));
        for(unsigned i=0;i<claims;++i)if(claimed[i].Is(object))score+=kShareTarget;
        if(std::sqrt(Dot2(f,f))<minHoriz)score+=kTooClose;
        if(bestObject && score>=best)return;
        if(held())return;
        best=score;bestObject=object;std::memcpy(bestAim,a,12);
    });
    if(landing)landing->checked=walked;
    if(h.focus && !focusSeen) {
        Log("HELI v=%p focus target %p no longer among its targets: back to its order",v,h.focus.obj);
        h.focus={};
    }
    if(!bestObject)return false;
    if(!h.target.Is(bestObject))h.targetAt=now;
    h.target=ObjRef::Of(bestObject);std::memcpy(aim,bestAim,12);
    return true;
}

// Its forward guns' reach: the type's (the 506's rounds die at 160 m), at most heliRange.
float GunRange(const HeliType& t) noexcept {
    return t.gunRange>0.0f && t.gunRange<Cfg().heliRange ? t.gunRange : Cfg().heliRange;
}

// Would a burst from `from` towards `to` pass within 8 m of the player before reaching the target?
bool PlayerInLine(const float* from,const float* to) noexcept {
    if(!player.at || GameMs()-player.at>2000)return false;
    return NearLine(from,to,player.pos,8.0f);
}

// This heli's flight: the helis flown right now of its type, in `helis` order (the first one leads);
// `group` numbers the flights in the order their first heli comes, `first` is the first heli of all.
struct Flight { int group,groups,wing,count; const Heli* leader; const Heli* first; };

// See kReach410.
float Span(const Heli& h) noexcept { return h.type->reach; }
// A flight's helis (one type) WingGap apart: two reaches plus kClearAir.
float WingGap(const Heli& h) noexcept {
    return 2.0f*Span(h)+kClearAir;
}
Flight FlightOf(const Heli& h,ULONGLONG ms) noexcept {
    Flight f{0,0,0,0,nullptr,nullptr};
    const HeliType* kinds[16];
    for(const auto& o:helis) {
        if(!o.ref || ms-o.seen>=2000)continue;
        if(!f.first)f.first=&o;
        int g=0;
        while(g<f.groups && kinds[g]!=o.type)++g;
        if(g==f.groups)kinds[f.groups++]=o.type;
        if(o.type!=h.type)continue;
        f.group=g;
        if(!f.leader)f.leader=&o;
        if(&o==&h)f.wing=f.count;
        ++f.count;
    }
    return f;
}

// Metres a heli flies above the formation or run height: its flight's step plus its place in the flight.
float Stack(const Flight& fl) noexcept {
    return kGroupStep*static_cast<float>(fl.group)+kWingLift*static_cast<float>(fl.wing);
}

float Dist2(const float* a,const float* b) noexcept {
    const float d[3]={a[0]-b[0],0,a[2]-b[2]};
    return std::sqrt(Dot2(d,d));
}

// Adds to the wanted velocity `vel` a push away from the other helis flown right now, so they keep their
// reaches plus kClearAir apart.
void Separate(const Heli& h,const float* pos,float* vel,ULONGLONG ms) noexcept {
    for(const auto& o:helis) {
        if(&o==&h || !o.ref || ms-o.seen>2000)continue;
        const float d[3]={pos[0]-o.pos[0],0,pos[2]-o.pos[2]};
        const float len=std::sqrt(Dot2(d,d)),keep=Span(h)+Span(o)+kClearAir;
        if(len<0.1f || len>keep)continue;
        vel[0]+=d[0]/len*(keep-len)*kSeparationGain;vel[2]+=d[2]/len*(keep-len)*kSeparationGain;
    }
}

// Filtered velocity of `point` (the player or the target), from its moves between fixes `dt` seconds
// apart; a jump faster than `limit` (a new target, a teleport) restarts it at rest.
void TrackVelocity(float* prev,float* vel,const float* point,float dt,float limit,bool restart) noexcept {
    const float raw[3]={(point[0]-prev[0])/dt,(point[1]-prev[1])/dt,(point[2]-prev[2])/dt};
    if(restart || raw[0]*raw[0]+raw[1]*raw[1]+raw[2]*raw[2]>limit*limit)vel[0]=vel[1]=vel[2]=0.0f;
    else for(int i=0;i<3;++i)vel[i]+=(raw[i]-vel[i])*0.2f;
    std::memcpy(prev,point,12);
}

// Arrive at `goal`, moving at `goalVel`, as fast as it can still stop there: the speed towards it is the
// least of its top speed, what its brake stops in the distance left after kStopLag at the closing speed,
// and kMoveGain/kBrakeGain per metre near it (the settle of the old position PD).
void Arrive(const Heli& h,const float* pos,const float* goal,const float* goalVel,float* out) noexcept {
    const float e[3]={goal[0]-pos[0],0,goal[2]-pos[2]};
    const float len=std::sqrt(Dot2(e,e));
    out[0]=goalVel[0];out[1]=0;out[2]=goalVel[2];
    if(len<0.1f)return;
    const float rel[3]={h.vel[0]-goalVel[0],0,h.vel[2]-goalVel[2]};
    const float closing=Dot2(rel,e)/len>0.0f ? Dot2(rel,e)/len : 0.0f;
    const float left=len-closing*kStopLag>0.0f ? len-closing*kStopLag : 0.0f;
    const float settle=len*kMoveGain/kBrakeGain;
    float want=std::sqrt(2.0f*h.stopDecel*left);
    if(want>settle)want=settle;
    // The paced march (mapcmd.cpp MapPaceScale): its top speed a share of its own, to keep with the slowest.
    const float top=h.top*MapPaceScale(h.ref.obj);
    if(want>top)want=top;
    out[0]+=e[0]/len*want;out[2]+=e[2]/len*want;
}

// `p` in the area's frame (along u, w from its centre), scaled by 1/a and 1/b: on the unit circle when on
// the ellipse with those semi-axes.
void Unit(const float* p,float a,float b,float* q) noexcept {
    const float dx=p[0]-area.centre[0],dz=p[2]-area.centre[1];
    q[0]=(dx*area.u[0]+dz*area.u[1])/a;q[1]=(dx*area.w[0]+dz*area.w[1])/b;
}

// How high it holds over its post or the player: HeliHeight, kHeliHighShare times that flying high (ALTITUDE, V on the map).
float HeliHeightOf(const Heli& h) noexcept { return Cfg().heliHeight*(h.high ? mapcmd::kHeliHighShare : 1.0f); }

// No target: escort the travelling player, or fly the ellipse round the area they are about (see
// kRoamSpan). Sets the wanted velocity and height; returns how far it is off its slot or the ellipse.
float Formation(const Heli& h,const float* pos,const float* fwd,const Flight& fl,float* vel,float* height) noexcept {
    const float* first=fl.first ? fl.first->pos : pos;
    const float group=static_cast<float>(fl.group),wing=static_cast<float>(fl.wing);
    *height=player.pos[1]+HeliHeightOf(h)+Stack(fl);
    if(roaming) {
        // Each flight a V: the first flight on the side the first heli is on, heliFollow out and
        // kEscortAhead forward, the second on the other side, the next ones kGroupGap farther out,
        // alternating. Wing n takes place (n+1)/2 on alternating sides, WingGap back and out per place.
        const float perp[2]={moveDir[2],-moveDir[0]};
        const float toFirst[2]={first[0]-player.pos[0],first[2]-player.pos[2]};
        const float flank=(toFirst[0]*perp[0]+toFirst[1]*perp[1]<0 ? -1.0f : 1.0f)*(fl.group%2 ? -1.0f : 1.0f);
        const float place=static_cast<float>((fl.wing+1)/2),side=fl.wing%2 ? 1.0f : -1.0f;
        const float out=Cfg().heliFollow+kGroupGap*static_cast<float>(fl.group/2)+side*place*WingGap(h);
        const float ahead=kEscortAhead-place*WingGap(h);
        float fix[3]={player.pos[0]+perp[0]*flank*out+moveDir[0]*ahead-pos[0],0,
                      player.pos[2]+perp[1]*flank*out+moveDir[2]*ahead-pos[2]};
        const float off=std::sqrt(Dot2(fix,fix));
        fix[0]*=kSlotGain;fix[2]*=kSlotGain;Limit2(fix,h.top);
        vel[0]=h.pVel[0]+fix[0];vel[1]=0;vel[2]=h.pVel[2]+fix[2];
        return off;
    }
    // The ellipse (see kTrackMs): semi-axes A, B heliFollow outside the area's half spans, flown one way
    // round (its parameter t grows, from u toward w), so a player turning about inside the area never
    // turns the helis about. The area's centre drifts slowly and is not added in, so their steps do not
    // shake it. Tangent at kOrbitSpeed scaled with its size (at most kEllipseSpeedMax), pulled onto it by
    // kRadialGain. The flights share it out evenly in t from the first heli; in a flight each wingman
    // trails the one before it WingGap; a heli runs faster or slower until it sits at its place.
    const float r=Cfg().heliFollow>10.0f ? Cfg().heliFollow : 10.0f;
    const float A=area.halfU+r,B=area.halfW+r,mean=0.5f*(A+B);
    float q[2],qf[2];
    Unit(pos,A,B,q);Unit(first,A,B,qf);
    if(q[0]*q[0]+q[1]*q[1]<1e-4f){q[0]=-(fwd[0]*area.u[0]+fwd[2]*area.u[1]);q[1]=-(fwd[0]*area.w[0]+fwd[2]*area.w[1]);}
    const float t=std::atan2(q[1],q[0]);
    const float want=std::atan2(qf[1],qf[0])+2.0f*kPi*group/static_cast<float>(fl.groups>0 ? fl.groups : 1)-wing*WingGap(h)/mean;
    const float scale=Clamp(mean/r,1.0f,kEllipseSpeedMax);
    const float speed=kOrbitSpeed*scale*(1.0f+Clamp(Wrap(want-t)*kPhaseGain,-kPhaseMax,kPhaseMax));
    // The point at t, and the unit tangent there (d/dt of A cos t u + B sin t w).
    const float ct=std::cos(t),st=std::sin(t);
    const float on[3]={area.centre[0]+area.u[0]*A*ct+area.w[0]*B*st,0,area.centre[1]+area.u[1]*A*ct+area.w[1]*B*st};
    float tangent[3]={-area.u[0]*A*st+area.w[0]*B*ct,0,-area.u[1]*A*st+area.w[1]*B*ct};
    const float tl=std::sqrt(Dot2(tangent,tangent));
    if(tl>1e-3f){tangent[0]/=tl;tangent[2]/=tl;}
    float fix[3]={on[0]-pos[0],0,on[2]-pos[2]};
    const float off=std::sqrt(Dot2(fix,fix));
    fix[0]*=kRadialGain;fix[2]*=kRadialGain;Limit2(fix,kOrbitSpeed*scale);
    vel[0]=tangent[0]*speed+fix[0];vel[1]=0;vel[2]=tangent[2]*speed+fix[2];
    return off;
}

// Breaks off a run (see Engage): it flies on at full speed to a point kExtend past the target, slanted
// kExtendTurn off the way it flies (to the side of the player when following, else of its wing).
void StartExtend(Heli& h,const float* pos,const float* aim,const Flight& fl,bool follow,ULONGLONG ms) noexcept {
    h.extend=true;h.extendAt=ms;h.passed=h.target;h.passedUntil=ms+kPassedMs;
    float dir[3]={h.vel[0],0,h.vel[2]};
    const float speed=std::sqrt(Dot2(dir,dir));
    if(speed>3.0f){dir[0]/=speed;dir[2]/=speed;}
    else {
        dir[0]=aim[0]-pos[0];dir[2]=aim[2]-pos[2];
        const float len=std::sqrt(Dot2(dir,dir));
        if(len>0.1f){dir[0]/=len;dir[2]/=len;}else{dir[0]=0;dir[2]=1;}
    }
    float a=fl.wing%2 ? -kExtendTurn : kExtendTurn;
    if(follow) {   // the side nearer the player: (dir rotated by +a) vs (by -a), dotted with the way to them
        const float side[3]={dir[2],0,-dir[0]},toPlayer[3]={player.pos[0]-aim[0],0,player.pos[2]-aim[2]};
        a=Dot2(side,toPlayer)>0.0f ? kExtendTurn : -kExtendTurn;
    }
    const float c=std::cos(a),s=std::sin(a);
    h.extendTo[0]=aim[0]+(dir[0]*c+dir[2]*s)*kExtend;h.extendTo[1]=0;h.extendTo[2]=aim[2]+(dir[2]*c-dir[0]*s)*kExtend;
}

// Engaged (see kMaxTilt): a strafing run. The height is heliFireHeight (plus its Stack) above the target,
// or the player if higher. Running in, it flies at the target at full speed (its velocity on top) and,
// while its burst would pass the player, slides around the target away from them. It breaks off once the
// dip onto the lead point passes kMaxDip or a wall is ahead: StartExtend, or with `circleOnBreak` (the
// 409) kTurretCircleMs of circling (h.circleUntil, see Fly). From the extension point, or after
// kExtendMs, it turns back in. The extension may leave heliCombatRange: clamped to it (as at first), the
// point often lay by the target, it never got far enough out to turn, and it came back in with the
// target behind it (the 15:49 round).
// Runs stack lower than the formation (kRunStack/kRunWing): stacked 10 m per flight, the top flight
// passed 30 deg of dip 85 m out and hardly aimed at all.
// RunAdvance moves the run's state on (break off, end the extension) before Fly picks its mode; RunIn and
// Extend are the two halves of the run's flight.
void RunAdvance(Heli& h,const float* pos,const float* aim,float dipWant,bool wall,const Flight& fl,bool follow,bool circleOnBreak,
                ULONGLONG ms) noexcept {
    if(!h.extend && (dipWant>kMaxDip || wall)) {
        if(circleOnBreak){h.circleUntil=ms+kTurretCircleMs;h.passed=h.target;h.passedUntil=ms+kPassedMs;}
        else StartExtend(h,pos,aim,fl,follow,ms);
    }
    if(!h.extend)return;
    float to[3]={aim[0]-pos[0],0,aim[2]-pos[2]};
    const float horiz=std::sqrt(Dot2(to,to));
    if(horiz<0.1f){to[0]=0;to[2]=1;}
    else{to[0]/=horiz;to[2]/=horiz;}
    const float e[3]={h.extendTo[0]-pos[0],0,h.extendTo[2]-pos[2]};
    const float off=std::sqrt(Dot2(e,e));
    const float speed=std::sqrt(Dot2(h.vel,h.vel));
    const bool ahead=!Same(h.target,h.passed) && speed>3.0f && horiz>MinAimHoriz()+20.0f &&
        std::fabs(Wrap(std::atan2(to[0],to[2])-std::atan2(h.vel[0],h.vel[2])))<kAhead;
    if(ahead || off<20.0f || horiz>kExtend || ms-h.extendAt>kExtendMs)h.extend=false;
}

float RunHeight(const float* aim,const Flight& fl,bool follow) noexcept {
    const float ground=follow && player.pos[1]>aim[1] ? player.pos[1] : aim[1];
    return ground+Cfg().heliFireHeight+kRunStack*static_cast<float>(fl.group)+kRunWing*static_cast<float>(fl.wing);
}

// Running in: at the target at full speed, its velocity on top, sliding round it away from the player while
// the burst would pass them. Returns the horizontal distance to it.
float RunIn(const Heli& h,const float* pos,const float* aim,bool follow,float* vel) noexcept {
    float to[3]={aim[0]-pos[0],0,aim[2]-pos[2]};
    const float horiz=std::sqrt(Dot2(to,to));
    if(horiz<0.1f){to[0]=0;to[2]=1;}
    else{to[0]/=horiz;to[2]/=horiz;}
    vel[0]=h.tgtVel[0]+to[0]*h.top;vel[1]=0;vel[2]=h.tgtVel[2]+to[2]*h.top;
    if(follow && PlayerInLine(pos,aim)) {
        const float tangent[3]={to[2],0,-to[0]};
        const float toPlayer[3]={player.pos[0]-aim[0],0,player.pos[2]-aim[2]};
        const float away=Dot2(tangent,toPlayer)>0.0f ? -kSidestep : kSidestep;
        vel[0]+=tangent[0]*away;vel[2]+=tangent[2]*away;
    }
    return horiz;
}

// Extending: to its extension point at full speed. Returns how far it is.
float Extend(const Heli& h,const float* pos,float* vel) noexcept {
    const float e[3]={h.extendTo[0]-pos[0],0,h.extendTo[2]-pos[2]};
    const float off=std::sqrt(Dot2(e,e));
    vel[0]=vel[1]=vel[2]=0.0f;
    if(off>0.1f){vel[0]=e[0]/off*h.top;vel[2]=e[2]/off*h.top;}
    return off;
}

// Circle `centre` (moving at `cv`) `r` metres out, counterclockwise in atan2(x, z) at `speed`: the
// tangent plus kRadialGain m/s per metre off the radius, at most its top speed in or out, so from farther
// than 2r it just closes at full speed. Returns how far it is off the radius.
float Circle(const Heli& h,const float* pos,const float* fwd,const float* centre,const float* cv,float r,float speed,float* vel) noexcept {
    float out[3]={pos[0]-centre[0],0,pos[2]-centre[2]};
    float dist=std::sqrt(Dot2(out,out));
    if(dist<1.0f){out[0]=-fwd[0];out[2]=-fwd[2];dist=1.0f;}
    else{out[0]/=dist;out[2]/=dist;}
    const float along=dist<2.0f*r ? speed : 0.0f;
    const float radial=Clamp((r-dist)*kRadialGain,-h.top,h.top);
    vel[0]=cv[0]+out[2]*along+out[0]*radial;vel[1]=0;vel[2]=cv[2]-out[0]*along+out[2]*radial;
    return std::fabs(dist-r);
}

// Guard orbit: a guard heli (HeliCalled) circles its post Cfg().heliGuardRadius out at Cfg().heliGuardSpeed (at
// most kGuardTopShare of its top speed) instead of hovering over it, counterclockwise like Circle, nose along
// the circle (Fly faces the way it flies), so the 410's door gun on the inside of the turn bears on the post
// all the way round (a pylon turn). It enters the circle from wherever it is: from beyond 2r it closes
// straight in, between 2r and r the tangent speed fades in, so it curves onto the circle instead of meeting
// it head on. Guard helis on one post (within kSamePost) share the circle out evenly: each trails the first
// by its share, speeding up or slowing down kPhaseGain per rad (as the player orbit does). Engaged, the 410
// keeps orbiting, but the centre moves from the post toward the target until the target lies kGuardBear of
// the radius from it (60-180 m from the heli at the default radius, well inside its door guns' reach); the
// centre moves at most kCentreSpeed, so a new target does not jerk the circle. The 506 and 409, whose guns
// are along the nose, fly their gun runs as before and come back to the circle (see Fly).
constexpr float kGuardTopShare=0.8f,kSamePost=30.0f,kGuardBear=0.5f,kCentreSpeed=10.0f;
struct Orbit { float dist,angle,want,speed; int place,count; };

// Where the guard orbit's centre should be: the post, moved toward `aim` (engaged 410, or nullptr) so `aim`
// lies kGuardBear * radius from it. Returns how far it moved off the post.
float OrbitCentre(const Heli& h,const float* aim,float* centre) noexcept {
    std::memcpy(centre,h.post,12);
    if(!aim)return 0.0f;
    const float d[3]={aim[0]-h.post[0],0,aim[2]-h.post[2]};
    const float len=std::sqrt(Dot2(d,d)),shift=len-Cfg().heliGuardRadius*kGuardBear;
    if(shift<=0.0f || len<0.1f)return 0.0f;
    centre[0]+=d[0]/len*shift;centre[2]+=d[2]/len*shift;
    return shift;
}

Orbit GuardOrbit(Heli& h,const float* pos,const float* fwd,const float* centre,float dt,ULONGLONG ms,float* vel) noexcept {
    float cv[3]={0,0,0};
    if(!h.orbitSet){std::memcpy(h.orbitCentre,centre,12);h.orbitSet=true;}
    else {
        float m[3]={centre[0]-h.orbitCentre[0],0,centre[2]-h.orbitCentre[2]};
        Limit2(m,kCentreSpeed*dt);
        h.orbitCentre[0]+=m[0];h.orbitCentre[1]=centre[1];h.orbitCentre[2]+=m[2];
        cv[0]=m[0]/dt;cv[2]=m[2]/dt;
    }
    const float r=Cfg().heliGuardRadius;
    float out[3]={pos[0]-h.orbitCentre[0],0,pos[2]-h.orbitCentre[2]};
    float dist=std::sqrt(Dot2(out,out));
    if(dist<1.0f){out[0]=-fwd[0];out[2]=-fwd[2];dist=1.0f;}
    else{out[0]/=dist;out[2]/=dist;}
    Orbit o{dist,std::atan2(out[0],out[2]),0.0f,Cfg().heliGuardSpeed,0,0};
    if(o.speed>h.top*kGuardTopShare)o.speed=h.top*kGuardTopShare;
    if(o.speed<1.0f)o.speed=1.0f;
    o.want=o.angle;
    const Heli* first=nullptr;
    for(const auto& g:helis) {
        if(!g.ref || ms-g.seen>2000 || !Guard(g) || Leaving(g) || Dist2(g.post,h.post)>kSamePost)continue;
        if(!first)first=&g;
        if(&g==&h)o.place=o.count;
        ++o.count;
    }
    if(first && first!=&h && o.count>1) {
        const float fo[3]={first->pos[0]-h.orbitCentre[0],0,first->pos[2]-h.orbitCentre[2]};
        o.want=Wrap(std::atan2(fo[0],fo[2])-2.0f*kPi*static_cast<float>(o.place)/static_cast<float>(o.count));
        o.speed*=1.0f+Clamp(Wrap(o.want-o.angle)*kPhaseGain,-kPhaseMax,kPhaseMax);
    }
    const float along=o.speed*Clamp((2.0f*r-dist)/r,0.0f,1.0f);
    const float radial=Clamp((r-dist)*kRadialGain,-h.top,h.top);
    vel[0]=cv[0]+out[2]*along+out[0]*radial;vel[1]=0;vel[2]=cv[2]-out[0]*along+out[2]*radial;
    Limit2(vel,h.top);
    return o;
}

// The weapons in the pilot's seat (seat 0): the gun (fastest straight round), the homing missile
// (LockonType 1) and the straight rockets (slow, accelerating rounds). Refills an emptied one (see
// kReloadGunMs). Reads the gun's round speed and drop for the lead.
struct Loadout { float gunSpeed,gunGravity,rocketGravity; bool gun,missile,rockets; std::int32_t ammo[4],rocketAmmo;
                 const unsigned char* gunWeapon;    // the fastest gun (its barrel: the 409's turret)
                 const unsigned char* store; };     // the unguided store (see kStoreHolder), or null
// Whether holder `i` of a heli of type `t` is the store: holder 2 of a strafing nose-gun type, not homing.
bool IsStore(const HeliType* t,std::uint64_t i,bool homing) noexcept {
    return t && i==kStoreHolder && !homing && t->guns==Guns::nose && t->attack==Attack::strafe;
}
Loadout Arms(Heli& h,unsigned char* v,ULONGLONG ms) noexcept {
    Loadout l{kBulletSpeed,0.0f,1.0f,false,false,false,{-1,-1,-1,-1},0,nullptr,nullptr};
    if(SeatCount(v)==0)return l;
    const auto seat=SeatAt(v,0);
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(count>8 || !Readable(holders,count*8))return l;
    float best=0.0f;
    for(std::uint64_t i=0;i<count && i<4;++i) {
        if(!Readable(holders[i],kHolderWeapon+8))continue;
        const auto weapon=At<unsigned char*>(holders[i],kHolderWeapon);
        if(!Readable(weapon,kWeaponAmmo+4,true))continue;
        auto& arm=h.arms[i];
        const std::int32_t ammo=At<std::int32_t>(weapon,kWeaponAmmo);
        if(arm.weapon!=weapon){arm.weapon=weapon;arm.full=ammo;arm.emptyAt=0;}
        if(ammo>arm.full)arm.full=ammo;
        const float speed=At<float>(weapon,kWeaponSpeed)*60.0f,gravity=At<float>(weapon,kWeaponGravity);
        const bool homing=At<std::int32_t>(weapon,kWeaponLockon)==kHoming,rocket=!homing && speed<120.0f;
        const bool store=IsStore(h.type,i,homing);
        if(ammo<=0 && arm.full>0 && !h.called) {
            if(!arm.emptyAt)arm.emptyAt=ms;
            else if(ms-arm.emptyAt>((homing || rocket || store) ? kReloadAltMs : kReloadGunMs)) {
                Put<std::int32_t>(weapon,kWeaponAmmo,arm.full);arm.emptyAt=0;
                if(Cfg().debug)Log("HELI v=%p reloaded weapon %llu (%p) to %d",v,static_cast<unsigned long long>(i),weapon,arm.full);
            }
        } else arm.emptyAt=0;
        l.ammo[i]=ammo;
        if(store)l.store=weapon;
        else if(homing)l.missile=true;
        else if(rocket){l.rockets=true;l.rocketAmmo+=ammo>0 ? ammo : 0;if(std::isfinite(gravity))l.rocketGravity=gravity;}
        else if(std::isfinite(speed) && speed>best) {
            best=speed;l.gun=true;l.gunSpeed=speed;l.gunGravity=std::isfinite(gravity) && gravity>0.0f ? gravity : 0.0f;
            l.gunWeapon=weapon;
        }
    }
    return l;
}

// No weapon on any of its holders nor its doors: the X-Morph transport helicopter (pylib/xm_heli.py weapon_paths: its
// holders' entries empty, the 506 builds nothing on them). It engages nothing; it flies its orders and its squads.
bool Unarmed(const Heli& h,const Loadout& l) noexcept {
    if(l.gun || l.missile || l.rockets || l.store)return false;
    for(const auto& d:h.doors)if(d.weapon)return false;
    return true;
}

// Seconds the 409's rocket takes to fly `d` metres (see kRocketStart).
float RocketTime(float d) noexcept {
    return (-kRocketStart+std::sqrt(kRocketStart*kRocketStart+2.0f*kRocketAccel*d))/kRocketAccel/60.0f;
}

// Where to point to hit `aim` moving at `tv`: `time(d)` seconds of flight to d metres, falling
// gravity * kGravity on the way (twice over: the lead point moves the flight time).
template<class F> void LeadPoint(const float* pos,const float* aim,const float* tv,float gravity,F time,float* out) noexcept {
    std::memcpy(out,aim,12);
    for(int pass=0;pass<2;++pass) {
        const float d[3]={out[0]-pos[0],out[1]-pos[1],out[2]-pos[2]};
        const float t=time(std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]));
        for(int i=0;i<3;++i)out[i]=aim[i]+tv[i]*t;
        out[1]+=0.5f*gravity*kGravity*t*t;
    }
}

// Obstacle avoidance, applied to the wanted velocity and height of every mode but landing:
// - the height stays kGroundClear over the ground below and over whatever lies kLookAhead seconds ahead
//   (a ray down from high above that point finds hill tops and roofs alike);
// - a ray straight along the way it flies (and two kAvoidSide to the sides) finds walls: the speed into
//   one is cut to what stops it kAvoidStop short, the height goes kRoofClear over the wall's top, and it
//   veers to the clearer side.
// All those rays leave the body centre with no width, so on top of them the rotor keeps its radius plus a margin
// off the walls all round (rotor_clear.h), in every mode (landing too, without its climb), and the stop short of
// a wall ahead counts from the disc's edge, not the centre.
constexpr float kLookAhead=3.0f,kLookMin=25.0f,kAvoidSide=0.52f;   // s; m; rad (30 deg)
constexpr float kGroundClear=6.0f,kRoofClear=10.0f,kRoofProbe=150.0f,kAvoidStop=12.0f,kAvoidSteer=8.0f;
static_assert(rotorclear::kOverRoof==kGroundClear,"rotor_clear.h climbs over a wall as Avoid over the ground");
// metres to the wall ahead and over the ground (-1: none seen); for the log, the roof ahead and the
// nearest hit of any kind there with its flags (-1e9: none); the rotor's clearance (rotor_clear.h)
struct Avoidance { float ahead,clear,roof,anyRoof; std::uint32_t anyFlags; rotorclear::Result rotor; };

float RoofBelow(const float* at,float top,bool any=false,std::uint32_t* flags=nullptr) noexcept {
    const float a[3]={at[0],top,at[2]},b[3]={at[0],top-kRoofProbe*2.0f,at[2]};
    float hit[3];
    return CastRay(a,b,hit,any,flags)>=0.0f ? hit[1] : -1e9f;
}

// Combined map + giant monster/carrier hull ray for NPC helicopter avoidance: nearest surface wins.
float HeliObstacleRay(const float* a,const float* b,const void* self,float* hit=nullptr,float* normal=nullptr,
                      obstacle::HullHit* hullOut=nullptr) noexcept {
    float mapHit[3]{},mapNorm[3]{};
    std::uint32_t mapBody=0;
    const float mapDist=CastRay(a,b,mapHit,false,nullptr,kMapLayer,mapNorm,&mapBody);
    obstacle::HullHit hull{};
    const float hullDist=AircraftObstacleRayExWithMap(a,b,self,nullptr,mapDist,mapHit,mapNorm,mapBody,&hull);
    if(hullDist>=0.0f && (mapDist<0.0f || hullDist<=mapDist)) {
        if(hit)std::memcpy(hit,hull.point,12);
        if(normal) {
            if(hull.hasNormal)std::memcpy(normal,hull.normal,12);
            else {normal[0]=normal[1]=normal[2]=0.0f;}
        }
        if(hullOut)*hullOut=hull;
        return hullDist;
    }
    if(hullOut)*hullOut=obstacle::HullHit{};
    if(mapDist>=0.0f) {
        if(hit)std::memcpy(hit,mapHit,12);
        if(normal)std::memcpy(normal,mapNorm,12);
    }
    return mapDist;
}

// The rotor's clearance (rotor_clear.h) on both map geometry and giant monster/carrier hulls: last, so no push
// before it sends the blades into a wall or ship shell.
rotorclear::Result RotorClear(const void* self,const float* pos,const float* vel,float rotor,float stopDecel,float* want,
                              float* height,bool climb,float push) noexcept {
    const float top=(pos[1]>*height ? pos[1] : *height)+kRoofProbe;
    return rotorclear::Clear(pos,vel,rotor,stopDecel,want,height,climb,
        [self](const float* a,const float* b,float* hit,float* normal) noexcept {
            return HeliObstacleRay(a,b,self,hit,normal);
        },
        [self,top,pos](const float* at) noexcept {
            float roof=RoofBelow(at,top);
            const float a[3]={at[0],top,at[2]},b[3]={at[0],pos[1]-40.0f,at[2]};
            obstacle::HullHit hull{};
            if(AircraftObstacleRayEx(a,b,self,nullptr,&hull)>=0.0f && (!hull.hasBox || hull.box[1]<=pos[1]+2.0f)) {
                const float hullTop=hull.hasBox ? hull.box[4] : hull.point[1];
                if(hullTop>roof)roof=hullTop;
            }
            return roof;
        },push);
}

Avoidance AvoidMap(const void* self,const float* pos,const float* vel,float* want,float* height,bool land,float stopDecel,
                   float rotor,bool logDue) noexcept {
    Avoidance r{-1.0f,-1.0f,-1e9f,-1e9f,0,{-1.0f,{0.0f,0.0f},0,-1e9f}};
    // Landing uses the downward hit only for FlyLog. SenseFrame still checks contact
    // and Avoid still runs the rotor wall rays on every step, including low rescues.
    if(land && !logDue)return r;
    const float down[3]={pos[0],pos[1]-kRoofProbe*2.0f,pos[2]};
    float hit[3];
    if(CastRay(pos,down,hit)>=0.0f) {
        r.clear=pos[1]-hit[1];
        if(!land && *height<hit[1]+kGroundClear)*height=hit[1]+kGroundClear;
    }
    if(land)return r;
    // The way it flies: where it wants to go, or where it drifts.
    float dir[3]={want[0],0,want[2]};
    if(Dot2(dir,dir)<4.0f){dir[0]=vel[0];dir[2]=vel[2];}
    const float dl=std::sqrt(Dot2(dir,dir));
    if(dl<2.0f)return r;
    dir[0]/=dl;dir[2]/=dl;
    const float speed=std::sqrt(Dot2(vel,vel));
    const float look=speed*kLookAhead>kLookMin ? speed*kLookAhead : kLookMin;
    const float top=(pos[1]>*height ? pos[1] : *height)+kRoofProbe;
    const float ahead[3]={pos[0]+dir[0]*look,0,pos[2]+dir[2]*look};
    float roof=RoofBelow(ahead,top);
    {
        const float topPt[3]={ahead[0],top,ahead[2]},botPt[3]={ahead[0],pos[1]-40.0f,ahead[2]};
        obstacle::HullHit hullRoof{};
        if(AircraftObstacleRayEx(topPt,botPt,self,nullptr,&hullRoof)>=0.0f && (!hullRoof.hasBox || hullRoof.box[1]<=pos[1]+2.0f)) {
            const float hullTop=hullRoof.hasBox ? hullRoof.box[4] : hullRoof.point[1];
            if(hullTop>roof)roof=hullTop;
        }
    }
    r.roof=roof;
    if(logDue)r.anyRoof=RoofBelow(ahead,top,true,&r.anyFlags);
    if(*height<roof+kGroundClear)*height=roof+kGroundClear;
    // Walls & giant monster/carrier hulls: straight ahead and to both sides.
    float dist[3];
    obstacle::HullHit centerHull{};
    for(int i=0;i<3;++i) {
        const float a=static_cast<float>(i-1)*kAvoidSide,c=std::cos(a),s=std::sin(a);
        const float d[3]={dir[0]*c+dir[2]*s,0,dir[2]*c-dir[0]*s};
        const float end[3]={pos[0]+d[0]*look,pos[1],pos[2]+d[2]*look};
        dist[i]=HeliObstacleRay(pos,end,self,i==1 ? hit : nullptr,nullptr,i==1 ? &centerHull : nullptr);
    }
    const float centre=dist[1];
    bool hullDetourApplied=false;
    if(centre>=0.0f) {
        r.ahead=centre;
        const float room=centre-kAvoidStop-rotor;   // from the disc's edge
        const float allowed=room>0.0f ? std::sqrt(2.0f*stopDecel*room) : 0.0f;
        const float into=Dot2(want,dir);
        if(into>allowed){want[0]-=dir[0]*(into-allowed);want[2]-=dir[2]*(into-allowed);}
        if(centerHull.hasBox) {
            const float groundY=r.clear>=0.0f ? pos[1]-r.clear : -1e9f;
            const bool floatingAbove=groundY>-1e8f && centerHull.box[1]-groundY>30.0f && pos[1]<centerHull.box[1]+5.0f;
            if(floatingAbove) {
                const float underCap=centerHull.box[1]-rotor-6.0f;
                if(*height>underCap && underCap>groundY+kGroundClear)*height=underCap;
            } else if(centerHull.box[4]-pos[1]<35.0f) {
                if(*height<centerHull.box[4]+kRoofClear)*height=centerHull.box[4]+kRoofClear;
            }
            // Steer cleanly toward the nearer outer horizontal edge of the wide hull instead of sliding on its center.
            const float rx=dir[2],rz=-dir[0];
            const float cx=0.5f*(centerHull.box[0]+centerHull.box[3]),cz=0.5f*(centerHull.box[2]+centerHull.box[5]);
            const float relCross=(pos[0]-cx)*rx+(pos[2]-cz)*rz;
            const float side=relCross>=0.0f ? 1.0f : -1.0f;
            const float push=18.0f*(1.0f-centre/look);
            want[0]+=rx*side*push;want[2]+=rz*side*push;
            hullDetourApplied=true;
        } else {
            const float beyond[3]={hit[0]+dir[0]*3.0f,0,hit[2]+dir[2]*3.0f};
            const float wall=RoofBelow(beyond,top);
            if(*height<wall+kRoofClear)*height=wall+kRoofClear;
        }
    }
    // Veer to the clearer side (a side with no hit is clear for the whole look).
    const float left=dist[0]<0.0f ? look : dist[0],rightSide=dist[2]<0.0f ? look : dist[2];
    if(!hullDetourApplied && (centre>=0.0f || left<look || rightSide<look)) {
        const float side=left>rightSide ? -1.0f : 1.0f;   // -1: toward the first ray (negative angle)
        const float s=std::sin(side*kAvoidSide*3.0f),c=std::cos(side*kAvoidSide*3.0f);   // 90 deg off
        const float perp[3]={dir[0]*c+dir[2]*s,0,dir[2]*c-dir[0]*s};
        const float nearest=centre>=0.0f ? centre : (left<rightSide ? left : rightSide);
        const float push=kAvoidSteer*(1.0f-nearest/look);
        want[0]+=perp[0]*push;want[2]+=perp[2]*push;
    }
    return r;
}

// `rotor`: its rotor's radius (HeliType::rotor). Landing (and low over the sea) it keeps its blades off the walls but
// does not climb over them; `push`: the share of the rotor's push out of them it takes (rotorclear::PushShare: none
// landing or lifting off).
Avoidance Avoid(const void* self,const float* pos,const float* vel,float* want,float* height,bool land,float stopDecel,
                float rotor,float push,bool logDue) noexcept {
    if(!Cfg().heliAvoid || !rayOk)return Avoidance{-1.0f,-1.0f,-1e9f,-1e9f,0,{-1.0f,{0.0f,0.0f},0,-1e9f}};
    Avoidance r=AvoidMap(self,pos,vel,want,height,land,stopDecel,rotor,logDue);
    r.rotor=RotorClear(self,pos,vel,rotor,stopDecel,want,height,!land,push);
    return r;
}

// ---- 410 door guns ----
// Gun i (0 left, 1 right) belongs to seat i+1 and trigger i (layout.h kHolders: veh+0x638, stride 0x48: +8 the
// weapon's weak_ptr control block, +0x10 the weapon). The stock input (slot 55, 0x64E080) fills block i at
// veh+0x2030+i*0x20 from that seat's rider, zeros for an empty seat: +0 yaw input, +4 pitch input, +0x10
// the trigger byte. Slot 57 (0x64D870) hands each block to its seat's aim (seat+0xE0, the tanks'
// VehicleWeaponAim: axes at +0x10, stride 0x40, {min, max, angle}; an axis turns input x k rad per frame)
// and pulls the trigger (0x62C000) while the byte is set. Writing the block after the stock input aims and
// fires an unmanned door gun, and DoorGunUser lets its rounds out. The aim is closed on the real barrel
// (the muzzle frame fire builds, see Barrel) with one sign per axis (axis angle vs geometric angle)
// learned from how the barrel moves, as EDF6AutoTurret's tank gunners do; an axis held at a stop with the
// error not closing for kStuckMs flips its sign too.
constexpr std::size_t kDoorBlock=0x2030,kDoorStride=0x20,kDoorPull=0x10;
// The seat aim's axes (kSeatAim, kAimAxes, ...): common/edf/layout.h.
// The muzzles: common/edf/weapon.h (MuzzleWorld, MuzzleFrame, MeanMuzzle). kBoneRows: a bone record's world rows.
constexpr std::size_t kBoneRows=0xB0;
constexpr float kMuzzleReach=30.0f;   // m: a muzzle farther than this from the vehicle is garbage
constexpr float kAxisMargin=0.03f;    // rad past a stop still counted as reachable
constexpr float kTurnPerInput=1.1f/60.0f,kTurnMin=0.2f/60.0f,kTurnMax=6.0f/60.0f,kSettleFrames=6.0f;
constexpr float kDoorRange=450.0f;    // m: farther than this (or the round's reach) it does not shoot
constexpr float kDoorMin=15.0f;       // m: nothing closer to the muzzle
constexpr float kDoorCone=0.026f;     // rad (1.5 deg), widened up close so kHitRadius at the target still counts
constexpr float kDoorHold=2.0f;       // a firing gun keeps firing until it is this many cones off
constexpr float kDoorSlew=60.0f,kDoorKeep=50.0f,kDoorShare=30.0f;   // target score: m per rad to turn, m off for the current and the pilot's
constexpr ULONGLONG kStuckMs=1000;

float Dot3(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }

// The vehicle frame: rows right, up, forward, position (veh+0x60).
void ToFrame(const unsigned char* v,const float* w,float* out) noexcept {
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    out[0]=Dot3(w,m);out[1]=Dot3(w,m+4);out[2]=Dot3(w,m+8);
}

// Geometric yaw (round the vehicle's up, toward its right) and elevation of a vehicle-frame vector.
void Angles(const float* local,float* geo) noexcept {
    geo[0]=std::atan2(local[0],local[2]);
    geo[1]=std::atan2(local[1],std::sqrt(local[0]*local[0]+local[2]*local[2]));
}

// The barrel: the mean of the gun's muzzles (edf::MeanMuzzle, at most eight), within reach of the vehicle.
bool Barrel(const unsigned char* v,const unsigned char* weapon,float* pos,float* dir) noexcept {
    if(!edf::MeanMuzzle(weapon,8,pos,dir))return false;
    const float* at=reinterpret_cast<const float*>(v+kPosition);
    const float d[3]={pos[0]-at[0],pos[1]-at[1],pos[2]-at[2]};
    return Dot3(d,d)<kMuzzleReach*kMuzzleReach;
}

// Whether the gun's barrel (the mean of its muzzles) points at `lead` within the fire cone at `dist`.
bool TurretOn(const unsigned char* v,const unsigned char* gun,const float* lead,float dist) noexcept {
    float at[3],dir[3];
    if(!gun || !Barrel(v,gun,at,dir))return false;
    float to[3]={lead[0]-at[0],lead[1]-at[1],lead[2]-at[2]};
    const float l=std::sqrt(Dot3(to,to));
    if(l<1.0f)return true;
    const float off=std::acos(Clamp(Dot3(to,dir)/l,-1.0f,1.0f))*180.0f/kPi;
    const float wide=dist>1.0f ? std::atan(kHitRadius/dist)*180.0f/kPi : 90.0f;
    return off<(wide>Cfg().heliFireCone ? wide : Cfg().heliFireCone);
}

// A door gun's axes this frame and where its barrel points (geometric, vehicle frame).
struct DoorAim { float angle[2],lo[2],hi[2],barrel[2],sign[2]; };

// The geometric error from the barrel to `p` (from the muzzle `from`) and the axis angles that close it;
// false when an axis cannot get there.
bool Reach(const unsigned char* v,const DoorAim& a,const float* from,const float* p,float* err,float* axis) noexcept {
    const float d[3]={p[0]-from[0],p[1]-from[1],p[2]-from[2]};
    float local[3],want[2];
    ToFrame(v,d,local);Angles(local,want);
    err[0]=Wrap(want[0]-a.barrel[0]);err[1]=want[1]-a.barrel[1];
    bool ok=true;
    for(int i=0;i<2;++i) {
        axis[i]=a.angle[i]+a.sign[i]*err[i];
        ok=ok && axis[i]>=a.lo[i]-kAxisMargin && axis[i]<=a.hi[i]+kAxisMargin;
    }
    return ok;
}

// Writes door gun i's block: aims it at the best enemy it can reach (the pilot's target preferred) with
// lead for its round, and pulls while on it. `hold`: aim but never fire.
// `g` the gun's state, `share` the pilot's target (preferred; none under a player pilot), `refill` an emptied gun
// refilled after kReloadGunMs (the NPC heli's own, as Arms does; not a called heli's, not a player's heli).
void DoorGun(Door& g,const ObjRef& share,bool refill,unsigned char* v,int i,bool hold,float dt,ULONGLONG ms) noexcept {
    unsigned char* blk=v+kDoorBlock+i*kDoorStride;
    unsigned char* seat=SeatAt(v,static_cast<unsigned>(i+1));
    // The player's gun: their stick, their trigger; a medic's (MedicGunnerAim): aimed for them at the hurt friend it
    // reaches while there is one, the trigger still theirs (else their stick as it is).
    const bool theirs=SeatRider(seat)==Rider::player;
    if(AnyPlayerIn(seat) && !theirs){g.prevValid=false;return;}   // remote players own their gun input
    if(theirs && !Cfg().medicGunnerAim){g.prevValid=false;return;}
    const auto triggers=At<unsigned char*>(v,kHolders);
    if(At<std::uint64_t>(v,kHolderCount)<=static_cast<std::uint64_t>(i) || !Readable(triggers+i*kHolderStride,kHolderStride))return;
    const auto trigger=triggers+i*kHolderStride;
    const auto ctrl=At<const unsigned char*>(trigger,kHolderCtrl);
    if(!ctrl || !Readable(ctrl,0x10) || At<std::int32_t>(ctrl,8)==0)return;
    const auto weapon=At<unsigned char*>(trigger,kHolderWeapon);
    if(!Readable(weapon,kWeaponAmmo+4,true))return;
    const bool heals=HealingGun(weapon);
    if(theirs && !heals){g.prevValid=false;return;}
    float gp[3],gd[3];
    if(!Barrel(v,weapon,gp,gd))return;
    // No weapon of the helis reloads: refill an emptied gun as Arms does.
    const std::int32_t ammo=At<std::int32_t>(weapon,kWeaponAmmo);
    if(g.weapon!=weapon || g.weaponCtrl!=ctrl){g.weapon=weapon;g.weaponCtrl=ctrl;g.full=ammo;g.emptyAt=0;}
    if(ammo>g.full)g.full=ammo;
    g.ammo=ammo;g.ammoFrame=GameFrame();   // what LeaveReason counts (it never reads the weapon itself)
    if(ammo<=0 && g.full>0 && refill) {
        if(!g.emptyAt)g.emptyAt=ms;
        else if(ms-g.emptyAt>kReloadGunMs){Put<std::int32_t>(weapon,kWeaponAmmo,g.full);g.emptyAt=0;}
    } else g.emptyAt=0;
    // The axes, and the sign of each learned from the barrel's own motion.
    DoorAim a{};
    const auto axes=seat+kSeatAim+kAimAxes;
    float local[3];ToFrame(v,gd,local);Angles(local,a.barrel);
    for(int k=0;k<2;++k) {
        a.angle[k]=At<float>(axes+k*kAxisStride,kAxisAngle);
        a.lo[k]=At<float>(axes+k*kAxisStride,kAxisMin);a.hi[k]=At<float>(axes+k*kAxisStride,kAxisMax);
        if(!std::isfinite(a.angle[k]+a.lo[k]+a.hi[k]+a.barrel[k]) || a.lo[k]>a.hi[k])return;
        if(g.sign[k]==0.0f)g.sign[k]=k==0 ? 1.0f : -1.0f;   // the tank gunners' signs, until learned
        if(g.prevValid) {
            const float moved=a.angle[k]-g.axisPrev[k];
            const float turned=k==0 ? Wrap(a.barrel[k]-g.barrelPrev[k]) : a.barrel[k]-g.barrelPrev[k];
            const float ratio=std::fabs(moved)>0.002f ? turned/moved : 0.0f;
            if(std::fabs(ratio)>0.3f && std::fabs(ratio)<3.0f)g.sign[k]+=0.2f*((ratio>0.0f ? 1.0f : -1.0f)-g.sign[k]);
            if(std::fabs(g.in[k])>0.15f) {
                const float rate=moved/g.in[k];
                if(rate>kTurnMin && rate<kTurnMax)g.k[k]+=0.05f*(rate-g.k[k]);
            }
        }
        if(g.k[k]<=0.0f)g.k[k]=kTurnPerInput;
        a.sign[k]=g.sign[k]>=0.0f ? 1.0f : -1.0f;
    }
    // The target: the cheapest enemy in reach, the current one and the pilot's counting nearer (a healing gun: the cheapest
    // hurt friend, the most hurt counting nearer; see Medic).
    const float speed=At<float>(weapon,kWeaponSpeed)*60.0f;
    const float reach=At<float>(weapon,kWeaponSpeed)*static_cast<float>(At<std::int32_t>(weapon,kWeaponAlive));
    const float range=std::isfinite(reach) && reach>0.0f && reach<kDoorRange ? reach : kDoorRange;
    float gravity=At<float>(weapon,kWeaponGravity);
    if(!std::isfinite(gravity) || gravity<0.0f)gravity=0.0f;
    const void* best=nullptr;float bestScore=0.0f,bestAt[3]{};
    const enemypoints::HelicopterFilter flight{{gp,nullptr,0.0f,g.target.obj,share.obj,&best,&bestScore},
        nullptr,0.0f,nullptr,range};
    if(std::isfinite(speed) && speed>1.0f)
        ForEachTarget(heals,v,flight,[&](const void* object,const float* p,float extra,auto&& held) noexcept {
            const float d[3]={p[0]-gp[0],p[1]-gp[1],p[2]-gp[2]};
            const float dist=std::sqrt(Dot3(d,d));
            float err[2],axis[2];
            if(dist>range || dist<kDoorMin)return;
            const bool keep=g.target.Is(object),same=share.Is(object);
            float lower=dist+extra;
            if(keep)lower-=kDoorKeep;
            if(same)lower-=kDoorShare;
            if((best && lower>=bestScore) || !Reach(v,a,gp,p,err,axis))return;
            float score=dist+extra+(std::fabs(err[0])+std::fabs(err[1]))*kDoorSlew;
            if(keep)score-=kDoorKeep;
            if(same)score-=kDoorShare;
            if(best && score>=bestScore)return;
            if(held())return;
            best=object;bestScore=score;std::memcpy(bestAt,p,12);
        });
    float in[2]={0,0},err[2]={0,0},axis[2]={a.angle[0],a.angle[1]},lead[3]{},dist=0.0f;
    bool fire=false;
    if(best) {
        TrackVelocity(g.tgtPrev,g.tgtVel,bestAt,dt,40.0f,!g.target.Is(best));
        g.target=ObjRef::Of(best);
        LeadPoint(gp,bestAt,g.tgtVel,gravity,[speed](float d) noexcept { return d/speed; },lead);
        Reach(v,a,gp,lead,err,axis);
        const float d[3]={lead[0]-gp[0],lead[1]-gp[1],lead[2]-gp[2]};
        dist=std::sqrt(Dot3(d,d));
        for(int k=0;k<2;++k) {
            axis[k]=Clamp(axis[k],a.lo[k],a.hi[k]);
            in[k]=Clamp((axis[k]-a.angle[k])/(g.k[k]*kSettleFrames),-1.0f,1.0f);
            // Held at a stop, the error not closing: the sign is wrong (see the header).
            const bool atStop=a.angle[k]<=a.lo[k]+0.02f || a.angle[k]>=a.hi[k]-0.02f;
            if(atStop && std::fabs(err[k])>0.2f) {
                if(!g.stuckAt[k])g.stuckAt[k]=ms;
                else if(ms-g.stuckAt[k]>kStuckMs){g.sign[k]=-g.sign[k];g.stuckAt[k]=0;Log("GUNNER410 v=%p gun=%d axis %d stuck at a stop: sign flipped",v,i,k);}
            } else g.stuckAt[k]=0;
        }
        const float wide=dist>1.0f ? std::atan(kHitRadius/dist) : 1.0f;
        const float cone=(wide>kDoorCone ? wide : kDoorCone)*(g.firing ? kDoorHold : 1.0f);
        // A healing round onto the player is the point; one past an enemy is not (see Medic).
        fire=!hold && !theirs && Cfg().heliFire && std::fabs(err[0])<cone && std::fabs(err[1])<cone && dist>kDoorMin &&
             (heals ? !EnemyInLine(v,weapon,gp,lead) : !PlayerInLine(gp,lead) && !HoldFire(v,best,gp,speed,gravity*kGravity));
    } else g.target=ObjRef{};
    if(theirs && !best){g.prevValid=false;return;}   // nobody to heal: their own aim
    Put<float>(blk,0,in[0]);Put<float>(blk,4,in[1]);
    if(!theirs)blk[kDoorPull]=fire ? 1 : 0;
    g.firing=fire;
    for(int k=0;k<2;++k){g.in[k]=in[k];g.axisPrev[k]=a.angle[k];g.barrelPrev[k]=a.barrel[k];}
    g.prevValid=true;
    if(Cfg().debug && ms-g.loggedAt>1000) {
        g.loggedAt=ms;
        Log("GUNNER410 v=%p gun=%d%s t=%p dist=%.0f barrel=(%.2f,%.2f) err=(%.3f,%.3f) axis=(%.2f,%.2f)->(%.2f,%.2f) lim=(%.2f..%.2f, %.2f..%.2f) sign=(%+.0f,%+.0f) k=(%.4f,%.4f) in=(%.2f,%.2f) fire=%d ammo=%d",
            v,i,heals ? (theirs ? " (heals, player's)" : " (heals)") : "",best,dist,a.barrel[0],a.barrel[1],err[0],err[1],a.angle[0],a.angle[1],axis[0],axis[1],a.lo[0],a.hi[0],a.lo[1],a.hi[1],
            a.sign[0],a.sign[1],g.k[0],g.k[1],in[0],in[1],fire,ammo);
        // A medic's: the friend's HP now, a line a second (whether the rounds heal shows as it rising).
        const auto friendObj=static_cast<const unsigned char*>(best);
        if(heals && friendObj && Readable(friendObj,kHp+4))
            Log("MEDIC v=%p gun=%d friend=%p hp %.0f/%.0f",v,i,best,At<float>(friendObj,kHp),At<float>(friendObj,kHpMax));
    }
}

bool doorOk=false;   // the 410 layout DoorGun writes matched and its weapon-user hook is in (InstallDoorGuns)

// A called heli leaving: away from the player (or on along its heading) past where it is deleted (support_arrival.h
// ArrivalAircraftGoneAt: past the player's draw distance, as the square allows) by kLeaveBeyond, kLeaveClimb higher;
// deleted there, or in a cloud, or kLeaveMaxMs after it left (logged: never flown about for ever). Before 2026-12-12 it
// was deleted 1 km from the player, in plain sight on any draw distance past that.
constexpr float kLeaveBeyond=300.0f,kLeaveClimb=60.0f;
constexpr ULONGLONG kLeaveMaxMs=120000;
constexpr float kLeaveHp=0.25f;
void StartLeave(Heli& h,const float* pos,const float* fwd,const char* why) noexcept {
    float d[3]={pos[0]-player.pos[0],0.0f,pos[2]-player.pos[2]};
    float l=std::sqrt(Dot2(d,d));
    if(!player.at || l<1.0f){d[0]=fwd[0];d[2]=fwd[2];l=std::sqrt(Dot2(d,d));}
    if(l<1e-3f){d[0]=0.0f;d[2]=1.0f;l=1.0f;}
    // Out of any phase but its way out (heliphase leave): a ferry is let go with it (a called transport badly hit on its
    // ferry used to keep `ferry` set, flew Mode::land / hold over its drop point instead of away, and HeliFerry(nullptr)
    // could no longer end it: it was leaving).
    if(!Enter(h,heliphase::Event::leave))return;
    const float out=(player.at ? ArrivalAircraftGoneAt(pos,player.pos) : arrival::kGoneLeast)+kLeaveBeyond;
    h.hold[0]=pos[0]+d[0]/l*out;h.hold[1]=pos[1]+kLeaveClimb;h.hold[2]=pos[2]+d[2]/l*out;
    h.leftAt=GameMs();h.target=ObjRef{};h.extend=false;
    Log("HELI v=%p %s: leaving towards (%.0f,%.0f)",h.ref.obj,why,h.hold[0],h.hold[2]);
}

// Why a called heli leaves now (see the file comment), or nullptr: the weapons Arms read this frame (`l`) and
// the door guns DoorGun read just now all empty (once any was seen loaded), fuel, damage. No remembered
// weapon is read again: one that was not read through the vehicle just now does not count.
const char* LeaveReason(const Heli& h,const unsigned char* v,const Loadout& l) noexcept {
    if(!h.keep && GameMs()>=h.leaveAt)return "out of fuel";
    const float hp=At<float>(v,kHp),hpMax=At<float>(v,kHpMax);
    if(hpMax>0.0f && hp<hpMax*kLeaveHp)return "damaged";
    bool armed=false;
    std::int32_t left=0;
    for(int i=0;i<4;++i)
        if(h.arms[i].weapon && h.arms[i].full>0 && l.ammo[i]>=0){armed=true;left+=l.ammo[i];}
    for(const auto& d:h.doors)
        if(d.weapon && d.full>0 && GameFrame()-d.ammoFrame<=kAliveFrames){armed=true;left+=d.ammo>0 ? d.ammo : 0;}
    return !h.keep && armed && left==0 ? "out of ammo" : nullptr;
}

// ---- Sea rescue (docs/re/rescue-re.md) ----
// A local player on foot below Cfg().rescueBelow for kWetMs, with a submarine carrier out (SubDeck): this machine
// asks for the support catalog's rescue entry at the swimmer (support_call.h SupportRescueAt, 2026-10-09, the user:
// 「给救援加一个支援目录项，走正规的呼叫支援流程」). The support deployment plans it as any air support (an entry at
// the map's edge, a clear corridor, open sky), makes one Brute (410) in the air there with its real pilot made inside
// it and seated at once, and registers both on every peer; the plugin never makes the heli itself, and nobody
// boards in mid-air. The dispatcher hands the heli over (RescueHeliDeployed) on every machine that made it:
//  - where it is flown (offline, the host): the flight (Rescue): to the player who asked (the requester, by identity:
//    support_net.h SupportTransactionRequester; 2026-10-10), down so the free door seat's riding point is over them,
//    hovering there; aboard, to the deck (ferry), kDeckHover over it until they jump off; then it leaves (StartLeave).
//    The requester gone, dead, ashore, in another vehicle or picked up by another rescue calls it off at once
//    (rescue_logic.h PickupCancel): the reason logged, the heli leaves as support aircraft leave;
//  - on the swimmer's machine: the call (RescueCall): the board button pressed for them (Cfg().rescueAutoBoard, the
//    stock board path 0x56D700, only within the stock reach; else they press it themselves), and when it ends.
// A request that brings no heli (refused, timed out, nothing made) is logged and shown (RescueBanner) and asked
// again kRetryMs later. The player is never moved by the plugin: only the stock boarding seats them, and they get
// off themselves.
// The 410, not the 506: the 506 has one seat (V506_HELI vehicle_riding_position: the driver only), so a
// player boarding it would bump the NPC pilot out and fly it themselves; the 410 has two door gunner seats.
// While it waits it is on team kTeamVehicle (5, nobody's): the stock seat check lets a human of another team
// into a seat only with bit 7 of its masks, which none of the 410's seats have (masks 9 / 15), and the call
// helis are team 2 (friend). Its own team is given back when it leaves (on a peer's copy, by the call).
constexpr float kSeaY=0.0f;            // the sea surface when the water probe is off (SeaAt unknown): about y = 0, a guess
constexpr float kUnderSurface=1.0f;     // in the sea: this far under the water's surface at least
constexpr ULONGLONG kWetMs=1500;       // in the sea this long before a heli is sent
constexpr ULONGLONG kRetryMs=10000;    // after a request brought no heli, or the heli was lost
constexpr ULONGLONG kRequestWaitMs=150000;   // a request whose heli has not come by then failed (support planning: 120 s)
constexpr float kOverHull=15.0f;        // m: over the carrier's hull footprint or this near it (a 410's rotor), not below its deck
constexpr std::size_t kHumanVehicle=0x1548;   // the vehicle a human rides (0x56A3D0 writes it; +0x1550 its control block)
constexpr ULONGLONG kAgainMs=30000;    // after a rescue ended: not another heli each few seconds for one who will not board
constexpr float kRescueApproach=40.0f; // m: farther out it flies kRescueCruise over the sea, nearer it comes down
constexpr float kRescueCruise=20.0f;
constexpr float kSkid=1.5f;            // m: its origin no lower than this over the sea (the 410 box bottom is 0.1 m over it)
constexpr float kSeatAbove=0.5f;       // m: the door seat's riding point this far over the swimmer (or the sea)
constexpr ULONGLONG kBoardTryMs=500,kPickupMs=120000,kDryMs=3000,kOverDeckLogMs=10000;
constexpr DWORD kRescueFuelSec=900;     // support_dispatch.cpp gives the rescue entry the same
constexpr float kDeckHover=8.0f;       // m over the deck it hovers at for the player to jump off
constexpr float kFerrySpeed=15.0f;     // m/s at most while it carries them
constexpr float kHullMargin=80.0f;     // m: lower than the deck and this near the hull it climbs before it closes in
constexpr float kOverDeck=15.0f;
// The stock seat check (CanRideSeat 0x6346D0): a seat's riding point is the MAB point *(seat+0x1E0) (local
// position at record + *(int*)(record+0xC)) on the bone *(seat+0x1E8) (rows +0xB0..+0xE0, as 0x6BB420 builds
// it), and a human whose position is within the point's radius (record+0x10) plus kReachSlack (0x1C36990) of
// it is in reach. The class mask: (human+0x31C & seat+0x34) & seat+0x30, as dwords (0x6346FC).
constexpr std::size_t kSeatPoint=0x1E0,kSeatPointBone=0x1E8,kPointLocal=0xC,kPointRadius=0x10;
constexpr std::size_t kSeatMask=0x30,kSeatClassMask=0x34,kHumanRideMask=0x31C;
constexpr unsigned kReachSlackRva=0x1C36990;
constexpr float kReachSlack=0.5f;
// The board button: 0x59B417 tests human+0xD78 and calls 0x56D700(human): nothing if the human is in a
// vehicle (+0x1550) or in some states (+0x128 bit 0, +0x5D0 bit 2, +0x39C != 0), else a visitor over the
// vehicles (team 5, then the human's side) calls each one's slot 49 (FindSeat) until one gives a seat it may
// take, reserves it and rides (0x5763E0). FindSeat only offers a seat in the reach above.
constexpr unsigned kBoardButton=0x56D700;
const Signature kRescueSignatures[]={
    {kBoardButton,{0x40,0x53,0x48,0x83,0xEC,0x40,0x48,0x8B,0xD9,0x48,0x8B,0x81,0x50,0x15,0x00,0x00},16},
    {0x59B417,{0x44,0x38,0xBB,0x78,0x0D,0x00,0x00,0x74,0x08,0x48,0x8B,0xCB,0xE8,0xD8,0x22,0xFD},16},   // button -> 0x56D700(human)
    {0x572610,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57},16},   // its visitor
    {0x6346FC,{0x8B,0x82,0x1C,0x03,0x00,0x00,0x41,0x23,0x40,0x34,0x41,0x85,0x40,0x30},14},             // class mask
    {0x634726,{0x48,0x89,0x5C,0x24,0x40,0x48,0x8D,0x54,0x24,0x20,0x49,0x8D,0x98,0xE0,0x01,0x00},16},   // seat+0x1E0
    {0x634758,{0xF3,0x0F,0x10,0x58,0x10,0xF3,0x0F,0x58,0x1D,0x2B,0x22,0x60,0x01},13},                  // radius + slack
    {0x6BB420,{0x4C,0x8B,0x01,0x49,0x63,0x40,0x0C,0x42,0x0F,0x10,0x14,0x00,0x48,0x8B,0x41,0x08},16},   // the point
};
bool reachOk=false,boardOk=false;   // the seat reach can be read / the board button can be pressed

// The flight of a rescue heli this machine flies (offline, the host): one a rescue deployment (a player of each
// machine may be in the sea at once).
enum class RescuePhase { none, pickup, ferry };
struct Rescue {
    RescuePhase phase;
    unsigned char* vehicle;
    ObjRef ref;                         // the heli as the deployment handed it over
    ObjRef swimmer;                     // the player (of any machine) it picks up
    ULONGLONG launchFrame,seenFrame;    // the game frame it was handed over in / its input last ran in (HeliFrame; 0: not yet)
    std::int32_t team;                  // the heli's own team, given back when it leaves
    ULONGLONG startedAt,nearAt,dryAt,overDeckAt,loggedAt;
    int seat;
    float seatDist,seatReach;           // the free door seat's riding point to the swimmer, and its stock reach
    // What Fly flies to (RescueGoal): a point and height; `climb`: no horizontal move yet; `slow`: kFerrySpeed;
    // `low`: down to the swimmer, under the kGroundClear that Avoid keeps over the ground (or the sea) below.
    float goal[3],height;
    bool climb,slow,low;
};
constexpr int kRescues=4;
Rescue rescues[kRescues]{};
// This machine's player's rescue: its request, then the heli the deployment made for it here (flown here, or a
// peer's copy of the host's) until the player is out of it or it is over.
enum class CallPhase { idle, requested, assigned };
struct RescueCall {
    CallPhase phase;
    ULONGLONG wetSince,retryAt,requestedAt,nearAt,boardTryAt,dryAt,loggedAt;
    float at[3];                        // the request's point: the deployment's plan target on every machine
    unsigned char* vehicle;
    ObjRef ref;
    ULONGLONG madeFrame,seenFrame;      // as Rescue's launchFrame / seenFrame
    bool flown;                         // this machine flies it (the flight above keeps its team); else a peer's copy
    std::int32_t team;                  // a peer's copy's own team, given back when the call ends
    int tries;
    float seatDist,seatReach;
    bool aboard,warned;
};
RescueCall call{};
ULONGLONG rescueFrame=0;   // RescueTick: at most once a frame
// Where a helicopter stood this mission (helipad.h): the rescue's takeoff points besides the carrier's deck.
helipad::Pads pads{};

// This machine's player's rescue cooldown (Cfg().seaRescueCooldownSec, 2026-10-10, the user: 「救援应该有单独的cd」):
// from the last heli made for them; its own, never the map support's. The host holds every requester to its own value.
ULONGLONG rescueMadeAt=0;
bool cooldownSaid=false;

// The rescue banner (draw thread reads, game thread writes): what became of this machine's rescue, a moment.
SRWLOCK rescueCueLock=SRWLOCK_INIT;
wchar_t rescueCueText[128]{};
bool rescueCueBad=false;
ULONGLONG rescueCueAt=0;
constexpr ULONGLONG kRescueCueMs=6000;
void RescueBanner(bool bad,const wchar_t* format,...) noexcept {
    wchar_t text[128];
    va_list a;va_start(a,format);_vsnwprintf_s(text,_countof(text),_TRUNCATE,format,a);va_end(a);
    AcquireSRWLockExclusive(&rescueCueLock);
    std::memcpy(rescueCueText,text,sizeof(text));rescueCueBad=bad;rescueCueAt=GetTickCount64();
    ReleaseSRWLockExclusive(&rescueCueLock);
}

// A seat's riding point and its stock reach (see kSeatPoint); false when they cannot be read.
bool RidingPoint(const unsigned char* seat,float* at,float* reach) noexcept {
    const auto record=At<const unsigned char*>(seat,kSeatPoint),bone=At<const unsigned char*>(seat,kSeatPointBone);
    if(!Readable(record,kPointRadius+4) || !Readable(bone,kBoneRows+0x40))return false;
    const auto local=record+At<std::int32_t>(record,kPointLocal);
    if(!Readable(local,16))return false;
    float l[4],b[4][4];
    std::memcpy(l,local,16);std::memcpy(b,bone+kBoneRows,sizeof(b));
    for(int c=0;c<3;++c)at[c]=l[0]*b[0][c]+l[1]*b[1][c]+l[2]*b[2][c]+l[3]*b[3][c];
    *reach=At<float>(record,kPointRadius)+kReachSlack;
    return std::isfinite(at[0]+at[1]+at[2]+*reach) && *reach>=0.0f && *reach<200.0f;
}

// The free seat other than the pilot's that `human` may take (class mask) whose riding point is nearest to
// them: its index, point and reach; -1 with none.
int DoorSeat(unsigned char* v,const unsigned char* human,float* at,float* reach) noexcept {
    const float* p=reinterpret_cast<const float*>(human+kPosition);
    const std::uint32_t mask=At<std::uint32_t>(human,kHumanRideMask);
    int best=-1;float bestDist=0.0f;
    for(unsigned i=1;i<SeatCount(v);++i) {
        const auto seat=SeatAt(v,i);
        float a[3],r=0.0f;
        if(SeatRider(seat)!=Rider::none || !(mask&At<std::uint32_t>(seat,kSeatClassMask)&At<std::uint32_t>(seat,kSeatMask)))continue;
        if(!RidingPoint(seat,a,&r))continue;
        const float d[3]={a[0]-p[0],a[1]-p[1],a[2]-p[2]};
        const float dist=std::sqrt(Dot3(d,d));
        if(best<0 || dist<bestDist){best=static_cast<int>(i);bestDist=dist;std::memcpy(at,a,12);*reach=r;}
    }
    return best;
}

// Whether `v` is a rescue heli flying a rescue, and where to (see Rescue::goal).
bool RescueGoal(const unsigned char* v,float* goal,float* height,bool* climb,bool* slow,bool* low) noexcept {
    for(const auto& r:rescues) {
        if(r.phase==RescuePhase::none || !r.ref.Is(v))continue;
        std::memcpy(goal,r.goal,12);*height=r.height;*climb=r.climb;*slow=r.slow;*low=r.low;
        return true;
    }
    return false;
}

// ---- Flight (Fly) ----
// Each frame: Sense (where it is, what it learns, whom it follows, what it shoots and where the lead is),
// RunAdvance (the run's own state), SelectMode (one Mode, in this priority), the mode's function (the
// velocity and height it wants, and how far off it is), then one controller for every mode (Steer:
// separation, the climb over what hides the target, avoidance, stick, rotor, yaw) and the guns (Fire).
// The log names the mode by kModeNames.
enum class Mode { rescue, land, guardFight, circle, aim, run, extend, escort, orbit, guard, hold };
const char* const kModeNames[]={"rescue","land","guard-fight","circle","aim","run","extend","escort","orbit","guard","hold"};

// What Fly sensed this frame.
struct Sense {
    unsigned char* v;
    const HeliType* type;
    const float* pos;
    float right[3],fwd[3],nose[3];
    float heading,dip,dt;
    ULONGLONG ms;
    Flight flight;
    bool grounded,perched;
    bool rescuing,rescueClimb,rescueSlow,rescueLow;
    float rescueGoal[3],rescueHeight;
    bool follow,engage,land,guardOrbit,rocketsLeft,hidden,wallAhead;
    float aim[3],lead[3],gunLead[3];
    float dist,dipWant,losRate,range,aimRange,bearingOff;
    Loadout arms;
    // The store (see kStoreHolder), engaged: read (store), its muzzle (storeFrom), the pass of a round fired now
    // (storePass, storeRange m from the muzzle, storeTol the miss allowed, storeWorth: the gate), and the aim point
    // that puts its muzzle on the solved arc (storeLead; storeAim: it has one: not a dropped round, solved in reach).
    bool store,storeAim,storeWorth;
    roundaim::Pass storePass;
    float storeRange,storeTol,storeFrom[3],storeLead[3];
};
// What a mode wants: the horizontal velocity and the height, how far it is off where it is going, and for
// the guard orbit its state (the log's).
struct Want { float vel[3],height,off; Orbit orbit; float orbitShift; };
// What the controller gave the inputs, for the fire and the log.
struct Control { float stickF,stickL,throttle,rotor,yaw,offYaw; Avoidance avoid; bool logDue; };
// What the guns did, for the log.
struct Shot { bool gun,missile; float miss,cone; };

// In contact (veh+0x1580 bit 1, see kGroundContact) and on the ground: the map (terrain, a building's roof) within
// kGroundContact under it (`below`, m: the ray down, < 0 none), else perched on another body (a heli, a vehicle, an
// enemy). Without the ray (`probed` false) every contact counts as the ground. The NPC's Sense and the player's
// PlayerHeli both.
bool OnGround(bool contact,bool probed,float below) noexcept {
    return contact && (!probed || (below>=0.0f && below<kGroundContact));
}

// The store's round as its weapon fires it (see kStoreHolder): its speed, fall (the world's gravity, or kGravity down
// when that cannot be read), owner move and life; the cone (FireAccuracy x weapon+0xE14 as launcher.cpp Cone reads it),
// the blast and the FireVector (in the vehicle's frame; zero: none). False when it cannot be read.
struct StoreRound { roundaim::Round r; float cone,blast,fireVector[3]; };
bool ReadStore(const unsigned char* w,StoreRound* out) noexcept {
    __try {
        if(!Readable(w,edf::kWeaponAccuracyScale+4))return false;
        const float speed=At<float>(w,kWeaponSpeed),factor=At<float>(w,kWeaponGravity),move=At<float>(w,edf::kWeaponAmmoOwnerMove);
        const std::int32_t alive=At<std::int32_t>(w,kWeaponAlive);
        if(!std::isfinite(speed) || speed<0.0f || !std::isfinite(factor) || !std::isfinite(move) || alive<=0 || alive>100000)return false;
        float g[3]={0.0f,-kGravity,0.0f};
        float world[3];
        if(edf::WorldGravity(image,world) && vec::Len(world)>1.0f)std::memcpy(g,world,12);
        out->r.speed=speed;out->r.ownerMove=move;out->r.alive=alive;
        for(int i=0;i<3;++i)out->r.drop[i]=g[i]*factor/3600.0f;
        const float accuracy=At<float>(w,edf::kWeaponAccuracy),scale=At<float>(w,edf::kWeaponAccuracyScale);
        const float k=std::isfinite(scale) && scale>0.0f && scale<=4.0f ? scale : 1.0f;
        out->cone=std::isfinite(accuracy) && accuracy>0.0f && accuracy<1.0f ? accuracy*k : 0.0f;
        const float blast=At<float>(w,kWeaponExplosion);
        out->blast=std::isfinite(blast) && blast>0.0f && blast<100.0f ? blast : 0.0f;
        std::memcpy(out->fireVector,w+kWeaponFireVector,12);
        if(!std::isfinite(out->fireVector[0]+out->fireVector[1]+out->fireVector[2]) || vec::Len(out->fireVector)<0.5f)
            std::memset(out->fireVector,0,12);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// The store's muzzle (its muzzles' mean, as fire builds a shot) and the way its round leaves now: along the muzzle,
// or a FireVector turned by the vehicle's rows. False when it cannot be read.
bool StoreMuzzle(const unsigned char* v,const unsigned char* w,const StoreRound& sr,float* pos,float* dir) noexcept {
    __try {
        if(!edf::MeanMuzzle(w,8,pos,dir))return false;
        const float* at=reinterpret_cast<const float*>(v+kPosition);
        if(vec::Dist(pos,at)>kMuzzleReach)return false;
        if(vec::Len(sr.fireVector)>0.5f) {
            const float* m=reinterpret_cast<const float*>(v+kMatrix);
            for(int i=0;i<3;++i)dir[i]=m[i]*sr.fireVector[0]+m[4+i]*sr.fireVector[1]+m[8+i]*sr.fireVector[2];
            if(!vec::Normalize(dir))return false;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// The store, engaged (see kStoreHolder): the pass of a round fired now and the gate, and (a round it aims) the point the
// nose is to be put on so the muzzle lies along the solved arc: the nose turned by what the muzzle is off the solution
// (the muzzle sits fixed on the airframe, so turning the nose turns it the same).
void StoreSense(const Heli& h,Sense& s) noexcept {
    s.store=s.storeAim=s.storeWorth=false;
    const unsigned char* w=s.arms.store;
    StoreRound sr{};
    float dir[3];
    if(!w || !ReadStore(w,&sr) || !StoreMuzzle(s.v,w,sr,s.storeFrom,dir))return;
    s.store=true;
    s.storePass=roundaim::Fire(sr.r,s.storeFrom,dir,h.vel,s.aim,h.tgtVel);
    s.storeRange=vec::Dist(s.storeFrom,s.storePass.round);
    const float hit=sr.blast>kHitRadius ? sr.blast : kHitRadius;
    s.storeWorth=roundaim::Worth(s.storePass,s.storeRange,sr.cone,hit,kStoreSpread,&s.storeTol);
    if(vec::Len(sr.fireVector)>0.5f)return;   // a dropped round: nothing to aim, the run takes it over the target
    float want[3];roundaim::Pass solved{};
    if(!roundaim::Solve(sr.r,s.storeFrom,h.vel,s.aim,h.tgtVel,hit,want,&solved))return;
    float nose[3];
    for(int i=0;i<3;++i)nose[i]=s.nose[i]+want[i]-dir[i];
    if(!vec::Normalize(nose))return;
    const float reach=vec::Dist(s.pos,s.aim);
    for(int i=0;i<3;++i)s.storeLead[i]=s.pos[i]+nose[i]*reach;
    s.storeAim=true;
}

// Whether the store may fire now (its rounds left, HeliMissileMs since its last burst left): then the run aims it.
bool StoreReady(const Heli& h,const Sense& s) noexcept {
    return s.store && Cfg().heliMissile && h.storeAmmo>0 && s.ms-h.storeShotAt>static_cast<ULONGLONG>(Cfg().heliMissileMs);
}

bool CommandMoving(Heli& h,const float* pos,const float* anchor) noexcept {
    const float arrive=std::fmax(40.0f,h.cmd.order==Order::guard ? Cfg().heliGuardRadius+20.0f : Cfg().heliCombatRange);
    const float leash=std::fmax(Cfg().heliRange,arrive+100.0f);
    return AirCommandTransit(h.cmd,h.cmdMoving,pos,anchor,arrive,leash);
}

// The first frame (false): it only starts its state. Else (true) the frame's sensing in `s`.
bool SenseFrame(Heli& h,unsigned char* v,bool playerAboard,Sense& s) noexcept {
    s.v=v;s.type=h.type;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    s.pos=pos;
    if(!Row(v,kHeadRight,s.right) || !Row(v,kHeadForward,s.fwd))return false;
    const float* fwd=s.fwd;
    s.heading=std::atan2(fwd[0],fwd[2]);
    std::memcpy(h.pos,pos,12);
    if(!h.started) {
        h.started=true;std::memcpy(h.prev,pos,12);
        // Steel Tide's two attack flights (steel_tide.py 'close' and 'east') enter on the flanks at z -940 / -1010 and
        // hold the front from there. The medics between them keep following the wounded.
        if(!h.called && !playerAboard && !Ferrying(h) && h.cmd.order==Order::none && SteelTideActive()
           && std::fabs(pos[0])>250.f && pos[2]>-1300.f && pos[2]<-700.f && pos[1]>60.f) {
            h.sector=Enter(h,heliphase::Event::guard);
            if(h.sector) {
                // Mission-created aircraft enter airborne with cold rotors.
                const float lift=FlightNow(v).lift,mass=At<float>(v,kLiftMass);
                if(lift>1e-3f && mass>0.f && std::isfinite(lift+mass) && At<float>(v,kRotor)<.2f)
                    Put<float>(v,kRotor,aim::HoverRotor(lift,mass));
                h.post[0]=pos[0];h.post[1]=0.f;
                h.post[2]=h.type->attack==Attack::gunship ? -180.f : 180.f;
                std::memcpy(h.hold,h.post,12);
                h.hold[1]=HeliHeightOf(h)+(pos[0]>0.f ? 12.f : 0.f);
            }
        }
        if(!Guard(h))std::memcpy(h.hold,pos,12);   // a guard heli's is its post (HeliCalled)
        const float rotor=At<float>(v,kRotor);
        h.hover=std::isfinite(rotor) && rotor>0.2f && rotor<1.0f ? rotor : 0.5f;
        h.prevHeading=s.heading;h.yawSign=1;
        return false;
    }
    // This hook runs once per physics step. A catch-up frame advances two
    // or three fixed steps, even when their wall-clock gaps differ wildly.
    constexpr float dt=1.f/60.f;
    s.dt=dt;
    if(h.tuned) {   // see Tune
        Put<float>(v,kSpeedGain,h.params[0]);Put<float>(v,kBlend,h.params[1]);
        Put<float>(v,kMaxYaw,h.params[2]);Put<float>(v,kYawSmooth,h.params[3]);
        h.applied=true;
    }
    for(int i=0;i<3;++i){const float raw=(pos[i]-h.prev[i])/dt;h.vel[i]+= (raw-h.vel[i])*0.3f;h.prev[i]=pos[i];}
    // In contact (see kGroundContact): on the ground, or perched on another body.
    const bool contact=(v[kContact]&kContactGround)!=0,probed=contact && Cfg().heliAvoid && rayOk;
    const float down[3]={pos[0],pos[1]-kRoofProbe*2.0f,pos[2]};
    s.grounded=OnGround(contact,probed,probed ? CastRay(pos,down) : -1.0f);
    s.perched=contact && !s.grounded;

    // Rotor lag and banking can reverse the observed turn for several frames. Use
    // the same signed control convention as the player, never invert from feedback.
    h.yawSign=static_cast<int>(aim::YawSign(At<float>(v,kMaxYaw)));
    const float turned=Wrap(s.heading-h.prevHeading);h.prevHeading=s.heading;
    h.yawRate+=(turned/dt-h.yawRate)*0.3f;
    // The nose (the guns are fixed along it), pitch included.
    const float* noseRow=reinterpret_cast<const float*>(v+kMatrix+0x20);
    const float noseLen=std::sqrt(noseRow[0]*noseRow[0]+noseRow[1]*noseRow[1]+noseRow[2]*noseRow[2]);
    const bool noseOk=std::isfinite(noseLen) && noseLen>0.5f;
    s.nose[0]=noseOk ? noseRow[0]/noseLen : fwd[0];s.nose[1]=noseOk ? noseRow[1]/noseLen : 0.0f;s.nose[2]=noseOk ? noseRow[2]/noseLen : fwd[2];
    s.dip=-std::asin(Clamp(s.nose[1],-1.0f,1.0f));

    // Who to follow, what to shoot, and how they move.
    const ULONGLONG ms=GameMs();
    s.ms=ms;
    s.flight=FlightOf(h,ms);
    if(h.mission.phase==heliphase::Phase::leaving && !playerAboard) {
        const bool late=GameMs()-h.leftAt>kLeaveMaxMs;
        if(ArrivalAircraftGone(pos,player.pos,late)) {
            Log("HELI v=%p gone %.0f m from the player%s",h.ref.obj,Dist2(pos,player.pos),late ? " (its leave took past kLeaveMaxMs)" : "");
            Enter(h,heliphase::Event::reap);
        }
    }
    // A sea rescue (RescueTick) flies to its goal, fighting nothing, following nobody.
    s.rescuing=!Leaving(h) && RescueGoal(v,s.rescueGoal,&s.rescueHeight,&s.rescueClimb,&s.rescueSlow,&s.rescueLow);
    s.follow=!s.rescuing && !playerAboard && player.at && ms-player.at<10000 && !Guard(h) && !Leaving(h) && !Ferrying(h);
    if(s.follow)TrackPlayerStill();
    if(s.follow && player.at!=h.playerAt) {
        const float pdt=h.playerAt ? static_cast<float>(player.at-h.playerAt)*0.001f : 0.0f;
        TrackVelocity(h.pPrev,h.pVel,player.pos,pdt>0.005f ? pdt : 0.005f,40.0f,!h.playerAt || pdt>0.5f);
        h.playerAt=player.at;
    }
    if(!s.follow){h.pVel[0]=h.pVel[1]=h.pVel[2]=0.0f;h.playerAt=0;}
    const float* anchor=s.follow ? player.pos : Ferrying(h) ? h.ferryAt : Guard(h) ? h.post : pos;
    // Following the player it only takes on enemies its gun reaches from within heliCombatRange of them.
    const float gunRange=GunRange(*s.type);
    const float pick=s.follow && Cfg().heliCombatRange+gunRange<Cfg().heliRange ? Cfg().heliCombatRange+gunRange : Cfg().heliRange;
    const bool medic=Medic(v);
    if(medic!=h.medic)Log("HELI v=%p %s",v,medic ? "medic: its door guns heal, it aims at hurt friends" : "no longer a medic");
    h.medic=medic;
    const bool transit=h.sector && h.cmd.order==Order::none && Dist2(pos,h.post)>350.f;
    const bool moving=!h.focus && (transit || CommandMoving(h,pos,anchor));   // a focus order: at it first
    s.arms=Arms(h,v,ms);   // before the pick: an unarmed heli (Unarmed) takes on nothing
    LandingCheck landing;
    s.engage=!moving && !Ferrying(h) && !s.rescuing && !Leaving(h) && !Unarmed(h,s.arms) &&
             PickTarget(h,v,anchor,pos,pick,s.aim,s.follow && !medic ? &landing : nullptr);
    if(s.engage) {
        TrackVelocity(h.tgtPrev,h.tgtVel,s.aim,dt,40.0f,!Same(h.tracked,h.target));
        h.tracked=h.target;
    } else {
        h.tracked=ObjRef{};h.extend=false;
    }
    if(h.called && !Leaving(h) && !playerAboard && !s.rescuing)
        if(const char* why=LeaveReason(h,v,s.arms))StartLeave(h,pos,fwd,why);
    // Lead the target by the rounds' flight time and drop: the gun's, and the rockets' for a rocket-run type
    // (the 409), whose nose aims them (its gun is in a turret). The nose, the dip and the fire test use the lead.
    s.dist=s.dipWant=s.losRate=0.0f;
    // The store's rounds: a burst left when its count fell (the weapon's own interval and burst decide when).
    if(s.arms.store) {
        const std::int32_t ammo=s.arms.ammo[kStoreHolder];
        if(ammo<h.storeAmmo)h.storeShotAt=ms;
        h.storeAmmo=ammo;
    }
    if(s.engage) {
        const float gunSpeed=s.arms.gunSpeed>1.0f ? s.arms.gunSpeed : kBulletSpeed;
        LeadPoint(pos,s.aim,h.tgtVel,s.arms.gunGravity,[gunSpeed](float d) noexcept { return d/gunSpeed; },s.gunLead);
        StoreSense(h,s);
        if(s.type->attack==Attack::rocketRun && s.arms.rockets)LeadPoint(pos,s.aim,h.tgtVel,s.arms.rocketGravity,RocketTime,s.lead);
        else if(s.storeAim && StoreReady(h,s))std::memcpy(s.lead,s.storeLead,12);   // the nose onto the store's arc
        else std::memcpy(s.lead,s.gunLead,12);
        const float d[3]={s.lead[0]-pos[0],s.lead[1]-pos[1],s.lead[2]-pos[2]};
        s.dist=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        s.dipWant=std::atan2(-d[1],std::sqrt(Dot2(d,d)));
        // Bearing rate of the target: d/dt atan2(dx, dz) with the relative velocity.
        const float rel[3]={h.tgtVel[0]-h.vel[0],0,h.tgtVel[2]-h.vel[2]};
        if(Dot2(d,d)>1.0f)s.losRate=(d[2]*rel[0]-d[0]*rel[2])/Dot2(d,d);
    }
    const float toPlayer[3]={player.pos[0]-pos[0],0,player.pos[2]-pos[2]};
    const bool byPlayer=s.follow && Dot2(toPlayer,toPlayer)<kBoardRange*kBoardRange;
    // Land by a player who stands still with no enemy about (so they can walk up and take it over),
    // and stay down while they are next to it. "No enemy about" is none within heliRange of the player
    // for heliLandMs, not "no target picked this frame": the pick range is narrower while following,
    // and between two kills there is none, which used to set it down mid-fight.
    const ULONGLONG game=GameMs();
    if(s.follow && !landing.checked)
        ForEachEnemy(v,[&](const void*,const float* p) noexcept {landing.Visit(p);},&landing.nearby);
    if(!s.follow || landing.nearby)h.enemyAt=game;
    const bool quiet=game-h.enemyAt>Cfg().heliLandMs;
    s.land=s.follow && !s.engage && quiet && Cfg().heliLandMs && (game-stillAt>Cfg().heliLandMs || (s.grounded && byPlayer));
    if(Ferrying(h))s.land=FerryLands(h) && Dist2(pos,h.ferryAt)<kFerryLandNear;   // a ferry lands on its point, nowhere else
    h.grounded=s.grounded;

    // The map between it and the target, and a wall or giant hull along the nose (see kAimWall).
    s.hidden=s.wallAhead=false;
    if(s.engage && Cfg().heliAvoid && rayOk) {
        const float nosePt[3]={pos[0]+fwd[0]*kAimWall,pos[1],pos[2]+fwd[2]*kAimWall};
        s.wallAhead=!h.extend && HeliObstacleRay(pos,nosePt,v)>=0.0f;
        const float seen=CastRay(pos,s.lead);
        s.hidden=seen>=0.0f && seen<s.dist-kLosSlack;
    }
    s.range=gunRange;
    s.aimRange=s.range<kRunAim ? s.range : kRunAim;
    s.rocketsLeft=s.arms.rockets && s.arms.rocketAmmo>0;
    // A guard heli circles its post (GuardOrbit); the engaged 410 too, round a centre moved toward the target.
    s.guardOrbit=Guard(h) && !h.focus && !Ferrying(h) && !Leaving(h) && !s.rescuing && Cfg().heliGuardRadius>0.0f;   // focused: round its target
    // Aim only once the nose has come round: with the target behind, the dip stick flew it away.
    s.bearingOff=s.engage ? Wrap(std::atan2(s.lead[0]-pos[0],s.lead[2]-pos[2])-s.heading) : kPi;
    return true;
}

// Engaged, whether it circles the target instead of running at it: the 410 always (its guns are in its doors);
// the 409 for its turret after a rocket run broke off, and while its rockets are spent (see kTurretCircleMs).
bool Circling(const Heli& h,const Sense& s) noexcept {
    return s.type->attack==Attack::gunship ||
           (s.type->attack==Attack::rocketRun && (h.circleUntil>s.ms || !s.rocketsLeft));
}

// The run's state before the mode is picked: the 409 out of its circle into another run once it circled long
// enough, then (running) the break-off and the extension's end (RunAdvance).
void Advance(Heli& h,const Sense& s) noexcept {
    if(!s.engage)return;
    if(s.type->attack==Attack::rocketRun && h.circleUntil && s.ms>=h.circleUntil) {
        h.circleUntil=0;
        if(s.rocketsLeft)StartExtend(h,s.pos,s.aim,s.flight,s.follow,s.ms);
    }
    if(Circling(h,s))return;
    RunAdvance(h,s.pos,s.aim,s.dist<s.aimRange ? s.dipWant : 0.0f,s.wallAhead,s.flight,s.follow,
               s.type->attack==Attack::rocketRun,s.ms);
}

// The one mode it flies this frame, highest priority first.
Mode SelectMode(const Heli& h,const Sense& s) noexcept {
    if(s.rescuing)return Mode::rescue;
    if(s.land)return Mode::land;
    if(s.engage) {
        if(Circling(h,s))return s.guardOrbit && s.type->attack==Attack::gunship ? Mode::guardFight : Mode::circle;
        if(h.extend)return Mode::extend;
        return s.dist<s.aimRange && std::fabs(s.bearingOff)<kAimOff ? Mode::aim : Mode::run;
    }
    if(s.follow)return roaming ? Mode::escort : Mode::orbit;
    if(h.sector && h.cmd.order==Order::none)return Mode::hold;
    return s.guardOrbit ? Mode::guard : Mode::hold;
}

const float kRest[3]={0,0,0};

// Rescue: to the rescue's goal (only up while `climb`), at most kFerrySpeed while it carries the player.
Want FlyRescue(const Heli& h,const Sense& s) noexcept {
    Want w{};
    Arrive(h,s.pos,s.rescueClimb ? s.pos : s.rescueGoal,kRest,w.vel);
    Limit2(w.vel,s.rescueSlow && kFerrySpeed<h.top ? kFerrySpeed : h.top);
    w.off=Dist2(s.pos,s.rescueGoal);w.height=s.rescueHeight;
    return w;
}

// Land: beside the player (its wing's place farther out), aiming below the ground so it comes down; a ferry on its point.
Want FlyLand(const Heli& h,const Sense& s) noexcept {
    Want w{};
    if(Ferrying(h)) {
        Arrive(h,s.pos,h.ferryAt,kRest,w.vel);
        w.off=Dist2(s.pos,h.ferryAt);w.height=h.ferryAt[1]-10.0f;
        return w;
    }
    float dir[3]={s.pos[0]-player.pos[0],0,s.pos[2]-player.pos[2]};
    float len=std::sqrt(Dot2(dir,dir));
    if(len<1.0f){dir[0]=-s.fwd[0];dir[2]=-s.fwd[2];len=1.0f;}
    const float r=Cfg().heliFollow<kLandDistance ? Cfg().heliFollow : kLandDistance;
    const float out=r+WingGap(h)*static_cast<float>(s.flight.wing);
    const float spot[3]={player.pos[0]+dir[0]/len*out,0,player.pos[2]+dir[2]/len*out};
    Arrive(h,s.pos,spot,kRest,w.vel);
    w.off=Dist2(s.pos,spot);
    w.height=player.pos[1]-10.0f;   // below the ground: it descends until it touches down
    return w;
}

// Guard fight (an engaged guard 410): its guard orbit, the centre moved toward the target.
Want FlyGuardFight(Heli& h,const Sense& s) noexcept {
    Want w{};
    h.extend=false;
    float centre[3];
    w.orbitShift=OrbitCentre(h,s.aim,centre);
    w.orbit=GuardOrbit(h,s.pos,s.fwd,centre,s.dt,s.ms,w.vel);
    w.off=std::fabs(w.orbit.dist-Cfg().heliGuardRadius);
    const float over=s.aim[1]+s.type->circleHeight;
    w.height=(h.hold[1]>over ? h.hold[1] : over)+Stack(s.flight);
    return w;
}

// Circle: round the target on its type's circle (the 409's turret circle, the 410's gunship circle).
Want FlyCircle(Heli& h,const Sense& s) noexcept {
    Want w{};
    h.extend=false;
    const float ground=s.follow && player.pos[1]>s.aim[1] ? player.pos[1] : s.aim[1];
    w.height=ground+s.type->circleHeight+Stack(s.flight);
    w.off=Circle(h,s.pos,s.fwd,s.aim,h.tgtVel,s.type->circleRadius,s.type->circleSpeed,w.vel);
    return w;
}

// Run / aim: running in at the target (aim: the forward stick then holds the nose dip, see Steer).
Want FlyRun(const Heli& h,const Sense& s) noexcept {
    Want w{};
    w.height=RunHeight(s.aim,s.flight,s.follow);
    w.off=RunIn(h,s.pos,s.aim,s.follow,w.vel);
    return w;
}

// Extend: out to the extension point after a break-off, at the run's height.
Want FlyExtend(const Heli& h,const Sense& s) noexcept {
    Want w{};
    w.height=RunHeight(s.aim,s.flight,s.follow);
    w.off=Extend(h,s.pos,w.vel);
    return w;
}

// Escort / orbit: the formation round the player (see kRoamSpan).
Want FlyFormation(const Heli& h,const Sense& s) noexcept {
    Want w{};
    w.off=Formation(h,s.pos,s.fwd,s.flight,w.vel,&w.height);
    return w;
}

// Guard: its guard orbit round the post.
Want FlyGuard(Heli& h,const Sense& s) noexcept {
    Want w{};
    float centre[3];
    OrbitCentre(h,nullptr,centre);
    w.orbit=GuardOrbit(h,s.pos,s.fwd,centre,s.dt,s.ms,w.vel);
    w.off=std::fabs(w.orbit.dist-Cfg().heliGuardRadius);w.height=h.hold[1]+Stack(s.flight);
    return w;
}

// Hold: where it was left (nobody to follow, no post).
Want FlyHold(const Heli& h,const Sense& s) noexcept {
    Want w{};
    Arrive(h,s.pos,h.hold,kRest,w.vel);
    w.off=Dist2(s.pos,h.hold);w.height=h.hold[1];
    return w;
}

Want FlyMode(Heli& h,const Sense& s,Mode mode) noexcept {
    switch(mode) {
    case Mode::rescue: return FlyRescue(h,s);
    case Mode::land: return FlyLand(h,s);
    case Mode::guardFight: return FlyGuardFight(h,s);
    case Mode::circle: return FlyCircle(h,s);
    case Mode::aim:
    case Mode::run: return FlyRun(h,s);
    case Mode::extend: return FlyExtend(h,s);
    case Mode::escort:
    case Mode::orbit: return FlyFormation(h,s);
    case Mode::guard: return FlyGuard(h,s);
    case Mode::hold: break;
    }
    return FlyHold(h,s);
}

// The controller every mode shares, on what the mode wants: the push from the other helis (not landing), the
// climb over what hides the target, unsticking a perched heli, avoidance; then the stick for the wanted
// velocity (aiming: the nose dip), the rotor for the height, the yaw; written into the input block.
Control Steer(Heli& h,const Sense& s,Mode mode,Want& w) noexcept {
    const float* pos=s.pos;
    const bool land=mode==Mode::land;
    if(!land)Separate(h,pos,w.vel,s.ms);
    h.losLift=Clamp(h.losLift+(s.hidden || s.wallAhead ? kLosClimb : -kLosSink)*s.dt,0.0f,kLosMax);
    if(s.engage)w.height+=h.losLift;
    if(s.perched) {
        // The higher of it and the nearest other heli climbs off, the lower one sinks away.
        const Heli* by=nullptr;float nearest=0.0f;
        for(const auto& o:helis) {
            if(&o==&h || !o.ref || s.ms-o.seen>2000)continue;
            const float d=Dist2(pos,o.pos);
            if(!by || d<nearest){by=&o;nearest=d;}
        }
        const bool above=!by || nearest>30.0f || pos[1]>by->pos[1] || (pos[1]==by->pos[1] && &h<by);
        w.height=pos[1]+(above ? kUnstick : -kUnstick);
    }
    Control c{};
    c.logDue=Cfg().debug && s.ms-h.loggedAt>1000;
    // The rotor's push out of a wall: none landing, on the ground or lifting off, eased in after (rotor_clear.h PushShare).
    const float push=rotorclear::PushShare(land,s.grounded ? 0 : s.ms-h.groundAt,kLiftOffMs);
    c.avoid=Avoid(s.v,pos,h.vel,w.vel,&w.height,land || (mode==Mode::rescue && s.rescueLow),h.stopDecel,
                  h.type ? h.type->rotor : kRotor506,push,c.logDue);
    if((s.follow || s.engage) && !Guard(h) && !Leaving(h))std::memcpy(h.hold,pos,12);

    // Horizontal: the stick for the wanted velocity (full stick flies h.top) plus kBrakeGain per m/s it is
    // off, on the heading rows.
    float forward=0.0f,lateral=0.0f;
    aim::StockStick(w.vel,h.vel,h.top,kBrakeGain,s.fwd,s.right,&forward,&lateral);
    // Aiming, the forward stick is the nose dip (kMaxTilt at full stick), and it creeps along the nose.
    if(mode==Mode::aim) {
        forward=Clamp((s.dipWant+(s.dipWant-s.dip)*kPitchGain)/kMaxTilt,-1.0f,1.0f);
        // ...but never on into a wall by its rotor (rotor_clear.h): the nose comes up, back off it, by how far its
        // clearance is short (the lateral stick already has the push out of it from the wanted velocity).
        const rotorclear::Result& rc=c.avoid.rotor;
        const float keep=(h.type ? h.type->rotor : kRotor506)+rotorclear::kMargin;
        if(rc.nearest>=0.0f && rc.nearest<keep && rc.dir[0]*s.fwd[0]+rc.dir[1]*s.fwd[2]>0.5f) {
            const float back=-Clamp((keep-rc.nearest)/keep,0.0f,1.0f);
            if(forward>back)forward=back;
        }
    }

    // Vertical: the rotor (kRotor) is the lift, and it trails the throttle by seconds (spooling down
    // slower than up). So altitude -> climb rate -> wanted rotor -> a throttle that drives the rotor
    // there. h.hover is the rotor that holds height; it is learned only near the goal, where the
    // climb rate is not saturated (learning on the climb winds it up to 1 and it overshoots by 20 m).
    const float dy=w.height-pos[1];
    const float climb=Clamp(dy*0.25f,-3.0f,3.0f);
    c.rotor=At<float>(s.v,kRotor);
    // A transient climb used to freeze a biased hover integral outside
    // +/-6 m (observed rotor .56, learned .86 at 400 m above station).
    // Bound trim by current mass and lift, and unwind outside the capture band.
    const float lift=FlightNow(s.v).lift,mass=At<float>(s.v,kLiftMass);
    if(lift>1e-3f && mass>0.f && std::isfinite(lift+mass)) {
        const float trim=aim::HoverRotor(lift,mass);
        const float slack=std::fabs(dy)<6.f ? .06f : .015f;
        h.hover=Clamp(h.hover,trim-slack,trim+slack);
    }
    c.throttle=aim::StockThrottle(climb,h.vel[1],c.rotor,&h.hover,std::fabs(dy)<6.0f,s.dt,kRotorGains);
    c.stickF=forward;c.stickL=lateral;
    if(s.grounded)h.groundAt=s.ms;
    if(land && s.grounded){c.throttle=0.0f;c.stickF=c.stickL=0.0f;}
    else if(s.ms-h.groundAt<kLiftOffMs){c.stickF=c.stickL=0.0f;}

    // Yaw: running in, onto the target (with its bearing rate fed forward); else (circling too) the way it
    // flies (so it banks round), or the player when slow.
    float face[3]={0,0,0},faceRate=0.0f;
    if(h.sortieFace){face[0]=h.sortieFaceAt[0]-pos[0];face[2]=h.sortieFaceAt[2]-pos[2];}
    else if(mode==Mode::run || mode==Mode::aim){face[0]=s.lead[0]-pos[0];face[2]=s.lead[2]-pos[2];faceRate=s.losRate;}
    else if(std::sqrt(Dot2(w.vel,w.vel))>kFaceSpeed){face[0]=w.vel[0];face[2]=w.vel[2];}
    else if(s.follow){face[0]=player.pos[0]-pos[0];face[2]=player.pos[2]-pos[2];}
    c.yaw=0.0f;c.offYaw=kPi;
    if(Dot2(face,face)>1.0f) {
        c.offYaw=Wrap(std::atan2(face[0],face[2])-s.heading);
        c.yaw=aim::StockYaw(c.offYaw,h.yawRate,faceRate,kYawDamp,kYawFeed)*static_cast<float>(h.yawSign);
    }
    else c.yaw=aim::StockYaw(0.f,h.yawRate,0.f,kYawDamp,kYawFeed)*static_cast<float>(h.yawSign);

    Put<float>(s.v,kInLateral,c.stickL);Put<float>(s.v,kInForward,c.stickF);Put<float>(s.v,kInThrottle,c.throttle);
    Put<float>(s.v,kInW,1.0f);Put<float>(s.v,kInYaw,c.yaw);
    return c;
}

// Fire: the nose within the cone of the gun's lead point (heliFireCone, wider up close so kHitRadius at the
// target still counts), that within the guns' reach, and not through the player; a turret gun (the 409's)
// also at anything below within its type's turretReach. The missile homes, so it goes with a rough aim and
// farther; a rocket-run type's rockets fly straight, so they want a tight one. Guns fire in bursts. A type
// with door guns fires through their blocks instead (DoorGun).
Shot Fire(Heli& h,const Sense& s,Mode mode) noexcept {
    const float* pos=s.pos;
    const auto missOf=[&](const float* p,float* along) noexcept {
        const float d[3]={p[0]-pos[0],p[1]-pos[1],p[2]-pos[2]};
        *along=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        if(*along<1.0f)return 0.0f;
        return std::acos(Clamp((d[0]*s.nose[0]+d[1]*s.nose[1]+d[2]*s.nose[2])/ *along,-1.0f,1.0f))*180.0f/kPi;
    };
    const auto coneAt=[](float base,float d) noexcept {
        const float wide=d>1.0f ? std::atan(kHitRadius/d)*180.0f/kPi : 90.0f;
        return wide>base ? wide : base;
    };
    const bool land=mode==Mode::land,rescuing=mode==Mode::rescue;
    Shot shot{false,false,180.0f,Cfg().heliFireCone};
    float gunDist=0.0f;
    if(s.engage) {
        shot.miss=missOf(s.gunLead,&gunDist);
        shot.cone=coneAt(Cfg().heliFireCone,gunDist);
    }
    if(s.engage && Cfg().heliFire && !s.grounded && !land && !s.hidden && !PlayerInLine(pos,s.lead)) {
        const bool turret=s.type->turretReach>0.0f && gunDist<s.type->turretReach && s.aim[1]<pos[1] &&
                          TurretOn(s.v,s.arms.gunWeapon,s.gunLead,gunDist);
        shot.gun=(shot.miss<shot.cone && gunDist<s.range) || turret;
        if(shot.gun && !h.firing){h.firing=true;h.burstAt=s.ms;}
        if(h.firing && s.ms-h.burstAt>kBurstMs){h.firing=false;h.restUntil=s.ms+kBurstRest;}
        if(!shot.gun)h.firing=false;
        if(s.ms<h.restUntil)shot.gun=false;
        if(s.type->attack==Attack::rocketRun && s.arms.rockets) {
            float rocketDist=0.0f;
            const float rocketMiss=missOf(s.lead,&rocketDist);
            shot.missile=rocketMiss<coneAt(kRocketCone,rocketDist) && rocketDist<kRocketRange;
        } else if(s.arms.store) {
            // The store's own arc from its muzzle as it points now (StoreSense): held while the heli's attitude has it
            // off the solution, and never onto the player. Unread this frame (s.store false), it holds.
            const bool clear=!player.at || s.ms-player.at>2000 ||
                             (vec::Dist(s.storePass.round,player.pos)>kStoreClear && !NearLine(s.storeFrom,s.storePass.round,player.pos,8.0f));
            shot.missile=s.store && StoreReady(h,s) && s.storeWorth && clear;
            if(shot.missile && Cfg().debug && s.ms-h.missileAt>500) {
                h.missileAt=s.ms;
                Log("HELI v=%p store fire: target=%p miss=%.1f m (allowed %.1f) %.0f m from the muzzle, %.0f frames, ammo=%d",
                    s.v,h.target.obj,s.storePass.miss,s.storeTol,s.storeRange,s.storePass.frames,h.storeAmmo);
            }
        } else {
            shot.missile=Cfg().heliMissile && shot.miss<kMissileCone && s.dist>kMissileMin && s.dist<Cfg().heliRange &&
                         s.ms-h.missileAt>Cfg().heliMissileMs;
            if(shot.missile)h.missileAt=s.ms;
        }
    } else h.firing=false;
    // HOLD FIRE (the map's H; mapcmd.h UnitHoldsFire): it aims as ever and fires only once hurt. A medic's guns heal on.
    const bool holding=!Medic(s.v) && UnitHoldsFire(s.v);
    if(holding)shot.gun=shot.missile=false;
    if(shot.gun && !Medic(s.v))shot.gun=!HoldFire(s.v,h.target.obj,pos,s.arms.gunSpeed,s.arms.gunGravity*kGravity);
    if(shot.missile && !Medic(s.v)) {
        const unsigned char* w=s.arms.store ? s.arms.store : h.arms[2].weapon;
        if(Readable(w,kWeaponGravity+4))
            shot.missile=!HoldFire(s.v,h.target.obj,pos,At<float>(w,kWeaponSpeed)*60.0f,At<float>(w,kWeaponGravity)*kGravity);
    }
    if(s.type->guns==Guns::nose){s.v[kFireGun]=shot.gun;s.v[kFireMissile]=shot.missile;}
    else if(doorOk && Cfg().heliDoorGuns && SeatCount(s.v)>=3)
        for(int i=0;i<2;++i)DoorGun(h.doors[i],h.target,!h.called,s.v,i,s.grounded || land || rescuing || holding,s.dt,s.ms);
    return shot;
}

// The guard orbit's changes (always) and state (Debug, each second), and the flight data (Debug, each second).
void FlyLog(Heli& h,const Sense& s,Mode mode,const Want& w,const Control& c,const Shot& shot) noexcept {
    const unsigned char* v=s.v;
    const float* pos=s.pos;
    const ULONGLONG ms=s.ms;
    const bool orbiting=mode==Mode::guardFight || mode==Mode::guard;
    if(Guard(h) && orbiting!=h.orbiting) {
        h.orbiting=orbiting;
        if(orbiting)Log("HELI v=%p guard orbit on: post (%.0f,%.0f,%.0f), radius %.0f m, speed %.1f m/s, %.0f m from the post",
                        v,h.post[0],h.post[1],h.post[2],Cfg().heliGuardRadius,w.orbit.speed,Dist2(pos,h.post));
        else Log("HELI v=%p guard orbit off: %s",v,Leaving(h) ? "leaving" : s.rescuing ? "rescue" : s.engage ? "gun run (fixed guns)" :
                 "hold");
    }
    if(orbiting && Cfg().debug && ms-h.orbitLogAt>1000) {
        h.orbitLogAt=ms;
        Log("HELI v=%p guard orbit%s: centre=(%.0f,%.0f) shift=%.0f r=%.0f dist=%.0f angle=%.0f want=%.0f place=%d/%d spd=%.1f/%.1f y=%.1f goal=%.1f target=%p tdist=%.0f",
            v,s.engage ? " (fighting)" : "",h.orbitCentre[0],h.orbitCentre[2],w.orbitShift,Cfg().heliGuardRadius,w.orbit.dist,
            w.orbit.angle*180.0f/kPi,w.orbit.want*180.0f/kPi,w.orbit.place,w.orbit.count,std::sqrt(Dot2(h.vel,h.vel)),w.orbit.speed,pos[1],
            w.height,s.engage ? h.target.obj : nullptr,s.engage ? Dist2(pos,s.aim) : 0.0f);
    }
    if(!c.logDue)return;
    h.loggedAt=ms;
    const float speed=std::sqrt(Dot2(h.vel,h.vel)),aimedLead=Dist2(s.aim,s.lead);
    const Avoidance& a=c.avoid;
    Log("HELI v=%p %s%s flight=%d.%d ammo=%d/%d/%d y=%.1f goal=%.1f vy=%.2f thr=%.3f hover=%.3f rotor=%.3f fwd=%.2f lat=%.2f yaw=%.2f rate=%.0fdeg/s sign=%d dGoal=%.0f ground=%d target=%p dist=%.0f off=%.0fdeg miss=%.1fdeg pitch=%.0fdeg gun=%d msl=%d spd=%.1f want=%.1f dipWant=%.0fdeg cone=%.1fdeg lead=%.1f tv=%.1f los=%.0fdeg/s ahead=%.0f clear=%.0f roof=%.0f any=%.0f/%X rotorWall=%.1f/%d over=%.0f lift=%.0f%s%s",
        v,s.perched ? "perched " : "",kModeNames[static_cast<int>(mode)],
        s.flight.group,s.flight.wing,s.arms.ammo[0],s.arms.ammo[1],s.arms.ammo[2],pos[1],w.height,h.vel[1],c.throttle,h.hover,c.rotor,
        c.stickF,c.stickL,c.yaw,h.yawRate*180.0f/kPi,h.yawSign,w.off,s.grounded,
        s.engage ? h.target.obj : nullptr,s.dist,c.offYaw*180.0f/kPi,shot.miss,-s.dip*180.0f/kPi,shot.gun,shot.missile,
        speed,std::sqrt(Dot2(w.vel,w.vel)),s.dipWant*180.0f/kPi,shot.cone,aimedLead,std::sqrt(Dot2(h.tgtVel,h.tgtVel)),s.losRate*180.0f/kPi,
        a.ahead,a.clear,a.roof,a.anyRoof,a.anyFlags,a.rotor.nearest,a.rotor.walls,a.rotor.roof,h.losLift,s.hidden ? " hidden" : "",s.wallAhead ? " wall" : "");
    if(s.store)Log("HELI v=%p store: miss=%.1f allowed=%.1f range=%.0f frames=%.0f worth=%d ready=%d aimed=%d ammo=%d",
                   v,s.storePass.miss,s.storeTol,s.storeRange,s.storePass.frames,s.storeWorth,StoreReady(h,s),s.storeAim,h.storeAmmo);
}

// The soft edge (airbound.h; the user 2026-10-06: a small edge before the edge, past it they come back). A heli is
// held inside the move area (shrunk by its inset, veh+kAreaInset) by the stock input, which teleports it back: one
// chasing out there sat on that edge (or, on the big map, 650 m out past the ground's edge, BigWorld's widened area).
// Its edge: that box and the play edge (world.h PlayEdge) overlapped; its soft edge that less the band (ini HeliSoftEdge,
// at least what it takes to stop from full speed, kHeliSoftReact s of it at full speed included). Its post and its hold
// are put inside it (a guard post or a map command's point out there: its guard circle stays inside), and its wanted
// velocity out across it is cut to what still stops on it (LimitOut); past it, in at kHeliBackShare of its top speed.
// Rescuing or landing by the player it goes where the player is.
constexpr std::size_t kAreaInset=0xE00;
constexpr float kHeliSoftReact=0.5f,kHeliBackShare=0.3f;
void SoftEdge(Heli& h,const Sense& s,Mode mode,Want& w) noexcept {
    const airbound::Box edge=HeldBox(At<float>(s.v,kAreaInset));   // mapbounds.h
    const float brake=h.stopDecel>0.5f ? h.stopDecel : 0.5f;
    const float stop=h.top*h.top/(2.0f*brake)+h.top*kHeliSoftReact,least=Cfg().heliSoftEdge;
    float band=stop>least ? stop : least;
    const float most=airbound::HalfOf(edge)*0.5f;
    if(band>most)band=most;
    const airbound::Box soft=airbound::Inset(edge,band);
    airbound::ClampIn(soft,h.post,Cfg().heliGuardRadius);
    airbound::ClampIn(soft,h.hold,0.0f);
    const bool out=!airbound::Inside(soft,s.pos);
    if(out!=h.edgeOut) {
        h.edgeOut=out;
        Log("HELI v=%p %s its soft edge at (%.0f,%.0f): band %.0f, edge (%.0f,%.0f)-(%.0f,%.0f)",s.v,out ? "past" : "back inside",s.pos[0],
            s.pos[2],band,edge.lo[0],edge.lo[1],edge.hi[0],edge.hi[1]);
    }
    if(mode==Mode::rescue || mode==Mode::land)return;
    airbound::LimitOut(soft,s.pos,brake,kHeliSoftReact,h.top*kHeliBackShare,w.vel);
    const float top=CeilingY()-Cfg().airSoftCeil;
    if(w.height>top)w.height=top;
}

void MirrorStick(unsigned char* v,const Control& c) noexcept;   // online: the input block onto seat 0's stick (below)

// A sortie's flight this frame (HeliSortie; sortie_plan.h): true when it set `w` (Steer then flies it as a hold: no aim
// dip), with its nose point (sortieFace) where it wants one; false once it leaves (StartLeave), or with none.
//   heliStrafe  low along its line over the mark (its guns and missiles at what comes before the nose), on past it, away
//   heliCircle  round the mark on kCircleRadius, kCircleAlt up, once (sortie::Lap): the door guns on the middle (a 410
//               flies nose first, its doors to the sides), a nose-gun 506 sideways with its nose on the middle; away
bool SortieFly(Heli& h,const Sense& s,Want& w) noexcept {
    h.sortieFace=false;
    if(h.sortie==SortiePass::none || Leaving(h) || !h.called)return false;
    // A missile left (holder 2's rounds fell since last frame): one more, at its target (Fire's intent alone may have been
    // held: HoldFire, the weapon not ready).
    const std::int32_t left=s.arms.ammo[2];
    if(left>=0 && h.sortieMissileLeft>=0 && left<h.sortieMissileLeft) {
        if(h.target && h.struckCount<static_cast<int>(sizeof(h.struck)/sizeof(h.struck[0])))h.struck[h.struckCount++]=h.target;
    }
    h.sortieMissileLeft=left;
    const float* mark=h.sortieLine.at;
    w=Want{};
    switch(h.sortie) {
    case SortiePass::heliStrafe: {
        if(sortie::Along(h.sortieLine,s.pos)>sortie::kHeliPassBeyond){StartLeave(h,s.pos,s.fwd,"sortie: its pass made");return false;}
        float p[3];sortie::Ahead(h.sortieLine,s.pos,sortie::kHeliStrafeLead,p);
        float d[3]={p[0]-s.pos[0],0.0f,p[2]-s.pos[2]};
        const float l=std::sqrt(Dot2(d,d));
        if(l>1e-3f)for(float& x:d)x*=h.top/l;
        std::memcpy(w.vel,d,12);w.height=mark[1]+sortie::kHeliStrafeAlt;
        return true;
    }
    case SortiePass::heliCircle: {
        const float d=Dist2(s.pos,mark);
        if(d>sortie::kCircleRadius+150.0f) {   // on its way to the circle: at it at full speed
            Arrive(h,s.pos,mark,kRest,w.vel);
            Limit2(w.vel,h.top);
        } else sortie::CircleVelocity(mark,s.pos,sortie::kCircleRadius,sortie::kCircleSpeed,h.sortieTurn,w.vel);
        w.off=std::fabs(d-sortie::kCircleRadius);w.height=mark[1]+sortie::kCircleAlt;
        if(w.off<sortie::kCircleNear)sortie::LapStep(h.sortieLap,mark,s.pos);
        if(s.type->guns==Guns::nose){h.sortieFace=true;std::memcpy(h.sortieFaceAt,mark,12);}
        if(sortie::LapDone(h.sortieLap) || s.ms-h.sortieAt>sortie::kCircleMs) {
            StartLeave(h,s.pos,s.fwd,sortie::LapDone(h.sortieLap) ? "sortie: its circle flown" : "sortie: its circle took too long");
            h.sortieFace=false;
            return false;
        }
        return true;
    }
    default:
        return false;
    }
}

void Fly(Heli& h,unsigned char* v,bool playerAboard) noexcept {
    using perfprobe::work::Air;
    perfprobe::work::AirClock timer;
    Sense s{};
    if(!SenseFrame(h,v,playerAboard,s))return;
    timer.Mark(Air::HeliSense);
    Advance(h,s);
    Mode mode=SelectMode(h,s);
    Want w=FlyMode(h,s,mode);
    // A sortie flies its own pass (SortieFly): its stick from the velocity it wants, no aim dip; the guns as ever.
    if(SortieFly(h,s,w) && (mode==Mode::aim || mode==Mode::run || mode==Mode::extend || mode==Mode::circle ||
                            mode==Mode::guardFight || mode==Mode::guard))mode=Mode::hold;
    SoftEdge(h,s,mode,w);
    const Control c=Steer(h,s,mode,w);
    MirrorStick(v,c);
    const Shot shot=Fire(h,s,mode);
    timer.Mark(Air::HeliRest);
    FlyLog(h,s,mode,w,c,shot);
}
}  // namespace

bool GunBarrel(const unsigned char* v,const unsigned char* weapon,float* pos,float* dir) noexcept {
    __try { return Barrel(v,weapon,pos,dir); } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool IsHelicopter(const void* vehicle) noexcept { return TypeOf(vehicle)!=nullptr; }
bool UsesHelicopterPilot(const void* vehicle) noexcept { return PilotTypeOf(vehicle)!=nullptr; }
bool LivePilotHelicopter(const ObjRef& ref) noexcept {
    return objref::Alive(ref) && UsesHelicopterPilot(ref.obj);
}

// The takeoff cue (HeliCue): the player at the controls of a stock helicopter (not a plugin jet on a 506 body) with
// it on the ground (contact bit 1). The lift per rotor speed +0x1610 and the mass factor +0x161C give the rotor that
// lifts it (aim::HoverRotor: 0.424 for the 506's 34 / 60; the cue was missing for the 506 and stuck at 1% for the 602
// while it took +0x1610 for 70).
namespace {

// ---- A stock helicopter's stores weigh it (test hub #39; store_burden.h, docs/re/aircraft-re.md §2「挂载重量」) ----
// Its mass over clean: seat 0's stores (stores.cpp ReadStores: the rounds left and the pylons they were loaded on) and
// the soldiers aboard (SeatedCrewMass) over its class's clean mass (HeliType::mass). 1 for a plugin body (jet.cpp and the others weigh their own: BurdenOf), a
// craft that is no stock helicopter, or an empty one.
float HeliMass(const unsigned char* v) noexcept {
    const HeliType* const t=TypeOf(v);
    if(!t || !(t->mass>0.0f) || BodyOf(v)!=PluginBody::none)return 1.0f;
    Store st[kMostStores];
    const int n=ReadStores(const_cast<unsigned char*>(v),st,kMostStores);
    const float crewKg=SeatedCrewMass(v);
    return n>0 || crewKg>0.0f ? BurdenOver(t->mass,st,n,crewKg).mass : 1.0f;
}
// Its lift per rotor speed and horizontal blend as its physics step reads them (HeliPhysicsHook weighs them for the step
// alone: every other reader and writer of +0x1610 / +0x1630 (Tune, the assists, the cue) sees and keeps its own).
// The lift its height leaves it (AirLift, below: 1 but under the local player).
float AirLift(const unsigned char* v) noexcept;
burden::HeliFlight WeighedFlight(const unsigned char* v) noexcept {
    return burden::Weighed(burden::HeliFlight{At<float>(v,kLiftPerRotor),At<float>(v,kBlend)},HeliMass(v));
}
burden::HeliFlight FlightNow(const unsigned char* v) noexcept {
    burden::HeliFlight f=WeighedFlight(v);
    f.lift*=AirLift(v);
    return f;
}
// The real rotorcraft the mouse flight flies it as (heli_aero.h; docs/re/aircraft-re.md「玩家鼠标飞行」's table): the 409
// Nereid an AH-64D, the 410 Brute a CH-47F, the 506 class by its lift (heli_movement: the Eros 34, the Heron 602 70) a
// light MD 530F or a heavy Mi-24V.
constexpr float kHeavyLift=52.0f/60.0f;   // +0x1610 (lift / 60) between the Eros's 34 and the Heron's 70
const heliaero::Rotorcraft& AirframeOf(const unsigned char* v) noexcept {
    const HeliType* const t=TypeOf(v);
    if(t && t->vtable==kVt409)return heliaero::kApache;
    if(t && t->vtable==kVt410)return heliaero::kChinook;
    return At<float>(v,kLiftPerRotor)>kHeavyLift ? heliaero::kHind : heliaero::kLittleBird;
}
SRWLOCK cueLock=SRWLOCK_INIT;
HeliCue cue{};
// the step it was published in (step_fresh.h): HeliCueStep, every step the player's heli is on the ground
stepfresh::Step cueStep=0;
}  // namespace

void HeliCueStep(unsigned char* v) noexcept {
    if(!UsesHelicopterPilot(v) || SeatCount(v)==0 || SeatRider(SeatAt(v,0))!=Rider::player)return;
    if(!(At<unsigned char>(v,kContact)&2))return;
    const float lift=FlightNow(v).lift,mass=At<float>(v,kLiftMass);
    if(!(lift>1e-3f) || !(mass>0.0f) || !std::isfinite(lift+mass))return;
    AcquireSRWLockExclusive(&cueLock);
    cue=HeliCue{At<float>(v,kRotor),aim::HoverRotor(lift,mass)};
    cueStep=stepfresh::Now();
    ReleaseSRWLockExclusive(&cueLock);
}

bool PlayerHeliCue(HeliCue* out) noexcept {
    AcquireSRWLockShared(&cueLock);
    const bool fresh=stepfresh::Fresh(cueStep);
    if(fresh)*out=cue;
    ReleaseSRWLockShared(&cueLock);
    return fresh;
}

namespace {
// See kSpeedGain: the heli's own top speed and brake, and with heliSpeed above its stock top speed (or
// heliYawRate above its yaw limit) the params Fly writes back every frame.
void Tune(Heli& h,const unsigned char* v) noexcept {
    h.top=kTopSpeed;h.stopDecel=kStopDecel;h.tuned=false;
    const float k=At<float>(v,kSpeedGain),b=At<float>(v,kBlend),d=At<float>(v,kDamp);
    const float yaw=At<float>(v,kMaxYaw),smooth=At<float>(v,kYawSmooth);
    const float denom=1.0f-d*(1.0f-b);
    if(!std::isfinite(k+b+d+yaw+smooth) || k<=0.0f || b<=0.0f || b>=1.0f || d<=0.5f || d>=1.0f || denom<1e-6f)return;
    h.params[0]=k;h.params[1]=b;h.params[2]=yaw;h.params[3]=smooth;
    std::memcpy(h.stock,h.params,sizeof(h.stock));
    const float frames=Cfg().heliAgility*60.0f,stockTop=b*k/denom;
    h.top=stockTop;h.stopDecel=kStopShare*stockTop*denom*60.0f;
    if(Cfg().heliSpeed>stockTop && frames>=30.0f) {
        // A strongly damped heli (Heron: d=.99) cannot coast for HeliAgility=4 s with a positive
        // blend. Keep its quicker stock response instead of abandoning the requested speed.
        const float useFrames=std::fmin(frames,1.0f/denom);
        const float blend=1.0f-(1.0f-1.0f/useFrames)/d;   // 1-d*(1-blend) = 1/useFrames
        if(blend>0.0f && blend<1.0f) {
            h.params[1]=blend;h.params[0]=Cfg().heliSpeed/(useFrames*blend);
            h.top=Cfg().heliSpeed;h.stopDecel=kStopShare*h.top*60.0f/useFrames;h.tuned=true;
        }
    }
    const float yawWant=Cfg().heliYawRate*kPi/180.0f;
    if(yawWant>std::fabs(yaw)){h.params[2]=yawWant*aim::YawSign(yaw);h.params[3]=smooth<kTunedYawSmooth ? kTunedYawSmooth : smooth;h.tuned=true;}
    Log("HELI v=%p tune: stock k=%.2f b=%.5f d=%.4f top=%.1fm/s tau=%.1fs yaw=%.0fdeg/s smooth=%.4f -> k=%.2f b=%.5f top=%.1fm/s brake=%.2fm/s2 yaw=%.0fdeg/s smooth=%.4f%s",
        v,k,b,d,stockTop,1.0f/denom/60.0f,yaw*180.0f/kPi,smooth,h.params[0],h.params[1],h.top,h.stopDecel,h.params[2]*180.0f/kPi,h.params[3],h.tuned ? "" : " (stock)");
}
}  // namespace

bool HeliCrewed(const void* vehicle) noexcept {
    const HeliType* const type=PilotTypeOf(vehicle);
    if(!type)return false;
    const ULONGLONG ms=GameMs();
    // Its own entry (started afresh), a free one, a gone object's at the same address or a stale one's: never
    // a live heli's.
    Heli* slot=Find(vehicle);
    for(auto& h:helis)if(!slot && (!h.ref || h.ref.obj==vehicle || ms-h.seen>kStaleMs))slot=&h;
    if(!slot) {
        if(ms-fullLoggedAt>10000){fullLoggedAt=ms;Log("HELI table full (16 flown): v=%p not flown by the plugin",vehicle);}
        return false;
    }
    *slot=Heli{};slot->ref=ObjRef::Of(vehicle);slot->type=type;slot->crewedAt=slot->seen=ms;slot->seenFrame=GameFrame();
    const auto c=static_cast<const unsigned char*>(vehicle);
    Log("HELI v=%p crewed (%s): the plugin flies it; maxTilt=%.3f",vehicle,type->name,At<float>(c,0x1640));
    Tune(*slot,c);
    return true;
}

namespace {
// The heli's own speed and yaw params back (Tune's stock), once its NPC no longer flies it: the player bumped it out
// (the user, 2026-10-05: a stock heli the player flies "drifts, does not stop": they flew on the NPC's tuning, its
// velocity settling over HeliAgility's 4 s instead of the stock few tenths), or the seat emptied. Left on, a later
// crew's Tune also took them for the stock ones. Its NPC back, Fly applies them again.
void Restore(Heli& h,unsigned char* v) noexcept {
    if(!h.applied)return;
    h.applied=false;
    Put<float>(v,kSpeedGain,h.stock[0]);Put<float>(v,kBlend,h.stock[1]);
    Put<float>(v,kMaxYaw,h.stock[2]);Put<float>(v,kYawSmooth,h.stock[3]);
    Log("HELI v=%p no NPC pilot: its own params back (k=%.2f b=%.5f yaw=%.0fdeg/s smooth=%.4f)",v,h.stock[0],h.stock[1],
        h.stock[2]*180.0f/kPi,h.stock[3]);
}
}  // namespace

namespace {
// The player's hover assist (ini PlayerHeliStopSec; the user, 2026-10-05: a stock heli "drifts, does not stop"): the
// stock helis' horizontal velocity settles over ~13 s (d 0.999, blend 0.0003: the log's "tau=12.8s"), so let go it
// slides on. The heli's own params made to settle over PlayerHeliStopSec instead, as Tune does for the NPC (the game's
// own velocity law, nothing written to the velocity): blend from 1-d*(1-blend) = 1/frames, k keeping its stock top
// speed (b k / (1-d (1-b))). Written every frame the player flies it (as Fly does), the stock ones back as they get off.
// The mouse-aim flight's own params (PlayerMouseTune): the heli's max yaw rate and smoothing, its rotor's up / down
// rates and its tilt smoothing are kept with the speed params and put back as the player gets off (or takes a pad).
struct Assist { ObjRef ref; float k,b,yaw,smooth,rotorUp,rotorDown,tilt; ULONGLONG seen; bool said,yawSaid; };
Assist assists[8];
constexpr ULONGLONG kAssistStaleMs=2000;
void RetirePilot(const unsigned char* v) noexcept;

void AssistOff(unsigned char* v) noexcept {
    for(auto& a:assists) {
        if(!a.ref.Is(v))continue;
        Put<float>(v,kSpeedGain,a.k);Put<float>(v,kBlend,a.b);Put<float>(v,kMaxYaw,a.yaw);Put<float>(v,kYawSmooth,a.smooth);
        Put<float>(v,kRotorUp,a.rotorUp);Put<float>(v,kRotorDown,a.rotorDown);Put<float>(v,kTiltSmooth,a.tilt);
        a=Assist{};
        RetirePilot(v);
        Log("HELI v=%p the player is off: its own speed and yaw params back",v);
    }
}

// The player's record of the heli: its first frame under the player takes its params as its own (Restore: no NPC
// tuning left on it).
Assist* AssistOf(unsigned char* v) noexcept {
    const ULONGLONG ms=GameMs();
    Assist* a=nullptr;
    for(auto& x:assists)if(x.ref.Is(v))a=&x;
    if(!a) {
        for(auto& x:assists)if(!a && (!x.ref || ms-x.seen>kAssistStaleMs))a=&x;
        if(!a)return nullptr;
        *a=Assist{ObjRef::Of(v),At<float>(v,kSpeedGain),At<float>(v,kBlend),At<float>(v,kMaxYaw),At<float>(v,kYawSmooth),
                  At<float>(v,kRotorUp),At<float>(v,kRotorDown),At<float>(v,kTiltSmooth),ms,false,false};
    }
    a->seen=ms;
    return a;
}

// The instructor's actuators (AimFly), each at least as quick as it needs and put back with the pad (or off):
//  - yaw: enough native angle authority/smoothing to track its rate command (AimFly inverts that angle-state lag).
//    +1634 is NOT rad/s: the native spring converts the angle to angular velocity. HeliYawRate remains the player's
//    desired rate limit;
//  - the rotor's up / down rates (0x656744 / 0x656770: rotor += rate (throttle - rotor) a frame) to aim::kPlayerRotorRate:
//    the stock 0.001 / 0.0007 lag the collective by 17 / 24 s, and no throttle can make up for it (heliaim.h
//    CollectiveThrottle; heli_aim_check's "before" rows porpoise +-10 m for 40 s after one climb);
//  - the tilt smoothing (+0x1644, pitch = lerp(pitch, maxTilt x input, it) 0x654E69) to kPlayerTiltSmooth: the stock
//    0.005 a frame lagged the nose 3 s behind the mouse. heli_wt.h eases its disk tilt (the force) at the same rate.
constexpr float kPlayerTiltSmooth=0.05f;
float AtLeast(float stock,float want) noexcept { return std::isfinite(stock) && stock>want ? stock : want; }
using HeliPhysicsFn=void(__fastcall*)(unsigned char*);
HeliPhysicsFn heliPhysicsNext=nullptr;

void PlayerMouseTune(unsigned char* v,bool mouse,bool grounded=false) noexcept {
    Assist* const a=AssistOf(v);
    if(!a)return;
    const float yaw=a->yaw,smooth=a->smooth,want=Cfg().heliYawRate*kPi/180.0f;
    if(!std::isfinite(yaw+smooth+a->rotorUp+a->rotorDown+a->tilt))return;
    if(!mouse) {
        Put<float>(v,kMaxYaw,yaw);Put<float>(v,kYawSmooth,smooth);
        Put<float>(v,kRotorUp,a->rotorUp);Put<float>(v,kRotorDown,a->rotorDown);Put<float>(v,kTiltSmooth,a->tilt);
        return;
    }
    // On the ground keep the craft's own stock rotor spin-up/down rates so boarding and liftoff spool up naturally
    // (no instant idle RPM or instant takeoff). In flight, War Thunder constant-RPM governor smoothly holds kOperatingRotor
    // while collective pitch modulates kLiftPerRotor in HeliPhysicsHook.
    if(grounded) {
        Put<float>(v,kRotorUp,a->rotorUp);Put<float>(v,kRotorDown,a->rotorDown);
    } else if(heliPhysicsNext) {
        Put<float>(v,kRotorUp,AtLeast(a->rotorUp,aim::kGovernorRotorRate));
        Put<float>(v,kRotorDown,AtLeast(a->rotorDown,aim::kGovernorRotorRate));
    } else {
        Put<float>(v,kRotorUp,AtLeast(a->rotorUp,aim::kPlayerRotorRate));
        Put<float>(v,kRotorDown,AtLeast(a->rotorDown,aim::kPlayerRotorRate));
    }
    Put<float>(v,kTiltSmooth,AtLeast(a->tilt,kPlayerTiltSmooth));
    if(!(want>std::fabs(yaw))){Put<float>(v,kMaxYaw,yaw);Put<float>(v,kYawSmooth,smooth);return;}
    Put<float>(v,kMaxYaw,want*aim::YawSign(yaw));Put<float>(v,kYawSmooth,smooth<kTunedYawSmooth ? kTunedYawSmooth : smooth);
    if(!a->yawSaid && (a->yawSaid=true))
        Log("HELI v=%p player turn limit %.0f deg/s: native angle authority %.0f deg, smoothing %.4f (its own %.0f deg, %.4f)",v,
            Cfg().heliYawRate,want*180.0f/kPi,
            smooth<kTunedYawSmooth ? kTunedYawSmooth : smooth,yaw*180.0f/kPi,smooth);
}

// The mouse-aim flight (`mouse`) flies heli_wt.h's model through the stock law instead: its own b and d kept, k raised to
// heliwt::Authority / b (b k the most a frame's stick moves its velocity), AimFly's NativeStick asking each step's change.
void PlayerAssist(unsigned char* v,bool hoverMode=false,bool mouse=false) noexcept {
    const float sec=hoverMode ? Cfg().playerHeliStopSec : 0.0f;
    Assist* const a=AssistOf(v);
    if(!a)return;
    const float k=a->k,b=a->b,d=At<float>(v,kDamp);
    const float denom=1.0f-d*(1.0f-b),frames=std::fmax(sec*60.0f,15.0f);
    if(!std::isfinite(k+b+d) || k<=0.0f || b<=0.0f || b>=1.0f || d<=0.5f || d>=1.0f || denom<1e-6f)return;
    if(mouse) {
        const heliaero::Rotorcraft& r=AirframeOf(v);
        const float authority=heliwt::Authority(d,b,r);
        if(!a->said) {
            a->said=true;
            Log("HELI v=%p player flight (War Thunder model) as %s: top %.1f m/s (published %.1f, Vne %.1f), stock b=%.5f d=%.4f "
                "k=%.2f -> b k=%.2f m/s a frame",v,r.type,heliwt::TopOf(r,1.0f),r.published,r.vne,b,d,k,authority);
        }
        Put<float>(v,kSpeedGain,authority/b);Put<float>(v,kBlend,b);
        return;
    }
    const float blend=1.0f-(1.0f-1.0f/frames)/d;
    const float nativeTop=b*k/denom,top=std::fmax(nativeTop,Cfg().heliSpeed);
    const float response=sec>0.0f && blend>b && blend<1.0f ? blend : b;
    if(!a->said) {
        a->said=true;
        Log("HELI v=%p player flight: top %.1f m/s (stock %.1f)",v,top,nativeTop);
    }
    Put<float>(v,kSpeedGain,top*(1.0f-d*(1.0f-response))/response);
    Put<float>(v,kBlend,response);
}

// ---- The player at the stick of a stock helicopter: the mouse-aim flight and the helicopter HUD's readout ----
// The mouse-aim flight (ini HeliMouseAim, heliaim.h's instructor; keyboard and mouse only: a pad keeps the stock control):
// the stock input (slot 55) copies LX, the trigger, LY and RX to the heli and never RY, so the mouse's Y only ever moved
// the camera (heli-input-re.md §2, §4). After it (HeliFrame runs in its post-hook, crew.cpp InputHook, so slot 57 reads
// this frame's values) the input block is written in three layers:
//  1. the attitude wanted (aim::Instructor): the mouse's heading, the collective's climb (Space / brake key; let go: the
//     height held in the hover mode); the rotor disk's tilt (heli_wt.h Wanted, the War Thunder model, 2026-11-30): W / S
//     tilt it forward / back, A / D sideways, a turn banks it for its centripetal, the hover mode's keys let go brake;
//  2. the attitude controller: the yaw onto the aim's heading through the native yaw lag's inverse (aim::PlayerYawInput;
//     + grows the heading angle with a positive max yaw rate, aim::YawSign), the pitch and roll the disk's tilt
//     (PlayerAttitudeHook hands them to the attitude function alone);
//  3. the native input block: forward / lateral the stick that makes the stock velocity law (docs/re/aircraft-re.md §2) take
//     the model's step (heliwt::Accel: the tilt's thrust, the drag, the climb's trade; heliwt::NativeStick), the throttle
//     the collective through the rotor lag's inverse (aim::CollectiveThrottle), on the actuators PlayerMouseTune quickens.
// PlayerAssist runs first (its k the model's authority). On the ground (OnGround:
// contact bit 1 with the map under it, not perched on a body) nothing horizontal and the stock throttle, Space
// spinning it up to lift off; for kLiftOffMs after it no horizontal stick (the NPC's lift-off).
// The readout (PlayerHeliHud) is gathered while the mouse flies it, the HUD (ini HeliFlightHud) is on or the warnings are
// heard (ini WarnAudio, warn.cpp): the mouse's aim is drawn whenever it flies, the HUD around it only with HeliFlightHud.
constexpr std::size_t kSeatPad=0x2B0,kSeatLX=0x2C0,kSeatLY=0x2C4,kSeatRX=0x2D0,kSeatRY=0x2D4,kSeatAscend=0x2E0;   // §4
constexpr float kPlayerClimb=6.0f;     // m/s: Space / the brake key (the stock rotor's most is ~8: aircraft-re.md)
constexpr float kPlayerMark=800.0f;    // m: the mouse view direction marked ahead
constexpr float kMovingSpeed=5.0f;     // m/s: slower, it has no flight path to mark (the HUD shows its drift)
constexpr float kThreatRadius=20.0f;   // m: a missile's lock point this near it homes on it (playerjet.cpp's)
constexpr float kGpwsSlack=1.0f;       // m/s over the descent key's sink before the ground-proximity warning counts it
struct Pilot {
    ObjRef ref;
    ULONGLONG seen,lastMs,groundAt,inputLogAt;
    float prev[3],vel[3];
    bool havePrev;
    float aim[3];                      // the mouse's aim (heliaim.h), a world direction
    aim::Hold hold;
    aim::HoverMode mode;
    float hover;                       // the rotor that holds its height (learned, StockThrottle)
    float hoverMass;
    float prevHeading,yawRate;
    float pitchIn,rollIn;              // the attitude the controller asks this frame (PlayerAttitudeHook's pitch / roll input)
    heliwt::Tilt tilt;                 // the rotor disk's tilt (heli_wt.h: eased toward the one wanted as the nose is)
    float collective,liftScale;        // War Thunder collective (0..1) and per-frame kLiftPerRotor scale while airborne
    atmo::Air air=atmo::kSeaLevel;     // the air at its height this frame (PlayerHeli: atmosphere.h)
    float airLift=1.0f;                // the stock lift's share its height leaves it (AirLiftOf), 1 at sea level
    bool collectiveActive;
    bool flying;                       // the mouse-aim flight wrote its input last frame (logged as it changes)
};
Pilot pilots[4];
// The room's origin moved: where each was last frame, and where it is to be, move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Pilot& p:pilots)AddOffset(p.prev,off);
    for(Heli& h:helis) {
        for(float* p:{h.prev,h.pos,h.hold,h.extendTo,h.tgtPrev,h.pPrev,h.post,h.orbitCentre,h.ownPost,h.ownHold,h.ferryAt})AddOffset(p,off);
        AddOffset(h.sortieLine.at,off);AddOffset(h.cmd.at,off);
        for(Door& d:h.doors)AddOffset(d.tgtPrev,off);
    }
    AddOffset(still,off);AddOffset(trackLast,off);
    for(auto& t:track){t.x+=off[0];t.z+=off[2];}
    area.centre[0]+=off[0];area.centre[1]+=off[2];
    for(Rescue& r:rescues)if(r.phase!=RescuePhase::none)AddOffset(r.goal,off);
    if(call.phase!=CallPhase::idle)AddOffset(call.at,off);
    for(int i=0;i<pads.count;++i)AddOffset(pads.at[i],off);
    for(auto& w:pads.watch)if(w.v)AddOffset(w.at,off);
});
void RetirePilot(const unsigned char* v) noexcept {
    for(auto& p:pilots)if(p.ref.Is(v)){p=Pilot{};return;}
}
// The camera is fetched on another thread. Publish a complete immutable target; only the camera owns its ease state.
struct PilotView { ObjRef ref;const unsigned char* seat;ULONGLONG ms;float target[3]; };
SRWLOCK pilotViewLock=SRWLOCK_INIT;
PilotView pilotView{};
void PublishPilotView(const PilotView& view) noexcept {
    AcquireSRWLockExclusive(&pilotViewLock);pilotView=view;ReleaseSRWLockExclusive(&pilotViewLock);
}
// The eased view direction (camera thread) both the third person's orbit and the cockpit's first person look along;
// the orbit's radius / heights are taken from the native locator camera the first time it places it (`orbit`).
struct PilotCamera { ObjRef ref;const unsigned char* seat;ULONGLONG ms;float dir[3];bool orbit;float radius,up,rise; };
PilotCamera pilotCamera{};


// In the stock slot-57 physics, 0x654A80 uses input+8 for pitch (0x654E69), then the caller uses the original input+8
// for forward velocity (0x651E2F). Keep those uses separate only for this frame's local mouse pilot.
constexpr std::size_t kPlayerAttitude=0x654A80,kPlayerAttitudeCopied=14,kPlayerMaxTilt=0x1640;
const unsigned char kPlayerAttitudeSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57};
constexpr std::size_t kPlayerYawUpdate=0x654E3F,kPlayerYawConvert=0x6CE9C1,kPlayerYawState=0x1604,kPlayerYawSpring=0x1620;
const unsigned char kPlayerYawUpdateSig[]={0xF3,0x0F,0x10,0x4B,0x74,0x44,0x0F,0x28,0xDB,0xF3,0x0F,0x59,0x4F,0x10,
    0xF3,0x0F,0x10,0xA3,0x84,0,0,0,0xF3,0x0F,0x5C,0x4B,0x44,0xF3,0x0F,0x59,0x4B,0x78,0xF3,0x0F,0x58,0x4B,0x44,
    0xF3,0x0F,0x11,0x4B,0x44};
const unsigned char kPlayerYawConvertSig[]={0xF3,0x41,0x0F,0x59,0xD1,0xF3,0x0F,0x5E,0x15,0x8A,0x09,0x0D,0x01};
using PlayerAttitudeFn=void(__fastcall*)(unsigned char*,void*,const float*,const unsigned char*);
PlayerAttitudeFn playerAttitudeNext=nullptr;

// This frame's attitude input of the local mouse pilot of the heli whose attitude block is `attitude` (AimFly's).
bool PlayerAttitudeInput(const unsigned char* attitude,float* pitch,float* roll) noexcept {
    if(!Cfg().enabled || !Cfg().heliMouseAim)return false;
    for(const auto& p:pilots) {
        const auto v=static_cast<const unsigned char*>(p.ref.obj);
        if(!v || v+kHeadRight!=attitude || !p.flying || p.lastMs!=GameMs() || !p.ref.Is(v) || v[kDead])continue;
        if(!SeatCount(v))return false;
        const auto seat=SeatAt(const_cast<unsigned char*>(v),0);
        if(SeatRider(seat)!=Rider::player || At<unsigned char>(seat,kSeatPad)!=0)return false;
        if(edf::RemoteRider(At<const unsigned char*>(seat,kSeatRider)))return false;
        *pitch=p.pitchIn;*roll=p.rollIn;
        return true;
    }
    return false;
}

void __fastcall PlayerAttitudeHook(unsigned char* attitude,void* body,const float* input,const unsigned char* contact) {
    alignas(16) float own[5];
    const float* use=input;
    __try {
        float pitch=0.0f,roll=0.0f;
        if(input && PlayerAttitudeInput(attitude,&pitch,&roll)) {
            std::memcpy(own,input,sizeof(own));own[0]=roll;own[2]=pitch;use=own;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    playerAttitudeNext(attitude,body,use,contact);
}

bool InstallPlayerAttitude() noexcept {
    if(playerAttitudeNext)return true;
    if(!Matches(kPlayerAttitude,kPlayerAttitudeSig,sizeof(kPlayerAttitudeSig)))return false;
    if(!Matches(kPlayerYawUpdate,kPlayerYawUpdateSig,sizeof(kPlayerYawUpdateSig)) ||
       !Matches(kPlayerYawConvert,kPlayerYawConvertSig,sizeof(kPlayerYawConvertSig)))return false;
    unsigned char trampoline[kPlayerAttitudeCopied+14];
    std::memcpy(trampoline,kPlayerAttitudeSig,kPlayerAttitudeCopied);
    const unsigned char jump[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(trampoline+kPlayerAttitudeCopied,jump,6);
    const auto back=reinterpret_cast<std::uintptr_t>(image+kPlayerAttitude+kPlayerAttitudeCopied);
    std::memcpy(trampoline+kPlayerAttitudeCopied+6,&back,8);
    void* const code=edf::AllocateNearCode(image+kPlayerAttitude,trampoline,sizeof(trampoline));
    if(!code)return false;
    unsigned char patch[kPlayerAttitudeCopied];std::memcpy(patch,jump,6);
    const auto hook=reinterpret_cast<std::uintptr_t>(&PlayerAttitudeHook);
    std::memcpy(patch+6,&hook,8);
    playerAttitudeNext=reinterpret_cast<PlayerAttitudeFn>(code);
    if(edf::PatchCode(image+kPlayerAttitude,kPlayerAttitudeSig,patch,sizeof(patch)))return true;
    playerAttitudeNext=nullptr;VirtualFree(code,0,MEM_RELEASE);
    return false;
}

// The stock helicopters' physics step (HelicopterBase 0x6519A0, H: the 506's slot 57 0x61B710, the 409's 0x64AF90 and the
// 410's 0x64D870 each call it first; HelicopterBase's own slot 57 is it). It reads the lift per rotor speed +0x1610
// (0x651F29: vy' = lerp(1, +0x1618, t) vy + rotor x +0x1610) and the blend +0x1630 (0x651E91: v' = d v + b (k stick - d v))
// each frame and writes neither (docs/re/aircraft-re.md §1-2), so a craft's stores weigh it for the step alone
// (store_burden.h Weighed): the fields hold its own again as the step returns. Prologue (15 bytes, no rip-relative
// operand): mov rax,rsp; mov [rax+10h],rbx; mov [rax+18h],rsi; mov [rax+20h],rdi.
constexpr std::size_t kHeliPhysics=0x6519A0,kHeliPhysicsCopied=15;
const unsigned char kHeliPhysicsSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0x48,0x89,0x70,0x18,0x48,0x89,0x78,0x20};
constexpr int kWeighedSaid=8;
std::atomic<int> weighedSaid{0};

bool PlayerCollectiveScale(const unsigned char* v,float* scale) noexcept {
    if(!Cfg().enabled || !Cfg().heliMouseAim || !scale)return false;
    for(const auto& p:pilots) {
        if(!p.ref.Is(v) || !p.flying || !p.collectiveActive || p.lastMs!=GameMs() || v[kDead])continue;
        if(!SeatCount(v))return false;
        const auto seat=SeatAt(const_cast<unsigned char*>(v),0);
        if(SeatRider(seat)!=Rider::player || At<unsigned char>(seat,kSeatPad)!=0)return false;
        if(edf::RemoteRider(At<const unsigned char*>(seat,kSeatRider)))return false;
        *scale=p.liftScale;
        return true;
    }
    return false;
}

void __fastcall HeliPhysicsHook(unsigned char* v) {
    burden::HeliFlight own{0.0f,0.0f};
    bool weighed=false;
    __try {
        if(Cfg().enabled) {
            const float mass=HeliMass(v);
            float collScale=1.0f;
            const bool hasColl=PlayerCollectiveScale(v,&collScale);
            own=burden::HeliFlight{At<float>(v,kLiftPerRotor),At<float>(v,kBlend)};
            const bool webbed=HelicopterWebbed(v);
            const float air=AirLift(v);   // its height's (the local player's heli; 1 at sea level and for every other)
            if((mass>1.0f || hasColl || webbed || air<1.0f) && std::isfinite(mass+own.lift+own.blend+collScale+air)) {
                burden::HeliFlight use=mass>1.0f ? burden::Weighed(own,mass) : own;
                use.lift*=air;
                if(hasColl)use.lift*=collScale;
                if(webbed){use.lift*=.64f;use.blend*=.5f;}
                Put<float>(v,kLiftPerRotor,use.lift);Put<float>(v,kBlend,use.blend);
                weighed=true;
                if(mass>1.0f && weighedSaid.fetch_add(1)<kWeighedSaid)
                    Log("HELI v=%p its crew and stores weigh it x%.3f: lift %.4f -> %.4f a rotor, blend %.5f -> %.5f",v,mass,own.lift,
                        use.lift,own.blend,use.blend);
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    heliPhysicsNext(v);
    if(weighed) {
        __try { Put<float>(v,kLiftPerRotor,own.lift);Put<float>(v,kBlend,own.blend); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
}

bool InstallHeliWeight() noexcept {
    if(heliPhysicsNext)return true;
    if(!Matches(kHeliPhysics,kHeliPhysicsSig,sizeof(kHeliPhysicsSig)))return false;
    unsigned char trampoline[kHeliPhysicsCopied+14];
    std::memcpy(trampoline,kHeliPhysicsSig,kHeliPhysicsCopied);
    const unsigned char jump[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(trampoline+kHeliPhysicsCopied,jump,6);
    const auto back=reinterpret_cast<std::uintptr_t>(image+kHeliPhysics+kHeliPhysicsCopied);
    std::memcpy(trampoline+kHeliPhysicsCopied+6,&back,8);
    void* const code=edf::AllocateNearCode(image+kHeliPhysics,trampoline,sizeof(trampoline));
    if(!code)return false;
    unsigned char patch[kHeliPhysicsCopied];
    std::memcpy(patch,jump,6);
    const auto hook=reinterpret_cast<std::uintptr_t>(&HeliPhysicsHook);
    std::memcpy(patch+6,&hook,8);
    patch[14]=0x90;
    heliPhysicsNext=reinterpret_cast<HeliPhysicsFn>(code);
    if(edf::PatchCode(image+kHeliPhysics,kHeliPhysicsSig,patch,sizeof(patch)))return true;
    heliPhysicsNext=nullptr;VirtualFree(code,0,MEM_RELEASE);
    return false;
}

// Its record: a new one (a free slot or a stale one) starts level, at a hover, the aim on its nose.
Pilot* PilotOf(unsigned char* v,const float* fwd,ULONGLONG ms) noexcept {
    for(auto& p:pilots)if(p.ref.Is(v) && ms-p.seen<=kAssistStaleMs)return &p;
    Pilot* p=nullptr;
    for(auto& x:pilots)if(!p && (!x.ref || x.ref.Is(v) || ms-x.seen>kAssistStaleMs))p=&x;
    if(!p)return nullptr;
    *p=Pilot{};p->ref=ObjRef::Of(v);p->lastMs=p->seen=ms;
    if(Cfg().debug)Log("HELI v=%p player starts in flight mode (manual collective)",v);
    std::memcpy(p->aim,fwd,12);
    const float lift=FlightNow(v).lift,mass=At<float>(v,kLiftMass);   // the takeoff cue's hover speed (its stores' weight in it)
    p->hover=aim::HoverRotor(lift,mass);
    p->hoverMass=HeliMass(v);
    p->prevHeading=std::atan2(fwd[0],fwd[2]);
    return p;
}

// The heli's own top speed now (its params as PlayerAssist leaves them, the blend as its stores weigh it: b k / (1 - d (1 - b))),
// else kTopSpeed.
float PlayerTop(const unsigned char* v) noexcept {
    const float k=At<float>(v,kSpeedGain),b=FlightNow(v).blend,d=At<float>(v,kDamp),denom=1.0f-d*(1.0f-b);
    const float top=denom>1e-6f ? b*k/denom : 0.0f;
    return std::isfinite(top) && top>1.0f ? top : kTopSpeed;
}

// The War Thunder model's top speed (heli_wt.h) of the heli the mouse flies: its prototype's, its stores slowing it, in
// the air at its height.
float ModelTop(const unsigned char* v,const atmo::Air& air) noexcept { return heliwt::TopOf(AirframeOf(v),HeliMass(v),air); }

// The air by height (2026-12-14, atmosphere.h; the user: 「不同高度环境的空阻不同吧」): a stock heli lifts on the stock law,
// vy += rotor L a frame against the game's gravity (aim::HoverRotor: the hover rotor h0 = G / L), at most L at a full
// rotor, sea level's at any height. Its prototype (heli_aero.h) says how much of its lift over its weight the air at its
// height and its speed leave it, as a share of its hover's at sea level (LiftShare: the drive's power lapsing with
// the engines, the induced power growing as the air thins, the blades' stall); the stock lift's own excess over the hover
// is weighed by that share: L' = L (h0 + (1 - h0) share), so at sea level the stock lift is untouched, at its hover
// ceiling a full rotor just holds it, above it sinks (in forward flight it climbs higher: its induced power falls).
// The local player's heli only (PlayerHeli works it out each frame; HeliPhysicsHook and FlightNow read it), as the
// collective (PlayerCollectiveScale): its pose goes to the other machines as it always has.
float AirLiftOf(const unsigned char* v,const Pilot& p) noexcept {
    const float h0=aim::HoverRotor(WeighedFlight(v).lift,At<float>(v,kLiftMass));
    const float share=heliaero::LiftShare(AirframeOf(v),HeliMass(v),p.air,std::sqrt(p.vel[0]*p.vel[0]+p.vel[2]*p.vel[2]));
    const float lift=h0+(1.0f-h0)*share;
    return std::isfinite(lift) ? Clamp(lift,0.0f,1.0f) : 1.0f;
}
float AirLift(const unsigned char* v) noexcept {
    for(const auto& p:pilots)if(p.ref.Is(v) && p.lastMs==GameMs() && !v[kDead])return p.airLift;
    return 1.0f;
}

bool KeyDown(int vk) noexcept {
    if(vk<=0 || MapHoldsKeys())return false;   // the map view holds the player's keys (map.cpp)
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId() && (edf::AsyncKey(vk)&0x8000)!=0;
}
bool HoverToggleDown() noexcept {
    if(MapHoldsKeys())return false;
    std::uint16_t buttons=0;
    const int mask=Cfg().heliHoverButton;
    return KeyDown(Cfg().heliHoverKey) ||
           (mask>0 && MapPadState(&buttons,nullptr,nullptr) && (buttons&mask)==mask);
}
float SeatAxis(const unsigned char* seat,std::size_t at) noexcept {
    const float x=At<float>(seat,at);
    return std::isfinite(x) ? Clamp(x,-1.0f,1.0f) : 0.0f;
}

// The mouse-aim flight's frame (see the top): the aim moved, the attitude wanted, the attitude controller, the input block.
void AimFly(Pilot& p,unsigned char* v,const unsigned char* seat,const float* pos,const float* fwd,const float* right,bool grounded,
            float clear,float dt,ULONGLONG ms) noexcept {
    const float ly=SeatAxis(seat,kSeatLY),ry=SeatAxis(seat,kSeatRY);
    // The stock seat negates LX to get movement along heading row 0. The model uses that same axis.
    const float side=-SeatAxis(seat,kSeatLX);
    // W/S are cyclic pitch. Only Space and the brake key change collective/height.
    const float fore=Clamp(-ly,-1.0f,1.0f);
    const float vert=Clamp((At<float>(seat,kSeatAscend)>0.5f ? 1.0f : 0.0f)-
                           (KeyDown(Cfg().playerJetBrakeKey) ? 1.0f : 0.0f),-1.0f,1.0f);
    const float mx=SeatAxis(seat,kSeatRX),my=Cfg().playerJetInvertPitch ? ry : -ry,k=aim::kPerUnit*Cfg().playerJetMouseSpeed;
    // A world-held mouse direction: neither the screen boundary nor the moving hull recentres it.
    if(mx!=0.0f || my!=0.0f)aim::Move(p.aim,mx,my,k);
    const heliaero::Rotorcraft& craft=AirframeOf(v);
    const float mass=HeliMass(v),maxTilt=At<float>(v,kPlayerMaxTilt);
    const auto flight=burden::Weighed(burden::HeliFlight{At<float>(v,kLiftPerRotor),At<float>(v,kBlend)},mass);
    if(p.hoverMass>0.0f && p.hoverMass!=mass)p.hover=Clamp(p.hover*mass/p.hoverMass,0.1f,1.0f);
    p.hoverMass=mass;
    const float top=heliwt::TopOf(craft,mass,p.air);
    if(grounded)p.groundAt=ms;
    const bool lifting=ms-p.groundAt<kLiftOffMs;   // the NPC's lift-off: straight up, nothing horizontal
    const bool level=grounded || lifting;   // the disk level, nothing horizontal
    // 1. The attitude wanted: the heading and the climb (the instructor), the disk's tilt (the War Thunder model).
    float pitch=0.0f;
    aim::Want w=aim::Instructor(p.hold,p.aim,fwd,pos,p.vel,vert,side,top,kPlayerClimb,maxTilt,grounded,lifting,clear,fore,
                                &pitch,p.mode.on);
    // 2. The attitude controller. The native yaw channel is a lagged heading offset, not a rate: compensate its current
    // state and the native spring conversion (aim::PlayerYawInput). The disk banks for the turn the course commands (not
    // for the yaw measured: the bank's own native heading transient fed back into it, heli_yaw_native_audit.py).
    const float heading=std::atan2(fwd[0],fwd[2]);
    const float maxYaw=At<float>(v,kMaxYaw);
    const float spring=At<float>(v,kPlayerYawSpring),blend=At<float>(v,kYawSmooth),state=At<float>(v,kPlayerYawState);
    const float rateLimit=Cfg().heliYawRate>0.0f ? Cfg().heliYawRate*kPi/180.0f : std::fabs(maxYaw)*spring*60.0f;
    const float off=Wrap(std::atan2(w.face[0],w.face[2])-heading);
    const float yaw=aim::PlayerYawInput(off,p.yawRate,rateLimit,maxYaw,state,blend,spring);
    const float turn=Clamp(off*aim::kTurnGain,-rateLimit,rateLimit);
    const heliwt::Ask ask{fore,side,turn,p.mode.on ? Cfg().playerHeliStopSec : 0.0f,level};
    const heliwt::Tilt want=heliwt::Wanted(craft,ask,p.vel,fwd,right);
    if(level)p.tilt=heliwt::Tilt{0.0f,0.0f};
    else heliwt::Ease(p.tilt,want,At<float>(v,kTiltSmooth),dt);
    // The native nose eases to it as the model's disk does (its own max tilt the most it shows).
    const float shown=maxTilt>0.05f && std::isfinite(maxTilt) ? maxTilt : craft.maxTilt;
    p.pitchIn=Clamp(want.fore/shown,-1.0f,1.0f);
    p.rollIn=Clamp(want.right/shown,-1.0f,1.0f);
    // 3. The stick that makes the stock law take the model's step (nothing horizontal on the ground or lifting off).
    float forward=0.0f,lateral=0.0f,acc[3]={0.0f,0.0f,0.0f};
    if(!level) {
        heliwt::Accel(craft,mass,p.tilt,p.vel,fwd,right,acc,p.air);
        heliwt::NativeStick(p.vel,acc,At<float>(v,kDamp),flight.blend,At<float>(v,kSpeedGain),fwd,right,&forward,&lateral);
    }
    // The HUD's speed set: where the tilt is taking it (W / S), 0 the hover mode's brake, else (coasting) the speed it has.
    const float along=p.vel[0]*fwd[0]+p.vel[2]*fwd[2];
    p.hold.speed=level ? 0.0f : fore!=0.0f ? heliwt::Heading(craft,mass,want,p.air) : ask.stopSec>0.0f ? 0.0f : along;
    Put<float>(v,kInLateral,lateral);Put<float>(v,kInForward,forward);Put<float>(v,kInW,1.0f);Put<float>(v,kInYaw,yaw);
    // 3. The collective (War Thunder style): on the ground Space spools the rotor naturally at stock rate; once
    // airborne, the governor holds steady kOperatingRotor (avoiding V506 wagon-wheel aliasing and V602 idle-pitched
    // rotor audio) while collective pitch scales kLiftPerRotor in HeliPhysicsHook.
    if(!grounded) {
        const bool learn=p.hold.holding && std::fabs(p.hold.y-pos[1])<6.0f;
        const float actual=At<float>(v,kRotor);
        if(heliPhysicsNext) {
            const aim::Rotor rotor{FlightNow(v).lift,At<float>(v,kVertDamp),At<float>(v,kRotorIdle),1.0f,1.0f};
            const float refColl=p.collectiveActive ? p.collective : p.hover;
            const float wantColl=p.mode.on ? aim::CollectiveThrottle(w.climb,p.vel[1],refColl,&p.hover,learn,dt,rotor) :
                                             aim::ManualCollectiveThrottle(vert,p.hover,refColl,rotor);
            p.collective=wantColl;
            if(actual>rotor.idle+0.02f) {
                p.liftScale=Clamp(wantColl/actual,0.05f,1.0f/std::fmax(actual,0.2f));
                p.collectiveActive=true;
            } else {
                p.liftScale=1.0f;p.collectiveActive=false;
            }
            Put<float>(v,kInThrottle,aim::kOperatingRotor);
        } else {
            const aim::Rotor rotor{FlightNow(v).lift,At<float>(v,kVertDamp),At<float>(v,kRotorIdle),At<float>(v,kRotorUp),
                                   At<float>(v,kRotorDown)};
            const float throttle=p.mode.on ? aim::CollectiveThrottle(w.climb,p.vel[1],actual,&p.hover,learn,dt,rotor) :
                                            aim::ManualCollectiveThrottle(vert,p.hover,actual,rotor);
            p.collective=throttle;p.collectiveActive=false;p.liftScale=1.0f;
            Put<float>(v,kInThrottle,throttle);
        }
    } else {
        p.collectiveActive=false;p.liftScale=1.0f;p.collective=At<float>(v,kRotor);
        if(vert>0.0f)Put<float>(v,kInThrottle,1.0f);
    }
    if(!p.flying)Log("HELI v=%p the mouse-aim flight (instructor, War Thunder model) as %s: top %.1f m/s (x%.3f stores), hover "
                     "rotor %.3f, max tilt %.0f deg; at %.0f m the air leaves it %.2f of the stock lift (hover ceiling %.0f m, "
                     "forward flight %.0f m)",v,craft.type,top,mass,p.hover,maxTilt*180.0f/kPi,p.air.h,p.airLift,
                     heliaero::HoverCeiling(craft,mass),heliaero::FlightCeiling(craft,mass));
    if(Cfg().debug && ms-p.inputLogAt>=1000) {
        p.inputLogAt=ms;
        Log("HELI INPUT v=%p mouse=(%.3f,%.3f) vert=%.0f side=%.2f set=%.2f climb=%.2f aim=(%.3f,%.3f,%.3f) pitch=%.3f roll=%.3f "
            "move=%.3f/%.3f yaw=%.3f rate=%.3f tilt=(%.3f,%.3f) acc=(%.2f,%.2f) state=%.4f ground=%d lift=%d",v,mx,my,vert,side,
            p.hold.speed,w.climb,p.aim[0],p.aim[1],p.aim[2],p.pitchIn,p.rollIn,forward,lateral,yaw,p.yawRate,p.tilt.fore,p.tilt.right,
            acc[0],acc[2],state,grounded,lifting);
    }
    p.flying=true;
    PilotView view{p.ref,seat,ms,{p.aim[0],p.aim[1],p.aim[2]}};PublishPilotView(view);
}

// The HUD's readout (the flight's state; the threats as the jets' Threats gathers them), published for HudPublish.
SRWLOCK heliHudLock=SRWLOCK_INIT;
PlayerHeliReadout heliHud{};
// the step it was published in (step_fresh.h): PublishHud, every step the player flies it
stepfresh::Step heliHudStep=0;
void PublishHud(const Pilot& p,unsigned char* v,const float* pos,bool grounded,float clear,bool keys) noexcept {
    PlayerHeliReadout r{};
    HeliFlight& f=r.f;
    std::memcpy(f.vel,p.vel,12);
    f.speed=std::sqrt(p.vel[0]*p.vel[0]+p.vel[2]*p.vel[2]);
    f.ground=clear!=kNoGround;f.clear=f.ground ? clear : pos[1];f.climb=p.vel[1];
    f.hp=At<float>(v,kHp);f.hpMax=At<float>(v,kHpMax);
    f.keys=keys;f.aiming=p.flying;f.collective=p.flying;f.holding=p.hold.holding;f.landed=grounded;f.hoverMode=p.mode.on;
    f.setSpeed=p.hold.speed;f.top=p.flying ? ModelTop(v,p.air) : PlayerTop(v);
    const float engine=(!grounded && p.flying && p.collectiveActive) ? p.collective : At<float>(v,kRotor);
    f.power=std::isfinite(engine) ? Clamp(engine,0.0f,1.0f) : -1.0f;
    // The ground-proximity warning (warn.cpp), off the ground: sinking faster than the descent key's kPlayerClimb (plus
    // kGpwsSlack) onto the ground, or the path into something standing higher than it.
    f.gpws=Gpws::none;f.impactIn=-1.0f;
    if(!grounded) {
        bool rising=false;
        f.impactIn=ClosureIn(pos,p.vel,p.vel[1],clear,kPlayerClimb+kGpwsSlack,kTerrainSeconds,&rising);
        f.gpws=GpwsOf(f.impactIn,rising);
        if(f.gpws==Gpws::none)f.impactIn=-1.0f;
    }
    for(int i=0;i<3;++i)f.aim[i]=pos[i]+p.aim[i]*kPlayerMark;
    if(grounded) {
        const float lift=FlightNow(v).lift,mass=At<float>(v,kLiftMass),rotor=At<float>(v,kRotor);
        if(lift>1e-3f && mass>0.0f && std::isfinite(lift+mass+rotor)){f.rotor=rotor;f.hover=aim::HoverRotor(lift,mass);}
    }
    PlayerJetSymbols& y=r.sym;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    std::memcpy(y.pos,pos,12);
    y.nose[0]=m[8];y.nose[1]=m[9];y.nose[2]=m[10];
    const float nl=std::sqrt(y.nose[0]*y.nose[0]+y.nose[1]*y.nose[1]+y.nose[2]*y.nose[2]);
    if(std::isfinite(nl) && nl>0.5f)for(auto& c:y.nose)c/=nl;
    else{y.nose[0]=0.0f;y.nose[1]=0.0f;y.nose[2]=1.0f;}
    const float sp=std::sqrt(p.vel[0]*p.vel[0]+p.vel[1]*p.vel[1]+p.vel[2]*p.vel[2]);
    y.moving=sp>kMovingSpeed;
    if(y.moving)for(int i=0;i<3;++i)y.dir[i]=p.vel[i]/sp;
    int n=MissilesHomingAt(pos,kThreatRadius,y.threatAt,kMostThreats);
    if(n>kMostThreats)n=kMostThreats;
    for(int i=0;i<n;++i)y.threatKind[i]=2;
    const int locks=jet::LockersOf(v,y.threatAt+n,kMostThreats-n);
    for(int i=n;i<n+locks;++i)y.threatKind[i]=1;
    y.threats=n+locks;
    FuelGauge(v,&r.fuel);   // the tank the stock FUEL gauge showed (stockgauge.cpp): HeliStrip's line, LOW FUEL
    AcquireSRWLockExclusive(&heliHudLock);
    heliHud=r;heliHudStep=stepfresh::Now();
    ReleaseSRWLockExclusive(&heliHudLock);
}

// The 410 without a local NPC pilot (which already drives its guns in Fly): an AI rider in a door seat (AiGunner: an NPC soldier, or the NPC a seat swap moved
// there; the user 2026-10-07: "上车的npc应该可以用对应的炮塔武器") works its gun as the NPC heli's DoorGun does, on the
// gun's real rounds (no refill: the player's heli). An empty door seat stays silent (DoorGunUser lends the pilot's
// user only under an NPC pilot); the player's own seat is theirs.
struct CrewDoors { ObjRef ref; ULONGLONG lastMs; Door doors[2]; };
CrewDoors crewDoors[4]{};
OriginShiftHook crewDoorsShift([](const float* off) noexcept {
    for(CrewDoors& c:crewDoors)if(c.ref)for(Door& d:c.doors)AddOffset(d.tgtPrev,off);
});
constexpr ULONGLONG kCrewDoorsStaleMs=2000;

void CrewDoorGuns(unsigned char* v) noexcept {
    if(!doorOk || !Cfg().heliDoorGuns || At<const unsigned char*>(v,0)!=image+kVt410 || SeatCount(v)<3)return;
    if(InSession() && !NpcGunnerAimReady())return;
    const ULONGLONG ms=GameMs();
    CrewDoors* c=nullptr;
    for(auto& e:crewDoors)if(e.ref.Is(v)){c=&e;break;}
    if(!c)for(auto& e:crewDoors)if(!e.ref || ms-e.lastMs>kCrewDoorsStaleMs){e=CrewDoors{};e.ref=ObjRef::Of(v);e.lastMs=ms;c=&e;break;}
    if(!c)return;
    const float dt=GameStep(ms-c->lastMs);
    c->lastMs=ms;
    for(int i=0;i<2;++i) {
        if(AiGunner(v,SeatAt(v,static_cast<unsigned>(i+1))))DoorGun(c->doors[i],ObjRef{},false,v,i,false,dt,ms);
        else c->doors[i].prevValid=false;
    }
}

// The player in seat 0 of a stock heli, each frame after PlayerAssist.
void PlayerHeli(unsigned char* v) noexcept {
    float fwd[3],right[3];
    if(!Row(v,kHeadForward,fwd) || !Row(v,kHeadRight,right)){PlayerAssist(v);return;}
    const ULONGLONG ms=GameMs();
    Pilot* const p=PilotOf(v,fwd,ms);
    if(!p){PlayerAssist(v);return;}
    if(p->mode.Step(HoverToggleDown())) {
        p->hold=aim::Hold{};
        Log("HELI v=%p player switched to %s",v,p->mode.on ? "hover" : "flight");
    }
    const unsigned char* seat=SeatAt(v,0);
    const bool keys=At<unsigned char>(seat,kSeatPad)==0;
    const bool mouse=Cfg().heliMouseAim && keys && playerAttitudeNext;
    PlayerAssist(v,p->mode.on,mouse);
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    const float dt=GameStep(ms-p->lastMs);   // game time: a slow frame moved it no more than 1/60 s (body506.h)
    p->lastMs=ms;p->seen=ms;
    if(p->havePrev)for(int i=0;i<3;++i)p->vel[i]+=((pos[i]-p->prev[i])/dt-p->vel[i])*0.3f;
    std::memcpy(p->prev,pos,12);p->havePrev=true;
    p->air=atmo::AtWorld(pos[1]);p->airLift=AirLiftOf(v,*p);   // before anything reads FlightNow this frame
    const float heading=std::atan2(fwd[0],fwd[2]);
    p->yawRate+=(Wrap(heading-p->prevHeading)/dt-p->yawRate)*0.3f;
    p->prevHeading=heading;
    // On the ground as the NPC tells it (OnGround): contact on top of an enemy, a vehicle or another heli is not the
    // ground. Taken as the ground, a low scrape over one zeroed the speed set, handed the throttle back to the stock and
    // locked the sidestep for kLiftOffMs.
    const float clear=GroundClearance(pos);
    const bool grounded=OnGround((v[kContact]&kContactGround)!=0,rayOk,clear==kNoGround ? -1.0f : clear);
    PlayerMouseTune(v,mouse,grounded);
    if(mouse)AimFly(*p,v,seat,pos,fwd,right,grounded,clear==kNoGround ? -1.0f : clear,dt,ms);
    else {
        if(p->flying)Log("HELI v=%p the mouse-aim flight off: the stock input flies it",v);
        p->flying=false;p->collectiveActive=false;p->liftScale=1.0f;PublishPilotView({});std::memcpy(p->aim,fwd,12);
        if(p->mode.on && !grounded) {
            const float vert=At<float>(seat,kSeatAscend)>0.5f ? 1.0f : keys && KeyDown(Cfg().playerJetBrakeKey) ? -1.0f : 0.0f;
            const float climb=aim::Collective(p->hold,pos,p->vel,vert,kPlayerClimb,false,clear==kNoGround ? -1.0f : clear);
            const aim::Rotor rotor{FlightNow(v).lift,At<float>(v,kVertDamp),At<float>(v,kRotorIdle),At<float>(v,kRotorUp),
                                   At<float>(v,kRotorDown)};
            Put<float>(v,kInThrottle,aim::CollectiveThrottle(climb,p->vel[1],At<float>(v,kRotor),&p->hover,
                                                            p->hold.holding && std::fabs(p->hold.y-pos[1])<6.0f,dt,rotor));
        } else p->hold=aim::Hold{};
    }
    if(Cfg().heliFlightHud || p->flying || Cfg().warnAudio)PublishHud(*p,v,pos,grounded,clear,keys);   // the aim's square drawn either way
}
// ---- Online: the NPC pilot's flight where the heli's authority is, its stick everywhere (docs/re/online-re.md §4-5) ----
// The heli's replication sends seat 0's stick block (mask 4, slot 7 0x6559D0) from the machine that runs it, and every
// other machine's copy flies on that stick through the stock flight law (slot 55 copies it to the input block while seat
// 0 has a rider, slot 51 0x651F90 pulls the body to the pose it was sent). The plugin's pilot writes the input block
// (+0x1540..), which is not replicated, so on its authority (OnlineRunsHere) the block it wrote is also put on seat 0's
// stick the way the stock copy reads it back (MirrorStick: lateral = -LX, forward = -LY, yaw = -RX, throttle = the ascend
// trigger; heli-input-re.md §2a). Elsewhere (Replay) the pilot does not fly it: its NPC exists on the authority only (a
// RideAi rider has no network identity, so seat 0 is empty here, and slot 55 then zeroes the block), so the replicated
// stick is copied to the input block as slot 55 would, under the same params Tune gives the pilot (ini HeliSpeed /
// HeliAgility / HeliYawRate, the same on every machine with the same ini). A stick block all zero is no pilot's: the
// stock zeroes it after 30 frames without a packet (slot 51 0x652259: the frame count +0x1D7C reaching 30 clears the
// block by 0x62C120 and starts the count again at 0, so the count never stays up and tells nothing by itself), a heli
// never flown has it zero from its constructor, and the pilot's hover throttle is never 0 in the air. Then the heli's own
// params go back and its record goes (ReplicaOff), and nothing is written: the stock input stands.
Heli replicas[8]{};

void MirrorStick(unsigned char* v,const Control& c) noexcept {
    if(!InSession() || SeatCount(v)==0)return;
    unsigned char* const seat=SeatAt(v,0);
    Put<float>(seat,kSeatLX,-c.stickL);Put<float>(seat,kSeatLY,-c.stickF);Put<float>(seat,kSeatRX,-c.yaw);
    Put<float>(seat,kSeatAscend,Clamp(c.throttle,0.0f,1.0f));
}

// Seat 0's stick holds a value (see above: all zero is no pilot's).
bool StickLive(const unsigned char* seat) noexcept {
    return At<float>(seat,kSeatLX)!=0.0f || At<float>(seat,kSeatLY)!=0.0f || At<float>(seat,kSeatRX)!=0.0f || At<float>(seat,kSeatAscend)!=0.0f;
}

Heli* ReplicaOf(unsigned char* v,ULONGLONG ms) noexcept {
    for(auto& h:replicas)if(h.ref.Is(v))return &h;
    Heli* slot=nullptr;
    for(auto& h:replicas)if(!slot && (!h.ref || ms-h.seen>kStaleMs))slot=&h;
    if(!slot)return nullptr;
    *slot=Heli{};slot->ref=ObjRef::Of(v);slot->type=TypeOf(v);slot->seen=ms;
    Tune(*slot,v);
    return slot;
}

// A stock heli (with seats) another machine runs whose seat 0 is empty here, or holds an NPC seated here (not its
// authority's): no player of any machine at its stick.
bool Replica(unsigned char* v) noexcept {
    const Rider r=SeatRider(SeatAt(v,0));
    return (r==Rider::none || NpcDriver(v)) && !OnlineRunsHere(v);
}

// Its replica record's params back, the record dropped: it is run here again (or by a player).
void ReplicaOff(unsigned char* v) noexcept {
    for(auto& h:replicas)if(h.ref.Is(v)){Restore(h,v);h=Heli{};}
}

// A Replica: its replicated stick into the input block, after the stock slot 55 (crew.cpp InputHook), under the
// pilot's params.
void Replay(unsigned char* v) noexcept {
    // No stick coming in: no pilot's (a parked heli takes no record, so the table keeps room for the flown ones).
    if(!StickLive(SeatAt(v,0))){ReplicaOff(v);return;}
    const ULONGLONG ms=GameMs();
    Heli* const h=ReplicaOf(v,ms);
    if(!h)return;
    h->seen=ms;
    if(h->tuned) {
        Put<float>(v,kSpeedGain,h->params[0]);Put<float>(v,kBlend,h->params[1]);
        Put<float>(v,kMaxYaw,h->params[2]);Put<float>(v,kYawSmooth,h->params[3]);
        h->applied=true;
    }
    const unsigned char* const seat=SeatAt(v,0);
    Put<float>(v,kInLateral,-SeatAxis(seat,kSeatLX));Put<float>(v,kInForward,-SeatAxis(seat,kSeatLY));
    Put<float>(v,kInThrottle,Clamp(At<float>(seat,kSeatAscend),0.0f,1.0f));Put<float>(v,kInW,1.0f);
    Put<float>(v,kInYaw,-SeatAxis(seat,kSeatRX));
}
}  // namespace

namespace {
// The current local mouse pilot's view of `seat` (camera thread): its vehicle, the view direction eased onto the
// flight's published mouse direction once per game ms. A new ease starts from `start` (the view as the game placed it).
// The flight and camera share one mouse direction: do not integrate input again here or derive it from the rendered view
// (a feedback loop).
// Only the published pilot going invalid ends its ease; another local camera (split screen's other player in some
// vehicle's seat 0) asking about its own seat is simply not the pilot's view and leaves the pilot's ease untouched.
unsigned char* PilotViewDir(const unsigned char* seat,const float* start) noexcept {
    AcquireSRWLockShared(&pilotViewLock);const PilotView view=pilotView;ReleaseSRWLockShared(&pilotViewLock);
    const auto v=const_cast<unsigned char*>(static_cast<const unsigned char*>(view.ref.obj));
    const ULONGLONG ms=GameMs();
    const unsigned char* const pilot=view.seat;
    if(!Cfg().enabled || !Cfg().heliMouseAim || !v || !pilot || ms-view.ms>250 ||
       !view.ref.Is(v) || v[kDead] || aircraft::Dedicated(v) || !SeatCount(v) || SeatAt(v,0)!=pilot || SeatRider(pilot)!=Rider::player ||
       At<unsigned char>(pilot,kSeatPad)!=0 || edf::RemoteRider(At<const unsigned char*>(pilot,kSeatRider))) {
        pilotCamera={};return nullptr;
    }
    if(seat!=pilot)return nullptr;
    if(pilotCamera.ref.obj!=v || pilotCamera.ref.ctrl!=view.ref.ctrl || pilotCamera.seat!=seat) {
        const float length=std::sqrt(start[0]*start[0]+start[1]*start[1]+start[2]*start[2]);
        if(!std::isfinite(length) || length<1e-3f)return nullptr;
        pilotCamera=PilotCamera{};pilotCamera.ref=view.ref;pilotCamera.seat=seat;pilotCamera.ms=ms;
        for(int i=0;i<3;++i)pilotCamera.dir[i]=start[i]/length;
    }
    if(ms!=pilotCamera.ms) {
        aim::EaseView(pilotCamera.dir,view.target,static_cast<float>(ms-pilotCamera.ms)/1000.0f);
        pilotCamera.ms=ms;
    }
    return v;
}
}  // namespace

// Called only by the signature-checked native Type-1 locator camera hook: the third person orbits along the mouse view.
bool PlayerHeliCamera(const unsigned char* seat,const float* stockEye,const float* stockLook,float* eye,float* look) noexcept {
    const float d[3]={stockLook[0]-stockEye[0],stockLook[1]-stockEye[1],stockLook[2]-stockEye[2]};
    unsigned char* const v=PilotViewDir(seat,d);
    if(!v)return false;
    // The camera-side matrix translation is the model origin, as in the native locator camera, not the input-side
    // physics centre (sazabi_camera.inc documents the engine's swap between these contexts).
    const float* pos=reinterpret_cast<const float*>(v+kMatrix)+12;
    if(!pilotCamera.orbit) {
        const float radius=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]),up=stockLook[1]-pos[1],rise=stockEye[1]-stockLook[1];
        if(!std::isfinite(radius+up+rise) || radius<0.5f)return false;
        pilotCamera.orbit=true;pilotCamera.radius=radius;pilotCamera.up=up;pilotCamera.rise=rise;
    }
    for(int i=0;i<3;++i) {
        look[i]=pos[i]+(i==1 ? pilotCamera.up : 0.0f);
        eye[i]=look[i]-pilotCamera.dir[i]*pilotCamera.radius;
        if(!std::isfinite(eye[i]+look[i]))return false;
    }
    // As the existing turret rig does, keep the eye at least at its native height above the model. Lift both
    // points equally: looking up must not orbit the camera below the aircraft/ground or change the wanted ray.
    const float raise=pos[1]+pilotCamera.up+pilotCamera.rise-eye[1];
    if(raise>0.0f){eye[1]+=raise;look[1]+=raise;}
    return true;
}

// The cockpit's first person (firstperson.cpp Ride): the eye stays on the cockpit's marker, the view looks along the
// same mouse direction as the third person. The cockpit bone's frame is the airframe's: it turned with the mouse's
// heading only because the hull yaws onto it, and never took the mouse's elevation (W/S pitch the hull).
bool PlayerHeliFirstPersonFrame(const void* vehicle,unsigned seat,float* frame) noexcept {
    if(!frame || seat!=0)return false;
    __try {
        const auto v=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!v || !SeatCount(v))return false;
        if(PilotViewDir(SeatAt(v,0),frame+8)!=v)return false;
        const float* d=pilotCamera.dir;
        const auto aimed=fpview::HeadingFrame(std::atan2(d[0],d[2]),std::asin(Clamp(d[1],-1.0f,1.0f)),frame+12);
        if(!fpview::Finite(aimed))return false;
        std::memcpy(frame,aimed.m,sizeof aimed.m);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

namespace {
// A sample of a stock-bodied helicopter for the pads (helipad.h): resting on solid ground (GroundClearance within
// kGrounded; water is no pad), never a rescue heli itself.
void NoteParked(unsigned char* v) noexcept {
    const ULONGLONG ms=GameMs();
    if(!helipad::Due(pads,v,ms))return;
    for(const auto& r:rescues)if(r.phase!=RescuePhase::none && r.ref.Is(v))return;
    if(call.phase==CallPhase::assigned && call.ref.Is(v))return;
    const float* p=reinterpret_cast<const float*>(v+kPosition);
    const float clear=GroundClearance(p);
    float surface=kSeaY;
    const bool wet=SeaProbe(p[0],p[2],&surface)==Sea::water && surface>p[1]-helipad::kGrounded;
    const bool grounded=clear!=kNoGround && clear>-1.0f && clear<helipad::kGrounded && !wet;
    if(helipad::Observe(pads,v,p,grounded,ms))
        Log("RESCUE takeoff point %d: helicopter %p stood at (%.0f,%.1f,%.0f)",pads.count-1,v,p[0],p[1],p[2]);
}
}  // namespace

int RescueTakeoffPads(float (*out)[3],int most) noexcept {
    const ULONGLONG ms=GameMs();
    int n=0;
    for(int i=0;i<pads.count && n<most;++i) {
        if(helipad::Occupied(pads,i,ms))continue;   // a helicopter still stands there
        std::memcpy(out[n++],pads.at[i],12);
    }
    return n;
}

void HeliFrame(unsigned char* vehicle) noexcept {
    if(IsJet(vehicle))return;
    SupportAircraftFrame(vehicle);   // one of the support's arriving from off the map (jet_spawn.cpp): any machine, any pilot
    for(auto& r:rescues)if(r.phase!=RescuePhase::none && r.ref.Is(vehicle))r.seenFrame=GameFrame();   // RescueHeliAlive
    if(call.phase==CallPhase::assigned && call.ref.Is(vehicle))call.seenFrame=GameFrame();   // a peer's copy too (Replay)
    if(!profileOk || vehicle[kDead])return;
    const bool stockHeli=UsesHelicopterPilot(vehicle);
    if(stockHeli)NoteParked(vehicle);
    const bool npc=NpcDriver(vehicle);
    NoteAirTraffic(vehicle,stockHeli && SeatCount(vehicle)>0 && npc);   // the NPC jets keep off it (jet.cpp)
    // NPC gunners have their own firing authority. A remote player pilot must not suppress host/local NPC door
    // gunners; the native weapon messages replicate their shots. NPC pilots already call DoorGun through Fly.
    if(stockHeli && SeatCount(vehicle)>0 && !npc)CrewDoorGuns(vehicle);
    // Online, a stock heli another machine runs is flown there: here it flies on the stick it sends (Replay).
    if(stockHeli && SeatCount(vehicle)>0 && Replica(vehicle)) {
        if(Heli* h=Find(vehicle))Restore(*h,vehicle);
        AssistOff(vehicle);
        Replay(vehicle);
        return;
    }
    ReplicaOff(vehicle);
    if(!npc) {   // only NPC pilots
        if(Heli* h=Find(vehicle))Restore(*h,vehicle);
        if(stockHeli && SeatCount(vehicle)>0 && SeatRider(SeatAt(vehicle,0))==Rider::player) {
            PlayerHeli(vehicle);
        }
        else AssistOff(vehicle);
        return;
    }
    AssistOff(vehicle);   // an NPC in its seat again: Tune's stock is the heli's own
    if(!stockHeli || !Cfg().heliPilot)return;
    Heli* h=Find(vehicle);
    if(!h){if(!HeliCrewed(vehicle))return;h=Find(vehicle);}   // a mission-spawned NPC heli (CreateFriend): fly it too
    if(!h)return;
    h->seen=GameMs();h->seenFrame=GameFrame();
    bool playerAboard=false;
    for(unsigned i=1;i<SeatCount(vehicle);++i)playerAboard=playerAboard || AnyPlayerIn(SeatAt(vehicle,i));   // of any machine
    Fly(*h,vehicle,playerAboard);
}

bool PlayerHeliHud(PlayerHeliReadout* out) noexcept {
    AcquireSRWLockShared(&heliHudLock);
    const bool fresh=stepfresh::Fresh(heliHudStep);
    if(fresh)*out=heliHud;
    ReleaseSRWLockShared(&heliHudLock);
    return fresh;
}

void HeliCalled(unsigned char* vehicle,bool guard,const float* post,DWORD fuelSec) noexcept {
    __try {
        Heli* const h=HeliCrewed(vehicle) ? Find(vehicle) : nullptr;
        if(!h){Log("HELI v=%p called, but not flown by the plugin (see above): it stays where it is",vehicle);return;}
        if(!Enter(*h,guard ? heliphase::Event::guard : heliphase::Event::follow)) {   // a fresh entry (HeliCrewed): never out
            Log("HELI v=%p called, but %s already: not called",vehicle,heliphase::Name(h->mission.phase));return;
        }
        h->called=true;
        std::memcpy(h->post,post,12);
        h->hold[0]=post[0];h->hold[1]=post[1]+HeliHeightOf(*h);h->hold[2]=post[2];
        h->leaveAt=GameMs()+static_cast<ULONGLONG>(fuelSec)*1000;
        // Spawned in the air with the rotor still: it starts at the rotor Fly assumes for hover, so it
        // does not drop while the rotor spins up.
        const float rotor=At<float>(vehicle,kRotor);
        if(!(std::isfinite(rotor) && rotor>0.2f))Put<float>(vehicle,kRotor,0.5f);
        Log("HELI v=%p called: %s at (%.0f,%.0f,%.0f), fuel %lus",vehicle,guard ? "guard" : "follow",post[0],post[1],post[2],fuelSec);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

// The entry HeliCalled made just before (ActivateSupportAircraft) is looked up, never made again: HeliCrewed starts an
// entry afresh (Heli{}), and called that way here it wiped the call (called, guard post, fuel) it was given a moment
// before: the sortie refused itself ("not a called heli") and the heli, no longer a called one, never left (no
// LeaveReason, no StartLeave, no reap): it followed the player for the rest of the mission (the user, 2026-10-26:
// 「空中支援不会退场」; tests/support_exit_guard.py).
void HeliSortie(unsigned char* vehicle,SortiePass pass,const float* mark) noexcept {
    __try {
        Heli* const h=Find(vehicle);
        if(!h || !h->called){Log("HELI v=%p sortie, but not a called heli flown by the plugin: none",vehicle);return;}
        const float* pos=reinterpret_cast<const float*>(vehicle+kPosition);
        const float* m=reinterpret_cast<const float*>(vehicle+kMatrix);
        h->sortie=pass;h->sortieAt=GameMs();h->sortieMissileLeft=-1;
        h->sortieLine=sortie::LineThrough(mark,pos,m+8);h->sortieLap=sortie::Lap{};h->struckCount=0;
        // Round the circle the way it comes in turning (its heading's side of the mark): no turn back onto it.
        const float to[3]={mark[0]-pos[0],0.0f,mark[2]-pos[2]};
        h->sortieTurn=to[0]*m[10]-to[2]*m[8]>0.0f ? -1 : 1;
        Log("HELI v=%p sortie %d at (%.0f,%.0f,%.0f)",vehicle,static_cast<int>(pass),mark[0],mark[1],mark[2]);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

namespace {
// A heli a map command reaches: flown by its NPC now (as HeliReap tells a live one), not on its way out.
// A heli a rescue flies (Rescue: to its swimmer, to the deck): the rescue's, not the map's to order (2026-10-10 review: a
// focus, a post or a withdrawal would take it off its swimmer).
bool RescueFlies(const ObjRef& ref) noexcept {
    for(const auto& r:rescues)if(r.phase!=RescuePhase::none && r.ref.obj==ref.obj && r.ref.ctrl==ref.ctrl)return true;
    return false;
}
bool Commandable(const Heli& h) noexcept {
    return h.ref && h.seenFrame && GameFrame()-h.seenFrame<=kAliveFrames && !Leaving(h) && CommandVehicleLive(h.ref) &&
           !RescueFlies(h.ref);
}
}  // namespace

bool HeliSharesPost() noexcept { return Cfg().heliGuardRadius>0.0f; }   // GuardOrbit spaces helis on one post round it

int HeliCommandUnits(CommandUnit* out,int most) noexcept {
    int n=0;
    for(const auto& h:helis)
        if(n<most && Commandable(h) &&
           ReadCommandUnit(h.ref,h.type ? h.type->name : "heli",h.focus ? Command{Order::focus,{0.0f,0.0f,0.0f}} : h.cmd,true,&out[n])) {
            out[n].high=h.high;
            out[n].withdraws=h.called;   // a called one: WITHDRAW flies it off (support_dispatch.cpp SupportWithdrawVehicle)
            ++n;
        }
    return n;
}

// guard: the post moved to the point (its guard orbit round it, HeliGuardRadius out; HeliHeight over it with the orbit
// off), as a guard call's; follow: no post (it follows the player, Fly's escort / orbit); none: the call's own back.
// altitude: a state, not an order -- HeliHeightOf high or low, its post's hold raised or lowered at once (a ferry's is the
// ferry's), its order kept.
bool HeliCommand(const void* vehicle,const Command& c,const ObjRef& focus) noexcept {
    __try {
        Heli* const h=Find(vehicle);
        if(!h || !Commandable(*h))return false;
        if(c.order==Order::altitude) {
            if(c.param>mapcmd::kAltitudeHigh)return false;
            h->high=c.param==mapcmd::kAltitudeHigh;
            if(!Ferrying(*h) && Guard(*h))h->hold[1]=h->post[1]+HeliHeightOf(*h);
            Log("HELI v=%p map command: altitude %s (%.0f m)",vehicle,h->high ? "high" : "low",HeliHeightOf(*h));
            return true;
        }
        if(c.order!=Order::none && c.order!=Order::guard && c.order!=Order::follow && c.order!=Order::focus)return false;
        // focus: the marked enemy engaged first (Heli::focus), its post and order kept; a medic's guns heal (none), and
        // the enemy must be one of its targets now (as npcai.cpp checks a squad's focus).
        if(c.order==Order::focus) {
            if(!focus || h->medic)return false;
            bool seen=false;
            ForEachEnemy(static_cast<const unsigned char*>(vehicle),[&](const void* object,const float*) noexcept { seen=focus.Is(object); },&seen);
            if(!seen)return false;
            h->focus=focus;h->target=ObjRef{};h->tracked=ObjRef{};h->circleUntil=0;h->extend=false;
            Log("HELI v=%p map command: focus %p",vehicle,focus.obj);
            return true;
        }
        h->focus={};
        if(h->cmd.order==Order::none) {
            heliphase::KeepOwn(h->mission);
            std::memcpy(h->ownPost,h->post,12);std::memcpy(h->ownHold,h->hold,12);
        }
        // Its duty (heliphase: on a ferry only the duty it goes back to after; Commandable: never on its way out).
        if(c.order==Order::guard) {
            Enter(*h,heliphase::Event::guard);
            std::memcpy(h->post,c.at,12);
            h->hold[0]=c.at[0];h->hold[1]=c.at[1]+HeliHeightOf(*h);h->hold[2]=c.at[2];
        } else if(c.order==Order::follow) {
            Enter(*h,heliphase::Event::follow);
        } else if(h->cmd.order!=Order::none) {
            Enter(*h,heliphase::Event::release);
            std::memcpy(h->post,h->ownPost,12);std::memcpy(h->hold,h->ownHold,12);
        }
        h->cmd=c;
        h->cmdMoving=c.order!=Order::none;
        h->target=ObjRef{};h->tracked=ObjRef{};h->circleUntil=0;
        // A new centre at once: GuardOrbit eases its centre at 10 m/s, which would drag the orbit across the map.
        h->orbitSet=false;h->extend=false;
        Log("HELI v=%p map command: %s (%.0f,%.0f,%.0f)",vehicle,c.order==Order::guard ? "guard" : c.order==Order::follow ? "follow" : "release",
            c.at[0],c.at[1],c.at[2]);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// A called heli on its way in (support_aircraft.h SupportEntry): arrived when CommandMoving (HeliGuardRadius + 20 m from
// the post its guard order moved) cleared cmdMoving, as its own fight is let go there.
SupportEntry HeliSupportEntry(const void* vehicle,const float* target) noexcept {
    __try {
        const Heli* const h=vehicle && target ? Find(vehicle) : nullptr;
        if(!h || Leaving(*h))return SupportEntry::gone;
        if(h->sortie!=SortiePass::none)return SupportEntry::sortie;   // its one pass, then away (StartLeave: gone)
        if(Ferrying(*h))return SupportEntry::superseded;
        if(h->cmd.order!=Order::guard || h->cmd.at[0]!=target[0] || h->cmd.at[1]!=target[1] || h->cmd.at[2]!=target[2])
            return SupportEntry::superseded;
        return h->cmdMoving || h->focus ? SupportEntry::flying : SupportEntry::arrived;
    } __except(EXCEPTION_EXECUTE_HANDLER){return SupportEntry::gone;}
}

bool HeliFerry(const void* vehicle,const float* at,bool land,float hover) noexcept {
    __try {
        Heli* const h=Find(vehicle);
        if(!h || Leaving(*h))return false;
        if(!at) {
            if(Ferrying(*h))Log("HELI v=%p ferry over",vehicle);
            return Enter(*h,heliphase::Event::ferryEnd);
        }
        if(!std::isfinite(at[0]+at[1]+at[2]))return false;
        const float over=hover>0.0f ? hover : Cfg().heliHeight;
        const bool same=Ferrying(*h) && FerryLands(*h)==land && Dist2(h->ferryAt,at)<1.0f && std::fabs(h->hold[1]-at[1]-over)<0.5f;
        if(!Enter(*h,land ? heliphase::Event::ferryLand : heliphase::Event::ferry))return false;
        std::memcpy(h->ferryAt,at,12);
        h->hold[0]=at[0];h->hold[1]=at[1]+over;h->hold[2]=at[2];
        h->target=ObjRef{};h->tracked=ObjRef{};h->focus={};h->extend=false;h->circleUntil=0;
        if(!same)Log("HELI v=%p ferry to (%.0f,%.0f,%.0f)%s, %.0f m over it",vehicle,at[0],at[1],at[2],land ? ", landing there" : "",over);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool HeliKeep(const void* vehicle) noexcept {
    Heli* const h=Find(vehicle);
    if(h && !h->keep){h->keep=true;Log("HELI v=%p a squad's transport now: it stays until withdrawn",vehicle);}
    return h!=nullptr;
}
float HeliTopSpeed(const void* vehicle) noexcept {
    const Heli* const h=Find(vehicle);
    return h ? h->top : 0.0f;
}
bool HeliGrounded(const void* vehicle) noexcept {
    const Heli* const h=Find(vehicle);
    return h && h->grounded;
}
bool HeliStartLeaving(const void* vehicle) noexcept {
    __try {
        Heli* const h=Find(vehicle);
        if(!h || Gone(*h))return false;
        if(Leaving(*h))return true;
        const auto* v=static_cast<const unsigned char*>(vehicle);
        float fwd[3];
        if(!Row(v,kHeadForward,fwd)){fwd[0]=0.0f;fwd[1]=0.0f;fwd[2]=1.0f;}
        StartLeave(*h,reinterpret_cast<const float*>(v+kPosition),fwd,"withdrawn by a map order");
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool HeliLeft(const void* vehicle) noexcept {
    for(const auto& h:helis)if(h.ref.Is(vehicle))return Gone(h);
    return false;
}

bool HeliFuel(const void* vehicle,float* sec) noexcept {
    for(const auto& h:helis) {
        if(!h.called || !h.ref.Is(vehicle))continue;
        const ULONGLONG ms=GameMs();
        *sec=Leaving(h) || ms>=h.leaveAt ? 0.0f : static_cast<float>(h.leaveAt-ms)*0.001f;
        return true;
    }
    return false;
}

void HeliReap(const void* self) noexcept {
    using DeleteFn=void(*)(void*);
    using KickFn=void(*)(void*,void*);
    constexpr std::size_t kObjFlags=0x18;
    constexpr unsigned char kObjDeleted=4;
    if(!deleteOk)return;   // EDF.dll's Delete differs: a called heli that left just flies on away (CheckHeliProfile)
    __try {
        for(auto& h:helis) {
            if(!h.ref || !Gone(h) || h.ref.obj==self)continue;
            auto v=static_cast<unsigned char*>(const_cast<void*>(h.ref.obj));
            const ObjRef ref=h.ref;
            const bool flown=GameFrame()-h.seenFrame<=kAliveFrames;
            // Only the same object, alive: flown just now (its input ran: it was there), and still the object
            // it was then. One shot down, taken over or gone meanwhile is the game's to clean up.
            if(!flown || !Readable(v,kSeats+8) || v[kDead] || (v[kObjFlags]&kObjDeleted) || !ref.Is(v) || !IsHelicopter(v)){h=Heli{};continue;}
            bool playerAboard=false,realCrew=false;
            for(unsigned i=0;i<SeatCount(v);++i) {
                const auto* seat=SeatAt(v,i);
                playerAboard=playerAboard || AnyPlayerIn(seat);
                realCrew=realCrew || SeatRider(seat)==Rider::other;
            }
            if(playerAboard){h=Heli{};continue;}
            // Never under real soldiers: a support deployment's heli (its crew and hull) is retired by the dispatcher
            // that made them (support_dispatch.cpp Retire), from HeliLeft; until then the flight state stays whole.
            if(realCrew || SupportAircraftOwned(v))continue;
            h=Heli{};
            if(SeatCount(v)>0 && SeatRider(SeatAt(v,0))==Rider::dummy)reinterpret_cast<KickFn>(image+kSeatKick)(v,SeatAt(v,0));
            reinterpret_cast<DeleteFn>(image+kDelete)(v);
            Log("HELI v=%p gone (deleted)",v);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

namespace {
// A rescue heli as it was handed over: its input ran just now (HeliFrame stamps `seen`; before its first input,
// within kFirstFrames of the hand-over), and it is still that object, alive.
constexpr ULONGLONG kFirstFrames=120;
bool HeliAlive(unsigned char* v,const ObjRef& ref,ULONGLONG made,ULONGLONG seen) noexcept {
    const ULONGLONG frame=GameFrame();
    const bool recent=seen ? frame-seen<=kAliveFrames : frame-made<=kFirstFrames;
    return recent && ref.obj==v && LivePilotHelicopter(ref) && Readable(v,kSeats+8);
}
bool RescueHeliAlive(const Rescue& r) noexcept { return HeliAlive(r.vehicle,r.ref,r.launchFrame,r.seenFrame); }

// The seat `human` (a player of any machine) holds in `v`, or -1.
int HumanSeat(unsigned char* v,const unsigned char* human) noexcept {
    for(unsigned i=0;i<SeatCount(v);++i) {
        const auto* seat=SeatAt(v,i);
        if(At<const void*>(seat,kSeatRider)==human && AnyPlayerIn(seat))return static_cast<int>(i);
    }
    return -1;
}

bool OnFoot(const unsigned char* human) noexcept {
    const auto ctrl=At<const unsigned char*>(human,kHumanVehicleCtrl);
    return !ctrl || (Readable(ctrl,0x10) && At<std::int32_t>(ctrl,8)==0);
}

// The requester's object if it is still the same one (alive or not), else nullptr: gone (left the room, the mission over).
unsigned char* RequesterObject(const ObjRef& ref) noexcept {
    auto* h=static_cast<unsigned char*>(const_cast<void*>(ref.obj));
    return ref && Readable(h,kHumanVehicleCtrl+8) && ref.Is(h) && IsAnyPlayer(h) ? h : nullptr;
}

// Whether `human` rides another rescue's heli than `own` (one flown here, or this machine's call's).
bool InOtherRescue(const unsigned char* human,const unsigned char* own) noexcept {
    const auto* rides=At<const unsigned char*>(human,kHumanVehicle);
    if(!rides || rides==own)return false;
    for(const auto& r:rescues)if(r.phase!=RescuePhase::none && r.vehicle==rides)return true;
    return call.phase==CallPhase::assigned && call.vehicle==rides;
}
bool InSea(const float* p,float* surface) noexcept;

// What the requester is now (rescue_logic.h), for the rescue heli `v`: its object (`*human`), its seat in `v` (`*seat`),
// and `*dryAt` kept (when they came out of the sea; 0: in it).
rescue::Requester Assess(unsigned char* v,const ObjRef& who,ULONGLONG* dryAt,ULONGLONG ms,unsigned char** human,int* seat) noexcept {
    rescue::Requester q{};
    *human=RequesterObject(who);*seat=-1;
    if(!*human)return q;
    unsigned char* h=*human;
    q.present=true;q.dead=h[kDead]!=0;
    *seat=HumanSeat(v,h);q.aboard=*seat>=0;
    q.onFoot=OnFoot(h);
    q.inOtherRescue=!q.onFoot && InOtherRescue(h,v);
    float sea=kSeaY;
    if(InSea(reinterpret_cast<const float*>(h+kPosition),&sea))*dryAt=0;
    else if(!*dryAt)*dryAt=ms;
    q.dry=*dryAt && ms-*dryAt>kDryMs;
    return q;
}

// Sends a rescue heli away at once (StartLeave), as a support heli leaves.
void LeaveNow(unsigned char* v,const char* why) noexcept {
    float fwd[3];
    if(Heli* h=Find(v); h && Row(v,kHeadForward,fwd))StartLeave(*h,reinterpret_cast<const float*>(v+kPosition),fwd,why);
    else Log("RESCUE heli %p: %s, but it is not flown here (it goes as its support flight goes)",v,why);
}

// Ends a flight; `leave`: the heli (alive) gets its own team back and flies off (StartLeave), else it is left as it
// is (a player took its pilot seat: theirs now).
void EndRescue(Rescue& r,const char* why,bool leave) noexcept {
    Log("RESCUE over: %s (heli %p)",why,r.vehicle);
    if(leave && RescueHeliAlive(r)) {
        auto v=r.vehicle;
        SetObjectTeam(v,r.team);
        if(!Find(v))HeliCalled(v,false,reinterpret_cast<const float*>(v+kPosition),kRescueFuelSec);   // re-crewed meanwhile
        float fwd[3];
        if(Heli* h=Find(v); h && Row(v,kHeadForward,fwd))StartLeave(*h,reinterpret_cast<const float*>(v+kPosition),fwd,why);
    }
    r=Rescue{};
}

// Presses the board button for `human` (see kBoardButton). `bump` off: it takes a free seat in the stock reach or
// nothing, never the NPC pilot's; on (the boarding gun): an NPC's seat too, as the player's own press does.
void PressBoard(unsigned char* human,bool bump=false) noexcept {
    if(!bump)SuppressBump(true);
    __try { reinterpret_cast<void(__fastcall*)(void*)>(image+kBoardButton)(human); }
    __except(EXCEPTION_EXECUTE_HANDLER){Log("BOARD button: fault (the button is off from now)");boardOk=false;}
    if(!bump)SuppressBump(false);
}

// Whether `p` is in the sea, and the surface there: under a water area's surface (SeaAt) by kUnderSurface;
// with the probe off, below Cfg().rescueBelow (the surface taken as kSeaY). On M082 the sea is at about y = 14
// (2026-10-04): a swimmer at y -1 was taken for out of it by the fixed height, and the rescue gave up.
bool InSea(const float* p,float* surface) noexcept {
    float y=kSeaY;
    const Sea sea=SeaProbe(p[0],p[2],&y);
    *surface=sea==Sea::water ? y : kSeaY;
    if(sea==Sea::unknown)return p[1]<Cfg().rescueBelow;
    return sea==Sea::water && p[1]<y-kUnderSurface;
}

// Pickup: the heli flies to the swimmer and brings a free door seat's riding point over them.
void Pickup(Rescue& r,unsigned char* human,ULONGLONG ms) noexcept {
    auto v=r.vehicle;
    const float* p=reinterpret_cast<const float*>(human+kPosition);
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    SetObjectTeam(v,kTeamVehicle);   // see the Rescue comment
    float sea=kSeaY;
    InSea(p,&sea);
    const float surface=p[1]>sea ? p[1] : sea;
    const float away=Dist2(pos,p);
    float at[3]{},reach=0.0f;
    const int seat=reachOk ? DoorSeat(v,human,at,&reach) : -1;
    r.climb=false;r.slow=false;r.low=false;
    if(away>kRescueApproach || seat<0) {
        // Out there, or no door seat to bring over them: over the sea next to them.
        std::memcpy(r.goal,p,12);
        r.height=surface+(away>kRescueApproach ? kRescueCruise : kSkid+2.0f);
    } else {
        // The seat's point (it moves with the heli) over the swimmer: the heli kSeatAbove higher than that.
        r.goal[0]=p[0]-(at[0]-pos[0]);r.goal[1]=p[1];r.goal[2]=p[2]-(at[2]-pos[2]);
        r.height=surface+kSeatAbove-(at[1]-pos[1]);
        // Under kGroundClear only once over the spot (the walls are not looked for then: the steep coast).
        r.low=Dist2(pos,r.goal)<10.0f;
    }
    if(r.height<sea+kSkid)r.height=sea+kSkid;
    // Taken off from a carrier's deck (support_dispatch.cpp RescueTakeoffSpots): over its hull (map rays do not see it)
    // it keeps kDeckHover over the deck, and comes down only once clear of it.
    float deck[3];
    if(SubDeck(pos,deck)) {
        const float gap=SubHullGap(pos);
        if(gap>=0.0f && gap<kOverHull && r.height<deck[1]+kDeckHover){r.height=deck[1]+kDeckHover;r.low=false;}
    }
    if(away<=kRescueApproach && !r.nearAt){r.nearAt=ms;Log("RESCUE heli %p beside the player (%.0f m), coming down",v,away);}
    if(r.nearAt && ms-r.nearAt>kPickupMs){EndRescue(r,"not boarded in 120 s",true);return;}
    r.seat=seat;
    if(seat>=0) {
        const float d[3]={at[0]-p[0],at[1]-p[1],at[2]-p[2]};
        r.seatDist=std::sqrt(Dot3(d,d));r.seatReach=reach;
    }
    if(ms-r.loggedAt>2000) {
        r.loggedAt=ms;
        Log("RESCUE pickup: heli %p %.0f m from the player, y=%.1f (player %.1f, goal %.1f), seat %d point %.2f m (stock reach %.2f)%s",
            v,away,pos[1],p[1],r.height,seat,seat>=0 ? r.seatDist : -1.0f,seat>=0 ? reach : -1.0f,
            seat>=0 && r.seatDist<=reach ? " in reach" : "");
    }
}

// Ferry: the swimmer in a door seat; to the nearest carrier's deck, kDeckHover over it, until they get off.
void Ferry(Rescue& r,ULONGLONG ms) noexcept {
    auto v=r.vehicle;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    SetObjectTeam(v,kTeamVehicle);   // a door seat the player takes back after a stray exit
    float deck[3];
    r.slow=true;r.climb=false;r.low=false;
    if(!SubDeck(pos,deck)) {   // the carrier is gone: it holds where it is
        if(ms-r.loggedAt>kOverDeckLogMs){r.loggedAt=ms;Log("RESCUE ferry: no carrier out, holding at (%.0f,%.0f,%.0f)",pos[0],pos[1],pos[2]);}
        std::memcpy(r.goal,pos,12);r.height=pos[1];
        return;
    }
    std::memcpy(r.goal,deck,12);r.height=deck[1]+kDeckHover;
    const float gap=SubHullGap(pos);
    r.climb=pos[1]<deck[1]+5.0f && gap>=0.0f && gap<kHullMargin;   // not into the hull's side
    const bool over=Dist2(pos,deck)<kOverDeck && std::fabs(pos[1]-r.height)<4.0f;
    if(over && !r.overDeckAt) {
        r.overDeckAt=r.loggedAt=ms;
        Log("RESCUE over the carrier deck (%.0f,%.0f,%.0f), %.1f m above it: the player can jump off",deck[0],deck[1],deck[2],pos[1]-deck[1]);
    } else if(ms-r.loggedAt>(r.overDeckAt ? kOverDeckLogMs : 2000)) {
        r.loggedAt=ms;
        Log("RESCUE ferry: %.0f m to the deck, y=%.1f (deck %.1f)%s%s",Dist2(pos,deck),pos[1],deck[1],r.climb ? " climbing clear of the hull" : "",
            r.overDeckAt ? ", over it: waiting for the player to jump off" : "");
    }
}

// One flight's step, once a frame: the requester assessed (rescue_logic.h), then pickup or ferry.
void FlightStep(Rescue& r,ULONGLONG ms) noexcept {
    if(!RescueHeliAlive(r)){Log("RESCUE heli %p lost (shot down or gone)",r.vehicle);r=Rescue{};return;}
    unsigned char* human=nullptr;int seat=-1;
    const rescue::Requester q=Assess(r.vehicle,r.swimmer,&r.dryAt,ms,&human,&seat);
    if(seat==0){EndRescue(r,"the player took the pilot seat: the heli is theirs",false);return;}
    if(r.phase==RescuePhase::pickup) {
        if(const auto cancel=rescue::PickupCancel(q);cancel!=rescue::Cancel::none) {
            Log("RESCUE cancelled: %s",rescue::CancelText(cancel));
            EndRescue(r,rescue::CancelText(cancel),true);return;
        }
        if(seat<0){Pickup(r,human,ms);return;}
        Log("RESCUE boarded: seat %d, its riding point was %.2f m from the player (stock reach %.2f); ferrying to the carrier",
            seat,r.seatDist,r.seatReach);
        r.phase=RescuePhase::ferry;r.loggedAt=0;
    }
    if(!q.present || q.dead) {
        const auto cancel=!q.present ? rescue::Cancel::gone : rescue::Cancel::dead;
        Log("RESCUE cancelled: %s",rescue::CancelText(cancel));
        EndRescue(r,rescue::CancelText(cancel),true);return;
    }
    if(seat<0) {
        const float* p=reinterpret_cast<const float*>(human+kPosition);
        const float* pos=reinterpret_cast<const float*>(r.vehicle+kPosition);
        float deck[3];
        const bool sub=SubDeck(pos,deck);
        Log("RESCUE player got off at (%.0f,%.1f,%.0f)%s%.1f m over the deck",p[0],p[1],p[2],sub ? ", " : " (no carrier) ",sub ? p[1]-deck[1] : 0.0f);
        EndRescue(r,"the player got off",true);
        return;
    }
    Ferry(r,ms);
}

// A fault in a flight's step: it ends as any rescue ends (the heli's own team back, sent off), and only if that
// faults too is it just dropped (the heli then keeps team 5 until the mission ends).
void FlightFault(Rescue& r) noexcept {
    __try { EndRescue(r,"fault in the rescue step",true); }
    __except(EXCEPTION_EXECUTE_HANDLER){Log("RESCUE fault ending it: heli %p left as it is",r.vehicle);r=Rescue{};}
}

// This machine's call is over: a peer's copy gets its own team back; asked again `again` ms later.
void EndCall(const char* why,ULONGLONG ms,ULONGLONG again) noexcept {
    Log("RESCUE call over: %s (heli %p)",why,call.vehicle);
    if(call.phase==CallPhase::assigned && !call.flown && HeliAlive(call.vehicle,call.ref,call.madeFrame,call.seenFrame))
        SetObjectTeam(call.vehicle,call.team);
    call=RescueCall{};call.retryAt=ms+again;
}

// This machine's request brought no heli: said (log and banner), asked again kRetryMs later.
void CallFailed(const wchar_t* why,ULONGLONG ms) noexcept {
    Log("RESCUE request failed: %ls; asking again in %llus",why && why[0] ? why : L"(no reason given)",kRetryMs/1000);
    RescueBanner(true,hudtext::Tr(hudtext::Tx::rescueFailed),why && why[0] ? why : L"-",static_cast<int>(kRetryMs/1000));
    call=RescueCall{};call.retryAt=ms+kRetryMs;
}

// No call yet: the player on foot in the sea for kWetMs with a carrier out asks for the rescue entry at them. The call
// waits from before the request: offline the heli is made within it (RescueHeliDeployed).
void StartRescue(unsigned char* human,ULONGLONG ms) noexcept {
    const float* p=reinterpret_cast<const float*>(human+kPosition);
    float sea=kSeaY;
    if(!Cfg().seaRescue || !OnFoot(human) || !InSea(p,&sea)){call.wetSince=0;call.warned=false;return;}
    if(!call.wetSince)call.wetSince=ms;
    if(ms-call.wetSince<kWetMs || ms<call.retryAt)return;
    float deck[3];
    if(!SubDeck(p,deck)) {
        if(!call.warned)Log("RESCUE player in the sea at (%.0f,%.1f,%.0f), but no submarine carrier out: no rescue",p[0],p[1],p[2]);
        call.warned=true;call.retryAt=ms+kRetryMs;
        return;
    }
    const ULONGLONG cooldown=static_cast<ULONGLONG>(Cfg().seaRescueCooldownSec)*1000;
    if(const ULONGLONG wait=rescue::CooldownLeft(rescueMadeAt,ms,cooldown)) {
        if(!cooldownSaid) {
            const int left=static_cast<int>((wait+999)/1000);
            Log("RESCUE cooldown: the next rescue in %ds (SeaRescueCooldownSec=%lu)",left,Cfg().seaRescueCooldownSec);
            RescueBanner(true,hudtext::Tr(hudtext::Tx::rescueCooldown),left);
            cooldownSaid=true;
        }
        return;
    }
    cooldownSaid=false;
    const float at[3]={p[0],p[1],p[2]};
    const ULONGLONG wet=ms-call.wetSince;
    call=RescueCall{};
    call.phase=CallPhase::requested;call.requestedAt=ms;std::memcpy(call.at,at,12);
    Log("RESCUE requested: the player at (%.0f,%.1f,%.0f) in the sea %.1fs, carrier deck (%.0f,%.0f,%.0f); reach=%d autoBoard=%d",
        p[0],p[1],p[2],static_cast<float>(wet)*0.001f,deck[0],deck[1],deck[2],reachOk,Cfg().rescueAutoBoard && boardOk);
    RescueBanner(false,L"%ls",hudtext::Tr(hudtext::Tx::rescueRequested));
    wchar_t note[160]{};
    if(!SupportRescueAt(at,note,_countof(note)) && call.phase==CallPhase::requested)CallFailed(note,ms);
}

// The call's heli is here (`call.vehicle`): the player boards it (pressed for them in the stock reach), rides it, and
// gets off; or it is called off as the flight is (rescue_logic.h PickupCancel), or not boarded in time.
void CallStep(ULONGLONG ms) noexcept {
    auto v=call.vehicle;
    if(!HeliAlive(v,call.ref,call.madeFrame,call.seenFrame)) {
        Log("RESCUE heli %p lost (shot down or gone)",v);
        RescueBanner(true,hudtext::Tr(hudtext::Tx::rescueLost),static_cast<int>(kRetryMs/1000));
        call=RescueCall{};call.retryAt=ms+kRetryMs;return;
    }
    unsigned char* human=nullptr;int seat=-1;
    const ObjRef me=ObjRef::Of(PlayerHuman());
    const rescue::Requester q=Assess(v,me,&call.dryAt,ms,&human,&seat);
    if(seat==0){EndCall("the player took the pilot seat: the heli is theirs",ms,kAgainMs);return;}
    if(!call.flown)SetObjectTeam(v,kTeamVehicle);   // a peer's copy: the stock seat check runs here (see the Rescue comment)
    if(seat>0) {
        if(!call.aboard)Log("RESCUE aboard: seat %d after %d presses",seat,call.tries);
        call.aboard=true;return;
    }
    if(call.aboard && q.present && !q.dead){EndCall("the player got off",ms,kAgainMs);return;}
    if(const auto cancel=rescue::PickupCancel(q);cancel!=rescue::Cancel::none) {
        Log("RESCUE call cancelled: %s",rescue::CancelText(cancel));
        EndCall(rescue::CancelText(cancel),ms,kAgainMs);return;
    }
    const float* p=reinterpret_cast<const float*>(human+kPosition);
    const float away=Dist2(reinterpret_cast<const float*>(v+kPosition),p);
    if(away<=kRescueApproach && !call.nearAt)call.nearAt=ms;
    if(call.nearAt && ms-call.nearAt>kPickupMs){EndCall("not boarded in 120 s",ms,kAgainMs);return;}
    float at[3]{},reach=0.0f;
    const int door=reachOk ? DoorSeat(v,human,at,&reach) : -1;
    if(door<0)return;
    const float d[3]={at[0]-p[0],at[1]-p[1],at[2]-p[2]};
    call.seatDist=std::sqrt(Dot3(d,d));call.seatReach=reach;
    if(call.seatDist>reach || !Cfg().rescueAutoBoard || !boardOk || ms-call.boardTryAt<kBoardTryMs)return;
    call.boardTryAt=ms;++call.tries;
    Log("RESCUE board try %d: seat %d riding point %.2f m from the player (stock reach %.2f), heli %.1f m over them",
        call.tries,door,call.seatDist,reach,reinterpret_cast<const float*>(v+kPosition)[1]-p[1]);
    PressBoard(human);
}

// The rescue's step, once a frame (RescueTick): every flight flown here, then this machine's call.
void RescueStep() noexcept {
    const ULONGLONG ms=GameMs();
    for(auto& r:rescues) {
        if(r.phase==RescuePhase::none)continue;
        __try { FlightStep(r,ms); }
        __except(EXCEPTION_EXECUTE_HANDLER){Log("RESCUE fault: ending the flight");FlightFault(r);}
    }
    unsigned char* const human=PlayerHuman();
    if(call.phase==CallPhase::idle) {
        if(human)StartRescue(human,ms);
        return;
    }
    if(call.phase==CallPhase::requested) {
        if(ms-call.requestedAt>kRequestWaitMs)CallFailed(hudtext::Tr(hudtext::Tx::rescueNoHeli),ms);
        return;
    }
    CallStep(ms);
}
}  // namespace

void RescueHeliDeployed(unsigned char* vehicle,const float* target,bool flown,const ObjRef& requester) noexcept {
    if(!vehicle || !target)return;
    const ULONGLONG frame=GameFrame();
    if(flown) {
        Rescue* r=nullptr;
        for(auto& row:rescues)if(row.phase==RescuePhase::none){r=&row;break;}
        // The heli is the requester's: with none known (left the room meanwhile) or no slot, it leaves at once, as a
        // support heli leaves; it never stays to guard the point on its fuel (2026-10-10, the user: 「为什么会找不到」).
        if(!r || !RequesterObject(requester)) {
            const char* why=r ? rescue::CancelText(rescue::Cancel::gone) : "every rescue slot taken";
            Log("RESCUE cancelled: heli %p made for (%.0f,%.1f,%.0f): %s",vehicle,target[0],target[1],target[2],why);
            LeaveNow(vehicle,why);
        } else {
            *r=Rescue{};
            r->phase=RescuePhase::pickup;r->vehicle=vehicle;r->ref=ObjRef::Of(vehicle);r->swimmer=requester;r->launchFrame=frame;
            r->team=At<std::int32_t>(vehicle,kTeam);r->startedAt=GameMs();r->seat=-1;
            std::memcpy(r->goal,target,12);r->height=reinterpret_cast<const float*>(vehicle+kPosition)[1];
            Log("RESCUE flight: heli %p (410) for the requester %p, asked at (%.0f,%.1f,%.0f), seats=%u",vehicle,requester.obj,target[0],
                target[1],target[2],SeatCount(vehicle));
        }
    }
    if(call.phase!=CallPhase::requested || std::memcmp(call.at,target,12)!=0)return;   // another machine's rescue
    call.phase=CallPhase::assigned;call.vehicle=vehicle;call.ref=ObjRef::Of(vehicle);call.madeFrame=frame;call.flown=flown;
    rescueMadeAt=GameMs();   // this player's rescue cooldown starts
    call.team=At<std::int32_t>(vehicle,kTeam);
    Log("RESCUE heli %p made for this machine's player (%s), %.0f s after the request",vehicle,flown ? "flown here" : "a peer's copy",
        static_cast<float>(GameMs()-call.requestedAt)*0.001f);
    RescueBanner(false,L"%ls",hudtext::Tr(hudtext::Tx::rescueComing));
}

void RescueRequestFailed(const wchar_t* why) noexcept {
    if(call.phase!=CallPhase::requested)return;   // not this machine's waiting request (or already over)
    CallFailed(why,GameMs());
}

bool PlayerRescueCue(RescueCue* out) noexcept {
    AcquireSRWLockShared(&rescueCueLock);
    const bool fresh=rescueCueAt && GetTickCount64()-rescueCueAt<=kRescueCueMs;
    if(fresh){std::memcpy(out->text,rescueCueText,sizeof(out->text));out->bad=rescueCueBad;}
    ReleaseSRWLockShared(&rescueCueLock);
    return fresh;
}

void PressBoardButton(unsigned char* human) noexcept { PressBoard(human); }
void PressBoardButtonBumping(unsigned char* human) noexcept { PressBoard(human,true); }
bool BoardButtonReady() noexcept { return profileOk && boardOk; }
// The board button's own gates (0x56D700, see kBoardButton): it does nothing while one is set (the soldier busy).
bool BoardButtonBlocked(const unsigned char* human) noexcept {
    return (At<unsigned char>(human,0x128)&1u)!=0 || (At<std::uint32_t>(human,0x5D0)&4u)!=0 || At<std::int32_t>(human,0x39C)!=0;
}
bool HumanOnFoot(const unsigned char* human) noexcept { return OnFoot(human); }

bool SeatPoint(const unsigned char* v,unsigned seat,float* at,float* reach) noexcept {
    if(!reachOk || seat>=SeatCount(v))return false;
    __try { return RidingPoint(SeatAt(const_cast<unsigned char*>(v),seat),at,reach); } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void RescueTick() noexcept {
    if(!profileOk || rescueFrame==GameFrame())return;   // it flies the heli through Fly; at most once a frame
    rescueFrame=GameFrame();
    __try { RescueStep(); }
    __except(EXCEPTION_EXECUTE_HANDLER){Log("RESCUE fault: this machine's call dropped");call=RescueCall{};call.retryAt=GameMs()+kRetryMs;}
}

namespace {
// Weapon user (see EDF6AutoTurret's gunner.cpp): the vehicle's interface at +0x120 answers who operates
// one of its weapons (0x62D950, slot 11 of that interface's vtable): the rider of the seat holding it, or
// null. The fire step refuses a null answer (0x690C0E), so an empty door gun seat could never fire. For a
// 410 the plugin flies (an NPC pilot in seat 0), such a gun is operated by whoever operates the pilot's
// weapon, as autoturret does for the tanks' empty gunner seats.
constexpr unsigned kUserIface410=0x17DF530,kWeaponUserFn=0x62D950;
constexpr std::size_t kUserIface=0x120,kUserSlot=0x58/8;
using UserFn=const void*(__fastcall*)(void*,const void*);
UserFn nextUser=nullptr;

const void* __fastcall DoorGunUser(void* iface,const void* weapon) noexcept {
    const auto user=nextUser(iface,weapon);
    if(user || !doorOk || !Cfg().heliPilot || !Cfg().heliDoorGuns)return user;
    const auto v=static_cast<unsigned char*>(iface)-kUserIface;
    if(At<const unsigned char*>(v,0)!=image+kVt410 || SeatCount(v)==0)return user;
    const auto seat=SeatAt(v,0);
    if(SeatRider(seat)!=Rider::dummy || At<std::uint64_t>(seat,kSeatWeaponCount)==0)return user;
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    if(!Readable(holders,8) || !Readable(holders[0],kHolderWeapon+8))return user;
    const auto pilotWeapon=At<const void*>(holders[0],kHolderWeapon);
    return pilotWeapon && pilotWeapon!=weapon ? nextUser(iface,pilotWeapon) : user;
}

const Signature kDoorSignatures[]={
    {0x64E0B3,{0x49,0x8D,0xBF,0x34,0x20,0x00,0x00,0x45,0x33,0xE4,0x41,0xBE,0x02,0x00,0x00,0x00},16},   // input: the gunner blocks
    {0x64D893,{0x48,0x8D,0xAF,0x40,0x20,0x00,0x00,0xBE,0x40,0x03,0x00,0x00,0x90,0x48,0x8B,0x8F},16},   // apply: block, seat stride
    {0x64D8C8,{0x80,0x7D,0x00,0x00,0x74,0x14,0x48,0x8B,0x87,0x38,0x06,0x00,0x00,0x48,0x8D,0x0C},16},   // apply: trigger byte -> pull
    {kWeaponUserFn,{0x41,0x57,0x48,0x83,0xEC,0x30,0x4C,0x69,0x99,0xF8,0x04,0x00,0x00,0x40,0x03,0x00},16},
    {0x690C0E,{0xFF,0x50,0x58,0x48,0x85,0xC0,0x0F,0x84,0x92,0x00,0x00,0x00,0xF6,0x40,0x08,0x01},16},  // fire: null user -> no shot
};

}  // namespace

// Checks the 410 layout, then chains the weapon-user hook (onto another plugin's, if one is there).
bool InstallDoorGuns() noexcept {
    __try {
        bool ok=profileOk;
        for(const auto& s:kDoorSignatures)if(!Matches(s.rva,s.bytes,s.size)){Log("HELI door guns: mismatch at %#zx",s.rva);ok=false;}
        const auto slot=reinterpret_cast<void**>(image+kUserIface410)+kUserSlot;
        void* const current=ok ? *slot : nullptr;
        if(current) {
            if(current!=image+kWeaponUserFn)Log("HELI door guns: weapon user chained onto %p (another plugin)",current);
            nextUser=reinterpret_cast<UserFn>(current);
            doorOk=PatchVtableSlot(slot,current,reinterpret_cast<void*>(&DoorGunUser));
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){doorOk=false;}
    if(doorOk)InstallNpcGunnerAim();
    Log("HELI door guns=%d (410 door guns aimed by the plugin)",doorOk);
    return doorOk;
}

bool MapRayReady() noexcept {
    if(!rayOk)return false;
    return HavokNow().g!=nullptr;
}
float MapRay(const float* a,const float* b,float* hit) noexcept { return CastRay(a,b,hit); }
float MapRayBody(const float* a,const float* b,float* hit,float* normal,std::uint32_t* body) noexcept {
    return CastRay(a,b,hit,false,nullptr,kMapLayer,normal,body);
}
bool ScorchGroundAt(float x,float topY,float z,float bottomY,float* hitY) noexcept {
    if(!bodyOk)return false; // the only acceptable surface is one whose motion type can be confirmed
    return mapfloor::ScorchSurface(x,topY,z,bottomY,hitY,
        [](const float* a,const float* b,float* p,float* n,std::uint32_t* body) {
            return CastRay(a,b,p,false,nullptr,kMapLayer,n,body);
        },BodyKind);
}
float MapFixedRay(const float* a,const float* b,float* hit) noexcept {
    return mapfloor::Fixed(a,b,
        [](const float* from,const float* to,float* p,std::uint32_t* body){ return CastRay(from,to,p,false,nullptr,kMapLayer,nullptr,body); },
        [](std::uint32_t body){
            const mapfloor::Body kind=BodyKind(body);
            // The first few bodies passed in a run, for a report (game thread only: the map's frame).
            static int said=0;
            if(kind==mapfloor::Body::moving && said<8){++said;Log("MAP fixed ray: passed moving body %06X",body&0xFFFFFFu);}
            return kind;
        },hit);
}
float MapFixedRayNormal(const float* a,const float* b,float* hit,float* normal) noexcept {
    return mapfloor::FixedHit(a,b,
        [](const float* from,const float* to,float* p,float* n,std::uint32_t* body){ return CastRay(from,to,p,false,nullptr,kMapLayer,n,body); },
        &BodyKind,hit,normal,8);
}
float MapFixedRayBody(const float* a,const float* b,float* hit,std::uint32_t* body) noexcept {
    std::uint32_t last=0xFFFFFFFFu;   // the body of the last hit classified: the fixed one Fixed stopped at
    const float d=mapfloor::Fixed(a,b,
        [](const float* from,const float* to,float* p,std::uint32_t* id){ return CastRay(from,to,p,false,nullptr,kMapLayer,nullptr,id); },
        [&last](std::uint32_t id){ last=id;return BodyKind(id); },hit);
    if(body)*body=d<0.0f ? 0xFFFFFFFFu : last;
    return d;
}
static float LayerRayNormal(const float* a,const float* b,std::uint32_t filter,float* hit,std::uint32_t* body,
                            float* normal) noexcept;

// The nearest object body along a->b: layer 11, the one the bullets' object query filters with (docs/re/bullet-pass-re.md
// §2 step 1b), with the plain nearest-hit collector (kHitVtbl: every hit, not the ground filter's). Metres to it, -1 with
// none; `hit` the point, `body` its complete id (collector +0x78, including the generation).
float ObjectRay(const float* a,const float* b,float* hit,std::uint32_t* body) noexcept {
    return LayerRayNormal(a,b,kObjectLayer,hit,body,nullptr);
}

// Unions every active ragdoll rigid body of a UfoCarrier / UfoCarrier508 (inline ragdoll at +0xB60: parts array +0x78,
// count +0x88, stride 0xC0, active byte +0xA4, Havok body wrapper +0x50; verified in 0x4F7BE3 -> 0x6ED800) so hitting
// any single wing or hatch of a 200 m 4.1/5/6 transport ship gives the entire ship's 3D world envelope.
static bool CarrierRagdollBox(const void* owner,float* box,bool seedValid) noexcept {
    constexpr std::size_t kRagdoll=0xB60,kParts=0x78,kCount=0x88,kStride=0xC0,kWrapper=0x50,kActive=0xA4;
    if(!Readable(owner,kRagdoll+kCount+8))return seedValid;
    const auto* rag=static_cast<const unsigned char*>(owner)+kRagdoll;
    const auto* parts=At<const unsigned char*>(rag,kParts);
    const auto count=At<std::uint64_t>(rag,kCount);
    if(!parts || count==0 || count>64 || !Readable(parts,static_cast<std::size_t>(count)*kStride))return seedValid;
    bool have=seedValid;
    __try {
        for(std::uint64_t i=0;i<count;++i) {
            const auto* part=parts+static_cast<std::size_t>(i)*kStride;
            if(!At<unsigned char>(part,kActive))continue;
            const void* w=At<const void*>(part,kWrapper);
            float pb[6];
            if(!w || !BodyWorldBox(w,pb) || !obstacle::ValidBox(pb))continue;
            if(!have){std::memcpy(box,pb,sizeof(pb));have=true;}
            else obstacle::UnionBox(box,pb);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return have;
}

static bool BodyBoxOfId(std::uint32_t body,float* box) noexcept {
    constexpr unsigned kGetBody=0x11AD2E0;
    static const unsigned char kGetBodyHead[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xF9,0x8B,0xDA,0x48,
                                               0x8B,0x49,0x58,0x48,0x83,0xC1,0x20,0x48,0x8B,0x01,0xFF,0x50,0x68,0x85,0xC0,0x74};
    static const bool getOk=Matches(kGetBody,kGetBodyHead,sizeof(kGetBodyHead));
    if(!getOk)return false;
    const HavokGlobalCache hc=HavokNow();
    if(!hc.g)return false;
    const void* wrapper=nullptr;
    __try { wrapper=reinterpret_cast<void*(__fastcall*)(void*,std::uint32_t)>(image+kGetBody)(hc.g+0x10,body); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    return wrapper && BodyWorldBox(wrapper,box) && obstacle::ValidBox(box);
}

static void OrientOutwardNormal(const float* raw,const float* rayUnit,float* out,bool& hasNormal) noexcept {
    const float nl=vec::Len(raw);
    if(!(nl>0.1f) || !std::isfinite(nl)){hasNormal=false;out[0]=out[1]=out[2]=0.0f;return;}
    const float sign=vec::Dot(raw,rayUnit)>0.0f ? -1.0f : 1.0f;
    for(int k=0;k<3;++k)out[k]=raw[k]/nl*sign;
    hasNormal=true;
}

namespace {
// Per-step conservative AABB screen for AircraftObstacleRayEx: scans broadphase-added bodies in hknpWorld once
// per scene step (only on steps where aircraft actually cast obstacle rays) and collects:
//  - bigHulls: every kObjectLayer-colliding added body that is BigBox (>= 11.5m), Carrier, or KnownVehicle;
//  - movingMaps: every kMapLayer-colliding moving added body (e.g. MovingFortress).
// Any ray segment missing all AABBs in a set skips the corresponding Havok raycast (and 16-step small-enemy loop
// and ObjectUpdateMT Gate::kRay flush) with zero false negatives.
struct HullBox { float lo[3],hi[3]; const void* owner; };
struct BigHullIndex {
    const void* scene=nullptr;
    std::uint32_t count=0,mission=0;
    const unsigned char* world=nullptr;
    const unsigned char* bodies=nullptr;
    std::uint32_t scanned=0;
    std::uint32_t layers[32]{};
    bool ok=false;
    std::vector<HullBox> bigHulls;
    std::vector<HullBox> movingMaps;

    void Reset() noexcept {
        scene=nullptr;world=nullptr;bodies=nullptr;scanned=0;ok=false;
        bigHulls.clear();movingMaps.clear();
    }
    static bool LayerHits(std::uint32_t queryLayer,std::uint32_t bodyFilter,const std::uint32_t* l) noexcept {
        if(bodyFilter&0x7FFF8000u)return true;
        const unsigned b=bodyFilter&0x1Fu;
        return ((l[queryLayer]>>b)&1u)!=0 || ((l[b]>>queryLayer)&1u)!=0;
    }
    static bool SegmentHitsBox(const float* a,const float* b,const HullBox& box) noexcept {
        // Fast bounding-box reject before slab clip.
        const float minX=a[0]<b[0] ? a[0] : b[0],maxX=a[0]>b[0] ? a[0] : b[0];
        if(maxX<box.lo[0] || minX>box.hi[0])return false;
        const float minZ=a[2]<b[2] ? a[2] : b[2],maxZ=a[2]>b[2] ? a[2] : b[2];
        if(maxZ<box.lo[2] || minZ>box.hi[2])return false;
        const float minY=a[1]<b[1] ? a[1] : b[1],maxY=a[1]>b[1] ? a[1] : b[1];
        if(maxY<box.lo[1] || minY>box.hi[1])return false;
        float tmin=0.0f,tmax=1.0f;
        for(int axis=0;axis<3;++axis) {
            const float d=b[axis]-a[axis];
            if(std::fabs(d)<1e-6f) {
                if(a[axis]<box.lo[axis] || a[axis]>box.hi[axis])return false;
                continue;
            }
            const float invD=1.0f/d;
            float t0=(box.lo[axis]-a[axis])*invD;
            float t1=(box.hi[axis]-a[axis])*invD;
            if(t0>t1){const float tmp=t0;t0=t1;t1=tmp;}
            if(t0>tmin)tmin=t0;
            if(t1<tmax)tmax=t1;
            if(tmin>tmax)return false;
        }
        return true;
    }
    bool AnyHullHit(const float* a,const float* b,const void* aircraft,const void* intentionalTarget) const noexcept {
        for(const HullBox& hb:bigHulls) {
            if(hb.owner && (hb.owner==aircraft || hb.owner==intentionalTarget))continue;
            if(SegmentHitsBox(a,b,hb))return true;
        }
        return false;
    }
    bool AnyMovingMapHit(const float* a,const float* b) const noexcept {
        for(const HullBox& mb:movingMaps)
            if(SegmentHitsBox(a,b,mb))return true;
        return false;
    }
    __declspec(noinline) void ScanRange(const unsigned char* bodyBase,std::uint32_t from,std::uint32_t to,
                                        const unsigned char* prop0) noexcept {
        constexpr unsigned kUfoCarrier=0x17C9930,kTeleportShip=0x17C9DC0;
        constexpr float kPad=1.0f;
        const std::uint32_t propCount=prop0 ? At<std::uint32_t>(prop0,0x18) : 0;
        const auto* propBits=prop0 ? At<const std::uint32_t*>(prop0,0x08) : nullptr;
        const auto* propVals=prop0 ? At<const void* const*>(prop0,0x20) : nullptr;
        for(std::uint32_t i=from;i<to;++i) {
            const unsigned char* const b=bodyBase+static_cast<std::size_t>(i)*kBodySize;
            if(!b[0x88])continue;   // not added to broadphase
            const std::uint32_t flags=At<std::uint32_t>(b,kBodyFlags);
            if(!(flags&3u))continue;
            const std::uint32_t filter=At<std::uint32_t>(b,0x8C);
            const bool wantMap=!(flags&1u) && LayerHits(kMapLayer,filter,layers);
            const bool wantObj=LayerHits(kObjectLayer,filter,layers);
            if(!wantMap && !wantObj)continue;
            // hknpBody +0x60..+0x77 layout (0xDB0F5B..0xDB0F72): [hi.x, hi.y, hi.z, lo.z, lo.x, lo.y].
            const float rawBox[6]={
                At<float>(b,0x70),At<float>(b,0x74),At<float>(b,0x6C),
                At<float>(b,0x60),At<float>(b,0x64),At<float>(b,0x68),
            };
            const bool valid=obstacle::ValidBox(rawBox);
            HullBox hb{};
            if(valid) {
                hb.lo[0]=rawBox[0]-kPad;hb.lo[1]=rawBox[1]-kPad;hb.lo[2]=rawBox[2]-kPad;
                hb.hi[0]=rawBox[3]+kPad;hb.hi[1]=rawBox[4]+kPad;hb.hi[2]=rawBox[5]+kPad;
            } else {
                hb.lo[0]=hb.lo[1]=hb.lo[2]=-1e30f;hb.hi[0]=hb.hi[1]=hb.hi[2]=1e30f;
            }
            if(wantMap)movingMaps.push_back(hb);
            if(!wantObj)continue;
            const void* owner=nullptr;
            if(propBits && propVals && i<propCount && ((propBits[i>>5]>>(i&31u))&1u))owner=propVals[i];
            if(!owner)continue;
            const bool isBig=!valid || (rawBox[3]-rawBox[0]>=obstacle::kBigBody-0.5f) ||
                             (rawBox[4]-rawBox[1]>=obstacle::kBigBody-0.5f) ||
                             (rawBox[5]-rawBox[2]>=obstacle::kBigBody-0.5f);
            bool keep=isBig;
            if(!keep && stepobj::Reads(owner,8)) {
                const auto vt=At<const unsigned char*>(owner,0);
                keep=vt==image+kTeleportShip || vt==image+kUfoCarrier || KnownVehicle(owner);
            }
            if(keep) {
                hb.owner=owner;
                bigHulls.push_back(hb);
            }
        }
    }
    bool Ensure() noexcept {
        if(!sceneStepOwner || !hullPropOk || !stepobj::Period())return false;
        const HavokGlobalCache hc=HavokNow();
        if(!hc.world)return false;
        const SceneStep step=SceneStepNow();
        if(!step.scene)return false;
        const auto* const bodyBase=At<const unsigned char*>(hc.world,kWorldBodies);
        const std::uint32_t bodyCount=At<std::uint32_t>(hc.world,kWorldBodyCount);
        if(!bodyBase || bodyCount>262144u)return false;
        if(ok && scene==step.scene && count==step.count && mission==step.mission &&
           world==hc.world && bodies==bodyBase && scanned==bodyCount)
            return true;
        __try {
            const bool incremental=ok && scene==step.scene && count==step.count && mission==step.mission &&
                                   world==hc.world && bodies==bodyBase && scanned<bodyCount;
            if(!incremental) {
                ok=false;
                bigHulls.clear();movingMaps.clear();
                void* const* const fw=reinterpret_cast<void* const*>(image+kFilterWrapperRva);
                if(!Readable(fw,8) || !*fw)return false;
                auto* const w=static_cast<unsigned char*>(*fw);
                if(!Readable(w+8,8))return false;
                auto* const flt=*reinterpret_cast<unsigned char* const*>(w+8);
                if(!flt || !Readable(flt+0x24,sizeof(layers)))return false;
                std::memcpy(layers,flt+0x24,sizeof(layers));
                scene=step.scene;count=step.count;mission=step.mission;
                world=hc.world;bodies=bodyBase;scanned=0;
            }
            std::uint16_t key0=0;
            const void* zeroPtr=nullptr;
            using PropLookupFn=const unsigned char* const*(__fastcall*)(const void*,const std::uint16_t*,const void* const*);
            const auto* const* slot=reinterpret_cast<PropLookupFn>(image+kPropLookup)(hc.world+0xB8,&key0,&zeroPtr);
            const unsigned char* const prop0=slot ? *slot : nullptr;
            ScanRange(bodyBase,scanned,bodyCount,prop0);
            scanned=bodyCount;
            ok=true;
            return true;
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            Reset();
            return false;
        }
    }
} bigHullIndex;
OriginShiftHook bigHullShift([](const float*) noexcept { bigHullIndex.Reset(); });
}  // namespace

static float ObjectHullRay(const float* a,const float* b,const void* aircraft,const void* intentionalTarget,
                           obstacle::HullHit* out) noexcept {
    constexpr unsigned kBodyObject=0x108260,kUfoCarrier=0x17C9930,kTeleportShip=0x17C9DC0;
    static const unsigned char kOwnerHead[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x05};
    static const unsigned char kOwnerCall[]={0x8B,0xD1,0x48,0x8D,0x48,0x10,0xE8};
    static const bool ownerOk=Matches(kBodyObject,kOwnerHead,sizeof(kOwnerHead)) &&
                              Matches(kBodyObject+11,kOwnerCall,sizeof(kOwnerCall));
    if(!ownerOk)return -1.0f;
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    const float length=vec::Len(d);
    if(!(length>0.05f) || !std::isfinite(length))return -1.0f;
    const float unit[3]={d[0]/length,d[1]/length,d[2]/length};
    float from[3]={a[0],a[1],a[2]};
    using BodyOwner=const void*(__fastcall*)(std::uint32_t);
    for(int i=0;i<16;++i) {
        float at[3],rawNorm[3]{};std::uint32_t body=0;
        if(LayerRayNormal(from,b,kObjectLayer,at,&body,rawNorm)<0.0f)return -1.0f;
        const float delta[3]={at[0]-a[0],at[1]-a[1],at[2]-a[2]};
        const float along=vec::Dot(delta,unit);
        if(!(along>=0.0f && along<=length))return -1.0f;
        const void* owner=nullptr;
        __try { owner=reinterpret_cast<BodyOwner>(image+kBodyObject)(body); }
        __except(EXCEPTION_EXECUTE_HANDLER) {}
        if(owner && owner!=aircraft && owner!=intentionalTarget && stepobj::Reads(owner,8)) {
            const void* const vt=At<const void*>(owner,0);
            const bool isCarrier=vt==image+kTeleportShip || vt==image+kUfoCarrier;
            const bool isVehicle=!isCarrier && KnownVehicle(owner);
            float box[6]{};
            bool hasBox=BodyBoxOfId(body,box);
            if(isCarrier)hasBox=CarrierRagdollBox(owner,box,hasBox);
            if(isCarrier || isVehicle || (hasBox && obstacle::BigBox(box))) {
                if(out) {
                    std::memcpy(out->point,at,12);
                    OrientOutwardNormal(rawNorm,unit,out->normal,out->hasNormal);
                    out->owner=owner;
                    out->hasBox=hasBox;
                    if(hasBox)std::memcpy(out->box,box,sizeof(box));
                }
                return along;
            }
        }
        if(along+0.10f>=length)return -1.0f;
        for(int axis=0;axis<3;++axis)from[axis]=at[axis]+unit[axis]*0.10f;
    }
    return -1.0f;
}
float AircraftObstacleRayExWithMap(const float* a,const float* b,const void* aircraft,const void* intentionalTarget,
                                   float mapDist,const float* mapHit,const float* mapNorm,std::uint32_t mapBody,
                                   obstacle::HullHit* out) noexcept {
    obstacle::HullHit local{};
    obstacle::HullHit& dst=out ? *out : local;
    dst=obstacle::HullHit{};
    const bool indexed=bigHullIndex.Ensure();
    const float object=(!indexed || bigHullIndex.AnyHullHit(a,b,aircraft,intentionalTarget))
                           ? ObjectHullRay(a,b,aircraft,intentionalTarget,&dst) : -1.0f;
    if(!bodyOk)return object;
    if(mapDist>=0.0f && (object<0.0f || mapDist<object) && BodyKind(mapBody)==mapfloor::Body::moving) {
        const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
        const float len=vec::Len(d);
        const float unit[3]={len>1e-4f ? d[0]/len : 0.0f,len>1e-4f ? d[1]/len : 0.0f,len>1e-4f ? d[2]/len : 1.0f};
        std::memcpy(dst.point,mapHit,12);
        if(mapNorm)OrientOutwardNormal(mapNorm,unit,dst.normal,dst.hasNormal);
        else dst.hasNormal=false;
        dst.owner=nullptr;
        dst.hasBox=BodyBoxOfId(mapBody,dst.box) && obstacle::ValidBox(dst.box);
        return mapDist;
    }
    return object;
}
float AircraftObstacleRayEx(const float* a,const float* b,const void* aircraft,const void* intentionalTarget,
                            obstacle::HullHit* out) noexcept {
    obstacle::HullHit local{};
    obstacle::HullHit& dst=out ? *out : local;
    dst=obstacle::HullHit{};
    const bool indexed=bigHullIndex.Ensure();
    const float object=(!indexed || bigHullIndex.AnyHullHit(a,b,aircraft,intentionalTarget))
                           ? ObjectHullRay(a,b,aircraft,intentionalTarget,&dst) : -1.0f;
    if(!bodyOk)return object;
    if(indexed && !bigHullIndex.AnyMovingMapHit(a,b))return object;
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    const float len=vec::Len(d);
    const float unit[3]={len>1e-4f ? d[0]/len : 0.0f,len>1e-4f ? d[1]/len : 0.0f,len>1e-4f ? d[2]/len : 1.0f};
    return obstacle::NearestHull(object,dst,
        [&](float* point,float* normal,std::uint32_t* body) noexcept {
            float raw[3]{};
            const float dist=CastRay(a,b,point,false,nullptr,kMapLayer,raw,body);
            if(dist>=0.0f) {
                bool ok=false;
                OrientOutwardNormal(raw,unit,normal,ok);
            }
            return dist;
        },
        [](std::uint32_t id) noexcept { return BodyKind(id)==mapfloor::Body::moving; },
        [](std::uint32_t id,float* box) noexcept { return BodyBoxOfId(id,box); });
}
float AircraftObstacleRay(const float* a,const float* b,const void* aircraft,const void* intentionalTarget,float* hit) noexcept {
    obstacle::HullHit res{};
    const float dist=AircraftObstacleRayEx(a,b,aircraft,intentionalTarget,&res);
    if(dist>=0.0f && hit)std::memcpy(hit,res.point,12);
    return dist;
}
static bool DescribeBody(const unsigned char* b,std::uint32_t id,HavokBody* out) noexcept {
    constexpr std::size_t kPlace=0x30,kFilter=0x8C;   // hknpBody: its transform's translation, its filter info (0x11B1240)
    if(!b || !out)return false;
    const mapfloor::Body kind=mapfloor::BodyOf(At<std::uint32_t>(b,kBodyFlags));
    if(kind==mapfloor::Body::unknown)return false;
    out->id=id;out->filter=At<std::uint32_t>(b,kFilter);
    std::memcpy(out->at,b+kPlace,sizeof out->at);
    out->kind=kind==mapfloor::Body::fixed ? "fixed" : "moving";
    return true;
}
bool HavokBodyAt(std::uint32_t id,HavokBody* out) noexcept {
    return DescribeBody(FindBody(id),id,out);
}
bool HavokBodyAtSlot(std::uint32_t slot,HavokBody* out) noexcept {
    const auto b=BodySlot(slot);
    if(!b)return false;
    const auto id=At<std::uint32_t>(b,kBodyId);
    return (id&0xFFFFFFu)==slot && DescribeBody(b,id,out);
}
bool HavokBodyAdded(std::uint32_t id) noexcept {
    if(!FindBody(id))return false;
    __try {
        void* const world=At<unsigned char*>(At<unsigned char*>(image,kHavokGlobal),0x68)+0x20;   // read by FindBody
        return reinterpret_cast<int(__fastcall*)(void*,std::uint32_t)>(At<void* const*>(world,0)[0x70/8])(world,id)!=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
std::uint32_t HavokBodyCount() noexcept {
    const HavokGlobalCache hc=HavokNow();
    return hc.world ? At<std::uint32_t>(hc.world,kWorldBodyCount) : 0;
}
static float LayerRayNormal(const float* a,const float* b,std::uint32_t filter,float* hit,std::uint32_t* body,
                            float* normal) noexcept {
    // Same nearest-hit collector as an unfiltered CastRay. Its +0x78
    // is passed verbatim to 0x108260 / 0x11AD2E0 and damage filters.
    return CastRay(a,b,hit,true,nullptr,filter,normal,body);
}
float LayerRay(const float* a,const float* b,std::uint32_t filter,float* hit,std::uint32_t* body) noexcept {
    return LayerRayNormal(a,b,filter,hit,body,nullptr);
}
// The floor along a map ray (map_floor.h): the hits on a triangle's back skipped once the normals are known to be the
// triangles' own. Learned from the player's floor (LearnMapNormals): `own` is kept for the run (it is the engine's, not
// the map's); `facing` is asked again every kRelearnMs (a thin slab or a second body under the floor reads as facing).
// Game thread only (the map's frame, the commands, the marks).
namespace {
mapfloor::Normals mapNormals=mapfloor::Normals::unknown;
ULONGLONG normalsAskedAt=0;
constexpr ULONGLONG kRelearnMs=1000;
constexpr float kStandClear=2.5f;   // m of open air over a floor a unit can stand on
float FloorHit(const float* from,const float* to,float* hit,float* normal) noexcept {
    return CastRay(from,to,hit,false,nullptr,kMapLayer,normal);
}
// The same past the hits on moving bodies (map_floor.h FixedHit): the map ray (layer 22) also meets layer 17, where the
// scene objects' ragdolls, an Earth Eater's parts, a UfoRobo's corpse lie (map_floor.h Body); none of them is ground to
// stand a unit on or to lift a soldier onto (docs/re/map-redesign-re-spawns.md G2).
float GroundHit(const float* from,const float* to,float* hit,float* normal) noexcept {
    return mapfloor::FixedHit(from,to,
        [](const float* a,const float* b,float* p,float* n,std::uint32_t* body){ return CastRay(a,b,p,false,nullptr,kMapLayer,n,body); },
        [](std::uint32_t id) noexcept {return StreamWorldParkedBody(id) ? mapfloor::Body::moving : BodyKind(id);},
        hit,normal);
}
}  // namespace
void LearnMapNormals(const float* standing) noexcept {
    if(mapNormals==mapfloor::Normals::own || !rayOk || !std::isfinite(standing[0]+standing[1]+standing[2]))return;
    const ULONGLONG now=GetTickCount64();
    if(mapNormals==mapfloor::Normals::facing && now-normalsAskedAt<kRelearnMs)return;
    normalsAskedAt=now;
    const float top[3]={standing[0],standing[1]+1.5f,standing[2]},bottom[3]={standing[0],standing[1]-20.0f,standing[2]};
    float h1[3],n1[3];
    if(CastRay(top,bottom,h1,false,nullptr,kMapLayer,n1)<0.0f)return;
    // The same floor from just under it: its own normal still up, a facing one now down.
    const float below[3]={h1[0],h1[1]-0.08f,h1[2]},above[3]={h1[0],h1[1]+0.08f,h1[2]};
    float h2[3],n2[3];
    if(CastRay(below,above,h2,false,nullptr,kMapLayer,n2)<0.0f || std::fabs(h2[1]-h1[1])>0.05f)return;
    const mapfloor::Normals was=mapNormals;
    const mapfloor::Normals learned=mapfloor::Learn(n1,n2);
    if(learned==mapfloor::Normals::unknown)return;
    mapNormals=learned;
    if(mapNormals!=was)
        Log("MAP ray normals: %s (a floor at y=%.1f: from above (%.2f,%.2f,%.2f), from below (%.2f,%.2f,%.2f))%s",
            mapNormals==mapfloor::Normals::own ? "the triangles' own" : "facing the ray",h1[1],n1[0],n1[1],n1[2],n2[0],n2[1],n2[2],
            mapNormals==mapfloor::Normals::own ? ": cave roofs seen from above are skipped" : ": cave roofs cannot be told apart");
}
float MapFloorRay(const float* a,const float* b,float* hit) noexcept {
    return mapfloor::Floor(a,b,mapNormals,&FloorHit,hit);
}
float MapGroundRay(const float* a,const float* b,float* hit) noexcept {
    return mapfloor::Floor(a,b,mapNormals,&GroundHit,hit);
}
bool MapGroundNear(float x,float z,float y,float* h,bool standable) noexcept {
    const float top[3]={x,y+4000.0f,z},bottom[3]={x,y-4000.0f,z};
    // Standable: open air over it (not the ground inside a building's or a rock's collision under its roof).
    auto room=[standable](const float* p){
        if(!standable)return true;
        const float a[3]={p[0],p[1]+0.3f,p[2]},b[3]={p[0],p[1]+kStandClear,p[2]};
        return CastRay(a,b)<0.0f;
    };
    return mapfloor::Near(top,bottom,y,mapNormals,&GroundHit,room,h) && std::isfinite(*h);
}
// Layer 27 (filter 0x1B) collides with layers 15, 16, 17, 18 and 20 alone (the CollisionFilter ctor 0x105510's pair
// table, docs/re/emc-re.md §3): the layers the map objects' creation code puts buildings on and, 17, the ground
// (Preload_Fmex 0x152EA7), not 19 / 26 (docs/re/raycast-re.md §3). With the plain nearest-hit collector: every hit on those layers.
float BuildingRay(const float* a,const float* b,float* hit) noexcept { return CastRay(a,b,hit,true,nullptr,0x1B); }
Sea SeaAt(float x,float z,float* surface) noexcept { return SeaProbe(x,z,surface); }

bool VisitEnemies(const unsigned char* vehicle,EnemyVisitor visit,void* ctx) noexcept {
    return ForEachEnemy(vehicle,[&](const void* object,const float* aim) noexcept { visit(ctx,object,aim); });
}
bool VisitEnemiesInBox(const unsigned char* vehicle,float x0,float z0,float x1,float z1,EnemyVisitor visit,void* ctx) noexcept {
    if(sceneStepOwner) {
        if(auto* const s=SidePoints(At<std::int32_t>(vehicle,kTeam))) {
            if(!s->ok)return false;
            s->VisitBox(vehicle,x0,z0,x1,z1,
                [](const void* object,float* out) noexcept {
                    std::memcpy(out,static_cast<const unsigned char*>(object)+kPosition,12);
                    return true;
                },
                [&](const void* object,const float* aim) noexcept { visit(ctx,object,aim); });
            return true;
        }
    }
    return VisitEnemies(vehicle,visit,ctx);
}

// The enemies of a side copied once per scene step (enemy_points.h): the registry walked once per side per frame,
// not once per gunner seat. The copy is taken at the side's first ask in the step; one that has died since is skipped.
// Keyed by the native scene step (SceneStepNow), not GameFrame: that one moves on only after the first vehicle's input,
// where the gunners run. With the step unreadable: the live walk.
namespace {
StepPoints* PointsThisStep(const unsigned char* vehicle) noexcept {
    auto* const side=SidePoints(At<std::int32_t>(vehicle,kTeam));
    if(!side)return nullptr;
    auto& s=*side;
    if(s.ok && !s.watched) {
        // A heli may have packed the copy before the first gunner batch or jet asks.
        s.EnsurePacked();
        s.watched=true;
        // every enemy's window watched each step, not only the would-be best a seat asks of (damagestats.h)
        for(const enemypoints::Point& p:s.points)WatchTarget(p.object);
    }
    return &s;
}
}  // namespace
bool VisitFlightEnemies(const unsigned char* vehicle,EnemyVisitor visit,void* ctx,const enemypoints::FlightFilter& filter) noexcept {
    const auto* s=PointsThisStep(vehicle);
    if(!s)return VisitEnemies(vehicle,visit,ctx);
    if(!s->ok)return false;
    enemypoints::Flight(s->points,s->blocks,vehicle,filter,[&](const void* obj,const float* aim){visit(ctx,obj,aim);});
    return true;
}
const enemypoints::StepPoints* EnemyPointsThisStep(const unsigned char* vehicle) noexcept {
    auto* s=PointsThisStep(vehicle);
    if(!s || !s->ok)return nullptr;
    s->EnsurePacked();
    return s;
}
bool NearestEnemyThisStep(const unsigned char* vehicle,const float* from,float reach,EnemyUsable usable,void* ctx,
                          const void*& best,float& bestDist) noexcept {
    best=nullptr;bestDist=1e30f;
    auto dist=[](const float* a,const float* b) noexcept { return npc::Dist(a,b); };
    auto ok=[&](const void* object) noexcept { return usable(ctx,object); };
    StepPoints* const s=PointsThisStep(vehicle);
    if(!s) {   // the live walk, Nearest's rule
        return ForEachEnemy(vehicle,[&](const void* object,const float* aim) noexcept {
            const float d=dist(from,aim);
            if(d<=reach && d<bestDist && ok(object)){best=object;bestDist=d;}
        });
    }
    if(!s->ok)return false;
    const enemypoints::Pick p=enemypoints::NearestPacked(s->points,s->blocks,vehicle,from,reach,ok);
    best=p.object;bestDist=p.dist;
    return true;
}

bool VisitLockPoints(EnemyVisitor visit,void* ctx) noexcept {
    const unsigned char* head=nullptr;
    std::uint64_t nodes=0;
    if(!edf::LockList(image,head,nodes))return false;
    auto* const trail=sceneStepOwner ? &lockTrail : nullptr;
    std::uint64_t n=0;
    for(auto node=At<const unsigned char*>(head,0);node!=head && n<nodes;node=At<const unsigned char*>(node,0),++n) {
        if(trail)enemypoints::FetchAhead(*trail,n);
        const auto target=At<const unsigned char*>(node,kNodeTarget);
        const auto object=target && target[0]==0 ? At<const unsigned char*>(target,kTargetObject) : nullptr;
        if(trail)trail->Met(static_cast<std::size_t>(n),{{node,target,object}});
        if(!object || !target[kTargetValid] || object[kDead])continue;
        const float* a=reinterpret_cast<const float*>(target+kTargetAim);
        if(std::isfinite(a[0]) && std::isfinite(a[1]) && std::isfinite(a[2]))visit(ctx,object,a);
    }
    return true;
}

bool VisitEnemiesOf(std::int32_t team,EnemyVisitor visit,void* ctx) noexcept {
    return ForEachEnemyOf(team,nullptr,[&](const void* object,const float* aim) noexcept { visit(ctx,object,aim); });
}
bool VisitEnemiesOfInBox(std::int32_t team,float x0,float z0,float x1,float z1,
                         EnemyVisitor visit,void* ctx,const bool* stop) noexcept {
    if(sceneStepOwner) {
        if(auto* const s=SidePoints(team)) {
            if(!s->ok)return false;
            s->VisitBox(nullptr,x0,z0,x1,z1,
                [](const void* object,float* out) noexcept {
                    std::memcpy(out,static_cast<const unsigned char*>(object)+kPosition,12);
                    return true;
                },
                [&](const void* object,const float* aim) noexcept { visit(ctx,object,aim); },stop);
            return true;
        }
    }
    return ForEachEnemyOf(team,nullptr,[&](const void* object,const float* aim) noexcept { visit(ctx,object,aim); },stop);
}

bool NearLine(const float* from,const float* to,const float* point,float radius) noexcept {
    const float d[3]={to[0]-from[0],to[1]-from[1],to[2]-from[2]};
    const float p[3]={point[0]-from[0],point[1]-from[1],point[2]-from[2]};
    const float dd=d[0]*d[0]+d[1]*d[1]+d[2]*d[2];
    if(dd<1.0f)return false;
    const float t=(p[0]*d[0]+p[1]*d[1]+p[2]*d[2])/dd;
    if(t<0.0f || t>1.0f)return false;
    const float c[3]={p[0]-d[0]*t,p[1]-d[1]*t,p[2]-d[2]*t};
    return c[0]*c[0]+c[1]*c[1]+c[2]*c[2]<radius*radius;
}

bool FriendInLine(const float* from,const float* to,const void* self) noexcept {
    return PlayerInLine(from,to) || JetInLine(from,to,self);
}

bool InstallShotEntry() noexcept { return InstallMedicPermission(); }

bool InstallShotSend() noexcept {
    bool changed=false;
    if(!InstallMedicPermission())return false;   // the shot entry takes the turn ShotSendHook made
    shotSendNext=reinterpret_cast<ShotSendFn>(image+kShotSend);
    const bool ok=RedirectCall(image+kShotSendCall,image+kShotSend,reinterpret_cast<void*>(&ShotSendHook),changed);
    if(!ok && changed)Log("FP shot send call half patched");
    return ok;
}

bool CheckHeliProfile() noexcept {
    __try {
        for(const auto& s:kHeliSignatures)if(!Matches(s.rva,s.bytes,s.size)){Log("HELI profile mismatch at %#zx",s.rva);return false;}
        profileOk=true;medicOn=true;
        Log("HELI medic healing permission=%d (410 local/replayed shots heal friends)",InstallMedicPermission());
        Log("HELI player attitude=%d (mouse pitch separated from forward speed)",InstallPlayerAttitude());
        Log("HELI stores weigh=%d (a stock helicopter's stores and pylons scale its lift and blend in its physics step)",
            InstallHeliWeight());
        // Called helis that left are deleted (HeliReap) with the game's Delete, as jet.cpp deletes its jets.
        deleteOk=Matches(kDelete,scene::kDeleteObjectEntry,sizeof(scene::kDeleteObjectEntry));
        if(!deleteOk)Log("HELI delete: profile mismatch (called helis that leave fly on away instead of being deleted)");
        // Avoidance has its own check: without it the helis still fly, just blind.
        rayOk=Readable(image+kHitVtbl,0x28) && At<const unsigned char*>(image,kHitVtbl)==image+kHitSlot0 &&
              At<const unsigned char*>(image,kHitVtbl+0x20)==image+kHitAdd &&
              Readable(image+kGroundVtbl,0x28) && At<const unsigned char*>(image,kGroundVtbl)==image+kHitSlot0 &&
              At<const unsigned char*>(image,kGroundVtbl+0x10)==image+kHitReset &&
              At<const unsigned char*>(image,kGroundVtbl+0x20)==image+kGroundAdd;
        for(const auto& s:kRaySignatures)rayOk=rayOk && Matches(s.rva,s.bytes,s.size);
        Log("HELI ray=%d (obstacle avoidance %s)",rayOk,rayOk ? "on" : "off: unexpected EDF.dll code");
        bodyOk=rayOk && Readable(image+kWorldVtbl,0xF0) && At<const unsigned char*>(image,kWorldVtbl+16*8)==image+kWorldGetBody;
        for(const auto& s:kBodySignatures)bodyOk=bodyOk && Matches(s.rva,s.bytes,s.size);
        hullPropOk=bodyOk && At<const unsigned char*>(image,kWorldVtbl+0xE8)==image+kWorldGetProp &&
                   Matches(kWorldGetProp,kWorldGetPropHead,sizeof(kWorldGetPropHead));
        Log("MAP ray bodies=%d hullCache=%d%s",bodyOk,hullPropOk,bodyOk ? " (the map view's eye passes moving bodies)" :
            " (unexpected EDF.dll code: the map view's eye stays over every map-layer hit)");
        visitOk=Matches(kVisitFriends,kVisitFriendsSig,sizeof(kVisitFriendsSig));
        Log("HELI friends walk=%d%s",visitOk,visitOk ? "" : " (unexpected EDF.dll code: medic helis aim at nobody)");
        waterOk=true;
        for(const auto& s:kWaterSignatures)waterOk=waterOk && Matches(s.rva,s.bytes,s.size);
        Log("WATER probe=%d%s",waterOk,waterOk ? "" : " (unexpected EDF.dll code: the carrier surfaces anywhere)");
        // The sea rescue: the seat reach is read for the pickup, the board button pressed with RescueAutoBoard.
        reachOk=Readable(image+kReachSlackRva,4) && At<float>(image,kReachSlackRva)==kReachSlack;
        for(std::size_t i=3;i<sizeof(kRescueSignatures)/sizeof(kRescueSignatures[0]);++i)
            reachOk=reachOk && Matches(kRescueSignatures[i].rva,kRescueSignatures[i].bytes,kRescueSignatures[i].size);
        boardOk=reachOk;
        for(std::size_t i=0;i<3;++i)
            boardOk=boardOk && Matches(kRescueSignatures[i].rva,kRescueSignatures[i].bytes,kRescueSignatures[i].size);
        Log("RESCUE seat reach=%d board button=%d (sea rescue %s, auto board %s)",reachOk,boardOk,Cfg().seaRescue ? "on" : "off",
            Cfg().rescueAutoBoard ? (boardOk ? "on" : "off: unexpected EDF.dll code") : "off: the player boards with their own button");
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){profileOk=false;return false;}
}

// A new mission (mission.cpp MissionStart): the last mission's helis are gone, the player's track with them (a
// new map), and the rescue (its heli was the last mission's).
void ResetHelis() noexcept {
    bigHullIndex.Reset();
    for(auto& fc:friendsCache){fc.ok=false;fc.list.n=0;}
    ClearHelicopterWebs();
    for(auto& h:helis)h=Heli{};
    for(auto& a:assists)a=Assist{};
    for(auto& p:pilots)p=Pilot{};
    PublishPilotView({});
    fullLoggedAt=0;
    seaSeen.Clear();
    ResetTrack();
    for(auto& r:rescues)r=Rescue{};
    call=RescueCall{};rescueFrame=0;rescueMadeAt=0;cooldownSaid=false;pads=helipad::Pads{};
    AcquireSRWLockExclusive(&rescueCueLock);rescueCueAt=0;ReleaseSRWLockExclusive(&rescueCueLock);
}
}  // namespace crew
