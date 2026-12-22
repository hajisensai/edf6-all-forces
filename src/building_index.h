#pragma once
// The lookups of a building's break events, each built once and read for every part. A whole building goes in one event
// (hundreds of parts, all of its records and wreck pieces), so a scan per part made its cost the square of its size.
// The building runtimes' (building_structure_runtime.cpp, building_motion_runtime.cpp); tests/building_voxel_motion_test.cpp
// compares them with the scans they stand for.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace buildingdata {
// Addresses against their numbers (a part's ordinal, a record's place in its table). Add every one, Close, then ask.
// An address added twice keeps both numbers, the lowest first: First answers what a scan from 0 up would.
class AddressIndex {
public:
    static constexpr std::uint32_t kNone=0xFFFFFFFFu;
    void Clear() noexcept {rows_.clear();}
    void Reserve(std::size_t n) {rows_.reserve(n);}
    void Add(const void* address,std::uint32_t number) {rows_.emplace_back(reinterpret_cast<std::uintptr_t>(address),number);}
    // The game lays most of these tables out in order already: sorted only when they are not.
    void Close() {if(!std::is_sorted(rows_.begin(),rows_.end()))std::sort(rows_.begin(),rows_.end());}
    std::uint32_t First(const void* address) const noexcept {
        const auto it=Lower(address);
        return it!=rows_.end() && it->first==reinterpret_cast<std::uintptr_t>(address) ? it->second : kNone;
    }
    // The first of the address's numbers, from the lowest up, that `take` takes; kNone when it takes none.
    template<class Take> std::uint32_t FirstOf(const void* address,Take&& take) const {
        for(auto it=Lower(address);it!=rows_.end() && it->first==reinterpret_cast<std::uintptr_t>(address);++it)
            if(take(it->second))return it->second;
        return kNone;
    }
private:
    using Row=std::pair<std::uintptr_t,std::uint32_t>;
    std::vector<Row>::const_iterator Lower(const void* address) const noexcept {
        return std::lower_bound(rows_.begin(),rows_.end(),Row{reinterpret_cast<std::uintptr_t>(address),0});
    }
    std::vector<Row> rows_;
};

// The parts of a building's moving islands cleared from `parts` (one byte an ordinal), in one pass over the islands
// `ours` takes: what asking each part whether it moves answers.
template<class Islands,class Ours>
void ExcludeMoving(const Islands& islands,Ours&& ours,std::vector<std::uint8_t>& parts) {
    for(const auto& island:islands)if(ours(island))
        for(const auto& part:island.parts)if(part.ordinal<parts.size())parts[part.ordinal]=0;
}
}  // namespace buildingdata
