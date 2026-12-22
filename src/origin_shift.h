// The room's origin moved (streamworld_shift.cpp StreamWorldMoveLocal, docs/streamworld-re.md §14): every local position of the
// game has `off` added at once, between two physics steps. A module that keeps local positions over a frame (where a craft was
// last frame, a gunner's post) names what moves them here, at namespace scope: OriginShiftHook hook(&Moved). Game thread.
#pragma once
#include <cstddef>

namespace crew {
using OriginShiftFn=void(*)(const float* off) noexcept;
constexpr std::size_t kMostOriginShifts=32;
struct OriginShifts { OriginShiftFn fn[kMostOriginShifts]{};std::size_t count=0; };
inline OriginShifts& OriginShiftList() noexcept { static OriginShifts list;return list; }
struct OriginShiftHook {
    explicit OriginShiftHook(OriginShiftFn fn) noexcept {
        OriginShifts& list=OriginShiftList();
        if(list.count<kMostOriginShifts)list.fn[list.count++]=fn;
    }
};
inline void AddOffset(float* p,const float* off) noexcept { p[0]+=off[0];p[1]+=off[1];p[2]+=off[2]; }
inline void TellOriginShifted(const float* off) noexcept {
    const OriginShifts& list=OriginShiftList();
    for(std::size_t i=0;i<list.count;++i)list.fn[i](off);
}
}  // namespace crew
