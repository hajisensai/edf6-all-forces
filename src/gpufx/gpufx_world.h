#pragma once
// The world's clouds (the stock's cloud layer is gone): high cloud banks, low valley fog and city haze, and the distant
// aerial perspective, all ours. Pure C++ (no Windows, no game): the map presets, the deterministic cloud field
// (GpuFxCloudCover answers from it, the same on every machine), and the streaming of the cells around the eye into a
// gpufx_gpusim.h SlotPool (the GPU simulation then pushes them about: a jet leaves a hole, the home spring and the
// stir's recovery fill it back). The ground comes from a callback (gpufx.cpp: heli.h MapGroundRay; the test: a
// function), so tests/gpufx_world_test.cpp runs it offline. Only the weather clock travels between machines.
//
// Budget: the clouds kMostClouds puffs (500 m cells out to 4 km), the fog kMostFog (80 m cells out to 800 m), at most
// kMostWorld together of the 65536 slots (gpufx.cpp keeps its effects to kEffectsBudget below the rest). Far cells
// are sparser: past half their reach a cell keeps half its puffs, each 1.4x as wide (the same cover, a quarter of the
// fill's overdraw at that distance being what the fill budget would cut anyway).

#include "gpufx_gpusim.h"
#include "gpufx_sim.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew::gpufx::world {

// One map's look. Heights in metres (world y), densities 0..1 before the ini's scales.
struct Preset {
    const char* map;        // upper case, no extension; a trailing '*' matches the prefix (nullptr: the generic one)
    float cloudBase;        // the cloud layer's bottom
    float cloudThick;       // its depth (a bank's dome rises up to it)
    float cloudCover;       // the fraction of the sky covered (0: no clouds)
    float cloudFeature;     // a bank's size (the noise's period, metres)
    float fog;              // valley fog in the hollows
    float mist;             // the thin haze over all low ground (a city's, a river's)
    float fogDepth;         // how high the fog rises over its ground
    float haze;             // the aerial perspective's extinction at the ground (1/km)
    float hazeHeight;       // its scale height (metres)
    float hazeColor[3];     // the scattered light's tint (times the scene's ambient and sun)
};

