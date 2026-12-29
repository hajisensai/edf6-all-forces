// The Rune Blade's effects, the pure part (docs/plans/plan-2026-11-28-zero-worldline-gear.md §2; the runtime runeblade_fx.cpp;
// the shapes gpufx/gpufx_shapes.h): what each moment of the arms becomes, as gpufx shape descriptors. No game, no Windows
// (tests/runeblade_fx_test.cpp).
// One look for every arm: ether blue-violet light (kEther) with a whitish core and edge (kEdge).
//   a hit          a small rune circle where it landed (each strike's point: Hit), a glow under it
//   M1 a cut       an arc across the front per stage (1 right to left, 2 left to right and tilted, 3 wide and flat); stage 3's
//                  trail an arc that stays kTrailFrames (0.5 s) while its waves hit
//   M2             charging: three rune rings round the spear's tip (ChargeRing), faster with each level; the dash: a long
//                  ribbon behind the player; its points: a rune each (a straight line of bursts)
//   M4             falling: a blue-violet meteor (a glow and its ribbon); landing: a huge rune circle (SmashRune), each wave a
//                  ring as wide as its hit (the shock wave spreading), glowing cracks in the ground cooling over kCrackGlow s
//   M5             the stance: a dial under the feet whose lines sweep in as it charges (StanceDial); the draw: one white-blue
//                  line along the cut and one across the view (CleaveLine, CleaveView), the local hold (kCleaveHold frames);
//                  every enemy marked: a dial on it that follows it (MarkDial) until the marks burst together
//   R1             a small rune circle at the muzzle, a beam to where it hit (ShotEnd), a rune left there for 1 s
//   R2             a firefly trail along the round's path, small dots of light where it ends
//   rune steps     a circle under the feet (takeoff) / behind the back (a step in the air)
#pragma once
#include "gpufx/gpufx_shapes.h"
#include "runeblade_ether_logic.h"
#include "runeblade_melee_logic.h"
#include <cmath>
#include <cstdint>

