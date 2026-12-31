// The picture-in-picture scope's lens view (src/scope_lens.h; docs/re/scope-pip-re.md §4-§5).
#include "step_fresh.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "scene.h"
#include "infantryscope.h"
#include "scope_lens.h"
#include "render_record.h"
#include "picture_shadow.h"
#include "scope_pip.h"
#include "camcorder_logic.h"
#include "memory.h"
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew {
namespace scopelens {
namespace {
// xgs::game::System (*(EDF+0x20B2958)): 4 viewport slots from +0x4D0, kSlot bytes each (docs/re/scope-pip-re.md §4.1).
constexpr std::size_t kSystemRef=0x20B2958;
constexpr std::size_t kSlots=0x4D0,kSlot=0x188;
// Within a slot: +0 the mode, +8 / +0x10 the current camera (weak_ptr), +0x18 / +0x20 its cameras (std::list head,
// count), +0x28 its render targets built, +0x34 the rect {x, y, w, h}, +0x44 / +0x48 the target size, +0xC8 a second
// colour target (the post's history).
constexpr std::size_t kSlotMode=0x0,kSlotCurrent=0x8,kSlotList=0x18,kSlotCount=0x20,kSlotBuilt=0x28,kSlotRect=0x34,
                      kSlotWidth=0x44,kSlotHeight=0x48,kSlotHistory=0xC8;
// The camera (SceneCamera): +0x20 / +0x24 its two FOVs (+0x24 the vertical one the projection reads), +0x28 / +0x2C near
// and far, +0x220 its world matrix (16 floats).
constexpr std::size_t kCamFovBase=0x20,kCamFov=0x24,kCamNear=0x28,kCamFar=0x2C,kCamWorld=0x220;
// MSVC's _Ref_count_base: +8 uses, +0xC weaks; vtable [0] _Destroy, [1] _Delete_this.
constexpr std::size_t kUses=0x8,kWeaks=0xC;
// The renderer's command context (0x2136FF0) and its recording ring (+0x28A8).
constexpr std::size_t kCommands=0x2136FF0,kRing=0x28A8;
// TraceCamera's creation description: its vtable (as stereo_camera 0xACD16 writes it), the followed camera's weak_ptr.
constexpr std::size_t kDescVtable=0x1762178,kDescFollow=0x80,kDescSize=0xA0;
// A Want is the recording's while stamped within stepfresh::kEveryStep steps (step_fresh.h; the camera step stopped
// wanting it). Under the pause menu (explicit: the scope's soldier frame stops, infantryscope.cpp Live) none.
constexpr ULONGLONG kJoinMs=3000;    // a lens camera not in viewport 3's list this long after its creation: refused
using scopepip::kLensViewport;

// The recording's calls (docs/re/scope-pip-re.md §4.3, §5.1): the call site, its callee.
constexpr unsigned kProjectCall=0x1197B50,kProject=0x118DFF0;
constexpr unsigned kPostCall=0x1198742,kPost=0x112C230;            // the full post stage and composite (dl set)
constexpr unsigned kPlainCall=0x1198753,kPlain=0x112C460;          // the simple one (dl clear)
constexpr unsigned kCopyCall=0x1198777,kCopy=0x11B6E20;
constexpr unsigned kHistoryCall=0x119879F,kHistory=0x112C5A0;
constexpr unsigned kModeCall=0x11987BF,kModeTail=0x112A7F0;
constexpr unsigned kSubmitCall=0x119889B,kSubmit=0x111B410;
// Callees the plugin calls itself.
constexpr unsigned kSetViewport=0x1198C40,kSetCamera=0x1193FA0,kFactory=0x82F60,kAlloc=0x51D00,kCommit=0x51D60;

struct Guard { unsigned rva; const unsigned char* bytes; std::size_t size; const char* what; };
// lea rdx,[rdi+504h]; add rdx,r14; mov rcx,rsi; call 0x118DFF0 (the slot's rect, the slot's locked camera)
const unsigned char kProjectCode[]={0x48,0x8D,0x97,0x04,0x05,0x00,0x00,0x49,0x03,0xD6,0x48,0x8B,0xCE,0xE8,0x9B,0x64,0xFF,0xFF};
// mov r8,rsi; lea rcx,[0x2139A90]; call 0x112C230
const unsigned char kPostCode[]={0x4C,0x8B,0xC6,0x48,0x8D,0x0D,0x4E,0x13,0xFA,0x00,0xE8,0xE9,0x3A,0xF9,0xFF};
// mov r8,r14; lea rcx,[0x2139A90]; call 0x112C460
const unsigned char kPlainCode[]={0x4D,0x8B,0xC6,0x48,0x8D,0x0D,0x3D,0x13,0xFA,0x00,0xE8,0x08,0x3D,0xF9,0xFF};
// lea r9,[0x2139A90]; mov r8,rsi; lea rdx,[0x2136FF0]; mov rcx,[0x20B2FE8]; call 0x11B6E20
const unsigned char kCopyCode[]={0x4C,0x8D,0x0D,0x2A,0x13,0xFA,0x00,0x4C,0x8B,0xC6,0x48,0x8D,0x15,0x80,0xE8,0xF9,0x00,0x48,0x8B,
                                 0x0D,0x71,0xA8,0xF1,0x00,0xE8,0xA4,0xE6,0x01,0x00};
// mov r9,r14; mov r8,rsi; lea rdx,[0x2136FF0]; lea rcx,[0x2139A90]; call 0x112C5A0
const unsigned char kHistoryCode[]={0x4D,0x8B,0xCE,0x4C,0x8B,0xC6,0x48,0x8D,0x15,0x58,0xE8,0xF9,0x00,0x48,0x8D,0x0D,0xF1,0x12,
                                    0xFA,0x00,0xE8,0xFC,0x3D,0xF9,0xFF};
// mov r8,r14; lea rdx,[0x2136FF0]; lea rcx,[0x2139A90]; call 0x112A7F0
const unsigned char kModeCode[]={0x4D,0x8B,0xC6,0x48,0x8D,0x15,0x38,0xE8,0xF9,0x00,0x48,0x8D,0x0D,0xD1,0x12,0xFA,0x00,0xE8,0x2C,
                                 0x20,0xF9,0xFF};
// lea rcx,[0x2136FF0]; call 0x111B410 (after the slot loop's cmp r12d,4 / jne)
const unsigned char kSubmitCode[]={0x48,0x8D,0x0D,0x55,0xE7,0xF9,0x00,0xE8,0x70,0x2B,0xF8,0xFF};
const unsigned char kSetViewportCode[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x41,0x0F,0x10,0x00,0x45,0x8B,0x48,0x0C,0x48,0x8B,0xD9,0x45,
                                        0x8B,0x50,0x08,0x48,0x81,0xC1};
const unsigned char kSetCameraCode[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x54,0x24,0x10,0x57,0x41,0x56,
                                      0x41,0x57,0x48,0x83,0xEC,0x30};
const unsigned char kFactoryCode[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7C,0x24,0x18,0x41,0x56,0x48,
                                    0x83,0xEC,0x40,0x4C,0x8B,0xF2};
// The factory's new 0x360 (a TraceCamera), its constructor 0x1051F0, its AddCamera 0x1195990.
const unsigned char kFactoryNewCode[]={0xB9,0x60,0x03,0x00,0x00,0xE8,0xCC,0x55,0x25,0x01};
const unsigned char kFactoryCtorCode[]={0x48,0x8B,0xD3,0x48,0x8B,0xC8,0xE8,0xF5,0x21,0x08,0x00};
const unsigned char kFactoryAddCode[]={0x48,0x8D,0x54,0x24,0x30,0x48,0x8B,0xCF,0xE8,0x78,0x29,0x11,0x01};
// TraceCamera's constructor copies desc+0x80 / +0x88 (the followed camera's weak_ptr, weaks +1) to +0x350 / +0x358.
const unsigned char kFollowCode[]={0x48,0x8B,0x87,0x88,0x00,0x00,0x00,0x48,0x85,0xC0,0x74,0x0E,0x48,0x8B,0x8F,0x80,0x00,0x00,
                                   0x00,0xF0,0xFF,0x40,0x0C,0x48,0x8B,0xD0,0x48,0x89,0x8B,0x50,0x03,0x00,0x00};
// stereo_camera's description vtable: lea rax,[0x1762178]
const unsigned char kDescVtableCode[]={0x48,0x8D,0x05,0x5B,0x54,0x6B,0x01};
const unsigned char kAllocCode[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x8B,0x41,0x48,0x8B,0xFA,0x48};
const unsigned char kCommitCode[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x01,0x51,0x50,0x33,0xFF,0x8B};
// The render thread's dispatcher: fn = one unit read; if(!fn) done; fn(context+0x140, reader).
const unsigned char kDispatchCode[]={0xE8,0x52,0x65,0xF3,0xFE,0xBA,0x01,0x00,0x00,0x00,0x48,0x8B,0xCB,0x48,0x8B,0x38,0xE8,0xB2,
                                     0x65,0xF3,0xFE,0x48,0x85,0xFF,0x74,0x2A,0x48,0x8B,0xD3,0x48,0x8B,0xCE,0xFF,0xD7};
const Guard kGuards[]={
    {kProjectCall-13,kProjectCode,sizeof(kProjectCode),"projection call"},
    {kPostCall-10,kPostCode,sizeof(kPostCode),"post call"},
    {kPlainCall-10,kPlainCode,sizeof(kPlainCode),"plain post call"},
    {kCopyCall-24,kCopyCode,sizeof(kCopyCode),"copy call"},
    {kHistoryCall-20,kHistoryCode,sizeof(kHistoryCode),"history call"},
    {kModeCall-17,kModeCode,sizeof(kModeCode),"mode 3 call"},
    {kSubmitCall-7,kSubmitCode,sizeof(kSubmitCode),"submit call"},
    {kSetViewport,kSetViewportCode,sizeof(kSetViewportCode),"set viewport"},
    {kSetCamera,kSetCameraCode,sizeof(kSetCameraCode),"set camera"},
    {kFactory,kFactoryCode,sizeof(kFactoryCode),"camera factory"},
    {0x82FDA,kFactoryNewCode,sizeof(kFactoryNewCode),"factory new"},
    {0x82FF0,kFactoryCtorCode,sizeof(kFactoryCtorCode),"factory constructor"},
    {0x8300B,kFactoryAddCode,sizeof(kFactoryAddCode),"factory add"},
    {0x10522C,kFollowCode,sizeof(kFollowCode),"trace camera follow"},
    {0xACD16,kDescVtableCode,sizeof(kDescVtableCode),"description vtable"},
    {kAlloc,kAllocCode,sizeof(kAllocCode),"ring alloc"},
    {kCommit,kCommitCode,sizeof(kCommitCode),"ring commit"},
    {0x111B939,kDispatchCode,sizeof(kDispatchCode),"dispatcher"},
};

using ProjectFn=void(__fastcall*)(void* camera,const int* rect);
using TailFn=void(__fastcall*)(void*,void*,void*,void*);
using SubmitFn=void(__fastcall*)(void* commands);
using SetViewportFn=void(__fastcall*)(void* system,unsigned slot,const int* rect);
using SetCameraFn=void(__fastcall*)(void* slot,void* weak);
using FactoryFn=void(__fastcall*)(void* system,void* out,unsigned slot,const float* world,void* desc);
using AllocFn=void*(__fastcall*)(void* ring,int units);
using CommitFn=void(__fastcall*)(void* ring,int units);
using ControlFn=void(__fastcall*)(void* control);

// The native entries (set by Install; tests set stand-ins).
unsigned char* const* systemRef=nullptr;
void* commands=nullptr;
ProjectFn project=nullptr;
// The projection call's other user (frame_rate_view.cpp, the camera's interpolation): called first, on every viewport.
BeforeProjectFn beforeProject=nullptr;
bool projectHooked=false;
enum Tail : unsigned { post,plain,copy,history,modeTail,kTails };
TailFn tails[kTails]{};
SubmitFn submit=nullptr;
SetViewportFn setViewport=nullptr;
SetCameraFn setCamera=nullptr;
FactoryFn factory=nullptr;
AllocFn alloc=nullptr;
CommitFn commit=nullptr;
const void* descVtable=nullptr;
std::atomic<bool> installed{false};

// Any thread.
std::atomic<const void*> wantCamera{nullptr};
std::atomic<float> wantFov{0.0f};
std::atomic<stepfresh::Step> wantAt{0};
std::atomic<bool> refused{false};
std::atomic<int> side{0};
// The camcorder's picture-in-picture (camcorder.cpp, WantPip): under pipLock.
struct PipWant { float world[16]; float fov; float share[4]; stepfresh::Step at; bool on; };
PipWant pipWant{};
SRWLOCK pipLock=SRWLOCK_INIT;
std::atomic<bool> pipShown{false};
PipBeforeHudFn beforeHud=nullptr;   // installed once at load

// Game thread only (the camera step, the recording, the mission's reset).
struct Weak { void* object; void* control; };
Weak lens{};                 // the lens camera: the plugin's weak_ptr (viewport 3's list owns it)
ULONGLONG createdAt=0;
bool readyLogged=false;
// This recording (0x11978D0): the slot being recorded, whether the lens is armed, viewport 0's camera and the lens's
// field, whether viewport 3 records the lens camera, whether the lens command went in.
int slotNow=-1;
bool armed=false,lensSlot=false,commandIn=false;
// This recording renders the camcorder's picture-in-picture through viewport 3 instead (the lens not wanted): its view.
bool pipArmed=false;
PipWant pipNow{};
unsigned char* mainCamera=nullptr;
float lensFov=0.0f;
// Whether the last recording rendered the lens view (armed, viewport 3 recorded the lens camera) at side lensLastSide:
// its world colour is what this recording's lens command draws (docs/re/scope-pip-re.md §5.3).
bool lensLast=false;
int lensLastSide=0;

unsigned char* System() noexcept {
    return systemRef ? *systemRef : nullptr;
}
// V+34 is relative to the current recording's System. Device creation
// and camera-list membership, in contrast, belong to the true owner.
unsigned char* Recording() noexcept {
    auto* const copy=static_cast<unsigned char*>(picture::ShadowSystem());
    return copy ? copy : System();
}
unsigned char* Slot(unsigned char* system,unsigned i) noexcept { return system+kSlots+i*kSlot; }
// The slot whose rect `rect` is (0x1197B43: system+0x504+i*0x188), else -1.
int SlotOf(unsigned char* system,const int* rect) noexcept {
    if(!system || !rect)return -1;
    const auto offset=reinterpret_cast<std::uintptr_t>(rect)-reinterpret_cast<std::uintptr_t>(system+kSlots+kSlotRect);
    if(offset%kSlot)return -1;
    const auto i=offset/static_cast<std::ptrdiff_t>(kSlot);
    return i<4 ? static_cast<int>(i) : -1;
}
void* CurrentOf(unsigned char* slot) noexcept { return At<void*>(slot,kSlotCurrent); }
long Uses(void* control) noexcept { return control ? *reinterpret_cast<volatile long*>(static_cast<unsigned char*>(control)+kUses) : 0; }
void Drop(Weak& w) noexcept {
    if(w.control) {
        auto c=static_cast<unsigned char*>(w.control);
        if(InterlockedDecrement(reinterpret_cast<volatile long*>(c+kWeaks))==0)
            reinterpret_cast<ControlFn>(At<void* const*>(c,0)[1])(c);
    }
    w=Weak{};
}
// 0x1193FA0(slot, weak_ptr by value): the callee releases its argument, so it gets a copy of its own.
void SetCurrent(unsigned char* slot,const Weak& w) noexcept {
    alignas(16) Weak copy=w;
    if(copy.control)InterlockedIncrement(reinterpret_cast<volatile long*>(static_cast<unsigned char*>(copy.control)+kWeaks));
    setCamera(slot,&copy);
}
void Refuse(const char* why) noexcept {
    if(!refused.exchange(true,std::memory_order_acq_rel))
        Log("INFANTRYSCOPE viewport 3 cannot be used (%s): no lens view (the whole screen zooms, InfantryScope=1's picture) and "
            "no camera picture-in-picture this mission",why);
}
bool LensCurrent(unsigned char* system) noexcept {
    return system && lens.object && picture::CameraId(CurrentOf(Slot(system,kLensViewport)))==lens.object;
}
bool SelectLens(unsigned char* system) noexcept {
    auto* const slot=Slot(system,kLensViewport);
    void* const alias=picture::BindLens(lens.object,lens.control);
    if(!alias)return false;
    if(!LensCurrent(system)) {
        // 1193FA0 can call the camera's activation method. It must
        // still see the original camera and its actual weak owner.
        SetCurrent(slot,lens);
        if(alias!=lens.object)Put<void*>(slot,kSlotCurrent,alias);
    }
    return true;
}
void TakeOff(unsigned char* system) noexcept {
    if(!LensCurrent(system))return;
    auto* const slot=Slot(system,kLensViewport);
    auto* const owner=System();
    if(system!=owner && LensCurrent(owner)) {
        // The stock join made the real lens current before binding.
        // The shadow borrowed that weak reference, so release it once
        // from the owning slot and clear the non-owning alias only.
        SetCurrent(Slot(owner,kLensViewport),Weak{});
        Put<Weak>(slot,kSlotCurrent,Weak{});
    } else {
        if(system!=owner)Put<void*>(slot,kSlotCurrent,lens.object);
        SetCurrent(slot,Weak{});
    }
}
bool RectIs(const unsigned char* slot,const int* rect) noexcept {
    return std::memcmp(slot+kSlotRect,rect,4*sizeof(int))==0;
}

// Viewport 3's camera there and its targets built for `rect` (the lens: S x S off the main view's bottom right; the
// camcorder's picture-in-picture: its place on the screen): true. Creates it (once a mission, while viewport 3 is free
// and the screen is not split) or resizes the viewport; false until the engine's next update took it in.
bool Ensure(unsigned char* system,const int* rect,const Weak& follow) noexcept {
    if(lens.control && Uses(lens.control)==0)Drop(lens);   // the mission's cameras went (0x11956C0)
    unsigned char* const v=Slot(system,kLensViewport);
    const ULONGLONG now=GetTickCount64();
    if(!lens.object) {
        for(unsigned i=1;i<kLensViewport;++i)if(CurrentOf(Slot(system,i))){Refuse("a split screen");return false;}
        if(At<std::uint64_t>(v,kSlotCount) || CurrentOf(v) || At<int>(v,kSlotMode)!=0){Refuse("viewport 3 is in use");return false;}
        if(!follow.object || !follow.control)return false;
        setViewport(system,kLensViewport,rect);
        alignas(16) float world[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        alignas(16) unsigned char desc[kDescSize]{};
        std::memcpy(desc,&descVtable,sizeof(descVtable));
        std::memcpy(desc+kDescFollow,&follow,sizeof(follow));   // the constructor takes its own weak reference
        Weak out{};
        factory(system,&out,kLensViewport,world,desc);
        if(!out.object){Drop(out);Refuse("the camera factory made none");return false;}
        lens=out;createdAt=now;readyLogged=false;
        Log("INFANTRYSCOPE viewport 3 camera created: viewport %u, %dx%d",kLensViewport,rect[2],rect[3]);
        return false;
    }
    const auto count=At<std::uint64_t>(v,kSlotCount);
    const auto head=At<unsigned char*>(v,kSlotList);
    const auto first=head ? At<unsigned char*>(head,0) : nullptr;
    const void* firstCamera=count && first ? At<void*>(first,0x10) : nullptr;
    if(count==0) {
        if(now-createdAt>kJoinMs)Refuse("the camera never joined viewport 3");
        return false;
    }
    if(count!=1 || firstCamera!=lens.object){Refuse("viewport 3 is in use");return false;}
    if(!RectIs(v,rect)){setViewport(system,kLensViewport,rect);readyLogged=false;return false;}
    if(!At<void*>(v,kSlotBuilt))return false;
    if(!readyLogged) {
        readyLogged=true;
        Log("INFANTRYSCOPE viewport 3 ready: viewport %u %dx%d at %d,%d, main %dx%d, taa=%d",kLensViewport,rect[2],rect[3],rect[0],rect[1],
            At<int>(Slot(system,0),kSlotWidth),At<int>(Slot(system,0),kSlotHeight),Slot(system,0)[kSlotHistory]);
    }
    return true;
}

// The camcorder's picture-in-picture, when the lens is not wanted: armed (viewport 3 renders the camcorder's view at its
// place on the screen, its tail recorded as a split screen's second viewport's) or not.
bool ArmPip(unsigned char* system,const Weak& follow) noexcept {
    AcquireSRWLockShared(&pipLock);
    pipNow=pipWant;
    ReleaseSRWLockShared(&pipLock);
    if(!pipNow.on || !stepfresh::Fresh(pipNow.at) || GamePaused() || !(pipNow.fov>0.0f))return false;
    // A second local player may have joined after the inset was created. Never overlay their HUD.
    for(unsigned i=1;i<kLensViewport;++i)if(CurrentOf(Slot(system,i)))return false;
    unsigned char* const main=Slot(system,0);
    const int w=At<int>(main,kSlotWidth),h=At<int>(main,kSlotHeight);
    const int* const mainRect=reinterpret_cast<const int*>(main+kSlotRect);
    int rect[4];
    if(!camcorder::PixelRect(camcorder::Share{pipNow.share[0],pipNow.share[1],pipNow.share[2],pipNow.share[3]},w,h,rect))return false;
    rect[0]+=mainRect[0];rect[1]+=mainRect[1];
    if(!Ensure(System(),rect,follow) || !SelectLens(system))return false;
    pipArmed=true;
    return true;
}

// Viewport 0's projection: whether this recording renders the lens (or else the camcorder's picture-in-picture).
void ArmFor(unsigned char* system,unsigned char* camera) noexcept {
    mainCamera=camera;
    const float scopeFov=wantFov.load(std::memory_order_acquire);
    const bool want=installed.load(std::memory_order_acquire) && !refused.load(std::memory_order_acquire) &&
                    camera && wantCamera.load(std::memory_order_acquire)==picture::CameraId(camera) &&
                    stepfresh::Fresh(wantAt.load(std::memory_order_acquire)) && !GamePaused() && scopeFov>0.0f;
    unsigned char* const main=Slot(system,0);
    const float w=static_cast<float>(At<int>(main,kSlotWidth)),h=static_cast<float>(At<int>(main,kSlotHeight));
    const float r=scopepip::LensRadius(w,h);
    const int s=scopepip::LensViewSide(r);
    auto* const source=Slot(System(),0);
    const Weak follow{At<void*>(source,kSlotCurrent),At<void*>(source,kSlotCurrent+8)};
    // The frame wider than the scope (the camera step left it unmagnified): a lens to draw. The stock zoom's frame: none.
    const bool wide=scopepip::Magnification(scopepip::YScale(At<float>(camera,kCamFov)),scopeFov)>=scopepip::kLeast;
    const bool lensWanted=want && w>0.0f && h>0.0f && s>0 && wide;
    if(!lensWanted) {
        if(installed.load(std::memory_order_acquire) && !refused.load(std::memory_order_acquire) && ArmPip(system,follow))return;
        TakeOff(system);return;
    }
    const int rect[4]={At<int>(main,kSlotWidth),At<int>(main,kSlotHeight),s,s};
    if(!Ensure(System(),rect,follow)){TakeOff(system);return;}
    lensFov=scopepip::LensViewFov(h,r,scopeFov);
    if(!(lensFov>0.0f)){TakeOff(system);return;}
    if(!SelectLens(system)){TakeOff(system);return;}
    armed=true;
    side.store(s,std::memory_order_release);
}
// Viewport 3's projection, the lens camera: viewport 0's camera's view, the lens's field.
void Aim(unsigned char* camera) noexcept {
    std::memcpy(camera+kCamWorld,mainCamera+kCamWorld,16*sizeof(float));
    Put<float>(camera,kCamFovBase,At<float>(mainCamera,kCamFovBase));
    Put<float>(camera,kCamNear,At<float>(mainCamera,kCamNear));
    Put<float>(camera,kCamFar,At<float>(mainCamera,kCamFar));
    Put<float>(camera,kCamFov,lensFov);
}

// Viewport 3's projection, the camcorder's picture-in-picture: its own view and field, viewport 0's near / far.
void AimPip(unsigned char* camera) noexcept {
    std::memcpy(camera+kCamWorld,pipNow.world,16*sizeof(float));
    Put<float>(camera,kCamFovBase,At<float>(mainCamera,kCamFovBase));
    Put<float>(camera,kCamNear,At<float>(mainCamera,kCamNear));
    Put<float>(camera,kCamFar,At<float>(mainCamera,kCamFar));
    Put<float>(camera,kCamFov,pipNow.fov);
}

void Forget() noexcept {
    slotNow=-1;armed=false;lensSlot=false;commandIn=false;mainCamera=nullptr;pipArmed=false;
}

void __fastcall LensCommand(void* native,void*) {
    __try {
        InfantryScopeLensCommand(native ? At<ID3D11DeviceContext*>(native,8) : nullptr);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
// Same one-unit command as the lens. The native renderer owns its swap chain at +0x90
// (perf_probe.cpp SwapChain); the render thread borrows it only while this command executes.
void __fastcall PipCommand(void* native,void*) {
    float share[4];
    AcquireSRWLockShared(&pipLock);
    const bool show=pipWant.on && pipShown.load(std::memory_order_acquire);
    std::memcpy(share,pipWant.share,sizeof(share));
    ReleaseSRWLockShared(&pipLock);
    if(!show || !native || !beforeHud || GamePaused())return;
    __try {
        beforeHud(At<void*>(commands,0x90),At<ID3D11DeviceContext*>(native,8),share);
    } __except(EXCEPTION_EXECUTE_HANDLER) { Log("CAMERA inset unavailable before HUD"); }
}
using RenderCommandFn=void(__fastcall*)(void*,void*);
void RecordCommand(RenderCommandFn fn) noexcept {
    void* const ring=static_cast<unsigned char*>(commands)+kRing;
    void** unit=static_cast<void**>(alloc(ring,1));
    std::memcpy(unit,&fn,sizeof(fn));
    commit(ring,1);
}

void __fastcall ProjectHook(void* camera,const int* rect) {
    if(beforeProject)beforeProject(camera,rect);
    if(!installed.load(std::memory_order_relaxed)){project(camera,rect);return;}
    alignas(16) int localRect[4]{};
    __try {
        unsigned char* const system=Recording();
        const int i=SlotOf(system,rect);
        slotNow=i;
        if(i==0){Forget();slotNow=0;ArmFor(system,static_cast<unsigned char*>(camera));}
        else if(i==static_cast<int>(kLensViewport) && lens.object && picture::CameraId(camera)==lens.object) {
            lensSlot=true;
            if(pipArmed && mainCamera)AimPip(static_cast<unsigned char*>(camera));   // its own place on the screen
            else {
                if(armed && mainCamera)Aim(static_cast<unsigned char*>(camera));
                // The square render texture uses local coordinates. The slot's screen rectangle sits outside the main
                // viewport, so native screen-space resolves cannot paint over the main view.
                localRect[2]=rect[2];localRect[3]=rect[3];rect=localRect;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { armed=false;pipArmed=false; }
    project(camera,rect);
}

void OnTail(Tail t,void* a,void* b,void* c,void* d) noexcept {
    // The lens view never reaches the screen: none of its tail is recorded. The camcorder's picture-in-picture does: its
    // tail is recorded where the engine records it, right after its own world, as a split screen's second viewport's
    // (post stage and composite into its rectangle on the screen).
    if(slotNow==static_cast<int>(kLensViewport) && lensSlot && !pipArmed)return;
    // Viewport 0's tail stays where the engine records it, right after its own world (every renderer state it reads is
    // viewport 0's, as in a split screen). Armed, and the last recording rendered the lens at this side: the lens command
    // goes in first, drawing that lens view's world colour into viewport 0's before its post stage.
    if(slotNow==0 && armed && !commandIn && lensLast && lensLastSide==Side()){commandIn=true;RecordCommand(&LensCommand);}
    tails[t](a,b,c,d);
}
template<Tail T> void __fastcall TailHook(void* a,void* b,void* c,void* d) {
    __try { OnTail(T,a,b,c,d); } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall SubmitHook(void* commandContext) {
    if(renderrecord::FrontHalf()){submit(commandContext);return;}
    __try {
        lensLast=armed && lensSlot;lensLastSide=lensLast ? Side() : 0;
        const bool show=pipArmed && lensSlot;
        pipShown.store(show,std::memory_order_release);
        if(show && beforeHud)RecordCommand(&PipCommand);
        if(unsigned char* const system=Recording())TakeOff(system);
        Forget();
    } __except(EXCEPTION_EXECUTE_HANDLER) { pipShown.store(false,std::memory_order_release);lensLast=false;Forget(); }
    submit(commandContext);
}
}  // namespace

// The projection call 0x1197B50 is redirected once, by whichever of the lens view and the camera's interpolation comes
// first; the hook passes through to the native projection until the lens view is installed.
bool HookProject() noexcept {
    if(projectHooked)return true;
    if(!Matches(kProjectCall-13,kProjectCode,sizeof(kProjectCode)))return false;
    systemRef=reinterpret_cast<unsigned char* const*>(image+kSystemRef);
    project=reinterpret_cast<ProjectFn>(image+kProject);
    bool changed=false;
    projectHooked=RedirectCall(image+kProjectCall,image+kProject,reinterpret_cast<void*>(&ProjectHook),changed);
    return projectHooked;
}

bool SetBeforeProject(BeforeProjectFn fn) noexcept {
    if(!HookProject())return false;
    beforeProject=fn;
    return true;
}

static bool LensGuardsMatch() noexcept {
    for(const Guard& g:kGuards) {
        // render_record may already own this call through HookProject. Its native displacement was checked
        // on the first installation; the surrounding instructions still have to agree.
        const std::size_t size=projectHooked && g.rva==kProjectCall-13 ? g.size-5 : g.size;
        if(!Matches(g.rva,g.bytes,size)) {
            Log("INFANTRYSCOPE the lens view's %s (0x%X) is not where docs/re/scope-pip-re.md has it: no lens view",g.what,g.rva);
            return false;
        }
    }
    return true;
}

bool Install() noexcept {
    if(installed.load(std::memory_order_acquire))return true;
    if(!LensGuardsMatch())return false;
    systemRef=reinterpret_cast<unsigned char* const*>(image+kSystemRef);
    commands=image+kCommands;
    project=reinterpret_cast<ProjectFn>(image+kProject);
    tails[post]=reinterpret_cast<TailFn>(image+kPost);
    tails[plain]=reinterpret_cast<TailFn>(image+kPlain);
    tails[copy]=reinterpret_cast<TailFn>(image+kCopy);
    tails[history]=reinterpret_cast<TailFn>(image+kHistory);
    tails[modeTail]=reinterpret_cast<TailFn>(image+kModeTail);
    submit=reinterpret_cast<SubmitFn>(image+kSubmit);
    setViewport=reinterpret_cast<SetViewportFn>(image+kSetViewport);
    setCamera=reinterpret_cast<SetCameraFn>(image+kSetCamera);
    factory=reinterpret_cast<FactoryFn>(image+kFactory);
    alloc=reinterpret_cast<AllocFn>(image+kAlloc);
    commit=reinterpret_cast<CommitFn>(image+kCommit);
    descVtable=image+kDescVtable;
    // Every redirect passes through until `installed`: one that fails leaves the others inert.
    bool changed=false;
    const bool ok=HookProject() &&
        RedirectCall(image+kPostCall,image+kPost,reinterpret_cast<void*>(&TailHook<post>),changed) &&
        RedirectCall(image+kPlainCall,image+kPlain,reinterpret_cast<void*>(&TailHook<plain>),changed) &&
        RedirectCall(image+kCopyCall,image+kCopy,reinterpret_cast<void*>(&TailHook<copy>),changed) &&
        RedirectCall(image+kHistoryCall,image+kHistory,reinterpret_cast<void*>(&TailHook<history>),changed) &&
        RedirectCall(image+kModeCall,image+kModeTail,reinterpret_cast<void*>(&TailHook<modeTail>),changed) &&
        RedirectCall(image+kSubmitCall,image+kSubmit,reinterpret_cast<void*>(&SubmitHook),changed);
    if(!ok){Log("INFANTRYSCOPE the render recording's calls could not be redirected: no lens view");return false;}
    installed.store(true,std::memory_order_release);
    return true;
}
bool Installed() noexcept { return installed.load(std::memory_order_acquire); }

void Want(const void* camera,float scopeFov) noexcept {
    wantFov.store(scopeFov,std::memory_order_release);
    wantAt.store(stepfresh::Now(),std::memory_order_release);
    wantCamera.store(camera,std::memory_order_release);
}
bool Refused() noexcept { return refused.load(std::memory_order_acquire); }

void WantPip(const float* world,float fov,const float* share) noexcept {
    AcquireSRWLockExclusive(&pipLock);
    if(pipWant.on && (!world || !share || std::memcmp(share,pipWant.share,sizeof(pipWant.share))!=0))
        pipShown.store(false,std::memory_order_release);   // no stale reservation between input and the next submit
    if(world && share) {
        std::memcpy(pipWant.world,world,sizeof(pipWant.world));
        pipWant.fov=fov;std::memcpy(pipWant.share,share,sizeof(pipWant.share));
        pipWant.at=stepfresh::Now();pipWant.on=true;
    } else pipWant.on=false;
    ReleaseSRWLockExclusive(&pipLock);
}
void SetPipBeforeHud(PipBeforeHudFn fn) noexcept { beforeHud=fn; }
bool PipShown() noexcept { return pipShown.load(std::memory_order_acquire); }
int Side() noexcept { return side.load(std::memory_order_acquire); }

void Reset() noexcept {
    __try { Drop(lens); } __except(EXCEPTION_EXECUTE_HANDLER) { lens=Weak{}; }
    readyLogged=false;createdAt=0;lensLast=false;lensLastSide=0;
    wantCamera.store(nullptr,std::memory_order_release);
    refused.store(false,std::memory_order_release);
    side.store(0,std::memory_order_release);
    WantPip(nullptr,0.0f,nullptr);
    pipShown.store(false,std::memory_order_release);
}
}  // namespace scopelens
}  // namespace crew
