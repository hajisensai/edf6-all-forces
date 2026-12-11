#pragma once
#include <algorithm>
#include <cmath>

namespace landship {
constexpr float release=12.f, ignition=15.f, touchdown=24.f, speed=36.f, altitude=108.f;
struct Flight { float plane, ship, height, covers, swing, flame, cable; };
inline float ease(float x) noexcept {
    x=std::clamp(x,0.f,1.f);
    return x*x*(3.f-2.f*x);
}
inline Flight sample(float t) noexcept {
    // Distances relative to the touchdown point. Integrate forward velocity
    // through release, coast and braking. The carrier never gets a brake term.
    const float plane=speed*(t-ignition-4.5f);
    float ship=plane,h=altitude;
    if(t>release) {
        const float fall=(std::min)(3.f,t-release);
        h-=3.f*fall*fall;
    }
    if(t>ignition) {
        const float remaining=std::clamp(touchdown-t,0.f,9.f);
        ship=-2.f*remaining*remaining;
        h=remaining*remaining;
    }
    const float stow=ease((t-25.f)/2.4f);
    return {plane,ship,h,ease((t-8.f)/2.f)*(1.f-ease((t-27.f)/2.f)),
            ease((t-10.f)/3.2f)*(1.f-stow),
            ease((t-ignition)/.52f)*(1.f-ease((t-23.6f)/1.1f)),
            1.f-ease((t-release)/1.25f)};
}
}
