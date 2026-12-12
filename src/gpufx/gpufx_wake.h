#pragma once
// A short-lived collar of vapour and a moving patch of hot air on a lit round.
// The stock long trail is still its own. No projectile pointers or history survive a tick.
#include "gpufx_glow.h"
#include "gpufx_heat.h"

namespace crew::gpufx::wake {

constexpr int kMost=12;   // at most this many extra heat capsules and twice this many puffs a tick
constexpr float kDistance=240.0f;
struct Sample {
    heat::Prim heat{};
    float d2=0.0f;
    std::uint32_t id=0;
};

// Keep the short vapour close to the exhaust, much thinner and faster to clear than the
// native trail. Normal GPU air coupling spreads it on a crossing (gpufx_gpusim.h).
inline Desc Vapour() noexcept {
    Desc d{};
    d.lifeMin=0.08f;d.lifeMax=0.14f;
    d.sizeMin=0.85f;d.sizeMax=1.1f;
    d.size=Curve{}.Add(0.0f,0.65f).Add(0.45f,1.55f).Add(1.0f,2.25f);
    d.alpha=Curve{}.Add(0.0f,0.0f).Add(0.16f,0.22f).Add(0.55f,0.11f).Add(1.0f,0.0f);
    d.color0[0]=0.83f;d.color0[1]=0.88f;d.color0[2]=0.95f;
    d.color1[0]=0.65f;d.color1[1]=0.72f;d.color1[2]=0.81f;
    d.colorMix=Curve{}.Add(0.0f,0.0f).Add(1.0f,1.0f);
    d.spin=3.0f;d.soft=0.35f;d.drag=0.98f;d.buoyancy=0.0f;
    return d;
}

struct Batch {
    Sample kept[kMost]{};
    int count=0;

    // 'card' is the glow centre at the current draw step, also computed for stock
    // rounds (zero setback and no halo). Width follows the declared flame when present.
    void Offer(std::uint32_t id,const float eye[3],const Instance& card,const float vel[3],const float nose[3]) noexcept {
        float d2=0.0f,v2=0.0f,n2=0.0f;
        for(int j=0;j<3;++j) {
            const float d=card.pos[j]-eye[j];
            d2+=d*d;v2+=vel[j]*vel[j];n2+=nose[j]*nose[j];
        }
        if(!(d2<kDistance*kDistance) || !(v2>40.0f*40.0f) || !std::isfinite(v2) || !(n2>1e-6f) ||
           !std::isfinite(n2) || !std::isfinite(card.size))return;
        int at=count;
        if(count==kMost) {
            if(kept[count-1].d2<=d2)return;
            --at;
        } else ++count;
        while(at>0 && kept[at-1].d2>d2){kept[at]=kept[at-1];--at;}
        Sample& s=kept[at];
        s.d2=d2;s.id=id;
        const float fast=std::clamp((std::sqrt(v2)-40.0f)/200.0f,0.0f,1.0f);
        const float width=card.size>0.0f ? std::clamp(card.size,0.4f,2.5f) : 0.8f;
        const float extent=width*(1.8f+4.5f*fast)/std::sqrt(n2);
        for(int j=0;j<3;++j) {
            s.heat.a[j]=card.pos[j];
            s.heat.b[j]=card.pos[j]-nose[j]*extent;
        }
        s.heat.a[3]=width*(0.30f+0.35f*fast);
        s.heat.b[3]=fast*(1.0f-d2/(kDistance*kDistance));
    }

    // Append to the current frame only. A fast-moving source in the persistent heat
    // table would occupy many slots and leave stationary shimmer even after it went out.
    int Append(heat::Prim* out,int room) const noexcept {
        const int n=std::clamp(room,0,count);
        for(int i=0;i<n;++i)out[i]=kept[i].heat;
        return n;
    }

    template<class P> int Emit(P& pool,int& desc,float dt,std::uint32_t tick) const noexcept {
        if(!count || !(dt>0.0f) || !std::isfinite(dt))return 0;
        // Reserve the last eighth for bursts and persistent world cells.
        const int room=pool.Budget()-pool.Budget()/8-pool.Live();
        if(room<=0)return 0;
        if(desc<0)desc=pool.Register(Vapour());
        if(desc<0)return 0;
        int made=0;
        for(int i=0;i<count && made<room;++i) {
            const Sample& s=kept[i];
            Rng rng(s.id^(tick*0x9E3779B9u));
            const float rate=std::clamp(dt*90.0f*s.heat.b[3],0.0f,2.0f);
            const int n=(std::min)(2,static_cast<int>(rate+rng.Unit()));
            for(int k=0;k<n && made<room;++k) {
                const float t=0.35f+0.65f*(static_cast<float>(k)+rng.Unit())/static_cast<float>(n);
                float at[3],flow[3];
                for(int j=0;j<3;++j) {
                    const float delta=s.heat.b[j]-s.heat.a[j];
                    at[j]=s.heat.a[j]+t*delta;
                    flow[j]=delta*1.8f+rng.Range(-1.0f,1.0f);
                }
                if(pool.Spawn(desc,at,flow,rng,s.heat.a[3])>=0)++made;
            }
        }
        return made;
    }
};
}  // namespace crew::gpufx::wake
