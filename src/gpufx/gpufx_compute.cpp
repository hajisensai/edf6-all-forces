// GPU particle effects: the simulation's compute shaders (gpufx_compute.h). The HLSL keeps gpufx_gpusim.h's and
// gpufx_disturb.h's formulas in their order (the CPU reference the offline tests check); their tuning constants are
// handed in as macros written from the C++ ones, so the two cannot drift apart.
#include "../render_transfer11.h"
#include "../render_coverage.h"
#include "gpufx_compute.h"
#ifdef EDF6VehicleCrew_EXPORTS
#include "../plugin_log.h"
#include "../config.h"
#endif
#include "gpufx_compile_defs.h"
#include "dx12_device.h"
#include "../embedded_dxbc.h"
#include "../atmosphere.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <new>
#include <cstring>
#include <string>
#include <utility>

namespace crew::gpufx {
namespace {

constexpr char kCompute[]=R"hlsl(
struct Instance { float3 pos; float size; float4 color; float rot; float frame; float soft; float emissive; };
struct GpuParticle {
    float3 pos; float born; float3 vel; float life; float3 home; float stir;
    float size0; float rot; float spin; float frame0; float kill; float killFade; uint desc; uint serial;
};
struct GpuDesc {
    float sizeT[6]; float sizeV[6]; float alphaT[6]; float alphaV[6]; float mixT[6]; float mixV[6];
    int sizeN; int alphaN; int mixN;
    float3 color0; float3 color1;
    float drag; float buoyancy; float windFollow; float frameRate; float emissive; float soft;
    float stir; float recover; float home; float fadeIn; float opticalMass;
};
struct SpawnRecord { GpuParticle p; uint slot; uint op; uint pad0; uint pad1; };
struct Disturber {
    float3 a; float radius; float3 b; uint kind; float3 vel; float strength; float3 axis; float param; float3 center; float reach;
};

cbuffer SimCb : register(b0) {
    float Now; float Prev; uint Count; uint RecordCount;
    float3 Wind; uint DisturberCount;
    float3 Origin; float FlowDt;
    float3 Offset; uint SourceCount;
    float4 HeatSpots[72];
    float3 SecondOrigin;uint Domains;
    float3 SecondOffset;float SimPad;
    float2 SkyTravel;float2 SkyPad;
    float4 MapCorner; // xyz: lower horizontal corner and vertical reference in local space
    float4 MapScale;  // reciprocal width, length, layer count and last air layer index
    float4 FineCorner[6],FineScale[6]; // xy of scale are reciprocal extents, zw are counts
};
struct BarrierGrid {float3 base;uint count;uint4 bits[128];};
cbuffer Boundaries : register(b3) {
    BarrierGrid Grids[2];
    float4 AirLayers[32]; // temperature K, rho kg/m3, gravity, g/rho
    // Each 8 x 4 x 4 thread group visits just the openings that intersect
    // its cells. The two halves of a uint4 each describe one group.
    uint4 WindowRanges[128]; // (first, end) in each half
};
cbuffer ViewCb : register(b1) {
    row_major float4x4 View;
    float ProjScale; uint LookNegZ; float Budget; uint N;
    uint Frames; uint Live; float ViewNow; uint ViewPad;
    float2 ViewTravel;float2 TravelPad;
};
cbuffer SortCb : register(b2) { uint SortK; uint SortJ; uint SortPad0; uint SortPad1; };

struct WindowJet {float4 opening;float4 axis;float4 flow;};
StructuredBuffer<WindowJet> Windows : register(t0); // advect only
StructuredBuffer<SpawnRecord> Records : register(t0);
StructuredBuffer<GpuDesc> Descs : register(t1);
StructuredBuffer<Disturber> Disturbers : register(t2);
Texture3D<float4> MapWind : register(t3);
Texture3D<float4> FineWind[6] : register(t4);
SamplerState WindSampler : register(s0);
RWStructuredBuffer<GpuParticle> P : register(u0);
RWStructuredBuffer<Instance> Inst : register(u1);
RWStructuredBuffer<float> Cover : register(u2);
RWStructuredBuffer<uint2> Keys : register(u3);
RWStructuredBuffer<Instance> Out : register(u4);
RWBuffer<uint> Hist : register(u5);
RWBuffer<uint> Misc : register(u6);
RWBuffer<uint> Args : register(u7);

static const uint NO_DESC = 0xFFFFFFFFu;
static const float NEVER = 3.0e38;
// Finite by the bits (an exponent not all ones): no compare the compiler may fold under its no-NaN assumptions.
bool Finite(float x) { return (asuint(x) & 0x7F800000u) != 0x7F800000u; }
bool Finite3(float3 v) { return Finite(v.x) && Finite(v.y) && Finite(v.z); }

// X/Z are the horizontal texture axes. Plane 0 contains terrain elevations.
// Every air plane i+1 lies 6*2^i-4 metres above that same terrain.
float4 FieldWind(Texture3D<float4> field,float2 uv,float elevation) {
    float ground=field.SampleLevel(WindSampler,float3(uv,.5*MapScale.z),0).x;
    float layer=min(MapScale.w,log2(max(1.0,(elevation-ground+4.0)/6.0)));
    return field.SampleLevel(WindSampler,float3(uv,(layer+1.5)*MapScale.z),0);
}
float4 Background(float3 p) {
    float4 result=float4(Wind,0.0);
    if(MapScale.x<=0.0)return result;
    // Same two-cell smooth exterior blend as Snapshot::At. Test the
    // footprint in world space: domain slots may change as the players
    // exchange sides, and the third through sixth slots follow remote heat.
    float4 fine=0;
    float mixFine=0;
    [unroll] for(uint i=0;i<6;++i) {
        float4 scale=FineScale[i];
        float2 uv=(p.xz-FineCorner[i].xz)*scale.xy;
        float2 border=min(uv,1.0-uv)*scale.zw;
        float edge=min(border.x,border.y);
        [branch] if(edge>0.0 && mixFine==0.0) {
            fine=FieldWind(FineWind[i],uv,p.y-MapCorner.y);
            if(Finite3(fine.xyz) && Finite(fine.w))mixFine=smoothstep(0.0,2.0,edge);
            else fine=0;
        }
    }
    [branch] if(mixFine>=1.0)return fine;
    float2 coords=saturate((p.xz-MapCorner.xz)*MapScale.xy);
    float4 coarse=FieldWind(MapWind,coords,p.y-MapCorner.y);
    if(Finite3(coarse.xyz) && Finite(coarse.w))result=coarse;
    return lerp(result,fine,mixFine);
}

// ---- gpufx_gpusim.h ----
float CurveAt(float kt[6], float kv[6], int n, float x) {
    if (n <= 0) return 0.0;
    if (!(x > kt[0])) return kv[0];
    float r = kv[clamp(n - 1, 0, 5)];
    bool done = false;
    [unroll] for (int i = 1; i < 6; ++i) {
        if (!done && i < n && x <= kt[i]) {
            float span = kt[i] - kt[i - 1];
            float f = span > 0.0 ? (x - kt[i - 1]) / span : 1.0;
            r = kv[i - 1] + (kv[i] - kv[i - 1]) * f;
            done = true;
        }
    }
    return r;
}
bool Alive(GpuParticle p, float now) { return p.desc != NO_DESC && !(now - p.born >= p.life) && now < p.kill; }
float PuffSize(GpuParticle p, GpuDesc d, float now) {
    float t = (now - p.born) / p.life;
    return p.size0 * CurveAt(d.sizeT, d.sizeV, d.sizeN, t) * (1.0 + p.stir);
}

// ---- gpufx_disturb.h ----
float BodyShare(float radius, float puff) { float s = radius / (0.5 * max(puff, 0.1)); return min(1.0, s * s); }
void CapsuleAir(Disturber d, float3 p, float puff, inout float3 u) {
    float speed = length(d.vel);
    if (!(speed > 0.2)) return;
    float3 f = d.vel * (1.0 / speed);
    float3 ab = d.b - d.a;
    float l2 = dot(ab, ab);
    float t = l2 > 1e-8 ? saturate(dot(p - d.a, ab) / l2) : 0.0;
    float3 dv = p - (d.a + ab * t);
    float r = length(dv);
    float R = max(d.radius, 0.05);
    float k = speed * d.strength * BodyShare(R, puff);
    float rr = max(r, R);
    float nearW = (R / rr) * (R / rr) * (1.0 - smoothstep(NEAR0 * R, NEAR1 * R, r));
    float3 n = r > 1e-4 ? dv * (1.0 / r) : float3(0.0, 1.0, 0.0);
    float ahead = max(0.0, dot(n, f));
    u = u + n * (k * nearW) + f * (k * nearW * 0.5 * ahead);
    float h = -dot(dv, f);
    if (h > 0.0) {
        float3 lat = dv + f * h;
        float l = length(lat);
        float w = R + 0.15 * h;
        float q = l / w;
        float wake = exp(-h / (WAKELEN * R)) * exp(-q * q);
        u = u + d.vel * (WAKESHARE * d.strength * BodyShare(R, puff) * wake);
    }
    if (l2 > 1e-8) {
        float span = sqrt(l2);
        float3 s = ab * (1.0 / span);
        float cw = length(cross(s, f)) * smoothstep(VFROM, VFULL, speed);
        if (cw > 0.0) {
            float gamma = 0.25 * speed * span * cw * d.strength;
            float rc = max(R, 0.08 * span);
            float decay = min(4.0 * speed, VMOST);
            [unroll] for (int tip = 0; tip < 2; ++tip) {
                float3 e = tip == 0 ? d.a : d.b;
                float sigma = tip == 0 ? 1.0 : -1.0;
                float3 de = p - e;
                float he = -dot(de, f);
                if (he > 0.0) {
                    float3 rv = de + f * he;
                    float rho = length(rv);
                    if (rho > 1e-4) {
                        float ut = gamma * 0.15915494 * rho / (rho * rho + rc * rc) * exp(-he / decay) *
                                   (1.0 - smoothstep(1.5 * span, 3.0 * span, rho));
                        u = u + cross(f, rv * (1.0 / rho)) * (sigma * ut);
                    }
                }
            }
        }
    }
}
void BlastAir(Disturber d, float3 p, float born, float now, inout float3 u) {
    float birth = d.b.x;
    float age = now - birth;
    if (age < 0.0 || age > d.param || born >= birth) return;
    float3 dv = p - d.a;
    float r = length(dv);
    float R = max(d.radius, 0.1);
    float tau = max(d.b.y, 0.01);
    float front = R * (1.0 - exp(-age / tau));
    float amp = d.strength * exp(-age / (0.35 * max(d.param, 0.05)));
    float mag = r < front ? amp * r / max(front, 1e-3) : 0.0;
    float x = (r - front) / (SHELL * R + 0.5);
    mag += amp * exp(-x * x);
    float3 n = r > 1e-4 ? dv * (1.0 / r) : float3(0.0, 1.0, 0.0);
    u = u + n * mag;
}
void RotorAir(Disturber d, float3 p, inout float3 u) {
    float3 ax = d.axis;
    float3 rel = p - d.a;
    float along = dot(rel, ax);
    float3 rad = rel - ax * along;
    float rho = length(rad);
    float R = max(d.radius, 0.5);
    float H = max(d.param, 0.1);
    float vi = d.strength;
    if (along > -0.5 * R && along < H) {
        float col = 1.0 - smoothstep(0.8 * R, 1.3 * R, rho);
        float fall = exp(-max(along, 0.0) / (8.0 * R));
        u = u + ax * (2.0 * vi * col * fall);
    }
    float hg = H - along;
    if (hg > -1.0 && hg < 1.5 * R && rho > 0.3 * R) {
        float reachW = exp(-H / (3.0 * R));
        float radial = 2.0 * vi * reachW * (R / max(rho, R)) * exp(-max(hg, 0.0) / (0.5 * R)) *
                       (1.0 - smoothstep(4.0 * R, 7.0 * R, rho));
        u = u + rad * (radial / rho);
    }
}
groupshared Disturber Shared[MOSTDISTURBERS];
float3 Induced(float3 p, float puff, float born, float now) {
    float3 u = 0.0;
    for (uint i = 0; i < DisturberCount; ++i) {
        Disturber s = Shared[i];
        float3 c = p - s.center;
        if (!(dot(c, c) <= s.reach * s.reach)) continue;
        if (s.kind == 0u) CapsuleAir(s, p, puff, u);
        else if (s.kind == 1u) BlastAir(s, p, born, now, u);
        else if (s.kind == 2u) RotorAir(s, p, u);
    }
    float m = length(u);
    if (!Finite(m)) u = 0.0;
    else if (!(m <= MOSTAIR)) u = u * (MOSTAIR / m);
    return u;
}

// ---- the frame ----
[numthreads(256, 1, 1)]
void CsClear(uint3 id : SV_DispatchThreadID) {
    if (id.x >= Count) return;
    GpuParticle p = (GpuParticle)0;
    p.desc = NO_DESC; p.kill = NEVER; p.life = 1.0;
    P[id.x] = p;
}
// The local origin moved: Wind holds the move here, not the wind.
[numthreads(256, 1, 1)]
void CsShift(uint3 id : SV_DispatchThreadID) {
    if (id.x >= Count || P[id.x].desc == NO_DESC) return;
    P[id.x].pos = P[id.x].pos + Wind;
    P[id.x].home = P[id.x].home + Wind;
}
[numthreads(256, 1, 1)]
void CsSpawn(uint3 id : SV_DispatchThreadID) {
    if (id.x >= RecordCount) return;
    SpawnRecord r = Records[id.x];
    if (r.op == 0u) P[r.slot] = r.p;
    else { P[r.slot].kill = r.p.kill; P[r.slot].killFade = r.p.killFade; }
}
)hlsl"
R"hlsl(
// Local residual velocity (m/s) and excess temperature (K). Open boundaries.
// Separate dispatches are the global barriers between advection and projection.
RWStructuredBuffer<float4> Air : register(u1);
RWStructuredBuffer<float4> Transport : register(u2);
RWStructuredBuffer<float2> PressureIn : register(u3);
RWStructuredBuffer<float2> PressureOut : register(u4);
static const int3 Dims=int3(32,16,32);
static const int3 X=int3(1,0,0),Y=int3(0,1,0),Z=int3(0,0,1);
static uint Domain=0;
int3 LocalCell(uint3 id) {
    Domain=id.z/32u;
    return int3(id.x,id.y,id.z%32u);
}
float3 BaseOfFlow() {return Domain==0 ? Origin : SecondOrigin;}
uint Cell(int3 q) {return uint(q.x+32*(q.y+16*q.z))+16384u*Domain;}
bool Inside(int3 q) {return all(q>=0) && all(q<Dims);}
bool Solid(int3 q) {
    if(!Inside(q) || Grids[Domain].count==0u)return false;
    uint row=uint(q.y+q.z*16);
    uint word=Grids[Domain].bits[row/4u][row%4u];
    return (word & (1u<<uint(q.x)))!=0u;
}
// Cross every voxel face between this centre and the emitter or
// previous parcel. A midpoint test can miss a one-cell partition.
// A monotone ray exits the 32 x 16 x 32 mask in at most 80 crossings.
bool Blocked(int3 q,float3 travel) {
    float3 stride=1.0/max(abs(travel),1.e-9);
    float3 next=.5*stride;
    int3 side=int3(sign(travel));
    [loop] for(uint step=0;step<80u;++step) {
        float t=min(next.x,min(next.y,next.z));
        if(t>=1.0)return false;
        int3 hit=int3(next<=t);
        // Do not tunnel through the edge shared by two solid cells.
        if(hit.x+hit.y+hit.z>1) {
            if(hit.x && Solid(q+X*side.x))return true;
            if(hit.y && Solid(q+Y*side.y))return true;
            if(hit.z && Solid(q+Z*side.z))return true;
        }
        q+=hit*side;
        if(!Inside(q))return false;
        if(Solid(q))return true;
        next+=float3(hit)*stride;
    }
    return false;
}
float3 OpenFaces(int3 q) {
    return float3(Solid(q+X) ? 0:1,Solid(q+Y) ? 0:1,Solid(q+Z) ? 0:1);
}
float4 FetchAir(int3 q) {if(!Inside(q))return 0;return Air[Cell(q)];}
float4 SampleAir(float3 p) {
    int3 q=int3(floor(p));float3 f=frac(p);
    return lerp(lerp(lerp(FetchAir(q),FetchAir(q+X),f.x),lerp(FetchAir(q+Y),FetchAir(q+Y+X),f.x),f.y),
                lerp(lerp(FetchAir(q+Z),FetchAir(q+Z+X),f.x),lerp(FetchAir(q+Z+Y),FetchAir(q+X+Y+Z),f.x),f.y),f.z);
}
// Fraction of a one-metre cell that intersects a finite aperture.
float Aperture(float coord,float halfSpan) {
    return saturate(min(2.0*halfSpan,halfSpan+.5-abs(coord)));
}
// See boundary::WindowWidth. Integrate the finite segment against the
// two cell kernels instead of point sampling a rotated bounding box.
// The primitives give integral K(u) and integral u*K(u) up to a constant.
float2 WindowMoments(float u,float r) {
    float c=clamp(u,-.5,.5),v=abs(u);
    return lerp(float2(c,.5*c*c),float2(u*(1-.5*v),u*u*(.5-v/3.0)),r);
}
float ObliqueWidth(float2 d,float2 n,float halfWidth) {
    bool alongX=abs(n.y)>abs(n.x);
    float q=alongX ? d.x:d.y,p=alongX ? d.y:d.x;
    float major=abs(alongX ? n.y:n.x);
    float slope=alongX ? -n.x/n.y : -n.y/n.x;
    float r=abs(slope),a=(slope<0 ? -1.0:1.0)*(p-slope*q);
    float lo=max(max(-1.0,q-halfWidth*major),(-1.0-a)/r);
    float hi=min(min( 1.0,q+halfWidth*major),( 1.0-a)/r);
    if(hi<=lo)return 0;
    float2 begin=WindowMoments(lo,r),mid=WindowMoments(clamp(-a/r,lo,hi),r),end=WindowMoments(hi,r);
    return saturate((dot(float2(1+a,r),mid-begin)+dot(float2(1-a,-r),end-mid))/major);
}
// Inject signed normal flux only at the opening. Subsequent cells obtain
// their motion through the masked pressure solve and advection, so a long
// throw cannot jump a second wall. Overlapping half-openings share a cell.
void Ventilate(uint3 id,float3 pos,float4 ambient,inout float4 local) {
    uint tile=(id.x>>3u)+4u*((id.y>>2u)+4u*(id.z>>2u));
    uint4 pair=WindowRanges[tile>>1u];
    uint2 span=(tile&1u)!=0u ? pair.zw : pair.xy;
    float4 change=0;
    float weight=0;
    [loop] for(uint i=span.x;i<span.y;++i) {
        WindowJet jet=Windows[i];
        float4 opening=jet.opening,axis=jet.axis,flow=jet.flow;
        float3 d=pos-opening.xyz;
        float along=dot(d,axis.xyz);
        float across=d.x*axis.z-d.z*axis.x;
        float vertical=Aperture(d.y,axis.w);
        if(vertical<=0 || abs(along)>abs(axis.x)+abs(axis.z))continue;
        float w;
        [branch] if(axis.x==0 || axis.z==0 || flow.z<1.0) {
            float area=Aperture(across,opening.w)*vertical;
            w=area*saturate(1.0-abs(along)/clamp(flow.z,.5,1.0));
        } else {
            w=vertical*ObliqueWidth(d.xz,axis.xz,opening.w);
        }
        if(w<=0)continue;
        // A window inside another wall (or newly closed by destruction)
        // cannot force the cells on either side of the still-solid panel.
        if(Solid(int3(floor(pos-along*axis.xyz-BaseOfFlow()+.5))))continue;
        float exchange=w*saturate(abs(flow.x)*FlowDt);
        float delta=flow.x-dot(ambient.xyz+local.xyz,axis.xyz);
        change.xyz+=axis.xyz*delta*w;
        // The room solver supplies outdoor temperature on inflow and room
        // temperature on outflow. Subtract this cell's ambient just once.
        float entering=flow.y-ambient.w;
        change.w+=(entering-local.w)*exchange;
        weight+=w;
    }
    local+=change/max(1.0,weight);
}
[numthreads(8,4,4)]
void CsAdvect(uint3 id:SV_DispatchThreadID) {
    int3 q=LocalCell(id);
    if(Solid(q)){Transport[Cell(q)]=0;return;}
    float3 old=float3(q)+(Domain==0 ? Offset : SecondOffset);
    float3 pos=float3(q)+BaseOfFlow();
    float4 ambient=Background(pos);
    float3 v=SampleAir(old).xyz+ambient.xyz;
    float3 back=v*FlowDt;
    // Never backtrace a hot plume through a thin boundary. Clamp each
    // axis to the last open face before interpolation.
    if(Grids[Domain].count!=0u) {
        int3 side=int3(sign(-back));
        if(Solid(q+X*side.x))back.x=0;
        if(Solid(q+Y*side.y))back.y=0;
        if(Solid(q+Z*side.z))back.z=0;
        if(any(abs(back)>.5) && Blocked(q,-back))back=0;
    }
    float4 a=SampleAir(old-back)*exp(-FlowDt*float4(.6,.6,.6,1.1));
    [loop] for(uint i=0;i<SourceCount;i++) {
        float4 s=HeatSpots[3*i];
        float3 toSource=s.xyz-pos;
        float3 d=toSource/max(1.5,s.w);
        float gain=saturate(1-dot(d,d))*HeatSpots[3*i+1].x*FlowDt;
        // Local heat and jet momentum must traverse the same verified
        // wall openings as the transported air. Most cells are out of
        // range or in open air, so keep them off the traversal path.
        [branch] if(gain>0 && Grids[Domain].count!=0u && any(abs(toSource)>.5)) {
            if(Blocked(q,toSource))continue;
        }
        a.w+=gain*100;
        a.xyz+=gain*HeatSpots[3*i+2].xyz;
    }
    Ventilate(id,pos,ambient,a);
    float backgroundHeat=clamp(ambient.w,-30.0,120.0);
    a.w=clamp(a.w,-30.0-backgroundHeat,min(60.0,120.0-backgroundHeat));
    a.xyz=clamp(a.xyz,-12.0,12.0);
    // Same isobaric density as atmo::AirLayer and the wind mixer. Avoid
    // cancellation for small temperature differences by forming the
    // density deficit directly. No ambient air means no convection.
    float4 layer=AirLayers[Domain*16u+uint(q.y)];
    // The coarse solution already integrated ambient buoyancy. Difference
    // the two isobaric densities to accelerate only the local anomaly.
    float airK=layer.x+backgroundHeat;
    float deficit=layer.y*(layer.x/airK)*(a.w/(airK+a.w));
    a.y+=FlowDt*layer.w*deficit;
    a.xyz+=ambient.xyz;
    if(Grids[Domain].count!=0u)a.xyz*=OpenFaces(q);
    Transport[Cell(q)]=a;
}
float3 Velocity(int3 q){
    float3 v=Wind;
    [branch] if(Inside(q))v=Transport[Cell(q)].xyz;
    else v=Background(float3(q)+BaseOfFlow()).xyz;
    return v;
}
float Pressure(int3 q){if(!Inside(q))return 0;return PressureIn[Cell(q)].x;}
#ifdef GPUFX_ORDERED_DIVERGENCE
// Preserve every finite binary32 value and pass exceptional values
// through. Materialize the same intermediate results as the direct
// DX11 driver without forcing the upstream grid sampler into IEEE mode.
float FlowRound(float v) {
    return (asuint(v)&0x7f800000u)==0x7f800000u?v:min(v,asfloat(0x7f7fffff));
}
float3 FlowRound(float3 v) {return float3(FlowRound(v.x),FlowRound(v.y),FlowRound(v.z));}
#endif
[numthreads(8,4,4)]
void CsDiverge(uint3 id:SV_DispatchThreadID) {
    int3 q=LocalCell(id);
    if(Solid(q)){PressureIn[Cell(q)]=0;return;}
    float3 v=Velocity(q);
#ifdef GPUFX_ORDERED_DIVERGENCE
    float3 lo=FlowRound(float3(Velocity(q-X).x,Velocity(q-Y).y,Velocity(q-Z).z));
    float div=FlowRound(FlowRound(FlowRound(FlowRound(v.x-lo.x)+v.y)-lo.y)+v.z)-lo.z;
#else
    float div=v.x-Velocity(q-X).x+v.y-Velocity(q-Y).y+v.z-Velocity(q-Z).z;
#endif
    PressureIn[Cell(q)]=float2(0,div);
}
[numthreads(8,4,4)]
void CsJacobi(uint3 id:SV_DispatchThreadID) {
    int3 q=LocalCell(id);
    if(Solid(q)){PressureOut[Cell(q)]=0;return;}
    float div=PressureIn[Cell(q)].y;
    float sum=Pressure(q+X)+Pressure(q-X)+Pressure(q+Y)+Pressure(q-Y)+Pressure(q+Z)+Pressure(q-Z);
    float degree=6;
    if(Grids[Domain].count!=0u)
        degree-=float(Solid(q+X))+float(Solid(q-X))+float(Solid(q+Y))+float(Solid(q-Y))+float(Solid(q+Z))+float(Solid(q-Z));
    PressureOut[Cell(q)]=float2((sum-div)/max(1.0,degree),div);
}
[numthreads(8,4,4)]
void CsProject(uint3 id:SV_DispatchThreadID) {
    int3 q=LocalCell(id);
    if(Solid(q)){Air[Cell(q)]=0;return;}
    float4 a=Transport[Cell(q)];
    a.xyz-=float3(Pressure(q+X),Pressure(q+Y),Pressure(q+Z))-Pressure(q);
    if(Grids[Domain].count!=0u)a.xyz*=OpenFaces(q);
    a.xyz-=Background(float3(q)+BaseOfFlow()).xyz; // store the residual only
    Air[Cell(q)]=a;
}
[numthreads(SIMGROUP, 1, 1)]
void CsSimulate(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    if (gi < DisturberCount) Shared[gi] = Disturbers[gi];
    GroupMemoryBarrierWithGroupSync();
    if (id.x >= Count) return;
    GpuParticle p = P[id.x];
    if (!Alive(p, Now)) return;
    float dt = Now - max(Prev, p.born);
    if (!(dt > 0.0)) return;
    GpuDesc d = Descs[p.desc];
    float3 u = 0.0;
    // A cloud's home and position are both co-moving. Wakes, unlike
    // the spring, are sampled at the actual point in the scene.
    float3 worldPos=p.pos;
    if(d.emissive<0)worldPos.xz+=SkyTravel;
    if (d.stir > 0.0 && DisturberCount > 0u) u = Induced(worldPos, PuffSize(p, d, Now), p.born, Now) * d.stir;
    float3 relative=worldPos-Origin;
    if(Domains>1u) {
        float3 second=worldPos-SecondOrigin;
        float3 centre=float3(16,6,16);
        if(dot(second-centre,second-centre)<dot(relative-centre,relative-centre)){
            Domain=1;relative=second;
        }
    }
    bool local=FlowDt>0 && d.windFollow>0 && Inside(int3(floor(relative+.5)));
    float ul = length(u);
    if(local) {
        float3 border=min(relative+.5,float3(Dims)-relative-.5);
        float weight=saturate(min(border.x,min(border.y,border.z))*.5);
        float3 field=SampleAir(relative).xyz;
        // Shear mixes smoke. A uniform translation does not dilute it.
        float3 shear=SampleAir(relative+float3(0,1,0)).xyz-field;
        u+=field*weight*d.windFollow;
        ul+=length(shear)*weight*d.windFollow;
    }
    float keep = pow(max(0.0, 1.0 - d.drag), dt) * exp(-COUPLE * saturate(ul * 0.5) * dt);
    // Macro cloud motion is already in SkyTravel. Only local differences
    // can move its constituent particles relative to their cloud bank.
    float3 airSpeed=0;
    [branch] if(d.windFollow!=0.0) {
        airSpeed=Background(worldPos).xyz;
        if(d.emissive<0)airSpeed-=Wind;
    }
    float3 target = airSpeed*d.windFollow+u;
    p.vel = target + (p.vel - target) * keep;
    p.vel.y += d.buoyancy * dt;
    if (d.home > 0.0) p.vel += (p.home - p.pos) * d.home * dt;
    if(local && Grids[Domain].count!=0u && !Solid(int3(floor(relative+.5)))) {
        // Segment sweep at half-cell spacing, slide on open axes.
        float3 move=p.vel*dt;
        float farthest=max(abs(move.x),max(abs(move.y),abs(move.z)));
        int steps=clamp(int(ceil(farthest*2)),1,64);
        float3 at=relative;
        [loop] for(int k=0;k<steps;k++) {
            float3 delta=move/float(steps);
            if(Solid(int3(floor(at+delta+.5)))) {
                [unroll] for(int axis=0;axis<3;axis++) {
                    float3 next=at;next[axis]+=delta[axis];
                    if(Solid(int3(floor(next+.5)))){p.vel[axis]=0;move[axis]=0;}
                    else at=next;
                }
            } else at+=delta;
        }
        p.pos+=at-relative;
    } else p.pos+=p.vel*dt;
    p.rot += p.spin * dt;
    float g = ul / STIRSPEED;
    p.stir = min(STIRMOST, p.stir + g * g * dt) * exp(-d.recover * dt);
    P[id.x] = p;
}

)hlsl"
R"hlsl(
// ---- the view ----
Instance BuildInstance(GpuParticle p, GpuDesc d, float now) {
    Instance o;
    float age = now - p.born;
    float t = age / p.life;
    o.pos = p.pos;
    if(d.emissive<0)o.pos.xz+=ViewTravel;
    float spread = 1.0 + p.stir;
    float expansion = CurveAt(d.sizeT, d.sizeV, d.sizeN, t);
    o.size = p.size0 * expansion * spread;
    float m = saturate(CurveAt(d.mixT, d.mixV, d.mixN, t));
    o.color.rgb = d.color0 + (d.color1 - d.color0) * m;
    float a = saturate(CurveAt(d.alphaT, d.alphaV, d.alphaN, t));
    [branch] if (d.opticalMass > 0.0) {
        float radius = expansion * spread;
        a = 1.0 - exp(-d.opticalMass * a / max(radius * radius, 1.e-5));
    } else a /= spread * spread;
    if (d.fadeIn > 0.0) a *= saturate(age / d.fadeIn);
    if (p.kill < NEVER && p.killFade > 0.0) a *= saturate((p.kill - now) / p.killFade);
    o.color.a = a;
    o.rot = p.rot;
    float f = 0.0;
    if (Frames > 1u) {
        float last = (float)(Frames - 1u);
        f = d.frameRate > 0.0 ? fmod(p.frame0 + age * d.frameRate, last) : t * last;
        f = clamp(f, 0.0, last);
    }
    o.frame = f; o.soft = d.soft; o.emissive = d.emissive;
    return o;
}
// gpufx_sim.h Coverage.
float CoverOf(Instance o) {
    float3 v = mul(float4(o.pos, 1.0), View).xyz;
    float s = o.size;
    if (!Finite3(v) || !Finite(s)) return 0.0;   // NaN would end as min(1, NaN) = 1: a whole screen of the budget
    if (!(s > 0.0)) return 0.0;
    float centre = length(v);
    if (centre <= 0.25 * s) return 0.0;
    float d = LookNegZ != 0u ? -v.z : v.z;
    if (d <= s) return d <= -s ? 0.0 : 1.0;
    // Determinant of the projected cloud card in Vs. Match CPU Coverage.
    float area = 1.0;
    if (o.emissive < 0.0)
        area -= (1.0-clamp(63.0/s,0.22,0.72))*saturate(dot(View._21_22,View._21_22));
    return min(1.0, area * s * s * ProjScale / (d * d));
}
int CoverBucket(float c) {
    float b = (log2(min(c, 1.0)) + 32.0) * 4.0;
    return clamp((int)floor(b), 0, 127);
}
float BucketCover(uint b) { return exp2(((float)b + 0.5) / 4.0 - 32.0); }
float SerialUnit(uint id) {
    id ^= id >> 16; id *= 0x7FEB352Du; id ^= id >> 15; id *= 0x846CA68Bu; id ^= id >> 16;
    return (float)(id >> 8) * (1.0 / 16777216.0);
}
uint DepthKey(float ahead) {
    uint u = asuint(ahead);
    u ^= (u >> 31) != 0u ? 0xFFFFFFFFu : 0x80000000u;
    return ~u;
}
[numthreads(256, 1, 1)]
void CsCull(uint3 id : SV_DispatchThreadID) {
    if (id.x >= N) return;
    float c = 0.0;
    if (id.x < Live) {
        GpuParticle p = P[id.x];
        if (p.desc != NO_DESC && Alive(p, ViewNow)) {
            Instance o = BuildInstance(p, Descs[p.desc], ViewNow);
            c = CoverOf(o);
            Inst[id.x] = o;
            if (c > 0.0) InterlockedAdd(Hist[CoverBucket(c)], 1u);
        }
    }
    Cover[id.x] = c;
}
[numthreads(1, 1, 1)]
void CsCap() {
    float total = 0.0, rest = 0.0;
    for (uint j = 0; j < 128u; ++j) { float n = (float)Hist[j]; total += n * BucketCover(j); rest += n; }
    float cap = NEVER;
    if (total > Budget && Budget > 0.0) {
        float below = 0.0;
        bool found = false;
        for (uint b = 0; b < 128u; ++b) {
            uint n = Hist[b];
            if (found || n == 0u) continue;
            float cv = BucketCover(b);
            if (below + rest * cv >= Budget) { cap = (Budget - below) / rest; found = true; }
            else { below += (float)n * cv; rest -= (float)n; }
        }
    }
    Misc[0] = asuint(cap);
    Misc[1] = 0u;
}
// N is padded to a multiple of 1024 by Prepare. CsCull wrote zero cover in the padding.
uint2 MakeKey(uint slot) {
    float c = Cover[slot];
    uint key = 0xFFFFFFFFu;
    if (c > 0.0) {
        float cap = asfloat(Misc[0]);
        bool keep = true;
        Instance o = Inst[slot];
        if (c > cap) {
            float k = cap / c;
            keep = SerialUnit(P[slot].serial) < k;
            if (keep) { o.color.a = 1.0 - pow(1.0 - saturate(o.color.a), 1.0 / k); Inst[slot] = o; }
        }
        if (keep) {
            float z = mul(float4(o.pos, 1.0), View).z;
            key = DepthKey(LookNegZ != 0u ? -z : z);
            InterlockedAdd(Misc[1], 1u);
        }
    }
    return uint2(key, slot);
}
bool KeyLess(uint2 a, uint2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); }
groupshared uint2 SortShared[1024];
// Insert a zero at the stride bit. Each lane owns both elements of one
// disjoint pair, so no second lane has to read them before we write.
uint PairLow(uint lane, uint j) { return (lane << 1) - (lane & (j - 1u)); }
void SortStep(uint gi, uint base, uint k, uint j) {
    uint i = PairLow(gi, j);
    uint2 a = SortShared[i], b = SortShared[i + j];
    bool exchange = KeyLess(b, a) == (((base + i) & k) == 0u);
    SortShared[i] = exchange ? b : a;
    SortShared[i + j] = exchange ? a : b;
    GroupMemoryBarrierWithGroupSync();
}
[numthreads(512, 1, 1)]
void CsSortLocal(uint3 group : SV_GroupID, uint gi : SV_GroupIndex) {
    uint base = group.x * 1024u;
    SortShared[gi] = MakeKey(base + gi);
    SortShared[gi + 512u] = MakeKey(base + gi + 512u);
    GroupMemoryBarrierWithGroupSync();
    for (uint k = 2u; k <= 1024u; k <<= 1)
        for (uint j = k >> 1; j > 0u; j >>= 1) SortStep(gi, base, k, j);
    Keys[base + gi] = SortShared[gi];
    Keys[base + gi + 512u] = SortShared[gi + 512u];
}
[numthreads(256, 1, 1)]
void CsSortGlobal(uint3 id : SV_DispatchThreadID) {
    if (id.x >= N / 2u) return;
    uint i = PairLow(id.x, SortJ);
    uint2 a = Keys[i], b = Keys[i + SortJ];
    bool asc = (i & SortK) == 0u;
    if (KeyLess(b, a) == asc) { Keys[i] = b; Keys[i + SortJ] = a; }
}
[numthreads(512, 1, 1)]
void CsSortMerge(uint3 group : SV_GroupID, uint gi : SV_GroupIndex) {
    uint base = group.x * 1024u;
    SortShared[gi] = Keys[base + gi];
    SortShared[gi + 512u] = Keys[base + gi + 512u];
    GroupMemoryBarrierWithGroupSync();
    for (uint j = 512u; j > 0u; j >>= 1) SortStep(gi, base, SortK, j);
    Keys[base + gi] = SortShared[gi];
    Keys[base + gi + 512u] = SortShared[gi + 512u];
}
[numthreads(256, 1, 1)]
void CsGather(uint3 id : SV_DispatchThreadID) {
    uint count = Misc[1];
    if (id.x == 0u) { Args[0] = 4u; Args[1] = count; Args[2] = 0u; Args[3] = 0u; }
    if (id.x < count && id.x < N) Out[id.x] = Inst[Keys[id.x].y];
}
)hlsl";

