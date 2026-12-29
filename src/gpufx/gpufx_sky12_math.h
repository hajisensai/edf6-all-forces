#pragma once

namespace crew::sky12 {
// sky_system, Steam 17055427. The NVIDIA D3D11 compiler rounds the
// aspect ratio before the horizontal ray multiply. It also folds the
// first two colour lanes with one multiplication order and blue with
// the other. Keep these intermediate precision points in the D3D12 PSO.
// This consumes the same three views, sampler and camera upload.
inline constexpr char skyMath[]=R"SKY(
Texture2D<float> Disc:register(t3);
Texture2D<float> Halo:register(t4);
TextureCube<float4> Sky:register(t5);
SamplerState Linear:register(s1);
RWTexture2D<float4> Output:register(u0);
cbuffer SkyData:register(b0) {
    float4 mask,size,sunColour,haloColour,skyColour,position,clipSun,lens;
    float4 right,up,forward,fog;
}
// Identity for every finite float. Keep non-finite values unchanged.
// The min provides a rounding point without global precision changes.
float Rounded(float v) {
    return isfinite(v)?min(v,asfloat(0x7f7fffff)):v;
}
float2 Rounded(float2 v) {return float2(Rounded(v.x),Rounded(v.y));}

[numthreads(16,16,1)]
void main(uint3 id:SV_DispatchThreadID) {
    uint w,h;
    Output.GetDimensions(w,h);
    if(id.x>=w || id.y>=h)return;
    float2 pixel=float2(id.xy);
    float2 uv=pixel/float2(w,h);
    float2 offset=(uv-.5f)*lens.x;
    offset+=offset;
    float aspect=Rounded(float(w)/float(h));
    float3 local=float3(aspect*offset.x,-offset.y,-1.f);
    float3 ray=float3(-dot(local,right.xyz),dot(local,up.xyz),dot(local,forward.xyz));
    float3 direction=ray*rsqrt(dot(ray,ray));
    float4 sky=Sky.SampleLevel(Linear,direction,0);
    float intensity=(1.f-saturate(sky.w*mask.x))*saturate(clipSun.x+.25f);
    float3 light=0;
    if(intensity>0.f) {
        float4 span=rcp(lens.x)*size.zwxy;
        float4 start=mad(-span,.5f,position.xyxy);
        float4 coords=(pixel.xyxy-start)*rcp(span);
        float sun=Disc.SampleLevel(Linear,coords.xy,0)*intensity;
        float halo=Halo.SampleLevel(Linear,coords.zw,0)*intensity;
        float2 glowRG=Rounded(haloColour.rg*(haloColour.a*halo));
        float glowB=Rounded(haloColour.a*(haloColour.b*halo));
        light.rg=mad(sunColour.rg,sunColour.a*sun,glowRG);
        light.b=mad(sunColour.a,sunColour.b*sun,glowB);
    }
    float3 colour=mad(sky.rgb,skyColour.rgb,light);
    Output[id.xy]=float4(mad(fog.w,fog.xyz-colour,colour),1.f);
}
)SKY";
}
