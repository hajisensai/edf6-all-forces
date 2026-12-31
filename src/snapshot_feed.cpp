#include "snapshot_feed.h"
#include "snapshot_capture.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "plugin_log.h"

namespace crew::snapshot::feed {
namespace {
constexpr unsigned call=0x11996B3,original=0x1193D50;
constexpr unsigned char signature[]={0x48,0x8D,0x54,0x24,0x38,0x49,0x8B,0xCE,0xE8,0x98,0xA6,0xFF,0xFF};
enum class InstallState { Pending,Ready,Refused };
InstallState installed=InstallState::Pending;
AfterStep listeners[4]{};
unsigned size=0;
bool sealed=false,active=false,conflict=false;
StepClock clock;
const void* owner=nullptr;
std::uint64_t latest=0;
bool attempted=false,valid=false;
FrameView window{};

void Collect(void* system,std::int64_t end) noexcept {
    const auto tick=edf::At<std::uint32_t>(static_cast<unsigned char*>(system),0xCE0);
    if(attempted && owner==system && latest==tick)return;
    if(attempted && (system!=owner || latest>tick)) {
        Forget();clock.Reset();
    }
    owner=system;attempted=true;valid=false;latest=tick;
    bool restart=false;
    const auto moment=clock.Step(end,restart);
    if(restart)Main().Clear();
    snapshot::Captured result;
    valid=Capture(moment,result);
    if(!valid)Log("PICTURE feed failed tick=%u",tick);
}
using Original=void(__fastcall*)(void*,void*);
void __fastcall StepEnd(void* system,void* step) {
    reinterpret_cast<Original>(image+original)(system,step);
    sealed=true;
    LARGE_INTEGER end;
    QueryPerformanceCounter(&end);
    if(active && system)Collect(system,end.QuadPart);
    for(unsigned i=0;i<size;++i)listeners[i](system,step,end.QuadPart);
}
}  // namespace

bool Install() noexcept {
    if(installed!=InstallState::Pending)return installed==InstallState::Ready;
    installed=InstallState::Refused;
    LARGE_INTEGER f{};
    if(!image || !QueryPerformanceFrequency(&f) || f.QuadPart<=0 ||
       !edf::Matches(image,call-8,signature,sizeof signature))return false;
    clock=StepClock(static_cast<double>(f.QuadPart)*100./5994.);
    bool changed=false;
    if(!edf::RedirectCall(image+call,image+original,reinterpret_cast<void*>(&StepEnd),changed) || !changed)return false;
    installed=InstallState::Ready;
    return true;
}
bool Add(AfterStep fn) noexcept {
    if(!fn || sealed || size>=4 || installed!=InstallState::Ready)return false;
    for(unsigned i=0;i<size;++i)if(listeners[i]==fn)return false;
    listeners[size++]=fn;
    return true;
}

picture::Modes Resolve(picture::Modes requested,picture::Modes ready,bool probe) noexcept {
    const bool refused=probe && picture::Close(requested).poses;
    if(refused && !conflict)Log("PICTURE poses off: SnapshotProbe");
    conflict=refused;
    if(probe)ready.poses=false;
    return picture::Available(requested,ready);
}

bool Select(bool poses,bool probe) noexcept {
    if(!poses || probe || installed!=InstallState::Ready) {
        Reset();
        return false;
    }
    if(!active)active=Listen(true);
    return active;
}
bool Captured(std::uint64_t& tick) noexcept {
    if(!active || !valid)return false;
    tick=latest;
    return true;
}
bool Open(const void* system,std::uint64_t tick,float alpha) noexcept {
    Close();
    if(!active || !valid || system!=owner || tick!=latest)return false;
    window=Main().AcquireLast(tick,alpha);
    return bool(window);
}
const FrameView& View() noexcept { return window; }
void Close() noexcept {
    if(window)Main().Release();
    window={};
}
void Reset() noexcept {
    if(!active)return;  // never touch a probe's independent ownership
    Close();Listen(false);Forget();clock.Reset();
    owner=nullptr;active=false;attempted=false;valid=false;latest=0;
}
}  // namespace crew::snapshot::feed
