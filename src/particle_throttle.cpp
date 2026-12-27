// High-load throttling and update decimation for stock pure visual particles (ParticleObject & LineParticleObject).
// Hooks vtable slot 5 (OnUpdate) of both classes; controlled live by ini ParticleThrottle / ParticleSoftCap / ParticleHardCap.
#include "particle_throttle.h"
#include "particle_throttle_logic.h"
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
    const Settings s=CurrentSettings();
    Log("PARTICLETHROTTLE installed: ParticleObject + LineParticleObject OnUpdate hooked (on=%d softCap=%u hardCap=%u)",
        s.enabled ? 1 : 0,s.softCap,s.hardCap);
    return true;
}

void ReportParticleThrottle(unsigned frames) noexcept {
    if(!installed)return;
    const Stats s=controller.TakeStats();
    if((!Cfg().perfProbe && !Cfg().perfCombat) || !s.total)return;
    const double n=frames ? static_cast<double>(frames) : 1.0;
    Log("PERF PARTICLE %u frames: %llu updates (%.1f/frame, peak %u/step), %llu ran, %llu skipped (%.1f%%), %llu emitters capped",
        frames,s.total,static_cast<double>(s.total)/n,s.peakPerStep,s.ran,s.skipped,
        100.0*static_cast<double>(s.skipped)/static_cast<double>(s.total),s.capped);
}

}  // namespace crew
