#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::closecombat {
struct V { float x,y,z; };
inline V Read(const float* p){return {p[0],p[1],p[2]};}
inline void Store(V a,float* p){p[0]=a.x;p[1]=a.y;p[2]=a.z;}
inline V operator+(V a,V b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline V operator-(V a,V b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline V operator*(V a,float t){return {a.x*t,a.y*t,a.z*t};}
inline float Dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}
inline float Length(V a){return std::sqrt(Dot(a,a));}
inline V Forward(float yaw){return {std::sin(yaw),0,std::cos(yaw)};}
inline V Left(float yaw){return {std::cos(yaw),0,-std::sin(yaw)};}
inline float Wrap(float angle){return std::atan2(std::sin(angle),std::cos(angle));}
inline float Bound(float x,float low,float high){return std::fmin(high,std::fmax(low,x));}
inline float Ease(float x){x=Bound(x,0,1);return x*x*(3-2*x);}
inline float Score(V d,float yaw,float reach,float height,float cone) {
    const float ahead=Dot(d,Forward(yaw)),side=Dot(d,Left(yaw));
    if(!(ahead>0.01f && std::fabs(side)<ahead*cone && std::fabs(d.y)<height && Dot(d,d)<=reach*reach))return -1;
    return Dot(d,d)+side*side*4;
}
// Timings for a right body blow, a left cross and a downward hammer blow.
struct Cut {float wind,live,recover,stop,mult;};
constexpr Cut cuts[]={{0.25f,0.19f,0.22f,0.062f,1},{0.18f,0.21f,0.24f,0.085f,1.25f},{0.33f,0.26f,0.40f,0.145f,1.8f}};
struct Sequence {
    int stage=-1;
    float elapsed=0,stop=0;
    bool queued=false,landed=false;
    bool Advance(bool press,float dt) {
        if(stage<0 && !press)return false;
        if(stage>=0) {
            if(press && stage<2)queued=true;
            const float hold=std::fmin(stop,dt);stop-=hold;elapsed+=dt-hold;
            const Cut& c=cuts[stage];
            if(elapsed<c.wind+c.live+c.recover)return false;
            if(!queued){*this=Sequence{};return false;}
        }
        ++stage;elapsed=stop=0;queued=landed=false;return true;
    }
    bool Impact() {
        if(stage<0 || landed)return false;
        landed=true;stop=cuts[stage].stop;return true;
    }
};
struct ArmDrive {float shoulder,elbow,inward,turn,lean;};
inline ArmDrive Punch(int stage,float t,float pitch) {
    const Cut& c=cuts[stage];
    const float draw=Ease(t/c.wind);
    const float swing=Ease((t-c.wind)/c.live);
    const float recover=1-Ease((t-c.wind-c.live)/c.recover);
    const float pull=draw*(1-swing)*recover,reach=swing*recover;
    const bool slam=stage==2;
    const float down=Bound(-pitch,0.05f,0.85f);
    // The elbow counter-rotates as the upper arm drives forward. Neither
    // joint translates or scales, and the forearm remains a rigid link.
    const float shoulder=(slam ? -1.04f : 0.83f)*pull-(slam ? 0.14f : 0.86f)*reach;
    const float elbow=(slam ? -0.58f : -1.34f)*pull+(down+(slam ? 0.64f : 0.51f))*reach;
    const float turn=(stage==1 ? -1.f : 1.f)*(slam ? 0.5f : 1.f)*(-0.46f*pull+0.53f*reach);
    return {shoulder,elbow,-0.46f*pull+0.41f*reach,turn,(slam ? -0.17f : 0.05f)*pull+(slam ? 0.54f : 0.27f)*reach};
}
inline bool ContactWindow(int stage,float t) {
    const auto& c=cuts[stage];
    return t>=c.wind+0.18f*c.live && t<=c.wind+c.live+0.035f;
}
inline float Approach(float gap,float stop,float seconds,float speed) {
    return Bound((gap-stop)/std::fmax(0.02f,seconds),0,speed);
}
}
