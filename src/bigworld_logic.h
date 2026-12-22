// The physics world's half size by map (bigworld.cpp drives it; tests/bigworld_window_test.cpp): no Windows, no game.
#pragma once

namespace crew::bigworld {
constexpr float kStockHalf=3000.0f;    // EDF.dll's own box, +-3000 m
constexpr float kStreamHalf=6000.0f;   // a streamed map's: the whole 10 x 10 pool in the window (pylib/streamworld.py WINDOW_HALF)
// What the map being loaded wants: a streamed one its window whatever the ini says (at +-10000 parked vehicles fell through the
// ground), any other the stock box, or ini BigWorld's when raised.
constexpr float HalfFor(bool streamed,float ini) noexcept { return streamed ? kStreamHalf : ini>kStockHalf ? ini : kStockHalf; }
// The world is built before its script names the map: what is left to do when the map's half is known.
enum class Step { kNothing,kNextWorld,kRebuild,kInUse };
constexpr Step StepFor(float built,float want,bool world,int bodies) noexcept {
    if(want==built)return Step::kNothing;
    if(!world)return Step::kNextWorld;       // none built yet: the box alone, the next world takes it
    return bodies==0 ? Step::kRebuild : Step::kInUse;   // with bodies in it the world cannot be swapped under them
}
}  // namespace crew::bigworld
