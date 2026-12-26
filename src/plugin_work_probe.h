// Direct PerfProbe times. The registry passes only run on the game thread. Live enemy visitors can also run on
// workers. Keep their total separate so parallel wall times cannot inflate the game's per-frame budget.
#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>

namespace crew::perfprobe::work {
struct Cost {
    unsigned calls=0;
    LONGLONG ticks=0;
    void Add(LONGLONG elapsed) noexcept { ++calls;ticks+=elapsed; }
};
inline LONGLONG Now() noexcept {
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    return qpc.QuadPart;
}

inline thread_local bool gameThread=false,insideWalk=false;

// Non-overlapping checkpoints for sampled game-thread aircraft updates.
// The inner Wing sequence is included in JetMotion, reported separately.
enum class Air : unsigned { JetStart,Stores,Orders,Select,Clearance,Guidance,Formation,JetMotion,JetEnd,
                            Ahead,Guard,Controls,Visual,HeliSense,HeliRest,Count };
inline constexpr const char* airNames[]={"jet_start","stores","orders","select","clearance","guidance","formation","jet_motion",
                                         "jet_end","wing_ahead","wing_guard","wing_controls","wing_visual","heli_sense","heli_rest"};
inline constexpr unsigned kAirStages=static_cast<unsigned>(Air::Count);
static_assert(sizeof(airNames)/sizeof(airNames[0])==kAirStages);
inline Cost airCosts[kAirStages]{};
inline thread_local bool sampleAir=false;
struct AirClock {
    LONGLONG start=sampleAir ? Now() : 0;
    void Mark(Air stage) noexcept {
        if(!start)return;
        const auto now=Now();
        airCosts[static_cast<unsigned>(stage)].Add(now-start);
        start=now;
    }
};
inline Cost keyConfig{},gameWalks{},workerWalks{};
// Only the frame anchor's thread records these. The two scopes are disjoint:
// damage observers surround the native handler, numbers run inside it.
inline Cost damageObservers{},damageNumbers{};
// Spawn and damage hooks can run on workers. Count completed events, never attempts to fire.
// The game thread drains each counter once per performance panel period.
struct Combat {
    std::atomic<unsigned> player{0},squad{0},support{0},enemy{0},enemyHits{0};
    void Clear() noexcept {
        player.store(0,std::memory_order_relaxed);
        squad.store(0,std::memory_order_relaxed);
        support.store(0,std::memory_order_relaxed);
        enemy.store(0,std::memory_order_relaxed);
        enemyHits.store(0,std::memory_order_relaxed);
    }
};
inline Combat combat{};
// The render thread finishes its world views before the signal command.
// Drain at that signal, not the next input sample. This work overlaps gameplay.
struct WorldCosts {
    std::atomic<std::uint64_t> cycles{0};
    std::atomic<LONGLONG> ticks{0};
};
inline WorldCosts views{};
// Subsets of the existing phase times, only on the frame anchor's thread.
// A nested native call can contribute to more than one column.
struct Detail {
    LONGLONG bullets=0,watch=0,modules=0,animation=0,scene=0,report=0;
};
inline thread_local Detail detail{};
inline SRWLOCK workerLock=SRWLOCK_INIT;

inline Cost TakeWorkerWalks() noexcept {
    AcquireSRWLockExclusive(&workerLock);
    const Cost cost=workerWalks;
    workerWalks={};
    ReleaseSRWLockExclusive(&workerLock);
    return cost;
}

template<class Walk> bool MeasureWalk(bool enabled,Walk&& walk) noexcept {
    if(!enabled || insideWalk)return walk();
    const LONGLONG begin=Now();
    insideWalk=true;
    bool result=false;
    __try { result=walk(); }
    __finally {   // visitors may fault into their caller's SEH guard
        insideWalk=false;
        const LONGLONG elapsed=Now()-begin;
        if(gameThread)gameWalks.Add(elapsed);
        else {
            AcquireSRWLockExclusive(&workerLock);
            workerWalks.Add(elapsed);
            ReleaseSRWLockExclusive(&workerLock);
        }
    }
    return result;
}
}  // namespace crew::perfprobe::work
