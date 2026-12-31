// 原版 xgs 作业池的调度替换（scene_pool.h、scene_pool_logic.h、docs/re/scene-pool-re.md）。
// 派发 0x65E90 / 汇合 0x65F10 的第一条指令（都是 5 字节 mov [rsp+8],rbx）改成 E9 跳到近处的绝对跳桩 → 本文件的钩子；
// 原版路径走蹦床（那 5 字节 + 跳回 +5），逐字节就是原版。只有作业函数能接受区间（0x118FC00、0x116F610）的批次
// 由插件池接管；调用线程用 thread_local 记下「这一批是插件池的」，配对的汇合据此分流（派发与汇合在原版里总是
// 同一线程上紧挨着的一对，docs/re/scene-pool-re.md §2）。
#include "scene_pool.h"
#include "scene_pool_logic.h"
#include "edf/memory.h"
#include "edf/patch.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "plugin_work_probe.h"
#include "step_ab_wait.h"
#include <cstring>

namespace crew {
namespace {
using namespace scenepool;
using DispatchFn=void(*)(unsigned char*,Loop,void*,int);
using JoinFn=void(*)(unsigned char*);

constexpr unsigned kDispatch=0x65E90,kJoin=0x65F10;
constexpr unsigned kSceneLoop=0x118FC00,kAnimLoop=0x116F610;   // (records, first, count)，逐项调用
constexpr unsigned char kHead[5]{0x48,0x89,0x5C,0x24,0x08};     // mov [rsp+8],rbx（两个入口相同）
struct CodeRange { unsigned begin,end; std::uint64_t fnv; };
constexpr CodeRange kProtocol[]{
    {0x65E90,0x65F0C,0xC0FA4A10D70F7F33ull},    // 派发：写 +0x30/+0x20/+0x28/+0x2C，逐个 ResetEvent(done)+SetEvent(start)
    {0x65F10,0x65F71,0xF48F2FCCB9A19A9Aull},    // 汇合：逐个 WaitForSingleObject(done)，清 +0x20/+0x28/+0x30
    {0x118FC00,0x118FC3E,0x840E3A12E7492CCCull},// 128 字节记录，vt 槽 1
    {0x116F610,0x116F650,0xB485E95AEE75B12Aull},// 16 字节记录，0x1165B40(rec[0], rec[1])
};

DispatchFn stockDispatch=nullptr;
JoinFn stockJoin=nullptr;
Pool pool;
std::atomic<bool> ready{false};   // 置位前派发钩子只走原版；release / acquire 发布 pool 的配置
double tickMs=0;

// 当前线程上「派发了、还没汇合」的那一批（嵌套在作业里的派发走原版，不覆盖它）。
struct Flight { unsigned char* pool; long long began; bool mine,published,help; };
thread_local Flight flight{};
// 走原版的批次（开关关着、作业函数不认得、插件池正忙）：只在 PerfProbe 时计时，供 A/B 对照。
std::atomic<unsigned> stockBatches{0},stockJobs{0},busyFallbacks{0};
std::atomic<long long> stockTicks{0};

std::uint64_t Fnv(const unsigned char* p,std::size_t n) noexcept {
    std::uint64_t h=0xCBF29CE484222325ull;
    for(std::size_t i=0;i<n;++i)h=(h^p[i])*0x100000001B3ull;
    return h;
}
bool RangeLoop(Loop fn) noexcept {
    return fn==reinterpret_cast<Loop>(image+kSceneLoop) || fn==reinterpret_cast<Loop>(image+kAnimLoop);
}

void HookDispatch(unsigned char* p,Loop fn,void* records,int jobs) noexcept {
    const auto& c=Cfg();
    const bool measure=c.perfProbe!=0;
    const bool idle=flight.pool==nullptr;
    if(ready.load(std::memory_order_acquire) && c.scenePool && idle && RangeLoop(fn) && records) {
        if(jobs<kInlineBelow) {
            // 0 或 1 个作业：原版也要叫醒 15 个 worker 再等它们；这里调用线程直接跑（0 个就什么都不做）
            const long long t0=measure ? Qpc() : 0;
            if(jobs>0)pool.RunInline(fn,records,jobs,true,measure);
            else if(measure)pool.stats.inlined.fetch_add(1,std::memory_order_relaxed);
            if(measure)pool.stats.ticks.fetch_add(Qpc()-t0,std::memory_order_relaxed);
            flight={p,0,true,false,false};
            return;
        }
        if(pool.Acquire()) {
            pool.measure=measure;
            const bool help=c.scenePoolHelp;
            flight={p,(measure || (c.perfCombat && perfprobe::work::gameThread)) ? Qpc() : 0,true,true,help};
            pool.Publish(fn,records,jobs,true,help);
            return;
        }
        if(measure)busyFallbacks.fetch_add(1,std::memory_order_relaxed);
    }
    if(measure && idle) {
        flight={p,Qpc(),false,false,false};
        stockJobs.fetch_add(jobs>0 ? static_cast<unsigned>(jobs) : 0u,std::memory_order_relaxed);
    }
    stockDispatch(p,fn,records,jobs);
}

void HookJoin(unsigned char* p) noexcept {
    const stepab::Blocked waiting;
    Flight& f=flight;
    if(f.pool!=p || !f.mine) {
        stockJoin(p);
        if(f.pool==p) {   // 计时的原版批次
            stockTicks.fetch_add(Qpc()-f.began,std::memory_order_relaxed);
            stockBatches.fetch_add(1,std::memory_order_relaxed);
            f={};
        }
        return;
    }
    const Flight done=f;
    f={};
    if(!done.published)return;   // 已在派发时内联跑完
    const bool animate=done.began && pool.loop==reinterpret_cast<Loop>(image+kAnimLoop);
    pool.Join(done.help);
    if(done.began) {
        const auto elapsed=Qpc()-done.began;
        if(Cfg().perfProbe)pool.stats.ticks.fetch_add(elapsed,std::memory_order_relaxed);
        if(Cfg().perfCombat && perfprobe::work::gameThread) {
            auto& d=perfprobe::work::detail;
            (animate ? d.animation : d.scene)+=elapsed;
        }
    }
}

DWORD WINAPI WorkerThread(void*) noexcept {
    pool.WorkerMain();
    return 0;
}

// 5 字节入口 + FF 25 绝对跳回 +5：原版函数原样执行。
void* Trampoline(unsigned rva) noexcept {
    unsigned char code[5+14];
    std::memcpy(code,kHead,5);
    code[5]=0xFF;code[6]=0x25;std::memset(code+7,0,4);
    const auto back=reinterpret_cast<std::uintptr_t>(image+rva+5);
    std::memcpy(code+11,&back,8);
    return edf::AllocateNearCode(image+rva,code,sizeof(code));
}
bool HookEntry(unsigned rva,void* hook) noexcept {
    void* const thunk=edf::AllocateNearThunk(image+rva,hook);
    return thunk && edf::RedirectToThunk(image+rva,kHead,5,thunk,edf::Branch::kJump);
}
}  // namespace

bool InstallScenePool() noexcept {
    if(!Cfg().scenePool && !Cfg().livePerf){Log("SCENEPOOL off (ini ScenePool=0)");return false;}
    for(const auto& r:kProtocol) {
        const unsigned n=r.end-r.begin;
        if(!edf::Readable(image+r.begin,n) || Fnv(image+r.begin,n)!=r.fnv) {
            Log("SCENEPOOL refused: code at EDF+0x%X..0x%X is not the stock code",r.begin,r.end);return false;
        }
    }
    const DWORD cores=GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    // 与原版 System 池相同：逻辑核数 − 1（0x1191845，_Thrd_hardware_concurrency() − 1）
    const unsigned maximum=cores>1 ? (cores-1<64 ? cores-1 : 64) : 0;
    const unsigned requested=static_cast<unsigned>(Cfg().sceneWorkers);
    const unsigned workers=requested && requested<maximum ? requested : maximum;
    if(!workers){Log("SCENEPOOL off: one processor");return false;}
    stockDispatch=reinterpret_cast<DispatchFn>(Trampoline(kDispatch));
    stockJoin=reinterpret_cast<JoinFn>(Trampoline(kJoin));
    if(!stockDispatch || !stockJoin){Log("SCENEPOOL refused: no trampoline page");return false;}
    pool.mxcsr=0x1F80;            // 新线程的默认值：原版 worker 跑作业时的 MXCSR
    pool.SetSpin(20.0,50.0);
    LARGE_INTEGER f;QueryPerformanceFrequency(&f);tickMs=1000.0/static_cast<double>(f.QuadPart);
    // 先装汇合：只装上汇合时它对每一批都走原版（flight 从不标成插件池的）；ready 置位前派发钩子也只走原版。
    if(!HookEntry(kJoin,reinterpret_cast<void*>(&HookJoin))){Log("SCENEPOOL refused: join entry not patched");return false;}
    if(!HookEntry(kDispatch,reinterpret_cast<void*>(&HookDispatch))){Log("SCENEPOOL refused: dispatch entry not patched (join forwards to stock)");return false;}
    // 两个入口都装上之后、ready 之前才建 worker：装失败时不留下空转的线程。ready 之前没有批次能发布到插件池，
    // pool.workers 只在这里写，之后由 ready 的 release / acquire 发布给派发线程。
    unsigned started=0;
    for(unsigned i=0;i<workers;++i) {
        HANDLE h=CreateThread(nullptr,0,&WorkerThread,nullptr,0,nullptr);
        if(!h)break;
        SetThreadDescription(h,L"EDF6VehicleCrew scene pool");
        CloseHandle(h);
        ++started;
    }
    // 已建的线程睡在票据上，没有批次就永远不醒；少建几个只是少几个帮手（汇合线程自己能跑完全部，0 个时强制帮忙）。
    pool.workers=started;
    ready.store(true,std::memory_order_release);
    Log("SCENEPOOL installed: %u worker threads (of %u wanted), dispatch / join at EDF+0x%X / 0x%X",started,workers,kDispatch,kJoin);
    return true;
}

void ReportScenePool(unsigned frames) noexcept {
    if(!ready.load(std::memory_order_acquire) || !Cfg().perfProbe)return;
    Stats& s=pool.stats;
    const unsigned batches=s.batches.exchange(0),inlined=s.inlined.exchange(0),jobs=s.jobs.exchange(0);
    const unsigned chunks=s.chunks.exchange(0),caller=s.callerChunks.exchange(0),wakes=s.wakes.exchange(0);
    const unsigned sleeps=s.joinSleeps.exchange(0);
    const long long ticks=s.ticks.exchange(0),wait=s.waitTicks.exchange(0);
    const unsigned sb=stockBatches.exchange(0),sj=stockJobs.exchange(0),busy=busyFallbacks.exchange(0);
    const long long st=stockTicks.exchange(0);
    if(!batches && !inlined && !sb)return;
    const double per=frames ? 1.0/frames : 0.0;
    Log("PERF SCENEPOOL frames=%u batches=%u inline=%u jobs=%u chunks=%u caller=%u wakes=%u join_sleeps=%u ms=%.4f wait_ms=%.4f "
        "stock_batches=%u stock_jobs=%u stock_ms=%.4f busy=%u ms_per_frame=%.4f stock_ms_per_frame=%.4f",
        frames,batches,inlined,jobs,chunks,caller,wakes,sleeps,static_cast<double>(ticks)*tickMs,static_cast<double>(wait)*tickMs,
        sb,sj,static_cast<double>(st)*tickMs,busy,static_cast<double>(ticks)*tickMs*per,static_cast<double>(st)*tickMs*per);
}
}  // namespace crew
