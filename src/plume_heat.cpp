// The exhaust plumes on what they strike (plume_heat.h; docs/notes/plume-heat.md).
//
// Per nozzle every kTraceFrames frames (and at most kTracesPerFrame nozzles a frame): the plume's exit from the throttle
// (plume_logic.h ExitOf), its axis cast up to the jet's reach: the map (terrain and buildings: heli.h MapRay, two more
// rays beside it for the face's normal), the buildings alone (BuildingRay: a hit there is a building's face, concrete),
// the objects (ObjectRay from kSelfClear on: a vehicle's or a creature's body, metal) and the sea (SeaAt: water over the
// bed the ray met). The impact's patches (kCell m world cells round the hit, at most 5 x 5 samples on the face) each
// take the jet as it is there (its temperature, speed and pressure off the axis) through the material's two-layer heat
// (plume_logic.h Step): it heats, glows, gives way past its removal temperature, loose ground is blown away.
//
// What follows from it:
//  - the effects (every machine, from its own throttles: the lever is synced online): gpufx GpuFxQueueJetWash at the
//    impact, the scorch mark (terrain_destruct.h QueueGroundScorch, a visual blast) once a patch has taken enough heat;
//  - the geometry (offline / the host only, ini PlumeMelt): a terrain patch's removed depth, once a voxel layer, as a
//    crater (TerrainMeltAt: the host's dig events, the room's TDIG channel); a building's face, once enough of it has
//    gone, as a quiet area hit of 3 m (GrenadeBullet01's explosion of >= 3 m carries the break-building bit 0x01: core
//    init 0x232103..0x232117; GrenadeBullet01 keeps it, only its _MapNoDamage factory clears it, 0x264DCA) through the
//    stock building damage and its sync, its own crater muted (TerrainIgnoreBlast);
//  - the heat damage (offline / the host only): every kDamageGapMs a quiet area hit under 3 m (no break-building bit, so
//    no crater nor building damage; the stock friendly-fire rules) at the impact, its damage from the heat flux there.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "plume_heat.h"
#include "config.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "heli.h"
#include "memory.h"
#include "online_authority.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene.h"
#include "terrain_destruct.h"
#include "voxel_runtime.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <unordered_map>

namespace crew::gpufx {
// src/gpufx (the GPU particle side): the impact's dust / steam / heat haze / glow and sparks. The point, the face's
// normal, the jet's direction (unit), the contact radius (m), the jet's pressure over 2 kPa, the face's temperature
// (K) and its plume_material.h surface.
void GpuFxQueueJetWash(const float at[3],const float normal[3],const float flow[3],float radius,float strength,float tempK,
                       int surface) noexcept;
// The exhaust's own heat haze: the capsule from the exit along the jet, the exit gas temperature (K).
void GpuFxQueueHeatHaze(const float at[3],const float axis[3],float radius,float length,float tempK) noexcept;
void QueueLight(const float pos[3],float radius,const float color[3],float ttl,int curve=0,
                std::uint64_t tag=0,float wrap=0.25f,float falloff=2.0f) noexcept;
}  // namespace crew::gpufx

