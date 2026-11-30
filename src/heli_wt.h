// The War Thunder style horizontal flight of a stock helicopter the player flies with the mouse (heli.cpp AimFly; the
// user, 2026-11-30: 「完全可以重新设计。抄一下战雷的速度之类的，还有阻力什么的。直升机也是」).
// Before, W / S set a speed and the stock velocity law (docs/aircraft-re.md §2: v' = d v + b (k stick - d v)) was
// steered straight at it: no inertia, no drag, the nose's tilt only a picture. Now the rotor disk's tilt is the force:
//  - the disk tilts (W / S, A / D, the coordinated bank of a turn, the hover mode's brake) at most kDiskTilt, easing to it
//    with the stock attitude's own lag (+0x1644, the same lerp 0x654E69 runs on the nose), and its tilt accelerates the
//    craft g tan(tilt) that way, divided by its stores' weight (store_burden.h; HeliMass);
//  - drag along the nose c1 v + c2 v^2, kLinearShare of it linear at the top speed (the rotor's H-force: a level disk
//    still slows it), the rest the airframe's v^2; sideways and backwards the same law for a kSideTop share of the top
//    speed (the fuselage's side, the tail first): a full disk tilt holds exactly `top` forward, kSideTop of it across;
//  - a climb is paid for in horizontal speed and a dive gains it (the power traded, kClimbTrade g vy v / top^2);
//  - the turn's bank comes out of the same disk tilt: a hard turn at speed leaves little of it forward, and the velocity
//    the nose turned off of is bled by the side drag (a turn costs speed);
//  - the instructor coordinates: with A / D let go it banks the sideslip away in kSlipSec (the hover mode's brake in its
//    PlayerHeliStopSec), and a turn banks for its centripetal up to kTurnBank (the collective's load: steeper than the
//    disk's forward most, so a turn at speed is a few deg/s and nothing is left to hold the speed).
// The velocity this asks is flown by the stock law itself, one native step at a time (NativeStick): the stick that takes
// the body's velocity v to v + a / 60 through v' = d (1 - b) v + b k stick, on the params heli.cpp PlayerAssist leaves
// (its stock b and d, k raised to Authority / b so a stick of at most 1 covers any step this model asks). The state is
// the body's own velocity: a wall that stopped it stopped the model too.
// Pure math (no EDF.dll): tools/heli_wt_check.cpp flies it against the stock law and prints the War Thunder figures.
#pragma once
#include <cmath>

