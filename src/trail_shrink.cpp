// A dead round's flame shrinks from its tail TrailShrinkScale times slower than stock (trail_shrink.h: the stock strip
// and the stretch), the flame's live nodes rewritten once, on the first update that finds the round dead. A local look:
// each machine stretches the flames it draws.
//  - MissileBullet01, MissileBullet02, GrenadeBullet01 and GrenadeBullet01_MapNoDamage: their update chained
//    (edf::ChainVtableSlot, over missile.cpp's / andryusha.cpp's hooks and EDF6AutoTurret's, whichever came first),
//    the stretch before the stock update.
//  - RocketBullet01 (both vtables): inside its update 0x287E40, right after its core step (the call at 0x287F50,
//    redirected: RocketCoreStep), before the update's own dead test (emitters off, the delete once the rings are empty)
//    and before it queues the age step (0x2883B0, the only caller of the strip age 0x2F6110 for this class). The stock
//    DemoIndirectFireE50's rounds (RM034A's opening artillery) aged dead and drew their smoke for seconds while the slot-5
//    hook on vtable 0x17A38E8 never once saw them dead (the 2026-12-10 21:30 capture: no TRAILSHRINK / SMOKEPROBE dead
//    line, though the draw read +0xC34 bit 0 set): the code that ages them is 0x287E40, so the stretch sits in it.
//    The slot-5 hooks stay on both vtables for SmokeProbe's count only (RocketWatch: which path saw the probe's round).
//  - A DemoIndirectFire's rounds outlive it (DemoDone). A round's ctor (bullet base 0x22E9C0, at 0x22EB10) queues its
//    InitParam's owner (+0x38/+0x40; the IFC's +0x40 InitParam, so the IFC's owner +0x78/+0x80 that 0x2B8390 sets) as its
//    parent: 0x118ADF0(owner, round) -> 0x1193340 -> the manager's pending pairs +0x4A0, linked by 0x1195F20 (0x1195FF6)
//    with 0x118AF20(owner, round): round+0x38 = owner, the round in the owner's children (+0x48, count +0x58). Delete
//    0x118A1B0 deletes an object's children with it. A mission's DemoIndirectFire (ctor 0x5B55F0) owns its IFC itself,
//    so its rounds are its children; its update (0x5B5C50) deletes it (0x5B5D7A) as soon as the IFC is done (0x2B7B90:
//    no shot left, every round's +0xC34 bit 0 set), the frame its last round dies, and the round goes with it: no update
//    after its death, drawn 3 more frames (the 2026-12-10 21:58 capture), its flame and smoke gone at once. The plugin's
//    barrages (jet_bay.cpp ShellMake) own their IFC by the caller, so their rounds are the caller's children and age out
//    through their own update (0x287E40 deletes a dead round once its rings are empty) for 36..106 frames. DemoDone, at
//    the delete call 0x5B5D7A: each of the IFC's rounds (its list +0x460, nodes {next, prev, round, ctrl}) still in the
//    DemoIndirectFire's children is detached from it with the engine's own unlink (0x118AEA0(parent, child): out of the
//    children, +0x38 cleared), then the stock delete. The round then lives as a barrage's does (the manager's list holds
//    it) and its update ages and deletes it. Every round class deletes itself that way: the player's rounds, whose owner
//    lives all mission, never wait for a parent.
#include "trail_shrink.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "config.h"
#include "launchers.h"
#include "smokecap.h"
#include "edf/patch.h"
#include "memory.h"
#include "scene.h"
#include "objref.h"
#include <Windows.h>
#include <atomic>
#include <cstring>

