#pragma once
#include "step_ab_logic.h"
#include <cstddef>

namespace crew::stepab {
bool On(Item item) noexcept;
void Begin(std::uint32_t step) noexcept;
void Population(unsigned objects) noexcept;
void End() noexcept;
struct Blocked {
    Blocked() noexcept;
    ~Blocked();
    long long wall;
    std::uint64_t cycles;
};
using Note=int(*)(char*,std::size_t) noexcept;
void AddNote(Note note) noexcept;
void Reset() noexcept;
}
