#pragma once

namespace crew::scenedraw {
// Load only. The three callbacks share render-thread state.
void InstallOcclusion() noexcept;
void ResetOcclusion() noexcept;
void RefreshOcclusion() noexcept;
}
