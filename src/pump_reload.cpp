// Pump-action shotgun single-shell reload (pump_reload.h, pump_reload_logic.h; ini PumpShotgunShellReload).
// Hooks Weapon_BasicShoot (vtable 0x17E36E0) slots 1 (dtor), 5 (update), 19 (manual reload) and 27 (HUD status)
// via edf::PatchVtableSlot (allowed in src/pvp_controlled_npc.cpp TypeReady).
// All addresses are RVAs into Steam EDF.dll TimeDateStamp 0x678CCB46.
#include "pump_reload.h"
#include "pump_reload_logic.h"
#include "config.h"
#include "edf_layout.h"
#include "edf/patch.h"
#include "edf41classes.h"
#include "lazy_rows.h"
#include "memory.h"
#include "plugin_log.h"
#include "soldier_identity.h"
#include "stores.h"
#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew {
namespace {
constexpr unsigned kBasicShootVtable=0x17E36E0;
constexpr unsigned kSlotDtor=1,kSlotUpdate=5,kSlotReload=19,kSlotHud=27;
constexpr unsigned kDtorRva=0x69A850,kUpdateRva=0x69ABB0,kReloadRva=0x693470,kHudRva=0x692100;
constexpr unsigned kWeaponPlayAnimFn=0x695780;
constexpr unsigned kWeaponCasSetStateFn=0x696030;
constexpr unsigned kWeaponCasStandbyFn=0x68FB40;

// WeaponBase offsets (verified in vanilla-code 0x6934F0 / 0x693470 / 0x692100 / 0x69ABB0):
constexpr std::size_t kWepOwner=0x120;
constexpr std::size_t kWepTrigger=0x139;
constexpr std::size_t kWepEquipped=0x13E;
constexpr std::size_t kWepReloadTime=0x20C;   // int32_t frames (star-adjusted)
constexpr std::size_t kWepAmmoCap=0x248;      // int32_t
constexpr std::size_t kWepFiredCount=0xBD0;   // int32_t
constexpr std::size_t kWepState=0xBD4;        // int32_t (0 idle, 3 reloading)
constexpr std::size_t kWepAmmoCur=0xBE8;      // int32_t
constexpr std::size_t kWepCooldown=0xE0C;     // float (never cleared on interrupt: prevents fire-rate exploit!)
constexpr std::size_t kWepReloadRem=0xE68;    // int32_t
constexpr std::size_t kWepAllowReload=0xE6C;  // uint8_t (0 while seated in vehicle)
constexpr std::size_t kWepSuppressReload=0xE6E; // uint8_t (non-zero skips stock 0x6934F0 reload block)
constexpr std::size_t kWepCharReloadAnim=0xEB8; // int32_t
constexpr std::size_t kWepAnimReq=0xEC4;      // uint8_t active, +0xEC5 restart pulse
constexpr std::size_t kWepAnimSlot=0xEC8;     // int32_t (1 = upper body)
constexpr std::size_t kWepAnimLoop=0xECC;     // uint8_t
constexpr std::size_t kWepAnimRate=0xED0;     // float
constexpr std::size_t kWepAnimId=0xED4;       // int32_t
constexpr std::size_t kWepCasModel=0x1270;    // non-null when weapon has CAS model
constexpr std::size_t kWepCasReload=0x144C;   // int32_t
constexpr std::size_t kWepCasReloadEnd=0x1450;// int32_t
constexpr std::size_t kWepCasFlags=0x145C;    // uint32_t (bit 0 blocks fire, bit 1 loops)
constexpr std::size_t kWepCasState=0x1500;    // CAS state machine node (+0x1508 host ptr)
constexpr std::size_t kWepMinRead=0x1520;

// SoldierBase offsets:
constexpr std::size_t kSoldierHp=0x2F8;       // float (<=0 dead; 0x2E8 is uint8_t edf::kDead)
constexpr std::size_t kSoldierActLimit=0x5D0; // uint32_t (0xE3C = Ranger roll; firstperson.cpp:161)
constexpr std::uint32_t kRangerRollAct=0xE3Cu;
constexpr std::size_t kSoldierSets=0x1970;    // WeaponSet* (firstperson.cpp:147)
constexpr std::size_t kSetOffhandWeapon=0x140;// active offhand/grenade weapon ptr in WeaponSet

using DtorFn=void*(__fastcall*)(unsigned char*,std::uint64_t);
using UpdateFn=void(__fastcall*)(unsigned char*,float*);
using ReloadFn=void(__fastcall*)(unsigned char*);
using HudFn=unsigned char*(__fastcall*)(unsigned char*,unsigned char*);
using PlayAnimFn=void(__fastcall*)(unsigned char*,int,std::uint32_t);
using CasSetStateFn=void(__fastcall*)(unsigned char*,const void*,std::uint64_t);

DtorFn nextDtor=nullptr;
UpdateFn nextUpdate=nullptr;
ReloadFn nextReload=nullptr;
HudFn nextHud=nullptr;

struct Slot {
    const void* weapon=nullptr;
    pump_reload::State state{};
};
constexpr std::size_t kMaxSlots=16;
LazyRows<Slot,kMaxSlots> slots;
SRWLOCK slotLock=SRWLOCK_INIT;

Slot* FindSlot(const void* w) noexcept {
    for(Slot& s:slots)if(s.weapon==w)return &s;
    return nullptr;
}

Slot* EnsureSlot(const void* w) noexcept {
    if(!slots.Allocate("PUMPRELOAD slots"))return nullptr;
    Slot* freeSlot=nullptr;
    for(Slot& s:slots) {
        if(s.weapon==w)return &s;
        if(!freeSlot && !s.weapon)freeSlot=&s;
    }
    if(!freeSlot)return nullptr;
    *freeSlot=Slot{};
    freeSlot->weapon=w;
    return freeSlot;
}

void EraseSlot(const void* w) noexcept {
    AcquireSRWLockExclusive(&slotLock);
    for(Slot& s:slots)if(s.weapon==w){s=Slot{};break;}
    ReleaseSRWLockExclusive(&slotLock);
}

bool IsTargetPump(const unsigned char* w) noexcept {
    std::size_t len=0;
    const wchar_t* const file=WeaponFile(w,&len);
    return file && pump_reload::IsPumpShotgunFile(file,len);
}

bool ReadPre(const unsigned char* w,pump_reload::PreInput& out,bool afterUpdate=false) noexcept {
    if(!w)return false;
    // IsPlayer is a necessary part of LocalPlayerSoldier (including
    // split-screen and the remote bit). No lookup of an NPC's file node.
    const auto player=[w]() noexcept {
        return Readable(w,kWepOwner+8) && edf::IsPlayer(At<const unsigned char*>(w,kWepOwner));
    };
    bool target=false;
    if(!pump_reload::NeedPumpFields(afterUpdate,player,[w]() noexcept {return IsTargetPump(w);},target) ||
       !Readable(w,kWepMinRead))return false;
    out=pump_reload::PreInput{};
    out.enabled=Cfg().enabled && Cfg().pumpShotgunShellReload;
    out.isTarget=target;
    if(!out.isTarget)return true;
    const auto* const owner=At<const unsigned char*>(w,kWepOwner);
    out.localPlayer=owner && Readable(owner,kSoldierActLimit+4) && LocalPlayerSoldier(owner);
    if(!out.localPlayer)return true;
    out.equipped=At<std::uint8_t>(w,kWepEquipped)!=0;
    out.allowReload=At<std::uint8_t>(w,kWepAllowReload)!=0;
    out.dead=At<float>(owner,kSoldierHp)<=0.0f || (Readable(owner,kDead+1) && owner[kDead]!=0);
    out.rolling=At<std::uint32_t>(owner,kSoldierActLimit)==kRangerRollAct;
    if(Readable(owner+kSoldierSets,8)) {
        const auto* const sets=At<const unsigned char*>(owner,kSoldierSets);
        if(sets && Readable(sets+kSetOffhandWeapon,8))
            out.offhandBusy=At<std::uint64_t>(sets,kSetOffhandWeapon)!=0;
    }
    out.trigger=At<std::uint8_t>(w,kWepTrigger)!=0;
    out.ammo=At<std::int32_t>(w,kWepAmmoCur);
    out.cap=At<std::int32_t>(w,kWepAmmoCap);
    out.reloadTime=At<std::int32_t>(w,kWepReloadTime);
    return true;
}

void PlayShellSound(const unsigned char* w,const wchar_t* cue) noexcept {
    const auto* const owner=At<const unsigned char*>(w,kWepOwner);
    const float* pos=nullptr;
    if(owner && Readable(owner+kPosition,12))pos=reinterpret_cast<const float*>(owner+kPosition);
    else if(Readable(w+kPosition,12))pos=reinterpret_cast<const float*>(w+kPosition);
    if(!pos || !std::isfinite(pos[0]+pos[1]+pos[2]))return;
    edf41c::SeParams sp{};
    sp.volume=0.9f;sp.inner=6.0f;sp.reference=40.0f;sp.cull=60.0f;
    edf41c::PlayCue(cue,pos,nullptr,sp);
}

void StopCasAnim(unsigned char* w) noexcept {
    Put<std::uint32_t>(w,kWepCasFlags,0u);
    if(!At<const void*>(w,kWepCasModel))return;
    if(!At<const void*>(w,kWepCasState+8))return;
    reinterpret_cast<CasSetStateFn>(image+kWeaponCasSetStateFn)(w+kWepCasState,image+kWeaponCasStandbyFn,0);
}

void ClearReloadFields(unsigned char* w,bool stopCasAnim) noexcept {
    Put<std::int32_t>(w,kWepState,0);
    Put<std::uint8_t>(w,kWepAnimReq,0);
    Put<std::uint8_t>(w,kWepAnimReq+1,0);
    const std::int32_t rt=At<std::int32_t>(w,kWepReloadTime);
    if(rt>=0)Put<std::int32_t>(w,kWepReloadRem,rt);
    if(stopCasAnim)StopCasAnim(w);
}

void ApplyReloadFields(unsigned char* w,int rem,bool restartAnim) noexcept {
    Put<std::int32_t>(w,kWepState,3);
    Put<std::int32_t>(w,kWepReloadRem,rem);
    const std::int32_t charAnim=At<std::int32_t>(w,kWepCharReloadAnim);
    if(charAnim>=0) {
        Put<std::uint8_t>(w,kWepAnimReq,1);
        if(restartAnim)Put<std::uint8_t>(w,kWepAnimReq+1,1);
        Put<std::int32_t>(w,kWepAnimSlot,1);
        Put<std::uint8_t>(w,kWepAnimLoop,1);
        Put<float>(w,kWepAnimRate,1.0f);
        Put<std::int32_t>(w,kWepAnimId,charAnim);
    }
    if(restartAnim) {
        const std::int32_t casAnim=At<std::int32_t>(w,kWepCasReload);
        // Stock 0x693DA7 passes 2u (loop, bit 0 clear so firing can interrupt mid-reload).
        if(casAnim!=-1)reinterpret_cast<PlayAnimFn>(image+kWeaponPlayAnimFn)(w,casAnim,2u);
    }
}

void* __fastcall DtorHook(unsigned char* w,std::uint64_t flags) {
    EraseSlot(w);
    return nextDtor(w,flags);
}

void __fastcall ReloadHook(unsigned char* w) {
    bool handled=false;
    __try {
        pump_reload::PreInput pre{};
        if(ReadPre(w,pre) && pre.isTarget && pre.localPlayer && pre.enabled && pre.ammo>0 && pre.ammo<pre.cap) {
            int startRem=0;
            AcquireSRWLockExclusive(&slotLock);
            Slot* const s=EnsureSlot(w);
            if(s) {
                handled=pump_reload::StartManual(s->state,pre);
                if(handled)startRem=s->state.rem;
            }
            ReleaseSRWLockExclusive(&slotLock);
            if(handled) {
                // Keep live ammo intact; kick off reload fields immediately without sending stock clear-mag msg.
                ApplyReloadFields(w,startRem>0 ? startRem : 1,true);
                return;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { handled=false; }
    nextReload(w);
}

void __fastcall UpdateHook(unsigned char* w,float* dt) {
    bool hadSuppress=false;
    std::uint8_t savedSuppress=0;
    bool tracked=false;
    __try {
        pump_reload::PreInput pre{};
        if(ReadPre(w,pre) && pre.isTarget && pre.localPlayer) {
            tracked=true;
            pump_reload::PreAction pa{};
            AcquireSRWLockExclusive(&slotLock);
            Slot* const s=pre.enabled ? EnsureSlot(w) : FindSlot(w);
            if(s)pa=pump_reload::StepPre(s->state,pre);
            ReleaseSRWLockExclusive(&slotLock);
            if(pa.cancelNow)ClearReloadFields(w,true);
            if(pa.suppressStock) {
                savedSuppress=At<std::uint8_t>(w,kWepSuppressReload);
                Put<std::uint8_t>(w,kWepSuppressReload,1u);
                hadSuppress=true;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}

    nextUpdate(w,dt);

    __try {
        if(hadSuppress)Put<std::uint8_t>(w,kWepSuppressReload,savedSuppress);
        if(!tracked)return;
        pump_reload::PostInput post{};
        if(!ReadPre(w,post.pre,true))return;
        post.cooldown=At<float>(w,kWepCooldown);
        post.fired=At<std::int32_t>(w,kWepFiredCount);
        post.liveRem=At<std::int32_t>(w,kWepReloadRem);
        pump_reload::PostAction po{};
        AcquireSRWLockExclusive(&slotLock);
        Slot* const s=post.pre.enabled ? EnsureSlot(w) : FindSlot(w);
        if(s)po=pump_reload::StepPost(s->state,post);
        ReleaseSRWLockExclusive(&slotLock);
        if(po.writeAmmo)Put<std::int32_t>(w,kWepAmmoCur,po.newAmmo);
        if(po.playBulletIn)PlayShellSound(w,L"weapon_foley_RN_SG_bulletIn");
        if(po.playFinish) {
            const std::int32_t casEnd=At<std::int32_t>(w,kWepCasReloadEnd);
            if(casEnd!=-1)reinterpret_cast<PlayAnimFn>(image+kWeaponPlayAnimFn)(w,casEnd,1u);
            if(po.playPump)PlayShellSound(w,L"weapon_foley_RN_SG_Buffalo01_pomp");
        }
        if(po.clearReload)ClearReloadFields(w,!po.playFinish);
        else if(po.keepReloading)ApplyReloadFields(w,po.remOut,po.restartAnim);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

unsigned char* __fastcall HudHook(unsigned char* w,unsigned char* out) {
    unsigned char* const ret=nextHud(w,out);
    if(!out || !Cfg().enabled || !Cfg().pumpShotgunShellReload)return ret;
    __try {
        pump_reload::HudPatch hp{};
        AcquireSRWLockShared(&slotLock);
        const Slot* const s=FindSlot(w);
        static_assert(kWepAmmoCap<=kWepAmmoCur);
        if(s && s->state.active && Readable(w,kWepAmmoCur+4))
            hp=pump_reload::BuildHud(s->state,At<std::int32_t>(w,kWepAmmoCur),At<std::int32_t>(w,kWepAmmoCap));
        ReleaseSRWLockShared(&slotLock);
        if(hp.apply) {
            out[0]=hp.empty;
            out[1]=hp.canReload;
            out[2]=hp.reloading;
            Put<float>(out,4,hp.progress);
            Put<std::int32_t>(out,8,hp.ammo);
            Put<std::int32_t>(out,12,hp.cap);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return ret;
}
}  // namespace

bool PumpReloadOwnsVtableSlot(const void* nativeTable,std::size_t slot,const void* fn) noexcept {
    if(!image || nativeTable!=image+kBasicShootVtable)return false;
    return (slot==kSlotDtor && fn==reinterpret_cast<const void*>(&DtorHook)) ||
           (slot==kSlotUpdate && fn==reinterpret_cast<const void*>(&UpdateHook)) ||
           (slot==kSlotReload && fn==reinterpret_cast<const void*>(&ReloadHook)) ||
           (slot==kSlotHud && fn==reinterpret_cast<const void*>(&HudHook));
}

bool InstallPumpReload() noexcept {
    auto** const vt=reinterpret_cast<void**>(image+kBasicShootVtable);
    if(!Readable(vt,(kSlotHud+1)*sizeof(void*)))return false;
    if(vt[kSlotDtor]!=image+kDtorRva || vt[kSlotUpdate]!=image+kUpdateRva ||
       vt[kSlotReload]!=image+kReloadRva || vt[kSlotHud]!=image+kHudRva) {
        Log("HOOK pump reload refused: Weapon_BasicShoot vtable slots differ");
        return false;
    }
    nextDtor=reinterpret_cast<DtorFn>(vt[kSlotDtor]);
    nextUpdate=reinterpret_cast<UpdateFn>(vt[kSlotUpdate]);
    nextReload=reinterpret_cast<ReloadFn>(vt[kSlotReload]);
    nextHud=reinterpret_cast<HudFn>(vt[kSlotHud]);
    const bool ok=PatchVtableSlot(vt+kSlotDtor,vt[kSlotDtor],reinterpret_cast<void*>(&DtorHook)) &&
                  PatchVtableSlot(vt+kSlotUpdate,vt[kSlotUpdate],reinterpret_cast<void*>(&UpdateHook)) &&
                  PatchVtableSlot(vt+kSlotReload,vt[kSlotReload],reinterpret_cast<void*>(&ReloadHook)) &&
                  PatchVtableSlot(vt+kSlotHud,vt[kSlotHud],reinterpret_cast<void*>(&HudHook));
    Log("HOOK pump shotgun shell-by-shell reload=%d (%zu weapons, ini PumpShotgunShellReload=%d)",
        ok,pump_reload::kPumpShotgunCount,Cfg().pumpShotgunShellReload ? 1 : 0);
    return ok;
}

void ResetPumpReload() noexcept {
    AcquireSRWLockExclusive(&slotLock);
    for(Slot& s:slots)s=Slot{};
    ReleaseSRWLockExclusive(&slotLock);
}
}  // namespace crew
