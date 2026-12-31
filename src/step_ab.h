#pragma once
// One launch settles several optimisations: whole simulation steps, each optimisation in turn on between stretches with
// all of them off (ini StepAb, tools/step_ab_report.py). A step runs from its StepArg (0x1198FF9) to the end of the
// camera scope (0x1199696): the first physics step, slot 4, the bullet step, slot 5 and the second physics step.
// Cost = the game thread's CPU time + its waits for workers.
//
// A new item: a name and its settle steps in kKinds, Ready() where its module installed, and `cfg.key && On(item)` where
// the switch is read. One with state of its own compares that value once a step and drains on a change (sound: its queue)
// within its settle steps. wheels, seats and sound have no module on this branch yet.
#include "step_ab_wait.h"
#include "config.h"
#include <cstddef>

namespace crew::stepab {
inline bool Config::*ready[kItems]{};
// The module of `item` is installed; `key` switches it.
inline void Ready(Item item,bool Config::*key) noexcept { ready[static_cast<unsigned>(item)]=key; }
inline bool On(Item item) noexcept {
    return !(meter.held.load(std::memory_order_relaxed)&(1u<<static_cast<unsigned>(item)));
}
void Begin(std::uint32_t step,unsigned objects) noexcept;
void End() noexcept;
using Note=int(*)(char*,std::size_t) noexcept;
void AddNote(Note note) noexcept;
void Reset() noexcept;
bool Install() noexcept;
}
