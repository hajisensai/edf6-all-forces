// Single-thread recording windows only. Binding follows cameras and
// borrows the pose reader's view. Private receivers retire after the
// real end-of-frame fence, including when an option was withdrawn.
#pragma once
#include <cstdint>

namespace crew::picture {
bool InstallRounds() noexcept;
void BindRounds(bool newStep) noexcept;
void DrawRounds(float alpha) noexcept;
// True only between an actual nonempty publication and its withdrawal.
// This does not claim a native draw; culling may suppress every receiver.
bool RoundsPublished(std::uint32_t epoch) noexcept;
void RestoreRounds() noexcept;
void ResetRounds() noexcept;
} // namespace crew::picture
