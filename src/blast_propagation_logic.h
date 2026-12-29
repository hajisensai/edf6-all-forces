// The blast wave over the real ground (docs/plans/plan-2026-12-16-explosion-model.md §3; the runtime blast_propagation.cpp):
// what reaches a target from a burst once the terrain and the buildings have reflected, focused and shadowed it. It
// replaces phase 1's free field with a straight-line cover test (blast_physics_logic.h ShadowSample). Pure: no Windows,
// no game memory; the ground comes in through a cast functor (the game's Havok ray at run time, planes and boxes in
// tests/blast_propagation_logic_test.cpp).
//
// The model:
//  - Rays (§3.1). K rays leave the burst evenly over the sphere (a Fibonacci lattice; K by the yield, 64 to 1024). At a
//    fixed surface a ray reflects about the hit's own normal and keeps the share of the energy the surface's material
//    gives back (ReflectedShare), at most kMostBounces times. Each straight piece remembers its virtual source (the
//    burst mirrored through every plane it reflected on), so the unfolded path to any point near it is exact for flat
//    faces: |point - image|.
//  - Mach stems. Past the critical angle of incidence (CriticalIncidence: about 40 degrees for strong shocks, more for
//    weak ones) the reflection does not part from the incident wave: the two run as one front (the stem) along the face.
//    A piece born of such a reflection, reaching a point within the stem's height over its face, arrives with the
//    incident front (the incident's path, its direction along the face), so the merged pressure is what hits there;
//    above the stem it is the separate reflected wave. The stem's energy is the reflection's own share: the reflected
//    ray keeps the mirror direction, so the energy stays spread as the image source spreads it (a ray bent flat onto the
//    face would pile every grazing ray's energy into one sheet whose density depends on K, not on the physics).
//  - What a target receives. The direct path is tested on its own (one cast, as phase 1: exact, never a sampling
//    accident). The reflections are sampled: a piece passing within alpha L of the target (L its unfolded length there)
//    is one of the about kExpectedCaptures rays a free field would put through that sphere, so it carries 1 /
//    kExpectedCaptures of its image's energy (adaptive receiver spheres: Lehnert 1993, "Systematic errors of the ray-
//    tracing algorithm", Applied Acoustics 38). A corridor that focuses rays gives more than a free field: the canyon
//    effect, with no rule of its own.
//  - Superposition. Every contribution is a virtual charge: the energy share e of the burst's yield W at its unfolded
//    distance (two waves meeting at once add their charges: a burst on rigid ground acts as 2 W, on soil about 1.6 W,
//    the hemispherical-burst rule of thumb, Kinney & Graham 1985 ch. 8). Contributions arriving within the first one's
//    positive duration td are one wave (their shares added, its front the first); later ones are a wave of their own.
//  - Diffraction (§3.2). A target the direct path does not reach gets the path round the obstacles from a fast-marching
//    first-arrival field (Sethian 1996) on a coarse voxel grid of the fixed world (each column's floor and, under a
//    roof or in a cave, its ceiling; 2 m cells up to an 80 m box, coarser beyond). The path is pulled taut through the
//    grid (its corners the edges it bends round), its length gives the arrival, and each corner costs Maekawa's barrier
//    loss for the detour it adds: pressure x 1 / sqrt(3 + 20 N), N = 2 delta / lambda (Maekawa 1968, "Noise reduction
//    by screens", Applied Acoustics 1: the level drop 10 log(3 + 20 N) dB). lambda = 2 c0 td: the positive phase is
//    half the pulse's dominant period. The pressure drop becomes the virtual charge that gives it at the path's length
//    (ShareForPressure), so a diffracted wave merges with the echoes arriving with it like any other.
//  - A very small charge (below kLeastTraceKg: a bullet's) is not ray traced: the direct path and the reflection on the
//    ground under the target (its local normal and material).
#pragma once
#include "blast_physics_logic.h"
#include "plume_material.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <queue>
#include <vector>

