// The PlasmaBullet01 hit-light probe of the test-only autopilot (tests/autopilot/plasma_probe.cpp): every plasma hit's
// blast, colour and the PointLight EDF.dll makes of them, and the colour switchable in the run (the EDF4.1 Hector 301
// cannon whiteout on Heigen02 M119, decision pr478-e705337b; docs/re/frame-pacing-re.md section 3).
#pragma once
#include <Windows.h>

namespace autopilot {
using LogFn=void(*)(const char* format,...) noexcept;

// "probe plasma [MODE|cycle SECONDS]". The first call swaps slot 5 (the frame) of PlasmaBullet01's vtable for a wrapper
// (false when the image is not the build it was read from: nothing patched then); later calls only change the mode.
// MODE: 0 the bullet's own colour, 1 EDF4.1's Hector plasma (0.8, 0.2, 3, 1), 2 the donor's at its cap (2, 0.5, 5, 1),
// 3 black (0, 0, 0, 1: no light), 4 black and the flight's trail particles blanked too. cycle: 0, 3, 1, 2, 0, ... each SECONDS (default 20) from the first plasma frame seen.
bool PlasmaProbeCommand(unsigned char* image,LogFn log,const char* args) noexcept;
// Once per autopilot loop (its own thread): writes the rows the frames collected and steps the cycle.
void PlasmaProbeTick() noexcept;
}  // namespace autopilot
