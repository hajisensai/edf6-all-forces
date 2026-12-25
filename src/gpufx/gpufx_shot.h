// The sample guns' shot (docs/plans/feature-gun-punch.md; src/gun_punch.h's effective calibre, ShotEvent::calibre > 0): the
// muzzle's fire in the tokusatsu manner and the blast's bend of the air. Pure: tests/gpufx_shot_test.cpp runs it.
//   - the fire, a few layers of the one Pool: a white-hot core for 3 frames, an orange-red ball that rolls, tongues along
//     the bore, sparks that fly and fall; a tank gun also a little black smoke and a dust ring where the ground is near;
//     a short pale smoke (3-5 s) at the rate PushShotLocked lets the long-lived layers renew (ShotEvent::repeat).
//   - the bend (Table): each shot a ring that runs out from the muzzle in about 0.15 s and is gone, and a puff of hot air
//     left at the muzzle, one per place, that a burst warms up to a ceiling and that cools by itself. Both have an age of
//     their own: the heat haze (gpufx_heat.h: an engine's exhaust, reported each frame) is another primitive, unchanged.
// Every size, count, life and bend is a power of the calibre: no table by kind, nothing fixed. A flame never outlives
// kFlameOfCycle of the gun's own firing interval, so an autocannon flickers shot by shot instead of glowing.
#pragma once
#include "gpufx_heat.h"
#include "gpufx_layers.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::gpufx::shot {

constexpr float kReference=35.0f;      // mm: the calibre the numbers below are given at
constexpr float kFlameOfCycle=0.6f;    // the flame's life, at most, of the time between two shots
constexpr float kAimedSize=0.55f;      // the shooter's own sight: the flame's size, the bend and the light's strength
inline float Ratio(float calibre) noexcept { return std::clamp(calibre,5.0f,400.0f)/kReference; }

// ---- the fire ----
inline float Scale(float calibre) noexcept { return 0.42f*std::pow(Ratio(calibre),0.80f); }   // m: 35 mm 0.42, 115 mm 1.09
// s: 35 mm 0.07, 115 mm 0.47; `cycle` the firing interval (0: not known)
inline float FlameLife(float calibre,float cycle) noexcept {
    const float life=(std::min)(0.07f*std::pow(Ratio(calibre),1.6f),0.6f);
    return cycle>0.0f && std::isfinite(cycle) ? (std::min)(life,kFlameOfCycle*cycle) : life;
}
inline float SparkLife(float calibre) noexcept { return 0.28f*std::pow(Ratio(calibre),0.9f); }   // s: 0.28, 0.82
inline float DustReach(float calibre) noexcept { return std::clamp(0.06f*calibre,1.0f,9.0f); }     // m above the ground
inline float LightRadius(float calibre) noexcept { return std::clamp(4.0f+0.155f*calibre,5.0f,28.0f); }
inline float LightLife(float calibre,float cycle) noexcept {
    const float life=0.055f*std::pow(Ratio(calibre),0.6f);
    return cycle>0.0f && std::isfinite(cycle) ? (std::min)(life,kFlameOfCycle*cycle) : (std::min)(life,0.2f);
}

struct Descs {
    int core=-1,ball=-1,tongue=-1,spark=-1,smoke=-1,black=-1;
    int coreDim=-1,ballDim=-1,tongueDim=-1;   // the shooter's own sight up: the same, darker
    bool Ready() const noexcept { return core>=0 && ball>=0 && tongue>=0 && spark>=0 && smoke>=0 && black>=0 && coreDim>=0 && ballDim>=0 && tongueDim>=0; }
};

