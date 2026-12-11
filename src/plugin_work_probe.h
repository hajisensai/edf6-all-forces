// Direct PerfProbe times. The registry passes only run on the game thread. Live enemy visitors can also run on
// workers. Keep their total separate so parallel wall times cannot inflate the game's per-frame budget.
#pragma once
#include <Windows.h>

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
inline Cost keyConfig{},gameWalks{},workerWalks{};
// Only the frame anchor's thread records these. The two scopes are disjoint:
// damage observers surround the native handler, numbers run inside it.
inline Cost damageObservers{},damageNumbers{};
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
