#pragma once
#include "unit_step_logic.h"

namespace crew::unitstep {
bool Install() noexcept;
inline thread_local bool onItem=false;
bool Add(const Batch&) noexcept;
bool Split() noexcept;
struct Adoption { unsigned seats,used,casts,castused; };
inline Adoption adoption{};
void Reset() noexcept;
} // namespace crew::unitstep
