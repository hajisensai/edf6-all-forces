#pragma once
#include <cstdint>

namespace crew::scenedraw::mapposes {
constexpr std::uint32_t kCapacity=2u*1024*1024,kAlignment=512;
struct Slice { std::uint32_t offset; bool discard; };

inline Slice Take(std::uint32_t& cursor,std::uint32_t bytes) noexcept {
    const auto start=(cursor+kAlignment-1)&~(kAlignment-1);
    const bool discard=bytes>kCapacity-start;
    const auto offset=discard ? 0u : start;
    cursor=offset+((bytes+kAlignment-1)&~(kAlignment-1));
    return {offset,discard};
}
}