// The shipped maps by name (the .mac's, terrain_destruct.cpp MapName's form). Caves and rooms: none at all. A map not
// listed takes kGeneric.
inline constexpr Preset kGeneric{nullptr,420.0f,260.0f,0.32f,1100.0f,0.25f,0.12f,30.0f,0.22f,700.0f,{0.72f,0.80f,0.92f}};
inline constexpr Preset kPresets[]={
    {"IG_CAVE*",0,0,0,1,0,0,0,0,1,{0,0,0}},
    {"NW_UNDERGROUND*",0,0,0,1,0,0,0,0,1,{0,0,0}},
    {"NW_TIKAKYOJU*",0,0,0,1,0,0,0,0,1,{0,0,0}},
    {"IG_EDFROOM*",0,0,0,1,0,0,0,0,1,{0,0,0}},
    {"IG_TEST*",0,0,0,1,0,0,0,0,1,{0,0,0}},
    {"MI_MYFIELD*",0,0,0,1,0,0,0,0,1,{0,0,0}},
    // Steel Tide has a long flat approach. Continuous aerial perspective
    // instead of ground sprites, with broad banks above the flight lanes.
    {"AF_STEELTIDE*",720.0f,345.0f,0.46f,1950.0f,0,0,0,0.12f,1100.0f,{0.69f,0.78f,0.88f}},
    // plains: scattered fair-weather banks, a little ground mist
    {"IG_HEIGEN*",450.0f,280.0f,0.38f,1200.0f,0.30f,0.08f,25.0f,0.20f,700.0f,{0.70f,0.80f,0.94f}},
    // mountains, terraces, villages: low banks on the slopes, thick fog in the valleys
    {"IG_SANGAKU*",320.0f,340.0f,0.45f,900.0f,0.85f,0.10f,45.0f,0.26f,600.0f,{0.72f,0.80f,0.90f}},
    {"IG_MOUNTAINVILLAGE*",300.0f,320.0f,0.45f,900.0f,0.80f,0.12f,40.0f,0.26f,600.0f,{0.72f,0.80f,0.90f}},
    {"IG_TERRACEMOUNTAIN*",320.0f,320.0f,0.42f,900.0f,0.75f,0.10f,40.0f,0.24f,600.0f,{0.72f,0.80f,0.90f}},
    // desert: thin high banks, no fog, a warm dusty haze
    {"IG_DESERT*",700.0f,200.0f,0.15f,1500.0f,0.0f,0.0f,0.0f,0.30f,900.0f,{0.92f,0.82f,0.66f}},
    // ruins and craters: dust in the air
    {"IG_HAIKYO*",420.0f,260.0f,0.30f,1100.0f,0.15f,0.25f,25.0f,0.34f,600.0f,{0.82f,0.78f,0.70f}},
    {"NW_HAIKYO*",420.0f,260.0f,0.30f,1100.0f,0.15f,0.25f,25.0f,0.34f,600.0f,{0.82f,0.78f,0.70f}},
    {"IG_CRATER*",450.0f,260.0f,0.30f,1100.0f,0.35f,0.15f,30.0f,0.28f,650.0f,{0.80f,0.78f,0.74f}},
    // the coast: sea haze
    {"IG_KAIGAN*",380.0f,260.0f,0.35f,1200.0f,0.20f,0.25f,20.0f,0.34f,500.0f,{0.74f,0.82f,0.92f}},
    {"NW_RINKAI*",380.0f,260.0f,0.35f,1200.0f,0.15f,0.30f,20.0f,0.36f,500.0f,{0.76f,0.80f,0.86f}},
    // rivers and paddies: morning fog low on the water
    {"NW_KASENJIKI*",420.0f,260.0f,0.35f,1100.0f,0.70f,0.20f,18.0f,0.26f,600.0f,{0.74f,0.80f,0.90f}},
    {"NW_SUIDEN*",420.0f,260.0f,0.35f,1100.0f,0.65f,0.20f,15.0f,0.26f,600.0f,{0.74f,0.80f,0.90f}},
    // cities: a smog's thin haze, little fog
    {"NW_KOUSOUBLD*",520.0f,280.0f,0.30f,1200.0f,0.10f,0.30f,30.0f,0.34f,700.0f,{0.78f,0.78f,0.80f}},
    {"NW_DANTI*",480.0f,260.0f,0.32f,1100.0f,0.15f,0.25f,25.0f,0.30f,650.0f,{0.76f,0.79f,0.84f}},
    {"NW_EUROPE*",480.0f,260.0f,0.40f,1100.0f,0.20f,0.22f,25.0f,0.30f,650.0f,{0.74f,0.78f,0.86f}},
    {"NW_SOUKOGAI*",480.0f,260.0f,0.30f,1100.0f,0.10f,0.28f,25.0f,0.32f,650.0f,{0.78f,0.78f,0.80f}},
    // winter: low grey banks, fog
    {"NW_HENDEN_WINTER*",260.0f,300.0f,0.60f,1000.0f,0.55f,0.25f,30.0f,0.34f,500.0f,{0.82f,0.85f,0.90f}},
    // night: few banks, a dark haze
    {"NW_SEIYU_NIGHT*",500.0f,240.0f,0.25f,1100.0f,0.20f,0.15f,25.0f,0.18f,700.0f,{0.35f,0.40f,0.55f}},
};

