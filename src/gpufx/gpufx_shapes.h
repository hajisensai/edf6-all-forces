// GPU shape effects (src/gpufx): procedural glowing shapes the game thread asks for by parameters (rune discs, beams,
// glow spheres, black-hole cores, blade arcs and ribbons, ground cracks), drawn by our renderer at the world's end of
// each world view (Kind::shape, gpufx_gpu.cpp ShapeVs / ShapePs) with no texture: every pixel is computed from the
// shape's numbers. Shared by the sky strike (tianfa), the black hole, the rune swordsman, beacons and vehicle effects.
//
// Purely visual and made on each machine from its own events: no network message, no damage. The same parameters give
// the same picture (seeded patterns, no wall clock: a shape's age advances only by the game-thread steps). No budget:
// every shape asked for is drawn (the renderer's buffer grows to fit).
//
// This header is the pure half (descriptions, lifetimes, the primitives a shape becomes), free of Windows and Direct3D
// so tests/gpufx_shapes_test.cpp checks it offline. The game glue is gpufx_shapes.cpp (the functions at the end).
// Usage and the shading are in docs/re/gpufx-re.md "shapes".
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace crew::gpufx {

// What the renderer draws: one primitive, 96 bytes, the HLSL StructuredBuffer<Shape>'s element (gpufx_gpu.cpp keeps the
// same order). Colours are linear HDR, already times their intensity and the envelope.
enum class ShapeType : std::uint32_t {
    glow=0,       // camera-facing radial glow: p.x radius m, p.y hardness (0..1: the core's share)
    rune=1,       // rune disc on the plane pos + x u + y v (|u| = |v| = radius): p.x line half width (fraction of the
                  // radius), p.y outer ring turn, p.z glyph ring turn (rad), p.w seed; core.w reveal (0..1 of the turn)
    beam=2,       // capsule from pos to pos + u, camera-facing round its axis: p.x radius m, p.y core width (fraction of
                  // the radius), p.z far-end fade (fraction of the length)
    darkCore=3,   // camera-facing opaque black sphere and its photon rim: p.x horizon radius m
    darkLens=4,   // the lens round a dark core: p.x horizon radius m, p.y strength, p.z outer radius (x the horizon)
    accretion=5,  // accretion disc on the plane pos + x u + y v (|u| = |v| = outer radius): p.x inner radius (fraction),
                  // p.y turn (rad, the inner edge's), p.z half (0 the half farther than the centre, 1 the nearer)
    arc=6,        // blade arc on the plane (|u| = |v| = radius; angle 0 along u, +pi/2 along v): p.x start (rad), p.y
                  // sweep (rad, signed), p.z thickness (fraction of the radius); core.w head (0..1 of the sweep drawn)
    crack=7,      // ground cracks and scorch, projected on the scene within the slab pos + x u + y v +- p.w along the
                  // plane normal: p.x seed, p.y cells across the radius, p.z scorch (0..1 darkening); core.w crack half
                  // width (fraction of a cell)
    plasmaStrip=12, // u = segment, v and core = endpoint tangents, p = start/end UV, power, phase
    fabric=11,    // lit quad: u, v and core.xyz are its bilinear axes, p=(world face normal, fabric amount)
    history=10,   // weak point origin, p=(cue age, rewind age, story fade age, unused)
    liquid=9,     // horizontal water tile: p=(puddle, seconds, rain, drift phase 1); soft = drift phase 2
    soot=13,      // soot on whatever lies round pos: p.x radius m, p.y the darkening in its middle (0..1), p.z seed;
                  // u the unit normal of the wall that gets hairline cracks (0: none does)
    shield=8      // transparent sphere surface, visible from both sides; p.x is its world radius
};
struct ShapePrim {
    float pos[3];
    std::uint32_t type;
    float u[3];
    float soft;      // the soft fade against the scene depth, m
    float v[3];
    float fade;      // 0..1, the envelope (colours already carry it; the dark kinds' coverage takes it from here)
    float color[4];  // outer colour (rgb); w unused
    float core[4];   // core colour (rgb); w per type
    float p[4];      // per type (above)
};
static_assert(sizeof(ShapePrim)==96,"the HLSL struct is 96 bytes");

namespace shapes {

constexpr float kPi=3.14159265358979f;
constexpr float kForever=std::numeric_limits<float>::infinity();

// ---- small vector helpers ----
inline float Dot(const float a[3],const float b[3]) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline void Cross(const float a[3],const float b[3],float out[3]) noexcept {
    const float x=a[1]*b[2]-a[2]*b[1],y=a[2]*b[0]-a[0]*b[2],z=a[0]*b[1]-a[1]*b[0];
    out[0]=x;out[1]=y;out[2]=z;
}
// Normalised into out; false (out = fallback) when not finite or near zero.
inline bool Normalize(const float a[3],float out[3],const float fallback[3]) noexcept {
    const float l=std::sqrt(Dot(a,a));
    if(!std::isfinite(l) || !(l>1e-6f)){for(int i=0;i<3;++i)out[i]=fallback[i];return false;}
    for(int i=0;i<3;++i)out[i]=a[i]/l;
    return true;
}
// An orthonormal basis (u, v) of the plane with normal n (unit), u along `hint` projected on the plane when it has a
// part there (else a fixed axis): u x v = n.
inline void PlaneBasis(const float n[3],const float hint[3],float u[3],float v[3]) noexcept {
    float h[3];
    const float d=hint ? Dot(hint,n) : 0.0f;
    bool ok=false;
    if(hint) {
        const float t[3]{hint[0]-n[0]*d,hint[1]-n[1]*d,hint[2]-n[2]*d};
        const float zero[3]{0.0f,0.0f,0.0f};
        ok=Normalize(t,h,zero) && std::fabs(Dot(t,t))>1e-8f;
    }
    if(!ok) {
        // The world axis least along n, projected.
        const float ax=std::fabs(n[0]),ay=std::fabs(n[1]),az=std::fabs(n[2]);
        const float a[3]{ax<=ay && ax<=az ? 1.0f : 0.0f,ay<ax && ay<=az ? 1.0f : 0.0f,az<ax && az<ay ? 1.0f : 0.0f};
        const float e=Dot(a,n);
        const float t[3]{a[0]-n[0]*e,a[1]-n[1]*e,a[2]-n[2]*e};
        const float x[3]{1.0f,0.0f,0.0f};
        Normalize(t,h,x);
    }
    for(int i=0;i<3;++i)u[i]=h[i];
    Cross(n,u,v);
}

// The general 4x4 inverse (row vectors as the engine's view block holds them); false when singular.
inline bool Invert4(const float m[16],float out[16]) noexcept {
    float inv[16];
    inv[0]=m[5]*m[10]*m[15]-m[5]*m[11]*m[14]-m[9]*m[6]*m[15]+m[9]*m[7]*m[14]+m[13]*m[6]*m[11]-m[13]*m[7]*m[10];
    inv[4]=-m[4]*m[10]*m[15]+m[4]*m[11]*m[14]+m[8]*m[6]*m[15]-m[8]*m[7]*m[14]-m[12]*m[6]*m[11]+m[12]*m[7]*m[10];
    inv[8]=m[4]*m[9]*m[15]-m[4]*m[11]*m[13]-m[8]*m[5]*m[15]+m[8]*m[7]*m[13]+m[12]*m[5]*m[11]-m[12]*m[7]*m[9];
    inv[12]=-m[4]*m[9]*m[14]+m[4]*m[10]*m[13]+m[8]*m[5]*m[14]-m[8]*m[6]*m[13]-m[12]*m[5]*m[10]+m[12]*m[6]*m[9];
    inv[1]=-m[1]*m[10]*m[15]+m[1]*m[11]*m[14]+m[9]*m[2]*m[15]-m[9]*m[3]*m[14]-m[13]*m[2]*m[11]+m[13]*m[3]*m[10];
    inv[5]=m[0]*m[10]*m[15]-m[0]*m[11]*m[14]-m[8]*m[2]*m[15]+m[8]*m[3]*m[14]+m[12]*m[2]*m[11]-m[12]*m[3]*m[10];
    inv[9]=-m[0]*m[9]*m[15]+m[0]*m[11]*m[13]+m[8]*m[1]*m[15]-m[8]*m[3]*m[13]-m[12]*m[1]*m[11]+m[12]*m[3]*m[9];
    inv[13]=m[0]*m[9]*m[14]-m[0]*m[10]*m[13]-m[8]*m[1]*m[14]+m[8]*m[2]*m[13]+m[12]*m[1]*m[10]-m[12]*m[2]*m[9];
    inv[2]=m[1]*m[6]*m[15]-m[1]*m[7]*m[14]-m[5]*m[2]*m[15]+m[5]*m[3]*m[14]+m[13]*m[2]*m[7]-m[13]*m[3]*m[6];
    inv[6]=-m[0]*m[6]*m[15]+m[0]*m[7]*m[14]+m[4]*m[2]*m[15]-m[4]*m[3]*m[14]-m[12]*m[2]*m[7]+m[12]*m[3]*m[6];
    inv[10]=m[0]*m[5]*m[15]-m[0]*m[7]*m[13]-m[4]*m[1]*m[15]+m[4]*m[3]*m[13]+m[12]*m[1]*m[7]-m[12]*m[3]*m[5];
    inv[14]=-m[0]*m[5]*m[14]+m[0]*m[6]*m[13]+m[4]*m[1]*m[14]-m[4]*m[2]*m[13]-m[12]*m[1]*m[6]+m[12]*m[2]*m[5];
    inv[3]=-m[1]*m[6]*m[11]+m[1]*m[7]*m[10]+m[5]*m[2]*m[11]-m[5]*m[3]*m[10]-m[9]*m[2]*m[7]+m[9]*m[3]*m[6];
    inv[7]=m[0]*m[6]*m[11]-m[0]*m[7]*m[10]-m[4]*m[2]*m[11]+m[4]*m[3]*m[10]+m[8]*m[2]*m[7]-m[8]*m[3]*m[6];
    inv[11]=-m[0]*m[5]*m[11]+m[0]*m[7]*m[9]+m[4]*m[1]*m[11]-m[4]*m[3]*m[9]-m[8]*m[1]*m[7]+m[8]*m[3]*m[5];
    inv[15]=m[0]*m[5]*m[10]-m[0]*m[6]*m[9]-m[4]*m[1]*m[10]+m[4]*m[2]*m[9]+m[8]*m[1]*m[6]-m[8]*m[2]*m[5];
    const float det=m[0]*inv[0]+m[1]*inv[4]+m[2]*inv[8]+m[3]*inv[12];
    if(!std::isfinite(det) || std::fabs(det)<1e-20f)return false;
    for(int i=0;i<16;++i)out[i]=inv[i]/det;
    return true;
}

// A stable unit value of (seed, n) in [0, 1) (the same hash as gpufx_sim.h SerialUnit).
inline float Unit(std::uint32_t seed,std::uint32_t n) noexcept {
    std::uint32_t id=seed*0x9E3779B1u^n*0x85EBCA77u;
    id^=id>>16;id*=0x7FEB352Du;id^=id>>15;id*=0x846CA68Bu;id^=id>>16;
    return static_cast<float>(id>>8)*(1.0f/16777216.0f);
}

// ---- lifetime ----
// life: seconds alive (kForever: until Release; 0: exactly one frame, the frame it was spawned in). fadeIn / fadeOut:
// the ramps at the start and before the end (also after Release), seconds.
struct Envelope {
    float life=1.0f;
    float fadeIn=0.1f;
    float fadeOut=0.3f;
    // The envelope at `age` (0..1).
    float At(float age) const noexcept {
        float a=1.0f;
        if(fadeIn>0.0f)a=std::fmin(a,age/fadeIn);
        if(fadeOut>0.0f && std::isfinite(life))a=std::fmin(a,(life-age)/fadeOut);
        return a<0.0f ? 0.0f : a>1.0f ? 1.0f : a;
    }
};

// ---- the descriptions (world metres, seconds, radians; colours linear 0..1, times `intensity`) ----
// A rune disc's widest line (half width, fraction of its radius). The pattern (gpufx_gpu.cpp ShapeRune) is drawn in
// fractions of the radius too: the two outer rings 0.065 apart (the outer one 1.6 x as wide), the 72 ticks ~0.08 apart,
// the glyphs on a ~0.057 x 0.07 grid. Past ~0.012 its lines run into each other and the disc reads as one bright ring
// (2026-11-30, the ether circles at 0.02-0.06: 「法阵特效的描边是不是太宽了，有点看不清……特别是这个法阵小」). A line
// is a fraction of the radius, so a small disc's lines are as fine to it as a large one's; far off the shader keeps
// them at least half a pixel (ShapeRune's `w`). tests/rune_line_guard.py holds every disc in src/ to it.
inline constexpr float kRuneLineMost=0.012f;
struct RuneDisc {
    float center[3]{};
    float normal[3]{0.0f,1.0f,0.0f};
    float radius=5.0f;
    float lineWidth=0.008f;        // line half width, fraction of the radius (at most kRuneLineMost)
    float color[3]{0.35f,0.7f,1.0f};
    float core[3]{1.0f,1.0f,1.0f};
    float intensity=4.0f;
    float rotation=0.0f;           // the whole disc's turn at spawn
    float spin=0.5f;               // rad/s of the outer ring; the glyph ring turns -0.6x, the inner star 1.6x the other way
    float revealTime=0.4f;         // s for the lines to sweep in round the disc (0: whole from the start)
    std::uint32_t seed=1u;         // the glyphs
    float soft=0.3f;
    Envelope env{};
};
struct Beam {
    float from[3]{};
    float to[3]{0.0f,100.0f,0.0f};
    float radius=1.0f;
    float coreWidth=0.3f;          // the white core's width, fraction of the radius
    float color[3]{0.4f,0.75f,1.0f};
    float core[3]{1.0f,1.0f,1.0f};
    float intensity=6.0f;
    float flicker=0.15f;           // 0..1: how deep the brightness flickers
    float flickerHz=20.0f;
    float farFade=0.3f;            // the last fraction of the length fades out (a beam into the sky)
    std::uint32_t seed=1u;
    float soft=0.5f;
    Envelope env{};
};
struct ShieldShell {
    float center[3]{};
    float radius=32.0f;
    Envelope env{kForever,0.12f,0.7f};
};
struct GlowSphere {
    float center[3]{};
    float radius=2.0f;
    float color[3]{1.0f,0.6f,0.3f};
    float core[3]{1.0f,1.0f,1.0f};
    float intensity=3.0f;
    float hardness=0.3f;           // 0 a soft haze, 1 a hot core
    float soft=0.5f;
    Envelope env{};
};
struct DarkCore {
    float center[3]{};
    float radius=3.0f;             // the black sphere (event horizon)
    float lensRadius=3.0f;         // the lens's outer edge, x radius (0: no lens)
    float lensStrength=1.0f;
    float diskNormal[3]{0.25f,1.0f,0.1f};   // the accretion disc's tilt (normalised here)
    float diskInner=1.5f,diskOuter=4.0f;   // x radius (diskOuter 0: no disc)
    float diskColor[3]{1.0f,0.45f,0.15f};
    float diskCore[3]{1.0f,0.9f,0.75f};
    float intensity=5.0f;
    float spin=1.5f;               // rad/s at the disc's inner edge (outer parts slower: Kepler-like)
    float rimColor[3]{1.0f,0.7f,0.4f};    // the photon rim round the sphere
    float glowRadius=6.0f;         // x radius, the soft outer halo (0: none)
    float glowColor[3]{0.6f,0.25f,0.9f};
    float glowIntensity=0.6f;
    float soft=1.0f;
    Envelope env{};
};
struct Arc {
    float center[3]{};
    float normal[3]{0.0f,1.0f,0.0f};
    float startDir[3]{1.0f,0.0f,0.0f};   // where angle 0 lies (projected on the plane)
    float radius=3.0f;
    float start=0.0f;
    float sweep=2.4f;              // signed: the blade's direction of travel
    float thickness=0.18f;         // the crescent's widest, fraction of the radius
    float color[3]{0.4f,0.8f,1.0f};
    float core[3]{1.0f,1.0f,1.0f};
    float intensity=6.0f;
    float sweepTime=0.08f;         // s for the edge to travel the sweep (0: whole at once)
    float soft=0.2f;
    Envelope env{0.35f,0.0f,0.25f};
};
// A fixed bright path (a slash along a polyline, a lightning bolt): one capsule a segment.
struct Polyline {
    std::vector<float> points;     // x y z per point (two or more)
    float radius=0.3f;
    float coreWidth=0.35f;
    float color[3]{0.4f,0.8f,1.0f};
    float core[3]{1.0f,1.0f,1.0f};
    float intensity=5.0f;
    bool taper=true;               // thinner towards both ends
    float soft=0.2f;
    Envelope env{0.3f,0.0f,0.2f};
};
// A trail behind something that moves: Push its position each frame; each point fades over `persist` seconds.
struct Ribbon {
    float radius=0.4f;
    float coreWidth=0.3f;
    float color[3]{0.4f,0.8f,1.0f};
    float core[3]{1.0f,1.0f,1.0f};
    float intensity=4.0f;
    float persist=0.25f;           // s a point stays
    float minStep=0.05f;           // m: a push nearer than this to the last point moves it instead of adding one
    float soft=0.2f;
    Envelope env{kForever,0.0f,0.3f};
};
struct GroundCrack {
    float center[3]{};
    float normal[3]{0.0f,1.0f,0.0f};
    float radius=6.0f;
    float thickness=1.5f;          // m either side of the plane: the scene inside the slab gets the cracks
    float cells=5.0f;              // crack cells across the radius
    float crackWidth=0.06f;        // fraction of a cell
    float color[3]{1.0f,0.35f,0.08f};
    float core[3]{1.0f,0.85f,0.5f};
    float intensity=4.0f;
    float glowLife=0.0f;           // s for the glow to cool (the scorch stays); 0: glows its whole life
    float scorch=0.7f;
    std::uint32_t seed=1u;
    Envelope env{6.0f,0.05f,1.5f};
};
// Soot on the scene's own surfaces round a point, strongest there and gone at the radius; on a wall through the
// point, thin cracks lying in it, thinner and fainter outwards (gpufx_soot.inc). No relief.
struct Soot {
    float center[3]{};
    float wall[3]{};               // the wall's unit normal; 0: no cracks
    float radius=2.0f;
    float dark=0.75f;
    std::uint32_t seed=1u;
    Envelope env{90.0f,0.15f,15.0f};
};

using Handle=std::uint32_t;   // 0: none

// ---- what one shape becomes at an age (pure; the tests call these directly) ----
inline void Scaled(const float c[3],float k,float out[4],float w=0.0f) noexcept {
    for(int i=0;i<3;++i)out[i]=c[i]*k;
    out[3]=w;
}
inline ShapePrim Blank(ShapeType t,const float pos[3],float soft,float fade) noexcept {
    ShapePrim s{};
    std::memcpy(s.pos,pos,sizeof(s.pos));
    s.type=static_cast<std::uint32_t>(t);s.soft=soft;s.fade=fade;
    return s;
}
inline float Wrap(float a) noexcept {   // into [-pi, pi)
    if(!std::isfinite(a))return 0.0f;
    a=std::fmod(a+kPi,2.0f*kPi);
    if(a<0.0f)a+=2.0f*kPi;
    return a-kPi;
}

inline void EmitRune(const RuneDisc& d,float age,float fade,std::vector<ShapePrim>& out) {
    const float up[3]{0.0f,1.0f,0.0f};
    float n[3];Normalize(d.normal,n,up);
    float u[3],v[3];PlaneBasis(n,nullptr,u,v);
    ShapePrim s=Blank(ShapeType::rune,d.center,d.soft,fade);
    // The whole disc's turn baked into the axes; the layers' own turns as angles.
    const float c=std::cos(d.rotation),sn=std::sin(d.rotation);
    for(int i=0;i<3;++i){s.u[i]=(u[i]*c+v[i]*sn)*d.radius;s.v[i]=(v[i]*c-u[i]*sn)*d.radius;}
    const float k=d.intensity*fade;
    const float reveal=d.revealTime>0.0f ? std::fmin(1.0f,age/d.revealTime) : 1.0f;
    Scaled(d.color,k,s.color);Scaled(d.core,k,s.core,reveal);
    s.p[0]=d.lineWidth;s.p[1]=Wrap(d.spin*age);s.p[2]=Wrap(-0.6f*d.spin*age);
    s.p[3]=static_cast<float>(d.seed&0xFFFFFFu);
    out.push_back(s);
}

// The flicker factor at `age` (1 - depth .. 1): two hashed values a period apart, blended.
inline float Flicker(std::uint32_t seed,float depth,float hz,float age) noexcept {
    if(!(depth>0.0f) || !(hz>0.0f))return 1.0f;
    const float t=age*hz;
    const float f=std::floor(t);
    const std::uint32_t i=static_cast<std::uint32_t>(static_cast<std::int64_t>(f));
    const float a=Unit(seed,i),b=Unit(seed,i+1u),w=t-f;
    return 1.0f-depth*(a+(b-a)*w);
}

inline void EmitCapsule(const float a[3],const float b[3],float radius,float coreWidth,const float color[3],
                        const float core[3],float k,float farFade,float soft,float fade,std::vector<ShapePrim>& out) {
    ShapePrim s=Blank(ShapeType::beam,a,soft,fade);
    for(int i=0;i<3;++i)s.u[i]=b[i]-a[i];
    Scaled(color,k,s.color);Scaled(core,k,s.core);
    s.p[0]=radius;s.p[1]=coreWidth;s.p[2]=farFade;
    out.push_back(s);
}

inline void EmitBeam(const Beam& d,float age,float fade,std::vector<ShapePrim>& out) {
    const float k=d.intensity*fade*Flicker(d.seed,d.flicker,d.flickerHz,age);
    EmitCapsule(d.from,d.to,d.radius,d.coreWidth,d.color,d.core,k,d.farFade,d.soft,fade,out);
}

inline void EmitGlow(const GlowSphere& d,float,float fade,std::vector<ShapePrim>& out) {
    ShapePrim s=Blank(ShapeType::glow,d.center,d.soft,fade);
    const float k=d.intensity*fade;
    Scaled(d.color,k,s.color);Scaled(d.core,k,s.core);
    s.p[0]=d.radius;s.p[1]=d.hardness;
    out.push_back(s);
}

// A dark core in its draw order (kept: the renderer's sort is stable and these share one centre): the lens (it
// replaces the scene round the hole, so first), the halo (behind the sphere: the hole stays black), the disc's far
// half, the black sphere, the disc's near half (in front of the sphere).
inline void EmitDarkCore(const DarkCore& d,float age,float fade,std::vector<ShapePrim>& out) {
    const float k=d.intensity*fade;
    if(d.lensRadius>1.0f && d.lensStrength>0.0f) {
        ShapePrim s=Blank(ShapeType::darkLens,d.center,d.soft,fade);
        Scaled(d.rimColor,k*0.25f,s.color);
        s.p[0]=d.radius;s.p[1]=d.lensStrength;s.p[2]=d.lensRadius;
        out.push_back(s);
    }
    if(d.glowRadius>0.0f) {
        ShapePrim s=Blank(ShapeType::glow,d.center,d.soft,fade);
        const float g=d.glowIntensity*fade;
        Scaled(d.glowColor,g,s.color);Scaled(d.glowColor,g,s.core);
        s.p[0]=d.radius*d.glowRadius;s.p[1]=0.0f;
        out.push_back(s);
    }
    ShapePrim disk{};
    const bool hasDisk=d.diskOuter>d.diskInner && d.diskInner>0.0f;
    if(hasDisk) {
        const float up[3]{0.0f,1.0f,0.0f};
        float n[3];Normalize(d.diskNormal,n,up);
        float u[3],v[3];PlaneBasis(n,nullptr,u,v);
        disk=Blank(ShapeType::accretion,d.center,d.soft,fade);
        const float r=d.radius*d.diskOuter;
        for(int i=0;i<3;++i){disk.u[i]=u[i]*r;disk.v[i]=v[i]*r;}
        Scaled(d.diskColor,k,disk.color);Scaled(d.diskCore,k,disk.core);
        disk.p[0]=d.diskInner/d.diskOuter;disk.p[1]=Wrap(d.spin*age);disk.p[2]=0.0f;
        out.push_back(disk);
    }
    {
        ShapePrim s=Blank(ShapeType::darkCore,d.center,d.soft,fade);
        Scaled(d.rimColor,k,s.color);
        s.p[0]=d.radius;
        out.push_back(s);
    }
    if(hasDisk){disk.p[2]=1.0f;out.push_back(disk);}
}

// The arc's head: how much of the sweep the edge has travelled (0..1).
inline float ArcHead(const Arc& d,float age) noexcept { return d.sweepTime>0.0f ? std::fmin(1.0f,age/d.sweepTime) : 1.0f; }
inline void EmitArc(const Arc& d,float age,float fade,std::vector<ShapePrim>& out) {
    const float up[3]{0.0f,1.0f,0.0f};
    float n[3];Normalize(d.normal,n,up);
    float u[3],v[3];PlaneBasis(n,d.startDir,u,v);
    ShapePrim s=Blank(ShapeType::arc,d.center,d.soft,fade);
    for(int i=0;i<3;++i){s.u[i]=u[i]*d.radius;s.v[i]=v[i]*d.radius;}
    const float k=d.intensity*fade;
    Scaled(d.color,k,s.color);Scaled(d.core,k,s.core,ArcHead(d,age));
    s.p[0]=d.start;s.p[1]=d.sweep;s.p[2]=d.thickness;
    out.push_back(s);
}

// The taper at point i of n (1 in the middle, 0.35 at the ends).
inline float Taper(int i,int n) noexcept {
    if(n<2)return 1.0f;
    const float t=static_cast<float>(i)/static_cast<float>(n-1);
    return 0.35f+0.65f*std::sin(kPi*t);
}
inline void EmitPolyline(const Polyline& d,float,float fade,std::vector<ShapePrim>& out) {
    const int n=static_cast<int>(d.points.size()/3);
    const float k=d.intensity*fade;
    for(int i=0;i+1<n;++i) {
        const float r=d.taper ? d.radius*0.5f*(Taper(i,n)+Taper(i+1,n)) : d.radius;
        EmitCapsule(&d.points[3*static_cast<std::size_t>(i)],&d.points[3*static_cast<std::size_t>(i+1)],r,d.coreWidth,d.color,d.core,
                    k,0.0f,d.soft,fade,out);
    }
}

struct RibbonPoint { float pos[3]; float age; };
// A ribbon's segments: from each point to the next newer one, brightness and width by the older point's age.
inline void EmitRibbon(const Ribbon& d,const std::vector<RibbonPoint>& pts,float fade,std::vector<ShapePrim>& out) {
    for(std::size_t i=0;i+1<pts.size();++i) {
        const float life=d.persist>0.0f ? 1.0f-pts[i].age/d.persist : 1.0f;
        if(!(life>0.0f))continue;
        const float k=d.intensity*fade*life;
        EmitCapsule(pts[i].pos,pts[i+1].pos,d.radius*(0.4f+0.6f*life),d.coreWidth,d.color,d.core,k,0.0f,d.soft,fade*life,out);
    }
}

// The crack glow's cooling at `age` (1 hot .. 0).
inline float CrackHeat(const GroundCrack& d,float age) noexcept {
    if(!(d.glowLife>0.0f))return 1.0f;
    const float t=1.0f-age/d.glowLife;
    return t<0.0f ? 0.0f : t*t;
}
inline void EmitCrack(const GroundCrack& d,float age,float fade,std::vector<ShapePrim>& out) {
    const float up[3]{0.0f,1.0f,0.0f};
    float n[3];Normalize(d.normal,n,up);
    float u[3],v[3];PlaneBasis(n,nullptr,u,v);
    // The pattern's turn from the seed: two cracks of one size do not line up.
    const float a=Unit(d.seed,7u)*2.0f*kPi,c=std::cos(a),sn=std::sin(a);
    ShapePrim s=Blank(ShapeType::crack,d.center,0.0f,fade);
    for(int i=0;i<3;++i){s.u[i]=(u[i]*c+v[i]*sn)*d.radius;s.v[i]=(v[i]*c-u[i]*sn)*d.radius;}
    const float k=d.intensity*fade*CrackHeat(d,age);
    Scaled(d.color,k,s.color);Scaled(d.core,k,s.core,d.crackWidth);
    s.p[0]=static_cast<float>(d.seed&0xFFFFFFu);s.p[1]=d.cells;s.p[2]=d.scorch;s.p[3]=d.thickness;
    out.push_back(s);
}

// ---- the live shapes ----
class ShapeSet {
public:
    using Desc=std::variant<RuneDisc,Beam,GlowSphere,DarkCore,Arc,Polyline,Ribbon,GroundCrack,ShieldShell,Soot>;

    template<class D> Handle Add(const D& d) {
        Shape s;s.id=NextId();s.desc=d;s.env=d.env;
        if constexpr(std::is_same_v<D,Polyline>) { if(d.points.size()<6)return 0; }
        live_.push_back(std::move(s));
        return live_.back().id;
    }
    // Move a shape to `pos` (its centre; a beam / polyline: by the offset of its first point; a ribbon: a new point).
    bool Move(Handle h,const float pos[3]) {
        Shape* s=Find(h);
        if(!s)return false;
        std::visit([&](auto& d) { MoveDesc(d,*s,pos); },s->desc);
        return true;
    }
    // A beam's two ends.
    bool SetBeam(Handle h,const float from[3],const float to[3]) noexcept {
        Shape* s=Find(h);
        Beam* b=s ? std::get_if<Beam>(&s->desc) : nullptr;
        if(!b)return false;
        std::memcpy(b->from,from,sizeof(b->from));std::memcpy(b->to,to,sizeof(b->to));
        return true;
    }
    // A rune disc's facing (its unit normal; a zero one: unchanged). False: no such disc.
    bool SetNormal(Handle h,const float n[3]) noexcept {
        Shape* s=Find(h);
        RuneDisc* d=s ? std::get_if<RuneDisc>(&s->desc) : nullptr;
        if(!d)return false;
        Normalize(n,d->normal,d->normal);
        return true;
    }
    // Fade out now over its fadeOut (a shorter remaining life is kept).
    bool Release(Handle h) noexcept {
        Shape* s=Find(h);
        if(!s)return false;
        const float end=s->age+s->env.fadeOut;
        if(!(s->env.life<=end)){
            // Keep the envelope continuous: the fade-out starts from where the envelope is now.
            const float now=s->env.At(s->age);
            s->env.life=end;
            s->fadeScale=now;
            s->releasedAt=s->age;
        }
        return true;
    }
    bool Kill(Handle h) noexcept {
        for(std::size_t i=0;i<live_.size();++i)if(live_[i].id==h){live_.erase(live_.begin()+static_cast<std::ptrdiff_t>(i));return true;}
        return false;
    }
    bool Alive(Handle h) const noexcept { for(const Shape& s:live_)if(s.id==h)return true;return false; }
    int Count() const noexcept { return static_cast<int>(live_.size()); }
    void Clear() noexcept { live_.clear(); }
    // The local origin moved: every place a shape holds.
    void MoveOrigin(const float* off) noexcept {
        const auto add=[off](float* p) noexcept { for(int k=0;k<3;++k)p[k]+=off[k]; };
        for(Shape& s:live_) {
            std::visit([&]([[maybe_unused]] auto& d) noexcept {
                using D=std::decay_t<decltype(d)>;
                if constexpr(std::is_same_v<D,Beam>){add(d.from);add(d.to);}
                else if constexpr(std::is_same_v<D,Polyline>){for(std::size_t i=0;i+2<d.points.size();i+=3)add(d.points.data()+i);}
                else if constexpr(!std::is_same_v<D,Ribbon>)add(d.center);
            },s.desc);
            for(RibbonPoint& p:s.points)add(p.pos);
        }
    }

    // One game step: a shape spawned since the last step keeps age 0 (it is drawn once at 0), the rest age by dt;
    // a shape past its life is dropped (a life of 0: drawn exactly once). Ribbon points age and drop past persist.
    void Step(float dt) {
        if(!(dt>=0.0f) || !std::isfinite(dt))dt=0.0f;
        for(Shape& s:live_) {
            if(s.fresh){s.fresh=false;continue;}
            s.age+=dt;
            for(RibbonPoint& p:s.points)p.age+=dt;
            if(const Ribbon* r=std::get_if<Ribbon>(&s.desc)) {
                std::size_t drop=0;
                while(drop<s.points.size() && s.points[drop].age>r->persist)++drop;
                // Keep the newest dropped one as the oldest point so the last segment fades to nothing smoothly.
                if(drop>0)--drop;
                if(drop>0)s.points.erase(s.points.begin(),s.points.begin()+static_cast<std::ptrdiff_t>(drop));
            }
        }
        std::size_t w=0;
        for(std::size_t i=0;i<live_.size();++i) {
            if(live_[i].age>live_[i].env.life)continue;
            if(w!=i)live_[w]=std::move(live_[i]);
            ++w;
        }
        live_.resize(w);
    }
    // This frame's primitives appended to `out`, in the shapes' spawn order.
    void Build(std::vector<ShapePrim>& out) const {
        for(const Shape& s:live_) {
            const float fade=Fade(s);
            if(!(fade>0.0f))continue;
            std::visit([&](const auto& d) { EmitDesc(d,s,fade,out); },s.desc);
        }
    }

private:
    struct Shape {
        Handle id=0;
        Desc desc;
        Envelope env;
        float age=0.0f;
        bool fresh=true;
        float fadeScale=1.0f,releasedAt=-1.0f;   // Release: the envelope then, the fade-out from it
        std::vector<RibbonPoint> points;
    };
    static float Fade(const Shape& s) noexcept {
        if(s.releasedAt>=0.0f) {
            const float out=s.env.fadeOut>0.0f ? 1.0f-(s.age-s.releasedAt)/s.env.fadeOut : 0.0f;
            const float f=s.fadeScale*out;
            return f<0.0f ? 0.0f : f>1.0f ? 1.0f : f;
        }
        return s.env.At(s.age);
    }
    Handle NextId() noexcept { if(++next_==0)next_=1;return next_; }
    Shape* Find(Handle h) noexcept { for(Shape& s:live_)if(s.id==h)return &s;return nullptr; }

    static void Set3(float d[3],const float p[3]) noexcept { std::memcpy(d,p,sizeof(float)*3); }
    static void MoveDesc(RuneDisc& d,Shape&,const float p[3]) noexcept { Set3(d.center,p); }
    static void MoveDesc(GlowSphere& d,Shape&,const float p[3]) noexcept { Set3(d.center,p); }
    static void MoveDesc(ShieldShell& d,Shape&,const float p[3]) noexcept { Set3(d.center,p); }
    static void MoveDesc(DarkCore& d,Shape&,const float p[3]) noexcept { Set3(d.center,p); }
    static void MoveDesc(Arc& d,Shape&,const float p[3]) noexcept { Set3(d.center,p); }
    static void MoveDesc(Soot& d,Shape&,const float p[3]) noexcept { Set3(d.center,p); }
    static void MoveDesc(GroundCrack& d,Shape&,const float p[3]) noexcept { Set3(d.center,p); }
    static void MoveDesc(Beam& d,Shape&,const float p[3]) noexcept {
        for(int i=0;i<3;++i){const float o=p[i]-d.from[i];d.from[i]+=o;d.to[i]+=o;}
    }
    static void MoveDesc(Polyline& d,Shape&,const float p[3]) noexcept {
        if(d.points.size()<3)return;
        const float o[3]{p[0]-d.points[0],p[1]-d.points[1],p[2]-d.points[2]};
        for(std::size_t i=0;i<d.points.size();++i)d.points[i]+=o[i%3];
    }
    static void MoveDesc(Ribbon& d,Shape& s,const float p[3]) {
        if(!s.points.empty()) {
            RibbonPoint& last=s.points.back();
            const float dx=p[0]-last.pos[0],dy=p[1]-last.pos[1],dz=p[2]-last.pos[2];
            if(dx*dx+dy*dy+dz*dz<d.minStep*d.minStep && s.points.size()>1){Set3(last.pos,p);last.age=0.0f;return;}
        }
        RibbonPoint r{};Set3(r.pos,p);r.age=0.0f;
        s.points.push_back(r);
    }
    static void EmitDesc(const RuneDisc& d,const Shape& s,float f,std::vector<ShapePrim>& o) { EmitRune(d,s.age,f,o); }
    static void EmitDesc(const Beam& d,const Shape& s,float f,std::vector<ShapePrim>& o) { EmitBeam(d,s.age,f,o); }
    static void EmitDesc(const GlowSphere& d,const Shape& s,float f,std::vector<ShapePrim>& o) { EmitGlow(d,s.age,f,o); }
    static void EmitDesc(const ShieldShell& d,const Shape&,float f,std::vector<ShapePrim>& out) {
        if(!(d.radius>0.f) || !std::isfinite(d.radius))return;
        ShapePrim shell=Blank(ShapeType::shield,d.center,0.15f,f);
        shell.p[0]=d.radius;
        out.push_back(shell);
    }
    static void EmitDesc(const Soot& d,const Shape&,float f,std::vector<ShapePrim>& out) {
        if(!(d.radius>0.f) || !std::isfinite(d.radius))return;
        ShapePrim s=Blank(ShapeType::soot,d.center,0.0f,f);
        std::memcpy(s.u,d.wall,sizeof s.u);
        s.p[0]=d.radius;s.p[1]=d.dark;s.p[2]=static_cast<float>(d.seed&0xFFFFFFu);
        out.push_back(s);
    }
    static void EmitDesc(const DarkCore& d,const Shape& s,float f,std::vector<ShapePrim>& o) { EmitDarkCore(d,s.age,f,o); }
    static void EmitDesc(const Arc& d,const Shape& s,float f,std::vector<ShapePrim>& o) { EmitArc(d,s.age,f,o); }
    static void EmitDesc(const Polyline& d,const Shape& s,float f,std::vector<ShapePrim>& o) { EmitPolyline(d,s.age,f,o); }
    static void EmitDesc(const Ribbon& d,const Shape& s,float f,std::vector<ShapePrim>& o) { EmitRibbon(d,s.points,f,o); }
    static void EmitDesc(const GroundCrack& d,const Shape& s,float f,std::vector<ShapePrim>& o) { EmitCrack(d,s.age,f,o); }

    std::vector<Shape> live_;
    Handle next_=0;
};

// ---- the game-thread interface (gpufx_shapes.cpp) ----
// Call on the game thread (any thread is safe: a lock guards the set). Each returns the shape's handle (0: not made:
// the GpuFx module off, or out of memory). A shape lives by its Envelope; Move / SetBeam / Release / Kill a live one by
// its handle (false: gone). Nothing here touches the network: call it on every machine from that machine's own events
// (the effect's owner replicates the event, not the picture).
Handle Spawn(const RuneDisc& d) noexcept;
Handle Spawn(const Beam& d) noexcept;
Handle Spawn(const GlowSphere& d) noexcept;
Handle Spawn(const ShieldShell& d) noexcept;
Handle Spawn(const DarkCore& d) noexcept;
Handle Spawn(const Arc& d) noexcept;
Handle Spawn(const Polyline& d) noexcept;
Handle Spawn(const Ribbon& d) noexcept;
Handle Spawn(const GroundCrack& d) noexcept;
Handle Spawn(const Soot& d) noexcept;
bool Move(Handle h,const float pos[3]) noexcept;   // a ribbon: its next point (the thing it follows, each frame)
bool SetBeam(Handle h,const float from[3],const float to[3]) noexcept;
bool SetNormal(Handle h,const float normal[3]) noexcept;   // a rune disc's facing (turned with its owner)
bool Release(Handle h) noexcept;
bool Kill(Handle h) noexcept;
// A fixed gallery of every kind (GpuFxTest's anchor, a debug caller): at `at`, laid out along `right` (horizontal).
void SpawnGallery(const float at[3],const float right[3]) noexcept;

// The glue's own calls (gpufx.cpp): the step and publish (game thread, once a frame), the render thread's copy, the
// mission reset, and whether shapes are made at all (the module's switch).
void Step(float dt) noexcept;
void Take(std::vector<ShapePrim>& out) noexcept;
// Render thread: a view's soot was drawn: the graphics card's time of the last timed one (ms, -1: none yet), and whether the view had
// the ids that say what is the map's (without them it shows nowhere).
void SootDrawn(float ms,bool ids) noexcept;
struct SootSeen { float ms=-1.0f;std::uint32_t views=0,blind=0; };      // the worst time, the views it was drawn in, those without ids
SootSeen TakeSoot() noexcept;                                           // since the last call; one caller
// Whether soot is drawn, from the next Step on; it ages all the same. True again with Clear.
void ShowSoot(bool on) noexcept;
void Clear() noexcept;
void SetEnabled(bool on) noexcept;
int LiveCount() noexcept;

}  // namespace shapes
}  // namespace crew::gpufx
