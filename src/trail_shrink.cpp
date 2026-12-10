// A dead round's flame shrinks from its tail TrailShrinkScale times slower than stock (trail_shrink.h: the stock strip
// and the stretch): the update of RocketBullet01, RocketBullet01_LowLight, MissileBullet01, MissileBullet02,
// GrenadeBullet01 and GrenadeBullet01_MapNoDamage chained (edf::ChainVtableSlot, over barrage.cpp's / missile.cpp's /
// andryusha.cpp's hooks and EDF6AutoTurret's, whichever came first), the flame's live nodes rewritten once, before the
// stock update, on the first update that finds the round dead. A local look: each machine stretches the flames it draws.
#include "trail_shrink.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "config.h"
#include "launchers.h"
#include "smokecap.h"
#include "edf/patch.h"
#include <Windows.h>
#include <atomic>

namespace crew {
namespace {
namespace ts=trail_shrink;

// The classes: their vtable, the update (slot 5), the flame strip and the other strip (0: none). Each round's update
// deletes it (0x118A1B0) once its rings are empty: RocketBullet01 0x287E40 for both of its vtables, MissileBullet01
// 0x26A880, MissileBullet02 0x26E4C0 (gpufx_glow.h), GrenadeBullet01 0x264AB0 for both of its vtables (its one strip,
// +0xF50, ring count +0x1090).
constexpr std::size_t kSlotUpdate=5;
constexpr std::size_t kDead=0xC34;   // the round's death bit (bit 0; core+0xAF4, the core at +0x140)
struct Class { const char* name;std::size_t vtable;unsigned update;std::size_t flame,smoke; };
constexpr Class kClasses[]={
    {"RocketBullet01",0x17A38E8,0x287E40,0xF60,0x1150},
    {"RocketBullet01_LowLight",0x17A39A8,0x287E40,0xF60,0x1150},
    {"MissileBullet01",0x17A1C10,0x26A880,0xF50,0x1140},
    {"MissileBullet02",0x17A1E28,0x26E4C0,0xF50,0x1140},
    {"GrenadeBullet01",0x17A17E0,0x264AB0,0xF50,0},
    {"GrenadeBullet01_MapNoDamage",0x17A16E8,0x264AB0,0xF50,0},
};
constexpr std::size_t kClassCount=sizeof(kClasses)/sizeof(kClasses[0]);
// The strip's age step 0x2F6110 at 0x2F6155: the drop from the head, its ring as trail_shrink.h has it (count +0x140,
// head +0x148, capacity +0x138, buffer +0x128, nodes of 0x70, frames left at +0x60).
constexpr unsigned kAgeDrop=0x2F6155;
constexpr unsigned char kAgeDropCode[]={0x48,0x8B,0xBB,0x40,0x01,0x00,0x00,0x33,0xF6,0x48,0x85,0xFF,0x74,0x71,0x4C,0x8B,
    0x83,0x48,0x01,0x00,0x00,0x66,0x0F,0x1F,0x44,0x00,0x00,0x4C,0x8B,0x8B,0x38,0x01,0x00,0x00,0x33,0xD2,0x49,0x8B,0xC0,
    0x49,0xF7,0xF1,0x48,0x8B,0x83,0x28,0x01,0x00,0x00,0x48,0x6B,0xCA,0x70,0x39,0x74,0x01,0x60};

using UpdateFn=void(__fastcall*)(void*,void*,void*,void*);
void* next[kClassCount]{};
bool hooked[kClassCount]{};
SRWLOCK lock=SRWLOCK_INIT;
ts::Stretched<512> stretched;   // far more rounds than ever die within one flame's life
std::atomic<bool> faultSaid{false},refusedSaid{false};

std::uint64_t Live(const unsigned char* strip) noexcept { return *reinterpret_cast<const std::uint64_t*>(strip+ts::kCount); }

void Stretch(unsigned char* round,const Class& c) noexcept {
    const bool dead=(round[kDead]&1)!=0;
    const bool empty=Live(round+c.flame)==0 && (c.smoke==0 || Live(round+c.smoke)==0);
    AcquireSRWLockExclusive(&lock);
    const bool due=stretched.Due(reinterpret_cast<std::uintptr_t>(round),dead,empty);   // kept at scale 1 too
    ReleaseSRWLockExclusive(&lock);
    if(!due)return;
    const int scale=smokecap::ShrinkScale(Cfg().trailShrinkScale);
    if(!ts::StretchStrip(round+c.flame,scale) && !refusedSaid.exchange(true))
        Log("TRAILSHRINK %s %p: its flame's ring is not a strip's (left stock; logged once)",c.name,static_cast<void*>(round));
}

template<std::size_t I> void __fastcall UpdateHook(void* b,void* a2,void* a3,void* a4) noexcept {
    __try { Stretch(static_cast<unsigned char*>(b),kClasses[I]); }
    __except(EXCEPTION_EXECUTE_HANDLER) {
        if(!faultSaid.exchange(true))Log("TRAILSHRINK %s %p: a fault reading its flame (left stock; logged once)",kClasses[I].name,b);
    }
    reinterpret_cast<UpdateFn>(next[I])(b,a2,a3,a4);
}
void* const kHooks[]={reinterpret_cast<void*>(&UpdateHook<0>),reinterpret_cast<void*>(&UpdateHook<1>),
                      reinterpret_cast<void*>(&UpdateHook<2>),reinterpret_cast<void*>(&UpdateHook<3>),
                      reinterpret_cast<void*>(&UpdateHook<4>),reinterpret_cast<void*>(&UpdateHook<5>)};
static_assert(sizeof(kHooks)/sizeof(kHooks[0])==kClassCount);
}  // namespace

bool InstallTrailShrink() noexcept {
    __try {
        if(!Matches(kAgeDrop,kAgeDropCode,sizeof(kAgeDropCode))){Log("HOOK trailshrink=0 (unexpected EDF.dll code: the strip's age step)");return false;}
        int count=0;
        for(std::size_t i=0;i<kClassCount;++i){
            const auto slot=reinterpret_cast<void**>(image+kClasses[i].vtable)+kSlotUpdate;
            if(*slot!=image+kClasses[i].update)Log("TRAILSHRINK %s update: chaining onto %p (another hook)",kClasses[i].name,*slot);
            hooked[i]=edf::ChainVtableSlot(slot,kHooks[i],&next[i]);
            count+=hooked[i];
        }
        Log("HOOK trailshrink=%d/%u (a dead round's flame shrinks from its tail TrailShrinkScale=%d times slower)",count,
            static_cast<unsigned>(kClassCount),Cfg().trailShrinkScale);
        return count==static_cast<int>(kClassCount);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void ResetTrailShrink() noexcept {
    AcquireSRWLockExclusive(&lock);
    stretched.Reset();
    ReleaseSRWLockExclusive(&lock);
}
}  // namespace crew
