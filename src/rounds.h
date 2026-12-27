// A vehicle weapon's round in flight as the game steps it (docs/re/hud-re.md §7), kept apart from the game so it can be
// checked off it (tools/rounds_check.cpp builds this header alone; no EDF.dll in here).
//  - Arc: every round class whose update leaves its velocity to the bullet core's BulletControl (SolidBullet01 and
//    Rail, RocketBullet01, GrenadeBullet01, LaserBullet01, FlameBullet02, AcidBullet01...): a frame, v += drop, then
//    p += v (m/frame, m/frame^2; 0x233DC4 / 0x234AA7: semi-implicit Euler).
//  - Motor: MissileBullet01 flying straight (Ammo_CustomParameter[0] 0, the rockets: the 409's, the Depth Crawler's,
//    the Begaruta's). Its update (slot 5, 0x26A880) keeps two velocities of its own, `own` (+0x13D0, along the rail: the
//    round's AmmoSpeed at spawn) and `inh` (+0x13E0, the shooter's velocity it took on), and its age (+0x1400, from 0):
//      before ignition (age < CP[7][0]): inh = inh * CP[7][1]; own = own * CP[7][2] (1 if not given);
//                                        inh += the frame's gravity (+0x13F0 = AmmoGravityFactor g / 3600)
//      from ignition on: inh *= 0.9 (0x17A1D80); own's length += CP[4] (never below 0, 0x4D940), then at most
//                        CP[6] (0x23F4E0); its direction never turns (type 0)
//    then hands the core own + inh (x 60, m/s: 0x235540), and the core's BulletControl adds its gravity once more
//    before moving it: a frame moves the round by own + inh + drop. So the drop does not build up after ignition (inh
//    is rewritten from its own state each frame): a powered rocket sinks a fixed drop a frame; before ignition it
//    falls with inh, its fall damped by CP[7][1] towards drop / (1 - CP[7][1]).
// The impact: the first ground along the path, a map ray a segment of frames (FirstHit, with the caller's ray).
#pragma once
#include "atmosphere.h"
#include <cmath>
#include <limits>
#include <cstring>

