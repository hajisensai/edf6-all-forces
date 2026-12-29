#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

// A fresh hknp broad-phase output list in one full motion cast. The
// native append, growth and release paths support non-owned capacity.
// Only the storage changes. Body IDs still go through the original
// filter, in the order the original tree traversal reports them.
namespace crew::motionhits {
struct Hits {
    std::uint32_t* data;
    int size;
    unsigned capacity;
};
static_assert(sizeof(Hits)==16 && offsetof(Hits,size)==8 && offsetof(Hits,capacity)==12);
constexpr unsigned kExternal=0x80000000u;
constexpr unsigned kLocalIds=32;
struct Scratch {
    std::uint32_t ids[kLocalIds];
    const void* owner=nullptr;

    // The verified caller resets the same local list to {null,0,external}
    // before each query and consumes it before starting the next one.
    // Other callers (including reentrant single-threaded casts) may
    // never borrow storage already backing a different live header.
    bool Offer(void* target) noexcept {
        if(!target || (owner && owner!=target))return false;
        Hits h;
        std::memcpy(&h,target,sizeof h);
        if(h.data || h.size || h.capacity!=kExternal)return false;
        owner=target;
        h.data=ids;
        h.capacity=kExternal|kLocalIds;
        std::memcpy(target,&h,sizeof h);
        return true;
    }
};
} // namespace crew::motionhits
