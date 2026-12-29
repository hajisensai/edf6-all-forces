// The War Thunder style horizontal flight of a stock helicopter the player flies with the mouse (heli.cpp AimFly; the
// user, 2026-11-30: 「完全可以重新设计。抄一下战雷的速度之类的，还有阻力什么的。直升机也是」, then 「你要弄成那种根据
// 机体具体的速度和重量来吧，为什么是固定的值。还有不同机体的阻力之类的都不同吧」: each flies as its real prototype,
// heli_aero.h).
// Before, W / S set a speed and the stock velocity law (docs/re/aircraft-re.md §2: v' = d v + b (k stick - d v)) was
// steered straight at it: no inertia, no drag, the nose's tilt only a picture. Now the rotor disk's tilt is the force:
//  - the disk tilts (W / S, A / D, the coordinated bank of a turn, the hover mode's brake) at most its prototype's
//    maxTilt forward, easing to it with the stock attitude's own lag (+0x1644, the same lerp 0x654E69 runs on the nose);
//    the rotor's thrust holding the weight up, its tilt pushes m g tan(tilt) that way;
//  - the push along the motion is what the drive's power left over can drive (heliaero::Spare: the drive less the
//    rotor's induced and profile power at this speed, less the climb's m g vy; a dive gives power back), and past the
//    airframe's Vne it holds the speed (no faster);
//  - the drags: the fuselage's rho/2 f v^2 along the nose (its flat-plate area f), the rotor's H-force along the motion
//    (a level disk still slows it), sideways and backwards a side area set so a sidestep's tilt (kSideShare of the
//    most) holds the prototype's published sideward limit; each over the craft's own mass (its stores' weight on top);
//  - the turn's bank comes out of the same disk tilt: a hard turn at speed leaves little of it forward, and the velocity
//    the nose turned off of is bled by the side drag (a turn costs speed);
//  - the instructor coordinates: with A / D let go it banks the sideslip away in kSlipSec (the hover mode's brake in its
//    PlayerHeliStopSec), and a turn banks for its centripetal up to kTurnBank.
// The velocity this asks is flown by the stock law itself, one native step at a time (NativeStick): the stick that takes
// the body's velocity v to v + a / 60 through v' = d (1 - b) v + b k stick, on the params heli.cpp PlayerAssist leaves
// (its stock b and d, k raised to Authority / b so a stick of at most 1 covers any step this model asks). The state is
// the body's own velocity: a wall that stopped it stopped the model too.
// Pure math (no EDF.dll): tools/heli_aim_check.cpp flies each prototype on the stock law and prints its figures.
#pragma once
#include <cmath>
#include "heli_aero.h"