namespace crew::plume {
namespace {
constexpr int kSlots=96;
constexpr int kTracesPerFrame=10;
constexpr ULONGLONG kStaleMs=1000;
constexpr float kCell=2.0f;              // m: a heated patch
constexpr int kSamplesEachWay=2;         // 5 x 5 samples at most
constexpr float kMaxContact=12.0f;       // m: the impact's radius the samples cover at most
constexpr std::size_t kMostCells=4096;
constexpr ULONGLONG kCellForgetMs=20000; // a patch not heated for this long is forgotten when the table is full
constexpr float kRayStart=0.3f;          // m past the exit
constexpr float kNormalOffset=0.5f;      // m beside the axis: the two rays that give the face's normal
constexpr float kSea=0.05f;              // the axis must fall at least this much (its y) to meet the sea's surface
// The building melt and the heat damage (kBuilding*, kSelfClear, Burn*): plume_logic.h, who they reach with them.
// The scorch mark: once a patch has taken kScorchJ J/m^2 with its face over kScorchK, at most one a second a patch and
// kScorchesPerSecond in all.
constexpr float kScorchJ=2.0e6f,kScorchK=500.0f,kScorchesPerSecond=4.0f;

struct Slot {
    const unsigned char* v=nullptr;
    const void* ctrl=nullptr;
    int key=0;
    ULONGLONG seenMs=0,traceMs=0,damageMs=0;
    std::uint64_t traceFrame=0;
};
Slot slots[kSlots];

struct Cell {
    Patch patch;
    int surface=kSoil;
    bool building=false;
    float pending=0.0f;   // m of face removed and not yet sent
    float absorbed=0.0f;  // J/m^2 since the last scorch
    float area=0.0f;      // m^2 the patch stands for (the last sample's)
    float point[3]={};    // the last sample's point on the face
    ULONGLONG lastMs=0,meltMs=0,scorchMs=0;
    std::uint64_t heated=0;   // the Heat call that last stepped it (two samples in one patch: stepped once)
};
std::unordered_map<std::uint64_t,Cell> cells;
Bucket events,scorches;
std::uint64_t budgetFrame=0,heatCalls=0;
int budgetUsed=0;
bool broken=false;
bool quiet=false;   // the quiet area hit is in (Install)
bool quietLogged=false;

// --------------------------------------------------------------------------------------------- vectors
float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
void Cross(const float* a,const float* b,float* o) noexcept {
    o[0]=a[1]*b[2]-a[2]*b[1];o[1]=a[2]*b[0]-a[0]*b[2];o[2]=a[0]*b[1]-a[1]*b[0];
}
bool Unit(float* a) noexcept {
    const float l=std::sqrt(Dot(a,a));
    if(!(l>1e-6f) || !std::isfinite(l))return false;
    for(int k=0;k<3;++k)a[k]/=l;
    return true;
}
// Two unit vectors square to `n` and to each other.
void Basis(const float* n,float* u,float* w) noexcept {
    const float up[3]={0.0f,1.0f,0.0f},side[3]={1.0f,0.0f,0.0f};
    Cross(n,std::fabs(n[1])<0.9f ? up : side,u);
    Unit(u);
    Cross(n,u,w);
    Unit(w);
}

std::uint64_t CellKey(const float* p) noexcept {
    const auto c=[](float x){ return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(x/kCell))+(1<<20))&0x1FFFFFu; };
    return c(p[0])|(c(p[1])<<21)|(c(p[2])<<42);
}
// The room's origin moved (origin_shift.h) by whole cells: each patch under the key of where it is now.
OriginShiftHook originShift([](const float* off) noexcept {
    const auto key=[off](std::uint64_t k) noexcept {
        std::uint64_t out=0;
        for(int a=0;a<3;++a) {
            const auto d=static_cast<std::uint64_t>(std::llround(off[a]/kCell));
            out|=(((k>>(21*a))+d)&0x1FFFFFu)<<(21*a);
        }
        return out;
    };
    std::unordered_map<std::uint64_t,Cell> moved;
    while(!cells.empty()) {
        auto node=cells.extract(cells.begin());
        node.key()=key(node.key());
        AddOffset(node.mapped().point,off);
        moved.insert(std::move(node));
    }
    cells.swap(moved);
});

// --------------------------------------------------------------------------------------------- the cast
struct Hit {
    float distance=0.0f;
    float point[3]={},normal[3]={};
    int surface=kSoil;
    bool terrain=false,building=false,object=false;
};