using compute12::SimConstants;
using compute12::BoundaryConstants;
using compute12::ViewConstants;
using compute12::SortConstants;
static_assert(sizeof(BoundaryConstants)==2*2064+32*16+128*16,"HLSL Boundaries b3 layout");
static_assert(windflow::kWindRegions==6 && sizeof(SimConstants)==1296+6*32 && sizeof(ViewConstants)==112 && sizeof(SortConstants)==16,"constant buffer sizes");

constexpr int kRecordChunk=compute12::kChunk;
// CsSimulate's group: each thread loads at most one disturber into groupshared Shared[MOSTDISTURBERS] (both handed to
// the HLSL as macros from here), so every disturber must have its thread, and Shared must fit cs_5_0's 32 KB.
static_assert(kMostDisturbers<=kSimGroup,"CsSimulate loads one disturber a thread");
static_assert(kMostDisturbers*sizeof(Disturber)<=32768,"groupshared Shared[] within cs_5_0's 32 KB");

template<class T> bool Upload(ID3D11DeviceContext* c,ID3D11Buffer* b,const T& v) noexcept {
    D3D11_MAPPED_SUBRESOURCE m{};
    if(FAILED(c->Map(b,0,D3D11_MAP_WRITE_DISCARD,0,&m)))return false;
    std::memcpy(m.pData,&v,sizeof(v));
    c->Unmap(b,0);
    return true;
}
UINT Groups(int n,int per) noexcept { return static_cast<UINT>((n+per-1)/per); }

}  // namespace

