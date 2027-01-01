// The game thread publishes one set of projection inputs per window.
// The marker consumer has its own image until the render fence. Camera
// history belongs to the step sampler, never to a render callback.
#include "picture_camera.h"
#include "picture_modes.h"
#include "picture_shadow.h"
#include "picture_shadow_logic.h"
#include "snapshot_feed.h"
#include "frame_rate_view.h"
#include "frame_pacing.h"
#include "render_record.h"
#include "sim_lod.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "config.h"
#include "plugin_log.h"

namespace crew::picture {
namespace {
using camera::Byte;
using TimeFn=void(__fastcall*)(void*,void*,float);
using MarksFn=void(__fastcall*)(void*);
constexpr unsigned marksCall=0x7058B7,marksFn=0x11977F0;
constexpr unsigned ghostDraw=0xF7B80;
constexpr unsigned timeCall=0x1198E33,timeFn=0x112BAA0;
constexpr unsigned environment=0x2139A90,renderer=0x2136FF0;
constexpr Byte marksCode[]={0x48,0x8B,0x0D,0xA1,0xD0,0x9A,0x01,0xE8,0x34,0x1F,0xA9,0x00};
constexpr Byte timeCode[]={0x48,0x8D,0x15,0xC4,0xE1,0xF9,0x00,0x48,0x8D,0x0D,0x5D,0x0C,0xFA,0x00,0xE8,0x68,0x2C,0xF9,0xFF};
static_assert(camera::Marks::first==detail::slotStart+8 && camera::Marks::stride==detail::slotSize &&
              camera::viewCount==detail::views && sizeof(camera::Marker::image)==detail::SizeOf(detail::ghost));

struct Clock {
    float value=0;
    bool valid=false,paused=false,submitted=false;
    static const snapshot::EnvironmentRow* Read(const snapshot::Snapshot* s) noexcept {
        constexpr auto section=snapshot::Section::Environment;
        return s && s->Rows(section)==1 ? s->Data<snapshot::EnvironmentRow>(section) : nullptr;
    }
    void Prepare(const snapshot::FrameView& frame) noexcept {
        *this={};
        const auto* cur=Read(frame.cur);
        if(!cur || !std::isfinite(cur->shaderTime))return;
        const auto* prev=Read(frame.prev);
        const bool continuous=prev && !prev->paused && !frame.cur->Header().cutAll &&
            !frame.starved && frame.gap==1;
        paused=cur->paused!=0;
        value=camera::Time(prev?prev->shaderTime:cur->shaderTime,cur->shaderTime,frame.alpha,continuous,paused);
        valid=true;
    }
};
struct Identity {
    const void* owner=nullptr;
    const void* id=nullptr;
    std::uint64_t changed=0;
    bool cut=false;
};
struct Storage {
    camera::Frame frame;
    camera::Marks marks;
    Identity slots[camera::viewCount]{};
    Clock clock;
    std::uint64_t fence=0;
    bool pending=false;
};
Storage* store=nullptr;
struct Counts {
    unsigned drawn=0,blended=0,foreign=0,wrong=0,frames=0,checked=0,marked=0;
} counts;
bool installed=false;

bool Safe(const void* p,std::size_t size) noexcept {return edf::Readable(p,size);}
bool Current() noexcept {return store && Now().camera && store->frame.Current(Epoch());}
bool KnownMarkerReader() noexcept {
    // 118D98F dispatches through this slot after queueing the pointer.
    // An unknown override could read fields the private image lacks.
    return detail::Get<const Byte*>(image,detail::ghost+5*sizeof(void*))==image+ghostDraw;
}

bool BindWindow(Byte* system) noexcept {
    auto& s=*store;
    if(s.pending) {
        std::uint64_t completed=0;
        if(!RenderFencesPassed(completed) || completed==s.fence)return false;
        s.pending=false;
    }
    // Only the pose stage acquires a view. Both sections are borrowed
    // here, before any commands reference this window's storage.
    const auto& samples=snapshot::feed::View();
    s.clock.Prepare(samples);
    const bool adjacent=samples.cur && samples.prev && samples.gap==1 && !samples.starved &&
        !samples.cur->Header().cutAll;
    const auto step=WindowStep();
    auto& f=s.frame;
    f.Open(Epoch(),FrameRateAlpha());
    for(unsigned i=0;i<camera::viewCount;++i) {
        auto& last=s.slots[i];
        const auto* slot=detail::Frame::Slot(system,i);
        auto* const target=detail::Get<Byte*>(slot,8);
        if(!target){last={};continue;}
        const auto* source=static_cast<const Byte*>(CameraId(target));
        const auto* control=detail::Get<const void*>(slot,16);
        if(!source || source==target || !control)return false;
        const bool ghost=detail::Get<const void*>(target,0)==image+detail::ghost;
        if(ghost) {
            if(!KnownMarkerReader())return false;
            // The gun and the shot recorder only compare the player key.
            // They must not turn this opaque address into a simulation read.
            std::memcpy(target+0x360,source+0x360,sizeof(void*));
        }
        if(last.id && (last.id!=source || last.owner!=control)) {
            last.changed=step;last.cut=true;
        }
        last.owner=control;last.id=source;
        if(last.changed!=step)last.cut=false;
        camera::Pair pair;
        const bool have=CameraSteps(source,pair);
        if(!adjacent || last.cut)pair.cut=true;
        if(!f.Bind(source,control,target,ghost,have?&pair:nullptr,i))return false;
    }
    if(!s.marks.Stage(f,&Safe))return false;
    // Simulation policy uses a single actual step, never an intermediate
    // pose. Ambiguous, externally edited and cut views have no LOD hint.
    const auto& first=f.bindings[0];
    if(f.count==1 && first.tracked && first.pair.havePrev && first.pair.age<=1 && !first.pair.cut &&
        !std::memcmp(first.initial.world,first.pair.cur,sizeof first.pair.cur) &&
        first.initial.fov==first.pair.curFov)
        simlod::SeeView(first.pair.cur,first.pair.curFov);
    else simlod::SeeView(nullptr,0.f);
    return true;
}

void BindCameras(bool) noexcept {
    if(!Now().camera)return;
    bool bound=false;
    __try {
        auto* const system=static_cast<Byte*>(ShadowSystem());
        bound=system && BindWindow(system);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        ++counts.wrong;Log("PICTURE camera fault while binding");
    }
    if(!bound)Refuse("camera window or marker lifetime");
}

// Original UI ordering only. The record shadow is already closed here.
// The original weak pair still controls each native lifetime; the marker
// command alone receives a private projection, rect and marker rows.
void __fastcall MarksHook(void* system) {
    auto* input=static_cast<Byte*>(system);
    if(input && Current() && store->frame.drawn && store->frame.alpha<1.f && !store->pending) {
        __try {
            if(KeepMarkerPins(system,store->fence) && store->marks.Build(input,store->frame,Epoch())) {
                input=store->marks.slots;
                store->pending=true;
                ++counts.marked;
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            ++counts.wrong;
            Refuse("camera marker command");
        }
    }
    reinterpret_cast<MarksFn>(image+marksFn)(input);
}

void __fastcall TimeHook(void* env,void* render,float t) {
    // 1198E1C stored the step time before this command. CaptureStep
    // publishes the same value, including its actual pause masks.
    if(!Now().app)reinterpret_cast<TimeFn>(image+timeFn)(env,render,t);
}

bool InstallCalls() noexcept {
    if(!image || !edf::Matches(image,marksCall-7,marksCode,sizeof marksCode) ||
       !edf::Matches(image,timeCall-14,timeCode,sizeof timeCode) || !KnownMarkerReader())return false;
    Byte a[5]{},b[5]{};
    auto* marks=static_cast<Byte*>(edf::AllocateNearThunk(image+marksCall,reinterpret_cast<void*>(&MarksHook)));
    auto* time=static_cast<Byte*>(edf::AllocateNearThunk(image+timeCall,reinterpret_cast<void*>(&TimeHook)));
    if(!marks || !time || !edf::BuildRedirect(image+marksCall,5,marks,edf::Branch::kCall,a) ||
       !edf::BuildRedirect(image+timeCall,5,time,edf::Branch::kCall,b) ||
       !edf::PatchCode(image+marksCall,marksCode+7,a,5)) {
        if(marks)VirtualFree(marks,0,MEM_RELEASE);
        if(time)VirtualFree(time,0,MEM_RELEASE);
        return false;
    }
    if(!edf::PatchCode(image+timeCall,timeCode+14,b,5)) {
        if(edf::PatchCode(image+marksCall,a,marksCode+7,5))VirtualFree(marks,0,MEM_RELEASE);
        else Log("PICTURE marker ownership changed during rollback");
        VirtualFree(time,0,MEM_RELEASE);
        return false;
    }
    return true;
}
} // namespace

bool InstallCameras() noexcept {
    if(installed)return true;
    if(!store)store=new(std::nothrow) Storage;
    if(!store || !AtWindow(&BindCameras))return false;
    __try {
        if(!InstallCalls())return false;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("PICTURE camera signature fault");return false;
    }
    renderrecord::SetAfter(renderrecord::Slot::kFrameRate,&CheckCameras);
    return installed=true;
}
void DrawCameras(float alpha) noexcept {
    if(!Current())return;
    auto& f=store->frame;
    if(alpha!=f.alpha || !f.Draw(Epoch())){Refuse("camera phase or repeated projection");return;}
    for(unsigned i=0;i<f.count;++i) {
        ++counts.drawn;counts.blended+=f.views[i].blended;counts.foreign+=f.views[i].foreign;
    }
}
const PictureCamera* CameraOf(const void* camera) noexcept {
    return Current() ? store->frame.Find(Epoch(),camera) : nullptr;
}
unsigned PictureCameras(const PictureCamera** out) noexcept {
    if(!out)return 0;
    *out=nullptr;
    if(!Current() || !store->frame.drawn)return 0;
    *out=store->frame.views;
    return store->frame.count;
}
bool PictureEye(const void* camera,float eye[3]) noexcept {
    return Current() && store->frame.Eye(Epoch(),camera,eye);
}
bool EyePair(const void* camera,float previous[3],float current[3]) noexcept {
    return Current() && store->frame.EyePair(Epoch(),camera,previous,current);
}
float PictureAlpha(float beforeWindow) noexcept {return Current()?store->frame.alpha:beforeWindow;}
bool SubmitEnvironment() noexcept {
    if(!Now().app || !Current())return false;
    auto& c=store->clock;
    if(!c.valid || c.submitted)return false;
    c.submitted=true;
    if(!c.paused)reinterpret_cast<TimeFn>(image+timeFn)(image+environment,image+renderer,c.value);
    return true;
}

void CheckCameras() noexcept {
    if(!Current() || !Cfg().debug || Now().thread)return;
    const auto& f=store->frame;
    const auto before=counts.wrong;
    __try {
        for(unsigned i=0;i<f.count;++i) {
            ++counts.checked;
            if(!f.bindings[i].initial.Matches(static_cast<const Byte*>(f.views[i].camera)))++counts.wrong;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {++counts.wrong;}
    if(counts.wrong!=before) {
        Log("PICTURE check camera drawn=%u blended=%u foreign=%u wrong=%u checked=%u marks=%u",
            counts.drawn,counts.blended,counts.foreign,counts.wrong,counts.checked,counts.marked);
        Refuse("camera input changed during projection");
    }
}
void FinishCameras() noexcept {
    if(!store || !store->frame.epoch)return;
    if(Current() && Cfg().debug) {
        // The immediate check runs at record return. A tick actually
        // moves the real camera later in System::Update; compare it a
        // second time only on frames on which no simulation ran.
        if(store->frame.alpha<1.f)CheckCameras();
        if(++counts.frames==1 || !(counts.frames%120))
            Log("PICTURE check camera drawn=%u blended=%u foreign=%u wrong=%u checked=%u marks=%u",
                counts.drawn,counts.blended,counts.foreign,counts.wrong,counts.checked,counts.marked);
    }
    store->frame.Open(0,1.f);
}
void ResetCameras() noexcept {
    if(store) {
        store->frame.Open(0,1.f);store->clock={};
        for(auto& slot:store->slots)slot={};
        // Keep any published marker data until its fence even across reset.
    }
    counts={};
}
} // namespace crew::picture
