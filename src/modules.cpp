// The module registry's frame passes (module.h): the ticks and the vehicle steps of module_table.h, each under its
// module's fault guard, and the fault policy (module_logic.h FaultStreak; docs/notes/module-registry.md).
#include "module_table.h"
#include "creep_probe.h"
#include "plugin_work_probe.h"
#include "hudtext.h"
#include <cstring>
#include <cwchar>
#include "edf_layout.h"

namespace crew::modules {
namespace {

// The faults: each module's under its own id. A fault in an entry (logged per module at most every kFaultLogMs, with how
// many so far this mission) skips that entry this time, not every entry after it; kFaultLimit frames in a row of faults
// in one entry take its module off for the rest of the mission (Disable).
constexpr ULONGLONG kFaultLogMs=10000;
constexpr std::size_t kTickCount=sizeof(kTicks)/sizeof(kTicks[0]);
constexpr std::size_t kStepCount=sizeof(kVehicleSteps)/sizeof(kVehicleSteps[0]);
// The registry is statically checked for phase order. Visit each entry
// once per vehicle, preserving its original index for diagnostics.
constexpr std::size_t kVehiclePhaseCount=static_cast<std::size_t>(VehiclePhase::kFrame)+1;
struct PhaseRanges {
    std::size_t starts[kVehiclePhaseCount+1]{};
    constexpr PhaseRanges() {
        std::size_t index=0;
        for(std::size_t p=0;p<kVehiclePhaseCount;++p) {
            starts[p]=index;
            while(index<kStepCount && static_cast<std::size_t>(kVehicleSteps[index].phase)==p)++index;
        }
        starts[kVehiclePhaseCount]=index;
    }
};
constexpr PhaseRanges phases{};
static_assert(phases.starts[kVehiclePhaseCount]==kStepCount,"unindexed vehicle phase");
// Compact per-(phase, vehicle class) entry lists computed at compile time so RunVehicle
// skips unrelated class callbacks without entering GuardedVehicle SEH wrappers.
constexpr std::size_t kVehicleClassSlots=28;   // crew.cpp kClasses[0..26] + kFixedWingClass(27)
static_assert(kStepCount<=255,"vehicle step index fits in uint8_t");
struct ClassDispatch {
    std::uint8_t indices[kVehiclePhaseCount][kVehicleClassSlots][kStepCount]{};
    std::uint8_t counts[kVehiclePhaseCount][kVehicleClassSlots]{};
    constexpr ClassDispatch() {
        for(std::size_t p=0;p<kVehiclePhaseCount;++p) {
            for(std::size_t c=0;c<kVehicleClassSlots;++c) {
                std::uint8_t n=0;
                const std::uint32_t bit=1u<<c;
                for(std::size_t i=phases.starts[p];i<phases.starts[p+1];++i) {
                    if(kVehicleSteps[i].classes & bit)indices[p][c][n++]=static_cast<std::uint8_t>(i);
                }
                counts[p][c]=n;
            }
        }
    }
};
constexpr ClassDispatch classDispatch{};
// The last fault's code and where (an EDF.dll RVA when `inGame`): the module's off line names it, the logged one or not.
struct Faults { unsigned count; ULONGLONG loggedAt; DWORD code; bool inGame; std::uintptr_t at; } faults[kModuleCount]{};
FaultStreak tickStreaks[kTickCount]{},stepStreaks[kStepCount]{};
ULONGLONG stepLastFrame[kStepCount]{};
perfprobe::work::Cost tickCosts[kTickCount]{},vehicleCosts[kStepCount]{};
bool off[kModuleCount]{};   // taken off this mission (the game thread's: the passes and the mission's start run there)

// The HUD's notice of a module taken off (ModuleNotice; hud.cpp ModuleBanner reads it on the draw thread).
SRWLOCK noticeLock=SRWLOCK_INIT;
wchar_t noticeText[160]{};
ULONGLONG noticeAt=0;

int EntryFault(Id id,const EXCEPTION_POINTERS* e) noexcept {
    const auto m=static_cast<std::size_t>(id);
    Faults& f=faults[m];
    ++f.count;
    const auto at=static_cast<const unsigned char*>(e->ExceptionRecord->ExceptionAddress);
    f.code=e->ExceptionRecord->ExceptionCode;
    f.inGame=at>=image && at<image+0x22CE000;
    f.at=f.inGame ? static_cast<std::uintptr_t>(at-image) : reinterpret_cast<std::uintptr_t>(at);
    const ULONGLONG now=GetTickCount64();
    if(f.loggedAt && now-f.loggedAt<kFaultLogMs)return EXCEPTION_EXECUTE_HANDLER;
    f.loggedAt=now;
    Log("FAULT %s: %08lX at %s%llX (%u so far; the step is skipped, the others go on)",kModules[m].name,f.code,
        f.inGame ? "EDF+" : "",static_cast<unsigned long long>(f.at),f.count);
    return EXCEPTION_EXECUTE_HANDLER;
}
// Each true: the entry faulted (its run cut short where the fault was).
bool GuardedTick(const TickEntry& e) noexcept {
    bool faulted=false;
    __try { e.run(); } __except(EntryFault(e.id,GetExceptionInformation())) { faulted=true; }
    return faulted;
}
bool GuardedVehicle(const VehicleEntry& e,unsigned char* v,int cls) noexcept {
    bool faulted=false;
    __try { e.run(v,cls); } __except(EntryFault(e.id,GetExceptionInformation())) { faulted=true; }
    return faulted;
}

// Module `m` off for the rest of the mission: its entries skipped from now on, its reset run now (what its faulted runs
// left half written dropped, what it held of the game's objects let go, as at a mission's start) under the guard (its
// state is what faulted), the line written to the log at once (a crash after this still has it), and the HUD told.
// `pass` / `entry`: the entry that reached the limit (kTicks / kVehicleSteps and its index there).
void Disable(std::size_t m,const char* pass,std::size_t entry) noexcept {
    off[m]=true;
    const Faults f=faults[m];
    const ResetRun reset=ResetModule(static_cast<Id>(m));
    Log("MODULE %s off for the rest of the mission: %s[%zu] faulted in %u frames in a row (%u faults so far, the last "
        "%08lX at %s%llX); %s; the other modules go on",kModules[m].name,pass,entry,kFaultLimit,f.count,f.code,
        f.inGame ? "EDF+" : "",static_cast<unsigned long long>(f.at),
        !reset.entries ? "it keeps no state" : reset.faulted ? "its reset faulted too" : "its state reset");
    FlushLog();
    wchar_t text[160];
    _snwprintf_s(text,_countof(text),_TRUNCATE,hudtext::Tr(hudtext::Tx::moduleOff),kModules[m].name);
    AcquireSRWLockExclusive(&noticeLock);
    std::memcpy(noticeText,text,sizeof(text));noticeAt=GetTickCount64();
    ReleaseSRWLockExclusive(&noticeLock);
}
}  // namespace

void RunTicks() noexcept {
    const ULONGLONG frame=GameFrame();
    const auto& cfg=Cfg();
    const bool timed=cfg.debug && cfg.perfProbe;
    for(std::size_t i=0;i<kTickCount;++i) {
        const auto& e=kTicks[i];
        const auto m=static_cast<std::size_t>(e.id);
        if(off[m])continue;
        const LONGLONG start=timed ? perfprobe::work::Now() : 0;
        if(tickStreaks[i].Run(frame,GuardedTick(e)))Disable(m,"kTicks",i);
        if(timed)tickCosts[i].Add(perfprobe::work::Now()-start);
    }
}

void RunVehicle(VehiclePhase phase,unsigned char* v,int cls,bool enabled) noexcept {
    const ULONGLONG frame=GameFrame();
    const auto& cfg=Cfg();
    const bool timed=cfg.debug && cfg.perfProbe;
    const auto p=static_cast<std::size_t>(phase);
    if(p>=kVehiclePhaseCount)return;
    const bool indexed=cls>=0 && static_cast<std::size_t>(cls)<kVehicleClassSlots;
    const std::size_t count=indexed ? classDispatch.counts[p][cls] : (phases.starts[p+1]-phases.starts[p]);
    const auto* const list=indexed ? classDispatch.indices[p][cls] : nullptr;
    for(std::size_t k=0;k<count;++k) {
        const std::size_t i=indexed ? list[k] : (phases.starts[p]+k);
        const auto& e=kVehicleSteps[i];
        const auto m=static_cast<std::size_t>(e.id);
        if(!(enabled || (e.flags & kRunsWhenDisabled)) || off[m])continue;
        if(e.flags & kOncePerFrame) {
            if(stepLastFrame[i]==frame)continue;
            stepLastFrame[i]=frame;
        }
        if(creep::Off(creep::kSteps) && e.id!=Id::kGroundDrive)continue;   // the probe's (creep_probe.h)
        const LONGLONG start=timed ? perfprobe::work::Now() : 0;
        if(stepStreaks[i].Run(frame,GuardedVehicle(e,v,cls)))Disable(m,"kVehicleSteps",i);
        if(timed)vehicleCosts[i].Add(perfprobe::work::Now()-start);
    }
}

void ReportWork(unsigned frames,unsigned steps,double tickMs) noexcept {
    const auto& cfg=Cfg();
    const bool emit=cfg.debug && cfg.perfProbe && frames;
    const auto report=[&](const char* pass,const char* function,perfprobe::work::Cost& cost) noexcept {
        if(emit)Log("PERF PLUGIN %s %s: %u calls %.4f ms total, %u frames %u steps",
                    pass,function,cost.calls,static_cast<double>(cost.ticks)*tickMs,frames,steps);
        cost={};
    };
    report("tick","KeyConfigTick",perfprobe::work::keyConfig);
    report("hook","DamageObservers",perfprobe::work::damageObservers);
    report("hook","DamageNumbers",perfprobe::work::damageNumbers);
    for(std::size_t i=0;i<kTickCount;++i)report("tick",kTicks[i].function,tickCosts[i]);
    for(std::size_t i=0;i<kStepCount;++i)report("vehicle",kVehicleSteps[i].function,vehicleCosts[i]);
    for(unsigned i=0;i<perfprobe::work::kAirStages;++i) {
        auto& cost=perfprobe::work::airCosts[i];
        if(emit && cost.calls)Log("PERF FLIGHT %s samples=%u ms=%.4f steps=%u",perfprobe::work::airNames[i],
                                   cost.calls,static_cast<double>(cost.ticks)*tickMs,steps);
        cost={};
    }
    report("walk","game",perfprobe::work::gameWalks);
    auto others=perfprobe::work::TakeWorkerWalks();
    report("walk","workers",others);
}

void ClearFaults() noexcept {
    for(auto& f:faults)f=Faults{};
    for(auto& s:tickStreaks)s=FaultStreak{};
    for(auto& s:stepStreaks)s=FaultStreak{};
    for(auto& f:stepLastFrame)f=0;
    for(auto& o:off)o=false;
    AcquireSRWLockExclusive(&noticeLock);
    noticeAt=0;
    ReleaseSRWLockExclusive(&noticeLock);
}

bool ModuleNotice(wchar_t* out,std::size_t capacity) noexcept {
    constexpr ULONGLONG kShowMs=8000;
    AcquireSRWLockShared(&noticeLock);
    const bool fresh=noticeAt && GetTickCount64()-noticeAt<=kShowMs && out && capacity;
    if(fresh)_snwprintf_s(out,capacity,_TRUNCATE,L"%ls",noticeText);
    ReleaseSRWLockShared(&noticeLock);
    return fresh;
}

void SoundNow(std::uint64_t ms) noexcept { soundMs=ms; }

}  // namespace crew::modules