struct WindXZ {float x,z;};
inline WindXZ MeanWind(const Preset& p) noexcept {
    if(p.cloudThick<=0 && p.haze<=0)return {};
    unsigned seed=2166136261u;
    for(const char* c=p.map;c && *c;++c)seed=(seed^static_cast<unsigned char>(*c))*16777619u;
    const float angle=static_cast<float>(seed%6283u)*0.001f;
    const auto named=[&](const char* name){return p.map && std::strcmp(p.map,name)==0;};
    const float mean=named("IG_KAIGAN*") || named("NW_RINKAI*") ? 5.5f :
        named("IG_HEIGEN*") || named("IG_DESERT*") || named("AF_STEELTIDE*") ? 3.5f :
        named("IG_SANGAKU*") || named("IG_TERRACEMOUNTAIN*") ? 2.2f : 1.5f;
    return {mean*std::cos(angle),mean*std::sin(angle)};
}
inline WindXZ Breeze(const Preset& p,double seconds) noexcept {
    const WindXZ v=MeanWind(p);
    const float speed=float(1.+.27*std::sin(seconds*.71)+.11*std::sin(seconds*1.31));
    const float turn=float(.21*std::sin(seconds*.19));
    return {v.x*speed-v.z*turn,v.z*speed+v.x*turn};
}
// Integral of the low-frequency wind over mission time. Higher layers
// run faster and have a smaller gust component. No accumulated local
// frame errors, even for a late join or a reset of the GPU simulation.
inline Advection Drift(const Preset& p,double seconds) noexcept {
    if(!(seconds>0 && seconds<=604800) || !(p.cloudThick>0))return {};
    const auto v=MeanWind(p);
    const double fast=1.6+.0015*p.cloudBase;
    const double along=fast*seconds+.12*(1.-std::cos(seconds*.71))/.71+.04*(1.-std::cos(seconds*1.31))/1.31;
    const double across=.16*(1.-std::cos(seconds*.19))/.19;
    return {float(v.x*along-v.z*across),float(v.z*along+v.x*across)};
}
// The preset of `name` (upper case, no extension; empty: generic).
inline const Preset& PresetFor(const char* name) noexcept {
    if(!name || !*name)return kGeneric;
    for(const Preset& p:kPresets) {
        const char* a=p.map;const char* b=name;
        for(;*a && *a!='*' && *b && *a==*b;++a,++b) {}
        if(*a=='*' || (!*a && !*b))return p;
    }
    return kGeneric;
}

// The ini's scales over a preset (Config gpuFxCloudDensity / gpuFxFogDensity / gpuFxHaze; 0..3).
struct Scales { float cloud=1.0f,fog=1.0f,haze=1.0f; };

// ---- the deterministic field ----
inline std::uint32_t Hash(std::int32_t x,std::int32_t z,std::uint32_t salt) noexcept {
    std::uint32_t h=static_cast<std::uint32_t>(x)*0x8DA6B343u^static_cast<std::uint32_t>(z)*0xD8163841u^salt*0xCB1AB31Fu;
    h^=h>>16;h*=0x7FEB352Du;h^=h>>15;h*=0x846CA68Bu;h^=h>>16;
    return h;
}
inline float HashUnit(std::int32_t x,std::int32_t z,std::uint32_t salt) noexcept {
    return static_cast<float>(Hash(x,z,salt)>>8)*(1.0f/16777216.0f);
}
// Smooth value noise, 0..1, period 1.
inline float ValueNoise(float x,float z,std::uint32_t salt) noexcept {
    const float fx=std::floor(x),fz=std::floor(z);
    const auto ix=static_cast<std::int32_t>(fx),iz=static_cast<std::int32_t>(fz);
    float u=x-fx,v=z-fz;
    u=u*u*(3.0f-2.0f*u);v=v*v*(3.0f-2.0f*v);
    const float a=HashUnit(ix,iz,salt),b=HashUnit(ix+1,iz,salt),c=HashUnit(ix,iz+1,salt),d=HashUnit(ix+1,iz+1,salt);
    return a+(b-a)*u+(c-a)*v+(a-b-c+d)*u*v;
}
inline float Smooth(float e0,float e1,float x) noexcept {
    const float t=std::clamp((x-e0)/(e1-e0),0.0f,1.0f);
    return t*t*(3.0f-2.0f*t);
}
constexpr std::uint32_t kCloudSalt=0xC10D5u;
// How much cloud stands over (x, z), 0..1: two octaves of the noise thresholded at the cover (cover 0: none, 1: all).
inline float CloudAmount(const Preset& p,float cover,float x,float z) noexcept {
    if(!(cover>0.0f) || !(p.cloudThick>0.0f))return 0.0f;
    const float f=1.0f/(std::max)(p.cloudFeature,1.0f);
    const float n=0.68f*ValueNoise(x*f,z*f,kCloudSalt)+0.32f*ValueNoise(x*f*2.7f+17.3f,z*f*2.7f-5.1f,kCloudSalt+1u);
    const float edge=1.0f-(std::min)(cover,1.0f);
    return Smooth(edge-0.08f,edge+0.12f,n);
}
// Whether `pos` is inside a cloud bank: within the layer, under the bank's dome (its top rises with the amount, its
// bottom flat). GpuFxCloudCover's answer (the field, not the drawn puffs: the same everywhere, no GPU read back).
struct SkyFrame {
    float shift[3]{}; // sum of room-origin moves this mission
    Advection travel{};
    float billow=0;
    void MoveOrigin(const float* delta) noexcept {for(int i=0;i<3;++i)shift[i]+=delta[i];}
};
inline bool CloudCover(const Preset& p,const Scales& s,const float pos[3],const SkyFrame& frame={}) noexcept {
    if(!pos || !std::isfinite(pos[0]+pos[1]+pos[2]))return false;
    const float x=pos[0]-frame.shift[0]-frame.travel.x,z=pos[2]-frame.shift[2]-frame.travel.z;
    if(!(std::fabs(x)<1.e9f && std::fabs(z)<1.e9f))return false;
    const float a=CloudAmount(p,p.cloudCover*s.cloud,x,z);
    if(!(a>0.35f))return false;
    const float top=p.cloudBase+p.cloudThick*(0.35f+0.65f*a);
    const float y=pos[1]-frame.shift[1];
    return y>=p.cloudBase && y<=top;
}
enum class Query { visual,support };
struct CloudQuery {
    const Preset* preset=nullptr;
    SkyFrame motion{};
    float visibleScale=0.f;
    bool Cover(const float* pos,Query mode) const noexcept {
        if(!preset)return false;
        // Support planning and NPC flight lifetimes share the mission
        // preset, even if the deciding machine disabled local clouds.
        // Keep the local-origin transform, but omit visual advection.
        Scales s{};
        auto local=motion;
        if(mode==Query::visual)s.cloud=visibleScale;
        else local.travel={};
        return CloudCover(*preset,s,pos,local);
    }
};

