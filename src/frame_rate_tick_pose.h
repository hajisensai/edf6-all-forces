// R1 (docs/unlimited-fps-re.md §4.3.2): a tick must not rewrite a draw pose the render thread may be drawing
// (frame_rate_tick_pose.cpp). Driven by frame_rate_view.cpp only: installed with it, flushed at its frame end fence.
#pragma once

namespace crew {
namespace tickpose {
// framerateview::Install: the hit reaction's pose call (HumanBase vslot_18, 0x571E40 -> 0x6BA950) redirected when both
// signatures match. False (logged): left as the game has it.
bool Install() noexcept;
// Game thread, after the frame end fence (the render thread has drawn the frame; the next recording and the next frame's
// object deletion 0x1195F20 not yet run): every body the ticks re-posed gets its draw pose copied from its bone records
// (0x1100F10), the copy the game made inside the tick.
void Flush() noexcept;
// Game thread, since the last call: bodies deferred to the fence, those copied there, those gone by then.
void TakeCounts(unsigned& deferred,unsigned& copied,unsigned& gone) noexcept;
}  // namespace tickpose
}  // namespace crew