namespace crew::runeblade::fx {
namespace sh=crew::gpufx::shapes;

inline constexpr float kEther[3]={0.55f,0.38f,1.0f};   // blue-violet
inline constexpr float kEdge[3]={0.9f,0.93f,1.0f};      // the whitish edge / core
inline constexpr float kFirefly[3]={0.85f,0.8f,0.45f};  // R2's warm dots (its violet edge from kEther)
inline constexpr int kCleaveHold=9;                     // frames the local RuneBlade is held at the draw (M5)
inline constexpr float kCrackGlow=4.0f;                 // s for M4's cracks to cool
inline constexpr float kShotRange=144.0f;               // R1: AmmoSpeed 12 x AmmoAlive 12 (tools/zw_weapons.py)
inline constexpr float kShotReach=2.0f;                 // m off the line an enemy counts as hit (R1, R2)
inline constexpr float kImpactLife=1.0f;                // s R1's rune stays where it hit
inline constexpr int kMarkFrames=kIaidoDelay;           // M5: frames from the draw to the burst
// Every ether rune circle's line half width (fraction of its radius, gpufx_shapes.h kRuneLineMost): one fraction at every
// size, so a 0.5 m muzzle rune reads like the 30 m beacon's (they were 0.02-0.06, the small ones the widest)
inline constexpr float kRuneLine=0.01f;

inline void Set(float d[3],V3 v) noexcept { d[0]=v.x;d[1]=v.y;d[2]=v.z; }
inline void Copy(float d[3],const float s[3]) noexcept { d[0]=s[0];d[1]=s[1];d[2]=s[2]; }
// A seed from a place (two runes at one place turn alike; elsewhere differently).
inline std::uint32_t SeedOf(V3 p) noexcept {
    const auto q=[](float f){return static_cast<std::uint32_t>(static_cast<std::int32_t>(std::floor(f*4.0f)));};
    std::uint32_t h=q(p.x)*73856093u^q(p.y)*19349663u^q(p.z)*83492791u;
    return h ? h : 1u;
}
inline sh::RuneDisc Rune(V3 at,V3 normal,float radius,float life) noexcept {
    sh::RuneDisc d;
    Set(d.center,at);Set(d.normal,normal);d.radius=radius;
    Copy(d.color,kEther);Copy(d.core,kEdge);
    d.intensity=2.1f;d.lineWidth=kRuneLine;d.spin=1.6f;d.revealTime=0.12f;d.seed=SeedOf(at);
    d.rotation=sh::Unit(d.seed,3u)*2.0f*sh::kPi;
    d.env={life,0.03f,life*0.5f};
    return d;
}
inline sh::GlowSphere Glow(V3 at,float radius,float life,float intensity=2.5f) noexcept {
    sh::GlowSphere g;
    Set(g.center,at);g.radius=radius;Copy(g.color,kEther);Copy(g.core,kEdge);g.intensity=intensity;g.hardness=0.5f;
    g.env={life,0.02f,life*0.7f};
    return g;
}

// ---- a hit (each strike's point, on every machine: the owner's dealt, the peers' shown) ----
// Its rune circle's radius: a small one (half the hit) for the plain hits, the hit's own for the shock wave and the bursts.
inline float HitRuneRadius(const Hit& h) noexcept {
    switch(h.effect) {
    case Effect::smash: return h.radius;
    case Effect::burst: return h.radius*0.8f;
    case Effect::iaido: return 0.0f;   // the cleave's lines are its look
    default: return h.radius*0.5f;
    }
}
// Lying on the ground (the shock wave, the dive's landing) or facing up from the hit (the rest: one that reads from above
// and from the side alike).
inline sh::RuneDisc HitRune(const Hit& h) noexcept {
    const bool ground=h.effect==Effect::smash || h.effect==Effect::dive;
    V3 at=h.at;if(ground)at.y+=0.15f;
    sh::RuneDisc d=Rune(at,{0.0f,1.0f,0.0f},HitRuneRadius(h),h.effect==Effect::smash ? 0.7f : 0.45f);
    if(h.effect==Effect::smash){d.revealTime=0.08f;d.spin=0.8f;}
    if(h.effect==Effect::burst){d.intensity=7.0f;d.revealTime=0.06f;}
    return d;
}
inline sh::GlowSphere HitGlow(const Hit& h) noexcept {
    if(h.effect==Effect::trail || h.effect==Effect::thrust)
        return Glow(h.at,std::fmin(0.38f,h.radius*0.16f),0.13f,0.75f);
    return Glow(h.at,h.effect==Effect::burst ? h.radius*0.7f : h.radius*0.35f,0.3f,h.effect==Effect::burst ? 4.0f : 2.5f);
}

// ---- M1 ----
// Stage 1 right to left, 2 left to right and tilted up, 3 wide and flat (the yaw's front, at the chest).
inline sh::Arc SlashArc(V3 pos,float yaw,int stage) noexcept {
    sh::Arc a;
    const V3 right=Right(yaw);
    Set(a.center,Add(pos,{0.0f,1.2f,0.0f}));
    const float tilt=stage==2 ? 0.35f : stage==1 ? -0.15f : 0.0f;
    Set(a.normal,Unit(Add({0.0f,1.0f,0.0f},Mul(right,tilt))));
    Set(a.startDir,stage==2 ? Mul(right,-1.0f) : right);
    a.radius=stage==3 ? 3.2f : 2.4f;
    a.start=-0.2f;a.sweep=stage==2 ? -2.6f : stage==3 ? 3.4f : 2.6f;
    a.thickness=stage==3 ? 0.15f : 0.10f;
    Copy(a.color,kEther);Copy(a.core,kEdge);a.intensity=2.6f;a.sweepTime=0.12f;
    a.env={0.3f,0.0f,0.2f};
    return a;
}
// Stage 3's trail: the same wide arc kept kTrailFrames (0.5 s) with its waves.
inline sh::Arc TrailArc(const Strike& s,float yaw) noexcept {
    const V3 centre=Add(s.from,Mul(s.dir,s.length*0.5f));
    sh::Arc a=SlashArc(Add(Add(centre,Mul(Flat(yaw),-kTrailReach)),{0.0f,-0.2f,0.0f}),yaw,3);
    a.radius=kTrailReach+kTrailRadius;a.intensity=1.5f;
    a.env={static_cast<float>(kTrailDelay+kTrailFrames)/60.0f,0.02f,0.2f};
    return a;
}

// ---- M2 ----
// Ring `i` (0..2) of charge level `level` (1..3) round the tip: each a little further out along the spear, turning
// faster with each level (the outer ring the other way).
inline V3 SpearTip(V3 pos,V3 look) noexcept { return Add(Add(pos,{0.0f,1.3f,0.0f}),Mul(look,1.6f)); }
inline sh::RuneDisc ChargeRing(V3 tip,V3 look,int i,int level) noexcept {
    sh::RuneDisc d=Rune(Add(tip,Mul(look,0.35f*static_cast<float>(i))),look,0.35f+0.15f*static_cast<float>(i),
                        static_cast<float>(kLanceFull)/60.0f+2.0f);
    const float speed=2.0f+3.0f*static_cast<float>(level<1 ? 1 : level>3 ? 3 : level);
    d.spin=(i==1 ? -speed : speed);d.revealTime=0.2f;d.intensity=0.8f+0.35f*static_cast<float>(level);
    d.seed=static_cast<std::uint32_t>(0x52554E45u+static_cast<std::uint32_t>(i));
    return d;
}
inline sh::Ribbon DashRibbon() noexcept {
    sh::Ribbon r;
    r.radius=0.25f;r.coreWidth=0.18f;Copy(r.color,kEther);Copy(r.core,kEdge);r.intensity=1.8f;r.persist=0.42f;r.minStep=0.3f;
    r.env={static_cast<float>(kLanceFrames)/60.0f+1.0f,0.0f,0.4f};
    return r;
}

// ---- M4 ----
inline sh::GlowSphere MeteorCore(V3 at) noexcept {
    sh::GlowSphere g=Glow(at,0.62f,static_cast<float>(kSmashMost)/60.0f+1.0f,1.25f);
    g.hardness=0.20f;
    return g;
}
inline sh::Ribbon MeteorTrail() noexcept {
    sh::Ribbon r=DashRibbon();
    r.radius=0.36f;r.persist=0.30f;r.intensity=1.6f;
    r.env={static_cast<float>(kSmashMost)/60.0f+1.0f,0.0f,0.4f};
    return r;
}
// The landing: one rune circle a little wider than the first wave's hit, spinning in; its cracks over the whole reach.
inline sh::RuneDisc SmashRune(V3 at,float radius) noexcept {
    sh::RuneDisc d=Rune(Add(at,{0.0f,0.2f,0.0f}),{0.0f,1.0f,0.0f},radius*1.2f,1.6f);
    d.revealTime=0.25f;d.lineWidth=0.008f;d.spin=0.6f;d.intensity=1.7f;
    return d;
}
inline sh::GroundCrack SmashCrack(V3 at,float radius) noexcept {
    sh::GroundCrack c;
    Set(c.center,at);c.radius=radius+kSmashGrow*static_cast<float>(kSmashWaves-1);
    c.thickness=0.72f;c.cells=7.0f;c.crackWidth=0.035f;
    Copy(c.color,kEther);Copy(c.core,kEdge);c.intensity=1.15f;c.glowLife=kCrackGlow;c.scorch=0.35f;c.seed=SeedOf(at);
    c.env={kCrackGlow+2.0f,0.05f,1.5f};
    return c;
}

// ---- M5 ----
// The dial: its lines sweep in over the whole charge (kDialTicks x kStanceTick frames).
inline sh::RuneDisc StanceDial(V3 feet) noexcept {
    sh::RuneDisc d=Rune(Add(feet,{0.0f,0.1f,0.0f}),{0.0f,1.0f,0.0f},1.8f,60.0f);
    d.revealTime=static_cast<float>(kDialTicks*kStanceTick)/60.0f;d.spin=0.4f;
    d.env={60.0f,0.1f,0.25f};
    return d;
}
// The cut's line (white-blue, thin, bright) and the one across the view in front of the eye.
inline sh::Beam CleaveLine(V3 from,V3 dir,float length) noexcept {
    sh::Beam b;
    Set(b.from,from);Set(b.to,Add(from,Mul(dir,length)));
    b.radius=0.18f;b.coreWidth=0.6f;Copy(b.color,kEdge);b.color[2]=1.0f;b.color[0]=0.7f;Copy(b.core,kEdge);
    b.intensity=12.0f;b.flicker=0.0f;b.farFade=0.2f;
    b.env={static_cast<float>(kCleaveHold)/60.0f+0.35f,0.0f,0.3f};
    return b;
}
inline sh::Beam CleaveView(V3 eye,V3 look,float yaw) noexcept {
    const V3 mid=Add(eye,Mul(look,4.0f)),right=Right(yaw),up{0.0f,1.0f,0.0f};
    // Slanted a little (a cut, not a horizon): from low left to high right.
    const V3 across=Unit(Add(right,Mul(up,0.18f)));
    sh::Beam b=CleaveLine(Add(mid,Mul(across,-6.0f)),across,12.0f);
    b.radius=0.035f;b.farFade=0.0f;b.intensity=10.0f;
    return b;
}
// A mark's dial on an enemy (it follows it: the runtime moves it each frame) until the burst kMarkFrames later.
inline sh::RuneDisc MarkDial(V3 at,int order) noexcept {
    sh::RuneDisc d=Rune(at,{0.0f,1.0f,0.0f},1.3f,static_cast<float>(kMarkFrames)/60.0f+1.0f);
    d.revealTime=0.25f;d.spin=2.5f;d.intensity=5.0f;
    d.seed=0x4D41524Bu+static_cast<std::uint32_t>(order);
    return d;
}

// ---- R1 / R2 ----
// Where along [from, from + dir*range] the first enemy (a point) within `reach` of the line is: its distance along, or
// `range` when none.
inline float AlongHit(V3 from,V3 dir,float range,V3 p,float reach) noexcept {
    const V3 d=Add(p,Mul(from,-1.0f));
    const float t=Dot(d,dir);
    if(!(t>=0.0f) || t>range)return range;
    return Len(Add(d,Mul(dir,-t)))<=reach ? t : range;
}
inline V3 Muzzle(V3 pos,V3 look) noexcept { return Add(Add(pos,{0.0f,1.45f,0.0f}),Mul(look,1.1f)); }
inline sh::RuneDisc MuzzleRune(V3 at,V3 look) noexcept {
    sh::RuneDisc d=Rune(at,look,0.45f,0.3f);
    d.revealTime=0.05f;d.spin=4.0f;
    return d;
}
inline sh::Beam ShotBeam(V3 from,V3 to) noexcept {
    sh::Beam b;
    Set(b.from,from);Set(b.to,to);b.radius=0.12f;b.coreWidth=0.35f;Copy(b.color,kEther);Copy(b.core,kEdge);
    b.intensity=7.0f;b.flicker=0.1f;b.farFade=0.05f;
    b.env={0.18f,0.0f,0.14f};
    return b;
}
inline sh::RuneDisc ImpactRune(V3 at,V3 look) noexcept {
    sh::RuneDisc d=Rune(at,Mul(look,-1.0f),0.8f,kImpactLife);
    d.revealTime=0.08f;d.spin=1.2f;
    d.env={kImpactLife,0.02f,0.4f};
    return d;
}
inline sh::Ribbon FireflyTrail(float lifeS) noexcept {
    sh::Ribbon r;
    r.radius=0.12f;r.coreWidth=0.4f;Copy(r.color,kEther);Copy(r.core,kFirefly);r.intensity=4.0f;r.persist=0.35f;r.minStep=0.2f;
    r.env={lifeS+0.5f,0.0f,0.3f};
    return r;
}
// Dot `i` of a firefly's end: a few small warm lights scattered round it (the seed: the place).
inline constexpr int kFireflyDots=5;
inline sh::GlowSphere FireflyDot(V3 at,int i) noexcept {
    const std::uint32_t seed=SeedOf(at);
    const auto k=static_cast<std::uint32_t>(i);
    const V3 off{(sh::Unit(seed,k*3u)-0.5f)*1.6f,(sh::Unit(seed,k*3u+1u)-0.5f)*1.2f,(sh::Unit(seed,k*3u+2u)-0.5f)*1.6f};
    sh::GlowSphere g=Glow(Add(at,off),0.25f+0.15f*sh::Unit(seed,k+40u),0.5f+0.3f*sh::Unit(seed,k+60u),5.0f);
    Copy(g.core,kFirefly);g.hardness=0.8f;
    return g;
}

// ---- rune steps (runeblade_ether_logic.h Cue) ----
// The takeoff: a circle flat under the feet; a step in the air: one upright behind the back, facing the way it goes.
inline sh::RuneDisc StepRune(Cue cue,V3 pos,V3 facing) noexcept {
    if(cue==Cue::takeoff) {
        sh::RuneDisc d=Rune(Add(pos,{0.0f,0.1f,0.0f}),{0.0f,1.0f,0.0f},1.6f,0.6f);
        d.revealTime=0.08f;d.spin=2.0f;
        return d;
    }
    const V3 f=Unit(facing);
    sh::RuneDisc d=Rune(Add(Add(pos,{0.0f,1.2f,0.0f}),Mul(f,-0.7f)),f,1.1f,0.5f);
    d.revealTime=0.06f;d.spin=3.0f;
    return d;
}
}  // namespace crew::runeblade::fx
