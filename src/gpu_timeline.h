// GPU time of a frame, split by phase (gpu_mark.h), from D3D11 timestamps. One stamp per phase switch, so the phases of a
// frame add up to the whole of it and nothing is counted twice. Around every Flush two more: what lies between them is
// time the GPU was not given work (Phase::gap), else a frame the CPU is late with would look like an expensive one.
//
// Never waits. A frame goes into a ring slot, is read some frames later with DONOTFLUSH, and stays there while any of it
// is not ready; when every slot is still out the next frame is not measured (Counters::skipped). One thread, the one that
// owns the immediate context.
#pragma once
#include "gpu_mark.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

namespace crew::gputime {
struct Frame {
    std::uint64_t id=0;
    double ms[kPhases]{};       // of a coarse frame only present and gap mean anything
    double whole=0;             // from the first stamp to the last
    unsigned stamps=0;
    bool coarse=false;          // no stamp at the phase switches: what the stamps themselves cost is the difference
    bool truncated=false;       // more switches than stamps: only `whole` holds
    double Busy() const noexcept {return whole-ms[static_cast<unsigned>(Phase::gap)];}
};

class Timeline {
public:
    static constexpr unsigned kSlots=8,kStamps=1536;
    struct Counters {
        unsigned skipped=0;     // frames not measured: every slot was still out
        unsigned disjoint=0;    // frames thrown away: the clock changed in them
        unsigned backwards=0;   // frames thrown away: stamps out of order
        unsigned truncated=0;
        unsigned rebuilds=0;    // the queries made anew for another context
        unsigned failures=0;    // a device that gives no queries, or was removed
        unsigned created=0;     // query objects made
        unsigned notReady=0;    // reads that found the oldest frame unfinished
        std::uint64_t stamps=0;
        std::uint64_t cycles=0; // time stamp counter ticks in here, the calls into D3D11 included
    };
    // Opens a frame; its first stretch is a gap, up to the first Enter. False: not measured.
    bool Begin(ID3D11DeviceContext* context,bool coarse) noexcept;
    Phase Enter(Phase phase) noexcept;
    // Around the caller's Flush.
    void BeforeFlush() noexcept;
    void AfterFlush() noexcept;
    void End() noexcept;
    // The finished frames, oldest first, at most `room`.
    unsigned Collect(Frame* out,unsigned room) noexcept;
    // Whether the GPU was through with everything before the last BeforeFlush. False too when it is not known.
    bool Drained() noexcept;
    bool Open() const noexcept {return open_!=nullptr;}
    unsigned Pending() const noexcept {return pending_;}
    ID3D11DeviceContext* Context() const noexcept {return context_.Get();}
    // Drops everything, the open frame too.
    void Release() noexcept;
    Counters Take() noexcept {const auto c=counters_;counters_={};return c;}
private:
    struct Slot {
        Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
        std::vector<Microsoft::WRL::ComPtr<ID3D11Query>> stamps;
        std::vector<Phase> phases;   // phases[i] runs from stamp i to stamp i+1
        std::uint64_t id=0;
        unsigned used=0;
        bool pending=false,coarse=false,truncated=false;
    };
    bool Stamp(Phase phase,bool last=false) noexcept;
    void Fail() noexcept;
    Slot slots_[kSlots];
    Slot* open_=nullptr;
    unsigned next_=0,pending_=0;
    std::uint64_t id_=0;
    Phase phase_=Phase::other;
    bool dead_=false;   // context_ gives no queries: not asked again until the context is another one
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;   // held, so a new context cannot have the old one's address
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11Query> submitted_;
    Counters counters_{};
};
}  // namespace crew::gputime
