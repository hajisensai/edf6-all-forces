// The game's tick clock (0x11DAE60, docs/re/frame-pacing-re.md) read the way the game reads it, to know how long the frame
// step has to wait for the next tick (frame_pacing.cpp TickWait). Pure arithmetic, checked offline by
// tools/frame_pacing_check.cpp.
//
// 0x11DAE60: elapsed = QPC - base (base: 0x2139D10, a QPC reading taken at start-up); period = freq*100/5994 (a tick is
// 1/59.94 s); n = (elapsed - last)/period, unsigned 64-bit; when n >= 1, last += n*period (last: 0x2139D18, the QPC
// offset from base of the tick boundary the game last stepped to). The next boundary is therefore base + last + period.
#pragma once
#include <cstdint>
#include <cstring>
#include <cstddef>
#include <intrin.h>

namespace crew::pacing {
// One DeviceInit invocation. The game builds this record on its own
// stack and stores its copy of SampleDesc in the renderer. Override only
// the count in a private copy. Keep the game's standard sample pattern,
// dimensions, flags, handles and buffer sizes byte-for-byte.
struct alignas(16) DeviceParams {
    unsigned char handles[0x10];
    std::uint32_t samples,quality;
    unsigned char settings[0x18];
};
static_assert(sizeof(DeviceParams)==0x30 && offsetof(DeviceParams,samples)==0x10 && offsetof(DeviceParams,quality)==0x14);
// The only opt-in surface for the isolated offline benchmark. Keep the
// application's window, sample pattern and saved settings unchanged.
struct TrialExtent {
    unsigned w=0,h=0;
    constexpr bool operator==(TrialExtent b) const noexcept {return w==b.w && h==b.h;}
};
constexpr TrialExtent kMeasureExtent{3840,2160};
constexpr TrialExtent kWideClient{2944,1080};
// The game centres 16:9 content independently of its physical window.
// When letterbox is enabled, x/y are offsets inside the physical window.
// When disabled, the visible viewport is the full physical size and the
// two original offset getters return zero. Require the complete tuple.
constexpr bool WideSurface(TrialExtent raw,TrialExtent client,TrialExtent visible,
                           TrialExtent content,TrialExtent offset,unsigned mode) noexcept {
    return mode==2 && raw==kWideClient && client==raw && content==TrialExtent{1920,1080} &&
           ((visible==content && offset==TrialExtent{512,0}) || (visible==raw && offset==TrialExtent{}));
}
constexpr bool MeasurementSurface(bool explicitRequest,bool enabled,bool debug,bool measuring,
                                  bool native,bool translated,bool samples,bool driver,bool vr) noexcept {
    return explicitRequest && enabled && debug && measuring && native && !translated && !samples && driver && !vr;
}
constexpr bool MeasurementWindow(TrialExtent raw,TrialExtent viewport,TrialExtent content,unsigned mode,
                                 unsigned samples,unsigned quality,bool hidden,bool offline,
                                 TrialExtent client={},TrialExtent offset={}) noexcept {
    if(!hidden || !offline || samples!=8 || quality!=0xffffffffu)return false;
    if(raw==kWideClient)return WideSurface(raw,client,viewport,content,offset,mode);
    return (mode==0 || mode==2) && raw==viewport && raw==content && offset==TrialExtent{} &&
           (raw==TrialExtent{1920,1080} || raw==kMeasureExtent);
}
constexpr bool MeasurementResult(TrialExtent internal,TrialExtent colour,unsigned sourceSamples,
                                 TrialExtent chain,TrialExtent back,unsigned outputSamples,
                                 bool windowed,bool unchanged) noexcept {
    return internal==kMeasureExtent && colour==internal && sourceSamples==8 &&
           chain==internal && back==internal && outputSamples==1 && windowed && unchanged;
}
constexpr bool MeasurementMsaa(int requested,bool debug,bool measuring,bool flip,bool translated) noexcept {
    return (requested==4 || requested==8) && debug && measuring && !flip && !translated;
}
inline bool SampleCopy(const void* native,int requested,DeviceParams& copy) noexcept {
    if(!native || (requested!=4 && requested!=8))return false;
    std::memcpy(&copy,native,sizeof(copy));
    if(copy.samples!=8u || copy.quality!=0xFFFFFFFFu)return false;
    copy.samples=static_cast<std::uint32_t>(requested);
    return true;
}
// Optional combat experiment. One logical processor per physical core,
// respecting the process mask. Leave the first cores to the scheduler.
struct CorePair {
    unsigned game=64,render=64;
    constexpr bool valid() const noexcept {return game<64 && render<64 && game!=render;}
};
constexpr CorePair ChooseCores(const std::uint64_t* masks,unsigned count,std::uint64_t allowed) noexcept {
    CorePair result;
    unsigned found=0;
    std::uint64_t used=0;
    for(unsigned i=0;i<count;++i) {
        if(!masks[i] || (masks[i]&used))return {};
        used|=masks[i];
        auto bits=allowed&masks[i];
        if(!bits)continue;
        unsigned logical=0;
        while(!(bits&1)){++logical;bits>>=1;}
        result.render=result.game;
        result.game=logical;
        ++found;
    }
    return found>=4 ? result : CorePair{};
}
// At high frame rates, a short waitable-timer overshoot consumes most of the
// difference between 180 and 170 Hz. Leave at most 0.2 ms for the final deadline
// check, never more than a twentieth of one slot, and keep the tick-only wait intact.
constexpr std::uint64_t SleepCounts(std::uint64_t remaining,std::uint64_t frequency,int cap) noexcept {
    if(cap<170)return remaining;
    const auto divisor=static_cast<std::uint64_t>(cap)*20;
    const auto margin=frequency/(divisor>5000 ? divisor : 5000);
    return remaining>margin ? remaining-margin : 0;
}
// Only the verified world view command stream can defer a driver
// Flush. Command 5 issues occlusion queries and shares a call site
// with command 4. Keep its submission for synchronous queries; when
// Umbra latent queries are active, queries are read on the next frame
// after the frame-end flush so command 5 needs no mid-view Flush.
struct WorldFlushPolicy {
    unsigned batches=0;
    bool latent=false;
    unsigned every=8;   // draw batches between two submissions; 0: the view's first alone
    bool Submit(unsigned command) noexcept {
        if(command==4) {
            const auto n=batches++;
            // Same-frame queries are waited on inside the view: they keep the short interval.
            const auto step=latent ? every : 8u;
            return step ? n%step==0 : n==0;
        }
        if(command==5 && latent)return false;
        return command!=0 && command!=1;
    }
};
// `imul rcx,rax,0x64` then the division by 5994 the compiler made a multiply by 0xAEF006D5604455C3 >> 76.
constexpr std::uint64_t TickPeriod(std::uint64_t freq) noexcept {return freq*100u/5994u;}

// The whole ticks 0x11DAE60 would return at `now` (unsigned 64-bit like the game: QPC wrapping around stays exact).
constexpr std::uint64_t TicksPassed(std::uint64_t now,std::uint64_t base,std::uint64_t last,std::uint64_t period) noexcept {
    return period ? (now-base-last)/period : 0;
}

// QPC counts from `now` to the next tick boundary; 0 when the boundary is now or passed (0x11DAE60 returns >= 1 then).
constexpr std::uint64_t CountsToBoundary(std::uint64_t now,std::uint64_t base,std::uint64_t last,std::uint64_t period) noexcept {
    const std::uint64_t since=now-base-last;
    return since>=period ? 0 : period-since;
}

// QPC counts as a waitable timer's relative due time, in 100 ns, rounded up so the timer never ends before the boundary.
// The product is 128-bit: no QPC frequency overflows it.
inline std::uint64_t CountsTo100ns(std::uint64_t counts,std::uint64_t freq) noexcept {
    if(!counts || !freq)return 0;
    std::uint64_t high=0;
    const std::uint64_t low=_umul128(counts,10'000'000u,&high);
    if(high>=freq)return UINT64_MAX;   // the quotient would not fit (counts far past a second at a tiny frequency)
    std::uint64_t rem=0;
    const std::uint64_t q=_udiv128(high,low,freq,&rem);
    return q+(rem?1u:0u);
}
// Another frame limiter on the frame step's wait. EDF6VR (hajisensai/EARTH-DEFENSE-FORCE-6-VR-MOD, ini [Render]
// RemoveFpsLimit) blanks the Sleep at 0x11A2F65 (6 bytes) and the loop's `je` at 0x11A2F74 (2 bytes) itself, from the
// frame loop's thread, during a mission, and only while both still hold the game's bytes: it loads after this plugin
// (EDFModLoader takes the plugins in name order) and patches later, so it is known by its DLL, not by the bytes. A
// patch that did the same at start-up (Moist Patches' FPSUnlimiter) is known by the bytes. Either way the wait and the
// frame gate are left to it: TickWait and the gate both, never one of them.
enum class Foreign { kNone, kVr, kWait, kBranch };
inline Foreign ForeignTickWait(const unsigned char* wait,const unsigned char* waitSig,const unsigned char* branch,
                               const unsigned char* branchSig,bool vr) noexcept {
    if(vr)return Foreign::kVr;
    for(int i=0;i<6;++i)if(wait[i]!=waitSig[i])return Foreign::kWait;
    for(int i=0;i<2;++i)if(branch[i]!=branchSig[i])return Foreign::kBranch;
    return Foreign::kNone;
}
}  // namespace crew::pacing