// The face's normal at `hit` from two more map rays beside the axis (none, or the three in a line: against the axis).
void FaceNormal(const float* a,const float* b,const float* axis,const float* hit,float* n) noexcept {
    for(int k=0;k<3;++k)n[k]=-axis[k];
    float u[3],w[3];
    Basis(axis,u,w);
    float p1[3],p2[3];
    const float a1[3]={a[0]+u[0]*kNormalOffset,a[1]+u[1]*kNormalOffset,a[2]+u[2]*kNormalOffset};
    const float b1[3]={b[0]+u[0]*kNormalOffset,b[1]+u[1]*kNormalOffset,b[2]+u[2]*kNormalOffset};
    const float a2[3]={a[0]+w[0]*kNormalOffset,a[1]+w[1]*kNormalOffset,a[2]+w[2]*kNormalOffset};
    const float b2[3]={b[0]+w[0]*kNormalOffset,b[1]+w[1]*kNormalOffset,b[2]+w[2]*kNormalOffset};
    if(MapRay(a1,b1,p1)<0.0f || MapRay(a2,b2,p2)<0.0f)return;
    const float e1[3]={p1[0]-hit[0],p1[1]-hit[1],p1[2]-hit[2]},e2[3]={p2[0]-hit[0],p2[1]-hit[1],p2[2]-hit[2]};
    float c[3];
    Cross(e1,e2,c);
    if(!Unit(c))return;
    if(Dot(c,axis)>0.0f)for(float& x:c)x=-x;   // facing the jet
    std::memcpy(n,c,sizeof c);
}

bool Cast(const float* origin,const float* axis,float reach,Hit& h) noexcept {
    const float a[3]={origin[0]+axis[0]*kRayStart,origin[1]+axis[1]*kRayStart,origin[2]+axis[2]*kRayStart};
    const float b[3]={origin[0]+axis[0]*reach,origin[1]+axis[1]*reach,origin[2]+axis[2]*reach};
    float mapHit[3];
    const float dm=MapRay(a,b,mapHit);
    float best=dm>=0.0f ? dm+kRayStart : INFINITY;
    if(dm>=0.0f) {
        std::memcpy(h.point,mapHit,sizeof mapHit);
        h.terrain=true;
        float bh[3];
        const float db=BuildingRay(a,b,bh);
        h.building=db>=0.0f && std::fabs(db-dm)<0.5f;
    }
    if(reach>kSelfClear+0.5f) {
        const float o[3]={origin[0]+axis[0]*kSelfClear,origin[1]+axis[1]*kSelfClear,origin[2]+axis[2]*kSelfClear};
        float oh[3];
        std::uint32_t body=0;
        const float dObj=ObjectRay(o,b,oh,&body);
        if(dObj>=0.0f && dObj+kSelfClear<best-0.25f) {
            best=dObj+kSelfClear;
            std::memcpy(h.point,oh,sizeof oh);
            h.terrain=h.building=false;h.object=true;
        }
    }
    // The sea: its surface over what the ray met (or over the ray's end), met before it.
    if(axis[1]<-kSea) {
        const float* at=std::isfinite(best) ? h.point : b;
        float surface=0.0f;
        if(SeaAt(at[0],at[2],&surface)==Sea::water) {
            const float t=(surface-origin[1])/axis[1];
            if(t>kRayStart && t<std::min(best,reach)) {
                best=t;
                for(int k=0;k<3;++k)h.point[k]=origin[k]+axis[k]*t;
                h.terrain=h.building=h.object=false;
                h.surface=kWater;
                h.normal[0]=0.0f;h.normal[1]=1.0f;h.normal[2]=0.0f;
                h.distance=t;
                return true;
            }
        }
    }
    if(!std::isfinite(best))return false;
    h.distance=best;
    if(h.terrain) {
        FaceNormal(a,b,axis,h.point,h.normal);
        h.surface=h.building ? kConcrete : TerrainSurfaceAt(h.point[0],h.point[2],h.point[1]);
    } else {
        for(int k=0;k<3;++k)h.normal[k]=-axis[k];
        h.surface=kMetal;
    }
    return true;
}

// --------------------------------------------------------------------------------------------- the patches
Cell* CellAt(const float* p,const Hit& h,ULONGLONG now) noexcept {
    const std::uint64_t key=CellKey(p);
    auto it=cells.find(key);
    if(it!=cells.end())return &it->second;
    if(cells.size()>=kMostCells) {
        for(auto i=cells.begin();i!=cells.end();)i=now-i->second.lastMs>kCellForgetMs ? cells.erase(i) : std::next(i);
        if(cells.size()>=kMostCells)return nullptr;
    }
    Cell c;
    c.building=h.building;
    c.surface=h.terrain && !h.building ? TerrainSurfaceAt(p[0],p[2],p[1]) : h.surface;
    c.lastMs=now;
    return &cells.emplace(key,c).first->second;
}

