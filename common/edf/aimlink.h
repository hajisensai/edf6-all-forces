// The link between the two plugins for the turrets' aim (EDF6AutoTurret's lock and auto-aim, EDF6VehicleCrew's HUD):
// each DLL exports plain C functions the other looks up by name at run time, so either one works alone and neither
// links the other. A struct that changes gets a new export name (the V<n> suffix), never a new meaning under an old
// one, so a mismatched pair of DLLs finds nothing and draws nothing rather than reading garbage.
//  - EDF6VehicleCrew exports the camera's view ray (its HUD's view-projection, hud.cpp CameraRay) and its map ray
//    (heli.cpp MapRay: terrain and buildings): EDF6AutoTurret's lock-by-look picks the enemy nearest the screen's
//    centre that the eye can see. Without EDF6VehicleCrew the lock looks along the gun's own barrel and sees through
//    walls.
//  - EDF6AutoTurret exports the local player's turret readout (the lock, its bindings), taken on its game thread;
//    EDF6VehicleCrew copies it into its HUD snapshot once a frame (hud.cpp HudPublish) and draws it.
// All game-thread callers; the functions take their own locks, so any thread may call them.
#pragma once
#include <Windows.h>
#include <cstdint>

namespace edf {
namespace aimlink {
// EDF6VehicleCrew's exports.
using ViewRayFn=bool(__cdecl*)(float* eye,float* dir);                       // false: no camera drawn yet
using MapRayFn=float(__cdecl*)(const float* a,const float* b,float* hit);    // metres a->b to the map, <0: clear
constexpr char kViewRay[]="EDF6VehicleCrew_ViewRayV1";
constexpr char kMapRay[]="EDF6VehicleCrew_MapRayV1";
constexpr wchar_t kCrewDll[]=L"EDF6VehicleCrew.dll";

// EDF6AutoTurret's export: the local player's turret, false with the player at none this moment.
// One player turret aim since 2026-10-25 (the user: "这个自动瞄准是不是多余了一个版本，删掉一个"): EDF6AutoTurret's
// switchable lead-circle mode (预瞄圈: the turret the player's, a circle where to put the gun's line) duplicated the
// stock vehicle HUD's own lead mark (EDF6VehicleCrew hud.cpp StockMarks / roundaim GunSight, docs/re/hud-re.md §7.3) and,
// under the turret camera, the turret following the view; its toggle showed "auto-aim on" and "[key] auto-aim off" on one
// HUD. It is gone: there is the lock (Q / pad X) and auto-aim onto it. The fields it used stay in the V1 / V4 layouts (a
// changed struct would need a new export name; both DLLs ship together): `lead` / `inReach` false, `leadAt` / `boreAt`
// / `range` / `flight` 0.
// Auto-aim off by default since 2026-10-25 (the user: "怎么自动开启自动瞄准了，而且也没啥提示欸……自动瞄准不要开启，开启以后应该有
// 被瞄准敌人的高亮圈之类的"): EDF6AutoTurret's ini AutoAim (0) is the state at the game's start, its AutoAimKey /
// AutoAimButton flip it (`modeKey` / `modeButton` name them, as the old mode key's did). `mode` manual: auto-aim off, the
// player's gun is the player's alone (never turned, no lock, the lock binding not read); autoAim: on.
enum class Mode : std::uint8_t { autoAim=0, leadCircle=1, manual=2 };   // leadCircle: never sent any more
enum class Lock : std::uint8_t { none=0, acquiring=1, locked=2 };
struct TurretReadoutV1 {
    Mode mode;               // autoAim (on) or manual (auto-aim off: no lock, no target)
    Lock lock;               // the player's designated target (the lock key); acquiring: its track not settled yet
    bool target;             // with no lock: the enemy the gun is turned onto (the turret's own pick), else the one a
                             // press of the lock binding would lock now (the HUD's highlight ring): `at`
    bool lead;               // unused (false)
    bool inReach;            // unused (false)
    bool keys;               // the player is on the keyboard and mouse (else a pad): which binding the hint names
    bool ownGun;             // the player's own gun is the plugin's (its lock turns it); false: a tank's driver,
                             // whose lock its gunners fight
    float lockProgress;      // 0..1 while acquiring
    float at[3];             // the target's aim point (the lock box)
    float leadAt[3];         // unused (0)
    float boreAt[3];         // unused (0)
    float range;             // unused (0)
    float flight;            // unused (0)
    std::int32_t modeKey,lockKey,modeButton,lockButton;   // the bindings (virtual-key code, pad button bits; 0 none):
                                                          // mode*: the auto-aim toggle, lock*: the lock
};
using TurretReadoutFn=bool(__cdecl*)(TurretReadoutV1* out);
constexpr char kTurretReadout[]="EDF6AutoTurret_TurretReadoutV1";
constexpr wchar_t kTurretDll[]=L"EDF6AutoTurret.dll";

// V1, the local player's turret seat as EDF6VehicleCrew's Q mark needs it (2026-10-25, the user: "载具上按q……提示对准敌人
// 才能。但是我明明对准了"): one pick in a turret seat. The Q mark's own pick (the screen's centre, NpcMarkCone 8 deg to the
// lock point, no line of sight, "aim at the enemy to mark it" from 8 to 24 deg) said "aim at the enemy" over an enemy the
// lock (LockCone 20 deg, line of sight) had just boxed; in a turret seat the mark takes the lock's rule instead, auto-aim
// on or off. True while this machine's player is at a turret of EDF6AutoTurret's:
//  - `pick` the enemy a lock press would take now (the lock's rule: the first in sight within LockCone and the lock
//    range; nullptr: none in sight) at `pickAt`, kept every frame whether auto-aim is on or not;
//  - `autoAim` on, `keys` the player on the keyboard (else a pad): with both, the keyboard's `lockKey` is the lock's and
//    `target` the locked enemy (nullptr: none); EDF6VehicleCrew's mark then follows the lock instead of acting on that
//    key itself. A pad's lock is its button: the keyboard's Q stays the mark's (with this pick).
// False: no such seat, or the plugin off.
struct TurretLockV1 { std::uint32_t size; const void* target; std::int32_t lockKey; bool autoAim,keys; const void* pick; float pickAt[3]; };
using TurretLockFn=bool(__cdecl*)(TurretLockV1* out);
constexpr char kTurretLock[]="EDF6AutoTurret_TurretLockV1";

// V1, a new mission (EDF6VehicleCrew's MissionStart calls it): the player's auto-aim goes back to the ini's AutoAim (off
// by default) and any lock is let go. Without EDF6VehicleCrew nothing calls it: the state then lasts to the game's end.
using MissionResetFn=void(__cdecl*)();
constexpr char kMissionReset[]="EDF6AutoTurret_MissionResetV1";

// V1, the room's origin moved (origin_shift.h; EDF6VehicleCrew's streamed world calls it, game thread): `off` (3 floats) added to
// every local position EDF6AutoTurret keeps over a frame (its tracks' and its lock's last place, or their speed jumps).
using OriginShiftedFn=void(__cdecl*)(const float* off);
constexpr char kOriginShifted[]="EDF6AutoTurret_OriginShiftedV1";

// V2, who turns the turret of the seat the local player sits in (the user, 2026-10-06: "auto-aim changed, no fighting
// over it any more"). EDF6VehicleCrew's turret camera (turretcam.cpp) turns that turret toward the screen's centre;
// EDF6AutoTurret turns it only onto the player's lock. Each side says what it does, per vehicle and
// seat index, instead of the other guessing it from the turret's input:
//  - CameraTurret (EDF6VehicleCrew): the seat's view is the turret camera's, decoupled (the right stick turns the
//    camera, the turret follows the view), or the player looks out of that seat in first person (the stick is the
//    seat's own turn input; 2026-10-25, the M163 / BMPT first person pulled back to EDF6AutoTurret's own pick). EDF6AutoTurret then steers that gun only onto a lock (no target of its own
//    picking) and never reads the stick as the player dragging the gun.
//  - Steers (EDF6AutoTurret): it wrote that seat's turn input this game frame; the turret camera hands the turret to it
//    for the frame (the view stays the player's).
// Either export missing (an older peer, or the peer absent): each plugin keeps its V1 behaviour (EDF6AutoTurret aims the
// player's gun by itself with the stick as a drag; the camera tells a foreign input from the stick's).
using SeatQueryFn=bool(__cdecl*)(const void* vehicle,unsigned seat);
constexpr char kCameraTurret[]="EDF6VehicleCrew_CameraTurretV2";
constexpr char kSteers[]="EDF6AutoTurret_SteersV2";

// Optional, additive input arbitration. Existing V1/V2 layouts and exports stay unchanged.
// Queries are made on the game thread for the real local player's current seat.
// TurretObserver reserves the axes for overhead observation, its blend, or an active physical optic.
// (EDF6VehicleCrew_SightBindingV1 / EDF6AutoTurret_ModeBindingV1, the optic's Z against the old mode key, went with
// the lead-circle mode, 2026-10-25.)
constexpr char kTurretObserver[]="EDF6VehicleCrew_TurretObserverV1";

// V3, the gun stabilizer (EDF6VehicleCrew src/stab.cpp, 2026-10-06): after a seat's stock aim step EDF6VehicleCrew may
// turn its axes further, to keep the gun on its line in the world while the hull pitches and turns; the step's own turn
// (the input) moves that line. A controller of the gun steers in the stabilizer's frame, or it fights it (the hull's turn
// shows in its error and its want's rate, its input compensates it, the stabilizer compensates it again and takes the
// input for an aim change):
//  - Stabilizer (EDF6VehicleCrew), asked before the seat's aim step of the frame: true when it holds `vehicle`'s seat
//    `seat`; `held` (2 floats, rad, the aim's own senses: yaw, pitch negative up) the axes it holds the gun at this frame
//    with no input: the angle to steer from; `hull` how much of that is the hull's turn since the last step: taken out of
//    the want's change (the target's own motion is what is left) and of the held angle's change (the input's own turn,
//    what a learned turn per input reads). False: `held` the axes as they are, `hull` 0 (steer as ever).
using StabilizerFn=bool(__cdecl*)(const void* vehicle,unsigned seat,float* held,float* hull);
constexpr char kStabilizer[]="EDF6VehicleCrew_StabilizerV3";

// V1, where the allies look first (EDF6VehicleCrew's Proteus, its front shield up; the user, 2026-10-06: "己方 NPC 和自动炮塔
// 会优先攻击"): an enemy within `radius` m of `centre`, or whose own target is `vehicle` (compared, never read through), weighs
// `weight` (0..1) of its distance in a turret's choice of a new target. False: no zone this moment (or no EDF6VehicleCrew).
struct PriorityZoneV1 { float centre[3]; float radius; float weight; const void* vehicle; };
using PriorityZoneFn=bool(__cdecl*)(PriorityZoneV1* out);
constexpr char kPriorityZone[]="EDF6VehicleCrew_PriorityZoneV1";
// The weight of an enemy at `pos` whose target is `target` under zone `z` (1: none).
inline float PriorityWeight(const PriorityZoneV1& z,const float* pos,const void* target) noexcept {
    const float d[3]={pos[0]-z.centre[0],pos[1]-z.centre[1],pos[2]-z.centre[2]};
    const bool in=(target && target==z.vehicle) || d[0]*d[0]+d[1]*d[1]+d[2]*d[2]<=z.radius*z.radius;
    return in && z.weight>0.0f && z.weight<1.0f ? z.weight : 1.0f;
}

// V1, the side's tactical layer (EDF6VehicleCrew src/tactical.h: the fire board, the help calls, the guard / key
// weights; 2026-11-29, the user: "NPC 索敌和战术目标"): EDF6AutoTurret's guns pick in it as the NPCs' guns do.
//  - TeamPull (EDF6VehicleCrew): the metres to take off a gun `shooter`'s (its seat) score for `target` (the enemy's
//    object, compared and its HP read): + for a target the side wants (a help call the others' fire does not cover, an
//    enemy biting a player, a spawner's share), - for one the others' fire already covers. 0: no layer, or no
//    EDF6VehicleCrew. At most tactical_team.h kPullMax (60 m) either way.
//  - TeamStake (EDF6VehicleCrew): `shooter` fires on `target` now (null: on nothing), a claim the others' picks see.
// Either export missing (an older peer): the gun picks alone, as before. Game thread (the object updates).
using TeamPullFn=float(__cdecl*)(const void* shooter,const void* target);
using TeamStakeFn=void(__cdecl*)(const void* shooter,const void* target);
constexpr char kTeamPull[]="EDF6VehicleCrew_TeamPullV1";
constexpr char kTeamStake[]="EDF6VehicleCrew_TeamStakeV1";

// V1, the map view holds the player's keys (EDF6VehicleCrew src/map.cpp MapHoldsKeys): while it is open, and until the key
// that closed it is let go, the keyboard is the map's (Q / E turn it, R / F tilt it, W A S D pan it): EDF6AutoTurret
// reads no key of its own then (its LockKey Q). The pad needs no asking: the hold clears the seat's
// buttons before either plugin reads them. False: not held (or no EDF6VehicleCrew).
using InputHeldFn=bool(__cdecl*)();
constexpr char kInputHeld[]="EDF6VehicleCrew_InputHeldV1";

// V4, one player turret aim for every ground vehicle (2026-10-09, the user: "v键自瞄按了没反应" in a Titan's driver seat,
// "防空车的自瞄好像是单独写的，统一一下代码和操作体验"). EDF6AutoTurret's designate.cpp is the only reader of the player's
// lock bindings (Q / pad X), their lock rule and their lead; EDF6VehicleCrew's turret camera is the only hand
// on a decoupled player turret, the flak's, a tank's driver's and any other ground vehicle's alike:
//  - PlayerAim (EDF6AutoTurret), asked once a game frame by EDF6VehicleCrew for the seat its turret camera serves, of any
//    vehicle class (its own hooks see only the flak and the 403 / 404 tanks): it keeps that seat's bindings and lock up
//    (once a frame, its own hook's frame or this call), publishes TurretReadoutV1 for it (the player's gun its own), and
//    answers `steer` with `point`, the place the round of `gun` meets the locked target (aimmath.h LeadSolve), while the
//    lock is there (PlayerGunRule's camera branch); `mode` autoAim, or manual with auto-aim off (never `steer`); false:
//    no such seat, or the plugin is off.
//  - AimsTurret (EDF6VehicleCrew): it steers `vehicle`'s seat `seat` onto PlayerAim's point (the turret camera serves it,
//    decoupled). EDF6AutoTurret then never writes that seat's turn input itself (the camera is the one hand), and the
//    driver's seat of a gunner tank is the player's own gun (TurretReadoutV1::ownGun).
// Either export missing (an older peer): V2 / V3 behaviour (EDF6AutoTurret steers a camera turret onto the lock itself,
// the tank driver's lock is the gunners' only).
struct PlayerAimV4 { Mode mode; bool steer; float point[3]; };
using PlayerAimFn=bool(__cdecl*)(const void* vehicle,unsigned seat,const void* gun,PlayerAimV4* out);
constexpr char kPlayerAim[]="EDF6AutoTurret_PlayerAimV4";
constexpr char kAimsTurret[]="EDF6VehicleCrew_AimsTurretV4";

// The creeping tank probe (EDF6VehicleCrew creep_probe.h, tests only): true while it wants EDF6AutoTurret's frame of the 403 / 404 tanks
// left out. Never outside a probe run.
using GunnersOffFn=bool(__cdecl*)();
constexpr char kGunnersOff[]="EDF6VehicleCrew_ProbeGunnersOffV1";

// Optional actual fire-control weapon, additive to V4. `source` must be a live mounted weapon and identifies
// the native trigger group to resolve (a tank turret must not follow an independent hull-gun optic).
// true: Crew validated and owns this answer; weapon==nullptr means no usable weapon in that group, never a request
// to fall back to the native source. false / missing export: leave the consumer's original native behavior intact.
// A bounded live selection from the preceding vehicle update remains valid: consumers may run before Crew's update.
struct PayloadAimV1 { std::uint32_t size; const void* weapon; };
using PayloadAimFn=bool(__cdecl*)(const void* vehicle,unsigned seat,const void* source,PayloadAimV1* out);
constexpr char kPayloadAim[]="EDF6VehicleCrew_PayloadAimV1";

// What EDF6AutoTurret does with the player's own gun in a frame (a pure rule: tools/turret_lead_check.cpp checks it):
// `steer` it turns the gun onto its target, `drag` a stick past DragDeadzone is the player aiming by hand (the target
// let go). `cameraTurret` the camera turns the gun (CameraTurret above), `locked` the player's lock is there. It still
// tracks a target either way (the lock, else the enemy nearest the gun's line): the time fuse needs one; only turning the
// gun to it is the rule's.
struct PlayerGun { bool steer; bool drag; };
inline PlayerGun PlayerGunRule(bool cameraTurret,bool locked) noexcept {
    if(!cameraTurret)return PlayerGun{true,true};   // V1: auto-aim at its own pick, the stick drags it off
    return PlayerGun{locked,false};                 // the camera's gun: a lock alone; the stick is the camera's
}

// The other DLL's export `name`, or nullptr while that DLL is not loaded (looked up again at most once a second: the
// plugins load in any order; once found it stays, as plugins are never unloaded).
template<class Fn> Fn Resolve(const wchar_t* dll,const char* name,Fn& cache,ULONGLONG& triedAt) noexcept {
    if(cache)return cache;
    const ULONGLONG now=GetTickCount64();
    if(triedAt && now-triedAt<1000)return nullptr;
    triedAt=now;
    const HMODULE m=GetModuleHandleW(dll);
    if(m)cache=reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m,name)));
    return cache;
}
}  // namespace aimlink
}  // namespace edf
