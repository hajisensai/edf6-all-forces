// Voxel buildings at run time (docs/plan-2026-12-22-voxel-buildings.md §2): who is damaged, what runs on which thread in
// which frame, what is shown when. Implementation: voxel_runtime.cpp (the hooks' side), voxel_yard.cpp (the damaged buildings'
// frame), voxel_work.cpp (the worker's step), voxel_world.cpp (the game behind the yard's seams), voxel_schedule.cpp (the pure
// part below the line). Game thread only unless said otherwise. ini VoxelBuildings (default 1), the host's for the whole room.
//
// An untouched building costs nothing but its place in a list: no tick, no cells; the hooks below return on one lookup.
//
// A damaged building, frame by frame:
//   F      OnBlast / OnStructureDamage (inside the game's update): the hit queued. The first hit of a building asks for its
//          source and its stock model (voxel_render.h StockModelOf); the stock building stands meanwhile, whole, and collides.
//   F      Tick (TickPhase::kAfterHudPublish, after both physics steps): the frame's hits on a building made one or more
//          Carves (host). The building's Job goes to the worker if it has none out.
//   worker Work (voxel_work.h): Apply, Solve, Extract, Drop, Boxes, Port::MakeShape, PlanSurface, in the events' order, on the
//          building's own grids. Out: a Result.
//   F+1..  Tick: the Result taken in, its events numbered and sent (host). RunBuilds (render thread): its surfaces built, beside
//          the ones that are shown.
//   F+k    Tick: a Result whose surfaces are built is committed: Collider::Commit (or Take), the fallen bodies begun,
//          Surface::Flip through PublishDraws. One call, between two physics steps.
//   every  Tick, first: Collider::Step of each building (what Take left to do after the physics step), Falling::Step of each
//          block, and Falling::Harden of each that lies soft, with the people and vehicles near it.
// So the collision and the picture change in the same game frame; the picture is on screen as late as the game's own
// pipeline is behind (up to three rendered frames). kMostApartFrames is the promise the acceptance measures.
// However long a surface takes, the building stands and is drawn as it was till then: one version of it, to the eye and to the
// hand. Its Job line stands meanwhile, hits are kept and go out together, so a slow graphics card gets fewer builds, not more. Only a
// build that failed is one: the building's surfaces are made anew.
#pragma once
#include "voxel_motion.h"
#include "voxel_net.h"
#include "voxel_origin.h"
#include "voxel_render.h"
#include "voxel_source.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace crew::plugin_net { struct Channel; }

