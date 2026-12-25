// The ultimate strike's rune column, the pure part (src/ultimate.cpp draws it with gpufx shapes, tools/ultimate_check.cpp
// checks it; no game, no gpufx in here). The maintainer, 2026-11-28 (docs/feedback/feedback-2026-11-28-tianfa-blackhole.md), of the
// web game Small Magic's "Explosion": 「咱们的天罚换成这个特效，这个帅多了」. Its look as described, made here from nothing
// of that game's (its code and assets are under its own licence: none of them is used):
//   build    rune circles stack up from the ground one layer at a time (each its own size, turn, colour and glyphs; the
//            higher, the larger and brighter), through the charge and the storm;
//   gather   the whole column draws together (its heights closing on kGatherTo, its circles shrinking, brightening);
//   slam     kSlam frames before the cannon the column comes crashing down onto the centre, accelerating, a beam of light
//            behind it from the sky;
//   impact   on the cannon's first frame (the first ring's blast): a white flash (no pillar of light since the lasers went:
//            a player, 2026-11-30, 「天罚的激光取消吧」), rune rings running out with the shock waves, a crater left glowing
//            (its cracks cooling, its scorch staying past the show) and a seal burnt into the ground fading over the after.
// Every value here is a function of the show frame (and a layer's glyphs of the seed): every machine draws the same
// column at the same frame, a late joiner's seek lands on it whole. Nothing in it deals damage (the rounds: ultimate_plan.h
// BurstsAt, untouched) and it has no count, size or light cap (the maintainer, 2026-11-28: 「加的特效预算上限（烟火 ≤12、光
// ≤5）删掉」).
#pragma once
#include "ultimate_plan.h"
#include <cmath>
#include <cstdint>

