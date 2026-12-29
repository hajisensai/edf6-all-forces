#pragma once
#include <algorithm>
#include <cmath>
namespace crew::worm {
struct V {
    float x=0,y=0,z=0;
    V operator+(V b) const {return {x+b.x,y+b.y,z+b.z};}
    V operator-(V b) const {return {x-b.x,y-b.y,z-b.z};}
    V operator*(float k) const {return {x*k,y*k,z*k};}
    float dot(V b) const {return x*b.x+y*b.y+z*b.z;}
    float len()const{return std::sqrt(dot(*this));}
    V unit()const{float l=len();return l>.00001f?*this*(1/l):V{1,0,0};}
    V cross(V b)const{return {y*b.z-z*b.y,z*b.x-x*b.z,x*b.y-y*b.x};}
};
constexpr int segments=22;

// Percent of the max HP captured on entry. One crossing = one damage event.
constexpr int crushPercent[]={40,18,12,7,3};
constexpr float crushAt[]={0,60,120,180,240};
constexpr int crushCount=sizeof(crushPercent)/sizeof(int);
static_assert(sizeof(crushAt)/sizeof(float)==crushCount);
inline bool fits(float x,float y,float z){
    return x>0 && y>0 && z>0 && (std::max)({x,y,z})<=42 && y<=18 && (std::min)(x,z)<=20;
}
inline float cutDepth(float mouthY,float ground){
    return (std::clamp)(ground+11.f-mouthY,0.f,16.f);
}
constexpr float sizeAt(int i){return (std::min)(1.f,.72f+.28f*(segments-1-i)/9);}
// GLB origins are joint centres. Advance by each tapered plate's real pitch.
constexpr float joint(int i){
    float d=1;
    for(int n=0;n<i;++n)d+=13*sizeAt(n);
    return d;
}
constexpr float segmentCentre(int i){return joint(i)+6.5f*sizeAt(i);}
constexpr float tailJoint=joint(segments);
constexpr float pathLength=28+tailJoint;
static_assert(pathLength>crushAt[crushCount-1] && tailJoint+24<510);
inline float hit(V a,V b,V p,float r){
    const V d=b-a,q=a-p;
    float len=d.dot(d),along=-q.dot(d),c=q.dot(q)-r*r;
    if(c<=0)return 0;
    if(along<=0 || len<.000001f || along*along<len*c)return 2;
    return (along-std::sqrt(along*along-len*c))/len;
}
// A distance history, not a frame history. No stretching on a slow frame.
struct Spine {
    V head{},trail[512]{}; unsigned index=0;
    void shift(V delta) noexcept {
        head=head+delta;
        for(auto& point:trail)point=point+delta;
    }
    void start(V p,V dir){
        head=p; index=0;
        for(unsigned i=0;i<512;i++)trail[i]=p-dir*float(i);
    }
    void step(V p){
        head=p;
        while((p-trail[index]).len()>=1){
            V last=trail[index];index=(index+511)%512;
            trail[index]=last+(p-last).unit();
        }
    }
    V at(float d)const{
        if(d<=0)return head;
        float gap=(head-trail[index]).len();
        if(d<gap)return head+(trail[index]-head)*(d/gap);
        d-=gap;unsigned j=unsigned(d);
        V p=trail[(index+j)%512];
        return p+(trail[(index+j+1)%512]-p)*(d-float(j));
    }
};
struct Health {
    float life=100000,plate[segments]{},core[segments]{};
    int broken=0,drives=0;
    float stagger=0,combo=0;
    void damage(int i,float amount){
        if(plate[i]<3200){
            plate[i]+=amount;
            if(plate[i]>=3200){
                life-=3000;++broken;if(i%3==1)++drives;
                if(combo>0)stagger=4;
                combo=3;
            }
        }else if(core[i]<1600){
            core[i]+=amount*2.5f;
            if(core[i]>=1600)life-=6000;
        }
    }
    float speed()const{return (1-.08f*drives)*(stagger>0?.18f:1.f);}
    float drill()const{return 1-.04f*(broken-drives);}
};
struct Transit {
    bool held=false;
    float distance=0,cooldown=0;
    int pulse=0;
    float startingMax=0;
    float nextDamage(){
        if(!held || pulse>=crushCount || distance<crushAt[pulse])return 0;
        return startingMax*float(crushPercent[pulse++])/100.f;
    }
    bool take(float maxHp){
        if(held || cooldown>0 || !(maxHp>0) || !std::isfinite(maxHp))return false;
        pulse=0;startingMax=maxHp;
        held=true;distance=0;return true;
    }
    bool step(float dt,bool clear){
        cooldown=(std::max)(0.f,cooldown-dt);
        if(!held)return false;
        distance=(std::min)(pathLength,distance+dt*55);
        if(distance<pathLength || !clear || pulse<crushCount)return false;
        held=false;cooldown=6;return true;
    }
};
}