namespace crew::voxel {

constexpr int kMostApartFrames=3;               // rendered frames between the collision's change and the picture's
constexpr std::size_t kMostTaken=32;            // damaged buildings in memory with bodies and buffers
constexpr float kBuildBudgetMs=1.0f;            // of the surfaces built before a frame's passes (voxel_render.h RunBuilds)
constexpr double kTickBudgetMs=1.0;             // Tick, the game's thread, a frame (docs/plan-2026-12-22-voxel-buildings.md); not the first bodies
constexpr double kTickStopMs=0.6;               // from its start: nothing more is begun that cannot be cut short. At least one exchange
constexpr double kSoundUntilMs=0.6;             // nor more asked for the ground round what was hit; at least so many points of it:
constexpr int kSoundBatch=8;
constexpr double kSlowMs=2.0;                   // a tick that long says where it went (`VOXEL slow`), so often:
constexpr double kSlowCpuMs=0.8;                // or that much of the processor, short of the budget: what comes near it is known before it is past it
constexpr int kSlowRows=40;
constexpr double kTakeBudgetMs=3.0;             // of a building's first bodies a frame (voxel_collision.h Fill); at least one

bool InstallVoxelBuildings() noexcept;          // IP::kFeatures; false: every building stays the stock's
void VoxelBuildingsTick() noexcept;             // TP::kAfterHudPublish, after StreamWorldPropsTick
void ResetVoxelBuildings() noexcept;            // RP::kMissionState
void VoxelMapLoading(const wchar_t* map) noexcept;      // the thread that loads one, before any of its Preloads
void VoxelBuildingsWorldOver() noexcept;        // the game is about to take down its physics worlds (step_objects_hook.cpp): our bodies and the
                                                // buildings held go while there is a world to take them out of
void VoxelBuildingsSceneOver() noexcept;        // the mission's scene over: surfaces retired, bodies dropped, before the map is freed
plugin_net::Channel VoxelNetChannel() noexcept;

// ---- What hits a building ----
// The area damage's head (terrain_destruct.cpp OnArea, 0x542860), with its damage info: any building whose box is in reach, not
// only one the stock would have damaged. The same burst told twice in a frame is one. Which hits break a building, and the way of each
// from here to the hole: voxel_hits.h. Any thread.
void OnBlast(const unsigned char* damageInfo) noexcept;
// Before a plume's heat goes off as such a blast (plume_heat.cpp): it is no explosion. What it melts at `point` goes by its damage, as a
// round's does, and nothing around it. Offline and on the host only, as the plume's melt itself.
void OnMelt(const float point[3],float damage) noexcept;
// Structure slot 13 (0x142E70), at its head: true when the building is a voxel one, or becomes one now: the stock then does
// nothing of its own with the hit (no durability, no part released, no CrashModel). A round's hit is taken here,
// a blast's is OnBlast's.
bool OnStructureDamage(unsigned char* object,unsigned char* damageInfo) noexcept;
// Till a building is taken over, what the stock was not told of is kept, and it is told if the building is refused after all.
// Structure slot 15 (0x125A30, the forced destruction: a script's, a linked building's), at its head: true when the building is broken
// by voxels already, or about to be. All of it loses its hold then and comes down in blocks; the object says destroyed from when ours
// stand there alone. Should ours never come to that, the stock's own collapse plays after all.
bool OnDemolished(unsigned char* object) noexcept;
// The ground dug away somewhere in the box (local m); the host then looks which buildings lost theirs, a guest waits for the
// events. Any thread.
void OnGroundChanged(float lowX,float lowZ,float highX,float highZ) noexcept;

// ---- Where the buildings are ----
struct Placement {
    BuildingKey building=0;
    std::uint32_t record=0;                     // this machine's
    void* object=nullptr;                       // the Structure
    const void* renderObject=nullptr;
    Pose pose{};
    bool frail=false;                           // of a class that takes any hit (voxel_hits.h FrailClass)
    std::shared_ptr<const Origin> origin;       // what it is made of
};
// A placement is streamed in / out (streamworld_props.cpp), or one of the map's own is there (voxel_city.cpp). In: one with a kept
// state is neither drawn nor met from this very call on, till ours are both (voxel_yard.h kMostVeiled). Out: its grids kept as bytes (Encode),
// bodies and buffers dropped; blocks still moving are put to rest where they would land. Before its object is deleted.
void BuildingIn(const Placement& placement) noexcept;
// `again`: its object goes to be made again right away at the same place (the room's origin moved). What stands of ours stands on and what falls
// falls on; BuildingIn with the new object, or a BuildingOut that says it is not to be, ends that.
void BuildingOut(BuildingKey building,bool again=false) noexcept;
// Whether what hits this object is the voxels' to answer, now or once the room has agreed: nothing else takes it apart meanwhile.
bool VoxelHolds(const void* object) noexcept;
// Whether the building has a kept state (the far group then shows its members one by one: streamworld-props.md §8.3).
bool VoxelMarked(BuildingKey building) noexcept;
std::uint64_t VoxelMarks() noexcept;            // another number whenever which are marked is another
// Whether one with his feet there (local to the room's origin) is walled in by what still stands of it, laid out here or not: the
// occupancy of a building broken by voxels, asked before its object comes up (streamworld_props.cpp RoomFor).
// none: nothing of the building is broken, or what is left of it is not known here: it is the stock's whole one that counts. asked: the worker is
// at it, a few ticks; the building must not come up on anybody till then, and nobody be moved for it.
enum class Room : std::uint8_t { none,open,shut,asked };
// Who asks: half his width and his height, m. Rounded up to a size there is one answer for (GirthOf); a man's: `{}`.
struct Girth { float half=0.3f,tall=1.7f; };
Girth GirthOf(float half,float tall) noexcept;
Room VoxelRoom(BuildingKey building,const float feet[3],const Girth& who) noexcept;
bool VoxelWayOut(BuildingKey building,const float feet[3],const Girth& who,float radius,float at[3]) noexcept;        // the probe's: Yard::WayOutOf, by blasts of this radius
// Whether anything of it stands or lies here by voxels: the stock's object says nothing about it then (its flag, its hp, its parts).
bool VoxelStands(BuildingKey building) noexcept;
// The room's origin moved by `offset` (origin_shift.h): the poses kept here, the draw table. Havok's bodies are moved by
// shiftWorld itself. Grids are in the building's frame and do not change.
void VoxelShift(const float offset[3]) noexcept;

// ---- For the probe and the acceptance (tests/autopilot/voxel_run.py) ----
struct Totals {
    std::uint32_t taken=0,moving=0,lying=0,kept=0;
    std::uint64_t cpuBytes=0,gpuBytes=0;
    double tickMs=0,workerMs=0;                 // the worst since the last call
    // The same of the ticks in which no building's first bodies were made (kTickBudgetMs), and of those in which some were (kTakeBudgetMs):
    // by the clock, and the time this thread had a processor in it. The clock runs on while another program has the core.
    double plainMs=0,plainCpuMs=0,takeMs=0,takeCpuMs=0;
    float gpuMs=0;                              // the surfaces'
    float sootMs=-1;                            // the soot's of a whole view, the worst since the last call (-1: none was drawn)
    double decideMs=0;                          // what the damaged buildings have to say themselves (Yard::Decide), all of them in one tick, of the processor
    double commitMs=0;                          // the longest single exchange of a building's shapes and picture, never split
    std::uint32_t failedSurfaces=0;             // builds that failed: made anew
    std::uint32_t mostWaited=0;                 // game frames a Result waited for its surfaces
    std::uint32_t alone=0;                      // of `taken`: the stock's bodies are gone, ours stand by themselves
};
Totals VoxelTotals() noexcept;
// Any thread: how many of the runtime's own threads are at work (the yard's worker, the makers of a city's shapes); their ids.
int VoxelWorking(unsigned long* threads,int most) noexcept;
// What became of every hit since the mission began: `VOXEL heard`'s line.
void VoxelHeard(char* out,int size) noexcept;
// The grids' answer to a segment (building frame, m): the first solid cell, its distance; compared with Havok's ray and the
// depth buffer by the probe. False: nothing solid on it.
bool VoxelRay(BuildingKey building,const float from[3],const float to[3],float* distance) noexcept;
// The same segment: whether where it ends is a break (Yard::Torn), by the grid alone, neither by what is drawn nor by what Havok has.
bool VoxelTorn(BuildingKey building,const float from[3],const float to[3]) noexcept;
bool VoxelFallenTorn(std::uint32_t body,const float from[3],const float to[3]) noexcept;     // of a block that fell: the segment in the world
// The processor's time that what we hang into the picture took since the last call, ms, on all threads: our draws, the surfaces built, the
// frame's end (voxel_render.h DrawCpuMs). Once a frame: that frame's. Any thread.
double VoxelDrawMs() noexcept;
double VoxelDrawWallMs() noexcept;              // the same by the clock (DrawWallMs)
// The soot of the blasts drawn or not (voxel_mark.h): the same place with it and without it, and nothing else that differs.
void VoxelSootShown(bool on) noexcept;
// Whether a body of the game's Havok world is a block that fell, at any time of its life (Port::Fallen). A hardened one is on the
// walls' layer and has its building's owner: no filter word tells it from the part that stands.
bool VoxelFallen(std::uint32_t body) noexcept;
// All that a live game shows for the first time, asked piece by piece (voxel_selfcheck.h), before the first hit: once a tick after the
// physics step, till it says true. The probe's alone: nothing in play calls it.
bool VoxelSelfCheck(BuildingKey first) noexcept;

// ---------------------------------------------------------------------------------------------------------------------
// The pure part (voxel_schedule.cpp, tests/voxel_schedule_test.cpp).

constexpr int kCrushDelayFrames=24;             // the dust and the creak before a support gives way

// The hits of a frame on one building made into as few events as keep their shape: rounds in the same cell add up, blasts
// within a cell of each other become the larger, at most kMostCarves a building and frame (the rest next frame).
constexpr std::size_t kMostCarves=8;
void Coalesce(std::vector<Carve>& hits,std::vector<Carve>* now);
// A hit put behind those that wait for the building's shapes to be made, or for the room there is in a message. None is ever left out: once
// kThickHits wait those that Coalesce would join are joined (rounds of a cell, blasts at one place), so that no more wait than there are places.
constexpr std::size_t kThickHits=4096;
void Await(std::vector<Carve>& hits,const Carve& hit);

// Past kMostTaken: which building goes back to bytes. The farthest from every player with nothing moving and no hit in the
// last 10 s; its stock model is not put back: it keeps its bodies and its surface at the coarsest, frozen (Freeze), and
// only its grids and spare buffers are let go. Never one a player is within 60 m of. kMostTaken: none may go; the new hit
// then waits in the queue (its building stands, untouched) and the log says so.
constexpr float kFreezeAfter=10.0f,kFreezeBeyond=60.0f;    // s, m
struct TakenRow { float nearest=0;std::uint32_t moving=0;float sinceHit=0; };
std::size_t PickToFreeze(const std::vector<TakenRow>& rows) noexcept;

// Of the columns that stand on nothing (`kind` 2; `wide` x `deep` of them, `x` and `z` apart), the one farthest from any that stands on
// ground (1), and how far that is: 100 m where none does. The first of equals. In rows times columns, not columns times columns: it is
// asked on the game's thread.
std::size_t Deepest(const std::vector<std::uint8_t>& kind,int wide,int deep,int x,int z,double* reach);

// Whether a mission's buildings break by voxels: one word for the room, given once, before the first is taken over, and kept to the
// mission's end. Every guest says whether its machine can (kernel bytes, draws, worker, fracture material); one that cannot, and in
// none of the room's do they: that is known from the start, not found out wall by wall. After the word a machine that cannot, one that
// comes later or whose draws fail, has the stock's buildings for itself and costs the others nothing; were the word taken back
// for it, every wall that was shot open would be whole again in front of everybody. One that does not answer is not waited for longer
// than kMostAsk from the first hit on: it counts as one that comes later. Hits till the word are kept (voxel_runtime.cpp).
enum class Able : std::uint8_t { unknown,yes,no };
enum class RoomWord : std::uint8_t { waiting,on,off };
constexpr double kMostAsk=15;                   // s
class Accord {                                  // the host's
public:
    void Reset() noexcept { *this=Accord{}; }
    void Said(std::uint32_t peer,bool can) { can_[peer]=can; }
    void Left(std::uint32_t peer) noexcept { can_.erase(peer); }
    // `peers`: how many are in the room beside the host. `hit`: a building waits for the word.
    RoomWord Decide(Able own,std::size_t peers,bool hit,double now) noexcept;
    void Keep() noexcept { word_=RoomWord::on; }                       // it was given before this machine was the host
    std::uint32_t Who() const noexcept { return who_; }                // cannot, once it is off; 0: this machine
    std::size_t Answered() const noexcept { return can_.size(); }
private:
    std::map<std::uint32_t,bool> can_;
    RoomWord word_=RoomWord::waiting;
    std::uint32_t who_=0;
    double since_=-1;                           // the first hit
};

}  // namespace crew::voxel
