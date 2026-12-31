#pragma once
#include "step_ab_logic.h"
#include <cstddef>

namespace crew::stepab {
bool On(Item item) noexcept;
void Begin(std::uint32_t step) noexcept;
void Population(unsigned objects) noexcept;
void End() noexcept;
// A stretch in which the game thread waits for workers. Nested ones count once.
struct Blocked {
    Blocked() noexcept;
    ~Blocked();
    Blocked(const Blocked&)=delete;
    Blocked& operator=(const Blocked&)=delete;
    bool outer;
    long long wall;
    std::uint64_t cycles;
};
using Note=int(*)(char*,std::size_t) noexcept;
void AddNote(Note note) noexcept;
void Reset() noexcept;
}
