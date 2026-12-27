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

// Sparse phases of the same simulation recur at different offsets in an
// OS tick. Index by the actual missed page, not elapsed time. A collision
// can only discard a hint, never provide a permission or trigger a read.
struct Trail {
    std::uint16_t last[kBuckets];
    static unsigned Hash(std::uintptr_t page) noexcept {
        return static_cast<unsigned>(((page>>12)*0x9E3779B97F4A7C15ull)>>50);
    }
    void Remember(std::uintptr_t page,unsigned row,unsigned index) noexcept {
        last[Hash(page)]=static_cast<std::uint16_t>(row*kTrace+index);
    }
    const std::uintptr_t* After(std::uintptr_t page,const std::uintptr_t (&history)[4][kTrace],
                                unsigned writing,unsigned previous,unsigned older,unsigned third,
                                unsigned& length) const noexcept {
        const unsigned token=last[Hash(page)],row=token/kTrace,index=token%kTrace;
        const unsigned ages[]={0,previous,older,third};
        const unsigned end=ages[(writing-row)&3u];
        if(index+1>=end || history[row][index]!=page){length=0;return nullptr;}
        length=end-index-1;
        return history[row]+index+1;
    }
};
}  // namespace edf::prediction
