// The clock the damaged buildings are given in a test (Yard's `clock`). Beside the cases that measure, it goes on by what is spent on it
// and by nothing else: a tick's share of the time is then as much work on any machine, however busy, and a case ends the same each time.
#pragma once
#include <chrono>
#include <thread>

namespace crew::voxel::testclock {
inline constexpr double kQuick=0.0005;          // ms
inline bool real=true;                          // the machine's own: for what measures how long something takes
inline double at=1;                             // ms
inline double asked=kQuick;                     // ms that go by whenever it is read: how slow the machine is, and no wait for it is without end
inline double Machine() noexcept { return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
inline double Now() noexcept { return real ? Machine() : at+=asked; }
inline void Spend(double ms) noexcept {         // something of the game's takes so long
    if(!real){at+=ms;return;}
    for(const double from=Machine();Machine()-from<ms;){}
}
inline void Wait(double ms) {                   // the same, the thread asleep meanwhile
    if(!real)at+=ms;
    else std::this_thread::sleep_for(std::chrono::duration<double,std::milli>(ms));
}
}
