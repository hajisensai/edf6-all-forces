// Read-only evidence for the exact pose and query gates installed by this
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
constexpr unsigned kQueryFunctions[]={0x11A7EE0,0x11A7480,0x11A77C0,0x11A70B0};
constexpr unsigned kQueryCount=sizeof kQueryFunctions/sizeof kQueryFunctions[0];
template<class Sites> inline const GateSite* QueryGateSite(unsigned function,const Sites& sites) noexcept {
    for(const auto& g:sites)if(g.function==function) {
        if(function==kQueryFunctions[0] && g.site==0x11A7F1E && g.src==Src::kR8 && g.gate==Gate::kRay && g.size==7)return &g;
        if(function==kQueryFunctions[3] && g.site==0x11A70EE && g.size==6 && g.src==Src::kRcx && g.gate==Gate::kBox)return &g;
        if(g.src!=Src::kRcx || g.gate!=Gate::kBody)return nullptr;
        if(function==kQueryFunctions[1] && g.site==0x11A74A7 && g.size==7)return &g;
        if(function==kQueryFunctions[2] && g.site==0x11A77F1 && g.size==6)return &g;
    }
    return nullptr;
}
inline const GateSite* QueryGateSite(unsigned function) noexcept { return QueryGateSite(function,kGateSites); }
inline bool VerifyGateBytes(const GateSite* g,const unsigned char* site,const unsigned char* installed,
                            const volatile std::uint32_t* pending,const void* flush) noexcept {
    if(!g || g->size<5 || g->size>sizeof g->bytes || !site || !installed || !pending || !flush || *site!=0xE9)return false;
    std::int32_t relative=0;
    std::memcpy(&relative,site+1,sizeof relative);
    if(reinterpret_cast<std::intptr_t>(installed)-reinterpret_cast<std::intptr_t>(site+5)!=relative)return false;
    for(unsigned i=5;i<g->size;++i)if(site[i]!=0x90)return false;
    unsigned char expected[kCaveMax];
    const auto n=BuildGateCave(expected,sizeof expected,pending,g->src,static_cast<std::uint32_t>(g->gate),
                               flush,g->bytes,g->size,site+g->size);
    return n && !std::memcmp(expected,installed,n);
}
inline bool VerifyPoseGateBytes(const unsigned char* site,const unsigned char* installed,
                                const volatile std::uint32_t* pending,const void* flush,
                                unsigned char (&original)[9]) noexcept {
    const auto* g=StandingPoseSite();
    if(!VerifyGateBytes(g,site,installed,pending,flush))return false;
    std::memcpy(original,g->bytes,sizeof original);
    return true;
}
} // namespace crew::objmt
