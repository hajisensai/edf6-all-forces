// Terrain destruction (terrain_destruct.cpp; the pure part terrain_destruct_logic.h). ini TerrainDestruction.
#pragma once
#include "plugin_net.h"

namespace crew {
bool InstallTerrainDestruct() noexcept;   // after the big world and the terrain share (it chains their hooks)
void ResetTerrainDestruct() noexcept;     // the mission's start: nothing kept from the last
void TerrainDestructTick() noexcept;      // once a game frame: the blasts heard, the room's events, the debug key
plugin_net::Channel TerrainDestructNetChannel() noexcept;   // support_net.cpp registers it
}  // namespace crew
