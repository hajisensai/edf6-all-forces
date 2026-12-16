// The explosion model's ground, fire and structure effects (blast_effects.h; docs/plan-2026-12-16-explosion-model.md §5
// §6 §9; the physics blast_effects_logic.h).
//  - The ground under a blast (Probe): a charge under the dug surface the terrain's dig data has there (terrain_destruct.h
//    TerrainGroundAt), with no cavity between it and that surface (a ray up from it meets nothing: not a cave's floor nor
//    a bridge's underside), is buried that deep; else it is over the first fixed ground a ray down from it meets within
//    the height an airburst still craters from (blast_effects_logic.h kNoCraterHeight), and is an airburst past it. The
//    ground's kind is the terrain's there (plume_material.h); a fixed surface that is not the dig data's ground (a roof, a
//    rock prop) throws no soil. One probe a blast, kept a few seconds for the propagation, the dig and the parts to read.
//  - The ejecta (EjectaPuffs): the bowl's clods and blocks on their ballistic arcs (gpufx_blastmodel.h puffs: their
//    speed, direction and size the physics'), from a seed of the blast's own centre so every machine throws alike. A block
//    whose landing energy is hazardous (79 J or more) hits what it lands on through the stock area damage (0x542670: the
//    stock settlement decides on whose machine it counts, as for any replayed round), a share of its blast's damage,
//    radius under half a metre (the blast wave leaves it stock: not a charge's), no building or terrain bits.
//  - The thermal (W of a tonne or more): its fireball rising and growing, a dust stem under it, the cap, and the inflow at
//    the ground drawing light targets (soldiers, insects, corpses: never vehicles) toward its foot, each pushed only on the
//    machine whose push it is (the stock knock-back's rule, as blast_wave.cpp's PushesHere: a player or vehicle on its own
//    machine, else the attacker's).
// Every machine makes its own effects from its own blasts (the visual and the pushes it owns); the crater is the host's
// (terrain_destruct.cpp HostBlasts, the room's TDIG events), the building parts the host's (buildingnet).
#include "blast_effects.h"
#include "blast_wave.h"
#include "terrain_destruct.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_blastmodel.h"
#include "edf_layout.h"
#include "memory.h"
#include "gravity.h"
#include "heli.h"
#include "scene.h"
#include "online_authority.h"
#include "netprobe.h"
#include "objref.h"
#include "plugin_log.h"
#include "edf/world_tables.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crew {
namespace {
constexpr unsigned kAreaDamage=0x542670;   // (GDI*, bool* any, hitSet*, SceneObject* ignore): the stock area damage
constexpr unsigned char kAreaDamagePrint[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57};
constexpr std::size_t kGdiSize=0x90,kGdiAttacker=0x10,kGdiAttackerCtrl=0x18,kGdiTeam=0x24,kGdiCentre=0x30,kGdiImpulse=0x40,
                      kGdiDamage=0x50,kGdiRadius=0x58,kGdiFlags=0x60;
// Team manager (gravity.cpp's walk): its lock, each team's row's object set (an MSVC std::set of weak pointers).
constexpr std::size_t kTeamLock=0x8,kTeamCount=0x28,kSetLeft=0x0,kSetParent=0x8,kSetRight=0x10,kSetIsNil=0x19,kSetObject=0x20;
constexpr unsigned kMostSetNodes=1u<<16;
constexpr std::size_t kPosition=0x90;
constexpr std::uint32_t kTdVehicle=0x2006480;   // VehicleBase

constexpr float kLeastRadius=0.5f;              // blast_wave.cpp's: smaller is a spark's, not a charge's
constexpr std::size_t kMostHeard=64,kMostProbes=64,kMostBlocks=96,kMostThermals=8;
constexpr ULONGLONG kProbeMs=4000;               // a probe kept this long (the wave's settle, the dig, the parts)
constexpr float kProbeLift=0.3f;                 // m: the ray down starts this far over the centre (a contact burst)
constexpr float kBuriedLeast=0.3f;               // m under the surface before a charge counts as buried
constexpr float kBlockRadius=0.45f;              // m: a block's hit (under kLeastRadius)
static_assert(kBlockRadius<kLeastRadius,"a block's hit is never a blast's size (blast_wave.cpp Captures as well)");
constexpr ULONGLONG kThermalStepMs=200;          // its puffs and its inflow's pushes this often
constexpr double kThermalLeastRise=3.0;          // m/s: a thermal slower than this has spread into the cap
constexpr float kInflowLeastKg=1.0f,kInflowMostKg=1500.0f;   // what the inflow moves (never a vehicle)
constexpr float kInflowLow=12.0f;                // m over the ground: the inflow is the surface layer's

struct Read { float centre[3]; float radius,damage; std::int32_t team; ObjRef attacker; };
struct Heard { float centre[3]; float radius,damage; std::int32_t team; WeakRef attacker; ULONGLONG frame; };
SRWLOCK heardLock=SRWLOCK_INIT;
std::vector<Heard> heard;              // under heardLock
thread_local int ownHit=0;             // inside this module's own block hit

struct Probe { float centre[3]; float radius; ULONGLONG ms; BlastGround g; };
SRWLOCK probeLock=SRWLOCK_INIT;        // every caller is on the game thread (docs/explosion-re.md §7); held all the same
std::vector<Probe> probes;             // under probeLock
struct Block { ULONGLONG due; float at[3]; float damage; std::int32_t team; WeakRef attacker; };
std::vector<Block> blocks;             // game thread
struct Thermal {
    float foot[3]; blastfx::Fireball fire; ULONGLONG born,next; std::int32_t team; WeakRef attacker;
};
std::vector<Thermal> thermals;         // game thread
bool areaOk=false,areaChecked=false;

bool SameBlast(const float* a,float ra,const float* b,float rb) noexcept {
    const float dx=a[0]-b[0],dy=a[1]-b[1],dz=a[2]-b[2];
    return dx*dx+dy*dy+dz*dz<=0.01f && std::fabs(ra-rb)<=0.01f;
}
std::uint32_t SeedOf(const float* c,float r) noexcept {
    std::uint32_t h=0x811C9DC5u;
    for(float v:{c[0],c[1],c[2],r}) {
        std::uint32_t b;std::memcpy(&b,&v,4);
        for(int k=0;k<4;++k){h^=(b>>(8*k))&0xFFu;h*=0x01000193u;}
    }
    return h;
}

bool ReadGdi(const unsigned char* gdi,Read* r) noexcept {
    __try {
        std::memcpy(r->centre,gdi+kGdiCentre,12);
        r->radius=At<float>(gdi,kGdiRadius);r->damage=At<float>(gdi,kGdiDamage);r->team=At<std::int32_t>(gdi,kGdiTeam);
        r->attacker=ObjRef{At<const void*>(gdi,kGdiAttacker),At<const void*>(gdi,kGdiAttackerCtrl)};
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool IsVehicle(const void* o) noexcept {
    __try { return gravity::IsA(o,kTdVehicle); } __except(EXCEPTION_EXECUTE_HANDLER){return true;}
}

// ---- the ground ---------------------------------------------------------------------------------------------------
BlastGround ProbeGround(const float* c,float radius) noexcept {
    BlastGround g;
    if(!MapRayReady())return g;
    const double s=blast::CubeRootYield(radius);
    if(!(s>0.0))return g;
    g.known=true;
    std::memcpy(g.ground,c,12);
    blastfx::Soil soil=blastfx::Soil::none;
    bool placed=false;
    float gy=0.0f;int kind=0;
    if(TerrainGroundAt(c[0],c[2],c[1],&gy,&kind) && gy-c[1]>kBuriedLeast) {
        const float a[3]={c[0],c[1]+0.05f,c[2]},b[3]={c[0],gy-0.5f,c[2]};
        float hit[3];
        if(!(b[1]>a[1]) || MapFixedRay(a,b,hit)<0.0f) {   // soil all the way up: buried
            g.offset=c[1]-gy;g.ground[1]=gy;soil=blastfx::SoilOf(kind);placed=true;
        }
    }
    if(!placed) {
        const float reach=static_cast<float>((std::max)(0.5,blastfx::kNoCraterHeight*s))+kProbeLift;
        const float a[3]={c[0],c[1]+kProbeLift,c[2]},b[3]={c[0],c[1]-reach,c[2]};
        float hit[3];
        if(MapFixedRay(a,b,hit)>=0.0f) {
            g.offset=(std::max)(0.0f,c[1]-hit[1]);
            std::memcpy(g.ground,hit,12);
            float ty=0.0f;int tk=0;
            if(TerrainGroundAt(hit[0],hit[2],hit[1],&ty,&tk))soil=std::fabs(ty-hit[1])<=0.5f ? blastfx::SoilOf(tk) : blastfx::Soil::none;
            else soil=blastfx::SoilOf(TerrainSurfaceAt(hit[0],hit[2],hit[1]));   // no dig data on this map: the plume's reading
        } else {
            g.offset=reach;   // nothing under it within the cratering height: an airburst
        }
    }
    g.crater=blastfx::CraterOf(s,g.offset,soil);
    g.airFraction=static_cast<float>(blastfx::AirYieldFraction(s,g.offset));
    return g;
}
// The probe of this blast (made now when `make`; else only one already made), copied out. The ray is cast outside the
// lock; two finding none at once both cast, the first kept.
bool Find(const float* c,float radius,bool make,BlastGround* out) noexcept {
    const ULONGLONG now=GameMs();
    const auto look=[&]() noexcept {
        for(const Probe& p:probes)if(SameBlast(p.centre,p.radius,c,radius) && now-p.ms<=kProbeMs){*out=p.g;return true;}
        return false;
    };
    AcquireSRWLockShared(&probeLock);
    bool found=look();
    ReleaseSRWLockShared(&probeLock);
    if(found || !make)return found;
    const Probe p{{c[0],c[1],c[2]},radius,now,ProbeGround(c,radius)};
    AcquireSRWLockExclusive(&probeLock);
    found=look();
    if(!found) {
        probes.erase(std::remove_if(probes.begin(),probes.end(),[now](const Probe& q){return now-q.ms>kProbeMs;}),probes.end());
        if(probes.size()>=kMostProbes)probes.erase(probes.begin());
        try { probes.push_back(p); } catch(...) {}
        *out=p.g;
    }
    ReleaseSRWLockExclusive(&probeLock);
    return true;
}
void ClearProbes() noexcept {
    AcquireSRWLockExclusive(&probeLock);
    probes.clear();
    ReleaseSRWLockExclusive(&probeLock);
}

// ---- the blocks ---------------------------------------------------------------------------------------------------
using AreaFn=void*(__fastcall*)(unsigned char* gdi,bool* any,void* hitSet,void* ignore);
void BlockHit(Block& b) noexcept {
    if(!areaOk || !objref::ExistsHeld(b.attacker))return;   // the thrower gone: nobody's damage to deal
    alignas(16) unsigned char gdi[kGdiSize]={};
    const ObjRef who=b.attacker.Ref();
    std::memcpy(gdi+kGdiAttacker,&who.obj,8);
    std::memcpy(gdi+kGdiAttackerCtrl,&who.ctrl,8);
    std::memcpy(gdi+kGdiTeam,&b.team,4);
    const float c[4]={b.at[0],b.at[1],b.at[2],1.0f},imp[4]={0.0f,0.0f,0.0f,1.0f};
    std::memcpy(gdi+kGdiCentre,c,16);
    std::memcpy(gdi+kGdiImpulse,imp,16);
    std::memcpy(gdi+kGdiDamage,&b.damage,4);
    std::memcpy(gdi+kGdiRadius,&kBlockRadius,4);
    const std::uint16_t flags=0;   // not explosive, no building or terrain bits: a rock's blow
    std::memcpy(gdi+kGdiFlags,&flags,2);
    const float half=0.5f,one=1.0f;
    std::memcpy(gdi+0x64,&half,4);
    std::memcpy(gdi+0x68,&one,4);
    bool any=false;
    // Not a blast, by mark (not only by its size under the wave's least radius): the wave does not take it, terrain
    // OnArea neither keeps it here nor digs the model's crater, and its flags 0 dig no stock one (DemolitionStrength 0).
    ++ownHit;
    BlastWaveNotBlastBegin();
    __try { reinterpret_cast<AreaFn>(image+kAreaDamage)(gdi,&any,nullptr,nullptr); } __except(EXCEPTION_EXECUTE_HANDLER){}
    BlastWaveNotBlastEnd();
    --ownHit;
}

void EjectaPuffs(const Heard& h,const BlastGround& g) noexcept {
    const blastfx::Crater& c=g.crater;
    if(c.kind==blastfx::CraterKind::mound) {   // the heave: the ground lifts and cracks, a low dust ring
        gpufx::ModelPuffEvent e;
        std::memcpy(e.pos,g.ground,12);
        e.size=(std::max)(0.3f,0.3f*c.radius);e.spread=0.6f*c.radius;e.count=6;e.kind=gpufx::ModelPuff::inflow;
        gpufx::QueueModelPuff(e);
        return;
    }
    if(c.kind!=blastfx::CraterKind::bowl)return;
    gpufx::Rng rng(SeedOf(h.centre,h.radius));
    const int clods=std::clamp(static_cast<int>(6.0f+4.0f*c.radius),6,24);
    for(int i=0;i<clods;++i) {
        const blastfx::Launch l=blastfx::EjectaLaunch(c,rng.Unit(),rng.Unit(),rng.Unit());
        if(!(l.speed>0.0))continue;
        const double ch=std::cos(l.elevation),ca=std::cos(l.azimuth),sa=std::sin(l.azimuth);
        gpufx::ModelPuffEvent e;
        e.pos[0]=g.ground[0]+static_cast<float>(l.x*ca);e.pos[1]=g.ground[1]+0.1f;e.pos[2]=g.ground[2]+static_cast<float>(l.x*sa);
        e.vel[0]=static_cast<float>(l.speed*ch*ca);e.vel[1]=static_cast<float>(l.speed*std::sin(l.elevation));e.vel[2]=static_cast<float>(l.speed*ch*sa);
        e.size=std::clamp(0.12f*c.radius,0.08f,3.0f);e.spread=0.05f*c.radius;e.count=2;e.kind=gpufx::ModelPuff::clod;
        gpufx::QueueModelPuff(e);
    }
    const blastfx::Chunks k=blastfx::ChunksOf(c);
    const ULONGLONG now=GameMs();
    for(int i=0;i<k.count;++i) {
        const blastfx::Launch l=blastfx::EjectaLaunch(c,rng.Unit(),rng.Unit(),rng.Unit());
        const double t=blastfx::FlightTime(l,0.0);
        if(!(l.speed>0.0) || !(t>0.0))continue;
        const double ch=std::cos(l.elevation),ca=std::cos(l.azimuth),sa=std::sin(l.azimuth);
        gpufx::ModelPuffEvent e;
        e.pos[0]=g.ground[0]+static_cast<float>(l.x*ca);e.pos[1]=g.ground[1]+0.1f;e.pos[2]=g.ground[2]+static_cast<float>(l.x*sa);
        e.vel[0]=static_cast<float>(l.speed*ch*ca);e.vel[1]=static_cast<float>(l.speed*std::sin(l.elevation));e.vel[2]=static_cast<float>(l.speed*ch*sa);
        e.size=static_cast<float>(k.half);e.count=1;e.kind=gpufx::ModelPuff::chunk;
        gpufx::QueueModelPuff(e);
        const double ratio=blastfx::ChunkDamageRatio(k.kg,blastfx::ImpactSpeed(l,t));
        if(!(ratio>0.0) || blocks.size()>=kMostBlocks || !h.attacker.ctrl)continue;
        const double range=blastfx::LaunchRange(l,t);
        Block b{now+static_cast<ULONGLONG>(t*1000.0),{g.ground[0]+static_cast<float>(range*ca),g.ground[1],g.ground[2]+static_cast<float>(range*sa)},
                static_cast<float>(ratio*h.damage),h.team,WeakRef(h.attacker)};
        if(b.attacker)blocks.push_back(std::move(b));
    }
}

// ---- the thermal --------------------------------------------------------------------------------------------------
// Whether the inflow's push on `t` is this machine's (blast_wave.cpp PushesHere's rule).
bool PushesHere(const gravity::Target& t,const Thermal& th) noexcept {
    if(!InSession())return true;
    if(gravity::IsPlayerOrRidden(t))return IsOnlineAuthority(t.obj.obj);
    if(objref::ExistsHeld(th.attacker))return IsOnlineAuthority(th.attacker.obj);
    return IsOnlineAuthority(t.obj.obj);
}
// The objects of every team within `reach` m (horizontally) of `at` and low enough, under the team manager's lock.
void Near(const float* at,float reach,std::vector<const unsigned char*>& out) noexcept {
    out.clear();
    unsigned char* manager=nullptr;
    __try {
        manager=At<unsigned char*>(image,edf::kTeamManager);
        if(!manager || !Readable(manager,edf::kTeamRows+8))return;
    } __except(EXCEPTION_EXECUTE_HANDLER){return;}
    auto* const lock=reinterpret_cast<CRITICAL_SECTION*>(manager+kTeamLock);
    EnterCriticalSection(lock);
    __try {
        const auto rows=At<const unsigned char*>(manager,edf::kTeamRows);
        const std::uint64_t teams=rows ? At<std::uint64_t>(rows,kTeamCount) : 0;
        for(std::uint64_t t=0;t<teams && t<static_cast<std::uint64_t>(::enemypoints::kMaxTeam) && out.size()<256;++t) {
            const auto head=At<const unsigned char*>(rows+static_cast<std::size_t>(t)*edf::kTeamStride,0);
            if(!head)continue;
            const unsigned char* n=At<const unsigned char*>(head,kSetLeft);
            for(unsigned k=0;n && n!=head && k<kMostSetNodes && out.size()<256;++k) {
                const auto o=At<const unsigned char*>(n,kSetObject);
                if(o && Readable(o+kPosition,12)) {
                    const float* p=reinterpret_cast<const float*>(o+kPosition);
                    const float dx=p[0]-at[0],dz=p[2]-at[2];
                    if(dx*dx+dz*dz<=reach*reach && p[1]-at[1]<=kInflowLow)out.push_back(o);
                }
                const auto right=At<const unsigned char*>(n,kSetRight);
                if(!At<std::uint8_t>(right,kSetIsNil)) {
                    n=right;
                    for(auto l=At<const unsigned char*>(n,kSetLeft);!At<std::uint8_t>(l,kSetIsNil);l=At<const unsigned char*>(n,kSetLeft))n=l;
                } else {
                    auto p=At<const unsigned char*>(n,kSetParent);
                    while(!At<std::uint8_t>(p,kSetIsNil) && n==At<const unsigned char*>(p,kSetRight)){n=p;p=At<const unsigned char*>(p,kSetParent);}
                    n=p;
                }
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){out.clear();}
    LeaveCriticalSection(lock);
}

void ThermalPuffs(const Thermal& th,const blastfx::Thermal& s,double age) noexcept {
    const float r=static_cast<float>(s.radius),z=static_cast<float>(s.z),w=static_cast<float>(s.rise);
    const float top[3]={th.foot[0],th.foot[1]+z,th.foot[2]};
    gpufx::ModelPuffEvent e;
    std::memcpy(e.pos,top,12);
    e.vel[1]=w;e.spread=0.35f*r;
    if(age<3.0){e.size=0.45f*r;e.count=4;e.kind=gpufx::ModelPuff::fireball;gpufx::QueueModelPuff(e);}   // still glowing
    e.size=0.5f*r;e.count=3;e.kind=gpufx::ModelPuff::cap;gpufx::QueueModelPuff(e);
    // the stem: dust drawn up under it
    gpufx::ModelPuffEvent st;
    st.pos[0]=th.foot[0];st.pos[1]=th.foot[1]+0.5f*z;st.pos[2]=th.foot[2];
    st.vel[1]=0.6f*w;st.size=0.2f*r;st.spread=0.15f*r+0.25f*z;st.count=3;st.kind=gpufx::ModelPuff::stem;
    gpufx::QueueModelPuff(st);
    // the inflow: ground dust drawn toward the foot
    for(int i=0;i<6;++i) {
        const float a=static_cast<float>(i)*1.0471976f+static_cast<float>(age),d=1.5f*r;
        const float u=static_cast<float>(blastfx::InflowSpeed(s,d));
        if(!(u>0.5f))break;
        gpufx::ModelPuffEvent in;
        in.pos[0]=th.foot[0]+d*std::cos(a);in.pos[1]=th.foot[1]+0.5f;in.pos[2]=th.foot[2]+d*std::sin(a);
        in.vel[0]=-u*std::cos(a);in.vel[2]=-u*std::sin(a);in.size=0.08f*r;in.spread=0.1f*r;in.count=1;in.kind=gpufx::ModelPuff::inflow;
        gpufx::QueueModelPuff(in);
    }
}

void ThermalPush(const Thermal& th,const blastfx::Thermal& s,double dt) noexcept {
    std::vector<const unsigned char*> around;
    Near(th.foot,static_cast<float>(blastfx::kInflowReach*s.radius),around);
    for(const unsigned char* o:around) {
        gravity::Target t;
        if(!gravity::TargetOf(o,0xFFFFFFu,&t) && !gravity::DownedTarget(o,&t))continue;
        if(IsVehicle(o) || !(t.kg>=kInflowLeastKg && t.kg<=kInflowMostKg) || !PushesHere(t,th))continue;
        float at[3];
        if(!gravity::Position(t,at))continue;
        const float dx=th.foot[0]-at[0],dz=th.foot[2]-at[2],r=std::sqrt(dx*dx+dz*dz);
        if(!(r>0.5f))continue;
        float vel[3]={0.0f,0.0f,0.0f};
        const double toward=gravity::Velocity(t,vel) ? (vel[0]*dx+vel[2]*dz)/r : 0.0;   // its speed toward the foot already
        const double dv=blastfx::InflowDvRelative(blastfx::InflowSpeed(s,r),toward,BlastWaveShape(t),dt);
        if(!(dv>1e-3) || !std::isfinite(dv))continue;
        const float v[3]={static_cast<float>(dv*dx/r),0.0f,static_cast<float>(dv*dz/r)};
        if(gravity::Update(t)==gravity::Liveness::live)gravity::AddVelocity(t,v);
    }
}

void Start(const Heard& h) noexcept {
    BlastGround found;
    if(!Find(h.centre,h.radius,true,&found) || !found.known)return;
    const BlastGround* g=&found;
    EjectaPuffs(h,*g);
    const double s=blast::CubeRootYield(h.radius);
    if(!blastfx::HasThermal(s*s*s) || g->offset<-0.5f*static_cast<float>(s))return;   // a deep charge makes no fireball
    if(thermals.size()>=kMostThermals)thermals.erase(thermals.begin());
    Thermal th{{g->ground[0],g->ground[1],g->ground[2]},blastfx::FireballOf(s,blastfx::Charge::tnt),GameMs(),0,h.team,WeakRef(h.attacker)};
    thermals.push_back(std::move(th));
    Log("BLASTFX thermal: %.0f kg TNT, fireball %.1f m, rising at %.1f m/s",s*s*s,thermals.back().fire.radius,
        blastfx::ThermalAt(thermals.back().fire,0.0).rise);
}
}  // namespace

void BlastEffectsArea(const unsigned char* gdi) noexcept {
    if(ownHit>0 || !BlastWaveCaptures(gdi))return;
    Read r{};
    if(!ReadGdi(gdi,&r))return;
    if(!(r.radius>=kLeastRadius) || !std::isfinite(r.centre[0]+r.centre[1]+r.centre[2]+r.radius+r.damage))return;
    // The attacker's weak count taken now, while the GDI's own reference holds its control block.
    Heard h{{r.centre[0],r.centre[1],r.centre[2]},r.radius,r.damage,r.team,WeakRef(r.attacker),GameFrame()};
    AcquireSRWLockExclusive(&heardLock);
    bool twice=false;
    for(const Heard& o:heard)twice=twice || (o.frame==h.frame && SameBlast(o.centre,o.radius,h.centre,h.radius));
    if(!twice && heard.size()<kMostHeard)heard.push_back(h);
    ReleaseSRWLockExclusive(&heardLock);
}

bool BlastModelOwnsCrater(const unsigned char* gdi) noexcept {
    if(ownHit>0 || !BlastWaveCaptures(gdi))return false;
    __try { return At<float>(gdi,kGdiRadius)>=kLeastRadius; } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool BlastModelCrater(const float centre[3],float stockRadius,BlastGround* out) noexcept {
    if(!centre || !out || !(stockRadius>0.0f))return false;
    BlastGround g;
    if(!Find(centre,stockRadius,true,&g) || !g.known)return false;
    *out=g;
    return true;
}

blast::PropagationSample BlastGroundCoupled(const float centre[3],float stockRadius,float range,blast::PropagationSample s) noexcept {
    BlastGround g;
    if(!Find(centre,stockRadius,true,&g) || !g.known || !(g.airFraction<1.0f))return s;
    return blastfx::CoupledSample(s,range,stockRadius,g.airFraction);
}

bool BlastModelJudgesParts(const unsigned char* gdi) noexcept { return BlastModelOwnsCrater(gdi); }

bool BlastModelBreaksPart(const float centre[3],float stockRadius,float range,const float lo[3],const float hi[3],float mass) noexcept {
    BlastGround g;   // the settle's: the wave's probe (none: the whole air blast)
    const double fraction=Find(centre,stockRadius,false,&g) && g.known ? g.airFraction : 1.0;
    return blastfx::PartBreaksAt(range,stockRadius,fraction,blastfx::PartThickness(lo,hi,mass));
}

void BlastEffectsTick() noexcept {
    if(!areaChecked){areaChecked=true;areaOk=Matches(kAreaDamage,kAreaDamagePrint,sizeof(kAreaDamagePrint));
        if(!areaOk)Log("BLASTFX the area damage 0x%X is not as read: ejecta blocks hit nothing",kAreaDamage);}
    std::vector<Heard> now;
    AcquireSRWLockExclusive(&heardLock);
    now.swap(heard);
    ReleaseSRWLockExclusive(&heardLock);
    if(!gravity::Ready()){blocks.clear();thermals.clear();ClearProbes();return;}
    for(const Heard& h:now)Start(h);

    const ULONGLONG ms=GameMs();
    for(std::size_t i=0;i<blocks.size();) {
        if(ms<blocks[i].due){++i;continue;}
        Block b=std::move(blocks[i]);
        blocks.erase(blocks.begin()+static_cast<std::ptrdiff_t>(i));
        // its landing on the ground actually there
        const float a[3]={b.at[0],b.at[1]+20.0f,b.at[2]},z[3]={b.at[0],b.at[1]-20.0f,b.at[2]};
        float hit[3];
        if(MapFixedRay(a,z,hit)>=0.0f)b.at[1]=hit[1]+0.3f;
        BlockHit(b);
    }
    for(std::size_t i=0;i<thermals.size();) {
        Thermal& th=thermals[i];
        const double age=static_cast<double>(ms-th.born)*0.001;
        const blastfx::Thermal s=blastfx::ThermalAt(th.fire,age);
        if(age>blastfx::kThermalSeconds || s.rise<kThermalLeastRise) {
            thermals.erase(thermals.begin()+static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if(ms>=th.next) {
            const double dt=th.next ? static_cast<double>(ms-th.next+kThermalStepMs)*0.001 : kThermalStepMs*0.001;
            th.next=ms+kThermalStepMs;
            ThermalPuffs(th,s,age);
            ThermalPush(th,s,(std::min)(dt,0.5));
        }
        ++i;
    }
}

void ResetBlastEffects() noexcept {
    AcquireSRWLockExclusive(&heardLock);
    heard.clear();
    ReleaseSRWLockExclusive(&heardLock);
    blocks.clear();
    thermals.clear();
    ClearProbes();
}
}  // namespace crew
