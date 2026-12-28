#pragma once
#include <atomic>
#include <cstdint>

namespace crew::perfprobe::primerwatch {
// Only the first body of a watched, already dead V506 is eligible for
// completed-pass telemetry. One negative lookup on other full casts.
// The bitset is a hint only: readers must still match the complete ID
// in the published slot, including the generation.
struct RootIndex {
    static constexpr unsigned kCapacity=64;
    std::atomic<std::uint64_t> buckets[512]{};
    void Add(unsigned id,unsigned index) noexcept {
        if(id && index<kCapacity)buckets[id%512].fetch_or(1ull<<index,std::memory_order_release);
    }
    void Remove(unsigned id,unsigned index) noexcept {
        if(id && index<kCapacity)buckets[id%512].fetch_and(~(1ull<<index),std::memory_order_release);
    }
    std::uint64_t Candidates(unsigned id) const noexcept {
        return id ? buckets[id%512].load(std::memory_order_acquire) : 0;
    }
};
// An absent worker observation, a completed sweep, and a sweep whose
// return cursor could not be decoded are three distinct outcomes.
struct Sweep {
    unsigned iterations=0,peer=0;
    bool called=false,checked=false,partial=false,exhausted=false;
    unsigned phase=2;
    std::uint64_t Pack() const noexcept {
        return (std::uint64_t{peer}<<32)|(iterations&65535u)|(called<<16)|(checked<<17)|(partial<<18)|(exhausted<<19)|((phase&3u)<<20);
    }
    static Sweep Unpack(std::uint64_t bits) noexcept {
        return {unsigned(bits&65535u),unsigned(bits>>32),bool(bits&65536),bool(bits&131072),
                bool(bits&262144),bool(bits&524288),unsigned((bits>>20)&3)};
    }
};
struct Approach {
    std::uint64_t step=0;
    unsigned id=0,motion=0,flags=0,quality=0,material=0,filter=0,layers=0;
    float transform[16]{},linear[3]{},angular[3]{},box[6]{},previous[6]{};
    bool prior=false,known=false;
    Sweep sweep{};
};
struct Trail {
    // Include the current endpoint so a peer sampled earlier in the
    // same pass cannot overwrite the oldest entry being reported.
    static constexpr unsigned kLead=48;
    Approach history[kLead+1]{};
    bool reported=false;
    const Approach* Find(unsigned id,std::uint64_t step) const noexcept {
        const auto& r=history[step%(kLead+1)];
        return id && r.id==id && r.step==step ? &r : nullptr;
    }
    void Record(const Approach& r) noexcept {history[r.step%(kLead+1)]=r;}
};
} // namespace crew::perfprobe::primerwatch
