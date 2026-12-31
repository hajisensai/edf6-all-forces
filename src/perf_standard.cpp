#include "perf_standard.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>

#include "edf/cost_ruler.h"
#include "plugin_log.h"
#include "thread_cpu.h"

namespace crew::perfstandard {
bool on=false;
namespace {
namespace ruler=edf::ruler;
constexpr long long kWindowMs=1000,kRulerMs=100;
constexpr unsigned kReadings=32;   // a window's at most, a thread

struct Cost { std::uint64_t cycles=0;long long ticks=0; };
struct Mark { std::uint64_t cycles;long long ticks; };
long long Qpc() noexcept { LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart; }
Mark Now() noexcept { return {threadcpu::Cycles(),Qpc()}; }
void Add(Cost& to,const Mark& from,const Mark& end) noexcept {
    if(end.cycles>from.cycles)to.cycles+=end.cycles-from.cycles;
    to.ticks+=end.ticks-from.ticks;
}
struct Work {
    Cost game,step,draw,phase[kPhases];
    void Add(const Work& w) noexcept {
        const auto add=[](Cost& a,const Cost& b){a.cycles+=b.cycles;a.ticks+=b.ticks;};
        add(game,w.game);add(step,w.step);add(draw,w.draw);
        for(unsigned i=0;i<kPhases;++i)add(phase[i],w.phase[i]);
    }
};

// One thread's readings of the window: the thread writes, the game thread takes them.
struct Gauge {
    ruler::Ruler ruler;
    SRWLOCK lock=SRWLOCK_INIT;
    ruler::Reading readings[kReadings];
    unsigned count=0;
    std::uint64_t spent=0;   // all of it since the start
    long long last=0;
    void Run(long long now,long long hz) noexcept {
        if(last && (now-last)*1000<kRulerMs*hz)return;
        last=now;
        ruler::Reading r;
        std::uint64_t cost=0;
        if(!ruler.Take(&r,&cost))return;
        AcquireSRWLockExclusive(&lock);
        if(count<kReadings)readings[count++]=r;
        spent+=cost;
        ReleaseSRWLockExclusive(&lock);
    }
    // The middle reading of each part (one that an interrupt landed in does not count), then an empty window.
    unsigned Take(std::uint64_t (&middle)[ruler::kParts],std::uint64_t* total) noexcept {
        AcquireSRWLockExclusive(&lock);
        const unsigned n=count;
        std::uint64_t of[kReadings];
        for(unsigned p=0;p<ruler::kParts;++p) {
            for(unsigned i=0;i<n;++i)of[i]=readings[i].cycles[p];
            std::sort(of,of+n);
            middle[p]=n ? of[n/2] : 0;
        }
        count=0;
        *total=spent;
        ReleaseSRWLockExclusive(&lock);
        return n;
    }
};
Gauge gameGauge,renderGauge;
std::atomic<HANDLE> renderThread{nullptr};

// The game thread's.
long long hz=1;
bool open=false,fenced=false,inUpdate=false;
Mark frameAt{},updateAt{},drawAt{},phaseAt{};
Work frame{},window{};
std::uint64_t drawInUpdate=0;long long drawInUpdateTicks=0;
unsigned frames=0,steps=0;
long long worst=0,lastFrame=0;
struct Edge { long long qpc=0;std::uint64_t tsc=0,render=0,process=0;long long busy=0,all=0,own=0; } edge{};

long long Ticks(const FILETIME& t) noexcept { return static_cast<long long>(static_cast<std::uint64_t>(t.dwHighDateTime)<<32|t.dwLowDateTime); }
Edge EdgeNow(long long now) noexcept {
    Edge e;
    e.qpc=now;e.tsc=__rdtsc();
    ULONG64 c=0;
    if(const HANDLE h=renderThread.load(std::memory_order_acquire);h && QueryThreadCycleTime(h,&c))e.render=c;
    if(QueryProcessCycleTime(GetCurrentProcess(),&c))e.process=c;
    FILETIME idle,kernel,user,created,exited;
    if(GetSystemTimes(&idle,&kernel,&user)){e.all=Ticks(kernel)+Ticks(user);e.busy=e.all-Ticks(idle);}
    if(GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user))e.own=Ticks(kernel)+Ticks(user);
    return e;
}

void Write(const Edge& end) noexcept {
    std::uint64_t g[ruler::kParts],r[ruler::kParts],gameSpent=0,renderSpent=0;
    static std::uint64_t gameBefore=0,renderBefore=0;
    const unsigned gn=gameGauge.Take(g,&gameSpent),rn=renderGauge.Take(r,&renderSpent);
    const std::uint64_t ownGame=gameSpent-gameBefore,ownRender=renderSpent-renderBefore;
    gameBefore=gameSpent;renderBefore=renderSpent;
    const auto less=[](std::uint64_t a,std::uint64_t b) noexcept {return a>b ? a-b : 0;};
    const std::uint64_t render=edge.render && end.render ? less(end.render-edge.render,ownRender) : 0;
    const std::uint64_t process=less(end.process-edge.process,ownGame+ownRender);
    const long long all=end.all-edge.all;
    SYSTEM_INFO si{};GetSystemInfo(&si);
    const double cores=si.dwNumberOfProcessors;
    const double busy=all>0 ? static_cast<double>(end.busy-edge.busy)/static_cast<double>(all)*cores : 0.;
    const double own=all>0 ? static_cast<double>(end.own-edge.own)/static_cast<double>(all)*cores : 0.;
    const auto& w=window;
    Log("PERF STD ruler=%u.%u begin=%lld end=%lld hz=%lld tsc=%llu frames=%u steps=%u worst=%lld game=%llu/%lld step=%llu/%lld "
        "draw=%llu/%lld ai=%llu/%lld pre=%llu/%lld havok=%llu/%lld object=%llu/%lld camera=%llu/%lld render=%llu process=%llu "
        "game_ruler=%u:%llu/%llu/%llu/%llu render_ruler=%u:%llu/%llu/%llu/%llu spent=%llu others=%.2f cores=%.0f",
        ruler::kVersion,ruler::Compiler(),edge.qpc,end.qpc,hz,end.tsc-edge.tsc,frames,steps,worst,
        w.game.cycles,w.game.ticks,w.step.cycles,w.step.ticks,w.draw.cycles,w.draw.ticks,
        w.phase[0].cycles,w.phase[0].ticks,w.phase[1].cycles,w.phase[1].ticks,w.phase[2].cycles,w.phase[2].ticks,
        w.phase[3].cycles,w.phase[3].ticks,w.phase[4].cycles,w.phase[4].ticks,render,process,
        gn,g[0],g[1],g[2],g[3],rn,r[0],r[1],r[2],r[3],ownGame+ownRender,busy>own ? busy-own : 0.,cores);
}
}  // namespace

