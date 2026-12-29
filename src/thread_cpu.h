// The processor time the calling thread itself had, in microseconds: the wall clock counts what the thread was pushed off the
// processor or stood waiting (for a page, a lock) as well, this does not. From QueryThreadCycleTime, GetThreadTimes being whole
// 15.6 ms; its unit is the machine's, so it is measured against the wall clock (Rate).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <cstdint>
#include <intrin.h>

namespace crew::threadcpu {
inline std::uint64_t Cycles() noexcept {
    ULONG64 c=0;
    return QueryThreadCycleTime(GetCurrentThread(),&c) ? c : 0;
}
// The share of a stretch in which the calling thread had a processor: its cycles against the clock both are counted by, so nothing is
// measured beforehand and a busy machine cannot spoil it. 1 when it is not told.
struct Stretch {
    std::uint64_t cycles=Cycles(),clock=__rdtsc();
    double Share() const noexcept {
        const std::uint64_t c=Cycles(),t=__rdtsc();
        return cycles!=0 && c>=cycles && t>clock ? (std::min)(static_cast<double>(c-cycles)/static_cast<double>(t-clock),1.0) : 1.0;
    }
};
// The cycles a microsecond, of `n` spins' readings: a spin pushed off the processor reads low, so the highest, and only when
// another one agrees within 1 % (0: not known).
inline double Agreed(double* rates,int n) noexcept {
    if(n<2)return 0.0;
    std::sort(rates,rates+n);
    return rates[n-1]>0.0 && rates[n-2]>rates[n-1]*0.99 ? rates[n-1] : 0.0;
}
// One spin: the thread's own cycles, the processor's time stamp counter and the wall clock (`ticks` of QueryPerformanceFrequency) over it.
struct Spin { std::uint64_t cycles=0,tsc=0,ticks=0; };
// The cycles a microsecond from one spin that was not pushed off: Windows counts a thread's cycles in the time stamp counter's own, so a
// spin whose two agree within 1 % had the processor throughout. On a busy machine that takes one spin of many, where Agreed wants two
// alike in few. 0: this one was pushed off (or the machine counts otherwise).
inline double Whole(const Spin& s,std::uint64_t frequency) noexcept {
    if(!s.tsc || !s.ticks || s.cycles*100<s.tsc*99 || s.cycles*100>s.tsc*101)return 0.0;
    return static_cast<double>(s.tsc)*static_cast<double>(frequency)/(static_cast<double>(s.ticks)*1.0e6);
}
// Spins the calling thread until a spin of 0.2 ms was whole, 64 at most (13 ms); 0: none was, nor did two agree. Ask again later.
inline double Rate() noexcept {
    constexpr int kSpins=64;
    double rates[kSpins]{};
    LARGE_INTEGER f,a,b;
    QueryPerformanceFrequency(&f);
    for(double& r:rates) {
        const std::uint64_t c0=Cycles(),t0=__rdtsc();
        QueryPerformanceCounter(&a);
        do QueryPerformanceCounter(&b); while((b.QuadPart-a.QuadPart)*5000<f.QuadPart);
        const std::uint64_t t1=__rdtsc(),c1=Cycles();
        if(!c0 || c1<=c0)continue;
        if(const double whole=Whole({c1-c0,t1-t0,static_cast<std::uint64_t>(b.QuadPart-a.QuadPart)},static_cast<std::uint64_t>(f.QuadPart));whole>0.0)return whole;
        r=static_cast<double>(c1-c0)*static_cast<double>(f.QuadPart)/(static_cast<double>(b.QuadPart-a.QuadPart)*1.0e6);
    }
    return Agreed(rates,kSpins);
}
}  // namespace crew::threadcpu
