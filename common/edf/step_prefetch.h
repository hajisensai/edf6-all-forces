#pragma once
#include <cstdint>

// Workers query residency of observed addresses without dereferencing
// pages. Game and render threads consume separate streams. A late
// result is discarded. Permissions expire at the regular Readable tick.
namespace edf {
struct PrefetchStats {
    unsigned submitted=0,ready=0,dropped=0,installed=0,hits=0;
    unsigned during=0,accepted=0;
    unsigned historyInstalled=0,historyHits=0;
};
// An object phase can outlast the permissions obtained during
// physics. While open, a new tick's first miss can launch another
// background request. Only the calling game thread consumes replies.
void ObjectPrefetchWindow(bool open) noexcept;
// Between AI and physics, including catch-up steps with no preceding
// draw. Only the caller that opened the window may close it.
bool BeginInputPrefetch() noexcept;
void EndInputPrefetch() noexcept;
// The renderer owns a second speculative batch, never the game batch.
// Only the caller that acquired it may end the window.
bool BeginRenderPrefetch() noexcept;
void EndRenderPrefetch() noexcept;
// Game thread only. Overlap recording and physics with the next step.
void StartStepPrefetch() noexcept;
void FinishStepPrefetch() noexcept;
PrefetchStats TakePrefetchStats() noexcept;
}
