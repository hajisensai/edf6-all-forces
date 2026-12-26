#pragma once
#include <cmath>
#include <cstddef>
#include <string_view>

namespace crew::kick {
// Effective projectile kg per fired holder event, not ammunition carried or
// explosive yield. Pellets share the mass of one cartridge. Tunable game values.
inline float Projectile(std::wstring_view name,float mark) noexcept {
    const auto is=[&](std::wstring_view prefix) {
        if(prefix.size()>name.size())return false;
        for(std::size_t i=0;i<prefix.size();++i) {
            wchar_t c=name[i];
            if(c>=L'a' && c<=L'z')c=static_cast<wchar_t>(c-L'a'+L'A');
            if(c!=prefix[i])return false;
        }
        return true;
    };
    if(is(L"EDF6VC_JET_GUN_"))return mark==7073 || mark==7001 || mark==7202 ? 0.395f : 0.102f;
    if(is(L"EDF6VC_MG") || is(L"EDF6VC_PZH2000_MG_"))return 0.0095f;
    if(is(L"EDF6VC_AP_") || is(L"V_505TANK_CANNON01S.") || is(L"V_505TANK_CANNON02S."))return 7.1f;
    if(is(L"EDF6VC_HEAT_"))return 11.4f;
    if(is(L"EDF6VC_CANISTER_"))return 10.0f;
    if(is(L"EDF6VC_HE_") || is(L"V_505TANK_CANNON") || is(L"V_505TANK_DLC_CANNON") ||
       is(L"V_505_TANK_AI_CANNON") || is(L"V601_TANK_CANNON") || is(L"V_601TANK_CANNON"))return 19.0f;
    if(is(L"V_403TANK_CANNON") || is(L"V_403TANK_AI_CANNON") || is(L"V_403TANK_DLC2_CANNON") || is(L"EDF6VC_RAILGUN_"))return 10.0f;
    if(is(L"V_404BIGTANK_MAINCANNON") || is(L"V_404BIGTANK_AI_MAINCANNON") || is(L"V_404BIGTANK_DLC_MAINCANNON"))return 100.0f;
    if(is(L"V_404BIGTANK_SUBCANNON"))return 19.0f;
    if(is(L"EDF6VC_PZH2000_") || is(L"EDF6VC_HOWITZER_"))return 43.5f;
    if(is(L"EDF6VC_FLAK88_"))return 9.4f;
    if(is(L"V603_FLAK_GUN") || is(L"EDF6VC_FLAK_") || is(L"EDF6VC_GDF005_"))return 0.55f;
    if(is(L"EDF6VC_BMPT_AP_") || is(L"EDF6VC_BMPT_L.") || is(L"EDF6VC_BMPT_R.") ||
       is(L"EDF6VC_TUNGUSKA_L") || is(L"EDF6VC_TUNGUSKA_R"))return 0.39f;
    if(is(L"V_401STRIKER_CANNON") || is(L"EDF6VC_AC_HE_") || is(L"EDF6VC_AC_AP_"))return 0.185f;
    if(is(L"EDF6VC_VULCAN_") || is(L"EDF6VC_QVULCAN_AP_") || is(L"EDF6VC_QUADVULCAN_") || is(L"EDF6VC_CIWS_"))return 0.102f;
    return 0; // missiles, bombs, beams and unprofiled weapons keep their stock path
}
struct Impulse { float j[3]{},torque[3]{}; };
inline bool Shot(float kg,float relativeSpeed,const float* dir,const float* muzzle,const float* centre,Impulse& out) noexcept {
    if(!(kg>0 && kg<=1000 && relativeSpeed>0 && relativeSpeed<=50000))return false;
    const float length=std::sqrt(dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2]);
    if(!(length>1e-6f && std::isfinite(length)))return false;
    float r[3];
    for(int i=0;i<3;++i) {
        r[i]=muzzle[i]-centre[i];
        if(!(std::fabs(r[i])<=150.0f))return false;
        out.j[i]=-kg*relativeSpeed*(dir[i]/length);
    }
    for(int i=0;i<3;++i) {
        const int a=(i+1)%3,b=(i+2)%3;
        out.torque[i]=r[a]*out.j[b]-r[b]*out.j[a]; // angular impulse, N m s
    }
    return true;
}
void __fastcall FixedWingFire(unsigned char* vehicle,unsigned char* holder) noexcept;
void SideGun(const unsigned char* vehicle,const float* muzzle,const float* target,float kg,float speed) noexcept;
void Install() noexcept;
}  // namespace crew::kick
