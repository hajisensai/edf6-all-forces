// The blast wave over the real ground, at run time (docs/plan-2026-12-16-explosion-model.md §3; the model
// blast_propagation_logic.h, its runtime blast_propagation.cpp). blast_wave.cpp begins a trace when a wave closes and
// asks it, per target, what reaches the target; the sound asks it when the wave reaches the listener.
//
// Threads. The game's Havok ray (heli.h MapFixedRay & co.) is cast on the game thread only, a few milliseconds of it a
// frame (Step): the physics world is changed by the game's own workers during its frame, and its object update gates
// every ray query for that reason (object_update_mt_logic.h Reason::kRayQuery). Everything else (the waves at each
// target, the diffraction field) runs on this module's worker thread. The front moves about 6 m a frame at sound speed,
// so a target is reached about when its trace is done; until then it waits (blast_wave.cpp keeps it unsettled).
#pragma once
#include "blast_propagation_logic.h"
#include <cstddef>
#include <memory>

namespace crew {
namespace blastprop {
struct Trace;
using TraceRef=std::shared_ptr<Trace>;
// A closed wave (game thread): the burst's centre, its stock radius, its targets' points (each the point the wave
// reaches the target at; asked back by the same values). The burst traced again at the same place within a moment
// (a cannon's string of shells) shares the rays already cast there.
TraceRef Begin(const float centre[3],float stockRadius,const float* const* points,std::size_t count);
// What reaches one of the trace's points (game thread). False while the trace runs. out->n 0: nothing does.
bool SampleAt(const TraceRef& trace,const float point[3],blast::Arrivals* out);
// Once a frame on the game thread (blast_wave.cpp's tick): the traces' casts, within this frame's share of time.
void Step() noexcept;
// A new mission: every trace still waiting is dropped (its casts are another map's).
void Reset() noexcept;
}  // namespace blastprop

// For the sound (§8): the blast's sound should leave the burst with its wave and reach the listener when the wave does
// (round a hill later than in the open, weaker).
//  - SetBlastListener: the listener's position, each frame (any thread). Every trace begun in the next second takes it
//    as one of its points (the direct path, the echoes, the diffraction grid when it is within 120 m of the blast).
//  - RequestBlastTrace: a blast that hits no target (none is traced for the shock otherwise), traced for the listener.
//  - BlastArrivalAt / ArrivalTimeAt (game thread): the first arrival, seconds after the burst, at `pos` of the latest
//    traced blast centred within 1 m of `centre` in the last 10 s. False / < 0: no such blast, or its trace still runs
//    (ask again next frame). A point no path of the field reaches (in the shadow beyond the diffraction grid) gets the
//    straight line's time, `pressure_scale` 0.
struct BlastArrival {
    float seconds=0.0f;          // after the burst
    float pressure_scale=0.0f;   // the first wave's peak over the free field's at that range
    bool direct=false;           // the straight line clear
};
void SetBlastListener(const float pos[3]) noexcept;
void RequestBlastTrace(const float centre[3],float stockRadius) noexcept;
bool BlastArrivalAt(const float centre[3],const float pos[3],BlastArrival* out) noexcept;
float ArrivalTimeAt(const float centre[3],const float pos[3]) noexcept;
}  // namespace crew
