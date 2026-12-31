#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace crew::simlod {
struct StepArg { float dt; std::int32_t remaining,count; std::uint32_t step; };
static_assert(sizeof(StepArg)==16 && offsetof(StepArg,remaining)==4 &&
              offsetof(StepArg,count)==8 && offsetof(StepArg,step)==12);

enum class Kind : std::uint8_t { none,soldier,humanoid,ground,air };
struct Rule { float inner,outer,axis; unsigned most; };
constexpr Rule RuleOf(Kind k) noexcept {
    switch(k) {
    case Kind::soldier:
    case Kind::air: return {250,400,.992f,3};
    case Kind::humanoid: return {320,520,.98f,3};
    case Kind::ground: return {250,250,.992f,2};
    default: return {0,0,0,1};
    }
}
constexpr float kHysteresis=1.08f,kMostMove=.30f;
constexpr unsigned kLongest=3,kViewSteps=3,kCentreHold=30,kActionHold=12,kPlayerHold=300;
inline bool Finite3(const float* p) noexcept {
    return p && std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}
constexpr float Square(float v) noexcept {return v*v;}
constexpr float Distance2(const float* p,const float* q) noexcept {
    return Square(p[0]-q[0])+Square(p[1]-q[1])+Square(p[2]-q[2]);
}
struct View {
    float eye[3]{},axis[3]{},playerPosition[3]{};
    bool hasPlayer=false,hasEye=false;
    float Nearest2(const float* pos,float eyeDistance) const noexcept {
        if(!hasPlayer)return eyeDistance;
        const float d=Distance2(pos,playerPosition);
        return d<eyeDistance?d:eyeDistance;
    }
    float scale=1.f;
    std::uint32_t step=0;
    bool valid=false;
    bool Set(const float* camera,float fov,std::uint32_t now) noexcept {
        valid=false;
        hasEye=camera && Finite3(camera+12);
        if(!hasEye)return false;
        step=now;
        for(unsigned i=0;i<3;++i)eye[i]=camera[12+i];
        if(!(fov>=.64f && fov<3.f) || !Finite3(camera+8))return false;
        const float length=Square(camera[8])+Square(camera[9])+Square(camera[10]);
        if(!(length>.99f && length<1.01f))return false;
        for(unsigned i=0;i<3;++i)axis[i]=camera[8+i];
        scale=.5463f/std::tan(fov*.5f);
        if(scale<1.f)scale=1.f;
        valid=true;
        return true;
    }
    bool Fresh(std::uint32_t now) const noexcept {return valid && now-step<=kViewSteps;}
};
struct Range { unsigned period; bool centre; };
inline Range RangeOf(Kind kind,const float* position,const View& view,bool reduced) noexcept {
    if(kind==Kind::none || !Finite3(position))return {1,false};
    const auto r=RuleOf(kind);
    const float cameraDistance=Distance2(position,view.eye);
    const float d=view.Nearest2(position,cameraDistance),h=reduced?1.f:kHysteresis;
    float a=0;
    for(unsigned i=0;i<3;++i)a+=view.axis[i]*(position[i]-view.eye[i]);
    if(a*a>r.axis*cameraDistance)return {1,true};
    if(d<Square(r.inner*view.scale*h))return {1,false};
    return {r.most==2 || d<Square(r.outer*view.scale*h)?2u:3u,false};
}

struct Hold {
    std::uint32_t until=0;
    void Start(std::uint32_t now) noexcept {until=now;}
    void Extend(std::uint32_t now,unsigned steps) noexcept {
        const auto t=now+steps;
        if(static_cast<std::int32_t>(t-until)>0)until=t;
    }
    bool Active(std::uint32_t now) const noexcept {return static_cast<std::int32_t>(until-now)>0;}
};

enum class Act : std::uint8_t { stock,full,skip,promote };
struct Choice { Act act; unsigned span; };
struct Cadence {
    std::uint32_t last=0;
    std::uint8_t span=1;
    bool reduced=false;
    void Start(std::uint32_t now) noexcept {last=now;span=1;reduced=false;}
    Choice Next(const StepArg& arg,unsigned period,unsigned phase) noexcept {
        if(arg.count<1 || arg.remaining<0 || arg.remaining>=arg.count)return {Act::stock,1};
        const auto age=arg.step-last;
        if(arg.remaining>0){
            // A catch-up frame can put its final tick beyond our deadline.
            if(span>1 && age>=span){
                last=arg.step;span=static_cast<std::uint8_t>(arg.remaining);
                return {Act::promote,span};
            }
            return {Act::stock,1};
        }
        if(arg.count>1){last=arg.step;span=1;return {Act::stock,1};}
        if(period<=1){Start(arg.step);return {Act::stock,1};}
        if(period>kLongest)period=kLongest;
        if(!reduced){
            reduced=true;
            span=static_cast<std::uint8_t>(1+phase%period);
        }else{
            if(span>period)span=static_cast<std::uint8_t>(period);
            if(age<span)return {Act::skip,1};
            span=static_cast<std::uint8_t>(period);
        }
        last=arg.step;
        return {Act::full,span};
    }
};
inline StepArg ArgFor(const StepArg& arg,Act act) noexcept {
    StepArg copy=arg;
    if(act==Act::skip)copy.remaining=1;
    if(act==Act::promote)copy.remaining=0;
    return copy;
}
} // namespace crew::simlod
