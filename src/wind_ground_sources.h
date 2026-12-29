// Game-thread read-only access to resident terrain. Busy means try again on
// the next simulation step rather than turning lock contention into a hole.
#pragma once
#include "wind_ground.h"

namespace crew::windground {
enum class Result { busy, missing, found };
// Placed grids and native raycasts use the same local coordinates.
Result PlacedFloor(float x,float z,float& y,int& material) noexcept;
// Streamed terrain can be evaluated outside the ring of resident Havok
// blocks. The stream owns the vertical datum; input and output are in the
// fixed room coordinate system of the wind solver.
Result StreamFloor(double x,double z,Cell& out) noexcept;
} // namespace crew::windground
