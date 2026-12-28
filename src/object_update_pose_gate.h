// Read-only evidence for the exact pose-mode gate installed by this
// object-update instance. Never follow a jump supplied by the image:
// the code pointer is the one returned by our own successful install.
#pragma once
#include "object_update_mt_logic.h"

namespace crew::objmt {
constexpr unsigned kPoseFunction=0x6ED480,kPoseGate=0x6ED48A;
inline const GateSite* StandingPoseSite() noexcept {
    for(const auto& gate:kGateSites)
        if(gate.function==kPoseFunction && gate.site==kPoseGate && gate.gate==Gate::kPose &&
           gate.src==Src::kRcx && gate.size==9)return &gate;
    return nullptr;
}
inline bool VerifyPoseGateBytes(const unsigned char* site,const unsigned char* installed,
                                const volatile std::uint32_t* pending,const void* flush,
                                unsigned char (&original)[9]) noexcept {
    const auto* g=StandingPoseSite();
    if(!g || !site || !installed || !pending || !flush || *site!=0xE9)return false;
    std::int32_t relative=0;
    std::memcpy(&relative,site+1,sizeof relative);
    if(reinterpret_cast<std::intptr_t>(installed)-reinterpret_cast<std::intptr_t>(site+5)!=relative)return false;
    for(unsigned i=5;i<g->size;++i)if(site[i]!=0x90)return false;
    unsigned char expected[kCaveMax];
    const auto n=BuildGateCave(expected,sizeof expected,pending,g->src,static_cast<std::uint32_t>(g->gate),
                               flush,g->bytes,g->size,site+g->size);
    if(!n || std::memcmp(expected,installed,n)!=0)return false;
    std::memcpy(original,g->bytes,sizeof original);
    return true;
}
} // namespace crew::objmt
