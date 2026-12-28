// Compile the two compute entry points with DXC at build time. The D3D11
// half of the renderer never needs the DXC redistributables.
#define BINDINGS "CBV(b0), SRV(t0), SRV(t1), DescriptorTable(SRV(t2)), UAV(u0), DescriptorTable(UAV(u1)), SRV(t3), DescriptorTable(SRV(t4,numDescriptors=16))"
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
StructuredBuffer<float3> PageVertices:register(t3);
StructuredBuffer<float3> ExtraVertices[16]:register(t4);
// Match the screen, world, bone and static-page instance masks.
static const uint TraceMask=1|2|4|8;
static const uint PageTag=16,ExtraTag=1u<<20;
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
    q.TraceRayInline(World,RAY_FLAG_NONE,TraceMask,ray);
    while(q.Proceed()) {}
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT;
}
float3 Radiance(float3 p,float3 dir,float reach,out float distanceToHit) {
    RayDesc ray={p,.025,dir,reach};
    RayQuery<RAY_FLAG_FORCE_OPAQUE|RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(World,RAY_FLAG_NONE,TraceMask,ray);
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
    } else if(instance>=ExtraTag) {
        const uint tag=instance-ExtraTag;
        uint bank=NonUniformResourceIndex(tag>>19);
        uint index=((tag&0x7ffff)+prim)*3;
        float3 a=ExtraVertices[bank][index],b=ExtraVertices[bank][index+1],c=ExtraVertices[bank][index+2];
        n=mul(cross(b-a,c-a),(float3x3)q.CommittedWorldToObject3x4());
        albedo=float3(.29,.286,.27);
    } else if(instance>=PageTag) {
        uint index=(instance-PageTag+prim)*3;
        float3 a=PageVertices[index],b=PageVertices[index+1],c=PageVertices[index+2];
        n=mul(cross(b-a,c-a),(float3x3)q.CommittedWorldToObject3x4());
        albedo=float3(.29,.286,.27);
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
// One 8x8 group shares a bounded amount of secondary work. The first
// pass remains complete even if no lane requests an additional sample.
// No samples survive a camera turn, a topology change or a mission exit.
groupshared float4 evidence[64];
groupshared uint requests[64];
float2 DiscSample(uint j) {
    // Deterministic antipodal pairs at different radii. The first pair
    // probes between the disk centre and the original perimeter ring.
    float pair=(float)(j>>1);
    float angle=pair*2.39996323;
    float2 direction=float2(cos(angle),sin(angle));
    return direction*((j&1) ? -1 : 1)*sqrt(frac(.125+pair*.381966011));
}
uint2 TileShare(uint lane,float depth,float shade,float nearest,bool sun,bool diffuse,
               inout bool sunEdge,inout bool diffuseEdge) {
    evidence[lane]=float4(depth,sun ? shade : -1,diffuse ? nearest : -1,0);
    GroupMemoryBarrierWithGroupSync();
    uint2 xy=uint2(lane%8,lane/8);
    uint4 adjacent=uint4(lane-(xy.x>0),lane+(xy.x<7),lane-8*(xy.y>0),lane+8*(xy.y<7));
    [unroll] for(int k=0;k<4;++k) {
        float4 other=evidence[adjacent[k]];
        if(abs(depth-other.x)>max(.1,.03*depth))continue;
        // Neighbours only decide where to trace. Never borrow their
        // light, visibility or material across a gap.
        sunEdge|=sun && other.y>=0 && abs(other.y-shade)>.05;
        diffuseEdge|=diffuse && other.z>=0 && abs(other.z-nearest)>4.8;
    }
    // Independent pools keep a distant shadow from changing the
    // number of indirect-light samples. Sixty-four votes fit per byte.
    // One radiance hit may itself need a visibility query, so a tile
    // performs at most 64 + 2*64 extra traversals.
    requests[lane]=(sunEdge ? 1u : 0u)+(diffuseEdge ? 256u : 0u);
    GroupMemoryBarrierWithGroupSync();
    if(lane<8) {
        uint row=0;
        [unroll] for(uint j=0;j<8;++j)row+=requests[lane*8+j];
        requests[lane*8]=row;
    }
    GroupMemoryBarrierWithGroupSync();
    uint total=0;
    [unroll] for(uint i=0;i<8;++i)total+=requests[i*8];
    uint directVotes=total&255u,bounceVotes=total>>8;
    return uint2(64u/max(1u,directVotes),64u/max(1u,bounceVotes));
}
[RootSignature(BINDINGS)]
[numthreads(8,8,1)]
void Trace(uint3 id:SV_DispatchThreadID,uint lane:SV_GroupIndex) {
    bool inRange=id.x<Width && id.y<Height;
    int2 at=int2(min(id.xy,uint2(Width-1,Height-1)));
    float3 p=Reconstruct(at);
    float depth=abs(p.z);
    if(inRange)Result[at]=0;
    bool receiver=inRange && depth>.03 && depth<2400;
    float3 n=receiver ? cross(Delta(p,at,int2(1,0)),Delta(p,at,int2(0,1))) : float3(0,0,1);
    receiver=receiver && dot(n,n)>=1e-18;
    n=receiver ? normalize(n) : float3(0,0,1);
    if(dot(p,n)>0)n=-n;
    float3 eye=receiver ? normalize(p) : float3(0,0,-1);
    float3 origin=p+n*clamp(depth*.002,.045,.85);
    float horizon=saturate(1-depth/2400);
    float cosine=saturate(dot(n,Sun.xyz));
    float shade=0;
    bool sun=receiver && cosine>.015 && Sun.w>.01;
    float3 tangent=0,bitangent=0;
    uint solarCount=depth<160 ? 5u : 4u;
    if(sun) {
        tangent=normalize(cross(Sun.xyz,abs(Sun.z)<.9 ? float3(0,0,1) : float3(0,1,0)));
        bitangent=cross(Sun.xyz,tangent);
        // Finite sun disk, deterministic stratified samples.
        [unroll] for(int s=0;s<4;++s) {
            float2 disc=float2(s&1 ? 1:-1,s&2 ? 1:-1)*.0065;
            shade+=Blocked(origin,normalize(Sun.xyz+disc.x*tangent+disc.y*bitangent),650) ? .25 : 0;
        }
        // The corners can unanimously miss a thin rail (or unanimously
        // cover a narrow opening). Probe the centre on nearby receivers.
        // Keep the old four/eight directions on ordinary penumbrae.
        bool unanimous=shade==0 || shade==1;
        float centre=shade;
        if(unanimous && depth<160)
            centre=Blocked(origin,Sun.xyz,650) ? 1 : 0;
        if(!unanimous || centre!=shade) {
            float extra=0;
            [unroll] for(int j=0;j<4;++j) {
                float3 axis=(j&1) ? tangent : bitangent;
                float radius=unanimous ? .004595 : .00919;
                extra+=Blocked(origin,normalize(Sun.xyz+((j&2) ? radius : -radius)*axis),650) ? .25 : 0;
            }
            shade=unanimous ? (4*(shade+extra)+centre)/9 : .5*(shade+extra);
            solarCount=unanimous ? 9u : 8u;
        }
    }
    float3 basis=normalize(cross(n,abs(n.z)<.9 ? float3(0,0,1) : float3(0,1,0)));
    float3 other=cross(n,basis);
    float3 tint=0;
    float shadow=0;
    float nearest=48,farthest=0,secondMoment=0;
    uint count=2;
    if(receiver && depth<550) {
        // Two stable hemisphere directions. Hit radiance is the opaque world,
        // never our previous result; no recursive feedback or moving noise.
        [unroll] for(int s=0;s<2;++s) {
            float3 dir=normalize(n+.92*(s ? basis : -basis)+.52*(s ? -other : other));
            float hit;
            float3 flux=Radiance(origin,dir,48,hit);
            nearest=min(nearest,hit);farthest=max(farthest,hit);
            float weight=saturate(1-hit/48);
            shadow+=.052*weight;secondMoment+=weight*weight;
            tint+=flux*weight;
        }
        // Resolve close occluders across the perpendicular pair, keeping
        // the total energy independent of the number of rays.
        if(depth<160) {
            [unroll] for(int j=0;j<2;++j) {
                float3 dir=normalize(n+.52*(j ? basis : -basis)+.92*(j ? other : -other));
                float hit;
                float3 flux=Radiance(origin,dir,48,hit);
                nearest=min(nearest,hit);farthest=max(farthest,hit);
                float weight=saturate(1-hit/48);
                shadow+=.052*weight;secondMoment+=weight*weight;
                tint+=flux*weight;
            }
            // The four directions above lie on one ring. Look through
            // the centre as well, then fill the angular gaps only where
            // the hit distances reveal an edge or isolated geometry.
            float normalHit;
            float3 normalLight=Radiance(origin,n,48,normalHit);
            float normalWeight=saturate(1-normalHit/48);
            shadow+=.052*normalWeight;secondMoment+=normalWeight*normalWeight;
            tint+=normalLight*normalWeight;
            nearest=min(nearest,normalHit);farthest=max(farthest,normalHit);
            count=5;
            if(max(farthest,normalHit)-min(nearest,normalHit)>4.8) {
                [unroll] for(int k=0;k<4;++k) {
                    float3 radial=(k&1) ? other : basis;
                    float3 side=(k&1) ? -basis : other;
                    float3 arc=1.018234*radial+.282843*side;
                    float3 dir=normalize(n+((k&2) ? arc : -arc));
                    float hit;
                    float3 flux=Radiance(origin,dir,48,hit);
                    float weight=saturate(1-hit/48);
                    shadow+=.052*weight;secondMoment+=weight*weight;
                    tint+=flux*weight;
                }
                count+=4;
            }
        }
    }
    bool close=receiver && depth<160;
    bool sunEdge=close && sun && shade>0 && shade<1;
    bool diffuseEdge=close && farthest-nearest>4.8;
    uint2 share=TileShare(lane,depth,shade,nearest,close && sun,close,sunEdge,diffuseEdge);
    if(!receiver)return; // every lane has reached the final barrier
    if(sunEdge) {
        float sum=shade*solarCount;
        [loop] for(uint j=0;j<share.x;++j) {
            float2 d=DiscSample(j)*.00919;
            sum+=Blocked(origin,normalize(Sun.xyz+d.x*tangent+d.y*bitangent),650) ? 1 : 0;
            ++solarCount;
            float mean=sum/solarCount;
            if(j>=3 && mean*(1-mean)<=.01*solarCount)break;
        }
        shade=sum/solarCount;
    }
    shade*=saturate(Sun.w)*smoothstep(0,.35,cosine)*.28;
    if(depth<550) {
        if(diffuseEdge) {
            [loop] for(uint k=0;k<share.y;++k) {
                float2 d=DiscSample(k);
                float3 dir=normalize(n*sqrt(max(0,1-dot(d,d)))+d.x*basis+d.y*other);
                float hit;
                float3 flux=Radiance(origin,dir,48,hit);
                float weight=saturate(1-hit/48);
                shadow+=.052*weight;secondMoment+=weight*weight;
                tint+=flux*weight;
                ++count;
                float mean=shadow/(.052*count);
                if(k>=3 && secondMoment/count-mean*mean<=.01*count)break;
            }
        }
        if(close) {
            shadow*=2.f/count;
            tint*=2.f/count;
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