// ---- the cells ----
enum class Layer { cloud=0,fog=1 };
struct LayerSpec {
    float cell;        // metres
    float reach;       // the streamed radius around the eye
    int perCell;       // puffs of a full cell (near band)
    int window;        // the table's side (>= 2 * reach / cell + 3: no two cells in reach share an entry)
};
inline constexpr LayerSpec kCloudSpec{500.0f,4000.0f,14,19};
inline constexpr LayerSpec kFogSpec{80.0f,800.0f,7,23};
constexpr int kMostClouds=3000,kMostFog=2500,kMostWorld=kMostClouds+kMostFog;
constexpr int kMostPerCell=14;
static_assert(kCloudSpec.perCell<=kMostPerCell && kFogSpec.perCell<=kMostPerCell,"puffs per cell");
static_assert(static_cast<float>(kCloudSpec.window)>=2.0f*kCloudSpec.reach/kCloudSpec.cell+3.0f,"cloud window");
static_assert(static_cast<float>(kFogSpec.window)>=2.0f*kFogSpec.reach/kFogSpec.cell+3.0f,"fog window");

// One puff a cell makes: where and how wide (the spawn's scale over the desc's size 1).
struct Puff { float pos[3];float size;std::uint32_t seed; };

// The cloud puffs of cell (i, j) in band `band` (0 near, 1 far: half of them, 1.4x wider); returns the count. The same
// cell always makes the same puffs (its hash), so a cell streamed out and back in looks the same.
inline int CloudPuffs(const Preset& p,const Scales& s,std::int32_t i,std::int32_t j,int band,Puff* out) noexcept {
    const float cover=p.cloudCover*s.cloud;
    if(!(cover>0.0f))return 0;
    const float c=kCloudSpec.cell;
    int n=0;
    for(int k=0;k<kCloudSpec.perCell;++k) {
        if(band && (k&1))continue;
        const auto salt=static_cast<std::uint32_t>(k*4);
        const float x=(static_cast<float>(i)+HashUnit(i,j,salt+1u))*c,z=(static_cast<float>(j)+HashUnit(i,j,salt+2u))*c;
        const float a=CloudAmount(p,cover,x,z);
        if(!(a>HashUnit(i,j,salt+3u)*0.8f+0.2f))continue;   // denser where the bank is thick
        Puff& o=out[n++];
        const float h=HashUnit(i,j,salt+4u);
        o.seed=Hash(i,j,salt+97u);  // stable noise phase when distant cells skip odd indices
        // Broad overlapping shelves at condensation level, smaller turrets above them.
        // Keep the height independent of LOD so a band switch cannot lift the base.
        const float radius=100.0f+66.0f*a*HashUnit(i,j,salt+61u);
        o.size=radius*(1.65f-0.95f*h)*(band ? 1.4f : 1.0f);
        o.pos[0]=x;o.pos[2]=z;
        const float depth=p.cloudThick*(0.35f+0.65f*a);
        const float base=(std::min)(radius*0.32f,depth*0.45f);
        o.pos[1]=p.cloudBase+base+(depth-2.0f*base)*h*h*h;
    }
    return n;
}
// How much fog the ground at `centre` makes: valley fog where it lies below its surroundings (`around`: the mean of
// four samples two cells off), the thin mist anywhere low. 0..1.
inline float FogAmount(const Preset& p,const Scales& s,float centre,float around) noexcept {
    const float hollow=around-centre;
    return std::clamp(p.fog*s.fog*Smooth(2.0f,18.0f,hollow)+p.mist*s.fog,0.0f,1.0f);
}
inline int FogPuffs(const Preset& p,std::int32_t i,std::int32_t j,int band,float ground,float amount,Puff* out) noexcept {
    if(!(amount>0.0f) || !(p.fogDepth>0.0f))return 0;
    const float c=kFogSpec.cell;
    int n=0;
    for(int k=0;k<kFogSpec.perCell;++k) {
        if(band && (k&1))continue;
        const auto salt=static_cast<std::uint32_t>(0x100+k*4);
        if(!(amount>HashUnit(i,j,salt)))continue;
        Puff& o=out[n++];
        o.size=(22.0f+18.0f*HashUnit(i,j,salt+1u))*(band ? 1.4f : 1.0f);
        o.seed=Hash(i,j,static_cast<std::uint32_t>(n-1)+0x52u);
        o.pos[0]=(static_cast<float>(i)+HashUnit(i,j,salt+2u))*c;
        o.pos[2]=(static_cast<float>(j)+HashUnit(i,j,salt+3u))*c;
        o.pos[1]=ground+o.size*0.3f+p.fogDepth*0.5f*HashUnit(i,j,salt+5u);
    }
    return n;
}

