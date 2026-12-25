// The stream world objects probe (docs/re/streamworld-objects-re.md §4, §6): asked for by the autopilot alone
// (`probe swobj n=4 d=200 models=ab thread=both`, through the export EDF6VehicleCrew_StreamWorldObjectsV1), in the test
// range. It places map buildings mid-mission the way the map load places them (0x1169B0 Preload, 0x111C50 object,
// Preload slot 0), checks them (rays, render, Havok bodies), hits one, removes them all (Delete -> expiry -> Preload
// released) and places them again, and logs one SWOBJ line a step with a verdict on each unknown
// (tests/autopilot/streamworld_objects_analyze.py).
#pragma once

namespace crew {
// TP::kAfterHudPublish (game thread, after the frame's physics steps): one atomic load a frame unless asked.
void StreamWorldObjectsTick() noexcept;
// RP::kMissionState: a run in progress dropped (its Preloads and objects left to the map's teardown).
void ResetStreamWorldObjects() noexcept;
}  // namespace crew
