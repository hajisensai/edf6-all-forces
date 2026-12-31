#pragma once
#include "plume_material.h"
#include <algorithm>
#include <cmath>

namespace crew::burrow {
enum class Phase { entering, moving, warning, rising, done };
struct Point { float x,y,z; };
struct Route {
    Point at{};
    float surface=0,dx=0,dz=0,left=0,depth=0;
    int material=-1, ticks=0;
    bool hard=false;
    Phase phase=Phase::entering;
    int phaseStep=0;
};
inline bool Allows(int surface,bool hard) noexcept {
    return surface==plume::kSoil || surface==plume::kGrass || surface==plume::kSand ||
           (hard && (surface==plume::kConcrete || surface==plume::kPaving));
}
inline bool Start(Route& r,Point from,Point target,float radius,int surface,bool hard) noexcept {
    const float x=target.x-from.x,z=target.z-from.z,d=std::sqrt(x*x+z*z);
    if(!Allows(surface,hard) || !(d>16.f && d<125.f) || !(radius>.1f && radius<4.f) ||
       !(std::fabs(target.y-from.y)<24.f))return false;
    r={from,from.y,x/d,z/d,d-4.f,2.f*radius+1.f,surface,0,hard,Phase::entering};
    return true;
}
// Count only ants that passed all pre-survey filters. Carry an ordinal, never
// an object, across walks. A shortened list wraps at the end just like a full one.
struct ScanRound {
    unsigned skip=0,visited=0,probes=0,starts=0;
    bool stop=false;
    unsigned NextCursor() const noexcept { return stop ? visited : 0; }
    template<class Survey>
    bool TryStart(Route& route,Point from,Point target,float radius,bool hard,Survey survey) noexcept {
        if(stop || ++visited<=skip)return false;
        if(++probes==24)stop=true;
        // Distinct ants in the same cell can stand on different surfaces.
        const float startY=from.y;
        const int material=survey(from.x,from.z,from.y);
        return material>=0 && std::fabs(startY-from.y)<.5f && Start(route,from,target,radius,material,hard);
    }
    void Started() noexcept { if(++starts==2)stop=true; }
};
// Positions are feet. The native controller holds the centre of its sphere.
// Each attempted step samples the next patch before changing either coordinate.
template<class Survey>
void Step(Route& r,Survey survey) noexcept {
    constexpr float advance=.3f;
    ++r.ticks;++r.phaseStep;
    switch(r.phase) {
    case Phase::entering:
        r.at.y=(std::max)(r.at.y-.13f,r.surface-r.depth);
        if(r.at.y<=r.surface-r.depth){r.phase=Phase::moving;r.phaseStep=0;}
        break;
    case Phase::moving: {
        float floor=r.surface;
        const float x=r.at.x+advance*r.dx,z=r.at.z+advance*r.dz;
        const int material=survey(x,z,floor);
        if(r.left<advance || !Allows(material,r.hard) || !(std::fabs(floor-r.surface)<=.45f)) {
            r.phase=Phase::warning;r.ticks=0;r.phaseStep=0;break;
        }
        r.left-=advance;
        r.at={x,floor-r.depth,z};
        r.surface=floor;r.material=material;
        break;
    }
    case Phase::warning:
        if(r.ticks>=60){r.phase=Phase::rising;r.phaseStep=0;}
        break;
    case Phase::rising:
        r.at.y=(std::min)(r.at.y+.2f,r.surface);
        if(r.at.y>=r.surface)r.phase=Phase::done;
        break;
    case Phase::done: break;
    }
}
// A local pose on top of the currently playing native gait. Pivot at the
// centre of the cling sphere so the head bites into the surface first.
struct DigPose { float pitch=0,roll=0,heave=0; };
inline float Ease(float u) noexcept {
    u=(std::clamp)(u,0.f,1.f);
    return u*u*(3.f-2.f*u);
}
inline DigPose Digging(const Route& r,float radius) noexcept {
    if(r.phase==Phase::done)return {};
    const float buried=Ease((r.surface-r.at.y)/r.depth);
    const float t=static_cast<float>(r.phaseStep);
    const float push=std::sin(t*.65f);
    float pitch=0,weight=1;
    switch(r.phase) {
    case Phase::entering:
        weight=Ease(t/6.f);
        pitch=-1.13f*weight*(1.f-buried);break;
    case Phase::moving:
        weight=1.f-Ease(t/8.f);break;
    case Phase::warning:
        weight=Ease(t/60.f);
        pitch=weight*1.21f;break;
    case Phase::rising:
        weight=buried;
        pitch=1.21f*buried;break;
    case Phase::done: break;
    }
    return {pitch+.14f*push*weight,.16f*std::sin(t*.325f)*weight,.09f*radius*weight*push};
}
inline void PoseBody(float* matrix,DigPose pose,float radius) noexcept {
    const float cp=std::cos(pose.pitch),sp=std::sin(pose.pitch);
    const float cr=std::cos(pose.roll),sr=std::sin(pose.roll);
    for(int k=0;k<3;++k) {
        const float right=matrix[k],up=matrix[4+k],front=matrix[8+k];
        const float tilt=up*cp-front*sp;
        matrix[k]=right*cr+tilt*sr;
        matrix[4+k]=tilt*cr-right*sr;
        matrix[8+k]=up*sp+front*cp;
        matrix[12+k]+=radius*(up-matrix[4+k])+pose.heave*up;
    }
}
} // namespace crew::burrow