// Each workgroup reads a contiguous range. Reuse the bucket allocations
// between steps and keep the insertion order for reproducible mixing.
bool ComputeSim::BinWindows(WindowTile (&bins)[128],const windflow::Ventilation& vents,const float* origin,UINT* accepted) {
    for(auto& bin:bins){bin.runs.clear();bin.size=0;}
    if(vents.jets.size()>UINT_MAX)return false;
    for(UINT index=0;index<vents.jets.size();++index) {
        const auto& jet=vents.jets[index];
        const float nx=jet.normal[0],nz=jet.normal[2];
        const float norm=nx*nx+nz*nz;
        if(!(norm>.99f && norm<1.01f && std::abs(jet.normal[1])<.01f &&
             jet.halfWidth>0.f && jet.halfHeight>0.f && jet.reach>0.f && std::abs(jet.speed)>.0001f) ||
           !std::isfinite(jet.center[0]+jet.center[1]+jet.center[2]+jet.halfWidth+jet.halfHeight+jet.speed+jet.heat+jet.reach))continue;
        // Tangent support = half width + 0.5 m, along-normal support <= 1 m.
        // Extra half-cell covers roundoff near an oblique cell boundary.
        const float side=jet.halfWidth+.5f;
        const float radius[]={side*std::abs(nz)+1.5f,jet.halfHeight+1.f,side*std::abs(nx)+1.5f};
        constexpr unsigned tile[]={8,4,4},cells[]={32,16,32};
        unsigned lo[3]{},hi[3]{};
        bool outside=false;
        for(unsigned j=0;j<3;++j) {
            const float c=jet.center[j]-origin[j];
            const float last=static_cast<float>(cells[j]-1);
            if(!(c+radius[j]>=0.f && c-radius[j]<=last)){outside=true;break;}
            lo[j]=static_cast<unsigned>(std::clamp(c-radius[j],0.f,last))/tile[j];
            hi[j]=static_cast<unsigned>(std::clamp(c+radius[j],0.f,last))/tile[j];
        }
        if(outside)continue;
        if(accepted)++*accepted;
        for(unsigned z=lo[2];z<=hi[2];++z)for(unsigned y=lo[1];y<=hi[1];++y)for(unsigned x=lo[0];x<=hi[0];++x) {
            auto& bin=bins[x+4*(y+4*z)];
            if(!bin.runs.empty() && bin.runs.back().first+bin.runs.back().count==index)
                ++bin.runs.back().count;
            else bin.runs.push_back({index,1});
            ++bin.size;
        }
    }
    return true;
}