namespace crew::ultimate {
// ---- the layers ----
constexpr int kLayers=10;
constexpr float kLayerBase=2.5f;        // m over the column's base (the core ground circle's plane): the lowest layer
constexpr float kColumnTop=640.0f;      // m: the top layer's, a little over the top sky circle (kCircles[kSkyTop].lift)
constexpr float kLayerRadiusFrom=46.0f,kLayerRadiusTo=250.0f;   // the lowest's radius .. the top's
constexpr float kLayerSpread=1.35f;     // the heights' curve: the layers closer together near the ground
constexpr int kLayerFirst=20,kLayerGap=100;   // the first layer's frame, then one every kLayerGap
constexpr int kLayerRise=70;            // frames a new layer takes to rise from the stack's top to its place
constexpr int kLayerOpen=50;            // and to open out (EaseOutBack) and light up
constexpr float kLayerGlowFrom=2.2f,kLayerGlowTo=8.0f;   // the lowest's intensity .. the top's
constexpr float kInnerSize=0.58f,kInnerSpin=-1.8f;       // each layer's inner disc: of its radius, of its turn (the other way)
constexpr float kInnerLine=1.3f;                         // and of its line width: the smaller disc's lines a little bolder
constexpr float kGatherTo=0.62f*kColumnTop;              // m: where the gather draws the column's heights together
constexpr float kGatherDraw=0.55f;                       // of each layer's way there
constexpr float kGatherShrink=0.3f,kGatherBright=1.6f;   // the gather's shrink of the radii, its extra brightness
constexpr float kSlamGrow=0.25f,kSlamBright=1.5f;        // as the column lands: its circles spread and flare
constexpr int kLayerLast=kLayerFirst+(kLayers-1)*kLayerGap;
static_assert(kLayerLast+kLayerRise+kLayerOpen<kGatherAt,"the column is whole before the gather");
static_assert(kSlamAt>kGatherAt+60,"the gather has its time before the slam");
static_assert(kColumnTop>kCircles[kSkyTop].lift,"the column's top over the top sky circle");

// Each layer its own colour (linear, times its intensity): the ground's crimson to the top's white heat, never two alike.
constexpr float kLayerColor[kLayers][3]={
    {1.0f,0.08f,0.12f},{1.0f,0.22f,0.05f},{1.0f,0.42f,0.06f},{1.0f,0.25f,0.45f},{1.0f,0.62f,0.12f},
    {0.95f,0.2f,0.85f},{1.0f,0.78f,0.25f},{0.65f,0.3f,1.0f},{1.0f,0.9f,0.55f},{1.0f,0.95f,0.9f},
};
// And its own turn (rad/s at the charge's pace, SpinTime's): every next one the other way round, none at another's speed.
constexpr float kLayerSpin[kLayers]={0.42f,-0.31f,0.55f,-0.47f,0.26f,-0.6f,0.36f,-0.22f,0.5f,-0.4f};

inline float LayerT(int i) noexcept { return static_cast<float>(i)/static_cast<float>(kLayers-1); }
// Layer `i`'s place in the built column: its height over the column's base, its radius and its intensity (higher: larger
// and brighter), its line width (a fraction of its radius) and its glyphs' seed (the show's seed and the layer's).
inline float LayerLift(int i) noexcept { return kLayerBase+(kColumnTop-kLayerBase)*std::pow(LayerT(i),kLayerSpread); }
inline float LayerRadius(int i) noexcept { return kLayerRadiusFrom+(kLayerRadiusTo-kLayerRadiusFrom)*LayerT(i); }
inline float LayerIntensity(int i) noexcept { return kLayerGlowFrom+(kLayerGlowTo-kLayerGlowFrom)*LayerT(i); }
// Every layer's lines, the inner disc's too, within gpufx_shapes.h kRuneLineMost (0.012): the lowest layer's inner disc
// is the widest, 0.009 x kInnerLine = 0.0117 (tools/ultimate_check.cpp holds every layer to it).
inline float LayerLine(int i) noexcept { return 0.005f+0.004f*(1.0f-LayerT(i)); }
inline float InnerLayerLine(int i) noexcept { return LayerLine(i)*kInnerLine; }
inline int LayerAppear(int i) noexcept { return kLayerFirst+i*kLayerGap; }
inline std::uint32_t LayerSeed(std::uint64_t seed,int i) noexcept {
    const std::uint64_t z=(seed^0x52554E45ull)*0x9E3779B97F4A7C15ull+static_cast<std::uint64_t>(i+1)*0xBF58476D1CE4E5B9ull;
    const std::uint32_t g=static_cast<std::uint32_t>(z>>40)&0xFFFFFFu;
    return g ? g : 1u;
}

// The gather's and the slam's progress on show frame `frame` (0 .. 1; 0 before, 1 after).
inline float GatherProgress(int frame) noexcept {
    return Smooth(static_cast<float>(frame-kGatherAt)/static_cast<float>(kSlamAt-kGatherAt));
}
inline float SlamProgress(int frame) noexcept {
    const float t=static_cast<float>(frame-kSlamAt)/kSlam;
    return t<0.0f ? 0.0f : t>1.0f ? 1.0f : t;
}
// The column's fall: the share of its height gone on frame `frame` of the slam (accelerating: t squared).
inline float SlamFall(int frame) noexcept { const float t=SlamProgress(frame); return t*t; }

// Layer `i` on show frame `frame`: whether it is there (from its frame to the impact), its height over the column's base,
// its radius, its angle and its inner disc's, and its brightness (times LayerIntensity).
struct LayerPose { bool shown; float lift,radius,angle,inner,glow; };
// A layer's height in the built column on frame `frame`, before the slam: risen from the one below's (the ground for the
// first), drawn together by the gather.
inline float LayerHeightAt(int i,int frame) noexcept {
    const int a=LayerAppear(i);
    const float u=static_cast<float>(frame-a)/kLayerRise;
    const float rise=u>=1.0f ? 1.0f : u<=0.0f ? 0.0f : 1.0f-(1.0f-u)*(1.0f-u);
    const float from=i>0 ? LayerLift(i-1) : 0.0f;
    float lift=from+(LayerLift(i)-from)*rise;
    lift=kGatherTo+(lift-kGatherTo)*(1.0f-kGatherDraw*GatherProgress(frame));
    return lift;
}
inline LayerPose LayerAt(int i,int frame) noexcept {
    LayerPose p{};
    const int a=LayerAppear(i);
    if(i<0 || i>=kLayers || frame<a || frame>=kStormEnd)return p;
    p.shown=true;
    const float t=static_cast<float>(frame-a);
    const float open=t>=kLayerOpen ? 1.0f : EaseOutBack(t/kLayerOpen);
    const float g=GatherProgress(frame),fall=SlamFall(frame);
    // The slam takes every layer down from where the gather left it, all of them landing together.
    const float held=frame>=kSlamAt ? LayerHeightAt(i,kSlamAt) : LayerHeightAt(i,frame);
    p.lift=held*(1.0f-fall);
    const float r=LayerRadius(i)*open*(1.0f-kGatherShrink*g)*(1.0f+kSlamGrow*fall);
    p.radius=r>0.01f ? r : 0.01f;
    const float turn=SpinTime(frame)-SpinTime(a);
    p.angle=0.7f*static_cast<float>(i)+kLayerSpin[i]*turn;
    p.inner=-0.9f*static_cast<float>(i)+kInnerSpin*kLayerSpin[i]*turn;
    // Lit up as it opens; a slow breath (each its own) in the build; brighter through the gather, flaring as it lands.
    const float lit=Smooth(t/kLayerOpen);
    const float breath=1.0f+0.12f*std::sin(0.05f*static_cast<float>(frame)+1.3f*static_cast<float>(i));
    p.glow=lit*breath*(1.0f+kGatherBright*g)*(1.0f+kSlamBright*fall);
    return p;
}

// ---- the beams ----
// The column's axis (the gather: a thin thread of light through it, from its lowest layer to its top, thickening) and the
// slam's (from the sky over the column down to its falling foot, wide): heights over the column's base.
constexpr float kSkyFrom=kColumnTop+300.0f;
struct AxisBeam { bool shown; float from,to,radius,glow; };
inline AxisBeam AxisAt(int frame) noexcept {
    AxisBeam b{};
    if(frame<kGatherAt || frame>=kStormEnd)return b;
    b.shown=true;
    const LayerPose low=LayerAt(0,frame),top=LayerAt(kLayers-1,frame);
    if(frame<kSlamAt) {
        const float g=GatherProgress(frame);
        b.from=top.lift;b.to=low.lift;b.radius=1.0f+5.0f*g;b.glow=0.4f+0.6f*g;
    } else {
        const float s=SlamProgress(frame);
        b.from=kSkyFrom;b.to=low.lift;b.radius=8.0f+22.0f*s;b.glow=1.0f+s;
    }
    return b;
}

// ---- the impact ----
// The flash: a glowing sphere on the centre, swelling to kImpactRadius over kImpactFrames and dying away.
constexpr int kImpactFrames=90;
constexpr float kImpactRadius=140.0f,kImpactGlow=8.0f;
struct ImpactPose { bool shown; float radius,glow; };
inline ImpactPose ImpactAt(int frame) noexcept {
    ImpactPose p{};
    const int f=frame-kStormEnd;
    if(f<0 || f>=kImpactFrames)return p;
    p.shown=true;
    const float u=static_cast<float>(f)/kImpactFrames;
    p.radius=kImpactRadius*(1.0f-(1.0f-u)*(1.0f-u)*(1.0f-u));
    p.glow=kImpactGlow*(1.0f-u)*(1.0f-u);
    return p;
}
// The shock waves' rune rings: a rune disc on each wave's front (ultimate_plan.h WaveAt), fading as it runs out.
constexpr float kWaveRuneGlow=5.0f;
inline float WaveRuneGlow(int w,int frame) noexcept {
    const WavePose p=WaveAt(w,frame);
    if(!p.shown)return 0.0f;
    const float u=static_cast<float>(frame-kWaves[w].at)/static_cast<float>(WaveFrames(w));
    const float left=1.0f-u;
    return kWaveRuneGlow*left*std::sqrt(left);
}
// The seal burnt into the ground: a rune disc on the centre from the impact, fading out over the after.
constexpr float kSealRadius=0.45f*kRadius,kSealGlow=4.0f;
inline float SealGlow(int frame) noexcept {
    if(frame<kStormEnd || frame>=kAfterEnd)return 0.0f;
    const float u=static_cast<float>(frame-kStormEnd)/static_cast<float>(kAfterEnd-kStormEnd);
    return kSealGlow*(1.0f-u);
}
// The crater: made once on the impact (or on a seek past it, its life shortened by the time since), a gpufx GroundCrack
// with its own life past the show's end: its cracks glow and cool over kCraterHeat s, its scorch stays kCraterLife s.
constexpr float kCraterRadius=0.6f*kRadius,kCraterCoreRadius=45.0f;
constexpr float kCraterLife=45.0f,kCraterHeat=14.0f,kCraterCoreHeat=8.0f;
constexpr float kCraterFadeOut=6.0f;
// The crater's life left when made on show frame `frame` (0: none: before the impact, or past its life).
inline float CraterLifeAt(int frame) noexcept {
    if(frame<kStormEnd)return 0.0f;
    const float left=kCraterLife-static_cast<float>(frame-kStormEnd)/kFps;
    return left>0.0f ? left : 0.0f;
}
}  // namespace crew::ultimate
