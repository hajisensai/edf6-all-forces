// The processor time the calling thread itself had, in microseconds: the wall clock counts what the thread was pushed off the
// processor or stood waiting (for a page, a lock) as well, this does not. From QueryThreadCycleTime, GetThreadTimes being whole
// 15.6 ms; its unit is the machine's, so it is measured once against the wall clock (Rate).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <cstdint>

namespace crew::threadcpu {
inline std::uint64_t Cycles() noexcept {
    ULONG64 c=0;
    return QueryThreadCycleTime(GetCurrentThread(),&c) ? c : 0;
}
// The cycles a microsecond, of `n` spins' readings: a spin pushed off the processor reads low, so the highest, and only when
// another one agrees within 1 % (0: not known).
inline double Agreed(double* rates,int n) noexcept {
    if(n<2)return 0.0;
    std::sort(rates,rates+n);
    return rates[n-1]>0.0 && rates[n-2]>rates[n-1]*0.99 ? rates[n-1] : 0.0;
}
// Spins the calling thread for 8 x 0.5 ms.
inline double Rate() noexcept {
    constexpr int kSpins=8;
    double rates[kSpins]{};
    LARGE_INTEGER f,a,b;
    QueryPerformanceFrequency(&f);
    for(double& r:rates) {
        const std::uint64_t c0=Cycles();
        QueryPerformanceCounter(&a);
        do QueryPerformanceCounter(&b); while((b.QuadPart-a.QuadPart)*2000<f.QuadPart);
        const std::uint64_t c1=Cycles();
        if(c0 && c1>c0)r=static_cast<double>(c1-c0)*static_cast<double>(f.QuadPart)/(static_cast<double>(b.QuadPart-a.QuadPart)*1.0e6);
    }
    return Agreed(rates,kSpins);
}
}  // namespace crew::threadcpu
