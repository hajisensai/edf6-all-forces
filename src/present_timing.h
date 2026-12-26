// Completed swap-chain Present calls. Only the game thread folds the samples
// into a report. A Present returning is not proof of a scanout or a display.
#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace crew::perfprobe::timing {
using Tick=std::int64_t;

// Use the integral deadline, including for QPC frequencies not divisible
// by 160. Exactly 6.25 ms is on time. No conversion to histogram bins.
constexpr bool Over160(Tick elapsed,Tick hz) noexcept { return elapsed>hz/160; }

// Right-closed bins. Keep 0.1 ms through 256 ms (including long catch-up
// frames) and 1 ms through 4096 ms. The last bin reports its worst observed
// value rather than truncating loading hitches to the end of the table.
struct Histogram {
    static constexpr unsigned kFine=2560,kLast=kFine+4096-256;
    std::array<unsigned,kLast+1> bins{};
    double overflow=0;
    void Add(Tick ticks,Tick hz) noexcept {
        // Scale the integer numerator before division. With a 10 MHz
        // QPC, (7000 * .0001) * 10 rounds just above 7 and would put a
        // 0.7 ms interval in the 0.8 ms bucket.
        const double units=static_cast<double>(ticks)*10000./static_cast<double>(hz);
        if(units>40960.) {
            const double ms=units*.1;
            if(ms>overflow)overflow=ms;
        } else {
            const auto i=units<=kFine ? static_cast<unsigned>(std::ceil(units)) :
                kFine+static_cast<unsigned>(std::ceil(units/10.))-256;
            ++bins[i];
        }
    }
    double Percentile(unsigned count,unsigned percent) const noexcept {
        if(!count)return -1.0;
        const auto rank=(static_cast<std::uint64_t>(count)*percent+99)/100;
        unsigned seen=0;
        for(unsigned i=0;i<=kLast;++i) {
            seen+=bins[i];
            if(seen>=rank)return i<=kFine ? i*.1 : double(256+i-kFine);
        }
        return overflow;
    }
    void Clear() noexcept {bins.fill(0);overflow=0;}
};
struct Histograms {
    Histogram gap,own,prev2;
    void Clear() noexcept {gap.Clear();own.Clear();prev2.Clear();}
};

struct Sample {
    Tick call,gap,own,prev2;
};
struct Window {
    unsigned presents=0,gapCount=0,paired=0,unpaired=0,late160=0;
    Tick callTicks=0,callWorst=0,gapTicks=0,gapWorst=0,ownTicks=0,prev2Ticks=0,prev2Worst=0;
    void Add(const Sample& s,Histograms* hist,Tick hz) noexcept {
        ++presents;
        callTicks+=s.call;
        if(s.call>callWorst)callWorst=s.call;
        if(s.gap>=0) {
            ++gapCount;
            if(Over160(s.gap,hz))++late160;
            gapTicks+=s.gap;
            if(s.gap>gapWorst)gapWorst=s.gap;
            if(hist)hist->gap.Add(s.gap,hz);
        }
        if(s.own<0)++unpaired;
        // Match PERF RENDER's historical rule: neither input mean includes
        // the first two calls before a full three-frame history exists.
        if(s.own<0 || s.prev2<0)return;
        ++paired;
        ownTicks+=s.own;prev2Ticks+=s.prev2;
        if(s.prev2>prev2Worst)prev2Worst=s.prev2;
        if(hist) {
            hist->own.Add(s.own,hz);
            hist->prev2.Add(s.prev2,hz);
        }
    }
    double GapMs(double tickMs) const noexcept {
        return gapCount ? static_cast<double>(gapTicks)*tickMs/gapCount : 0.0;
    }
};

// Single producer (render thread) and single consumer (frame anchor and
// report on the game thread). One record owns its count, sums and histogram
// contributions, even across a report boundary. No wait or allocation in
// Present. Drain every input, not just every five seconds.
class Inbox {
    static constexpr unsigned kCapacity=128;
    Sample samples_[kCapacity]{};
    std::atomic<unsigned> head_{0},tail_{0},dropped_{0};
    Tick last_=0;
public:
    void Push(Tick start,Tick done,Tick own,Tick prev2) noexcept {
        const Sample s{done-start,last_ && done>=last_ ? done-last_ : -1,
            own && done>=own ? done-own : -1,prev2 && done>=prev2 ? done-prev2 : -1};
        last_=done; // spans reports: only the very first call has no interval
        const unsigned h=head_.load(std::memory_order_relaxed);
        if(h-tail_.load(std::memory_order_acquire)>=kCapacity) {
            dropped_.fetch_add(1,std::memory_order_relaxed);
            return;
        }
        samples_[h%kCapacity]=s;
        head_.store(h+1,std::memory_order_release);
    }
    void Drain(Window& window,Histograms* hist,Tick hz) noexcept {
        unsigned t=tail_.load(std::memory_order_relaxed);
        const unsigned h=head_.load(std::memory_order_acquire);
        if(t==h)return;
        for(;t!=h;++t)window.Add(samples_[t%kCapacity],hist,hz);
        tail_.store(t,std::memory_order_release);
    }
    unsigned TakeDropped() noexcept {return dropped_.exchange(0,std::memory_order_relaxed);}
};
} // namespace crew::perfprobe::timing
