#include "wheel_probe.h"
#include "wheel_probe_logic.h"
#include "unit_step.h"
#include "unit_stats.h"
#include "step_ab.h"
#include "edf_layout.h"
#include "object_update_mt.h"
#include "objref.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene.h"
#include <memory>
#include <new>

namespace crew {
namespace {
using namespace wheelprobe;
struct Vehicles {
    ObjRef car[kMaxVehicles];
    unsigned count;
};
Vehicles seen{},before{};
unsigned step=0,size=0;
Prepared* current=nullptr;
using Row=unitstep::Output<Prepared>;
std::unique_ptr<Row[]> rows;
Native native{};
OriginShiftHook shift([](const float*) noexcept { ResetWheelProbe(); });
void Rotate() noexcept {
    const unsigned now=SceneStepNow().count;
    if(now==step)return;
    step=now;before=seen;seen.count=0;size=0;current=nullptr;
}
bool HasPlayer(const Byte* vehicle) noexcept {
    const auto seats=SeatCount(vehicle);
    for(unsigned i=0;i<seats;++i)if(AnyPlayerIn(SeatAt(const_cast<Byte*>(vehicle),i)))return true;
    return false;
}
unsigned BeginWheels(const unitstep::StepArg& arg) noexcept {
    if(!stepab::On(stepab::Item::wheels))return 0;
    Rotate();
    size=0;current=nullptr;
    if(arg.remaining || !unitstep::BatchSize(before.count))return 0;
    native.physics=Load<Byte*>(image,0x20B2958);
    if(!native.physics)return 0;
    for(unsigned i=0;i<before.count;++i) {
        const auto& ref=before.car[i];
        const auto* v=static_cast<const Byte*>(ref.obj);
        if(!objref::Exists(ref) || !ref.Is(v) || !Eligible(v,arg.remaining,HasPlayer(v)))continue;
        auto& p=rows[size++].value;
        p.vehicle=v;p.ctrl=ref.ctrl;p.ok=false;
    }
    size=unitstep::BatchSize(size);
    return size;
}
void PrepareItem(unsigned i) noexcept { Prepare(native,rows[i].value); }
void WheelInputs(unitstep::AddInput add) noexcept {
    for(unsigned i=0;i<size;++i) {
        const auto* v=rows[i].value.vehicle;
        add(v,0x1B00);
        const auto count=Load<std::uint64_t>(v,0x1730);
        const auto* wheels=Load<const Byte*>(v,0x1720);
        if(wheels && count<=kMaxWheels)add(wheels,count*0xE0);
    }
}
bool GuardWheel(unsigned i,bool arm) noexcept { return rows[i].Guard(arm); }
void DiscardWheel(unsigned i) noexcept { rows[i].value.ok=false; }

void __fastcall Box(void* collector,void* world,const float* a,const float* b,const float* half) {
    current=nullptr;
    native.box(collector,world,a,b,half);
    Rotate();
    const auto* v=Load<const Byte*>(collector,0x28);
    const auto ref=ObjRef::Of(v);
    Remember(seen.car,seen.count,ref);
    if(!unitstep::Split() || !stepab::On(stepab::Item::wheels) || !native.physics || native.physics+16!=world)return;
    for(unsigned i=0;i<size;++i) {
        auto& p=rows[i].value;
        if(p.vehicle==v && ref.ctrl==p.ctrl) {
            if(p.ok && !HasPlayer(v))current=&p;
            break;
        }
    }
}
template<Id Kind>
void __fastcall Cast(void* world,void* hit,const void* request,const Id* ids,int count) {
    const auto* a=unitstep::Split() && current ? Take(native,*current,Kind,request) : nullptr;
    if(a && unitstats::active)++unitstats::execution.castused;
    if(stepab::Measuring()){++unitstep::adoption.casts;unitstep::adoption.castused+=a!=nullptr;}
    if(a)std::memcpy(static_cast<Byte*>(hit)+8,a->hit+8,0x98);
    else (Kind==1 ? native.shape : native.ray)(world,hit,request,ids,count);
}
void __fastcall Wheels(void* vehicle,const unitstep::StepArg* arg) {
    current=nullptr;
    reinterpret_cast<void(*)(void*,const unitstep::StepArg*)>(image+0x67B560)(vehicle,arg);
    current=nullptr;
}
unsigned Redirect() noexcept {
    void* hooks[]={reinterpret_cast<void*>(&Box),reinterpret_cast<void*>(&Cast<1>),
                   reinterpret_cast<void*>(&Cast<2>),reinterpret_cast<void*>(&Wheels)};
    Byte original[4][5]{},patched[4][5]{};
    unsigned done=0,failed=calls[0].site;
    for(const auto call:calls) {
        auto* site=image+call.site;
        std::memcpy(original[done],site,5);
        bool changed=false;
        const bool ok=edf::RedirectCall(site,image+call.target,hooks[done],changed);
        if(changed){std::memcpy(patched[done],site,5);++done;}
        if(!ok || !changed){failed=call.site;break;}
        failed=0;
    }
    if(!failed && unitstep::Add({"wheels",BeginWheels,PrepareItem,DiscardWheel,WheelInputs,GuardWheel}))return 0;
    while(done) {
        --done;
        if(!edf::PatchCode(image+calls[done].site,patched[done],original[done],5))
            Log("WHEELPROBE rollback failed %X",calls[done].site);
    }
    return failed ? failed : calls[3].site;
}
} // namespace

bool InstallWheelProbe() noexcept {
    if(!image)return false;
    rows.reset(new(std::nothrow) Row[kMaxVehicles]);
    if(!rows)return false;
    native={image,reinterpret_cast<BoxFn>(image+calls[0].target),reinterpret_cast<CastFn>(image+calls[1].target),
            reinterpret_cast<CastFn>(image+calls[2].target),nullptr};
    const auto failed=InstallChecked(image,VerifyObjectQueryGate,Redirect);
    if(failed){Log("WHEELPROBE REFUSED %X",failed);return false;}
    stepab::Ready(stepab::Item::wheels,&Config::unitDecideMT);
    Log("WHEELPROBE installed");
    return true;
}
void ResetWheelProbe() noexcept {
    current=nullptr;size=step=0;seen={};before={};native.physics=nullptr;
}
} // namespace crew
