#pragma once
#include "landship_layout.h"
#include <algorithm>
#include <cmath>

// How the land battleship's thirteen turrets train and elevate. Pure geometry on
// the measured table, so tests can walk every bearing without the game.
// Mount frame: +Z the way the turret is stowed, +Y up, positive yaw turns +Z to +X.
namespace landship::guns {
constexpr float kDegree=3.14159265f/180.f;
struct Pose { float yaw,up; };           // degrees
struct Rate { float yaw,up,aligned; };   // degrees per step, and how close counts as on target
struct Vec { float x,y,z; };

inline Rate rate(int gun) noexcept {
    return gun<3 ? Rate{.32f,.28f,1.f} : gun<7 ? Rate{.9f,.8f,1.5f} : Rate{2.6f,2.2f,3.f};
}
inline float wrap(float yaw) noexcept {
    yaw=std::fmod(yaw+180.f,360.f);
    return yaw<0.f ? yaw+180.f : yaw-180.f;
}
// The lowest elevation with the barrels and the line of fire clear of the ship.
// The table holds whole bearings. The line between the highest of three around
// each end is above both ends and has no steps for a gun to tremble on.
inline float floorAt(int gun,float yaw) noexcept {
    constexpr int n=layout::bearings;
    const auto high=[&](int i) {
        const auto& row=layout::lowest[gun];
        return static_cast<float>((std::max)({row[(i+n-1)%n],row[i%n],row[(i+1)%n]}));
    };
    const float at=(yaw<0.f ? yaw+360.f : yaw)*(n/360.f);
    const int low=static_cast<int>(at);
    const float between=at-static_cast<float>(low);
    return high(low)*(1.f-between)+high(low+1)*between;
}
inline Pose stowed(int gun) noexcept { return {0.f,(std::max)(0.f,floorAt(gun,0.f))}; }

// The battery stores its aim as a quaternion. Yaw first, then elevation about
// the turned axle, so that it reads back without a loss.
inline void encode(const Pose& p,float* q) noexcept {
    const float y=p.yaw*kDegree*.5f,u=p.up*kDegree*.5f;
    q[0]=-std::cos(y)*std::sin(u);q[1]=std::sin(y)*std::cos(u);
    q[2]=std::sin(y)*std::sin(u);q[3]=std::cos(y)*std::cos(u);
}
inline Pose decode(const float* q) noexcept {
    const float x=2.f*(q[0]*q[2]+q[3]*q[1]),y=2.f*(q[1]*q[2]-q[3]*q[0]),z=1.f-2.f*(q[0]*q[0]+q[1]*q[1]);
    return {std::atan2(x,z)/kDegree,std::asin(std::clamp(y,-1.f,1.f))/kDegree};
}

// Where a point in the mount frame lies, seen from the trunnions.
inline Pose toward(int gun,const Vec& p) noexcept {
    const auto& g=layout::guns[gun];
    const float flat=std::hypot(p.x,p.z);
    const float yaw=std::atan2(p.x,p.z)/kDegree;
    return {yaw,std::atan2(p.y-g.up,(std::max)(.01f,flat-g.forward))/kDegree};
}
inline bool reachable(int gun,const Vec& p) noexcept {
    const auto& g=layout::guns[gun];
    if(std::hypot(p.x,p.z)<g.forward+g.length)return false;
    const Pose want=toward(gun,p);
    return want.up>=floorAt(gun,want.yaw) && want.up<=g.high;
}

struct Segment { Vec a,b; float radius; };
// The space the barrels fill, in the hull's own frame.
inline Segment barrel(int gun,const Pose& pose,float side) noexcept {
    const auto& g=layout::guns[gun];
    const float s=std::sin(pose.yaw*kDegree),c=std::cos(pose.yaw*kDegree);
    const float up=std::sin(pose.up*kDegree),out=std::cos(pose.up*kDegree);
    const float across=side*layout::acrossShip[gun],facing=g.facing;
    const auto place=[&](float along) {
        const float z=g.forward+along*out,y=g.up+along*up;
        return Vec{g.x+facing*(across*c+z*s),g.y+y,g.z+facing*(z*c-across*s)};
    };
    return {place(0.f),place(g.length),g.radius};
}
inline float distance(const Segment& p,const Segment& q) noexcept {
    const auto sub=[](const Vec& a,const Vec& b){return Vec{a.x-b.x,a.y-b.y,a.z-b.z};};
    const auto dot=[](const Vec& a,const Vec& b){return a.x*b.x+a.y*b.y+a.z*b.z;};
    const Vec u=sub(p.b,p.a),v=sub(q.b,q.a),w=sub(p.a,q.a);
    const float a=dot(u,u),b=dot(u,v),c=dot(v,v),d=dot(u,w),e=dot(v,w);
    const float det=a*c-b*b;
    float s=det>1e-6f ? std::clamp((b*e-c*d)/det,0.f,1.f) : 0.f;
    const float t=std::clamp((b*s+e)/c,0.f,1.f);
    s=std::clamp((b*t-d)/a,0.f,1.f);
    const Vec gap{w.x+s*u.x-t*v.x,w.y+s*u.y-t*v.y,w.z+s*u.z-t*v.z};
    return std::sqrt(dot(gap,gap))-p.radius-q.radius;
}
struct Turret { Pose pose{}; bool standing=false; };
// Air between this gun's barrels and those of every other turret still standing.
inline float clearance(int gun,const Pose& pose,const Turret* all) noexcept {
    float best=1000.f;
    for(int other=0;other<layout::gunCount;++other) {
        if(other==gun || !all[other].standing)continue;
        const auto& a=layout::guns[gun];
        const auto& b=layout::guns[other];
        const float reach=a.forward+a.length+b.forward+b.length+12.f;
        if(std::abs(a.x-b.x)>reach || std::abs(a.z-b.z)>reach)continue;
        for(float mine:{-1.f,1.f})for(float theirs:{-1.f,1.f})
            best=(std::min)(best,distance(barrel(gun,pose,mine),barrel(other,all[other].pose,theirs)));
    }
    return best;
}

// One simulation step towards `want`. The gun climbs before it swings over
// something, never drops below the free elevation of the bearing it is on, and
// gives way to another turret's barrels.
inline Pose step(int gun,Pose now,Pose want,const Turret* all) noexcept {
    constexpr float air=.6f;
    const auto& g=layout::guns[gun];
    const Rate r=rate(gun);
    now.up=std::clamp(now.up,floorAt(gun,now.yaw),g.high);
    const float turn=wrap(want.yaw-now.yaw);
    float target=(std::max)(want.up,floorAt(gun,want.yaw));
    // Look as far along the way as the climb needs.
    const float sign=turn<0.f ? -1.f : 1.f;
    for(float ahead=0.f;ahead<=(std::min)(std::abs(turn),14.f);ahead+=1.f)
        target=(std::max)(target,floorAt(gun,wrap(now.yaw+sign*ahead)));
    target=(std::min)(target,g.high);
    const auto towards=[](float from,float to,float most) {return from+std::clamp(to-from,-most,most);};
    const auto legal=[&](Pose p) {
        p.up=(std::max)(p.up,floorAt(gun,p.yaw));
        // A floor that rises faster than the gun can climb holds the turn instead.
        return p.up-now.up<=r.up+.001f && p.up<=g.high ? p : Pose{now.yaw,towards(now.up,target,r.up)};
    };
    const float before=clearance(gun,now,all);
    const auto clear=[&](const Pose& p) {
        const float after=clearance(gun,p,all);
        return after>=air || after>=before;
    };
    const Pose turned=legal({wrap(now.yaw+std::clamp(turn,-r.yaw,r.yaw)),towards(now.up,target,r.up)});
    if(clear(turned))return turned;
    const Pose climb=legal({now.yaw,towards(now.up,g.high,r.up)});
    return clear(climb) ? climb : now;
}
} // namespace landship::guns
