// heli.cpp: the helicopter pilot, its map rays and sea probe, the enemy registry walk, the sea rescue.
#pragma once
#include <Windows.h>
#include <cstdint>

namespace enemypoints { struct FlightFilter; struct StepPoints; }
namespace crew {
namespace obstacle { struct HullHit; }
enum class SortiePass : std::uint8_t;   // jet.h (sortie_pass.inc)
// The stock helicopter dispatch family, including legacy NPC aircraft.
// Player fixed wings have their own class even on legacy 7201/7202 assets.
bool IsHelicopter(const void* vehicle) noexcept;
// Only vehicles flown by the helicopter controller. A 506-shaped NPC
// aircraft or plugin hull shares seat and weapon layout but not flight.
bool UsesHelicopterPilot(const void* vehicle) noexcept;
struct ObjRef;
// Validate the old identity before reading the current object at its address.
bool LivePilotHelicopter(const ObjRef& ref) noexcept;
// The player's board button pressed for them (the stock button's code: the nearest seat they may take in reach).
void PressBoardButton(unsigned char* human) noexcept;
// ...the same, but the player's own way: a seat an NPC holds is taken too (crew.cpp FindSeatHook bumps the NPC).
void PressBoardButtonBumping(unsigned char* human) noexcept;
// Whether the board button and the seats' riding points can be used (their code checked, CheckHeliProfile).
bool BoardButtonReady() noexcept;
bool BoardButtonBlocked(const unsigned char* human) noexcept;   // the button's gates (+0x128 bit 0, +0x5D0 bit 2, +0x39C)
// Whether `human` rides no vehicle (its vehicle weak_ptr +0x1550 empty or expired).
bool HumanOnFoot(const unsigned char* human) noexcept;
// Seat `seat`'s riding point (world) and the stock reach round it a human must be within to board it (CanRideSeat);
// false when they cannot be read.
bool SeatPoint(const unsigned char* v,unsigned seat,float* at,float* reach) noexcept;
// The player's helicopter on the ground, for the cockpit's takeoff cue: its rotor speed and the rotor speed whose
// lift holds it up (docs/re/aircraft-re.md: hover = g M / (60 L), 0.288 for the stock lift L 70, M 1).
struct HeliCue { float rotor,hover; };
void HeliCueStep(unsigned char* vehicle) noexcept;   // each vehicle's frame
bool PlayerHeliCue(HeliCue* out) noexcept;           // the player's, as of the last frame; false: none on the ground
// The plugin seated an NPC pilot: it flies this heli. False when its table is full of live helis (the heli is
// then left to the stock game: it sits where it is).
bool HeliCrewed(const void* vehicle) noexcept;
// Native Type-1 seat camera: orbit by the current local mouse pilot, preserving native collision.
bool PlayerHeliCamera(const unsigned char* seat,const float* stockEye,const float* stockLook,float* eye,float* look) noexcept;
// Vehicle first person (firstperson.cpp Ride, camera thread): the same pilot's cockpit eye frame (rows left, up, ahead,
// the eye) turned onto the mouse view, the eye kept. False: not that pilot's seat 0 (the cockpit's own frame then).
bool PlayerHeliFirstPersonFrame(const void* vehicle,unsigned seat,float* frame) noexcept;
void HeliFrame(unsigned char* vehicle) noexcept;   // after the stock input, NPC-crewed helicopters only
// Checks only (no patch): the flight's own code, and which of avoidance, the water probe, the rescue's seat
// reach and board button and the delete of called helis can be used. False: no heli is flown.
bool CheckHeliProfile() noexcept;
int HullIndexNote(char*,std::size_t) noexcept;
// The shot entry 0x696FD0's hook (every round of every weapon class tells FirstPersonShot after it), by its own prologue
// check, not the heli profile: the first person installs it. The medic work in it waits for CheckHeliProfile.
bool InstallShotEntry() noexcept;
// The local fire's send of its shot rows (the call 0x690D3B to 0x694910) redirected, with the shot entry: the first
// person turns a round's rows before they are sent (full-mode weapons), so the remote machines draw the turned round.
// False: the call is not as read; the first person then turns no round (FirstPersonAimShot), on any machine.
bool InstallShotSend() noexcept;
bool InstallDoorGuns() noexcept;   // after CheckHeliProfile: the 410's door guns (their weapon-user hook)
// Shared with jet.cpp: map ray (metres a->b to terrain/buildings, -1 with none; `hit` gets the point).
float MapRay(const float* a,const float* b,float* hit) noexcept;
float MapRayBody(const float* a,const float* b,float* hit,float* normal,std::uint32_t* body) noexcept;
// Whether map rays can distinguish an unobstructed line from an unavailable native query.
// Game thread: checked EDF.dll ray profile and a live physics world.
bool MapRayReady() noexcept;
// map.cpp's eye: the same ray past the hits on moving bodies (map_floor.h Fixed: the scene objects' ragdolls on the map
// layers, an Earth Eater's parts over the field), so only the fixed world (terrain, buildings, cave rock) is found.
float MapFixedRay(const float* a,const float* b,float* hit) noexcept;
// The same with the hit's normal (collector +0x40: either side, docs/re/raycast-re.md §2.2): the blast's reflections
// (blast_propagation.cpp).
float MapFixedRayBody(const float* a,const float* b,float* hit,std::uint32_t* body) noexcept;
float MapFixedRayNormal(const float* a,const float* b,float* hit,float* normal) noexcept;
// The map's ground in caves and indoors (map_floor.h): the first floor along a->b (a cave roof seen from above skipped;
// metres, -1 with none), and of the floors over / under (x, z) the height nearest `y` (`standable`: only those with
// room to stand over them). LearnMapNormals(a point the player stands on) settles which side a hit's normal faces (map.cpp
// calls it while the map is open). MapGroundNear and MapGroundRay (MapFloorRay's floor past the moving bodies: map_floor.h
// FixedHit) do not take a ragdoll or another moving body on the map layers for ground (ground_snap.h).
float MapFloorRay(const float* a,const float* b,float* hit) noexcept;
float MapGroundRay(const float* a,const float* b,float* hit) noexcept;
// Static surface for a ground scorch, within a blast-local vertical band. Game thread, at most two native rays.
bool ScorchGroundAt(float x,float topY,float z,float bottomY,float* hitY) noexcept;
bool MapGroundNear(float x,float z,float y,float* h,bool standable=false) noexcept;
void LearnMapNormals(const float* standing) noexcept;
// emc.cpp: the same against the map's fixed layers alone (layer 27: 15-18 and 20; no units), metres to the nearest or -1. The
// ground is one of them: every map's (Preload_Fmex 0x152EA7) and the streamed blocks' bodies are on 17.
float BuildingRay(const float* a,const float* b,float* hit) noexcept;
// hitpredict.cpp: the nearest object body along a->b (the bullets' object layer 11), metres or -1; `body` its id.
float ObjectRay(const float* a,const float* b,float* hit,std::uint32_t* body) noexcept;
float AircraftObstacleRay(const float* a,const float* b,const void* aircraft,const void* intentionalTarget,float* hit) noexcept;
float AircraftObstacleRayEx(const float* a,const float* b,const void* aircraft,const void* intentionalTarget,
                            obstacle::HullHit* out) noexcept;
// Variant when the caller already cast a kMapLayer ray along the exact same segment a->b.
float AircraftObstacleRayExWithMap(const float* a,const float* b,const void* aircraft,const void* intentionalTarget,
                                   float mapDist,const float* mapHit,const float* mapNorm,std::uint32_t mapBody,
                                   obstacle::HullHit* out) noexcept;
// One Havok body of the physics world as it stands (the probes' reports): its filter info (the layer its low five bits), its
// place, "fixed" / "moving". False: no live body of that id, or the world is not as read.
struct HavokBody { std::uint32_t id=0,filter=0; float at[3]{}; const char* kind="none"; };
// Exact native id, including the generation. A stale id is never rebound.
bool HavokBodyAt(std::uint32_t id,HavokBody* out) noexcept;
// For enumeration only: supply a slot below HavokBodyCount(), then use
// out->id for all lookups. Never pass a ray hit or a stored id as a slot.
bool HavokBodyAtSlot(std::uint32_t slot,HavokBody* out) noexcept;
// Whether the world has let that body in (its interface's slot 0x70, as map_spawn.h BodyAdded): one made and not let in stops no ray.
bool HavokBodyAdded(std::uint32_t id) noexcept;
// How many body slots that world has, 0 if unavailable. Full ids may be larger.
std::uint32_t HavokBodyCount() noexcept;
// gravity.cpp: the same on another collision layer's filter (`filter`: the layer number, docs/re/raycast-re.md §3; layer 15 meets
// the ragdolls, vehicles, containers and debris, docs/re/gravity-re.md §4), metres or -1; `body` its id.
float LayerRay(const float* a,const float* b,std::uint32_t filter,float* hit,std::uint32_t* body) noexcept;
// Whether there is water at (x, z) (docs/re/water-re.md): the game's own water areas; `surface` gets the
// highest surface there. unknown: the probe is off (EDF.dll differs) or the map's areas are not there.
enum class Sea { unknown, land, water };
Sea SeaAt(float x,float z,float* surface) noexcept;
// Every enemy lock point of `vehicle`'s side.
using EnemyVisitor=void(*)(void* ctx,const void* object,const float* aim);
bool VisitFlightEnemies(const unsigned char* vehicle,EnemyVisitor visit,void* ctx,const enemypoints::FlightFilter& filter) noexcept;
bool VisitEnemies(const unsigned char* vehicle,EnemyVisitor visit,void* ctx) noexcept;
// Spatial-grid local query over the step's enemy points whose root-to-aim segment can overlap [x0, x1] x [z0, z1].
bool VisitEnemiesInBox(const unsigned char* vehicle,float x0,float z0,float x1,float z1,EnemyVisitor visit,void* ctx) noexcept;
bool VisitEnemiesOf(std::int32_t team,EnemyVisitor visit,void* ctx) noexcept;   // the enemies of a side
bool VisitEnemiesOfInBox(std::int32_t team,float x0,float z0,float x1,float z1,
                         EnemyVisitor visit,void* ctx,const bool* stop=nullptr) noexcept;
// The enemy of `vehicle`'s side nearest `from` (npc::Dist to its lock point) within `reach` that `usable(ctx, object)`
// accepts, from the side's copy of this frame (enemy_points.h Nearest; every gunner seat of every vehicle asks it each
// frame): what VisitEnemies with that nearest-within-reach visitor picks. best null: none.
using EnemyUsable=bool(*)(void* ctx,const void* object);
const enemypoints::StepPoints* EnemyPointsThisStep(const unsigned char* vehicle) noexcept;
bool NearestEnemyThisStep(const unsigned char* vehicle,const float* from,float reach,EnemyUsable usable,void* ctx,
                          const void*& best,float& bestDist) noexcept;
bool VisitLockPoints(EnemyVisitor visit,void* ctx) noexcept;   // every valid lock point, whatever its side (impact.cpp)
// Whether `point` is within `radius` of the segment from->to (between its ends).
bool NearLine(const float* from,const float* to,const float* point,float radius) noexcept;
// Whether a burst from->to would pass by the player (as the helis' guns check) or a jet the plugin flies
// other than `self` (JetInLine). Other friends are hit as the stock game hits them.
bool FriendInLine(const float* from,const float* to,const void* self) noexcept;
// Deletes the called helis that have left; call from another object's update.
void HeliReap(const void* self) noexcept;
// A heli the Air Raider called: `guard` holds over `post` and fights round it, else it follows the player;
// its weapons are not refilled, and out of ammo, after `fuelSec` or badly damaged it flies off away from the
// player and is deleted far from them.
void HeliCalled(unsigned char* vehicle,bool guard,const float* post,DWORD fuelSec) noexcept;
// A called heli's sortie (after HeliCalled; docs/plans/plan-2026-10-25-strikes.md §1.2): one pass of `pass` at `mark` from where it
// is (the strafing pass along its heading, the circle round it), then it
// leaves as a called heli does.
void HeliSortie(unsigned char* vehicle,SortiePass pass,const float* mark) noexcept;
// A called heli's fuel (game thread): seconds until it flies off (0: leaving); false with no limit.
bool HeliFuel(const void* vehicle,float* sec) noexcept;
// A called heli that has left and is far enough out to go (its reap is set). HeliReap deletes such a heli only with
// no real soldier aboard; a support deployment's (real crew) is retired by its owner, the dispatcher.
bool HeliLeft(const void* vehicle) noexcept;
// transport.cpp: a transport helicopter carrying a squad. A ferry to `at` (held HeliHeight over it; `land`: down on it and
// staying down), fighting nothing and following nobody meanwhile; nullptr ends it (its post / follow as before). Whether it
// stood on the ground last frame. Sent off now (StartLeave; deleted out there, its crew by support_dispatch.cpp Retire).
// `hover` > 0: held that many m over `at` instead of HeliHeight (a rope descent's hover: transport_logic.h kRopeHeight).
bool HeliFerry(const void* vehicle,const float* at,bool land,float hover=0.0f) noexcept;
bool HeliGrounded(const void* vehicle) noexcept;
// The top speed (m/s) an NPC flies this helicopter at (its stock top or the ini's HeliSpeed), 0: not one the plugin flies.
float HeliTopSpeed(const void* vehicle) noexcept;
// A squad's transport now: no leaving for fuel or ammo (only badly damaged, or on WITHDRAW).
bool HeliKeep(const void* vehicle) noexcept;
bool HeliStartLeaving(const void* vehicle) noexcept;
// Where a vehicle weapon's barrel is and points (the mean of its muzzles' frames).
bool GunBarrel(const unsigned char* v,const unsigned char* weapon,float* pos,float* dir) noexcept;
// Sea rescue: once a game frame from the frame's common step (crew.cpp FrameTick), whether or not any heli
// is out.
void RescueTick() noexcept;
// The rescue banner (draw thread): what became of this machine's rescue (asked for, coming, failed and why), a moment
// after it changed; `bad`: it brought no heli.
struct RescueCue { wchar_t text[128]; bool bad; };
bool PlayerRescueCue(RescueCue* out) noexcept;
}  // namespace crew

namespace crew {
void ResetHelis() noexcept;       // heli.cpp (and the player track, the rescue)
}  // namespace crew
