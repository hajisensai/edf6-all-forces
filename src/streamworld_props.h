// The streamed world's site props at run time (streamworld_props.cpp; the pure part streamworld_props_logic.h;
// docs/notes/streamworld-props.md). A streamed map with Mods\MAP\<NAME>.PROPS (pylib/streamworld_props.py) gets its buildings
// with their terrain block: made ready ahead (the extra packs opened by name, the Preloads built on a worker), attached
// a few a frame once the block is published, taken down when the block is parked; what was destroyed or damaged stays
// so (the state table, the room's block state events). ini StreamWorldProps (default 1). No PROPS file: nothing of it
// runs but one check a frame.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

namespace buildingdata { struct Model; }
namespace crew {
// terrain_destruct.cpp's map preload hook (beside StreamWorldMapLoading): `name` the map's upper-case name.
void StreamWorldPropsMapLoading(const wchar_t* dir,const wchar_t* name) noexcept;
// Any thread, from the map's preload on: where a script's group member due at (x, z) stands so that every machine of the room has it in the
// same place, whatever buildings each has up (sp::OpenGround). False: where it was due.
bool StreamWorldPropsOpenGround(double x,double z,double& ox,double& oz) noexcept;
// streamworld.cpp (the merge point, one line each): a block published at a new place (its world block, the origin its
// ground was laid under) and a block taken away (parked, or moved elsewhere). Only queued here (any lock held is the
// stream's); the tick takes them.
void StreamWorldPropsBlockIn(std::int32_t bx,std::int32_t bz,double originX,double originY,double originZ) noexcept;
void StreamWorldPropsBlockOut(std::int32_t bx,std::int32_t bz) noexcept;
// The terrain worker has finished cooking this block. Warm only the
// matching landscape's immutable rows. A stale worker cannot seed a new map.
namespace streamworld::fringe {class Landscape;}
void StreamWorldPropsPrime(const streamworld::fringe::Landscape* land,std::int32_t bx,std::int32_t bz) noexcept;
// Predicted impacts, including support targets. Persistent world coordinates.
// No terrain access, so callers may still hold the stream lock.
namespace streamworld {struct FarShell;}
void StreamWorldPropsFarBlast(const streamworld::FarShell& shot,bool native=false) noexcept;
void StreamWorldPropsImpact(double worldX,double worldZ,double radius,unsigned holdMs=2000) noexcept;
// TP::kAfterHudPublish after StreamWorldTick (game thread).
void StreamWorldPropsTick() noexcept;
// RP::kMissionState after ResetStreamWorld: the run's props let go (their objects are the ended map's scene's), the
// state table cleared, the new map's table taken.
// The mission's scene over (mission.cpp ReleaseGroupHook, its objects gone, before the map is freed): every Preload, fragment
// and pack lease let go, the draws waited out. Kept, a Preload would hold its map pack open for good.
void StreamWorldPropsSceneOver() noexcept;
void ResetStreamWorldProps() noexcept;
// Whether the probe's walk (streamworld_walk.h) was asked for and is not over: the racetrack waits for it (the player
// and the props near them stay where they are meanwhile). Any thread.
bool StreamWorldPropsWalking() noexcept;
// The player is back where it was and what stood round it there is still being counted (`SWPROP return` not said yet). Game thread.
bool StreamWorldPropsReturning() noexcept;
// The props' probe is on (`probe swprops`), and what the module holds live now, by kind, as one `SWMEM props n=` row: the racetrack's laps
// set side by side, the same place on the track with as much of each. Game thread.
bool StreamWorldPropsProbed() noexcept;
// The game thread was held `ms` by the probe's own reading of the heap: the frame it falls in is not judged (SWPTEST walked).
void StreamWorldPropsWalked(double ms) noexcept;
void StreamWorldPropsHolds(int lap) noexcept;
// The room's block state events of StateChannel::objects (streamworld_net.h): every machine's, in the room's order.
void StreamWorldPropsState(std::uint32_t seq,double x,double z,const unsigned char* data,std::size_t size) noexcept;
void StreamWorldPropsStatesClear() noexcept;

// The storey collapse (building_structure_runtime.cpp, docs/notes/streamworld-props.md §9) on a laid-out prop whose template
// has a structure. Its Preload's record (+0x3C) is this machine's (the map's records + its slot): another machine's
// differs, so the room names it by its prop id (BuildingId: 2^63 | id).
struct StreamPropBuilding {
    const ::buildingdata::Model* model=nullptr;   // the template's storeys (alive while the prop is registered)
    std::uint32_t built=0;                        // its first `built` storeys are the Preload's parts 0.. (the rest fell)
    std::uint64_t id=0;                           // the prop id
};
// Any thread (the Preload ctor runs on a worker): the prop laid out under `record`, false none (or no structure).
bool StreamPropBuildingOf(std::uint32_t record,StreamPropBuilding& out) noexcept;
namespace gpufx::worldgeo {struct Shapes;}
// Renderer/air only. Includes a single-slab building whose stock breakage
// is not owned by the storey simulation. The returned mesh set is immutable.
struct StreamPropView : StreamPropBuilding {
    std::shared_ptr<const gpufx::worldgeo::Shapes> shapes;
};
bool StreamPropViewOf(std::uint32_t record,StreamPropView& out) noexcept;
// Any thread: the record the prop is laid out under here (false: not laid out now).
bool StreamPropRecordOf(std::uint64_t id,std::uint32_t& record) noexcept;
// The prop's storey count from the table (0: no such prop, or no structure).
std::uint32_t StreamPropStoreys(std::uint64_t id) noexcept;
// Game thread: a strong reference to the prop's object (`control`'s use count taken: the caller drops it), false when
// it has none alive.
bool StreamPropObject(std::uint32_t record,unsigned char*& object,unsigned char*& control) noexcept;

// The stream objects probe's generated buildings (streamworld_objects.cpp, tests/autopilot/streamworld_objects_run.py):
// registered beside the laid-out props, so the storey collapse finds them the same way (StreamPropBuildingOf / RecordOf
// / Storeys / Object). Game thread. Add before the Preload is made (its ctor asks for the model), Object once it is
// placed, Drop when the object goes. `id` < 2^63 and not a table prop's; `model` the caller's, alive until Drop. False:
// no room (kMostProbeBuildings), or the record or id taken.
constexpr int kMostProbeBuildings=16;
bool StreamPropProbeAdd(std::uint32_t record,std::uint64_t id,const ::buildingdata::Model* model) noexcept;
void StreamPropProbeObject(std::uint32_t record,void* object,unsigned char* control) noexcept;
void StreamPropProbeDrop(std::uint32_t record) noexcept;
}  // namespace crew
