// The unified explosion model, phase 1 (blast_wave.cpp; docs/plan-2026-12-16-explosion-model.md §1 §2 §7 §9 §10-1;
// the reverse engineering docs/explosion-re.md). ini ExplosionModel (default on; online the host's word, every member's
// build: host_settings.h ExplosionModelInEffect). Off: every explosion is the stock one.
#pragma once
#include "blast_physics_logic.h"

namespace crew {
// At load (IP::kLast: after sidecar.cpp's and damagestats.cpp's redirects, which it chains). False: the code is not as
// read; every explosion stays the stock one.
bool InstallBlastWave() noexcept;
// Once a frame on the game thread (TP::kAfterHudPublish): the waves' arrivals settled, their pushes given.
void BlastWaveTick() noexcept;
// A new mission: every wave still travelling is dropped unsettled (its targets are another mission's).
void ResetBlastWave() noexcept;
// Game thread. When a burst of stock radius `stockRadius` at `centre` (world metres) reaches `pos`: seconds after the burst
// (the propagation's first arrival: the free field's table, later by the way round cover). `sample` (optional) gets the
// whole PropagationSample (its pressure_scale: under 1 the wave lost to cover). Negative: no burst to follow (a radius
// of nothing, a bad point). Uses the same propagation as the waves' targets (Propagate, below).
float ArrivalTimeAt(const float* centre,float stockRadius,const float* pos,blast::PropagationSample* sample=nullptr) noexcept;
}  // namespace crew
