#pragma once

namespace crew::ao12 {
// The original CPU program supplies all camera and AO parameters. Its
// two directional kernels use an angular ramp with a binary32 rounding
// step on each side of (1 + cosine) - (1 + dot). Some D3D12 drivers
// cancel both additions in the legacy DXBC. Keep the operations separate
// without changing the precision of the projection or the normal.
inline constexpr char axisSource[]=R"AO(
Texture2D<float> LinearDepth : register(t0);
Texture2D<float2> Horizontal : register(t2);
RWTexture2D<float2> Output : register(u0);
cbuffer Projection : register(b0) {float4 screen,viewPlane;};
cbuffer Parameters : register(b1) {
    float4 occlusion;
    float2 radiusScale;
    int count,spacing;
    float4 fade;
};
groupshared float3 linePoints[128];

float3 Unproject(int2 pixel,float z) {
    float2 uv=float2(pixel)*screen.zw;
    return float3(mad(viewPlane.xy,uv,viewPlane.zw)*z,z);
}
bool Inside(int2 pixel) {
    return all(pixel>=0) && all(float2(pixel)<screen.xy);
}
float AngularWeight(float3 direction,float3 normal) {
    float shifted=1.f+dot(direction,normal);
    // A normalized dot yields [0,2] after the shift. The threshold
    // is at most 2, so even a finite overshoot beyond 3 already maps
    // to zero inside saturate. Preserve non-finite operands verbatim.
    if(isfinite(shifted))shifted=min(shifted,3.f);
    return 1.f-min(1.f,4.f*saturate((1.f+occlusion.w)-shifted));
}
float Accumulate(int lane,int direction,float3 center,float3 normal,float radius,float r2) {
    float total=0.f;
    [loop] for(int i=0;i<count;++i) {
        float3 delta=linePoints[lane+direction*(i*spacing+1)]-center;
        float sq=dot(delta,delta);
        if(sq<=r2) {
            float w=mad(radius,radius,-sq);
            float energy=max(0.f,w*(w*w));
            float intensity=max((dot(delta,normal)-occlusion.x)/(sq+1.e-6f),0.f);
            float weight=AngularWeight(delta/sqrt(sq),normal);
            total=mad(weight*(energy*intensity),1.f-sq/r2,total);
        }
    }
    return total;
}
#if HORIZONTAL
[numthreads(128,1,1)]
#else
[numthreads(1,128,1)]
#endif
void main(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    int border=count*spacing;
    int width=128-2*border;
    int local=int(lane)-border;
    int axis=group[HORIZONTAL?0:1]*width+local;
    int2 pixel=HORIZONTAL?int2(axis,group.y):int2(group.x,axis);
    float z=Inside(pixel)?LinearDepth[pixel]:100000.f;
    float3 center=Unproject(pixel,z);
    linePoints[lane]=center;
    GroupMemoryBarrierWithGroupSync();
    uint w,h;
    LinearDepth.GetDimensions(w,h);
    if(uint(local)>=uint(width) || uint(axis)>=(HORIZONTAL?w:h))return;

    // Resolve a depth discontinuity by switching just that derivative
    // to the other side. Vertical and horizontal passes preserve the
    // original winding and the physical half-size boundary.
    float3 adjacent=linePoints[lane+1];
    bool back=abs(adjacent.z-z)>.5f;
    if(back)adjacent=linePoints[lane-1];
    int2 perpendicular=HORIZONTAL?int2(0,1):int2(1,0);
    int2 other=pixel+perpendicular;
    float depth=100000.f;
    if(Inside(other)) {
        depth=LinearDepth[other];
        if(abs(depth-z)>.5f && Inside(pixel-perpendicular)) {
            other=pixel-perpendicular;
            depth=LinearDepth[other];
            back=!back;
        }
    }
    float3 a=adjacent-center,b=Unproject(other,depth)-center;
    float3 normal=HORIZONTAL?cross(a,b):cross(b,a);
    normal*=rsqrt(dot(normal,normal));
    if(back)normal=-normal;
    float ao=1.f;
    if(!(fade.y+fade.z<z)) {
        float radius=mad(radiusScale.x,min(z/radiusScale.y,1.f),occlusion.z);
        float r2=radius*radius;
        float forward=Accumulate(int(lane),1,center,normal,radius,r2);
        float reverse=Accumulate(int(lane),-1,center,normal,radius,r2);
        float amount=(forward+reverse)*occlusion.y;
        float factor=5.f/(((r2*r2)*r2)*float(uint(2*count)));
        ao=max(mad(-factor,amount,1.f),0.f);
    }
#if !HORIZONTAL
    float value=saturate(mad(Horizontal[pixel].x+ao,.5f,saturate((z-fade.y)/fade.z)))*fade.x;
    float squared=value*value;
    ao=(squared*squared)*value;
#endif
    Output[pixel]=float2(ao,z);
}
)AO";
} // namespace crew::ao12
