#pragma once
#include "barrage_plan.h"
#include "ground_snap.h"
#include <cmath>

namespace crew::barrage {
// Never replace a roof, wall, cave or another real collision. A miss on
// an unloaded outer tile can still be forecast from the surface that its
// height field will publish (with all the room's edits applied).
template<class Ray,class Sample>
inline float PlanHeight(float x,float z,float y,Ray ray,Sample sample) noexcept {
    float at[3]={x,y,z};
    if(groundsnap::Over(at,0.f,groundsnap::Lay::put,2500.f,1500.f,ray))return at[1];
    float ground=0;
    return sample(x,z,ground) && std::isfinite(ground) ? ground : y;
}

// One circular request for a whole strike, including the outermost
// bomblet's actual blast radius. Use the same list on a receiving peer.
// The hold is independent from the round's own flight and damage logic.
inline float Footprint(const float* centre,const Round* rounds,int count) noexcept {
    float radius=256.f;
    for(int i=0;i<count;++i) {
        const auto& r=rounds[i];
        const float distance=std::hypot(r.to[0]-centre[0],r.to[2]-centre[2]);
        const float edge=distance+std::fmax(r.size,r.blast);
        if(std::isfinite(edge))radius=std::fmax(radius,edge);
    }
    // The game planner uses double precision for tile intersection.
    return std::ceil(radius)+.05f;
}
} // namespace crew::barrage
