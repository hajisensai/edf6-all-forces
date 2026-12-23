// The far corners' probe (`probe streamworld racetrack ... outer=1`): streamworld_outer.cpp. Game thread.
#pragma once

namespace crew {
// One tick of it: its bodies put in at the first, looked at and taken out at the last. True once it is over (its rows written).
bool StreamWorldOuterStep() noexcept;
// Its bodies out of the world: before a scene's end, or a mission's start.
void StreamWorldOuterOver() noexcept;
}  // namespace crew