void Start() noexcept {
    LARGE_INTEGER f;QueryPerformanceFrequency(&f);
    hz=f.QuadPart;
    if(!threadcpu::Cycles() || !gameGauge.ruler.Prepare() || !renderGauge.ruler.Prepare()) {
        Log("PERF STD off: no thread cycles or no memory for the ruler");
        return;
    }
    on=true;
}

void Frame(unsigned stepsBefore) noexcept {
    const long long now=Qpc();
    if(open) {
        ++frames;steps+=stepsBefore;
        worst=(std::max)(worst,now-lastFrame);
        window.Add(frame);
    }
    if(!edge.qpc)edge=EdgeNow(now);
    else if((now-edge.qpc)*1000>=kWindowMs*hz) {
        const Edge end=EdgeNow(now);
        Write(end);
        edge=end;
        window=Work{};frames=steps=0;worst=0;
    }
    gameGauge.Run(now,hz);
    lastFrame=now;
    frame=Work{};fenced=false;open=true;
    frameAt=Now();
}
void UpdateBegin() noexcept { updateAt=phaseAt=Now();drawInUpdate=0;drawInUpdateTicks=0;inUpdate=true; }
void UpdateEnd() noexcept {
    Cost all;
    Add(all,updateAt,Now());
    frame.step.cycles+=all.cycles>drawInUpdate ? all.cycles-drawInUpdate : 0;
    frame.step.ticks+=all.ticks-drawInUpdateTicks;
    inUpdate=false;
}
void DrawBegin() noexcept { drawAt=Now(); }
void DrawEnd() noexcept {
    const Mark end=Now();
    Cost all;
    Add(all,drawAt,end);
    frame.draw.cycles+=all.cycles;frame.draw.ticks+=all.ticks;
    if(inUpdate){drawInUpdate+=all.cycles;drawInUpdateTicks+=all.ticks;phaseAt=end;}
}
void PhaseEnd(unsigned phase) noexcept {
    if(phase>=kPhases || !inUpdate)return;
    const Mark end=Now();
    Add(frame.phase[phase],phaseAt,end);
    phaseAt=end;
}
void Fence() noexcept {
    if(fenced || !open)return;
    fenced=true;
    Add(frame.game,frameAt,Now());
}
void Presented() noexcept {
    if(!renderThread.load(std::memory_order_relaxed))
        renderThread.store(OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,GetCurrentThreadId()),std::memory_order_release);
    renderGauge.Run(Qpc(),hz);
}
}  // namespace crew::perfstandard
