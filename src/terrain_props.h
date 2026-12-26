// The props a crater takes (DESTRUCT v12 props, terraindig::Taken): the map's decorative rocks and the models the FMBs
// grow, removed through the game's own destruction (terrain_props.cpp, docs/re/terrain-props-re.md). Game thread only,
// outside the physics step; what is removed is f(map, events), the same on every machine of a room.
#pragma once
#include <cstdint>
#include <vector>

namespace crew {
namespace terrainprops {
struct Request {
    std::uint32_t kind=0;     // terraindig::kPropRock / kPropGrown
    std::uint32_t record=0;   // a rock's own mapb record (a grown model's placement record: logged only)
    float anchor[3]={};       // world: a rock's mapb position, a grown model's root
    float centre[3]={};       // world: the dug sample under it the crater is deepest at (a tree falls away from it)
};
enum class Outcome : std::uint8_t {
    removed,   // handed to the game's destruction now
    gone,      // already destroyed / fallen here (a blast, a vehicle)
    later,     // the map's objects are not there yet (the mission's map not built): asked again next tick
    missing,   // the map is built and no such object stands: the installed data does not match the map
    refused,   // found, and the game's destruction did not take it
};
struct Result { Outcome outcome=Outcome::later; float nearest=-1.0f; const char* what=""; };
bool Install() noexcept;   // after InstallTerrainDestruct's hooks; false: nothing is removed (logged)
bool Ready() noexcept;
// Game thread. Keep the nearby foliage audio in sync with tree removal.
void RetireFallenTrees() noexcept;
float TreeDensity(const float* position) noexcept;
// Each request's result in `out` (same order).
void Remove(const std::vector<Request>& requests,std::vector<Result>& out) noexcept;
// What the FMBs grew that owns the body `body` (its index in the world), by the game's own table of them: "tree" or "small_object"
// and its root (the scene's coordinates). nullptr: none of theirs (or no such table now, or not installed).
const char* GrownOf(std::uint32_t body,float* root) noexcept;
}  // namespace terrainprops
}  // namespace crew
