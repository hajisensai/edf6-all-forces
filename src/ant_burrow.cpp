// InsectBase updates the cling controller at 0x4A9238. The following
// 0x6DAA30 derives the actor matrix from the controller centre and radius.
// Move the existing body at that boundary; never remove or recreate an ant.
#include "ant_burrow.h"
#include "ant_surface.h"
#include "bay_rounds.h"
#include "gravity.h"
#include "gpufx/gpufx_shapes.h"
#include "config.h"
#include "edf_layout.h"
#include "gpufx/gpufx.h"
#include "heli.h"
#include "ifc_model.h"
#include "memory.h"
#include "objref.h"
#include "online_authority.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "pvp.h"
#include "scene.h"
#include "step_fresh.h"
#include "terrain_destruct.h"
#include <atomic>

namespace crew {
namespace {
using namespace burrow;
constexpr unsigned kAntTable=0x17BB798,kCling=0xE00,kUpdate=0x6DB200;
constexpr unsigned kActive=0x17E720,kPositionFn=0x11B1A00;
constexpr unsigned kCount=12;
struct Actor { WeakRef owner; Route route{}; float radius=0; };
struct Pose { ObjRef identity{}; float center[4]{}; DigPose motion{}; float radius=0; };
struct Frame { Pose poses[kCount]{}; unsigned count=0; stepfresh::Step stamp=0; };
struct Cooldown { WeakRef owner; stepfresh::Step until=0; };
Actor actors[kCount];
Debris debris;
// Frame data are immutable while the renderer owns a reference.
std::shared_ptr<scars::Patch> streamed[3];
std::shared_ptr<const scars::Patch> visible;
bool debrisPublished=false;
void PublishDebris() {
    if(!debris.live && !debrisPublished)return;
    std::shared_ptr<const scars::Patch> ready;
    if(debris.live) {
        for(auto& patch:streamed) {
            if(!patch)patch=std::make_shared<scars::Patch>();
            if(patch.use_count()!=1)continue;
            patch->vertices.clear();
            patch->lo.fill(1e8f);patch->hi.fill(-1e8f);
            patch->moving=true;
            debris.Step(*patch);
            if(!patch->vertices.empty())ready=patch;
            break;
        }
    }
    debrisPublished=ready!=nullptr;
    std::atomic_store(&visible,ready);
}

Cooldown recent[128];
bool recentActive=false;
SRWLOCK lock=SRWLOCK_INIT;
Frame frame;
std::atomic<unsigned> activeBurrows{0};
bool installed=false;
stepfresh::Step scanned=0;
struct SgoKeyEntry { std::uint64_t q0=0,q1=0; std::uint16_t alt=0xFFFF; bool valid=false,hasAi=false,hard=false; };
SgoKeyEntry sgoKeyCache[32]{};

// The room's origin moved (origin_shift.h): the burrowing ants' routes, the clods in the air (their patches are made
// again each step) and the bodies' centres the controller hook puts.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Actor& a:actors)if(a.owner) {
        a.route.at.x+=off[0];a.route.at.y+=off[1];a.route.at.z+=off[2];
        a.route.surface+=off[1];
    }
    for(Fragment& f:debris.pool)if(f.extent!=0.f) {
        f.p.x+=off[0];f.p.y+=off[1];f.p.z+=off[2];
        f.ground+=off[1];
    }
    AcquireSRWLockExclusive(&lock);
    for(unsigned i=0;i<frame.count;++i)AddOffset(frame.poses[i].center,off);
    ReleaseSRWLockExclusive(&lock);
});

