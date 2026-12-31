// Frames above the game's 59.94 Hz (frame_rate.cpp, docs/re/unlimited-fps-re.md): ini FrameRateCap, 0 = the game's rate.
#pragma once

namespace crew {
// Before the application's init, after InstallFramePacing (the gate waits through its TickWait).
void InstallFrameRate() noexcept;
// The system update and frame gate were installed on the stock timing path.
bool RecordDriverReady() noexcept;
}  // namespace crew
