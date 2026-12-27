#pragma once
#include "edf_layout.h"
#include "layout.h"
#include "game_message.h"
#include "objref.h"
#include <cmath>
#include <cstring>

namespace crew::melee {
using Dispatch=bool(*)(void*,std::uint32_t,void*);
// Synchronous native message. The borrowed weak and hit buffer are valid only
// for this call. GameDamageInfo and its 0x30-byte record: docs/re/explosion-re.md.
inline bool Deal(Dispatch dispatch,unsigned char* owner,ObjRef target,const float* point,
                 const float* direction,std::uint32_t body,float damage) noexcept {
    if(!owner || target.obj==owner || !objref::Alive(target) || !(damage>0 && std::isfinite(damage)) ||
       !std::isfinite(point[0]+point[1]+point[2]+direction[0]+direction[1]+direction[2]))return false;
    const float before=At<float>(target.obj,kHp);
    const ObjRef by=ObjRef::Of(owner);
    if(!objref::Alive(by))return false;
    alignas(16) unsigned char gdi[0x90]{};
    alignas(16) float hit[12]={point[0],point[1],point[2],1,-direction[0],-direction[1],-direction[2]};
    std::memcpy(hit+8,&body,sizeof body);
    Put<const void*>(gdi,0x10,by.obj);
    Put<const void*>(gdi,0x18,by.ctrl);
    Put<std::int32_t>(gdi,0x24,At<std::int32_t>(owner,kTeam));
    std::memcpy(gdi+0x30,hit,16);
    Put<float>(gdi,0x4C,1);
    Put<float>(gdi,0x50,damage);
    Put<float>(gdi,0x64,0.5f);
    Put<float>(gdi,0x68,1);
    Put<void*>(gdi,0x78,hit);
    Put<std::size_t>(gdi,0x80,1);
    Put<std::size_t>(gdi,0x88,1);
    dispatch(const_cast<void*>(target.obj),kMsgDamage,gdi);
    return objref::Exists(target) && (At<unsigned char>(target.obj,kDead) || At<float>(target.obj,kHp)<before);
}
}
