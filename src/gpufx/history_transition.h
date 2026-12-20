#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew::gpufx::history {
struct Frame {
    float origin[3]{};
    float age=-1,transition=-1,handOff=-1;
};
struct Sequence {
    // Game thread. Only compare the identity, never dereference a saved game object.
    std::uintptr_t locator=0,tool=0;
    Frame frame{};
    unsigned step=0;
    bool closed=false;
    void Track(std::uintptr_t key,const float* point) noexcept {
        if(closed || frame.age>=0 || !key || !Valid(point))return;
        locator=key;
        std::memcpy(frame.origin,point,sizeof(frame.origin));
    }
    static bool Valid(const float* xyz) noexcept {
        for(int i=0;i<3;++i)if(!std::isfinite(xyz[i]) || std::fabs(xyz[i])>100000)return false;
        return true;
    }
    void Position(std::uintptr_t key,const float* point) noexcept {
        if(key==locator)Track(key,point);
    }
    // The first scripted utterance inside the synchronized object-destroy branch.
    // Observe the command before playback, independent of voice language or muting.
    bool Cue(const wchar_t* id,std::size_t length) noexcept {
        if(closed || !locator || frame.age>=0 || length!=9 || !id ||
           std::memcmp(id,L"BE013_063",9*sizeof(wchar_t)))return false;
        frame.age=0;
        return true;
    }
    bool Fade(std::uintptr_t owner,int type,float x,float y,float z,float w,float duration) noexcept {
        if(!owner || frame.age<0 || frame.transition>=0 || closed)return false;
        if(step && owner!=tool)return false;
        if(step==0 && type==14 && x==2 && y==2 && z==2 && w==1 && duration==5){
            tool=owner;step=1;return true;
        }
        if(step==1 && type==16 && x==1 && y==0 && z==0 && w==1 && duration==5){
            step=2;return true;
        }
        if(step==2 && type==13 && x==-10 && y==0 && z==0 && w==1 && duration==2){
            step=0;tool=0;frame.transition=0;return true;
        }
        return false;
    }
    void Show(float vertical,float duration) noexcept {
        if(frame.transition>=0 && frame.handOff<0 && vertical==25 && duration==2)frame.handOff=0;
    }
    void Advance(float dt) noexcept {
        if(frame.age<0)return;
        frame.age+=dt;
        if(frame.transition>=0)frame.transition+=dt;
        if(frame.handOff>=0)frame.handOff+=dt;
        if(frame.handOff>=2 || frame.age>=120){frame={};closed=true;}
    }
};
}
