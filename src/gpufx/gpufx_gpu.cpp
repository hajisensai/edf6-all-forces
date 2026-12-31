#include "../render_transfer11.h"
#include "../render_coverage.h"
#include "../gpu_mark.h"
#include "gpufx_gpu.h"
#if defined(EDF6VehicleCrew_EXPORTS)
#include "../config.h"
#include "../plugin_log.h"
#endif
#include "gpufx_cloud12.h"
#include "../mech_worm.h"
#include "gpufx_compute.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include "../embedded_dxbc.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <new>
#include <vector>

namespace crew::scars {
struct Buffer {
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertices,indices;
    ID3D11Device* owner=nullptr; // the vertex buffer keeps its device alive
};
}

namespace crew::gpufx {
namespace {

using Microsoft::WRL::ComPtr;
constexpr UINT kTargets=D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;

constexpr char kShaders[]=R"hlsl(
// Row-vector matrices exactly as the engine's Commander view block holds them (view+0x20 view, view+0x60 projection).
cbuffer Frame : register(b0) {
    row_major float4x4 View;
    row_major float4x4 Proj;
    float4 SunView;    // xyz: towards the sun, view space
    float4 SunColor;   // rgb; w: exposure (the scene's measured light scale)
    float4 Ambient;    // rgb; w: near-camera fade distance
    float4 Screen;     // width, height, 1/width, 1/height
    float4 Fade;       // the stock particle distance fade: x mul, y add (alpha *= sat(1 - (distance * x + y)));
                       // z: the depth target's UNORM steps (2^24 - 1 for D24; 0: a float depth)
    float4 Haze;       // the aerial perspective (gpufx_world.h): x extinction at y = z (1/m), y 1 / scale height, w the
                       // distance the sky counts as (0: no haze)
    float4 HazeColor;  // rgb: the scattered light's tint
    float4 HeatTime;   // x: seconds (the heat haze's noise), yz: inverse cloud viewport
    float4 ViewPort;   // the bound viewport: x, y, width, height (target pixels; split screen: this view's rectangle)
    float4 Clouds;
    float4 CloudMotion;
    row_major float4x4 RayView;
    float4 RayLens;
    float4 Bounce[8]; // view-space patch/radius and RGB, count in HeatTime.w
};
cbuffer BatchConstants : register(b1) {
    uint Base;
    uint GridX;
    uint GridY;
    uint Frames;
    uint Kind;
    float CornerScale;
    float UInset;
    uint LitSet;
    float4 LitWeights;   // xyz: the normal's, the corner direction's and the camera direction's weights
    float4 EfsFetch[4];  // the efs kinds: the stock quad's fetch (corner xy, uv zw) in strip order
};
// The stock lighting (bound only with lit batches): xgl_system (cb0 of the stock particle shaders) and
// xgl_additional_light_setting (their cb3), the shadow map array and the clustered point lights.
cbuffer StockSystem : register(b2) { float4 Sys[38]; };
cbuffer StockShadow : register(b3) { float4 Sh[25]; };
struct PointLight { float4 posRange; float4 colorFalloff; float4 unused; float4 cone; };   // +56 cone.z, +60 cone.w
struct ClusterMask { uint w[65]; };
Texture2DArray<float4> ShadowMap : register(t3);
StructuredBuffer<PointLight> Points : register(t4);
StructuredBuffer<ClusterMask> MaskX : register(t5);
StructuredBuffer<ClusterMask> MaskY : register(t6);
StructuredBuffer<ClusterMask> MaskZ : register(t7);
struct Particle {
    float3 pos;
    float size;
    float4 color;
    float rot;
    float frame;
    float soft;
    float emissive;
};
StructuredBuffer<Particle> Particles : register(t0);
Texture2D<float4> Tex : register(t1);
// The stock kinds' further textures of one draw (Batch::more): an instance's slot 1..7 samples TexMore[slot - 1].
Texture2D<float4> TexMore[7] : register(t8);
Texture2D<float> Depth : register(t2);
SamplerState Linear : register(s0);
SamplerState Wrap : register(s1);     // the stock sampler (linear, wrap: the PS s0 of the first stock efs and particle draws)

struct V {
    float4 pos : SV_Position;
    float4 color : COLOR0;
    float4 uv : TEXCOORD0;
    float3 misc : TEXCOORD1;    // frame blend, distance from the camera plane, soft range
    float3 basis : TEXCOORD2;   // cos and sin of the rotation, emissive
    float4 vpos : TEXCOORD3;    // the corner's view-space position; w: the centre's distance from the camera
    float3 nrm : TEXCOORD4;     // the lit kinds: the stock VS's world normal
    float3 vlight : TEXCOORD5;  // the set 0xC08: its light, per vertex like its VS (0x19848A0)
    nointerpolation uint slot : TEXCOORD6;   // the stock kinds: which of the draw's textures (0 Tex, 1..7 TexMore)
};

float3 UnpackNormal(uint u) {
    return float3(u & 1023u, (u >> 10) & 1023u, (u >> 20) & 1023u) / 1023.0 * 2.0 - 1.0;
}

// A tile's uv: row-major from the top left, u trimmed by UInset on both sides (the stock VS's frc(u) + 0.0005).
float2 FrameUV(uint f, float2 uv) {
    float2 cell = float2(f % GridX, f / GridX);
    float2 lo = cell / float2(GridX, GridY) + float2(UInset, 0.0);
    float2 hi = (cell + 1.0) / float2(GridX, GridY) - float2(UInset, 0.0);
    return lerp(lo, hi, uv);
}

// The stock lit PS's light (0x196BA60): `v` the view-space position, `n` the world normal, `px` the target pixel.
float ShadowAt(float3 v) {
    float z = abs(v.z);
    if (!(Sh[17].x >= z)) return 1.0;
    uint k = z < Sh[8].x ? 0u : 9u;
    float slice = z < Sh[8].x ? 0.0 : 1.0;
    float4 p = float4(v, 1.0);
    float4 q = float4(dot(p, Sh[k + 0]), dot(p, Sh[k + 1]), 0.0, 1.0);
    float d = dot(p, Sh[k + 2]);
    q.z = d + Sh[k + 8].y;
    float2 s = float2(dot(q, Sh[k + 4]), dot(q, Sh[k + 5]));
    float ref = dot(q, Sh[k + 6]);
    float range = dot(float4(q.xy, d - Sh[k + 8].z, 1.0), Sh[k + 6]) - ref;
    uint w, h, layers;
    ShadowMap.GetDimensions(w, h, layers);
    float2 t = (s * float2(0.5, -0.5) + 0.5) * float2(w, h);
    float2 f = frac(t);
    int2 i = int2(t);
    float4 m = float4(ShadowMap.Load(int4(i, slice, 0)).x, ShadowMap.Load(int4(i + int2(1, 0), slice, 0)).x,
                      ShadowMap.Load(int4(i + int2(0, 1), slice, 0)).x, ShadowMap.Load(int4(i + int2(1, 1), slice, 0)).x);
    m = saturate((m - ref) / range + 1.0);
    float2 row = lerp(m.xz, m.yw, f.x);
    float lit = lerp(row.x, row.y, f.y);
    // Four extra PCF taps at dynamic cascade edges.
    if (lit>.001 && lit<.999 && w>8 && h>8 && abs(range)>1e-8) {
        int radius=1+int(2.0*(1.0-lit));
        float sum=0;
        [unroll] for(int tap=0;tap<4;tap++) {
            int2 delta=int2((tap&1)!=0 ? radius : -radius,(tap&2)!=0 ? radius : -radius);
            int2 texel=clamp(i+delta,int2(0,0),int2(w,h)-1);
            sum+=saturate((ShadowMap.Load(int4(texel,slice,0)).x-ref)/range+1.0);
        }
        lit=lerp(lit,sum*.25,.5);
    }
    float away = saturate((z - Sh[18].x) * Sh[18].y);
    return lit + away * (1.0 - lit);
}
float3 PointLights(float3 v, float3 n, float2 px) {
    float3 l = 0.0;
    float4 v1 = float4(v, 1.0);
    float3 w = float3(dot(v1, Sys[4]), dot(v1, Sys[5]), dot(v1, Sys[6]));
    float4 w1 = float4(w, 1.0);
    float2 screen = float2(asuint(Sys[20].x), asuint(Sys[20].y));
    uint2 cxy = (uint2)(px / screen * 128.0);
    uint cz = (uint)(dot(w1, Sh[23]) / dot(w1, Sh[24]) * 128.0);
    if ((MaskX[cxy.x].w[64] & MaskY[cxy.y].w[64] & MaskZ[cz].w[64]) == 0u) return l;
    uint words = (asuint(Sh[19].y) + 31u) >> 5;
    [loop] for (uint k = 0u; k < words; ++k) {
        uint bits = MaskX[cxy.x].w[k] & MaskY[cxy.y].w[k] & MaskZ[cz].w[k];
        [loop] while (bits != 0u) {
            uint b = firstbitlow(bits);
            bits &= ~(1u << b);
            // The stock's order: the position and range first, the rest only for a light in range (a light out of
            // range costs one 16 byte read, not the whole 64).
            const uint at = k * 32u + b;
            const float4 pr = Points[at].posRange;
            float3 d = w - pr.xyz;
            float dist = length(d);
            [branch] if (dist < pr.w) {
                const float cz = Points[at].cone.z;
                float t = cz - dot(d / dist, n) * (1.0 - cz);
                [branch] if (t > 0.0) {
                    const float4 cf = Points[at].colorFalloff;
                    l += pow(max(1.0 - dist * cf.w, 0.0), Points[at].cone.w) * saturate(t) * cf.rgb;
                }
            }
        }
    }
    return l;
}
float3 StockLight(float3 v, float3 n, float2 px) {
    float3 l = ShadowAt(v) * saturate(-dot(n, Sys[21].xyz)) * Sys[22].rgb;
    l += saturate(-dot(n, Sys[24].xyz)) * Sys[25].rgb;
    l += saturate(-dot(n, Sys[27].xyz)) * Sys[28].rgb;
    l += saturate(-dot(n, Sys[30].xyz)) * Sys[31].rgb;
    l += Sys[33].rgb;
    return l + PointLights(v, n, px);
}

// The efs renderer's Texture<quad> (its VS 0x2130, docs/re/gpufx-re.md "efs"): a quad is a pair of instances
// (gpufx_efs.h EfsQuad), its corner from the stock fetch, moved along the view ray by zbias (no nearer than `near`),
// the stock fog, alpha and glow terms from its distance; in the stock system constants' own view and projection.
V EfsVs(uint vid, uint iid) {
    Particle a = Particles[Base + 2u * iid];
    Particle b = Particles[Base + 2u * iid + 1u];
    float4 f = EfsFetch[vid & 3u];
    float3 w = a.pos + f.x * float3(a.rot, a.frame, a.soft) + f.y * b.pos;
    float4 w4 = float4(w, 1.0);
    float3 v = float3(dot(w4, Sys[0]), dot(w4, Sys[1]), dot(w4, Sys[2]));
    float d = length(v);
    float nd = max(d + a.size, a.emissive);
    float4 pv = float4(v * (rsqrt(dot(v, v)) * nd), 1.0);
    V o = (V)0;
    o.pos = float4(dot(pv, Sys[8]), dot(pv, Sys[9]), dot(pv, Sys[10]), dot(pv, Sys[11]));
    float3 wc = w - float3(Sys[4].w, Sys[5].w, Sys[6].w);
    float dist = length(wc + normalize(wc) * (d - nd));
    o.misc = float3(dist * Sys[34].x + Sys[34].y, 1.0 - (dist * Sys[35].z + Sys[35].w), dist * Sys[34].w + Sys[35].x);
    o.color = a.color;
    o.uv = float4(f.zw * b.color.zw + b.color.xy, 0.0, 0.0);
    o.vpos = float4(pv.xyz, b.size);
    return o;
}

V Vs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    if (Kind >= 5u && Kind <= 10u) return EfsVs(vid, iid);
    Particle p = Particles[Base + iid];
    float2 c = float2((vid & 1) ? 1.0 : -1.0, (vid & 2) ? -1.0 : 1.0);
    float s, co;
    sincos(p.rot, s, co);
    float2 r = float2(c.x * co - c.y * s, c.x * s + c.y * co) * (p.size * CornerScale);
    bool cloud = Kind == 0u && p.emissive < 0.0;
    // Project a flattened sphere. The short axis follows gravity through camera roll
    // and vanishes smoothly looking straight up (no unstable normalized up vector).
    float2 up = View._21_22;
    float aspect = clamp(63.0 / max(p.size,1.0),0.22,0.72);
    if (cloud) r = (c - up * ((1.0-aspect) * dot(c, up))) * p.size;
    float4 vp = mul(float4(p.pos, 1.0), View);
    float centre = length(vp.xyz);
    if (Kind == 11u && centre > 1e-3) vp.xyz *= (centre - min(0.5 * p.size, 0.5 * centre)) / centre;
    vp.xy += r;
    V o;
    o.pos = mul(vp, Proj);
    o.color = p.color;
    // Ours: a puff fades only once the camera is inside it (its centre nearer than half its size, to nothing at the
    // centre): the camera inside a dust cloud sees through it, not a wall, while a puff a size away stays whole (a
    // fade from one size out thinned every near blast). The stock kinds keep their own distance fade.
    if (Kind == 0u) o.color.a *= saturate(centre / max(0.5 * p.size, 0.5));
    float2 uv = c * float2(0.5, -0.5) + 0.5;
    float last = (float)(max(Frames, 1u) - 1u);
    float fr = clamp(p.frame, 0.0, last);
    uint f0 = (uint)fr;
    uint f1 = min(f0 + 1u, (uint)last);
    o.uv = float4(FrameUV(f0, uv), FrameUV(f1, uv));
    // The stock kinds carry their texture slot in `soft` (gpufx.cpp AppendBatch); their soft range is half the size.
    const bool stock = Kind >= 1u && Kind <= 4u;
    o.misc = float3(fr - (float)f0, abs(vp.z), stock ? clamp(p.size * 0.5, 0.05, 3.0) : p.soft);
    o.slot = stock ? (uint)p.soft : 0u;
    o.basis = float3(co, s, p.emissive);
    o.vpos = float4(vp.xyz, centre);
    o.nrm = float3(0.0, 1.0, 0.0);
    o.vlight = 0.0;
    if (Kind == 0u && p.emissive > 1.5) o.uv = float4(c, 0.0, 0.0);
    if (cloud) {
        o.uv = float4(c, aspect, 0.0);
        // Local coordinates in world axes keep detail stable through camera roll.
        o.nrm = mul((float3x3)View, float3(c, 0.0));
    }
    if (Kind >= 3u && Kind <= 4u) {
        // The stock lit VS (0x196F5C0): normalize(normal * w.x + the corner's world direction * w.y + w.z times the
        // direction from the view-space corner to the camera's world position: the stock mixes the two spaces).
        float3 n = LitSet == 1u ? UnpackNormal(asuint(p.emissive)) : float3(0.0, 1.0, 0.0);
        float3 side = float3(dot(r, View._11_12), dot(r, View._21_22), dot(r, View._31_32));
        float3 cam = float3(Sys[4].w, Sys[5].w, Sys[6].w);
        float3 sum = n * LitWeights.x + side * LitWeights.y + normalize(cam - vp.xyz) * LitWeights.z;
        o.nrm = dot(sum, sum) > 1e-12 ? normalize(sum) : float3(0.0, 1.0, 0.0);
        // The set 0xC08 lights in its VS: shadow, lights and clustered point lights at the corner, interpolated
        // across the card (a per-pixel shadow would cut sharp edges into the card that the stock never shows).
        if (LitSet == 2u && o.pos.w > 1e-4) {
            float2 ndc = o.pos.xy / o.pos.w;
            float2 screen = float2(asuint(Sys[20].x), asuint(Sys[20].y));
            float2 px = clamp((ndc * float2(0.5, -0.5) + 0.5) * screen, 0.0, screen - 1.0);
            o.vlight = StockLight(vp.xyz, o.nrm, px);
        }
    }
    return o;
}

// The distance from the camera plane of the scene at this pixel (SV_Position is in target pixels; the depth copy is the
// whole target, so a split-screen viewport reads its own rectangle), from the hardware depth under this view's own
// projection (d = (z*P22 + P32) / (z*P23 + P33) solved for z; standard and reversed depth alike).
float SceneDistance(float2 px) {
    float d = Depth.Load(int3(int2(px), 0));
    float den = d * Proj._34 - Proj._33;
    return abs((Proj._43 - d * Proj._44) / den);
}

struct BurnVertex {
    float4 clip : SV_Position;
    float3 ground : TEXCOORD0;
    float cameraZ : TEXCOORD1;
    nointerpolation uint sampled : TEXCOORD2;
};
)hlsl"
R"hlsl(
cbuffer WormObject : register(b5) { row_major float4x4 WormTransform; };
struct WormVertex { float4 clip:SV_Position; float3 n:NORMAL; float3 eye:TEXCOORD0; nointerpolation uint mat:TEXCOORD1; };
WormVertex WormVs(float3 v:POSITION,float3 n:NORMAL,float mat:COLOR){
    WormVertex o;
    o.eye=mul(float4(mul(float4(v,1),WormTransform).xyz,1),View).xyz;
    o.clip=mul(float4(o.eye,1),Proj);
    o.n=mul(float4(mul(float4(n,0),WormTransform).xyz,0),View).xyz;
    o.mat=WormTransform[3].w>1.5?7u:uint(mat);
    return o;
}
float4 WormPs(WormVertex i):SV_Target0 {
    float3 n=normalize(i.n),v=-normalize(i.eye);
    float3 albedo=i.mat==0?float3(.55,.59,.66):i.mat==1?float3(.048,.052,.068):
      i.mat==2?float3(.84,.41,.09):i.mat==3?float3(.48,.51,.55):i.mat==4?float3(.34,.15,.045):float3(.018,.019,.027);
    float spec=pow(saturate(dot(n,normalize(SunView.xyz+v))),44.0);
    float rim=pow(1.0-saturate(dot(n,v)),3.0);
    float3 c=albedo*(.16+Ambient.rgb+SunColor.rgb*(.18+.72*saturate(dot(n,SunView.xyz))))+SunColor.rgb*spec*.65+rim*.14;
    if(i.mat>=6)c=i.mat==7?float3(10,1.2,.1):float3(5,.065,.02);
    return float4(c*max(.33,SunColor.w),1);
}
)hlsl"
R"hlsl(
BurnVertex BurnVs(float4 v : POSITION) {
    BurnVertex o;
    float4 eye=mul(float4(v.xyz,1.0),View);
    o.clip=mul(eye,Proj);
    o.cameraZ=eye.z;
    o.sampled=v.w>=20000 ? (v.w>=20002 ? 3u : 2u) : asuint(v.w)>>31;
    o.ground=float3(v.xz,abs(v.w));
    return o;
}
float BurnHash(float2 p) {
    uint h=asuint((int)p.x)*73856093u ^ asuint((int)p.y)*19349663u;
    h^=h>>16;h*=0x7FEB352Du;h^=h>>15;
    return (float)(h>>8)*(1.0/16777216.0);
}
float BurnNoise(float2 p) {
    float2 f=frac(p);f=f*f*(3.0-2.0*f);
    float2 i=floor(p);
    return lerp(lerp(BurnHash(i),BurnHash(i+float2(1,0)),f.x),
                lerp(BurnHash(i+float2(0,1)),BurnHash(i+1.0),f.x),f.y);
}
float4 BurnPs(BurnVertex i) : SV_Target0 {
    // Require the same surface in the opaque depth buffer. This covers both depth conventions and an
    // occluding vehicle, bridge or soldier wins the test. Four D24 steps accommodate transform rounding.
    float scene=Depth.Load(int3(int2(i.clip.xy),0));
    if(i.sampled>=2u) {
        if(abs(i.cameraZ)>SceneDistance(i.clip.xy)+.01)discard;
        float grain=BurnNoise(i.ground.xy*13.0);
        float flecks=BurnNoise(i.ground.xy*42.0);
        float3 tint=i.sampled==3 ? float3(.34,.32,.29) : float3(.17,.089,.042);
        float light=frac(i.ground.z)*(.53+.49*grain+.48*flecks);
        return float4(tint*light*max(.2,SunColor.w),1.0);
    }
    if(i.sampled!=0u) {
        // Sampled static collision and visible geometry can differ slightly (grass, rounded model vertices).
        // Project only in a narrow band round the sampled surface; keep foreground vehicles and empty sky clean.
        if(abs(SceneDistance(i.clip.xy)-abs(i.cameraZ))>0.20)discard;
    } else if(abs(scene-i.clip.z)>max(2.4e-7,abs(i.clip.z)*4.8e-7))discard;
    float coarse=BurnNoise(i.ground.xy*0.8);
    float fine=lerp(BurnNoise(i.ground.xy*6.0),0.5,saturate(length(fwidth(i.ground.xy))*6.0));
    float coverage=saturate(i.ground.z*3.2)*(0.35+0.25*coarse+0.18*fine);
    return float4(0.014*coverage,0.008*coverage,0.004*coverage,coverage);
}

// The efs PS 0x1D0: texel times colour, its glow floor (Sys[37]) and fog (Sys[36]) from the VS's terms; drawn
// premultiplied (the stock SRC_ALPHA blends). Its depth test (LESS / LESS_EQUAL against the scene depth, no write)
// against the depth copy.
float4 EfsPs(V i) {
    float4 t = Tex.Sample(Wrap, i.uv.xy) * i.color;
    if (i.vpos.w > 0.5) {
        float scene = Depth.Load(int3(int2(i.pos.xy), 0));
        // The hardware test compares the fragment's depth converted to the target's format (round to nearest).
        float z = Fade.z > 0.0 ? round(i.pos.z * Fade.z) / Fade.z : i.pos.z;
        if (i.vpos.w > 1.5 ? !(z <= scene) : !(z < scene)) discard;
    }
    float3 fz = saturate(i.misc);
    float a = fz.y * saturate(t.a);
    if (!(a > 0.0)) discard;
    float fogTerm = fz.x > 1e-6 ? exp2(log2(fz.x) * Sys[34].z) : (Sys[34].z > 0.0 ? 0.0 : 1.0);
    float glowTerm = fz.z > 1e-6 ? exp2(log2(fz.z) * Sys[35].y) : (Sys[35].y > 0.0 ? 0.0 : 1.0);
    float fog = fogTerm * Sys[36].w;
    float3 rgb = max(glowTerm * Sys[37].w * Sys[37].rgb, t.rgb);
    rgb += fog * (Sys[36].rgb - rgb);
    return float4(rgb * a, a);
}

)hlsl"
// (split: one string literal is limited to 16 KB by MSVC; adjacent literals join)
R"hlsl(
// One of the draw's textures. The slot is one instance's (flat), so a quad's pixels agree but for its edges: the
// gradients are taken outside the branch.
float4 SlotClamp(uint slot, float2 uv, float2 dx, float2 dy) {
    float4 t;
    [branch] switch (slot) {
    case 1u: t = TexMore[0].SampleGrad(Linear, uv, dx, dy); break;
    case 2u: t = TexMore[1].SampleGrad(Linear, uv, dx, dy); break;
    case 3u: t = TexMore[2].SampleGrad(Linear, uv, dx, dy); break;
    case 4u: t = TexMore[3].SampleGrad(Linear, uv, dx, dy); break;
    case 5u: t = TexMore[4].SampleGrad(Linear, uv, dx, dy); break;
    case 6u: t = TexMore[5].SampleGrad(Linear, uv, dx, dy); break;
    case 7u: t = TexMore[6].SampleGrad(Linear, uv, dx, dy); break;
    default: t = Tex.SampleGrad(Linear, uv, dx, dy); break;
    }
    return t;
}
float4 SlotWrap(uint slot, float2 uv, float2 dx, float2 dy) {
    float4 t;
    [branch] switch (slot) {
    case 1u: t = TexMore[0].SampleGrad(Wrap, uv, dx, dy); break;
    case 2u: t = TexMore[1].SampleGrad(Wrap, uv, dx, dy); break;
    case 3u: t = TexMore[2].SampleGrad(Wrap, uv, dx, dy); break;
    case 4u: t = TexMore[3].SampleGrad(Wrap, uv, dx, dy); break;
    case 5u: t = TexMore[4].SampleGrad(Wrap, uv, dx, dy); break;
    case 6u: t = TexMore[5].SampleGrad(Wrap, uv, dx, dy); break;
    case 7u: t = TexMore[6].SampleGrad(Wrap, uv, dx, dy); break;
    default: t = Tex.SampleGrad(Wrap, uv, dx, dy); break;
    }
    return t;
}
// Ours (kind 0) clamps its own flipbook; the stock kinds sample as the stock does (linear, wrap).
float4 SampleSlot(uint slot, float2 uv, bool clampUv) {
    float2 dx = ddx(uv), dy = ddy(uv);
    return clampUv ? SlotClamp(slot, uv, dx, dy) : SlotWrap(slot, uv, dx, dy);
}

