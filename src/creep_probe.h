// The creeping tank probe (docs/re/streamworld-re.md §14.9), asked for by the autopilot alone (`probe swshift creep`, streamworld_shift.cpp):
// two empty tanks at rest on the ground that is there, and what of ours could move them switched off one after another. Outside a
// probe run nothing is ever off.
#pragma once
#include "creep_probe_logic.h"
#include <atomic>

namespace creep {
inline std::atomic<unsigned> off{0};
inline bool Off(unsigned what) noexcept { return (off.load(std::memory_order_relaxed)&what)!=0; }
}  // namespace creep
