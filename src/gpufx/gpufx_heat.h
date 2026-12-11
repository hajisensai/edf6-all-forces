#pragma once
// The heat haze (shimmer over hot gas and hot ground): pure C++, no Windows, no game. The sources come in from any
// thread (GpuFxQueueHeatHaze: an engine's exhaust, plume_heat.cpp; GpuFxQueueJetWash: the jet's impact on a hot
// surface), merged by place into a fixed table, each living while it is reported (kLifeMs past the last report). Each
// frame the live ones nearest the eye, at most kMostHeat, become HeatPrim capsules for the renderer's refraction pass
// (gpufx_gpu.cpp PsHeat: the scene's colour copy read at a noise offset, behind the scene's depth nothing, fading with
// distance). Visual only, this machine's: no network message.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::gpufx::heat {

constexpr int kMostSources=96;      // the merge table
constexpr int kMostHeat=64;         // drawn a frame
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
    // The live sources nearest `eye` (within kReach), the expired ones dropped; how many written (<= most).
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

private:
    Source sources_[kMostSources]{};
};

// A jet's impact on a surface (GpuFxQueueJetWash): the shimmer rises off the footprint along its normal, as high as
// the footprint is wide (1..6 m).
inline float SurfaceLength(float radius) noexcept { return std::clamp(radius,1.0f,6.0f); }

}  // namespace crew::gpufx::heat
