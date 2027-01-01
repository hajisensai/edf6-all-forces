// All writers below are on the game thread. The epoch invalidates a cached
// address even if no simulation step elapsed between two recordings.
#pragma once
#include <atomic>
#include <cstdint>

namespace crew::picture {
struct Modes {
    bool record=false,poses=false,camera=false,rounds=false,effects=false;
    bool ui=false,ring=false,app=false,thread=false;

    constexpr unsigned Bits() const noexcept {
        return unsigned(record) | unsigned(poses)<<1 | unsigned(camera)<<2 |
               unsigned(rounds)<<3 | unsigned(effects)<<4 | unsigned(ui)<<5 |
               unsigned(ring)<<6 | unsigned(app)<<7 | unsigned(thread)<<8;
    }
    static constexpr Modes From(unsigned b) noexcept {
        return {bool(b&1),bool(b&2),bool(b&4),bool(b&8),bool(b&16),
                bool(b&32),bool(b&64),bool(b&128),bool(b&256)};
    }
};

// Each bit owns its whole prerequisite set. An unsupported request cannot
// silently turn on just one of its prerequisites during a measurement.
constexpr Modes Close(Modes requested) noexcept {
    unsigned mask=requested.Bits();
    if(requested.thread)mask|=128;
    if(mask&128)mask|=127;
    if(mask&24)mask|=4;
    if(mask&4)mask|=2;
    if(mask&(2|32|64))mask|=1;
    return Modes::From(mask);
}
constexpr Modes Available(Modes requested,Modes supported) noexcept {
    unsigned active=0;
    for(unsigned flag=1;flag<=256;flag*=2) {
        if(!(requested.Bits()&flag))continue;
        const unsigned need=Close(Modes::From(flag)).Bits();
        if(!(need&~supported.Bits()))active|=need;
    }
    return Modes::From(active);
}

using WindowFn=void(*)(bool newStep) noexcept;
namespace detail {
class Windows {
    WindowFn callbacks_[16]{};
    unsigned used_=0;
    std::uint64_t complete_=0,step_=0;
    std::atomic<std::uint32_t> epoch_{1};
    bool first_=true,sealed_=false,inside_=false;
    void Invalidate() noexcept {
        // Zero is reserved for readers that have never bound anything.
        auto next=epoch_.load(std::memory_order_relaxed)+1;
        epoch_.store(next ? next : 1u,std::memory_order_release);
    }
public:
    bool Add(WindowFn fn) noexcept {
        if(!fn || sealed_ || used_>=16)return false;
        callbacks_[used_++]=fn;
        return true;
    }
    std::uint32_t Epoch() const noexcept {return epoch_.load(std::memory_order_acquire);}
    std::uint64_t Step() const noexcept {return step_;}
    void Complete(std::uint32_t steps) noexcept {complete_+=steps;}
    void Skip() noexcept {Invalidate();first_=true;}
    void Reset() noexcept {
        Skip();
        step_=complete_=0;
    }
    bool Run() noexcept {
        if(inside_)return false;
        inside_=sealed_=true;
        const bool fresh=first_ || step_!=complete_;
        step_=complete_;first_=false;
        Invalidate();
        const auto epoch=Epoch();
        for(unsigned i=0;i<used_ && Epoch()==epoch;++i)callbacks_[i](fresh);
        inside_=false;
        return Epoch()==epoch;
    }
};
} // namespace detail

bool Install() noexcept;
bool Installed() noexcept;
const Modes& Now() noexcept;
bool PosesLatched() noexcept;   // before the recording, independent of a prior skipped camera
void Refuse(const char* reason) noexcept;
void Latch() noexcept;
bool AtWindow(WindowFn callback) noexcept;
void NoteSteps(std::uint32_t n) noexcept;
std::uint64_t WindowStep() noexcept;
std::uint32_t Epoch() noexcept;
void RunWindow() noexcept;
void ResetWindow() noexcept;
} // namespace crew::picture
