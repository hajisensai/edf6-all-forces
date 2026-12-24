// Attack beams, not sights. EDF.dll 0x678CCB46. Every machine sees its own native
// rounds, including replayed shots, enemy factories, IFCs and EDF4.1 conversions.
// Factory::Create slot 2 gets the final InitParam. 0x119429A sets +8 to the launch
// matrix; 0x11942AD sets +20 to the output shared_ptr, read at 0x11942C9. The
// return register is *not* the new object (e.g. 0x2538A0). Bullet ctor 0x22E9C0
// copies +30 onward into the core, +38/+40 is its owner, 0x697775 sets +70 to the
// muzzle record. 0x231D97..0x231E04 use row 2 as forward, row 3 as position.
// Only the umbra secondary base's Draw is filtered, never Update, OnSyncRender,
// the hit factory, a sight or a homing round. A disabled/broken GPU path leaves
// the stock draw in place. No change to the life, damage or replication of a round.
#include "continuous_laser.h"
#include "continuous_laser_logic.h"
#include "config.h"
#include "edf_layout.h"
#include "edf/patch.h"
#include "edf/weapon.h"
#include <utility>
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_shapes.h"
#include "heli.h"
#include "origin_shift.h"
#include "memory.h"
#include "plugin_log.h"
#include "step_fresh.h"
#include <Windows.h>
#include <atomic>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>