namespace crew {
namespace {
namespace ts=trail_shrink;

// The classes: their vtable, the update (slot 5), the flame strip and the other strip (0: none). Each round's update
// deletes it (0x118A1B0) once its rings are empty: RocketBullet01 0x287E40 for both of its vtables, MissileBullet01
// 0x26A880, MissileBullet02 0x26E4C0 (gpufx_glow.h), GrenadeBullet01 0x264AB0 for both of its vtables (its one strip,
// +0xF50, ring count +0x1090).
constexpr std::size_t kSlotUpdate=5;
constexpr std::size_t kDead=0xC34;   // the round's death bit (bit 0; core+0xAF4, the core at +0x140)
// atCore: stretched from the core step's call site (RocketCoreStep), its slot hook a probe count only.
struct Class { const char* name;std::size_t vtable;unsigned update;std::size_t flame,smoke;bool atCore; };
constexpr Class kClasses[]={
    {"RocketBullet01",0x17A38E8,0x287E40,0xF60,0x1150,true},
    {"RocketBullet01_LowLight",0x17A39A8,0x287E40,0xF60,0x1150,true},
    {"MissileBullet01",0x17A1C10,0x26A880,0xF50,0x1140,false},
    {"MissileBullet02",0x17A1E28,0x26E4C0,0xF50,0x1140,false},
    {"GrenadeBullet01",0x17A17E0,0x264AB0,0xF50,0,false},
    {"GrenadeBullet01_MapNoDamage",0x17A16E8,0x264AB0,0xF50,0,false},
};
constexpr std::size_t kClassCount=sizeof(kClasses)/sizeof(kClasses[0]);
// The strip's age step 0x2F6110 at 0x2F6155: the drop from the head, its ring as trail_shrink.h has it (count +0x140,
// head +0x148, capacity +0x138, buffer +0x128, nodes of 0x70, frames left at +0x60).
constexpr unsigned kAgeDrop=0x2F6155;
constexpr unsigned char kAgeDropCode[]={0x48,0x8B,0xBB,0x40,0x01,0x00,0x00,0x33,0xF6,0x48,0x85,0xFF,0x74,0x71,0x4C,0x8B,
    0x83,0x48,0x01,0x00,0x00,0x66,0x0F,0x1F,0x44,0x00,0x00,0x4C,0x8B,0x8B,0x38,0x01,0x00,0x00,0x33,0xD2,0x49,0x8B,0xC0,
    0x49,0xF7,0xF1,0x48,0x8B,0x83,0x28,0x01,0x00,0x00,0x48,0x6B,0xCA,0x70,0x39,0x74,0x01,0x60};

// RocketBullet01's update 0x287E40: lea rdi,[rcx+0x140] (the core); ... 0x287F4A mov rdx,rsi; mov rcx,rdi; 0x287F50
// call 0x235D50 (the core's step: its flight, its hits; the death bit core+0xAF4 = round+0xC34 bit 0 among them); then
// 0x287F55 the round's matrix from the core's, and the dead test.
constexpr std::size_t kCore=0x140;
constexpr unsigned kCoreStepCall=0x287F50,kCoreStep=0x235D50;
constexpr unsigned char kCoreStepCode[]={0x48,0x8B,0xD6,0x48,0x8B,0xCF,0xE8,0xFB,0xDD,0xFA,0xFF,0x0F,0x10,0x83,0x90,0x0C,
    0x00,0x00};   // 0x287F4A..0x287F5B: mov rdx,rsi; mov rcx,rdi; call 0x235D50; movups xmm0,[rbx+0xC90]

// DemoIndirectFire's update 0x5B5C50: 0x5B5D6E call 0x2B7B90 (its IFC +0x170 done); test al,al; je; mov rcx,rsi;
// 0x5B5D7A call 0x118A1B0 (delete itself).
constexpr unsigned kDemoDone=0x5B5D6E,kDemoDelete=0x5B5D7A,kDelete=0x118A1B0,kUnlink=0x118AEA0;
constexpr unsigned char kDemoDoneCode[]={0xE8,0x1D,0x1E,0xD0,0xFF,0x84,0xC0,0x74,0x08,0x48,0x8B,0xCE,0xE8,0x31,0x44,0xBD,0x00};
constexpr std::size_t kDemoIfc=0x170,kIfcRounds=0x460,kParent=0x38;

using UpdateFn=void(__fastcall*)(void*,void*,void*,void*);
using DeleteFn=void(__fastcall*)(void*);
using UnlinkFn=bool(__fastcall*)(void*,void*);
using CoreStepFn=void(__fastcall*)(void*,void*);
void* next[kClassCount]{};
bool hooked[kClassCount]{};
SRWLOCK lock=SRWLOCK_INIT;
constexpr std::size_t kHeld=512;
ts::Stretched<kHeld> stretched;   // far more rounds than ever die within one flame's life
std::atomic<bool> faultSaid{false},refusedSaid{false},fullSaid{false};

std::uint64_t Live(const unsigned char* strip) noexcept { return *reinterpret_cast<const std::uint64_t*>(strip+ts::kCount); }

// The probe's line (SmokeProbe on): each stretched round's flame and smoke as they were at its death, so a capture (or a
// mission played with the probe on) shows which rounds were stretched and what their flame then held.
void Ring(const unsigned char* strip,std::uint64_t* count,int* lo,int* hi) noexcept {
    const unsigned char* ring;
    std::uint64_t capacity,head;
    std::memcpy(&ring,strip+ts::kRing,sizeof ring);
    std::memcpy(&capacity,strip+ts::kCapacity,sizeof capacity);
    std::memcpy(count,strip+ts::kCount,sizeof *count);
    std::memcpy(&head,strip+ts::kHead,sizeof head);
    *lo=0;*hi=0;
    if(!ring || capacity==0 || capacity>ts::kMostNodes || *count>capacity || head>=capacity)return;
    for(std::uint64_t i=0;i<*count;++i) {
        int life;
        std::memcpy(&life,ring+((head+i)%capacity)*ts::kNodeBytes+ts::kLife,sizeof life);
        if(i==0 || life<*lo)*lo=life;
        if(i==0 || life>*hi)*hi=life;
    }
}
void Said(const unsigned char* round,const Class& c,int scale,std::size_t held) noexcept {
    std::uint64_t flame=0,smoke=0;
    int flameLo,flameHi,smokeLo=0,smokeHi=0;
    Ring(round+c.flame,&flame,&flameLo,&flameHi);
    if(c.smoke)Ring(round+c.smoke,&smoke,&smokeLo,&smokeHi);
    Log("TRAILSHRINK %s %p dead: flame %llu nodes (frames left %d..%d) stretched x%d; smoke %llu nodes (%d..%d) as is; %zu rounds held",
        c.name,static_cast<const void*>(round),static_cast<unsigned long long>(flame),flameLo,flameHi,scale,
        static_cast<unsigned long long>(smoke),smokeLo,smokeHi,held);
}

void Stretch(unsigned char* round,const Class& c) noexcept {
    const bool dead=(round[kDead]&1)!=0;
    const bool empty=Live(round+c.flame)==0 && (c.smoke==0 || Live(round+c.smoke)==0);
    AcquireSRWLockExclusive(&lock);
    const bool due=stretched.Due(reinterpret_cast<std::uintptr_t>(round),dead,empty);   // kept at scale 1 too
    const std::size_t held=stretched.held;
    ReleaseSRWLockExclusive(&lock);
    if(!due) {
        // A dead round left stock because every entry is taken (rounds deleted by something other than their own update
        // never cleared theirs): said once a mission.
        if(dead && !empty && held==kHeld && !fullSaid.exchange(true))
            Log("TRAILSHRINK %s %p dead: all %zu entries held, its flame left stock (logged once a mission)",c.name,
                static_cast<void*>(round),kHeld);
        return;
    }
    const int scale=smokecap::ShrinkScale(Cfg().trailShrinkScale);
    if(Cfg().smokeProbe)Said(round,c,scale,held);
    if(!ts::StretchStrip(round+c.flame,scale) && !refusedSaid.exchange(true))
        Log("TRAILSHRINK %s %p: its flame's ring is not a strip's (left stock; logged once)",c.name,static_cast<void*>(round));
}

// --- SmokeProbe's watch on one round (the capture's own, smokecap.cpp): which of the two ways in saw it, alive and dead,
// and where its death bit was set. Written by the update (game thread), read by RocketWatchSay; counts, no lock.
struct Watch {
    std::atomic<const unsigned char*> round{nullptr};
    std::atomic<unsigned> slotAlive{0},slotDead{0},coreAlive{0},coreDead{0},diedInStep{0};
    std::atomic<unsigned long long> firstSlot{0},lastSlot{0},firstCore{0},lastCore{0},firstDead{0};
    std::atomic<std::uintptr_t> vtable{0},slot5{0};
};
Watch watch;
bool Watched(const unsigned char* round) noexcept {
    return Cfg().smokeProbe && round && watch.round.load(std::memory_order_relaxed)==round;
}
void Seen(std::atomic<unsigned long long>& first,std::atomic<unsigned long long>& last) noexcept {
    const unsigned long long now=GameFrame();
    unsigned long long none=0;
    first.compare_exchange_strong(none,now);
    last.store(now);
}

template<std::size_t I> void __fastcall UpdateHook(void* b,void* a2,void* a3,void* a4) noexcept {
    const auto round=static_cast<unsigned char*>(b);
    if(kClasses[I].atCore) {
        if(Watched(round)) {
            __try { ((round[kDead]&1) ? watch.slotDead : watch.slotAlive).fetch_add(1);Seen(watch.firstSlot,watch.lastSlot); }
            __except(EXCEPTION_EXECUTE_HANDLER){}
        }
    } else {
        __try { Stretch(round,kClasses[I]); }
        __except(EXCEPTION_EXECUTE_HANDLER) {
            if(!faultSaid.exchange(true))Log("TRAILSHRINK %s %p: a fault reading its flame (left stock; logged once)",kClasses[I].name,b);
        }
    }
    reinterpret_cast<UpdateFn>(next[I])(b,a2,a3,a4);
}

// RocketBullet01's (either vtable's: the same update, the same strips) stretch, after the core step that may have
// killed it; SEH apart from the stock call (its C++ exceptions pass through RocketCoreStep untouched).
void RocketAfterStep(unsigned char* round,bool deadBefore) noexcept {
    __try {
        const bool lowLight=*reinterpret_cast<void* const*>(round)==image+kClasses[1].vtable;
        const Class& c=kClasses[lowLight ? 1 : 0];
        if(Watched(round)) {
            const bool dead=(round[kDead]&1)!=0;
            (dead ? watch.coreDead : watch.coreAlive).fetch_add(1);
            Seen(watch.firstCore,watch.lastCore);
            if(dead) {
                unsigned long long none=0;
                watch.firstDead.compare_exchange_strong(none,GameFrame());
                if(!deadBefore)watch.diedInStep.fetch_add(1);
            }
            const auto vt=*reinterpret_cast<void** const*>(round);
            watch.vtable.store(reinterpret_cast<std::uintptr_t>(vt));
            watch.slot5.store(reinterpret_cast<std::uintptr_t>(vt[kSlotUpdate]));
        }
        Stretch(round,c);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        if(!faultSaid.exchange(true))Log("TRAILSHRINK RocketBullet01 %p: a fault reading its flame (left stock; logged once)",static_cast<void*>(round));
    }
}
bool DeadNow(const unsigned char* round) noexcept {
    __try { return (round[kDead]&1)!=0; } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// The redirected call at 0x287F50 (0x287E40's core step): the stock step, then the stretch. Not noexcept: the stock
// step's own exceptions go up to 0x287E40's caller as before.
void __fastcall RocketCoreStep(void* core,void* ctx) {
    unsigned char* const round=static_cast<unsigned char*>(core)-kCore;
    const bool deadBefore=DeadNow(round);
    reinterpret_cast<CoreStepFn>(image+kCoreStep)(core,ctx);
    RocketAfterStep(round,deadBefore);
}
// The IFC's rounds still the DemoIndirectFire's children, detached; how many (-1: a fault, the rest left as they were).
int LetGo(unsigned char* demo) noexcept {
    int n=0;
    __try {
        unsigned char* const head=*reinterpret_cast<unsigned char**>(demo+kDemoIfc+kIfcRounds);
        for(unsigned char* node=*reinterpret_cast<unsigned char**>(head);node!=head;node=*reinterpret_cast<unsigned char**>(node)) {
            const auto ref=reinterpret_cast<void* const*>(node);
            const ObjRef round{ref[2],ref[3]};
            if(objref::Identity(round)!=objref::Life::present)continue;
            auto* const r=static_cast<unsigned char*>(const_cast<void*>(round.obj));
            if(*reinterpret_cast<unsigned char**>(r+kParent)!=demo)continue;
            if(reinterpret_cast<UnlinkFn>(image+kUnlink)(demo,r))++n;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
    return n;
}
// The redirected delete at 0x5B5D7A (the DemoIndirectFire done): its rounds let go, then the stock delete. Not noexcept:
// the delete's own exceptions go up as before.
void __fastcall DemoDone(void* demo) {
    const int n=LetGo(static_cast<unsigned char*>(demo));
    if(n<0 && !faultSaid.exchange(true))Log("TRAILSHRINK DemoIndirectFire %p: a fault reading its rounds (deleted with it; logged once)",demo);
    else if(n>0 && Cfg().smokeProbe)
        Log("TRAILSHRINK DemoIndirectFire %p done (game frame %llu): %d of its rounds let go to age out on their own",demo,GameFrame(),n);
    reinterpret_cast<DeleteFn>(image+kDelete)(demo);
}
bool coreHooked=false,demoHooked=false;
void* const kHooks[]={reinterpret_cast<void*>(&UpdateHook<0>),reinterpret_cast<void*>(&UpdateHook<1>),
                      reinterpret_cast<void*>(&UpdateHook<2>),reinterpret_cast<void*>(&UpdateHook<3>),
                      reinterpret_cast<void*>(&UpdateHook<4>),reinterpret_cast<void*>(&UpdateHook<5>)};
static_assert(sizeof(kHooks)/sizeof(kHooks[0])==kClassCount);
}  // namespace

bool InstallTrailShrink() noexcept {
    __try {
        if(!Matches(kAgeDrop,kAgeDropCode,sizeof(kAgeDropCode))){Log("HOOK trailshrink=0 (unexpected EDF.dll code: the strip's age step)");return false;}
        if(!Matches(kCoreStepCall-6,kCoreStepCode,sizeof(kCoreStepCode))){Log("HOOK trailshrink=0 (unexpected EDF.dll code: RocketBullet01's core step call)");return false;}
        if(!Matches(kDemoDone,kDemoDoneCode,sizeof(kDemoDoneCode))){Log("HOOK trailshrink=0 (unexpected EDF.dll code: DemoIndirectFire's done delete)");return false;}
        int count=0;
        for(std::size_t i=0;i<kClassCount;++i){
            const auto slot=reinterpret_cast<void**>(image+kClasses[i].vtable)+kSlotUpdate;
            if(*slot!=image+kClasses[i].update)Log("TRAILSHRINK %s update: chaining onto %p (another hook)",kClasses[i].name,*slot);
            hooked[i]=edf::ChainVtableSlot(slot,kHooks[i],&next[i]);
            count+=hooked[i];
        }
        bool changed=false;
        coreHooked=RedirectCall(image+kCoreStepCall,image+kCoreStep,reinterpret_cast<void*>(&RocketCoreStep),changed) || changed;
        count+=coreHooked;
        changed=false;
        demoHooked=RedirectCall(image+kDemoDelete,image+kDelete,reinterpret_cast<void*>(&DemoDone),changed) || changed;
        count+=demoHooked;
        Log("HOOK trailshrink=%d/%u (a dead round's flame shrinks from its tail TrailShrinkScale=%d times slower; the six "
            "updates chained, RocketBullet01's stretch at its core step EDF.dll+0x%X: %d; a DemoIndirectFire's rounds "
            "outlive it, EDF.dll+0x%X: %d)",count,static_cast<unsigned>(kClassCount+2),Cfg().trailShrinkScale,kCoreStepCall,
            coreHooked ? 1 : 0,kDemoDelete,demoHooked ? 1 : 0);
        return count==static_cast<int>(kClassCount+2);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void RocketWatch(const void* round) noexcept {
    watch.round.store(nullptr);
    std::atomic<unsigned>* const counts[]={&watch.slotAlive,&watch.slotDead,&watch.coreAlive,&watch.coreDead,&watch.diedInStep};
    std::atomic<unsigned long long>* const frames[]={&watch.firstSlot,&watch.lastSlot,&watch.firstCore,&watch.lastCore,&watch.firstDead};
    for(auto* n:counts)n->store(0);
    for(auto* f:frames)f->store(0);
    watch.vtable.store(0);watch.slot5.store(0);
    watch.round.store(static_cast<const unsigned char*>(round));
}

void RocketWatchSay(const char* when) noexcept {
    const unsigned char* const r=watch.round.load();
    if(!r)return;
    const auto rva=[](std::uintptr_t a) noexcept -> long long {
        return a ? static_cast<long long>(a-reinterpret_cast<std::uintptr_t>(image)) : -1;
    };
    Log("TRAILSHRINK watch %p %s (game frame %llu): vtable EDF.dll+0x%llX (slot 5 -> %p; our RocketBullet01 slot hook %p, "
        "_LowLight %p); slot-5 updates alive %u dead %u (frames %llu..%llu); core step 0x287F50 alive %u dead %u (frames "
        "%llu..%llu), first dead frame %llu, died inside the step %u",static_cast<const void*>(r),when,GameFrame(),
        static_cast<unsigned long long>(rva(watch.vtable.load())),reinterpret_cast<void*>(watch.slot5.load()),kHooks[0],kHooks[1],
        watch.slotAlive.load(),watch.slotDead.load(),watch.firstSlot.load(),watch.lastSlot.load(),watch.coreAlive.load(),
        watch.coreDead.load(),watch.firstCore.load(),watch.lastCore.load(),watch.firstDead.load(),watch.diedInStep.load());
}

void ResetTrailShrink() noexcept {
    AcquireSRWLockExclusive(&lock);
    stretched.Reset();
    ReleaseSRWLockExclusive(&lock);
    fullSaid.store(false);
}
}  // namespace crew
