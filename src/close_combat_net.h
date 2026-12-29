#pragma once
#include "object_net.h"
#include "close_combat_logic.h"

namespace crew::closecombat {
constexpr std::uint32_t kSwingMagic=0x4C574342; // BCWL
// Cosmetic only. A remote party can never specify damage or a world point.
struct Cue {
    object_net::Head head{kSwingMagic,1,0,0,-1};
    std::uint32_t stage=0; // 0..2 Nix, 3..6 Barga limb impact
    float yaw=0,pitch=0,elapsed=0;
    std::uint32_t impact=0;
    std::uint32_t reserved=0;
};
static_assert(sizeof(Cue)==48);
inline bool DecodeCue(const void* data,std::size_t n,Cue& c) noexcept {
    if(!data || n!=sizeof(Cue))return false;
    Cue m;std::memcpy(&m,data,sizeof m);
    if(!object_net::HeadValid(m.head,kSwingMagic,1) || m.head.controller<0 || m.reserved ||
       m.stage>6 || m.impact>1 || !std::isfinite(m.yaw+m.pitch+m.elapsed) ||
       std::fabs(m.yaw)>3.142f || std::fabs(m.pitch)>1.1f || m.elapsed<0 || m.elapsed>1)return false;
    if(m.stage>=3 && !m.impact)return false;
    if(m.stage<3 && m.elapsed>cuts[m.stage].wind+cuts[m.stage].live+0.035f)return false;
    c=m;return true;
}
}
