#pragma once
#include "combined_arms_logic.h"
#include <cmath>

// Game-thread snapshots only. The landship DLL supplies values, never actor pointers.
namespace crew::fleetescort {
struct Hull { float x,z,fx,fz; };
struct Slot { int lane=-1; float across=0,along=0; };
inline Hull hulls[3]{};
inline bool enabled=false;
constexpr float centre(int i) noexcept {return i==0 ? 0.f : i==1 ? -940.f : 940.f;}
constexpr float landing(int i) noexcept {return combined_arms::kFrontZ-(i==0 ? 690.f : 585.f);}

// End of the mission-owned retreat/relief route. The line abreast never crosses
// the carrier's footprint. Reserve ranks have their own positions behind it.
inline Slot Station(const float* pos,bool foot) noexcept {
    Slot best{};
    float error=foot ? 42.f : 24.f;
    for(int lane=0;lane<3;++lane) {
        const float x=pos[0]-centre(lane),z=pos[2]-landing(lane);
        if(std::fabs(x)>335.f)continue;
        for(int j=0;j<(foot ? 6 : 18);++j) {
            const float side=(j%2 ? -1.f : 1.f);
            const float across=side*(foot ? 126.f : 166.f+29.f*((j%9)/2));
            const float along=foot ? 120.f-113.f*(j/2) : (j<9 ? 164.f : -80.f)-47.f*((j%9)/2);
            const float miss=std::fabs(x-across)+std::fabs(z-along);
            if(miss<error){error=miss;best={lane,across,along};}
        }
    }
    return best;
}
inline bool Goal(const Slot& slot,float* at) noexcept {
    if(!enabled || slot.lane<0 || slot.lane>=3)return false;
    const Hull& h=hulls[slot.lane];
    if(!(h.fx*h.fx+h.fz*h.fz>.9f))return false;
    at[0]=h.x+slot.across*h.fz+slot.along*h.fx;
    at[2]=h.z-slot.across*h.fx+slot.along*h.fz;
    return true;
}
}
