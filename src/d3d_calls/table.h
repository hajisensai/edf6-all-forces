#pragma once
#include <atomic>
#include "calls.h"

namespace crew::d3dcalls {
struct alignas(64) Row {
    std::atomic<std::uint64_t> site,caller;
    std::atomic<std::uint32_t> id;
    std::uint32_t pad;
    std::atomic<std::uint64_t> count,samples,ticks,maxTicks,spare;
};
static_assert(sizeof(Row)==64);
// Tables of threads alive at once. An exiting thread hands its table to the next one, rows included.
constexpr unsigned kRows=4096, kThreads=64, kProbes=32;
constexpr std::size_t kWrapperSpan=0x5000;
constexpr std::uint16_t kUnknownFrame=0xffff;
constexpr auto relaxed=std::memory_order_relaxed;

struct ThreadState {
    Row* rows;
    unsigned number;
    std::uint32_t random,remaining;
    bool lost,exited;
};
// With only a declaration in sight, every access would first check for a dynamic initializer.
inline __declspec(thread) ThreadState tls{};
extern void* const* original[kIfaces];
extern Mode mode;
extern std::uintptr_t wrapperStart,wrapperLength;
extern std::atomic<std::uint16_t> frameSize[kWrapperSpan];

__declspec(noinline) void ClaimTable() noexcept;
__declspec(noinline) void RecordLoss(unsigned iface, unsigned slot, bool full) noexcept;
__declspec(noinline) std::uint16_t ResolveFrame(std::uintptr_t ret, std::uintptr_t rsp) noexcept;

inline Row* Find(unsigned iface, unsigned slot, std::uint64_t site, std::uint64_t caller) noexcept {
    if(!tls.rows) {
        ClaimTable();
        if(!tls.rows) {
            RecordLoss(iface,slot,false);
            return nullptr;
        }
    }
    const unsigned id=1+iface*kMaxSlots+slot;
    auto h=(site^(site>>32))*0x9E3779B97F4A7C15ULL ^ caller*0xC2B2AE3D27D4EB4FULL ^ id*0x165667B19E3779F9ULL;
    h^=h>>29;
    for(unsigned probe=0;probe<kProbes;++probe) {
        Row& row=tls.rows[(h+probe)&(kRows-1)];
        const unsigned key=row.id.load(relaxed);
        if(key==id && row.site.load(relaxed)==site && row.caller.load(relaxed)==caller) {
            row.count.store(row.count.load(relaxed)+1,relaxed);
            return &row;
        }
        if(!key) {
            row.site.store(site,relaxed);
            row.caller.store(caller,relaxed);
            row.count.store(1,relaxed);
            row.samples.store(0,relaxed);
            row.ticks.store(0,relaxed);
            row.maxTicks.store(0,relaxed);
            row.spare.store(0,relaxed);
            // Only the owning thread inserts. Snapshot must see a fully initialized key.
            row.id.store(id,std::memory_order_release);
            return &row;
        }
    }
    RecordLoss(iface,slot,true);
    return nullptr;
}

inline Row* Enter(unsigned iface, unsigned slot, void* returnSlot) noexcept {
    auto address=reinterpret_cast<std::uintptr_t>(returnSlot);
    const auto site=*static_cast<const std::uintptr_t*>(returnSlot);
    std::uintptr_t caller=0,ret=site;
    for(unsigned depth=0;depth<4 && ret-wrapperStart<wrapperLength;++depth) {
        auto size=frameSize[ret-wrapperStart].load(relaxed);
        address+=8;
        if(!size) size=ResolveFrame(ret,address);
        if(size==kUnknownFrame) {
            caller=1;
            break;
        }
        address+=size;
        caller=ret=*reinterpret_cast<const std::uintptr_t*>(address);
    }
    return Find(iface,slot,site,caller);
}

template<bool Slow> __forceinline bool TakeSample() noexcept {
    if(mode!=Mode::time) return false;
    if constexpr(!Slow) {
        if(--tls.remaining) return false;
        auto x=tls.random;
        x^=x<<13;
        x^=x>>17;
        x^=x<<5;
        tls.random=x;
        // Random spacing avoids phase locking to a repeated draw sequence.
        tls.remaining=1+x%127;
    }
    return true;
}

inline void AddSample(Row* row, std::uint64_t ticks) noexcept {
    row->samples.store(row->samples.load(relaxed)+1,relaxed);
    row->ticks.store(row->ticks.load(relaxed)+ticks,relaxed);
    if(ticks>row->maxTicks.load(relaxed)) row->maxTicks.store(ticks,relaxed);
}
}  // namespace crew::d3dcalls
