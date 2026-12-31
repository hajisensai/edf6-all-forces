#include "edf/cost_ruler.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <atomic>

namespace edf::ruler {
namespace {
constexpr std::uint32_t kLine=64;
constexpr std::uint32_t kNearLines=1u<<15;   // 2 MB: twice the L2 of the machines this runs on
constexpr std::uint32_t kFarLines=1u<<20;    // 64 MB
constexpr unsigned kNearSteps=kNearLines/8,kFarSteps=256;
std::atomic<std::uint64_t> sink{0};   // the results go somewhere: the work stays

std::uint64_t Cycles() noexcept {
    ULONG64 c=0;
    return QueryThreadCycleTime(GetCurrentThread(),&c) ? c : 0;
}
// Every line of a set of a power of two once, in an order no prefetcher follows.
constexpr std::uint32_t Next(std::uint32_t at) noexcept { return at*1664525u+1013904223u; }

__declspec(noinline) std::uint64_t Clock(std::uint64_t x) noexcept {
    for(unsigned i=0;i<12000;++i)x=x*0x5851F42D4C957F2Dull+i;
    return x;
}
__declspec(noinline) std::uint64_t Core(std::uint64_t x) noexcept {
    alignas(64) static const std::uint64_t kTable[8]={3,5,7,11,13,17,19,23};
    constexpr std::uint64_t kMul=0x5851F42D4C957F2Dull;
    std::uint64_t a=x,b=x+1,c=x+2,d=x+3,e=x+4,f=x+5,g=x+6,h=x+7;
    for(unsigned i=0;i<6000;++i) {
        a=a*kMul+kTable[a>>61];b=b*kMul+kTable[b>>61];c=c*kMul+kTable[c>>61];d=d*kMul+kTable[d>>61];
        e=(e^(e>>29))+kTable[e&7];f=(f^(f>>31))+kTable[f&7];g=(g^(g>>27))+kTable[g&7];h=(h^(h>>25))+kTable[h&7];
    }
    return a^b^c^d^e^f^g^h;
}
// `steps` lines a chain, `N` chains at once; each address waits for the line before it in its chain (the lines hold zeros).
template<unsigned N> __declspec(noinline) std::uint64_t Walk(const unsigned char* set,std::uint32_t mask,std::uint32_t* at,
                                                             unsigned steps) noexcept {
    for(unsigned i=0;i<steps;++i)
        for(unsigned n=0;n<N;++n)
            at[n]=Next(at[n])+*reinterpret_cast<const volatile std::uint32_t*>(set+static_cast<std::size_t>(at[n]&mask)*kLine);
    std::uint64_t all=0;
    for(unsigned n=0;n<N;++n)all+=at[n];
    return all;
}
}  // namespace

unsigned Compiler() noexcept { return _MSC_FULL_VER; }

Ruler::~Ruler() { if(set_)VirtualFree(set_,0,MEM_RELEASE); }

bool Ruler::Prepare() noexcept {
    if(set_)return true;
    constexpr std::size_t bytes=static_cast<std::size_t>(kNearLines+kFarLines)*kLine;
    auto* const p=static_cast<unsigned char*>(VirtualAlloc(nullptr,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    if(!p)return false;
    for(std::size_t i=0;i<bytes;i+=4096)*reinterpret_cast<volatile unsigned char*>(p+i)=0;   // its own pages, not the shared zero one
    std::uint32_t at=1;
    for(auto& s:starts_){s=at;for(unsigned i=0;i<kNearSteps;++i)at=Next(at);}
    at=GetCurrentThreadId()*2654435761u;
    for(auto& s:far_){s=at;for(unsigned i=0;i<kFarLines/4;++i)at=Next(at);}
    set_=p;
    return true;
}

bool Ruler::Take(Reading* out,std::uint64_t* spent) noexcept {
    if(!set_)return false;
    const auto began=Cycles();
    std::uint32_t near8[8];
    std::uint64_t sum=Clock(seed_)&1;   // warm: the code and the counters, untimed
    std::uint64_t t[kParts+1];
    t[0]=Cycles();
    seed_=Clock(seed_);
    t[1]=Cycles();
    sum+=Core(seed_);
    t[2]=Cycles();
    for(unsigned n=0;n<8;++n)near8[n]=starts_[n];
    sum+=Walk<8>(set_,kNearLines-1,near8,kNearSteps);   // brings the set in
    for(unsigned n=0;n<8;++n)near8[n]=starts_[n];
    const auto l3=Cycles();
    sum+=Walk<8>(set_,kNearLines-1,near8,kNearSteps);
    t[3]=Cycles();
    sum+=Walk<4>(set_+static_cast<std::size_t>(kNearLines)*kLine,kFarLines-1,far_,kFarSteps);
    t[4]=Cycles();
    sink.fetch_add(sum,std::memory_order_relaxed);
    out->cycles[kClock]=t[1]-t[0];
    out->cycles[kCore]=t[2]-t[1];
    out->cycles[kL3]=t[3]-l3;
    out->cycles[kDram]=t[4]-t[3];
    if(spent)*spent=t[4]-began;
    return began && t[4]>t[3];
}
}  // namespace edf::ruler
