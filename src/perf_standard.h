// The PERF STD rows (PerfProbe=1): what the frame's parts cost, one row a second, for tools/perf_standard.py.
//
// Everything is counted in the threads' own cycles (QueryThreadCycleTime): a thread pushed off its core, or waiting, adds nothing. The
// wall ticks of the same stretches stand beside them only to show how far off the wall clock was. Between frames each of the two
// threads runs the ruler (common/edf/cost_ruler.h) kRulerMs apart, on its own core and outside every counted stretch: its cost there
// and then says how dear the machine's cycles were.
//
// The module knows nothing of the game: perf_probe.cpp calls it from its hooks, tools/perf_ruler.cpp from a stand-in for the game.
#pragma once

namespace crew::perfstandard {
constexpr unsigned kPhases=5;          // perf_hud.h kStepScopes: ai (with the step's setup before it), pre, havok, object, camera
extern bool on;                        // Start ran and the ruler is ready; every caller asks first
void Start() noexcept;
// The game thread, at the frame anchor: the frame before is closed (the scene steps it took), a full window written, the ruler run when
// due, and the new frame begins.
void Frame(unsigned stepsBefore) noexcept;
void UpdateBegin() noexcept;           // System::update: the draw, then the steps
void UpdateEnd() noexcept;
void DrawBegin() noexcept;
void DrawEnd() noexcept;
void PhaseEnd(unsigned phase) noexcept;   // the stretch since the phase before ended (the first: since the draw)
void Fence() noexcept;                 // the game thread's own work of the frame is done; what follows is waiting
void Presented() noexcept;             // the render thread, after its Present
}  // namespace crew::perfstandard