namespace crew {
struct RoundModel;
namespace rounds {
struct Arc { float vel[3],drop[3]; };
inline void Step(Arc& a,float* p) noexcept {
    for(int i=0;i<3;++i){a.vel[i]+=a.drop[i];p[i]+=a.vel[i];}
}

// A release candidate needs a full terrain traversal only when some
// first contact can put it inside the moving target's horizontal radius.
// Do not use this screen to predict an impact, for a sight or for a
// sortie carpet. Those callers require the actual first contact.
struct AimWindow {const float* point;const float* velocity;float radius;};
inline bool MayApproach(const Arc& arc,const float* from,int frames,const AimWindow& aim) noexcept {
    // Only a straight horizontal projection. All powered, curved, long
    // or malformed inputs retain the canonical segment-by-segment path.
    if(arc.drop[0]!=0.f || arc.drop[2]!=0.f || frames<=0 || frames>4096 ||
       !from || !aim.point || !aim.velocity || !(aim.radius>0.f && aim.radius<10000.f))return true;
    // Keep malformed/overflowing Y data on FirstHit's original path too:
    // that coordinate participates in the native hit's length and time.
    if(!(std::abs(from[1])<1.e8f && std::abs(arc.vel[1])<1.e6f && std::abs(arc.drop[1])<1.e4f))return true;
    const double dx=double(from[0])-aim.point[0],dz=double(from[2])-aim.point[2];
    const double vx=double(arc.vel[0])-double(aim.velocity[0])/60.;
    const double vz=double(arc.vel[2])-double(aim.velocity[2])/60.;
    const double n=frames;
    const double scale=std::abs(double(from[0]))+std::abs(double(from[2]))+
        std::abs(double(aim.point[0]))+std::abs(double(aim.point[2]))+
        n*(std::abs(double(arc.vel[0]))+std::abs(double(arc.vel[2]))+
           (std::abs(double(aim.velocity[0]))+std::abs(double(aim.velocity[2])))/60.);
    if(!(scale<=1.e6))return true;
    // The arc step adds constant vx,vz to float coordinates once per
    // frame. 2*n*epsilon bounds the accumulated add error for n<=4096;
    // include evaluation/segment rounding, the target's seconds conversion
    // and a generous extra margin for a native world-space contact.
    const double bound=double(aim.radius)+4.+(2.*n+64.)*std::numeric_limits<float>::epsilon()*(scale+1.);
    const double speed2=vx*vx+vz*vz;
    const double t=speed2>0 ? -(dx*vx+dz*vz)/speed2 : 0.;
    const double when=t<0. ? 0. : t>n ? n : t;
    const double x=dx+when*vx,z=dz+when*vz;
    return !(x*x+z*z>bound*bound);
}
bool LandsNear(const unsigned char* weapon,const RoundModel& model,const float* from,const float* dir,
               float reach,float* at,float* sec,const AimWindow* aim) noexcept;

constexpr float kInhDecay=0.9f;   // 0x26AA26: the inherited velocity a powered frame keeps
struct Motor {
    float own[3],inh[3],drop[3];  // m/frame; drop m/frame^2 (the core's gravity a frame)
    float accel,top;              // CP[4] m/frame^2 along own; CP[6] own's top speed (m/frame)
    float keepInh,keepOwn;        // CP[7][1], CP[7][2]: what a frame before ignition keeps of each
    int ignite,age;               // CP[7][0] frames before the motor burns; the round's age (frames)
};
// 0x4D940: `v` given the length `len` (none below 0); a zero vector stays as it is.
inline void SetLength(float* v,float len) noexcept {
    const float l2=v[0]*v[0]+v[1]*v[1]+v[2]*v[2];
    if(l2==0.0f)return;
    const float k=(len>0.0f ? len : 0.0f)/std::sqrt(l2);
    for(int i=0;i<3;++i)v[i]*=k;
}
// 0x23F4E0: `v` no longer than `most`.
inline void Limit(float* v,float most) noexcept {
    const float l2=v[0]*v[0]+v[1]*v[1]+v[2]*v[2];
    if(most*most>=l2)return;
    const float k=most/std::sqrt(l2);
    for(int i=0;i<3;++i)v[i]*=k;
}
inline void Step(Motor& m,float* p) noexcept {
    if(m.age<m.ignite) {
        for(int i=0;i<3;++i){m.inh[i]*=m.keepInh;m.own[i]*=m.keepOwn;m.inh[i]+=m.drop[i];}
    } else {
        for(float& x:m.inh)x*=kInhDecay;
        SetLength(m.own,std::sqrt(m.own[0]*m.own[0]+m.own[1]*m.own[1]+m.own[2]*m.own[2])+m.accel);
        Limit(m.own,m.top);
    }
    for(int i=0;i<3;++i)p[i]+=m.own[i]+m.inh[i]+m.drop[i];
    ++m.age;
}

// The plugin's unguided stores (Hydra 70): missile.cpp Guide first merges inherited velocity into own so it does
// not decay, then after CP[3][0] applies coast drag and subtracts this frame's stock thrust, at least 1 m/frame.
// The native MissileBullet01 update follows normally. Keep that order: treating this as a stock powered rocket
// both loses launcher motion and lets its motor burn forever. The production-Guide regression compares every step.
// m/s^2 a plugin missile drops off its rail before ignition (missile.cpp Guide adds it to the inherited velocity;
// vcobjects.py Plume): about a metre in 0.2 s.
constexpr float kRailDrop=5.0f*9.8f;

// The calibrated coast loss is 0.4% per frame at sea level. At a given
// speed aerodynamic drag scales with density. Use the pre-step height
// in both Guide and the sight, and keep the native motor compensation
// and minimum speed even when flying above the atmosphere.
inline float CoastSpeed(float speed,float acceleration,float localY) noexcept {
    const float ratio=atmo::WorldDensityRatio(localY);
    const float next=speed*(1.f-.004f*ratio)-(std::isfinite(acceleration) ? acceleration : 0.f);
    return next<1.f ? 1.f : next;
}

struct PluginMotor { Motor motor; float burn; };
inline void Step(PluginMotor& f,float* p) noexcept {
    Motor& m=f.motor;
    if(m.age<m.ignite)m.inh[1]-=kRailDrop/3600.0f;
    else {
        float v[3];for(int i=0;i<3;++i)v[i]=m.own[i]+m.inh[i];
        const float speed=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
        if(std::isfinite(speed) && speed>=1e-4f) {
            float next=speed;
            if(static_cast<float>(m.age-m.ignite)>f.burn)next=CoastSpeed(speed,m.accel,p[1]);
            for(int i=0;i<3;++i){m.own[i]=(v[i]/speed)*next;m.inh[i]=0.0f;}
        }
    }
    Step(m,p);
}

// The first ground along a round's path from `from`: stepped `segment` frames at a time, the ray `ray(a, b, hit)`
// (metres from a to the hit, < 0 none) along each stretch; at most `frames` frames and no farther than `reach` m from
// `from` (the view's reach: a round past it lands nowhere the player can see). `hit` and the frames it took (a share of
// the stretch's frames by the ray's distance). False: none; `end` gets where the round stopped (its life's end or the
// reach) and `took` its frames.
template<class Flight,class Ray>
bool FirstHit(Flight f,const float* from,int frames,int segment,float reach,Ray ray,float* hit,float* end,float* took) noexcept {
    float p[3]={from[0],from[1],from[2]};
    for(int n=0;n<frames;n+=segment) {
        const float a[3]={p[0],p[1],p[2]};
        const int steps=frames-n<segment ? frames-n : segment;
        for(int k=0;k<steps;++k)Step(f,p);
        const float d[3]={p[0]-a[0],p[1]-a[1],p[2]-a[2]};
        const float length=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        const float at=ray(a,p,hit);
        if(at>=0.0f) {
            *took=static_cast<float>(n)+(length>1e-3f ? at/length : 0.0f)*static_cast<float>(steps);
            return true;
        }
        const float o[3]={p[0]-from[0],p[1]-from[1],p[2]-from[2]};
        if(o[0]*o[0]+o[1]*o[1]+o[2]*o[2]>reach*reach){std::memcpy(end,p,12);*took=static_cast<float>(n+steps);return false;}
    }
    std::memcpy(end,p,12);
    *took=static_cast<float>(frames);
    return false;
}
}  // namespace rounds
}  // namespace crew