bool Hosting() noexcept { return OnlineHostOnly(); }

void QuietLog() noexcept {
    if(quietLogged)return;
    quietLogged=true;
    Log("PLUME the quiet area hit is not in (edf41c::InstallQuietBlasts): no heat damage, no building melt");
}

// A patch's removed face out as geometry (offline / the host, ini PlumeMelt).
void Emit(Cell& c,const unsigned char* v,ULONGLONG now) noexcept {
    const Material& m=MaterialOf(c.surface);
    if(c.building) {
        const float volume=c.pending*c.area;
        if(volume<kBuildingMeltM3 || (c.meltMs && now<c.meltMs+kCellGapMs))return;
        if(!quiet){QuietLog();c.pending=0.0f;return;}
        if(!events.Take(now))return;
        TerrainIgnoreBlast(c.point);
        const float damage=BuildingDamage(volume);
        voxel::OnMelt(c.point,damage);
        // Team kBuildingTeam (neutral): the stock area filter takes no game object, only the structures (plume_logic.h).
        if(edf41c::QuietBlast(const_cast<unsigned char*>(v),c.point,kBuildingBlast,damage,kBuildingTeam) && Cfg().debug)
            Log("PLUME building face melted at %.1f %.1f %.1f: %.2f m^3, a %.0f m hit of %.0f",static_cast<double>(c.point[0]),
                static_cast<double>(c.point[1]),static_cast<double>(c.point[2]),static_cast<double>(volume),
                static_cast<double>(kBuildingBlast),static_cast<double>(damage));
        c.pending=0.0f;c.meltMs=now;
        return;
    }
    if(!m.terrain){c.pending=0.0f;return;}   // paving, metal, ice, water: no ground to dig
    if(!MeltDue(c.pending,c.meltMs,now) || !events.Take(now))return;
    const float radius=CraterRadius(c.area);
    const float depth=CraterDepth(c.pending,c.area,radius);
    TerrainMeltAt(c.point,radius,depth);
    if(Cfg().debug)
        Log("PLUME %s melted at %.1f %.1f %.1f: %.2f m of face, a crater %.2f m deep, radius %.1f m",m.name,
            static_cast<double>(c.point[0]),static_cast<double>(c.point[1]),static_cast<double>(c.point[2]),
            static_cast<double>(c.pending),static_cast<double>(depth),static_cast<double>(radius));
    c.pending=0.0f;c.meltMs=now;
}

void Scorch(Cell& c,ULONGLONG now) noexcept {
    if(c.building || c.surface==kWater || c.surface==kIce || c.surface==kMetal || c.absorbed<kScorchJ || c.patch.skinK<kScorchK)return;
    if(c.scorchMs && now<c.scorchMs+1000)return;
    if(!scorches.Take(now,kScorchesPerSecond,kScorchesPerSecond))return;
    QueueGroundScorch(c.point,std::sqrt(c.area/3.14159265f)*1.2f);
    c.absorbed=0.0f;c.scorchMs=now;
}

