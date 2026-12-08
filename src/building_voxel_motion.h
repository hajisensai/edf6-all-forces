// Motion for detached pieces of a game building. World units are metres, Y is up, and time is in seconds.
// The caller owns the pieces, supplies collision queries, and decides when to play the reported impact.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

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
// A rigid move of a building's piece: a point p goes to to+Turn(rotation,p-from).
struct RigidMove {
    Vec3 from{},to{};Quaternion rotation{};
    Vec3 Point(Vec3 p) const noexcept {return to+Turn(rotation,p-from);}
};
// A world matrix as the game stores it (obj+0x60: rows x, y, z axes with w 0, then the position with w 1) moved by m.
// Every point the matrix places moves the same way: the moved matrix places local q at m.Point(matrix(q)).
inline void MoveMatrix(const float (&in)[16],const RigidMove& m,float (&out)[16]) noexcept {
    for(int r=0;r<3;++r) {
        const Vec3 v=Turn(m.rotation,{in[4*r],in[4*r+1],in[4*r+2]});
        out[4*r]=v.x;out[4*r+1]=v.y;out[4*r+2]=v.z;out[4*r+3]=in[4*r+3];
    }
    const Vec3 p=m.Point({in[12],in[13],in[14]});
    out[12]=p.x;out[13]=p.y;out[14]=p.z;out[15]=in[15];
}
inline Vec3 Extent(Vec3 half,Vec3 angles) noexcept {
    const Axes m=Orientation(angles);
    return {std::fabs(m.x.x)*half.x+std::fabs(m.y.x)*half.y+std::fabs(m.z.x)*half.z,
            std::fabs(m.x.y)*half.x+std::fabs(m.y.y)*half.y+std::fabs(m.z.y)*half.z,
            std::fabs(m.x.z)*half.x+std::fabs(m.y.z)*half.y+std::fabs(m.z.z)*half.z};
}
inline Vec3 Largest(Vec3 a,Vec3 b) noexcept { return {(std::max)(a.x,b.x),(std::max)(a.y,b.y),(std::max)(a.z,b.z)}; }
inline float Support(Vec3 h,Vec3 n) noexcept {
    return h.x*std::fabs(n.x)+h.y*std::fabs(n.y)+h.z*std::fabs(n.z);
}

// One fixed-step sweep of a body's oriented box. `from` and `to` are the world centres of the box (not of the
// mass); `start` and `end` its orientation at either end. Obstacles of one building are exact boxes in that
// building's frame, so a query is measured in the frame turned by the building yaw instead of world axes.
struct Query {
    Vec3 from{},to{},size{},start{},end{};
    Vec3 FinalHalf(float yaw=0) const noexcept { return Extent(size,end-Vec3{0,yaw,0}); }
    Vec3 Half(float yaw=0) const noexcept { return Largest(Extent(size,start-Vec3{0,yaw,0}),FinalHalf(yaw)); }
};

struct Contact {
    float fraction=1;        // first contact along the sweep, 0..1
    Vec3 normal{};           // outwards from the obstacle
    float penetration=0;    // correction if already overlapping at the start
    std::uint32_t object=0; // supplied by the world; follows the winning contact through multiple substeps
    Vec3 velocity{};        // velocity of the contacted island, zero for terrain and attached building parts
    float slack=0;          // swept bounds minus final bounds along the normal (the body may close this gap)
};
inline bool SweepFloor(float floorY,const Query& q,Contact& out) noexcept {
    const Vec3 half=q.Half();
    const float slack=half.y-q.FinalHalf().y;
    const float gap=q.from.y-half.y-floorY;
    if(gap<0) { out={0,{0,1,0},-gap};out.slack=slack;return true; }
    const float drop=q.from.y-q.to.y;
    if(!(drop>0 && drop>=gap))return false;
    out={gap/drop,{0,1,0},0};out.slack=slack;
    return true;
}

