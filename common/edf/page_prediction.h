// Only the addresses, in the order they were observed. No permissions,
// object data or pointers to another thread's page cache are retained.
#pragma once
#include <cstdint>
#include <Windows.h>
#include <psapi.h>

namespace edf::prediction {
constexpr unsigned kTrace=8192;
constexpr unsigned kBuckets=2*kTrace;
// Only the optional, oldest address history may contribute this many
// distinct candidates. Never displace a page from the normal two passes.
constexpr unsigned kExtra=1024;
static_assert(kBuckets==1u<<14 && kTrace<65536);

// A short one-based index in the worker's own request, at most half full.
// A bit per hash used to drop unrelated pages in the second trace. Those
// pages were then queried synchronously, one at a time, by the game thread.
inline unsigned Collect(const std::uintptr_t* candidates,unsigned length,
                        PSAPI_WORKING_SET_EX_INFORMATION (&pages)[kTrace],
                        unsigned primary=~0u,unsigned* primaryCount=nullptr) noexcept {
    std::uint16_t seen[kBuckets]{};
    unsigned count=0,limit=kTrace,prior=kTrace;
    for(unsigned i=0;i<length && count<limit;++i) {
        if(i==primary) {
            prior=count;
            if(count+kExtra<limit)limit=count+kExtra;
        }
        const auto page=candidates[i];
        unsigned slot=static_cast<unsigned>(((page>>12)*0x9E3779B97F4A7C15ull)>>50);
        while(seen[slot] && reinterpret_cast<std::uintptr_t>(pages[seen[slot]-1].VirtualAddress)!=page)
            slot=(slot+1)&(kBuckets-1);
        if(seen[slot])continue;
        pages[count++]={reinterpret_cast<void*>(page),{}};
        seen[slot]=static_cast<std::uint16_t>(count);
    }
    if(primaryCount)*primaryCount=prior<count ? prior : count;
    return count;
}
}  // namespace edf::prediction
