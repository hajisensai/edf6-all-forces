// GPU particle effects (src/gpufx): the air a moving thing stirs. Pure (no Windows, no Direct3D, no game memory): the
// CPU reference of the kernels the simulation compute shader runs (gpufx_gpu.cpp kCompute, CsSimulate: the same
// formulas, in the same order), tested offline by tests/gpufx_disturb_test.cpp.
//
// A disturber is one source of moving air, collected once a frame on the game thread (gpufx.cpp CollectDisturbers, at
// most kMostDisturbers, the nearest the camera): a capsule (a body moving through the air: soldier, vehicle, aircraft
// fuselage, an aircraft's wing), a sphere (a blast's shock front, growing over its first instants) or a downward disc
// (a rotor's downwash, turned into a radial wall jet along the ground). Each gives the air velocity it induces at a
// point (Induced); a particle relaxes towards wind + that air (the faster, the stronger the air) and accumulates
// "stir" from it: a stirred puff grows and thins (gpufx_gpusim.h), so a jet tears a channel through a smoke bank while
// a walking soldier leaves it as it was.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::gpufx {

constexpr int kMostDisturbers=256;

// none: a refused one (FinishDisturber found a field not finite); induces nothing, and the gatherers drop it (Usable).
enum class DisturbKind : std::uint32_t { capsule=0, blast=1, rotor=2, none=3 };

// 80 bytes, the HLSL struct (gpufx_gpu.cpp kCompute keeps the same order). World metres, seconds (the simulation
// clock), m/s. Per kind:
//   capsule: a, b the segment's ends; radius; vel the body's velocity; strength a multiplier (1 normal).
//   blast:   a the centre; radius the front's final radius; b[0] its birth (clock), b[1] the front's time constant;
//            strength the peak outward air speed; param its life (s).
//   rotor:   a the hub; radius the rotor's; axis the downwash's direction (unit, down for a level rotor); strength the
//            induced speed vi; param the ground's distance from the hub along the axis.
// center / reach: nothing is induced farther than reach from center (Finish sets them; part of the kernel's
// definition, so the GPU's early out changes nothing).
struct Disturber {
    float a[3];float radius;
    float b[3];std::uint32_t kind;
    float vel[3];float strength;
    float axis[3];float param;
    float center[3];float reach;
};
static_assert(sizeof(Disturber)==80,"the HLSL struct is 80 bytes");