namespace crew {
namespace heliwt {
constexpr float kG=9.8f;              // m/s^2: the tilt's acceleration is g tan(tilt) (a physical g: this is a design law)
constexpr float kDiskTilt=0.611f;     // rad (35 deg, the Eros 506's stock max tilt): the most the disk tilts, 6.9 m/s^2
constexpr float kLinearShare=0.5f;    // of the drag at the top speed, the linear part
constexpr float kSideTop=0.35f;       // the sideways / backwards top speed, of the forward top
constexpr float kSideShare=0.6f;      // A / D: the disk tilt of a sidestep, of the most (W + D keeps 80 % forward)
constexpr float kClimbTrade=1.0f;     // the horizontal power a climb takes (1: all of g vy, at the top speed)
constexpr float kTurnBank=1.047f;     // rad (60 deg): the steepest bank of a turn / sidestep (17 m/s^2)
constexpr float kSlipSec=1.0f;        // s: the instructor's sideslip let go of A / D in the flight mode
constexpr float kAuthority=2.5f;      // m/s a native frame: the least b k (unweighted) PlayerAssist gives the stock law
constexpr float kFrame=1.0f/60.0f;    // s: the stock law's step (slot 57 runs once a frame)

inline float Clamp(float x,float lo,float hi) noexcept { return x<lo ? lo : x>hi ? hi : x; }
inline float Most() noexcept { return kG*std::tan(kDiskTilt); }   // m/s^2: a full disk tilt's acceleration

// The drag (m/s^2, >= 0) at `speed` along an axis whose top (a full disk tilt's steady speed) is `axisTop`.
inline float Drag(float speed,float axisTop) noexcept {
    if(!(axisTop>1e-3f))return 0.0f;
    const float s=std::fabs(speed)/axisTop;
    return Most()*(kLinearShare*s+(1.0f-kLinearShare)*s*s);
}
// The steady speed an acceleration `accel` (>= 0) holds against that drag: the root of the quadratic.
inline float Steady(float accel,float axisTop) noexcept {
    if(!(accel>0.0f) || !(axisTop>1e-3f))return 0.0f;
    const float a=(1.0f-kLinearShare),b=kLinearShare,c=-accel/Most();   // in s = speed / axisTop
    const float s=a>1e-6f ? (-b+std::sqrt(b*b-4.0f*a*c))/(2.0f*a) : -c/b;
    return s*axisTop;
}
// The top speed of a craft whose stores weigh it `mass` times (thrust / mass against the same drag).
inline float TopOf(float top,float mass) noexcept {
    return mass>1.0f && std::isfinite(mass) ? Steady(Most()/mass,top) : top;
}

inline float TurnMost() noexcept { return kG*std::tan(kTurnBank); }   // m/s^2: the steepest bank's

// The stock law's authority b k (m/s a frame at a full stick) PlayerAssist gives a craft of damping `d` and blend `b`:
// at least kAuthority, and twice what holding `top` against its own d (1 - b) and a full tilt's step take, so a stick of
// at most 1 flies the model's step even with stores halving its blend (HeliPhysicsHook: B / mass, the decay less).
inline float Authority(float d,float b,float top) noexcept {
    const float need=top*(1.0f-d*(1.0f-b))+TurnMost()*kFrame;
    return std::isfinite(need) && 2.0f*need>kAuthority ? 2.0f*need : kAuthority;
}

// The disk's tilt (rad): `fore` + nose down (accelerating along the nose), `right` + accelerating along the heading's
// row 0 (the stock lateral channel's +, whose roll is -maxTilt x it: docs/aircraft-re.md §2).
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
inline Tilt Wanted(const Ask& k,const float* vel,const float* fwd,const float* right) noexcept {
    if(k.still)return Tilt{0.0f,0.0f};
    const float most=Most(),u=Dot(vel,fwd),w=Dot(vel,right);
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

// The horizontal acceleration (world, m/s^2; out[1] 0) of the disk at `at` on a craft flying `vel` (world, m/s) with the
// level heading rows `fwd` / `right` (units), its top speed `top`, its stores' weight `mass`.
inline void Accel(const Tilt& at,const float* vel,const float* fwd,const float* right,float top,float mass,float* out) noexcept {
    const float m=mass>1.0f && std::isfinite(mass) ? mass : 1.0f,side=kSideTop*top;
    const float tf=kG*std::tan(at.fore)/m,tr=kG*std::tan(at.right)/m;
    const float u=Dot(vel,fwd),w=Dot(vel,right);
    const float df=(u>=0.0f ? -1.0f : 1.0f)*Drag(u,u>=0.0f ? top : side),dr=(w>=0.0f ? -1.0f : 1.0f)*Drag(w,side);
    const float trade=top>1e-3f && std::isfinite(vel[1]) ? -kClimbTrade*kG*vel[1]/(top*top) : 0.0f;
    for(int i=0;i<3;i+=2)out[i]=(tf+df)*fwd[i]+(tr+dr)*right[i]+trade*vel[i];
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
inline float Heading(const Tilt& want,float top,float mass) noexcept {
    const float m=mass>1.0f && std::isfinite(mass) ? mass : 1.0f,a=kG*std::tan(want.fore)/m;
    return a>=0.0f ? Steady(a,top) : -Steady(-a,kSideTop*top);
}
}  // namespace heliwt
}  // namespace crew