// One pixel shader per group of kinds (the group a literal: each entry point compiles only its own path, so the
// stock cards do not pay the registers of our lit smoke or of the stock lit path): 0 ours, 1 the stock unlit kinds,
// 2 the stock lit set 0xC08, 3 the efs kinds, 4 the stock lit set 0xA40 (its own entry: the set 0xC08's clip is a
// discard, and a pixel shader with a discard in it is a late depth test on the hardware, so every card pixel behind
// the scene would run the 0xA40's shadow and point light loop: the stock 0xA40 PS 0x196BA60 has none).
float4 PsGroup(V i, const uint group) {
    if (group == 3u) return EfsPs(i);
    // A flipbook blends two frames; a one-frame texture (the stock cards, almost all) samples once (Frames is uniform).
    float4 t = SampleSlot(i.slot, i.uv.xy, group == 0u);
    [branch] if (Frames > 1u) t = lerp(t, SampleSlot(i.slot, i.uv.zw, group == 0u), i.misc.x);
    float fade = saturate((SceneDistance(i.pos.xy) - i.misc.y) / max(i.misc.z, 0.001));
    if (group == 0u) {
        fade *= saturate((i.misc.y - 0.3) / max(Ambient.w, 0.001));   // ours only: no card cuts the near plane
        float a = t.a * i.color.a * fade;
        // Nothing to add (a = 0: this blend keeps the target as it is, alpha not written): skip the lighting.
        if (!(a > 0.0)) discard;
        float thick = t.b;
        float2 n2 = t.rg * 2.0 - 1.0;
        float2 nr = float2(n2.x * i.basis.x - n2.y * i.basis.y, n2.x * i.basis.y + n2.y * i.basis.x);
        float3 n = float3(nr, sqrt(saturate(1.0 - dot(nr, nr))));
        // The sun: the view's own light block, or (LitSet 1: this view's stock lighting captured) the stock lit
        // particles' sun, ambient, cascade shadow and point lights, in the scene's own units (no exposure guess).
        float3 sunTo = SunView.xyz, sunRgb = SunColor.rgb * SunColor.w, amb = Ambient.rgb * SunColor.w, extra = 0.0;
        float sunShadow = 1.0;
        if (LitSet == 1u) {
            // view -> world rotation (Sys[4..6].xyz), the stock light's travel direction Sys[21] back into view space
            float3x3 vw = float3x3(Sys[4].xyz, Sys[5].xyz, Sys[6].xyz);
            sunTo = -mul(Sys[21].xyz, vw);
            sunRgb = Sys[22].rgb;
            amb = Sys[33].rgb;
            sunShadow = ShadowAt(i.vpos.xyz);
            extra = PointLights(i.vpos.xyz, mul(vw, n), i.pos.xy);
        }
        float wrap = saturate((dot(n, sunTo) + 0.6) / 1.6);
        // Absorption: sunlight reaching a texel crosses the puff's own thickness on the side turned away from the sun
        // (a dark core and underside: Beer-Lambert over the thickness, the core darker than the rim), the ambient
        // sky less so (it comes from everywhere: the core sees less of it).
        float shadow = exp(-thick * (1.0 - wrap) * 3.2) * (1.0 - 0.35 * thick);
        // Edge transmission: thin edges seen towards the sun glow (Henyey-Greenstein forward scattering, g = 0.55).
        float cosT = dot(normalize(i.vpos.xyz), sunTo);
        float hg = 0.6975 / pow(max(1.3025 - 1.1 * cosT, 1e-3), 1.5);
        float trans = hg * (1.0 - thick) * 0.22;
        float3 light = amb * (1.0 - 0.55 * thick) + sunRgb * sunShadow * (wrap * shadow + trans) + extra * (1.0 - 0.5 * thick);
        // Integrate single scattering along the visible puff column.
        if (HeatTime.w>0 && i.basis.z<.5) {
            float3 eyeRay=normalize(i.vpos.xyz);
            float span=clamp(i.misc.z,.25,5.0);
            float absorb=exp(-thick*.85);
            [loop] for(uint j=0;j<uint(HeatTime.w);j++) {
                float4 emitter=Bounce[2*j];
                float3 delta=emitter.xyz-i.vpos.xyz;
                if(dot(delta,delta)>(emitter.w+span)*(emitter.w+span))continue;
                float transmission=1,scatter=0;
                [unroll] for(int layer=0;layer<3;layer++) {
                    float3 q=(delta+eyeRay*((1-layer)*span))/emitter.w;
                    float fall=saturate(1-dot(q,q));
                    scatter+=transmission*(1-absorb)*fall*fall;
                    transmission*=absorb;
                }
                light+=Bounce[2*j+1].rgb*scatter*2.2;
            }
        }
        float3 rgb = i.color.rgb * light;
        return float4(rgb * a, a * (1.0 - i.basis.z));
    }
    // The stock forward PS (0x19670A0): rgb = texel * colour (no saturate: HDR), a = sat(texel.a * colour.a) times
    // sat(the VS's distance fade); ours adds the soft depth fade.
    float a = saturate(t.a * i.color.a) * saturate(1.0 - (i.vpos.w * Fade.x + Fade.y)) * fade;
    if (group == 2u || group == 4u) {
        // The set 0xC08 lit per vertex; the set 0xA40 per pixel.
        float3 light = i.vlight;
        if (group == 2u) {
            if (t.a * i.color.a < 0.001) discard;   // the set 0xC08's clip
        } else {
            // Lit only where the pixel adds anything (alpha: a > 0; additive: a non-zero texel colour, not faded out):
            // elsewhere the output is zero whatever the light, so skipping the shadow and point lights changes nothing.
            const bool adds = Kind == 3u ? a > 0.0 : fade > 0.0 && any(t.rgb * i.color.rgb != 0.0);
            light = 0.0;
            [branch] if (adds) light = StockLight(i.vpos.xyz, normalize(i.nrm), i.pos.xy);
        }
        float3 rgb = t.rgb * i.color.rgb * light;
        return Kind == 3u ? float4(rgb * a, a) : float4(rgb * fade, a);
    }
    if (Kind == 11u) {
        // The halo: its own falloff, no texel; only colour is added (alpha 0 under ONE/ONE: the target's kept).
        float2 q = i.uv.xy * 2.0 - 1.0;
        float g = saturate(1.0 - dot(q, q));
        return float4(i.color.rgb * (g * g * saturate(i.color.a) * fade), 0.0);
    }
    if (Kind == 1u) return float4(t.rgb * i.color.rgb * a, a);
    return float4(t.rgb * i.color.rgb * fade, a);
}
// The aerial perspective (gpufx_world.h's preset, ViewParams::haze): one full-screen triangle over the scene before
// any particle, the air between the camera and the scene's depth (the sky's at Haze.w) in an exponential height fog:
// the optical depth k * L * e^(-(y0 - Y)/H) * (1 - e^(-dy/H)) / (dy/H) along the ray from the eye's height y0 rising dy.
float3 HazeLight(float3 dir) {
    float cosT = dot(dir, SunView.xyz);
    float hg = 0.0796 * (1.0 - 0.36) / pow(max(1.36 - 1.2 * cosT, 1e-3), 1.5);   // Henyey-Greenstein, g = 0.6
    return HazeColor.rgb * (Ambient.rgb + SunColor.rgb * (0.25 + hg * 2.5)) * SunColor.w;
}
float HazeAlpha(float3 vp) {
    // view -> world: the view's rotation rows (row vectors: world = view * transpose(R)); y of the eye and of the point
    float3 r1 = float3(View._21, View._22, View._23);
    float3 t = float3(View._41, View._42, View._43);
    float eyeY = -dot(t, r1);
    float dy = dot(vp, r1);
    float len = length(vp);
    float x = dy * Haze.y;
    float shape = abs(x) > 1e-3 ? (1.0 - exp(-x)) / x : 1.0 - 0.5 * x;
    float tau = Haze.x * len * exp(-(eyeY - Haze.z) * Haze.y) * shape;
    return 1.0 - exp(-max(tau, 0.0));
}
float CloudSlice(float index, float2 f) {
    float4 h = frac((index + float4(0,1,113,114))*0.1031);
    h *= h + 33.33;
    h = frac(h*(h+h));
    return lerp(lerp(h.x,h.y,f.x),lerp(h.z,h.w,f.x),f.y) - 0.5;
}
float CloudNoise(float3 q) {
    float3 cell = floor(q), f = frac(q);
    f = f*f*(3.0-2.0*f);
    float index = dot(cell,float3(1,113,47));
    return lerp(CloudSlice(index,f.xy),CloudSlice(index+47.0,f.xy),f.z);
}
float4 CloudLight(V i) {
    float2 p = i.uv.xy;
    float r2 = dot(p,p);
    if (r2 >= 1.0) discard;
    float y = i.nrm.y;
    float3 q = i.nrm * float3(4.2,2.4,4.2) + float3(i.basis.xy * 37.0,0.0);
    float detail = CloudNoise(q) + 0.5*CloudNoise(q*2.13) +
                   0.25*CloudNoise(q*4.41) + 0.125*CloudNoise(q*9.17);
    // Smooth condensation floor, eroded crowns. Fade the outer contour even at noise maxima.
    float floorFade = smoothstep(-0.82,-0.38,y + 0.09*detail);
    float density = smoothstep(0.0,0.66,0.76-r2 + 0.43*detail) * floorFade
                    * (1.0-smoothstep(0.76,1.0,r2));
    float fade = saturate((SceneDistance(i.pos.xy)-i.misc.y)/max(i.misc.z,0.001))
                 * saturate((i.misc.y-0.3)/max(Ambient.w,0.001));
    float a = i.color.a * fade * (1.0-exp(-2.2*density));
    if (a <= 0.0) discard;
    float3 sun = SunView.xyz, direct = SunColor.rgb*SunColor.w, sky = Ambient.rgb*SunColor.w;
    if (LitSet == 1u) {
        sun = -mul(Sys[21].xyz,float3x3(Sys[4].xyz,Sys[5].xyz,Sys[6].xyz));
        direct = Sys[22].rgb;
        sky = Sys[33].rgb;
    }
    // Broad diffuse fill from multiple scattering, with transmission on sunward edges.
    float3 ray = normalize(i.vpos.xyz);
    float elevation = dot(ray, View._21_22_23);
    float lit = saturate(0.26 + 0.56*i.uv.z + 0.38*y - 0.28*elevation + 0.23*dot(p,sun.xy) + 0.27*detail);
    float rim = pow(saturate(dot(ray,sun)),8.0)*(1.0-density);
    float3 light = sky*float3(0.94,0.98,1.06) + direct*(0.26 + 0.57*lit + 0.35*rim);
    if (LitSet == 1u) {
        // Dynamic point lights (explosions, thermobarics, beams) illuminate the cloud base from below.
        light += PointLights(i.vpos.xyz, float3(0.0, -1.0, 0.0), i.pos.xy) * 0.7;
    }
    return float4(i.color.rgb*light*a,a);
}
// Moth scales are non-additive, narrow at the stalk and scalloped at the tip.
// Several tiny vanes per rotating card keep the shower legible at a distance.
float4 PollenLight(V i) {
    float2 p = i.uv.xy;
    float fade = saturate((SceneDistance(i.pos.xy)-i.misc.y)/max(i.misc.z,.001));
    float a, light;
    if (i.basis.z < 2.5) {
        float turn = abs(i.basis.y);
        float width = (.14+.27*turn)*(.79+.28*p.y);
        float2 q = float2(p.x/width,p.y*1.13);
        float rib = cos(q.x*14.0);
        float edge = max(abs(q.x),abs(q.y)+.18*q.x*q.x+.052*rib);
        a = (1.0-smoothstep(.70,1.0,edge))*(.6+.4*turn);
        light = .59+.22*rib+.85*pow(abs(i.basis.x),8);
    } else {
        float3 q = float3(p*3.8,i.basis.x*4+i.basis.y);
        float turbulence = CloudNoise(q)+.48*CloudNoise(2.3*q)+.26*CloudNoise(5.1*q);
        a = .52*pow(saturate(1.0-dot(p,p)),1.8)*saturate(.55+.82*turbulence);
        light = .71+.23*turbulence;
    }
    a *= fade*i.color.a;
    return float4(i.color.rgb*light*a,a);
}
float4 PsOurs(V i) : SV_Target0 {
    float4 c;
    [branch] if (i.basis.z > 1.5) c = PollenLight(i);
    else if (i.basis.z < 0.0) c = CloudLight(i);
    else c = PsGroup(i, 0u);
    // Our smoke and the world's clouds behind the same air as the scene (PsHaze): a far bank fades into the haze.
    [branch] if (Haze.w > 0.0) {
        float h = HazeAlpha(i.vpos.xyz);
        c.rgb = c.rgb * (1.0 - h) + HazeLight(normalize(i.vpos.xyz)) * (h * c.a);
    }
    return c;
}

float4 HazeVs(uint id : SV_VertexID) : SV_Position {
    float2 c = float2((id << 1) & 2u, id & 2u);
    return float4(c * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
)hlsl"
R"hlsl(// Match gpufx_world.h's xz field. Height and erosion live in world space so
// ground, cockpit and tactical views cross the same banks from either side.
float CloudHash(int2 cell, uint salt) {
    uint h = uint(cell.x)*0x8DA6B343u ^ uint(cell.y)*0xD8163841u ^ salt*0xCB1AB31Fu;
    h ^= h>>16; h *= 0x7FEB352Du; h ^= h>>15; h *= 0x846CA68Bu; h ^= h>>16;
    return float(h>>8) / 16777216.0;
}
float CloudNoise(float2 p, uint salt) {
    int2 i = int2(floor(p));
    float2 f = frac(p);
    f = f*f*(3.0-2.0*f);
    return lerp(lerp(CloudHash(i,salt),CloudHash(i+int2(1,0),salt),f.x),
                lerp(CloudHash(i+int2(0,1),salt),CloudHash(i+int2(1,1),salt),f.x),f.y);
}
float Billow(float3 p) {
    uint slice = uint(int(floor(p.y)));
    float t = frac(p.y);
    return lerp(CloudNoise(p.xz,slice),CloudNoise(p.xz,slice+1u),t*t*(3.0-2.0*t));
}
// `detail` 0..1: how much of the fine erosion (three more noises); a distant bank keeps its broad shape only.
float CloudMass(float3 p, float detail) {
    float y = (p.y-Clouds.x)/Clouds.y;
    // Look up the travelling shelf at its material coordinate. Both
    // cloud self-shadow and the shadow cast onto the scene use this.
    p.xz-=CloudMotion.xy;
    p.y+=CloudMotion.w-CloudMotion.z;
    float2 q = p.xz/Clouds.w;
    float n = .68*CloudNoise(q,0xC10D5u)+.32*CloudNoise(q*2.7+float2(17.3,-5.1),0xC10D6u);
    float edge = 1.0-saturate(abs(Clouds.z));
    float bank = smoothstep(edge-.08,edge+.12,n);
    if (bank<=0.0 || y>=1.0) return 0.0;
    float b = Billow(p/203.0);
    [branch] if (detail > 0.0) {
        // Vary the cap on several scales without disturbing the large CPU field.
        float3 q3 = p+float3(51,32,-43)*(b-.5);
        b = lerp(b,.46*b+.27*Billow(q3/77.0)+.18*Billow(q3/31.0)+.09*Billow(q3/13.0),detail);
    }
    float cap = .35+.65*bank + .78*(b-.60);
    float shape = min(bank+.95*(b-.60), (cap-y)*2.9);
    return smoothstep(.0,.115,y+.046*(b-.5))*smoothstep(.0,.58,shape);
}
float3 SkyRay(float2 uv) {
    float2 ndc = uv*float2(2,-2)+float2(-1,1);
    return float3(ndc.x/Proj._11,ndc.y/Proj._22,Proj._34<0.0 ? -1.0 : 1.0);
}
float2 CloudSpan(float eyeY, float dy, float limit) {
    float2 hit = (Clouds.x+float2(0,Clouds.y)-eyeY)/(abs(dy)<1e-5 ? 1e-5 : dy);
    return float2(max(0.0,min(hit.x,hit.y)),min(limit,max(hit.x,hit.y)));
}
// The layer stays whole over everything the game draws (its far camera ends at 20 km) and dissolves into the air past
// that. A pixel nothing was drawn on (the depth at the far plane) is open sky: the near camera's far clip is not a wall.
static const float kCloudSolid = 20000.0, kCloudEnd = 36000.0;
float CloudReach(float2 px, float scale) {
    float d = Depth.Load(int3(int2(px), 0));
    bool sky = Proj._33/Proj._34 > .5 ? d >= 1.0 : d <= 0.0;
    float scene = SceneDistance(px)*scale;
    return !sky && scene < kCloudEnd ? scene : kCloudEnd;
}
float4 PsCloud(float4 pos : SV_Position) : SV_Target0 {
    float2 uv = pos.xy*HeatTime.yz;
    float3 ray = SkyRay(uv);
    float3x3 invR = transpose((float3x3)View);
    float3 eye = mul(-View[3].xyz,invR);
    float3 dir = mul(normalize(ray),invR);
    float3 sun = mul(SunView.xyz,invR);
    float2 span = CloudSpan(eye.y,dir.y,CloudReach(ViewPort.xy+uv*ViewPort.zw,length(ray)));
    if (span.y<=span.x) return 0;
    // Bounded work even when looking along the layer. Stop in the opaque core.
    // Steps grow with the distance: fine round the eye, a few hundred metres towards the horizon.
    float grow = log((span.y+300.0)/(span.x+300.0));
    int steps = clamp(int(grow*14.0),abs(dir.y)<.24 ? 32 : 20,56);
    // A fixed interleaved offset breaks up distant horizontal slices without
    // temporal shimmer when stationary or a history buffer for each camera.
    float jitter = frac(52.982*frac(dot(pos.xy,float2(.06711056,.00583715))));
    float4 sum = 0;
    float rim = pow(saturate(dot(dir,sun)),8.0);
    float3 sky = HazeLight(normalize(ray));
    [loop] for (int i=0; i<steps && sum.a<.992; ++i) {
        float d = (span.x+300.0)*exp(grow*(i+.15+.7*jitter)/steps)-300.0;
        float stepLen = (d+300.0)*grow/steps;
        float plain = saturate((d-7000.0)/2000.0);   // the cheap far look
        float3 p = eye+d*dir;
        float mass = CloudMass(p,1.0-plain);
        if (mass<=0) continue;
        float shade = CloudMass(p+sun*85.0,0.0), deep = shade;
        [branch] if (plain < 1.0) deep = lerp(CloudMass(p+sun*185.0,0.0),shade,plain);
        float light = exp(-1.45*shade-.95*deep);
        float height = saturate((p.y-Clouds.x)/Clouds.y);
        float3 radiance = (Ambient.rgb*float3(.80,.88,1.0)*(.63+.65*height)
                        + SunColor.rgb*(.13+light*(.55+.20*rim)))*SunColor.w;
        float a = (1.0-sum.a)*(1.0-exp(-mass*.023*min(stepLen,220.0)))
                * (1.0-smoothstep(kCloudSolid,kCloudEnd,d));
        sum += a*float4(lerp(radiance,sky,1.0-exp(-d*Haze.x*.52)),1.0);
    }
    return sum;
}
Texture2D<float4> RayInput : register(t19);
Texture2D<float4> RayResult : register(t20);
float4 PackRays(float4 position:SV_Position):SV_Target0 {
    float2 px=ViewPort.xy+position.xy/float2(640,360)*ViewPort.zw;
    int3 pixel=int3(int2(px),0);
    float z=Depth.Load(pixel);
    float depth=z>0 && z<1 ? SceneDistance(px) : 0;
    return float4(min(max(RayInput.Load(pixel).rgb,0),32),depth<6000 ? depth : 0);
}
// Reprojection rejects a changed surface, an old image behind the eye or
// another local player's viewport. Never apply a late shadow over the HUD.
float4 HistoryLight(float3 v) {
    float3 p=mul(v-View[3].xyz,transpose((float3x3)View));
    float3 local=mul(float4(p,1),RayView).xyz;
    float z=local.z*(Proj._34<0 ? -1 : 1);
    if(z<=.03 || z>=2400)return 0;
    float2 uv=((local.xy*RayLens.xy+local.z*RayLens.zw)/z)*float2(.5,-.5)+.5;
    if(any(uv<=0) || any(uv>=1))return 0;
    float ref=RayInput.SampleLevel(Linear,uv,0).w;
    float error=abs(ref-z)/max(.04,z*.012);
    return RayResult.SampleLevel(Linear,uv,0)*(1-smoothstep(.25,1,error));
}
bool ProjectSample(float3 p,out float2 px) {
    float4 q=mul(float4(p,1),Proj);
    float2 uv=q.xy/max(q.w,.0001)*float2(.5,-.5)+.5;
    px=ViewPort.xy+uv*ViewPort.zw;
    return q.w>.001 && all(uv>.001) && all(uv<.999);
}
float3 BounceLight(float3 v) {
    float3 sum=0;
    float3 normal=cross(ddx(v),ddy(v));
    normal*=rsqrt(max(dot(normal,normal),1e-16));
    if(dot(normal,v)>0)normal=-normal;
    [loop] for(uint j=0;j<uint(HeatTime.w);j++) {
        float4 emitter=Bounce[2*j];
        float3 toward=emitter.xyz-v;
        float r2=dot(toward,toward);
        if(r2>=emitter.w*emitter.w)continue;
        float fall=saturate(1-r2/(emitter.w*emitter.w));
        float facing=saturate(.28+.72*dot(normal,toward*rsqrt(max(.01,r2))));
        float occlusion=0;
        [unroll] for(int k=1;k<=4;k++) {
            float3 samplePos=v+toward*(.2*k);
            float2 pixel;
            if(ProjectSample(samplePos,pixel)) {
                float gap=abs(samplePos.z)-SceneDistance(pixel);
                occlusion+=smoothstep(.08,.5,gap)*(1-smoothstep(2,6,gap));
            }
        }
        sum+=Bounce[2*j+1].rgb*fall*fall*facing*exp(-occlusion)*.55;
    }
    return min(sum,.4);
}
float4 PsHaze(float4 pos : SV_Position) : SV_Target0 {
    float2 uv = (pos.xy-ViewPort.xy)/ViewPort.zw;
    float3 ray = SkyRay(uv);
    float d = SceneDistance(pos.xy);
    float a = HazeAlpha(ray*(d<Haze.w ? d : Haze.w));
    float4 air = float4(HazeLight(normalize(ray))*a,a);
    if(Fade.w>0 && d<2400) {
        float rawZ=Depth.Load(int3(int2(pos.xy),0));
        if(rawZ>0 && rawZ<1) {
            float4 traced=HistoryLight(ray*d);
            air+=(1-a)*traced;
        }
    }
    if(HeatTime.w>0 && Fade.w==0) {
        float3 indirect=BounceLight(ray*min(d,8000));
        float rawDepth=Depth.Load(int3(int2(pos.xy),0));
        if(rawDepth>0 && rawDepth<1)air.rgb+=(1-a)*indirect;
    }
    // Project the same macro cloud field towards the scene sun. Only affect
    // surfaces below the deck, never the clear-depth sky or the HUD.
    if (Clouds.z!=0 && Clouds.y>0 && Clouds.w>0 && d>0 && d<8000) {
        float raw=Depth.Load(int3(int2(pos.xy),0)).x;
        float3x3 invR=transpose((float3x3)View);
        float3 sun=mul(SunView.xyz,invR);
        float3 world=mul(ray*d-View[3].xyz,invR);
        float light=smoothstep(.06,.65,dot(SunColor.rgb,float3(.21,.72,.07)));
        if (raw>0 && raw<1 && sun.y>.08 && world.y<Clouds.x && light>0) {
            float3 sampleAt=world+sun*((Clouds.x+.25*Clouds.y-world.y)/sun.y);
            float shade=saturate(CloudMass(sampleAt,0))*light*smoothstep(.08,.35,sun.y);
            air.a+=(1-air.a)*.19*shade;
        }
    }
    if (Clouds.z<=0.0) return air;
    // Recheck the full-resolution depth along silhouettes before upsampling.
    float3 up = View[1].xyz;
    float2 hit = CloudSpan(-dot(View[3].xyz,up),dot(ray,up),CloudReach(pos.xy,1.0));
    if (hit.y<=hit.x) return air;
    float4 cloud = Tex.SampleLevel(Linear,uv,0);
    return cloud + (1.0-cloud.a)*air;
}
float4 PsStock(V i) : SV_Target0 { return PsGroup(i, 1u); }
float4 PsStockLit(V i) : SV_Target0 { return PsGroup(i, 2u); }
float4 PsEfs(V i) : SV_Target0 { return PsGroup(i, 3u); }
float4 PsStockLitA(V i) : SV_Target0 { return PsGroup(i, 4u); }
)hlsl"
R"hlsl(
// ---- Kind::shape (gpufx_shapes.h): procedural shapes, no texture, one instance a primitive. Drawn with `blend` (ONE,
// INV_SRC_ALPHA, colour only): rgb adds light, a covers what is behind (the dark core, the lens, the scorch). No hardware
// depth test: each PS tests its own surface (a sphere's front, a card's plane) against the depth copy.
cbuffer ShapeFrame : register(b4) {
    row_major float4x4 InvView;   // view -> world
    float4 ViewRect;              // the viewport: x, y, width, height (target pixels)
    float4 ShapeFlags;            // x: SceneColor holds the scene as it was before the batch (1) or nothing (0)
    uint ShapeBase;               // the batch's first primitive in Shapes
    uint3 ShapePad;
};
struct Shape { float3 pos; uint type; float3 u; float soft; float3 v; float fade; float4 color; float4 core; float4 p; };
StructuredBuffer<Shape> Shapes : register(t15);
Texture2D<float4> SceneColor : register(t16);
Texture2D<float> PaleMask : register(t14);
Texture2D<float4> SceneIds : register(t18);     // w: the object's id, 1 on the map
static const float kShapePi = 3.14159265;

