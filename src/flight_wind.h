// A fixed wing's lift and drag use air velocity, but the contact solver,
// impacts, targeting, and replicated positions are all in world space.
#pragma once
#include "wind_sound.h"
#include <cmath>

namespace crew::fixedwing {
struct AirMotion {
    wind::Vec flow{};
    // Rotate at the published equivalent forward speed. Crosswind cannot
    // lift a parked aircraft. Braking and taxiing still use wheel speed.
    float Runway(float groundSpeed,const float* forward,float densityRoot) const noexcept {
        const float v=(groundSpeed-flow.Dot(wind::Vector(forward)))*densityRoot;
        return std::isfinite(v) && v>0.f ? v : 0.f;
    }
    void Relative(const float* world,float* air) const noexcept {
        const auto u=wind::Vector(world)-flow;
        air[0]=u.x;air[1]=u.y;air[2]=u.z;
    }
    // Use the same current wind to transform back. A change in wind between
    // steps must not inject the wind's velocity directly into the airframe.
    void World(const float* unit,float trueSpeed,float cap,float* world) const noexcept {
        auto v=wind::Vector(unit)*trueSpeed+flow;
        if(v.Dot(v)>cap*cap)v=v*(cap/v.Speed());
        world[0]=v.x;world[1]=v.y;world[2]=v.z;
    }
};
} // namespace crew::fixedwing
