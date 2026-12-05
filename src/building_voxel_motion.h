// Motion for detached pieces of a game building. World units are metres, Y is up, and time is in seconds.
// The caller owns the pieces, supplies collision queries, and decides when to play the reported impact.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace buildingmotion {

struct Vec3 { float x=0, y=0, z=0; };
inline Vec3 operator+(Vec3 a,Vec3 b) noexcept { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
inline Vec3 operator-(Vec3 a,Vec3 b) noexcept { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
inline Vec3 operator*(Vec3 a,float k) noexcept { return {a.x*k,a.y*k,a.z*k}; }
inline float Dot(Vec3 a,Vec3 b) noexcept { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline bool Finite(Vec3 a) noexcept { return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z); }

// Local X pitch, then Z roll, then world Y yaw. Rendering and the swept box use the same transform.
struct Axes { Vec3 x,y,z; };
inline Axes Orientation(Vec3 a) noexcept {
    const float cx=std::cos(a.x),sx=std::sin(a.x),cy=std::cos(a.y),sy=std::sin(a.y);
    const float cz=std::cos(a.z),sz=std::sin(a.z);
    return {{cy*cz,sz,-sy*cz}, {-cy*sz*cx+sy*sx,cz*cx,sy*sz*cx+cy*sx},
            {cy*sz*sx+sy*cx,-cz*sx,-sy*sz*sx+cy*cx}};
}
inline Vec3 Rotate(Vec3 local,Vec3 angles) noexcept {
    const Axes m=Orientation(angles);
    return m.x*local.x+m.y*local.y+m.z*local.z;
}
struct Quaternion { float x=0,y=0,z=0,w=1; };
inline Quaternion Product(Quaternion a,Quaternion b) noexcept {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
inline Quaternion Attitude(Vec3 angles) noexcept {
    const Vec3 h=angles*0.5f;
    return Product({0,std::sin(h.y),0,std::cos(h.y)},Product({0,0,std::sin(h.z),std::cos(h.z)},
                                                             {std::sin(h.x),0,0,std::cos(h.x)}));
}
inline Vec3 Cross(Vec3 a,Vec3 b) noexcept {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline Vec3 Turn(Quaternion q,Vec3 v) noexcept {
    const Vec3 axis{q.x,q.y,q.z},t=Cross(axis,v)*2.f;
    return v+t*q.w+Cross(axis,t);
}
inline Quaternion RelativeAttitude(Vec3 angles,float originalYaw) noexcept {
    return Product(Attitude(angles),Attitude({0,-originalYaw,0}));
}
inline Vec3 Extent(Vec3 half,Vec3 angles) noexcept {
    const Axes m=Orientation(angles);
    return {std::fabs(m.x.x)*half.x+std::fabs(m.y.x)*half.y+std::fabs(m.z.x)*half.z,
            std::fabs(m.x.y)*half.x+std::fabs(m.y.y)*half.y+std::fabs(m.z.y)*half.z,
            std::fabs(m.x.z)*half.x+std::fabs(m.y.z)*half.y+std::fabs(m.z.z)*half.z};
}

struct Contact {
    float fraction=1;        // first contact along the sweep, 0..1
    Vec3 normal{};           // outwards from the obstacle
    float penetration=0;    // correction if already overlapping at the start
    std::uint32_t object=0; // supplied by the world; follows the winning contact through multiple substeps
    Vec3 velocity{};        // velocity of the contacted island, zero for terrain and attached building parts
};
inline bool SweepFloor(float floorY,Vec3 from,Vec3 to,Vec3 half,Contact& out) noexcept {
    const float gap=from.y-half.y-floorY;
    if(gap<0) { out={0,{0,1,0},-gap};return true; }
    const float drop=from.y-to.y;
    if(!(drop>0 && drop>=gap))return false;
    out={gap/drop,{0,1,0},0};
    return true;
}

// Swept AABB against an intact part of the building or another piece's world box. Touching a face while
// moving parallel to it remains free. A body spawned inside an obstacle takes the shortest way out.
inline bool SweepBox(Vec3 obstacleCentre,Vec3 obstacleHalf,Vec3 from,Vec3 to,Vec3 half,Contact& out) noexcept {
    const Vec3 relative=from-obstacleCentre,delta=to-from,expanded=obstacleHalf+half;
    const float p[]={relative.x,relative.y,relative.z},v[]={delta.x,delta.y,delta.z};
    const float h[]={expanded.x,expanded.y,expanded.z};
    const Vec3 axis[]={{1,0,0},{0,1,0},{0,0,1}};
    float nextEntry=-INFINITY,firstExit=INFINITY,leastPenetration=INFINITY;
    Vec3 entryNormal{},nearestNormal{};
    for(int k=0;k<3;++k) {
        const float gap=h[k]-std::fabs(p[k]);
        if(gap<leastPenetration) {
            leastPenetration=gap;
            nearestNormal=axis[k]*(p[k]<0 ? -1.f : 1.f);
        }
        if(v[k]==0) {
            if(gap<=0)return false;
            continue;
        }
        const float a=(-h[k]-p[k])/v[k],b=(h[k]-p[k])/v[k];
        const float entry=(std::min)(a,b);
        if(entry>nextEntry) {
            nextEntry=entry;
            entryNormal=axis[k]*(v[k]>0 ? -1.f : 1.f);
        }
        firstExit=(std::min)(firstExit,(std::max)(a,b));
    }
    if(leastPenetration>0) { out={0,nearestNormal,leastPenetration};return true; }
    if(nextEntry<0 || nextEntry>1 || firstExit<=nextEntry)return false;
    out={nextEntry,entryNormal,0};
    return true;
}

struct Body {
    Vec3 centre{},half{},velocity{},angles{},spin{};
    bool sleeping=false,supported=false,pinned=false;
    double pending=0;
    float quiet=0,tipRemaining=0;
    Vec3 tipAxis{},pivotWorld{},pivotArm{};
};
constexpr float kQuarterTurn=1.570796327f;

// localSupportOffset points FROM the component centre TO its former support. An off-centre piece starts
// tipping towards its overhang; a centred piece receives a smaller, reproducible tumble.
inline Body Detach(Vec3 centre,Vec3 half,Vec3 velocity,float yaw,std::uint32_t seed,Vec3 localSupportOffset={}) noexcept {
    Body b{};
    if(!Finite(centre) || !Finite(half) || !Finite(velocity) || !Finite(localSupportOffset) ||
       !std::isfinite(yaw) || !(half.x>0 && half.y>0 && half.z>0)) {
        b.sleeping=true;
        return b;
    }
    b.centre=centre;b.half=half;b.velocity=velocity;b.angles.y=yaw;
    const float x=localSupportOffset.x/half.x,z=localSupportOffset.z/half.z;
    const float lever=(std::max)(std::fabs(x),std::fabs(z));
    // Principal axis of the eccentric load. It still points along the correct side after applying the building yaw.
    const std::uint32_t bits=(seed^(seed>>16))*0x9e3779b9u;
    if(lever>0.08f) {
        b.tipAxis=std::fabs(x)>=std::fabs(z) ? Vec3{0,0,x>0 ? 1.f : -1.f} : Vec3{z>0 ? -1.f : 1.f,0,0};
        b.tipRemaining=kQuarterTurn;
        b.pinned=true;b.pivotArm=localSupportOffset;
        b.pivotWorld=centre+Rotate(localSupportOffset,b.angles);
    } else {
        const float sign=(bits&0x10000u) ? 1.f : -1.f;
        b.spin=(bits&0x20000u) ? Vec3{sign*0.8f,0,0} : Vec3{0,0,sign*0.8f};
    }
    if(!b.pinned)b.spin.y=(static_cast<float>((bits>>24)&255u)/255.f-0.5f)*0.45f;
    return b;
}

struct Impact { Vec3 point{},normal{};float speed=0;std::uint32_t object=0; };
struct StepResult { int steps=0;Impact impact{}; };
constexpr double kStepSeconds=1.0/60.0;
constexpr int kMaxStepsPerBody=8;

namespace detail {
inline float SettleAngle(float angle,float step) noexcept {
    const float target=std::round(angle/kQuarterTurn)*kQuarterTurn;
    return angle+std::clamp(target-angle,-step,step);
}
inline float Support(Vec3 h,Vec3 n) noexcept {
    return h.x*std::fabs(n.x)+h.y*std::fabs(n.y)+h.z*std::fabs(n.z);
}

template<class Sweep>
bool Move(Body& b,Vec3 dest,Vec3 sweepHalf,Vec3 finalHalf,Sweep& sweep,StepResult& result,float& used) {
    Contact c{};
    if(!sweep(b.centre,dest,sweepHalf,c) || !std::isfinite(c.fraction) || c.fraction<0 || c.fraction>1 ||
       !std::isfinite(c.penetration) || c.penetration<0 || !Finite(c.normal)) {
        b.centre=dest;
        return false;
    }
    const float n2=Dot(c.normal,c.normal);
    if(!(n2>1.e-8f) || !std::isfinite(n2)){b.centre=dest;return false;}
    const Vec3 n=c.normal*(1.f/std::sqrt(n2));
    used=c.fraction;
    b.centre=b.centre+(dest-b.centre)*c.fraction;
    // Correct the target pose to the contacted plane: the conservative swept bounds can exceed its final size.
    b.centre=b.centre+n*(c.penetration+Support(finalHalf,n)-Support(sweepHalf,n));
    const Vec3 relative=b.velocity-c.velocity;
    const float vn=Dot(relative,n);
    if(vn<0) {
        const float speed=-vn;
        if(speed>2.f && speed>result.impact.speed)
            result.impact={b.centre-n*Support(finalHalf,n),n,speed,c.object};
        const bool floor=n.y>0.55f;
        const float bounce=speed>3.f ? speed*0.16f : 0.f;
        b.velocity=c.velocity+(relative-n*vn)*(floor ? 0.88f : 0.80f)+n*bounce;
        b.spin=b.spin*(floor ? 0.88f : 0.82f);
        if(floor && bounce==0)b.supported=true;
    }
    return true;
}

template<class Sweep>
void Tick(Body& b,Sweep& sweep,StepResult& result) {
    constexpr float dt=static_cast<float>(kStepSeconds);
    const Vec3 oldHalf=Extent(b.half,b.angles);
    const bool wasSupported=b.supported;
    b.supported=false;
    if(b.pinned) {
        const Vec3 offset=Rotate(b.pivotArm,b.angles)*(-1.f);
        const Vec3 axis=Rotate(b.tipAxis,{0,b.angles.y,0});
        const Vec3 torquePerMass{14.7f*offset.z,0,-14.7f*offset.x};
        const float along=Dot(axis,offset);
        const float width2=std::fabs(b.tipAxis.x)>0 ? b.half.z*b.half.z : b.half.x*b.half.x;
        const float inertia=(width2+b.half.y*b.half.y)/3.f+Dot(offset,offset)-along*along;
        b.spin=b.spin+b.tipAxis*(dt*Dot(torquePerMass,axis)/(std::max)(0.01f,inertia));
        b.tipRemaining=(std::max)(0.f,b.tipRemaining-(std::max)(0.f,Dot(b.spin,b.tipAxis))*dt);
    }
    b.angles=b.angles+b.spin*dt;
    const bool aligning=wasSupported && b.tipRemaining<=0 && Dot(b.velocity,b.velocity)<0.25f && Dot(b.spin,b.spin)<1.f;
    if(aligning) {
        b.angles.x=SettleAngle(b.angles.x,1.4f*dt);
        b.angles.z=SettleAngle(b.angles.z,1.4f*dt);
    }
    const Vec3 finalHalf=Extent(b.half,b.angles);
    const Vec3 sweepHalf={(std::max)(oldHalf.x,finalHalf.x),(std::max)(oldHalf.y,finalHalf.y),(std::max)(oldHalf.z,finalHalf.z)};
    // While a ledge still carries one edge, rotate about that edge. Release with the actual
    // tangential velocity if the contact ends or the component rolls off the ledge.
    Vec3 dest;
    if(b.pinned) {
        dest=b.pivotWorld-Rotate(b.pivotArm,b.angles);
        b.velocity=(dest-b.centre)*(1.f/dt);
    } else {
        b.velocity.y-=14.7f*dt;   // EDF world gravity in metres per second squared
        dest=b.centre+b.velocity*dt;
    }
    float used=1;
    const bool collided=Move(b,dest,sweepHalf,finalHalf,sweep,result,used);
    if(collided || b.tipRemaining<=0){b.pinned=false;b.tipRemaining=0;}
    if(collided && used<1) {
        // A second sweep lets a landed piece slide along the surface and strike a wall during the same step.
        const Vec3 rest=b.velocity*(dt*(1.f-used));
        if(Dot(rest,rest)>1.e-12f)Move(b,b.centre+rest,finalHalf,finalHalf,sweep,result,used);
    }
    const bool flat=std::fabs(std::remainder(b.angles.x,kQuarterTurn))<1.e-4f &&
                    std::fabs(std::remainder(b.angles.z,kQuarterTurn))<1.e-4f;
    if(b.supported && aligning && flat && Dot(b.velocity,b.velocity)<0.04f && Dot(b.spin,b.spin)<0.04f)
        b.quiet+=dt;
    else b.quiet=0;
    if(b.quiet>=0.2f) {
        b.sleeping=true;b.velocity={};b.spin={};b.pending=0;
    }
}
} // namespace detail

// Share stepBudget across bodies in a frame (resume the caller's list at its previous cursor). Each unit buys
// one fixed step, at most two swept-box queries. Only a short backlog is retained across stalls.
template<class Sweep>
StepResult Step(Body& b,float dt,int& stepBudget,Sweep&& sweep) {
    StepResult result{};
    if(b.sleeping || !std::isfinite(dt) || dt<0)return result;
    b.pending=(std::min)(0.25,b.pending+static_cast<double>(dt));
    while(!b.sleeping && stepBudget>0 && result.steps<kMaxStepsPerBody && b.pending>=kStepSeconds) {
        b.pending-=kStepSeconds;
        --stepBudget;++result.steps;
        detail::Tick(b,sweep,result);
    }
    return result;
}
} // namespace buildingmotion
