// The room's origin moved (src/streamworld_shift.cpp StreamWorldMoveLocal, docs/re/streamworld-re.md §14): every local position of
// the game has `off` added at once, between two physics steps, on the game thread; in ordinary play too, not only in a probe.
// A module that keeps local positions over a frame (where a craft was last frame, a post, a goal, a burst still travelling)
// names what moves them here, at namespace scope: OriginShiftHook hook(&Moved). A position another thread reads is moved under
// its lock. tests/origin_shift_guard.py keeps every kept position in its table: moved here, or why it need not be.
//
// The hooks are a list through themselves (each a static object): there is no number of them past which one is left out.
// Each DLL has its own list: EDF6AutoTurret's is told by EDF6VehicleCrew (aimlink.h OriginShiftedV1).
#pragma once

namespace edf {
using OriginShiftFn=void(*)(const float* off) noexcept;
struct OriginShiftHook {
    explicit OriginShiftHook(OriginShiftFn moved) noexcept : fn(moved),next(first) { first=this; }
    OriginShiftHook(const OriginShiftHook&)=delete;
    OriginShiftHook& operator=(const OriginShiftHook&)=delete;
    const OriginShiftFn fn;
    OriginShiftHook* const next;
    static inline OriginShiftHook* first=nullptr;   // constant initialised: before any static constructor runs
};
inline void AddOffset(float* p,const float* off) noexcept { p[0]+=off[0];p[1]+=off[1];p[2]+=off[2]; }
inline void TellOriginShifted(const float* off) noexcept {
    for(const OriginShiftHook* h=OriginShiftHook::first;h;h=h->next)h->fn(off);
}
}  // namespace edf
