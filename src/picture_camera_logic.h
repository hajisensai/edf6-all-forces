// Presentation-only values. All inputs come from one recording window.
// Only the caller's private projection storage is writable here.
#pragma once
#include "frame_rate_logic.h"
#include <cstdint>
#include <cstring>
#include <cmath>

namespace crew::picture {
struct PictureCamera {
    const void* camera=nullptr;
    float world[16]{},fov=0;
    bool blended=false,cut=false,foreign=false;
};

namespace camera {
using Byte=unsigned char;
constexpr unsigned viewCount=4,worldAt=0x220,fieldAt=0x24,marksAt=0xB00;
constexpr float maxMove=10.f,maxTurn=1.f;

// Same-origin values copied from the step sampler *after* its origin
// callback. A repeated window never advances either half of the pair.
struct Pair {
    float prev[16]{},cur[16]{};
    float prevFov=0,curFov=0;
    unsigned age=0;
    bool havePrev=false,cut=false;
};

struct Input {
    float world[16]{},marks[16]{},fov=0;
    bool ghost=false;
    void Read(const Byte* target,bool withMarks) noexcept {
        std::memcpy(world,target+worldAt,sizeof world);
        std::memcpy(&fov,target+fieldAt,sizeof fov);
        ghost=withMarks;
        if(ghost)std::memcpy(marks,target+marksAt,sizeof marks);
    }
    bool Matches(const Byte* target) const noexcept {
        return !std::memcmp(world,target+worldAt,sizeof world) &&
               !std::memcmp(&fov,target+fieldAt,sizeof fov) &&
               (!ghost || !std::memcmp(marks,target+marksAt,sizeof marks));
    }
};

inline bool Field(float f) noexcept {return f>0.f && f<3.14159266f;}

struct Binding {
    Byte* target=nullptr;
    const void* control=nullptr;
    Pair pair{};
    Input initial{};
    bool tracked=false;
    // 'id' is an opaque key. Never fetch the simulation's view from it.
    void Project(PictureCamera& out,float phase) const noexcept {
        out.blended=out.foreign=false;
        out.cut=!tracked || pair.cut || !pair.havePrev || pair.age!=0;
        std::memcpy(out.world,target+worldAt,sizeof out.world);
        std::memcpy(&out.fov,target+fieldAt,sizeof out.fov);
        if(!tracked)return;
        if(std::memcmp(out.world,pair.cur,sizeof out.world) ||
           std::memcmp(&out.fov,&pair.curFov,sizeof out.fov)) {
            // A newer (e.g. map) pose or field wins as a complete pair.
            out.foreign=out.cut=true;return;
        }
        if(out.cut || phase==1.f)return;
        float next[16];
        if(!Field(pair.prevFov) || !Field(pair.curFov) ||
           !framerate::InterpolateRigid(pair.prev,pair.cur,phase,next,maxMove,maxTurn)) {
            out.cut=true;return;
        }
        const float field=pair.prevFov+(pair.curFov-pair.prevFov)*phase;
        if(!Field(field)){out.cut=true;return;}
        // Only the ghost's slot 3 makes this second copy. A different
        // value already belongs to a different source of world marks.
        if(initial.ghost && !std::memcmp(target+marksAt,pair.cur,sizeof next))
            std::memcpy(target+marksAt,next,sizeof next);
        std::memcpy(target+worldAt,next,sizeof next);
        std::memcpy(target+fieldAt,&field,sizeof field);
        std::memcpy(out.world,next,sizeof next);
        out.fov=field;out.blended=true;
    }
};

struct Frame {
    PictureCamera views[viewCount]{};
    Binding bindings[viewCount]{};
    unsigned count=0;
    std::uint32_t epoch=0;
    float alpha=1.f;
    bool drawn=false;

    void Open(std::uint32_t window,float phase) noexcept {
        count=0;drawn=false;epoch=window;
        alpha=phase>=0.f && phase<=1.f ? phase : 1.f;
    }
    bool Current(std::uint32_t window) const noexcept {return epoch && epoch==window;}
    bool Bind(const void* id,const void* owner,Byte* copy,bool ghost,const Pair* source) noexcept {
        if(!epoch || drawn || count==viewCount || !id || !owner || !copy || id==copy)return false;
        for(unsigned i=0;i<count;++i) {
            // A player can be shown by more than one viewport. Each
            // projection itself needs a distinct writable private image.
            if(bindings[i].target==copy || views[i].camera==copy || bindings[i].target==id ||
               (views[i].camera==id && bindings[i].control!=owner))return false;
        }
        auto& b=bindings[count];
        b.target=copy;b.control=owner;
        b.tracked=source!=nullptr;
        if(source)b.pair=*source;
        b.initial.Read(copy,ghost);
        views[count++].camera=id;
        return true;
    }
    bool Draw(std::uint32_t window) noexcept {
        if(!Current(window) || drawn)return false;
        for(unsigned i=0;i<count;++i)bindings[i].Project(views[i],alpha);
        drawn=true;return true;
    }
    const PictureCamera* Find(std::uint32_t window,const void* id) const noexcept {
        if(id && drawn && Current(window))for(unsigned i=0;i<count;++i)
            if(views[i].camera==id || bindings[i].target==id)return views+i;
        return nullptr;
    }
    bool Eye(std::uint32_t window,const void* id,float out[3]) const noexcept {
        const auto* shot=Find(window,id);
        if(!shot || !out)return false;
        // The weapon turn can still adjust a projection between Draw
        // and the first-person occlusion turn. Use that exact eye.
        const auto* target=bindings[shot-views].target;
        std::memcpy(out,target+worldAt+12*sizeof(float),3*sizeof(float));
        return true;
    }
};
static_assert(sizeof(Frame)<4096);

inline float Time(float previous,float current,float phase,bool continuous,bool paused) noexcept {
    if(!continuous || paused || !(phase>=0.f && phase<1.f) || !std::isfinite(previous) ||
       !std::isfinite(current) || previous<0.f || current<previous)return current;
    return previous+(current-previous)*phase;
}
} // namespace camera
} // namespace crew::picture