struct SV {
    float4 pos : SV_Position;
    float4 local : TEXCOORD0;   // the planar kinds: plane coordinates (radii); the beam: along, across, length, radius (m);
                                // the camera-facing kinds: the card's offset from the centre (m), the card's radius
    float3 vpos : TEXCOORD1;    // the view-space point on the card
    nointerpolation float4 centre : TEXCOORD2;   // the centre in view space; w: its distance from the camera
    nointerpolation float4 extra : TEXCOORD3;    // xy: the centre's target pixel
    nointerpolation uint id : TEXCOORD4;
};

float3 ShapeView(float3 w) { return mul(float4(w, 1.0), View).xyz; }

SV ShapeVs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    Shape s = Shapes[ShapeBase + iid];
    float2 c = float2((vid & 1) ? 1.0 : -1.0, (vid & 2) ? -1.0 : 1.0);
    float3 cv = ShapeView(s.pos);
    float dist = length(cv);
    SV o;
    o.id = ShapeBase + iid;
    o.centre = float4(cv, dist);
    o.local = 0.0;
    o.extra = 0.0;
    float4 cc = mul(float4(cv, 1.0), Proj);
    if (cc.w > 1e-4) o.extra.xy = ViewRect.xy + (cc.xy / cc.w * float2(0.5, -0.5) + 0.5) * ViewRect.zw;
    float3 vp = cv;
    if (s.type == 10u) {
        o.pos=float4(c,0.5,1.0);
        o.vpos=cv;
        return o;
    }
    if (s.type == 8u || s.type == 13u) {
        // Bound the sphere by the projections of its view-space box; a sphere crossing the camera plane can
        // fill the view even when its centre is behind the camera. The pixel shader tests the actual shell.
        float radius=s.p.x;
        float2 corner=c;
        if(cc.w+radius<=0.0)corner=2.0;
        else if(cc.w>radius+0.01) {
            float2 bound=radius*(abs(float2(Proj._11,Proj._22))+
                        abs(float2(Proj._11*cv.x,Proj._22*cv.y))/cc.w)/(cc.w-radius);
            corner=clamp(cc.xy/cc.w+c*bound,-1.0,1.0);
        }
        o.pos=float4(corner,0.5,1.0);
        o.vpos=cv;
        return o;
    }
    if(s.type==12u){
        float t=c.x<0 ? s.p.x : s.p.y;
        float3 e=c.x<0 ? cv : ShapeView(s.pos+s.u);
        float3 tangent=mul(float4(c.x<0 ? s.v : s.core.xyz,0),View).xyz;
        float3 normal=cross(tangent,e);
        float r=lerp(s.p.z,s.p.w,t);
        normal=dot(normal,normal)>1e-9 ? normalize(normal) : float3(1,0,0);
        vp=e+normal*(c.y*r*1.06);
        o.local=float4(c.y,t,c.x<0 ? s.fade : s.core.w,0);
    } else if (s.type == 11u) {
        vp = ShapeView(s.pos+c.x*s.u+c.y*s.v+(c.x*c.y)*s.core.xyz);
        o.local=float4(c,0,0);
    } else if (s.type == 1u || s.type == 5u || s.type == 6u || s.type == 9u) {
        // In the shape's own plane; the rune's and the arc's glow reach a little past their radius.
        float g = (s.type == 5u || s.type == 9u) ? 1.0 : 1.12;
        vp = ShapeView(s.pos + (c.x * s.u + c.y * s.v) * g);
        o.local = float4(c * g, 0.0, 0.0);
    } else if (s.type == 2u) {
        // A capsule: the card spans the axis and turns round it to face the camera, its ends pushed out by the radius.
        float3 b = ShapeView(s.pos + s.u);
        float3 ax = b - cv;
        float len = length(ax);
        float3 dir = len > 1e-4 ? ax / len : float3(0.0, 1.0, 0.0);
        float r = s.p.x;
        float3 e = c.x > 0.0 ? b : cv;
        float3 side = cross(dir, e);   // the camera is the origin: e is also the direction it sees this end along
        float sl = length(side);
        float3 other = abs(dir.x) < 0.9 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
        side = sl > 1e-4 * max(length(e), 1.0) ? side / sl : normalize(cross(dir, other));
        vp = e + dir * (c.x * r) + side * (c.y * r);
        o.local = float4(c.x > 0.0 ? len + r : -r, c.y * r, len, r);
    } else {
        float R = s.type == 0u ? s.p.x : s.type == 3u ? s.p.x * 1.2 : s.type == 4u ? s.p.x * s.p.z :
                  1.25 * sqrt(dot(s.u, s.u) + s.p.w * s.p.w);
        o.local = float4(c * R, R, 0.0);
        if (s.type == 7u && dist < R * 1.6) {
            // The camera at or inside the crack's reach: the whole screen (the PS finds the ground in the depth).
            o.vpos = cv;
            o.pos = float4(c, 0.5, 1.0);
            return o;
        }
        // Pulled towards the camera (at most half way) so no scene surface cuts the card; scaled to keep its size.
        float pull = dist > 1e-3 ? (dist - min(R, 0.5 * dist)) / dist : 1.0;
        vp = cv * pull;
        vp.xy += c * R * pull;
    }
    o.vpos = vp;
    o.pos = mul(float4(vp, 1.0), Proj);
    return o;
}

uint ShapeHash(uint seed, uint n) {
    uint id = (seed * 0x9E3779B1u) ^ (n * 0x85EBCA77u);
    id ^= id >> 16; id *= 0x7FEB352Du; id ^= id >> 15; id *= 0x846CA68Bu; id ^= id >> 16;
    return id;
}
float ShapeUnit(uint seed, uint n) { return (float)(ShapeHash(seed, n) >> 8) * (1.0 / 16777216.0); }
// A surface `front` m from the camera plane, hidden by the scene in front of it (softly over `soft` m); nothing cuts
// the near plane hard.
float ShapeVisible(float2 px, float front, float soft) {
    float scene = SceneDistance(px);
    float a = soft > 0.0 ? saturate((scene - front) / soft) : (scene >= front ? 1.0 : 0.0);
    return a * saturate((front - 0.3) / 1.5);
}
float ShapeStroke(float d, float w, float aa) { return 1.0 - smoothstep(w, w + aa, abs(d)); }
// The signed distance to a regular n-gon's outline (inradius ri, an edge's normal at angle 0) at polar (rho, a).
float ShapePolygon(float rho, float a, float n, float ri) {
    float sector = 2.0 * kShapePi / n;
    float f = a - sector * floor(a / sector + 0.5);
    return rho * cos(f) - ri;
}
float ShapeSegment(float2 q, float2 a, float2 b) {
    float2 ab = b - a, aq = q - a;
    float t = saturate(dot(aq, ab) / max(dot(ab, ab), 1e-8));
    return length(aq - ab * t);
}
static const uint2 kGlyphStrokes[16] = {
    uint2(0u, 1u), uint2(1u, 2u), uint2(3u, 4u), uint2(4u, 5u), uint2(6u, 7u), uint2(7u, 8u),
    uint2(0u, 3u), uint2(3u, 6u), uint2(1u, 4u), uint2(4u, 7u), uint2(2u, 5u), uint2(5u, 8u),
    uint2(0u, 4u), uint2(4u, 8u), uint2(2u, 4u), uint2(4u, 6u)};

// The rune disc: rings, ticks, a ring of seeded glyphs, a hexagram and a hexagon, the layers turning apart.
float4 ShapeRune(Shape s, SV i, float aa) {
    float2 c = i.local.xy;
    float rho = length(c);
    if (rho > 1.12) return 0.0;
    float phi = atan2(c.y, c.x);
    float w = max(s.p.x, 0.5 * aa);   // never thinner than half a pixel
    float strokes = 0.0, glow = 0.0, d = 0.0;
    d = rho - 0.97; strokes += ShapeStroke(d, w * 1.6, aa); glow += exp(-abs(d) / (w * 8.0));
    d = rho - 0.905; strokes += ShapeStroke(d, w, aa); glow += 0.5 * exp(-abs(d) / (w * 6.0));
    // 72 ticks between the outer rings, every sixth long, turning with the outer ring.
    float a1 = phi - s.p.y;
    float k = a1 * (72.0 / (2.0 * kShapePi));
    float kf = floor(k);
    float tick = (k - kf - 0.5) * (2.0 * kShapePi / 72.0) * rho;
    bool major = fmod(kf + 720.0, 6.0) < 0.5;
    if (rho > (major ? 0.86 : 0.925) && rho < 0.965) strokes += ShapeStroke(tick, w * (major ? 1.2 : 0.8), aa);
    // The glyph ring: 20 cells, each a seeded pick of 16 strokes on a 3 x 3 grid, turning the other way.
    d = rho - 0.86; strokes += ShapeStroke(d, w, aa);
    d = rho - 0.62; strokes += ShapeStroke(d, w, aa); glow += 0.4 * exp(-abs(d) / (w * 6.0));
    if (rho > 0.63 && rho < 0.85) {
        float a2 = phi - s.p.z;
        float g = a2 * (20.0 / (2.0 * kShapePi));
        float gi = floor(g);
        uint cell = (uint)fmod(gi + 200.0, 20.0);
        float arc = 2.0 * kShapePi / 20.0 * rho;
        float2 q = float2((g - gi) * arc, rho - 0.64);
        uint seed = (uint)s.p.w + cell * 977u;
        float best = 1e9;
        [unroll] for (uint e = 0u; e < 16u; ++e) {
            if (ShapeUnit(seed, e) < 0.6) continue;
            uint2 st = kGlyphStrokes[e];
            float2 pa = float2(arc * (0.25 + 0.25 * (float)(st.x % 3u)), 0.2 * (0.15 + 0.35 * (float)(st.x / 3u)));
            float2 pb = float2(arc * (0.25 + 0.25 * (float)(st.y % 3u)), 0.2 * (0.15 + 0.35 * (float)(st.y / 3u)));
            best = min(best, ShapeSegment(q, pa, pb));
        }
        strokes += ShapeStroke(best, w * 0.9, aa);
    }
    d = rho - 0.58; strokes += ShapeStroke(d, w, aa);
    // The hexagram (two triangles, circumradius 0.56) and the inner hexagon, turning against the outer ring.
    float a3 = phi + 1.6 * s.p.y;
    strokes += ShapeStroke(ShapePolygon(rho, a3, 3.0, 0.28), w, aa);
    strokes += ShapeStroke(ShapePolygon(rho, a3 + kShapePi / 3.0, 3.0, 0.28), w, aa);
    strokes += ShapeStroke(ShapePolygon(rho, a1, 6.0, 0.26), w, aa);
    d = rho - 0.2; strokes += ShapeStroke(d, w, aa); glow += 0.6 * exp(-abs(d) / (w * 6.0));
    // The lines sweep in round the disc (core.w: how far).
    float rev = (phi + kShapePi) / (2.0 * kShapePi);
    float shown = s.core.w >= 1.0 ? 1.0 : saturate((s.core.w - rev) * 40.0);
    float fill = 0.04 * (1.0 - smoothstep(0.97, 0.97 + aa, rho));
    float edge = saturate((1.12 - rho) / 0.1);
    float vis = ShapeVisible(i.pos.xy, abs(i.vpos.z), s.soft) * edge * shown;
    strokes = saturate(strokes);
    float3 rgb = s.core.rgb * strokes + s.color.rgb * (strokes * 0.6 + glow * 0.35 + fill + 0.3 * exp(-rho / 0.08));
    return float4(rgb * vis, 0.0);
}

// The beam / capsule: a white core round the axis in a coloured halo; the far end fades.
float4 ShapeBeam(Shape s, SV i) {
    float len = i.local.z, r = max(i.local.w, 1e-4);
    float along = clamp(i.local.x, 0.0, len);
    float2 dq = float2(i.local.x - along, i.local.y) / r;
    float q2 = dot(dq, dq);
    if (q2 >= 1.0) return 0.0;
    float cw = max(s.p.y, 0.02);
    float halo = (1.0 - q2) * (1.0 - q2);
    float core = exp(-q2 / (cw * cw));
    float t = len > 1e-4 ? along / len : 0.0;
    float farEnd = s.p.z > 0.0 ? saturate((1.0 - t) / s.p.z) : 1.0;
    float vis = ShapeVisible(i.pos.xy, abs(i.vpos.z), s.soft);
    return float4((s.color.rgb * halo * 0.8 + s.core.rgb * core) * (farEnd * vis), 0.0);
}

// The glow sphere: the halo's (1 - r^2)^2 (as Kind::glow) and a hot core by hardness; soft at the sphere's front.
float4 ShapeGlow(Shape s, SV i) {
    float R = max(i.local.z, 1e-4);
    float r2 = dot(i.local.xy, i.local.xy) / (R * R);
    if (r2 >= 1.0) return 0.0;
    float g = (1.0 - r2) * (1.0 - r2);
    float h = saturate(s.p.y);
    float hot = h > 0.0 ? exp(-r2 / max(h * h * 0.25, 1e-3)) * h : 0.0;
    float front = abs(i.centre.z) - R * sqrt(1.0 - r2);
    float vis = ShapeVisible(i.pos.xy, front, s.soft);
    return float4((s.color.rgb * g + s.core.rgb * hot) * vis, 0.0);
}
)hlsl"
R"hlsl(
// The dark core: an opaque black sphere (covering, a = fade) and its thin photon rim (added).
float4 ShapeDark(Shape s, SV i, float aa) {
    float rs = max(s.p.x, 1e-4);
    float r = length(i.local.xy) / rs;
    float e = max(aa / rs, 1e-3);
    float inside = 1.0 - smoothstep(1.0 - e, 1.0, r);
    float front = abs(i.centre.z) - rs * sqrt(saturate(1.0 - r * r));
    float a = inside * s.fade * ShapeVisible(i.pos.xy, front, s.soft);
    float x = (r - 1.03) / 0.05;
    float rim = exp(-x * x);
    return float4(s.color.rgb * (rim * ShapeVisible(i.pos.xy, abs(i.centre.z), s.soft)), a);
}

// The lens round a dark core. With the scene's colour (ShapeFlags.x): each pixel shows the scene from where a light
// ray passing the hole at this distance came (beta = theta - thetaE^2 / theta: bent inwards, mirrored inside the
// Einstein ring), faded out to the lens's edge. Without it: the approximation, a darker annulus and a bright ring.
float4 ShapeLens(Shape s, SV i) {
    float rs = max(s.p.x, 1e-4);
    float R = max(i.local.z, rs * 1.01);
    float rm = length(i.local.xy);
    if (rm >= R) return 0.0;
    float te = rs * 1.6 * max(s.p.y, 0.0);
    float x = (rm - te) / (0.12 * rs);
    float ring = exp(-x * x);
    float wgt = (1.0 - smoothstep(lerp(rs, R, 0.45), R, rm)) * s.fade * ShapeVisible(i.pos.xy, abs(i.centre.z), s.soft);
    if (ShapeFlags.x > 0.5) {
        float k = 1.0 - te * te / max(rm * rm, 1e-6);
        float2 at = i.extra.xy + (i.pos.xy - i.extra.xy) * max(k, -4.0);
        at = clamp(at, ViewRect.xy, ViewRect.xy + ViewRect.zw - 1.0);
        float3 col = SceneColor.Load(int3(int2(at), 0)).rgb;
        return float4((col + s.color.rgb * ring) * wgt, wgt);
    }
    float dark = 0.6 * (1.0 - smoothstep(rs, R, rm));
    return float4(s.color.rgb * (ring * 2.0 * wgt), dark * wgt);
}

// The accretion disc: an annulus of spiral streaks curling inwards (each band turning at a whole multiple of the
// inner turn: seamless when the turn wraps, faster inside), a hot inner edge, the near side brighter where the disc
// comes towards the camera. p.z picks the half farther (0) or nearer (1) than the centre.
float4 ShapeDisk(Shape s, SV i) {
    float2 c = i.local.xy;
    float rho = length(c);
    float inner = saturate(s.p.x);
    if (rho >= 1.0 || rho <= inner * 0.98) return 0.0;
    bool closer = length(i.vpos) < i.centre.w;
    if (closer != (s.p.z > 0.5)) return 0.0;
    float phi = atan2(c.y, c.x);
    float t = (rho - inner) / max(1.0 - inner, 1e-3);
    float lr = log(max(rho, 1e-3));
    float n1 = sin(5.0 * (phi - s.p.y) + 9.0 * lr);
    float n2 = sin(11.0 * (phi - 2.0 * s.p.y) + 17.0 * lr + 1.7);
    float n3 = sin(23.0 * (phi - 3.0 * s.p.y) + 31.0 * lr + 4.1);
    float wi = 1.0 - t;
    float streak = 0.55 + 0.2 * n1 + 0.15 * n2 * (0.5 + 0.5 * wi) + 0.1 * n3 * wi;
    float prof = smoothstep(0.0, 0.06, t) * pow(saturate(1.0 - t), 1.8);
    float hot = exp(-t * 10.0) * smoothstep(0.0, 0.03, t);
    float sp, cp;
    sincos(phi, sp, cp);
    float3 tw = -sp * s.u + cp * s.v;
    float3 tv = mul(float4(tw, 0.0), View).xyz;
    float tl = length(tv);
    float dop = tl > 1e-6 ? dot(tv / tl, -normalize(i.vpos)) : 0.0;
    float boost = max(1.0 + 0.7 * dop, 0.3);
    float vis = ShapeVisible(i.pos.xy, abs(i.vpos.z), s.soft);
    float3 rgb = lerp(s.color.rgb, s.core.rgb, saturate(hot)) * (prof * streak * 1.5 + hot) * (boost * boost * vis);
    return float4(rgb, 0.0);
}

// The blade arc: a crescent (widest mid-sweep) with a white outer edge and a coloured halo; only the part the edge
// has travelled (core.w) is drawn, brighter towards the head.
float4 ShapeArc(Shape s, SV i, float aa) {
    float2 c = i.local.xy;
    float rho = length(c);
    float sweep = abs(s.p.y);
    if (sweep < 1e-4 || rho > 1.12) return 0.0;
    float rel = (atan2(c.y, c.x) - s.p.x) * (s.p.y < 0.0 ? -1.0 : 1.0);
    rel -= 2.0 * kShapePi * floor(rel / (2.0 * kShapePi));
    float t = rel / sweep;
    float head = s.core.w;
    if (t > head || t > 1.0) return 0.0;
    float bow = pow(max(sin(kShapePi * saturate(t)), 0.0), 0.7);
    float th = max(s.p.z * bow, 1e-3);
    float e = 1.0 - rho;   // in from the outer edge, radii
    float outside = e < 0.0 ? -e : max(e - th, 0.0);
    float body = e >= 0.0 && e <= th ? pow(saturate(1.0 - e / th), 1.5) : 0.0;
    float ew = max(0.012, aa);
    float edge = exp(-(e * e) / (ew * ew)) * bow;
    float halo = exp(-outside / 0.05) * sqrt(bow);
    float lead = 0.6 + 0.4 * saturate(t / max(head, 1e-3));
    float vis = ShapeVisible(i.pos.xy, abs(i.vpos.z), s.soft) * lead;
    return float4((s.core.rgb * edge + s.color.rgb * (body * 0.9 + halo * 0.4)) * vis, 0.0);
}

