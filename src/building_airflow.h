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
// A complete shell reconstructed from surviving, individually fitted
// indexed meshes. Its extents stay in the fixed mission reference.
struct Enclosure {
    std::uint64_t building=0;
    float ax=1,az=0,x0=0,x1=0,z0=0,z1=0,bottom=0,top=0;
    unsigned panes=0;
    bool Contains(float x,float y,float z) const noexcept {
        const float u=ax*x+az*z,v=ax*z-az*x;
        return y>bottom && y<top && u>x0 && u<x1 && v>z0 && v<z1;
    }
};
// A measured open ramp between two decks. Its inclined air passage is
// continuous between real floor/ceiling pairs. This does not establish
// an airtight perimeter. Coordinates are in the fixed mission frame.
struct RampLink {
    std::uint64_t building=0;
    std::uint32_t part=0;
    float lower=0,lowerRoof=0,upper=0,upperRoof=0;
    float width=0,height=0,run=0; // clear width and vertical gap, horizontal distance
    float x=0,z=0,ux=1,uz=0;      // centre and unit transverse direction
    float ascending=1;            // +1 if (-uz,ux) is uphill, else -1
};
struct Scene {
    std::uint64_t stamp=0,revision=0;
    // Only the reversible axes of the displacement are baked into
    // centres. Current local = centre + (current shift - scene.origin).
    // Mission coordinates are always recovered by subtracting origin.
    float origin[3]{};
    std::vector<Block> blocks;
    std::vector<Opening> openings;
    std::vector<Enclosure> enclosures;
    std::vector<RampLink> ramps;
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
