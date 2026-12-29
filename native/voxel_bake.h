// The installer's voxel baking: what native/voxel_bake.cpp and native/voxel_hold.cpp have in common.
#pragma once
#include "voxel_core.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace voxelbake {

// What the game says of a grid (voxel_source.h Sound). `weak`: the cells nothing holds or, when all are held, those that carry
// too much; `why`: a short reason, null: it is sound.
struct Verdict {
    std::vector<std::uint32_t> weak;
    bool held=false;
    const char* why=nullptr;
};
Verdict Judge(const crew::voxel::Grid& grid);

}  // namespace voxelbake
