// The far corners' probe (streamworld_outer.cpp), the pure part (tests/layer_check_test.cpp): where its bodies go and on which
// collision layers (docs/re/havok-group-filter-re.md §1, docs/re/bigworld-re.md §5).
#pragma once
#include "collision_group_logic.h"
#include <cmath>
#include <cstdint>

namespace crew::outerprobe {
constexpr int kCorners=2;                 // (+,+) and (-,-)
constexpr float kEdge=500.0f,kGrid=1000.0f;   // m at least inside the worlds' box, on whole kilometres
constexpr float kY=3000.0f;               // over every map's ground and buildings, nothing else is there
struct Half { float x,y,z; };
constexpr Half kSlab{6.0f,1.0f,6.0f},kBox{0.5f,0.5f,0.5f};
constexpr float kDrop=3.0f;               // m over the slab a box is let go
constexpr float kAside=3.0f;              // m from the slab's middle each box is, to either side: they never touch each other
constexpr int kTicks=240;                 // 4 s: 0.8 s of fall, the rest to come to rest
constexpr std::uint32_t kGround=17,kDebris=24,kProp=20;   // the ground's layer; a wreck's piece lands on it; a small prop's passes it
inline float At(float half) noexcept { return std::floor((half-kEdge)/kGrid)*kGrid; }
// The box that lands is of a system group of its own and keeps apart from it (sub 1, "don't" 1), as a wreck's pieces.
constexpr std::uint32_t LandingInfo(std::uint32_t group) noexcept { return collisiongroup::Compose(kDebris,group,1,1); }
constexpr std::uint32_t PassingInfo() noexcept { return collisiongroup::Compose(kProp,0,0,0); }
constexpr std::uint32_t SlabInfo() noexcept { return collisiongroup::Compose(kGround,0,0,0); }
}  // namespace crew::outerprobe
