// Motion for detached pieces of a game building. World units are metres, Y is up, and time is in seconds.
// The caller owns the pieces, supplies collision queries, and decides when to play the reported impact.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#include <unordered_map>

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
inline Quaternion AxisAngle(Vec3 unitAxis,float angle) noexcept {
    const float s=std::sin(angle*0.5f);
    return {unitAxis.x*s,unitAxis.y*s,unitAxis.z*s,std::cos(angle*0.5f)};
}
// The angles (Orientation's convention) of the axes m, of the two equivalent triples the one nearest `hint`, each
// component taken a whole number of turns from it, so a turned body keeps continuous angles and angular rates.
inline Vec3 AnglesOf(const Axes& m,Vec3 hint) noexcept {
    constexpr float pi=3.14159265f,turn=6.28318531f;
    const auto close=[&](Vec3 a) {
        a.x+=turn*std::round((hint.x-a.x)/turn);a.y+=turn*std::round((hint.y-a.y)/turn);
        a.z+=turn*std::round((hint.z-a.z)/turn);
        return a;
    };
    const float z=std::asin(std::clamp(m.x.y,-1.f,1.f));
    if(std::cos(z)<1.e-4f) {
        // The x axis points straight up or down: only yaw+pitch (or yaw-pitch) is defined. Keep the pitch.
        const float x=hint.x;
        const float y=m.x.y>0 ? std::atan2(m.y.z,-m.y.x)-x : std::atan2(-m.y.z,m.y.x)+x;
        return close({x,y,m.x.y>0 ? pi*0.5f : -pi*0.5f});
    }
    const Vec3 a=close({std::atan2(-m.z.y,m.y.y),std::atan2(-m.x.z,m.x.x),z});
    const Vec3 b=close({a.x+pi,a.y+pi,pi-z});
    return Dot(a-hint,a-hint)<=Dot(b-hint,b-hint) ? a : b;
}
// Angles turned by q in world space.
inline Vec3 Turned(Vec3 angles,Quaternion q) noexcept {
    const Axes m=Orientation(angles);
    return AnglesOf({Turn(q,m.x),Turn(q,m.y),Turn(q,m.z)},angles);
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
// The rigid motion the native's pieces of a part start with. `owned`: it is ours, whole, in place of the native's own
// start speeds (building_blast_push.h), even when it is rest; not owned, the native's stand.
// R = Ry(yaw) Rz(roll) Rx(pitch): Of converts the integrator's Euler rates to angular velocity in world space.
struct DebrisMotion {
    Vec3 centre{},velocity{},omega{};
    bool owned=false;
    static DebrisMotion Of(Vec3 centre,Vec3 velocity,Vec3 angles,Vec3 spin) noexcept {
        const auto axes=Orientation(angles);
        const Vec3 roll{std::sin(angles.y),0,std::cos(angles.y)};
        return {centre,velocity,axes.x*spin.x+Vec3{0,spin.y,0}+roll*spin.z,true};
    }
    bool Ours() const noexcept { return owned && Finite(centre) && Finite(velocity) && Finite(omega); }
    Vec3 VelocityAt(Vec3 point) const noexcept {return velocity+Cross(omega,point-centre);}
    // What a piece's body at `point` gets where the native writes it `stock`.
    Vec3 Linear(Vec3 stock,Vec3 point) const noexcept {
        const Vec3 v=VelocityAt(point);
        return Ours() && Finite(v) ? v : stock;
    }
    Vec3 Angular(Vec3 stock) const noexcept {return Ours() ? omega : stock;}
};

// The native init lives through the delayed build, while the stack parameters live only through the copy.
// Never dereference an old key. Every copy (including one that is not ours) supersedes a reused address.
class DebrisQueue {
    struct Entry { DebrisMotion motion;float matrix[16]; };
    std::unordered_map<const void*,Entry> entries;
public:
    void Copy(const void* key,const float* matrix,const DebrisMotion* motion) {
        entries.erase(key);
        if(!key || !matrix || !motion || !motion->Ours())return;
        auto& e=entries[key];
        e.motion=*motion;
        std::memcpy(e.matrix,matrix,sizeof e.matrix);
    }
    DebrisMotion Take(const void* key,const float* matrix) {
        const auto it=entries.find(key);
        if(it==entries.end())return {};
        DebrisMotion result{};
        if(matrix && !std::memcmp(it->second.matrix,matrix,sizeof it->second.matrix))result=it->second.motion;
        entries.erase(it);
        return result;
    }
    void Clear() {entries.clear();}
};

// The native request copies its matrix and its sound origin separately (docs/building-collapse-re.md §4).
// Only touch the stack parameter of this part's own release, and only during that synchronous copy.
struct CrashPose {
    const float* placed;
    const float* moved;
    Vec3 local;
    DebrisMotion motion{};
    static constexpr std::size_t kSound=0x180;
    template<class Copy>
    void Enqueue(const float* matrix,void* params,Copy copy) const {
        // Not moved: only the motion goes with the request, its sound origin (the part placed) stands.
        if(!moved || moved==placed || matrix!=placed || !params){copy(matrix);return;}
        float xyz[3];
        for(int i=0;i<3;++i)
            xyz[i]=moved[12+i]+local.x*moved[i]+local.y*moved[4+i]+local.z*moved[8+i];
        auto* origin=static_cast<unsigned char*>(params)+kSound;
        unsigned char saved[sizeof xyz];
        std::memcpy(saved,origin,sizeof saved);
        std::memcpy(origin,xyz,sizeof xyz);
        copy(moved);
        std::memcpy(origin,saved,sizeof saved);
    }
};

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
// `overlap`: no sweep, only whether the oriented box itself (at `to`, turned `end`) cuts into an obstacle by more
// than kTouch; a box turning about an edge it rests on touches that support all the way and must not stop on it.
struct Query {
    Vec3 from{},to{},size{},start{},end{};
    bool overlap=false;
    Vec3 FinalHalf(float yaw=0) const noexcept { return Extent(size,end-Vec3{0,yaw,0}); }
    Vec3 Half(float yaw=0) const noexcept { return Largest(Extent(size,start-Vec3{0,yaw,0}),FinalHalf(yaw)); }
};
constexpr float kTouch=0.02f;   // resting contact, not overlap (m)

// How deep an oriented box (centre, axes, half) cuts into an axis-aligned one, by separating axes: the least
// overlap over the 15 axes, <= 0 when they are apart. `normal` points from the axis-aligned box to the other.
inline float OverlapDepth(Vec3 centre,const Axes& m,Vec3 half,Vec3 boxCentre,Vec3 boxHalf,Vec3& normal) noexcept {
    const Vec3 a[]={m.x,m.y,m.z},e[]={{1,0,0},{0,1,0},{0,0,1}};
    const float h[]={half.x,half.y,half.z},g[]={boxHalf.x,boxHalf.y,boxHalf.z};
    const Vec3 d=centre-boxCentre;
    float least=INFINITY;
    const auto test=[&](Vec3 axis) {
        const float n2=Dot(axis,axis);
        if(n2<1.e-6f)return;   // parallel edges: covered by the face axes
        axis=axis*(1.f/std::sqrt(n2));
        float reach=0;
        for(int i=0;i<3;++i)reach+=std::fabs(Dot(a[i],axis))*h[i]+std::fabs(Dot(e[i],axis))*g[i];
        const float along=Dot(d,axis),depth=reach-std::fabs(along);
        if(depth<least){least=depth;normal=along<0 ? axis*-1.f : axis;}
    };
    for(const Vec3& x:e)test(x);
    for(const Vec3& x:a)test(x);
    for(const Vec3& x:e)for(const Vec3& y:a)test(Cross(x,y));
    return least;
}

struct Contact {
    float fraction=1;        // first contact along the sweep, 0..1
    Vec3 normal{};           // outwards from the obstacle
    float penetration=0;    // correction if already overlapping at the start
    std::uint32_t object=0; // supplied by the world; follows the winning contact through multiple substeps
    Vec3 velocity{};        // velocity of the contacted island, zero for terrain and attached building parts
    float slack=0;          // swept bounds minus final bounds along the normal (the body may close this gap)
};
inline bool SweepFloor(float floorY,const Query& q,Contact& out) noexcept {
    if(q.overlap) {
        const float low=q.to.y-q.FinalHalf().y;
        if(!(low<floorY-kTouch))return false;
        out={0,{0,1,0},floorY-low};
        return true;
    }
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
    if(q.overlap) {
        if(!solidAtStart)return false;
        Vec3 normal{};
        const float depth=OverlapDepth(Rotate(q.to-origin,back),Orientation(q.end-turn),q.size,obstacleCentre,
                                       obstacleHalf,normal);
        if(!(depth>kTouch))return false;
        out={0,Rotate(normal,turn),depth};
        return true;
    }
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
    // Turning under its own weight about the edge or corner it rests on (Topple): a world horizontal axis through
    // turnPivot, the angular speed about it, how far it may still turn and how far it has. `propped`: the last turn
    // was stopped almost at once, so this pose leans on something and may sleep.
    bool turning=false,propped=false;
    Vec3 turnAxis{},turnPivot{};
    float turnRate=0,turnLeft=0,turnDone=0;
};
inline Vec3 BoxCentre(const Body& b) noexcept { return b.centre+Rotate(b.offset,b.angles); }
constexpr float kQuarterTurn=1.570796327f;

// A falling group against another one: a box of the other's world bounds. Two groups of ONE building are storeys parted
// a moment ago, one still inside the other's place, and their world bounds grow as they tip: solid to each other, every
// step lifted the upper one out of the lower, a storey let go at 13.5 m to 21 m in a third of a second. So in the air
// they pass, as their pieces do (building_wreck_group_logic.h); one that has come to rest carries what falls on it from
// outside, and never pushes out what is in it already.
inline bool SweepGroup(const Body& other,bool sameBuilding,const Query& q,Contact& out) noexcept {
    if(sameBuilding && !other.sleeping)return false;
    return SweepBox(BoxCentre(other),Extent(other.half,other.angles),q,out,0,{},!sameBuilding);
}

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

// Angular acceleration of the body turning about `axis` (world, unit) through `pivot` under its own weight; positive
// when that turn lowers its mass centre. The box's inertia about the axis is taken for a uniform box.
inline float TurnAcceleration(const Body& b,Vec3 axis,Vec3 pivot) noexcept {
    const Axes m=Orientation(b.angles);
    const Vec3 ax[]={m.x,m.y,m.z},r=b.centre-pivot;
    const float h2[]={b.half.x*b.half.x,b.half.y*b.half.y,b.half.z*b.half.z};
    float inertia=0;
    for(int i=0;i<3;++i) {
        const float c=Dot(ax[i],axis);
        inertia+=c*c*(h2[(i+1)%3]+h2[(i+2)%3])/3.f;
    }
    const float along=Dot(r,axis);
    inertia+=Dot(r,r)-along*along;
    return Dot(Cross(r,{0,-14.7f,0}),axis)/(std::max)(0.01f,inertia);
}
inline void BeginTurn(Body& b,Vec3 pivot,Vec3 axis,float limit) noexcept {
    b.turning=true;b.turnPivot=pivot;b.turnAxis=axis;b.turnRate=0;b.turnLeft=limit;b.turnDone=0;
    b.velocity={};b.spin={};b.quiet=0;
}
// Whether something lies right under a point of the support plane.
template<class Sweep>
bool Held(Sweep& sweep,Vec3 p) {
    const Query q{p+Vec3{0,0.05f,0},p-Vec3{0,0.25f,0},{0.01f,0.01f,0.01f},{},{}};
    Contact c{};
    return sweep(q,c) && c.normal.y>0.55f;
}
constexpr float kFlat=0.05f;   // a face within this of level lies flat (radians)

// A body that has come to rest on its supports stays only if its weight is carried: lying flat with its mass centre
// over something. Resting on an edge or a corner, it turns about that edge until a face lies flat (or, its weight
// beyond the edge, falls over it); lying flat with its weight past the rim of what holds it, it turns over the rim.
// Returns whether it began such a turn. The supports are found through the caller's own sweep: the same building
// boxes, terrain and other pieces the motion collides with.
template<class Sweep>
bool Topple(Body& b,Sweep& sweep) {
    const Axes m=Orientation(b.angles);
    const Vec3 ax[]={m.x,m.y,m.z},box=BoxCentre(b);
    const float h[]={b.half.x,b.half.y,b.half.z};
    int down=0;
    for(int i=1;i<3;++i)if(std::fabs(ax[i].y)>std::fabs(ax[down].y))down=i;
    const Vec3 n=ax[down]*(ax[down].y>0 ? -1.f : 1.f);   // the face turned most nearly downwards, outward normal
    const Vec3 u=ax[(down+1)%3]*h[(down+1)%3],v=ax[(down+2)%3]*h[(down+2)%3];
    const Vec3 face=box+n*h[down];
    const Vec3 corner[]={face-u-v,face-u+v,face+u-v,face+u+v};
    float low=INFINITY;
    for(const Vec3& c:corner)low=(std::min)(low,c.y);
    const float tilt=std::acos(std::clamp(-n.y,-1.f,1.f));
    if(tilt>kFlat) {
        Vec3 pivot{};float count=0;
        for(const Vec3& c:corner)if(c.y<=low+kTouch){pivot=pivot+c;++count;}
        pivot=pivot*(1.f/count);
        Vec3 axis=Cross(n,{0,-1,0});   // turning by `tilt` about this lays the face flat
        axis=axis*(1.f/std::sqrt(Dot(axis,axis)));
        if(TurnAcceleration(b,axis,pivot)>=0)BeginTurn(b,pivot,axis,tilt);
        else BeginTurn(b,pivot,axis*-1.f,kQuarterTurn);   // its weight is past that edge: it falls over it
        return true;
    }
    const Vec3 foot{b.centre.x,low,b.centre.z};
    if(Held(sweep,foot))return false;
    // Its weight hangs over nothing. Find what does hold it among the face's corners (drawn in a little).
    Vec3 held{};float count=0,nearest=INFINITY;
    Vec3 closest{};
    for(const Vec3& c:corner) {
        Vec3 p=c+(Vec3{face.x,c.y,face.z}-c)*0.05f;p.y=low;
        if(!Held(sweep,p))continue;
        held=held+p;++count;
        const Vec3 d=p-foot;
        if(Dot(d,d)<nearest){nearest=Dot(d,d);closest=p;}
    }
    if(!count)return false;   // carried somewhere neither under its weight nor at a corner: leave it as it is
    Vec3 in=held*(1.f/count);in.y=low;
    if(!Held(sweep,in))in=closest;
    // The rim lies between the held point and the mass centre; the pivot is taken just past it, over nothing.
    Vec3 out=foot;
    for(int i=0;i<12;++i) {
        const Vec3 mid=(in+out)*0.5f;
        (Held(sweep,mid) ? in : out)=mid;
    }
    const Vec3 d=foot-in;
    const float reach=std::sqrt(d.x*d.x+d.z*d.z);
    if(reach<0.05f)return false;
    Vec3 axis=Vec3{d.z,0,-d.x}*(1.f/reach);   // horizontal, along the rim
    if(TurnAcceleration(b,axis,out)<0)axis=axis*-1.f;
    BeginTurn(b,out,axis,kQuarterTurn);
    return true;
}
// One step of a turn. The pose only changes where the turned box cuts into nothing (an overlap query: it touches its
// support all along); stopped by something, it keeps the last free pose and goes on as a free body with the velocity
// of the turn, so the contact that stopped it is met (and reported) by the ordinary sweep.
template<class Sweep>
void TurnStep(Body& b,Sweep& sweep,float dt) {
    b.supported=true;b.quiet=0;
    b.turnRate+=TurnAcceleration(b,b.turnAxis,b.turnPivot)*dt;
    const auto stop=[&](bool propped) {
        b.turning=false;b.propped=propped;
        b.velocity=propped ? Vec3{} : Cross(b.turnAxis*b.turnRate,b.centre-b.turnPivot);
        b.spin={};
    };
    if(!(b.turnRate>0)){stop(true);return;}   // balanced: nothing turns it further
    const auto free=[&](float angle,Vec3& centre,Vec3& angles) {
        const Quaternion q=AxisAngle(b.turnAxis,angle);
        centre=b.turnPivot+Turn(q,b.centre-b.turnPivot);angles=Turned(b.angles,q);
        const Vec3 at=centre+Rotate(b.offset,angles);
        Query query{at,at,b.half,angles,angles};query.overlap=true;
        Contact c{};
        return !sweep(query,c);
    };
    const float want=(std::min)(b.turnRate*dt,b.turnLeft);
    Vec3 centre,angles;
    float done=want;
    if(!free(want,centre,angles)) {
        float lo=0,hi=want;
        for(int i=0;i<8;++i) {
            const float mid=(lo+hi)*0.5f;
            Vec3 c,a;
            if(free(mid,c,a))lo=mid;else hi=mid;
        }
        done=lo;
        free(done,centre,angles);
    }
    const Vec3 before=b.angles;
    b.centre=centre;b.angles=angles;
    b.turnLeft-=done;b.turnDone+=done;
    if(done<want){stop(b.turnDone<kFlat);return;}
    if(b.turnLeft<=1.e-5f){stop(false);return;}
    b.velocity=Cross(b.turnAxis*b.turnRate,b.centre-b.turnPivot);
    b.spin=(b.angles-before)*(1.f/dt);
}

template<class Sweep>
void Tick(Body& b,Sweep& sweep,StepResult& result,float dt) {
    if(b.turning){TurnStep(b,sweep,dt);return;}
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
    // Debris comes to rest at whatever angle its supports hold it; nothing snaps it to the building's axes. Once,
    // as it comes to rest, its weight is checked against what carries it (Topple): an edge alone does not.
    if(!(b.supported && !b.pinned && Dot(b.velocity,b.velocity)<0.04f && Dot(b.spin,b.spin)<0.04f)) {
        b.quiet=0;b.propped=false;
    } else if(b.quiet>0 || b.propped || !Topple(b,sweep)) {
        b.quiet+=dt;
    }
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

inline void Wake(Body& b) noexcept { b.sleeping=false;b.quiet=0;b.propped=false; }
// Its supports changed under it (a split, a push, a removed pivot): any turn about them ends here.
inline void Unpin(Body& b) noexcept { b.pinned=false;b.tipRemaining=0;b.turning=false;b.propped=false; }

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

// Use mission time, not wall time. A new impact during the rest period restarts the countdown.
// Once the group leaves the supporting set, its trajectory is absolute (independent of frame rate).
struct RubbleSink {
    bool resting=false,active=false;
    std::uint64_t since=0,start=0,lastSync=0;
    float from=0,to=0;
    static constexpr std::uint64_t kDuration=3000;
    bool Advance(std::uint64_t now,Body& b,float floor,float holdSeconds) noexcept {
        if(!active) {
            if(!b.sleeping || !std::isfinite(floor) || !std::isfinite(holdSeconds)){resting=false;return false;}
            if(!resting || now<since){resting=true;since=now;}
            const auto hold=static_cast<std::uint64_t>(std::clamp(holdSeconds,0.f,600.f)*1000.f);
            if(now-since<hold)return false;
            start=since+hold;
            from=b.centre.y;
            const float top=BoxCentre(b).y+Extent(b.half,b.angles).y;
            to=from-(std::max)(1.f,top-floor+1.f);
            active=true;
            b.restingOn=0;
        }
        b.sleeping=true;
        const auto elapsed=now-(std::min)(start,now);
        const float x=static_cast<float>((std::min)(elapsed,kDuration))/static_cast<float>(kDuration);
        b.centre.y=from+(to-from)*x*x*(3.f-2.f*x);
        return elapsed>=kDuration;
    }
};
// Native durability and the decision to collapse are distinct (EDF+1267A0 / 126EF0).
inline bool ChargesDurability(unsigned flags,unsigned objectClass) noexcept {
    return (flags&1u)!=0 || ((1u<<(objectClass&31u))&0x74u)!=0;
}

// Shatter mode: when a falling group goes to the native pieces (building_motion_runtime.cpp DueShatters). It is due
// `seconds` after it came loose, or at once on a landing harder than `hard`; it waits while there is no room for its
// debris (it is never dropped) and is queued once. Until it has been handed over it still belongs to its building: the
// building is not finished while one of its groups is pending (BuildingKept), or the native's whole destruction (+0x188)
// would close the building before its last groups are broken.
struct ShatterClock {
    bool armed=false,queued=false;
    std::uint64_t dueMs=0;
    void Arm(std::uint64_t now,float seconds) noexcept {
        armed=seconds>=0 && std::isfinite(seconds);queued=false;
        dueMs=armed ? now+static_cast<std::uint64_t>(seconds*1000.f) : 0;
    }
    void Landed(std::uint64_t now,float speed,float hard) noexcept { if(armed && speed>hard && now<dueMs)dueMs=now; }
    bool Due(std::uint64_t now) const noexcept { return armed && !queued && now>=dueMs; }
    void Queue() noexcept { queued=true; }
    void Handed() noexcept { armed=queued=false; }
    bool Pending() const noexcept { return armed; }
};
// Physical parts follow the live native body, including the retry window
// when the renderer has not restored its draw bit. Only decorations lack
// a physics record and rely solely on the draw flag.
constexpr bool PartPresent(bool visualOnly,bool drawn,bool body) noexcept {
    return visualOnly ? drawn : body;
}
// Do not finalize the building until all physical groups have shattered or retired.
inline bool BuildingKept(bool standing,bool shatterPending) noexcept { return standing || shatterPending; }
} // namespace buildingmotion