namespace crew::blast {

// ---- What the propagation hands the wave (blast_wave.cpp) -------------------------------------------------------
// At most this many separate waves reach one target from one burst (the direct / first one and up to three echoes).
constexpr int kMostArrivals=4;
struct Arrivals {
    PropagationSample s[kMostArrivals];
    int n=0;   // 0: nothing reaches the target
};
// The waves after the first, made real (blast_wave.cpp's Group keeps the first as its `wave`, these beside it).
struct LaterWaves {
    Wave w[kMostArrivals-1];
    Vec3 dir[kMostArrivals-1];
    int n=0;
};
inline LaterWaves Later(double range,double stockRadius,const Arrivals& a) noexcept {
    LaterWaves l;
    for(int i=1;i<a.n && l.n<kMostArrivals-1;++i) {
        const Wave w=Apply(FreeField(range,stockRadius),a.s[i]);
        if(!w)continue;
        l.w[l.n]=w;l.dir[l.n]=a.s[i].wind_dir;++l.n;
    }
    return l;
}
// The last moment any of the waves still blows.
inline double TrainTail(const Wave& first,const LaterWaves& l) noexcept {
    double t=first ? TailEnd(first) : 0.0;
    for(int i=0;i<l.n;++i)t=(std::max)(t,TailEnd(l.w[i]));
    return t;
}
// Every wave's P-I load on the target, added, as a share of the calibration load (1 at half the stock radius in the
// open; uncapped). The measure both the damage below and a hull's threshold (blast_fragments_logic.h ShareFactor) take.
inline double TrainLoadShare(const Wave& first,const LaterWaves& l,double stockRadius) noexcept {
    const Wave ref=FreeField(kCalibZ*CubeRootYield(stockRadius),stockRadius);
    const double e0=Load(ref.ps,ref.impulse);
    if(!(e0>0.0))return 0.0;
    double sum=first ? Load(first.ps,first.impulse)/e0 : 0.0;
    for(int i=0;i<l.n;++i)sum+=Load(l.w[i].ps,l.w[i].impulse)/e0;
    return sum;
}
// The damage of every wave: each loads the target on its own (P-I per wave), the loads add, the cap (kDamageMostRatio)
// holds for the burst as a whole (one target, one explosion: §7).
inline DamageParts TrainBlastDamage(double stockDamage,const Wave& first,const LaterWaves& l,double stockRadius) noexcept {
    DamageParts d;
    if(!(stockDamage>0.0))return d;
    d.blast=stockDamage*(std::min)(kDamageMostRatio,TrainLoadShare(first,l,stockRadius));
    return d;
}
// The velocity change all the waves give a body between t0 and t1, each along its own wind.
inline Vec3 TrainPushDv(const Wave& first,Vec3 dir,const LaterWaves& l,const Body& b,double t0,double t1) noexcept {
    Vec3 v{};
    const auto add=[&](const Wave& w,Vec3 d) noexcept {
        const double dv=w ? PushDv(w,b,t0,t1) : 0.0;
        if(!std::isfinite(dv))return;
        v.x+=static_cast<float>(dv*d.x);v.y+=static_cast<float>(dv*d.y);v.z+=static_cast<float>(dv*d.z);
    };
    add(first,dir);
    for(int i=0;i<l.n;++i)add(l.w[i],l.dir[i]);
    return v;
}
// Relative-velocity push across the wave train given current world velocity `vNow`: each wave integrates drag against
// (u(t) - vAlong) so moving bodies never accelerate past the wind.
inline Vec3 TrainPushStepDv(const Wave& first,Vec3 dir,const LaterWaves& l,const Body& b,Vec3 vNow,double t0,double t1) noexcept {
    Vec3 v{};
    const auto add=[&](const Wave& w,Vec3 d) noexcept {
        if(!w)return;
        const double vAlong=static_cast<double>(vNow.x)*d.x+static_cast<double>(vNow.y)*d.y+static_cast<double>(vNow.z)*d.z;
        const double dv=PushStepDv(w,b,vAlong,t0,t1);
        if(!std::isfinite(dv))return;
        v.x+=static_cast<float>(dv*d.x);v.y+=static_cast<float>(dv*d.y);v.z+=static_cast<float>(dv*d.z);
    };
    add(first,dir);
    for(int i=0;i<l.n;++i)add(l.w[i],l.dir[i]);
    return v;
}
// Combined initial blast impulse (magnitude + wind direction) for the first arrival and any near-simultaneous echoes
// arriving within `mergeWindowSec` of `first.ta` (sets bit i in `mergedMask` for each merged echo).
struct CombinedPush { double dvPeak=0.0; Vec3 dir{}; std::uint8_t mergedMask=0; };
inline CombinedPush TrainInitialHumanPush(const Wave& first,Vec3 dir,const LaterWaves& l,const Body& b,double mergeWindowSec=0.06) noexcept {
    CombinedPush out{};
    if(!first)return out;
    double vx=0.0,vy=0.0,vz=0.0;
    const double d0=PeakPushDv(first,b);
    vx+=d0*dir.x;vy+=d0*dir.y;vz+=d0*dir.z;
    for(int i=0;i<l.n;++i) {
        if(l.w[i].ta-first.ta>mergeWindowSec)continue;
        const double di=PeakPushDv(l.w[i],b);
        vx+=di*l.dir[i].x;vy+=di*l.dir[i].y;vz+=di*l.dir[i].z;
        out.mergedMask|=static_cast<std::uint8_t>(1u<<i);
    }
    const double mag=std::sqrt(vx*vx+vy*vy+vz*vz);
    if(mag>1e-5 && std::isfinite(mag)) {
        out.dvPeak=mag;
        out.dir=Vec3{static_cast<float>(vx/mag),static_cast<float>(vy/mag),static_cast<float>(vz/mag)};
    }
    return out;
}
// The stand-in for a trace that cannot answer in time (dropped from a full queue, its wave gone, or past the wait
// below) or is not made (a listener too far for one): the free field when the straight line is clear, the shadow's
// (phase 1's kShadowScale) when it is not. One wave, along the straight line's wind.
inline Arrivals StandIn(double range,double stockRadius,Vec3 dir,bool clear) noexcept {
    Arrivals a;
    if(!(stockRadius>0.0) || !(range>=0.0))return a;
    a.s[0]=clear ? FreeSample(range,stockRadius,dir) : ShadowSample(range,stockRadius,dir);
    a.n=1;
    return a;
}

namespace prop {

// ---- The runtime's bounds (blast_propagation.cpp) -----------------------------------------------------------------
// Traces waiting for the game thread's casts, and handed to the worker, at most: past it the oldest is dropped (its
// targets take the stand-in). A frame of rockets on a horde makes a few dozen.
constexpr std::size_t kMostPending=48,kMostJobs=64;
// A target waits this long (s after the trace was begun) for its trace, then takes the stand-in: the front has gone
// past by then (170 m at sound speed) and the target is late as it is.
constexpr double kMostWaitSeconds=0.5;
inline bool WaitedOut(double waited) noexcept { return !(waited<kMostWaitSeconds); }
// Straight-line casts a frame the stand-ins may make between them (the rest go as clear, the stock's way).
constexpr int kStandInCastsPerFrame=16;
// A burst traced for the listener alone (the sound, the shake: RequestBlastTrace) only within this range of it (m);
// its rays fall off with the distance from the full count at kListenerFullRays to kListenerLeastRayShare of it at the
// reach. Farther: the stand-in (one straight line).
constexpr double kListenerFullRays=100.0,kListenerTraceReach=400.0,kListenerLeastRayShare=0.25;
inline bool ListenerTraced(double distance) noexcept { return distance<=kListenerTraceReach; }

// ---- Small vector helpers (double inside, float at the edges) ------------------------------------------------------
struct D3 { double x=0,y=0,z=0; };
inline D3 Of(const float* p) noexcept { return D3{p[0],p[1],p[2]}; }
inline void Put(float* out,D3 v) noexcept { out[0]=static_cast<float>(v.x);out[1]=static_cast<float>(v.y);out[2]=static_cast<float>(v.z); }
inline D3 operator+(D3 a,D3 b) noexcept { return D3{a.x+b.x,a.y+b.y,a.z+b.z}; }
inline D3 operator-(D3 a,D3 b) noexcept { return D3{a.x-b.x,a.y-b.y,a.z-b.z}; }
inline D3 operator*(D3 a,double s) noexcept { return D3{a.x*s,a.y*s,a.z*s}; }
inline double Dot(D3 a,D3 b) noexcept { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline double Len(D3 a) noexcept { return std::sqrt(Dot(a,a)); }
inline D3 Unit(D3 a,D3 otherwise) noexcept { const double l=Len(a); return l>1e-9 && std::isfinite(l) ? a*(1.0/l) : otherwise; }
inline Vec3 ToVec(D3 a) noexcept { return Vec3{static_cast<float>(a.x),static_cast<float>(a.y),static_cast<float>(a.z)}; }

// ---- Constants -----------------------------------------------------------------------------------------------------
// Below this yield (kg TNT; a stock radius of 1.33 m) the charge is a bullet's: no rays (§3.3).
constexpr double kLeastTraceKg=0.05;
// Rays by yield: 64 up to 1 kg, then doubling every 0.75 decade, 1024 from 1 t on (§3.1).
constexpr int kLeastRays=64,kMostRays=1024;
// A listener-only trace's rays at `distance` m from the burst (`full` the burst's own count; 0: a bullet's, none).
inline int ListenerRays(int full,double distance) noexcept {
    if(full<=0 || distance<=kListenerFullRays)return full;
    const double over=(std::min)(distance,kListenerTraceReach)-kListenerFullRays;
    const double f=1.0-(1.0-kListenerLeastRayShare)*over/(kListenerTraceReach-kListenerFullRays);
    return (std::max)((std::min)(full,kLeastRays),static_cast<int>(full*f));
}
constexpr int kMostBounces=3;
// The rays run this far unfolded (m): three stock radii (Z 10.8, under 10 kPa: no damage left past it), and at least
// far enough for the sound's listener (blast_propagation.h ArrivalTimeAt) a long way off. A cast costs one query
// whatever its length.
constexpr double kReachRadii=3.0,kLeastReach=250.0;
// The capture sphere: about this many rays of a free field pass through it.
constexpr double kExpectedCaptures=5.0;
// A capture sphere is never smaller than this (m): near the burst the pieces are packed tight anyway.
constexpr double kLeastCaptureRange=0.5;
// A reflected ray starts this far off the face it left (m), so its next cast does not find the same face at 0.
constexpr double kLeaveFace=0.05;
// The Mach stem's height over its face (m): at least a standing man's reach, then rising with the run along the face as
// the triple point climbs (its path's angle over the face about the incidence's excess over the critical angle).
constexpr double kStemLeast=2.0;
// The faces steeper than this (the normal's up part below it) are walls and cliffs: rigid (concrete, rock).
constexpr double kSteepUp=0.45;
// A wave whose shares add up to less than this is not one (a single stray echo of a weak surface).
constexpr double kLeastShare=0.005;

// The share of the energy a face gives back, by its material (plume_material.h's surfaces: the ground terrain_destruct
// knows; docs/feedback/feedback-2026-10-19-terrain-materials.md for the maps' layers). Rigid faces return nearly all of it,
// porous ground swallows part in its pores and in the crater it throws (Kinney & Graham 1985 ch. 8: a surface burst on
// rock acts as about 1.8-2 W, on soil 1.6 W, on sand less): concrete, rock, paving 0.9, metal 0.95, water 0.8 (§3.1),
// soil 0.6, grass 0.55, frozen / snow-covered ground 0.6, sand 0.4. A steep face is a wall or a cliff: 0.9.
inline double ReflectedShare(int surface,double normalUp) noexcept {
    if(std::fabs(normalUp)<kSteepUp)return 0.9;
    switch(surface) {
    case plume::kSoil:return 0.6;
    case plume::kSand:return 0.4;
    case plume::kGrass:return 0.55;
    case plume::kRock:case plume::kConcrete:case plume::kPaving:return 0.9;
    case plume::kMetal:return 0.95;
    case plume::kIce:return 0.6;
    case plume::kWater:return 0.8;
    default:return 0.6;
    }
}

// The critical angle of incidence (radians from the face's normal) past which a shock's reflection is a Mach stem. The
// von Neumann detachment criterion for gamma 1.4 tends to about 40 degrees for strong shocks and opens toward grazing as
// the shock weakens (an acoustic wave reflects regularly at every angle); the engineering charts (TM 5-1300 / UFC
// 3-340-02 fig. 2-9) put the onset between about 40 and 55 degrees over 1 MPa to 10 kPa. Log-linear between those.
constexpr double kMachStrongDeg=40.0,kMachWeakDeg=55.0,kMachStrongPa=1.0e6,kMachWeakPa=1.0e4;
inline double CriticalIncidence(double ps) noexcept {
    constexpr double kDeg=3.14159265358979323846/180.0;
    if(!(ps>0.0))return 90.0*kDeg;
    const double f=std::clamp(std::log10(kMachStrongPa/ps)/std::log10(kMachStrongPa/kMachWeakPa),0.0,1.0);
    return (kMachStrongDeg+(kMachWeakDeg-kMachStrongDeg)*f)*kDeg;
}

inline int RayCount(double yieldKg) noexcept {
    if(!(yieldKg>=kLeastTraceKg))return 0;
    if(yieldKg<=1.0)return kLeastRays;
    const double k=kLeastRays*std::pow(2.0,std::log10(yieldKg)*4.0/3.0);
    return static_cast<int>(std::clamp(k,static_cast<double>(kLeastRays),static_cast<double>(kMostRays)));
}
inline double Reach(double stockRadius) noexcept { return (std::max)(kReachRadii*stockRadius,kLeastReach); }
// The capture sphere's radius over the unfolded length, for K rays: alpha^2 / 4 of the sphere's rays pass a sphere of
// radius alpha L at L, so kExpectedCaptures of them when alpha = 2 sqrt(kExpectedCaptures / K).
inline double CaptureAlpha(int rays) noexcept { return rays>0 ? 2.0*std::sqrt(kExpectedCaptures/rays) : 0.0; }

// The i-th of K directions evenly over the sphere (the Fibonacci lattice).
inline D3 SphereDir(int i,int k) noexcept {
    constexpr double kGolden=2.39996322972865332;   // pi (3 - sqrt 5)
    const double y=1.0-2.0*(i+0.5)/k;
    const double r=std::sqrt((std::max)(0.0,1.0-y*y));
    const double phi=kGolden*i;
    return D3{r*std::cos(phi),y,r*std::sin(phi)};
}

// ---- Rays ----------------------------------------------------------------------------------------------------------
// A fixed surface a cast met: its point, its normal (either side: the tracer turns it toward the ray), its material.
struct SurfaceHit { float point[3]{}; float normal[3]{}; int surface=plume::kSoil; };

// One straight piece of a ray.
struct Segment {
    float from[3]{},dir[3]{};
    float length=0.0f;
    float image[3]{};       // its virtual source
    float share=1.0f;       // its energy, over the burst's
    std::uint8_t bounce=0;  // reflections before it
    bool mach=false;        // born of a Mach reflection: the stem below
    float incident[3]{};    // the incident piece's image (the stem's front comes from there)
    float face[3]{},faceNormal[3]{};
    float stemSlope=0.0f;   // the stem's rise per metre run along the face
};
// A ray between casts.
struct RayState {
    D3 at,dir,image;
    double share=1.0;
    int bounce=0;
    bool done=false;
    bool mach=false;
    D3 incident,face,faceNormal;
    double stemSlope=0.0;
};
// What a trace is for: the burst (the point the rays leave from), its stock radius, the rays' reach.
struct TraceSpec {
    D3 centre;
    double radius=0.0;
    double reach=0.0;
    int rays=0;
};
inline TraceSpec SpecFor(const float* centre,double stockRadius) noexcept {
    TraceSpec s;
    s.centre=Of(centre);s.radius=stockRadius;s.reach=Reach(stockRadius);s.rays=RayCount(YieldKg(stockRadius));
    return s;
}
inline RayState StartRay(const TraceSpec& s,int i) noexcept {
    RayState r;
    r.at=s.centre;r.dir=SphereDir(i,s.rays);r.image=s.centre;
    return r;
}

// Advances a ray by one cast (`cast(a, b, SurfaceHit*)`: true with the first fixed surface on a -> b), appending the
// piece it ran. Returns whether the ray goes on.
template<class Cast>
bool StepRay(RayState& r,const TraceSpec& s,Cast&& cast,std::vector<Segment>& out) {
    if(r.done)return false;
    const double used=Len(r.at-r.image);
    const double left=s.reach-used;
    if(!(left>0.1)){r.done=true;return false;}
    const D3 end=r.at+r.dir*left;
    float a[3],b[3];Put(a,r.at);Put(b,end);
    SurfaceHit hit;
    const bool met=cast(a,b,&hit);
    Segment seg;
    Put(seg.from,r.at);Put(seg.dir,r.dir);Put(seg.image,r.image);
    seg.share=static_cast<float>(r.share);
    seg.bounce=static_cast<std::uint8_t>(r.bounce);
    seg.mach=r.mach;
    Put(seg.incident,r.incident);Put(seg.face,r.face);Put(seg.faceNormal,r.faceNormal);
    seg.stemSlope=static_cast<float>(r.stemSlope);
    const D3 p=met ? Of(hit.point) : end;
    const double along=Dot(p-r.at,r.dir);
    if(!met || !(along>=0.0) || !std::isfinite(along)) {
        seg.length=static_cast<float>(left);
        out.push_back(seg);
        r.done=true;
        return false;
    }
    seg.length=static_cast<float>(along);
    out.push_back(seg);
    D3 n=Unit(Of(hit.normal),D3{});
    if(r.bounce>=kMostBounces || Len(n)<0.5){r.done=true;return false;}
    if(Dot(n,r.dir)>0.0)n=n*-1.0;   // the face's side the ray comes from
    const double cosI=std::clamp(-Dot(r.dir,n),0.0,1.0);
    const double incidence=std::acos(cosI);
    // The shock's strength at the face: the ray's own share of the charge at its unfolded distance there.
    const double lHit=Len(p-r.image);
    const double ps=FreeField(lHit,s.radius*std::cbrt((std::max)(r.share,1e-6))).ps;
    const double critical=CriticalIncidence(ps);
    const double keep=ReflectedShare(hit.surface,n.y);
    const D3 incident=r.image;
    r.mach=incidence>critical;
    r.incident=incident;r.face=p;r.faceNormal=n;
    r.stemSlope=r.mach ? std::tan((std::min)(incidence-critical,1.2)) : 0.0;
    r.image=r.image-n*(2.0*Dot(r.image-p,n));
    r.dir=Unit(r.dir-n*(2.0*Dot(r.dir,n)),n);
    r.at=p+n*kLeaveFace;
    r.share*=keep;
    ++r.bounce;
    return true;
}

// ---- What reaches a point -------------------------------------------------------------------------------------------
// One way the burst reaches the point: its unfolded distance (m), its energy share, the direction it travels there.
struct Contribution { double d=0.0,e=0.0; D3 dir; };

// A point close to the face a piece left sees only part of its capture sphere filled: the reflected rays exist on the
// open side alone (those that would pass under the face are still incident ones). The part of the capture disc (across
// the piece, radius r) on the open side, for the weight to make up for (at most 4 times: a point on the face itself).
inline double FaceCut(const Segment& s,D3 p,double r) noexcept {
    const D3 n=Of(s.faceNormal),dir=Of(s.dir);
    if(!(Len(n)>0.5) || !(r>0.0))return 1.0;
    const double over=Dot(p-Of(s.face),n);
    const double c=Dot(dir,n);
    const double across=std::sqrt((std::max)(0.0,1.0-c*c));
    if(across<1e-3)return 1.0;                        // leaving square off the face: the disc lies along it, uncut
    const double h=std::clamp(over/across,-r,r);      // the face's chord across the disc, from its centre
    if(h>=r)return 1.0;
    constexpr double kPi=3.14159265358979323846;
    const double beyond=r*r*std::acos(h/r)-h*std::sqrt(r*r-h*h);   // the disc's part past the chord
    const double kept=1.0-beyond/(kPi*r*r);
    return 1.0/(std::max)(kept,0.25);
}

// The reflected pieces passing the point (bounce >= 1; the direct path is the caller's own test).
inline void Reflections(const Segment* segs,std::size_t count,int rays,const float* point,std::vector<Contribution>& out) {
    const double alpha=CaptureAlpha(rays);
    if(!(alpha>0.0))return;
    const double weight=1.0/kExpectedCaptures;
    const D3 p=Of(point);
    for(std::size_t i=0;i<count;++i) {
        const Segment& s=segs[i];
        if(s.bounce==0 || !(s.share>0.0f))continue;
        const D3 from=Of(s.from),dir=Of(s.dir);
        const double t=Dot(p-from,dir);
        if(!(t>=0.0 && t<=s.length))continue;
        const D3 q=from+dir*t;
        const D3 mirror=Of(s.image);
        const double l=Len(q-mirror);
        const double radius=alpha*(std::max)(l,kLeastCaptureRange);
        if(Len(p-q)>radius)continue;
        Contribution c;
        c.e=s.share*weight*FaceCut(s,p,radius);
        if(s.mach) {
            const D3 face=Of(s.face),n=Of(s.faceNormal);
            const D3 rel=p-face;
            const double over=Dot(rel,n);
            const double run=Len(rel-n*over);
            if(over>=-0.5 && over<=kStemLeast+run*s.stemSlope) {   // in the stem: with the incident front, along the face
                const D3 inc=Of(s.incident);
                c.d=Len(p-inc);
                const D3 go=p-inc;
                c.dir=Unit(go-n*Dot(go,n),Unit(go,dir));
                out.push_back(c);
                continue;
            }
        }
        c.d=Len(p-mirror);
        c.dir=Unit(p-mirror,dir);
        out.push_back(c);
    }
}

// The direct path, clear.
inline Contribution Direct(const float* centre,const float* point) noexcept {
    Contribution c;
    const D3 d=Of(point)-Of(centre);
    c.d=Len(d);c.e=1.0;c.dir=Unit(d,D3{0.0,1.0,0.0});
    return c;
}
// The reflection on the ground under the point (a bullet's charge: §3.3): the face through `ground` with `normal`, its
// material `surface`. None when the burst or the point lies behind that face.
inline bool FootReflection(const float* centre,const float* point,const float* ground,const float* normal,int surface,
                           Contribution* out) noexcept {
    D3 n=Unit(Of(normal),D3{});
    if(Len(n)<0.5)return false;
    const D3 c=Of(centre),p=Of(point),g=Of(ground);
    if(Dot(p-g,n)<0.0)n=n*-1.0;
    if(Dot(c-g,n)<-0.05)return false;   // the burst under the face: no reflection off it here
    const D3 mirror=c-n*(2.0*Dot(c-g,n));
    out->d=Len(p-mirror);
    out->e=ReflectedShare(surface,n.y);
    out->dir=Unit(p-mirror,n);
    return true;
}

// The waves the contributions make at a point `range` m from the burst (blast_physics_logic.h: the samples scale the
// free field at that range). In arrival order; at most kMostArrivals (the first and the strongest others).
inline Arrivals Combine(std::vector<Contribution> all,double stockRadius,double range) {
    Arrivals a;
    if(all.empty() || !(stockRadius>0.0))return a;
    std::sort(all.begin(),all.end(),[](const Contribution& x,const Contribution& y){ return x.d<y.d; });
    struct Group { double d0=0,ta0=0,td0=0,e=0; D3 dir; };
    std::vector<Group> groups;
    for(const Contribution& c:all) {
        if(!(c.e>0.0) || !std::isfinite(c.d))continue;
        const Wave own=FreeField(c.d,stockRadius);
        if(groups.empty() || own.ta-groups.back().ta0>groups.back().td0) {
            Group g;g.d0=c.d;g.ta0=own.ta;g.td0=own.td;
            groups.push_back(g);
        }
        Group& g=groups.back();
        g.e+=c.e;
        g.dir=g.dir+c.dir*c.e;
    }
    const Wave free=FreeField(range,stockRadius);
    if(!free)return a;
    struct Made { PropagationSample s; double load; };
    std::vector<Made> made;
    for(const Group& g:groups) {
        if(g.e<kLeastShare)continue;
        const Wave w=FreeField(g.d0,stockRadius*std::cbrt(g.e));   // the merged charge, at the front's distance
        if(!w)continue;
        Made m;
        m.s.arrival_s=static_cast<float>(w.ta);
        m.s.pressure_scale=static_cast<float>(w.ps/free.ps);
        m.s.impulse_scale=static_cast<float>(w.impulse/free.impulse);
        m.s.wind_dir=ToVec(Unit(g.dir,D3{0.0,1.0,0.0}));
        m.load=Load(w.ps,w.impulse);
        made.push_back(m);
    }
    if(made.size()>static_cast<std::size_t>(kMostArrivals)) {   // the first, then the strongest of the rest, in time order
        std::vector<Made> rest(made.begin()+1,made.end());
        std::stable_sort(rest.begin(),rest.end(),[](const Made& x,const Made& y){ return x.load>y.load; });
        rest.resize(kMostArrivals-1);
        std::stable_sort(rest.begin(),rest.end(),[](const Made& x,const Made& y){ return x.s.arrival_s<y.s.arrival_s; });
        made.resize(1);
        made.insert(made.end(),rest.begin(),rest.end());
    }
    for(const Made& m:made)a.s[a.n++]=m.s;
    return a;
}

// ---- Diffraction: the first-arrival grid ---------------------------------------------------------------------------
// The fixed world round the burst as voxels: per column its floor (the first surface down from the box's top) and its
// ceiling (the first surface up from just over the floor: a cave's roof, an overhang), air between.
constexpr double kLeastCell=2.0;
constexpr int kMostColumns=40,kMostLayers=32;
constexpr double kFloorNone=-1.0e30,kCeilingNone=1.0e30;
struct Grid {
    double origin[3]{};   // the box's low corner
    double h=kLeastCell;
    int nx=0,ny=0,nz=0;
    std::vector<float> floor,ceiling;   // per column (x + z nx)
    std::vector<float> dist;            // the first-arrival path length per cell (m; inf: not reached / solid)
    double source[3]{};
    bool solved=false,reached=false;
    int Columns() const noexcept { return nx*nz; }
    int Index(int x,int y,int z) const noexcept { return x+nx*(z+nz*y); }
    double CellX(int x) const noexcept { return origin[0]+(x+0.5)*h; }
    double CellY(int y) const noexcept { return origin[1]+(y+0.5)*h; }
    double CellZ(int z) const noexcept { return origin[2]+(z+0.5)*h; }
    bool Solid(int x,int y,int z) const noexcept {
        const int c=x+nx*z;
        const double cy=CellY(y);
        return cy<floor[c] || cy>ceiling[c];
    }
    bool Inside(int x,int y,int z) const noexcept { return x>=0 && y>=0 && z>=0 && x<nx && y<ny && z<nz; }
    // Whether the box holds a point (with a cell to spare round it).
    bool Covers(const float* p) const noexcept {
        if(nx<=0)return false;
        return p[0]>=origin[0]+h && p[0]<=origin[0]+(nx-1)*h && p[1]>=origin[1]+h && p[1]<=origin[1]+(ny-1)*h &&
               p[2]>=origin[2]+h && p[2]<=origin[2]+(nz-1)*h;
    }
};
// The box round the burst and the points the direct path does not reach: room to go round the obstacles between them
// (a third of their spread, at least 8 m) and over them (at least 15 m over the highest, 6 m under the lowest).
inline Grid GridFor(const float* centre,const float* const* points,std::size_t count) {
    Grid g;
    double lo[3]={centre[0],centre[1],centre[2]},hi[3]={centre[0],centre[1],centre[2]};
    for(std::size_t i=0;i<count;++i)for(int k=0;k<3;++k){lo[k]=(std::min)(lo[k],static_cast<double>(points[i][k]));hi[k]=(std::max)(hi[k],static_cast<double>(points[i][k]));}
    const double spread=(std::max)(hi[0]-lo[0],hi[2]-lo[2]);
    const double pad=(std::max)(8.0,spread/3.0);
    const double wide=spread+2.0*pad;
    g.h=(std::max)(kLeastCell,wide/kMostColumns);
    const double below=(std::max)(6.0,2.0*g.h),above=(std::max)(15.0,4.0*g.h);
    g.origin[0]=lo[0]-pad;g.origin[2]=lo[2]-pad;g.origin[1]=lo[1]-below;
    g.nx=(std::min)(kMostColumns,static_cast<int>(std::ceil((hi[0]-lo[0]+2.0*pad)/g.h)));
    g.nz=(std::min)(kMostColumns,static_cast<int>(std::ceil((hi[2]-lo[2]+2.0*pad)/g.h)));
    g.ny=(std::min)(kMostLayers,static_cast<int>(std::ceil((hi[1]-lo[1]+below+above)/g.h)));
    g.nx=(std::max)(g.nx,3);g.ny=(std::max)(g.ny,3);g.nz=(std::max)(g.nz,3);
    g.floor.assign(static_cast<std::size_t>(g.Columns()),static_cast<float>(kFloorNone));
    g.ceiling.assign(static_cast<std::size_t>(g.Columns()),static_cast<float>(kCeilingNone));
    return g;
}
inline double GridTop(const Grid& g) noexcept { return g.origin[1]+g.ny*g.h; }
inline double GridBottom(const Grid& g) noexcept { return g.origin[1]; }
// Column c's x, z (its centre).
inline void ColumnAt(const Grid& g,int c,double* x,double* z) noexcept { *x=g.CellX(c%g.nx);*z=g.CellZ(c/g.nx); }

// The first-arrival path lengths from `source` over the air cells (first-order fast marching, 6 neighbours; the cells
// round the source seeded with their straight distance).
inline void Solve(Grid& g,const float* source) {
    g.solved=true;
    g.source[0]=source[0];g.source[1]=source[1];g.source[2]=source[2];
    const std::size_t cells=static_cast<std::size_t>(g.nx)*g.ny*g.nz;
    constexpr float kInf=std::numeric_limits<float>::infinity();
    g.dist.assign(cells,kInf);
    if(!cells)return;
    std::vector<std::uint8_t> known(cells,0);
    using Item=std::pair<float,int>;
    std::priority_queue<Item,std::vector<Item>,std::greater<Item>> heap;
    int sx=static_cast<int>(std::floor((source[0]-g.origin[0])/g.h));
    int sy=static_cast<int>(std::floor((source[1]-g.origin[1])/g.h));
    int sz=static_cast<int>(std::floor((source[2]-g.origin[2])/g.h));
    if(!g.Inside(sx,(std::clamp)(sy,0,g.ny-1),sz))return;
    sy=(std::clamp)(sy,0,g.ny-1);
    // A burst on the ground sits in its floor's cell: the air over it is where the wave starts.
    while(sy<g.ny && g.Solid(sx,sy,sz))++sy;
    if(sy>=g.ny)return;
    for(int dz=-2;dz<=2;++dz)for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx) {
        const int x=sx+dx,y=sy+dy,z=sz+dz;
        if(!g.Inside(x,y,z) || g.Solid(x,y,z))continue;
        const double ex=g.CellX(x)-source[0],ey=g.CellY(y)-source[1],ez=g.CellZ(z)-source[2];
        const double d=std::sqrt(ex*ex+ey*ey+ez*ez);
        if(d>2.0*g.h)continue;
        const int i=g.Index(x,y,z);
        if(static_cast<float>(d)<g.dist[i]){g.dist[i]=static_cast<float>(d);heap.push({g.dist[i],i});}
    }
    const auto at=[&](int x,int y,int z) noexcept -> double {
        if(!g.Inside(x,y,z))return kInf;
        const int i=g.Index(x,y,z);
        return known[i] ? g.dist[i] : kInf;
    };
    while(!heap.empty()) {
        const Item top=heap.top();heap.pop();
        const int i=top.second;
        if(known[i] || top.first>g.dist[i])continue;
        known[i]=1;
        const int x=i%g.nx,z=(i/g.nx)%g.nz,y=i/(g.nx*g.nz);
        const int nb[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
        for(const auto& o:nb) {
            const int X=x+o[0],Y=y+o[1],Z=z+o[2];
            if(!g.Inside(X,Y,Z) || g.Solid(X,Y,Z))continue;
            const int j=g.Index(X,Y,Z);
            if(known[j])continue;
            double a[3]={(std::min)(at(X-1,Y,Z),at(X+1,Y,Z)),(std::min)(at(X,Y-1,Z),at(X,Y+1,Z)),(std::min)(at(X,Y,Z-1),at(X,Y,Z+1))};
            std::sort(a,a+3);
            double t=a[0]+g.h;   // one axis
            if(t>a[1]) {          // two
                const double s=a[0]+a[1],q=a[0]*a[0]+a[1]*a[1];
                const double disc=s*s-2.0*(q-g.h*g.h);
                if(disc>=0.0)t=(s+std::sqrt(disc))/2.0;
                if(t>a[2]) {      // three
                    const double s3=s+a[2],q3=q+a[2]*a[2];
                    const double d3=s3*s3-3.0*(q3-g.h*g.h);
                    if(d3>=0.0)t=(s3+std::sqrt(d3))/3.0;
                }
            }
            if(static_cast<float>(t)<g.dist[j]){g.dist[j]=static_cast<float>(t);heap.push({g.dist[j],j});}
        }
    }
    g.reached=true;
}

// Whether the straight line a -> b runs through air in the grid (sampled every half cell).
inline bool GridClear(const Grid& g,D3 a,D3 b) noexcept {
    const double l=Len(b-a);
    const int steps=(std::max)(1,static_cast<int>(std::ceil(l/(0.5*g.h))));
    for(int i=1;i<steps;++i) {
        const D3 p=a+(b-a)*(static_cast<double>(i)/steps);
        const int x=static_cast<int>(std::floor((p.x-g.origin[0])/g.h)),y=static_cast<int>(std::floor((p.y-g.origin[1])/g.h)),
                  z=static_cast<int>(std::floor((p.z-g.origin[2])/g.h));
        if(g.Inside(x,y,z) && g.Solid(x,y,z))return false;
    }
    return true;
}

// The diffracted path to a point: from the grid's field, walked back down its slope to the burst, pulled taut through
// the grid (its corners the edges it bends round). Its length, its pressure over the free field's at that length
// (Maekawa per corner), its direction at the point. False: the grid holds no path there.
struct Bent { double length=0.0,pressure=0.0; D3 dir; int corners=0; };
inline bool Diffracted(const Grid& g,const float* point,double stockRadius,Bent* out) {
    if(!g.reached || !g.Covers(point))return false;
    const D3 p=Of(point);
    const int px=static_cast<int>(std::floor((p.x-g.origin[0])/g.h)),py=static_cast<int>(std::floor((p.y-g.origin[1])/g.h)),
              pz=static_cast<int>(std::floor((p.z-g.origin[2])/g.h));
    // The air cell next to the point it is reached through soonest (a target on the ground sits in its floor's cell).
    int best=-1;double bestD=std::numeric_limits<double>::infinity();
    for(int dz=-1;dz<=1;++dz)for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
        const int x=px+dx,y=py+dy,z=pz+dz;
        if(!g.Inside(x,y,z) || g.Solid(x,y,z))continue;
        const int i=g.Index(x,y,z);
        if(!std::isfinite(g.dist[i]))continue;
        const D3 c{g.CellX(x),g.CellY(y),g.CellZ(z)};
        const double d=g.dist[i]+Len(p-c);
        if(d<bestD){bestD=d;best=i;}
    }
    if(best<0)return false;
    // Down the field to the source: the path's cells.
    std::vector<D3> path;
    path.push_back(p);
    int cur=best;
    const int most=4*(g.nx+g.ny+g.nz);
    for(int step=0;step<most;++step) {
        const int x=cur%g.nx,z=(cur/g.nx)%g.nz,y=cur/(g.nx*g.nz);
        path.push_back(D3{g.CellX(x),g.CellY(y),g.CellZ(z)});
        int next=-1;float nd=g.dist[cur];
        for(int dz=-1;dz<=1;++dz)for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
            const int X=x+dx,Y=y+dy,Z=z+dz;
            if(!g.Inside(X,Y,Z) || g.Solid(X,Y,Z))continue;
            const int j=g.Index(X,Y,Z);
            if(g.dist[j]<nd){nd=g.dist[j];next=j;}
        }
        if(next<0)break;
        cur=next;
    }
    const D3 src{g.source[0],g.source[1],g.source[2]};
    path.push_back(src);
    // Pulled taut: from each corner, the farthest path point it sees in a straight line is the next corner.
    std::vector<D3> taut;
    taut.push_back(p);
    std::size_t anchor=0;
    while(anchor+1<path.size()) {
        std::size_t reach=anchor+1;
        for(std::size_t k=path.size()-1;k>anchor+1;--k)if(GridClear(g,path[anchor],path[k])){reach=k;break;}
        taut.push_back(path[reach]);
        anchor=reach;
    }
    double length=0.0;
    for(std::size_t k=1;k<taut.size();++k)length+=Len(taut[k]-taut[k-1]);
    const Wave w=FreeField(length,stockRadius);
    const double lambda=2.0*kC0*(w ? w.td : 1e-3);
    double pressure=1.0;
    int corners=0;
    for(std::size_t k=1;k+1<taut.size();++k) {
        const double delta=Len(taut[k]-taut[k-1])+Len(taut[k+1]-taut[k])-Len(taut[k+1]-taut[k-1]);
        const double n=2.0*(std::max)(0.0,delta)/lambda;
        pressure*=1.0/std::sqrt(3.0+20.0*n);
        ++corners;
    }
    // The direct line is blocked (the caller's test) yet the grid finds no corner (an obstacle finer than its cells):
    // one edge at grazing, Maekawa's N = 0.
    if(!corners){pressure=1.0/std::sqrt(3.0);corners=1;}
    out->length=length;out->pressure=pressure;out->corners=corners;
    out->dir=Unit(taut[0]-taut[1],Unit(p-src,D3{0.0,1.0,0.0}));
    return true;
}

// The share of the burst's charge whose free-field overpressure at `d` m is `factor` times the whole charge's (the
// virtual charge of a wave weakened on its way: bisection, Ps grows with the charge at a fixed distance).
inline double ShareForPressure(double d,double stockRadius,double factor) noexcept {
    if(!(factor>0.0) || !(stockRadius>0.0))return 0.0;
    if(factor>=1.0)return 1.0;
    const double want=factor*FreeField(d,stockRadius).ps;
    double lo=0.0,hi=1.0;
    for(int i=0;i<50;++i) {
        const double mid=0.5*(lo+hi);
        if(FreeField(d,stockRadius*std::cbrt(mid)).ps<want)lo=mid; else hi=mid;
    }
    return 0.5*(lo+hi);
}
// The diffracted path as a contribution.
inline Contribution FromBent(const Bent& b,double stockRadius) noexcept {
    Contribution c;
    c.d=b.length;c.e=ShareForPressure(b.length,stockRadius,b.pressure);c.dir=b.dir;
    return c;
}

}  // namespace prop
}  // namespace crew::blast
