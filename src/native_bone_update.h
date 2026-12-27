#pragma once

namespace crew {
// The rendering thread brackets each native visibility process.
bool BeginPaletteView() noexcept;
void EndPaletteView(bool report) noexcept;
bool InstallNativePoseSync() noexcept;
bool InstallNativePalette() noexcept;
unsigned InstallNativeBoneUpdate() noexcept;
}
