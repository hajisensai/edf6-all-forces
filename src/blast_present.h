// The explosion model's travel as shown and felt (blast_present.cpp; docs/plans/plan-2026-12-16-explosion-model.md §8; the pure
// half blast_present_logic.h). With the model in effect (ini ExplosionModel; online the host's word, every member's build:
// host_settings.h ExplosionModelInEffect) a burst's camera shake no longer jumps the camera the frame it goes off: it comes
// when the front reaches the player, as strong as the wave there is, and a ring of the shock layers goes out at the front's
// real radius. Off: the stock shake and nothing else. Visual only: each machine shows its own bursts' look, no message.
#pragma once

namespace crew {
// At load (IP::kLast: after the effect hooks of gpufx.cpp / edf41classes.cpp). False: the code is not as read; the stock
// shake stays.
bool InstallBlastPresent() noexcept;
// Once a frame on the game thread (TP::kAfterHudPublish): the shakes due given, the rings gone further out.
void BlastPresentTick() noexcept;
// A new mission: every burst still travelling is dropped.
void ResetBlastPresent() noexcept;
}  // namespace crew
