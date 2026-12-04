// The spore's trajectory in metres per 60 Hz game step. Map hits and target
// positions come from the live world, so the same flight can be checked offline.
#pragma once
#include "vecmath.h"

namespace crew::mushroom {
inline constexpr int kSporesPerFan=4;
inline constexpr float kSporeGravity=0.014f,kSporeFuse=2.6f,kSporeBlast=4.8f;

struct SporeFlight {
    float pos[3]{},velocity[3]{};
    int age=0,bounceLife=0;
    bool flying=true;
};

inline SporeFlight LaunchSpore(const float* origin,const float* target,const float* right,bool left,int index) noexcept {
    SporeFlight shot;
    std::memcpy(shot.pos,origin,sizeof(shot.pos));
    // Mirrored four-lane fans. The two outside lanes can miss a stationary
    // target, so running across a salvo and letting it bounce is viable.
    const float lane=(left ? -1.0f : 1.0f)*(index-1.5f);
    const float horizontal=vec::Flat(origin,target);
    const float frames=vec::Clamp(horizontal/1.05f,30.0f,100.0f);
    const float spread=vec::Clamp(horizontal*0.035f,1.25f,3.2f);
    for(int i=0;i<3;++i)
        shot.velocity[i]=(target[i]+right[i]*lane*spread-origin[i])/frames;
    const float flatSpeed=std::hypot(shot.velocity[0],shot.velocity[2]);
    if(flatSpeed>1.65f) {
        shot.velocity[0]*=1.65f/flatSpeed;
        shot.velocity[2]*=1.65f/flatSpeed;
    }
    // Gravity is applied before each position update.
    shot.velocity[1]=vec::Clamp(shot.velocity[1]+0.5f*kSporeGravity*(frames+1),-1.4f,1.8f);
    return shot;
}

// First entry into the target's fuse sphere along this step, including an
// initial overlap. A fraction beyond the step means no entry.
inline float FuseFraction(const float* from,const float* delta,const float* target) noexcept {
    if(!target)return 2.0f;
    const float offset[3]={from[0]-target[0],from[1]-target[1],from[2]-target[2]};
    const float c=vec::Dot(offset,offset)-kSporeFuse*kSporeFuse;
    if(c<=0.0f)return 0.0f;
    const float a=vec::Dot(delta,delta),b=vec::Dot(offset,delta);
    const float disc=b*b-a*c;
    if(a<1e-8f || b>=0.0f || disc<0.0f)return 2.0f;
    return c/(-b+std::sqrt(disc));
}

enum class SporeStep { fly,bounce,proximity,impact,fade };

template<class Ray,class Floor>
SporeStep AdvanceSpore(SporeFlight& shot,const float* target,Ray ray,Floor floor) noexcept {
    ++shot.age;
    shot.velocity[1]-=kSporeGravity;
    float next[3],hit[3]{};
    for(int i=0;i<3;++i)next[i]=shot.pos[i]+shot.velocity[i];
    const float distance=ray(shot.pos,next,hit);
    const float fuse=FuseFraction(shot.pos,shot.velocity,target);
    if(fuse<=1.0f && (distance<0.0f || fuse*vec::Len(shot.velocity)<distance)) {
        for(int i=0;i<3;++i)shot.pos[i]+=fuse*shot.velocity[i];
        shot.flying=false;
        return SporeStep::proximity;
    }
    if(distance>=0.0f) {
        std::memcpy(shot.pos,hit,sizeof(shot.pos));
        if(shot.bounceLife || shot.velocity[1]>=0.0f || !floor(hit)) {
            shot.flying=false;
            return SporeStep::impact;
        }
        // A short hop with little horizontal travel. The offset clears the
        // contacting triangle before the next swept test.
        shot.pos[1]+=0.06f;
        shot.velocity[0]*=0.22f;
        shot.velocity[2]*=0.22f;
        shot.velocity[1]=vec::Clamp(-shot.velocity[1]*0.35f,0.10f,0.22f);
        shot.bounceLife=32;
        return SporeStep::bounce;
    }
    std::memcpy(shot.pos,next,sizeof(shot.pos));
    if((shot.bounceLife && --shot.bounceLife==0) || shot.age>=210) {
        shot.flying=false;
        return SporeStep::fade;
    }
    return SporeStep::fly;
}
}
