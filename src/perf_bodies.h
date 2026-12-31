#pragma once
#include "perf_bodies_logic.h"
#include "streamworld_shift_logic.h"
#include "edf/layout.h"

namespace crew::perfbodies {
using edf::At;
// BodyToObject property zero, read in the current observation only.
inline const unsigned char* CollisionOwner(const unsigned char* world,unsigned index) noexcept {
    const auto* slots=At<const unsigned char*>(world,0xD8);
    const auto mask=At<unsigned>(world,0xE4);
    if(!slots || !mask || mask>0xFFFFu || (mask&(mask+1)))return nullptr;
    for(unsigned i=0;i<=mask;++i) {
        const auto* slot=slots+i*16;
        const auto key=At<unsigned short>(slot,0);
        if(key==0xFFFFu)return nullptr;
        if(key)continue;
        const auto* prop=At<const unsigned char*>(slot,8);
        if(!prop || index>=At<unsigned>(prop,0x18))return nullptr;
        const auto* bits=At<const unsigned*>(prop,8);
        const auto* owners=At<const void* const*>(prop,0x20);
        if(!bits || !owners || !(bits[index>>5]&(1u<<(index&31))) || !owners[index])return nullptr;
        return static_cast<const unsigned char*>(owners[index]);
    }
    return nullptr;
}

struct Counts {
    unsigned bodies,active,still;
};
struct Owner {
    const unsigned char* object;
    Counts counts;
    unsigned quality;
};

struct Owners {
    unsigned slots[4096],used;
    Owner rows[kOther+1];

    unsigned Find(const unsigned char* object) noexcept {
        if(!object)return 0;
        unsigned slot=static_cast<unsigned>((reinterpret_cast<std::uintptr_t>(object)>>4)*2654435761u)>>20;
        while(slots[slot]) {
            if(rows[slots[slot]].object==object)return slots[slot];
            slot=(slot+1)&4095u;
        }
        if(used==kOwners)return kOther;
        rows[++used].object=object;
        return slots[slot]=used;
    }
    void Clear() noexcept {
        std::fill_n(slots,4096,0u);
        std::fill_n(rows,used+1,Owner{});
        rows[kOther]={};
        used=0;
    }
};

inline float Length2(const float* v) noexcept { return v[0]*v[0]+v[1]*v[1]+v[2]*v[2]; }
inline Reach Distance(const unsigned char* b,const float* playerPos) noexcept {
    if(!playerPos)return Reach::beyond;
    float delta[3];
    std::memcpy(delta,b+0x30,sizeof delta);
    for(unsigned i=0;i<3;++i)delta[i]-=playerPos[i];
    const float d=Length2(delta);
    return d<=100.f*100 ? Reach::near100 : d<=300.f*300 ? Reach::near300 :
           d<=800.f*800 ? Reach::near800 : Reach::beyond;
}

// The caller checks the read interface and owns the scratch storage for one observation.
inline Tally ReadWorld(const unsigned char* world,const float* playerPos,Owners& owners,Body* boxes) noexcept {
    Tally tally{};
    const auto* bodies=At<const unsigned char*>(world,0x38);
    const auto count=At<unsigned>(world,0x40);
    const auto* motions=At<const unsigned char*>(world,0x178);
    const auto capacity=At<unsigned>(world,0x180);
    if(!bodies || count>0x1000000u)return tally;
    for(unsigned i=0;i<count;++i) {
        const auto* b=bodies+i*0xB0;
        if((At<unsigned>(b,0x50)&0xFFFFFFu)!=i)continue;
        if(!b[0x88]){++tally.total;continue;}
        Body body{};
        body.index=i;
        const auto flags=At<unsigned>(b,0x54);
        body.kind=(flags&1) ? Kind::fixed : (flags&4) ? Kind::keyframed : Kind::moving;
        body.active=(flags&8)!=0;
        body.still=true;
        if(body.kind!=Kind::fixed) {
            const auto m=At<unsigned>(b,0x80);
            if(!motions || m>=capacity || m>=0x100000u)continue;
            const auto* motion=motions+m*0x80;
            float linear[3],angular[3];
            std::memcpy(linear,motion+0x60,sizeof linear);
            std::memcpy(angular,motion+0x70,sizeof angular);
            body.still=Length2(linear)<kStillLinear*kStillLinear && Length2(angular)<kStillAngular*kStillAngular;
        }
        body.reach=Distance(b,playerPos);
        body.quality=b[0x89];
        body.owner=owners.Find(CollisionOwner(world,i));
        auto& row=owners.rows[body.owner];
        if(!row.counts.bodies || (body.active && !row.counts.active))row.quality=body.quality;
        ++row.counts.bodies;
        if(body.active) {
            ++row.counts.active;
            if(body.still)++row.counts.still;
        }
        if(boxes && tally.broadphase<kBurstBodies) {
            float raw[6];
            std::memcpy(raw,b+0x60,sizeof raw);
            swshift::AabbOf(raw,body.lo,body.hi);
            body.boxed=!swshift::Empty(body.lo,body.hi);
            for(float f:raw)if(!std::isfinite(f))body.boxed=false;
            boxes[tally.broadphase]=body;
        }
        tally.Add(body);
    }
    return tally;
}

void AfterStep(double ms,double buildMs,double finishMs,long long begin) noexcept;
void Report() noexcept;
}  // namespace crew::perfbodies
