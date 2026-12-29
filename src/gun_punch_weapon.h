// The punch's calibre (gun_punch.h) of a weapon in the game: a sample by its vehicle, not by its gun's file alone. The
// Blacker's guns are on other vehicles too (the 4.1 V301, class Vehicle601_Tank; the custom ground vehicles' parts),
// which keep what they had: of the Vehicle505_Tank vehicles only the Blackers carry these guns
// (the drill tank and the ZW tanks have weapon files of their own).
#pragma once
#include "edf/layout.h"
#include "edf/memory.h"
#include "gun_punch.h"
#include "edf_layout.h"
#include "layout.h"
#include "memory.h"

namespace crew::punch {
constexpr std::size_t kOwner=0x120;           // the weapon's vehicle or soldier
constexpr unsigned kVt505=0x17DADB0;          // .?AVVehicle505_Tank@@
// 0: not a sample gun, or no speed. `file`: WeaponFile(weapon); inside the caller's __try.
inline float CalibreOn(const unsigned char* weapon,std::wstring_view file,float metresPerFrame) noexcept {
    const float mm=CalibreOf(file,metresPerFrame);
    if(!(mm>0.0f) || !BlackerGun(file))return mm;
    const auto* const owner=edf::At<const unsigned char*>(weapon,kOwner);
    return owner && edf::Readable(owner,8) && edf::At<const unsigned char*>(owner,0)==image+kVt505 ? mm : 0.0f;
}
}  // namespace crew::punch
