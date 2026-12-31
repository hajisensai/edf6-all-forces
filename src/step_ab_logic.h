#pragma once
#include <cstdint>

namespace crew::stepab {
enum class Item : unsigned char { pose,enlist,ball,distant,count };
constexpr unsigned kSegmentSteps=300,kSettleSteps=60;
struct Turn { bool rotating,counted; int on; unsigned segment; };

constexpr Turn TurnOf(std::uint32_t stepsSinceStart,unsigned mask) noexcept {
    constexpr unsigned items=static_cast<unsigned>(Item::count);
    mask&=(1u<<items)-1;
    if(!mask)return {false,false,-1,0};
    const unsigned segment=stepsSinceStart/kSegmentSteps;
    Turn turn{true,stepsSinceStart%kSegmentSteps>=kSettleSteps,-1,segment};
    if(segment&1) {
        unsigned n=0;
        for(unsigned bits=mask;bits;bits&=bits-1)++n;
        unsigned index=(segment/2)%n;
        for(unsigned i=0;i<items;++i)if(mask&(1u<<i)) {
            if(!index){turn.on=static_cast<int>(i);break;}
            --index;
        }
    }
    return turn;
}

struct Segment {
    unsigned index,steps;
    int on;
    double cost,cpu,blocked,wall;
};
struct Scale {
    double ticksPerMs,cyclesPerMs;
    double Wait(long long ticks,std::uint64_t cycles) const noexcept {
        const double wait=static_cast<double>(ticks)/ticksPerMs-static_cast<double>(cycles)/cyclesPerMs;
        return wait>0 ? wait : 0;
    }
    void Accumulate(Segment& s,long long ticks,std::uint64_t cycles,double wait) const noexcept {
        const double cpu=static_cast<double>(cycles)/cyclesPerMs;
        ++s.steps;
        s.cpu+=cpu;
        s.blocked+=wait;
        s.wall+=static_cast<double>(ticks)/ticksPerMs;
        s.cost+=cpu+wait;
    }
};
}