namespace disturb {

struct F3 { float x,y,z; };
inline F3 Make(const float p[3]) noexcept { return F3{p[0],p[1],p[2]}; }
inline F3 operator+(F3 a,F3 b) noexcept { return F3{a.x+b.x,a.y+b.y,a.z+b.z}; }
inline F3 operator-(F3 a,F3 b) noexcept { return F3{a.x-b.x,a.y-b.y,a.z-b.z}; }
inline F3 operator*(F3 a,float s) noexcept { return F3{a.x*s,a.y*s,a.z*s}; }
inline float Dot(F3 a,F3 b) noexcept { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline F3 Cross(F3 a,F3 b) noexcept { return F3{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
inline float Len(F3 a) noexcept { return std::sqrt(Dot(a,a)); }
inline float Saturate(float v) noexcept { return v<0.0f ? 0.0f : v>1.0f ? 1.0f : v; }
inline float Smoothstep(float e0,float e1,float x) noexcept {
    const float t=Saturate((x-e0)/(e1-e0));
    return t*t*(3.0f-2.0f*t);
}

// The tuning, shared with the HLSL (kCompute receives them as literals written from these: gpufx_gpu.cpp DisturbDefines).
constexpr float kNearFall0=3.0f,kNearFall1=6.0f;   // the bow / flank push fades from 3 to 6 radii off the body
constexpr float kWakeLength=10.0f;                 // the wake's e-folding length behind the body, in radii
constexpr float kWakeShare=0.6f;                   // the wake's air speed, of the body's
constexpr float kVortexFrom=30.0f,kVortexFull=80.0f;   // m/s: wing-tip vortices start / are whole (a fast wing)
constexpr float kVortexMost=200.0f;                // m: a vortex's e-folding length behind the wing (at most)
constexpr float kBlastShell=0.2f;                  // the shock shell's half width, of the final radius (+0.5 m)
constexpr float kMostAir=200.0f;                   // m/s: the air induced at one point is clamped to this

// A body's share of a puff it passes: the cross-section it sweeps over the puff's (1 once the body is as wide as the
// puff's half width). A soldier (0.5 m) in a 3 m puff moves a tenth of it; a tank or a jet all of it.
inline float BodyShare(float radius,float puffSize) noexcept {
    const float s=radius/(0.5f*(std::max)(puffSize,0.1f));
    return (std::min)(1.0f,s*s);
}

// The capsule's air at p (added to u). `share`: BodyShare.
inline void Capsule(const Disturber& d,F3 p,float puffSize,F3& u) noexcept {
    const F3 a=Make(d.a),b=Make(d.b),v=Make(d.vel);
    const float speed=Len(v);
    if(!(speed>0.2f))return;   // a body at rest pushes no air
    const F3 f=v*(1.0f/speed);
    const F3 ab=b-a;
    const float l2=Dot(ab,ab);
    const float t=l2>1e-8f ? Saturate(Dot(p-a,ab)/l2) : 0.0f;
    const F3 dv=p-(a+ab*t);
    const float r=Len(dv);
    const float R=(std::max)(d.radius,0.05f);
    const float k=speed*d.strength*BodyShare(R,puffSize);
    // Out of the body's way: radially off its axis, and ahead of it pushed along (the bow).
    const float rr=(std::max)(r,R);
    const float nearW=(R/rr)*(R/rr)*(1.0f-Smoothstep(kNearFall0*R,kNearFall1*R,r));
    const F3 n=r>1e-4f ? dv*(1.0f/r) : F3{0.0f,1.0f,0.0f};
    const float ahead=(std::max)(0.0f,Dot(n,f));
    u=u+n*(k*nearW)+f*(k*nearW*0.5f*ahead);
    // The wake: behind the body the air is dragged along with it, widening and fading.
    const float h=-Dot(dv,f);
    if(h>0.0f) {
        const F3 lat=dv+f*h;
        const float l=Len(lat);
        const float w=R+0.15f*h;
        const float q=l/w;
        const float wake=std::exp(-h/(kWakeLength*R))*std::exp(-q*q);
        u=u+v*(kWakeShare*d.strength*BodyShare(R,puffSize)*wake);
    }
    // A fast wing (a segment across its velocity): a vortex trails from each tip, the air between them going down,
    // outside them up. Axis f; tip b (the +s side) turns with sigma -1, tip a with +1 (down inboard of both).
    if(l2>1e-8f) {
        const float span=std::sqrt(l2);
        const F3 s=ab*(1.0f/span);
        const float cw=Len(Cross(s,f))*Smoothstep(kVortexFrom,kVortexFull,speed);
        if(cw>0.0f) {
            const float gamma=0.25f*speed*span*cw*d.strength;
            const float rc=(std::max)(R,0.08f*span);
            const float decay=(std::min)(4.0f*speed,kVortexMost);
            for(int tip=0;tip<2;++tip) {
                const F3 e=tip==0 ? a : b;
                const float sigma=tip==0 ? 1.0f : -1.0f;
                const F3 de=p-e;
                const float he=-Dot(de,f);
                if(!(he>0.0f))continue;
                const F3 rv=de+f*he;
                const float rho=Len(rv);
                if(!(rho>1e-4f))continue;
                // Cut off past 1.5 to 3 spans aside: the far field of the pair cancels (the two turn opposite ways).
                const float ut=gamma*0.15915494f*rho/(rho*rho+rc*rc)*std::exp(-he/decay)*
                               (1.0f-Smoothstep(1.5f*span,3.0f*span,rho));
                u=u+Cross(f,rv*(1.0f/rho))*(sigma*ut);
            }
        }
    }
}

// The blast's air at p for a particle born at `born` (one born at or after the blast is its own smoke: untouched).
inline void Blast(const Disturber& d,F3 p,float born,float now,F3& u) noexcept {
    const float birth=d.b[0];
    const float age=now-birth;
    if(age<0.0f || age>d.param || born>=birth)return;
    const F3 dv=p-Make(d.a);
    const float r=Len(dv);
    const float R=(std::max)(d.radius,0.1f);
    const float tau=(std::max)(d.b[1],0.01f);
    const float front=R*(1.0f-std::exp(-age/tau));
    const float amp=d.strength*std::exp(-age/(0.35f*(std::max)(d.param,0.05f)));
    float mag=r<front ? amp*r/(std::max)(front,1e-3f) : 0.0f;
    const float x=(r-front)/(kBlastShell*R+0.5f);
    mag+=amp*std::exp(-x*x);
    const F3 n=r>1e-4f ? dv*(1.0f/r) : F3{0.0f,1.0f,0.0f};
    u=u+n*mag;
}

// The rotor's air at p: a column down from the disc, and where it meets the ground a radial wall jet.
inline void Rotor(const Disturber& d,F3 p,F3& u) noexcept {
    const F3 ax=Make(d.axis);
    const F3 rel=p-Make(d.a);
    const float along=Dot(rel,ax);
    const F3 rad=rel-ax*along;
    const float rho=Len(rad);
    const float R=(std::max)(d.radius,0.5f);
    const float H=(std::max)(d.param,0.1f);
    const float vi=d.strength;
    if(along>-0.5f*R && along<H) {
        const float col=1.0f-Smoothstep(0.8f*R,1.3f*R,rho);
        const float fall=std::exp(-(std::max)(along,0.0f)/(8.0f*R));
        u=u+ax*(2.0f*vi*col*fall);
    }
    const float hg=H-along;   // the point's height over the ground (along the axis)
    if(hg>-1.0f && hg<1.5f*R && rho>0.3f*R) {
        const float reachW=std::exp(-H/(3.0f*R));
        const float radial=2.0f*vi*reachW*(R/(std::max)(rho,R))*std::exp(-(std::max)(hg,0.0f)/(0.5f*R))*
                           (1.0f-Smoothstep(4.0f*R,7.0f*R,rho));
        u=u+rad*(radial/rho);
    }
}

// The air every disturber induces at p (m/s, clamped to kMostAir) for a puff of half width `puffSize` born at `born`.
inline F3 Induced(const Disturber* d,int n,F3 p,float puffSize,float born,float now) noexcept {
    F3 u{0.0f,0.0f,0.0f};
    for(int i=0;i<n;++i) {
        const Disturber& s=d[i];
        const F3 c=p-Make(s.center);
        if(!(Dot(c,c)<=s.reach*s.reach))continue;   // also a bound not finite (a NaN source touches nothing)
        switch(static_cast<DisturbKind>(s.kind)) {
        case DisturbKind::capsule: Capsule(s,p,puffSize,u);break;
        case DisturbKind::blast: Blast(s,p,born,now,u);break;
        case DisturbKind::rotor: Rotor(s,p,u);break;
        default: break;
        }
    }
    // Clamped to kMostAir; an air not finite (whatever source made it) is none: a NaN must never reach a particle.
    const float m=Len(u);
    if(!(m<=kMostAir))u=std::isfinite(m) ? u*(kMostAir/m) : F3{0.0f,0.0f,0.0f};
    return u;
}

}  // namespace disturb

// ---- making disturbers ----
// Every float of the disturber finite (the bound included).
inline bool DisturberFinite(const Disturber& d) noexcept {
    const float f[]={d.a[0],d.a[1],d.a[2],d.radius,d.b[0],d.b[1],d.b[2],d.vel[0],d.vel[1],d.vel[2],d.strength,
                     d.axis[0],d.axis[1],d.axis[2],d.param,d.center[0],d.center[1],d.center[2],d.reach};
    for(float v:f)if(!std::isfinite(v))return false;
    return true;
}
// A disturber the gatherers keep (not refused by FinishDisturber).
inline bool Usable(const Disturber& d) noexcept { return d.kind!=static_cast<std::uint32_t>(DisturbKind::none); }

// The bound (center, reach) of a filled disturber: every point the kernel can reach (the kernel itself is cut there).
// A disturber with any field not finite (a body's matrix or velocity read as NaN, an overflow) becomes `none`, every
// field zero: it induces nothing and takes no place (the gatherers drop it: Usable).
inline void FinishDisturber(Disturber& d) noexcept {
    using namespace disturb;
    const F3 a=Make(d.a);
    float reach=0.0f;
    F3 c=a;
    switch(static_cast<DisturbKind>(d.kind)) {
    case DisturbKind::capsule: {
        const F3 b=Make(d.b),v=Make(d.vel);
        const float R=(std::max)(d.radius,0.05f);
        const float half=0.5f*Len(b-a);
        const float speed=Len(v);
        const F3 f=speed>0.2f ? v*(1.0f/speed) : F3{0.0f,0.0f,0.0f};
        // Behind: the wake to 3 e-foldings, a fast wing's vortices to 3 of theirs.
        float behind=3.0f*kWakeLength*R;
        if(speed>kVortexFrom)behind=(std::max)(behind,3.0f*(std::min)(4.0f*speed,kVortexMost));
        const float side=kNearFall1*R+0.15f*behind+R+(speed>kVortexFrom ? 7.0f*half+R : 0.0f);
        c=(a+b)*0.5f-f*(0.5f*behind);
        reach=half+0.5f*behind+side;
        break;
    }
    case DisturbKind::blast: {
        const float R=(std::max)(d.radius,0.1f);
        reach=R+3.0f*(kBlastShell*R+0.5f);
        break;
    }
    case DisturbKind::rotor: {
        const float R=(std::max)(d.radius,0.5f);
        const float H=(std::max)(d.param,0.1f);
        c=a+Make(d.axis)*(0.5f*H);
        reach=0.5f*H+7.0f*R+1.5f*R+1.0f;
        break;
    }
    default: break;
    }
    d.center[0]=c.x;d.center[1]=c.y;d.center[2]=c.z;d.reach=reach;
    if(d.kind>static_cast<std::uint32_t>(DisturbKind::rotor) || !DisturberFinite(d)) {
        d=Disturber{};
        d.kind=static_cast<std::uint32_t>(DisturbKind::none);
    }
}

inline Disturber MakeCapsule(const float a[3],const float b[3],float radius,const float vel[3],float strength=1.0f) noexcept {
    Disturber d{};
    for(int i=0;i<3;++i){d.a[i]=a[i];d.b[i]=b[i];d.vel[i]=vel[i];}
    d.radius=radius;d.kind=static_cast<std::uint32_t>(DisturbKind::capsule);d.strength=strength;
    FinishDisturber(d);
    return d;
}
// A blast of final radius `radius` at clock `birth`: its front grows over ~0.1 s, the air lives `life` s.
inline Disturber MakeBlast(const float at[3],float radius,float birth,float life=0.8f) noexcept {
    Disturber d{};
    for(int i=0;i<3;++i)d.a[i]=at[i];
    d.radius=radius;d.kind=static_cast<std::uint32_t>(DisturbKind::blast);
    d.b[0]=birth;d.b[1]=0.03f+0.004f*radius;
    d.strength=(std::min)(120.0f,20.0f+2.5f*radius);
    d.param=life;
    FinishDisturber(d);
    return d;
}
// A rotor of radius `radius` at `hub` blowing along `down` (unit) with induced speed vi, the ground `ground` m away.
inline Disturber MakeRotor(const float hub[3],const float down[3],float radius,float vi,float ground,const float vel[3]) noexcept {
    Disturber d{};
    for(int i=0;i<3;++i){d.a[i]=hub[i];d.axis[i]=down[i];d.vel[i]=vel[i];}
    d.radius=radius;d.kind=static_cast<std::uint32_t>(DisturbKind::rotor);d.strength=vi;d.param=ground;
    FinishDisturber(d);
    return d;
}

}  // namespace crew::gpufx