bool ComputeSim::Owns(ID3D11DeviceContext* c) const noexcept {
    if(!ready_ || !c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    ComPtr<ID3D11Device> owner;
    c->GetDevice(&owner);
    return owner && owner.Get()==device_.Get();
}

compute12::Solver* ComputeSim::Compute12(ID3D11DeviceContext* dc,bool clear) noexcept {
    if(!native_ || !native_->Authorize(dc,clear,particles_.Get(),flowBuffers_[0].Get(),flowLive_?domains_:0))
        return nullptr;
    return native_.get();
}

bool ComputeSim::Init(ID3D11Device* device,CompileFn compile,compute12::Mode requested) noexcept {
#ifdef EDF6VehicleCrew_EXPORTS
    const auto& config=Cfg();
    requested=compute12::RequestedMode(config.debug,config.nativeCompute12);
#endif
    // Tried once a device, as the Renderer is made once a device: another device (the old one lost, the game's made
    // anew) builds everything again on it; the same one answers what it answered. A device removed since is not ready
    // (nothing of it can run) until a new device comes.
    if(tried_ && device==triedOn_.Get()) {
        if(ready_ && device && FAILED(device->GetDeviceRemovedReason())) {
            Reset();tried_=true;triedOn_=device;failure_="the device was removed";
        }
        if(ready_)Select(requested);
        return ready_;
    }
    Reset();
    tried_=true;triedOn_=device;
    ready_=Make(device,compile);
    if(ready_)Select(requested);
    if(!ready_){const char* why=failure_;Reset();failure_=why;tried_=true;triedOn_=device;}
    fresh_=ready_;   // the new buffers hold nothing known: the first Simulate empties every slot
    return ready_;
}

void ComputeSim::Reset() noexcept {
    *this=ComputeSim{};
}

static bool OrderedDivergence(ID3D11Device* host) noexcept {
    // Keep the source PSO for all other device families. In particular
    // 11-on-12 has a different reference compiler from direct DX11.
    Microsoft::WRL::ComPtr<ID3D11On12Device> translated;
    if(SUCCEEDED(host->QueryInterface(IID_PPV_ARGS(&translated))))return false;
    Microsoft::WRL::ComPtr<IDXGIDevice> dx;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if(FAILED(host->QueryInterface(IID_PPV_ARGS(&dx))) || FAILED(dx->GetAdapter(&adapter)) ||
       !adapter || FAILED(adapter->GetDesc(&desc)))return false;
#ifndef EDF6VehicleCrew_EXPORTS
    if(desc.VendorId==0x1414 && desc.DeviceId==0x8c)return true; // WARP fixture
#endif
    return desc.VendorId==0x10de;
}

void ComputeSim::Select(compute12::Mode requested) noexcept {
    if(selected_==requested)return;
    // Never recreate the authoritative DX11 simulation on an INI change.
    // The new peer must recover from those buffers and pass fresh proofs.
    selected_=requested;
    native_.reset();
    if(requested==compute12::Mode::Off || !previous_)return;
    native_.reset(new(std::nothrow) compute12::Solver);
    if(!native_)return;
    compute12::Program programs[compute12::kKernels]{};
    for(unsigned i=0;i<compute12::kKernels;++i) {
        const auto& code=previous_->code[i];
#ifdef EDF6_EMBED_DXBC
        programs[i]={code->GetBufferPointer(),code->GetBufferSize()};
#else
        programs[i]={code.data(),code.size()};
#endif
    }
    if(OrderedDivergence(device_.Get())) {
        // The DX11 bytecode above is deliberately unchanged. Compile
        // only the alternative DX12 kernel, once on this device.
        auto& code=previous_->divergence;
        if(code.empty())try {
            // A reload may enable the native peer long after the caller
            // unloaded its shader compiler. The temporary blob must die
            // before our own, short-lived system DLL reference.
            struct Runtime {
                HMODULE module=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
                ~Runtime() {if(module)FreeLibrary(module);}
            } runtime;
            const auto compile=dx12::Entry<CompileFn>(runtime.module,"D3DCompile");
            ComPtr<ID3DBlob> blob;
            ComputeDefines defines;
            defines.macros.insert(defines.macros.begin(),D3D_SHADER_MACRO{"GPUFX_ORDERED_DIVERGENCE","1"});
            if(!compile || FAILED(compile(kCompute,sizeof(kCompute)-1,"gpufx_compute",
                            defines.macros.data(),nullptr,"CsDiverge","cs_5_0",dxbc::kFlags,0,&blob,nullptr)) || !blob) {
                native_->Block("ordered divergence compile");return;
            }
            const auto* data=static_cast<const unsigned char*>(blob->GetBufferPointer());
            code.assign(data,data+blob->GetBufferSize());
        } catch(...) {native_->Block("ordered divergence allocation");return;}
        programs[static_cast<unsigned>(compute12::Kernel::Diverge)]={code.data(),code.size()};
    }
    if(!native_->Init(device_.Get(),requested,programs))return;
    if(previous_->initialized)native_->Descriptions(previous_->descriptions,previous_->initialized);
    if(flowLive_)native_->Remember(previous_->boundary);
}

bool ComputeSim::Make(ID3D11Device* device,CompileFn compile) noexcept {
    try {
#ifdef EDF6_EMBED_DXBC
        (void)compile;
        if(!device){failure_="no device";return false;}
#else
        if(!device || !compile){failure_="no device or compiler";return false;}
#endif
        if(device->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0){failure_="feature level below 11_0 (no cs_5_0)";return false;}
        device_=device;
#ifndef EDF6_EMBED_DXBC
        const ComputeDefines defines;
#endif
        struct Entry { const char* name;ComPtr<ID3D11ComputeShader>* cs; };
        const Entry entries[]={{"CsAdvect",&advect_},{"CsDiverge",&diverge_},{"CsJacobi",&jacobi_},{"CsProject",&project_},
            {"CsClear",&clear_},{"CsShift",&shift_},{"CsSpawn",&spawn_},{"CsSimulate",&simulate_},{"CsCull",&cull_},{"CsCap",&cap_},
            {"CsSortLocal",&sortLocal_},{"CsSortGlobal",&sortGlobal_},{"CsSortMerge",&sortMerge_},{"CsGather",&gather_}};
        static_assert(std::size(entries)==compute12::kKernels);
        // Failure to keep the optional peer state never disables DX11.
        previous_.reset(new(std::nothrow) PreviousInputs);
        for(const Entry& e:entries) {
            dxbc::Code code;
#ifdef EDF6_EMBED_DXBC
            if(!dxbc::Get("gpufx_compute",e.name,"cs_5_0",code)) {
                failure_="missing embedded compute shader";
                return false;
            }
#else
            ComPtr<ID3DBlob> errors;
            if(FAILED(compile(kCompute,sizeof(kCompute)-1,"gpufx_compute",defines.macros.data(),nullptr,e.name,"cs_5_0",
                              dxbc::kFlags,0,&code,&errors))) {
                if(errors)std::fprintf(stderr,"gpufx_compute %s: %.*s\n",e.name,static_cast<int>(errors->GetBufferSize()),
                                       static_cast<const char*>(errors->GetBufferPointer()));
                failure_="a compute shader did not compile";
                return false;
            }
#endif
            if(previous_) {
                auto& saved=previous_->code[static_cast<std::size_t>(&e-entries)];
#ifdef EDF6_EMBED_DXBC
                saved=code;
#else
                const auto* data=static_cast<const unsigned char*>(code->GetBufferPointer());
                try {saved.assign(data,data+code->GetBufferSize());}
                catch(...) {previous_.reset();} // keep the complete reference path
#endif
            }
            if(FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,e.cs->GetAddressOf()))) {
                failure_="a compute shader was refused";
                return false;
            }
        }
        auto structured=[&](UINT stride,UINT count,UINT bind,ComPtr<ID3D11Buffer>& b,D3D11_USAGE usage=D3D11_USAGE_DEFAULT) {
            D3D11_BUFFER_DESC d{};d.ByteWidth=stride*count;d.Usage=usage;d.BindFlags=bind;
            d.CPUAccessFlags=usage==D3D11_USAGE_DYNAMIC ? static_cast<UINT>(D3D11_CPU_ACCESS_WRITE) : 0u;
            d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;d.StructureByteStride=stride;
            return SUCCEEDED(device->CreateBuffer(&d,nullptr,&b));
        };
        auto typed=[&](UINT count,UINT misc,ComPtr<ID3D11Buffer>& b,ComPtr<ID3D11UnorderedAccessView>& uav) {
            D3D11_BUFFER_DESC d{};d.ByteWidth=4*count;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_UNORDERED_ACCESS;d.MiscFlags=misc;
            if(FAILED(device->CreateBuffer(&d,nullptr,&b)))return false;
            D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_R32_UINT;u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
            u.Buffer.NumElements=count;
            return SUCCEEDED(device->CreateUnorderedAccessView(b.Get(),&u,&uav));
        };
        auto uavOf=[&](ID3D11Buffer* b,UINT count,ComPtr<ID3D11UnorderedAccessView>& uav) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_UNKNOWN;u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
            u.Buffer.NumElements=count;
            return SUCCEEDED(device->CreateUnorderedAccessView(b,&u,&uav));
        };
        auto srvOf=[&](ID3D11Buffer* b,UINT count,ComPtr<ID3D11ShaderResourceView>& srv) {
            D3D11_SHADER_RESOURCE_VIEW_DESC s{};s.Format=DXGI_FORMAT_UNKNOWN;s.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
            s.Buffer.NumElements=count;
            return SUCCEEDED(device->CreateShaderResourceView(b,&s,&srv));
        };
        constexpr UINT kSlots=kGpuParticles;
        const UINT uav=D3D11_BIND_UNORDERED_ACCESS,srv=D3D11_BIND_SHADER_RESOURCE;
        const bool ok=structured(sizeof(GpuParticle),kSlots,uav,particles_) && uavOf(particles_.Get(),kSlots,particlesUav_) &&
            structured(sizeof(Instance),kSlots,uav,inst_) && uavOf(inst_.Get(),kSlots,instUav_) &&
            structured(4,kSlots,uav,cover_) && uavOf(cover_.Get(),kSlots,coverUav_) &&
            structured(8,kSlots,uav,keysBuf_) && uavOf(keysBuf_.Get(),kSlots,keysUav_) &&
            structured(sizeof(Instance),kSlots,uav|srv,out_) && uavOf(out_.Get(),kSlots,outUav_) && srvOf(out_.Get(),kSlots,outSrv_) &&
            typed(kCoverBuckets,0,hist_,histUav_) && typed(4,0,misc_,miscUav_) &&
            typed(4,D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS,args_,argsUav_) &&
            structured(sizeof(SpawnRecord),kRecordChunk,srv,records_,D3D11_USAGE_DYNAMIC) && srvOf(records_.Get(),kRecordChunk,recordsSrv_) &&
            structured(sizeof(GpuDesc),kDescs,srv,descs_) && srvOf(descs_.Get(),kDescs,descsSrv_) &&
            structured(sizeof(Disturber),kMostDisturbers,srv,disturbers_,D3D11_USAGE_DYNAMIC) &&
            srvOf(disturbers_.Get(),kMostDisturbers,disturbersSrv_);
        for(int i=0;i<4;++i) {
            constexpr UINT cells=2*32*16*32;
            if(!structured(i<2 ? 16u : 8u,cells,uav,flowBuffers_[i]) || !uavOf(flowBuffers_[i].Get(),cells,flow_[i])) {
                failure_="local air buffer";return false;
            }
        }
        if(!ok){failure_="a compute buffer was refused";return false;}
        D3D11_BUFFER_DESC cb{};cb.Usage=D3D11_USAGE_DYNAMIC;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;cb.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        cb.ByteWidth=sizeof(BoundaryConstants);
        if(FAILED(device->CreateBuffer(&cb,nullptr,&walls_))){failure_="boundary buffer";return false;}
        cb.ByteWidth=sizeof(SimConstants);
        if(FAILED(device->CreateBuffer(&cb,nullptr,&simCb_))){failure_="a constant buffer was refused";return false;}
        cb.ByteWidth=sizeof(ViewConstants);
        if(FAILED(device->CreateBuffer(&cb,nullptr,&viewCb_))){failure_="a constant buffer was refused";return false;}
        cb.ByteWidth=sizeof(SortConstants);
        if(FAILED(device->CreateBuffer(&cb,nullptr,&sortCb_))){failure_="a constant buffer was refused";return false;}
        return true;
    } catch(...) { failure_="out of memory";return false; }
}

