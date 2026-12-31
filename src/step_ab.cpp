#include "step_ab.h"
#include "plugin_log.h"
#include <algorithm>
#include <cstdio>

namespace crew::stepab {
namespace {
constexpr unsigned kRetrySteps=300;
Note notes[8]{};
unsigned mask=0;
std::uint64_t said=0;   // asked, installed and usable items of the last status lines
std::uint32_t first=0;
struct Segment {
    unsigned index,steps;
    int on;
    double objects,from;
    Cost windows[kWindows];
} segment{};
unsigned population=0;
double (*rateOf)() noexcept=&threadcpu::Rate;
std::uint32_t retryAt=0;
bool retrying=false;

// Seconds since 1970, as tools/busy_gate.py writes its pauses.
double Clock() noexcept {
    FILETIME t;
    GetSystemTimePreciseAsFileTime(&t);
    return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime)<<32|t.dwLowDateTime)-116444736000000000ull)/1e7;
}
// A busy machine can spoil a calibration (thread_cpu.h Rate: ask again later): only a good one is kept.
bool Calibrated(std::uint32_t step) noexcept {
    if(meter.scale.cyclesPerMs)return true;
    if(retrying && static_cast<std::int32_t>(step-retryAt)<0)return false;
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    meter.scale={static_cast<double>(freq.QuadPart)/1000,rateOf()*1000};
    retrying=!meter.scale.cyclesPerMs;
    if(!retrying)return true;
    retryAt=step+kRetrySteps;
    Log("STEPAB waits: thread cycle calibration failed, again in %u steps",kRetrySteps);
    return false;
}
void Finish(bool publish) noexcept {
    char text[768]{};
    std::size_t pos=0;
    const auto add=[&](const char* part,int length) noexcept {
        if(length<=0 || pos+static_cast<std::size_t>(length)+1>=sizeof text)return;
        text[pos++]=' ';
        std::copy_n(part,length,text+pos);
        pos+=length;
    };
    const double n=segment.steps;
    Cost all{};
    char part[256];
    for(unsigned i=0;i<kWindows;++i) {
        all.Add(segment.windows[i]);
        if(segment.steps)add(part,std::snprintf(part,sizeof part,"%s=%.4f",kWindowNames[i],segment.windows[i].Total()/n));
    }
    // The frames' work after the steps: a frame's, and what it comes to a step.
    if(segment.steps)add(part,std::snprintf(part,sizeof part,"frames=%u frame=%.4f framestep=%.4f",meter.frames,
                                            meter.frames ? meter.frame.Total()/meter.frames : 0.0,meter.frame.Total()/n));
    meter.frames=0;
    meter.frame={};
    for(auto note:notes)if(note) {   // also empties what each of them counted
        const int length=note(part,sizeof part);
        if(length<static_cast<int>(sizeof part))add(part,length);
    }
    if(publish && segment.steps)
        Log("STEPAB seg=%u on=%s steps=%u objects=%.0f cost=%.4f cpu=%.4f blocked=%.4f wall=%.4f from=%.2f to=%.2f%s",
            segment.index,segment.on<0 ? "off" : kKinds[segment.on].name,segment.steps,segment.objects/n,
            all.Total()/n,all.cpu/n,all.blocked/n,all.wall/n,segment.from,Clock(),text);
    segment={};
}
// The asked items that are installed and switched on. The others would be measured against themselves.
unsigned Usable(const Config& cfg) noexcept {
    const auto asked=static_cast<unsigned>(cfg.stepAb);
    unsigned installed=ready.load(std::memory_order_acquire);
    if((installed&kUnitParts)==kUnitParts)installed|=kUnits;
    unsigned usable=0;
    for(unsigned i=0;i<kItems;++i)
        if(asked&installed&(1u<<i) && (i==static_cast<unsigned>(Item::units) ? cfg.unitDecideMT : switches[i].On(cfg)))usable|=1u<<i;
    static_assert(3*kItems<=64);
    const auto told=std::uint64_t{asked}|std::uint64_t{asked&installed}<<kItems|std::uint64_t{usable}<<(2*kItems);
    if(said!=told) {
        said=told;
        for(unsigned i=0;i<kItems;++i)if(asked&(1u<<i))
            Log("STEPAB item %s: %s",kKinds[i].name,usable&(1u<<i) ? "in the rotation" :
                installed&(1u<<i) ? "LEFT OUT, its own switch is off" : "LEFT OUT, not installed");
    }
    return usable;
}
void Rotate(std::uint32_t step) noexcept {
    const Turn turn=TurnOf(step-first,mask);
    if(turn.segment!=segment.index || !segment.from) {
        Finish(true);
        segment.from=Clock();
    }
    segment.index=turn.segment;
    segment.on=turn.on;
    const unsigned running=turn.on<0 ? 0 : Expand(1u<<turn.on);
    meter.held.store(Expand(mask)&~running,std::memory_order_relaxed);
    if(!turn.counted)return;
    std::fill_n(meter.windows,kWindows,Cost{});
    meter.waitMs=0;
    meter.depth=0;
    meter.simulated=false;
    meter.thread.store(GetCurrentThreadId(),std::memory_order_relaxed);
    meter.wall=Ticks();
    meter.cycles=threadcpu::Cycles();
}
}

void AddNote(Note note) noexcept {
    for(auto& slot:notes)if(!slot){slot=note;return;}
}
void Reset() noexcept {
    meter.framing=false;
    meter.thread.store(0,std::memory_order_relaxed);
    meter.held.store(0,std::memory_order_relaxed);
    mask=0;
    said=0;
    retrying=false;   // a new mission starts its step count again
    Finish(false);
}
void Begin(std::uint32_t step,unsigned objects) noexcept {
    const auto& cfg=Cfg();
    if(!cfg.stepAb && !mask)return;
    meter.thread.store(0,std::memory_order_relaxed);   // the step before may have left early
    meter.framing=false;
    const unsigned next=Usable(cfg);
    if(mask!=next) {
        if(mask) {
            const auto told=said;
            Reset();
            said=told;
        }
        if(!next || !Calibrated(step))return;
        Finish(false);   // what the notes counted before the rotation
        first=step;
        mask=next;
    }
    if(!mask)return;
    population=objects;
    Rotate(step);
}
void End() noexcept {
    Mark(Window::rest);
    if(!Measuring())return;
    meter.thread.store(0,std::memory_order_relaxed);
    if(!meter.simulated)return;
    for(unsigned i=0;i<kWindows;++i)segment.windows[i].Add(meter.windows[i]);
    segment.objects+=population;
    meter.framing=true;
    ++segment.steps;
}
}
