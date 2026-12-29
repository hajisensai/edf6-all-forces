// Marked MovingFortress shots only. The game still owns the round,
// collision, effect and damage. The plugin shares the host's plane samples.
#include "fortress_aa.h"
#include "fortress_aa_logic.h"
#include "edf_layout.h"
#include "origin_shift.h"
#include "heli.h"
#include "plugin_log.h"
#include "plugin_body.h"
#include "aircraft_class.h"
#include "plugin_net.h"
#include "step_fresh.h"
#include <Windows.h>
#include <atomic>

namespace crew {
namespace {
using fortaa::Sky;
using fortaa::Plane;
struct Snapshot { Sky sky{}; stepfresh::Step step=0; };
struct Samples {
    Sky sky{};
    const void* controls[fortaa::kSlots]{};
    stepfresh::Step step=0;
};
Samples previous;
Snapshot published;
SRWLOCK skyLock=SRWLOCK_INIT;
std::atomic<stepfresh::Step> lastShot{0};
stepfresh::Step sent=0;
// The room's origin moved: the last step's aircraft (their motion is measured from it) and the published ones with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(unsigned i=0;i<previous.sky.count;++i)AddOffset(previous.sky.planes[i].pos,off);
    AcquireSRWLockExclusive(&skyLock);
    for(unsigned i=0;i<published.sky.count;++i)AddOffset(published.sky.planes[i].pos,off);
    ReleaseSRWLockExclusive(&skyLock);
});

void Publish(const Snapshot& s) noexcept {
    AcquireSRWLockExclusive(&skyLock);
    published=s;
    ReleaseSRWLockExclusive(&skyLock);
}

void Sample(void* context,const void* object,const float* aim) noexcept {
    auto& next=*static_cast<Samples*>(context);
    if(next.sky.count==fortaa::kSlots || !object || !aim || (!IsHelicopter(object) && !aircraft::Dedicated(object)))return;
    const auto kind=BodyOf(object);
    if(kind!=PluginBody::none && kind!=PluginBody::jet && kind!=PluginBody::playerJet)return;
    const auto ctrl=At<const void*>(object,kSelfCtrl);
    if(!ctrl || !std::isfinite(aim[0]+aim[1]+aim[2]))return;
    for(unsigned i=0;i<next.sky.count;++i)if(next.controls[i]==ctrl)return;
    Plane& p=next.sky.planes[next.sky.count];
    next.controls[next.sky.count++]=ctrl;
    std::memcpy(p.pos,aim,sizeof(p.pos));
    if(previous.step+1!=next.step)return;
    for(unsigned i=0;i<previous.sky.count;++i)if(previous.controls[i]==ctrl) {
        for(int k=0;k<3;++k)p.delta[k]=p.pos[k]-previous.sky.planes[i].pos[k];
        if(fortaa::LengthSq(p.delta)>256.f)std::memset(p.delta,0,sizeof(p.delta));
        break;
    }
}

bool Receive(std::uint32_t peer,const char*,const void* data,std::size_t size,std::uint64_t) noexcept {
    if(!plugin_net::Ready() || plugin_net::Host() || peer!=plugin_net::HostPeer())return true;
    Snapshot s{};
    if(fortaa::Decode(s.sky,data,size)){s.step=stepfresh::Now();Publish(s);}
    return true;
}

