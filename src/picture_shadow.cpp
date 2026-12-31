// Same-thread recording. At this stage UI and the simulation still use the
// owning System. Neither the simulation nor another recorder can modify a
// view while we snapshot it. See the recording boundaries in render_record.
#include "picture_shadow_logic.h"
#include "picture_modes.h"
#include "edf_layout.h"
#include "frame_pacing.h"
#include "config.h"
#include "plugin_log.h"
#include <climits>
#include <new>

namespace crew::picture {
namespace {
using detail::Byte;
using ReleaseControl=void(*)(void*);

// A weak lock also pins a temporarily selected lens. Keep the strong
// references to targets and cameras through the render consumer's fence.
// There is one camera, seven target wrappers and a view object per slot.
struct Pins {
    static constexpr unsigned capacity=detail::views*(2+sizeof(detail::targets)/sizeof(detail::targets[0]));
    Byte* owned[capacity]{};
    unsigned count=0;
    bool Take(void* block) noexcept {
        if(!block || count>=capacity || reinterpret_cast<std::uintptr_t>(block)%alignof(void*))return false;
        auto* const control=static_cast<Byte*>(block);
        auto* const uses=reinterpret_cast<volatile long*>(control+8);
        long seen=InterlockedCompareExchange(uses,0,0);
        while(seen>0 && seen<LONG_MAX) {
            const long was=InterlockedCompareExchange(uses,seen+1,seen);
            if(was==seen){owned[count++]=control;return true;}
            seen=was;
        }
        return false;
    }
    void Release() noexcept {
        while(count) {
            auto* const control=owned[--count];
            owned[count]=nullptr;
            if(!InterlockedDecrement(reinterpret_cast<volatile long*>(control+8))) {
                // Exactly the two release paths used by the native view.
                const auto* table=detail::Get<const ReleaseControl*>(control,0);
                table[0](control);
                if(!InterlockedDecrement(reinterpret_cast<volatile long*>(control+12)))table[1](control);
            }
        }
    }
};

struct Storage {
    detail::Frame frame;
    Pins pins;
    bool inFlight=false;
    std::uint64_t submitted=0;
    bool Retire() noexcept {
        if(inFlight) {
            std::uint64_t now=0;
            if(!RenderFencesPassed(now) || now==submitted)return false;
            inFlight=false;
        }
        pins.Release();return true;
    }
};
// Single lazy allocation. In particular a reset must never unmap a
// command's U wrapper or post resource while the render worker owns it.
Storage* storage=nullptr;
thread_local detail::Frame* recording=nullptr;
unsigned unknownCount=0,skipped=0,checks=0,wrong=0;
std::uint64_t checkedAt=0;
std::uintptr_t seen[32]{};
unsigned known=0;

void Skip(Shadow status,std::uintptr_t rva) noexcept {
    ++skipped;
    if(status==Shadow::kUnknownCamera) {
        ++unknownCount;
        for(unsigned i=0;i<known;++i)if(seen[i]==rva)return;
        if(known==sizeof(seen)/sizeof(seen[0]))return;
        seen[known++]=rva;
        Log("PICTURE original view=unknown camera=%llX count=%u",rva,unknownCount);
    } else if(skipped<=3 || !(skipped%300))
        Log("PICTURE original view=unavailable count=%u",skipped);
}
bool Finish() noexcept {
    auto& s=*storage;
    if(!RenderFencesPassed(s.submitted))return false;
    return s.frame.Keep();
}
} // namespace

bool InstallShadow() noexcept {
    std::uint64_t fences=0;
    return image && RenderFencesPassed(fences);
}

void CollectShadow() noexcept {
    if(!storage || recording)return;
    __try {storage->Retire();}
    __except(EXCEPTION_EXECUTE_HANDLER) {Refuse("shadow retirement");}
}

Shadow RefreshShadow(void* system) noexcept {
    if(!system || recording || !image)return Shadow::kBroken;
    if(!storage) {
        storage=new(std::nothrow) Storage;
        if(!storage)return Shadow::kBroken;
    }
    auto& s=*storage;
    Shadow status=Shadow::kBroken;
    __try {
        if(!s.Retire()){Skip(Shadow::kUnavailable,0);return Shadow::kUnavailable;}
        status=s.frame.Read(static_cast<Byte*>(system),reinterpret_cast<std::uintptr_t>(image),s.pins);
        if(status==Shadow::kOk)recording=&s.frame;
        else {
            Skip(status,s.frame.unknown);
            s.frame.Drop();
            s.pins.Release();
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("PICTURE shadow fault while binding");
        s.frame.Drop();status=Shadow::kBroken;
    }
    return status;
}

void* ShadowSystem() noexcept {return recording ? recording->system : nullptr;}
void* RecordSystem() noexcept {
    return recording ? recording->system : image ? detail::Get<Byte*>(image,0x20B2958) : nullptr;
}
const void* CameraId(const void* p) noexcept {return recording ? recording->Identity(p) : p;}
void* ShadowOf(const void* p) noexcept {return recording ? recording->Picture(p) : nullptr;}
void CopyProjectionInputs(void* camera) noexcept {
    if(!recording)return;
    __try {
        if(auto* c=recording->Find(camera)) {
            if(Now().camera)c->projected=true; // every turn already wrote this private projection
            else c->Inputs();
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {Refuse("projection inputs");}
}

void* BindLens(void* camera,void* control) noexcept {
    if(!recording)return camera;
    constexpr unsigned index=detail::views-1;
    auto& c=recording->cameras[index];
    if(c.live) {
        if(c.original!=camera || c.control!=control || c.kind!=detail::trace)return nullptr;
        c.inset=true;return c.object;
    }
    auto* const actual=detail::Frame::Slot(recording->owner,index);
    auto* const copy=detail::Frame::Slot(recording->system,index);
    if(detail::Get<void*>(actual,8) || detail::Get<void*>(actual,16))return nullptr;
    // Ensure has already run on the owner. The copy may now get the
    // rect and resource descriptors, but never its own camera list.
    std::memcpy(copy,actual,detail::slotSize);
    const auto status=recording->Bind(index,static_cast<Byte*>(camera),control,
        reinterpret_cast<std::uintptr_t>(image),storage->pins,true);
    if(status!=Shadow::kOk) {
        // The view can first become eligible during projection zero.
        // Collection is already done and must never be replayed. Leave
        // the real trace camera in the slot for this same-thread view.
        c.Forget();Skip(status,recording->unknown);
        return camera;
    }
    return c.object;
}

void CheckRecord() noexcept {
    if(!recording || !Cfg().debug || Now().camera)return;
    const auto step=WindowStep();
    if(checks && step-checkedAt<60)return;
    unsigned compared=0;
    for(const auto& camera:recording->cameras)if(camera.live && camera.projected && !camera.inset) {
        ++compared;
        if(!camera.Agrees())++wrong;
    }
    if(!compared)return;
    checkedAt=step;checks+=compared;
    Log("PICTURE check record compared=%u wrong=%u refused=%u",checks,wrong,skipped);
}
void AbortShadow() noexcept {
    // The independent window was revoked before any back-half command.
    if(!recording)return;
    recording->Drop();
    recording=nullptr;
    CollectShadow();
}
void KeepShadow() noexcept {
    if(!recording)return;
    storage->inFlight=true;
    bool intact=false;
    __try {
        CheckRecord();
        intact=Finish();
    } __except(EXCEPTION_EXECUTE_HANDLER) {Log("PICTURE shadow fault while finishing");}
    recording=nullptr;
    if(!intact || wrong)Refuse(intact ? "projection input mismatch" : "changed recording ownership");
}
bool KeepMarkerPins(const void* system,std::uint64_t& fence) noexcept {
    if(!storage || recording || !storage->inFlight || !storage->frame.mapped ||
       !system || storage->frame.owner!=system || !RenderFencesPassed(fence))return false;
    // An intervening fence can cover the world but cannot retire this UI.
    storage->submitted=fence;
    return true;
}

void DropShadow() noexcept {
    // Reset can run before a render fence. Release only at an observed
    // completion, never in a wait holding a simulation or visibility lock.
    ResetWindow();
    unknownCount=skipped=checks=wrong=known=0;checkedAt=0;
    if(!storage || recording)return;
    storage->frame.Drop();
    CollectShadow();
}
} // namespace crew::picture
