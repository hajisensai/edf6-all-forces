#pragma once
#include "fuze.h"
#include "hit_predict.h"
#include "wire.h"

namespace crew::fortaa {
constexpr std::uint32_t kMagic=0x41414641u, kVersion=1;
constexpr unsigned kSlots=40;
constexpr unsigned kSendSteps=6,kFreshSteps=12,kActiveSteps=300;
constexpr bool Due(std::uint64_t now,std::uint64_t last) noexcept {
    return !last || (now>=last && now-last>=kSendSteps);
}
struct Plane { float pos[3]{}, delta[3]{}; }; // EDF coordinates per simulation step
struct Sky { Plane planes[kSlots]{}; unsigned count=0; };

inline std::size_t Encode(const Sky& sky,void* data,std::size_t size) noexcept {
    if(sky.count>kSlots)return 0;
    wire::Writer w(data,size);
    w.U32(kMagic).U32(kVersion).U32(sky.count);
    for(unsigned i=0;i<sky.count;++i)w.V3(sky.planes[i].pos).V3(sky.planes[i].delta);
    return w.Ok() ? w.Used() : 0;
}
inline bool Decode(Sky& sky,const void* data,std::size_t size) noexcept {
    wire::Reader r(data,size);
    if(r.U32()!=kMagic || r.U32()!=kVersion)return false;
    Sky next{};
    next.count=r.U32();
    if(next.count>kSlots || size!=12+24*next.count)return false;
    for(unsigned i=0;i<next.count;++i) {
        r.V3(next.planes[i].pos);
        r.V3(next.planes[i].delta,16.f);
    }
    if(!r.Ok())return false;
    sky=next;
    return true;
}
inline float LengthSq(const float* v) noexcept {return v[0]*v[0]+v[1]*v[1]+v[2]*v[2];}

// The native battery is already pointing at a lock point. Correct a new
// shot only inside that narrow cone. Never steer a shot already in flight.
inline bool Lead(const Sky& sky,const float* origin,float* motion,int life) noexcept {
    const float speed=std::sqrt(LengthSq(motion));
    if(!(speed>0.f))return false;
    float best=.995f;
    const Plane* selected=nullptr;
    for(unsigned i=0;i<sky.count;++i) {
        const Plane& p=sky.planes[i];
        const float d[]={p.pos[0]-origin[0],p.pos[1]-origin[1],p.pos[2]-origin[2]};
        const float distance=std::sqrt(LengthSq(d));
        if(!(distance>1.f))continue;
        const float score=(d[0]*motion[0]+d[1]*motion[1]+d[2]*motion[2])/(distance*speed);
        if(score>best){best=score;selected=&p;}
    }
    if(!selected)return false;
    float aim[3]{};
    float t=hitpredict::Intercept(origin,selected->pos,selected->delta,speed,0.f,aim);
    float d[3]{};
    for(int pass=0;pass<4;++pass) {
        for(int k=0;k<3;++k)d[k]=selected->pos[k]-origin[k]+selected->delta[k]*t;
        t=std::sqrt(LengthSq(d))/speed;
    }
    if(!(t>0.f && t<=life))return false;
    for(int k=0;k<3;++k)motion[k]=d[k]/t;
    return true;
}

inline bool Airburst(const Sky& sky,const float* pos,float radius) noexcept {
    for(unsigned i=0;i<sky.count;++i) {
        const float* at=sky.planes[i].pos;
        const float box[]={at[0],at[1],at[2],at[0],at[1],at[2]};
        if(!fuze::Reaches(pos,radius,box))continue;
        const float offset[]={pos[0]-at[0],pos[1]-at[1],pos[2]-at[2]};
        if(LengthSq(offset)<=radius*radius)return true;
    }
    return false;
}
} // namespace crew::fortaa
