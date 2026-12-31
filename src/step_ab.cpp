#include "step_ab.h"
#include "thread_cpu.h"
#include "config.h"
#include "plugin_log.h"
#include <atomic>

namespace crew::stepab {
namespace {
Note notes[4]{};
unsigned mask=0;
std::uint32_t first=0;
Segment segment{};
Scale scale{};
double population=0,waitMs=0;
bool measuring=false;
unsigned blockedDepth=0;
// The items whose switch is off now; other threads ask too.
std::atomic<unsigned> held{0};
double (*rateOf)() noexcept=&threadcpu::Rate;
std::uint32_t retryAt=0;
bool retrying=false;
long long startWall=0;
std::uint64_t startCycles=0;

long long Now() noexcept {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
// A busy machine can spoil a calibration (thread_cpu.h Rate: ask again later): only a good one is kept.
bool Calibrated(std::uint32_t step) noexcept {
    if(scale.cyclesPerMs)return true;
    if(retrying && static_cast<std::int32_t>(step-retryAt)<0)return false;
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    scale={static_cast<double>(freq.QuadPart)/1000,rateOf()*1000};
    retrying=!scale.cyclesPerMs;
    if(!retrying)return true;
    retryAt=step+kSegmentSteps;
    Log("STEPAB waits: thread cycle calibration failed, again in %u steps",kSegmentSteps);
    return false;
}
void Finish(bool publish) noexcept {
    char suffix[1024]{};
    std::size_t pos=0;
    for(auto note:notes)if(note) {
        char part[256]{};
        const int length=note(part,sizeof part);
        if(length>0 && static_cast<std::size_t>(length)<sizeof part) {
            suffix[pos++]=' ';
            std::copy_n(part,length,suffix+pos);
            pos+=length;
        }
    }
    const double n=segment.steps;
    if(publish && segment.steps)
        Log("STEPAB seg=%u on=%d steps=%u objects=%.0f cost=%.4f cpu=%.4f blocked=%.4f wall=%.4f%.*s",
            segment.index,segment.on,segment.steps,population/n,segment.cost/n,segment.cpu/n,
            segment.blocked/n,segment.wall/n,static_cast<int>(pos),suffix);
    segment={};
    population=0;
}
}

void AddNote(Note note) noexcept {
    for(auto& slot:notes)if(!slot){slot=note;return;}
}
void Reset() noexcept {
    measuring=false;
    mask=0;
    held.store(0,std::memory_order_relaxed);
    retrying=false;   // a new mission starts its step count again
    Finish(false);
}
bool On(Item item) noexcept {
    return !(held.load(std::memory_order_relaxed)&(1u<<static_cast<unsigned>(item)));
}
void Begin(std::uint32_t step) noexcept {
    const unsigned next=static_cast<unsigned>(Cfg().stepAb);
    if(!(mask|next))return;
    if(mask!=next) {
        if(mask)Reset();
        if(!next || !Calibrated(step))return;
        Finish(false);   // what the notes counted before the rotation
        first=step;
        mask=next;
    }
    const Turn turn=TurnOf(step-first,mask);
    if(turn.segment!=segment.index)Finish(true);
    segment.index=turn.segment;
    segment.on=turn.on;
    held.store(turn.on<0 ? mask : mask&~(1u<<turn.on),std::memory_order_relaxed);
    measuring=turn.counted;
    if(!measuring)return;
    waitMs=0;
    blockedDepth=0;
    startWall=Now();
    startCycles=threadcpu::Cycles();
}
void Population(unsigned objects) noexcept {
    if(measuring)population+=objects;
}
void End() noexcept {
    if(!measuring)return;
    const auto cycles=threadcpu::Cycles();
    scale.Accumulate(segment,Now()-startWall,cycles-startCycles,waitMs);
    measuring=false;
}
Blocked::Blocked() noexcept : outer(measuring && !blockedDepth++) {
    if(!outer)return;
    wall=Now();
    cycles=threadcpu::Cycles();
}
Blocked::~Blocked() {
    if(!measuring)return;
    --blockedDepth;
    if(!outer)return;
    const auto elapsed=threadcpu::Cycles()-cycles;
    waitMs+=scale.Wait(Now()-wall,elapsed);
}
}
