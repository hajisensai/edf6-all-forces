// The blast wave over the real ground, at run time (docs/plans/plan-2026-12-16-explosion-model.md §3; the model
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
// (a cannon's string of shells) shares the rays already cast there. `rays` < 0: the burst's own count (RayCount).
// Past blast::prop::kMostPending waiting, the oldest is dropped.
TraceRef Begin(const float centre[3],float stockRadius,const float* const* points,std::size_t count,int rays=-1);
// What reaches one of the trace's points (game thread). False while the trace runs, for at most
// blast::prop::kMostWaitSeconds; past it, or once the trace is dropped, the stand-in (blast::StandIn). out->n 0: nothing
// does. `sight` (optional): the straight line from the burst, 1 clear, 0 blocked, -1 not tested (the frame's share of
// stand-in casts spent): the fragments' line of sight (blast_fragments.h Sample) takes it rather than casting again.
bool SampleAt(const TraceRef& trace,const float point[3],blast::Arrivals* out,int* sight=nullptr);
// The wave a trace was for is gone (settled, flushed): a trace not answered yet is dropped (no more casts, no solve).
void Drop(const TraceRef& trace) noexcept;
// Once a frame on the game thread (blast_wave.cpp's tick): the traces' casts, within this frame's share of time.
void Step() noexcept;
// A new mission: every trace still waiting, and every job not yet started on the worker, is dropped (its casts are
// another map's).
void Reset() noexcept;
}  // namespace blastprop
// The process going away (plugin.cpp's DLL_PROCESS_DETACH): the worker leaves its loop (nothing waited for).
void StopBlastPropagation() noexcept;

// For the sound (§8): the blast's sound should leave the burst with its wave and reach the listener when the wave does
// (round a hill later than in the open, weaker).
//  - SetBlastListener: the listener's position, each frame (any thread). Every trace begun in the next second takes it
//    as one of its points (the direct path, the echoes, the diffraction grid when it is within 120 m of the blast).
//    The listener is a point only of the traces within blast::prop::kListenerTraceReach (400 m) of it.
//  - RequestBlastTrace: a blast that hits no target (none is traced for the shock otherwise), traced for the listener
//    when it is within that reach (fewer rays the farther: blast::prop::ListenerRays); a trace already begun within 1 m
//    in the last 2 s (a string of shells) is the one.
//  - BlastArrivalAt (game thread): the first arrival, seconds after the burst, at `pos` of the latest traced blast
//    centred within 1 m of `centre` in the last 10 s. False: no such blast, or its trace still runs (ask again next
//    frame). A point no path of the field reaches (in the shadow beyond the diffraction grid) gets the straight line's
//    time, `pressure_scale` 0. A `pos` past the reach is answered at once by the stand-in (blast::StandIn: the free
//    field, the shadow's past cover) for `stockRadius`.
struct BlastArrival {
    float seconds=0.0f;          // after the burst
    float pressure_scale=0.0f;   // the first wave's peak over the free field's at that range
    bool direct=false;           // the straight line clear
};
void SetBlastListener(const float pos[3]) noexcept;
void RequestBlastTrace(const float centre[3],float stockRadius) noexcept;
bool BlastArrivalAt(const float centre[3],float stockRadius,const float pos[3],BlastArrival* out) noexcept;
}  // namespace crew
