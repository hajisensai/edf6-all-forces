#pragma once

namespace crew {
// The rendering thread brackets each native visibility process.
bool BeginPaletteView() noexcept;
void EndPaletteView(bool report) noexcept;
bool InstallNativePoseSync() noexcept;
bool InstallNativePalette() noexcept;
// Read-only receipt for the map renderer's one UpdateSubresource site.
// Only a completed five-writer installation can issue a valid receipt.
bool PaletteWriteRedirect(unsigned site,const unsigned char* thunk,const void* callback) noexcept;
unsigned InstallNativeBoneUpdate() noexcept;
bool BuildWorldFrom(unsigned char* model,const float* matrix) noexcept;
}
