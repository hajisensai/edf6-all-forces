// `probe streamworld aistep x= y= z=` (src/streamworld.cpp AiStepTick; tests/autopilot/stock_ai_step.py): how long one step of the game's
// AI takes on any map, the game's own too, read as `SWPROP summary ai_behind_ms` reads it: the most of each ten seconds. The player
// is held where no route leads for the middle of it. Nothing else is touched. No game, no Windows: tools/streamworld_shift_check.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace aistep {
constexpr unsigned long long kRowMs=10000,kHereMs=40000,kAwayMs=40000,kBackMs=10000;
constexpr unsigned long long kOutAt=kHereMs,kHomeAt=kHereMs+kAwayMs,kOverAt=kHomeAt+kBackMs;
constexpr float kMost=20000.0f;   // m from the map's middle a place may be

// The row a time since the start is in; a step asked for while the player was out may still run in the last one: `away` as well.
constexpr int RowOf(unsigned long long ms) noexcept { return static_cast<int>(ms/kRowMs); }
constexpr bool OutAt(unsigned long long ms) noexcept { return ms>=kOutAt && ms<kHomeAt; }
constexpr bool AwayRow(int row) noexcept { return static_cast<unsigned long long>(row)*kRowMs>=kOutAt; }

struct Most {
    int row=0;
    double ms=0.0;
    // One frame's reading. True: the row before it is over, `overRow` and `overMs` are its.
    bool Add(unsigned long long since,double behind,int& overRow,double& overMs) noexcept {
        const int now=RowOf(since);
        const bool over=now!=row;
        if(over){overRow=row;overMs=ms;row=now;ms=0.0;}
        ms=(std::max)(ms,behind);
        return over;
    }
};

// "aistep x=757 y=60 z=-300": true, `to` the place. False: another probe's (`mine` false) or not whole.
inline bool Parse(const char* args,float to[3],bool& mine) noexcept {
    mine=args && !std::strncmp(args,"aistep",6) && (!args[6] || args[6]==' ');
    if(!mine)return false;
    int used=0;
    if(sscanf_s(args,"aistep x=%f y=%f z=%f%n",&to[0],&to[1],&to[2],&used)!=3 || used<=0 || args[used])return false;
    for(int i=0;i<3;++i)if(!(std::fabs(to[i])<=kMost))return false;
    return true;
}
}  // namespace aistep
