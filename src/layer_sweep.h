// The game's rays on every collision layer at one place, as the probes write them (streamworld_props.cpp SaySides,
// streamworld_outer.cpp): layer_check_logic.h holds them against EDF.dll's layer table. Game thread.
#pragma once
#include "heli.h"
#include "layer_check_logic.h"
#include <cstdint>
#include <cstdio>

namespace crew::layercheck {
// `fixed` the metres to the first hit of the map's ray past moving bodies (-1: none) and `wall` the layer there; every layer whose
// plain ray meets anything ("layer:metres:the layer of what it met"); `wrong` the layers not as the table says ("none": all are).
struct Sweep {
    float fixed=-1.0f;
    int wall=-1;
    char layers[512]="none",wrong[128]="none";
};
inline int LayerOfBody(std::uint32_t body) noexcept { HavokBody b;return HavokBodyAt(body,&b) ? static_cast<int>(b.filter&0x1Fu) : -1; }
inline Sweep SweepLayers(const float* from,const float* to) noexcept {
    Sweep s;
    float hit[3];
    std::uint32_t body=0xFFFFFFu;
    Hit hits[kLayers];
    int used=0,said=0;
    for(int layer=0;layer<kLayers;++layer) {
        Hit& h=hits[layer];
        h.d=LayerRay(from,to,static_cast<std::uint32_t>(layer),hit,&body);
        if(h.d<0.0f)continue;
        h.layer=LayerOfBody(body);
        used+=std::snprintf(s.layers+used,sizeof s.layers-static_cast<std::size_t>(used),"%s%d:%.1f:%d",used ? "," : "",layer,h.d,h.layer);
    }
    s.fixed=MapFixedRayBody(from,to,hit,&body);
    if(s.fixed>=0.0f)s.wall=LayerOfBody(body&0xFFFFFFu);
    const std::uint32_t off=Wrong(edf41layer::kEdf6Table.row,s.wall,s.fixed,hits);
    for(int layer=0;layer<kLayers;++layer)
        if(off>>layer&1u)said+=std::snprintf(s.wrong+said,sizeof s.wrong-static_cast<std::size_t>(said),"%s%d",said ? "," : "",layer);
    return s;
}
// Whether a ray of filter info `filter` first meets a body of filter info `info`.
inline bool RayMeets(const float* from,const float* to,std::uint32_t filter,std::uint32_t info) noexcept {
    float hit[3];
    std::uint32_t body=0xFFFFFFu;
    HavokBody met;
    return LayerRay(from,to,filter,hit,&body)>=0.0f && HavokBodyAt(body,&met) && met.filter==info;
}
}  // namespace crew::layercheck
