// Presentation-only values. All inputs come from one recording window.
// Only the caller's private projection storage is writable here.
#pragma once
#include "frame_rate_logic.h"
#include <cstdint>
#include <cstring>
#include <cmath>
#include <cstddef>
#include <memory>
#include <new>
#include <utility>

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
    unsigned slot=0;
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
    bool Bind(const void* id,const void* owner,Byte* copy,bool ghost,const Pair* source,unsigned slot=viewCount) noexcept {
        if(slot==viewCount)slot=count;
        if(slot>=viewCount)return false;
        if(!epoch || drawn || count==viewCount || !id || !owner || !copy || id==copy)return false;
        for(unsigned i=0;i<count;++i) {
            // A player can be shown by more than one viewport. Each
            // projection itself needs a distinct writable private image.
            if(bindings[i].slot==slot || bindings[i].target==copy || views[i].camera==copy || bindings[i].target==id ||
               (views[i].camera==id && bindings[i].control!=owner))return false;
        }
        auto& b=bindings[count];
        b.target=copy;b.control=owner;b.slot=slot;
        b.tracked=source!=nullptr;
        if(source)b.pair=*source;
        b.initial.Read(copy,ghost);
        views[count++].camera=id;
        return true;
    }
    bool EyePair(std::uint32_t window,const void* id,float previous[3],float current[3]) const noexcept {
        if(!id || !previous || !current || !Current(window))return false;
        for(unsigned i=0;i<count;++i) {
            const auto& b=bindings[i];
            if(views[i].camera!=id && b.target!=id)continue;
            const auto& src=b.initial;
            if(!framerate::RigidSign(src.world) || !Field(src.fov))return false;
            const auto& pair=b.pair;
            framerate::RotationPair rotation{};
            const bool continuous=b.tracked && pair.havePrev && !pair.cut && !pair.age &&
                !std::memcmp(src.world,pair.cur,sizeof src.world) &&
                !std::memcmp(&src.fov,&pair.curFov,sizeof src.fov) && Field(pair.prevFov) &&
                framerate::PrepareRotation(pair.prev,pair.cur,maxMove,maxTurn,rotation);
            std::memcpy(previous,continuous ? pair.prev+12 : src.world+12,3*sizeof(float));
            std::memcpy(current,src.world+12,3*sizeof(float));
            return true;
        }
        return false;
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
        float point[3];
        std::memcpy(point,target+worldAt+12*sizeof(float),sizeof point);
        for(float v:point)if(!std::isfinite(v))return false;
        std::memcpy(out,point,sizeof point);
        return true;
    }
};
static_assert(sizeof(Frame)<4096);

// A projection copy lacks the child-list sentinel dereferenced at 118D99E.
// Build the marker command's image separately, on the original UI producer.
// It is borrowed until the end fence, never constructed as an owning camera.
using Readable=bool(*)(const void*,std::size_t) noexcept;
struct MarkRows {
    struct alignas(16) Row { Byte data[0x30]; };
    static_assert(sizeof(Row)==0x30);
    std::unique_ptr<Row[]> rows;
    std::size_t capacity=0;
    bool Copy(Byte* copy,const Byte* original,Readable readable) noexcept {
        const Row* source=nullptr;
        std::size_t count=0,limit=0;
        std::memcpy(&source,original,sizeof source);
        std::memcpy(&limit,original+8,sizeof limit);
        std::memcpy(&count,original+16,sizeof count);
        if(count>limit || count>PTRDIFF_MAX/sizeof(Row) ||
           (count && (!source || !readable(source,count*sizeof(Row)))))return false;
        if(count>capacity) {
            std::unique_ptr<Row[]> next(new(std::nothrow) Row[count]);
            if(!next)return false;
            rows=std::move(next);capacity=count;
        }
        if(count)std::memcpy(rows.get(),source,count*sizeof(Row));
        const Row* const data=count?rows.get():nullptr;
        std::memcpy(copy,&data,sizeof data);
        std::memcpy(copy+8,&count,sizeof count);
        std::memcpy(copy+16,&count,sizeof count);
        return true;
    }
};