bool ComputeSim::EnsureGridSampler() noexcept {
    if(!gridSampler_) {
        D3D11_SAMPLER_DESC d{};
        d.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        d.AddressU=d.AddressV=d.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        d.MaxAnisotropy=1;d.ComparisonFunc=D3D11_COMPARISON_NEVER;
        if(FAILED(device_->CreateSamplerState(&d,&gridSampler_)))return false;
    }
    return true;
}
bool ComputeSim::FillGrid(ID3D11DeviceContext* c,const std::shared_ptr<const windflow::Grid>& grid,WindField& field) noexcept {
    if(!grid || !EnsureGridSampler())return false;
    const auto& g=*grid;
    if(field.serial!=g.serial) {
        const unsigned next=field.active^1u;
        Volume& volume=field.volumes[next];
        if(volume.nx!=g.nx || volume.nz!=g.nz) {
            D3D11_TEXTURE3D_DESC desc{};
            desc.Width=g.nx;desc.Height=g.nz;desc.Depth=windflow::kLevels+1;
            desc.MipLevels=1;desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
            desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            Volume fresh;
            if(FAILED(device_->CreateTexture3D(&desc,nullptr,&fresh.texture)) ||
               FAILED(device_->CreateShaderResourceView(fresh.texture.Get(),nullptr,&fresh.view)))return false;
            fresh.nx=g.nx;fresh.nz=g.nz;
            volume=std::move(fresh);
        }
        const UINT pitch=static_cast<UINT>(sizeof(windflow::Value))*g.nx;
        crew::coverage::Host11(crew::coverage::HostStage::compute,c).UpdateSubresource(volume.texture.Get(),0,nullptr,g.values.data(),pitch,pitch*g.nz);
        field.active=next;field.serial=g.serial;field.uploaded=grid;++gridUploads_;
    }
    return true;
}

void ComputeSim::Unbind(ID3D11DeviceContext* c) noexcept {
    ID3D11UnorderedAccessView* none[8]{};
    c->CSSetUnorderedAccessViews(0,8,none,nullptr);
    ID3D11ShaderResourceView* noSrv[4+windflow::kWindRegions]{};
    c->CSSetShaderResources(0,4+windflow::kWindRegions,noSrv);
    ID3D11SamplerState* noSampler=nullptr;
    c->CSSetSamplers(0,1,&noSampler);
    ID3D11Buffer* noCb[4]{};
    c->CSSetConstantBuffers(0,4,noCb);
    c->CSSetShader(nullptr,nullptr,0);
}

// Byte address for the diagnostic cell in the same layout as HLSL Cell().
static D3D11_BOX ProbeCell(const windflow::WindowProbe& shot) noexcept {
    const auto* q=shot.cell;
    const UINT first=16u*((shot.player ? 0u : 16384u)+UINT(q[0]+32*(q[1]+16*q[2])));
    return {first,0,0,first+16,1,1};
}