namespace crew {
namespace heliwt {
using heliaero::Rotorcraft;
using atmo::Air;
constexpr float kG=heliaero::kG;
constexpr float kSideShare=0.6f;      // A / D: the disk tilt of a sidestep, of the most
constexpr float kTurnBank=1.047f;     // rad (60 deg): the steepest bank of a turn / sidestep (17 m/s^2)
constexpr float kSlipSec=1.0f;        // s: the instructor's sideslip let go of A / D in the flight mode
constexpr float kAuthority=2.5f;      // m/s a native frame: the least b k (unweighted) PlayerAssist gives the stock law
constexpr float kFrame=1.0f/60.0f;    // s: the stock law's step (slot 57 runs once a frame)
constexpr float kPushFrom=0.5f;       // m/s: below it the power does not limit the push (power / speed has no meaning)

inline float Clamp(float x,float lo,float hi) noexcept { return x<lo ? lo : x>hi ? hi : x; }
inline float Most(const Rotorcraft& r) noexcept { return kG*std::tan(r.maxTilt); }   // m/s^2: a full forward tilt's
inline float TurnMost() noexcept { return kG*std::tan(kTurnBank); }                  // m/s^2: the steepest bank's

// The side / rear area (m^2) whose drag with the H-force holds a sidestep's tilt at the published sideward limit (at
// the prototype's mission weight, at sea level: an area, the same at any height).
inline float SideArea(const Rotorcraft& r) noexcept {
    const float s=r.sideLimit,push=r.mass*kSideShare*Most(r)-heliaero::HForce(r,s);
    return push>0.0f && s>0.1f ? push/heliaero::Parasite(1.0f,s) : r.flatPlate;
}

// The net force (N) along the motion at `speed` (>= 0) of a push `push` (N) that way, level, the craft weighing `mass`
// kg, its area `area` that way: the push the power drives, past Vne no more than the drags, less the drags.
inline float Net(const Rotorcraft& r,float speed,float push,float area,float mass,float climb,
                 const Air& air=atmo::kSeaLevel) noexcept {
    const float drag=heliaero::Parasite(area,speed,air)+heliaero::HForce(r,speed,air);
    if(push>0.0f && speed>kPushFrom)push=std::fmin(push,std::fmax(heliaero::Spare(r,speed,climb,mass,air),0.0f)/speed);
    if(speed>=r.vne && push>drag)push=drag;
    return push-drag;
}
// The steady speed (m/s, >= 0) a push of `accel` m/s^2 that way holds against those (bisected).
inline float Steady(const Rotorcraft& r,float accel,float area,float mass,const Air& air=atmo::kSeaLevel) noexcept {
    if(!(accel>0.0f) || !(mass>0.0f))return 0.0f;
    const float push=accel*mass;
    if(Net(r,r.vne,push,area,mass,0.0f,air)>=0.0f)return r.vne;
    float lo=0.0f,hi=r.vne;
    for(int i=0;i<40;++i){const float mid=0.5f*(lo+hi);(Net(r,mid,push,area,mass,0.0f,air)>0.0f ? lo : hi)=mid;}
    return lo;
}
// The top speed with the stores weighing it `heavy` times its mission weight: a full forward tilt's steady speed (in
// `air`: heli.cpp hands it the air at its height).
inline float TopOf(const Rotorcraft& r,float heavy,const Air& air=atmo::kSeaLevel) noexcept {
    return Steady(r,Most(r),r.flatPlate,heliaero::Mass(r,heavy),air);
}

// The stock law's authority b k (m/s a frame at a full stick) PlayerAssist gives a craft of damping `d` and blend `b`:
// at least kAuthority, and twice what holding its Vne against its own d (1 - b) and the steepest bank's step take, so a
// stick of at most 1 flies the model's step even with stores halving its blend (HeliPhysicsHook: B / mass, the decay less).
inline float Authority(float d,float b,const Rotorcraft& r) noexcept {
    const float need=r.vne*(1.0f-d*(1.0f-b))+TurnMost()*kFrame;
    return std::isfinite(need) && 2.0f*need>kAuthority ? 2.0f*need : kAuthority;
}

// The disk's tilt (rad): `fore` + nose down (accelerating along the nose), `right` + accelerating along the heading's
// row 0 (the stock lateral channel's +, whose roll is -maxTilt x it: docs/re/aircraft-re.md §2).
struct Tilt { float fore,right; };
// The keys and the flight's state for the tilt wanted (Ask).
struct Ask {
    float fore,side;   // W / S, D / A: -1..1
    float turn;        // rad/s, + the heading angle growing (the instructor's: aim::kTurnGain per rad off, at most its rate)
    float stopSec;     // the hover mode's brake, s (> 0): the keys let go, the disk tilts against the motion; 0 coasts
    bool still;        // on the ground or lifting off: the disk level
};

inline float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[2]*b[2]; }

// The tilt wanted (see the top): the lateral first (the turn's centripetal along row 0 plus A / D, else the sideslip
// banked away), at most kTurnBank; the forward (W / S, or the hover mode's brake) in what is left of the disk's most.
inline Tilt Wanted(const Rotorcraft& r,const Ask& k,const float* vel,const float* fwd,const float* right) noexcept {
    if(k.still)return Tilt{0.0f,0.0f};
    const float most=Most(r),u=Dot(vel,fwd),w=Dot(vel,right);
    // The centripetal of the heading turning at `turn` with the speed along the nose: u w (d nose / d angle) on row 0.
    const float d[3]={fwd[2],0.0f,-fwd[0]};
    const float bank=TurnMost();
    float ar=std::isfinite(k.turn) ? Clamp(u*k.turn*Dot(d,right),-bank,bank) : 0.0f;
    const bool brake=k.stopSec>0.0f;
    if(k.side!=0.0f)ar+=Clamp(k.side,-1.0f,1.0f)*kSideShare*most;
    else ar-=w/(brake ? k.stopSec : kSlipSec);
    ar=Clamp(ar,-bank,bank);
    const float left=std::sqrt(std::fmax(most*most-ar*ar,0.0f));
    float af=k.fore!=0.0f ? Clamp(k.fore,-1.0f,1.0f)*most : brake ? -u/k.stopSec : 0.0f;
    af=Clamp(af,-left,left);
    return Tilt{std::atan(af/kG),std::atan(ar/kG)};
}

// The tilt eased toward `want` as the stock attitude eases its nose (`smooth` a frame, `dt` s of frames).
inline void Ease(Tilt& at,const Tilt& want,float smooth,float dt) noexcept {
    const float s=Clamp(smooth,0.0f,1.0f),frames=Clamp(dt/kFrame,0.0f,4.0f);
    const float share=1.0f-std::pow(1.0f-s,frames);
    at.fore+=(want.fore-at.fore)*share;at.right+=(want.right-at.right)*share;
}

// The horizontal acceleration (world, m/s^2; out[1] 0) of the disk at `at` on prototype `r`, its stores weighing it
// `heavy` times, flying `vel` (world, m/s; vel[1] its climb) with the level heading rows `fwd` / `right` (units).
inline void Accel(const Rotorcraft& r,float heavy,const Tilt& at,const float* vel,const float* fwd,const float* right,
                  float* out,const Air& air=atmo::kSeaLevel) noexcept {
    const float m=heliaero::Mass(r,heavy),side=SideArea(r);
    const float u=Dot(vel,fwd),w=Dot(vel,right),speed=std::sqrt(u*u+w*w);
    const float climb=std::isfinite(vel[1]) ? vel[1] : 0.0f;
    // The drags (N) in the heading's frame: each axis its own area, the rotor's H-force along the motion.
    const float hf=speed>1e-3f ? heliaero::HForce(r,speed,air)/speed : 0.0f;
    const float df=-heliaero::Parasite(u>=0.0f ? r.flatPlate : side,u,air)*(u>=0.0f ? 1.0f : -1.0f)-hf*u;
    const float dr=-heliaero::Parasite(side,w,air)*(w>=0.0f ? 1.0f : -1.0f)-hf*w;
    // The disk's push: along the motion what the drive's power left drives, at Vne no more than the drags.
    float pf=m*kG*std::tan(at.fore),pr=m*kG*std::tan(at.right);
    if(speed>kPushFrom) {
        const float eu=u/speed,ew=w/speed,along=pf*eu+pr*ew,drag=-(df*eu+dr*ew);
        float cap=along;
        if(along>0.0f)cap=std::fmin(along,std::fmax(heliaero::Spare(r,speed,climb,m,air),0.0f)/speed);
        if(speed>=r.vne && cap>drag)cap=drag;
        pf+=(cap-along)*eu;pr+=(cap-along)*ew;
    }
    const float af=(pf+df)/m,ar=(pr+dr)/m;
    for(int i=0;i<3;i+=2)out[i]=af*fwd[i]+ar*right[i];
    out[1]=0.0f;
}

// The stock law's stick for the step: v' = D v + B stick along the rows (D = d (1 - b), B = b k; `b` as the step uses it,
// its stores weighing it), the stick that brings the body's `vel` to vel + `acc` / 60. A stick past 1 (B too small for
// the step) is cut to 1 along its own way. Returns false where the law's numbers cannot fly it (sticks 0).
inline bool NativeStick(const float* vel,const float* acc,float d,float b,float k,const float* fwd,const float* right,float* forward,
                        float* lateral) noexcept {
    *forward=*lateral=0.0f;
    const float big=b*k,keep=d*(1.0f-b);
    if(!std::isfinite(big+keep) || !(big>1e-6f))return false;
    float c[3]={0.0f,0.0f,0.0f};
    for(int i=0;i<3;i+=2)c[i]=(vel[i]+acc[i]*kFrame-keep*vel[i])/big;
    float f=Dot(c,fwd),l=Dot(c,right);
    const float len=std::sqrt(f*f+l*l);
    if(len>1.0f){f/=len;l/=len;}
    *forward=f;*lateral=l;
    return true;
}

// The forward speed the tilt wanted is heading for (the HUD's speed set): its steady speed along the nose (backwards
// for a nose up), 0 for a level disk.
inline float Heading(const Rotorcraft& r,float heavy,const Tilt& want,const Air& air=atmo::kSeaLevel) noexcept {
    const float m=heliaero::Mass(r,heavy),a=kG*std::tan(want.fore);
    return a>=0.0f ? Steady(r,a,r.flatPlate,m,air) : -Steady(r,-a,SideArea(r),m,air);
}
}  // namespace heliwt
}  // namespace crew
