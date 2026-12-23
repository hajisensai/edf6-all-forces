// The map model renderer's arrays grown without pulling them from under a running draw (render_arrays_logic.h).
#pragma once
namespace crew {
bool InstallRenderArrays() noexcept;
}  // namespace crew
