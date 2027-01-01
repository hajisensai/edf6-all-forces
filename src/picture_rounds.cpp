// Only the nine statically audited draw implementations can receive a
// private packet. The original actor, physics, trail ring, lifetime and
// network paths are untouched. No screen-side lookup follows a game key.
#include "picture_rounds.h"
#include "picture_rounds_logic.h"
#include "picture_modes.h"
#include "picture_shadow.h"
#include "picture_camera.h"
#include "snapshot_capture.h"
#include "snapshot_feed.h"
#include "frame_pacing.h"
#include "scene_object.h"
#include "objref.h"
#include "strikes.h"
#include "config.h"
#include "plugin_log.h"
#include <array>
#include <atomic>
#include <cstring>
#include <new>
#include <utility>

namespace crew::picture {
namespace {
using Byte=unsigned char;
using Draw=void(__fastcall*)(void*,void*,unsigned,const void*);
constexpr unsigned rocket=0x17A38E8;
constexpr auto count=[] {
    std::size_t n=0;
    for(const auto& k:rounds::kinds)if(k.Supported())++n;
    return n;
}();
constexpr auto approved=[] {
    std::array<const rounds::Kind*,count> out{};
    std::size_t n=0;
    for(const auto& k:rounds::kinds)if(k.Supported())out[n++]=&k;
    return out;
}();
static_assert(count==13);
void* original[count]{};

bool Range(const void* p,std::size_t size) noexcept {return edf::Readable(p,size);}
bool Probe() noexcept {
    const auto& c=Cfg();
    return c.smokeProbe || c.smokeProbeCapture || c.smokeProbeHide!=0;
}
struct Storage {
    rounds::Frame frame{&objref::Retain,&objref::Release};
    edf::HashIndex<const void*> index;
    std::vector<rounds::Input> input;
    std::uint32_t epoch=0;
    unsigned unsupported=0;
    std::uint64_t fence=0;
    bool pending=false,discard=false;
    void Clear() noexcept {
        epoch=0;unsupported=0;pending=discard=false;input.clear();frame.Reset();
    }
};
Storage* store=nullptr;
std::atomic<std::uint32_t> published{0};
std::atomic<unsigned> submitted{0},unavailable{0};
SRWLOCK privateDraw=SRWLOCK_INIT;
bool installed=false;
struct Counts {
    std::uint64_t seen=0,moved=0,jumped=0,strips=0,skipped=0,wrong=0,noClass=0,samples=0;
    unsigned frames=0;
} totals;

void Submit(std::size_t slot,void* owner,void* ctx,unsigned pass,const void* view) {
    const auto next=reinterpret_cast<Draw>(original[slot]);
    const auto epoch=published.load(std::memory_order_acquire);
    if(!epoch || !TryAcquireSRWLockExclusive(&privateDraw)) {
        next(owner,ctx,pass,view);
        return;
    }
    __try {
        // Barrage's probe can be requested after installation. It
        // identifies live trails by their addresses; leave them alone.
        const auto& k=*approved[slot];
        Byte* packet=nullptr;
        if(epoch==published.load(std::memory_order_acquire) && epoch==Epoch() &&
           !(rounds::Fields(k.route).strips[0] && Probe()))
            packet=store->frame.Shadow(epoch,owner,k.draw);
        if(packet)++submitted;
        else ++unavailable;
        next(packet ? packet : owner,ctx,pass,view);
    } __finally {
        ReleaseSRWLockExclusive(&privateDraw);
    }
}
template<std::size_t I> void __fastcall DrawHook(void* self,void* ctx,unsigned pass,const void* view) {
    Submit(I,self,ctx,pass,view);
}
template<std::size_t... I>
constexpr auto Callbacks(std::index_sequence<I...>) noexcept {
    return std::array<Draw,sizeof...(I)>{&DrawHook<I>...};
}
constexpr auto hooks=Callbacks(std::make_index_sequence<count>());

// Barrage installs after the frame dispatcher. Recheck its five exact
// wrappers AND the previously chained receiver before binding. Only
// those verified displacements may differ from the shipped draw code.
bool Expected(const Byte* base,std::size_t rva,const void* pointer) noexcept {
    return edf::Matches(base,rva,reinterpret_cast<const Byte*>(&pointer),sizeof(pointer));
}
unsigned Stamp(unsigned h,const Byte* p,std::size_t n) noexcept {
    for(std::size_t i=0;i<n;++i)h=(h^p[i])*16777619u;
    return h;
}
bool Calls(const rounds::Code& code,const BarrageDrawState* routing) noexcept {
    unsigned hash=2166136261u;
    std::size_t at=code.rva;
    const std::size_t end=at+code.length;
    if(routing && (code.rva==0x287B70 || code.rva==0x2F5940)) {
        for(const auto& link:routing->calls) {
            if(link.site<code.rva || link.site>=end)continue;
            if(link.site<at || link.site+5>end || !link.hook)return false;
            const auto* call=image+link.site;
            if(call[0]!=0xE8)return false;
            const auto* thunk=call+5+edf::At<std::int32_t>(call,1);
            // Only the exact jump installed by this DLL's RedirectCall.
            if(!Range(thunk,12) || thunk[0]!=0x48 || thunk[1]!=0xB8 ||
               thunk[10]!=0xFF || thunk[11]!=0xE0 || !Expected(thunk,2,link.hook))return false;
            hash=Stamp(hash,image+at,link.site+1-at);
            const auto delta=static_cast<std::int32_t>(std::int64_t(link.stock)-std::int64_t(link.site+5));
            hash=Stamp(hash,reinterpret_cast<const Byte*>(&delta),sizeof(delta));
            at=link.site+5;
        }
    }
    return Stamp(hash,image+at,end-at)==code.stamp;
}
bool Owners(bool before) noexcept {
    const auto observed=BarrageDrawObserver();
    if(before && observed.next)return false;
    const bool chained=!before && observed.next;
    for(std::size_t i=0;i<count;++i) {
        const auto& k=*approved[i];
        const void* target=before ? static_cast<void*>(image+k.draw) : reinterpret_cast<void*>(hooks[i]);
        if(!before && original[i]!=image+k.draw)return false;
        if(chained && k.type==rocket) {
            if(!observed.head || observed.next!=target)return false;
            target=observed.head;
        }
        if(!Expected(image,k.type+24,image+k.record) || !Expected(image,k.table+8,target))return false;
    }
    for(const auto& code:rounds::functions)if(!Calls(code,chained ? &observed:nullptr))return false;
    return true;
}
bool Register() {
    if(!Owners(true))return false;
    if(!store)store=new(std::nothrow) Storage;
    if(!store)return false;
    // Census and receiver admission are deliberately separate. Unhandled
    // classes are counted without opening a native view or installing a slot.
    store->index.Reserve(std::size(rounds::kinds));
    for(std::size_t i=0;i<std::size(rounds::kinds);++i)
        store->index.Set(image+rounds::kinds[i].type,static_cast<int>(i));
    edf::VtableHook entries[count]{};
    for(std::size_t i=0;i<count;++i) {
        const auto& k=*approved[i];
        entries[i]={reinterpret_cast<void**>(image+k.table+8),reinterpret_cast<void*>(hooks[i]),original+i};
    }
    return AtWindow(&BindRounds) && edf::ChainVtableSlots(entries,count);
}
bool RegisterCaught() noexcept {
    try {return Register();}
    catch(const std::bad_alloc&) {return false;}
}
bool Collect(bool fresh) {
    auto& s=*store;
    if(s.pending || s.epoch || !Owners(false))return false;
    const auto& view=snapshot::feed::View();
    const auto* sys=snapshot::CaptureSystem();
    if(!view || view.starved || !sys || sys!=RecordSystem()) {
        s.Clear();return true;
    }
    if(!Range(sys,0xCE4) || view.cur->Header().tick!=edf::At<std::uint32_t>(sys,0xCE0))return false;
    const auto n=edf::At<std::uint64_t>(sys,0x438);
    auto list=edf::At<const Byte* const*>(sys,0x428);
    if(n>rounds::kObjects || (n && (!list || !Range(list,n*sizeof(*list)))))return false;
    const bool probe=Probe();
    s.input.clear();s.unsupported=0;
    // This is the list that actually recorded slot 3. In particular we
    // do not follow pending objects that have no drawable output yet.
    for(std::size_t i=0;i<n;++i) {
        const auto* actor=list[i];
        if(!actor)continue;
        const int at=s.index.Find(edf::At<const void*>(actor,0));
        if(at<0 || (actor[scene::kObjFlags]&scene::kObjDeleted))continue;
        const auto& k=rounds::kinds[static_cast<std::size_t>(at)];
        if(!k.Supported() || (probe && rounds::Fields(k.route).strips[0])) {
            ++s.unsupported;continue;
        }
        const void* control=edf::At<const void*>(actor,edf::kSelfCtrl);
        if(!control || edf::At<const void*>(actor,edf::kSelf)!=actor ||
           edf::At<std::int32_t>(control,edf::kCtrlUses)<=0)continue;
        if(edf::At<const void*>(actor,k.receiver)!=image+k.table)return false;
        s.input.push_back({&k,actor,control,k.extent});
    }
    rounds::Clock time{Epoch(),WindowStep(),{},fresh,!view.prev || view.cur->Header().cutAll!=0};
    std::memcpy(time.origin,view.cur->Header().origin,sizeof(time.origin));
    if(!s.frame.Bind(time,s.input.data(),s.input.size(),Range,Cfg().debug))return false;
    s.input.clear();
    s.epoch=time.epoch;
    return true;
}
bool CollectCaught(bool fresh) noexcept {
    try {return Collect(fresh);}
    catch(const std::bad_alloc&) {return false;}
}
void Report() noexcept {
    auto& t=totals;
    const auto& c=store->frame.Stats();
    t.seen+=c.seen;t.moved+=c.moved;t.jumped+=c.jumped;t.strips+=c.strips;
    t.skipped+=c.skipped;t.wrong+=c.wrong;t.noClass+=c.excluded+store->unsupported;t.samples+=c.sampled;
    if(++t.frames==1 || c.wrong || c.failed || !(t.frames%120))
        Log("PICTURE check rounds seen=%llu moved=%llu jumped=%llu strips=%llu skipped=%llu wrong=%llu "
            "sampled=%llu issued=%u unbound=%u unsupported=%llu frames=%u invalid=%u failed=%u",
            t.seen,t.moved,t.jumped,t.strips,t.skipped,t.wrong,t.samples,submitted.load(),unavailable.load(),
            t.noClass,t.frames,c.invalid,c.failed);
}
} // namespace

bool InstallRounds() noexcept {
    if(installed)return true;
    const auto& c=Cfg();
    if(!image || !c.enabled || !c.pictureSplit || !c.frameRateCap || c.snapshotProbe)return false;
    __try {installed=RegisterCaught();}
    __except(EXCEPTION_EXECUTE_HANDLER) {Log("PICTURE rounds signature fault");return false;}
    if(installed)Log("PICTURE rounds slot ownership classes=%u known=%u thread=0",unsigned(count),unsigned(std::size(rounds::kinds)));
    return installed;
}
void BindRounds(bool newStep) noexcept {
    if(!installed || !Now().rounds)return;
    // A fallback to the original receiver is safe only while ordinary
    // recording and simulation still share the original owner thread.
    if(Now().thread || Now().app){Refuse("incomplete round classes");return;}
    __try {
        if(CollectCaught(newStep))return;
        Report();
    } __except(EXCEPTION_EXECUTE_HANDLER) {Log("PICTURE rounds input fault");}
    Refuse("round ownership or invalid recording");
}
namespace {
bool Intact() noexcept {
    __try {return Owners(false);}
    __except(EXCEPTION_EXECUTE_HANDLER) {Log("PICTURE rounds ownership fault");return false;}
}
} // namespace
void DrawRounds(float alpha) noexcept {
    if(!store || !store->epoch || !Now().rounds)return;
    auto& s=*store;
    const PictureCamera* cameras=nullptr;
    if(!PictureCameras(&cameras) || !cameras)return;
    if(s.pending || !Intact() || !RenderFencesPassed(s.fence) || !s.frame.Draw(Epoch(),alpha)) {
        Refuse("round publication");return;
    }
    s.pending=true;
    published.store(s.frame.HasReceivers() ? s.epoch : 0u,std::memory_order_release);
}
bool RoundsPublished(std::uint32_t epoch) noexcept {
    return epoch && published.load(std::memory_order_acquire)==epoch && Epoch()==epoch;
}
void RestoreRounds() noexcept {
    if(!store || !store->epoch)return;
    auto& s=*store;
    published.store(0,std::memory_order_release);
    std::uint64_t finished=0;
    if(s.pending && (!RenderFencesPassed(finished) || finished==s.fence)) {
        Refuse("rounds without render fence");return;
    }
    // Removing a mode or a mission may invalidate an epoch mid-frame.
    // No game resource is touched to restore the private coordinates.
    if(!TryAcquireSRWLockExclusive(&privateDraw)){Refuse("round consumer still active");return;}
    s.frame.Restore(s.epoch);
    s.pending=false;s.epoch=0;
    ReleaseSRWLockExclusive(&privateDraw);
    if(Cfg().debug && !s.discard)Report();
    if(s.frame.Stats().wrong)Refuse("round restore mismatch");
    if(s.discard)s.Clear();
}
void ResetRounds() noexcept {
    published.store(0,std::memory_order_release);
    if(store) {
        if(store->pending)store->discard=true;
        else store->Clear();
    }
    totals={};submitted=0;unavailable=0;
}
} // namespace crew::picture