void PublishFrame(const Frame& next) noexcept {
    AcquireSRWLockExclusive(&lock);
    frame=next;
    ReleaseSRWLockExclusive(&lock);
    activeBurrows.store(next.count,std::memory_order_release);
}
// The second matrix in InsectBase slot 4 goes to the animation root
// (+0x1020). Keep the first matrix and network origin tied to the body.
thread_local Pose anim;
using MatrixFn=float*(__fastcall*)(unsigned char*,float*,bool,const float*,bool);
float* __fastcall RootMatrix(unsigned char* ctrl,float* out,bool offset,const float* orientation,bool local) noexcept {
    float* m=reinterpret_cast<MatrixFn>(image+0x6DAA30)(ctrl,out,offset,orientation,local);
    if(anim.identity && anim.identity.Is(ctrl-kCling))PoseBody(m,anim.motion,anim.radius);
    anim={};
    return m;
}
void __fastcall Cling(unsigned char* ctrl,float dt) noexcept {
    anim={};
    reinterpret_cast<void(__fastcall*)(void*,float)>(image+kUpdate)(ctrl,dt);
    if(!activeBurrows.load(std::memory_order_acquire))return;
    auto* ant=ctrl-kCling;
    if(At<const void*>(ant,0)!=image+kAntTable || ant[kDead])return;
    Pose next{};
    AcquireSRWLockShared(&lock);
    if(stepfresh::Fresh(frame.stamp))for(unsigned i=0;i<frame.count;++i)
        if(frame.poses[i].identity.Is(ant)){next=frame.poses[i];break;}
    ReleaseSRWLockShared(&lock);
    if(!next.identity)return;
    void* body=At<void*>(ctrl,0x10);
    if(!body || !reinterpret_cast<bool(__fastcall*)(void*)>(image+kActive)(body))return;
    reinterpret_cast<void(__fastcall*)(void*,const float*)>(image+kPositionFn)(body,next.center);
    std::memcpy(ctrl+0x20,next.center,12);
    anim=next;
}

bool HasKey(const unsigned char* obj,const wchar_t* key) noexcept {
    const auto* root=obj+0x100;
    const auto alt=ifcmodel::AlternativeOf(root);
    if(alt>=ifcmodel::kVariantAlternatives)return false;
    ifcmodel::Find query{key,-1};
    ifcmodel::Visitor(image,ifcmodel::kVariantFind,alt)(root,&query);
    return query.index>=0;
}

void QueryAntSgo(const unsigned char* obj,bool& hasAi,bool& hard) noexcept {
    const auto* root=obj+0x100;
    const auto alt=ifcmodel::AlternativeOf(root);
    if(alt>=ifcmodel::kVariantAlternatives){hasAi=hard=false;return;}
    const std::uint64_t q0=At<std::uint64_t>(root,0),q1=At<std::uint64_t>(root,8);
    const std::size_t idx=((q0>>4)^(q1*0x9E3779B97F4A7C15ull)^alt)&31u;
    auto& e=sgoKeyCache[idx];
    if(e.valid && e.q0==q0 && e.q1==q1 && e.alt==alt){hasAi=e.hasAi;hard=e.hard;return;}
    hasAi=HasKey(obj,L"ant_AiSetting");
    hard=hasAi && HasKey(obj,L"ant_ChangeModelParam") && HasKey(obj,L"ant_ex_AlwaysPartsBreak");
    e={q0,q1,alt,true,hasAi,hard};
}

int Survey(float x,float z,float& y) noexcept {
    float surface=0;
    if(!MapGroundNear(x,z,y,&surface,true))return -1;
    const int material=SurveyedSurfaceAt(x,z,surface);
    y=surface;
    return material;
}

