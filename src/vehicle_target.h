#pragma once
#include "edf/hash_index.h"
#include "seat_pick_logic.h"

namespace crew::seatpick {
struct SeatKey {
    const unsigned char* vehicle;
    const void* ctrl;
    unsigned seat;
    bool operator==(const SeatKey& other) const noexcept {
        return vehicle==other.vehicle && ctrl==other.ctrl && seat==other.seat;
    }
};
inline std::uint64_t HashOf(const SeatKey& k) noexcept {
    return edf::HashMix(edf::HashOf(k.vehicle)^k.seat);
}
class SeatIndex {
    edf::HashIndex<SeatKey> rows;
public:
    void Clear() noexcept { rows.Clear(); }
    void Build(const std::vector<Query>& queries) {
        Clear();
        rows.Reserve(queries.size());
        // Preserve the first match if a seat was seen twice in one step.
        for(std::size_t i=queries.size();i>0;--i) {
            const auto& q=queries[i-1];
            rows.Set({q.vehicle,q.ctrl,q.seat},static_cast<int>(i-1));
        }
    }
    int Find(const unsigned char* v,const void* ctrl,unsigned seat) const noexcept {
        return rows.Find({v,ctrl,seat});
    }
};
} // namespace crew::seatpick