// Ground cracks and scorch: the scene's own surface at this pixel (from the depth) inside the slab round the shape's
// plane gets glowing Voronoi cell edges (F2 - F1) and a darkening; nothing else is drawn (a projected decal).
float4 ShapeCrack(Shape s, SV i) {
    float scene = SceneDistance(i.pos.xy);
    float zv = Proj._34 < 0.0 ? -scene : scene;   // the camera looks along -z when P34 < 0
    float2 ndc = (i.pos.xy - ViewRect.xy) / ViewRect.zw * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float cw = zv * Proj._34 + Proj._44;
    float x = (ndc.x * cw - zv * Proj._31 - Proj._41) / Proj._11;
    float y = (ndc.y * cw - zv * Proj._32 - Proj._42) / Proj._22;
    float3 d = mul(float4(x, y, zv, 1.0), InvView).xyz - s.pos;
    float uu = max(dot(s.u, s.u), 1e-6);
    float3 n = normalize(cross(s.u, s.v));
    float h = dot(d, n);
    if (abs(h) > s.p.w) return 0.0;
    float2 pc = float2(dot(d, s.u), dot(d, s.v)) / uu;
    float rho = length(pc);
    if (rho >= 1.0) return 0.0;
    float2 g = pc * max(s.p.y, 1.0);
    float2 gi = floor(g);
    uint seed = (uint)s.p.x;
    float f1 = 1e9, f2 = 1e9;
    [unroll] for (int yy = -1; yy <= 1; ++yy) {
        [unroll] for (int xx = -1; xx <= 1; ++xx) {
            float2 cell = gi + float2((float)xx, (float)yy);
            uint id = ((uint)(int)(cell.x + 4096.0) * 73856093u) ^ ((uint)(int)(cell.y + 4096.0) * 19349663u);
            float2 fp = cell + float2(ShapeUnit(seed, id), ShapeUnit(seed, id ^ 0x5BD1E995u));
            float dd = length(g - fp);
            if (dd < f1) { f2 = f1; f1 = dd; } else if (dd < f2) { f2 = dd; }
        }
    }
    float edge = 0.5 * (f2 - f1);
    float wd = s.core.w * (1.2 - rho);   // thinner towards the rim
    float fall = 1.0 - smoothstep(0.5, 1.0, rho);
    float slab = 1.0 - smoothstep(s.p.w * 0.6, s.p.w, abs(h));
    float crack = 1.0 - smoothstep(wd, wd * 2.5 + 0.01, edge);
    float glow = exp(-edge / max(wd * 5.0, 1e-3));
    float3 emit = (s.core.rgb * crack + s.color.rgb * glow * 0.6) * (fall * slab);
    float burn = s.p.z * s.fade * (1.0 - smoothstep(0.2, 1.0, rho)) * (0.75 + 0.25 * saturate(f1)) * slab;
    return float4(emit, saturate(burn));
}

)hlsl"
#include "gpufx_soot.inc"
R"hlsl(
// Soot on the scene's own surface at this pixel (gpufx_soot.inc), where that is the map's: the stock's marks ask the same id.
float3 SceneAt(float2 px) {      // the view's axes
    float scene = SceneDistance(px);
    float zv = Proj._34 < 0.0 ? -scene : scene;
    float2 ndc = (px - ViewRect.xy) / ViewRect.zw * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float cw = zv * Proj._34 + Proj._44;
    return float3((ndc.x * cw - zv * Proj._31 - Proj._41) / Proj._11, (ndc.y * cw - zv * Proj._32 - Proj._42) / Proj._22, zv);
}
float3 SceneStep(float3 at, float2 px, float2 way) {      // to the neighbour on the same surface: the nearer in depth of the two
    float3 a = SceneAt(px + way) - at, b = at - SceneAt(px - way);
    return abs(a.z) < abs(b.z) ? a : b;
}
float4 ShapeSoot(Shape s, SV i) {
    if ((uint)(SceneIds.Load(int3(i.pos.xy, 0)).w + 0.5) != 1u) discard;
    float3 at = SceneAt(i.pos.xy);
    float3 d = mul(float4(at - i.centre.xyz, 0.0), InvView).xyz;
    float3 n = mul(float4(cross(SceneStep(at, i.pos.xy, float2(1, 0)), SceneStep(at, i.pos.xy, float2(0, 1))), 0.0), InvView).xyz;
    float pixel = 2.0 * abs(at.z * Proj._34 + Proj._44) / (abs(Proj._22) * ViewRect.w);
    float dark = SootDark(d, n / max(length(n), 1e-12), s.u, s.p.x, s.p.y, (uint)s.p.z, pixel) * s.fade;
    if (dark <= 0.0) discard;
    return float4(0.0, 0.0, 0.0, dark);
}
float4 ShapeShield(Shape s, SV i) {
    float2 ndc=(i.pos.xy-ViewRect.xy)/ViewRect.zw*float2(2.0,-2.0)+float2(-1.0,1.0);
    float z=Proj._34<0.0 ? -1.0 : 1.0;
    float3 ray=normalize(float3((ndc-z*float2(Proj._31,Proj._32))/float2(Proj._11,Proj._22),z));
    float3 centre=i.centre.xyz;
    float along=dot(ray,centre);
    float3 offset=centre-along*ray;
    float radius=s.p.x;
    float chord2=radius*radius-dot(offset,offset);
    if(chord2<=0.0)return 0;
    float chord=sqrt(chord2);
    float hit=along-chord;
    if(hit<=0.0)hit=along+chord;  // inside the shield: see the exit surface
    if(hit<=0.0)return 0;
    float rim=pow(saturate(1.0-chord/radius),2.0);
    float alpha=(0.085+0.52*rim)*s.fade*ShapeVisible(i.pos.xy,abs(hit*ray.z),s.soft);
    float3 tint=lerp(float3(0.07,0.45,0.93),float3(0.52,1.1,1.7),rim);
    return float4(tint*alpha,alpha);
}

float2 ImpactWave(float2 xz, float4 wave) {
    if(wave.w<=0) return 0;
    float2 offset=xz-wave.xy;
    float r=length(offset);
    float front=r-wave.z*3.4;
    float height=wave.w*exp(-abs(front)*3.5-wave.z*1.6)*sin(front*17.0);
    return offset*(height/max(0.01,r));
}
float3 Liquid(float3 world, float seconds, float rain, float3 ray, Shape s) {
    float2 worldXZ=world.xz;
    // Same ambient wind as the airborne puffs. A residual standing
    // oscillation survives in a calm or sheltered pool.
    float p1 = dot(worldXZ, float2(0.7, 0.5))-s.p.w;
    float p2 = dot(worldXZ, float2(-0.6, 0.85))-s.soft;
    float2 w = cos(p2)*(.6+.4*cos(seconds*2.3))*float2(-0.022,0.03)
             + cos(p1)*(.6+.4*cos(seconds*1.8))*float2(0.03,0.02);
    float2 uv = worldXZ*1.6;
    float2 cell = floor(uv);
    float2 h = frac(sin(float2(dot(cell,float2(127.1,311.7)),dot(cell,float2(269.5,183.3))))*43758.5453);
    float t = frac(seconds*1.35+h.x);
    float2 d = frac(uv)-(h*0.35+0.325);
    float r = length(d);
    float dr = r-(t*0.29+0.02);
    float envelope = rain*(1.0-t)*exp(-abs(dr)*21.0);
    float ring = sin(dr*58.0)*envelope*0.31;
    float2 n2 = w + d*(ring/(r+1e-4)) + ImpactWave(worldXZ,s.color) + ImpactWave(worldXZ,s.core);
    float3 n = normalize(float3(n2.x,1.0,n2.y));
    float3 reflected = reflect(ray,n);
    float f = 0.035 + 0.965*pow(saturate(1.0+dot(ray,n)),4.0);
    float3 baseCol = float3(0.015,0.038,0.049);
    float3 skyCol = lerp(float3(0.36,0.49,0.63),float3(0.18,0.22,0.27),rain)*Ambient.rgb;
    float3 reflectedView=mul(float4(reflected,0),View).xyz;
    float spec = pow(saturate(dot(reflectedView,SunView.xyz)),96.0);
    // Trace only visible puddles. Misses, off-screen rays and clear
    // depth retain the environment reflection.
    if(ShapeFlags.x>0 && s.p.x>0 && reflected.y>0) {
        float3 start=mul(float4(world+float3(0,.05,0),1),View).xyz;
        float prior=0;
        [loop] for(int k=1;k<=10;k++) {
            float3 pt=start+(.14*k*k)*reflectedView;
            float2 px;
            if(!ProjectSample(pt,px))break;
            float gap=abs(pt.z)-SceneDistance(px);
            if(gap>0 && prior<=0 && gap<.35+.28*k) {
                float raw=Depth.Load(int3(int2(px),0));
                float2 edgeUV=abs((px-ViewPort.xy)/ViewPort.zw*2-1);
                float weight=(1-smoothstep(.72,.99,max(edgeUV.x,edgeUV.y)))*(.9-.36*rain);
                if(raw>0 && raw<1)skyCol=lerp(skyCol,min(SceneColor.Load(int3(int2(px),0)).rgb,3.0),weight);
                break;
            }
            prior=gap;
        }
    }
    float edge = envelope*envelope*0.36 + 0.018*abs(sin(p1*3.1+p2)*cos(p2*2.3));
    return (spec*SunColor.rgb+lerp(baseCol,skyCol,f)+skyCol*edge)*max(0.25,SunColor.w);
}
float4 ShapeWater(Shape s, SV i) {
    float3 world = s.pos + s.u*i.local.x + s.v*i.local.y;
    float3 ray = world - InvView[3].xyz;
    float dist = length(ray);
    float depth = abs(i.vpos.z);
    float delta = SceneDistance(i.pos.xy)-depth;
    float wet = saturate(delta*30.0) * (1.0-smoothstep(11.0,15.0,dist));
    if (wet<=0 || ray.y>=0) discard;
    float3 col=Liquid(world,s.p.y,s.p.z,ray/max(dist,0.01),s);
    float a=wet*lerp(0.39,0.72,s.p.x)*saturate(s.fade);
    return float4(col*a,a);
}

// Light spreading from the fractured time ring. The wave crosses the scene;
// the original UI still owns the final white background and story text.
float4 HistoryPs(Shape s, SV i) {
    float2 uv=(i.pos.xy-ViewRect.xy)/ViewRect.zw;
    float2 aspect=float2(ViewRect.z/ViewRect.w,1.0);
    float2 centre=(i.extra.xy-ViewRect.xy)/ViewRect.zw;
    bool ahead=i.centre.z*Proj._34>0.01;
    if(!ahead) centre=0.5+normalize(i.centre.xy*float2(1,-1)+float2(0.0001,0))*1.6;
    float2 offset=(uv-centre)*aspect;
    float dist=length(offset);
    float2 dir=offset/max(dist,0.0001);
    float seconds=s.p.x;
    float t=saturate(s.p.y/5.0);
    float end=smoothstep(0,0.55,max(0,s.p.z));
    float visibility=1.0-smoothstep(1.9,2.0,s.p.z);
    float light=smoothstep(0,0.55,seconds)*visibility;
    float phase=atan2(offset.y,offset.x+0.000001);
    float filaments=sin(phase*7+seconds*0.24)+sin(phase*19-seconds*0.53)*0.5;
    float spokes=0.36+0.2*filaments+0.13*sin(phase*53+filaments*3);
    float pulse=0.82+0.18*sin(seconds*4);
    float source=exp(-dist*19)*spokes + 1.45*exp(-dist*70)
                + 0.48*exp(-abs(offset.y)*250-abs(offset.x)*11);
    source*=pulse*(ahead ? ShapeVisible(i.pos.xy,abs(i.centre.z)-12,10) : 0);
    float wave=max(0,s.p.y);
    float radius=0.025+0.19*wave+0.055*wave*wave;
    float d=dist-radius+0.007*sin(phase*9+wave*2)*smoothstep(0,0.2,dist);
    float band=exp(-abs(d)*29.0)+0.36*exp(-abs(d+0.08)*49.0)+0.12*exp(-abs(d+0.15)*80.0);
    float wake=exp(-abs(d)*6.0)*sin(48*d+spokes*1.75);
    float rise=smoothstep(0,0.6,wave);
    float wash=lerp(0.78*smoothstep(0.12,1.0,t),1.0,end);
    float3 pearl=float3(0.68,0.88,1.0);
    float3 flare=source*lerp(0.7,2.2,rise)*float3(0.86,0.95,1);
    flare+=rise*(0.72*band+0.025*abs(wake))*lerp(pearl,float3(0.44,0.69,1),saturate(-d*12));
    float2 fringe=(uv-0.5)*2.0;
    flare+=pearl*dot(fringe,fringe)*0.095*rise;
    float3 rgb=lerp(flare,float3(1,1,1),wash);
    float a=wash;
    if(ShapeFlags.x>0.5 && rise>0) {
        float2 delta=dir*ViewRect.w*0.015*(wake+band)*rise;
        float2 lo=ViewRect.xy,hi=lo+ViewRect.zw-1;
        float3 echo=SceneColor.Load(int3(int2(clamp(i.pos.xy-delta,lo,hi)),0)).rgb;
        echo.b=SceneColor.Load(int3(int2(clamp(i.pos.xy-delta*1.55,lo,hi)),0)).b;
        float mixAmount=saturate(band+0.45*abs(wake))*rise*(1.0-wash);
        rgb+=echo*mixAmount;
        a+=mixAmount;
    }
    return float4(rgb,a)*light;
}

float4 ShapePs(SV i) : SV_Target0 {
    Shape s = Shapes[i.id];
    float aa = length(fwidth(i.local.xy));   // outside the branches (one gradient for all kinds)
    float4 o = 0.0;
)hlsl"
R"hlsl(    if(s.type==12u){
        float x=i.local.x,t=i.local.y;
        float vis=ShapeVisible(i.pos.xy,abs(i.vpos.z),s.soft);
        float mask=PaleMask.SampleLevel(Linear,float2(x*.5+.5,t),0);
        float energy=mask*vis*i.local.z;
        return float4(s.color.rgb*energy*.32,saturate(s.color.a*energy));
    }
    if(s.type==11u) {
        // A real scene surface at the interpolated fabric depth. Draw
        // both sides of the open tube. Cloth transmits a little sunlight.
        float visible=s.fade*ShapeVisible(i.pos.xy,abs(i.vpos.z),s.soft);
        if(visible<=0)discard;
        float3 n=mul(float4(s.p.xyz,0),View).xyz;
        n=dot(n,i.vpos)>0 ? -n : n;
        float direct=dot(n,SunView.xyz);
        float3 light=Ambient.rgb*.84+SunColor.rgb*(saturate(direct)+s.p.w*.32*saturate(-direct));
        float hem=1-.12*s.p.w*smoothstep(.84,.99,abs(i.local.y));
        return float4(s.color.rgb*light*SunColor.w*hem*visible,visible);
    }
    if(s.type==10u)return HistoryPs(s,i);
    if(s.type==9u)return ShapeWater(s,i);
    if(s.type==8u)return ShapeShield(s,i);
    if(s.type==13u)return ShapeSoot(s,i);
    [branch] if (s.type == 0u) o = ShapeGlow(s, i);
    else if (s.type == 1u) o = ShapeRune(s, i, aa);
    else if (s.type == 2u) o = ShapeBeam(s, i);
    else if (s.type == 3u) o = ShapeDark(s, i, aa);
    else if (s.type == 4u) o = ShapeLens(s, i);
    else if (s.type == 5u) o = ShapeDisk(s, i);
    else if (s.type == 6u) o = ShapeArc(s, i, aa);
    else if (s.type == 7u) o = ShapeCrack(s, i);
    // Nothing to add or cover: skip the blend.
    if (!(o.a > 0.0) && !(max(o.r, max(o.g, o.b)) > 0.0)) discard;
    return o;
}

// The heat haze (gpufx_heat.h): a camera-facing card a hot capsule (a: start, radius; b: end, strength), the scene's
// colour copy (SceneColor, taken after our particles) read at a rising noise offset where the view ray passes the
// capsule; nothing where the scene is in front of it, less with distance. The camera within the shimmer's reach of the
// capsule (1.5 radii of its segment), or the capsule reaching from behind the camera to ahead of it: a full screen; a
// capsule wholly behind the camera: nothing (the Renderer culls those per view first: gpufx_heat.h Visible).
struct HeatPrim { float4 a; float4 b; };
StructuredBuffer<HeatPrim> Heats : register(t17);
struct HeatV {
    float4 pos : SV_Position;
    float3 vpos : TEXCOORD0;
    nointerpolation uint id : TEXCOORD1;
};
HeatV HeatVs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    HeatPrim h = Heats[iid];
    float3 a = mul(float4(h.a.xyz, 1.0), View).xyz;
    float3 b = mul(float4(h.b.xyz, 1.0), View).xyz;
    float3 c = 0.5 * (a + b);
    float reach = h.a.w * 1.5;
    float half_ = 0.5 * length(b - a) + reach;
    float2 corner = float2((vid & 1u) ? 1.0 : -1.0, (vid & 2u) ? -1.0 : 1.0);
    float zs = Proj._34 < 0.0 ? -1.0 : 1.0;
    // the camera's (the view space origin's) distance to the segment
    float3 ab = b - a;
    float near_ = length(a + ab * saturate(-dot(a, ab) / max(dot(ab, ab), 1e-6)));
    HeatV o;
    o.id = iid;
    o.vpos = 0.0;
    if (near_ < reach) {
        o.pos = float4(corner, 0.5, 1.0);
        o.vpos = float3(corner.x / Proj._11, corner.y / Proj._22, zs);
    } else if (max(a.z * zs, b.z * zs) + reach <= 0.0) {
        o.pos = float4(0.0, 0.0, 0.5, 1.0);   // wholly behind: the four corners one point, no pixel
    } else if (c.z * zs < half_ * 1.2) {
        o.pos = float4(corner, 0.5, 1.0);     // from behind the camera to ahead of it: no card bounds it
        o.vpos = float3(corner.x / Proj._11, corner.y / Proj._22, zs);
    } else {
        o.vpos = float3(c.xy + corner * half_, c.z);
        o.pos = mul(float4(o.vpos, 1.0), Proj);
    }
    return o;
}
float4 PsHeat(HeatV i) : SV_Target0 {
    HeatPrim h = Heats[i.id];
    float3 A = mul(float4(h.a.xyz, 1.0), View).xyz;
    float3 B = mul(float4(h.b.xyz, 1.0), View).xyz;
    float3 r = normalize(i.vpos);
    // the closest approach of the ray t * r and the segment A + s * (B - A)
    float3 u = B - A;
    float uu = max(dot(u, u), 1e-6), ur = dot(u, r), ua = dot(u, A), ra = dot(r, A);
    float den = uu - ur * ur;
    float s = den > 1e-6 ? saturate((ur * ra - ua) / den) : 0.0;
    float3 P = A + s * u;
    float t = max(dot(P, r), 0.0);
    float d = length(P - t * r);
    float w = saturate(1.0 - d / max(h.a.w, 0.01));
    w *= w;
    float plane = t * abs(r.z);                       // the closest point's distance from the camera plane
    float scene = SceneDistance(i.pos.xy);
    w *= saturate((scene - plane + h.a.w) / max(h.a.w, 0.01));   // the scene in front of it: none
    w *= saturate(1.0 - plane / 600.0);
    float amp = h.b.w * w * 0.003 * saturate(40.0 / max(plane, 1.0) + 0.25);   // of the screen: ~16 px at 4K, hottest, near
    if (!(amp > 1e-5)) discard;
    float tt = HeatTime.x;
    float2 q = (i.pos.xy - ViewPort.xy) / ViewPort.zw * float2(48.0, 30.0) + float2(0.0, tt * 3.0);
    float2 n = float2(sin(q.x * 1.7 + sin(q.y * 2.3 + tt * 4.0)), cos(q.y * 1.9 + sin(q.x * 1.3 - tt * 3.1)));
    // read within this view's viewport (split screen: never the other view's pixels)
    float2 px = clamp(i.pos.xy + n * amp * ViewPort.zw, ViewPort.xy, ViewPort.xy + ViewPort.zw - 1.0);
    return SceneColor.Load(int3(int2(px), 0));
}

// A gun's blast on the air (gpufx_shot.h Prim): a ring running out from the muzzle that pushes what is behind it
// outwards, and a puff of hot air that stirs it. A card a primitive bounds the pixels; each pixel sums every primitive's
// push (the same sum under every card: no seam where two overlap), m at the primitive's distance turned into pixels, and
// reads the scene's copy there. Nothing where the scene stands in front, never the other view's pixels, and never a
// near object dragged over the far scene.
struct ShockPrim { float4 a; float4 b; };
StructuredBuffer<ShockPrim> Shocks : register(t18);
float ShockReach(ShockPrim s) { return max(s.b.y > 0.0 ? s.a.w + s.b.x : 0.0, s.b.w > 0.0 ? s.b.z : 0.0); }
struct ShockV { float4 pos : SV_Position; float3 vpos : TEXCOORD0; };
ShockV ShockVs(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    ShockPrim s = Shocks[iid];
    float3 c = mul(float4(s.a.xyz, 1.0), View).xyz;
    float reach = ShockReach(s);
    float2 corner = float2((vid & 1u) ? 1.0 : -1.0, (vid & 2u) ? -1.0 : 1.0);
    float zs = Proj._34 < 0.0 ? -1.0 : 1.0;
    ShockV o;
    o.vpos = 0.0;
    if (c.z * zs + reach <= 0.0) {
        o.pos = float4(0.0, 0.0, 0.5, 1.0);   // wholly behind
    } else if (c.z * zs < reach * 2.0) {
        o.pos = float4(corner, 0.5, 1.0);     // round the camera or nearly: no card bounds it
        o.vpos = float3(corner.x / Proj._11, corner.y / Proj._22, zs);
    } else {
        o.vpos = float3(c.xy + corner * reach * 1.2 * length(c) / (c.z * zs), c.z);
        o.pos = mul(float4(o.vpos, 1.0), Proj);
    }
    return o;
}
float4 ShockScene(float2 px) {   // between the four texels
    float2 lo = ViewPort.xy, hi = ViewPort.xy + ViewPort.zw - 1.0;
    float2 p = clamp(px - 0.5, lo, hi), f = frac(p);
    int2 i = int2(p), j = int2(min(p + 1.0, hi));
    return lerp(lerp(SceneColor.Load(int3(i, 0)), SceneColor.Load(int3(j.x, i.y, 0)), f.x),
                lerp(SceneColor.Load(int3(i.x, j.y, 0)), SceneColor.Load(int3(j, 0)), f.x), f.y);
}
float4 PsShock(ShockV v) : SV_Target0 {
    float3 r = normalize(v.vpos);
    float scene = SceneDistance(v.pos.xy);
    float2 push = 0.0;
    float front = 1e9;   // (the loop: gpufx_shot.h kMostSeen)
    for (uint k = 0; k < 16u; ++k) {
        ShockPrim s = Shocks[k];
        if (!(s.b.y > 0.0) && !(s.b.w > 0.0)) break;
        float3 c = mul(float4(s.a.xyz, 1.0), View).xyz;
        float reach = ShockReach(s);
        float t = max(dot(c, r), 0.0);
        float3 q = t * r - c;
        float d = length(q);
        if (!(d < reach)) continue;
        float plane = max(t * abs(r.z), 0.5);
        float open = saturate((scene - plane) / (0.5 * reach) - 0.1);   // only what lies behind it: the gun's own barrel stays straight
        if (!(open > 0.0)) continue;
        float2 m = 0.0;
        if (s.b.y > 0.0) {
            float x = (d - s.a.w) / max(s.b.x, 0.01);
            float w = saturate(1.0 - x * x);
            m -= q.xy / max(d, 0.01) * s.b.y * w * w;
        }
        if (s.b.w > 0.0) {
            float w = saturate(1.0 - d / s.b.z);
            float tt = HeatTime.x;
            float2 n = q.xy * (9.0 / s.b.z) - float2(0.0, tt * 5.0);
            m += float2(sin(n.x * 1.7 + sin(n.y * 2.3 + tt * 7.0)), cos(n.y * 1.9 + sin(n.x * 1.3 - tt * 5.3))) * s.b.w * w * (2.0 - w);
        }
        push += m * open * float2(Proj._11 * ViewPort.z, -Proj._22 * ViewPort.w) * (0.5 / plane);
        front = min(front, plane + 0.05 * reach);
    }
    float len = length(push), most = 0.045 * ViewPort.w;   // a muzzle in the gunner's face: ~49 px at 1080p at most
    if (!(len > 0.25)) discard;
    push *= min(1.0, most / len);
    float2 px = clamp(v.pos.xy + push, ViewPort.xy + 0.5, ViewPort.xy + ViewPort.zw - 0.5);
    if (SceneDistance(px) < front) discard;
    return ShockScene(px);
}
)hlsl";

using CompileFunction=HRESULT(WINAPI*)(LPCVOID,SIZE_T,LPCSTR,const D3D_SHADER_MACRO*,ID3DInclude*,LPCSTR,LPCSTR,UINT,UINT,
                                       ID3DBlob**,ID3DBlob**);

bool DepthFormats(DXGI_FORMAT view,DXGI_FORMAT& resource,DXGI_FORMAT& shader) noexcept {
    switch(view) {
    case DXGI_FORMAT_D16_UNORM: resource=DXGI_FORMAT_R16_TYPELESS;shader=DXGI_FORMAT_R16_UNORM;return true;
    case DXGI_FORMAT_D24_UNORM_S8_UINT: resource=DXGI_FORMAT_R24G8_TYPELESS;shader=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;return true;
    case DXGI_FORMAT_D32_FLOAT: resource=DXGI_FORMAT_R32_TYPELESS;shader=DXGI_FORMAT_R32_FLOAT;return true;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        resource=DXGI_FORMAT_R32G8X24_TYPELESS;shader=DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;return true;
    default: return false;
    }
}

