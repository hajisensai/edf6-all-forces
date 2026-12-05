// Terrain destruction (terrain_destruct.cpp; the pure part terrain_destruct_logic.h). ini TerrainDestruction decides
// offline and for a host; a guest digs as its host does (the room's member check keeps the map data the same).
#pragma once
#include "plugin_net.h"
#include <cstdint>

namespace crew {
bool TerrainBuildingGround(float x,float y,float z,float& height) noexcept;
void QueueGroundScorch(const float* world,float radius) noexcept; // native visual blast on this peer; copied by the queue
bool InstallTerrainDestruct() noexcept;   // after the big world and the terrain share (it chains their hooks)
void ResetTerrainDestruct() noexcept;     // the mission's start: every crater of the last run put back, the run new
void TerrainDestructSceneOver() noexcept; // the scene's end (mission.cpp, before group 2's shapes go): the ground put back
void TerrainDestructTick() noexcept;      // once a game frame: the blasts heard, the room's events, the debug key
plugin_net::Channel TerrainDestructNetChannel() noexcept;   // support_net.cpp registers it
// The installed maps' dig data (every Mods\MAP\*.DESTRUCT's name and hash), one number (0: none installed). The room's
// member check (host_settings_logic.h g=) refuses a guest whose number is not its host's.
std::uint64_t TerrainDestructFingerprint() noexcept;
}  // namespace crew
