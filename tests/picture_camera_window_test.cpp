// The production camera listener, with a synthetic System and a real
// SnapshotBuffer. No game is loaded. Hook installation is tested against
// data only; the callback targets below are ordinary fixture functions.
#include "picture_camera.cpp"
#include "fp_view.h"
#include <cstdio>

namespace fixture {
using namespace crew;
using namespace crew::picture;
using camera::Byte;
unsigned checks=0,failed=0,blocked=0,reads=0,patches=0,counted=0;
unsigned nativeTime=0,nativeMarks=0,windows=0;
int control=1,player=2;
bool failPatch=false;
void Check(bool ok,const char* label) {
    ++checks;
    if(!ok){++failed;std::printf("FAIL %s\n",label);}
}
Config config;
Modes modes{true,true,true};
std::uint32_t epoch=1;
std::uint64_t tick=2,fence=1;
float alpha=.5f,clockValue=0,policyEye=0;
void *lastEnv=nullptr,*lastContext=nullptr,*markerSystem=nullptr;
Byte* program=nullptr;
snapshot::FrameView held{};
WindowFn listener=nullptr;
renderrecord::Before checkRecord=nullptr;
alignas(16) Byte original[detail::cameraLimit]{},projection[detail::cameraLimit]{};
alignas(16) Byte system[detail::systemBytes]{},privateSystem[detail::systemBytes]{};
int child=0;
camera::Pair pair;
void __fastcall ClockTarget(void* env,void* rd,float time) {
    ++nativeTime;lastEnv=env;lastContext=rd;clockValue=time;
}
void __fastcall MarkerTarget(void* p) {++nativeMarks;markerSystem=p;}
void HostMarks() {
    image=reinterpret_cast<Byte*>(reinterpret_cast<std::uintptr_t>(&MarkerTarget)-marksFn);
    MarksHook(system);
    image=program;
}
void ClockInput(float t) {
    image=reinterpret_cast<Byte*>(reinterpret_cast<std::uintptr_t>(&ClockTarget)-timeFn);
    TimeHook(&player,&control,t);
    image=program;
}
bool Submit() {
    image=reinterpret_cast<Byte*>(reinterpret_cast<std::uintptr_t>(&ClockTarget)-timeFn);
    const bool sent=SubmitEnvironment();
    image=program;
    return sent;
}
void Row(std::uint64_t step,float time,bool paused) {
    auto& b=snapshot::Main();
    Check(b.Begin(),"write snapshot");
    snapshot::SnapshotWriter w(b);
    auto* p=w.Reserve<snapshot::EnvironmentRow>(snapshot::Section::Environment,1);
    if(!p){Check(false,"environment row allocation");b.Abandon();return;}
    *p={time,unsigned(paused)};
    snapshot::SnapshotHeader h{};
    h.tick=step;h.qpc=static_cast<std::int64_t>(step*100);
    Check(b.Publish(h),"publish snapshot");
}
void Prepare() {
    std::memset(original,0,sizeof original);
    detail::Set(original,0,program+detail::ghost);
    detail::Set(original,0x208,&child);
    detail::Set(original,0x360,&player);
    detail::Set(original,0x24,1.2f);
    auto m=fpview::Identity();
    std::memcpy(pair.prev,m.m,64);
    m.m[12]=4.f;
    std::memcpy(pair.cur,m.m,64);
    pair.prevFov=1.f;pair.curFov=1.2f;pair.havePrev=true;
    std::memcpy(original+camera::worldAt,pair.cur,64);
    std::memcpy(original+camera::marksAt,pair.cur,64);
    detail::Set(system,0x4D8,original);
    detail::Set(system,0x4E0,&control);
    detail::Set(privateSystem,0x4D8,projection);
    detail::Set(privateSystem,0x4E0,&control);
}
void Open(bool fresh) {
    ++windows;++epoch;
    std::memcpy(projection,original,sizeof projection);
    detail::Set(projection,0x360,static_cast<void*>(nullptr));
    detail::Set(projection,0x208,static_cast<void*>(nullptr));
    held=snapshot::Main().AcquireLast(tick,alpha);
    listener(fresh);
}
void End() {
    ++fence;
    FinishCameras();
    Check(held.cur && held.cur->Header().tick==tick,"camera never releases the pose reader");
    held={};snapshot::Main().Release();
}
}
namespace edf {
// No page permissions or code in the test process are changed.
bool Readable(const void* p,std::size_t n,bool) noexcept {return p && n<=0xC20;}
bool Matches(const unsigned char* base,std::size_t at,const unsigned char* cmp,std::size_t n) noexcept {
    return !std::memcmp(base+at,cmp,n);
}
void* AllocateNearThunk(const void*,void* target) noexcept {
    return target ? VirtualAlloc(nullptr,64,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE) : nullptr;
}
bool BuildRedirect(const unsigned char*,std::size_t n,const void* to,Branch which,unsigned char* out) noexcept {
    if(!to || which!=Branch::kCall || n!=5)return false;
    std::memset(out,0xAA,n);return true;
}
bool PatchCode(unsigned char* at,const unsigned char* expected,const unsigned char* to,std::size_t n,
               Claim,const char*) noexcept {
    if(std::memcmp(at,expected,n))return false;
    ++fixture::patches;
    if(fixture::failPatch && fixture::patches==2)return false;
    std::memcpy(at,to,n);return true;
}
}
namespace crew {
unsigned char* image=nullptr;
const Config& Cfg() noexcept {return fixture::config;}
void Log(const char* format,...) noexcept {
    if(std::strstr(format,"check camera"))++fixture::counted;
}
bool RenderFencesPassed(std::uint64_t& count) noexcept {count=fixture::fence;return true;}
float FrameRateAlpha() noexcept {return picture::PictureAlpha(fixture::alpha);}
namespace simlod {
void SeeView(const float* camera,float) noexcept {fixture::policyEye=camera?camera[12]:-1.f;}
}
namespace snapshot::feed {
const FrameView& View() noexcept {++fixture::reads;return fixture::held;}
}
namespace renderrecord {
void SetAfter(Slot s,Before cb) noexcept {
    fixture::Check(s==Slot::kFrameRate && !fixture::checkRecord,"one owner of final validation");
    fixture::checkRecord=cb;
}
}
namespace picture {
const Modes& Now() noexcept {return fixture::modes;}
std::uint32_t Epoch() noexcept {return fixture::epoch;}
std::uint64_t WindowStep() noexcept {return fixture::tick;}
bool AtWindow(WindowFn cb) noexcept {
    if(fixture::listener)return false;
    fixture::listener=cb;return true;
}
void* ShadowSystem() noexcept {return fixture::privateSystem;}
bool KeepMarkerPins(const void* input,std::uint64_t& stamp) noexcept {
    return input==fixture::system && RenderFencesPassed(stamp);
}
const void* CameraId(const void* p) noexcept {return p==fixture::projection?fixture::original:p;}
bool CameraSteps(const void* id,camera::Pair& out) noexcept {
    if(id!=fixture::original)return false;
    out=fixture::pair;return true;
}
void Refuse(const char*) noexcept {++fixture::blocked;ResetCameras();}
}
}

