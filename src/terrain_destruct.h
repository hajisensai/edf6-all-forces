// Terrain destruction (terrain_destruct.cpp; the pure part terrain_destruct_logic.h). ini TerrainDestruction decides
// offline and for a host; a guest digs as its host does (the room's member check keeps the map data the same).
#pragma once
#include "ground_known.h"
#include "plugin_net.h"
#include <cstdint>

namespace crew {
// The ground's height now at each of the points, of the layer the map has within a few metres of `y`; dug: it was higher. The game thread.
void TerrainBuildingGround(float y,GroundPoint* points,std::size_t count) noexcept;
// The highest ground over (x, z) as it is now, craters in it, from `low` to `high`: whatever of the map's layers it is of.
bool TerrainGroundUnder(float x,float z,float low,float high,float& height) noexcept;
void QueueGroundScorch(const float* world,float radius) noexcept; // native visual blast on this peer; copied by the queue
// The exhaust plumes (plume_heat.cpp). The map's ground at world (x, z) near height y as a plume_material.h surface
// (the DESTRUCT hardness records mapped by plume::SurfaceFromTerrain; no dig data there: soil). Game thread.
// Unlike the exhaust effect, underground travel cannot assume missing material is soil.
int SurveyedSurfaceAt(float x,float z,float y) noexcept;
int BurrowSurfaceAt(float x,float z,float& originalY) noexcept;
int TerrainSurfaceAt(float x,float z,float y) noexcept;
// The explosion model (blast_effects.cpp): the dug ground at world (x, z) of the piece whose surface is nearest height y
// (its height now, the craters in it, world) and its plume_material.h kind. False: no dig data there. Game thread.
bool TerrainGroundAt(float x,float z,float y,float* groundY,int* surface) noexcept;
// A crater `depth` m deep at its centre (falling off to `radius`), dug as a blast's is: offline / the host apply it
// with the next tick and send it to the room as one TDIG event per placed piece (guests dig on the host's events and
// drop their own); ini TerrainDestruction off or the room's dig check failing: nothing. Any thread.
void TerrainMeltAt(const float centre[3],float radius,float depth,bool opening=false,bool ridge=false,bool paving=false,bool reuse=false) noexcept;
// An area hit about to be made at `centre` digs no crater (the plume's quiet blast on a building's face: the building's
// part is what it breaks; the ground the plume melts goes through TerrainMeltAt). For the next few frames.
void TerrainIgnoreBlast(const float centre[3]) noexcept;
bool InstallTerrainDestruct() noexcept;   // after the big world and the terrain share (it chains their hooks)
void ResetTerrainDestruct() noexcept;     // the mission's start: every crater of the last run put back, the run new
void TerrainDestructSceneOver() noexcept; // the scene's end (mission.cpp, before group 2's shapes go): the ground put back
void TerrainDestructTick() noexcept;      // once a game frame: the blasts heard, the room's events, the debug key
plugin_net::Channel TerrainDestructNetChannel() noexcept;   // support_net.cpp registers it
// The installed maps' dig data (map_data_fingerprint.h), one number (0: none installed). The room's
// member check (host_settings_logic.h g=) refuses a guest whose number is not its host's.
std::uint64_t TerrainDestructFingerprint() noexcept;
}  // namespace crew
