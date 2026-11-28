// The Rune Blade's effects at run time (what each looks like: runeblade_fx_logic.h; the shapes: gpufx/gpufx_shapes.h).
// Purely this machine's pictures: no damage, no state of the arms. runeblade_melee.cpp calls these for its own RuneBlade
// (the local frames) and for every peer's (the ZWRM strikes, bolts and cues it receives), so each machine draws the same.
// The followers (a dial on a marked enemy, a meteor, a dash's ribbon, the charge's rings) are moved each game frame by
// Tick (it runs once a frame however often it is called) and end when what they follow leaves the scene.
// Game thread.
#pragma once
#include "runeblade_melee_logic.h"
#include "runeblade_ether_logic.h"
#include <cstdint>

namespace crew::runeblade::fx {
void Install() noexcept;    // registers the rune steps' sink (runeblade.h SetStepCueSink); logs once
void Tick() noexcept;       // once a game frame: the followers moved, the ended ones released
void Reset() noexcept;      // a new mission / the room gone: every follower dropped

void OnStrike(const Strike& s,const void* owner,float yaw) noexcept;   // a strike made (now; its hits come later)
void OnHit(const Hit& h) noexcept;                                     // one of its hits

void Slash(const void* owner,int stage,V3 pos,float yaw) noexcept;      // M1's cut
void Charge(const void* owner,int level) noexcept;                     // M2: 1..3 charging, 0 over
void Fall(const void* owner,bool on) noexcept;                         // M4's meteor
void Stance(const void* owner,bool on) noexcept;                       // M5's dial under the feet
void Cleave(V3 eye,V3 look,float yaw,const Strike& cut) noexcept;      // M5's draw (the lines)
void Mark(const void* enemy,V3 at,int order) noexcept;                 // M5: a dial following `enemy` (aim point `at` now)
void Shot(V3 from,V3 dir,float length) noexcept;                       // R1: muzzle, beam, the rune where it hit
void Firefly(V3 from,V3 dir,float speed,int life,float length) noexcept;   // R2: its trail and its end's dots
}  // namespace crew::runeblade::fx