// Swept box against an exact box in a frame turned by `yaw` about world Y around `origin` (an intact part
// in its building's frame) or in world axes (another piece's world bounds). Touching a face while moving
// parallel to it remains free. A body that starts inside a solid obstacle takes the shortest way out; with
// solidAtStart=false the start overlap is ignored and only a later entry from outside is a contact.
inline bool SweepBox(Vec3 obstacleCentre,Vec3 obstacleHalf,const Query& q,Contact& out,float yaw=0,
                     Vec3 origin={},bool solidAtStart=true) noexcept {
    const Vec3 back{0,-yaw,0},turn{0,yaw,0};
    const Vec3 from=Rotate(q.from-origin,back),to=Rotate(q.to-origin,back);
    const Vec3 half=q.Half(yaw),last=q.FinalHalf(yaw);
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
    if(leastPenetration>0) {
        if(!solidAtStart)return false;
        out={0,Rotate(nearestNormal,turn),leastPenetration};
        out.slack=Support(half,nearestNormal)-Support(last,nearestNormal);
        return true;
    }
    if(nextEntry<0 || nextEntry>1 || firstExit<=nextEntry)return false;
    out={nextEntry,Rotate(entryNormal,turn),0};
    out.slack=Support(half,entryNormal)-Support(last,entryNormal);
    return true;
}

// `centre` is the centre of mass, the point the body turns about and the one the caller's delta moves.
// The collision box has half extents `half` around centre+Rotate(offset,angles); the mass centre of an
// uneven assembly is not the middle of its bounds.
struct Body {
    Vec3 centre{},half{},offset{},velocity{},angles{},spin{};
    bool sleeping=false,supported=false,pinned=false;
    double pending=0;
    float quiet=0,tipRemaining=0;
    Vec3 tipAxis{},pivotWorld{},pivotArm{};
    std::uint32_t restingOn=0;  // Contact::object of the last supporting floor contact (0: terrain)
};
inline Vec3 BoxCentre(const Body& b) noexcept { return b.centre+Rotate(b.offset,b.angles); }
constexpr float kQuarterTurn=1.570796327f;

