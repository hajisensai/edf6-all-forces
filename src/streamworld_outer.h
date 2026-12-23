// The far corners' probe (`probe streamworld racetrack ... outer=1`): streamworld_outer.cpp. Game thread.
#pragma once
#include <cstdint>

namespace crew {
// One tick of it: its bodies put in at the first, looked at and taken out at the last. True once it is over (its rows written).
bool StreamWorldOuterStep() noexcept;
// `SWPTEST groups` when no body of the game's own can be asked: a fixed box in a system group of its own, 3000 m over (x, z), put in now
// (false: it cannot be made), and later the group's three rays at it (layer_check_logic.h RaysAt); `info` its filter info. False: not
// there. StreamWorldOuterOver takes it out as well.
bool StreamWorldGroupBoxPut(float x,float z) noexcept;
bool StreamWorldGroupBoxMeets(bool (&met)[3],std::uint32_t& info) noexcept;
// Its bodies out of the world: before a scene's end, or a mission's start.
void StreamWorldOuterOver() noexcept;
}  // namespace crew