// The flame's and the sparks' lives are 1 s here: Spawn's lifeScale sets each shot's.
template<class P>
Descs Register(P& pool) noexcept {
    using namespace layers_detail;
    Descs d_{};
    auto both=[&pool](Desc d,int& bright,int& dim) noexcept {
        bright=pool.Register(d);
        for(float& c:d.color0)c*=0.35f;
        for(float& c:d.color1)c*=0.35f;
        dim=pool.Register(d);
    };
    {   // the white-hot core: three frames
        Desc d{};d.lifeMin=d.lifeMax=0.05f;d.sizeMin=0.9f;d.sizeMax=1.1f;
        d.size=Keys({{0.0f,1.0f},{1.0f,0.7f}});d.alpha=Keys({{0.0f,1.0f},{0.6f,0.8f},{1.0f,0.0f}});
        Rgb(d.color0,22.0f,19.0f,14.0f);Rgb(d.color1,14.0f,8.0f,3.0f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.0f;d.buoyancy=0.0f;d.windFollow=0.0f;d.spin=0.0f;d.emissive=1.0f;d.soft=0.15f;d.stir=0.0f;
        both(d,d_.core,d_.coreDim);
    }
    {   // the ball: orange to deep red, turning over as it swells
        Desc d{};d.lifeMin=0.75f;d.lifeMax=1.0f;d.sizeMin=0.8f;d.sizeMax=1.15f;
        d.size=Keys({{0.0f,0.5f},{0.25f,1.0f},{1.0f,1.35f}});d.alpha=Keys({{0.0f,1.0f},{0.45f,0.75f},{1.0f,0.0f}});
        Rgb(d.color0,6.0f,2.3f,0.5f);Rgb(d.color1,1.5f,0.45f,0.1f);d.colorMix=Keys({{0.0f,0.0f},{0.7f,1.0f}});
        d.drag=0.95f;d.buoyancy=2.0f;d.windFollow=0.0f;d.spin=5.0f;d.emissive=1.0f;d.soft=0.4f;d.stir=0.2f;
        both(d,d_.ball,d_.ballDim);
    }
    {   // the tongues along the bore: yellow, thinning to nothing
        Desc d{};d.lifeMin=0.6f;d.lifeMax=0.9f;d.sizeMin=0.85f;d.sizeMax=1.1f;
        d.size=Keys({{0.0f,0.8f},{0.3f,1.0f},{1.0f,0.75f}});d.alpha=Keys({{0.0f,1.0f},{0.5f,0.8f},{1.0f,0.0f}});
        Rgb(d.color0,9.0f,4.4f,1.1f);Rgb(d.color1,2.6f,0.75f,0.12f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.8f;d.buoyancy=0.5f;d.windFollow=0.0f;d.spin=2.0f;d.emissive=1.0f;d.soft=0.2f;d.stir=0.0f;
        both(d,d_.tongue,d_.tongueDim);
    }
    {   // the sparks: small, bright, falling
        Desc d{};d.lifeMin=0.6f;d.lifeMax=1.0f;d.sizeMin=0.045f;d.sizeMax=0.075f;
        d.size=Keys({{0.0f,1.0f},{1.0f,0.5f}});d.alpha=Keys({{0.0f,1.0f},{0.6f,0.9f},{1.0f,0.0f}});
        Rgb(d.color0,16.0f,8.0f,2.2f);Rgb(d.color1,6.0f,1.3f,0.1f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.35f;d.buoyancy=-9.8f;d.windFollow=0.0f;d.spin=0.0f;d.emissive=1.0f;d.soft=0.05f;d.stir=0.0f;
        d_.spark=pool.Register(d);
    }
    {   // the pale smoke: thin, 3-5 s (the stock layers' muzzleSmoke is 8-20 s: 「tank smoke is a little excessive」)
        Desc d{};d.lifeMin=3.0f;d.lifeMax=5.0f;d.sizeMin=0.8f;d.sizeMax=1.1f;
        d.size=Keys({{0.0f,0.6f},{0.15f,1.5f},{1.0f,2.6f}});d.alpha=Keys({{0.0f,0.0f},{0.04f,0.42f},{0.4f,0.25f},{1.0f,0.0f}});
        Rgb(d.color0,0.5f,0.48f,0.45f);Rgb(d.color1,0.66f,0.66f,0.65f);d.colorMix=Keys({{0.0f,0.0f},{0.6f,1.0f}});
        d.drag=0.9f;d.buoyancy=0.5f;d.windFollow=1.0f;d.spin=0.5f;d.soft=1.2f;
        d_.smoke=pool.Register(d);
    }
    {   // the black smoke a big charge leaves in its fire
        Desc d{};d.lifeMin=1.1f;d.lifeMax=1.9f;d.sizeMin=0.65f;d.sizeMax=0.95f;
        d.size=Keys({{0.0f,0.5f},{0.2f,1.2f},{1.0f,2.2f}});d.alpha=Keys({{0.0f,0.0f},{0.08f,0.7f},{0.5f,0.4f},{1.0f,0.0f}});
        Rgb(d.color0,0.055f,0.05f,0.046f);Rgb(d.color1,0.24f,0.23f,0.22f);d.colorMix=Keys({{0.0f,0.0f},{1.0f,1.0f}});
        d.drag=0.9f;d.buoyancy=1.4f;d.windFollow=0.8f;d.spin=0.9f;d.soft=1.0f;
        d_.black=pool.Register(d);
    }
    return d_;
}

struct Counts { int core=0,ball=0,tongue=0,spark=0,smoke=0,black=0,dust=0; int Total() const noexcept { return core+ball+tongue+spark+smoke+black+dust; } };
inline Counts Count(const ShotEvent& e,float lod) noexcept {
    Counts c{};
    if(!(e.calibre>0.0f) || !std::isfinite(e.calibre) || !(lod>0.0f) || !std::isfinite(lod))return c;
    lod=(std::min)(lod,1.0f);
    const float r=Ratio(e.calibre);
    auto n=[](float v){return static_cast<int>(v+0.5f);};
    c.core=lod>0.5f ? 2 : 1;
    c.ball=(std::max)(1,n(3.0f*std::pow(r,0.92f)*lod));
    c.tongue=(std::max)(1,n(2.6f*std::pow(r,0.70f)*lod));
    c.spark=lod<0.4f ? 0 : n(6.0f*std::pow(r,1.1f)*lod*(e.repeat ? 0.6f : 1.0f));
    if(e.repeat)return c;
    // The smoke in front of the shooter's own sight hides more than its flame does.
    c.smoke=(std::max)(1,n(1.3f*std::pow(r,1.2f)*lod*(e.aimed ? 0.5f : 1.0f)));
    c.black=e.aimed ? 0 : n(std::clamp((e.calibre-55.0f)/20.0f,0.0f,8.0f)*lod);
    const float gap=e.pos[1]-e.ground,reach=DustReach(e.calibre);
    if(gap>=0.0f && gap<reach)   // (a NaN ground: none)
        c.dust=n(std::clamp((e.calibre-40.0f)*0.2f,0.0f,24.0f)*std::clamp(2.0f*(1.0f-gap/reach),0.0f,1.0f)*lod);
    return c;
}

// The shot's layers into the pool; the particles spawned. `l`: the shared layers (the ground dust).
template<class P>
int Spawn(P& pool,const Descs& d,const LayerDescs& l,Rng& rng,const ShotEvent& e,float lod) noexcept {
    const Counts c=Count(e,lod);
    if(!c.Total())return 0;
    const float full=Scale(e.calibre),s=full*(e.aimed ? kAimedSize : 1.0f);
    const float g=LodGrow(lod),life=FlameLife(e.calibre,e.cycle);
    float a[3],b[3];layers_detail::Across(e.dir,a,b);
    int made=0;
    // `along` / `side` m from the muzzle down the bore and across it at the angle `t`, the same for the velocity.
    auto put=[&](int desc,float along,float side,float t,float forward,float out,float size,float lifeScale) noexcept {
        const float ca=std::cos(t),sa=std::sin(t);
        float at[3],v[3];
        for(int k=0;k<3;++k) {
            const float across=a[k]*ca+b[k]*sa;
            at[k]=e.pos[k]+e.dir[k]*along+across*side;v[k]=e.dir[k]*forward+across*out;
        }
        made+=pool.Spawn(desc,at,v,rng,g*size,lifeScale)>=0;
    };
    constexpr float kTurn=6.2831853f;
    for(int i=0;i<c.core;++i)put(e.aimed ? d.coreDim : d.core,i*0.7f*s,0.0f,0.0f,0.0f,0.0f,(1.0f-0.35f*i)*s,1.0f);
    for(int i=0;i<c.ball;++i) {
        const float u=(static_cast<float>(i)+0.5f)/static_cast<float>(c.ball),t=kTurn*(rng.Unit()+0.381966f*i);
        put(e.aimed ? d.ballDim : d.ball,(0.5f+1.8f*u)*s,0.4f*s*rng.Unit(),t,rng.Range(3.0f,8.0f)*s,rng.Range(1.0f,4.0f)*s,(1.05f-0.35f*u)*s,life);
    }
    for(int i=0;i<c.tongue;++i) {
        const float u=(static_cast<float>(i)+1.0f)/static_cast<float>(c.tongue);
        put(e.aimed ? d.tongueDim : d.tongue,(1.2f+3.0f*u)*s,0.0f,0.0f,(6.0f+4.0f*u)*s,0.0f,(0.95f-0.55f*u)*s,life);   // one tapering tongue: each overlaps the next all its life
    }
    // The sparks' speeds and sizes grow slower than the flame's: a spark is a spark.
    const float throwing=std::pow(Ratio(e.calibre),0.35f);
    for(int i=0;i<c.spark;++i)
        put(d.spark,0.6f*s,0.0f,kTurn*rng.Unit(),rng.Range(14.0f,34.0f)*throwing,rng.Range(2.0f,11.0f)*throwing,
            0.6f*throwing*(e.aimed ? kAimedSize : 1.0f),SparkLife(e.calibre));
    for(int i=0;i<c.smoke;++i) {
        const float f=c.smoke>1 ? static_cast<float>(i)/static_cast<float>(c.smoke-1) : 0.5f;
        put(d.smoke,0.8f*full,0.0f,kTurn*rng.Unit(),(16.0f-11.0f*f)*full,rng.Range(0.5f,2.5f)*full,1.2f*full,1.0f);
    }
    for(int i=0;i<c.black;++i)
        put(d.black,(1.0f+0.5f*i)*full,0.3f*full*rng.Unit(),kTurn*rng.Unit(),rng.Range(4.0f,10.0f)*full,rng.Range(0.5f,2.0f)*full,1.1f*full,1.0f);
    for(int i=0;i<c.dust;++i) {
        const float t=kTurn*(static_cast<float>(i)+rng.Unit())/static_cast<float>(c.dust),speed=rng.Range(9.0f,15.0f)*full;
        const float v[3]{std::cos(t)*speed,rng.Range(0.4f,1.4f),std::sin(t)*speed};
        const float at[3]{e.pos[0]+e.dir[0]*2.0f*full,e.ground+0.5f*full,e.pos[2]+e.dir[2]*2.0f*full};
        made+=pool.Spawn(l.groundDust,at,v,rng,g*1.1f*full,0.6f)>=0;
    }
    return made;
}

// ---- the bend ----
constexpr int kMostRings=32,kMostPuffs=16;
constexpr int kMostPrims=kMostRings+kMostPuffs;   // Build's most
constexpr int kMostSeen=16;                      // drawn a view (the nearest its camera sees)
constexpr float kHeatMost=3.0f;                  // the puff's ceiling, in shots
constexpr float kPuffBend=0.25f;                 // the puff's bend a shot's heat, of the ring's
constexpr float kFarPerMetre=1600.0f;            // past bend x this the bend is under ~0.6 px at 1080p: not drawn

// m, at the muzzle's distance: how far the ring moves what is behind it. Calibrated on the WARP device
// (tests/gpufx_compute_test.cpp section 5b; docs/re/gpufx-re.md): 1080p, 60 degrees tall, 25 m.
inline float Bend(float calibre) noexcept { return 0.19f*std::pow(Ratio(calibre),0.74f); }
inline float RingRadius(float calibre) noexcept { return 1.7f*std::pow(Ratio(calibre),0.85f); }       // m, at its end: 1.7, 4.7
inline float RingSeconds(float calibre) noexcept { return 0.15f*std::pow(Ratio(calibre),0.12f); }     // 0.15, 0.17
inline float PuffSeconds(float calibre) noexcept { return 0.45f*std::pow(Ratio(calibre),0.5f); }      // to 1/e: 0.45, 0.82

// What the renderer draws (gpufx_gpu.cpp ShockPrim): a: centre, the ring's radius now; b: the ring's half width and bend
// (m; 0: no ring), the hot puff's radius and bend (m; 0: no puff).
struct Prim { float a[4];float b[4]; };
inline float Reach(const Prim& p) noexcept { return (std::max)(p.b[1]>0.0f ? p.a[3]+p.b[0] : 0.0f,p.b[3]>0.0f ? p.b[2] : 0.0f); }
// gpufx_heat.h Visible for the primitive's sphere (its capsules reach 1.5 radii).
inline bool Visible(const Prim& p,const float view[16],const float proj[16]) noexcept {
    const float r=Reach(p);
    return r>0.0f && heat::Visible(heat::Prim{{p.a[0],p.a[1],p.a[2],r/1.5f},{p.a[0],p.a[1],p.a[2],1.0f}},view,proj);
}

struct Ring { float at[3];float dir[3];float calibre,strength;std::uint64_t ms;bool live; };
struct Puff { float at[3];float calibre,heat;std::uint64_t ms;bool live; };   // `heat` at `ms`

class Table {
public:
    void Clear() noexcept { for(Ring& r:rings_)r.live=false;for(Puff& p:puffs_)p.live=false; }
    void MoveOrigin(const float* off) noexcept {
        for(Ring& r:rings_)if(r.live)for(int k=0;k<3;++k)r.at[k]+=off[k];
        for(Puff& p:puffs_)if(p.live)for(int k=0;k<3;++k)p.at[k]+=off[k];
    }
    // A shot: its own ring, its heat into the puff at the muzzle (`strength` < 1: the shooter's own sight). The dir unit.
    bool Fire(const float at[3],const float dir[3],float calibre,float strength,std::uint64_t ms) noexcept {
        if(!(calibre>0.0f) || !std::isfinite(calibre) || !(strength>0.0f) || !std::isfinite(strength))return false;
        for(int k=0;k<3;++k)if(!std::isfinite(at[k]) || !std::isfinite(dir[k]))return false;
        Ring* ring=&rings_[0];
        for(Ring& r:rings_) {
            if(!r.live){ring=&r;break;}
            if(r.ms<ring->ms)ring=&r;
        }
        *ring=Ring{{at[0],at[1],at[2]},{dir[0],dir[1],dir[2]},calibre,strength,ms,true};
        Puff* puff=nullptr;
        for(Puff& p:puffs_) {
            if(!p.live)continue;
            const float x=p.at[0]-at[0],y=p.at[1]-at[1],z=p.at[2]-at[2],r=0.6f*RingRadius((std::max)(p.calibre,calibre));
            if(x*x+y*y+z*z<r*r){puff=&p;break;}
        }
        float heat=0.0f;
        if(puff) {
            heat=Heat(*puff,ms);calibre=(std::max)(calibre,puff->calibre);
        } else {
            puff=&puffs_[0];
            for(Puff& p:puffs_) {
                if(!p.live){puff=&p;break;}
                if(Heat(p,ms)<Heat(*puff,ms))puff=&p;
            }
        }
        *puff=Puff{{at[0],at[1],at[2]},calibre,(std::min)(heat+strength,kHeatMost),ms,true};
        return true;
    }
    // What is left at `ms`, nearest first (<= most), the finished dropped. For the listener, not culled by a view.
    int Build(const float eye[3],std::uint64_t ms,Prim* out,int most) noexcept {
        struct Near { float d2;Prim p; };
        Near all[kMostPrims];
        int n=0;
        auto keep=[&](const Prim& p) noexcept {
            float d2=0.0f;
            for(int k=0;k<3;++k){const float d=p.a[k]-eye[k];d2+=d*d;}
            const float farthest=(std::max)(p.b[1],p.b[3])*kFarPerMetre;
            if(d2<=farthest*farthest)all[n++]={d2,p};
        };
        for(Ring& r:rings_) {
            if(!r.live)continue;
            const float u=Age(ms,r.ms)/RingSeconds(r.calibre);
            if(!(u<1.0f)){r.live=false;continue;}
            const float whole=RingRadius(r.calibre),out_=1.0f-(1.0f-u)*(1.0f-u);   // fast, then slowing
            Prim p{};
            // The front runs out from a point the gas carries down the bore.
            for(int k=0;k<3;++k)p.a[k]=r.at[k]+r.dir[k]*0.3f*whole*out_;
            p.a[3]=whole*(0.15f+0.85f*out_);
            p.b[0]=whole*(0.25f+0.15f*u);
            p.b[1]=Bend(r.calibre)*r.strength*(1.0f-u*u*(3.0f-2.0f*u));
            keep(p);
        }
        for(Puff& f:puffs_) {
            if(!f.live)continue;
            const float heat=Heat(f,ms);
            if(!(heat>0.04f)){f.live=false;continue;}
            Prim p{};
            for(int k=0;k<3;++k)p.a[k]=f.at[k];
            p.a[1]+=0.8f*(std::min)(Age(ms,f.ms),2.0f);   // it rises once the gun stops
            p.b[2]=RingRadius(f.calibre)*(0.5f+0.1f*heat);
            p.b[3]=Bend(f.calibre)*kPuffBend*heat;
            keep(p);
        }
        const int take=(std::min)(n,(std::max)(most,0));
        std::partial_sort(all,all+take,all+n,[](const Near& x,const Near& y) noexcept { return x.d2<y.d2; });
        for(int i=0;i<take;++i)out[i]=all[i].p;
        return take;
    }
    int Rings() const noexcept { int n=0;for(const Ring& r:rings_)n+=r.live ? 1 : 0;return n; }
    int Puffs() const noexcept { int n=0;for(const Puff& p:puffs_)n+=p.live ? 1 : 0;return n; }

private:
    static float Age(std::uint64_t ms,std::uint64_t from) noexcept { return ms>from ? static_cast<float>(ms-from)*0.001f : 0.0f; }
    static float Heat(const Puff& p,std::uint64_t ms) noexcept { return p.heat*std::exp(-Age(ms,p.ms)/PuffSeconds(p.calibre)); }
    Ring rings_[kMostRings]{};
    Puff puffs_[kMostPuffs]{};
};

}  // namespace crew::gpufx::shot
