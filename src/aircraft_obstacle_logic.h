#pragma once
// What an aircraft's obstacle ray (heli.cpp AircraftObstacleRay) flies around among the objects it meets (pure:
// tests/aircraft_obstacle_test.cpp): a giant is the body the ray met measured whole, its world box (body_box.cpp
// BodyWorldBox: the box the game's own heli check measures, 0x64FC1A), its widest side kBigBody or more. Not how far the
// hit lies from its object's root (the old guess): there is no one size field across the enemy families
// (docs/gravity-re.md: Humanoid's capsule fixed in code, Insect's from its SGO's CollisionSetting, Monster's fixed), the
// body itself is what the jet would hit (docs/havok-group-filter-re.md §2).
#include <cstdint>

namespace crew {
namespace obstacle {

constexpr float kBigBody=12.0f;   // m: a body this wide on any side is a giant (an Erginus's leg, a frog, a mothership's hull)

// `box` min xyz then max xyz.
inline bool BigBox(const float* box,float least=kBigBody) noexcept {
    float widest=0.0f;
    for(int k=0;k<3;++k) {
        const float side=box[3+k]-box[k];
        if(!(side==side) || side<0.0f)return false;   // NaN or inside out: not measured
        if(side>widest)widest=side;
    }
    return widest>=least;
}

// The map query also sees moving platforms (MovingFortress mode 0, layer 17).
// Keep static map geometry out of the moving-hull path: a planned run already knows that floor.
template<class Ray, class Moving>
float NearestHull(float objectDistance,float* hit,Ray mapRay,Moving moving) noexcept {
    float point[3]{};
    std::uint32_t body=0;
    const float distance=mapRay(point,&body);
    if(distance>=0.f && (objectDistance<0.f || distance<objectDistance) && moving(body)) {
        for(int k=0;k<3;++k)hit[k]=point[k];
        return distance;
    }
    return objectDistance;
}

}  // namespace obstacle
}  // namespace crew