// The impact's patches heated for `dt` s; the heat flux (W) the jet put into them (unscaled: the damage's) and the
// face's temperature at the centre.
struct Heated { float power=0.0f,centreK=kAirK; };
Heated Heat(const unsigned char* v,const Exit& e,const float* origin,const float* axis,const Hit& h,const Impact& im,float dt,
            ULONGLONG now) noexcept {
    Heated out;
    const Config& cfg=Cfg();
    const std::uint64_t call=++heatCalls;
    const bool geometry=cfg.plumeMelt && Hosting() && !h.object;
    float u[3],w[3];
    Basis(h.normal,u,w);
    const float cover=std::min(kMaxContact,1.5f*im.radius);
    const float spacing=std::max(kCell,2.0f*cover/(2*kSamplesEachWay+1));
    const int each=std::min(kSamplesEachWay,static_cast<int>(std::floor(cover/spacing+0.5f)));
    const float area=each==0 ? std::min(spacing*spacing,im.area) : spacing*spacing;
    for(int j=-each;j<=each;++j)for(int i=-each;i<=each;++i) {
        float q[3];
        for(int k=0;k<3;++k)q[k]=h.point[k]+u[k]*spacing*static_cast<float>(i)+w[k]*spacing*static_cast<float>(j);
        const float r[3]={q[0]-origin[0],q[1]-origin[1],q[2]-origin[2]};
        const float x=Dot(r,axis);
        const float off[3]={r[0]-axis[0]*x,r[1]-axis[1]*x,r[2]-axis[2]*x};
        const Station s=Off(At(e,x),std::sqrt(Dot(off,off)));
        const float pressure=Pressure(s,im.cosTheta);
        if(s.tempK-kAirK<2.0f && pressure<50.0f && (i || j))continue;
        const float hc=HeatCoeff(s);
        if(h.object) {   // a moving body: no patch kept, its skin as the jet would hold it
            out.power+=hc*std::max(0.0f,s.tempK-kAirK)*area;
            if(!i && !j)out.centreK=SteadySkin(MaterialOf(kMetal),s.tempK,hc,cfg.plumeHeatScale);
            continue;
        }
        Cell* const c=CellAt(q,h,now);
        if(!c || c->heated==call)continue;
        c->heated=call;
        const Material& m=MaterialOf(c->surface);
        Begin(c->patch,m);
        const float idle=static_cast<float>(now-c->lastMs)*0.001f-dt;
        if(idle>0.0f)Step(c->patch,m,kAirK,0.0f,0.0f,idle,cfg.plumeHeatScale,cfg.plumeMeltScale);   // cooled meanwhile
        out.power+=hc*std::max(0.0f,s.tempK-c->patch.skinK)*area;
        const StepOut so=Step(c->patch,m,s.tempK,hc,pressure,dt,cfg.plumeHeatScale,cfg.plumeMeltScale);
        c->pending+=so.removed;
        c->absorbed+=so.absorbed;
        c->area=area;
        std::memcpy(c->point,q,sizeof q);
        c->lastMs=now;
        if(!i && !j)out.centreK=c->patch.skinK;
        if(geometry)Emit(*c,v,now);
        else c->pending=0.0f;   // a guest's, or PlumeMelt off: the host's events dig it
        Scorch(*c,now);
    }
    return out;
}

// The heat damage at the impact (offline / the host): a quiet hit under 3 m, kept clear of the nozzle.
void Burn(Slot& s,const unsigned char* v,const Hit& h,const Impact& im,ULONGLONG now) noexcept {
    const Config& cfg=Cfg();
    if(!(cfg.plumeDamageScale>0.0f) || !Hosting())return;
    if(s.damageMs && now<s.damageMs+kDamageGapMs)return;
    const float flux=(im.heatCoeff)*std::max(0.0f,im.centre.tempK-kAirK);
    if(flux<kBurnFlux)return;
    if(!quiet){QuietLog();return;}
    // The hit carries the owner's team (FireMade: +0x314): the stock filter spares the owner and its friends.
    if(!BurnTeamOk(crew::At<std::int32_t>(v,kTeam)))return;
    const float seconds=s.damageMs ? std::min(0.5f,static_cast<float>(now-s.damageMs)*0.001f) : static_cast<float>(kDamageGapMs)*0.001f;
    const float radius=BurnRadius(im.radius,h.distance);
    if(!(radius>0.0f))return;
    float at[3];
    const float lift=std::min(1.0f,0.5f*radius);
    for(int k=0;k<3;++k)at[k]=h.point[k]+h.normal[k]*lift;
    const float damage=BurnDamage(flux,seconds,cfg.plumeDamageScale);
    s.damageMs=now;
    edf41c::QuietBlast(const_cast<unsigned char*>(v),at,radius,damage);
}

