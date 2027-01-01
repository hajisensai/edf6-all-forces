// Single-thread experiment. Observe once after the 0x1197A0B recording
// join instead of taking ownership of either native particle writer.
// Both 0x302960 and particle_ring::Prepare end before this window opens.
#include "picture_effects.h"
#include "picture_effects_batch.h"
#include "picture_rounds.h"
#include "picture_camera.h"
#include "picture_shadow.h"
#include "snapshot_capture.h"
#include "snapshot_feed.h"
#include "frame_pacing.h"
#include "gpufx/gpufx.h"
#include "config.h"
#include "edf_layout.h"
#include "objref.h"
#include "plugin_log.h"
#include <atomic>
#include <new>

namespace crew::picture {
namespace {
using Byte=unsigned char;
using effects::U64;
using effects::Emitter;
constexpr unsigned type=0x17A8F88,renderTable=0x17A8F70;
constexpr unsigned receiver=0x130,coreAt=receiver+0x70,worldAt=receiver+0x2B0;
static_assert(coreAt+sizeof(Emitter)==worldAt);
constexpr std::size_t maxObjects=65536,maxRows=65536;

struct Code {unsigned start,length,hash;};
constexpr Code signatures[]={
    {0x301136,0x47,0x7275A4B4u},  // object, receiver and core
    {0x302420,0x1D0,0xFF762561u}, // standalone draw
    {0x3033A0,0x4B,0x864AA58Au},  // matrix and receiver before the replaceable prepare call
    {0x302960,0x3A4,0x39BE47C6u},
    {0x302FF4,0xFA,0x1DFB5EC2u},
    {0x3025F0,0x65,0x9774237Fu},
};
bool Layout() noexcept {
    if(!image || !gpufx::OwnsParticleDraw())return false;
    __try {
        if(At<const void*>(image,type+24)!=image+0x3025F0)return false;
        for(const auto& f:signatures) {
            unsigned hash=2166136261u;
            for(unsigned i=0;i<f.length;++i)hash=(hash^image[f.start+i])*16777619u;
            if(hash!=f.hash)return false;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}

struct Holder {
    WeakRef owner;  // retains the control identity only, never read on the render thread
    effects::Track rows;
};
struct Group {
    std::vector<Holder> holders;
    edf::HashIndex<const void*> byCore;
    void Clear() noexcept {holders.clear();byCore.Clear();}
};
struct Storage {
    Group groups[2];
    unsigned current=0;
    std::uint32_t epoch=0;
    U64 fence=0;
    bool pending=false,discard=false;
    void Clear() noexcept {
        for(auto& group:groups)group.Clear();
        epoch=0;pending=discard=false;
    }
};
struct Totals {
    U64 observed=0,bound=0,rows=0,mismatch=0,skipped=0,frames=0,eligible=0,unpublished=0;
    bool logged=false;
} totals;
Storage* data=nullptr;
bool installed=false,active=false,blocked=false;
std::atomic<std::uint32_t> published{0};
std::atomic<U64> batches{0},changed{0};
SRWLOCK access=SRWLOCK_INIT;

bool Source(const Emitter& e,const Byte* actor) noexcept {
    if(!particle_ring::Ring(e) || !e.count || !e.out || !e.written || e.written>e.count ||
       e.written>e.room || reinterpret_cast<std::uintptr_t>(e.out)%16)return false;
    const auto a=e.capacity*sizeof(particle_ring::Entry),b=e.written*sizeof(particle_ring::Snapshot);
    return particle_ring::Separate(actor,worldAt+64,e.entries,a) &&
           particle_ring::Separate(actor,worldAt+64,e.out,b) &&
           edf::Readable(e.entries,a) && edf::Readable(e.out,b);
}
bool Collect(bool fresh) {
    auto& s=*data;
    if(s.pending || s.epoch)return false;
    const auto& view=snapshot::feed::View();
    const auto* system=snapshot::CaptureSystem();
    const auto window=effects::Window::Borrow(view,Epoch());
    if(!window.epoch || !system || system!=RecordSystem() || view.starved || !gpufx::OwnsParticleDraw() ||
       !edf::Readable(system,0xCE4) || At<std::uint32_t>(system,0xCE0)!=window.tick) {
        s.Clear();return true;
    }
    const auto count=At<U64>(system,0x438);
    const auto list=At<const Byte* const*>(system,0x428);
    if(count>maxObjects || (count && (!list || !edf::Readable(list,count*sizeof(*list)))))return false;
    auto& before=s.groups[s.current];
    auto& group=s.groups[s.current^1];
    group.Clear();
    std::size_t budget=maxRows;
    const auto step=WindowStep();
    for(U64 i=0;i<count;++i) {
        const auto* actor=list[i];
        if(!actor || At<const void*>(actor,0)!=image+type)continue;
        ++totals.observed;
        if(reinterpret_cast<std::uintptr_t>(actor)%16 || !edf::Readable(actor,worldAt+64) ||
           At<const void*>(actor,receiver)!=image+renderTable || At<const void*>(actor,edf::kSelf)!=actor ||
           !objref::Exists(ObjRef::Of(actor))) {++totals.skipped;continue;}
        const auto& e=*reinterpret_cast<const Emitter*>(actor+coreAt);
        if(!e.count || !e.written || e.count>budget) {++totals.skipped;continue;}
        if(!Source(e,actor)) {++totals.mismatch;continue;}
        if(group.byCore.Find(&e)>=0)return false;  // no ambiguous owner
        auto& holder=group.holders.emplace_back();
        const auto previous=before.byCore.Find(&e);
        if(previous>=0 && before.holders[previous].owner.Is(actor))
            holder=std::move(before.holders[previous]);
        else holder.owner=ObjRef::Of(actor);
        const auto* matrix=reinterpret_cast<const float*>(actor+worldAt);
        if(!holder.owner || !holder.rows.Bind(e,matrix,window,step,fresh)) {
            group.holders.pop_back();++totals.mismatch;continue;
        }
        group.byCore.Set(&e,static_cast<int>(group.holders.size()-1));
        ++totals.bound;totals.rows+=e.written;budget-=e.count;
    }
    before.Clear();
    s.current^=1;s.epoch=window.epoch;
    return true;
}
bool CollectSafe(bool fresh) noexcept {
    try {return Collect(fresh);}
    catch(const std::bad_alloc&) {return false;}
}
void Stop(const char* why) noexcept {
    if(blocked)return;
    blocked=true;active=false;
    ResetParticles();
    Log("PICTURE particleSubset partial=1 refused=%s",why);
}
void Bind(bool fresh) noexcept {
    if(!active || !Now().rounds)return;
    __try {
        if(CollectSafe(fresh))return;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Stop("invalid_input");return;
    }
    Stop("recording");
}
} // namespace

void InstallParticleWindow() noexcept {
    if(!installed)installed=AtWindow(&Bind);
}
void SelectParticleWindow(bool requested) noexcept {
    if(!active && !requested)return;
    const auto& c=Cfg();
    const bool enable=installed && !blocked && requested && c.gpuFx && c.gpuFxNative==1;
    if(active==enable)return;
    if(!enable) {active=false;ResetParticles();return;}
    if(!Layout()) {Stop("layout_or_draw_owner");return;}
    if(!data)data=new(std::nothrow) Storage;
    if(!data) {Stop("storage");return;}
    active=true;
    Log("PICTURE particleSubset partial=1 standalone=1 mode=1 weather=0 lines=0 thread=0");
}
void ProjectParticles(float alpha) noexcept {
    if(!active || !data->epoch)return;
    auto& s=*data;
    if(s.pending) {Stop("duplicate_projection");return;}
    const PictureCamera* cameras=nullptr;
    const auto n=PictureCameras(&cameras);
    if(!n || !cameras || !RoundsPublished(s.epoch) || !gpufx::OwnsParticleDraw()) {
        ++totals.unpublished;s.Clear();return;
    }
    for(unsigned i=0;i<n;++i)if(cameras[i].foreign || cameras[i].cut)alpha=1.f;
    if(!RenderFencesPassed(s.fence)){Stop("publication");return;}
    unsigned moved=0;
    for(auto& holder:s.groups[s.current].holders)moved+=holder.rows.Project(s.epoch,alpha);
    totals.eligible+=moved;
    if(!moved)return;
    s.pending=true;
    published.store(s.epoch,std::memory_order_release);
}
void ApplyParticleWindow(int mode,bool standalone,const void* core,const void* recorded,
                         U64 live,U64 count,const float* world,gpufx::Instance* out,int accepted) noexcept {
    const auto epoch=published.load(std::memory_order_acquire);
    if(!epoch || !effects::FullTakeover(mode,standalone,count,accepted) ||
       !TryAcquireSRWLockShared(&access))return;
    if(epoch==published.load(std::memory_order_acquire) && RoundsPublished(epoch)) {
        const auto& group=data->groups[data->current];
        const int i=group.byCore.Find(core);
        if(i>=0) {
            const auto applied=group.holders[i].rows.Apply(epoch,{core,recorded,live,count,world,out});
            if(applied){++batches;changed+=applied;}
        }
    }
    ReleaseSRWLockShared(&access);
}
void FinishParticles() noexcept {
    if(!data || !data->epoch)return;
    auto& s=*data;
    published.store(0,std::memory_order_release);
    U64 finished=0;
    if(s.pending && (!RenderFencesPassed(finished) || s.fence==finished)) {Stop("missing_fence");return;}
    if(!TryAcquireSRWLockExclusive(&access)){Stop("reader_active");return;}
    if(s.discard)s.Clear();
    else {
        for(auto& holder:s.groups[s.current].holders)holder.rows.Retire();
        s.pending=false;s.epoch=0;
    }
    ReleaseSRWLockExclusive(&access);
    if(!active)return;
    ++totals.frames;
    const bool first=!totals.logged && batches.load()!=0;
    if(first)totals.logged=true;
    if(Cfg().debug && (totals.frames==1 || !(totals.frames%120) || first))
        Log("PICTURE particleSubset partial=1 frames=%llu seen=%llu bound=%llu rows=%llu mismatch=%llu "
            "skipped=%llu unpublished=%llu eligible=%llu batches=%llu changed=%llu",
            totals.frames,totals.observed,totals.bound,totals.rows,totals.mismatch,totals.skipped,
            totals.unpublished,totals.eligible,batches.load(),changed.load());
}
void ResetParticles() noexcept {
    if(!data)return;
    published.store(0,std::memory_order_release);
    if(data->pending)data->discard=true;
    else data->Clear();
    totals={};batches=0;changed=0;
}
} // namespace crew::picture
