// The gun-punch bench's pure half (gunpunch_bench.h, docs/plans/feature-gun-punch.md): the command line, the picture schedule,
// the side camera's place, the picture's box and the camera / aim angles its log carries.
// tests/gunpunch_bench_test.cpp runs it offline.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::punchbench {
// The pictures of one shot, in game frames (60 a second) from the frame its round left on: two before it (their own
// difference is the scene's noise: grass, the turret's idle, the exposure), then these.
inline constexpr int kAfter[]={1,2,3,4,5,6,8,11,15,22,30,60,90};
inline constexpr int kAfterCount=static_cast<int>(sizeof(kAfter)/sizeof(kAfter[0]));
inline constexpr int kLast=kAfter[kAfterCount-1];
inline constexpr int kBeforeCount=2;
inline constexpr int kBeforeGap=10;          // game frames between the two before it
// The next picture due `since` frames after the shot, `next` of them taken: its index, or -1. A Present that comes late
// (the game under 60 a second) takes the latest one due, not every one it missed at the same moment.
constexpr int Due(int next,long long since) noexcept {
    int due=-1;
    for(int i=next;i<kAfterCount && kAfter[i]<=since;++i)due=i;
    return due;
}

// Record the first scheduled post-shot time for which no matching
// Present exists. Never duplicate a rendered picture to fill this hole.
constexpr int MissedOffset(int next,int due,long long since) noexcept {
    if(next<0 || next>=kAfterCount || due<next || due>=kAfterCount)return 0;
    return due>next || since!=kAfter[next] ? kAfter[next] : 0;
}

// --- The command: "<verb> key=value ..." ---
enum class Verb : unsigned char { none,shot,burst,foot,clear,finish };
struct Command {
    Verb verb=Verb::none;
    char row[64]={};      // shot / burst: the spawn catalogue's id
    char tag[24]={};      // the set's name in the log and the file names ("off", "on")
    int frames=180;       // burst: game frames logged
};
constexpr bool NameChar(char c) noexcept {
    return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_';
}
// `value` up to the next blank into `out`; false: empty, too long, or with a character no file name or row id has.
inline bool TakeName(const char* value,char* out,std::size_t size) noexcept {
    std::size_t n=0;
    for(;value[n] && value[n]!=' ';++n) {
        if(n+1>=size || !NameChar(value[n]))return false;
        out[n]=value[n];
    }
    out[n]=0;
    return n>0;
}
inline bool Parse(const char* text,Command* out) noexcept {
    Command c;
    if(!text)return false;
    while(*text==' ')++text;
    const auto word=[&](const char* w) noexcept {
        const std::size_t n=std::strlen(w);
        if(std::strncmp(text,w,n)!=0 || (text[n] && text[n]!=' '))return false;
        text+=n;return true;
    };
    if(word("shot"))c.verb=Verb::shot;
    else if(word("burst"))c.verb=Verb::burst;
    else if(word("foot"))c.verb=Verb::foot;
    else if(word("clear"))c.verb=Verb::clear;
    else if(word("finish"))c.verb=Verb::finish;
    else return false;
    for(;;) {
        while(*text==' ')++text;
        if(!*text)break;
        if(!std::strncmp(text,"row=",4)){if(!TakeName(text+4,c.row,sizeof(c.row)))return false;}
        else if(!std::strncmp(text,"tag=",4)){if(!TakeName(text+4,c.tag,sizeof(c.tag)))return false;}
        else if(!std::strncmp(text,"frames=",7)) {
            int v=0,digits=0;
            for(const char* p=text+7;*p && *p!=' ';++p,++digits) {
                if(*p<'0' || *p>'9' || digits>=4)return false;
                v=v*10+(*p-'0');
            }
            if(v<30 || v>1200)return false;
            c.frames=v;
        } else return false;
        while(*text && *text!=' ')++text;
    }
    const bool pictures=c.verb==Verb::shot || c.verb==Verb::burst;
    if(pictures && !c.row[0])return false;
    if((pictures || c.verb==Verb::foot) && !c.tag[0])return false;
    *out=c;
    return true;
}

// --- The side camera ---
// How far off the muzzle the side view stands for a gun of `calibre` mm: a flash grows with the bore, so does the frame.
inline float Distance(float calibre) noexcept { return 4.0f+0.06f*(std::max)(0.0f,calibre); }
// From the muzzle `at` firing along `dir`: abeam to its right, a little over it, looking a little ahead of it (the fire
// goes forward). False: the barrel straight up or down, no side to it.
inline bool SideView(const float* at,const float* dir,float calibre,float* eye,float* look) noexcept {
    const float flat=std::sqrt(dir[0]*dir[0]+dir[2]*dir[2]);
    if(!(flat>1e-3f) || !std::isfinite(at[0]+at[1]+at[2]+dir[1]))return false;
    const float fx=dir[0]/flat,fz=dir[2]/flat,d=Distance(calibre);
    look[0]=at[0]+fx*0.15f*d;look[1]=at[1];look[2]=at[2]+fz*0.15f*d;
    eye[0]=look[0]+fz*d;eye[1]=look[1]+0.08f*d;eye[2]=look[2]-fx*d;
    return true;
}

// --- The picture: the middle kKeep of the frame, whole pixels averaged down to at most kWide across ---
inline constexpr unsigned kWide=960;
struct Box { unsigned x=0,y=0,w=0,h=0,step=1; };   // source corner; output size; source pixels a side of one of its
constexpr Box Crop(unsigned width,unsigned height) noexcept {
    Box b;
    const unsigned w=width*3u/5u,h=height*3u/5u;
    b.step=(w+kWide-1u)/kWide;
    if(b.step==0)return b;
    b.w=w/b.step;b.h=h/b.step;
    b.x=(width-b.w*b.step)/2u;b.y=(height-b.h*b.step)/2u;
    return b;
}
// One BGRA image of b.w x b.h from b.step times that, `stride` bytes a row, `src` its corner.
inline void Shrink(const unsigned char* src,std::size_t stride,const Box& b,unsigned char* out) noexcept {
    const unsigned area=b.step*b.step;
    for(unsigned y=0;y<b.h;++y)for(unsigned x=0;x<b.w;++x) {
        unsigned sum[3]={};
        for(unsigned j=0;j<b.step;++j) {
            const unsigned char* p=src+stride*(static_cast<std::size_t>(y)*b.step+j)+static_cast<std::size_t>(x)*b.step*4u;
            for(unsigned i=0;i<b.step;++i,p+=4)for(int c=0;c<3;++c)sum[c]+=p[c];
        }
        unsigned char* const o=out+(static_cast<std::size_t>(y)*b.w+x)*4u;
        for(int c=0;c<3;++c)o[c]=static_cast<unsigned char>((sum[c]+area/2u)/area);
        o[3]=0xFF;
    }
}

// --- The log's shot counting ---
// A weapon's rounds as last seen; true: some left since (a reload's rise is none).
struct Ammo { const void* weapon=nullptr; std::int32_t left=0; };
constexpr bool Left(Ammo& a,const void* weapon,std::int32_t now) noexcept {
    const bool shot=a.weapon==weapon && now<a.left;
    a.weapon=weapon;a.left=now;
    return shot;
}
}  // namespace crew::punchbench
