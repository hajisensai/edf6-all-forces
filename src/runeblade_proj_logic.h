// The RuneBlade's projectiles the plugin flies itself, the pure part (docs/newclass-re/runeblade-melee-plan.md §6; the
// runtime src/runeblade_proj.cpp; tests/runeblade_proj_test.cpp).
//   R3 Septenary  each raised array's bolt leaves outward from its place in the Dipper (LaunchDir: up and away from the
//                 shoulders, a seeded spread), then turns toward its enemy at a rate that grows with its age (TurnRate),
//                 so it bends in an arc and keeps homing on a target that moves; it speeds up to kBoltTop. It hits the
//                 first enemy its frame's segment passes within kBoltReach of (Touches), or the map; kBoltLife frames
//                 at most. An enemy struck is marked (a dial following it, as M5's marks) and the burst comes
//                 kBoltMarkDelay frames later where that enemy is then (one gone by then: none); the map bursts it there. Every machine flies the same bolt from the same numbers (the launch: index, place, yaw,
//                 pitch; the target: its own copy of that enemy), only the thrower's deals the damage.
//   M3 Stars      the ring's path is runeblade_melee_logic.h RingAt; here only what it cuts: an enemy its frame's
//                 segment passes within kRingRadius of, each once a throw (the runtime keeps who), cut for kRingCut.
// The looks (gpufx shapes, the Rune Blade's ether colours runeblade_fx_logic.h): an array a small upright rune disc with
// a star of light in it; a bolt a hot glow with a long ribbon behind it; the ring a fast-turning rune disc lying flat
// with a glow and a ribbon (its path is a circle: the trail draws one); a ring's mark a small dial on the enemy; M3's
// twin cuts two crossing arcs; the ring forming (the hold reached) a flash of rune at the hands.
// Frames are the game's (60 a second); speeds metres a frame.
#pragma once
#include "runeblade_fx_logic.h"
#include "runeblade_melee_logic.h"
#include <cmath>
#include <cstdint>

