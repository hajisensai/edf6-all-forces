// The streamed world's terrain blocks at run time (streamworld.cpp; the pure part streamworld_logic.h; docs/streamworld-re.md
// §9.4, §9.7, §9.8). A map with Mods\MAP\<NAME>.STREAM (the installer's pool, pylib/streamworld.py) has 30 flat blocks
// parked under it; this moves them under whatever needs ground (the player, the player's vehicle, the shells' landing
// points, other modules' foci), gives each the base ground plus the edit table's craters (render and collision one
// surface), and takes the map's blasts that land on them. No STREAM file: the map is not streamed (one log line), the
// rest of the plugin as before. ini StreamWorld (default 1). No origin shift yet: the blocks live inside the physics
// world (world.h HavokHalf). Offline / hosting only for the edits; online the blocks follow but nothing is dug.
#pragma once
#include "playarea.h"
#include <cstddef>
#include <cstdint>

namespace crew {
// terrain_destruct.cpp's hooks hand these on (one chain for the map's pieces):
// the map's preload (any thread): `name` the map's upper-case name, `dir` the game's folder.
void StreamWorldMapLoading(const wchar_t* dir,const wchar_t* name) noexcept;
// A Preload_Fmex attached (slot 0, loader threads): true when it is one of the pool's blocks (the dig leaves it alone).
bool StreamWorldFmexAttached(unsigned char* fmex) noexcept;
// A Preload_Fmex destroyed (slot 2): its chunks drawn from themselves again, forgotten.
void StreamWorldFmexGone(unsigned char* fmex) noexcept;
// The render device a chunk build ran with (FieldRender's build: the device the blocks' vertex buffers are made on).
void StreamWorldSawDevice(void* device) noexcept;
// Game thread, TerrainDestructTick: true while the streamed ground is live; the frame's blasts / melts are then handed
// here (StreamWorldBlast / StreamWorldMelt) instead of the placed pieces' dig.
bool StreamWorldTakesBlasts() noexcept;
void StreamWorldBlast(const float centre[3],float radius,float damage,std::uint16_t demolitionFlags) noexcept;
void StreamWorldMelt(const float centre[3],float radius,float depth) noexcept;
// The room's edit table (streamworld_net.h) on the terrain destruction's channel (TDIG kinds 6..11, terrain_destruct.cpp
// routes them): false when the message is not one of the streamed ground's. Game thread.
bool StreamWorldNetReceive(std::uint32_t peer,const void* bytes,std::size_t size) noexcept;
void StreamWorldNetJoined(std::uint32_t peer) noexcept;
void StreamWorldNetReset() noexcept;
// Another module's need for ground this frame (enemies, NPCs, the camera: not wired yet), world x / z (= local while the
// origin is 0), radius m, streamworld::Priority. Game thread, before StreamWorldTick; cleared by it.
void StreamWorldAddFocus(double x,double z,double radius,int priority) noexcept;
// playarea.cpp: kNone a map that is not streamed (measure it), kPending streamed but not laid yet (wait), kReady the
// window's ground (`out`: its blocks' rectangle less the walls' margin).
enum class StreamArea : int { kNone,kPending,kReady };
StreamArea StreamWorldPlayArea(PlayArea* out) noexcept;
bool InstallStreamWorld() noexcept;   // after terrain destruct (its hooks call in here)
void ResetStreamWorld() noexcept;     // the mission's start: the blocks parked, the edits cleared, laid again
void StreamWorldSceneOver() noexcept; // mission.cpp, before group 2's shapes go (and before TerrainDestructSceneOver)
void StreamWorldTick() noexcept;      // once a game frame, outside the physics step (TP::kAfterHudPublish)
}  // namespace crew
