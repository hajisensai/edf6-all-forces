// The render bench's view, the pure half (bench_view.h): the command line, when the player is put back, how far the
// picture's camera is from the one asked for. tests/bench_view_test.cpp runs it offline.
#pragma once
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace crew::benchview {
struct Command {
    bool on=false;
    float eye[3]={},look[3]={};
    float stand[2]={};             // x, z: where the player waits
};
inline constexpr float kFarthest=4000.0f;   // m: past this a coordinate is a typing mistake
inline constexpr float kLeash=3.0f;         // m on the ground the player may drift before being put back
inline constexpr float kUnder=60.0f;        // m under the ground he was put on: fallen through, not down a crater
inline constexpr float kHealth=1e6f;        // the armour kept up, filled every step: no single hit of the mission takes it

// "x,y,z" (or "x,z") at `text`, ending at a blank or the end.
inline bool Numbers(const char* text,float* out,int count) noexcept {
    for(int i=0;i<count;++i) {
        char* end=nullptr;
        const float v=std::strtof(text,&end);
        if(end==text || !std::isfinite(v) || std::fabs(v)>kFarthest)return false;
        if(i+1<count ? *end!=',' : (*end && *end!=' '))return false;
        out[i]=v;
        text=end+1;
    }
    return true;
}
// "on eye=x,y,z look=x,y,z stand=x,z" | "off"
inline bool Parse(const char* text,Command* out) noexcept {
    if(!text)return false;
    while(*text==' ')++text;
    if(!std::strncmp(text,"off",3)) {
        for(text+=3;*text==' ';++text){}
        if(*text)return false;
        *out=Command{};
        return true;
    }
    if(std::strncmp(text,"on ",3)!=0)return false;
    text+=3;
    Command c;
    c.on=true;
    bool eye=false,look=false,stand=false;
    for(;;) {
        while(*text==' ')++text;
        if(!*text)break;
        if(!std::strncmp(text,"eye=",4)){if(eye || !Numbers(text+4,c.eye,3))return false;eye=true;}
        else if(!std::strncmp(text,"look=",5)){if(look || !Numbers(text+5,c.look,3))return false;look=true;}
        else if(!std::strncmp(text,"stand=",6)){if(stand || !Numbers(text+6,c.stand,2))return false;stand=true;}
        else return false;
        while(*text && *text!=' ')++text;
    }
    if(!eye || !look || !stand)return false;
    const float flat=std::hypot(c.look[0]-c.eye[0],c.look[2]-c.eye[2]);
    if(!(flat>1.0f))return false;   // straight down: no heading
    *out=c;
    return true;
}

// m on the ground from the point he was put on.
inline float Drift(const float* at,const float* post) noexcept { return std::hypot(at[0]-post[0],at[2]-post[2]); }
// A crater under him only lowers him; a blast, a hull or a hole in the map moves him.
inline bool PutBack(const float* at,const float* post) noexcept {
    return !(Drift(at,post)<=kLeash) || at[1]<post[1]-kUnder;
}

inline float Apart(const float* a,const float* b) noexcept {
    return std::sqrt((a[0]-b[0])*(a[0]-b[0])+(a[1]-b[1])*(a[1]-b[1])+(a[2]-b[2])*(a[2]-b[2]));
}
// Degrees between the two lines of sight.
inline float Turn(const float* eyeA,const float* lookA,const float* eyeB,const float* lookB) noexcept {
    const float a[3]={lookA[0]-eyeA[0],lookA[1]-eyeA[1],lookA[2]-eyeA[2]};
    const float b[3]={lookB[0]-eyeB[0],lookB[1]-eyeB[1],lookB[2]-eyeB[2]};
    const float cross[3]={a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
    const float dot=a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
    return std::atan2(std::sqrt(cross[0]*cross[0]+cross[1]*cross[1]+cross[2]*cross[2]),dot)*57.29578f;
}
}  // namespace crew::benchview