// ---- the haze's ground ----
// The map's ground level the aerial perspective's height fog sits on (ViewParams::haze z): the ground sampled round
// the eye (Probe: under it, then a 600 m ring in eight directions, one a tick), a low sample pulling the level down
// within a second, a high one up over a minute (a rooftop, a hill under the player do not lift the whole map's fog).
struct GroundLevel {
    float y=0.0f;
    bool set=false;
    int next=0;
    void Reset() noexcept { y=0.0f;set=false;next=0; }
    void Add(float sample,float dt) noexcept {
        if(!std::isfinite(sample))return;
        if(!set){y=sample;set=true;return;}
        const float rate=sample<y ? 5.0f : 1.0f/60.0f;
        y+=(sample-y)*(std::min)(1.0f,(std::max)(dt,0.0f)*rate);
    }
    // The next sample's place.
    void Probe(const float eye[3],float& x,float& z) noexcept {
        const int k=next;
        next=(next+1)%9;
        x=eye[0];z=eye[2];
        if(k==0)return;
        const float a=static_cast<float>(k-1)*0.785398163f;
        x+=600.0f*std::cos(a);z+=600.0f*std::sin(a);
    }
};

// ---- the streaming ----
constexpr float kFadeIn=5.0f,kFadeOut=4.0f;   // seconds: a cell streamed in / out
// The cells within reach of the eye, kept in a window table indexed by (i mod W, j mod W): fixed size, no allocation.
// Each tick: a cell out of reach (10% past it) fades out; the nearest missing ones (at most kSpawnCells a tick, the
// fog's each costing five ground rays) spawn in; a cell whose band changed is replaced (cross-faded).
// Ground(x, z, &y): false with no ground there (that fog cell is empty, kept so it is not asked again).
template<class Pool>
class Streamer {
public:
    static constexpr int kSpawnCells=24;
    struct Descs { int cloud=-1,fog=-1; };

