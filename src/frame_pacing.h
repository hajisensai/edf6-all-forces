// The game's window-thread spin and frame-step Sleep(1) made real waits (frame_pacing.cpp).
#pragma once
#include <cstdint>

namespace crew {
bool InstallFramePacing() noexcept;
// Read-only verification for other users of a material call. An owner
// claim alone cannot prove that the original redirect actually succeeded.
bool FrameMaterialRedirect(unsigned rva) noexcept;
// The game thread's spin on the render fence 0x111CC20 made a wait on its event.
bool InstallRenderFence() noexcept;
// The render fence's waits completed so far (each: the render thread has run every draw the game thread recorded before
// it), any thread; false when the fence wait is not in (InstallRenderFence refused): the count stands still.
bool RenderFencesPassed(std::uint64_t& count) noexcept;
// Game thread, outside the frame's own end: waits until the render thread has done every command recorded so far (0x111CC20, as
// the stock's scene end does before it frees the map). False: the fence loop is not as read, nothing waited for.
bool WaitRenderFence() noexcept;
struct WorldFlushStats { std::uint64_t views,requests,submits,queries; };
WorldFlushStats TakeWorldFlushStats() noexcept;
// Device setup hook for MaxFrameLatency and the offline PerfMsaa measurement.
bool InstallFrameLatency() noexcept;
// Whether the frame step's wait is TickWait (frame_rate.cpp's gate waits through it).
bool FramePacingTickWaitInstalled() noexcept;
// With the frame gate on (frame_rate.cpp), TickWait waits the QPC counts this gives (to the next presentation slot)
// instead of to the next tick boundary.
using GateWaitFn=unsigned long long(*)(unsigned long long now) noexcept;
void SetFramePacingGate(GateWaitFn wait) noexcept;
}  // namespace crew
