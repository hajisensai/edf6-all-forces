#pragma once
#include "../edf_layout.h"
#include "../memory.h"
#include "../scene_draw/view_events.h"

namespace crew::gpufx {
constexpr unsigned kWorldPass1Call=0x11E2589,kWorldPass1Fn=0x11B6250;
constexpr unsigned kDrsLightPush=0x112C860,kDrsLightPushImpl=0x112E020;
inline constexpr unsigned char kWorldPass1Sig[]={0xE8,0xC2,0x3C,0xFD,0xFF};
inline constexpr unsigned char kDrsLightPushSig[]={0x48,0x8B,0x49,0x08,0xE9,0xB7,0x17,0x00,0x00};
inline constexpr unsigned char kDrsLightPushImplSig[]={0x48,0x8B,0xC4,0x48,0x83,0xEC,0x68,0x48,0x81,0xB9,0x50,0x09,0x00,0x00,0x00,0x08};
using WorldPass1Fn=void(__fastcall*)(void*,void*,const void*);

inline bool InstallLights(WorldPass1Fn hook) noexcept {
    bool changed=false;
    const bool installed=Matches(kWorldPass1Call,kWorldPass1Sig,sizeof(kWorldPass1Sig)) &&
        Matches(kDrsLightPush,kDrsLightPushSig,sizeof(kDrsLightPushSig)) &&
        Matches(kDrsLightPushImpl,kDrsLightPushImplSig,sizeof(kDrsLightPushImplSig)) &&
        RedirectCall(image+kWorldPass1Call,image+kWorldPass1Fn,reinterpret_cast<void*>(hook),changed);
    scenedraw::opaqueInstalled.store(installed,std::memory_order_release);
    return installed;
}
}  // namespace crew::gpufx