// Pull only the 16-byte cell by each local ear, not the field. Poll
// old copies with DO_NOT_WAIT. A missed copy leaves the acoustic model on
// its last valid sample and never inserts a CPU/GPU synchronization.
void ComputeSim::ReadWind(ID3D11DeviceContext* c,bool stepped,const Observation& test) noexcept {
    Readback* freeSlot=nullptr;
    for(auto& r:ears_) {
        if(r.reading.count) {
            D3D11_MAPPED_SUBRESOURCE m{};
            const auto hr=c->Map(r.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)continue;
            if(SUCCEEDED(hr)) {
                if(r.reading.when>lastAir_.when) {
                    for(unsigned i=0;i<r.reading.count;++i)
                        std::memcpy(r.reading.rows[i].sample,static_cast<unsigned char*>(m.pData)+i*16,16);
                    lastAir_=r.reading;
                }
#ifdef EDF6VehicleCrew_EXPORTS
                if(const auto& shot=r.test.target) {
                    const auto& j=shot->target;
                    float pre[4],post[4];
                    std::memcpy(pre,static_cast<unsigned char*>(m.pData)+16,16);
                    std::memcpy(post,static_cast<unsigned char*>(m.pData)+32,16);
                    const float speed=pre[0]*j.normal[0]+pre[2]*j.normal[2];
                    const float residual=post[0]*j.normal[0]+post[2]*j.normal[2];
                    const auto predicted=boundary::Response(*shot,!shot->player && r.test.clean);
                    if(shot->player) {
                        const auto* q=shot->cell;
                        const auto* base=shot->walls->base;
                        float control[4];
                        std::memcpy(control,static_cast<unsigned char*>(m.pData)+48,16);
                        const float off=control[0]*j.normal[0]+control[2]*j.normal[2];
                        Log("WIND gpu_player source=player_primary serial=%llu building=%llu part=%u "
                            "center=(%.5f,%.5f,%.5f) paired=%u player_domains=%u cell=(%d,%d,%d) "
                            "base=(%.5f,%.5f,%.5f) normal=(%.8f,%.8f) half=(%.5f,%.5f) "
                            "nearby=%zu unique=%u refs=%u masked=%u ready=%u "
                            "expected=%.8f control=%.8f pre=%.8f residual=%.8f time=%.5f "
                            "audit=%u contributing=%u gain=%.8f weighted=%.8f",
                            static_cast<unsigned long long>(shot->serial),static_cast<unsigned long long>(shot->building),
                            shot->part,j.center[0],j.center[1],j.center[2],shot->paired ? 1u : 0u,r.reading.count,
                            q[0],q[1],q[2],base[0],base[1],base[2],j.normal[0],j.normal[2],
                            j.halfWidth,j.halfHeight,shot->local.jets.size(),
                            r.test.primary,r.test.references,shot->walls->Solid(q[0],q[1],q[2]) ? 1u : 0u,
                            shot->ready ? 1u : 0u,j.speed,off,speed,residual,r.reading.when,
                            predicted.auditable ? 1u : 0u,predicted.contributing,predicted.gain,predicted.target);
                    } else Log("WIND gpu_window source=offline_secondary serial=%llu building=%llu part=%u "
                        "center=(%.5f,%.5f,%.5f) paired=%u player_domains=%u natural=%u nearby=%zu "
                        "mode=%s unique=%u refs=%u masked=%u ready=%u clean=%u "
                        "expected=%.8f pre=%.8f residual=%.8f time=%.5f "
                        "audit=%u contributing=%u gain=%.8f weighted=%.8f "
                        "closed_axes=%u nx=%.9g nz=%.9g px=%.9g pz=%.9g rx=%.9g rz=%.9g",
                        static_cast<unsigned long long>(shot->serial),static_cast<unsigned long long>(shot->building),
                        shot->part,j.center[0],j.center[1],j.center[2],shot->paired ? 1u : 0u,r.reading.count,
                        r.test.primary,shot->local.jets.size(),r.test.control ? "control" : "live",
                        r.test.unique,r.test.references,shot->walls->Solid(16,7,16) ? 1u : 0u,
                        shot->ready ? 1u : 0u,r.test.clean ? 1u : 0u,j.speed,speed,residual,r.reading.when,
                        predicted.auditable ? 1u : 0u,predicted.contributing,predicted.gain,predicted.target,
                        predicted.closedAxes,j.normal[0],j.normal[2],pre[0],pre[2],post[0],post[2]);
                }
#endif
                c->Unmap(r.staging.Get(),0);
            }
            r.test={};r.reading={};
        }
        if(!freeSlot)freeSlot=&r;
    }
    if(!stepped || !freeSlot || !domains_)return;
    auto& r=*freeSlot;
    if(!r.staging || (test.target && !r.extended)) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=test.target ? 64u : 32u;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> replacement;
        if(FAILED(device_->CreateBuffer(&d,nullptr,&replacement)))return;
        r.staging=std::move(replacement);r.extended=bool(test.target);
    }
    r.test=test;
    if(test.target && domains_==1) {
        // Dedicated slots never become rows of the published AirReading.
        const auto cell=ProbeCell(*test.target);
        if(test.target->player)crew::coverage::Host11(crew::coverage::HostStage::compute,c).CopySubresourceRegion(r.staging.Get(),0,48,0,0,controlCell_.Get(),0,nullptr);
        crew::coverage::Host11(crew::coverage::HostStage::compute,c).CopySubresourceRegion(r.staging.Get(),0,16,0,0,flowBuffers_[1].Get(),0,&cell);
        crew::coverage::Host11(crew::coverage::HostStage::compute,c).CopySubresourceRegion(r.staging.Get(),0,32,0,0,flowBuffers_[0].Get(),0,&cell);
    }
    r.reading.when=flowAt_;r.reading.count=domains_;
    constexpr unsigned local[3]{16,7,16};
    for(unsigned i=0;i<domains_;++i) {
        for(int j=0;j<3;++j)r.reading.rows[i].cell[j]=flowOrigin_[i][j]+float(local[j]);
        const UINT at=16u*(i*16384+local[0]+32*(local[1]+16*local[2]));
        const D3D11_BOX region{at,0,0,at+16,1,1};
        crew::coverage::Host11(crew::coverage::HostStage::compute,c).CopySubresourceRegion(r.staging.Get(),0,i*16,0,0,flowBuffers_[0].Get(),0,&region);
    }
}

