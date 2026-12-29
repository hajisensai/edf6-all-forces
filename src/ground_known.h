// What is known of the map's own ground over a point, and why nothing is (TerrainBuildingGround, the voxel buildings' sounding).
#pragma once
#include <cstdint>

namespace crew {
enum class GroundKnown : std::uint8_t {
    yes,
    nowhere,        // no piece of ground that can be asked lies there
    unread,         // one does, and it is not placed yet or its height field was not found
    bare,           // none of its meshes is there, or its field ends before
    below,          // its mesh runs under its own field
    level           // there is ground, on another level than was asked for
};
constexpr int kGroundWhys=6;
// A point (x, z) of the world the ground's height is asked for, and the answer.
struct GroundPoint { float x=0,z=0,height=0;bool dug=false;GroundKnown is=GroundKnown::nowhere; };
}  // namespace crew