namespace crew {
namespace {
namespace cl=continuous;
constexpr unsigned kUmbra=0xE90;
struct Family {
    const char* name;
    unsigned factory,create,object,umbra,draw;
};
constexpr Family families[]={
    {"LaserBullet01",0x179FC60,0x251930,0x179FCB0,0x179FD58,0x252E10},
    {"LaserBullet01EX",0x179FE18,0x253830,0x179FEB8,0x179FF60,0x252E10},
    {"LaserBullet01EX_BreakBuilding",0x179FE58,0x2538A0,0x179FF78,0x17A0020,0x252E10},
    {"LaserBullet02",0x17A0048,0x253D40,0x17A00B0,0x17A0158,0x254980},
    {"LaserBullet03",0x17A0238,0x2554E0,0x17A0278,0x17A0320,0x255EA0},
    {"BeamBullet01",0x179F7C8,0x24BF70,0x179F818,0x179F8C0,0x24D030},
    {"EfsExposureBullet",0x179ECA8,0x2409E0,0x179ED48,0x179EDF0,0x243C90}
};
using CreateFn=void(__fastcall*)(void*,const unsigned char*);
using DrawFn=void(__fastcall*)(unsigned char*,void*,int,const void*);
SRWLOCK streamLock=SRWLOCK_INIT;
std::unique_ptr<cl::Tracks> tracks;   // heap from first pulse (plugin_image_size_guard: ~0.28 MB)
thread_local cl::Step publishedRevision=0;
struct Visible { cl::Stream stream;cl::Clip clip; };
struct Batch {
    // Draw hooks can see objects created after the game thread published this
    // view, even in the same simulation step. Only suppress published tags.
    cl::Step revision=0;
    Visible beams[cl::kStreams]{};
    unsigned count=0;
    cl::Step step=0;
};
Batch pending,shown;
SRWLOCK batchLock=SRWLOCK_INIT;
// The room's origin moved: each beam's last pulse with it, or the next pulse is not matched to it.
OriginShiftHook originShift([](const float* off) noexcept {
    AcquireSRWLockExclusive(&streamLock);
    if(tracks)for(auto& s:tracks->streams)if(s.last.at)AddOffset(s.last.pos,off);
    ReleaseSRWLockExclusive(&streamLock);
});
std::atomic<bool> live{false};
std::atomic<unsigned> sceneEpoch{1};
thread_local unsigned proofEpoch=0;
thread_local cl::ViewProof proof{};
thread_local const void* world=nullptr;
thread_local bool suppress=false;
thread_local bool drawing=false;
thread_local cl::Step viewStep=0;

bool Enabled() noexcept {
    const auto& cfg=Cfg();
    return live.load(std::memory_order_acquire) && cfg.enabled && cfg.gpuFx && cfg.continuousLaser;
}

bool ReadPulse(const Family& f,const unsigned char* info,cl::Pulse& p) noexcept {
    __try {
        if(!info || !Readable(info,0xE0))return false;
        const auto pair=At<const unsigned char*>(info,0x20);
        const auto matrix=At<const float*>(info,8);
        if(!pair || !Readable(pair,16) || !matrix || !Readable(matrix,64))return false;
        const auto object=At<const unsigned char*>(pair,0);
        if(!object || !Readable(object,kUmbra+8) || At<const void*>(object,0)!=image+f.object ||
           At<const void*>(object,kUmbra)!=image+f.umbra)return false;
        p.object=reinterpret_cast<std::uintptr_t>(object);
        p.control=At<std::uintptr_t>(pair,8);
        p.at=stepfresh::Now();
        p.source.owner=At<std::uintptr_t>(info,0x38);
        p.source.control=At<std::uintptr_t>(info,0x40);
        p.source.family=f.object;
        p.source.port=At<std::uintptr_t>(info,0x70);
        const auto* firing=laserShot.weapon;
        p.source.weapon=reinterpret_cast<std::uintptr_t>(firing);
        if(firing && Readable(firing,edf::kMuzzleCount+8)) {
            p.source.weaponControl=At<std::uintptr_t>(firing,kSelfCtrl);
            const auto count=At<std::uint64_t>(firing,edf::kMuzzleCount);
            if(count)p.source.muzzle=static_cast<unsigned>(laserShot.muzzle%count);
        }
        p.speed=At<float>(info,0x94);
        p.life=At<int>(info,0x98);
        p.size=At<float>(info,0xC0);
        // Keep a zero-damage targeting light (e.g. the carrier's telegraph) native.
        if(!(At<float>(info,0x9C)>0.f))p.size=0.f;
        std::memcpy(p.rgb,info+0xD0,12);
        std::memcpy(p.pos,matrix+12,12);
        std::memcpy(p.axis,matrix+8,12);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("CONTINUOUS LASER invalid %s creation data",f.name);
        return false;
    }
}

template<std::size_t I>
void __fastcall Create(void* factory,const unsigned char* info) {
    const auto& f=families[I];
    reinterpret_cast<CreateFn>(image+f.create)(factory,info);
    if(!Enabled())return;
    cl::Pulse p{};
    if(!ReadPulse(f,info,p))return;
    AcquireSRWLockExclusive(&streamLock);
    if(!tracks)tracks.reset(new(std::nothrow) cl::Tracks());
    if(tracks)tracks->Add(p);
    ReleaseSRWLockExclusive(&streamLock);
}

template<std::size_t I>
void __fastcall Draw(unsigned char* self,void* ctx,int pass,const void* view) {
    if(suppress && world==view && self) {
        // Only touch the object the engine itself is drawing. The retained handles
        // are comparison values, never followed across frames.
        const auto* bullet=self-kUmbra;
        const auto object=reinterpret_cast<std::uintptr_t>(bullet);
        const auto ctrl=At<std::uintptr_t>(bullet,kSelfCtrl);
        AcquireSRWLockShared(&streamLock);
        const bool hide=tracks && tracks->Hidden(object,ctrl,viewStep,publishedRevision);
        ReleaseSRWLockShared(&streamLock);
        if(hide)return;
    }
    reinterpret_cast<DrawFn>(image+families[I].draw)(self,ctx,pass,view);
}

template<std::size_t I>
bool Hook() noexcept {
    const auto& f=families[I];
    void** const factory=reinterpret_cast<void**>(image+f.factory+16);
    void** const draw=reinterpret_cast<void**>(image+f.umbra+8);
    if(!Readable(factory,8) || !Readable(draw,8) || *factory!=image+f.create || *draw!=image+f.draw ||
       !PatchVtableSlot(draw,image+f.draw,reinterpret_cast<void*>(&Draw<I>)) ||
       !PatchVtableSlot(factory,image+f.create,reinterpret_cast<void*>(&Create<I>))) {
        Log("HOOK CONTINUOUS LASER refused %s: factory or draw differs",f.name);
        return false;
    }
    return true;
}

template<std::size_t... I>
bool Hooks(std::index_sequence<I...>) noexcept { return (Hook<I>() && ...); }

void Emit(const Visible& v,const void* view,cl::Step now,std::vector<gpufx::ShapePrim>& out) {
    namespace fx=gpufx::shapes;
    const auto& p=v.stream.last;
    fx::Beam b{};
    std::memcpy(b.from,p.pos,12);
    std::memcpy(b.to,v.clip.end,12);
    if(p.source.weapon) {
        const auto* weapon=reinterpret_cast<const unsigned char*>(p.source.weapon);
        ContinuousLaserMuzzle(view,weapon,reinterpret_cast<const void*>(p.source.weaponControl),p.source.muzzle,b.from);
    }
    b.radius=std::clamp(p.size*0.72f,0.075f,32.f);
    b.soft=std::clamp(b.radius*0.12f,0.01f,0.4f);
    b.farFade=v.clip.contact ? 0.f : 0.07f;
    b.coreWidth=0.21f;
    b.flicker=0.045f;
    b.intensity=2.65f;
    b.seed=v.stream.seed;
    const float peak=(std::max)({p.rgb[0],p.rgb[1],p.rgb[2],0.01f});
    for(int i=0;i<3;++i) {
        b.color[i]=std::clamp(p.rgb[i]/peak,0.f,1.f);
        b.core[i]=0.48f+0.52f*b.color[i];
    }
    const float age=static_cast<float>(now%3600)/60.f;
    fx::EmitBeam(b,age,1.f,out);
    fx::GlowSphere glow{};
    std::memcpy(glow.color,b.color,12);
    std::memcpy(glow.core,b.core,12);
    glow.soft=b.soft;
    glow.radius=b.radius*1.35f;
    glow.intensity=1.2f;
    glow.hardness=0.13f;
    std::memcpy(glow.center,b.from,12);
    fx::EmitGlow(glow,age,1.f,out);
    if(v.clip.contact) {
        glow.radius=b.radius*2.6f;
        glow.intensity=2.8f;
        for(int j=0;j<3;++j)glow.center[j]=b.to[j]-b.soft*p.axis[j];
        fx::EmitGlow(glow,age,1.f,out);
    }
}
}  // namespace

bool InstallContinuousLaser() noexcept {
    constexpr unsigned char outPair[]={0x49,0x89,0x41,0x20,0xFF,0x81,0xB0,0x0C,0,0,0x49,0x8B,0,0x49,0x8B,0xD1,
                                       0x49,0x8B,0xC8,0xFF,0x50,0x10};
    constexpr unsigned char rows[]={0x0F,0x10,0x45,0x20,0x0F,0x11,0x83,0x70,0x0B,0,0,0x0F,0x10,0x4D,0x30,
                                    0x0F,0x11,0x8B,0x80,0x0B,0,0};
    const bool ok=Matches(0x11942AD,outPair,sizeof(outPair)) && Matches(0x231DAD,rows,sizeof(rows)) &&
                  Hooks(std::make_index_sequence<std::size(families)>{});
    live.store(ok,std::memory_order_release);
    Log("HOOK CONTINUOUS LASER %s (seven classes, attack visuals only)",ok ? "ready" : "REFUSED");
    return ok;
}
void ResetContinuousLaser() noexcept {
    AcquireSRWLockExclusive(&streamLock);
    if(tracks) {
        for(auto& s:tracks->streams)s=cl::Stream{};
        for(auto& t:tracks->tags)t=cl::Tag{};
        tracks->sequence=0;
    }
    ReleaseSRWLockExclusive(&streamLock);
    AcquireSRWLockExclusive(&batchLock);
    shown.count=0;shown.step=0;
    ReleaseSRWLockExclusive(&batchLock);
    sceneEpoch.fetch_add(1,std::memory_order_release);
}

// The map query belongs on the game thread, outside the hook/renderer locks.
// A miss gets a feathered end. Unit hits keep the native hit effect and depth test.
void TickContinuousLaser() noexcept {
    if(!Enabled())return;
    const auto step=stepfresh::Now();
    pending.step=step;pending.count=0;
    AcquireSRWLockShared(&streamLock);
    if(tracks) {
        pending.revision=tracks->revision;
        for(const auto& s:tracks->streams)
            if(cl::Current(s,step))pending.beams[pending.count++].stream=s;
    } else {
        pending.revision=0;
    }
    ReleaseSRWLockShared(&streamLock);
    for(unsigned i=0;i<pending.count;++i) {
        auto& b=pending.beams[i];
        const auto& p=b.stream.last;
        b.clip=cl::Extent(p);
        float hit[3]{};
        if(MapRay(p.pos,b.clip.end,hit)>=0.f && std::isfinite(hit[0]+hit[1]+hit[2])) {
            std::memcpy(b.clip.end,hit,12);
            b.clip.contact=true;
        }
        const float peak=(std::max)({p.rgb[0],p.rgb[1],p.rgb[2],0.01f});
        const float col[3]={std::clamp(p.rgb[0]/peak,0.f,1.f)*2.4f,
                            std::clamp(p.rgb[1]/peak,0.f,1.f)*2.4f,
                            std::clamp(p.rgb[2]/peak,0.f,1.f)*2.4f};
        const float baseRad=std::clamp(p.size*4.0f,6.0f,24.0f);
        const std::uint64_t baseTag=0x4C53000000000000ull|(static_cast<std::uint64_t>(b.stream.seed)<<1);
        gpufx::QueueLight(p.pos,baseRad,col,0.065f,3,baseTag);
        if(b.clip.contact)gpufx::QueueLight(b.clip.end,std::clamp(baseRad*1.4f,8.0f,34.0f),col,0.065f,3,baseTag|1ull);
    }
    AcquireSRWLockExclusive(&batchLock);
    shown.count=pending.count;shown.step=step;shown.revision=pending.revision;
    std::copy_n(pending.beams,pending.count,shown.beams);
    ReleaseSRWLockExclusive(&batchLock);
}

namespace {
thread_local Batch viewport{};
}
void BeginContinuousLaserView(const continuous::ViewKey& key,bool enabled) noexcept {
    const auto epoch=sceneEpoch.load(std::memory_order_acquire);
    if(proofEpoch!=epoch){proof=cl::ViewProof{};proofEpoch=epoch;}
    const bool ready=proof.Begin(key);
    world=key.camera;
    drawing=enabled && proof.active && Enabled();
    suppress=false;
    if(!drawing)return;
    viewStep=stepfresh::Now();
    AcquireSRWLockShared(&batchLock);
    publishedRevision=shown.revision;
    viewport.step=shown.step;
    viewport.count=shown.count;
    std::copy_n(shown.beams,shown.count,viewport.beams);
    ReleaseSRWLockShared(&batchLock);
    drawing=stepfresh::Fresh(viewport.step,viewStep,stepfresh::kEveryStep);
    suppress=drawing && ready;
}
void EndContinuousLaserView() noexcept { suppress=false; }
void AppendContinuousLasers(const void* view,std::vector<gpufx::ShapePrim>& out) {
    if(!drawing || view!=world)return;
    for(unsigned i=0;i<viewport.count;++i)Emit(viewport.beams[i],view,viewport.step,out);
}
void ContinuousLaserDrawResult(bool submitted,bool idle) noexcept {
    proof.End(drawing && viewport.count>0 && submitted,drawing && viewport.count==0 && idle);
    suppress=false;drawing=false;world=nullptr;viewport.count=0;
}
}  // namespace crew