struct SurfaceCell { int cx=0,cz=0,material=-1; float y=0.f; bool valid=false; };
struct Scan {
    unsigned starts=0,probes=0;
    stepfresh::Step step=0;
    bool stop=false;
    SurfaceCell cells[32]{};
    int CachedSurvey(float x,float z,float& y) noexcept {
        const int cx=static_cast<int>(std::floor(x*0.25f)),cz=static_cast<int>(std::floor(z*0.25f));
        const unsigned slot=(static_cast<unsigned>(cx)*31u+static_cast<unsigned>(cz)*17u)&31u;
        auto& c=cells[slot];
        if(c.valid && c.cx==cx && c.cz==cz && std::fabs(c.y-y)<1.0f) {
            y=c.y;return c.material;
        }
        ++probes;
        float sy=y;
        const int mat=Survey(x,z,sy);
        if(mat>=0){c={cx,cz,mat,sy,true};y=sy;}
        return mat;
    }
};
void Candidate(void* ctx,const void* object,const float*) noexcept {
    auto& scan=*static_cast<Scan*>(ctx);
    if(scan.stop || scan.starts>=2 || scan.probes>=24){scan.stop=true;return;}
    if(!object || At<const void*>(object,0)!=image+kAntTable)return;
    const auto* o=static_cast<const unsigned char*>(object);
    if(o[kDead] || At<int>(o,kTeam)!=1 || !o[kCling+0x70])return;
    const float radius=At<float>(o,kCling+0xB0);
    if(!(radius>.1f && radius<4.f))return;
    const auto* at=reinterpret_cast<const float*>(o+kCling+0x20);
    Point from{at[0],at[1]-radius,at[2]},target{player.pos[0],player.pos[1],player.pos[2]};
    const float dx=target.x-from.x,dz=target.z-from.z,d2=dx*dx+dz*dz;
    if(!(d2>16.f*16.f && d2<125.f*125.f) || !(std::fabs(target.y-from.y)<24.5f))return;
    if(!OnlineRunsHere(o))return;
    Actor* freeSlot=nullptr;
    for(auto& a:actors) {
        if(a.owner.Is(o))return;
        if(!a.owner)freeSlot=&a;
    }
    if(!freeSlot){scan.stop=true;return;}
    if(recentActive) {
        for(auto& c:recent)if(c.until>scan.step && c.owner.Is(o))return;
    }
    bool hasAi=false,hard=false;
    QueryAntSgo(o,hasAi,hard);
    if(!hasAi)return;
    const float startY=from.y;
    const int material=scan.CachedSurvey(from.x,from.z,from.y);
    if(material<0 || !(std::fabs(startY-from.y)<.5f))return;
    if(!Start(freeSlot->route,from,target,radius,material,hard))return;
    freeSlot->owner=ObjRef::Of(o);
    if(!freeSlot->owner)return;
    freeSlot->radius=radius;
    if(Cfg().debug)Log("ANT BURROW enter radius=%.2f material=%d hard=%d at %.1f %.1f %.1f",radius,material,hard,from.x,from.y,from.z);
    ++scan.starts;
    if(scan.starts>=2)scan.stop=true;
}

void SurfaceTrace(const Actor& a,Phase before) noexcept {
    const auto& r=a.route;
    const float pos[]={r.at.x,r.surface,r.at.z};
    const bool entry=before==Phase::entering && r.phase==Phase::moving;
    const bool warn=before==Phase::moving && r.phase==Phase::warning;
    const bool breach=before==Phase::warning && r.phase==Phase::rising;
    const float width=(std::max)(2.8f,2.2f*a.radius);
    if(breach) {
        const float under[]={pos[0],pos[1]-1.f,pos[2]};
        const int moved=gravity::Radial(under,width+2.f,12.f,a.owner.Obj(),1.f,false,::gravmath::kRadialAll);
        if(moved) {
            TerrainIgnoreBlast(pos);
            ImpactDamage(a.owner.Obj(),pos,35.f,width);
        }
        if(Cfg().debug)Log("ANT BURROW breach surface=%d moved=%d at %.1f %.1f %.1f",r.material,moved,pos[0],pos[1],pos[2]);
    }
    if(!Cfg().antBurrowGround)return;
    const bool hard=r.material==plume::kConcrete || r.material==plume::kPaving;
    const unsigned seed=static_cast<unsigned>(stepfresh::Now())^static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(a.owner.Obj()));
    if(warn) {
        gpufx::shapes::GroundCrack crack{};
        std::memcpy(crack.center,pos,sizeof(pos));
        crack.radius=width*1.4f;crack.cells=hard ? 4.f : 7.f;crack.thickness=1.2f;
        crack.crackWidth=hard ? .09f : .055f;crack.intensity=0.f;crack.scorch=.95f;
        crack.seed=seed;crack.env={3.f,.55f,.8f};
        gpufx::shapes::Spawn(crack);
    }
    if(Cfg().terrainDestruction) {
        if(entry || breach)TerrainMeltAt(pos,width,width*.72f,true,false,hard && r.hard,true);
        // Each stamp overlaps the previous one. Editing grid samples is
        // independent of the draw rate; no per-frame mesh rebuild for dust.
        else if(r.phase==Phase::moving && r.phaseStep%8==0)TerrainMeltAt(pos,4.6f,.64f,false,true,hard && r.hard);
        else if(r.phase==Phase::warning && r.phaseStep%15==0)
            TerrainMeltAt(pos,width,.25f+.75f*(r.phaseStep/60.f),false,true,hard && r.hard);
    }
    if(entry || breach || (r.phase==Phase::entering && r.phaseStep%7==1) ||
       (r.phase==Phase::warning && r.phaseStep%12==9))
        debris.Spray({pos[0],pos[1],pos[2]},width,hard,seed,entry || breach);
    if(entry || breach || r.ticks%4==0) {
        const float up[]={0,1,0},flow[]={r.dx,-1,r.dz};
        const float power=entry || breach ? 1.5f : r.phase==Phase::warning ? 1.f : .35f;
        gpufx::GpuFxQueueJetWash(pos,up,flow,width,power,295.f,r.material);
    }
}
} // namespace

