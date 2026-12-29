// High-load throttling and update decimation for stock pure visual particles (ParticleObject & LineParticleObject).
// Hooks vtable slot 5 (OnUpdate) of both classes; controlled live by ini ParticleThrottle / ParticleSoftCap / ParticleHardCap.
#include "particle_throttle.h"
#include "particle_throttle_logic.h"
#include "particle_ring.h"
#include "netprobe.h"
#include "step_fresh.h"
#include <atomic>
#include <iterator>
#include "config.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "edf/game_frame.h"
#include "edf/memory.h"
#include "edf/patch.h"
#include <cstring>

namespace crew {
namespace {
using namespace particle_throttle;
using UpdateFn=void(__fastcall*)(unsigned char*,void*);

UpdateFn stockParticleUpdate=nullptr;
UpdateFn stockLineParticleUpdate=nullptr;
Controller controller;
bool installed=false;

// A process-only, offline comparison. The two stock calls remain
// independent. In particular the stock spawn and reserve paths can
// change both the ring address and the population at any time.
namespace ringtrial {
constexpr unsigned kStep=0x302EE0,kDrawCopy=0x302960;
constexpr unsigned stepCalls[]{
    0x10BF50,0x10BF5F,0x24BB2C,0x24E5F6,0x2553B1,0x25D2A8,0x25D2C1,0x25E278,0x25E28C,0x25E2A5,
    0x2608CF,0x277415,0x277424,0x28A4D7,0x28A4E6,0x29A21D,0x2A561E,0x2A853B,0x2BBCDF,0x2BEA7A,
    0x2C24B3,0x2C353F,0x2CCA48,0x2CCA5C,0x2EEC22,0x2EFB1F,0x2EFB2E,0x2EFB3D,0x2F8385,0x2FEA17,
    0x2FEA30,0x303598};
constexpr unsigned copyCalls[]{
    0x24E489,0x25D127,0x25D137,0x25E0D8,0x25E0E8,0x25E0F8,0x2607D5,0x2772C1,0x2772CD,0x28A423,
    0x28A42F,0x299CE3,0x2A80EC,0x2BBC17,0x2BE966,0x2C2444,0x2C342B,0x2CC944,0x2CC954,0x2EFA13,
    0x2EFA1F,0x2EFA2B,0x302D4C,0x3033EB};

struct Totals {
    std::atomic<unsigned> accepted{0},stock{0};
    std::atomic<unsigned long long> rows{0};
};
Totals advance,copy;
bool active=false;
using Word=std::uintptr_t;
using Fn=void(__fastcall*)(void*,Word,Word,Word);

bool Offline() noexcept {
    const auto* const sys=edf::At<const unsigned char*>(image,gameframe::kSystem);
    if(!sys || edf::At<const void*>(sys,0)!=image+gameframe::kSystemVtable)return false;
    const auto* scene=edf::At<const void*>(sys,gameframe::kSystemScene);
    if(!scene)return false;
    const auto step=edf::At<unsigned>(sys,gameframe::kSystemStep);
    // The same allocation and native step can recur on a mission restart.
    static thread_local particle_ring::SessionStamp seen{};
    return seen.Offline(sys,scene,step,stepfresh::Now(),ConfirmedOfflineSession);
}
template<bool Advance>
bool CanUse(const particle_ring::Emitter* core) noexcept {
    if(!core || (reinterpret_cast<Word>(core)&15))return false;
    // This read-only gate finishes before the first native write.
    // Never restart an emitter whose lifetime has already advanced.
    __try {
        return core->count>=4 && Offline() && particle_ring::Eligible<Advance>(*core);
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
template<bool Advance>
void __fastcall Route(void* arg,Word x,Word y,Word z) {
    auto* core=static_cast<particle_ring::Emitter*>(arg);
    auto& stats=Advance?advance:copy;
    if(!CanUse<Advance>(core)) {
        stats.stock.fetch_add(1,std::memory_order_relaxed);
        return reinterpret_cast<Fn>(image+(Advance?kStep:kDrawCopy))(arg,x,y,z);
    }
    const auto rows=core->count;
    if constexpr(Advance)particle_ring::Update(*core);
    else particle_ring::Prepare(*core);
    stats.accepted.fetch_add(1,std::memory_order_relaxed);
    stats.rows.fetch_add(rows,std::memory_order_relaxed);
}
bool Exact(unsigned first,unsigned last,std::uint64_t hash) noexcept {
    if(!edf::Readable(image+first,last-first))return false;
    auto h=14695981039346656037ull;
    for(;first!=last;++first)h=(h^image[first])*1099511628211ull;
    return h==hash;
}
// Six emitters tail-call the same routine. A call changed into a jump
// still reaches the same address but no longer has the same continuation.
constexpr bool Tail(unsigned rva) noexcept {
    switch(rva) {
    case 0x2553B1:case 0x25D2C1:case 0x25E2A5:
    case 0x2C24B3:case 0x2EEC22:case 0x2FEA30:return true;
    default:return false;
    }
}
template<std::size_t Count>
bool Sites(const unsigned (&locations)[Count],unsigned target) noexcept {
    for(const unsigned at:locations) {
        if(!edf::Readable(image+at,5) || image[at]!=(Tail(at)?0xE9:0xE8))return false;
        const auto rel=edf::At<std::int32_t>(image,at+1);
        if(static_cast<std::int64_t>(at)+5+rel!=target)return false;
    }
    return true;
}
void Install() noexcept {
    wchar_t flag[2]{};
    if(!Cfg().debug || !Cfg().perfCombat ||
       GetEnvironmentVariableW(L"EDF6_PARTICLE_RING",flag,2)!=1 || flag[0]!=L'1')return;
    // Stock bounds seeds, half, minimum radii and alpha limit are
    // outside the two functions. Require their original bytes as well.
    if(!Exact(kStep,0x303131,0x1C352DCA4131960Bull) ||
       !Exact(kDrawCopy,0x302D04,0x381554CD329F8C46ull) ||
       !Exact(0x1769300,0x1769320,0x7F88A6E85FE8A0E5ull) ||
       !Exact(0x1C36A70,0x1C36A80,0x6D16EEF64A45DFC5ull) ||
       !Exact(0x17A6A10,0x17A6A20,0x6B8F438E0D1094A7ull) ||
       !Exact(0x1C36994,0x1C36998,0x4B72477F9C5C2F98ull) ||
       !Sites(stepCalls,kStep) || !Sites(copyCalls,kDrawCopy)) {
        Log("PARTICLERING stock routines differ; native only");return;
    }
    unsigned stepped=0,prepared=0;
    for(auto at:stepCalls) {
        bool changed=false;
        edf::RedirectCall(image+at,image+kStep,reinterpret_cast<void*>(&Route<true>),changed);
        stepped+=changed;
    }
    for(auto at:copyCalls) {
        bool changed=false;
        edf::RedirectCall(image+at,image+kDrawCopy,reinterpret_cast<void*>(&Route<false>),changed);
        prepared+=changed;
    }
    active=stepped || prepared;
    Log("PARTICLERING offline trial advance=%u/%zu copy=%u/%zu",stepped,std::size(stepCalls),
        prepared,std::size(copyCalls));
}
void Report() noexcept {
    if(!active)return;
    Log("PERF PARTICLERING advance=%u rows=%llu native=%u copy=%u rows=%llu native=%u",
        advance.accepted.exchange(0),advance.rows.exchange(0),advance.stock.exchange(0),
        copy.accepted.exchange(0),copy.rows.exchange(0),copy.stock.exchange(0));
}
} // namespace ringtrial

Settings CurrentSettings() noexcept {
    const Config& c=Cfg();
    return Settings{
        c.particleThrottle,
        c.particleSoftCap>0 ? static_cast<unsigned>(c.particleSoftCap) : 0u,
        c.particleHardCap>0 ? static_cast<unsigned>(c.particleHardCap) : 0u,
    };
}

template<std::size_t EmittingOff,std::size_t AliveOff>
void DispatchUpdate(unsigned char* obj,void* ctx,UpdateFn stock) noexcept {
    if(!obj || !stock)return;
    // This runs inside System's slot-5 traversal. A BEFORE scene need not have a player or a vehicle
    // calling SeeFrame: a cached GameFrame could leave the same particles skipped forever, counting
    // the entire cutscene against one step's emission budget. Use the traversal's own counter here.
    const auto* const sys=edf::At<const unsigned char*>(image,gameframe::kSystem);
    const auto* const scene=sys && edf::At<const void*>(sys,0)==image+gameframe::kSystemVtable
        ? edf::At<const void*>(sys,gameframe::kSystemScene) : nullptr;
    if(!scene){stock(obj,ctx);return;}
    const auto step=edf::At<std::uint32_t>(sys,gameframe::kSystemStep);
    const bool emitting=obj[EmittingOff]!=0;
    std::int64_t alive=0;
    std::memcpy(&alive,obj+AliveOff,sizeof(alive));
    const Decision d=controller.OnUpdate(step,reinterpret_cast<std::uintptr_t>(obj),emitting,alive,CurrentSettings(),scene);
    if(d.stopEmitting)obj[EmittingOff]=0;
    if(d.skipUpdate)return;
    stock(obj,ctx);
}

void __fastcall ParticleOnUpdateHook(unsigned char* obj,void* ctx) noexcept {
    DispatchUpdate<kParticleEmitting,kParticleAliveCount>(obj,ctx,stockParticleUpdate);
}

void __fastcall LineParticleOnUpdateHook(unsigned char* obj,void* ctx) noexcept {
    DispatchUpdate<kLineParticleEmitting,kLineParticleAliveCount>(obj,ctx,stockLineParticleUpdate);
}

bool PatchSlot(unsigned slotRva,unsigned expectedFnRva,void* hookFn,UpdateFn& outStock) noexcept {
    unsigned char* const slot=image+slotRva;
    if(!edf::Readable(slot,sizeof(void*)))return false;
    void* cur=nullptr;
    std::memcpy(&cur,slot,sizeof(cur));
    void* const expected=image+expectedFnRva;
    if(cur!=expected)return false;
    if(!edf::PatchCode(slot,reinterpret_cast<const unsigned char*>(&expected),
                       reinterpret_cast<const unsigned char*>(&hookFn),sizeof(void*)))return false;
    outStock=reinterpret_cast<UpdateFn>(expected);
    return true;
}
}  // namespace

bool InstallParticleThrottle() noexcept {
    if(!image || !gameframe::CounterAsExpected(image))return false;
    controller.Reset();
    const bool pOk=PatchSlot(kParticleVtableSlot5,kParticleOnUpdate,reinterpret_cast<void*>(&ParticleOnUpdateHook),
                             stockParticleUpdate);
    const bool lOk=PatchSlot(kLineParticleVtableSlot5,kLineParticleOnUpdate,reinterpret_cast<void*>(&LineParticleOnUpdateHook),
                             stockLineParticleUpdate);
    if(!pOk || !lOk) {
        if(pOk) {
            void* hook=reinterpret_cast<void*>(&ParticleOnUpdateHook);
            void* stock=reinterpret_cast<void*>(stockParticleUpdate);
            edf::PatchCode(image+kParticleVtableSlot5,reinterpret_cast<const unsigned char*>(&hook),
                           reinterpret_cast<const unsigned char*>(&stock),sizeof(void*));
            stockParticleUpdate=nullptr;
        }
        if(lOk) {
            void* hook=reinterpret_cast<void*>(&LineParticleOnUpdateHook);
            void* stock=reinterpret_cast<void*>(stockLineParticleUpdate);
            edf::PatchCode(image+kLineParticleVtableSlot5,reinterpret_cast<const unsigned char*>(&hook),
                           reinterpret_cast<const unsigned char*>(&stock),sizeof(void*));
            stockLineParticleUpdate=nullptr;
        }
        Log("PARTICLETHROTTLE REFUSED: vtable slot 5 not stock (Particle=%d Line=%d)",pOk ? 1 : 0,lOk ? 1 : 0);
        return false;
    }
    installed=true;
    ringtrial::Install();
    const Settings s=CurrentSettings();
    Log("PARTICLETHROTTLE installed: ParticleObject + LineParticleObject OnUpdate hooked (on=%d softCap=%u hardCap=%u)",
        s.enabled ? 1 : 0,s.softCap,s.hardCap);
    return true;
}

void ReportParticleThrottle(unsigned frames) noexcept {
    if(!installed)return;
    ringtrial::Report();
    const Stats s=controller.TakeStats();
    if((!Cfg().perfProbe && !Cfg().perfCombat) || !s.total)return;
    const double n=frames ? static_cast<double>(frames) : 1.0;
    Log("PERF PARTICLE %u frames: %llu updates (%.1f/frame, peak %u/step), %llu ran, %llu skipped (%.1f%%), %llu emitters capped",
        frames,s.total,static_cast<double>(s.total)/n,s.peakPerStep,s.ran,s.skipped,
        100.0*static_cast<double>(s.skipped)/static_cast<double>(s.total),s.capped);
}

}  // namespace crew
