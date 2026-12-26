// Immutable ground samples for the map-wide airflow solver.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::windground {
struct Cell {
    float y=0.f,roughness=0.f; // room-space elevation (m), surface drag proxy [0,1]
    bool known=false;
};
struct Map {
    unsigned nx=0,nz=0;
    std::uint64_t revision=0;
    std::vector<Cell> cells; // z*nx+x, cell centres
};
// Game thread only. minX/Z in persistent room space. Current local coordinates
// equal room coordinates plus moved[0..2] (cumulative OriginShiftHook deltas).
// Each call does bounded work. A null result means no map is ready yet.
void Reset() noexcept;
std::shared_ptr<const Map> Update(float minX,float minZ,float sizeX,float sizeZ,
                                  unsigned nx,unsigned nz,const float* moved) noexcept;
} // namespace crew::windground
