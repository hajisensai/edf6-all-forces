// How hard a vehicle gun's shot hits the senses: the one measure the camera's kick, the barrel's run-back, the report and
// the muzzle's fire and heat all scale by (docs/feature-gun-punch.md). Pure: tests/gun_punch_test.cpp runs it offline.
// The measure is an effective calibre in mm from the round's mass and muzzle speed (physical_recoil.h Projectile, the
// table the hull's own recoil uses), continuous: no size by kind. 43 mm x cbrt(kg) gives 20 for a 0.102 kg round, 31
// for 0.39 kg, 35 for 0.55 kg, 115 for a 19 kg shell; a round faster than 900 m/s counts for more by the root of it (a
// 7.1 kg APFSDS is a tank gun's shot, not an 83 mm's). A slow one never counts for less: a howitzer is not a small gun.
#pragma once
#include <algorithm>
#include <cmath>
#include <string_view>

#include "physical_recoil.h"

namespace crew::punch {
// The sample set (the user, 2026-12-25: 「先做三辆样板」): the GDF-005, the BMPT's autocannons, the Blacker's main gun.
// Every other gun keeps what it had until the look is agreed; then this gate goes and Projectile's table is the set.
inline bool Sample(std::wstring_view file) noexcept {
    constexpr std::wstring_view kSet[]={L"EDF6VC_GDF005_",L"EDF6VC_BMPT_AP_",L"EDF6VC_BMPT_L.",L"EDF6VC_BMPT_R.",L"V_505TANK_CANNON"};
    for(const auto prefix:kSet) {
        if(prefix.size()>file.size())continue;
        bool same=true;
        for(std::size_t i=0;i<prefix.size() && same;++i) {
            const wchar_t c=file[i];
            same=(c>=L'a' && c<=L'z' ? static_cast<wchar_t>(c-L'a'+L'A') : c)==prefix[i];
        }
        if(same)return true;
    }
    return false;
}

// mm; 0: no mass or no speed.
inline float Calibre(float kg,float metresPerSecond) noexcept {
    if(!(kg>0.0f) || !(metresPerSecond>0.0f) || !std::isfinite(kg) || !std::isfinite(metresPerSecond))return 0.0f;
    return std::clamp(43.0f*std::cbrt(kg)*std::sqrt((std::max)(1.0f,metresPerSecond/900.0f)),5.0f,400.0f);
}

// The calibre of a gun by its weapon file and its round's speed (m a frame, 60 a second). 0: not a gun of the set.
inline float CalibreOf(std::wstring_view file,float metresPerFrame) noexcept {
    return Sample(file) ? Calibre(kick::Projectile(file,0.0f),metresPerFrame*60.0f) : 0.0f;
}
}  // namespace crew::punch