bool InstallAntBurrow() noexcept {
    const unsigned char position[]={0x40,0x55,0x48,0x83,0xEC,0x70,0x48,0x8D,0x6C,0x24,0x40,0x48,0x83,0xE5,0xE0};
    const unsigned char readCenter[]={0xE8,0x14,0x63,0xAD,0,0x0F,0x10,0,0x0F,0x11,0x43,0x20};
    const unsigned char active[]={0xE8,0xB6,0x34,0xAA,0xFF};
    bool changed=false;
    installed=Matches(kPositionFn,position,sizeof(position)) && Matches(0x6DB297,readCenter,sizeof(readCenter)) &&
        Matches(0x6DB265,active,sizeof(active)) &&
        RedirectCall(image+0x4A9574,image+0x6DAA30,reinterpret_cast<void*>(&RootMatrix),changed) &&
        RedirectCall(image+0x4A9238,image+kUpdate,reinterpret_cast<void*>(&Cling),changed);
    Log("ANT BURROW controller %s",installed ? "ready" : "refused");
    return installed;
}
void ResetAntBurrow() noexcept {
    PublishFrame({});
    debris={};debrisPublished=true;PublishDebris();
    for(auto& a:actors)a.owner.Reset();
    for(auto& c:recent){c.owner.Reset();c.until=0;}
    recentActive=false;
    for(auto& e:sgoKeyCache)e={};
    scanned=0;
}
void TickAntBurrow() noexcept {
    if(!installed || !Cfg().enabled || !OnlineHostOnly())return;
    const auto now=stepfresh::Now();
    if(now>=scanned+20 && Cfg().antBurrow && player.at && GameMs()-player.at<500) {
        scanned=now;
        bool hasFree=false;
        for(const auto& a:actors)if(!a.owner){hasFree=true;break;}
        if(hasFree) {
            PvpStatus status{};
            if(!ReadPvpStatus(&status) || !status.enabled) {
                Scan scan{};scan.step=now;
                VisitEnemiesOfInBox(0,player.pos[0]-125.f,player.pos[2]-125.f,
                                    player.pos[0]+125.f,player.pos[2]+125.f,Candidate,&scan,&scan.stop);
            }
        }
    }
    Frame next{};
    next.stamp=now;
    for(auto& a:actors) {
        if(!a.owner)continue;
        if(!objref::Alive(a.owner) || At<const void*>(a.owner.obj,0)!=image+kAntTable || !OnlineRunsHere(a.owner.obj)) {
            a.owner.Reset();continue;
        }
        auto& r=a.route;
        if(!Cfg().antBurrow)r.phase=Phase::rising;
        const auto before=r.phase;
        Step(r,BurrowSurfaceAt);
        SurfaceTrace(a,before);
        next.poses[next.count++]={a.owner.Ref(),{r.at.x,r.at.y+a.radius,r.at.z,1.f},Digging(r,a.radius),a.radius};
        if(r.phase==Phase::done) {
            auto* oldest=&recent[0];
            for(auto& c:recent)if(c.until<oldest->until)oldest=&c;
            *oldest={a.owner,now+900};
            recentActive=true;
            a.owner.Reset();
        }
    }
    if(next.count>0 || activeBurrows.load(std::memory_order_relaxed)>0)PublishFrame(next);
    PublishDebris();
}
void VisibleAntDebris(const scars::Frustum& view,scars::Visible& out) {
    auto patch=std::atomic_load(&visible);
    if(patch && view.Contains(*patch))out.push_back(std::move(patch));
}
} // namespace crew
