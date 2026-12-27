// The explosion model's travelling shock ring (src/blast_present.cpp; docs/plans/plan-2026-12-16-explosion-model.md §8): one ring
// of the shot layers' pale fast puffs (l.ring) in the horizontal plane at the front's radius, and when the burst is low a
// ring of the ground dust layer (l.groundDust) on the ground there. The caller asks for one of these each time the real
// front (the arrival table: blast_present_logic.h FrontRadius) has gone a step out; the front's passing is the rings in
// a row. Pure like gpufx_layers.h (tests/gpufx_sim_test.cpp's pool runs it); visual only, each machine's own.
#pragma once
#include "gpufx_layers.h"

#include <algorithm>
#include <cmath>

namespace crew::gpufx {

struct ShockRingEvent {
    float pos[3]{};        // the burst's centre
    float ground=0.0f;     // the ground under it; NaN: no dust ring
    float radius=0.0f;     // the front's range now (m)
    float scale=1.0f;      // a puff's size (the layer's unit times this)
    int count=0;           // puffs round the ring
    float drift=0.0f;      // the puffs' outward speed (m/s)
};

// Returns the particles spawned. lod: the caller's (distance and load); a far ring is fewer, bigger puffs.
template<class P>
int SpawnShockRing(P& pool,const LayerDescs& l,Rng& rng,const ShockRingEvent& e,float lod,float dustYield=1.f) noexcept {
    if(!(e.count>0) || !(e.radius>0.0f) || !(lod>0.0f) || !std::isfinite(lod) || !std::isfinite(e.radius))return 0;
    const float grow=LodGrow(lod);
    const int n=(std::max)(6,static_cast<int>(static_cast<float>(e.count)*std::clamp(lod,0.0f,1.0f)+0.5f));
    int made=0;
    for(int i=0;i<n;++i) {
        const float t=6.2831853f*(static_cast<float>(i)+rng.Unit()*0.5f)/static_cast<float>(n);
        const float c=std::cos(t),s=std::sin(t);
        const float at[3]{e.pos[0]+c*e.radius,e.pos[1]+0.25f*e.scale,e.pos[2]+s*e.radius};
        const float v[3]{c*e.drift,0.5f,s*e.drift};
        made+=pool.Spawn(l.ring,at,v,rng,grow*e.scale)>=0;
    }
    if(std::isfinite(e.ground)) {
        const int m=static_cast<int>(float((std::max)(4,n/2))*std::clamp(dustYield,0.f,1.f)+.5f);
        for(int i=0;i<m;++i) {
            const float t=6.2831853f*(static_cast<float>(i)+rng.Unit())/static_cast<float>(m);
            const float c=std::cos(t),s=std::sin(t);
            const float at[3]{e.pos[0]+c*e.radius,e.ground+0.6f*e.scale,e.pos[2]+s*e.radius};
            const float v[3]{c*e.drift*0.5f,rng.Range(0.3f,1.2f),s*e.drift*0.5f};
            made+=pool.Spawn(l.groundDust,at,v,rng,grow*1.2f*e.scale)>=0;
        }
    }
    return made;
}

}  // namespace crew::gpufx
