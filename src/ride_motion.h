#pragma once
#include "fp_view.h"
#include <cmath>
#include <cstdint>
#include <cstring>

// Adapted from the supplied WGplF005 crawler suspension and Nix look
// response. All inputs are snapshots; no vehicle or weapon state is written.
namespace crew::ride_motion {
inline float Remaining(float seconds,float settle) noexcept {
    if(!std::isfinite(seconds) || seconds<0 || !(settle>0))return 0;
    return std::exp(-4.60517019f*seconds/settle); // 1% remaining at settle
}
inline float Travel(const char* name) noexcept {
    if(!name)return 0;
    if(!std::strcmp(name,"502_GroundRobo"))return .18f;
    if(!std::strcmp(name,"612_nix") || !std::strcmp(name,"504_begaruta") ||
       !std::strcmp(name,"Begaruta") || !std::strcmp(name,"BigBegaruta"))return .10f;
    if(!std::strcmp(name,"403_Tank") || !std::strcmp(name,"404_Tank") || !std::strcmp(name,"505_Tank") ||
       !std::strcmp(name,"601_Tank") || !std::strcmp(name,"603_Flak") || !std::strcmp(name,"Car"))return .055f;
    return 0;
}
struct Suspension {
    float last[3]{},lastUp[3]{},filteredUp[3]{},correction[3]{};
    float heave=0;
    std::uint64_t at=0;
    bool ready=false;
    void Step(const float* root,const float* eye,std::uint64_t now,float limit) noexcept {
        using namespace fpview;
        float up[]={root[4],root[5],root[6]};
        const float* pos=root+12;
        if(!(limit>0) || !Unit(up) || !std::isfinite(pos[0]+pos[1]+pos[2]+eye[0]+eye[1]+eye[2])) {
            *this={};return;
        }
        float delta[3],arm[3];
        for(int i=0;i<3;++i){delta[i]=pos[i]-last[i];arm[i]=eye[i]-pos[i];}
        const float rise=Dot3(delta,up);
        const bool reset=!ready || now<at || now-at>250 || Dot3(delta,delta)>4 || std::fabs(rise)>.65f ||
            Dot3(up,lastUp)<.94f || Dot3(up,filteredUp)<.94f;
        if(reset) {
            *this={};ready=true;
            std::memcpy(filteredUp,up,12);
        } else {
            if(now==at)return;
            const float keep=std::exp(-static_cast<float>(now-at)/80.0f);
            heave=std::fmax(-limit,std::fmin(limit,(heave-rise)*keep));
            for(int i=0;i<3;++i)filteredUp[i]=filteredUp[i]*keep+up[i]*(1-keep);
            if(!Unit(filteredUp)){*this={};return;}
            const float mount=std::fmax(0.0f,std::fmin(3.0f,Dot3(arm,up)));
            for(int i=0;i<3;++i)correction[i]=up[i]*heave+(filteredUp[i]-up[i])*mount;
            const float dist=Length(correction);
            if(dist>limit)for(float& x:correction)x*=limit/dist;
        }
        std::memcpy(last,pos,12);std::memcpy(lastUp,up,12);at=now;
    }
};
}