int main() {
    using namespace fixture;
    using namespace crew::picture;
    auto storage=std::make_unique<Byte[]>(environment+16);
    program=image=storage.get();
    auto* m=program+marksCall-7;
    auto* t=program+timeCall-14;
    std::memcpy(m,marksCode,sizeof marksCode);
    Check(!InstallCalls() && patches==0,"wrong clock signature refuses both redirects");
    std::memcpy(t,timeCode,sizeof timeCode);
    m[0]^=1;
    Check(!InstallCalls() && patches==0,"wrong marker signature refuses both redirects");
    m[0]^=1;
    Check(!InstallCalls() && patches==0,"foreign marker reader cannot consume a partial camera");
    detail::Set(program,detail::ghost+5*sizeof(void*),program+ghostDraw);
    failPatch=true;
    Check(!InstallCalls() && patches==3 && !std::memcmp(m,marksCode,sizeof marksCode),
          "failed second redirect restored the first");
    failPatch=false;patches=0;
    Check(InstallCameras() && InstallCameras() && listener && checkRecord && patches==2,"installed once");
    config.debug=true;
    Prepare();
    Row(1,10.f,false);Row(2,11.f,false);
    Open(true);
    Check(policyEye==4.f && reads==1,"simulation gets one unblended view and borrows one lease");
    Check(detail::Get<void*>(projection,0x360)==&player && !detail::Get<void*>(projection,0x208),
          "weapon key on private image without UI list");
    float before[3]{},after[3]{};
    Check(EyePair(original,before,after) && before[0]==0 && after[0]==4.f,"step eyes before projection");
    DrawCameras(alpha);
    const PictureCamera* views=nullptr;
    Check(PictureCameras(&views)==1 && views==CameraOf(original) && views==CameraOf(projection) &&
        views->blended && views->world[12]==2.f,"one image for both keys");
    float eye[3]{};
    Check(PictureEye(original,eye) && eye[0]==2.f && detail::Get<float>(original,0x250)==4.f,"no live writes");
    ClockInput(4.f);
    Check(nativeTime==1 && clockValue==4.f && lastEnv==&player && lastContext==&control &&
          !Submit(),"clock passthrough while application still owns the ring");
    checkRecord();
    HostMarks();
    const auto* alias=detail::Get<Byte*>(static_cast<Byte*>(markerSystem),0x4D8);
    Check(nativeMarks==1 && markerSystem!=fixture::system && alias!=original && alias!=projection &&
          detail::Get<float>(alias,0xB30)==2.f && detail::Get<void*>(alias,0x208)==&child,
          "native marker invocation targets its own retained image");
    End();
    Check(!PictureEye(original,eye) && !CameraOf(original) && !PictureCameras(&views) && !views &&
          counted && !blocked,"fence expires all public views");
    modes.app=true;
    alpha=.25f;
    Open(false);ClockInput(22.f);
    Check(nativeTime==1 && Submit() && !Submit() && nativeTime==2 && clockValue==10.25f,
          "picture clock once per window, simulation did not enqueue a duplicate");
    DrawCameras(alpha);checkRecord();End();
    ++tick;Row(tick,11.f,true);
    Open(true);
    Check(Submit() && nativeTime==2,"paused clock publishes no command");
    DrawCameras(alpha);checkRecord();End();
    modes.app=false;
    alpha=1.f;
    Open(false);DrawCameras(alpha);checkRecord();
    detail::Set(original,0x250,17.f);
    End();
    Check(!blocked,"a legitimate post-record simulation step is not a camera write by the drawing code");
    alpha=.5f;
    Prepare();Open(false);DrawCameras(alpha);
    detail::Set(original,0x24,1.f);
    checkRecord();
    Check(blocked==1 && !CameraOf(original),"live camera change is detected and revokes the address");
    End();
    Prepare();Open(false);DrawCameras(alpha);HostMarks();
    const auto* inFlight=detail::Get<Byte*>(static_cast<Byte*>(markerSystem),0x4D8);
    ResetCameras();
    detail::Set(original,0x250,22.f);
    Open(false);
    Check(blocked==2 && detail::Get<float>(inFlight,0x250)==2.f,"reset cannot recycle in-flight marker storage");
    End();
    Prepare();
    detail::Set(program,detail::ghost+5*sizeof(void*),&control);
    Open(false);
    Check(blocked==3 && !CameraOf(original),"late marker override revokes the camera window");
    End();
    Check(reads+1==windows,"no extra feed acquisitions");
    std::printf("picture camera window: %u checks, %u failures\n",checks,failed);
    return failed?1:0;
}