    void Forget() noexcept {
        for(Entry& e:clouds_)e=Entry{};
        for(Entry& e:fog_)e=Entry{};
        clouds_live_=fog_live_=0;
    }
    // Every puff faded out (the map's change; the world switched off).
    void Clear(Pool& slots) noexcept {
        for(Entry& e:clouds_)Drop(slots,e,kFadeOut);
        for(Entry& e:fog_)Drop(slots,e,kFadeOut);
        clouds_live_=fog_live_=0;
    }
    int Clouds() const noexcept { return clouds_live_; }
    int Fog() const noexcept { return fog_live_; }

    template<class Ground>
    void Tick(Pool& slots,const Descs& d,const Preset& p,const Scales& s,const float eye[3],Ground&& ground,
              const SkyFrame& frame={}) noexcept {
        // Density can change while the camera and all cell indices stay
        // still. Replace just that layer, retaining its ordinary fade.
        if(s.cloud!=cloudScale_) {
            for(Entry& e:clouds_)Drop(slots,e,kFadeOut);
            clouds_live_=0;cloudScale_=s.cloud;
        }
        if(s.fog!=fogScale_) {
            for(Entry& e:fog_)Drop(slots,e,kFadeOut);
            fog_live_=0;fogScale_=s.fog;
        }
        const float cloudEye[3]{eye[0]-frame.shift[0]-frame.travel.x,eye[1]-frame.shift[1],eye[2]-frame.shift[2]-frame.travel.z};
        if(s.cloud>0.f || clouds_live_)Stream(slots,d.cloud,Layer::cloud,kCloudSpec,clouds_,clouds_live_,kMostClouds,p,s,cloudEye,ground,frame.shift);
        const float fogEye[3]{eye[0]-frame.shift[0],eye[1]-frame.shift[1],eye[2]-frame.shift[2]};
        if(p.fogDepth>0.f || fog_live_)Stream(slots,d.fog,Layer::fog,kFogSpec,fog_,fog_live_,kMostFog,p,s,fogEye,ground,frame.shift);
    }

private:
    struct Handle { std::int32_t slot=-1;std::uint32_t serial=0; };
    struct Entry {
        bool used=false;
        std::int32_t i=0,j=0;
        int band=0,count=0;
        Handle h[kMostPerCell];
    };
    static constexpr int kCloudCells=kCloudSpec.window*kCloudSpec.window,kFogCells=kFogSpec.window*kFogSpec.window;
    static int Wrap(std::int32_t v,int w) noexcept { const int m=static_cast<int>(v%w);return m<0 ? m+w : m; }

    int Drop(Pool& slots,Entry& e,float seconds) noexcept {
        const int had=e.count;
        for(int k=0;k<e.count;++k)slots.Kill(e.h[k].slot,e.h[k].serial,seconds);
        e=Entry{};
        return had;
    }

