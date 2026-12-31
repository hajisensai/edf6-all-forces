#pragma once
#include <cstdint>
#include "idle_slot.h"

namespace crew::stepab {
// In StepAb's bit order. tools/step_ab_report.py ITEMS repeats the names (step_ab_report_test compares them).
enum class Item : unsigned char { crowdPose,enlist,ball,distant,teamWake,bulletBlocks,commitFold,wheels,seats,sound,units,slot5,idleAnim,count };
constexpr unsigned kItems=static_cast<unsigned>(Item::count);
struct Kind {
    const char* name;
    unsigned settle;   // steps after a switch until nothing of the other side is left: not counted
};
constexpr Kind kKinds[]={
    {"crowdPose",60},{"enlist",60},{"ball",60},{"distant",60},{"teamWake",60},
    {"bulletBlocks",240},   // the bullets of the other side live on with their blocks
    {"commitFold",60},{"wheels",60},{"seats",60},{"sound",60},
    {"units",420},   // 600 steps each way for UnitStats=10, including its 300-step warm-up
    {"slot5",60},{"idleAnim",60},
};
static_assert(sizeof kKinds/sizeof *kKinds==kItems);
constexpr unsigned kCountedSteps=180;

constexpr unsigned kUnitParts=(1u<<static_cast<unsigned>(Item::wheels))|(1u<<static_cast<unsigned>(Item::seats));
constexpr unsigned kUnits=1u<<static_cast<unsigned>(Item::units);
constexpr unsigned Expand(unsigned bits) noexcept { return bits&kUnits ? bits|kUnitParts : bits; }

struct Turn { bool counted; int on; unsigned segment; };

// All items off, one on, all off, the next one on ...: every item once a cycle. An off segment settles the item before it.
constexpr Turn TurnOf(std::uint32_t steps,unsigned mask) noexcept {
    int order[kItems]{};
    unsigned n=0,cycle=0;
    for(unsigned i=0;i<kItems;++i)if(mask&(1u<<i)) {
        order[n++]=static_cast<int>(i);
        cycle+=2*(kKinds[i].settle+kCountedSteps);
    }
    if(!n)return {false,-1,0};
    unsigned segment=steps/cycle*2*n,left=steps%cycle;
    for(unsigned half=0;;++half) {
        const int own=order[half/2],prior=order[(half/2+n-1)%n];
        const unsigned settle=kKinds[half&1 ? own : prior].settle;
        if(left<settle+kCountedSteps)return {left>=settle,half&1 ? own : -1,segment+half};
        left-=settle+kCountedSteps;
    }
}

// Where a step's cost went. The windows tile the step.
enum class Window : unsigned char { ai,slot4,bullet,physics,slot5,rest,count };
constexpr unsigned kWindows=static_cast<unsigned>(Window::count);
constexpr const char* kWindowNames[kWindows]={"ai","slot4","bullet","physics","slot5","rest"};

struct Scale {
    double ticksPerMs,cyclesPerMs;
    double Wall(long long ticks) const noexcept { return static_cast<double>(ticks)/ticksPerMs; }
    double Cpu(std::uint64_t cycles) const noexcept { return static_cast<double>(cycles)/cyclesPerMs; }
    double Wait(long long ticks,std::uint64_t cycles) const noexcept {
        const double wait=Wall(ticks)-Cpu(cycles);
        return wait>0 ? wait : 0;
    }
};
struct Cost {
    double cpu,blocked,wall;
    double Total() const noexcept { return cpu+blocked; }
    void Add(const Cost& c) noexcept { cpu+=c.cpu;blocked+=c.blocked;wall+=c.wall; }
};
}
