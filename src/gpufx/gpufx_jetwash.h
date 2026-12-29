// GPU particle effects (src/gpufx): what an engine's jet does to the surface it blows on (GpuFxQueueJetWash, the
// booster / VTOL plume's ground contact). Pure: tests/gpufx_gpusim_test.cpp checks it offline.
//
// The caller reports, as often as it likes, where the jet meets a surface: the point, the surface's normal, the jet's
// flow there, its footprint radius, its strength (0..1+), the surface's skin temperature (K: it builds up the longer
// the jet heats it, 1450-1700 K once it melts) and the surface kind. Reports are merged by place into impacts
// (gpufx.cpp), each emitting at rates that grow continuously with strength, radius and temperature (no table of looks
// per weapon): dust thrown out along the surface, biased downstream, coloured by the surface (water: steam and a ring
// of spray instead), and from ~900 K a glow of the hot spot and sparks.
#pragma once
#include "gpufx_sim.h"
#include "gpufx_decoration.h"
#include "gpufx_water.h"
#include <algorithm>
#include <cmath>

namespace crew::gpufx {

// The surface kinds (the caller's src/plume_material.h numbers them the same).
enum JetSurface : int { kSurfDirt=0,kSurfSand=1,kSurfGrass=2,kSurfRock=3,kSurfConcrete=4,kSurfPaved=5,kSurfMetal=6,kSurfSnow=7,
                        kSurfWater=8,kSurfaces=9 };

struct JetWashEvent {
    float at[3];
    float normal[3];
    float flow[3];      // the jet's velocity at the surface, m/s (its direction and speed)
    float radius=3.0f;  // m, the footprint
    float strength=1.0f;
    float tempK=300.0f; // the surface's skin temperature
    int surface=kSurfDirt;
};

namespace jetwash {
// Per surface: the dust's colour at birth and as it spreads, and how much of it a jet lifts (1 dry earth).
struct Surface { float color0[3],color1[3];float lift; };
inline const Surface& SurfaceOf(int s) noexcept {
    static const Surface k[kSurfaces]={
        {{0.30f,0.24f,0.17f},{0.46f,0.40f,0.32f},1.0f},    // dirt
        {{0.62f,0.53f,0.38f},{0.72f,0.65f,0.52f},1.4f},    // sand
        {{0.28f,0.30f,0.20f},{0.45f,0.44f,0.36f},0.4f},    // grass: bits and a little dust
        {{0.40f,0.39f,0.37f},{0.52f,0.51f,0.49f},0.25f},   // rock
        {{0.55f,0.54f,0.51f},{0.64f,0.63f,0.61f},0.35f},   // concrete
        {{0.26f,0.26f,0.27f},{0.48f,0.48f,0.49f},0.2f},    // paved
        {{0.45f,0.45f,0.47f},{0.55f,0.55f,0.57f},0.05f},   // metal
        {{0.90f,0.92f,0.96f},{0.94f,0.95f,0.98f},1.2f},    // snow / ice
        {{0.85f,0.88f,0.92f},{0.92f,0.94f,0.96f},0.0f}};   // water (spray, not dust)
    return k[s>=0 && s<kSurfaces ? s : 0];
}
inline float Smooth(float a,float b,float x) noexcept {
    const float t=std::clamp((x-a)/(b-a),0.0f,1.0f);
    return t*t*(3.0f-2.0f*t);
}
// What an impact emits a second (each continuous in its inputs).
struct Rates { float dust,steam,spray,glow,sparks; };
inline Rates RatesOf(const JetWashEvent& e,float wetness=0.f) noexcept {
    const float s=std::clamp(e.strength,0.0f,4.0f);
    const float area=std::clamp(e.radius/3.0f,0.2f,6.0f);
    Rates r{};
    const Surface& m=SurfaceOf(e.surface);
    const auto moisture=water::Response(wetness,e.surface==kSurfWater,e.tempK>373.f);
    r.dust=40.f*s*m.lift*std::sqrt(area)*moisture.dust;
    r.spray=50.f*s*std::sqrt(area)*moisture.water;
    if(e.surface==kSurfWater) {
        r.steam=60.0f*s*std::sqrt(area)*std::clamp((e.tempK-373.0f)/600.0f,0.0f,1.0f)+8.0f*s*std::sqrt(area);
    } else if(e.tempK>373.f)
        r.steam=36.f*s*std::sqrt(area)*moisture.mist*water::Unit((e.tempK-373.f)/350.f);
    const float hot=Smooth(900.0f,1700.0f,e.tempK);
    if(e.surface!=kSurfWater) {
        r.glow=8.0f*hot*std::sqrt(area);
        r.sparks=40.0f*hot*s*std::sqrt(area);
    }
    return r;
}
}  // namespace jetwash

struct JetWashDescs {
    int dust[kSurfaces]{-1,-1,-1,-1,-1,-1,-1,-1,-1};
    int steam=-1,spray=-1,glow=-1,spark=-1;
    bool Ready() const noexcept { return dust[0]>=0 && steam>=0 && spray>=0 && glow>=0 && spark>=0; }
};

template<class P>
JetWashDescs RegisterJetWash(P& pool) noexcept {
    JetWashDescs l;
    for(int s=0;s<kSurfaces;++s) {
        if(s==kSurfWater)continue;
        const jetwash::Surface& m=jetwash::SurfaceOf(s);
        Desc d{};d.lifeMin=1.6f;d.lifeMax=3.2f;d.sizeMin=0.6f;d.sizeMax=1.0f;
        d.size=Curve{};d.size.Add(0.0f,0.5f).Add(0.3f,1.4f).Add(1.0f,2.6f);
        d.alpha=Curve{};d.alpha.Add(0.0f,0.0f).Add(0.08f,0.55f).Add(0.5f,0.35f).Add(1.0f,0.0f);
        std::copy(m.color0,m.color0+3,d.color0);std::copy(m.color1,m.color1+3,d.color1);
        d.colorMix=Curve{};d.colorMix.Add(0.0f,0.0f).Add(1.0f,1.0f);
        d.drag=0.75f;d.buoyancy=0.4f;d.windFollow=1.0f;d.spin=0.6f;d.soft=1.5f;
        l.dust[s]=pool.Register(d);
    }
    l.dust[kSurfWater]=l.dust[kSurfDirt];
    {   // steam: white, rising, quickly thinning
        Desc d{};d.lifeMin=1.2f;d.lifeMax=2.4f;d.sizeMin=0.7f;d.sizeMax=1.1f;
        d.size=Curve{};d.size.Add(0.0f,0.6f).Add(1.0f,3.0f);
        d.alpha=Curve{};d.alpha.Add(0.0f,0.0f).Add(0.1f,0.45f).Add(1.0f,0.0f);
        d.color0[0]=d.color0[1]=d.color0[2]=0.9f;d.color1[0]=d.color1[1]=d.color1[2]=0.95f;
        d.drag=0.8f;d.buoyancy=3.0f;d.windFollow=1.0f;d.spin=0.5f;d.soft=1.5f;
        l.steam=pool.Register(d);
    }
    {   // spray: droplets thrown out in a ring, falling back
        Desc d{};d.lifeMin=0.7f;d.lifeMax=1.3f;d.sizeMin=0.25f;d.sizeMax=0.45f;
        d.size=Curve{};d.size.Add(0.0f,0.6f).Add(1.0f,1.6f);
        d.alpha=Curve{};d.alpha.Add(0.0f,0.8f).Add(0.7f,0.5f).Add(1.0f,0.0f);
        d.color0[0]=0.85f;d.color0[1]=0.9f;d.color0[2]=0.95f;std::copy(d.color0,d.color0+3,d.color1);
        d.drag=0.25f;d.buoyancy=-9.8f;d.windFollow=0.2f;d.spin=1.0f;d.soft=0.8f;d.stir=0.3f;
        l.spray=pool.Register(d);
    }
    {   // the hot spot's glow: additive, held on the surface; its rate and size grow with the skin's heat
        Desc d{};d.lifeMin=0.25f;d.lifeMax=0.45f;d.sizeMin=0.8f;d.sizeMax=1.1f;
        d.size=Curve::Constant(1.0f);d.alpha=Curve{};d.alpha.Add(0.0f,0.0f).Add(0.3f,0.6f).Add(1.0f,0.0f);
        d.color0[0]=3.2f;d.color0[1]=1.1f;d.color0[2]=0.25f;d.color1[0]=2.4f;d.color1[1]=0.6f;d.color1[2]=0.1f;
        d.colorMix=Curve{};d.colorMix.Add(0.0f,0.0f).Add(1.0f,1.0f);
        d.drag=1.0f;d.buoyancy=0.0f;d.windFollow=0.0f;d.spin=0.3f;d.emissive=1.0f;d.soft=0.6f;d.stir=0.0f;d.frameRate=12.0f;
        l.glow=pool.Register(d);
    }
    {   // sparks: small hot bits thrown off, falling
        Desc d{};d.lifeMin=0.5f;d.lifeMax=1.1f;d.sizeMin=0.06f;d.sizeMax=0.12f;
        d.alpha=Curve{};d.alpha.Add(0.0f,1.0f).Add(0.7f,0.8f).Add(1.0f,0.0f);
        d.color0[0]=6.0f;d.color0[1]=2.6f;d.color0[2]=0.6f;d.color1[0]=2.5f;d.color1[1]=0.6f;d.color1[2]=0.08f;
        d.colorMix=Curve{};d.colorMix.Add(0.0f,0.0f).Add(1.0f,1.0f);
        d.drag=0.1f;d.buoyancy=-9.8f;d.windFollow=0.0f;d.spin=0.0f;d.emissive=1.0f;d.soft=0.2f;d.stir=0.0f;
        l.spark=pool.Register(d);
    }
    return l;
}

// One impact's emission over dt (the debts carry the fractions between frames): returns the particles made. `lod`
// thins it (the distance, the pool's fill).
struct JetWashDebt {
    float dust=0.0f,steam=0.0f,spray=0.0f,glow=0.0f,sparks=0.0f;
    unsigned sprayOrdinal=0;
};
template<class P>
int SpawnJetWash(P& pool,const JetWashDescs& l,Rng& rng,const JetWashEvent& e,float dt,float lod,JetWashDebt& debt,
                 float wetness=0.f,const decor::Views* views=nullptr) noexcept {
    if(!l.Ready() || !(dt>0.0f))return 0;
    const jetwash::Rates r=jetwash::RatesOf(e,wetness);
    float n[3]{e.normal[0],e.normal[1],e.normal[2]};
    float nl=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
    if(!(nl>1e-4f)){n[0]=0.0f;n[1]=1.0f;n[2]=0.0f;nl=1.0f;}
    for(float& c:n)c/=nl;
    // The surface's basis, and the flow's part along it (the downstream bias).
    float u[3];
    {
        const float h[3]{std::fabs(n[1])<0.9f ? 0.0f : 1.0f,std::fabs(n[1])<0.9f ? 1.0f : 0.0f,0.0f};
        u[0]=h[1]*n[2]-h[2]*n[1];u[1]=h[2]*n[0]-h[0]*n[2];u[2]=h[0]*n[1]-h[1]*n[0];
        const float ul=std::sqrt(u[0]*u[0]+u[1]*u[1]+u[2]*u[2]);
        for(float& c:u)c/=ul;
    }
    const float v[3]{n[1]*u[2]-n[2]*u[1],n[2]*u[0]-n[0]*u[2],n[0]*u[1]-n[1]*u[0]};
    const float fn=e.flow[0]*n[0]+e.flow[1]*n[1]+e.flow[2]*n[2];
    const float ft[3]{e.flow[0]-fn*n[0],e.flow[1]-fn*n[1],e.flow[2]-fn*n[2]};
    const float s=std::clamp(e.strength,0.0f,4.0f);
    const float R=std::clamp(e.radius,0.2f,40.0f);
    const float scale=std::clamp(R/3.0f,0.3f,6.0f);
    int made=0;
    auto emit=[&](float rate,float& d,int desc,float rMin,float rMax,float outSpeed,float upSpeed,float flowShare,float sizeScale) noexcept {
        d+=rate*lod*dt;
        int k=static_cast<int>(d);
        d-=static_cast<float>(k);
        k=(std::min)(k,64);
        if(k<=0)return;
        const bool liquid=desc==l.spray;
        const auto drops=liquid && views ? views->At(e.at,1.1f*R,&decor::Stats::spray) : decor::Filter{};
        for(int i=0;i<k;++i) {
            // Sacrifice only fine droplets. The steam, soil, sparks, hot
            // spot, ripples and all fractional emission debts remain intact.
            if(liquid && drops.Omit(debt.sprayOrdinal++ >> 1)) {
                for(int j=0;j<6;++j)rng.Next(); // angle, radius, speed, 3 velocity draws
                decor::Skip(pool,rng);
                continue;
            }
            const float a=rng.Range(0.0f,6.2831853f);
            const float c=std::cos(a),sn=std::sin(a);
            const float rr=R*rng.Range(rMin,rMax);
            const float sp=outSpeed*rng.Range(0.6f,1.2f);
            float p[3],vel[3];
            for(int q=0;q<3;++q) {
                const float dir=u[q]*c+v[q]*sn;
                p[q]=e.at[q]+dir*rr+n[q]*0.3f;
                vel[q]=dir*sp+n[q]*upSpeed*rng.Range(0.5f,1.3f)+ft[q]*flowShare;
            }
            if(pool.Spawn(desc,p,vel,rng,sizeScale)>=0)++made;
        }
    };
    const int dust=l.dust[e.surface>=0 && e.surface<kSurfaces ? e.surface : 0];
    emit(r.dust,debt.dust,dust,0.4f,1.1f,6.0f+14.0f*s,1.5f+2.0f*s,0.25f,scale);
    emit(r.steam,debt.steam,l.steam,0.0f,0.8f,2.0f+4.0f*s,2.0f+3.0f*s,0.1f,scale);
    emit(r.spray,debt.spray,l.spray,0.6f,1.0f,4.0f+8.0f*s,4.0f+6.0f*s,0.1f,(std::max)(0.5f,0.6f*scale));
    const float hot=jetwash::Smooth(900.0f,1700.0f,e.tempK);
    emit(r.glow,debt.glow,l.glow,0.0f,0.35f,0.0f,0.0f,0.0f,scale*(0.6f+0.6f*hot));
    emit(r.sparks,debt.sparks,l.spark,0.0f,0.6f,5.0f+10.0f*s,3.0f+5.0f*hot,0.15f,1.0f);
    return made;
}

}  // namespace crew::gpufx
