#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::heatfield {
// All updates on the simulation thread. A view gets its own value copy.
// Kelvin is not available for native meshes. Power is a normalized visual proxy.
enum class Source : std::uint32_t { local,blast,jet,flame,barrel,ownBarrel };
struct Spot { float p[3],radius,power,life,remaining;Source kind;float drive[4]; };
struct Sources {
    Spot spots[24]{};
    unsigned count=0;
    void Add(const float* p,float radius,float power,float life,const float* direction=nullptr,float thrust=0.f,Source kind=Source::local) noexcept {
        if(!(radius>0 && power>0 && life>0) || !std::isfinite(radius+power+life) ||
           !std::isfinite(p[0]+p[1]+p[2]))return;
        unsigned slot=count;
        float weakest=1e9f;
        for(unsigned i=0;i<count;++i) {
            const auto& s=spots[i];
            const float x=p[0]-s.p[0],y=p[1]-s.p[1],z=p[2]-s.p[2];
            if(x*x+y*y+z*z<0.16f && s.life==life && s.kind==kind) {
                slot=i;power=(std::min)(1.f,power+s.power*0.5f);break;
            }
            if(count==24 && s.power<weakest){weakest=s.power;slot=i;}
        }
        if(slot==count)++count;
        spots[slot]={{p[0],p[1],p[2]},radius,power,life,life,kind,{}};
        if(direction && std::isfinite(thrust+direction[0]+direction[1]+direction[2]))
            for(int j=0;j<3;++j)spots[slot].drive[j]=direction[j]*thrust;
    }
    void Advance(float dt) noexcept {
        if(!(dt>0))return;
        for(unsigned i=0;i<count;) {
            auto& s=spots[i];
            if(s.remaining<=dt){s=spots[--count];continue;}
            s.power*=1.f-dt/s.remaining;s.remaining-=dt;++i;
        }
    }
    void Move(const float* delta) noexcept {
        for(unsigned i=0;i<count;++i)for(int j=0;j<3;++j)spots[i].p[j]+=delta[j];
    }
};
inline Sources current;
// Pure identity keys. A firing event never grants permission to dereference
// the recorded weapon. Match it to a current seat holder before reading pose.
struct Barrel {
    const void* owner=nullptr;
    const void* control=nullptr;
    const void* weapon=nullptr;
    unsigned muzzle=0;
    float power=0;
};
struct Barrels {
    Barrel entries[64]{};
    void Fire(const void* owner,const void* control,const void* weapon,unsigned muzzle,float energy) noexcept {
        if(!owner || !control || !weapon)return;
        Barrel* slot=entries;
        for(auto& b:entries) {
            if(b.owner==owner && b.control==control && b.weapon==weapon && b.muzzle==muzzle) {
                b.power=(std::min)(1.f,b.power+energy);return;
            }
            if(b.power<slot->power)slot=&b;
        }
        *slot={owner,control,weapon,muzzle,energy};
    }
    void Advance(float dt) noexcept {
        const float factor=std::exp(-dt/5.f);
        for(auto& b:entries)if(b.power>0 && (b.power*=factor)<.025f)b={};
    }
};
inline Barrels barrels;

// Game time, not particle simulation time. Pausing doesn't age sources.
// A stalled frame still cools them for its full elapsed game interval.
inline void Cool(float dt) noexcept {
    if(!(dt>0.f) || !std::isfinite(dt))return;
    current.Advance(dt);
    barrels.Advance(dt);
}

template<class Shot>
inline void Radiation(const Shot& e,bool nearby) noexcept {
    if(!e.flame && !e.launch)barrels.Fire(e.hull,e.control,e.gun,e.muzzle,e.rapid ? .14f : .58f);
    if(!nearby)return;
    if(e.flame) {
        for(int step=1;step<=3;++step) {
            float tip[3]{};
            for(int j=0;j<3;++j)tip[j]=e.pos[j]+e.dir[j]*(1.5f*step);
            current.Add(tip,1.5f,.8f,.45f,e.dir,14.f,Source::flame);
        }
    } else {
        current.Add(e.pos,e.rapid ? 1.3f : 2.6f,e.rapid ? .45f : .9f,.8f,e.dir,e.rapid ? 3.f : 10.f,Source::barrel);
    }
}
} // namespace crew::heatfield
