// Direct PerfProbe times. The registry passes only run on the game thread. Live enemy visitors can also run on
// workers. Keep their total separate so parallel wall times cannot inflate the game's per-frame budget.
#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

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
// Keep source names in the same record as their interval's total. The logger
// has a 1000-byte line body, so even the worst case here leaves >380 bytes
// for frame counters. Extra or unidentifiable kinds remain in the total.
struct HitCounts {
    static constexpr unsigned capacity=12,chars=40,bytes=capacity*(chars+11)+1;
    struct Source { char name[chars]{}; unsigned hits=0; };
    Source sources[capacity]{};
    unsigned total=0,used=0;
    void Add(const wchar_t* name) noexcept {
        ++total;
        if(!name || !*name)return;
        char key[chars];
        unsigned n=0;
        for(;n<chars && name[n];++n) {
            const wchar_t c=name[n];
            if(c>=L'A' && c<=L'Z')key[n]=static_cast<char>(c+(L'a'-L'A'));
            else if((c>=L'a' && c<=L'z') || (c>=L'0' && c<=L'9') || c==L'_')key[n]=static_cast<char>(c);
            else return; // no display names, paths or separators in counter fields
        }
        if(n==chars)return;
        key[n]=0;
        for(unsigned i=0;i<used;++i)if(!std::strcmp(sources[i].name,key)){++sources[i].hits;return;}
        if(used==capacity)return;
        std::memcpy(sources[used].name,key,n+1);
        sources[used++].hits=1;
    }
    // Called after releasing the worker lock. Always include an explicit
    // anonymous count so a truncated or missing list cannot look complete.
    unsigned Format(char (&out)[bytes]) const noexcept {
        unsigned listed=0;
        std::size_t pos=0;
        for(unsigned i=0;i<used;++i) {
            const auto& s=sources[i];
            const int n=std::snprintf(out+pos,bytes-pos,"%s%s:%u",i ? "," : "",s.name,s.hits);
            if(n<0 || static_cast<std::size_t>(n)>=bytes-pos){out[pos]=0;break;}
            pos+=n;listed+=s.hits;
        }
        if(!pos){out[0]='-';out[1]=0;}
        return total-listed;
    }
};
struct Combat {
    std::atomic<unsigned> player{0},squad{0},support{0},enemy{0},anonymous{0};
    SRWLOCK hitLock=SRWLOCK_INIT;
    HitCounts hits{};
    void Hit(const wchar_t* source) noexcept {
        // PerfProbe without the source breakdown keeps the atomic-only path.
        if(!source){anonymous.fetch_add(1,std::memory_order_relaxed);return;}
        AcquireSRWLockExclusive(&hitLock);
        hits.Add(source);
        ReleaseSRWLockExclusive(&hitLock);
    }
    HitCounts TakeHits() noexcept {
        AcquireSRWLockExclusive(&hitLock);
        auto out=hits;
        out.total+=anonymous.exchange(0,std::memory_order_relaxed);
        hits.total=hits.used=0;
        ReleaseSRWLockExclusive(&hitLock);
        return out;
    }
    void Clear() noexcept {
        player.store(0,std::memory_order_relaxed);
        squad.store(0,std::memory_order_relaxed);
        support.store(0,std::memory_order_relaxed);
        enemy.store(0,std::memory_order_relaxed);
        TakeHits();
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
