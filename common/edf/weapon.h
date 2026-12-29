// A vehicle weapon as both plugins read it (common/weapon.cpp): its round's parameters, its muzzles, the world gravity
// its rounds fall by and the mod's marks. All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46
// (autoturret/docs/re-notes.md "Weapon", "Muzzles", "Gravity and the ballistic solve").
#pragma once
#include "edf/layout.h"

namespace edf {
// Weapon fields filled from its SGO (0x68D4A0): LockonTargetType (the mod's mark), FireAccuracy (the cone's half angle
// in radians: fire 0x691B02 hands weapon+0xE14 x it to 0x4E820, which draws the polar angle uniform in [0, it]),
// AmmoSpeed (m/frame), AmmoAlive (frames), AmmoGravityFactor.
constexpr std::size_t kWeaponMark=0x6B4,kWeaponAccuracy=0x378,kWeaponAccuracyScale=0xE14;
constexpr std::size_t kWeaponAmmoSpeed=0x894,kWeaponAmmoAlive=0x898,kWeaponAmmoGravity=0x8E0;
// AmmoOwnerMove (float, filled at 0x68C59A) and the shooter's velocity (m/s, hkVector4: the holder update 0x633DD0
// copies it in each frame, 0x633E50). 0x691FA0 hands a round velocity x AmmoOwnerMove / 60 (m/frame) on top of its
// direction x AmmoSpeed (docs/re/stores-re.md, autoturret/docs/re-notes.md "Rounds in flight").
constexpr std::size_t kWeaponAmmoOwnerMove=0x24C,kWeaponOwnerVel=0x190;
// The mod's marks in LockonTargetType (tools/build.py MARK_*, tools/make_*.py): the only stock reader of the field is
// the lock query (0x696792), which a range-0, type-0 gun never makes, so a mark changes nothing in the stock game.
// kMarkAir: an anti-air gun (EDF6AutoTurret: air targets first, fused rounds). kMarkGround: a ground-attack gun (ground
// targets first, the low arc). kMarkLofted: a ground-attack launcher lobbing its rounds (the TOS-1: the high arc,
// and EDF6VehicleCrew shows its rider where they land). kMarkKatyusha: the Katyusha's launcher, lofted the same, and
// behind the truck's cab: no arc under the floor over the cab (common/edf/katyusha_cab.h CabFloor, measured on its
// model, test site #36). The floor is the Katyusha's alone (the TOS-1's rack has no cab before it: 2026-11-09 review,
// under the floor its whole forward sector went out of reach), so it rides its own mark, not the lofted one.
constexpr std::int32_t kMarkAir=7301,kMarkGround=7302,kMarkLofted=7303,kMarkKatyusha=7304;
// What a mark means to an aim, one table for both plugins (2026-10-09, the user: "防空车的自瞄…统一一下"): the flak's
// target choice and the tanks' are the same code, only these numbers differ. `prefer`: the targets it takes first (an
// anti-air gun the air ones, a ground-attack gun the ground ones); `lofted`: its rounds take the high arc. Unmarked guns:
// no preference, the low arc. `cab`: the Katyusha's cab floor bounds its arcs from below (kMarkKatyusha only).
enum class Prefer : std::uint8_t { any, air, ground };
struct GunRole { std::int32_t mark; Prefer prefer; bool lofted; bool cab; };
constexpr GunRole kGunRoles[]={{kMarkAir,Prefer::air,false,false},{kMarkGround,Prefer::ground,false,false},
                               {kMarkLofted,Prefer::ground,true,false},{kMarkKatyusha,Prefer::ground,true,true}};
constexpr GunRole RoleOf(std::int32_t mark) noexcept {
    for(const GunRole& r:kGunRoles)if(r.mark==mark)return r;
    return GunRole{0,Prefer::any,false,false};
}
// A lofted launcher's mark (kMarkLofted or kMarkKatyusha): every reader that asks "is this a lofted launcher" asks this.
constexpr bool Lofted(std::int32_t mark) noexcept { return RoleOf(mark).lofted; }

// Weapon muzzles: array at +0x1D0, count at +0x1E0, stride 0xF0. Muzzle +0 is its bone (world rows
// right/up/forward/position at +0xB0..+0xEF, updated every frame), +0x10 its local 4x4 matrix,
// +0xE0 how fire orients it (0x696B70): mode 0 takes the weapon's own world rows (weapon+0x150,
// copied from its aim bone each frame by 0x633DD0), mode 1 the local matrix times the bone.
// The round leaves along row 2 (+0x70 of the built matrix, 0x69168B).
constexpr std::size_t kMuzzles=0x1D0,kMuzzleCount=0x1E0,kMuzzleStride=0xF0,kMuzzleLocal=0x10,kBoneRows=0xB0;
constexpr std::size_t kMuzzleMode=0xE0,kWeaponMatrix=0x150;
constexpr std::int32_t kModeWeaponRows=0;
// The muzzle entry `index` of `weapon` (null when it has none that many, or they cannot be read).
const unsigned char* MuzzleAt(const unsigned char* weapon,std::uint64_t index) noexcept;
// A muzzle's world matrix (rows right, up, forward, position) as 0x6969A0 builds it: its local matrix (+0x10) times
// its bone's pose. `bone` is where that pose comes from: null its bone record's world rows (+0 -> +0xB0: the pose the
// weapon's own update last wrote, what a shot leaves from), else a 4x4 row matrix of the caller's (a draw's pose array
// entry for that bone: the gun where that draw puts it, firstperson.cpp LaserMuzzle). Under the caller's __try.
bool MuzzleWorld(const unsigned char* muzzle,const float* bone,float* out) noexcept;
// One muzzle's world position and direction as 0x6969A0 builds them for a shot: the position is row 3 of MuzzleWorld,
// the direction row 2 of the matrix its mode picks (mode 0: the weapon's own rows). `bone` as MuzzleWorld's. Under the
// caller's __try.
bool MuzzleFrame(const unsigned char* weapon,const unsigned char* muzzle,float* pos,float* dir,const float* bone=nullptr) noexcept;
// The mean of a weapon's first `most` muzzles (a launcher's tubes, the Titan's two side-cannon barrels): position
// and unit direction. False when it has none or more than `most`, or one cannot be read. Under the caller's __try.
bool MeanMuzzle(const unsigned char* weapon,std::uint64_t most,float* pos,float* dir) noexcept;

// The world gravity vector (m/s^2): *(image+0x20B2958)+0x68 is the physics world; its object at +0x20 returns it from
// virtual slot 0, as the game's vehicle aim (0x622706) and every round's spawn (0x231E7B) read it. False when it
// cannot be read. Under the caller's __try.
bool WorldGravity(const unsigned char* image,float* g) noexcept;

// The launch elevation (rad, up positive) and the flight time (frames) for a round leaving at `speed` m/frame and
// falling `drop` m/frame^2 (AmmoGravityFactor x gravity / 3600 along the launcher's down) to hit a point `x` across
// and `y` up, on the high arc or the low one; false out of reach. The game steps a round's velocity by the frame's
// drop before moving it (0x233DC4: v += g/60, then p += v/60), so by frame n it has fallen drop*n(n+1)/2, drop*n/2
// below the parabola: the parabola's root is aimed that much over the point, three passes (pylib/ballistics.py arc;
// tools/selftest.py lofted_arc_solver: the miss is under 5 cm against the per-frame step). No drop, or a point
// straight over the muzzle: the straight line to it.
bool BallisticArc(double x,double y,double speed,double drop,bool high,float& elevation,float& frames) noexcept;

// A lofted launcher's laying (EDF6VehicleCrew launcher.cpp LoftWant and turretcam.cpp, the normal view and the high
// one; the user, 2026-11-21: 「重型导弹这种开启俯瞰视角应该高抛弹道」): the elevation (rad, up) that drops its round on a
// point `x` across and `y` up. The high arc while it is within the launcher's stops [`lowest`, `highest`] and the round
// still flies when it comes down there (frames <= `alive`: a round whose life ends in the air vanishes without
// bursting, docs/re/carrier-laser-re.md), else the low arc while the round lives to land (the stops are the caller's to
// clamp it to), else (out of reach, or past the round's life) LoftFarthest's elevation. Which of the three it is.
enum class LoftArc : unsigned char { high, low, farthest };
LoftArc LoftElevation(double x,double y,double speed,double drop,std::int32_t alive,float lowest,float highest,
                      float& elevation) noexcept;
// The elevation (rad) that throws farthest over level ground within the round's life: 45 deg while that round's flight
// (the per-frame step: 2 v sin e / drop - 1 frames back down to the muzzle's height) is within `alive` frames, else the
// steepest whose flight is. `reach`: its range, m (null: not wanted). 0 with no speed, no drop or no life.
float LoftFarthest(double speed,double drop,std::int32_t alive,float* reach) noexcept;
// How far across level ground a round leaving at `elevation` comes back down to the muzzle's height (the same step);
// 0 when it never rises. Its flight is the caller's to keep within the life (LoftFarthest).
float LevelRange(double speed,double drop,float elevation) noexcept;
}  // namespace edf
