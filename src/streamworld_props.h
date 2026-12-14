// The streamed world's site props at run time (streamworld_props.cpp; the pure part streamworld_props_logic.h;
// docs/streamworld-props.md). A streamed map with Mods\MAP\<NAME>.PROPS (pylib/streamworld_props.py) gets its buildings
// with their terrain block: made ready ahead (the extra packs opened by name, the Preloads built on a worker), attached
// a few a frame once the block is published, taken down when the block is parked; what was destroyed or damaged stays
// so (the state table, the room's block state events). ini StreamWorldProps (default 1). No PROPS file: nothing of it
// runs but one check a frame.
#pragma once
#include <cstddef>
#include <cstdint>

namespace crew {
// terrain_destruct.cpp's map preload hook (beside StreamWorldMapLoading): `name` the map's upper-case name.
void StreamWorldPropsMapLoading(const wchar_t* dir,const wchar_t* name) noexcept;
// streamworld.cpp (the merge point, one line each): a block published at a new place (its world block, the origin its
// ground was laid under) and a block taken away (parked, or moved elsewhere). Only queued here (any lock held is the
// stream's); the tick takes them.
void StreamWorldPropsBlockIn(std::int32_t bx,std::int32_t bz,double originX,double originY,double originZ) noexcept;
void StreamWorldPropsBlockOut(std::int32_t bx,std::int32_t bz) noexcept;
// TP::kAfterHudPublish after StreamWorldTick (game thread).
void StreamWorldPropsTick() noexcept;
// RP::kMissionState after ResetStreamWorld: the run's props let go (their objects are the ended map's scene's), the
// state table cleared, the new map's table taken.
void ResetStreamWorldProps() noexcept;
// The room's block state events of StateChannel::objects (streamworld_net.h): every machine's, in the room's order.
void StreamWorldPropsState(std::uint32_t seq,double x,double z,const unsigned char* data,std::size_t size) noexcept;
void StreamWorldPropsStatesClear() noexcept;
}  // namespace crew
