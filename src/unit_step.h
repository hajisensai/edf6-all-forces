#pragma once
#include "unit_step_logic.h"

namespace crew::unitstep {
bool Install() noexcept;
inline thread_local bool onItem=false;
bool Add(const Batch&) noexcept;
bool Split() noexcept;
bool Wanted() noexcept;
bool RunItems(const char*,unsigned,void(*)(unsigned) noexcept,void(*)(unsigned) noexcept) noexcept;
enum class Part : unsigned char { guns,wheels };
struct Timed {
    explicit Timed(Part) noexcept;
    ~Timed();
    long long at;
    Part part;
};
void Count(Part,bool used) noexcept;
void Reset() noexcept;
void Report(unsigned frames) noexcept;
} // namespace crew::unitstep
