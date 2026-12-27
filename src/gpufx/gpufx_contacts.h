// Surface-aware bursts. The queue is a snapshot of hit records, never game pointers.
// All contact layers reuse the jet wash material palette and the existing GPU budget.
#pragma once
#include "gpufx_layers.h"
#include "gpufx_jetwash.h"

namespace crew::gpufx::contact {

constexpr int kAir=-1;
constexpr int kMaxStrikes=32;
struct Strike {
    float pos[3]{},normal[3]{},incoming[3]{};
    bool armour=false,heavy=false,ricochet=false;
};

inline float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline bool Unit(float* out,const float* v) noexcept {
    const float n=Dot(v,v);
    if(!(n>1e-8f) || !std::isfinite(n))return false;
    const float s=1.0f/std::sqrt(n);
    for(int k=0;k<3;++k)out[k]=s*v[k];
    return true;
}
inline bool Capture(Strike& hit,const float* pos,const float* normal,const float* velocity,bool armour,bool heavy) noexcept {
    if(!pos || !normal || !velocity || !Unit(hit.normal,normal) || !Unit(hit.incoming,velocity))return false;
    const float sign=Dot(hit.normal,hit.incoming)>0.0f ? -1.0f : 1.0f;
    for(int k=0;k<3;++k) {
        if(!(std::fabs(pos[k])<=1000000.0f))return false;
        hit.pos[k]=pos[k];
        hit.normal[k]*=sign;
    }
    hit.armour=armour;
    hit.heavy=heavy;
    return true;
}

struct Queue {
    Strike hits[kMaxStrikes]{};
    int count=0;
    bool Add(const Strike& s) noexcept {
        for(int i=0;i<count;++i) {
            const auto& h=hits[i];
            const float x=h.pos[0]-s.pos[0],y=h.pos[1]-s.pos[1],z=h.pos[2]-s.pos[2];
            if(x*x+y*y+z*z<0.16f && h.armour==s.armour && Dot(h.normal,s.normal)>0.8f) {
                if(!h.ricochet && (s.ricochet || (s.heavy && !h.heavy)))hits[i]=s;
                return true;
            }
        }
        if(count==kMaxStrikes)return false;
        hits[count++]=s;
        return true;
    }
};

// Ground below a bridge may be submerged. A water plane counts only when in reach
// of the event and above every surface hit within the same contact band.
inline bool Wet(float y,float band,bool ground,float floorY,bool water,float seaY) noexcept {
    return water && std::fabs(y-seaY)<=band && (!ground || seaY>floorY);
}

inline bool Hard(int material) noexcept {
    return material==kSurfConcrete || material==kSurfPaved || material==kSurfRock || material==kSurfMetal;
}

// The stock fireball is already present. Exchange the generic earth column and ground
// cloud for a palette-matched ring, keeping the black core at the actual blast height.
inline BlastCounts Smoke(const BlastCounts& full,int material) noexcept {
    BlastCounts c=full;
    c.bigDust=0;
    if(material!=kSurfDirt && material!=kSurfGrass)c.dirt=0;
    if(material==kAir || material==kSurfWater || material==kSurfSnow) {
        c.residual=c.debris=0;
        c.black=(c.black+2)/3;
    } else if(material!=kSurfDirt) {
        c.residual=0;
        c.debris/=2;
    }
    return c;
}

template<class P>
int Blast(P& pool,const LayerDescs& layers,const JetWashDescs& wash,Rng& rng,
          const BlastEvent& e,float lod,int material,float surfaceY) noexcept {
    if(!(lod>0.0f) || !(e.radius>0.2f) || !std::isfinite(e.radius))return 0;
    const BlastCounts full=CountBlast(e,lod),smoke=Smoke(full,material);
    int made=SpawnBlast(pool,layers,rng,e,lod,&smoke);
    if(material<0 || material>=kSurfaces || !std::isfinite(surfaceY))return made;

    const bool wet=material==kSurfWater;
    const float s=BlastScale((std::min)(40.0f,e.radius));
    const float grow=LodGrow(lod);
    const float speed=std::sqrt(s/6.0f);
    const int count=full.bigDust+(full.dirt+1)/2;
    for(int i=0;i<count;++i) {
        const float t=6.2831853f*(static_cast<float>(i)+rng.Unit())/static_cast<float>(count);
        const float x=std::cos(t),z=std::sin(t),off=s*rng.Range(0.12f,0.32f);
        const float pos[3]{e.pos[0]+x*off,surfaceY+0.12f*s,e.pos[2]+z*off};
        const float out=rng.Range(8.0f,15.0f)*speed;
        const float lift=wet ? rng.Range(7.0f,14.0f) : rng.Range(0.6f,2.4f);
        const float v[3]{x*out,lift*speed,z*out};
        const float scale=(wet ? 0.82f : 0.38f)*s*grow;
        made+=pool.Spawn(wet ? wash.spray : wash.dust[material],pos,v,rng,scale)>=0;
        if(wet && i%3==0) {
            const float mist[3]{v[0]*0.18f,rng.Range(4.0f,10.0f)*speed,v[2]*0.18f};
            made+=pool.Spawn(wash.steam,pos,mist,rng,0.42f*s*grow)>=0;
        } else if(Hard(material) && i%2==0) {
            const float chips[3]{v[0]*1.4f,rng.Range(3.0f,12.0f)*speed,v[2]*1.4f};
            made+=pool.Spawn(wash.spark,pos,chips,rng,1.8f*grow)>=0;
        }
    }
    return made;
}

// Plain hits: the face's normal orients a fan, with hard-surface sparks biased
// down the incoming tangent. No damage, no physics body, no simulated ricochet.
template<class P>
int Emit(P& pool,const LayerDescs& layers,const JetWashDescs& wash,Rng& rng,
         const Strike& hit,float lod,int material) noexcept {
    if(material<0 || material>=kSurfaces || !(lod>0.0f))return 0;
    const bool wet=material==kSurfWater,hard=Hard(material);
    const float size=hit.heavy ? 1.8f : 1.0f;
    const float facing=Dot(hit.incoming,hit.normal);
    float a[3],b[3],pos[3];
    layers_detail::Across(hit.normal,a,b);
    for(int k=0;k<3;++k)pos[k]=hit.pos[k]+0.055f*hit.normal[k];
    const int count=1+static_cast<int>((hit.ricochet ? 9.0f : hard ? 5.0f : 3.0f)*size*std::clamp(lod,0.0f,1.0f));
    int made=0;
    for(int i=0;i<count;++i) {
        const float t=6.2831853f*(static_cast<float>(i)+rng.Unit())/static_cast<float>(count);
        const float lift=rng.Range(1.4f,wet ? 7.0f : 4.8f);
        const float spread=rng.Range(0.8f,hard ? 5.0f : 2.0f);
        // Retain a short contact fan and throw the other sparks down the outgoing path.
        const float streak=hit.ricochet && i%3!=2 ? rng.Range(16.f,38.f) : 0.f;
        float v[3];
        for(int k=0;k<3;++k) {
            const float tangent=hit.incoming[k]-facing*hit.normal[k];
            v[k]=lift*hit.normal[k]+spread*(std::cos(t)*a[k]+std::sin(t)*b[k])+
                 (streak>0 ? streak*(tangent-facing*hit.normal[k]) : (hard ? 8.0f : 1.5f)*tangent);
        }
        const int desc=wet ? wash.spray : hard ? wash.spark : i ? layers.debris : wash.dust[material];
        const float scale=wet ? 0.38f : hard ? 0.78f : i ? 0.34f : 0.46f;
        made+=pool.Spawn(desc,pos,v,rng,size*scale)>=0;
    }
    return made;
}
} // namespace crew::gpufx::contact
