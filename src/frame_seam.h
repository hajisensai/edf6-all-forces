// Both terrain owners subscribe during feature installation. The game thread
// calls them between the end-of-frame render fence and scene cleanup.
#pragma once
namespace crew {
using FrameLanding=void(*)() noexcept;
bool AddFrameSeam(FrameLanding callback) noexcept;
bool InstallFrameSeam() noexcept;
bool FrameSeamReady() noexcept;
}
