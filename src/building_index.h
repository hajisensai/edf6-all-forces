#pragma once
// A building's part descriptors by address, made once and read for every part (building_split_whole.h): a building goes in one event,
// hundreds of parts, and a scan per part made its cost the square of its size.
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
}  // namespace buildingdata
