// How hard a vehicle gun's shot hits the senses: the one measure the camera's kick, the barrel's run-back, the report and
// the muzzle's fire and heat all scale by (docs/plans/feature-gun-punch.md). Pure: tests/gun_punch_test.cpp runs it offline.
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
// By the gun's file alone; the Blacker's guns are on other vehicles too, which gun_punch_weapon.h CalibreOn tells apart.
inline bool Starts(std::wstring_view file,std::wstring_view prefix) noexcept {
    if(prefix.size()>file.size())return false;
    for(std::size_t i=0;i<prefix.size();++i) {
        const wchar_t c=file[i];
        if((c>=L'a' && c<=L'z' ? static_cast<wchar_t>(c-L'a'+L'A') : c)!=prefix[i])return false;
    }
    return true;
}
// The stock guns and the same gun's other rounds (tools/make_stock_stores.py _BLACKER); the Varius loads those too.
inline bool BlackerGun(std::wstring_view file) noexcept {
    return Starts(file,L"V_505TANK_CANNON") || Starts(file,L"V_505TANK_DLC_CANNON") || Starts(file,L"V_505_TANK_AI_CANNON") ||
           Starts(file,L"EDF6VC_AP_") || Starts(file,L"EDF6VC_HE_") || Starts(file,L"EDF6VC_HEAT_") || Starts(file,L"EDF6VC_CANISTER_");
}
inline bool Sample(std::wstring_view file) noexcept {
    return Starts(file,L"EDF6VC_GDF005_") || Starts(file,L"EDF6VC_BMPT_AP_") || Starts(file,L"EDF6VC_BMPT_L.") ||
           Starts(file,L"EDF6VC_BMPT_R.") || BlackerGun(file);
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
