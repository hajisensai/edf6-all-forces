// Immutable building geometry for airflow. Metres, +Y up. All positions
// share the scene's local origin. No game pointers cross this boundary.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::buildingair {
struct Block {
    std::uint64_t building=0;
    std::uint32_t part=0;
    float center[3]{},half[3]{},axisX[3]{1,0,0},axisZ[3]{0,0,1};
};
struct Opening {
    std::uint64_t building=0;
    std::uint32_t part=0; // ordinal of the surrounding wall
    float center[3]{},normal[3]{}; // horizontal outward normal
    float width=0,height=0;
    bool open=false,broken=false; // only open permits flow
    std::size_t opposite=0; // one-based opposing aperture, with a clear measured path
};
struct Scene {
    std::uint64_t stamp=0,revision=0;
    // Sum of local displacements passed to OriginShiftHook for this scene.
    // Current local = snapshot center + current displacement - scene.origin.
    float origin[3]{};
    std::vector<Block> blocks;
    std::vector<Opening> openings;
    // Only verified open/closed results can change while this value
    // remains nonzero and equal. Any placement, damage, model or origin
    // change issues another version. Unversioned producers rebuild.
    std::uint64_t geometryRevision=0;
    std::uint64_t GeometryVersion() const noexcept {
        return geometryRevision ? geometryRevision : revision;
    }
};
// Game thread once per step. The optional local viewpoints prioritize
// collision verification. The rest of the map advances in bounded slices.
std::shared_ptr<const Scene> Update(const float* eye0,const float* eye1=nullptr) noexcept;
}  // namespace crew::buildingair
