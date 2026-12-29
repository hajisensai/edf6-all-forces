// UHD texture latency on an extended battlefield. During the native
// BeginLoading/EndLoading interval the HD worker is paused. When it resumes,
// more than a thousand textures can precede the player's 19 body textures.
// Give the worker one finite, stable batch; never move a waiting job again.
#include "hd_stream.h"
#include "hd_stream_layout.h"
#include "hd_stream_logic.h"
#include "hd_stream_pool.h"
#include "hd_stream_scratch.h"
#include "hd_stream_release.h"
#include <memory>
#include "config.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include <atomic>
#include <cwchar>
#include <new>

namespace crew::hdstream {
namespace {
using namespace layout;
using EnterFn=void*(__fastcall*)(void*,void*);
using ClearFn=void(__fastcall*)(Queue*);
using SleepFn=void(WINAPI*)(DWORD);
using ArchiveReadFn=std::uintptr_t(__fastcall*)(void*,void*,std::uint32_t*,unsigned);
using Bytes=const unsigned char*;
Workspace* work=nullptr; // the single native stream worker, under the queue's own lock
Gate gate;
std::atomic<bool> active{false},probe{false};
std::atomic<unsigned> epoch{0};

struct Timer {
    unsigned n=0;
    ULONGLONG first=0,last=0;
    void Add(ULONGLONG ms,unsigned count=1) noexcept {
        if(!n)first=ms;
        n+=count;last=ms;
    }
};
struct Trace {
    ULONGLONG started=0;
    LONGLONG ioTicks=0,waitTicks=0;
    unsigned reads=0,polls=0,fallback=0;
    unsigned released=0,early=0;
    std::uint64_t releaseBytes=0,earlyBytes=0;
    bool cleared=false;
    unsigned batches=0,errors=0,biggest=0,total=0,taken=0,finished=0,unmapped=0;
    Report peak{};
    Timer read[kRanks]{},done[kRanks]{};
    unsigned expected[kRanks]{};
};
Trace trace;
SRWLOCK traceLock=SRWLOCK_INIT;
unsigned reported=0,lastTaken=0,lastFinished=0;
ULONGLONG nextLog=0;
constexpr const char* names[]{"actor","ground","weapon","facade","other"};
static_assert(sizeof(names)/sizeof(*names)==kRanks);

// Keep the HD reader's timer local. No global resolution requests,
// priority changes, busy polling or bypassing the native completion test.
struct IoTimer {
    HANDLE handle=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    IoTimer()=default;
    IoTimer(const IoTimer&)=delete;
    ~IoTimer(){if(handle)CloseHandle(handle);}
};
struct IoSample {unsigned polls=0,fallback=0;LONGLONG ticks=0;bool measure=false;};
thread_local IoSample* current=nullptr;
thread_local decoded::Receipt receipt{};
void* stockSleep=nullptr;
double msPerTick=0.;
LONGLONG Now() noexcept {
    LARGE_INTEGER q{};QueryPerformanceCounter(&q);return q.QuadPart;
}
void WINAPI WaitIo(DWORD ms) noexcept {
    auto* const job=current;
    const unsigned delay=PollDelay(job!=nullptr,ms,job ? job->polls : 0);
    if(!delay) {reinterpret_cast<SleepFn>(stockSleep)(ms);return;}
    const auto start=job->measure ? Now() : 0;
    ++job->polls;
    thread_local IoTimer timer;
    LARGE_INTEGER when{};when.QuadPart=-static_cast<LONGLONG>(delay);
    if(!timer.handle || !SetWaitableTimer(timer.handle,&when,0,nullptr,nullptr,FALSE) ||
       WaitForSingleObject(timer.handle,32)!=WAIT_OBJECT_0) {
        ++job->fallback;
        reinterpret_cast<SleepFn>(stockSleep)(ms);
    }
    if(start)job->ticks+=Now()-start;
}
#include "hd_stream_scratch.inc"
std::uintptr_t __fastcall ReadDds(void* archive,void* buffer,std::uint32_t* size,unsigned index) noexcept {
    const bool drained=std::exchange(scratchio::lastQueued,false);
    IoSample job{};
    job.measure=probe.load(std::memory_order_relaxed);
    const auto start=job.measure ? Now() : 0;
    auto* const previous=current;
    current=&job;
    std::uintptr_t result=0;
    std::uint64_t generation=0;
    __try {result=scratchio::Read(archive,buffer,size,index,generation);}
    __finally {current=previous;}
    if(receipt.request) {
        const bool completed=!previous && (result&255u) && size;
        __try {
            receipt.Read(archive,buffer,completed ? *size : 0,index,
                         epoch.load(std::memory_order_acquire),completed);
        } __except(EXCEPTION_EXECUTE_HANDLER){receipt={};}
    }
    // A finished batch need never pin its largest compressed member for
    // the rest of the mission. Never drop the slot under the queue lock.
    if(drained && generation) {
        scratch::Vector old{};
        scratchio::buffers.Trim(generation,old);
        scratchio::Drop(old);
    }
    if(job.measure) {
        const auto elapsed=Now()-start;
        AcquireSRWLockExclusive(&traceLock);
        ++trace.reads;trace.ioTicks+=elapsed;trace.waitTicks+=job.ticks;
        trace.polls+=job.polls;trace.fallback+=job.fallback;
        ReleaseSRWLockExclusive(&traceLock);
    }
    return result;
}
bool InstallPoll() noexcept {
    __try {
        if(!PollSupported([](unsigned at,const unsigned char* b,std::size_t n){return Matches(at,b,n);}))return false;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    LARGE_INTEGER hz{};
    if(!QueryPerformanceFrequency(&hz) || hz.QuadPart<=0)return false;
    msPerTick=1000./static_cast<double>(hz.QuadPart);
    bool changed=false;
    // Only the scoped HD read enters WaitIo's fine timer path.
    if(!edf::RedirectImportCall(image+kIoSleep,kIoSleepSig,reinterpret_cast<void*>(&WaitIo),&stockSleep))return false;
    return RedirectCall(image+kReadSite,image+kArchiveRead,reinterpret_cast<void*>(&ReadDds),changed) && changed;
}

Text Member(Bytes archive,unsigned index) noexcept {
    const auto* header=At<Bytes>(archive,0x58);
    if(!header || index>=At<unsigned>(header,0x14) || index>1000000)return {};
    const int offset=At<int>(header,0x18);
    if(offset<0 || offset>0x1000000)return {};
    const auto* entry=header+offset+index*0x20;
    const int relative=At<int>(entry,0);
    if(relative>0x4000000 || relative< -0x4000000)return {};
    const auto* name=reinterpret_cast<const wchar_t*>(entry+relative);
    const auto n=wcsnlen(name,256);
    return n<256 ? Text(name,n) : Text{};
}
Class ReadClass(const Node& node) noexcept {
    // The task is kept alive by the native list's own reference. No
    // asset, weak pointer or archive name survives release of this lock.
    const auto p=static_cast<Bytes>(node.request);
    if(!node.control || !p || At<Bytes>(p,0)!=image+kDDS || At<Bytes>(node.control,8)!=p)return Class::barrier;
    const auto* archive=At<Bytes>(p,0x10);
    if(!archive)return Class::barrier;
    const auto* path=archive+0x60;
    const auto size=At<std::size_t>(path,0x10),capacity=At<std::size_t>(path,0x18);
    if(!size || size>512 || size>capacity)return Class::barrier;
    const auto* text=capacity<8 ? reinterpret_cast<const wchar_t*>(path) : At<const wchar_t*>(path,0);
    if(!text)return Class::barrier;
    const Text archiveName(text,size);
    const auto member=Contains(archiveName,L"MAP/") ? Member(archive,At<unsigned>(p,0x38)) : Text{};
    return Priority(archiveName,member);
}

#include "hd_stream_share.inc"

void AuditTake(const Report* r,Class rank,unsigned count,bool failed) noexcept {
    const auto now=GetTickCount64();
    AcquireSRWLockExclusive(&traceLock);
    auto& t=trace;
    if(!t.started)t.started=now;
    if(failed)++t.errors;
    if(r) {
        ++t.batches;
        t.total+=count;
        for(unsigned k=0;k<kRanks;++k)t.expected[k]+=r->count[k];
        if(count>t.biggest) {t.biggest=count;t.peak=*r;}
    }
    ++t.taken;
    if(rank!=Class::barrier)t.read[Index(rank)].Add(now-t.started);
    else ++t.unmapped;
    ReleaseSRWLockExclusive(&traceLock);
}
void OnTake(Queue& q) noexcept {
    scratchio::lastQueued=q.count==1;
    const bool fresh=gate.Begin(q,epoch.load(std::memory_order_acquire));
    if(!q.count)return;
    const bool audit=probe.load(std::memory_order_relaxed);
    const bool share=sharing.load(std::memory_order_acquire);
    if(!fresh && !audit && !share)return;
    Report r;
    bool ok=false;
    Class rank=Class::barrier;
    // Before any list edit: verify the complete cycle, classify the jobs,
    // and build the full permutation. On any mismatch leave it untouched.
    __try {
        if(fresh)ok=Prepare(q,*work,r,ReadClass);
        if(audit && q.head && q.head->next)
            rank=ReadClass(*(ok ? work->sorted[0] : q.head->next));
    } __except(EXCEPTION_EXECUTE_HANDLER) {ok=false;}
    if(share)PlanShare(q,fresh,ok);
    if(ok && r.changed)Apply(q,*work);
    if(audit)AuditTake(ok ? &r : nullptr,rank,static_cast<unsigned>(q.count),fresh && !ok);
}
void* __fastcall Enter(void* guard,void* lock) noexcept {
    void* const result=reinterpret_cast<EnterFn>(image+kEnter)(guard,lock);
    // Exactly the game thread's native critical-section lifetime. The
    // following original instructions select, remove and release the job.
    if(active.load(std::memory_order_acquire) && lock)
        OnTake(*reinterpret_cast<Queue*>(static_cast<unsigned char*>(lock)+kQueueDelta));
    return result;
}
void AuditDone(const Queue& q) noexcept {
    if(!q.head || !q.count || q.count>kMax)return;
    unsigned n[kRanks]{};
    __try {
        const auto* p=q.head->next;
        for(std::size_t i=0;i<q.count && p && p!=q.head;++i,p=p->next) {
            const auto rank=ReadClass(*p);
            if(rank!=Class::barrier && At<void*>(p->request,0x70))++n[Index(rank)];
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {return;}
    const auto now=GetTickCount64();
    AcquireSRWLockExclusive(&traceLock);
    auto& t=trace;
    if(t.started)t.cleared=true;
    if(t.started)for(unsigned k=0;k<kRanks;++k)if(n[k]) {
        t.done[k].Add(now-t.started,n[k]);
        t.finished+=n[k];
    }
    ReleaseSRWLockExclusive(&traceLock);
}
void __fastcall Clear(Queue* q) noexcept {
    if(probe.load(std::memory_order_acquire) && q)AuditDone(*q);
    reinterpret_cast<ClearFn>(image+kClear)(q);
}
bool Verified() noexcept {
    __try {
        return Supported([](unsigned at,const unsigned char* b,std::size_t n) {return Matches(at,b,n);}) &&
               At<Bytes>(image+kDDS,8)==image+kRead && At<Bytes>(image+kDDS,16)==image+kReplace;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
} // namespace

bool Install() noexcept {
    if(active.load())return true;
    if(!Verified()) {Log("HDSTREAM stock order: unknown resource worker or existing redirect");return false;}
    work=new(std::nothrow) Workspace;
    if(!work)return false;
    bool changed=false;
    // The completion observer is optional. Loss of timing must not affect
    // queue ownership or change the way the original jobs are executed.
    if(!RedirectCall(image+kTake,image+kEnter,reinterpret_cast<void*>(&Enter),changed) || !changed) {
        delete work;work=nullptr;Log("HDSTREAM stock order: stream worker not available");return false;
    }
    changed=false;
    const bool observe=RedirectCall(image+kDone,image+kClear,reinterpret_cast<void*>(&Clear),changed) && changed;
    probe.store(observe && Cfg().debug && Cfg().loadTimeProbe);
    active.store(true,std::memory_order_release);
    const bool timer=InstallPoll();
    Log("HDSTREAM compressed read scratch=%d",timer && scratchio::Install() ? 1 : 0);
    Log("HDSTREAM stable batches on, native loading pause preserved, observer=%d precise_io=%d",observe ? 1 : 0,timer ? 1 : 0);
    return true;
}

void InstallSharing() noexcept {
    if(!active.load(std::memory_order_acquire) || sharing.load())return;
    const bool installed=InstallShareHooks();
    sharing.store(installed,std::memory_order_release);
    Log("HDSTREAM static MRAB material sharing=%d decoded_release=%d model_rab=%d",
        installed ? 1 : 0,installed && releaseReady ? 1 : 0,installed ? 1 : 0);
}
void SceneOver() noexcept {
    epoch.fetch_add(1,std::memory_order_release);
    DetachBatch();
    scratchio::Reset();
}
void Preload() noexcept {
    if(!active.load(std::memory_order_acquire))return;
    AcquireSRWLockExclusive(&traceLock);
    trace={};
    reported=lastTaken=lastFinished=0;nextLog=0;
    epoch.fetch_add(1,std::memory_order_release);
    ReleaseSRWLockExclusive(&traceLock);
    DetachBatch();
    scratchio::Reset();
}
bool Pending() noexcept {
    // Use a known finite batch only. Completion counters count successful
    // applications, so a cancelled or failed texture must not hold the
    // renderer in the discovery state forever. The last in-flight job
    // still has to pass exact material verification at draw time.
    if(!probe.load(std::memory_order_acquire) || !active.load(std::memory_order_acquire))return false;
    if(!TryAcquireSRWLockShared(&traceLock))return true;
    const bool reading=trace.batches && !trace.errors && !trace.unmapped && trace.taken<trace.total;
    ReleaseSRWLockShared(&traceLock);
    return reading;
}
void Frame() noexcept {
    if(!probe.load(std::memory_order_acquire))return;
    const auto now=GetTickCount64();
    if(now<nextLog)return;
    nextLog=now+500;
    if(!TryAcquireSRWLockShared(&traceLock))return;
    const Trace t=trace;
    ReleaseSRWLockShared(&traceLock);
    if(!t.started || (lastTaken==t.taken && lastFinished==t.finished))return;
    lastTaken=t.taken;lastFinished=t.finished;
    scratchio::Report();
    if(t.biggest>reported) {
        reported=t.biggest;
        const auto& r=t.peak;
        Log("HDSTREAM batch=%u moved=%u barrier=%u actor=%u-%u>%u-%u ground=%u-%u>%u-%u weapon=%u-%u>%u-%u facade=%u-%u>%u-%u",
            t.biggest,r.changed,r.barriers,r.firstBefore[0],r.lastBefore[0],r.firstAfter[0],r.lastAfter[0],
            r.firstBefore[1],r.lastBefore[1],r.firstAfter[1],r.lastAfter[1],
            r.firstBefore[2],r.lastBefore[2],r.firstAfter[2],r.lastAfter[2],
            r.firstBefore[3],r.lastBefore[3],r.firstAfter[3],r.lastAfter[3]);
    }
    Log("HDSTREAM elapsed_ms=%llu batches=%u tasks=%u taken=%u applied=%u unknown=%u errors=%u",
        now>=t.started ? now-t.started : 0ULL,t.batches,t.total,t.taken,t.finished,t.unmapped,t.errors);
    if(t.released)Log("HDSTREAM decoded release jobs=%u cumulative_bytes=%llu before_first_clear=%u bytes_before_first_clear=%llu",
                      t.released,static_cast<unsigned long long>(t.releaseBytes),t.early,static_cast<unsigned long long>(t.earlyBytes));
    if(t.reads)Log("HDSTREAM io reads=%u polls=%u fallback=%u ms=%.2f wait_ms=%.2f",t.reads,t.polls,t.fallback,
        static_cast<double>(t.ioTicks)*msPerTick,static_cast<double>(t.waitTicks)*msPerTick);
    for(unsigned k=0;k<kRanks;++k)if(t.expected[k])
        Log("HDSTREAM %s count=%u dequeued=%u applied=%u take_ms=%llu..%llu ready_ms=%llu..%llu",
            names[k],t.expected[k],t.read[k].n,t.done[k].n,t.read[k].first,t.read[k].last,t.done[k].first,t.done[k].last);
}
} // namespace crew::hdstream
