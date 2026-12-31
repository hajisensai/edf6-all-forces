// hknp 物理步进多线程（havok_mt_logic.h、docs/re/havok-mt-re.md）：游戏按物理核数 − 1 建好了 worker（8 核上 7 个）却从不让它们处理任务队列，
// 这里每帧在步进前把 pool 接到队列上，复位释放它们之前先 close 队列并等 worker 退出。
// 挂接与复位由游戏线程执行。原生查询任务还可计算战舰地面采样，worker 只读物理世界，写独立结果。
// 回调的串行性由 Havok 的世界级任务（单实例）保证，见 docs/re/havok-mt-re.md §1、§3、§11。
#include "havok_mt.h"
#include "step_ab_wait.h"
#include "creep_probe.h"
#include "object_update_mt.h"
#include "edf/step_prefetch.h"
#include "edf/patch.h"
#include "havok_mt_logic.h"
#include "havok_cast_bounds.h"
#include "havok_motion_hits.h"
#include "../native/landship_ground.h"
#include <immintrin.h>
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "memory.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace havokmt;

using PoolProcessFn=void(*)(void* pool,void* queue);
using PoolWaitFn=void(*)(void* pool);
using QueueCloseFn=void(*)(void* sub);
using ResetFn=void(*)(void* holder);

unsigned attaches=0,detaches=0;
// Owned by the game thread. An attached queue cannot be closed until the game is replacing it.
bool usePool=false;
StepAction lastRefusal=StepAction::none;
const void* lastRefusedPool=nullptr;

// 世界级任务探针（Debug=1）：包装在任意线程上跑，只动下面的原子量；日志由游戏线程在 BeforeStep / 复位时写。
using TaskProcessFn=std::uintptr_t(*)(void*,void*,void*,void*);
#include "havok_cast_probe.inc"
#include "havok_motion_hits.inc"
std::atomic<DWORD> gameThread{0};      // BeforeStep 每帧写（游戏线程）
std::atomic<int> worldRunning{0},worldPeak{0};
std::atomic<unsigned> worldRuns{0},worldOnWorkers{0},worldOverlaps{0};
unsigned overlapsLogged=0;
bool probeOn=false;
std::atomic<bool> timeWorldTasks{false};
struct WorldCost {
    std::atomic<unsigned> samples{0},workers{0};
    std::atomic<long long> ticks{0};
};
WorldCost worldCost[kWorldTaskCount];
// Period reports drain worldCost independently of physics step boundaries.
std::atomic<long long> postSolveTicks{0};

template<std::size_t I>
std::uintptr_t WorldTaskProbe(void* task,void* input,void* a3,void* a4) noexcept {
    const int now=worldRunning.fetch_add(1,std::memory_order_acq_rel)+1;
    for(int peak=worldPeak.load(std::memory_order_relaxed);now>peak && !worldPeak.compare_exchange_weak(peak,now,std::memory_order_relaxed);) {}
    if(now>1)worldOverlaps.fetch_add(1,std::memory_order_relaxed);
    worldRuns.fetch_add(1,std::memory_order_relaxed);
    if(GetCurrentThreadId()!=gameThread.load(std::memory_order_relaxed))worldOnWorkers.fetch_add(1,std::memory_order_relaxed);
    const bool timed=timeWorldTasks.load(std::memory_order_relaxed);
    LARGE_INTEGER start{},end{};
    if(timed)QueryPerformanceCounter(&start);
    const std::uintptr_t r=reinterpret_cast<TaskProcessFn>(image+kWorldTasks[I].process)(task,input,a3,a4);
    if(timed) {
        QueryPerformanceCounter(&end);
        auto& cost=worldCost[I];
        cost.ticks.fetch_add(end.QuadPart-start.QuadPart,std::memory_order_relaxed);
        if constexpr(I==2)postSolveTicks.fetch_add(end.QuadPart-start.QuadPart,std::memory_order_relaxed);
        if(GetCurrentThreadId()!=gameThread.load(std::memory_order_relaxed))
            cost.workers.fetch_add(1,std::memory_order_relaxed);
        cost.samples.fetch_add(1,std::memory_order_relaxed);
    }
    worldRunning.fetch_sub(1,std::memory_order_acq_rel);
    return r;
}
void* const kWorldTaskProbes[]={reinterpret_cast<void*>(&WorldTaskProbe<0>),reinterpret_cast<void*>(&WorldTaskProbe<1>),
                                   reinterpret_cast<void*>(&WorldTaskProbe<2>)};
