#pragma once
#include "gpufx_gpusim.h"
#include "../atmosphere.h"

namespace crew::gpufx::compute {
constexpr unsigned kKernels=14;
struct SimConstants {
    float now,prev;std::uint32_t count,records;float wind[3];std::uint32_t disturbers;
    float origin[3],flowDt,offset[3];std::uint32_t sources;
    heatfield::Spot spots[24];
    float second[3];unsigned domains;
    float shift2[3],pad;
    Advection travel;float travelPad[2];
    float mapCorner[4],mapScale[4];
    float fineCorner[windflow::kWindRegions][4],fineScale[windflow::kWindRegions][4];
};
struct ViewConstants {
    float view[16];
    float projScale;std::uint32_t lookNegZ;float budget;std::uint32_t n;
    std::uint32_t frames,live;float now;std::uint32_t pad;
    Advection travel;float travelPad[2];
};
struct SortConstants {std::uint32_t k,j,pad[2];};
struct BoundaryConstants {
    boundary::Mask grids[boundary::kViews];
    atmo::AirLayer layers[boundary::kViews][boundary::kHeight];
    std::uint32_t ranges[2][128][2];
};
constexpr unsigned kTextures=1+windflow::kWindRegions;
constexpr unsigned kChunk=8192,kCells=32*16*32;
struct Grids {const windflow::Grid* values[kTextures]{};};
} // namespace crew::gpufx::compute
