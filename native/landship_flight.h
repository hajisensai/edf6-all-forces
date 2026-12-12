#pragma once
#include <algorithm>
#include <cmath>

namespace landship {
constexpr float approach=44.f;
constexpr float release=12.f, altitude=108.f, speed=36.f;
constexpr float gravity=9.6f, coast=3.75f;
constexpr float ignition=release+coast, descentSpeed=gravity*coast;
constexpr float ignitionHeight=altitude-.5f*gravity*coast*coast;
constexpr float brake=2.f*ignitionHeight/descentSpeed, touchdown=ignition+brake;
constexpr float stowed=touchdown+5.f;
struct Flight { float plane, ship, height, covers, swing, flame, cable; };
inline float ease(float x) noexcept {
    x=std::clamp(x,0.f,1.f);
    return x*x*(3.f-2.f*x);
}
inline float cellOpen(float t,int lid) noexcept {
    return ease((t-touchdown+1.65f-.12f*static_cast<float>(lid/2))/.95f);
}
// Closed, arc-length parametrised loop in axle space. Positive travel
// moves the lower run aft, leaving a contact stationary on the ground.
constexpr float radius=2.93f,straight=40.28f,arc=3.14159265f*radius,beltLength=2.f*(straight+arc);
struct Pad { float y,z,c,s; };
inline Pad pad(float travel,int j) noexcept {
    float d=std::fmod(travel+beltLength*(1.f+static_cast<float>(j)/16.f),beltLength);
    constexpr float front=1.19f+straight*.5f,back=front-straight;
    if(d<straight)return {0.f,front-d,1.f,0.f};
    d-=straight;
    if(d<arc) {
        const float a=d/radius;
        return {radius*(1.f-std::cos(a)),back-radius*std::sin(a),std::cos(a),std::sin(a)};
    }
    d-=arc;
    if(d<straight)return {2.f*radius,back+d,-1.f,0.f};
    const float a=(d-straight)/radius;
    return {radius*(1.f+std::cos(a)),front+radius*std::sin(a),-std::cos(a),-std::sin(a)};
}
// A pair of adjacent lids clears the wings of one PD607. The three lifts
// on each side cycle independently, 0.8 s apart, matching the mission script.
struct Bay { float open, height, outward; };
inline Bay bay(float t,int pair) noexcept {
    const float phase=t-touchdown-.8f*static_cast<float>(pair);
    const float open=ease((phase-.25f)/.72f)*(1.f-ease((phase-2.44f)/.8f));
    const float rise=ease((phase-.97f)/1.34f);
    return {open,31.8f+7.2f*rise,16.45f+1.55f*ease((phase-1.81f)/.5f)};
}
inline Flight sample(float t) noexcept {
    // Distances relative to the touchdown point. Integrate forward velocity
    // through release, coast and braking. The carrier never gets a brake term.
    const float plane=speed*(t-ignition-.5f*brake);
    float ship=plane,h=altitude;
    if(t>release) {
        const float fall=(std::min)(coast,t-release);
        h-=.5f*gravity*fall*fall;
    }
    if(t>ignition) {
        const float remaining=std::clamp(touchdown-t,0.f,brake);
        ship=-.5f*speed/brake*remaining*remaining;
        h=.5f*descentSpeed/brake*remaining*remaining;
    }
    const float stow=ease((t-touchdown-1.f)/2.4f);
    return {plane,ship,h,ease((t-8.f)/2.f)*(1.f-ease((t-touchdown-3.f)/2.f)),
            ease((t-10.f)/3.2f)*(1.f-stow),
            ease((t-ignition)/.25f)*(1.f-ease((t-touchdown+.15f)/.75f)),
            1.f-ease((t-release)/1.25f)};
}
}