bool ComputeSim::Simulate(ID3D11DeviceContext* c,const SimFrame& f) noexcept {
    if(!Owns(c))return false;
    if(f.descs && f.descCount>0 && (f.clear || fresh_ || f.descVersion!=descVersion_)) {
        D3D11_BOX box{0,0,0,static_cast<UINT>(sizeof(GpuDesc))*static_cast<UINT>((std::min)(f.descCount,kDescs)),1,1};
        crew::coverage::Host11(crew::coverage::HostStage::compute,c).UpdateSubresource(descs_.Get(),0,&box,f.descs,0,0);
        const auto count=static_cast<unsigned>((std::min)(f.descCount,kDescs));
        if(previous_) {
            std::memcpy(previous_->descriptions,f.descs,count*sizeof(GpuDesc));
            previous_->initialized=(std::max)(count,previous_->initialized);
        }
        if(native_)native_->Descriptions(f.descs,count);
        descVersion_=f.descVersion;
    }
    // A new device's slots hold nothing the pool wrote (the particles it still counts are lost: never drawn, their
    // slots rewritten when reused).
    bool steppedAir=false,advancedWithProducer=false;
    Observation observed;
    const bool clear=f.clear || fresh_;
    auto* const solver=Compute12(c,clear);
    compute12::Grids grids{};
    const auto gridEpoch=windtexture::Epoch();
    if(clear || !f.ambient.grid || !f.ambient.grid->Valid())publishedGrid_.reset();
    SimConstants k{};
    k.travel=f.sky;
    k.now=f.now;k.prev=clear ? 0.0f : now_;k.count=static_cast<std::uint32_t>(kGpuParticles);
    std::memcpy(k.wind,f.wind,sizeof(k.wind));
    k.disturbers=static_cast<std::uint32_t>(std::clamp(f.disturberCount,0,kMostDisturbers));
    // Any upload refused: false, the clock not advanced and nothing stepped. The caller keeps the frame's records and
    // hands them in again (merged with the next frame's): a write record rewrites its slot's birth state and a kill
    // record its kill, so applying one twice is applying it once, and the next step starts from the old clock.
    const auto fail=[&]() noexcept { publishedGrid_.reset();Unbind(c);return false; };
    ID3D11Buffer* cbs[1]={simCb_.Get()};
    ID3D11UnorderedAccessView* u0=particlesUav_.Get();
    c->CSSetUnorderedAccessViews(0,1,&u0,nullptr);
    c->CSSetConstantBuffers(0,1,cbs);
    compute12::Plan slots{compute12::Stage::Slots};
    slots.sim=&k;slots.clear=clear;slots.particles=particles_.Get();
    slots.shift=!clear && std::memcmp(moved_,f.moved,sizeof(moved_))!=0;
    if(slots.shift)for(int i=0;i<3;++i)slots.offset[i]=f.moved[i]-moved_[i];
    slots.records=f.records;
    slots.recordCount=f.records && f.recordCount>0 ? static_cast<unsigned>(f.recordCount) : 0;
    bool applied=false;
    const auto acceptOrigin=[&]() noexcept {
        applied=true;
        if(clear) {
            flowLive_=false;flowUntil_=0;flowAt_=0;domains_=0;
            for(auto& r:ears_){r.reading={};r.test={};r.staging.Reset();}
            probeSerial_=0;controlNext_=false;
            lastAir_={};
            fresh_=false;now_=0.0f;highWater_=0;
            std::memcpy(moved_,f.moved,sizeof(moved_));
        } else if(slots.shift) {
            for(auto& r:ears_)r.reading.MoveOrigin(slots.offset);
            lastAir_.MoveOrigin(slots.offset);
            for(auto& origin:flowOrigin_)for(int i=0;i<3;++i)origin[i]+=slots.offset[i];
            std::memcpy(moved_,f.moved,sizeof(moved_));
        }
    };
    const auto slotReference=[&]() noexcept {
        if(clear) {
            if(!Upload(c,simCb_.Get(),k))return fail();
            c->CSSetShader(clear_.Get(),nullptr,0);
            c->Dispatch(Groups(kGpuParticles,256),1,1);
            crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
        } else if(slots.shift) {
            // Before the records: those are at the new origin already. Counted as done at once, so a later upload refused
            // does not move the slots twice.
            SimConstants s=k;
            std::memcpy(s.wind,slots.offset,sizeof(s.wind));
            if(!Upload(c,simCb_.Get(),s))return fail();
            c->CSSetShader(shift_.Get(),nullptr,0);
            c->Dispatch(Groups(kGpuParticles,256),1,1);
            crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
        }
        acceptOrigin();
        // The records, a chunk at a time (one slot appears once in all of them: SlotPool and gpufx.cpp merge by slot).
        ID3D11ShaderResourceView* rs=recordsSrv_.Get();
        c->CSSetShaderResources(0,1,&rs);
        c->CSSetShader(spawn_.Get(),nullptr,0);
        for(int at=0;f.records && at<f.recordCount;at+=kRecordChunk) {
            const int n=(std::min)(kRecordChunk,f.recordCount-at);
            D3D11_MAPPED_SUBRESOURCE m{};
            if(FAILED(c->Map(records_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m)))return fail();
            std::memcpy(m.pData,f.records+at,sizeof(SpawnRecord)*static_cast<std::size_t>(n));
            c->Unmap(records_.Get(),0);
            k.records=static_cast<std::uint32_t>(n);
            if(!Upload(c,simCb_.Get(),k))return fail();
            c->Dispatch(Groups(n,256),1,1);
            crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
        }
        return true;
    };
    const int high=std::clamp(f.highWater,0,kGpuParticles);
    const unsigned fields=std::clamp(f.fields,1u,2u);
    const bool activeSource=f.sources.count || !f.ambient.windows[0].jets.empty() || (fields==2 && !f.ambient.windows[1].jets.empty()) ||
       (f.fields && (f.walls[0].count || (fields==2 && f.walls[1].count)));
    const auto needsSolve=[&]() noexcept {
        return !flowLive_ || f.now-flowAt_>=.04999f || fields!=domains_;
    };
    const auto bindGrid=[&]() noexcept {
        // CsSimulate and the volume kernels declare s0 even when the
        // no-grid branch takes only the uniform wind. Match the 12 sampler.
        if(f.now>now_ && EnsureGridSampler())c->CSSetSamplers(0,1,gridSampler_.GetAddressOf());
        if(const auto* grid=f.ambient.grid.get();grid && grid->Valid() && f.now>now_ &&
           std::isfinite(grid->dx+grid->dz+grid->minX+grid->minZ+f.ambient.moved[0]+f.ambient.moved[1]+f.ambient.moved[2]) &&
           FillGrid(c,f.ambient.grid,fields_[0])) {
            grids.values[0]=grid;
            k.mapCorner[0]=grid->minX+f.ambient.moved[0];
            k.mapCorner[1]=f.ambient.moved[1];
            k.mapCorner[2]=grid->minZ+f.ambient.moved[2];
            k.mapScale[0]=1.f/(static_cast<float>(grid->nx)*grid->dx);
            k.mapScale[1]=1.f/(static_cast<float>(grid->nz)*grid->dz);
            k.mapScale[2]=1.f/static_cast<float>(windflow::kLevels+1);
            k.mapScale[3]=static_cast<float>(windflow::kLevels-1);
            ID3D11ShaderResourceView* views[1+windflow::kWindRegions]={fields_[0].View()};
            for(unsigned i=0;i<windflow::kWindRegions;++i) {
                const auto* detail=f.ambient.detail[i].get();
                // A stale fine field cannot override a new parent publication.
                if(!detail || detail->serial!=grid->serial || !detail->Valid() ||
                   !std::isfinite(detail->dx+detail->dz+detail->minX+detail->minZ) ||
                   !FillGrid(c,f.ambient.detail[i],fields_[i+1]))continue;
                grids.values[i+1]=detail;
                views[i+1]=fields_[i+1].View();
                k.fineCorner[i][0]=detail->minX+f.ambient.moved[0];
                k.fineCorner[i][1]=f.ambient.moved[1];
                k.fineCorner[i][2]=detail->minZ+f.ambient.moved[2];
                k.fineScale[i][0]=1.f/(float(detail->nx)*detail->dx);
                k.fineScale[i][1]=1.f/(float(detail->nz)*detail->dz);
                k.fineScale[i][2]=float(detail->nx);k.fineScale[i][3]=float(detail->nz);
            }
            c->CSSetShaderResources(3,1+windflow::kWindRegions,views);
        }
    };
    const auto appendAdvance=[&](compute12::Plan& producer,compute12::Plan& next,SimConstants& params) noexcept {
        params.count=static_cast<unsigned>(high);
        params.records=0;
        next.sim=&params;next.grids=grids;
        next.particles=particles_.Get();next.disturbers=f.disturbers;
        producer.following=&next;producer.advanced=&advancedWithProducer;
    };
    bool bound=false;
    if(clear||slots.shift||slots.recordCount) {
        SimConstants next{};
        compute12::Plan advance{compute12::Stage::Advance};
        // If there is no intervening volume step, an approved group of
        // writes and its advance may use a single GPU handoff. No origin
        // or flow metadata is changed until the slots really commit.
        const bool active=f.now<(activeSource?f.now+4.f:flowUntil_);
        if(solver && solver->Status().mode==compute12::Mode::Native && !clear && !slots.shift &&
           high>0 && f.now>now_ && (!active || !needsSolve())) {
            bindGrid();bound=true;
            next=k;
            if(active) {
                next.flowDt=.05f;next.domains=domains_;
                std::memcpy(next.origin,flowOrigin_[0],sizeof(next.origin));
                std::memcpy(next.second,flowOrigin_[1],sizeof(next.second));
            }
            appendAdvance(slots,advance,next);
        }
        if(!(solver?solver->Run(c,slots,slotReference):slotReference()))return false;
        if(!applied)acceptOrigin();
    }
    highWater_=high;
    if(!bound)bindGrid();
    if(activeSource)flowUntil_=f.now+4.f;
    if(f.now>=flowUntil_)flowLive_=false;
    if(f.now<flowUntil_ && f.now>now_) {
        ID3D11UnorderedAccessView* air[4]={flow_[0].Get(),flow_[1].Get(),flow_[2].Get(),flow_[3].Get()};
        c->CSSetUnorderedAccessViews(1,4,air,nullptr);
        ID3D11Buffer* walls=walls_.Get();
        c->CSSetConstantBuffers(3,1,&walls);
        if(needsSolve()) {
            const float step=flowLive_ ? (std::min)(.1f,f.now-flowAt_) : .05f;
            k.flowDt=step;
            k.sources=(std::min)(24u,f.sources.count);
            std::memcpy(k.spots,f.sources.spots,k.sources*sizeof(heatfield::Spot));
            // Never wake an otherwise dormant primary solve. The remote
            // test occupies the unused second volume. The player test
            // observes a cell of the original unmodified primary field.
            const auto& trial=f.ambient.probe;
            if(f.fields==1 && trial && trial->walls && trial->ready && f.ambient.grid &&
               trial->serial==f.ambient.grid->serial && k.mapScale[0]>0.f &&
               boundary::Mask::Inside(trial->cell[0],trial->cell[1],trial->cell[2]) &&
               (!trial->player || (trial->local.jets.size()==f.ambient.windows[0].jets.size() &&
                !trial->local.jets.empty() && !std::memcmp(trial->walls.get(),&f.walls[0],sizeof(f.walls[0])) &&
                !std::memcmp(trial->local.jets.data(),f.ambient.windows[0].jets.data(),trial->local.jets.size()*sizeof(windflow::Jet))))) {
                observed.target=trial;
                observed.control=!trial->player && trial->serial==probeSerial_ && controlNext_;
                for(unsigned i=0;!trial->player && i<k.sources;++i) {
                    const auto& spot=f.sources.spots[i];
                    const auto* center=trial->target.center;
                    const float x=spot.p[0]-center[0],y=spot.p[1]-center[1],z=spot.p[2]-center[2];
                    if(x*x+y*y+z*z<(spot.radius+32.f)*(spot.radius+32.f))observed.clean=false;
                }
            }
            const bool secondary=observed.target && !trial->player;
            const auto simulated=secondary ? 2u : fields;
            const windflow::Ventilation noWindows{};
            const auto& windowSet=[&](unsigned eye) -> const windflow::Ventilation& {
                if(eye && secondary)return observed.control ? noWindows : trial->local;
                return f.ambient.windows[eye];
            };
            for(unsigned eye=0;eye<simulated;++eye)for(int i=0;i<3;++i) {
                const bool isolated=eye && secondary;
                auto& origin=eye ? k.second[i] : k.origin[i];
                origin=isolated ? trial->walls->base[i] :
                    f.fields ? f.walls[eye].base[i] : std::floor(f.eye[i])-(i==1 ? 6.f : 16.f);
                // Matched control and live trials always start with zero
                // local residual. Only the actual opening list differs.
                (eye ? k.shift2[i] : k.offset[i])=!isolated && flowLive_ && eye<domains_ ?
                    origin-flowOrigin_[eye][i] : 100.f;
            }
            // Upload with the existing mask, only on a solver tick. The
            // field origins can be kilometres apart in split screen.
            BoundaryConstants environment{};
            // This frame can be in flight while the game loads the next
            // geography. Use the datum of its own wind snapshot.
            const float datum=f.ambient.grid && std::isfinite(f.ambient.grid->datum) ? f.ambient.grid->datum : 0.f;
            UINT used=0;
            for(unsigned eye=0;eye<simulated;++eye) {
                environment.grids[eye]=eye && secondary ? *trial->walls : f.walls[eye];
                const auto start=used;
                const float bottom=eye ? k.second[1] : k.origin[1];
                for(unsigned y=0;y<boundary::kHeight;++y)
                    environment.layers[eye][y]=atmo::LayerAt(bottom+float(y)-f.ambient.moved[1]+datum);
                try {
                    auto* count=observed.target ? (eye ? &observed.unique : &observed.primary) : nullptr;
                    if(!BinWindows(bins_[eye],windowSet(eye),eye ? k.second : k.origin,count))return fail();
                } catch(...) {return fail();}
                for(unsigned tile=0;tile<128;++tile) {
                    const auto n=bins_[eye][tile].size;
                    if(n>UINT_MAX/sizeof(windflow::Jet)-used)return fail();
                    environment.ranges[eye][tile][0]=used;
                    used+=static_cast<UINT>(n);
                    environment.ranges[eye][tile][1]=used;
                }
                if(observed.target && (eye || trial->player))observed.references=used-start;
            }
            std::vector<windflow::Jet> packed;
            if(used && solver && !solver->Status().blocked) {
                try {packed.resize(used);}
                catch(...) {solver->Block("window inputs");}
            }
            const auto pack=[&](windflow::Jet* dest) noexcept {
                for(unsigned eye=0;eye<simulated;++eye) {
                    const auto* src=windowSet(eye).jets.data();
                    for(const auto& bin:bins_[eye])for(const auto& run:bin.runs) {
                        std::memcpy(dest,src+run.first,run.count*sizeof(*dest));
                        dest+=run.count;
                    }
                }
            };
            if(!packed.empty())pack(packed.data());
            k.domains=simulated;
            if(observed.target && trial->player && !controlCell_) {
                D3D11_BUFFER_DESC d{};d.ByteWidth=16;d.Usage=D3D11_USAGE_DEFAULT;
                if(FAILED(device_->CreateBuffer(&d,nullptr,&controlCell_)))observed.target.reset();
            }
            compute12::Plan field{compute12::Stage::Air};
            field.sim=&k;field.walls=&environment;field.grids=grids;field.secondary=secondary;
            field.controlled=observed.target && trial->player;
            if(field.controlled)field.control=controlCell_.Get();
            if(observed.target)field.probeByte=ProbeCell(*trial).left;
            field.jets=packed.data();field.jetCount=used;
            for(unsigned i=0;i<4;++i)field.air[i]=flowBuffers_[i].Get();
            // The solver and the following particle pass use the same
            // immutable grid snapshots. Only join if both exact shader
            // configurations have passed their independent proofs.
            SimConstants next{};
            compute12::Plan advance{compute12::Stage::Advance};
            if(solver && highWater_>0) {
                next=k;next.domains=fields;next.flowDt=.05f;
                appendAdvance(field,advance,next);
            }
            // The 11-side walls remain current even if a later particle
            // dispatch needs the reference path in this very same step.
            if(solver && !Upload(c,walls_.Get(),environment))return fail();
            const auto airReference=[&]() noexcept {
                if(used>openingCapacity_) {
                    const UINT capacity=used+(std::min)(used/2,UINT_MAX/UINT(sizeof(windflow::Jet))-used);
                    D3D11_BUFFER_DESC d{};
                    d.StructureByteStride=sizeof(windflow::Jet);d.ByteWidth=capacity*d.StructureByteStride;
                    d.Usage=D3D11_USAGE_DYNAMIC;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                    d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                    ComPtr<ID3D11Buffer> fresh;
                    ComPtr<ID3D11ShaderResourceView> view;
                    D3D11_SHADER_RESOURCE_VIEW_DESC v{};
                    v.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;v.Buffer.NumElements=capacity;
                    if(FAILED(device_->CreateBuffer(&d,nullptr,&fresh)) ||
                       FAILED(device_->CreateShaderResourceView(fresh.Get(),&v,&view)))return fail();
                    openings_=std::move(fresh);openingsSrv_=std::move(view);openingCapacity_=capacity;
                }
                if(used) {
                    D3D11_MAPPED_SUBRESOURCE m{};
                    if(FAILED(c->Map(openings_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m)))return fail();
                    if(packed.empty())pack(static_cast<windflow::Jet*>(m.pData));
                    else std::memcpy(m.pData,packed.data(),packed.size()*sizeof(windflow::Jet));
                    c->Unmap(openings_.Get(),0);
                }
                ID3D11ShaderResourceView* windowView=used ? openingsSrv_.Get() : nullptr;
                c->CSSetShaderResources(0,1,&windowView);
                if(!Upload(c,simCb_.Get(),k))return fail();
                auto run=[&](ID3D11ComputeShader* cs){c->CSSetShader(cs,nullptr,0);c->Dispatch(4,4,8*simulated); crew::coverage::Count(crew::coverage::Channel::weather,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);};
                if(observed.target && trial->player) {
                    // Same real camera, mask, heat spots, time and incoming
                    // Air. CsAdvect only writes Transport. Run it once with
                    // empty window ranges, then overwrite the whole scratch
                    // volume in the normal dispatch before touching pressure,
                    // Air, particles or audio. Read only this 16-byte cell.
                    auto blank=environment;
                    std::memset(blank.ranges,0,sizeof(blank.ranges));
                    if(Upload(c,walls_.Get(),blank)) {
                        run(advect_.Get());
                        ID3D11UnorderedAccessView* none=nullptr;
                        c->CSSetUnorderedAccessViews(2,1,&none,nullptr);
                        const auto cell=ProbeCell(*trial);
                        crew::coverage::Host11(crew::coverage::HostStage::compute,c).CopySubresourceRegion(controlCell_.Get(),0,0,0,0,flowBuffers_[1].Get(),0,&cell);
                        c->CSSetUnorderedAccessViews(2,1,air+1,nullptr);
                    } else observed.target.reset();
                }
                if((!solver || field.controlled) && !Upload(c,walls_.Get(),environment))return fail();
                run(advect_.Get());run(diverge_.Get());
                for(int i=0;i<10;++i) {
                    run(jacobi_.Get());
                    std::swap(air[2],air[3]);
                    c->CSSetUnorderedAccessViews(3,2,air+2,nullptr);
                }
                run(project_.Get());
                return true;
            };
            if(!(solver?solver->Run(c,field,airReference):airReference()))return false;
            if(previous_)previous_->boundary=environment;
            if(native_)native_->Remember(environment);
            if(secondary){probeSerial_=observed.target->serial;controlNext_=!observed.control;}
            steppedAir=true;flowLive_=true;flowAt_=f.now;
            domains_=fields;
            std::memcpy(flowOrigin_[0],k.origin,sizeof(k.origin));
            std::memcpy(flowOrigin_[1],k.second,sizeof(k.second));
        }
        k.domains=domains_;
        std::memcpy(k.origin,flowOrigin_[0],sizeof(k.origin));
        std::memcpy(k.second,flowOrigin_[1],sizeof(k.second));
        k.flowDt=.05f;
    }
    if(f.now>now_ && highWater_>0 && !advancedWithProducer) {
        k.records=0;
        k.count=static_cast<std::uint32_t>(highWater_);
        compute12::Plan step{compute12::Stage::Advance};
        step.sim=&k;step.grids=grids;step.particles=particles_.Get();step.disturbers=f.disturbers;
        const auto integrateReference=[&]() noexcept {
            if(k.disturbers>0) {
                D3D11_MAPPED_SUBRESOURCE m{};
                if(FAILED(c->Map(disturbers_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m)))return fail();
                std::memcpy(m.pData,f.disturbers,sizeof(Disturber)*k.disturbers);
                c->Unmap(disturbers_.Get(),0);
            }
            if(!Upload(c,simCb_.Get(),k))return fail();
            ID3D11ShaderResourceView* srvs[3]={nullptr,descsSrv_.Get(),disturbersSrv_.Get()};
            c->CSSetShaderResources(0,3,srvs);
            c->CSSetShader(simulate_.Get(),nullptr,0);
            c->Dispatch(Groups(highWater_,kSimGroup),1,1);
            crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
            return true;
        };
        if(!(solver?solver->Run(c,step,integrateReference):integrateReference()))return fail();
    }
    const bool advanced=f.now>now_;
    now_=(std::max)(now_,f.now);
    sky_=f.sky;
    Unbind(c);
    // Publish only a successful, complete pass. A second view can
    // reuse it without stepping the volume or uploading a second copy.
    if(k.mapScale[0]>0.f) {
        // A single foliage draw still owns one volume. Retain the existing
        // local texture for a shared view and the background in split view.
        const bool shared=k.fineScale[0][0]>0.f && !f.ambient.detail[1];
        if(shared) {
            k.mapScale[0]=k.fineScale[0][0];k.mapScale[1]=k.fineScale[0][1];
        }
        const auto index=shared?1u:0u;
        const auto& field=fields_[index];
        const auto& current=shared?f.ambient.detail[0]:f.ambient.grid;
        const auto& volume=field.volumes[field.active];
        // A new object spuriously reusing the serial is not the texture
        // we uploaded. Keep the regular view, withhold its CPU peer.
        auto uploaded=field.uploaded.lock();
        if(gridEpoch!=windtexture::Epoch() || !uploaded || !uploaded->Valid() ||
           uploaded.get()!=grids.values[index] || uploaded.get()!=current.get() ||
           uploaded.owner_before(current) || current.owner_before(uploaded) ||
           uploaded->serial!=field.serial || field.serial!=fields_[0].serial ||
           uploaded->nx!=volume.nx || uploaded->nz!=volume.nz)uploaded.reset();
        windtexture::Publish(publishedGrid_,gridEpoch,c,field.View(),gridSampler_.Get(),
                             shared ? k.fineCorner[0] : k.mapCorner,k.mapScale,fields_[0].serial,now_,uploaded);
    } else if(advanced)publishedGrid_.reset();
    ReadWind(c,steppedAir,observed);
    return true;
}