// BeamBullet01 and PlasmaBullet01 both tick the standard core at +0x140.
// 0x235D50 and the expiry path are shared with missile.cpp and barrage.cpp.
constexpr unsigned kTable[]={0x179F818,0x17A0BC0}, kTick[]={0x24D670,0x25CCD0};
constexpr unsigned kCore=0x140,kMarker=kCore+0xA34,kPos=kCore+0xB80,kMotion=kCore+0xB90;
constexpr unsigned kFlags=kCore+0xAF4,kAge=kCore+0xAF8,kLife=kCore+0xA08;
using TickFn=void(__fastcall*)(void*,void*,void*,void*);
void Adjust(unsigned char* b) noexcept {
    if(At<std::uint32_t>(b,kMarker)!=0x3F803EA1u || (At<unsigned>(b,kFlags)&1u))return;
    const auto now=stepfresh::Now();
    lastShot.store(now,std::memory_order_relaxed);
    // Hundreds of projectiles can share the same aircraft prediction.
    // The scene stamp advances across mission resets, including paused loads.
    thread_local Snapshot s;
    thread_local stepfresh::Step sampled=0;
    if(sampled!=now) {
        AcquireSRWLockShared(&skyLock);
        s=published;
        ReleaseSRWLockShared(&skyLock);
        sampled=now;
        if(!stepfresh::Fresh(s.step,now,fortaa::kFreshSteps) || now<s.step)s.sky.count=0;
        for(unsigned i=0;i<s.sky.count;++i) {
            Plane& p=s.sky.planes[i];
            for(int k=0;k<3;++k)p.pos[k]+=p.delta[k]*static_cast<float>(now-s.step);
        }
    }
    if(!s.sky.count)return;
    const float* pos=reinterpret_cast<const float*>(b+kPos);
    const int life=At<int>(b,kLife);
    if(At<int>(b,kAge)==0)fortaa::Lead(s.sky,pos,reinterpret_cast<float*>(b+kMotion),life);
    if(fortaa::Airburst(s.sky,pos,6.6f)) {
        Put<unsigned>(b,kFlags,At<unsigned>(b,kFlags)|0x20u);
        Put<int>(b,kAge,life);
    }
}

template<int I>
void __fastcall Update(void* obj,void* ctx,void* a3,void* a4) noexcept {
    Adjust(static_cast<unsigned char*>(obj));
    reinterpret_cast<TickFn>(image+kTick[I])(obj,ctx,a3,a4);
}
} // namespace

bool InstallFortressAA() noexcept {
    auto** beam=reinterpret_cast<void**>(image+kTable[0]+5*8);
    auto** plasma=reinterpret_cast<void**>(image+kTable[1]+5*8);
    const bool ok=*beam==image+kTick[0] && *plasma==image+kTick[1] &&
        edf::PatchVtableSlot(beam,image+kTick[0],reinterpret_cast<void*>(&Update<0>)) &&
        edf::PatchVtableSlot(plasma,image+kTick[1],reinterpret_cast<void*>(&Update<1>));
    Log("FORTRESS AA marked beam and plasma %s",ok ? "ready" : "refused");
    return ok;
}
void ResetFortressAA() noexcept {
    Publish({});
    previous={};
    sent=0;
    lastShot.store(0,std::memory_order_relaxed);
}
void TickFortressAA() noexcept {
    if(plugin_net::Ready() && !plugin_net::Host())return;
    const auto now=stepfresh::Now();
    if(!stepfresh::Fresh(lastShot.load(std::memory_order_relaxed),now,fortaa::kActiveSteps) || previous.step==now)return;
    Samples next{};
    next.step=now;
    VisitEnemiesOf(1,Sample,&next);
    previous=next;
    Publish({next.sky,now});
    if(!plugin_net::Ready() || !fortaa::Due(now,sent))return;
    unsigned char data[plugin_net::kMaxPayload];
    const auto size=fortaa::Encode(next.sky,data,sizeof(data));
    if(size)plugin_net::BroadcastState(plugin_net::StateKey(plugin_net::StateStream::fortressAA,0),data,size);
    sent=now;
}
plugin_net::Channel FortressAAChannel() noexcept {
    plugin_net::Channel c{};
    c.local=true;c.name="fortress AA";c.magic=fortaa::kMagic;c.version=fortaa::kVersion;
    c.minSize=12;c.receive=Receive;c.reset=ResetFortressAA;
    c.takesState=[](const void*,std::size_t) noexcept {return true;};
    return c;
}
} // namespace crew
