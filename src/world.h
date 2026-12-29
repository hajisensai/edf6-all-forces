// The world's size (bigworld.cpp, fieldshare.cpp): the physics world's half, the play area's edge, the
// support arrivals' square.
#pragma once
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include "config.h"

namespace crew {
void ResetBigWorld() noexcept;    // bigworld.cpp
bool InstallTerrainShare() noexcept;   // fieldshare.cpp
void ResetTerrainShare() noexcept;
void BigWorldProbe() noexcept;
// The process's memory and the machine's, one log row (bigworld.cpp): at the mission's start and once its map is in, so
// a map's cost shows in the log (the 3 x 3 big map ran an 8 GB machine out of memory, testhub report #3).
void LogMemory(const char* when) noexcept;
double CommittedMb() noexcept;   // the process's committed memory now, MB (-1: unreadable)
// m: the Havok world's half size as built for this map (bigworld.cpp): 3000 stock, 65636 on streamed ground, 20580 on a
// streamed place, ini BigWorld when raised. The plugin's walls stand inside it.
float HavokHalf() noexcept;
// m: its top: the half again (a cube), 32768 on a streamed map.
float HavokTop() noexcept;
// Past this half the world is a streamed one, larger than anything flown or drawn at once: what is planned over "the map"
// (the support routes, the command map) is then planned round its target or its player (support_entry.h Reach::cx).
constexpr float kWideHalf=20000.0f;
inline bool WideWorld() noexcept { return HavokHalf()>kWideHalf && HavokTop()!=HavokHalf(); }
// m: what the far camera must reach (view.h): the world's, or on a wide one the streamed far tiles' (streamworld.cpp FarTick).
constexpr float kWideDraw=16384.0f;
inline float DrawHalf() noexcept { return WideWorld() ? kWideDraw : HavokHalf(); }
// The edge of the play area every flyer keeps inside (the user, 2026-10-05: "don't let them go out there; a buffer
// before it; past the line, coming back comes first"): the stock world's 2400 (600 m inside its +-3000), or the big
// map's ground's own edge, its BigWorld less the margin tools/make_bigmap.py adds past the last block (WORLD_MARGIN;
// selftest holds the two equal). It was the physics world less 600 m on the big map too: 150 m out over no ground,
// where the player slid along the wall below the ground with the heading snapping +-17 deg (2026-10-05 11:47).
constexpr float kBigWorldMargin=750.0f,kStockEdgeIn=600.0f;
// The buffer inside the edge: from here in the flyers are turned in, the more the nearer the edge (EdgeTurn).
constexpr float kEdgeBuffer=800.0f;
inline float PlayEdge() noexcept { const float h=HavokHalf();return h>3000.0f ? h-kBigWorldMargin : 3000.0f-kStockEdgeIn; }
inline float WorldHalf() noexcept { return HavokHalf(); }
// m: the square the support arrivals are made and fly their passes in (support_entry.h Reach::half): kArrivalRoom inside
// both the Havok world (a body past it is no longer simulated) and the jets' deletion (jet.cpp kWorldGoneIn of WorldHalf).
constexpr float kArrivalRoom=300.0f;
inline float ArrivalHalf() noexcept { return HavokHalf()-kArrivalRoom; }
// m: the hard top of the sky for whatever the player flies (playerjet.cpp SkyTop; the stock move area's +0x40 raised to
// at least it, bigworld.cpp RaiseSky): the Havok world's top less kStockEdgeIn, as the stock walls stand inside
// its sides: 2400 m on the stock world, 32.2 km on a streamed map, 19.4 km on ini BigWorld 20000. How high each
// craft gets under it is its own engine's and wing's in the thin air (atmosphere.h, aero.h, heli_aero.h). The NPC
// aircraft keep their own ceiling (body506.cpp CeilingY).
inline float FlyerTop() noexcept { return HavokTop()-kStockEdgeIn; }
// A bigger physics world and the map pieces' log (bigworld.cpp): at load, before any mission.
bool InstallBigWorld() noexcept;
// The map's preload (terrain_destruct.cpp MapLoading, game thread, before its pieces are made): the physics world made the size
// this map wants: the standing worlds' own bounds written anew when it is another (docs/re/bigworld-re.md §5).
void BigWorldForMap(bool streamed,bool place) noexcept;
}  // namespace crew
