// Compile the two compute entry points with DXC at build time. The D3D11
// half of the renderer never needs the DXC redistributables.
#define BINDINGS "CBV(b0), SRV(t0), SRV(t1), DescriptorTable(SRV(t2)), UAV(u0), DescriptorTable(UAV(u1))"
struct Triangle { float3 a,b,c,albedo; };
cbuffer Camera:register(b0) {
    float4 Lens,Sun,Up,Sky;
    row_major float4x4 View;
    float4 Flash[8];
    uint Additional,Bounces,Width,Height;
};
RaytracingAccelerationStructure World:register(t0);
StructuredBuffer<Triangle> Extra:register(t1);
Texture2D<float4> Surface:register(t2);
RWStructuredBuffer<float3> Vertices:register(u0);
RWTexture2D<float4> Result:register(u1);
static const uint2 Grid=uint2(160,90);
static const uint Visible=160*90*2;

float3 Reconstruct(int2 pixel) {
    pixel=clamp(pixel,0,int2(Width-1,Height-1));
    float2 ndc=(float2(pixel)+.5)/float2(Width,Height)*float2(2,-2)+float2(-1,1);
    return float3((ndc-Up.w*Lens.zw)/Lens.xy,Up.w)*Surface[pixel].w;
}
int2 Corner(uint2 q) {
    return int2(min(q*4,uint2(Width-1,Height-1)));
}

[RootSignature(BINDINGS)]
[numthreads(128,1,1)]
void Mesh(uint tid:SV_DispatchThreadID) {
    if(tid>=Visible+Additional)return;
    float3 a,b,c;
    if(tid<Visible) {
        uint cell=tid/2;
        uint2 q=uint2(cell%Grid.x,cell/Grid.x);
        a=Reconstruct(Corner(q));
        b=Reconstruct(Corner(q+1));
        c=Reconstruct(Corner(q+((tid&1) ? uint2(1,0) : uint2(0,1))));
        float3 d=abs(float3(a.z,b.z,c.z));
        float lo=min(d.x,min(d.y,d.z)),hi=max(d.x,max(d.y,d.z));
        // Do not build a wall from a foreground edge to the sky.
        if(lo<=.01 || hi-lo>max(.4,.095*lo))a=b=c=0;
    } else {
        Triangle tri=Extra[tid-Visible];
        a=tri.a;b=tri.b;c=tri.c;
    }
    Vertices[tid*3]=a;Vertices[tid*3+1]=b;Vertices[tid*3+2]=c;
}

