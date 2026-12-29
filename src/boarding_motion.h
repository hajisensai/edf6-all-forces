#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew::accessmotion {
enum class Action { step, mount, climb, lift, fly };
struct Profile { float seconds, rise, lean; Action action=Action::step; };
inline Profile Choose(const char* type,std::uint32_t mask) noexcept {
    const auto has=[&](const char* part){return type && std::strstr(type,part);};
    Profile p{0.85f,0.32f,0.24f};
    if(has("Bike"))p={0.65f,0.31f,0.18f,Action::mount};
    else if(has("Fortress"))p={2.f,0.4f,0.08f,Action::lift};
    else if(has("Robo") || has("egaruta") || has("nix"))p={1.2f,0.62f,0.23f,Action::climb};
    else if(has("Tank") || has("Flak") || has("Rocket"))p={1.3f,0.86f,0.34f,Action::climb};
    else if(has("Helicopter"))p={1.f,0.36f,0.22f};
    if(mask==2){p.action=Action::fly;p.rise+=0.38f;p.seconds*=0.82f;p.lean*=0.5f;}
    if(mask==4){p.seconds*=1.12f;p.lean*=0.72f;}
    if(mask==8)p.seconds*=0.91f;
    return p;
}
inline float Smooth(float x) noexcept {
    return x<=0.f ? 0.f : x>=1.f ? 1.f : x*x*(3.f-2.f*x);
}
struct Angles { float thigh,knee,shoulder,elbow,swing; };
inline float Pulse(float t,float begin,float peak,float end) noexcept {
    return Smooth((t-begin)/(peak-begin))*Smooth((end-t)/(end-peak));
}
inline Angles Pose(Action action,bool left,float t) noexcept {
    const float early=Pulse(t,0.f,0.32f,0.74f),late=Pulse(t,0.21f,0.61f,1.f);
    const float step=left ? early : late;
    const float reach=left ? late : early;
    const float both=Pulse(t,0.f,0.42f,1.f);
    switch(action){
    case Action::mount:return {0.46f*step,-0.68f*step,-0.35f*both,-0.18f*both,left ? 0.f : 0.88f*late};
    case Action::lift:return {0.22f*step,-0.38f*both,-0.82f*both,-0.31f*both,0.f};
    case Action::fly:return {0.24f*late,-0.59f*both,-0.19f*reach,-0.32f*late,0.f};
    case Action::climb:return {1.04f*step,-1.19f*step,-0.85f*reach,-0.61f*step,0.f};
    default:return {0.72f*step,-0.9f*step,-0.46f*reach,-0.34f*step,0.f};
    }
}
struct Move {
    Profile profile{};
    float local[3]{};
    bool Start(const float* from,const float* seat,Profile p) noexcept {
        profile=p;
        const float x=from[0]-seat[12],y=from[1]-seat[13],z=from[2]-seat[14];
        const float d=x*x+y*y+z*z;
        if(!std::isfinite(d) || d>2500.f)return false;
        for(int i=0;i<3;++i){
            const float* axis=seat+4*i;
            local[i]=x*axis[0]+y*axis[1]+z*axis[2];
            if(!std::isfinite(local[i]))return false;
        }
        return true;
    }
    // Work on a render copy only. The native seat, collision controller, camera and network
    // position retain their actual transform. Local offsets follow a turning vehicle.
    void Draw(float* out,const float* seat,float phase,bool enclosed=false,bool leaving=false) const noexcept {
        std::memcpy(out,seat,16*sizeof(float));
        if(phase>=1.f)return;
        const bool high=enclosed && (profile.action==Action::climb || profile.action==Action::fly);
        // A straight line enters through the hull. Gain height before crossing the deck,
        // then lower through the hatch. Travel down the same route when dismounting.
        const float begin=high ? 0.29f : 0.f,end=high ? 0.84f : 1.f;
        const float travel=leaving ? Smooth((1.f-phase-begin)/(end-begin)) :
                                    1.f-Smooth((phase-begin)/(end-begin));
        const float lift=Smooth(phase*2.f)*Smooth((1.f-phase)*2.f);
        const float angle=profile.lean*lift;
        const float c=std::cos(angle),s=std::sin(angle);
        for(int j=0;j<3;++j){
            out[12+j]+=travel*(local[0]*seat[j]+local[1]*seat[4+j]+local[2]*seat[8+j]);
            out[4+j]=seat[4+j]*c+seat[8+j]*s;
            out[8+j]=seat[8+j]*c-seat[4+j]*s;
        }
        if(high){
            const float t=leaving ? 1.f-phase : phase;
            const float entryHeight=leaving ? seat[13] : seat[13]+local[1];
            const float hatchHeight=leaving ? seat[13]+local[1] : seat[13];
            const float clearance=entryHeight+1.8f+profile.rise*0.6f;
            const float above=clearance>hatchHeight+0.7f ? clearance : hatchHeight+0.7f;
            out[13]=entryHeight+(above-entryHeight)*Smooth(t/0.47f)+(hatchHeight-above)*Smooth((t-0.7f)/0.3f);
            const float side=local[0]<0.f ? -1.f : 1.f;
            for(int j=0;j<3;++j)out[12+j]+=side*seat[j]*0.88f*lift;
        }else out[13]+=profile.rise*lift;
    }
};

// Only the local soldier button performs a survey. The native team walk owns
// the candidates for its duration. Acquire strong identity outside the walk.
struct Survey {
    void* rider=nullptr;
    unsigned char* vehicle=nullptr;
    unsigned seat=0;
    float distance=0.f;
};
inline Survey survey{};
struct Claim {
    const void* rider=nullptr;
    const void* vehicle=nullptr;
    const void* seat=nullptr;
    std::uint64_t start=0;
    Profile profile{};
    float origin[3]{};
    Move approach{};
    float destination[16]{};
    bool enclosed=false,committing=false,hasGrips=false;
    float grips[6]{};
};
inline Claim claims[4]{};
inline Claim* For(const void* rider) noexcept {
    if(rider)for(auto& c:claims)if(c.rider==rider)return &c;
    return nullptr;
}
inline bool Taken(const void* seat,const void* requester) noexcept {
    for(const auto& c:claims)if(c.rider && c.rider!=requester && c.seat==seat)return true;
    return false;
}
inline bool installed=false;
}
