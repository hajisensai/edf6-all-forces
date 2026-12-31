// What a walk of one of the game's linked structures met last time, kept as prefetch hints for the next walk of it.
//
// The lock registry (a circular list) and the team manager's sets are walked several times a step: each node's address
// is in the node before it, its target's in the node, its object's in the target, so every element is three cache misses
// one after another and nothing can be fetched ahead (bench:4000, 2026-12-31: over half of what these walks cost is
// waiting for them). The lists hardly change from one walk to the next, so last time's addresses, in the walk's order,
// say what comes some elements further on.
//
// Hints only: an address here is never read, compared or handed out, and a prefetch of freed memory does nothing. The
// walk itself still follows the live links, so what it visits and in what order does not depend on this. One walker at a
// time (the game thread's walks); a walk begun inside another one of the same trail only spoils hints.
#pragma once
#include <cstddef>
#include <new>
#include <vector>
#include <xmmintrin.h>

namespace edf {
template<std::size_t Links> class WalkTrail {
public:
    static constexpr std::size_t kAhead=12;   // elements: a dozen misses in flight, still in the first cache when reached
    struct Row { const void* link[Links]; };
    // At element `n` of the walk: fetch(row) for the one kAhead further on last time.
    template<class Fetch> void Ahead(std::size_t n,Fetch&& fetch) const noexcept {
        if(n+kAhead<rows.size())fetch(rows[n+kAhead]);
    }
    // Element `n` as it is now. A walk that changed nothing writes nothing.
    void Met(std::size_t n,const Row& now) noexcept {
        if(n<rows.size()) {
            Row& row=rows[n];
            for(std::size_t i=0;i<Links;++i)if(row.link[i]!=now.link[i])row.link[i]=now.link[i];
            return;
        }
        if(n>rows.size() || n>=kMost)return;
        try { rows.push_back(now); } catch(const std::bad_alloc&) {}   // no room: no hint
    }
    std::size_t Size() const noexcept { return rows.size(); }

private:
    static constexpr std::size_t kMost=1u<<16;
    std::vector<Row> rows;
};
// The cache line `offset` bytes into `at`.
inline void Fetch(const void* at,std::size_t offset=0) noexcept {
    if(at)_mm_prefetch(static_cast<const char*>(at)+offset,_MM_HINT_T0);
}
}  // namespace edf
