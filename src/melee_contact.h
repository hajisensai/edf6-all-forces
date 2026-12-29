#pragma once
#include "objref.h"
#include "sazabi_sound.h"

namespace crew {
struct MeleeSurface {
    const void* owner=nullptr;
    float point[3]{};
    std::uint32_t body=0xFFFFFFu;
};
MeleeSurface MeleeRay(const float* from,const float* to) noexcept;
// Called after the registry walk, on the attacking instance only. True means
// the target lost health or died during synchronous message dispatch.
bool MeleeContact(unsigned char* owner,ObjRef target,const float* point,const float* direction,std::uint32_t body,float damage) noexcept;
void SazabiFlash(SzSfx which,const float* at) noexcept;
void SazabiExhaust(const float* at,const float* dir,float width,float level) noexcept;
void BladeTrace(const float* from,const float* to,bool heavy) noexcept;
void MeleeSparks(const float* point,const float* direction,bool heavy) noexcept;
}