// localSupportOffset points FROM the mass centre TO its former support; boxOffset FROM the mass centre TO
// the middle of the collision box, both in the building frame. An off-centre piece starts tipping towards its
// overhang; a centred piece receives a smaller, reproducible tumble.
inline Body Detach(Vec3 centre,Vec3 half,Vec3 velocity,float yaw,std::uint32_t seed,Vec3 localSupportOffset={},
                   Vec3 boxOffset={}) noexcept {
    Body b{};
    if(!Finite(centre) || !Finite(half) || !Finite(velocity) || !Finite(localSupportOffset) || !Finite(boxOffset) ||
       !std::isfinite(yaw) || !(half.x>0 && half.y>0 && half.z>0)) {
        b.sleeping=true;
        return b;
    }
    b.centre=centre;b.half=half;b.offset=boxOffset;b.velocity=velocity;b.angles.y=yaw;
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
constexpr float kSettleSeconds=0.3f;    // supported and nearly still for this long: asleep at any angle

namespace detail {
template<class Sweep>
bool Move(Body& b,Vec3 dest,Vec3 startAngles,Sweep& sweep,StepResult& result,float& used) {
    const Query q{b.centre+Rotate(b.offset,startAngles),dest+Rotate(b.offset,b.angles),b.half,startAngles,b.angles};
    Contact c{};
    if(!sweep(q,c) || !std::isfinite(c.fraction) || c.fraction<0 || c.fraction>1 ||
       !std::isfinite(c.penetration) || c.penetration<0 || !std::isfinite(c.slack) || !Finite(c.normal)) {
        b.centre=dest;
        return false;
    }
    const float n2=Dot(c.normal,c.normal);
    if(!(n2>1.e-8f) || !std::isfinite(n2)){b.centre=dest;return false;}
    const Vec3 n=c.normal*(1.f/std::sqrt(n2));
    used=c.fraction;
    // Place the box on the contacted plane (the conservative swept bounds can exceed its final size), then
    // derive the mass centre from the box.
    const Vec3 box=q.from+(q.to-q.from)*c.fraction+n*(c.penetration-c.slack);
    b.centre=box-Rotate(b.offset,b.angles);
    const Vec3 relative=b.velocity-c.velocity;
    const float vn=Dot(relative,n);
    if(vn<0) {
        const float speed=-vn;
        if(speed>2.f && speed>result.impact.speed)
            result.impact={box-n*Support(q.FinalHalf(),n),n,speed,c.object};
        const bool floor=n.y>0.55f;
        const float bounce=speed>3.f ? speed*0.06f : 0.f;
        b.velocity=c.velocity+(relative-n*vn)*(floor ? 0.85f : 0.78f)+n*bounce;
        b.spin=b.spin*(floor ? 0.88f : 0.82f);
        if(floor && bounce==0){b.supported=true;b.restingOn=c.object;}
    }
    return true;
}

template<class Sweep>
void Tick(Body& b,Sweep& sweep,StepResult& result,float dt) {
    const Vec3 start=b.angles;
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
    const bool collided=Move(b,dest,start,sweep,result,used);
    if(collided || b.tipRemaining<=0){b.pinned=false;b.tipRemaining=0;}
    if(collided && used<1) {
        // A second sweep lets a landed piece slide along the surface and strike a wall during the same step.
        const Vec3 rest=b.velocity*(dt*(1.f-used));
        if(Dot(rest,rest)>1.e-12f)Move(b,b.centre+rest,b.angles,sweep,result,used);
    }
    // Debris comes to rest at whatever angle it landed; nothing snaps it to the building's axes.
    if(b.supported && !b.pinned && Dot(b.velocity,b.velocity)<0.04f && Dot(b.spin,b.spin)<0.04f)
        b.quiet+=dt;
    else b.quiet=0;
    if(b.quiet>=kSettleSeconds) {
        b.sleeping=true;b.velocity={};b.spin={};b.pending=0;
    }
}
} // namespace detail

// Share stepBudget across bodies in a frame (see StepFrame). Each unit buys one step of stride fixed
// intervals, at most two swept-box queries; a distant body takes stride 2, half the queries for the same
// simulated time. Only a short backlog is retained across stalls.
template<class Sweep>
StepResult Step(Body& b,float dt,int& stepBudget,Sweep&& sweep,int stride=1) {
    StepResult result{};
    if(b.sleeping || !std::isfinite(dt) || dt<0)return result;
    stride=std::clamp(stride,1,kMaxStepsPerBody);
    const double span=kStepSeconds*stride;
    b.pending=(std::min)(0.25,b.pending+static_cast<double>(dt));
    while(!b.sleeping && stepBudget>0 && result.steps<kMaxStepsPerBody/stride && b.pending>=span) {
        b.pending-=span;
        --stepBudget;++result.steps;
        detail::Tick(b,sweep,result,static_cast<float>(span));
    }
    return result;
}

inline void Wake(Body& b) noexcept { b.sleeping=false;b.quiet=0; }

// A sleeping body records the Contact::object it rests on. When that support moves, splits or disappears,
// wake every sleeping body resting on it, then everything resting on those (key(item): the object id the
// item itself reports to others, 0 if it has none). Returns how many were woken.
template<class Items,class BodyOf,class KeyOf>
std::size_t WakeResting(Items& items,std::uint32_t support,BodyOf&& body,KeyOf&& key) {
    if(!support)return 0;
    std::vector<std::uint32_t> queue{support};
    std::size_t woken=0;
    for(std::size_t q=0;q<queue.size();++q)for(auto& item:items) {
        Body& b=body(item);
        if(!b.sleeping || b.restingOn!=queue[q])continue;
        Wake(b);++woken;
        if(const std::uint32_t k=key(item))queue.push_back(k);
    }
    return woken;
}

// Frame budget for every awake body together, and the distance beyond which a body steps at half rate.
constexpr int kFrameStepBudget=96;
constexpr float kFarDistance=150.f;
struct Slot { std::size_t index=0;int stride=1; };
inline std::vector<Slot> Schedule(const std::vector<float>& distance2,std::size_t cursor) {
    std::vector<Slot> order;
    const std::size_t n=distance2.size();
    order.reserve(n);
    for(std::size_t k=0;k<n;++k) {
        const std::size_t i=(cursor+k)%n;
        order.push_back({i,distance2[i]>kFarDistance*kFarDistance ? 2 : 1});
    }
    return order;
}
// Calls stepOne(index,stride,budget) once for every body (each must accrue its pending time even when the
// budget is spent) in round-robin order from `cursor`. Returns the cursor for the next frame: the first
// body that the budget did not reach, so an overloaded frame rotates who waits.
template<class StepOne>
std::size_t StepFrame(const std::vector<float>& distance2,std::size_t cursor,int& budget,StepOne&& stepOne) {
    const std::size_t n=distance2.size();
    if(!n)return 0;
    std::size_t next=cursor%n;
    bool spent=false;
    for(const Slot& slot:Schedule(distance2,cursor)) {
        if(!spent && budget<=0){next=slot.index;spent=true;}
        stepOne(slot.index,slot.stride,budget);
    }
    return next;
}
} // namespace buildingmotion