struct Marker {
    // Slot 5 of the player camera draws two 0x1F0 groups and a list of
    // personal markers. It also writes the results of projecting the marks
    // at +460..+50F. None of these writes should touch the game camera.
    alignas(16) Byte image[0xC20]{};
    MarkRows lists[3];
    bool Stage(const Byte* source,const Binding& b,Readable readable) noexcept {
        if(!source || !b.target || source==image || source==b.target || !b.initial.ghost ||
           !readable(source,sizeof image) || !b.initial.Matches(source))return false;
        const void* children=nullptr;
        std::memcpy(&children,source+0x208,sizeof children);
        if(!children)return false;
        // The recording holds a strong pin to the owner until the fence.
        // Its UI handles, child sentinel and weak control remain borrowed
        // through exactly the native 118D810 invocation. This contract
        // applies only while simulation cannot resume before UI completes.
        std::memcpy(image,source,sizeof(void*));
        std::memcpy(image+0x28,source+0x28,8);
        std::memcpy(image+0x60,source+0x60,4);
        std::memcpy(image+0x208,&children,sizeof children);
        std::memcpy(image+0x358,source+0x358,16);
        std::memcpy(image+0x720,source+0x720,2*0x1F0);
        std::memcpy(image+0xB40,source+0xB40,4);
        constexpr unsigned at[]={0x5E8,0x720+0x1D8,0x910+0x1D8};
        for(unsigned i=0;i<3;++i)if(!lists[i].Copy(image+at[i],source+at[i],readable))return false;
        return true;
    }
    void Complete(const Binding& b,const PictureCamera& view) noexcept {
        std::memcpy(image+fieldAt,&view.fov,sizeof view.fov);
        std::memcpy(image+0x190,b.target+0x190,16);
        std::memcpy(image+worldAt,view.world,sizeof view.world);
        std::memcpy(image+marksAt,b.target+marksAt,sizeof view.world);
    }
};

struct Marks {
    // The game reads four weak pairs at +4D8 in steps of 0x188.
    static constexpr unsigned first=0x4D8,stride=0x188;
    alignas(16) Byte slots[first+viewCount*stride]{};
    Marker copies[viewCount];
    Marks() noexcept=default;
    Marks(const Marks&)=delete;
    Marks& operator=(const Marks&)=delete;
    std::uint32_t staged=0;
    // Take the variable-length inputs before publishing any projection.
    // Never inspect the simulation's marker arrays on the display side.
    bool Stage(const Frame& frame,Readable readable) noexcept {
        staged=0;
        if(!readable || !frame.epoch || frame.drawn)return false;
        if(frame.alpha<1.f)for(unsigned j=0;j<frame.count;++j) {
            const auto& b=frame.bindings[j];
            if(!b.initial.ghost || !b.tracked || !b.pair.havePrev || b.pair.age || b.pair.cut)continue;
            if(!copies[b.slot].Stage(static_cast<const Byte*>(frame.views[j].camera),b,readable))return false;
        }
        staged=frame.epoch;return true;
    }
    bool Build(const Byte* system,const Frame& frame,std::uint32_t window) noexcept {
        if(!system || !frame.drawn || !frame.Current(window) || staged!=window)return false;
        bool used=false;
        for(unsigned i=0;i<viewCount;++i) {
            auto* const out=slots+first+stride*i;
            std::memcpy(out,system+first+stride*i,2*sizeof(void*));
            const Byte* original=nullptr;
            const void* control=nullptr;
            std::memcpy(&original,out,sizeof original);
            std::memcpy(&control,out+8,sizeof control);
            if(!original || !control)continue;
            for(unsigned j=0;j<frame.count;++j) {
                const auto& v=frame.views[j];
                const auto& b=frame.bindings[j];
                if(b.slot!=i || v.camera!=original || b.control!=control || !b.initial.ghost || !v.blended)continue;
                copies[i].Complete(b,v);
                const Byte* const alias=copies[i].image;
                std::memcpy(out,&alias,sizeof alias);
                used=true;break;
            }
        }
        if(used)staged=0; // the ring now owns these bytes until its fence
        return used;
    }
};


inline float Time(float previous,float current,float phase,bool continuous,bool paused) noexcept {
    if(!continuous || paused || !(phase>=0.f && phase<1.f) || !std::isfinite(previous) ||
       !std::isfinite(current) || previous<0.f || current<previous)return current;
    return previous+(current-previous)*phase;
}
} // namespace camera
} // namespace crew::picture
