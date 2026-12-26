#pragma once
// Only the triangle's top edge bends. The native vertex shader has already
// resolved the root, slope, per-plant rotation and atlas. Its pixel stage
// still clips individual blades, writes the G-buffer and shades the plant.
namespace crew::gpufx::foliage {
inline constexpr char kGrassGeometry[]=R"grass(
cbuffer PlantSystem : register(b12) { float4 System[12]; }
cbuffer PlantWind : register(b13) {
    float4 Weather;
    float4 Drift;
    float4 Focus[2];
    float4 Cells[1024];
    float4 Sites[512];
    float4 MapCorner;
    float4 MapScale;
}
Texture3D<float4> WindVolume:register(t7);
SamplerState WindFilter:register(s7);
struct Vertex {
    float4 clip:SV_POSITION;
    float3 view:VIEW_POSITION;
#ifdef CANOPY_PASS
    float4 color:COLOR;
    float2 tex:TEX;
    float3 normal:NORM;
#else
#ifdef FORWARD_PASS
    float3 fog:FOG_FADE;
#endif
    float3 normal:NORMAL;
    float2 tex:TEX;
    float alpha:ALPHA;
    float4 color:COLOR;
    nointerpolation uint textureId:TEXID;
#endif
};
float3 World(float3 p) {
    return float3(dot(System[4],float4(p,1)),dot(System[5],float4(p,1)),dot(System[6],float4(p,1)));
}
// Same trilinear volume and altitude transform as CsSimulate. Sample
// the plant itself, even when both players are high above it.
float2 Outside(float3 p) {
    float2 result=Weather.xy;
    [branch] if(MapScale.x>0) {
        float2 uv=saturate((p.xz-MapCorner.xz)*MapScale.xy);
        float floorY=WindVolume.SampleLevel(WindFilter,float3(uv,.5*MapScale.z),0).x;
        float level=min(MapScale.w,log2(max(1.0,(p.y-MapCorner.y-floorY+4.0)/6.0)));
        float4 flow=WindVolume.SampleLevel(WindFilter,float3(uv,(level+1.5)*MapScale.z),0);
        if(all(abs(flow)<1.e6))result=flow.xz*(293.0/(293.0+clamp(flow.w,-30.0,120.0)));
    }
    return result;
}
float4 Disturbed(float3 p,inout float2 air) {
#ifdef CANOPY_PASS
    const float lift=6;
#else
    const float lift=0;
#endif
    float3 delta0=p-(Focus[0].xyz+float3(16,lift,16));
    float3 delta1=p-(Focus[1].xyz+float3(16,lift,16));
    uint window=(Focus[1].w>.5 && (Focus[0].w<.5 || dot(delta1,delta1)<dot(delta0,delta0))) ? 1u : 0u;
    float4 anchor=Focus[window];
    float2 at=(p.xz-anchor.xz)*.5;
    float2 inner=min(at,15-at);
#ifdef CANOPY_PASS
    float vertical=1-smoothstep(2,10,abs(p.y-anchor.y-lift));
#else
    float vertical=1-smoothstep(2,5,abs(p.y-anchor.y));
#endif
    float weight=saturate(anchor.w)*saturate(min(inner.x,inner.y)*.57)*vertical;
    if(weight<=0)return 0;
    uint2 a=uint2(floor(clamp(at,0,14)));
    uint ix=window*256u+a.y*16u+a.x;
    float2 t=frac(at);
    if(anchor.w>1.5) {
        float4 site=lerp(lerp(Sites[ix],Sites[ix+1],t.x),
                         lerp(Sites[ix+16],Sites[ix+17],t.x),t.y);
#ifdef CANOPY_PASS
        air=lerp(air,site.zw,weight);
#else
        air=lerp(air,site.xy,weight);
#endif
    }
#ifdef CANOPY_PASS
    ix+=512u;
#endif
    return lerp(lerp(Cells[ix],Cells[ix+1],t.x),
                lerp(Cells[ix+16],Cells[ix+17],t.x),t.y)*weight;
}
[maxvertexcount(3)]
void Main(triangle Vertex input[3],inout TriangleStream<Vertex> strip) {
    // Both halves of a quad have the same diagonal. Use its midpoint
    // to keep the disturbance continuous across the shared edge.
    uint a=0,b=1;
    if(input[0].tex.x==input[1].tex.x || input[0].tex.y==input[1].tex.y) {
        b=2;
        if(input[0].tex.x==input[2].tex.x || input[0].tex.y==input[2].tex.y)a=1;
    }
    float3 u=World(input[a].view),v=World(input[b].view);
    float3 at=(u+v)*.5;
    float top=u.y>v.y ? input[a].tex.y : input[b].tex.y;
#ifdef CANOPY_PASS
    // LeafRenderer owns the leafy quads. The underlying trunk mesh and
    // collision are elsewhere, and the far billboard stays pinned too.
    float height=min(2.2,abs(u.y-v.y));
#else
    float height=min(2.5,abs(u.y-v.y));
#endif
    float2 air=Outside(at);
    float4 local=Disturbed(at,air);
    // Gusts travel across the field along the live weather direction.
    float2 p=at.xz-Drift.xy;
    float ripple=.78+.22*sin(dot(p,float2(.27,.41)))+.1*sin(dot(p,float2(1.13,-1.52)));
    float2 bend=air*(.035*ripple*(1-local.w))+local.xy;
#ifdef CANOPY_PASS
    bend*=.42;
    local.z*=.21;
#endif
    float speed2=dot(bend,bend);
    bend*=rsqrt(max(1.0,speed2/.81));
    float compress=max(local.z,1.0-sqrt(saturate(1.0-dot(bend,bend))));
    float3 travel=height*float3(bend.x,-compress,bend.y);
    float3 shift=float3(dot(System[0].xyz,travel),dot(System[1].xyz,travel),dot(System[2].xyz,travel));
    float4 drift=float4(dot(System[8].xyz,shift),dot(System[9].xyz,shift),dot(System[10].xyz,shift),dot(System[11].xyz,shift));
    [unroll]for(uint i=0;i<3;++i) {
        Vertex dst=input[i];
        if(input[i].tex.y==top && height>.01) {
            dst.view+=shift;
            dst.clip+=drift;
        }
        strip.Append(dst);
    }
}
)grass";
} // namespace crew::gpufx::foliage
