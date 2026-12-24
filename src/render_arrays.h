// The map model renderer's arrays grown without pulling them from under a running draw (render_arrays_logic.h).
#pragma once
namespace crew {
bool InstallRenderArrays() noexcept;
// The scene's end, nothing of it built any more: the blocks its arrays outgrew freed, the draws in them waited out.
void RenderArraysSceneOver() noexcept;
}  // namespace crew
