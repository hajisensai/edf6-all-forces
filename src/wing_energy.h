#pragma once
#include "step_fresh.h"
#include "gpufx/gpufx_shapes.h"
#include <array>
#include <mutex>

// EDF4.1 PaleWing emits energy from hair_l/r, not geometry skinned to hair_rear.
// Each emitter has 15 links. Ground and thrust endpoints use the two sets of
// lengths, colour and diameter from pale_hair_physics_setting.
namespace crew::wingenergy {
struct V {float x,y,z;};
inline V operator+(V a,V b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline V operator-(V a,V b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline V operator*(V a,float k){return {a.x*k,a.y*k,a.z*k};}
inline float Square(V a){return a.x*a.x+a.y*a.y+a.z*a.z;}
inline V Unit(V a,V alt){
    const float n=Square(a);
    return n>1.e-10f && std::isfinite(n) ? a*(1.f/std::sqrt(n)) : alt;
}
constexpr int links=15;
struct Chain {
    V p[links+1]{},last[links+1]{};
    void Solve(V root,V axis,float power,bool reset) noexcept {
        const float len=0.018f+0.030f*power;
        const V delta=root-p[0];
        const float drift=Square(delta);
        reset=reset || !std::isfinite(drift) || drift>1.f;
        last[0]=p[0];p[0]=root;
        V previous=axis;
        for(int j=1;j<=links;++j){
            const float t=static_cast<float>(j)/links;
            const V desired=Unit(axis*(1.f-t*0.75f)+V{0,-1.5f*t,0},axis);
            // Carry part of the emitter displacement, leaving inertia at the tips.
            const V along=p[j-1]+desired*len;
            const V free=p[j]+(p[j]-last[j])*0.69f+delta*(0.68f-0.33f*t);
            const V predicted=reset ? along : free+(along-free)*(0.28f-0.13f*t);
            const V bend=Unit(predicted-p[j-1],desired);
            previous=Unit(bend*0.50f+previous*0.24f+desired*0.26f,desired);
            const V next=p[j-1]+previous*len;
            last[j]=reset ? next : p[j];
            p[j]=next;
        }
    }
};
struct Pair {
    const void* owner=nullptr;
    const void* palette=nullptr;
    stepfresh::Step tick=0;
    float power=0;
    Chain chain[2]{};
    float pulse=0.f;
    V jets[2]{},exhaust{};
};
inline std::mutex guard;
inline std::array<Pair,32> sources{};
inline void Clear() noexcept {std::lock_guard<std::mutex> lock(guard);sources={};}
inline void Update(const void* owner,const void* palette,const float* left,const float* right,bool thrust,
                   const float* booster,float pulse) noexcept {
    const auto now=stepfresh::Now();
    if(!now)return;
    std::lock_guard<std::mutex> lock(guard);
    Pair* slot=nullptr;
    for(auto& p:sources){
        if(p.owner==owner){slot=&p;break;}
        if(!slot && !stepfresh::Fresh(p.tick,now,2))slot=&p;
    }
    if(!slot)return;
    auto& s=*slot;
    const bool reset=s.owner!=owner || s.palette!=palette || !stepfresh::Fresh(s.tick,now,2);
    if(!reset && s.tick==now)return;
    s.owner=owner;s.palette=palette;s.tick=now;
    s.pulse=booster ? pulse : 0.f;
    if(booster){
        // Original booster_l/r are on booster_center at +/- .05, -.15, -.05
        // rotated 90 degrees around local X. Both plumes point down its -Y.
        const V up{booster[4],booster[5],booster[6]},side{booster[0],booster[1],booster[2]};
        const V back{booster[8],booster[9],booster[10]},o{booster[12],booster[13],booster[14]};
        s.exhaust=up*(-0.8f*s.pulse);
        s.jets[0]=o+side*0.05f-up*0.15f-back*0.05f;
        s.jets[1]=s.jets[0]-side*0.10f;
    }
    const float target=thrust ? 1.f : 0.f;
    s.power=reset ? target : s.power+(target-s.power)*(thrust ? 0.30f : 0.16f);
    for(int i=0;i<2;++i){
        const float* m=i ? right : left;
        V root{m[12],m[13],m[14]};
        if(!std::isfinite(Square(root))){s.tick=0;return;}
        const V axis=Unit(V{-m[8],-m[9],-m[10]},V{0,0,-1});
        s.chain[i].Solve(root,axis,s.power,reset);
    }
}
inline void Append(std::vector<gpufx::ShapePrim>& out) {
    const auto now=stepfresh::Now();
    std::lock_guard<std::mutex> lock(guard);
    for(const auto& s:sources){
        if(!s.owner || !stepfresh::Fresh(s.tick,now,2))continue;
        const float power=s.power;
        const float color[]={1.f,0.70f,1.25f},core[]={1.f,0.88f,1.10f};
        if(s.pulse>0.02f){
            constexpr float blue[]={0.22f,0.81f,1.f},white[]={0.8f,1.f,1.f};
            for(const auto& root:s.jets){
                const V end=root+s.exhaust;
                const float a[]={root.x,root.y,root.z},b[]={end.x,end.y,end.z};
                gpufx::shapes::EmitCapsule(a,b,0.095f,0.38f,blue,white,2.4f*s.pulse,0.75f,0.02f,1.f,out);
            }
        }
        for(const auto& line:s.chain)for(int i=0;i<links;++i){
            const float t=(i+0.5f)/links;
            const float a[]={line.p[i].x,line.p[i].y,line.p[i].z};
            const float b[]={line.p[i+1].x,line.p[i+1].y,line.p[i+1].z};
            const float radius=0.5f*((0.07f+0.03f*power)*(1.f-t)+0.02f*t);
            const float opacity=(0.25f+0.75f*power)*(0.4f-0.15f*power)*(1.f-t*t);
            gpufx::shapes::EmitCapsule(a,b,radius,0.32f,color,core,opacity,0.f,0.012f,1.f,out);
        }
    }
}
}
