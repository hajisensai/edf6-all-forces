// The probe's rays against the group filter's rules (streamworld_props.cpp SaySides / SayGroups), the pure part
// (tests/layer_check_test.cpp): what each collision layer's ray met before a wall, against EDF.dll's layer table, and a body of a
// system group against rays in and out of it (docs/re/havok-group-filter-re.md §1, docs/re/bigworld-re.md §5).
#pragma once
#include "collision_group_logic.h"
#include "edf41_hitlayer.h"
#include <cstdint>

namespace crew::layercheck {
constexpr int kLayers=edf41layer::kLayers;
constexpr float kSame=0.05f;   // m: at the wall
// A layer's ray's first hit: m along it (< 0: none) and that body's layer (< 0: not known).
struct Hit { float d=-1.0f; int layer=-1; };
// The layers (a bit each) whose ray is not as `table` says before a wall on `wall` (its layer) `at` m away: what it met is on a
// layer it does not meet or on none known, or it meets the wall's layer and went past it.
constexpr std::uint32_t Wrong(const std::uint32_t (&table)[kLayers],int wall,float at,const Hit (&hits)[kLayers]) noexcept {
    std::uint32_t wrong=0;
    for(int l=0;l<kLayers;++l) {
        const Hit& h=hits[l];
        const bool met=h.d>=0.0f;
        if((met && !edf41layer::Sees(table,l,h.layer)) || (edf41layer::Sees(table,l,wall) && !(met && h.d<=at+kSame)))wrong|=1u<<l;
    }
    return wrong;
}
// The three rays at a body of system group G (`info` its filter info): one of another group, on a layer that meets its layer
// (met); one of its own group the two of which keep apart, on that layer (not met); one of its own group that touches, on a layer
// that does not meet its layer (met: the group is asked before the layers). False: no group, or no such layers.
struct Rays { std::uint32_t other=0,own=0,forced=0; };
constexpr bool RaysAt(const std::uint32_t (&table)[kLayers],std::uint32_t info,Rays& out) noexcept {
    using namespace collisiongroup;
    const std::uint32_t group=Group(info),layer=Layer(info);
    if(!group || !layer)return false;
    int meets=0,passes=0;   // of the layers 1..28: 0 meets everything
    for(int l=1;l<edf41layer::kEdf6FilterLayers-1;++l) {
        if(edf41layer::Sees(table,l,static_cast<int>(layer))){if(!meets)meets=l;}
        else if(!passes)passes=l;
    }
    if(!meets || !passes)return false;
    out.other=Compose(static_cast<std::uint32_t>(meets),group==0xFFFFu ? 1u : group+1u,0,0);
    out.own=Compose(static_cast<std::uint32_t>(meets),group,Dont(info),Sub(info));
    out.forced=Compose(static_cast<std::uint32_t>(passes),group,(Dont(info)+1u)&0x1Fu,(Sub(info)+1u)&0x1Fu);
    return true;
}
}  // namespace crew::layercheck
