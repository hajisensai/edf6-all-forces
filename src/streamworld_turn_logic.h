// Whether a tank that is not still turns on the spot or slides (src/streamworld.cpp DropStep; docs/re/streamworld-re.md §14.9): an
// empty stock tank keeps turning round a point kArm ahead of its hull's origin, so the origin alone moves 5 cm in half a second
// while nothing carries the tank anywhere. No game, no Windows: tools/streamworld_shift_check.cpp drives it.
#pragma once
#include <cmath>
#include <cstddef>

namespace swturn {
constexpr double kArm=1.05;          // m ahead of the origin (streamworld_shift_analyze.py TANK_ARM; the traces: 1.04..1.17)
constexpr double kMostArmOff=0.15;   // m the measured point may be from there
constexpr double kLeastTurn=0.17;    // rad in the window: under it the point is not determined
constexpr double kMostOff=0.005;     // m an origin may be off the circle: what `still` allows as well
struct Pose { double x=0,z=0,yaw=0; };   // yaw: ahead is (sin, cos), right (cos, -sin)
struct Turn {
    double turned=0;                 // rad, net, whole turns counted
    double right=NAN,ahead=NAN;      // the one point of the hull that stands still, from its origin
    double off=NAN;                  // the farthest that point is from its own mean over the poses
};
// The point of the hull whose place changes least over the poses (least squares: P + right*R + ahead*F the same in all). A hull that
// slides without turning has none; one that slides while it turns has one it is far off.
template<class It> Turn Fit(It begin,It end) noexcept {
    Turn t;
    double n=0,mx=0,mz=0,ms=0,mc=0,last=0;
    for(It i=begin;i!=end;++i) {
        if(n>0)t.turned+=std::remainder(i->yaw-last,6.283185307179586);
        last=i->yaw;
        mx+=i->x;mz+=i->z;ms+=std::sin(i->yaw);mc+=std::cos(i->yaw);n+=1;
    }
    if(n<3)return t;
    mx/=n;mz/=n;ms/=n;mc/=n;
    double spread=0,r=0,f=0;
    for(It i=begin;i!=end;++i) {
        const double x=i->x-mx,z=i->z-mz,s=std::sin(i->yaw)-ms,c=std::cos(i->yaw)-mc;
        spread+=s*s+c*c;
        r-=x*c-z*s;
        f-=x*s+z*c;
    }
    if(!(spread>1e-9))return t;
    t.right=r/spread;t.ahead=f/spread;
    t.off=0;
    for(It i=begin;i!=end;++i) {
        const double x=i->x-mx,z=i->z-mz,s=std::sin(i->yaw)-ms,c=std::cos(i->yaw)-mc;
        const double d=std::hypot(x+t.right*c+t.ahead*s,z-t.right*s+t.ahead*c);
        if(!(d<=t.off))t.off=d;      // a NaN stays
    }
    return t;
}
// `cosine`: of the slope it stands on, whose circle seen from above is that much narrower one way.
inline double MostOff(double cosine) noexcept { return kMostOff+kArm*(1.0-cosine); }
inline bool OnTheSpot(const Turn& t,double cosine) noexcept {
    return std::fabs(t.turned)>=kLeastTurn && std::hypot(t.right,t.ahead-kArm)<=kMostArmOff && t.off<=MostOff(cosine);
}
}  // namespace swturn