struct FrameConstants {
    float view[16],proj[16];
    float sun[4],sunColor[4],ambient[4],screen[4],fade[4];
    float haze[4],hazeColor[4];
    float heatTime[4];
    float viewport[4];
    float clouds[4],cloudMotion[4],oldView[16],oldLens[4],bounce[4][8];
};
// The HLSL cbuffer Frame: two float4x4 and twenty-four float4, the same order.
static_assert(sizeof(FrameConstants)==2*64+24*16,"FrameConstants is the HLSL cbuffer Frame");
static_assert(sizeof(FrameConstants)==Cloud12::frameBytes);
struct BatchConstants {
    std::uint32_t base,gridX,gridY,frames,kind;
    float cornerScale,uInset;
    std::uint32_t litSet;
    float litWeights[4];
    float efsFetch[16];
};
struct ShapeConstants {
    float invView[16];
    float viewRect[4];
    float flags[4];
    std::uint32_t base,pad[3];
};
static_assert(sizeof(FrameConstants)%16==0 && sizeof(BatchConstants)%16==0 && sizeof(ShapeConstants)%16==0,
              "constant buffer sizes");

struct ScopedContextState final {
    ID3D11DeviceContext1* context;
    ComPtr<ID3DDeviceContextState> previous;
    ScopedContextState(ID3D11DeviceContext1* value,ID3DDeviceContextState* state) noexcept : context(value) {
        context->SwapDeviceContextState(state,&previous);
    }
    ~ScopedContextState() noexcept { context->SwapDeviceContextState(previous.Get(),nullptr); }
    ScopedContextState(const ScopedContextState&)=delete;
    ScopedContextState& operator=(const ScopedContextState&)=delete;
};

}  // namespace

struct Renderer::Impl final {
    bool allowQueries=true;
    HMODULE compilerModule=nullptr;
    CompileFunction compile=nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext1> context1;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps[5];   // PsOurs, PsStock, PsStockLit (0xC08), PsEfs, PsStockLitA (0xA40)
    ComPtr<ID3D11BlendState> blend,blendStockAlpha,blendStockAdd,blendEfsAdd,blendEfsSubtract;
    // The trail kinds (PrepareTrails): the stock trail shaders, their vertex layout, the quads' vertex buffer and the
    // fixed triangle-list indices, xgl_transform (the identity: the quads are in world space) and xgl_user_param, the
    // efs blends as the stock applies them (SRC_ALPHA: the stock PS's output is not premultiplied) and the compares.
    ComPtr<ID3D11VertexShader> trailVs;
    ComPtr<ID3D11PixelShader> trailPs;
    ComPtr<ID3D11InputLayout> trailLayout;
    ComPtr<ID3D11Buffer> trailVertices,trailIndices,trailTransform,trailColor;
    ComPtr<ID3D11BlendState> trailBlend[3];
    ComPtr<ID3D11DepthStencilState> trailLess,trailLessEqual;
    bool trailFailed=false;
    ComPtr<ID3D11DepthStencilState> noDepth,testDepth,testDepthReversed;
    // The scene depth bound for the hardware test (read-only, no write) of the particle kinds: a view of the depth
    // target itself (the depth copy is what the shaders read).
    ComPtr<ID3D11Texture2D> testTarget;
    ComPtr<ID3D11DepthStencilView> testView;
    DXGI_FORMAT testFormat=DXGI_FORMAT_UNKNOWN;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11SamplerState> sampler,samplerWrap;
    ComPtr<ID3D11Buffer> particles,frameCb,batchCb;
    ComPtr<ID3D11ShaderResourceView> particleView;
    static constexpr int kSmallUpload=1024;
    ComPtr<ID3D11Buffer> smallParticles;
    ComPtr<ID3D11ShaderResourceView> smallParticleView;
    ComPtr<ID3D11Texture2D> flip;
    ComPtr<ID3D11ShaderResourceView> flipView;
    bool flipFailed=false;
    ComPtr<ID3D11Texture2D> depthCopy;
    ComPtr<ID3D11ShaderResourceView> depthView;
    D3D11_TEXTURE2D_DESC depthDesc{};
    DXGI_FORMAT depthViewFormat=DXGI_FORMAT_UNKNOWN;
    // GPU time: a ring of timestamp sets, read back without stalling a few frames later.
    static constexpr int kQueries=4;
    struct Timing {
        ComPtr<ID3D11Query> disjoint,begin,end,pipeline;
        // ViewParams::profile: a timestamp before each batch and one after the last; marks[k]..marks[k+1] is bucket[k]'s.
        std::vector<ComPtr<ID3D11Query>> marks;
        std::vector<ComPtr<ID3D11Query>> pipes;   // and a pipeline statistics query around each batch
        std::vector<unsigned char> bucket;
        int used=0;
        ComPtr<ID3D11Query> sootBegin,sootEnd;   // around Batch::soot
        bool soot=false,pending=false;
    };
    std::array<Timing,kQueries> timing;
    int timingNext=0;
    float gpuMs=-1.0f,sootMs=-1.0f;
    ComPtr<ID3D11Texture2D> idsOf;            // what idsView is of (ViewParams::ids)
    ComPtr<ID3D11ShaderResourceView> idsView;
    DXGI_FORMAT idsFormat=DXGI_FORMAT_UNKNOWN;
    double pixelsShaded=-1.0;   // the PS invocations of the same timed Draw
    std::array<float,Stats::kBuckets> bucketMs{-1.0f,-1.0f,-1.0f,-1.0f,-1.0f,-1.0f};
    std::array<double,Stats::kBuckets> bucketPixels{-1.0,-1.0,-1.0,-1.0,-1.0,-1.0};
    // The scene's luminance: five 16x16 blocks of the colour target copied before our draw into a ring of staging
    // textures, mapped without waiting a few frames later.
    static constexpr int kLumaRing=3,kLumaBlock=16,kLumaBlocks=5;
    struct LumaRead { ComPtr<ID3D11Texture2D> tex; bool pending=false; };
    std::array<LumaRead,kLumaRing> luma;
    int lumaNext=0;
    DXGI_FORMAT lumaFormat=DXGI_FORMAT_UNKNOWN;
    float sceneLuma=-1.0f,sceneLumaMax=-1.0f;
    std::vector<std::uint32_t> order;
    std::vector<float> keys;
    // Kind::shape: its shaders and constants, the primitives' buffer (grown to fit, never capped), and the copy of
    // the colour target a dark lens bends (made at the first lens of a Draw).
    ComPtr<ID3D11VertexShader> shapeVs;
    ComPtr<ID3D11ShaderResourceView> paleMask;
#if defined(EDF6VehicleCrew_EXPORTS)
    bool LoadPaleMask() noexcept {
        wchar_t path[MAX_PATH]{};
        if(wcscpy_s(path,ConfigPath()))return false;
        auto* dot=wcsrchr(path,L'.');
        if(!dot || wcscpy_s(dot,MAX_PATH-static_cast<std::size_t>(dot-path),L".wing41.r8"))return false;
        HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f==INVALID_HANDLE_VALUE)return false;
        constexpr DWORD bytes=256*512;
        auto* data=static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(),0,bytes));
        DWORD got=0;
        bool valid=data && GetFileSize(f,nullptr)==bytes && ReadFile(f,data,bytes,&got,nullptr) && got==bytes;
        CloseHandle(f);
        if(valid){
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=256;desc.Height=512;desc.ArraySize=1;desc.MipLevels=1;
            desc.Format=DXGI_FORMAT_R8_UNORM;desc.Usage=D3D11_USAGE_IMMUTABLE;
            desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA payload{data,256,bytes};
            ComPtr<ID3D11Texture2D> texture;
            valid=SUCCEEDED(device->CreateTexture2D(&desc,&payload,&texture)) &&
                  SUCCEEDED(device->CreateShaderResourceView(texture.Get(),nullptr,&paleMask));
        }
        if(data)HeapFree(GetProcessHeap(),0,data);
        return valid;
    }
#endif
    ComPtr<ID3D11VertexShader> hazeVs;
    ComPtr<ID3D11PixelShader> hazePs,cloudPs,rayPack;
    dxbc::Code hazeVsCode,hazePsCode,cloudCode,rayCode;
    Cloud12 cloud12;
    rays::Bridge rayBridge[2];
    ComPtr<ID3D11RenderTargetView> cloudTarget;
    ComPtr<ID3D11ShaderResourceView> cloudView;
    static constexpr UINT cloudW=Cloud12::width,cloudH=Cloud12::height;
    ComPtr<ID3D11VertexShader> heatVs;
    ComPtr<ID3D11PixelShader> heatPs;
    ComPtr<ID3D11Buffer> heatBuffer;
    ComPtr<ID3D11ShaderResourceView> heatView;
    ComPtr<ID3D11VertexShader> shockVs;
    ComPtr<ID3D11PixelShader> shockPs;
    ComPtr<ID3D11Buffer> shockBuffer;
    ComPtr<ID3D11ShaderResourceView> shockView;
    ComPtr<ID3D11PixelShader> shapePs;
    ComPtr<ID3D11Buffer> shapeBuffer,shapeCb;
    ComPtr<ID3D11ShaderResourceView> shapeView;
    int shapeCapacity=0;
    std::vector<ShapePrim> shapeStage;
    std::vector<std::uint32_t> shapeOrder;
    std::vector<float> shapeKeys;
    ComPtr<ID3D11Texture2D> sceneCopy;
    ComPtr<ID3D11ShaderResourceView> sceneView;
    D3D11_TEXTURE2D_DESC sceneDesc{};
    DXGI_FORMAT sceneFormat=DXGI_FORMAT_UNKNOWN;
    bool failed=false;
    ComputeSim sim;   // the GPU particles (made on the first Draw that wants them)
    bool burnTried=false;
    dxbc::Code burnVsCode,burnPsCode;
    ComPtr<ID3D11VertexShader> burnVs;
    ComPtr<ID3D11PixelShader> burnPs;
    ComPtr<ID3D11InputLayout> burnLayout;
    ComPtr<ID3D11Buffer> movingSoil;