    template<class Ground,int N>
    void Stream(Pool& slots,int desc,Layer layer,const LayerSpec& spec,Entry (&table)[N],int& live,int most,const Preset& p,
                const Scales& s,const float eye[3],Ground& ground,const float* shift) noexcept {
        const float keep=spec.reach*1.1f,keep2=keep*keep,reach2=spec.reach*spec.reach;
        // out of reach: gone
        for(Entry& e:table) {
            if(!e.used)continue;
            const float dx=(static_cast<float>(e.i)+0.5f)*spec.cell-eye[0],dz=(static_cast<float>(e.j)+0.5f)*spec.cell-eye[2];
            if(dx*dx+dz*dz>keep2)live-=Drop(slots,e,kFadeOut);
        }
        if(desc<0)return;
        // the missing ones (or the ones whose band changed) nearest first
        struct Want { float d2;std::int32_t i,j;int band; };
        Want want[N];
        int wants=0;
        const auto ci=static_cast<std::int32_t>(std::floor(eye[0]/spec.cell)),cj=static_cast<std::int32_t>(std::floor(eye[2]/spec.cell));
        const int r=(spec.window-3)/2;
        for(std::int32_t j=cj-r;j<=cj+r;++j)
            for(std::int32_t i=ci-r;i<=ci+r;++i) {
                const float dx=(static_cast<float>(i)+0.5f)*spec.cell-eye[0],dz=(static_cast<float>(j)+0.5f)*spec.cell-eye[2];
                const float d2=dx*dx+dz*dz;
                if(d2>reach2)continue;
                const float half=spec.reach*0.5f;
                Entry& e=table[Wrap(j,spec.window)*spec.window+Wrap(i,spec.window)];
                int band=d2>half*half ? 1 : 0;
                if(e.used && e.i==i && e.j==j) {
                    // hysteresis: a band changes 10% past the line
                    const float in=half*0.9f,out=half*1.1f;
                    if(e.band==0 && d2<out*out)band=0;
                    if(e.band==1 && d2>in*in)band=1;
                    if(band==e.band)continue;
                }
                if(wants<N)want[wants++]={d2,i,j,band};
            }
        const int take=(std::min)(wants,kSpawnCells);
        std::partial_sort(want,want+take,want+wants,[](const Want& a,const Want& b){return a.d2<b.d2;});
        for(int w=0;w<take;++w) {
            const Want& q=want[w];
            Entry& e=table[Wrap(q.j,spec.window)*spec.window+Wrap(q.i,spec.window)];
            if(e.used)live-=Drop(slots,e,kFadeOut);
            Puff puffs[kMostPerCell];
            int n=0;
            if(layer==Layer::cloud)n=CloudPuffs(p,s,q.i,q.j,q.band,puffs);
            else {
                const float cx=(static_cast<float>(q.i)+0.5f)*spec.cell+shift[0],cz=(static_cast<float>(q.j)+0.5f)*spec.cell+shift[2],o=spec.cell*2.0f;
                float g=0.0f,a0=0.0f,a1=0.0f,a2=0.0f,a3=0.0f;
                if(ground(cx,cz,g) && ground(cx+o,cz,a0) && ground(cx-o,cz,a1) && ground(cx,cz+o,a2) && ground(cx,cz-o,a3))
                    n=FogPuffs(p,q.i,q.j,q.band,g-shift[1],FogAmount(p,s,g,0.25f*(a0+a1+a2+a3)),puffs);
            }
            e.used=true;e.i=q.i;e.j=q.j;e.band=q.band;e.count=0;
            for(int k=0;k<n && live<most;++k) {
                Rng rng(puffs[k].seed);
                // The GPU keeps both position and home in the same moving
                // frame. Only the local origin is baked into a spawn.
                for(int axis=0;axis<3;++axis)puffs[k].pos[axis]+=shift[axis];
                const float still[3]{0.0f,0.0f,0.0f};
                const int slot=slots.Spawn(desc,puffs[k].pos,still,rng,puffs[k].size);
                if(slot<0)break;
                e.h[e.count++]={slot,slots.SerialAt(slot)};
                ++live;
            }
        }
    }

    Entry clouds_[kCloudCells];
    Entry fog_[kFogCells];
    int clouds_live_=0,fog_live_=0;
    float cloudScale_=0.f,fogScale_=0.f;
};

// The world descs: sizes 1 (the puff's own size passed as the spawn's scale), lives past any mission, fading in,
// pulled home, the stir settling over tens of seconds (a jet's hole fills back).
inline Desc CloudDesc() noexcept {
    Desc d{};
    d.lifeMin=d.lifeMax=1.0e6f;d.sizeMin=d.sizeMax=1.0f;
    d.alpha=Curve::Constant(0.72f);
    d.emissive=-1.0f;  // PsOurs cloud material, preserved through CPU and GPU compaction
    d.color0[0]=d.color0[1]=d.color0[2]=0.92f;d.color1[0]=d.color1[1]=d.color1[2]=0.92f;
    d.drag=0.5f;d.buoyancy=0.0f;d.windFollow=0.25f;d.spin=0.0f;d.soft=40.0f;
    d.stir=1.0f;d.recover=0.04f;d.home=0.02f;d.fadeIn=kFadeIn;
    return d;
}
inline Desc FogDesc() noexcept {
    Desc d{};
    d.lifeMin=d.lifeMax=1.0e6f;d.sizeMin=d.sizeMax=1.0f;
    d.alpha=Curve::Constant(0.16f);
    d.color0[0]=0.85f;d.color0[1]=0.87f;d.color0[2]=0.9f;std::memcpy(d.color1,d.color0,sizeof(d.color1));
    d.drag=0.6f;d.buoyancy=0.0f;d.windFollow=0.3f;d.spin=0.02f;d.soft=12.0f;
    d.stir=1.0f;d.recover=0.08f;d.home=0.05f;d.fadeIn=kFadeIn;
    return d;
}

}  // namespace crew::gpufx::world
