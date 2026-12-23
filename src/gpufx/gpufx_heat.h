#pragma once
// The heat haze (shimmer over hot gas and hot ground): pure C++, no Windows, no game. The sources come in from any
// thread (GpuFxQueueHeatHaze: an engine's exhaust, plume_heat.cpp; GpuFxQueueJetWash: the jet's impact on a hot
// surface), merged by place into a fixed table, each living while it is reported (kLifeMs past the last report). Each
// frame the live ones within reach of the eye, nearest first, become HeatPrim capsules; each view of the renderer keeps
// the ones its camera sees (Visible: not behind it, not off its frustum), at most kMostHeat, for its refraction pass
// (gpufx_gpu.cpp PsHeat: the scene's colour copy read at a noise offset, behind the scene's depth nothing, fading with
// distance). Visual only, this machine's: no network message.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::gpufx::heat {

constexpr int kMostSources=96;      // the merge table
constexpr int kMostHeat=64;         // drawn a view (the nearest visible ones of the Build's, kMostSources at most)
constexpr std::uint64_t kLifeMs=250;
constexpr float kReach=600.0f;      // m: past it the shimmer is below a pixel at any strength

// The shimmer's strength of gas or a surface at `tempK`: none below ~450 K, rising through 0.5 at ~1050 K, 1 at
// ~1650 K, up to 1.4 for the hottest exhaust (continuous: no table by kind).
inline float Strength(float tempK) noexcept {
    if(!std::isfinite(tempK))return 0.0f;
    return std::clamp((tempK-450.0f)/1200.0f,0.0f,1.4f);
}

// One source: the capsule from `at` along `axis` (unit) for `length`, `radius` wide.
struct Source { float at[3];float axis[3];float radius;float length;float tempK;std::uint64_t ms;bool live; };

// What the renderer draws (gpufx_gpu.h HeatPrim's layout: two float4).
struct Prim { float a[4];float b[4]; };   // a: start xyz, radius; b: end xyz, strength

class Table {
public:
    void Clear() noexcept { for(Source& s:sources_)s.live=false; }
    // Merged into a live source within half its radius (the same engine reporting each frame); else a free one, else
    // the longest unreported. False: refused (not finite, no size, too cold to shimmer).
    bool Add(const float at[3],const float axis[3],float radius,float length,float tempK,std::uint64_t ms) noexcept {
        if(!(Strength(tempK)>0.0f) || !(radius>0.0f) || !std::isfinite(radius) || !(length>=0.0f) || !std::isfinite(length))return false;
        float n[3]{axis[0],axis[1],axis[2]};
        const float l=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
        if(!(l>1e-4f) || !std::isfinite(l))return false;
        for(float& c:n)c/=l;
        for(int k=0;k<3;++k)if(!std::isfinite(at[k]))return false;
        int slot=-1,oldest=0;
        for(int k=0;k<kMostSources;++k) {
            const Source& s=sources_[k];
            if(s.live) {
                const float x=s.at[0]-at[0],y=s.at[1]-at[1],z=s.at[2]-at[2];
                const float r=0.5f*(std::max)(s.radius,radius);
                if(x*x+y*y+z*z<r*r){slot=k;break;}
            }
            const Source& o=sources_[oldest];
            if(o.live && (!s.live || s.ms<o.ms))oldest=k;
        }
        Source& s=sources_[slot>=0 ? slot : oldest];
        for(int k=0;k<3;++k){s.at[k]=at[k];s.axis[k]=n[k];}
        s.radius=radius;s.length=length;s.tempK=tempK;s.ms=ms;s.live=true;
        return true;
    }
    // The live sources within kReach of `eye`, nearest first, the expired ones dropped; how many written (<= most).
    // Not culled by a view here: this runs on the game thread for the listener, and every view (split screen) has its
    // own camera; the renderer culls each view's (Visible) and draws the nearest kMostHeat of those.
    int Build(const float eye[3],std::uint64_t ms,Prim* out,int most) noexcept {
        struct Near { float d2;int k; };
        Near near_[kMostSources];
        int n=0;
        for(int k=0;k<kMostSources;++k) {
            Source& s=sources_[k];
            if(!s.live)continue;
            if(ms>s.ms+kLifeMs){s.live=false;continue;}
            float d2=0.0f;
            for(int a=0;a<3;++a){const float d=s.at[a]+s.axis[a]*s.length*0.5f-eye[a];d2+=d*d;}
            if(d2>kReach*kReach)continue;
            near_[n++]={d2,k};
        }
        const int take=(std::min)(n,(std::max)(most,0));
        std::partial_sort(near_,near_+take,near_+n,[](const Near& x,const Near& y) noexcept { return x.d2<y.d2; });
        for(int i=0;i<take;++i) {
            const Source& s=sources_[near_[i].k];
            Prim& p=out[i];
            for(int a=0;a<3;++a){p.a[a]=s.at[a];p.b[a]=s.at[a]+s.axis[a]*s.length;}
            p.a[3]=s.radius;p.b[3]=Strength(s.tempK);
        }
        return take;
    }
    int Live() const noexcept { int n=0;for(const Source& s:sources_)n+=s.live ? 1 : 0;return n; }
    // The local origin moved.
    void MoveOrigin(const float* off) noexcept { for(Source& s:sources_)if(s.live)for(int k=0;k<3;++k)s.at[k]+=off[k]; }

private:
    Source sources_[kMostSources]{};
};