namespace crew::runeblade::proj {
namespace sh=crew::gpufx::shapes;

// ---- R3's bolts ----
constexpr int kBoltLife=150,kTurnRamp=30;
constexpr float kBoltLaunch=0.7f,kBoltTop=3.2f,kBoltAccel=0.09f;   // m a frame (42 .. 192 m/s)
constexpr float kTurnMin=0.015f,kTurnMax=0.2f;                       // rad a frame
constexpr float kBoltReach=1.6f,kBoltBurst=2.5f,kBoltDamage=1.0f;   // the hit: m off its path, the burst's radius, x base
constexpr float kSeekReach=150.0f;                                   // enemies this near the thrower are aimed at
constexpr int kBoltMarkDelay=20;   // frames from a bolt's mark on its enemy to the burst there (where the enemy is then)
// ---- M3's ring ----
constexpr float kRingCut=1.0f;                                       // x base, each enemy once a throw

struct Bolt {
    V3 pos{},dir{0.0f,0.0f,1.0f};
    float speed=kBoltLaunch;
    int age=0;
    bool live=false;
};

inline std::uint32_t SeedOf(int index,V3 from) noexcept {
    return fx::SeedOf(from)*2654435761u^(static_cast<std::uint32_t>(index)+1u)*0x9E3779B9u;
}
// Bolt `index`'s first direction from its array: away from the Dipper's middle and up, a little along the view, spread
// by the seed (from its place: every machine gets the same).
inline V3 LaunchDir(int index,V3 from,float yaw,float pitch) noexcept {
    const V3 off=ArrayOffset(index,yaw),mid=ArrayOffset(3,yaw);
    V3 out=Add(off,Mul(mid,-1.0f));out.y=0.0f;
    const V3 side=Unit(out,Right(yaw));
    const std::uint32_t seed=SeedOf(index,from);
    const V3 jitter{sh::Unit(seed,1u)-0.5f,sh::Unit(seed,2u)-0.5f,sh::Unit(seed,3u)-0.5f};
    const V3 look=LookDir(pitch,yaw);
    return Unit(Add(Add(Add(Mul(side,0.75f),V3{0.0f,0.85f,0.0f}),Mul(look,0.35f)),Mul(jitter,0.4f)),V3{0.0f,1.0f,0.0f});
}
// How far a bolt of `age` frames may turn this frame: slow at first (the arc out), sharp once it is on its way.
inline float TurnRate(int age) noexcept {
    const float k=static_cast<float>(age<0 ? 0 : age>kTurnRamp ? kTurnRamp : age)/static_cast<float>(kTurnRamp);
    return kTurnMin+(kTurnMax-kTurnMin)*k*k;
}
// `cur` turned toward `want` (both unit) by at most `most` radians.
inline V3 TurnToward(V3 cur,V3 want,float most) noexcept {
    float c=Dot(cur,want);
    c=c>1.0f ? 1.0f : c<-1.0f ? -1.0f : c;
    const float a=std::acos(c);
    if(!(a>most))return want;
    if(a>3.1f) {   // straight behind: turn about the vertical (or any) axis
        const V3 side=Unit({cur.z,0.0f,-cur.x},V3{1.0f,0.0f,0.0f});
        return Unit(Add(Mul(cur,std::cos(most)),Mul(side,std::sin(most))),cur);
    }
    const float s=std::sin(a);
    return Unit(Add(Mul(cur,std::sin(a-most)/s),Mul(want,std::sin(most)/s)),cur);
}
inline void Launch(Bolt& b,V3 from,V3 dir) noexcept { b=Bolt{};b.pos=from;b.dir=Unit(dir);b.live=true; }
// One frame: turned toward `target` (null: none, straight on), sped up, moved. Its place before the move.
inline V3 StepBolt(Bolt& b,const V3* target) noexcept {
    const V3 prev=b.pos;
    if(!b.live)return prev;
    if(target)b.dir=TurnToward(b.dir,Unit(Add(*target,Mul(b.pos,-1.0f)),b.dir),TurnRate(b.age));
    b.speed=b.speed+kBoltAccel<kBoltTop ? b.speed+kBoltAccel : kBoltTop;
    b.pos=Add(b.pos,Mul(b.dir,b.speed));
    if(++b.age>=kBoltLife)b.live=false;
    return prev;
}
// Whether `p` is within `reach` of the segment [a, b] (a frame's flight).
inline bool Touches(V3 a,V3 b,V3 p,float reach) noexcept {
    const V3 d=Add(b,Mul(a,-1.0f));
    const float l=Len(d);
    return SegmentDistance(p,a,Unit(d),l)<=reach;
}

// ---- looks ----
inline constexpr float kBoltCore[3]={0.95f,0.9f,1.0f};
inline constexpr float kArrayLife=30.0f;   // s an array stays raised at most (released at the salvo)
// Array `i` (0..6) at `at`, upright and facing the view: a rune disc, every other one turning the other way.
inline sh::RuneDisc ArrayRune(V3 at,float yaw,int i) noexcept {
    sh::RuneDisc d=fx::Rune(at,Flat(yaw),0.55f,kArrayLife);
    d.revealTime=0.2f;d.spin=(i&1) ? -2.2f : 2.2f;d.lineWidth=0.035f;d.intensity=5.5f;
    d.seed=0x53455054u+static_cast<std::uint32_t>(i);
    d.env={kArrayLife,0.08f,0.25f};
    return d;
}
inline sh::GlowSphere ArrayStar(V3 at) noexcept {
    sh::GlowSphere g=fx::Glow(at,0.32f,kArrayLife,6.0f);
    fx::Copy(g.core,kBoltCore);g.hardness=0.85f;g.env={kArrayLife,0.05f,0.2f};
    return g;
}
inline sh::GlowSphere BoltHead(V3 at) noexcept {
    sh::GlowSphere g=fx::Glow(at,0.42f,static_cast<float>(kBoltLife)/60.0f+0.3f,8.0f);
    fx::Copy(g.core,kBoltCore);g.hardness=0.8f;g.env.fadeIn=0.0f;g.env.fadeOut=0.12f;
    return g;
}
inline sh::Ribbon BoltTrail() noexcept {
    sh::Ribbon r;
    r.radius=0.16f;r.coreWidth=0.35f;fx::Copy(r.color,fx::kEther);fx::Copy(r.core,kBoltCore);r.intensity=5.0f;r.persist=0.35f;
    r.minStep=0.3f;r.env={static_cast<float>(kBoltLife)/60.0f+0.6f,0.0f,0.35f};
    return r;
}
// The ring lying flat, turning fast (the twin blades as one), its glow and its circle of light behind it.
inline constexpr float kRingLife=static_cast<float>(kRingFrames)/60.0f+0.4f;
inline sh::RuneDisc RingDisc(V3 at) noexcept {
    sh::RuneDisc d=fx::Rune(at,{0.0f,1.0f,0.0f},1.1f,kRingLife);
    d.revealTime=0.05f;d.spin=16.0f;d.lineWidth=0.06f;d.intensity=7.0f;d.seed=0x52494E47u;
    d.env={kRingLife,0.03f,0.15f};
    return d;
}
inline sh::GlowSphere RingGlow(V3 at) noexcept {
    sh::GlowSphere g=fx::Glow(at,1.0f,kRingLife,3.5f);
    g.env={kRingLife,0.03f,0.15f};
    return g;
}
inline sh::Ribbon RingTrail() noexcept {
    sh::Ribbon r;
    r.radius=0.32f;r.coreWidth=0.3f;fx::Copy(r.color,fx::kEther);fx::Copy(r.core,fx::kEdge);r.intensity=4.5f;r.persist=0.55f;
    r.minStep=0.25f;r.env={kRingLife+0.6f,0.0f,0.4f};
    return r;
}
// A ring's mark on an enemy: a small dial that follows it until its burst (the ring back, then kMarkStagger apart).
inline constexpr float kRingMarkLife=static_cast<float>(kRingFrames+kMarksMost*kMarkStagger)/60.0f+0.3f;
inline sh::RuneDisc RingMark(V3 at,int order) noexcept {
    sh::RuneDisc d=fx::Rune(at,{0.0f,1.0f,0.0f},0.8f,kRingMarkLife);
    d.revealTime=0.12f;d.spin=-3.0f;d.lineWidth=0.03f;d.intensity=5.0f;
    d.seed=0x53544152u+static_cast<std::uint32_t>(order);
    d.env={kRingMarkLife,0.03f,0.2f};
    return d;
}
// An R3 bolt's mark on the enemy it struck: a small dial that follows it kBoltMarkDelay frames, to the burst.
inline constexpr float kBoltMarkLife=static_cast<float>(kBoltMarkDelay)/60.0f+0.3f;
inline sh::RuneDisc BoltMark(V3 at,int index) noexcept {
    sh::RuneDisc d=fx::Rune(at,{0.0f,1.0f,0.0f},0.7f,kBoltMarkLife);
    d.revealTime=0.08f;d.spin=4.0f;d.lineWidth=0.035f;d.intensity=5.5f;
    d.seed=0x53455054u+static_cast<std::uint32_t>(index);
    d.env={kBoltMarkLife,0.02f,0.15f};
    return d;
}
// M3's twin cut `k` (1 or 2): two arcs crossing in front of the chest, the pair mirrored on the next cut.
inline sh::Arc TwinArc(V3 pos,float yaw,int k,int blade) noexcept {
    sh::Arc a;
    const V3 right=Right(yaw);
    const float tilt=(blade ? 0.55f : -0.55f)*(k==2 ? -1.0f : 1.0f);
    fx::Set(a.center,Add(Add(pos,{0.0f,1.2f,0.0f}),Mul(Flat(yaw),0.4f)));
    fx::Set(a.normal,Unit(Add({0.0f,1.0f,0.0f},Mul(right,tilt))));
    fx::Set(a.startDir,blade ? Mul(right,-1.0f) : right);
    a.radius=1.9f;a.start=-0.1f;a.sweep=blade ? -2.4f : 2.4f;a.thickness=0.14f;
    fx::Copy(a.color,fx::kEther);fx::Copy(a.core,fx::kEdge);a.intensity=6.0f;a.sweepTime=0.06f;
    a.env={0.25f,0.0f,0.18f};
    return a;
}
// The ring forming in the hands (the hold reached kRingHold).
inline sh::RuneDisc RingForm(V3 pos,float yaw) noexcept {
    sh::RuneDisc d=fx::Rune(Add(Add(pos,{0.0f,1.2f,0.0f}),Mul(Flat(yaw),0.6f)),Flat(yaw),0.9f,0.45f);
    d.revealTime=0.1f;d.spin=6.0f;d.intensity=6.5f;
    return d;
}
}  // namespace crew::runeblade::proj
