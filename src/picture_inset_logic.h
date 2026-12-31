// One exclusive window chooses the secondary view and acquires its
// resources. Projection receives only the borrowed shadow binding and
// copied values. The strong owner is held by the recording's fence.
#pragma once
#include "camcorder_logic.h"
#include "scope_pip.h"
#include "step_fresh.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace crew::picture::draw {
enum class InsetKind { None,Scope,Recorder };

struct RecorderRequest {
    stepfresh::Step stamp=0;
    camcorder::Share share{};
    float field=0,world[16]{};
};
struct InsetRequest {
    std::uint32_t epoch=0;
    const void* realSlot=nullptr;
    const void* shadowSlot=nullptr;
    stepfresh::Step step=0,scopeStep=0;
    const void* mainCamera=nullptr;
    const void* scopeCamera=nullptr;
    int x=0,y=0,width=0,height=0;
    float mainField=0,scopeField=0;
    bool paused=false,split=false;
    RecorderRequest recorder{};
};

// One lease. Neither token owns a native reference. The exclusive-window
// provider must pin the real owner before returning the private camera.
struct LensBinding {
    void* shadow=nullptr;
    void* control=nullptr;
};
struct InsetPlan {
    InsetKind kind=InsetKind::None;
    std::uint32_t epoch=0;
    const void* mainCamera=nullptr;
    LensBinding binding{};
    const void* slotTag=nullptr;
    int rect[4]{};
    float field=0,world[16]{};
    camcorder::Share share{};

    template<class Acquire>
    bool Prepare(const InsetRequest& request,Acquire&& acquire) noexcept {
        *this={};
        if(!request.epoch || !request.step || !request.mainCamera || request.paused || request.split ||
           !request.realSlot || !request.shadowSlot || request.realSlot==request.shadowSlot ||
           request.width<=0 || request.height<=0 || request.width>16384 || request.height>16384)return false;
        InsetPlan next;
        const auto fresh=[&](stepfresh::Step stamp) noexcept {
            return stepfresh::Fresh(stamp,request.step,stepfresh::kEveryStep);
        };
        const auto w=static_cast<float>(request.width),h=static_cast<float>(request.height);
        const float radius=scopepip::LensRadius(w,h);
        const int side=scopepip::LensViewSide(radius);
        if(request.scopeCamera==request.mainCamera && fresh(request.scopeStep) && side>0 &&
           scopepip::Magnification(scopepip::YScale(request.mainField),request.scopeField)>=scopepip::kLeast) {
            next.field=scopepip::LensViewFov(h,radius,request.scopeField);
            if(!(next.field>0.f))return false;
            next.kind=InsetKind::Scope;
            next.rect[0]=request.width;next.rect[1]=request.height;
            next.rect[2]=next.rect[3]=side;
        } else {
            const auto& r=request.recorder;
            if(!fresh(r.stamp) || !(r.field>0.f && r.field<3.1f))return false;
            for(float q:{r.share.x,r.share.y,r.share.w,r.share.h})if(!(q>=0.f && q<=1.f))return false;
            for(auto value:r.world)if(!std::isfinite(value))return false;
            if(!camcorder::PixelRect(r.share,request.width,request.height,next.rect))return false;
            constexpr auto limit=(std::numeric_limits<int>::max)();
            if(request.x>limit-(next.rect[0]+next.rect[2]) ||
               request.y>limit-(next.rect[1]+next.rect[3]))return false;
            next.kind=InsetKind::Recorder;
            next.rect[0]+=request.x;next.rect[1]+=request.y;
            next.field=r.field;next.share=r.share;
            std::memcpy(next.world,r.world,sizeof(next.world));
        }
        next.binding=acquire(next.rect);
        if(!next.binding.shadow || !next.binding.control || next.binding.shadow==request.mainCamera)return false;
        next.epoch=request.epoch;next.mainCamera=request.mainCamera;next.slotTag=request.shadowSlot;
        *this=next;
        return true;
    }

    // Only a caller with the matching *private* slot may arm or clear it.
    // No factory, resize, list traversal or native callback on this side.
    bool Attach(std::uint32_t window,const void* camera,LensBinding& slot) const noexcept {
        if(!window || epoch!=window || slotTag!=&slot || kind==InsetKind::None || !camera || mainCamera!=camera ||
           slot.shadow || slot.control)return false;
        slot=binding;
        return true;
    }
    bool Detach(std::uint32_t window,LensBinding& slot) const noexcept {
        if(!window || epoch!=window || slotTag!=&slot || kind==InsetKind::None ||
           slot.shadow!=binding.shadow || slot.control!=binding.control)return false;
        slot={};
        return true;
    }
};
} // namespace crew::picture::draw
