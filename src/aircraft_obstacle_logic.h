#pragma once
// What an aircraft's obstacle ray (heli.cpp AircraftObstacleRay) flies around among the objects it meets (pure:
// tests/aircraft_obstacle_test.cpp): a giant is the body the ray met measured whole, its world box (body_box.cpp
// BodyWorldBox: the box the game's own heli check measures, 0x64FC1A), its widest side kBigBody or more. Not how far the
// hit lies from its object's root (the old guess): there is no one size field across the enemy families
// (docs/re/gravity-re.md: Humanoid's capsule fixed in code, Insect's from its SGO's CollisionSetting, Monster's fixed), the
// body itself is what the jet would hit (docs/re/havok-group-filter-re.md §2).
#include <cstdint>

namespace crew {
namespace obstacle {

constexpr float kBigBody=12.0f;   // m: a body this wide on any side is a giant (an Erginus's leg, a frog, a mothership's hull)

// `box` min xyz then max xyz.
inline bool BigBox(const float* box,float least=kBigBody) noexcept {
    float widest=0.0f;
    for(int k=0;k<3;++k) {
        const float side=box[3+k]-box[k];
        if(!(side==side) || side<0.0f)return false;   // NaN or inside out: not measured
        if(side>widest)widest=side;
    }
    return widest>=least;
}

// The map query also sees moving platforms (MovingFortress mode 0, layer 17).
// Keep static map geometry out of the moving-hull path: a planned run already knows that floor.
template<class Ray, class Moving>
float NearestHull(float objectDistance,float* hit,Ray mapRay,Moving moving) noexcept {
    float point[3]{};
    std::uint32_t body=0;
    const float distance=mapRay(point,&body);
    if(distance>=0.f && (objectDistance<0.f || distance<objectDistance) && moving(body)) {
        for(int k=0;k<3;++k)hit[k]=point[k];
        return distance;
    }
    return objectDistance;
}

// A jet trapped against a moving hull saw alternating wall normals and
// kept steering back into the same recess. Only after a repeated actual
// block: find a clear climbing direction, favouring the side it came from.
// A ray from inside a shell can miss. In that case require another
// confirmed stall before accepting an exit. Ordinary flight never probes.
enum class Exit { climb,lower,shallow };
constexpr float kProbe=180.f,kShallowDrop=27.f;
struct Escape {
    std::uint64_t blockedAt=0,until=0;
    unsigned consecutive=0;
    float into[2]{},direction[3]{},start[3]{};
    bool tracked=false,shallow=false;
};
// A shallow exit may not extend a 2.5-second steering goal past the
// distance checked or the projected vertical drop, even at full speed.
inline bool Active(Escape& e,const float* pos,std::uint64_t ms) noexcept {
    if(ms>=e.until)return false;
    if(!e.shallow)return true;
    const float x=pos[0]-e.start[0],y=pos[1]-e.start[1],z=pos[2]-e.start[2];
    if(y>-kShallowDrop && x*x+y*y+z*z<kProbe*kProbe)return true;
    e.until=ms;
    return false;
}
// A craft can be blocked by an overhang, not only a vertical wall.
// A recent failed climb in this same small area permits a shallow
// descending search. Altitude and clearance are checked by the caller.
inline bool TryLower(const Escape& e,const float* pos,std::uint64_t ms) noexcept {
    if(!e.tracked || ms<e.until || ms-e.until>3000 || e.direction[1]<=0)return false;
    const float dx=pos[0]-e.start[0],dz=pos[2]-e.start[2];
    return dx*dx+dz*dz<90.f*90.f && pos[1]-e.start[1]<35.f;
}
inline Exit Route(const Escape& e,const float* pos,std::uint64_t ms,float clearance,bool stalled,bool drone) noexcept {
    if(!stalled || !(clearance>=120.f) || !TryLower(e,pos,ms))return Exit::climb;
    if(clearance>=180.f)return Exit::lower;
    return drone ? Exit::shallow : Exit::climb;
}
template<class Probe> bool Blocked(Escape& e,const float* normal,std::uint64_t ms,Probe probe,bool stalled=false,
                                  Exit route=Exit::climb,const float* pos=nullptr) noexcept {
    if(e.until>ms && (!pos || Active(e,pos,ms)))return true;
    if(route==Exit::shallow && !pos)return false;
    const bool repeated=e.blockedAt && ms>=e.blockedAt && ms-e.blockedAt<=1500;
    e.blockedAt=ms;
    if(!repeated){e.consecutive=1;e.into[0]=normal[0];e.into[1]=normal[2];return false;}
    ++e.consecutive;
    constexpr float directions[][2]={{1,0},{.70710678f,.70710678f},{0,1},{-.70710678f,.70710678f},
        {-1,0},{-.70710678f,-.70710678f},{0,-1},{.70710678f,-.70710678f}};
    bool nearHull=false;
    int best=-1;
    float h=0,vertical=0;
    const auto search=[&](Exit path) noexcept {
        const bool lower=path!=Exit::climb;
        h=path==Exit::shallow ? .988686f : lower ? .9539392f : .8f;
        vertical=path==Exit::shallow ? -kShallowDrop/kProbe : lower ? -.3f : .6f;
        nearHull=false;
        float score=-1e9f;
        for(int i=0;i<8;++i) {
            const float* d=directions[i];
            const float heading[]={d[0]*h,vertical,d[1]*h};
            float hull=-1;
            const float clear=probe(heading,hull);
            if(hull>=0 && hull<60)nearHull=true;
            if(!(clear>=(lower ? kProbe : 60.f)))continue;
            const float rank=clear-30*(d[0]*e.into[0]+d[1]*e.into[1])-15*(d[0]*normal[0]+d[1]*normal[2]);
            if(rank>score){best=i;score=rank;}
        }
    };
    search(route);
    if(best<0 && route==Exit::shallow) {
        // The extra route must not cost the original climb option.
        route=Exit::climb;
        search(route);
    }
    if(!nearHull && e.consecutive<3)return false;
    e.blockedAt=0;e.consecutive=0;
    if((!nearHull && !stalled) || best<0)return false;
    e.shallow=route==Exit::shallow;
    e.tracked=pos!=nullptr;
    if(pos)for(int i=0;i<3;++i)e.start[i]=pos[i];
    e.direction[0]=directions[best][0]*h;e.direction[1]=vertical;e.direction[2]=directions[best][1]*h;
    e.until=ms+2500;
    return true;
}

}  // namespace obstacle
}  // namespace crew
