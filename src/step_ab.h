#pragma once
// One launch settles several optimisations: whole simulation steps, each optimisation in turn on between stretches with
// all of them off (ini StepAb, tools/step_ab_report.py). A step runs from its StepArg (0x1198FF9) to the end of the
// camera scope (0x1199696): the first physics step, slot 4, the bullet step, slot 5 and the second physics step.
// Cost = the game thread's CPU time + its waits for workers.
//
// A new item: a name and its settle steps in kKinds, Ready() where its module installed, and `cfg.key && On(item)` where
// the switch is read. One with state of its own compares that value once a step and drains on a change (sound: its queue)
// within its settle steps. wheels and seats register separately with UnitDecideMT. The units bit (1024) needs both and
// switches them together for UnitStats=10. It can share a rotation with the separate wheels and seats turns.
// The slot5 item (2048) shares Slot5Work across the update paths so their combined saving is measurable.
//
// sound also works after the steps, every frame: its hook of 0x705957 opens with `const stepab::FrameWork w(true);` (the
// volumes' 0x705946 has one in frame_rate.cpp), its waits for the sound thread take a Blocked, and Ready() comes only once
// that thread runs; Unready() if it ends early, or both sides would be the stock path and still give a number.
#include "step_ab_wait.h"
#include "config.h"
#include <cstddef>

namespace crew::stepab {
struct Switch {
    bool Config::*flag=nullptr;
    int Config::*number=nullptr;   // on: not 0
    bool On(const Config& cfg) const noexcept { return flag ? cfg.*flag : number && cfg.*number!=0; }
};
inline Switch switches[kItems]{};
inline std::atomic<unsigned> ready{0};
// The module of `item` is installed and works; `key` switches it.
inline void Ready(Item item,Switch key) noexcept {
    switches[static_cast<unsigned>(item)]=key;
    ready.fetch_or(1u<<static_cast<unsigned>(item),std::memory_order_release);
}
inline void Ready(Item item,bool Config::*key) noexcept { Ready(item,Switch{key,nullptr}); }
inline void Ready(Item item,int Config::*key) noexcept { Ready(item,Switch{nullptr,key}); }
// It stopped working (any thread): out of the rotation from the next step on.
inline void Unready(Item item) noexcept { ready.fetch_and(~(1u<<static_cast<unsigned>(item)),std::memory_order_release); }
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
