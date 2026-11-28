#pragma once
// The stock UI textures the plugin screens are skinned with (src/ui_skin_logic.h kTextures): the installer's
// Mods/Plugins/EDF6VehicleCrew.uiskin.bin (tools/ui_skin.py, read from the player's Root.cpk) read once into memory.
// No stand-in: a file missing or malformed is logged once and no piece is drawn (the installation is broken).
#include <cstdint>

namespace crew::uiskin {

struct Image {
    int w=0, h=0;
    const std::uint32_t* bgra=nullptr;   // w * h words 0xAARRGGBB, straight alpha; the process's (never freed)
};

// Texture `index` (TextureIndex) of the installed file; false when the file is missing / malformed (logged once) or the
// index is out of range. Any thread (the first call reads the file).
bool ImageOf(int index,Image* out) noexcept;

}  // namespace crew::uiskin
