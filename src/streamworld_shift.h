// The origin shift probe (docs/streamworld-re.md §9.1, step 0): run only when the autopilot asks for it
// (`probe swshift mode=ABC d=2000 n=6`, through the export EDF6VehicleCrew_StreamWorldShiftV1), in the test range,
// alone. It places a parked tank, then shifts both Havok worlds (shiftWorld, write interface slot 76) and the game
// side with them back and forth, and logs one SWSHIFT line a sample (tests/autopilot/streamworld_shift_analyze.py).
#pragma once

namespace crew {
// Game thread (TP::kAfterHudPublish, outside both physics steps): one atomic load while no request is queued.
void StreamWorldShiftTick() noexcept;
// The mission's end: a run in progress is dropped (logged); a queued request stays for the next mission.
void ResetStreamWorldShift() noexcept;
}  // namespace crew
