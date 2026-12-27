#pragma once
// Height of the local scene's Y=0 in metres above mean sea level. The
// streaming world publishes a datum at activation/rebase and clears it
// on exit. Physics, sound and weather readers need no terrain lookup or
// pointer to the streamer's current (possibly retiring) tile.
#include <atomic>
#include <cmath>

namespace crew {
namespace altitude {
inline std::atomic<float> datum{0.f};
static_assert(decltype(datum)::is_always_lock_free);
}

inline void SetWorldDatum(float metres) noexcept {
    altitude::datum.store(std::isfinite(metres) ? metres : 0.f,std::memory_order_relaxed);
}

inline float WorldDatum() noexcept {
    return altitude::datum.load(std::memory_order_relaxed);
}

// Use only for atmospheric quantities. Ray origins, AGL clearance,
// ground/water collisions and the aircraft's controls stay in local space.
inline float WorldAltitude(float localY) noexcept {
    return localY+WorldDatum();
}
}  // namespace crew
