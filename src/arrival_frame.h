// The room a call is planned in (support_entry.h): the map's own ground and physical square, or on a streamed map, whose world
// is tens of km a side (world.h WideWorld), kFrameHalf round the call's target: "off the map" is then past that square's edge, as
// far out as on the big map (it was the streamed map's whole window until 2026-12-22), never 60 km away.
#pragma once
#include "playarea.h"
#include "support_entry.h"
#include "world.h"
#include <cmath>

namespace crew {
constexpr float kFrameHalf=5120.0f,kFrameRoom=5700.0f;   // m: its ground's edge, and the square a body may fly in, from its middle
struct ArrivalFrame { PlayArea area;support::Reach reach; };
inline ArrivalFrame FrameFor(const float* target,float draw,float journey=0.0f) noexcept {
    ArrivalFrame f{MapPlayArea(),support::Reach{ArrivalHalf(),draw,journey}};
    if(!WideWorld() || !target || !std::isfinite(target[0]+target[2]))return f;
    const float most=ArrivalHalf()-kFrameRoom;   // the whole square inside the world
    const float c[2]={std::fmax(-most,std::fmin(most,target[0])),std::fmax(-most,std::fmin(most,target[2]))};
    for(int k=0;k<2;++k) {
        f.area.lo[k]=std::fmax(f.area.lo[k],c[k]-kFrameHalf+area::kVoidMargin);
        f.area.hi[k]=std::fmin(f.area.hi[k],c[k]+kFrameHalf-area::kVoidMargin);
    }
    f.reach.half=kFrameRoom;f.reach.cx=c[0];f.reach.cz=c[1];
    return f;
}
}  // namespace crew
