// The performance panel's numbers (perf_hud.h).
#include "perf_hud.h"

#include <psapi.h>

#include "config.h"
#include "plugin_log.h"
#include "plugin_work_probe.h"

namespace crew::perfhud {

namespace {
double tickMs=0;
bool chained=false;
Period period{};
long long lastFrame=0;
ULONGLONG periodAt=0,cpuAt=0;
unsigned late170=0;
// Match the half-second combat counters. Use only adjacent samples, never
// charge load times or stretches with telemetry disabled to the next row.
double OtherCores(ULONGLONG now,double game) noexcept {
    static ULONGLONG last=0,busy=0;
    FILETIME idle,kernel,user;
    if(!GetSystemTimes(&idle,&kernel,&user)){last=0;return -1.;}
    const auto value=[](FILETIME t) {return (static_cast<ULONGLONG>(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
    const auto current=value(kernel)+value(user)-value(idle);
    double result=-1.;
    if(last && last==periodAt && now>last && current>=busy) {
        const double total=static_cast<double>(current-busy)/(10000.*static_cast<double>(now-last));
        result=total>game ? total-game : 0.;
    }
    last=now;
    busy=current;
    return result;
}
SRWLOCK lock=SRWLOCK_INIT;
Readout shown{};

ULONGLONG ProcessCpu100ns() noexcept {
    FILETIME c,e,k,u;
    if(!GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u))return 0;
    return (static_cast<ULONGLONG>(k.dwHighDateTime)<<32 | k.dwLowDateTime)+
           (static_cast<ULONGLONG>(u.dwHighDateTime)<<32 | u.dwLowDateTime);
}

void Publish(ULONGLONG now) noexcept {
    Readout r=Means(period,tickMs);
    const ULONGLONG cpu=ProcessCpu100ns();
    if(cpuAt && periodAt && now>periodAt && cpu>=cpuAt)
        r.cpuCores=static_cast<double>(cpu-cpuAt)/10000.0/static_cast<double>(now-periodAt);
    cpuAt=cpu;
    PROCESS_MEMORY_COUNTERS_EX m{};
    m.cb=sizeof(m);
    if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m)))
        r.commitMb=static_cast<double>(m.PrivateUsage)/(1024.0*1024.0);
    // the game thread after a scene step: the team manager is the scripts' (GetTeamObjectCount takes its lock)
    r.enemies=TeamObjectCount(1);r.team=TeamObjectCount(0);r.friends=TeamObjectCount(2);
    r.at=now;
    if(Cfg().debug) {   // the raw period (what the panel's means come from)
        const Period& p=period;
        Log("PERFHUD frames=%u steps=%u calls %u/%u/%u/%u/%u/%u/%u ms %.1f/%.1f/%.1f/%.1f/%.1f/%.1f/%.1f",p.frames,p.steps,
            p.calls[0],p.calls[1],p.calls[2],p.calls[3],p.calls[4],p.calls[5],p.calls[6],
            static_cast<double>(p.scope[0])*tickMs,static_cast<double>(p.scope[1])*tickMs,
            static_cast<double>(p.scope[2])*tickMs,static_cast<double>(p.scope[3])*tickMs,
            static_cast<double>(p.scope[4])*tickMs,static_cast<double>(p.scope[5])*tickMs,
            static_cast<double>(p.scope[6])*tickMs);
        if(Cfg().perfProbe || Cfg().perfCombat) {
            auto& events=perfprobe::work::combat;
            const auto hits=events.TakeHits();
            char sources[perfprobe::work::HitCounts::bytes];
            const unsigned anonymous=hits.Format(sources);
            static unsigned serial=0;
            Log("PERFCOMBAT frames=%u steps=%u ms=%.4f worst=%.4f enemies=%d team=%d friends=%d "
                "rounds_player=%u rounds_squad=%u rounds_support=%u rounds_enemy=%u enemy_hits=%u late=%u cpu=%.3f other=%.3f "
                "period=%u unlisted=%u sources=%s",
                p.frames,p.steps,static_cast<double>(p.frameSum)*tickMs,r.worstMs,r.enemies,r.team,r.friends,
                events.player.exchange(0,std::memory_order_relaxed),events.squad.exchange(0,std::memory_order_relaxed),
                events.support.exchange(0,std::memory_order_relaxed),events.enemy.exchange(0,std::memory_order_relaxed),
                hits.total,late170,r.cpuCores,OtherCores(now,r.cpuCores),++serial,anonymous,sources);
        }
    }
    AcquireSRWLockExclusive(&lock);
    shown=r;
    ReleaseSRWLockExclusive(&lock);
}
}  // namespace

void ScopeEnded(unsigned index,long long ticks) noexcept {
    if(index>=kScopes)return;
    if(ticks>0)period.scope[index]+=ticks;
    ++period.calls[index];
    if(index==kCamera)++period.steps;   // the step's last phase
}

void FrameMarked(long long now) noexcept {
    if(!tickMs) {
        LARGE_INTEGER hz;QueryPerformanceFrequency(&hz);
        tickMs=1000.0/static_cast<double>(hz.QuadPart);
    }
    if(lastFrame) {
        const long long d=now-lastFrame;
        if(d>0 && static_cast<double>(d)*tickMs<1000.0) {   // a load or a pause between: not a frame
            ++period.frames;period.frameSum+=d;
            if(static_cast<double>(d)*tickMs>1000.0/170.0)++late170;
            if(d>period.frameWorst)period.frameWorst=d;
        }
    }
    lastFrame=now;
    const ULONGLONG at=GetTickCount64();
    if(!periodAt){periodAt=at;cpuAt=ProcessCpu100ns();period=Period{};late170=0;return;}
    if(at-periodAt<kPublishMs)return;
    if(Cfg().perfHud || Cfg().perfCombat)Publish(at);
    else cpuAt=ProcessCpu100ns();
    periodAt=at;
    period=Period{};
    late170=0;
}

void ScopesChained(bool all) noexcept { chained=all; }

bool Latest(Readout* out) noexcept {
    if(!chained)return false;
    static Readout last{};   // the draw thread's: a publish under way leaves the one before (never waited on)
    if(TryAcquireSRWLockShared(&lock)) {
        last=shown;
        ReleaseSRWLockShared(&lock);
    }
    const Readout r=last;
    if(!r.at || GetTickCount64()-r.at>kFreshMs)return false;
    *out=r;
    return true;
}
}  // namespace crew::perfhud
