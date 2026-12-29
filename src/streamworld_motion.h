// Continuous high-speed motion in world metres. One displacement is
// not a speed. Match a short sequence against both the current step
// and the preceding one (the native pose is read before a queued warp).
#pragma once
#include "streamworld_logic.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::streamworld::motion {
constexpr double kFast=1000.;
inline bool Ordinary(double step,double dt,bool wasFast) noexcept {
    return !wasFast && dt>0. && dt<1. && step<kFast*dt;
}
class Trail {
    struct Step {double east,north,dt,previous;};
    Step recent_[4]{};
    unsigned count_=0;
    double last_=0.;
    bool Match(bool lag,double& east,double& north) const noexcept {
        double seconds=0.,dx=0.,dz=0.;
        for(unsigned i=0;i<count_;++i) {
            const auto& r=recent_[i];
            const double duration=lag ? r.previous : r.dt;
            if(!(duration>0. && duration<=.125))return false;
            dx+=r.east;dz+=r.north;seconds+=duration;
        }
        const auto speed=std::hypot(dx,dz)/seconds;
        if(!(speed>=kFast && speed<=16384.))return false;
        dx/=seconds;dz/=seconds;
        for(unsigned i=0;i<count_;++i) {
            const auto& r=recent_[i];
            const double span=lag ? r.previous : r.dt;
            if(std::hypot(r.east-dx*span,r.north-dz*span)>.18*speed*span+.25 ||
               std::abs(r.east*dz-r.north*dx)>.12*speed*std::hypot(r.east,r.north))return false;
        }
        east=dx;north=dz;
        return true;
    }
public:
    bool confirmed=false;
    bool Push(double dx,double dz,double dt,double& east,double& north) noexcept {
        east=north=0.;confirmed=false;
        const auto distance=std::hypot(dx,dz);
        if(!std::isfinite(distance) || !(dt>=0. && dt<=.125)) {
            count_=0;last_=0.;return false;
        }
        if(distance<=.01) {
            // A duplicate timestamp with no movement is not an
            // independent sample. A real stop cancels the lead.
            if(dt>0.)count_=0;
            last_=dt;
            return false;
        }
        if(distance>16384.*(std::max)(dt,last_)+.25) {
            count_=0;last_=dt;return false;
        }
        if(count_==4){for(int i=1;i<4;++i)recent_[i-1]=recent_[i];--count_;}
        recent_[count_++]={dx,dz,dt,last_};last_=dt;
        if(count_>=3)confirmed=Match(false,east,north) || Match(true,east,north);
        return confirmed;
    }
};

// Exact grid crossings in time order, including a brief crossing of a
// sliver before an oblique corner. Only speculative requests are added.
// The live units, camera, contact and weapon lanes keep their priority.
template<class Request>
unsigned Lead(double x,double z,double vx,double vz,const Window& window,Request&& request) {
    if(!std::isfinite(x+z+vx+vz) || !(std::hypot(vx,vz)>=kFast))return 0;
    auto current=BlockOf(x,z);
    if(!InWindow(window,current))return 0;
    const int sx=vx>0 ? 1 : -1,sz=vz>0 ? 1 : -1;
    const double stepX=vx ? kBlock/std::abs(vx) : INFINITY;
    const double stepZ=vz ? kBlock/std::abs(vz) : INFINITY;
    double tx=vx ? (BlockOriginX(current)+(vx>0 ? kBlock : 0.)-x)/vx : INFINITY;
    double tz=vz ? (BlockOriginZ(current)+(vz>0 ? kBlock : 0.)-z)/vz : INFINITY;
    unsigned count=0;
    while(count<12) {
        const double enter=(std::min)(tx,tz);
        if(enter>.8)break;
        if(tx==enter){current.x+=sx;tx+=stepX;}
        if(tz==enter){current.z+=sz;tz+=stepZ;}
        if(!InWindow(window,current))break;
        request(current,count++);
    }
    return count;
}
} // namespace crew::streamworld::motion