// Whether a view can see any of the capsule's shimmer (its reach: 1.5 radii round the segment): the capsule
// against the frustum's side planes and the camera plane (each: both ends of the segment past it by more than the
// reach), under the engine's row-vector view and projection (clip =
// view-space point * proj; either depth direction). False: wholly behind the camera or wholly off a side; a capsule
// round the camera is always seen. Conservative (plane by plane): never drops a capsule that reaches a pixel.
inline bool Visible(const Prim& p,const float view[16],const float proj[16]) noexcept {
    float a[3],b[3];
    for(int k=0;k<3;++k) {
        a[k]=p.a[0]*view[k]+p.a[1]*view[4+k]+p.a[2]*view[8+k]+view[12+k];
        b[k]=p.b[0]*view[k]+p.b[1]*view[4+k]+p.b[2]*view[8+k]+view[12+k];
    }
    const float reach=1.5f*p.a[3];
    float ab[3],ab2=0.0f,dot=0.0f;
    for(int k=0;k<3;++k){ab[k]=b[k]-a[k];ab2+=ab[k]*ab[k];dot-=a[k]*ab[k];}
    const float t=ab2>1e-12f ? std::clamp(dot/ab2,0.0f,1.0f) : 0.0f;
    float near2=0.0f;
    for(int k=0;k<3;++k){const float q=a[k]+ab[k]*t;near2+=q*q;}
    if(!std::isfinite(near2) || !std::isfinite(reach))return false;
    if(near2<reach*reach)return true;   // the camera inside the shimmer: a full screen
    // clip.i = sum_j v_j proj[4j+i] (w = 1); the planes w >= 0 (the camera plane) and -w <= x, y <= w.
    auto column=[proj](int i,float* n) noexcept { for(int j=0;j<4;++j)n[j]=proj[4*j+i]; };
    float x[4],y[4],w[4];
    column(0,x);column(1,y);column(3,w);
    const float planes[5][4]={{w[0],w[1],w[2],w[3]},
                              {w[0]+x[0],w[1]+x[1],w[2]+x[2],w[3]+x[3]},{w[0]-x[0],w[1]-x[1],w[2]-x[2],w[3]-x[3]},
                              {w[0]+y[0],w[1]+y[1],w[2]+y[2],w[3]+y[3]},{w[0]-y[0],w[1]-y[1],w[2]-y[2],w[3]-y[3]}};
    for(const auto& n:planes) {
        const float len=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
        if(!(len>1e-12f))continue;
        // the capsule wholly outside the plane: both ends farther than its reach (exact for a capsule against a plane)
        const float da=(n[0]*a[0]+n[1]*a[1]+n[2]*a[2]+n[3])/len,db=(n[0]*b[0]+n[1]*b[1]+n[2]*b[2]+n[3])/len;
        if(da<-reach && db<-reach)return false;
    }
    return true;
}

// A jet's impact on a surface (GpuFxQueueJetWash): the shimmer rises off the footprint along its normal, as high as
// the footprint is wide (1..6 m).
inline float SurfaceLength(float radius) noexcept { return std::clamp(radius,1.0f,6.0f); }

}  // namespace crew::gpufx::heat