bool Blocked(float3 p,float3 dir,float reach) {
    RayDesc ray={p,.025,dir,reach};
    RayQuery<RAY_FLAG_FORCE_OPAQUE|RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES|RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(World,RAY_FLAG_NONE,255,ray);
    while(q.Proceed()) {}
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT;
}
float3 Radiance(float3 p,float3 dir,float reach,out float distanceToHit) {
    RayDesc ray={p,.025,dir,reach};
    RayQuery<RAY_FLAG_FORCE_OPAQUE|RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(World,RAY_FLAG_NONE,255,ray);
    while(q.Proceed()) {}
    distanceToHit=reach;
    if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT)return Sky.rgb*(.25+.75*saturate(dot(dir,Up.xyz)));
    distanceToHit=q.CommittedRayT();
    uint prim=q.CommittedPrimitiveIndex();
    if(q.CommittedInstanceID()==0) {
        // A hit near the silhouette of a four-pixel cell may belong to
        // a completely different material from its centre. Fetch the
        // actual projected hit. Reject an unrelated foreground or sky
        // depth and interpolate only the three vertices we traced.
        float3 hit=p+dir*distanceToHit;
        float z=max(abs(hit.z),.01);
        float2 ndc=hit.xy*Lens.xy/z+Up.w*Lens.zw;
        int2 pixel=clamp(int2((ndc*float2(.5,-.5)+.5)*float2(Width,Height)),
                         0,int2(Width-1,Height-1));
        float4 surface=Surface[pixel];
        if(surface.w>.01 && abs(surface.w-z)<=max(.05,.008*z))
            return clamp(surface.rgb,0,4);
        uint cell=prim/2;
        uint2 corner=uint2(cell%Grid.x,cell/Grid.x);
        float2 bary=q.CommittedTriangleBarycentrics();
        float3 a=Surface[Corner(corner)].rgb;
        float3 b=Surface[Corner(corner+1)].rgb;
        float3 c=Surface[Corner(corner+((prim&1) ? uint2(1,0) : uint2(0,1)))].rgb;
        return clamp(a+(b-a)*bary.x+(c-a)*bary.y,0,4);
    }
    float3 n,albedo;
    const uint instance=q.CommittedInstanceID();
    if(instance==1) {
        Triangle tri=Extra[prim];
        n=mul(cross(tri.b-tri.a,tri.c-tri.a),(float3x3)View);
        albedo=tri.albedo;
    } else {
        // The unit hull's face-pair ordering lets us apply the inverse
        // transpose even for non-uniformly scaled animated skeletons.
        const uint face=prim>>1;
        float3x4 inverse=q.CommittedWorldToObject3x4();
        n=inverse[face>>1].xyz*((face&1) ? 1 : -1);
        albedo=instance==2 ? float3(.20,.16,.12) : instance==3 ? float3(.14,.17,.18) :
               instance==4 ? float3(.15,.15,.10) : float3(.20,.21,.19);
    }
    n*=rsqrt(max(dot(n,n),1e-10));
    if(dot(dir,n)>0)n=-n;
    float3 hit=p+dir*distanceToHit;
    float3 incoming=Sky.rgb*.55;
    float diffuse=max(0,dot(n,Sun.xyz))*Sun.w;
    if(diffuse>0 && !Blocked(hit+.04*n,Sun.xyz,500))incoming+=diffuse;
    return albedo*incoming;
}
float3 Delta(float3 p,int2 pixel,int2 axis) {
    float3 a=Reconstruct(pixel+axis)-p,b=p-Reconstruct(pixel-axis);
    return abs(a.z)<abs(b.z) ? a : b;
}
[RootSignature(BINDINGS)]
[numthreads(8,8,1)]
void Trace(uint3 id:SV_DispatchThreadID) {
    if(id.x>=Width || id.y>=Height)return;
    int2 at=int2(id.xy);
    float3 p=Reconstruct(at);
    float depth=abs(p.z);
    Result[at]=0;
    if(!(depth>.03 && depth<2400))return;
    float3 n=cross(Delta(p,at,int2(1,0)),Delta(p,at,int2(0,1)));
    if(dot(n,n)<1e-18)return;
    n=normalize(n);
    if(dot(p,n)>0)n=-n;
    float3 eye=normalize(p);
    float3 origin=p+n*clamp(depth*.002,.045,.85);
    float horizon=saturate(1-depth/2400);
    float cosine=saturate(dot(n,Sun.xyz));
    float shade=0;
    if(cosine>.015 && Sun.w>.01) {
        float3 tangent=normalize(cross(Sun.xyz,abs(Sun.z)<.9 ? float3(0,0,1) : float3(0,1,0)));
        float3 bitangent=cross(Sun.xyz,tangent);
        // Finite sun disk, deterministic stratified samples.
        [unroll] for(int s=0;s<4;++s) {
            float2 disc=float2(s&1 ? 1:-1,s&2 ? 1:-1)*.0065;
            shade+=Blocked(origin,normalize(Sun.xyz+disc.x*tangent+disc.y*bitangent),650) ? .25 : 0;
        }
        // Refine penumbrae only. Preserve the four primary directions
        // and add four interleaved samples on the same solar disk.
        if(shade>0 && shade<1) {
            float extra=0;
            [unroll] for(int j=0;j<4;++j) {
                float3 axis=(j&1) ? tangent : bitangent;
                extra+=Blocked(origin,normalize(Sun.xyz+((j&2) ? .00919 : -.00919)*axis),650) ? .25 : 0;
            }
            shade=.5*(shade+extra);
        }
        shade*=saturate(Sun.w)*smoothstep(0,.35,cosine)*.28;
    }
    float3 basis=normalize(cross(n,abs(n.z)<.9 ? float3(0,0,1) : float3(0,1,0)));
    float3 other=cross(n,basis);
    float3 tint=0;
    float shadow=0;
    if(depth<550) {
        // Two stable hemisphere directions. Hit radiance is the opaque world,
        // never our previous result; no recursive feedback or moving noise.
        [unroll] for(int s=0;s<2;++s) {
            float3 dir=normalize(n+.92*(s ? basis : -basis)+.52*(s ? -other : other));
            float hit;
            float3 flux=Radiance(origin,dir,48,hit);
            float weight=saturate(1-hit/48);
            shadow+=.052*weight;
            tint+=flux*weight;
        }
        // Resolve close occluders across the perpendicular pair, keeping
        // the total energy independent of the number of rays.
        if(depth<160) {
            [unroll] for(int j=0;j<2;++j) {
                float3 dir=normalize(n+.52*(j ? basis : -basis)+.92*(j ? other : -other));
                float hit;
                float3 flux=Radiance(origin,dir,48,hit);
                float weight=saturate(1-hit/48);
                shadow+=.052*weight;
                tint+=flux*weight;
            }
            shadow*=.5;
            tint*=.5;
        }
        tint*=.095*sqrt(saturate(Surface[at].rgb));
        // An area emitter at a blast's ground contact. Occlusion includes
        // geometry behind the camera as well as this view's opaque meshes.
        for(uint i=0;i<Bounces;i++) {
            float4 light=Flash[2*i];
            float3 d=light.xyz-origin;
            float len=length(d);
            if(len>.15 && len<light.w && dot(n,d)>0) {
                float3 dir=d/len;
                if(!Blocked(origin,dir,len-.08)) {
                    float f=saturate(1-len/light.w);
                    tint+=Flash[2*i+1].rgb*f*f*dot(n,dir)*.55;
                }
            }
        }
    }
    float wet=Sky.w*smoothstep(.6,.97,dot(n,Up.xyz));
    if(wet>.005 && depth<160 && !Blocked(origin,Up.xyz,80)) {
        float3 spec=reflect(eye,n);
        float facing=saturate(1+dot(eye,n));
        float weight=wet*(.12+.62*facing*facing*facing)*(1-smoothstep(100,160,depth));
        float hit;
        float3 reflected=Radiance(origin,spec,400,hit);
        tint+=reflected*weight;
        shadow+=weight;
    }
    Result[at]=float4(clamp(tint*horizon,0,4),saturate((shade+shadow)*horizon));
}
