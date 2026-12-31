#pragma once
// The running step's clock (step_ab.h). Header-only: the pools take their waits through it with nothing else to link.
#include "step_ab_logic.h"
#include "thread_cpu.h"
#include <atomic>

namespace crew::stepab {
// Only the game thread writes any of it.
struct Meter {
    std::atomic<DWORD> thread{0};     // measuring a step on this thread; 0: not now
    std::atomic<unsigned> held{0};    // the items whose switch is off now; other threads ask too
    Scale scale{};
    unsigned depth=0;
    double waitMs=0;
    long long wall=0;                 // the last mark
    std::uint64_t cycles=0;
    Cost windows[kWindows]{};         // of the step under way
    bool simulated=false;             // not a step of the paused game
    bool framing=false;               // the last step counted: so does the frame's work after it
    unsigned frames=0;                // of the segment: how often that work ran, and its cost
    Cost frame{};
};
inline Meter meter;

inline long long Ticks() noexcept {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
inline bool Measuring() noexcept {
    const DWORD thread=meter.thread.load(std::memory_order_relaxed);
    return thread && thread==GetCurrentThreadId();
}
// What ran since the last mark was this window's.
inline void Mark(Window window) noexcept {
    if(!Measuring())return;
    auto& m=meter;
    const auto cycles=threadcpu::Cycles();
    const auto wall=Ticks();
    m.windows[static_cast<unsigned>(window)].Add({m.scale.Cpu(cycles-m.cycles),m.waitMs,m.scale.Wall(wall-m.wall)});
    m.simulated|=window==Window::physics;
    m.waitMs=0;
    m.cycles=cycles;
    m.wall=wall;
}
// Work of the frame outside its steps: the sound's (0x705946, 0x705957), which frames without a step do too. It is the
// running segment's while the last step before it counted. Around the stretch on the game thread, never inside a step or
// another one; `whole` on the one stretch every such frame has, which counts the frames.
struct FrameWork {
    explicit FrameWork(bool whole) noexcept : counted(meter.framing && !Measuring()) {
        if(!counted)return;
        meter.frames+=whole;
        meter.waitMs=0;
        meter.depth=0;
        meter.thread.store(GetCurrentThreadId(),std::memory_order_relaxed);
        wall=Ticks();
        cycles=threadcpu::Cycles();
    }
    ~FrameWork() {
        if(!counted)return;
        const auto spent=threadcpu::Cycles()-cycles;
        meter.frame.Add({meter.scale.Cpu(spent),meter.waitMs,meter.scale.Wall(Ticks()-wall)});
        meter.thread.store(0,std::memory_order_relaxed);
    }
    FrameWork(const FrameWork&)=delete;
    FrameWork& operator=(const FrameWork&)=delete;
private:
    bool counted;
    long long wall=0;
    std::uint64_t cycles=0;
};
// A stretch in which the game thread waits for workers. Nested ones count once.
struct Blocked {
    Blocked() noexcept : counted(Measuring()) {
        if(!counted || meter.depth++)return;
        wall=Ticks();
        cycles=threadcpu::Cycles();
    }
    ~Blocked() {
        if(!counted || --meter.depth)return;
        const auto spent=threadcpu::Cycles()-cycles;
        meter.waitMs+=meter.scale.Wait(Ticks()-wall,spent);
    }
    Blocked(const Blocked&)=delete;
    Blocked& operator=(const Blocked&)=delete;
private:
    bool counted;
    long long wall=0;
    std::uint64_t cycles=0;
};
}