static_assert(sizeof(kWorldTaskProbes)/sizeof(kWorldTaskProbes[0])==kWorldTaskCount,"one probe per world task");

void LogProbe(const char* when) noexcept {
    Log("HAVOKMT world tasks %s: %u runs, %u on worker threads, %u overlapping, at most %d at once",when,
        worldRuns.load(std::memory_order_relaxed),worldOnWorkers.load(std::memory_order_relaxed),
        worldOverlaps.load(std::memory_order_relaxed),worldPeak.load(std::memory_order_relaxed));
}

// 三个 vtable 槽 6 全换或全不换；只是诊断，失败不影响多线程本身。
void InstallProbe() noexcept {
    void** slots[kWorldTaskCount]{};
    __try {
        for(std::size_t i=0;i<kWorldTaskCount;++i) {
            slots[i]=reinterpret_cast<void**>(image+kWorldTasks[i].vtable+kWorldTaskProcessSlot*8);
            if(*slots[i]!=image+kWorldTasks[i].process) {
                Log("HAVOKMT world task probe refused: %s vtable %#x slot %u is not %#x",kWorldTasks[i].name,kWorldTasks[i].vtable,
                    static_cast<unsigned>(kWorldTaskProcessSlot),kWorldTasks[i].process);
                return;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("HAVOKMT world task probe refused: vtables unreadable");return;}
    std::size_t done=0;
    for(;done<kWorldTaskCount;++done)
        if(!PatchVtableSlot(slots[done],image+kWorldTasks[done].process,kWorldTaskProbes[done]))break;
    if(done<kWorldTaskCount) {
        for(std::size_t i=done;i-->0;)PatchVtableSlot(slots[i],kWorldTaskProbes[i],image+kWorldTasks[i].process);
        Log("HAVOKMT world task probe refused: %s slot could not be written (all put back)",kWorldTasks[done].name);
        return;
    }
    probeOn=true;
    Log("HAVOKMT world task probe on (Debug=1): PostCollide / PreSolve / PostSolve counted, overlaps logged");
}

bool VtablesOk(const unsigned char* pool,const unsigned char* queue) noexcept {
    return At<const void*>(pool,0)==image+kPoolVtable && At<const void*>(queue,0)==image+kQueueVtable &&
           At<const void*>(queue,kQueueSub)==image+kQueueSubVtable;
}

// 只读游戏内存，不调游戏代码：坏指针在这里变成 false，不会落到下面的调用里。
bool ReadStep(unsigned char* holder,StepView& v,unsigned char*& pool,unsigned char*& queue) noexcept {
    __try {
        v=StepView{};
        v.holder=holder!=nullptr;
        if(!holder)return true;
        pool=At<unsigned char*>(holder,kHolderPool);
        queue=At<unsigned char*>(holder,kHolderQueue);
        v.pool=pool!=nullptr;v.queue=queue!=nullptr;
        if(!pool || !queue)return true;
        v.vtables=VtablesOk(pool,queue);
        if(!v.vtables)return true;
        v.queueAddr=reinterpret_cast<std::uintptr_t>(queue);
        v.attached=reinterpret_cast<std::uintptr_t>(At<void*>(pool,kPoolQueue));
        v.processing=At<std::uint8_t>(pool,kPoolProcessing)!=0;
        v.threads=At<std::int32_t>(pool,kPoolThreads);
        v.closed=At<std::uint8_t>(queue,kQueueClosed)!=0;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

const char* RefusalText(StepAction a) noexcept {
    switch(a) {
    case StepAction::foreign: return "the pool is processing another queue";
    case StepAction::stale: return "the pool has this queue set but is not processing it (not a state the plugin leaves)";
    case StepAction::badVtable: return "the pool or queue is not the hkCpuThreadPool / hkDefaultTaskQueue read";
    case StepAction::noWorkers: return "the pool has no worker threads";
    case StepAction::closedQueue: return "the queue is closed";
    case StepAction::unreadable: return "the physics holder, pool or queue is unreadable";
    default: return "";
    }
}

// ini HavokWorkers（A/B 测量用）：worker 数改成目标值。原版 0x118F1A9 建池时取 [hkHardwareInfo+0x18] − 1 = 物理核数 − 1，
// 这里的 0 就是同一个式子；N 封顶到逻辑核数 − 1（Havok 的每线程静态表 0x20BEA00 / 0x20C43C0 各 32 项，线程序号 ≤ 31）。
// 改动走原版 setNumThreads 0x130FF70（pool vt 槽 10）：close → waitForCompletion → 增删线程 → reopen → processTaskQueue，
// 与原版自己改线程数的顺序相同。只在步进前、pool 正处理本队列时调：此刻队列里没有任务（上一步的图已跑完，
// 地面采样批次同步完成），worker 都睡在队列信号量上。docs/re/havok-mt-re.md §14。
using SetThreadsFn=void(*)(void* pool,int threads);
int StockHavokWorkers() noexcept {
    __try {
        const auto* hw=At<const unsigned char*>(image,kHardwareInfo);
        return hw ? At<std::int32_t>(hw,kHardwarePhysicalCores)-1 : -1;
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}
bool resizeRefused=false;
// 插件调过 setNumThreads 之后才为真。HavokWorkers=0 且从没改过时不碰线程数：原版建多少就是多少，
// 不经 WorkerCap（逻辑核数 − 1）截断后再去调 setNumThreads（例如物理核数 − 1 超过逻辑核数 − 1 的亲和受限进程）。
bool resized=false;
void ApplyWorkerCount(unsigned char* pool,int current) noexcept {
    const int want=creep::Off(creep::kWorkers) ? 1 : Cfg().havokWorkers;
    if(want<=0 && !resized)return;
    int target=want>0 ? want : StockHavokWorkers();
    const int logical=static_cast<int>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    const int cap=WorkerCap(logical);
    if(target>cap)target=cap;
    if(target<1 || target==current)return;
    const void* slot=nullptr;
    __try { slot=At<void* const*>(pool,0)[kPoolSetThreadsSlot]; } __except(EXCEPTION_EXECUTE_HANDLER){slot=nullptr;}
    if(slot!=image+kSetNumThreads) {
        if(!resizeRefused)Log("HAVOKMT worker count not changed: pool vt slot 10 is %p, not setNumThreads",slot);
        resizeRefused=true;
        return;
    }
    LARGE_INTEGER t0{},t1{},f{};
    QueryPerformanceCounter(&t0);
    reinterpret_cast<SetThreadsFn>(image+kSetNumThreads)(pool,target);
    resized=true;
    QueryPerformanceCounter(&t1);QueryPerformanceFrequency(&f);
    int now=-1;
    __try { now=At<std::int32_t>(pool,kPoolThreads); } __except(EXCEPTION_EXECUTE_HANDLER){}
    Log("HAVOKMT worker threads %d -> %d (ini HavokWorkers=%d, stock %d), %.3f ms",current,now,want,StockHavokWorkers(),
        static_cast<double>(t1.QuadPart-t0.QuadPart)*1000.0/static_cast<double>(f.QuadPart));
}

// 步进前（0x119932F，原来调 ret 0 的 0x118F270），游戏线程，rcx = holder。
void BeforeStep(unsigned char* holder) noexcept {
    solvepairs::Publish();
    if(!usePool)return;
    // Snapshot OS page addresses only; no worker may dereference game
    // objects or modify the active Havok graph during this interval.
    if(Cfg().objectUpdateMT && ObjectUpdateWorkersReady())edf::StartStepPrefetch();
    if(probeOn) {
        gameThread.store(GetCurrentThreadId(),std::memory_order_relaxed);
        timeWorldTasks.store(Cfg().perfProbe!=0,std::memory_order_relaxed);
        // 第一次重叠立刻记一行（之后的累计在每次复位时记），不每帧刷屏
        const unsigned overlaps=worldOverlaps.load(std::memory_order_relaxed);
        if(overlaps && !overlapsLogged){overlapsLogged=overlaps;LogProbe("OVERLAPPED");}
    }
    StepView v;
    unsigned char* pool=nullptr;unsigned char* queue=nullptr;
    const StepAction action=ReadStep(holder,v,pool,queue) ? DecideStep(v) : StepAction::unreadable;
    if(action==StepAction::none) {
        if(v.attached && v.attached==v.queueAddr && v.processing)ApplyWorkerCount(pool,v.threads);
        return;
    }
    if(action!=StepAction::attach) {
        if(action!=lastRefusal || pool!=lastRefusedPool)
            Log("HAVOKMT not attached (pool %p, queue %p): %s; the step stays on the game thread",pool,queue,RefusalText(action));
        lastRefusal=action;lastRefusedPool=pool;
        return;
    }
    // 0x130FF70 末尾的做法：processTaskQueue(pool, 完整的 queue 指针)。worker 从此在队列里等任务，空闲时睡在信号量上。
    reinterpret_cast<PoolProcessFn>(image+kPoolProcess)(pool,queue);
    ++attaches;lastRefusal=StepAction::none;lastRefusedPool=nullptr;
    Log("HAVOKMT %d worker threads process the physics task queue (pool %p, queue %p, attach #%u)",v.threads,pool,queue,attaches);
}

// 复位 0x118F0A0 之前（0x70E38E、0x70FEC6），游戏线程：照抄 0x130FF70 开头的 close → waitForCompletion。
void Detach(unsigned char* holder) noexcept {
    unsigned char* pool=nullptr;unsigned char* attached=nullptr;
    bool vtables=false;
    __try {
        if(!holder)return;
        pool=At<unsigned char*>(holder,kHolderPool);
        if(!pool)return;
        attached=At<unsigned char*>(pool,kPoolQueue);
        vtables=At<const void*>(pool,0)==image+kPoolVtable && attached && At<const void*>(attached,0)==image+kQueueVtable &&
                At<const void*>(attached,kQueueSub)==image+kQueueSubVtable;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("HAVOKMT physics holder %p unreadable before the reset",holder);
        return;
    }
    if(!ResetNeedsDetach(vtables,reinterpret_cast<std::uintptr_t>(attached))) {
        if(attached)Log("HAVOKMT reset: pool %p processes %p, not a queue read as hkDefaultTaskQueue: left as it is",pool,attached);
        return;
    }
    LARGE_INTEGER t0{},t1{},f{};
    QueryPerformanceCounter(&t0);
    reinterpret_cast<QueueCloseFn>(image+kQueueClose)(attached+kQueueSub);   // worker 看到 closed 就退出 process
    reinterpret_cast<PoolWaitFn>(image+kPoolWait)(pool);                     // 等每个 worker 退出，清 +0x140/+0x154/+0x155
    QueryPerformanceCounter(&t1);QueryPerformanceFrequency(&f);
    ++detaches;
    if(probeOn)LogProbe("so far");
    Log("HAVOKMT reset: queue %p closed and the workers back in %.2f ms (detach #%u)",attached,
        f.QuadPart ? static_cast<double>(t1.QuadPart-t0.QuadPart)*1000.0/static_cast<double>(f.QuadPart) : 0.0,detaches);
}

void BeforeReset(unsigned char* holder) noexcept {
    if(usePool)Detach(holder);
    reinterpret_cast<ResetFn>(image+kReset)(holder);   // 原版复位：释放并重建 pool 与 queue（新 pool 下一帧再接）
    usePool=Cfg().havokMultithread;
    Log("HAVOKMT reset: requested=%d",usePool ? 1 : 0);
}

bool CheckCode() noexcept {
    const CallSite* sites[1+kResetSiteCount]={&kStepSite};
    for(std::size_t i=0;i<kResetSiteCount;++i)sites[1+i]=&kResetSites[i];
    for(const CallSite* s:sites) {
        if(!Matches(s->context,s->stock,sizeof(s->stock))){Log("HAVOKMT refused: unexpected code at %#x",s->context);return false;}
        if(CallTarget(s->call,s->stock+(s->call-s->context))!=s->target){Log("HAVOKMT refused: %#x does not call %#x",s->call,s->target);return false;}
    }
    for(const Fingerprint& f:kFingerprints)
        if(!Matches(f.rva,f.bytes,f.size)){Log("HAVOKMT refused: unexpected code at %#x",f.rva);return false;}
    struct Slot { std::uint32_t vtable; std::size_t slot; std::uint32_t fn; };
    constexpr Slot kSlots[]={{kPoolVtable,kPoolProcessSlot,kPoolProcess},{kPoolVtable,kPoolWaitSlot,kPoolWait},
                             {kPoolVtable,kPoolSetThreadsSlot,kSetNumThreads},{kQueueSubVtable,kQueueCloseSlot,kQueueClose}};
    for(const Slot& s:kSlots)
        if(At<const void*>(image,s.vtable+s.slot*8)!=image+s.fn){Log("HAVOKMT refused: vtable %#x slot %u is not %#x",s.vtable,static_cast<unsigned>(s.slot),s.fn);return false;}
    return true;
}

// 改回原来的 E8 rel32（RedirectCall 写进去的是指向近处 thunk 的 rel32），再释放那页 thunk（AllocateNearThunk 每个
// thunk 单独一次分配）。只在安装失败时、同一次安装里刚改完就调：此时游戏线程还没跑到这些调用点。
void Restore(const CallSite& s) noexcept {
    unsigned char now[5];
    std::memcpy(now,image+s.call,sizeof(now));
    std::int32_t rel=0;
    std::memcpy(&rel,now+1,sizeof(rel));
    void* thunk=image+s.call+5+rel;
    if(edf::PatchCode(image+s.call,now,s.stock+(s.call-s.context),sizeof(now)) && thunk!=image+s.target)
        VirtualFree(thunk,0,MEM_RELEASE);
}
}  // namespace

namespace rowbatch {
constexpr unsigned kSystem=0x20B2958,kBatch=0x11A7AC0,kWorldVt=0x18BC9C0;
bool supported=false;
bool Supported() noexcept {
    return solvepairs::MatchesBody(0x11A7AC0,0x11A7EDE,0xB2536397B71BB889ull) &&
           solvepairs::MatchesBody(0x16080B0,0x1608360,0x5F58A55EBFF6B16Full) &&
           solvepairs::MatchesBody(0x11A7EE0,0x11A7F1E,0x2502E1387D6D933Eull) &&
           solvepairs::MatchesBody(0x11A7F25,0x11A7FF7,0x7F7DC120B5E965D4ull);
}
struct Pool {
    unsigned char* physics;
    const unsigned char* world;
    unsigned workers;
};
Pool Attached() noexcept {
    if(!supported || !usePool || !Cfg().enabled || !Cfg().havokMultithread)return {};
    auto* const physics=At<unsigned char*>(image,kSystem);
    if(!physics)return {};
    const auto* const owner=At<const unsigned char*>(physics,0x68);
    if(!owner || At<void*>(owner,0x20)!=image+kWorldVt)return {};
    StepView step{};
    unsigned char* pool=nullptr;
    unsigned char* queue=nullptr;
    if(!ReadStep(At<unsigned char*>(image,kHolderGlobal),step,pool,queue) || !step.vtables || !step.processing ||
       step.attached!=step.queueAddr || step.closed || step.threads<=0)return {};
    return {physics,owner+0x20,static_cast<unsigned>(step.threads)};
}

using Function=void(*)(void*,unsigned) noexcept;
// The graph gets entry+8 but calls slot 1 on the entry itself for type 9.
// The native builder owns the bytes preceding the callback, including +18..2F.
struct alignas(16) Row {
    const void* table;
    unsigned short type;
    unsigned char privateFields[38];
    Function fn;
    void* context;
    unsigned row,mxcsr;
    DWORD thread;
    unsigned completed;
    unsigned char tail[32];
};
static_assert(sizeof(Row)==0x70 && offsetof(Row,type)==8 && offsetof(Row,fn)==0x30);
void __fastcall Execute(Row* row,void*) noexcept {
    const auto saved=_mm_getcsr();
    _mm_setcsr(row->mxcsr);
    row->fn(row->context,row->row);
    row->thread=GetCurrentThreadId();
    row->completed=1;
    _mm_setcsr(saved);
}
using RunBatch=void(*)(unsigned char*,Row*,unsigned);
void Prepare(Function fn,void* context,Row* rows,unsigned n) noexcept {
    static void* const table[]={nullptr,reinterpret_cast<void*>(&Execute)};
    const unsigned fp=_mm_getcsr();
    for(unsigned i=0;i<n;++i) {
        auto& row=rows[i];
        row.table=table;row.type=9;row.fn=fn;row.context=context;row.row=i;row.mxcsr=fp;
    }
}

void Dispatch(unsigned char* physics,Row* rows,unsigned n) noexcept {
    reinterpret_cast<RunBatch>(image+kBatch)(physics+0x10,rows,n);
}
} // namespace rowbatch

unsigned HavokRowWorkers() noexcept { return rowbatch::Attached().workers; }
bool RunHavokRows(rowbatch::Function fn,void* context,unsigned rows,unsigned* workerRows) noexcept {
    if(workerRows)*workerRows=0;
    const auto pool=rowbatch::Attached();
    if(!pool.workers || !fn || rows>16)return false;
    if(!rows)return true;
    rowbatch::Row entries[16]{};
    unsigned workers=0;
    rowbatch::Prepare(fn,context,entries,rows);
    {
        const stepab::Blocked waiting;
        rowbatch::Dispatch(pool.physics,entries,rows);
    }
    const auto caller=GetCurrentThreadId();
    bool ok=true;
    for(unsigned i=0;i<rows;++i) {
        if(!entries[i].completed)ok=false;
        else workers+=entries[i].thread!=caller;
    }
    if(workerRows)*workerRows=workers;
    return ok;
}

namespace terrainbatch {
using namespace landship::terrain;
using rowbatch::kWorldVt;
constexpr unsigned kTasks=kPoints/kColumns;
bool enabled=false,failed=false;
struct Totals {
    unsigned batches,workers,checked,diffs,faults;
    LONGLONG parallel,serial;
} totals{};
unsigned sequence=0;

struct Context {
    Sample* samples;
    unsigned char* physics;
    const unsigned char* world;
    unsigned status[kTasks];
};
void Execute(void* context,unsigned row) noexcept {
    auto& c=*static_cast<Context*>(context);
    __try {
        for(unsigned i=0;i<kColumns;++i) {
            auto& s=c.samples[row*kColumns+i];
            s.hit=Ground(image,c.physics,c.world,s.x,s.y,s.z,s.height);
        }
        c.status[row]=1;
    } __except(EXCEPTION_EXECUTE_HANDLER) { c.status[row]=2; }
}
bool Supported() noexcept {
    return solvepairs::MatchesBody(0xE4D160,0xE4D252,0x8A0E99CB9593221Full) &&
           At<void*>(image,kWorldVt+0x1B0)==image+0xE4D160 &&
           At<void*>(image,kCollector+0x10)==image+landship::terrain::kReset && At<void*>(image,kCollector+0x20)==image+0x208850;
}
bool Run(const void* system,Sample* samples,unsigned count) noexcept {
    if(!enabled || failed || !samples || count!=kPoints || !system || !Cfg().objectUpdateMT)return false;
    const auto pool=rowbatch::Attached();
    auto* const physics=pool.physics;
    const auto* const world=pool.world;
    if(system!=physics || !PrepareTerrainQueries())return false;
    Context context{samples,physics,world,{}};
    rowbatch::Row rows[kTasks]{};
    rowbatch::Prepare(Execute,&context,rows,kTasks);
    const bool measure=Cfg().debug && Cfg().perfProbe;
    const bool compare=Cfg().debug && (Cfg().perfProbe>=2 || (++sequence&63)==1);
    LARGE_INTEGER t{},u{};
    if(measure)QueryPerformanceCounter(&t);
    {
        const stepab::Blocked waiting;
        rowbatch::Dispatch(physics,rows,kTasks);
    }
    if(measure)QueryPerformanceCounter(&u);
    const auto caller=GetCurrentThreadId();
    for(unsigned i=0;i<kTasks;++i) {
        const auto status=context.status[i];
        if(status!=1) {
            failed=true;
            ++totals.faults;
            Log("HAVOKMT terrain row incomplete, serial fallback (status=%u)",status);
            return false;
        }
        totals.workers+=rows[i].thread!=caller;
    }
    ++totals.batches;
    totals.parallel+=u.QuadPart-t.QuadPart;
    if(compare) {
        if(measure)QueryPerformanceCounter(&t);
        for(unsigned i=0;i<kPoints;++i) {
            auto& s=samples[i];
            float h=0;
            const unsigned ok=Ground(image,physics,world,s.x,s.y,s.z,h);
            ++totals.checked;
            if(ok!=s.hit || (ok && std::memcmp(&h,&s.height,4))) {
                ++totals.diffs;
                failed=true;
            }
            s.hit=ok;s.height=h;
        }
        if(measure)QueryPerformanceCounter(&u);
        totals.serial+=u.QuadPart-t.QuadPart;
        if(failed)Log("HAVOKMT terrain mismatch: %u differences, using serial samples",totals.diffs);
    }
    return true;
}
void Report(double tickMs) noexcept {
    const auto& s=totals;
    if(s.batches && Cfg().perfProbe)
        Log("PERF TERRAIN batches=%u rows=%u workers=%u checked=%u diffs=%u faults=%u batch_ms=%.4f serial_ms=%.4f",
            s.batches,s.batches*kTasks,s.workers,s.checked,s.diffs,s.faults,
            static_cast<double>(s.parallel)*tickMs,static_cast<double>(s.serial)*tickMs);
    totals={};
}
} // namespace terrainbatch

extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_LandshipGroundV1(
    const void* system,landship::terrain::Sample* samples,unsigned count) noexcept {
    return terrainbatch::Run(system,samples,count);
}

bool PostSolveTicks(long long& ticks) noexcept {
    if(!probeOn || !timeWorldTasks.load(std::memory_order_relaxed))return false;
    ticks=postSolveTicks.load(std::memory_order_relaxed);
    return true;
}

// Report from the game thread outside the native graph. These totals
// overlap the queue's sleeps and must not be added to those waits.
void ReportWorldTasks(double tickMs) noexcept {
    solvepairs::ReportWindow();
    terrainbatch::Report(tickMs);
    for(std::size_t i=0;i<havokmt::kWorldTaskCount;++i) {
        auto& cost=worldCost[i];
        const unsigned calls=cost.samples.exchange(0,std::memory_order_relaxed);
        const unsigned workers=cost.workers.exchange(0,std::memory_order_relaxed);
        const auto ticks=cost.ticks.exchange(0,std::memory_order_relaxed);
        if(calls)Log("PERF WORLD %s calls=%u workers=%u ms=%.3f",havokmt::kWorldTasks[i].name,
                     calls,workers,static_cast<double>(ticks)*tickMs);
    }
}

bool InstallHavokMultithread() noexcept {
    usePool=Cfg().havokMultithread;
    if(!usePool && !Cfg().livePerf){Log("HAVOKMT off (ini HavokMultithread=0): the physics step stays on the game thread");return false;}
    __try {
        if(!CheckCode())return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("HAVOKMT refused: code unreadable");return false;}
    // 先装复位保护，最后装每帧接队列：任何时刻只要 pool 可能接着队列，复位前就一定会 close + 等待。
    const CallSite* done[1+kResetSiteCount]{};
    std::size_t count=0;
    bool ok=true;
    for(std::size_t i=0;i<kResetSiteCount && ok;++i) {
        bool changed=false;
        ok=RedirectCall(image+kResetSites[i].call,image+kReset,reinterpret_cast<void*>(&BeforeReset),changed);
        if(changed)done[count++]=&kResetSites[i];
    }
    if(ok) {
        bool changed=false;
        ok=RedirectCall(image+kStepSite.call,image+kStepNop,reinterpret_cast<void*>(&BeforeStep),changed);
        if(changed)done[count++]=&kStepSite;
    }
    if(!ok) {
        for(std::size_t i=count;i-->0;)Restore(*done[i]);
        Log("HAVOKMT refused: a call site could not be redirected (all put back): the physics step stays on the game thread");
        return false;
    }
    Log("HAVOKMT installed: requested=%d (step %#x, resets %#x %#x)",usePool ? 1 : 0,
        kStepSite.call,kResetSites[0].call,kResetSites[1].call);
    if(Cfg().debug)InstallProbe();
    solvepairs::Install();
    hitlists::Install();
    rowbatch::supported=rowbatch::Supported();
    terrainbatch::enabled=rowbatch::supported && terrainbatch::Supported();
    Log("HAVOKMT terrain query batch supported=%d",terrainbatch::enabled);
    return true;
}
}  // namespace crew
