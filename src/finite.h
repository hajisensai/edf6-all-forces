// What goes into the engine is a number: a place, a turn or a speed that is not finite sends Havok's broad phase round its tree for
// ever (the voxel buildings' first live run, 2026-12-23: a blast at z=NaN, the game stood for 23 minutes). Whoever hands the engine
// numbers it did not work out itself asks here first, refuses, and says so. Pure (tests/voxel_motion_test.cpp).
#pragma once
#include <cmath>
#include <cstddef>

namespace crew {
template<class T> inline bool Finite(const T* v,std::size_t n) noexcept {
    for(std::size_t i=0;i<n;++i)if(!std::isfinite(v[i]))return false;
    return true;
}
template<class... T> inline bool EachFinite(T... v) noexcept { return (std::isfinite(v) && ...); }
// Which of the refusals is worth a line: the first eight, then every one whose count is a power of two.
inline bool WorthALine(unsigned n) noexcept { return n<=8 || (n&(n-1))==0; }
}  // namespace crew
