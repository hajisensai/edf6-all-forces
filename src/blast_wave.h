// The unified explosion model, phase 1 (blast_wave.cpp; docs/plans/plan-2026-12-16-explosion-model.md §1 §2 §7 §9 §10-1;
// the reverse engineering docs/re/explosion-re.md). ini ExplosionModel (default on; online the host's word, every member's
// build: host_settings.h ExplosionModelInEffect). Off: every explosion is the stock one.
#pragma once
#include "blast_physics_logic.h"
#include "gravity.h"

namespace crew {
// At load (IP::kLast: after sidecar.cpp's and damagestats.cpp's redirects, which it chains). False: the code is not as
// read; every explosion stays the stock one.
bool InstallBlastWave() noexcept;
// Once a frame on the game thread (TP::kAfterHudPublish): the waves' arrivals settled, their pushes given.
void BlastWaveTick() noexcept;
// A new mission: every wave still travelling is dropped unsettled (its targets are another mission's).
void ResetBlastWave() noexcept;
// The waves not yet settled, or still pushing (streamworld.cpp: the scene is not quiet while one is).
int BlastWavesTravelling() noexcept;
// For blast_effects.cpp (the crater, ejecta, thermal and building parts): whether this area hit (0x542860's GDI, on its
// own thread) is one the model takes as a blast, and the body the wave and the wind push a target as.
bool BlastWaveCaptures(const unsigned char* gdi) noexcept;
blast::Body BlastWaveShape(const gravity::Target& t) noexcept;
// blast_effects.cpp's own block hits (a rock's blow through 0x542670, on the game thread): between these the area hits
// on this thread are not a blast (as the direct hit's and a burning area's tick): no wave, no model crater, no ejecta.
void BlastWaveNotBlastBegin() noexcept;
void BlastWaveNotBlastEnd() noexcept;
}  // namespace crew