bool ComputeSim::Prepare(ID3D11DeviceContext* c,const float view[16],const float proj[16],bool lookNegZ,float budget) noexcept {
    if(!Owns(c) || highWater_<=0 || !view || !proj)return false;
    int n=1024;
    while(n<highWater_)n<<=1;
    sortN_=n;
    ViewConstants v{};
    v.travel=sky_;
    std::memcpy(v.view,view,sizeof(v.view));
    v.projScale=std::fabs(proj[0]*proj[5]);v.lookNegZ=lookNegZ ? 1u : 0u;v.budget=budget;v.n=static_cast<std::uint32_t>(n);
    v.frames=static_cast<std::uint32_t>(kFlipFrames);v.live=static_cast<std::uint32_t>(highWater_);v.now=now_;
    compute12::Plan draw{compute12::Stage::View};
    draw.view=&v;draw.sorted=out_.Get();draw.arguments=args_.Get();draw.keys=keysBuf_.Get();
    draw.cover=cover_.Get();draw.hist=hist_.Get();draw.misc=misc_.Get();
    const auto viewReference=[&]() noexcept {
        if(!Upload(c,viewCb_.Get(),v))return false;
        const UINT zero[4]{};
        c->ClearUnorderedAccessViewUint(histUav_.Get(),zero);
        ID3D11UnorderedAccessView* uavs[8]={particlesUav_.Get(),instUav_.Get(),coverUav_.Get(),keysUav_.Get(),outUav_.Get(),
                                            histUav_.Get(),miscUav_.Get(),argsUav_.Get()};
        c->CSSetUnorderedAccessViews(0,8,uavs,nullptr);
        ID3D11ShaderResourceView* srvs[3]={nullptr,descsSrv_.Get(),nullptr};
        c->CSSetShaderResources(0,3,srvs);
        ID3D11Buffer* cbs[3]={simCb_.Get(),viewCb_.Get(),sortCb_.Get()};
        c->CSSetConstantBuffers(0,3,cbs);
        c->CSSetShader(cull_.Get(),nullptr,0);c->Dispatch(Groups(n,256),1,1); crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
        c->CSSetShader(cap_.Get(),nullptr,0);c->Dispatch(1,1,1); crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
        c->CSSetShader(sortLocal_.Get(),nullptr,0);c->Dispatch(Groups(n,1024),1,1); crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
        for(int k=2048;k<=n;k<<=1) {
            for(int j=k>>1;j>=1024;j>>=1) {
                SortConstants s{static_cast<std::uint32_t>(k),static_cast<std::uint32_t>(j),{0,0}};
                if(!Upload(c,sortCb_.Get(),s)){Unbind(c);return false;}
                c->CSSetShader(sortGlobal_.Get(),nullptr,0);c->Dispatch(Groups(n/2,256),1,1); crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
            }
            SortConstants s{static_cast<std::uint32_t>(k),512u,{0,0}};
            if(!Upload(c,sortCb_.Get(),s)){Unbind(c);return false;}
            c->CSSetShader(sortMerge_.Get(),nullptr,0);c->Dispatch(Groups(n,1024),1,1); crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
        }
        c->CSSetShader(gather_.Get(),nullptr,0);c->Dispatch(Groups(n,256),1,1); crew::coverage::Count(crew::coverage::Channel::particles,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra11);
        Unbind(c);
        return true;
    };
    auto* const solver=Compute12(c,false);
    if(!solver)return viewReference();
    const bool ok=solver->Run(c,draw,viewReference);
    Unbind(c);
    return ok;
}

bool ComputeSim::ReadBuffer(ID3D11DeviceContext* c,ID3D11Buffer* b,unsigned bytes,std::vector<unsigned char>& out) noexcept {
    if(!Owns(c) || !b || !bytes)return false;
    try {
        D3D11_BUFFER_DESC d{};d.ByteWidth=bytes;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        if(FAILED(device_->CreateBuffer(&d,nullptr,&staging)))return false;
        D3D11_BOX box{0,0,0,bytes,1,1};
        crew::coverage::Host11(crew::coverage::HostStage::compute,c).CopySubresourceRegion(staging.Get(),0,0,0,0,b,0,&box);
        out.resize(bytes); // no allocation can throw between Map and Unmap
        D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))return false;
        std::memcpy(out.data(),m.pData,bytes);
        c->Unmap(staging.Get(),0);
        return true;
    } catch(...) { return false; }
}

bool ComputeSim::ReadParticles(ID3D11DeviceContext* c,std::vector<GpuParticle>& out) noexcept {
    if(!ready_)return false;
    std::vector<unsigned char> raw;
    if(!ReadBuffer(c,particles_.Get(),static_cast<unsigned>(sizeof(GpuParticle))*kGpuParticles,raw))return false;
    try { out.resize(kGpuParticles); } catch(...) { return false; }
    std::memcpy(out.data(),raw.data(),raw.size());
    return true;
}

bool ComputeSim::ReadDrawn(ID3D11DeviceContext* c,std::vector<Instance>& out) noexcept {
    if(!ready_)return false;
    std::vector<unsigned char> args,raw;
    if(!ReadBuffer(c,args_.Get(),16,args))return false;
    std::uint32_t count=0;std::memcpy(&count,args.data()+4,4);
    if(count>static_cast<std::uint32_t>(kGpuParticles))return false;
    try { out.resize(count); } catch(...) { return false; }
    if(count==0)return true;
    if(!ReadBuffer(c,out_.Get(),static_cast<unsigned>(sizeof(Instance))*count,raw))return false;
    std::memcpy(out.data(),raw.data(),raw.size());
    return true;
}

}  // namespace crew::gpufx