#include "mech_worm_gpu.inc"
    void PrepareBurn() noexcept {
        if(!burnTried) {
            burnTried=true;
            const D3D11_INPUT_ELEMENT_DESC elem={"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
            if(Compile("BurnVs","vs_5_0",burnVsCode) && Compile("BurnPs","ps_5_0",burnPsCode) &&
               SUCCEEDED(device->CreateVertexShader(burnVsCode->GetBufferPointer(),burnVsCode->GetBufferSize(),nullptr,&burnVs)) &&
               SUCCEEDED(device->CreatePixelShader(burnPsCode->GetBufferPointer(),burnPsCode->GetBufferSize(),nullptr,&burnPs)))
                device->CreateInputLayout(&elem,1,burnVsCode->GetBufferPointer(),burnVsCode->GetBufferSize(),&burnLayout);
        }
    }
    void DrawScars(ID3D11DeviceContext* ctx,const scars::Visible& patches) {
        PrepareBurn();
        if(!burnLayout)return;
        ctx->VSSetShader(burnVs.Get(),nullptr,0);
        ctx->PSSetShader(burnPs.Get(),nullptr,0);
        ctx->IASetInputLayout(burnLayout.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->OMSetDepthStencilState(noDepth.Get(),0);
        static_assert(sizeof(scars::Vertex)==16,"POSITION is float4 (xyz, depth)");
        constexpr UINT stride=sizeof(scars::Vertex),offset=0;
        static_assert(sizeof(scars::Patch::Index)==4,"R32_UINT terrain scar indices");
        for(const auto& p:patches) {
            if(p->moving) {
                if(p->vertices.empty() || p->vertices.size()>scars::kMovingVertices)continue;
                if(!movingSoil) {
                    D3D11_BUFFER_DESC d{};
                    d.ByteWidth=stride*scars::kMovingVertices;
                    d.Usage=D3D11_USAGE_DYNAMIC;d.BindFlags=D3D11_BIND_VERTEX_BUFFER;
                    d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
                    if(FAILED(device->CreateBuffer(&d,nullptr,&movingSoil)))continue;
                }
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if(FAILED(ctx->Map(movingSoil.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))continue;
                std::memcpy(mapped.pData,p->vertices.data(),stride*p->vertices.size());
                ctx->Unmap(movingSoil.Get(),0);
                ID3D11Buffer* vb=movingSoil.Get();
                ctx->IASetVertexBuffers(0,1,&vb,&stride,&offset);
                ctx->Draw(static_cast<UINT>(p->vertices.size()),0);
                crew::coverage::Count(crew::coverage::Channel::scars,crew::coverage::Op::Draw,crew::coverage::Path::Extra11);
                continue;
            }
            if(p->vertices.empty() || p->vertices.size()>UINT_MAX/stride || p->indices.empty() ||
               p->indices.size()>UINT_MAX/sizeof(scars::Patch::Index))continue;
            if(!p->gpu || p->gpu->owner!=device.Get()) {
                auto buffer=std::make_shared<scars::Buffer>();
                D3D11_BUFFER_DESC d{};
                d.ByteWidth=static_cast<UINT>(p->vertices.size())*stride;
                d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_VERTEX_BUFFER;
                const D3D11_SUBRESOURCE_DATA data{p->vertices.data(),0,0};
                if(FAILED(device->CreateBuffer(&d,&data,&buffer->vertices)))continue;
                d.ByteWidth=static_cast<UINT>(p->indices.size()*sizeof(scars::Patch::Index));d.BindFlags=D3D11_BIND_INDEX_BUFFER;
                const D3D11_SUBRESOURCE_DATA faces{p->indices.data(),0,0};
                if(FAILED(device->CreateBuffer(&d,&faces,&buffer->indices)))continue;
                buffer->owner=device.Get();p->gpu=std::move(buffer);
            }
            ID3D11Buffer* vb=p->gpu->vertices.Get();
            ctx->IASetVertexBuffers(0,1,&vb,&stride,&offset);
            ctx->IASetIndexBuffer(p->gpu->indices.Get(),DXGI_FORMAT_R32_UINT,0);
            ctx->DrawIndexed(static_cast<UINT>(p->indices.size()),0,0);
            crew::coverage::Count(crew::coverage::Channel::scars,crew::coverage::Op::DrawIndexed,crew::coverage::Path::Extra11);
        }
        ID3D11Buffer* empty=nullptr;
        ctx->IASetVertexBuffers(0,1,&empty,&stride,&offset);
        ctx->IASetIndexBuffer(nullptr,DXGI_FORMAT_UNKNOWN,0);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->VSSetShader(vs.Get(),nullptr,0);
    }

    ~Impl() noexcept {
#ifndef EDF6_EMBED_DXBC
        hazeVsCode.Reset();hazePsCode.Reset();cloudCode.Reset();rayCode.Reset();
        burnVsCode.Reset();burnPsCode.Reset();
#endif
        if(compilerModule)FreeLibrary(compilerModule);
    }

    bool Compile(const char* entry,const char* profile,dxbc::Code& blob) noexcept {
#ifdef EDF6_EMBED_DXBC
        return dxbc::Get("gpufx",entry,profile,blob);
#else
        ComPtr<ID3DBlob> errors;
        return SUCCEEDED(compile(kShaders,sizeof(kShaders)-1,"gpufx",nullptr,nullptr,entry,profile,
            dxbc::kFlags,0,&blob,&errors));
#endif
    }

    bool Initialize(ID3D11DeviceContext* value) noexcept {
        if(!value || value->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        value->GetDevice(&device);
        if(!device || device->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0 || FAILED(value->QueryInterface(IID_PPV_ARGS(&context1))))
            return false;
        ComPtr<ID3D11Device1> device1;
        if(FAILED(device.As(&device1)))return false;
        const D3D_FEATURE_LEVEL level=device->GetFeatureLevel();
        const UINT flags=(device->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED) ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        if(FAILED(device1->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&isolated)))
            return false;
#ifndef EDF6_EMBED_DXBC
        compilerModule=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!compilerModule)return false;
        const FARPROC address=GetProcAddress(compilerModule,"D3DCompile");
        static_assert(sizeof(address)==sizeof(compile),"Windows function pointer size");
        std::memcpy(&compile,&address,sizeof(compile));
        if(!compile)return false;
#endif
        dxbc::Code vsCode;
        if(!Compile("Vs","vs_5_0",vsCode))return false;
        static constexpr const char* kPs[5]={"PsOurs","PsStock","PsStockLit","PsEfs","PsStockLitA"};
        for(int k=0;k<5;++k) {
            dxbc::Code psCode;
            if(!Compile(kPs[k],"ps_5_0",psCode) ||
               FAILED(device->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps[k])))return false;
        }
        if(FAILED(device->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs)))return false;
        {
#if defined(EDF6VehicleCrew_EXPORTS)
            Log("WING41 mask=%d",LoadPaleMask());
#endif
            dxbc::Code shapeVsCode,shapePsCode;
            if(!Compile("ShapeVs","vs_5_0",shapeVsCode) || !Compile("ShapePs","ps_5_0",shapePsCode) ||
               FAILED(device->CreateVertexShader(shapeVsCode->GetBufferPointer(),shapeVsCode->GetBufferSize(),nullptr,&shapeVs)) ||
               FAILED(device->CreatePixelShader(shapePsCode->GetBufferPointer(),shapePsCode->GetBufferSize(),nullptr,&shapePs)))return false;
        }
        {
            if(Compile("PackRays","ps_5_0",rayCode))
                device->CreatePixelShader(rayCode->GetBufferPointer(),rayCode->GetBufferSize(),nullptr,&rayPack);
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=cloudW;desc.Height=cloudH;desc.MipLevels=1;desc.ArraySize=1;
            desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;desc.SampleDesc.Count=1;
            desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> tex;
            if(!Compile("PsCloud","ps_5_0",cloudCode) ||
               FAILED(device->CreatePixelShader(cloudCode->GetBufferPointer(),cloudCode->GetBufferSize(),nullptr,&cloudPs)) ||
               FAILED(device->CreateTexture2D(&desc,nullptr,&tex)) ||
               FAILED(device->CreateRenderTargetView(tex.Get(),nullptr,&cloudTarget)) ||
               FAILED(device->CreateShaderResourceView(tex.Get(),nullptr,&cloudView)))return false;
            if(!Compile("HazeVs","vs_5_0",hazeVsCode) || !Compile("PsHaze","ps_5_0",hazePsCode) ||
               FAILED(device->CreateVertexShader(hazeVsCode->GetBufferPointer(),hazeVsCode->GetBufferSize(),nullptr,&hazeVs)) ||
               FAILED(device->CreatePixelShader(hazePsCode->GetBufferPointer(),hazePsCode->GetBufferSize(),nullptr,&hazePs)))return false;
        }
        {
            dxbc::Code heatVsCode,heatPsCode;
            if(!Compile("HeatVs","vs_5_0",heatVsCode) || !Compile("PsHeat","ps_5_0",heatPsCode) ||
               FAILED(device->CreateVertexShader(heatVsCode->GetBufferPointer(),heatVsCode->GetBufferSize(),nullptr,&heatVs)) ||
               FAILED(device->CreatePixelShader(heatPsCode->GetBufferPointer(),heatPsCode->GetBufferSize(),nullptr,&heatPs)))return false;
            D3D11_BUFFER_DESC hb{};hb.ByteWidth=static_cast<UINT>(sizeof(heat::Prim))*heat::kMostHeat;hb.Usage=D3D11_USAGE_DYNAMIC;
            hb.BindFlags=D3D11_BIND_SHADER_RESOURCE;hb.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
            hb.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;hb.StructureByteStride=sizeof(heat::Prim);
            D3D11_SHADER_RESOURCE_VIEW_DESC hv{};hv.Format=DXGI_FORMAT_UNKNOWN;hv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
            hv.Buffer.FirstElement=0;hv.Buffer.NumElements=static_cast<UINT>(heat::kMostHeat);
            if(FAILED(device->CreateBuffer(&hb,nullptr,&heatBuffer)) ||
               FAILED(device->CreateShaderResourceView(heatBuffer.Get(),&hv,&heatView)))return false;
            dxbc::Code shockVsCode,shockPsCode;
            if(!Compile("ShockVs","vs_5_0",shockVsCode) || !Compile("PsShock","ps_5_0",shockPsCode) ||
               FAILED(device->CreateVertexShader(shockVsCode->GetBufferPointer(),shockVsCode->GetBufferSize(),nullptr,&shockVs)) ||
               FAILED(device->CreatePixelShader(shockPsCode->GetBufferPointer(),shockPsCode->GetBufferSize(),nullptr,&shockPs)))return false;
            hb.ByteWidth=static_cast<UINT>(sizeof(shot::Prim))*shot::kMostSeen;hb.StructureByteStride=sizeof(shot::Prim);
            hv.Buffer.NumElements=static_cast<UINT>(shot::kMostSeen);
            if(FAILED(device->CreateBuffer(&hb,nullptr,&shockBuffer)) ||
               FAILED(device->CreateShaderResourceView(shockBuffer.Get(),&hv,&shockView)))return false;
        }
        D3D11_BLEND_DESC b{};
        auto& rt=b.RenderTarget[0];
        rt.BlendEnable=TRUE;rt.SrcBlend=D3D11_BLEND_ONE;rt.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;rt.BlendOp=D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha=D3D11_BLEND_ZERO;rt.DestBlendAlpha=D3D11_BLEND_ONE;rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED|D3D11_COLOR_WRITE_ENABLE_GREEN|D3D11_COLOR_WRITE_ENABLE_BLUE;
        // The stock blends as their states were met (GPUFX native blend log): 1 = SRC_ALPHA/INV_SRC_ALPHA, alpha ONE/ZERO
        // (our premultiplied output gives the same colour); 2 = ONE/ONE on colour and alpha. All four channels written.
        D3D11_BLEND_DESC ba=b;auto& ra=ba.RenderTarget[0];
        ra.SrcBlendAlpha=D3D11_BLEND_ONE;ra.DestBlendAlpha=D3D11_BLEND_ZERO;ra.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        D3D11_BLEND_DESC bd=ba;auto& rd=bd.RenderTarget[0];
        rd.SrcBlend=rd.DestBlend=rd.SrcBlendAlpha=rd.DestBlendAlpha=D3D11_BLEND_ONE;
        // The efs blends (the ctx table 0x10FAEE0, docs/re/gpufx-re.md): 1 SRC_ALPHA/ONE ADD, 2 SRC_ALPHA/ONE REV_SUBTRACT,
        // both with alpha ONE/ZERO; drawn premultiplied. (Its blend 0 is blendStockAlpha.)
        D3D11_BLEND_DESC be=ba;auto& re=be.RenderTarget[0];
        re.DestBlend=D3D11_BLEND_ONE;
        D3D11_BLEND_DESC bs=be;bs.RenderTarget[0].BlendOp=D3D11_BLEND_OP_REV_SUBTRACT;
        D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=FALSE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
        ds.DepthFunc=D3D11_COMPARISON_ALWAYS;
        // The stock particles' own depth state (GPUFX native depth log: test on, no write, LESS_EQUAL); GREATER_EQUAL
        // under a reversed projection.
        D3D11_DEPTH_STENCIL_DESC dt=ds;dt.DepthEnable=TRUE;dt.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        D3D11_DEPTH_STENCIL_DESC dr=dt;dr.DepthFunc=D3D11_COMPARISON_GREATER_EQUAL;
        D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;
        D3D11_SAMPLER_DESC s{};s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;s.MaxLOD=D3D11_FLOAT32_MAX;
        s.ComparisonFunc=D3D11_COMPARISON_NEVER;
        D3D11_SAMPLER_DESC sw=s;sw.AddressU=sw.AddressV=sw.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        D3D11_BUFFER_DESC pb{};pb.ByteWidth=static_cast<UINT>(sizeof(Instance))*kMaxInstances;pb.Usage=D3D11_USAGE_DYNAMIC;
        pb.BindFlags=D3D11_BIND_SHADER_RESOURCE;pb.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        pb.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;pb.StructureByteStride=sizeof(Instance);
        D3D11_BUFFER_DESC fb{};fb.ByteWidth=sizeof(FrameConstants);fb.Usage=D3D11_USAGE_DYNAMIC;
        fb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;fb.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        D3D11_BUFFER_DESC bb=fb;bb.ByteWidth=sizeof(BatchConstants);
        if(FAILED(device->CreateBlendState(&b,&blend)) || FAILED(device->CreateBlendState(&ba,&blendStockAlpha)) ||
           FAILED(device->CreateBlendState(&bd,&blendStockAdd)) || FAILED(device->CreateBlendState(&be,&blendEfsAdd)) ||
           FAILED(device->CreateBlendState(&bs,&blendEfsSubtract)) || FAILED(device->CreateDepthStencilState(&ds,&noDepth)) ||
           FAILED(device->CreateDepthStencilState(&dt,&testDepth)) || FAILED(device->CreateDepthStencilState(&dr,&testDepthReversed)) ||
           FAILED(device->CreateRasterizerState(&r,&raster)) ||
           FAILED(device->CreateSamplerState(&s,&sampler)) || FAILED(device->CreateSamplerState(&sw,&samplerWrap)) ||
           FAILED(device->CreateBuffer(&pb,nullptr,&particles)) || FAILED(device->CreateBuffer(&fb,nullptr,&frameCb)) ||
           FAILED(device->CreateBuffer(&bb,nullptr,&batchCb)))return false;
        D3D11_BUFFER_DESC sb=fb;sb.ByteWidth=sizeof(ShapeConstants);
        if(FAILED(device->CreateBuffer(&sb,nullptr,&shapeCb)))return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC pv{};pv.Format=DXGI_FORMAT_UNKNOWN;pv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        pv.Buffer.FirstElement=0;pv.Buffer.NumElements=kMaxInstances;
        if(FAILED(device->CreateShaderResourceView(particles.Get(),&pv,&particleView)))return false;
        // Most views upload only tens to hundreds of stock cards. Let WRITE_DISCARD rename
        // a 48 KiB buffer for them. The full buffer remains available even when this one fails.
        pb.ByteWidth=static_cast<UINT>(sizeof(Instance))*kSmallUpload;
        pv.Buffer.NumElements=kSmallUpload;
        if(SUCCEEDED(device->CreateBuffer(&pb,nullptr,&smallParticles)) &&
           FAILED(device->CreateShaderResourceView(smallParticles.Get(),&pv,&smallParticleView)))smallParticles.Reset();
        // This ring normally exists even without per-bucket profiling.
        // A CPU coverage launch never allocates or polls GPU counters.
        if(!crew::coverage::Requested() && allowQueries) {
            D3D11_QUERY_DESC qd{};
            for(auto& t:timing) {
                qd.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;
                if(FAILED(device->CreateQuery(&qd,&t.disjoint)))return false;
                qd.Query=D3D11_QUERY_TIMESTAMP;
                if(FAILED(device->CreateQuery(&qd,&t.begin)) || FAILED(device->CreateQuery(&qd,&t.end)) || FAILED(device->CreateQuery(&qd,&t.sootBegin)) || FAILED(device->CreateQuery(&qd,&t.sootEnd)))return false;
                qd.Query=D3D11_QUERY_PIPELINE_STATISTICS;
                if(FAILED(device->CreateQuery(&qd,&t.pipeline)))return false;
            }
        }
        order.resize(kMaxInstances);keys.resize(kMaxInstances);
        return true;
    }

    // The stock trail pipeline from its bytecode (the input layout checked against the VS's own signature by D3D).
    bool MakeTrails(const void* vsCode,std::size_t vsBytes,const void* psCode,std::size_t psBytes,const float color[4]) noexcept {
        const D3D11_INPUT_ELEMENT_DESC layout[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0x00,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0x0C,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"UV_SIZE",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0x1C,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"FRONT",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0x28,D3D11_INPUT_PER_VERTEX_DATA,0}};
        static_assert(offsetof(TrailVertex,color)==0x0C && offsetof(TrailVertex,uvSize)==0x1C && offsetof(TrailVertex,front)==0x28,
                      "the stock vertex layout");
        if(FAILED(device->CreateVertexShader(vsCode,vsBytes,nullptr,&trailVs)) ||
           FAILED(device->CreatePixelShader(psCode,psBytes,nullptr,&trailPs)) ||
           FAILED(device->CreateInputLayout(layout,4,vsCode,vsBytes,&trailLayout)))return false;
        D3D11_BUFFER_DESC vb{};vb.ByteWidth=static_cast<UINT>(sizeof(TrailQuad))*kMaxTrailQuads;vb.Usage=D3D11_USAGE_DYNAMIC;
        vb.BindFlags=D3D11_BIND_VERTEX_BUFFER;vb.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        std::vector<std::uint16_t> index;
        try { index.resize(static_cast<std::size_t>(kMaxTrailQuads)*kTrailIndices); } catch(...) { return false; }
        for(std::size_t i=0;i<index.size();++i)index[i]=TrailIndex(static_cast<int>(i));
        D3D11_BUFFER_DESC ib{};ib.ByteWidth=static_cast<UINT>(index.size()*sizeof(std::uint16_t));ib.Usage=D3D11_USAGE_IMMUTABLE;
        ib.BindFlags=D3D11_BIND_INDEX_BUFFER;
        const D3D11_SUBRESOURCE_DATA indexData{index.data(),0,0};
        const float identity[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        D3D11_BUFFER_DESC tb{};tb.ByteWidth=sizeof(identity);tb.Usage=D3D11_USAGE_IMMUTABLE;tb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        const D3D11_SUBRESOURCE_DATA identityData{identity,0,0};
        D3D11_BUFFER_DESC cb=tb;cb.ByteWidth=16;
        const D3D11_SUBRESOURCE_DATA colorData{color,0,0};
        if(FAILED(device->CreateBuffer(&vb,nullptr,&trailVertices)) || FAILED(device->CreateBuffer(&ib,&indexData,&trailIndices)) ||
           FAILED(device->CreateBuffer(&tb,&identityData,&trailTransform)) || FAILED(device->CreateBuffer(&cb,&colorData,&trailColor)))return false;
        // The ctx blend table 0x10FAEE0 as the stock applies it (docs/re/gpufx-re.md "efs"): alpha SRC_ALPHA/INV_SRC_ALPHA,
        // add SRC_ALPHA/ONE, subtract SRC_ALPHA/ONE REV_SUBTRACT; alpha ONE/ZERO ADD; all four channels written.
        for(int k=0;k<3;++k) {
            D3D11_BLEND_DESC b{};auto& rt=b.RenderTarget[0];
            rt.BlendEnable=TRUE;rt.SrcBlend=D3D11_BLEND_SRC_ALPHA;rt.DestBlend=k==0 ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_ONE;
            rt.BlendOp=k==2 ? D3D11_BLEND_OP_REV_SUBTRACT : D3D11_BLEND_OP_ADD;
            rt.SrcBlendAlpha=D3D11_BLEND_ONE;rt.DestBlendAlpha=D3D11_BLEND_ZERO;rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
            if(FAILED(device->CreateBlendState(&b,&trailBlend[k])))return false;
        }
        D3D11_DEPTH_STENCIL_DESC d{};d.DepthEnable=TRUE;d.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;d.DepthFunc=D3D11_COMPARISON_LESS;
        if(FAILED(device->CreateDepthStencilState(&d,&trailLess)))return false;
        d.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        return SUCCEEDED(device->CreateDepthStencilState(&d,&trailLessEqual));
    }
    void DropTrails() noexcept {
        trailVs.Reset();trailPs.Reset();trailLayout.Reset();trailVertices.Reset();trailIndices.Reset();trailTransform.Reset();
        trailColor.Reset();for(auto& b:trailBlend)b.Reset();trailLess.Reset();trailLessEqual.Reset();
    }

    bool PrepareTestView(ID3D11Texture2D* target,DXGI_FORMAT viewFormat) noexcept {
        if(testView && testTarget.Get()==target && testFormat==viewFormat)return true;
        testView.Reset();testTarget.Reset();
        D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.Format=viewFormat;v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        v.Flags=D3D11_DSV_READ_ONLY_DEPTH;
        if(viewFormat==DXGI_FORMAT_D24_UNORM_S8_UINT || viewFormat==DXGI_FORMAT_D32_FLOAT_S8X24_UINT)v.Flags|=D3D11_DSV_READ_ONLY_STENCIL;
        if(FAILED(device->CreateDepthStencilView(target,&v,&testView))){testView.Reset();return false;}
        testTarget=target;testFormat=viewFormat;
        return true;
    }

    // The shape buffer holding at least n primitives (doubling from kFirstShapes).
    bool PrepareShapes(int n) noexcept {
        if(shapeView && n<=shapeCapacity)return true;
        int cap=shapeCapacity>0 ? shapeCapacity : kFirstShapes;
        while(cap<n && cap<(1<<26))cap*=2;
        if(cap<n)return false;
        shapeBuffer.Reset();shapeView.Reset();shapeCapacity=0;
        D3D11_BUFFER_DESC d{};d.ByteWidth=static_cast<UINT>(sizeof(ShapePrim))*static_cast<UINT>(cap);d.Usage=D3D11_USAGE_DYNAMIC;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;d.StructureByteStride=sizeof(ShapePrim);
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=DXGI_FORMAT_UNKNOWN;v.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        v.Buffer.FirstElement=0;v.Buffer.NumElements=static_cast<UINT>(cap);
        if(FAILED(device->CreateBuffer(&d,nullptr,&shapeBuffer)) ||
           FAILED(device->CreateShaderResourceView(shapeBuffer.Get(),&v,&shapeView))){shapeBuffer.Reset();shapeView.Reset();return false;}
        shapeCapacity=cap;
        return true;
    }
    // A texture the colour target copies into (same size, format and mips), read through a view in the RTV's format.
    bool PrepareScene(const D3D11_TEXTURE2D_DESC& desc,const D3D11_RENDER_TARGET_VIEW_DESC& rtv) noexcept {
        if(sceneView && sceneDesc.Width==desc.Width && sceneDesc.Height==desc.Height && sceneDesc.Format==desc.Format &&
           sceneDesc.MipLevels==desc.MipLevels && sceneFormat==rtv.Format)return true;
        sceneCopy.Reset();sceneView.Reset();
        D3D11_TEXTURE2D_DESC d=desc;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.CPUAccessFlags=0;d.MiscFlags=0;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=rtv.Format;v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        v.Texture2D.MostDetailedMip=rtv.Texture2D.MipSlice;v.Texture2D.MipLevels=1;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&sceneCopy)) ||
           FAILED(device->CreateShaderResourceView(sceneCopy.Get(),&v,&sceneView))){sceneCopy.Reset();sceneView.Reset();return false;}
        sceneDesc=desc;sceneFormat=rtv.Format;
        return true;
    }

    bool PrepareDepth(const D3D11_TEXTURE2D_DESC& desc,DXGI_FORMAT viewFormat) noexcept {
        if(depthCopy && depthDesc.Width==desc.Width && depthDesc.Height==desc.Height && depthViewFormat==viewFormat)return true;
        wormDS.Reset();depthCopy.Reset();depthView.Reset();
        DXGI_FORMAT resource=DXGI_FORMAT_UNKNOWN,shader=DXGI_FORMAT_UNKNOWN;
        if(!DepthFormats(viewFormat,resource,shader))return false;
        D3D11_TEXTURE2D_DESC d{};d.Width=desc.Width;d.Height=desc.Height;d.MipLevels=d.ArraySize=1;d.Format=resource;
        d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=shader;v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;v.Texture2D.MipLevels=1;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&depthCopy)) ||
           FAILED(device->CreateShaderResourceView(depthCopy.Get(),&v,&depthView))) {depthCopy.Reset();depthView.Reset();return false;}
        depthDesc=desc;depthViewFormat=viewFormat;
        return true;
    }

    // The scene's ids, read where they are: nothing writes that target between the opaque pass and the view's end.
    ID3D11ShaderResourceView* Ids(ID3D11Texture2D* texture,DXGI_FORMAT format,const D3D11_TEXTURE2D_DESC& scene) noexcept {
        if(texture==idsOf.Get() && format==idsFormat)return idsView.Get();
        idsOf=texture;idsFormat=format;idsView.Reset();
        if(!texture)return nullptr;
        D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
        if(d.Width!=scene.Width || d.Height!=scene.Height || d.SampleDesc.Count!=1 || !(d.BindFlags&D3D11_BIND_SHADER_RESOURCE))return nullptr;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=format;v.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;v.Texture2D.MipLevels=1;
        if(FAILED(device->CreateShaderResourceView(texture,&v,&idsView)))idsView.Reset();
        return idsView.Get();
    }

    void ResolveTiming(ID3D11DeviceContext* ctx) noexcept {
        for(auto& t:timing) {
            if(!t.pending)continue;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
            UINT64 a=0,b=0;
            if(ctx->GetData(t.disjoint.Get(),&dj,sizeof(dj),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
               ctx->GetData(t.begin.Get(),&a,sizeof(a),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
               ctx->GetData(t.end.Get(),&b,sizeof(b),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)continue;
            D3D11_QUERY_DATA_PIPELINE_STATISTICS pipe{};
            if(ctx->GetData(t.pipeline.Get(),&pipe,sizeof(pipe),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)continue;
            std::array<double,Stats::kBuckets> sum{},px{};
            bool marksReady=true;
            UINT64 prev=0;
            for(int k=0;k<t.used && marksReady;++k) {
                UINT64 m=0;
                if(ctx->GetData(t.marks[static_cast<std::size_t>(k)].Get(),&m,sizeof(m),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK){marksReady=false;break;}
                if(k>0 && m>=prev && dj.Frequency)sum[t.bucket[static_cast<std::size_t>(k-1)]]+=static_cast<double>(m-prev)*1000.0/static_cast<double>(dj.Frequency);
                prev=m;
                if(k+1<t.used) {
                    D3D11_QUERY_DATA_PIPELINE_STATISTICS one{};
                    if(ctx->GetData(t.pipes[static_cast<std::size_t>(k)].Get(),&one,sizeof(one),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK){marksReady=false;break;}
                    px[t.bucket[static_cast<std::size_t>(k)]]+=static_cast<double>(one.PSInvocations);
                }
            }
            if(!marksReady)continue;
            if(t.soot) {
                UINT64 from=0,to=0;
                if(ctx->GetData(t.sootBegin.Get(),&from,sizeof(from),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
                   ctx->GetData(t.sootEnd.Get(),&to,sizeof(to),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)continue;
                if(!dj.Disjoint && dj.Frequency && to>=from)sootMs=static_cast<float>(static_cast<double>(to-from)*1000.0/static_cast<double>(dj.Frequency));
            }
            t.pending=false;
            if(t.used>1 && !dj.Disjoint)for(int k=0;k<Stats::kBuckets;++k)bucketMs[static_cast<std::size_t>(k)]=static_cast<float>(sum[static_cast<std::size_t>(k)]);
            if(t.used>1)bucketPixels=px;
            if(!dj.Disjoint && dj.Frequency && b>=a)gpuMs=static_cast<float>(static_cast<double>(b-a)*1000.0/static_cast<double>(dj.Frequency));
            pixelsShaded=static_cast<double>(pipe.PSInvocations);
        }
    }

    static float Half(std::uint16_t h) noexcept {
        const std::uint32_t sign=(h&0x8000u)<<16,exp=(h>>10)&0x1Fu,man=h&0x3FFu;
        std::uint32_t bits;
        if(exp==0)return (sign ? -1.0f : 1.0f)*static_cast<float>(man)*(1.0f/16777216.0f);
        if(exp==31)bits=sign|0x7F800000u|(man<<13);
        else bits=sign|((exp+112u)<<23)|(man<<13);
        float f;std::memcpy(&f,&bits,sizeof(f));return f;
    }
    // Reads back finished luminance copies (never waits), then copies this frame's blocks if a ring slot is free.
    void SampleLuma(ID3D11DeviceContext* ctx,ID3D11Texture2D* color,const D3D11_TEXTURE2D_DESC& cd,const D3D11_VIEWPORT& vp) noexcept {
        if(cd.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT && cd.Format!=DXGI_FORMAT_R16G16B16A16_TYPELESS)return;
        if(lumaFormat!=cd.Format){for(auto& l:luma){l.tex.Reset();l.pending=false;}lumaFormat=cd.Format;}
        for(auto& l:luma) {
            if(!l.pending)continue;
            D3D11_MAPPED_SUBRESOURCE m{};
            if(ctx->Map(l.tex.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m)!=S_OK)continue;
            float block[kLumaBlocks];
            for(int k=0;k<kLumaBlocks;++k) {
                double sum=0.0;
                for(int y=0;y<kLumaBlock;++y) {
                    const auto* row=reinterpret_cast<const std::uint16_t*>(static_cast<const unsigned char*>(m.pData)+static_cast<std::size_t>(y)*m.RowPitch)+
                        static_cast<std::size_t>(k)*kLumaBlock*4;
                    for(int x=0;x<kLumaBlock;++x) {
                        const float r=Half(row[x*4]),g=Half(row[x*4+1]),b=Half(row[x*4+2]);
                        const float lum=0.2126f*r+0.7152f*g+0.0722f*b;
                        sum+=std::isfinite(lum) && lum>0.0f ? lum : 0.0;
                    }
                }
                block[k]=static_cast<float>(sum/(kLumaBlock*kLumaBlock));
            }
            ctx->Unmap(l.tex.Get(),0);
            l.pending=false;
            std::sort(block,block+kLumaBlocks);
            sceneLuma=block[kLumaBlocks/2];sceneLumaMax=block[kLumaBlocks-1];
        }
        LumaRead& l=luma[static_cast<std::size_t>(lumaNext)];
        if(l.pending)return;
        if(!l.tex) {
            D3D11_TEXTURE2D_DESC d{};d.Width=kLumaBlock*kLumaBlocks;d.Height=kLumaBlock;d.MipLevels=d.ArraySize=1;d.Format=cd.Format;
            d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device->CreateTexture2D(&d,nullptr,&l.tex)))return;
        }
        // Centre, left, right, above and below the centre of the view's rectangle (sky and ground alike: the median).
        const float fx[kLumaBlocks]={0.5f,0.25f,0.75f,0.5f,0.5f},fy[kLumaBlocks]={0.5f,0.55f,0.55f,0.3f,0.75f};
        for(int k=0;k<kLumaBlocks;++k) {
            const float cx=vp.TopLeftX+vp.Width*fx[k],cy=vp.TopLeftY+vp.Height*fy[k];
            const UINT x0=static_cast<UINT>((std::max)(0.0f,(std::min)(cx-kLumaBlock*0.5f,static_cast<float>(cd.Width-kLumaBlock))));
            const UINT y0=static_cast<UINT>((std::max)(0.0f,(std::min)(cy-kLumaBlock*0.5f,static_cast<float>(cd.Height-kLumaBlock))));
            const D3D11_BOX box{x0,y0,0,x0+kLumaBlock,y0+kLumaBlock,1};
            crew::coverage::Host11(crew::coverage::HostStage::effects,ctx).CopySubresourceRegion(l.tex.Get(),0,static_cast<UINT>(k*kLumaBlock),0,0,color,0,&box);
        }
        l.pending=true;
        lumaNext=(lumaNext+1)%kLumaRing;
    }

    // The flipbook texture with its mips (the tiles keep 2 px of clear border: mips 0..4 never bleed between frames).
    void PrepareFlipbook(ID3D11DeviceContext* ctx,const std::vector<std::uint8_t>& flipPixels) noexcept {
        if(flipView || flipFailed || flipPixels.empty())return;
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=kFlipSide;d.MipLevels=5;d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&flip)) || FAILED(device->CreateShaderResourceView(flip.Get(),nullptr,&flipView))) {
            flip.Reset();flipView.Reset();flipFailed=true;return;
        }
        crew::coverage::Host11(crew::coverage::HostStage::effects,ctx).UpdateSubresource(flip.Get(),0,nullptr,flipPixels.data(),kFlipSide*4,0);
        ctx->GenerateMips(flipView.Get());
    }
};

Renderer::Renderer() noexcept=default;
Renderer::Renderer(TimingMode mode) noexcept:allowQueries_(mode==TimingMode::normal) {}
Renderer::~Renderer() noexcept {
    // Never wait on driver threads under the loader lock. A forced DLL
    // unload without a prior Reset leaves live resources to process teardown.
    if(rays::moduleDetaching.load(std::memory_order_acquire))(void)impl_.release();
}

void Renderer::SetFlipbook(const std::uint8_t* rgba) noexcept {
    if(!rgba || (impl_ && impl_->flipView))return;
    try { flipPixels_.assign(rgba,rgba+static_cast<std::size_t>(kFlipSide)*kFlipSide*4); }
    catch(...) { return; }
}

void Renderer::TakeFlipbook(std::vector<std::uint8_t>& pixels) noexcept {
    if(pixels.size()==static_cast<std::size_t>(kFlipSide)*kFlipSide*4 && !(impl_ && impl_->flipView))
        flipPixels_.swap(pixels);
}

void Renderer::Reset() noexcept {
    if(impl_)impl_->cloud12.ReleaseDevice(impl_->context.Get());
    impl_.reset();
}
void Renderer::RetireCloudScene(ID3D11DeviceContext* context) noexcept {
    Cloud12::Collect(context);
    if(impl_ && impl_->context.Get()==context)impl_->cloud12.RetireScene(context);
}
void Renderer::RetireRayScene(bool changed) noexcept {
    if(impl_)for(auto& bridge:impl_->rayBridge)bridge.RetireScene(changed);
}

const char* Renderer::EnsureContext(ID3D11DeviceContext* context) noexcept {
    // A deferred context is not a device change. Keep the live immediate pipeline intact.
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return "not an immediate context";
    if(impl_ && impl_->context.Get()==context)return impl_->failed ? "initialisation failed earlier" : nullptr;
    if(impl_)impl_->cloud12.ReleaseDevice(impl_->context.Get());
    impl_.reset(new(std::nothrow) Impl);
    if(!impl_)return "out of memory";
    // Remember even a failed attempt, but only for this device's immediate context.
    impl_->context=context;
    impl_->allowQueries=allowQueries_;
    impl_->failed=!impl_->Initialize(context);
    return impl_->failed ? "initialisation failed" : nullptr;
}

bool Renderer::PrepareTrails(ID3D11DeviceContext* context,const void* vs,std::size_t vsBytes,const void* ps,std::size_t psBytes,
                             const float color[4]) noexcept {
    if(!context || !vs || !ps || !color)return false;
    if(EnsureContext(context))return false;
    Impl& s=*impl_;
    if(s.trailVs)return true;
    if(s.trailFailed)return false;
    if(s.MakeTrails(vs,vsBytes,ps,psBytes,color))return true;
    s.DropTrails();s.trailFailed=true;
    return false;
}

bool Renderer::TrailsReady() const noexcept { return impl_ && impl_->trailVs; }
ID3D11ShaderResourceView* Renderer::RayInput(unsigned eye) const noexcept {
    return impl_ && eye<2 ? impl_->rayBridge[eye].Input() : nullptr;
}

bool Renderer::Draw(ID3D11DeviceContext* context,ID3D11Texture2D* depth,unsigned depthViewFormat,const ViewParams& view,
                    const Batch* batches,int count,Stats* stats) noexcept {
    Stats local{};
    Stats& st=stats ? *stats : local;
    st=Stats{};
    auto refuse=[&st](const char* why){st.refused=why;return false;};
    if(!context || !depth)return refuse("no context or depth");
    if(const char* why=EnsureContext(context))return refuse(why);
    Impl& s=*impl_;
    const crew::gputime::Scope gpuEffects(crew::gputime::Phase::effects);
    // The bound colour target: exactly one 2D single-sample RTV.
    std::array<ID3D11RenderTargetView*,kTargets> raw{};
    ComPtr<ID3D11DepthStencilView> boundDepth;
    context->OMGetRenderTargets(kTargets,raw.data(),&boundDepth);
    std::array<ComPtr<ID3D11RenderTargetView>,kTargets> targets;
    for(UINT i=0;i<kTargets;++i)targets[i].Attach(raw[i]);
    if(!targets[0])return refuse("no colour target bound");
    for(UINT i=1;i<kTargets;++i)if(targets[i])return refuse("several colour targets bound");
    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
    targets[0]->GetDesc(&rtvDesc);
    ComPtr<ID3D11Resource> colorResource;
    ComPtr<ID3D11Texture2D> color;
    targets[0]->GetResource(&colorResource);
    if(FAILED(colorResource.As(&color)))return refuse("colour target is not a 2D texture");
    D3D11_TEXTURE2D_DESC cd{};color->GetDesc(&cd);
    D3D11_TEXTURE2D_DESC dd{};depth->GetDesc(&dd);
    st.width=cd.Width;st.height=cd.Height;st.colorFormat=static_cast<unsigned>(rtvDesc.Format);
    st.depthFormat=depthViewFormat;st.samples=cd.SampleDesc.Count;
    if(rtvDesc.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || cd.SampleDesc.Count!=1)return refuse("colour target multisampled or not 2D");
    if(dd.SampleDesc.Count!=1 || dd.MipLevels!=1 || dd.ArraySize!=1)return refuse("depth multisampled or layered");
    if(dd.Width!=cd.Width || dd.Height!=cd.Height)return refuse("depth and colour differ in size");
    const bool volume=view.cloud[2]>0.f;
    const bool fullHdr=rtvDesc.Format==DXGI_FORMAT_R16G16B16A16_FLOAT && !rtvDesc.Texture2D.MipSlice;
    // A clear sky still needs depth for GI, fog and ray inputs. Do not
    // rasterize an empty cloud or require one to perform a native pack.
    const bool wantScene=volume || (fullHdr && (view.nativeRayPack || (view.nativeScars && view.scars &&
        !view.scars->empty()) || (view.nativeAtmosphere && (view.cloud[2]!=0.f || view.bounceCount ||
        (view.haze[0]>0 && view.haze[3]>0)))));
    const bool nativeCloud=view.nativeCloud && wantScene &&
        s.cloud12.Prepare(context,dd.Width,dd.Height,depthViewFormat,
                          s.hazeVsCode->GetBufferPointer(),s.hazeVsCode->GetBufferSize(),
                          s.cloudCode->GetBufferPointer(),s.cloudCode->GetBufferSize(),st.cloud12Failure);
    // A worm writes its self-occlusion to a DSV. Only that case needs a
    // second copy before DX12 can read the final depth for this view.
    const bool wormDepth=nativeCloud && worm::Active();
    const bool sharedDepth=nativeCloud && !wormDepth;
    if(sharedDepth) {
        if(s.depthCopy){s.wormDS.Reset();s.depthView.Reset();s.depthCopy.Reset();}
    } else if(!s.PrepareDepth(dd,static_cast<DXGI_FORMAT>(depthViewFormat)))return refuse("depth format unsupported");
    if(!s.PrepareTestView(depth,static_cast<DXGI_FORMAT>(depthViewFormat)))return refuse("depth test view failed");
    UINT viewports=1;
    D3D11_VIEWPORT vp{};
    context->RSGetViewports(&viewports,&vp);
    if(viewports==0 || !(vp.Width>0.0f) || !(vp.Height>0.0f))
        vp=D3D11_VIEWPORT{0.0f,0.0f,static_cast<float>(cd.Width),static_cast<float>(cd.Height),0.0f,1.0f};
    st.viewport[0]=vp.TopLeftX;st.viewport[1]=vp.TopLeftY;st.viewport[2]=vp.Width;st.viewport[3]=vp.Height;
    if(!crew::coverage::Requested() && s.allowQueries)s.ResolveTiming(context);
    st.sootMs=s.sootMs;st.gpuMs=s.gpuMs;st.pixelsShaded=s.pixelsShaded;
    for(int k=0;k<Stats::kBuckets;++k){st.bucketMs[k]=s.bucketMs[static_cast<std::size_t>(k)];st.bucketPixels[k]=s.bucketPixels[static_cast<std::size_t>(k)];}
    if(cd.Width>=Impl::kLumaBlock && cd.Height>=Impl::kLumaBlock)s.SampleLuma(context,color.Get(),cd,vp);
    st.sceneLuma=s.sceneLuma;st.sceneLumaMax=s.sceneLumaMax;

    // Upload every batch, each sorted back to front under this view.
    st.lookNegZ=view.proj[11]<0.0f;
    st.reversed=ReversedDepth(view.proj,st.lookNegZ);
    struct Range { int base,count; };
    std::array<Range,kMaxBatches> ranges{};
    if(count>static_cast<int>(ranges.size()))count=static_cast<int>(ranges.size());
    D3D11_MAPPED_SUBRESOURCE map{};
    int total=0;
    bool anyTrail=false,anyShape=false;
    int gpuBatch=-1;   // the first GPU particle batch (one a Draw: its instances are this view's, sorted once)
    for(int b=0;b<count;++b) {
        const Batch& batch=batches[b];
        if(batch.gpu) {
            const bool take=batch.kind==Kind::smoke && gpuBatch<0;
            if(take)gpuBatch=b;
            ranges[b]={0,take ? 1 : 0};
            continue;
        }
        if(IsTrail(batch.kind)){ranges[b]={0,0};anyTrail=anyTrail || (batch.trail && batch.count>0);continue;}
        if(batch.kind==Kind::shape){ranges[b]={0,0};anyShape=anyShape || (batch.shapes && batch.count>0);continue;}
        int n=batch.instances ? batch.count : 0;
        if(n>kMaxInstances-total)n=kMaxInstances-total;
        if(n<0)n=0;
        const bool efs=IsEfs(batch.kind);
        if(efs)n&=~1;   // whole quads (instance pairs), in the stock order
        ranges[b]={total,n};
        total+=n;
    }
    ID3D11ShaderResourceView* pv=s.particleView.Get();
    if(total) {
        ID3D11Buffer* upload=s.particles.Get();
        if(total<=Impl::kSmallUpload && s.smallParticleView &&
           SUCCEEDED(context->Map(s.smallParticles.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))) {
            upload=s.smallParticles.Get();pv=s.smallParticleView.Get();
            st.uploadCapacity=Impl::kSmallUpload;
        } else {
            if(FAILED(context->Map(upload,0,D3D11_MAP_WRITE_DISCARD,0,&map)))return refuse("particle buffer map failed");
            st.uploadCapacity=kMaxInstances;
        }
        st.uploadInstances=total;
        for(int b=0;b<count;++b) {
            const Batch& batch=batches[b];
            const int n=ranges[b].count;
            if(!n || batch.gpu)continue;
            auto* out=static_cast<Instance*>(map.pData)+ranges[b].base;
            if(batch.sorted && !IsEfs(batch.kind)) {
                SortBackToFront(batch.instances,n,view.view,st.lookNegZ,s.order.data(),s.keys.data());
                for(int i=0;i<n;++i)out[i]=batch.instances[s.order[i]];
            } else {
                std::memcpy(out,batch.instances,sizeof(Instance)*static_cast<std::size_t>(n));
            }
        }
        context->Unmap(upload,0);
    }
    // The trail quads, in the batches' order (a batch's range in quads).
    if(anyTrail && s.trailVs && view.trailSystem) {
        if(FAILED(context->Map(s.trailVertices.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map)))return refuse("trail buffer map failed");
        auto* quads=static_cast<TrailQuad*>(map.pData);
        int used=0;
        for(int b=0;b<count;++b) {
            const Batch& batch=batches[b];
            if(!IsTrail(batch.kind) || !batch.trail)continue;
            int n=batch.count;
            if(n>kMaxTrailQuads-used)n=kMaxTrailQuads-used;
            if(n<=0)continue;
            ranges[b]={used,n};
            std::memcpy(quads+used,batch.trail,sizeof(TrailQuad)*static_cast<std::size_t>(n));
            used+=n;
        }
        context->Unmap(s.trailVertices.Get(),0);
    }
    // The shapes, every one (no cap): each batch's range in primitives, sorted back to front (stable) when asked.
    bool shapesReady=false,lensWanted=false;
    if(anyShape && s.shapeVs) {
        int want=0;
        for(int b=0;b<count;++b)if(batches[b].kind==Kind::shape && batches[b].shapes && batches[b].count>0)want+=batches[b].count;
        if(want>0 && s.PrepareShapes(want) && SUCCEEDED(context->Map(s.shapeBuffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))) {
            auto* prims=static_cast<ShapePrim*>(map.pData);
            int used=0;
            bool ok=true;
            for(int b=0;b<count && ok;++b) {
                const Batch& batch=batches[b];
                if(batch.kind!=Kind::shape || !batch.shapes || batch.count<=0)continue;
                const int n=batch.count;
                ranges[b]={used,n};
                if(batch.sorted) {
                    try { s.shapeOrder.resize(static_cast<std::size_t>(n));s.shapeKeys.resize(static_cast<std::size_t>(n)); }
                    catch(...) { ok=false;break; }
                    for(int i=0;i<n;++i) {
                        const float* q=batch.shapes[i].pos;
                        const float z=q[0]*view.view[2]+q[1]*view.view[6]+q[2]*view.view[10]+view.view[14];
                        // The rewind is the final world overlay, even when the weak point is far away.
                        s.shapeKeys[static_cast<std::size_t>(i)]=batch.shapes[i].type==static_cast<std::uint32_t>(ShapeType::history)
                            ? -1.e30f : (st.lookNegZ ? -z : z);   // the distance ahead
                        s.shapeOrder[static_cast<std::size_t>(i)]=static_cast<std::uint32_t>(i);
                    }
                    const float* keys=s.shapeKeys.data();
                    std::stable_sort(s.shapeOrder.begin(),s.shapeOrder.end(),
                                     [keys](std::uint32_t a,std::uint32_t c) noexcept { return keys[a]>keys[c]; });
                    for(int i=0;i<n;++i)prims[used+i]=batch.shapes[s.shapeOrder[static_cast<std::size_t>(i)]];
                } else {
                    std::memcpy(prims+used,batch.shapes,sizeof(ShapePrim)*static_cast<std::size_t>(n));
                }
                for(int i=0;i<n && !lensWanted;++i)lensWanted=batch.shapes[i].type==static_cast<std::uint32_t>(ShapeType::darkLens) ||
                    (batch.shapes[i].type==static_cast<std::uint32_t>(ShapeType::liquid) && batch.shapes[i].p[0]>0.f) ||
                    (batch.shapes[i].type==static_cast<std::uint32_t>(ShapeType::history) && batch.shapes[i].p[1]>=0);
                used+=n;
            }
            context->Unmap(s.shapeBuffer.Get(),0);
            shapesReady=ok;
        }
        if(!shapesReady)for(int b=0;b<count;++b)if(batches[b].kind==Kind::shape)ranges[b]={0,0};
    }
    // The lens bends the scene's own colour when the colour target can be copied and read (else its approximation).
    const bool sceneReadable=shapesReady && lensWanted && s.PrepareScene(cd,rtvDesc);
    ShapeConstants sc{};
    if(shapesReady) {
        if(!shapes::Invert4(view.view,sc.invView))for(int k=0;k<16;++k)sc.invView[k]=k%5==0 ? 1.0f : 0.0f;
        sc.viewRect[0]=vp.TopLeftX;sc.viewRect[1]=vp.TopLeftY;sc.viewRect[2]=vp.Width;sc.viewRect[3]=vp.Height;
    }

    FrameConstants f{};
    std::memcpy(f.view,view.view,sizeof(f.view));std::memcpy(f.proj,view.proj,sizeof(f.proj));
    float sx=view.sunWorld[0],sy=view.sunWorld[1],sz=view.sunWorld[2];
    // Direction into view space (w = 0: rotation only), normalised.
    float vx=sx*view.view[0]+sy*view.view[4]+sz*view.view[8];
    float vy=sx*view.view[1]+sy*view.view[5]+sz*view.view[9];
    float vz=sx*view.view[2]+sy*view.view[6]+sz*view.view[10];
    const float len=std::sqrt(vx*vx+vy*vy+vz*vz);
    if(len>1e-6f){vx/=len;vy/=len;vz/=len;}
    f.sun[0]=vx;f.sun[1]=vy;f.sun[2]=vz;
    std::memcpy(f.sunColor,view.sunColor,12);f.sunColor[3]=view.exposure;
    std::memcpy(f.ambient,view.ambient,12);f.ambient[3]=1.5f;
    f.fade[0]=view.fadeMul;f.fade[1]=view.fadeAdd;
    f.fade[2]=depthViewFormat==DXGI_FORMAT_D24_UNORM_S8_UINT ? 16777215.0f : 0.0f;
    f.screen[0]=static_cast<float>(cd.Width);f.screen[1]=static_cast<float>(cd.Height);
    f.screen[2]=1.0f/f.screen[0];f.screen[3]=1.0f/f.screen[1];
    std::memcpy(f.haze,view.haze,sizeof(f.haze));std::memcpy(f.hazeColor,view.hazeColor,12);
    f.heatTime[0]=view.clock;
    const unsigned bounceCount=(std::min)(4u,view.bounceCount);
    f.heatTime[3]=static_cast<float>(bounceCount);
    for(unsigned j=0;j<bounceCount;++j) {
        const float* src=view.bounce[j];
        for(unsigned k=0;k<3;++k)f.bounce[j][k]=src[0]*view.view[k]+src[1]*view.view[4+k]+
            src[2]*view.view[8+k]+view.view[12+k];
        std::memcpy(f.bounce[j]+3,src+3,5*sizeof(float));
    }
    f.heatTime[1]=1.f/s.cloudW;f.heatTime[2]=1.f/s.cloudH;
    std::memcpy(f.clouds,view.cloud,sizeof(f.clouds));
    std::memcpy(f.cloudMotion,view.cloudMotion,sizeof(f.cloudMotion));
    f.viewport[0]=vp.TopLeftX;f.viewport[1]=vp.TopLeftY;f.viewport[2]=vp.Width;f.viewport[3]=vp.Height;
    if(FAILED(context->Map(s.frameCb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map)))return refuse("constant map failed");
    std::memcpy(map.pData,&f,sizeof(f));
    context->Unmap(s.frameCb.Get(),0);

    Impl::Timing& timing=s.timing[static_cast<std::size_t>(s.timingNext)];
    const bool timed=!crew::coverage::Requested() && s.allowQueries && !timing.pending;
    if(timed){timing.used=0;timing.soot=false;}
    const bool profiled=timed && view.profile && [&]() noexcept {
        // A mark a batch, one before the GPU particles' compute and the last one after.
        if(timing.marks.size()==static_cast<std::size_t>(kMaxBatches+2))return true;
        try { timing.marks.resize(kMaxBatches+2);timing.pipes.resize(kMaxBatches+2);timing.bucket.resize(kMaxBatches+2); } catch(...) { timing.marks.clear();return false; }
        D3D11_QUERY_DESC md{};md.Query=D3D11_QUERY_TIMESTAMP;
        for(auto& m:timing.marks)if(FAILED(s.device->CreateQuery(&md,&m))){timing.marks.clear();return false;}
        md.Query=D3D11_QUERY_PIPELINE_STATISTICS;
        for(auto& p:timing.pipes)if(FAILED(s.device->CreateQuery(&md,&p))){timing.marks.clear();return false;}
        return true;
    }();
    if(timed) {
        context->Begin(timing.disjoint.Get());
        context->End(timing.begin.Get());
        context->Begin(timing.pipeline.Get());
    }
    {
        ScopedContextState restore(s.context1.Get(),s.isolated.Get());
        context->ClearState();
        // The GPU particles first (compute only, every binding undone before the draws below).
        bool gpuReady=false;
        if(view.sim || gpuBatch>=0) {
            if(s.sim.Init(s.device.Get(),s.compile)) {
                if(view.sim)st.simulated=s.sim.Simulate(context,*view.sim);
                st.air=s.sim.Reading();   // false: the records kept for the next Draw
                if(gpuBatch>=0) {
                    const auto prepare=[&]() noexcept {
                        gpuReady=s.sim.Prepare(context,view.view,view.proj,st.lookNegZ,batches[gpuBatch].fillBudget);
                    };
                    // Timed in ours (bucket 0) like a draw: a mark before, the pipeline statistics around it.
                    ID3D11Query* const pipe=profiled ? timing.pipes[static_cast<std::size_t>(timing.used)].Get() : nullptr;
                    if(profiled) {
                        timing.bucket[static_cast<std::size_t>(timing.used)]=0;
                        context->End(timing.marks[static_cast<std::size_t>(timing.used++)].Get());
                        context->Begin(pipe);
                    }
                    prepare();
                    if(pipe)context->End(pipe);
                }
                st.gpuSlots=s.sim.HighWater();
            } else {
                st.simRefused=s.sim.Failure();
            }
        }
        s.PrepareFlipbook(context,flipPixels_);
        crew::coverage::Host11(crew::coverage::HostStage::effects,context).CopyResource(sharedDepth ? s.cloud12.Depth() : s.depthCopy.Get(),depth);
        ID3D11RenderTargetView* target=targets[0].Get();
        context->OMSetRenderTargets(1,&target,s.testView.Get());
        context->OMSetBlendState(s.blend.Get(),nullptr,0xFFFFFFFFu);
        // The particle kinds: the hardware test against the scene depth (a camera-facing card behind the scene has a
        // soft fade of 0 there anyway; the test only lets the GPU drop those pixels before shading them). The efs
        // kinds test per instance in their PS (their compare is the stock draw's own).
        ID3D11DepthStencilState* const tested=st.reversed ? s.testDepthReversed.Get() : s.testDepth.Get();
        ID3D11DepthStencilState* depthBound=nullptr;
        context->RSSetState(s.raster.Get());
        context->RSSetViewports(1,&vp);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->VSSetShader(s.vs.Get(),nullptr,0);
        ID3D11PixelShader* psBound=nullptr;
        ID3D11Buffer* cbs[]={s.frameCb.Get(),s.batchCb.Get()};
        context->VSSetConstantBuffers(0,2,cbs);
        context->PSSetConstantBuffers(0,2,cbs);
        context->VSSetShaderResources(0,1,&pv);
        if(nativeCloud ? wormDepth : worm::Active())s.DrawWorm(context,target,st.reversed);
        if(wormDepth)crew::coverage::Host11(crew::coverage::HostStage::effects,context).CopyResource(s.cloud12.Depth(),s.depthCopy.Get());
        // Only a shared HDR target can join the same queue submission.
        // Keep the stock path intact if the PSO, geometry or alias fails.
        const bool scarsHere=view.scars && !view.scars->empty();
        Cloud12::Ground ground{};
        if(view.nativeScars && scarsHere && view.nativeCloud && wantScene) {
            if(!nativeCloud)st.scars12Failure=st.cloud12Failure;
            else {
                s.PrepareBurn();
                if(!s.burnLayout || rtvDesc.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT || rtvDesc.Texture2D.MipSlice!=0)
                    st.scars12Failure="DX12 ground input";
                else {
                    ground.colour=color.Get();ground.patches=view.scars;ground.viewport=f.viewport;
                    ground.minDepth=vp.MinDepth;ground.maxDepth=vp.MaxDepth;
                    ground.vs=s.burnVsCode->GetBufferPointer();ground.vsBytes=s.burnVsCode->GetBufferSize();
                    ground.ps=s.burnPsCode->GetBufferPointer();ground.psBytes=s.burnPsCode->GetBufferSize();
                }
            }
        }
        const bool raysHere=view.rayMode && view.eyeIndex<2 && s.rayPack && std::abs(view.proj[11])>.5f;
        const bool joinPack=nativeCloud && view.nativeRayPack && raysHere &&
            rtvDesc.Format==DXGI_FORMAT_R16G16B16A16_FLOAT && !rtvDesc.Texture2D.MipSlice;
        bool cloudSubmitted=false,hostPack=false;
        scene12::Packed packedByGraphics{};
        ID3D11ShaderResourceView* cloudResult=nullptr;
        auto submitCloud=[&](ID3D12Resource* destination) noexcept {
            Cloud12::RayPack pack{};
            if(destination) {
                static_assert(rays::kWidth==Cloud12::width && rays::kHeight==Cloud12::height);
                pack.colour=color.Get();pack.destination=destination;
                pack.vs=s.hazeVsCode->GetBufferPointer();pack.vsBytes=s.hazeVsCode->GetBufferSize();
                pack.ps=s.rayCode->GetBufferPointer();pack.psBytes=s.rayCode->GetBufferSize();
            }
            if(ground.colour || destination)context->OMSetRenderTargets(0,nullptr,nullptr);
            cloudSubmitted=s.cloud12.Submit(&f,st.cloud12Failure,ground.colour ? &ground : nullptr,
                                            destination ? &pack : nullptr,volume);
            if(cloudSubmitted)packedByGraphics=pack.completion;
            // A valid native pack signals DXR directly. A host pack,
            // terrain replay or depth read must see completed writes first.
            if(cloudSubmitted && !pack.drawn && ground.drawn)
                cloudResult=s.cloud12.Acquire(st.cloud12Failure);
            if(ground.colour) {
                st.scars12Drawn=ground.drawn;
                st.scars12Failure=ground.failure ? ground.failure : st.cloud12Failure;
            }
            if(destination) {
                st.ray12Packed=cloudSubmitted && pack.drawn && packedByGraphics.Describes(destination);
                st.ray12Failure=pack.failure ? pack.failure : st.cloud12Failure;
            }
            if(ground.colour || destination)context->OMSetRenderTargets(1,&target,s.testView.Get());
        };
        if(nativeCloud && !joinPack)submitCloud(nullptr);
        ID3D11ShaderResourceView* dv=sharedDepth ? s.cloud12.DepthView() : s.depthView.Get();
        context->PSSetShaderResources(2,1,&dv);
        if(scarsHere && !ground.drawn && !(joinPack && ground.colour))s.DrawScars(context,*view.scars);
        // Pack the opaque scene and queue DXR on the same adapter. Read
        // the most recent finished sample, never pause for the async path.
        if(!view.rayMode && view.eyeIndex<2)s.rayBridge[view.eyeIndex].CancelStartup();
        if(raysHere) {
            const crew::gputime::Scope gpuRays(crew::gputime::Phase::rays);
            auto& bridge=s.rayBridge[view.eyeIndex];
            // Exactly one existing Prepare per eye. A pending build or a
            // busy ring never forces a slot or changes the history policy.
            auto* packed=bridge.Prepare(context);
            st.rayStatus=packed ? rays::Composition::noInput :
                         bridge.Failure() ? rays::Composition::prepareFailed :
                         bridge.Error()==S_FALSE ? rays::Composition::startup : rays::Composition::busy;
            if(joinPack) {
                submitCloud(packed ? bridge.PreparedTarget() : nullptr);
                if(ground.colour && !ground.drawn)s.DrawScars(context,*view.scars);
            }
            if(packed) {
                if(view.nativeRayPack && view.nativeCloud && !joinPack)
                    st.ray12Failure=st.cloud12Failure ? st.cloud12Failure : "DX12 pack surface";
                ComPtr<ID3D11ShaderResourceView> shared;
                if(!st.ray12Packed && (cd.BindFlags&D3D11_BIND_SHADER_RESOURCE)) {
                    // Cache the per-texture HDR SRV in COM private data so we do not
                    // allocate/destroy an ID3D11ShaderResourceView every single frame.
                    static constexpr GUID kHdrRaySrv={0x6a9d2341,0x7bc2,0x49ef,{0x91,0x0c,0x34,0x8a,0xde,0x11,0x67,0x2f}};
                    UINT srvBytes=sizeof(ID3D11ShaderResourceView*);
                    if(SUCCEEDED(color->GetPrivateData(kHdrRaySrv,&srvBytes,shared.GetAddressOf())) &&
                       srvBytes==sizeof(ID3D11ShaderResourceView*) && shared) {
                        D3D11_SHADER_RESOURCE_VIEW_DESC existing{};
                        shared->GetDesc(&existing);
                        if(existing.Format!=rtvDesc.Format || existing.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D ||
                           existing.Texture2D.MipLevels!=1 || existing.Texture2D.MostDetailedMip!=rtvDesc.Texture2D.MipSlice)
                            shared.Reset();
                    }
                    if(!shared) {
                        D3D11_SHADER_RESOURCE_VIEW_DESC source{};
                        source.Format=rtvDesc.Format;source.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
                        source.Texture2D.MipLevels=1;source.Texture2D.MostDetailedMip=rtvDesc.Texture2D.MipSlice;
                        if(SUCCEEDED(s.device->CreateShaderResourceView(color.Get(),&source,&shared)) && shared)
                            (void)color->SetPrivateDataInterface(kHdrRaySrv,shared.Get());
                    }
                }
                if(!st.ray12Packed && !shared && s.PrepareScene(cd,rtvDesc)) {
                    crew::coverage::Host11(crew::coverage::HostStage::effects,context).CopyResource(s.sceneCopy.Get(),color.Get());
                    shared=s.sceneView;
                }
                if(shared) {
                    D3D11_VIEWPORT low{0,0,float(rays::kWidth),float(rays::kHeight),0,1};
                    context->OMSetRenderTargets(1,&packed,nullptr);
                    context->OMSetBlendState(nullptr,nullptr,0xffffffffu);
                    context->OMSetDepthStencilState(s.noDepth.Get(),0);
                    context->RSSetViewports(1,&low);
                    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    context->VSSetShader(s.hazeVs.Get(),nullptr,0);
                    context->PSSetShader(s.rayPack.Get(),nullptr,0);
                    context->PSSetShaderResources(19,1,shared.GetAddressOf());
                    context->Draw(3,0);
                    hostPack=true;
                    crew::coverage::Count(crew::coverage::Channel::ray_pack,crew::coverage::Op::Draw,crew::coverage::Path::Bridge11);
                    ID3D11ShaderResourceView* empty=nullptr;
                    context->PSSetShaderResources(19,1,&empty);
                    context->OMSetRenderTargets(1,&target,s.testView.Get());
                    context->OMSetBlendState(s.blend.Get(),nullptr,0xffffffffu);
                    context->RSSetViewports(1,&vp);
                    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
                    context->VSSetShader(s.vs.Get(),nullptr,0);
                    context->PSSetShader(nullptr,nullptr,0);
                    context->OMSetDepthStencilState(nullptr,0);
                }
                if(shared || st.ray12Packed) {
                    rays::Camera camera{};
                    camera.projection[0]=view.proj[0];camera.projection[1]=view.proj[5];
                    camera.projection[2]=view.proj[8];camera.projection[3]=view.proj[9];
                    std::memcpy(camera.light,f.sun,12);
                    camera.light[3]=std::clamp(view.sunColor[1]*2.f,0.f,1.f);
                    std::memcpy(camera.up,view.view+4,12);camera.up[3]=st.lookNegZ ? -1.f : 1.f;
                    std::memcpy(camera.view,view.view,sizeof(camera.view));
                    for(int k=0;k<3;++k)camera.environment[k]=view.ambient[k];
                    camera.environment[3]=view.wetness;
                    camera.time=view.clock;
                    if(view.sim)std::memcpy(camera.originDelta,view.sim->moved,sizeof(camera.originDelta));
                    camera.additional=view.triangleCount;camera.bounces=bounceCount;
                    std::memcpy(camera.flash,f.bounce,sizeof(f.bounce));
                    st.rayQueued=bridge.Trace(camera,view.geometry,view.rayMode==1,view.actors,view.actorCount,
                                              view.worldSnapshot,view.actorSnapshot,st.ray12Packed ? &packedByGraphics : nullptr);
                    st.ray12Direct=st.rayQueued && st.ray12Packed;
                    st.rayRebuilt=st.rayQueued && bridge.WorldRebuilt();
                    const auto* history=bridge.History();
                    st.rayStatus=rays::ReviewHistory(st.rayQueued,history,camera);
                    if(st.rayQueued && history)st.rayLag=camera.time-history->time;
                    if(st.rayStatus==rays::Composition::composed) {
                        std::memcpy(f.oldView,history->view,sizeof(f.oldView));
                        std::memcpy(f.oldLens,history->projection,sizeof(f.oldLens));f.fade[3]=1;
                        st.rayComposed=true;st.rayAge=bridge.Age();
                    }
                }
            }
            st.actorCoverage=bridge.Coverage();
            st.rayFailure=bridge.Failure();st.rayError=bridge.Error();
        }
        // This is the last read of the ray slots before the host draws
        // particles. The caller owns the same view until the method returns.
        const bool airWanted=st.rayComposed || bounceCount || (view.haze[3]>0.f && view.haze[0]>0.f) || view.cloud[2]!=0.f;
        Cloud12::Atmosphere air{};
        if(airWanted && view.nativeCloud && view.nativeAtmosphere) {
            st.atmosphereAttempted=true;
            if(!cloudSubmitted)air.failure=st.cloud12Failure ? st.cloud12Failure : "depth unavailable";
            else if(!fullHdr || hostPack || (scarsHere && !ground.drawn && (!joinPack || ground.colour)))air.failure="intervening host work";
            else {
                air.colour=color.Get();air.frame=&f;air.viewport=f.viewport;
                air.vs=s.hazeVsCode->GetBufferPointer();air.vsBytes=s.hazeVsCode->GetBufferSize();
                air.ps=s.hazePsCode->GetBufferPointer();air.psBytes=s.hazePsCode->GetBufferSize();
                air.clouds=volume;air.useHistory=st.rayComposed;
                if(air.useHistory)air.rays=s.rayBridge[view.eyeIndex].NativeHistory();
                context->OMSetRenderTargets(0,nullptr,nullptr);
                st.atmosphere12=s.cloud12.Composite(air);
                context->OMSetRenderTargets(1,&target,s.testView.Get());
                st.atmosphereHistory=st.atmosphere12 && air.useHistory;
                if(st.atmosphere12)st.cloud12Drawn=volume;
            }
            st.atmosphereFailure=air.failure;
        }
        // Even a clear frame that only packed the next DXR slot must
        // release the scene depth to the host. Never blend a second time
        // after a submission, including on a device removed error.
        if(cloudSubmitted && !air.submitted && !cloudResult)
            cloudResult=s.cloud12.Acquire(st.cloud12Failure);
        if(airWanted && !air.submitted) {
            if(st.rayComposed) {
                if(FAILED(context->Map(s.frameCb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map))) {
                    st.rayStatus=rays::Composition::mapFailed;
                    st.rayComposed=false;
                } else {
                    std::memcpy(map.pData,&f,sizeof(f));context->Unmap(s.frameCb.Get(),0);
                    auto& bridge=s.rayBridge[view.eyeIndex];
                    ID3D11ShaderResourceView* previous[]={bridge.Input(),bridge.Result()};
                    context->PSSetShaderResources(19,2,previous);
                    context->PSSetSamplers(0,1,s.sampler.GetAddressOf());
                }
            }
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(s.hazeVs.Get(),nullptr,0);
            context->OMSetDepthStencilState(s.noDepth.Get(),0);
            ID3D11ShaderResourceView* empty=nullptr;
            if(view.cloud[2]>0.f) {
                context->PSSetShaderResources(1,1,&empty);
                auto* cloud=cloudResult;
                st.cloud12Drawn=cloud!=nullptr;
                if(!cloud) {
                    D3D11_VIEWPORT low{0.f,0.f,float(s.cloudW),float(s.cloudH),0.f,1.f};
                    context->OMSetRenderTargets(1,s.cloudTarget.GetAddressOf(),nullptr);
                    context->OMSetBlendState(nullptr,nullptr,0xFFFFFFFFu);
                    context->RSSetViewports(1,&low);
                    context->PSSetShader(s.cloudPs.Get(),nullptr,0);
                    context->Draw(3,0);
                    crew::coverage::Count(crew::coverage::Channel::cloud,crew::coverage::Op::Draw,crew::coverage::Path::Extra11);
                    context->RSSetViewports(1,&vp);
                    context->OMSetRenderTargets(1,&target,s.testView.Get());
                    context->OMSetBlendState(s.blend.Get(),nullptr,0xFFFFFFFFu);
                    cloud=s.cloudView.Get();
                }
                context->PSSetShaderResources(1,1,&cloud);
                context->PSSetSamplers(0,1,s.sampler.GetAddressOf());
            }
            context->PSSetShader(s.hazePs.Get(),nullptr,0);
            context->Draw(3,0);
            crew::coverage::Count(crew::coverage::Channel::haze,crew::coverage::Op::Draw,crew::coverage::Path::Extra11);
            if(view.cloud[2]>0.f)context->PSSetShaderResources(1,1,&empty);
            if(st.rayComposed) {
                ID3D11ShaderResourceView* none[2]{};
                context->PSSetShaderResources(19,2,none);
            }
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            context->VSSetShader(s.vs.Get(),nullptr,0);
            context->PSSetShader(nullptr,nullptr,0);
            context->OMSetDepthStencilState(nullptr,0);
        }
        ID3D11SamplerState* sm[]={s.sampler.Get(),s.samplerWrap.Get()};
        context->PSSetSamplers(0,2,sm);
        // The stock lighting, for the lit batches: borrowed buffers and views, bound read-only.
        const StockLights& L=view.lights;
        const bool litBound=L.Complete();
        if(litBound) {
            ID3D11Buffer* lcb[]={L.system,L.shadow};
            context->VSSetConstantBuffers(2,2,lcb);
            context->PSSetConstantBuffers(2,2,lcb);
            ID3D11ShaderResourceView* lsrv[]={L.shadowMap,L.points,L.masks[0],L.masks[1],L.masks[2]};
            context->PSSetShaderResources(3,5,lsrv);
            context->VSSetShaderResources(3,5,lsrv);   // the set 0xC08 lights per vertex
        }
        // b2: the lit batches' system constants, or the efs batches' (the same xgl_system, taken from an efs draw).
        ID3D11Buffer* systemBound=litBound ? L.system : nullptr;
        // A trail batch swaps in the stock trail pipeline; the next particle batch swaps the particles' back.
        bool trailBound=false,sceneCopied=false;
        auto timedDraw=[&](int bucket,auto draw) noexcept {
            ID3D11Query* const pipe=profiled ? timing.pipes[static_cast<std::size_t>(timing.used)].Get() : nullptr;
            if(profiled) {
                timing.bucket[static_cast<std::size_t>(timing.used)]=static_cast<unsigned char>(bucket);
                context->End(timing.marks[static_cast<std::size_t>(timing.used++)].Get());
                context->Begin(pipe);
            }
            draw();
            if(pipe)context->End(pipe);
        };
        for(int b=0;b<count;++b) {
            const Batch& batch=batches[b];
            if(ranges[b].count==0)continue;
            if(batch.gpu && !gpuReady)continue;
            if(IsTrail(batch.kind)) {
                if(!batch.texture)continue;
                if(!trailBound) {
                    ID3D11Buffer* vb=s.trailVertices.Get();const UINT stride=sizeof(TrailVertex),offset=0;
                    context->IASetInputLayout(s.trailLayout.Get());
                    context->IASetVertexBuffers(0,1,&vb,&stride,&offset);
                    context->IASetIndexBuffer(s.trailIndices.Get(),DXGI_FORMAT_R16_UINT,0);
                    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    ID3D11Buffer* vcb[]={view.trailSystem,s.trailTransform.Get()};
                    context->VSSetShader(s.trailVs.Get(),nullptr,0);
                    context->VSSetConstantBuffers(0,2,vcb);
                    ID3D11Buffer* pcb=s.trailColor.Get();
                    context->PSSetShader(s.trailPs.Get(),nullptr,0);
                    context->PSSetConstantBuffers(2,1,&pcb);
                    ID3D11SamplerState* ts=view.trailSampler;
                    context->PSSetSamplers(0,1,&ts);
                    context->RSSetState(view.trailRaster);
                    trailBound=true;psBound=nullptr;depthBound=nullptr;
                }
                ID3D11ShaderResourceView* tex=batch.texture;
                context->PSSetShaderResources(0,1,&tex);
                const int blendIndex=batch.kind==Kind::trailAlpha ? 0 : batch.kind==Kind::trailAdditive ? 1 : 2;
                context->OMSetBlendState(s.trailBlend[blendIndex].Get(),nullptr,0xFFFFFFFFu);
                ID3D11DepthStencilState* const dss=batch.depthFunc==1 ? s.trailLess.Get() : batch.depthFunc==2 ? s.trailLessEqual.Get() : s.noDepth.Get();
                if(dss!=depthBound){context->OMSetDepthStencilState(dss,0);depthBound=dss;}
                const int quads=ranges[b].count,base=ranges[b].base;
                st.bucketDrawn[5]+=quads;
                timedDraw(5,[&]() noexcept { context->DrawIndexed(static_cast<UINT>(quads*kTrailIndices),0,base*4); crew::coverage::Count(crew::coverage::Channel::trails,crew::coverage::Op::DrawIndexed,crew::coverage::Path::Extra11); });
                st.drawn+=quads;++st.batches;
                continue;
            }
            if(trailBound) {
                context->IASetInputLayout(nullptr);
                context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
                context->VSSetShader(s.vs.Get(),nullptr,0);
                context->VSSetConstantBuffers(0,2,cbs);
                context->PSSetConstantBuffers(2,1,&systemBound);
                context->PSSetSamplers(0,2,sm);
                context->RSSetState(s.raster.Get());
                trailBound=false;psBound=nullptr;depthBound=nullptr;
            }
            if(batch.kind==Kind::shape) {
                if(!shapesReady)continue;
                // The first lens of this Draw: the scene as drawn so far (the stock frame and our batches before it).
                if(sceneReadable && !sceneCopied){crew::coverage::Host11(crew::coverage::HostStage::effects,context).CopyResource(s.sceneCopy.Get(),color.Get());sceneCopied=true;}
                sc.flags[0]=sceneCopied ? 1.0f : 0.0f;
                sc.base=static_cast<std::uint32_t>(ranges[b].base);
                if(FAILED(context->Map(s.shapeCb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map)))continue;
                std::memcpy(map.pData,&sc,sizeof(sc));
                context->Unmap(s.shapeCb.Get(),0);
                ID3D11Buffer* scb=s.shapeCb.Get();
                context->VSSetConstantBuffers(4,1,&scb);
                context->PSSetConstantBuffers(4,1,&scb);
                ID3D11ShaderResourceView* sv[]={s.shapeView.Get(),sceneCopied ? s.sceneView.Get() : nullptr};
                context->VSSetShaderResources(15,1,sv);
                context->PSSetShaderResources(15,2,sv);
                context->PSSetShaderResources(14,1,s.paleMask.GetAddressOf());
                ID3D11ShaderResourceView* const ids=batch.soot ? s.Ids(view.ids,static_cast<DXGI_FORMAT>(view.idsFormat),dd) : nullptr;
                context->PSSetShaderResources(18,1,&ids);
                context->VSSetShader(s.shapeVs.Get(),nullptr,0);
                context->PSSetShader(s.shapePs.Get(),nullptr,0);
                context->OMSetBlendState(s.blend.Get(),nullptr,0xFFFFFFFFu);
                if(depthBound!=s.noDepth.Get()){context->OMSetDepthStencilState(s.noDepth.Get(),0);depthBound=s.noDepth.Get();}
                const int drawn=ranges[b].count;
                st.bucketDrawn[0]+=drawn;
                const bool sootTimed=batch.soot && timed && !timing.soot;
                if(sootTimed)context->End(timing.sootBegin.Get());
                timedDraw(0,[&]() noexcept { context->DrawInstanced(4,static_cast<UINT>(drawn),0,0); crew::coverage::Count(crew::coverage::Channel::gpufx_inline,crew::coverage::Op::DrawInstanced,crew::coverage::Path::Extra11); });
                if(sootTimed){context->End(timing.sootEnd.Get());timing.soot=true;}
                st.drawn+=drawn;st.shapesDrawn+=drawn;++st.batches;
                st.sceneColor=st.sceneColor || sceneCopied;
                context->VSSetShader(s.vs.Get(),nullptr,0);
                psBound=nullptr;
                continue;
            }
            const bool efs=IsEfs(batch.kind);
            if(efs && (!view.efsSystem || !batch.texture))continue;
            ID3D11ShaderResourceView* tex=batch.texture ? batch.texture : s.flipView.Get();
            if(!tex)continue;
            ID3D11Buffer* system=efs ? view.efsSystem : litBound ? L.system : systemBound;
            if(system!=systemBound) {
                context->VSSetConstantBuffers(2,1,&system);
                context->PSSetConstantBuffers(2,1,&system);
                systemBound=system;
            }
            BatchConstants bc{};
            bc.base=static_cast<std::uint32_t>(ranges[b].base);
            bc.gridX=static_cast<std::uint32_t>(batch.gridX>0 ? batch.gridX : 1);
            bc.gridY=static_cast<std::uint32_t>(batch.gridY>0 ? batch.gridY : 1);
            bc.frames=static_cast<std::uint32_t>(batch.frames>0 ? batch.frames : 1);
            bc.kind=static_cast<std::uint32_t>(batch.kind);bc.cornerScale=batch.cornerScale;bc.uInset=batch.uInset;
            const bool lit=batch.kind==Kind::nativeLitAlpha || batch.kind==Kind::nativeLitAdditive;
            if(lit && !litBound)continue;
            bc.litSet=static_cast<std::uint32_t>(batch.litSet);std::memcpy(bc.litWeights,batch.litWeights,sizeof(batch.litWeights));
            if(batch.kind==Kind::smoke)bc.litSet=litBound ? 1u : 0u;   // ours lit by the stock lighting when captured
            std::memcpy(bc.efsFetch,batch.efsFetch,sizeof(bc.efsFetch));
            if(FAILED(context->Map(s.batchCb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map)))continue;
            std::memcpy(map.pData,&bc,sizeof(bc));
            context->Unmap(s.batchCb.Get(),0);
            context->PSSetShaderResources(1,1,&tex);
            if(batch.moreCount>0)context->PSSetShaderResources(8,static_cast<UINT>(batch.moreCount),batch.more);
            ID3D11BlendState* bs=batch.kind==Kind::nativeAlpha || batch.kind==Kind::nativeLitAlpha ? s.blendStockAlpha.Get() :
                batch.kind==Kind::nativeAdditive || batch.kind==Kind::nativeLitAdditive ? s.blendStockAdd.Get() :
                batch.kind==Kind::efsAlpha ? s.blendStockAlpha.Get() : batch.kind==Kind::efsAdditive ? s.blendEfsAdd.Get() :
                batch.kind==Kind::efsSubtract ? s.blendEfsSubtract.Get() : batch.kind==Kind::glow ? s.blendStockAdd.Get() : s.blend.Get();
            context->OMSetBlendState(bs,nullptr,0xFFFFFFFFu);
            const int group=efs ? 3 : lit ? (batch.litSet==2 ? 2 : 4) : batch.kind==Kind::smoke ? 0 : 1;
            ID3D11PixelShader* const pss=s.ps[group].Get();
            if(pss!=psBound){context->PSSetShader(pss,nullptr,0);psBound=pss;}
            ID3D11DepthStencilState* const dss=efs ? s.noDepth.Get() : tested;
            if(dss!=depthBound){context->OMSetDepthStencilState(dss,0);depthBound=dss;}
            if(batch.gpu) {
                // The GPU's sorted instances in t0 for this one draw; its count is the GPU's (st.gpuSlots: the slots).
                ID3D11ShaderResourceView* gv=s.sim.Instances();
                context->VSSetShaderResources(0,1,&gv);
                timedDraw(0,[&]() noexcept { context->DrawInstancedIndirect(s.sim.Args(),0); crew::coverage::Count(crew::coverage::Channel::particle_indirect,crew::coverage::Op::DrawInstancedIndirect,crew::coverage::Path::Extra11); });
                context->VSSetShaderResources(0,1,&pv);
                ++st.batches;
                continue;
            }
            const int drawn=efs ? ranges[b].count/2 : ranges[b].count;
            const int bucket=group==3 ? 4 : group==4 ? 3 : group;
            st.bucketDrawn[bucket]+=drawn;
            timedDraw(bucket,[&]() noexcept { context->DrawInstanced(4,static_cast<UINT>(drawn),0,0); crew::coverage::Count(crew::coverage::Channel::gpufx_inline,crew::coverage::Op::DrawInstanced,crew::coverage::Path::Extra11); });
            st.drawn+=drawn;++st.batches;
        }
        // The heat haze over everything drawn so far, ours included (gpufx_heat.h): the colour copied, read bent.
        // Only the capsules this view can see (behind the camera or off its frustum: none drawn, no full screen).
        heat::Prim seen[heat::kMostHeat];
        int n=0;
        for(int i=0;view.heat && i<(std::min)(view.heatCount,heat::kMostSources) && n<heat::kMostHeat;++i)
            if(heat::Visible(view.heat[i],view.view,view.proj))seen[n++]=view.heat[i];
        // One refraction pass over what is drawn so far: `count` cards of `buffer` (its SRV at `slot`), the colour copied.
        auto refract=[&](ID3D11Buffer* buffer,ID3D11ShaderResourceView* prims,UINT slot,const void* data,std::size_t bytes,
                         ID3D11VertexShader* vs,ID3D11PixelShader* ps,int count) noexcept {
            if(count>0 && s.PrepareScene(cd,rtvDesc) && SUCCEEDED(context->Map(buffer,0,D3D11_MAP_WRITE_DISCARD,0,&map))) {
                std::memcpy(map.pData,data,bytes);
                context->Unmap(buffer,0);
                ID3D11ShaderResourceView* none[1]{};
                context->PSSetShaderResources(16,1,none);
                crew::coverage::Host11(crew::coverage::HostStage::effects,context).CopyResource(s.sceneCopy.Get(),color.Get());
                ID3D11ShaderResourceView* scene=s.sceneView.Get();
                context->PSSetShaderResources(16,1,&scene);
                context->VSSetShaderResources(slot,1,&prims);
                context->PSSetShaderResources(slot,1,&prims);
                context->PSSetShaderResources(2,1,&dv);
                ID3D11Buffer* frame=s.frameCb.Get();
                context->VSSetConstantBuffers(0,1,&frame);
                context->PSSetConstantBuffers(0,1,&frame);
                context->IASetInputLayout(nullptr);
                context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
                context->RSSetState(s.raster.Get());
                context->VSSetShader(vs,nullptr,0);
                context->PSSetShader(ps,nullptr,0);
                context->OMSetBlendState(nullptr,nullptr,0xFFFFFFFFu);
                context->OMSetDepthStencilState(s.noDepth.Get(),0);
                context->DrawInstanced(4,static_cast<UINT>(count),0,0);
                crew::coverage::Count(crew::coverage::Channel::refraction,crew::coverage::Op::DrawInstanced,crew::coverage::Path::Extra11);
                return count;
            }
            return 0;
        };
        st.heatDrawn=refract(s.heatBuffer.Get(),s.heatView.Get(),17,seen,sizeof(heat::Prim)*static_cast<std::size_t>(n),
                             s.heatVs.Get(),s.heatPs.Get(),n);
        // The guns' blasts over it (gpufx_shot.h); the whole buffer written: an empty primitive ends the shader's loop.
        static_assert(shot::kMostSeen==16,"PsShock's loop");
        shot::Prim bent[shot::kMostSeen]{};
        int shocks=0;
        for(int i=0;view.shock && i<(std::min)(view.shockCount,shot::kMostPrims) && shocks<shot::kMostSeen;++i)
            if(shot::Visible(view.shock[i],view.view,view.proj))bent[shocks++]=view.shock[i];
        st.shockDrawn=refract(s.shockBuffer.Get(),s.shockView.Get(),18,bent,sizeof(bent),s.shockVs.Get(),s.shockPs.Get(),shocks);
        // Nothing of the native frame stays referenced by the private state.
        context->ClearState();
    }
    if(profiled && timing.used>0)context->End(timing.marks[static_cast<std::size_t>(timing.used++)].Get());
    if(timed) {
        context->End(timing.pipeline.Get());
        context->End(timing.end.Get());
        context->End(timing.disjoint.Get());
        timing.pending=true;
        s.timingNext=(s.timingNext+1)%Impl::kQueries;
    }
    return true;
}

}  // namespace crew::gpufx