Slot* SlotOf(const unsigned char* v,int key,ULONGLONG now) noexcept {
    const void* const ctrl=crew::At<const void*>(v,kSelfCtrl);
    Slot* free=nullptr;
    for(Slot& s:slots) {
        if(s.v==v && s.ctrl==ctrl && s.key==key)return &s;
        if(!free && (!s.v || now-s.seenMs>kStaleMs))free=&s;
    }
    if(free){*free=Slot{};free->v=v;free->ctrl=ctrl;free->key=key;}
    return free;
}

void NozzleBody(const unsigned char* v,int index,Cycle cycle,const float* m,float diameter,float throttle,bool burner) {
    const ULONGLONG now=GameMs();
    Slot* const s=SlotOf(v,static_cast<int>(cycle)*64+index,now);
    if(!s)return;
    s->seenMs=now;
    const std::uint64_t frame=GameFrame();
    if(!TraceDue(frame,s->traceFrame))return;
    if(frame!=budgetFrame){budgetFrame=frame;budgetUsed=0;}
    if(budgetUsed>=kTracesPerFrame)return;   // the next frame takes it
    ++budgetUsed;
    const float dt=s->traceMs ? std::clamp(static_cast<float>(now-s->traceMs)*0.001f,0.016f,0.25f)
                              : static_cast<float>(kTraceFrames)/60.0f;
    s->traceFrame=frame;s->traceMs=now;
    const Exit e=ExitOf(cycle,throttle,burner,diameter);
    if(!(e.reach>kRayStart+0.5f))return;
    const float origin[3]={m[12],m[13],m[14]};
    float axis[3]={m[8],m[9],m[10]};
    if(!Unit(axis) || !std::isfinite(origin[0]+origin[1]+origin[2]))return;
    // The hot gas shimmers over its thermal core (a little wider than the exit as it mixes).
    gpufx::GpuFxQueueHeatHaze(origin,axis,0.65f*e.diameter,std::max(e.thermalCore,e.diameter),e.tempK);
    if(burner) {
        const float abCol[3]={1.55f,0.82f,0.28f};
        const float abRad=std::clamp(6.0f*e.diameter,8.0f,18.0f);
        const std::uint64_t abTag=0x4142000000000000ull^((reinterpret_cast<std::uintptr_t>(v)<<6)^static_cast<std::uint64_t>(index));
        gpufx::QueueLight(origin,abRad,abCol,0.09f,3,abTag);
    }
    Hit h;
    if(!Cast(origin,axis,e.reach,h))return;
    const Impact im=ImpactAt(e,h.distance,std::fabs(Dot(axis,h.normal)));
    const Heated heated=Heat(v,e,origin,axis,h,im,dt,now);
    Burn(*s,v,h,im,now);
    gpufx::GpuFxQueueJetWash(h.point,h.normal,axis,im.radius,im.strength,heated.centreK,h.surface);
}

int Fault(const EXCEPTION_POINTERS* x) noexcept {
    const auto r=x->ExceptionRecord;
    Log("PLUME faulted (%08lX at %p): the plumes' heat is off until the game restarts",r->ExceptionCode,r->ExceptionAddress);
    broken=true;
    return EXCEPTION_EXECUTE_HANDLER;
}
}  // namespace

void Nozzle(const unsigned char* v,int index,Cycle cycle,const float* m,float diameter,float throttle,bool burner) noexcept {
    if(broken || !v || !m || !(throttle>0.0f) || !Cfg().plumeHeat || !MapRayReady())return;
    __try { NozzleBody(v,index,cycle,m,diameter,throttle,burner); }
    __except(Fault(GetExceptionInformation())) {}
}

void Install() noexcept {
    quiet=edf41c::InstallQuietBlasts();
    Log("HOOK plume heat: quiet area hit=%d",quiet ? 1 : 0);
}

void Reset() noexcept {
    for(Slot& s:slots)s=Slot{};
    cells.clear();
    events=Bucket{};scorches=Bucket{};
    budgetFrame=0;budgetUsed=0;
}
}  // namespace crew::plume
