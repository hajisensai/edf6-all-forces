// The explosion model's own effects (blast_effects.cpp; docs/plans/plan-2026-12-16-explosion-model.md §5 §6), the pure half:
// each event is a few puffs of one of the existing blast layers (gpufx_layers.h) at a place, a velocity and a size the
// model's physics gave (a block of ejecta on its ballistic arc, a clod of the dirt column, the fireball at its radius,
// the thermal's cap and stem as it rises, the dust the inflow drags along the ground), so what is seen is as big and as
// fast as what the model computes. The size is the puff's half width in metres at its birth (the layer's own growth over
// its life follows). Visual only, this machine's: every machine makes its own from its own blasts.
#pragma once
#include "gpufx_layers.h"

#include <algorithm>
#include <cmath>

namespace crew::gpufx {

enum class ModelPuff : int { chunk, clod, fireball, flash, stem, cap, inflow, pollen, amber, fleck, flame, mist, crimson };
struct ModelPuffEvent {
    float pos[3]{};
    float vel[3]{};
    float size=1.0f;     // m, half width at birth
    float spread=0.0f;   // m: the puffs scattered this far round pos (velocity jittered by a tenth)
    int count=1;
    ModelPuff kind=ModelPuff::clod;
    bool ornament=false;   // explicit non-attack wing glints / extra scales only
    bool secondary=false;  // companion reflection of a primary glint on this wing
};

inline int ModelPuffLayer(const LayerDescs& l,ModelPuff k) noexcept {
    switch(k) {
    case ModelPuff::chunk:return l.debris;
    case ModelPuff::clod:return l.dirt;
    case ModelPuff::fireball:return l.fireball;
    case ModelPuff::flash:return l.hot;
    case ModelPuff::stem:return l.bigDust;
    case ModelPuff::cap:return l.black;
    case ModelPuff::inflow:return l.groundDust;
    case ModelPuff::pollen:return l.pollen;
    case ModelPuff::amber:return l.amber;
    case ModelPuff::mist:return l.mist;
    case ModelPuff::crimson:return l.crimson;
    case ModelPuff::fleck:return l.fleck;
    case ModelPuff::flame:return l.flame;
    }
    return -1;
}
// The puffs of one event after LOD (a far or crowded one fewer and bigger: LodGrow), at least one while lod > 0.
inline int CountModelPuff(const ModelPuffEvent& e,float lod) noexcept {
    if(!(e.count>0) || !(lod>0.0f) || !(e.size>0.0f) || !std::isfinite(e.size))return 0;
    const int n=static_cast<int>(static_cast<float>(e.count)*std::clamp(lod,0.0f,1.0f)+0.5f);
    return (std::max)(1,(std::min)(n,64));
}

template<class P>
int SpawnModelPuff(P& pool,const LayerDescs& l,Rng& rng,const ModelPuffEvent& e,float lod,const float* viewer=nullptr,
                   decor::Filter scales={}) noexcept {
    const int layer=ModelPuffLayer(l,e.kind);
    const auto* d=pool.DescAt(layer);
    const int n=CountModelPuff(e,lod);
    if(!d || !n)return 0;
    for(float v:e.pos)if(!std::isfinite(v))return 0;
    for(float v:e.vel)if(!std::isfinite(v))return 0;
    // The layer's birth size is sizeMin..sizeMax at scale 1: the scale that makes its middle e.size.
    const float unit=0.5f*(d->sizeMin+d->sizeMax);
    if(!(unit>0.0f))return 0;
    const float grow=e.count>n ? std::sqrt(static_cast<float>(e.count)/static_cast<float>(n)) : 1.0f;
    const float scale=e.size/unit*grow;
    const float jitter=0.1f*std::sqrt(e.vel[0]*e.vel[0]+e.vel[1]*e.vel[1]+e.vel[2]*e.vel[2]);
    int made=0;
    for(int i=0;i<n;++i) {
        float p[3],v[3];
        for(int k=0;k<3;++k) {
            p[k]=e.pos[k]+(e.spread>0.0f ? rng.Range(-e.spread,e.spread) : 0.0f);
            v[k]=e.vel[k]+(i ? rng.Range(-jitter,jitter) : 0.0f);
        }
        // Test the jittered particle, not just its parent cloud. Keep the
        // surrounding trail visible without putting large cards over the player.
        if(viewer && (e.kind==ModelPuff::pollen || e.kind==ModelPuff::amber || e.kind==ModelPuff::crimson ||
                      e.kind==ModelPuff::mist || e.kind==ModelPuff::fleck)) {
            const float x=p[0]-viewer[0],y=p[1]-viewer[1]-1.5f,z=p[2]-viewer[2];
            const float clearance=e.kind==ModelPuff::fleck ? 2.8f : 5.f+e.size*grow;
            if(x*x+y*y+z*z<clearance*clearance)continue;
        }
        // The very same fleck texture is used in a damaging cloud.
        // Never infer eligibility from the material alone.
        if(e.ornament && (e.kind==ModelPuff::mist || e.kind==ModelPuff::fleck) &&
           // The distance LOD already collapses each glint to one card.
           // Rank both members of a reflection together, so the primary
           // survives and the companion can actually be omitted.
           scales.Omit(static_cast<unsigned>(i)+(e.secondary && e.kind==ModelPuff::mist ? unsigned(n) : 0u))) {
            decor::Skip(pool,rng);
            continue;
        }
        made+=pool.Spawn(layer,p,v,rng,scale)>=0;
    }
    return made;
}

}  // namespace crew::gpufx
