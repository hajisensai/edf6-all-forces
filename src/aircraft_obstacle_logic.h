#pragma once
// What an aircraft's obstacle ray (heli.cpp AircraftObstacleRay) flies around among the objects it meets (pure:
// tests/aircraft_obstacle_test.cpp): a giant is the body the ray met measured whole, its world box (body_box.cpp
// BodyWorldBox: the box the game's own heli check measures, 0x64FC1A), its widest side kBigBody or more. Not how far the
// hit lies from its object's root (the old guess): there is no one size field across the enemy families
// (docs/re/gravity-re.md: Humanoid's capsule fixed in code, Insect's from its SGO's CollisionSetting, Monster's fixed), the
// body itself is what the jet would hit (docs/re/havok-group-filter-re.md §2).
#include <cmath>
#include <cstdint>

namespace crew {
namespace obstacle {

constexpr float kBigBody=12.0f;   // m: a body this wide on any side is a giant (an Erginus's leg, a frog, a mothership's hull)

inline bool ValidBox(const float* box) noexcept {
    if(!box)return false;
    for(int k=0;k<3;++k) {
        const float lo=box[k],hi=box[3+k];
        if(!std::isfinite(lo) || !std::isfinite(hi) || hi<lo)return false;
    }
    return true;
}

inline void UnionBox(float* dst,const float* add) noexcept {
    if(!ValidBox(add))return;
    for(int k=0;k<3;++k) {
        if(add[k]<dst[k])dst[k]=add[k];
        if(add[3+k]>dst[3+k])dst[3+k]=add[3+k];
    }
}

inline bool BoxesNear(const float* a,const float* b,float margin) noexcept {
    if(!ValidBox(a) || !ValidBox(b))return false;
    for(int k=0;k<3;++k)
        if(a[3+k]+margin<b[k] || b[3+k]+margin<a[k])return false;
    return true;
}

// `box` min xyz then max xyz.
inline bool BigBox(const float* box,float least=kBigBody) noexcept {
    if(!ValidBox(box))return false;
    float widest=0.0f;
    for(int k=0;k<3;++k) {
        const float side=box[3+k]-box[k];
        if(side>widest)widest=side;
    }
    return widest>=least;
}

// A 3D obstacle hit along an aircraft ray: surface point, outward normal (facing the aircraft), full world AABB, owner identity.
struct HullHit {
    float point[3]{};
    float normal[3]{};
    float box[6]{};
    const void* owner=nullptr;
    bool hasNormal=false;
    bool hasBox=false;
};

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

template<class Ray, class Moving, class BoxOf>
float NearestHull(float objectDistance,HullHit& hitOut,Ray mapRay,Moving moving,BoxOf boxOf) noexcept {
    float point[3]{},normal[3]{};
    std::uint32_t body=0;
    const float distance=mapRay(point,normal,&body);
    if(distance>=0.f && (objectDistance<0.f || distance<objectDistance) && moving(body)) {
        for(int k=0;k<3;++k){hitOut.point[k]=point[k];hitOut.normal[k]=normal[k];}
        const float nlen=std::sqrt(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
        hitOut.hasNormal=std::isfinite(nlen) && nlen>0.1f;
        if(hitOut.hasNormal)for(int k=0;k<3;++k)hitOut.normal[k]/=nlen;
        hitOut.owner=nullptr;
        hitOut.hasBox=boxOf(body,hitOut.box) && ValidBox(hitOut.box);
        return distance;
    }
    return objectDistance;
}

// Trend-based 3D box obstacle avoidance: plans a clean over, under (for floating hulls), or wide tangent detour
// around the full 3D hull envelope inflated by the aircraft's radius so aircraft steer around giant shells instead of
// flying into them or pitching up into a floating ship's belly.
enum class DetourMode : std::uint8_t { none, over, under, side };

struct BoxAvoidPlan {
    DetourMode mode=DetourMode::none;
    std::int8_t side=0;
    float dir[3]{};
    float floorLift=-1e9f;
    float ceilingCap=1e9f;
    bool urgent=false;
};

inline bool RayHitsBox(const float* origin,const float* unitDir,float maxDist,const float* box,float* outDist=nullptr) noexcept {
    if(!(maxDist>0.0f) || !ValidBox(box))return false;
    float tmin=0.0f,tmax=maxDist;
    for(int i=0;i<3;++i) {
        if(std::fabs(unitDir[i])<1e-6f) {
            if(origin[i]<box[i] || origin[i]>box[3+i])return false;
            continue;
        }
        float t0=(box[i]-origin[i])/unitDir[i];
        float t1=(box[3+i]-origin[i])/unitDir[i];
        if(t0>t1){const float tmp=t0;t0=t1;t1=tmp;}
        if(t0>tmin)tmin=t0;
        if(t1<tmax)tmax=t1;
        if(tmin>tmax)return false;
    }
    if(outDist)*outDist=tmin;
    return true;
}

inline float Dist2PointToBox(const float* pos,const float* box) noexcept {
    const float dx=pos[0]<box[0] ? box[0]-pos[0] : pos[0]>box[3] ? pos[0]-box[3] : 0.0f;
    const float dz=pos[2]<box[2] ? box[2]-pos[2] : pos[2]>box[5] ? pos[2]-box[5] : 0.0f;
    return std::hypot(dx,dz);
}

inline float Dist3PointToBox(const float* pos,const float* box) noexcept {
    const float dx=pos[0]<box[0] ? box[0]-pos[0] : pos[0]>box[3] ? pos[0]-box[3] : 0.0f;
    const float dy=pos[1]<box[1] ? box[1]-pos[1] : pos[1]>box[4] ? pos[1]-box[4] : 0.0f;
    const float dz=pos[2]<box[2] ? box[2]-pos[2] : pos[2]>box[5] ? pos[2]-box[5] : 0.0f;
    return std::sqrt(dx*dx+dy*dy+dz*dz);
}

// Whether a tracked 3D hull box is still ahead of or adjacent to the aircraft's flight path.
// Uses the full inflated 3D box extent rather than a single front hit point so 200 m ships are not forgotten mid-pass.
inline bool BoxStillRelevant(const float* pos,const float* vel,const float* box,float craftRadius,bool turningAside) noexcept {
    if(!ValidBox(box))return false;
    const float pad=std::fmax(craftRadius,12.0f)+25.0f;
    const float hSpeed=std::hypot(vel[0],vel[2]);
    if(hSpeed<0.5f)return Dist3PointToBox(pos,box)<pad+140.0f;
    const float dx=vel[0]/hSpeed,dz=vel[2]/hSpeed;
    const float rx=dz,rz=-dx;   // side = +1 horizontal right vector
    const float xs[2]={box[0]-pad,box[3]+pad},zs[2]={box[2]-pad,box[5]+pad};
    float maxAlong=-1e9f,minCross=1e9f,maxCross=-1e9f;
    for(int ix=0;ix<2;++ix) {
        for(int iz=0;iz<2;++iz) {
            const float px=xs[ix]-pos[0],pz=zs[iz]-pos[2];
            const float along=px*dx+pz*dz;
            const float cross=px*rx+pz*rz;
            if(along>maxAlong)maxAlong=along;
            if(cross<minCross)minCross=cross;
            if(cross>maxCross)maxCross=cross;
        }
    }
    if(maxAlong<-std::fmax(craftRadius,15.0f))return false;
    if(!turningAside && (minCross>30.0f || maxCross<-30.0f))return false;
    if(turningAside && (minCross>pad+70.0f || maxCross<-(pad+70.0f)) && maxAlong<pad+40.0f)return false;
    return true;
}

template<class SideProbe>
BoxAvoidPlan PlanBoxAvoid(const float* pos,const float* vel,const float* want,const float* box,float craftRadius,
                          float turnRadius,float groundY,float ceilingY,float minAlt,DetourMode prevMode,
                          std::int8_t prevSide,SideProbe&& sideProbe) noexcept {
    BoxAvoidPlan plan{};
    if(!ValidBox(box))return plan;
    const float hPad=std::fmax(craftRadius,12.0f)+28.0f;
    const float vPad=std::fmax(craftRadius*0.55f,10.0f)+14.0f;
    const float keep[6]={box[0]-hPad,box[1]-vPad,box[2]-hPad,box[3]+hPad,box[4]+vPad,box[5]+hPad};
    const float speed=std::sqrt(vel[0]*vel[0]+vel[1]*vel[1]+vel[2]*vel[2]);
    float velDir[3]={want[0],want[1],want[2]};
    if(speed>=1.0f){velDir[0]=vel[0]/speed;velDir[1]=vel[1]/speed;velDir[2]=vel[2]/speed;}
    float wantDir[3]={want[0],want[1],want[2]};
    const float wLen=std::sqrt(wantDir[0]*wantDir[0]+wantDir[1]*wantDir[1]+wantDir[2]*wantDir[2]);
    if(wLen>1e-4f){wantDir[0]/=wLen;wantDir[1]/=wLen;wantDir[2]/=wLen;}
    else {wantDir[0]=velDir[0];wantDir[1]=velDir[1];wantDir[2]=velDir[2];}
    float midDir[3]={velDir[0]+wantDir[0],velDir[1]+wantDir[1],velDir[2]+wantDir[2]};
    const float mLen=std::sqrt(midDir[0]*midDir[0]+midDir[1]*midDir[1]+midDir[2]*midDir[2]);
    if(mLen>1e-4f){midDir[0]/=mLen;midDir[1]/=mLen;midDir[2]/=mLen;}
    else {midDir[0]=velDir[0];midDir[1]=velDir[1];midDir[2]=velDir[2];}

    const float safeTurn=turnRadius>50.0f ? turnRadius : 50.0f;
    float lookSpan=std::fmax(speed*6.0f,safeTurn*1.6f+hPad);
    if(lookSpan<140.0f)lookSpan=140.0f;
    if(lookSpan>1500.0f)lookSpan=1500.0f;

    float velDist=1e9f,wantDist=1e9f,midDist=1e9f;
    const bool velHit=RayHitsBox(pos,velDir,lookSpan,keep,&velDist);
    const bool wantHit=RayHitsBox(pos,wantDir,lookSpan,keep,&wantDist);
    const bool midHit=RayHitsBox(pos,midDir,lookSpan,keep,&midDist);
    const bool insideNear=Dist3PointToBox(pos,keep)<15.0f;
    if(!velHit && !wantHit && !midHit && !insideNear)return plan;

    float refH[2]={vel[0],vel[2]};
    float refLen=std::hypot(refH[0],refH[1]);
    if(refLen<1.0f){refH[0]=wantDir[0];refH[1]=wantDir[2];refLen=std::hypot(refH[0],refH[1]);}
    if(refLen<1e-4f){refH[0]=0.0f;refH[1]=1.0f;}
    else {refH[0]/=refLen;refH[1]/=refLen;}

    float wantH[2]={wantDir[0],wantDir[2]};
    const float wantHLen=std::hypot(wantH[0],wantH[1]);
    if(wantHLen>1e-4f){wantH[0]/=wantHLen;wantH[1]/=wantHLen;}
    else {wantH[0]=refH[0];wantH[1]=refH[1];}

    const float dHoriz=Dist2PointToBox(pos,keep);
    const float underFloor=(groundY>-1e8f ? groundY : 0.0f)+minAlt+std::fmax(craftRadius*0.4f,8.0f);

    float bestCost=1e9f;
    auto consider=[&](float cost,DetourMode mode,std::int8_t side,const float* dir,float floorLift,float ceilingCap) noexcept {
        if(!(cost<bestCost))return;
        bestCost=cost;
        plan.mode=mode;plan.side=side;plan.floorLift=floorLift;plan.ceilingCap=ceilingCap;
        const float dl=std::sqrt(dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2]);
        if(dl>1e-4f){plan.dir[0]=dir[0]/dl;plan.dir[1]=dir[1]/dl;plan.dir[2]=dir[2]/dl;}
        else {plan.dir[0]=refH[0];plan.dir[1]=0.0f;plan.dir[2]=refH[1];}
    };

    // 1. Climb over the top (or stay above if already over the roof).
    if(keep[4]<=ceilingY-25.0f) {
        const float rise=keep[4]-pos[1];
        if(rise<=0.0f) {
            const float dir[3]={wantH[0],wantDir[1]>0.0f ? wantDir[1] : 0.0f,wantH[1]};
            const float cost=5.0f-(prevMode==DetourMode::over ? 25.0f : 0.0f);
            consider(cost,DetourMode::over,0,dir,keep[4],1e9f);
        } else if(dHoriz>5.0f) {
            const float maxArc=dHoriz<safeTurn ? safeTurn-std::sqrt(std::fmax(0.0f,safeTurn*safeTurn-dHoriz*dHoriz)) : dHoriz;
            if(rise<=maxArc*0.72f && rise/dHoriz<=0.65f) {
                float slope=1.25f*rise/std::hypot(rise,dHoriz);
                if(slope<0.12f)slope=0.12f;
                if(slope>0.75f)slope=0.75f;
                const float hKeep=std::sqrt(std::fmax(0.0f,1.0f-slope*slope));
                const float dir[3]={refH[0]*hKeep,slope,refH[1]*hKeep};
                const float cost=rise*2.5f+(wantDir[1]<-0.1f ? 40.0f : 0.0f)-(prevMode==DetourMode::over ? 35.0f : 0.0f);
                consider(cost,DetourMode::over,0,dir,keep[4],1e9f);
            }
        }
    }

    // 2. Pass under a floating hull when there is ample clearance above the terrain.
    if(keep[1]>=underFloor+15.0f) {
        const float drop=pos[1]-keep[1];
        if(drop<=0.0f) {
            const float vy=wantDir[1]<0.0f ? wantDir[1] : 0.0f;
            const float dir[3]={wantH[0],vy,wantH[1]};
            const float cost=4.0f-(prevMode==DetourMode::under ? 30.0f : 0.0f);
            consider(cost,DetourMode::under,0,dir,-1e9f,keep[1]);
        } else if(keep[1]>=underFloor+30.0f && dHoriz>15.0f && drop<=dHoriz*0.42f && drop<=65.0f) {
            float slope=1.2f*drop/std::hypot(drop,dHoriz);
            if(slope<0.12f)slope=0.12f;
            if(slope>0.45f)slope=0.45f;
            const float hKeep=std::sqrt(std::fmax(0.0f,1.0f-slope*slope));
            const float dir[3]={refH[0]*hKeep,-slope,refH[1]*hKeep};
            const float cost=drop*2.8f+25.0f-(prevMode==DetourMode::under ? 35.0f : 0.0f);
            consider(cost,DetourMode::under,0,dir,-1e9f,keep[1]);
        }
    }

    // 3. Lateral tangent left (-1) and right (+1) around the inflated box.
    const float rx=refH[1],rz=-refH[0];
    float sideReach=dHoriz+std::hypot(keep[3]-keep[0],keep[5]-keep[2])*0.5f+120.0f;
    if(sideReach>lookSpan)sideReach=lookSpan;
    if(sideReach<160.0f)sideReach=160.0f;

    // Slight turn-arc pad when outside the padded box so curved banking arcs clear wide saucer corners.
    const float arcPad=std::fmin(safeTurn*0.22f,80.0f);
    const float wide[6]={keep[0]-arcPad,keep[1],keep[2]-arcPad,keep[3]+arcPad,keep[4],keep[5]+arcPad};
    const float* tanBox=Dist2PointToBox(pos,wide)>1.0f ? wide : keep;
    const bool insideXZ=Dist2PointToBox(pos,keep)<=1.0f;

    float maxPosAng=0.0f,minNegAng=0.0f;
    if(!insideXZ) {
        const float xs[2]={tanBox[0],tanBox[3]},zs[2]={tanBox[2],tanBox[5]};
        for(int ix=0;ix<2;++ix) {
            for(int iz=0;iz<2;++iz) {
                const float vx=xs[ix]-pos[0],vz=zs[iz]-pos[2];
                const float fwd=vx*refH[0]+vz*refH[1];
                const float lat=vx*rx+vz*rz;
                const float ang=std::atan2(lat,fwd);
                if(ang>maxPosAng)maxPosAng=ang;
                if(ang<minNegAng)minNegAng=ang;
            }
        }
    }

    const float cx=0.5f*(keep[0]+keep[3]),cz=0.5f*(keep[2]+keep[5]);
    float outX=pos[0]-cx,outZ=pos[2]-cz;
    const float outLen=std::hypot(outX,outZ);
    if(outLen>1e-3f){outX/=outLen;outZ/=outLen;}
    else {outX=rx;outZ=rz;}

    constexpr std::int8_t kSides[2]={1,-1};
    for(std::int8_t side : kSides) {
        float candH[2]{};
        float turnMag=0.0f;
        if(!insideXZ) {
            float raw=(side>0 ? maxPosAng : -minNegAng)+0.14f;
            if(raw<0.20f)raw=0.20f;
            if(raw>1.45f)raw=1.45f;
            turnMag=raw;
            const float ang=raw*static_cast<float>(side);
            const float c=std::cos(ang),sn=std::sin(ang);
            candH[0]=refH[0]*c+refH[1]*sn;
            candH[1]=refH[1]*c-refH[0]*sn;
        } else {
            // Inside the inflated horizontal footprint: steer immediately outward away from the hull center, biased by side.
            candH[0]=outX*0.85f+rx*static_cast<float>(side)*0.45f+refH[0]*0.20f;
            candH[1]=outZ*0.85f+rz*static_cast<float>(side)*0.45f+refH[1]*0.20f;
            const float cl=std::hypot(candH[0],candH[1]);
            if(cl>1e-4f){candH[0]/=cl;candH[1]/=cl;}
            else {candH[0]=rx*static_cast<float>(side);candH[1]=rz*static_cast<float>(side);}
            turnMag=std::acos(std::fmax(-1.0f,std::fmin(1.0f,candH[0]*refH[0]+candH[1]*refH[1])));
        }
        float vy=wantDir[1];
        if(vy<-0.15f)vy=-0.15f;
        if(vy>0.25f)vy=0.25f;
        const float hKeep=std::sqrt(std::fmax(0.0f,1.0f-vy*vy));
        const float dir[3]={candH[0]*hKeep,vy,candH[1]*hKeep};
        const float room=sideProbe(dir,sideReach);
        const float blockPen=room<sideReach ? (1.0f-std::fmax(0.0f,room)/sideReach)*260.0f : 0.0f;
        const float alignBonus=-25.0f*(candH[0]*wantH[0]+candH[1]*wantH[1]);
        const float hyst=(prevMode==DetourMode::side && prevSide==side) ? -55.0f : 0.0f;
        const float cost=turnMag*160.0f+blockPen+alignBonus+hyst;
        consider(cost,DetourMode::side,side,dir,-1e9f,1e9f);
    }

    plan.urgent=insideNear || (velHit && velDist<std::fmax(safeTurn*0.85f,140.0f));
    return plan;
}

inline BoxAvoidPlan PlanBoxAvoid(const float* pos,const float* vel,const float* want,const float* box,float craftRadius,
                                 float turnRadius,float groundY,float ceilingY,float minAlt,DetourMode prevMode,
                                 std::int8_t prevSide) noexcept {
    return PlanBoxAvoid(pos,vel,want,box,craftRadius,turnRadius,groundY,ceilingY,minAlt,prevMode,prevSide,
                        [](const float*,float reach) noexcept { return reach; });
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

// Immediate non-sliding escape off a struck hull: picks the clearest heading in the outward hemisphere
// of `outNormal` (pointing away from the obstacle) instead of wall-sliding along the surface.
template<class Probe>
void ImpactEscape(Escape& e,const float* outNormal,const float* vel,const float* pos,float clearance,
                  std::uint64_t ms,Probe&& probe) noexcept {
    float n[3]={outNormal[0],outNormal[1],outNormal[2]};
    const float nl=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
    if(nl>1e-4f){n[0]/=nl;n[1]/=nl;n[2]/=nl;}
    else {n[0]=0.0f;n[1]=1.0f;n[2]=0.0f;}
    float baseH[2]={n[0],n[2]};
    float bLen=std::hypot(baseH[0],baseH[1]);
    if(bLen<0.2f){baseH[0]=vel[0];baseH[1]=vel[2];bLen=std::hypot(baseH[0],baseH[1]);}
    if(bLen<1e-4f){baseH[0]=1.0f;baseH[1]=0.0f;}
    else {baseH[0]/=bLen;baseH[1]/=bLen;}
    float velH[2]={vel[0],vel[2]};
    const float vLen=std::hypot(velH[0],velH[1]);
    if(vLen>1e-4f){velH[0]/=vLen;velH[1]/=vLen;}
    else {velH[0]=baseH[0];velH[1]=baseH[1];}

    const bool hitUnderside=n[1]<-0.25f && clearance>=100.0f;
    constexpr float kAngles[]={0.0f,0.52f,-0.52f,1.05f,-1.05f};
    const float pitches[2]={hitUnderside ? -0.22f : 0.30f,0.0f};
    float bestScore=-1e9f;
    float bestDir[3]={baseH[0],hitUnderside ? -0.15f : 0.25f,baseH[1]};
    const float bdLen=std::sqrt(bestDir[0]*bestDir[0]+bestDir[1]*bestDir[1]+bestDir[2]*bestDir[2]);
    for(float& c:bestDir)c/=bdLen;

    for(float pitch : pitches) {
        const float hScale=std::sqrt(std::fmax(0.0f,1.0f-pitch*pitch));
        for(float ang : kAngles) {
            const float c=std::cos(ang),sn=std::sin(ang);
            const float hx=baseH[0]*c+baseH[1]*sn;
            const float hz=baseH[1]*c-baseH[0]*sn;
            const float cand[3]={hx*hScale,pitch,hz*hScale};
            const float clearDist=probe(cand);
            const float outDot=cand[0]*n[0]+cand[1]*n[1]+cand[2]*n[2];
            const float velDot=hx*velH[0]+hz*velH[1];
            const float score=clearDist+outDot*45.0f+velDot*25.0f;
            if(score>bestScore) {
                bestScore=score;
                for(int i=0;i<3;++i)bestDir[i]=cand[i];
            }
        }
    }
    e.blockedAt=0;e.consecutive=0;
    e.shallow=bestDir[1]<0.0f;
    e.tracked=pos!=nullptr;
    if(pos)for(int i=0;i<3;++i)e.start[i]=pos[i];
    for(int i=0;i<3;++i)e.direction[i]=bestDir[i];
    e.until=ms+1800u;
}

}  // namespace obstacle
}  // namespace crew
