// A fixed wing's lift and drag use air velocity, but the contact solver,
// impacts, targeting, and replicated positions are all in world space.
#pragma once
#include "wind_runtime.h"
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
    // NPC pilots navigate a ground track, while the wings fly relative to
    // the air. Subtract only the crosswind and keep the desired airspeed.
    // For no wind return the original course without any extra rounding.
    const float* Course(const float* track,float speed,float* heading) const noexcept {
        const float w2=flow.Dot(flow);
        if(!(w2>0.f && w2<speed*speed && speed>0.f))return track;
        const auto direction=wind::Vector(track);
        const float along=flow.Dot(direction);
        const float advance=std::sqrt(speed*speed-w2+along*along)+along;
        const auto air=(direction*advance-flow)*(1.f/speed);
        heading[0]=air.x;heading[1]=air.y;heading[2]=air.z;
        return heading;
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
inline AirMotion CurrentAir(const float* position=nullptr) noexcept {
#if defined(EDF6VehicleCrew_EXPORTS)
    return {gpufx::FlightWind(position)};
#else
    (void)position;return {};
#endif
}
} // namespace crew::fixedwing
