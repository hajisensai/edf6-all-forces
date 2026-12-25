// Fast dynamic bodies that sink into the ground (docs/plans/plan-2026-11-29-map-redesign.md A4, docs/re/map-redesign-re-havok.md
// §2): the stock quality library (0xE13BA0, world+0x930) gives DEBRIS .. WELDED discrete AABB expansion and only a
// clip-sphere breach policy, so a body moving more than its expansion in a step passes through thin ground. Ragdolls
// (corpses, the EDF4.1 UFO robot's wreck: 0x6E40B0 -> 0x6ED480 mode 4) take their part data's quality (+0xCC, 1 or
// 7+), the car / tank chassis WELDED (7) from its model. ini BodyQualityUpgrade moves them to presets that cast:
//   ragdolls  RagdollQuality (default FULL_CAST 13): the four reads of the part's quality byte go through the plugin's
//             256-byte table (body_quality_logic.h BuildTable; identity while off), so the change applies at the next
//             SetQuality / mode switch of each ragdoll, live.
//   chassis   ChassisQuality (default VEHICLE 9): from the car step's final setLinVel (physics.cpp ChassisSetLinVel),
//             the write interface's setBodyQuality (slot 37) once, the original kept to put back when switched off.
// Only stock presets that cast less continuously than the target move (Upgrade); STATIC, user qualities and presets
// already as good stay. The library is checked against the stock presets once a world (BodyQualityFrame): a
// library not as expected leaves everything stock, one log line.
// Not touched: ShellCase_RB (0x2C5560 / 0x2C58C7, DEBRIS) is the ejected shell casing (cosmetic, numerous).
// BodyFlipBackface (experimental, default off): body flag 0x2000 on the chassis through slots 43 / 44 (add / clear
// flags). Where the engine reads that bit is not known (0xE5CC20 registers collision dispatchers by a feature mask, it
// does not read body flags); only an in-game A/B can say what it does.
#include "body_quality_logic.h"
#include "creep_probe.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "patches.h"
#include "memory.h"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace crew {
namespace {
using namespace bodyquality;

constexpr std::size_t kHavokGlobal=0x20B2958;   // g; the hknp world *(g+0x68)
constexpr std::size_t kHknpWorld=0x68;
constexpr std::size_t kWrapperId=0xF0,kWrapperWorld=0x100,kWorldOf=0x58,kWorldIface=0x18;
constexpr std::size_t kIfaceBodies=0x20,kIfaceManager=0x08,kManagerCount=0x20;
constexpr std::size_t kBodyStride=0xB0,kBodyFlags=0x54,kBodyQuality=0x89;
constexpr std::size_t kBodyManagerVtable=0x18BC9C0;
using IfaceFn=void(__fastcall*)(void* iface,std::uint32_t id,std::uint32_t arg,std::uint32_t mode,std::uint32_t queue);

alignas(64) unsigned char table[256];   // the caves read it as plain bytes; written whole on the game thread
bool installed=false;
std::atomic<bool> wanted{false},flipWanted{false};
std::atomic<int> ragdollTarget{kFullCastId},chassisTarget{kVehicle};
// The current world's library as checked: written by FrameRelease (game thread), read by the car steps too.
std::atomic<const void*> checkedWorld{nullptr};
std::atomic<bool> libraryOk{false};

void WriteTable(bool on,unsigned target) noexcept {
    std::uint8_t next[256];
    BuildTable(next,on,target);
    volatile unsigned char* out=table;
    for(unsigned q=0;q<256;++q)out[q]=next[q];
}
void RebuildTable() noexcept {
    WriteTable(installed && libraryOk.load() && wanted.load(std::memory_order_relaxed),
               static_cast<unsigned>(ragdollTarget.load(std::memory_order_relaxed)));
}

bool LibraryIsStock(const unsigned char* world,unsigned& badId) noexcept {
    badId=0xFF;
    const auto* lib=At<const unsigned char*>(world,kWorldLibrary);
    if(!lib || !Readable(lib+kLibEntries,kEntryStride*kPresetCount))return false;
    for(unsigned i=0;i<kPresetCount;++i) {
        const unsigned char* e=lib+kLibEntries+kEntryStride*i;
        const Entry got{At<std::uint32_t>(e,kEntrySupported),At<std::uint32_t>(e,kEntryRequested),
                        At<std::int32_t>(e,kEntryRangePolicy),At<std::int32_t>(e,kEntryWeldPolicy)};
        if(!IsStock(got,i)){badId=i;return false;}
    }
    return true;
}

// ---- the chassis ledger: what the plugin changed on which chassis body, to put back ----
struct Changed {
    const void* wrapper;
    std::uint32_t id;
    std::uint8_t original,applied;   // applied == original: quality untouched
    bool flipped;                    // the plugin set body flag 0x2000
};
constexpr int kMostChanged=64;
Changed changed[kMostChanged];
int changedCount=0;
SRWLOCK ledgerLock=SRWLOCK_INIT;

void Drop(int i) noexcept { changed[i]=changed[--changedCount]; }

struct Chassis { unsigned char* iface; unsigned char* body; std::uint32_t id; };
bool ChassisBody(const void* wrapper,Chassis& out) noexcept {
    const auto* worldWrapper=At<const unsigned char*>(wrapper,kWrapperWorld);
    auto* world=worldWrapper ? At<unsigned char*>(worldWrapper,kWorldOf) : nullptr;
    if(!world || world!=checkedWorld.load())return false;   // only the world whose library was checked
    unsigned char* const iface=world+kWorldIface;
    const unsigned char* const mgr=iface+kIfaceManager;
    if(At<const void*>(iface,0)!=image+kIfaceVtable || At<const void*>(mgr,0)!=image+kBodyManagerVtable)return false;
    const std::uint32_t id=At<std::uint32_t>(wrapper,kWrapperId);
    if((id&0xFFFFFF)>=At<std::uint32_t>(mgr,kManagerCount))return false;
    auto* bodies=At<unsigned char*>(iface,kIfaceBodies);
    if(!bodies)return false;
    out={iface,bodies+std::size_t(id&0xFFFFFF)*kBodyStride,id};
    return true;
}
void Call(const Chassis& c,std::size_t slot,std::uint32_t arg) noexcept {
    const auto fn=At<IfaceFn>(At<const void*>(c.iface,0),slot*8);
    fn(c.iface,c.id,arg,0,0);   // as 0x6ED2D0: mode 0, the queued-notify argument 0
}

// Under the ledger's lock (car steps may run on the step workers). Called under __try (BodyQualityChassis).
void ChassisLocked(const void* wrapper,const Chassis& c) noexcept {
    const bool on=libraryOk.load() && wanted.load(std::memory_order_relaxed) && !creep::Off(creep::kQuality);
    const bool flip=on && flipWanted.load(std::memory_order_relaxed);
    const unsigned target=static_cast<unsigned>(chassisTarget.load(std::memory_order_relaxed));
    const std::uint8_t now=At<std::uint8_t>(c.body,kBodyQuality);
    const bool hasFlip=(At<std::uint32_t>(c.body,kBodyFlags)&kBodyFlagFlipBackface)!=0;
    int at=-1;
    for(int i=0;i<changedCount;++i)if(changed[i].wrapper==wrapper){at=i;break;}
    // An entry for another body, or a quality the game has set since: the game's again, forgotten.
    if(at>=0 && (changed[at].id!=c.id || now!=changed[at].applied)){Drop(at);at=-1;}
    Changed e=at>=0 ? changed[at] : Changed{wrapper,c.id,now,now,false};
    const std::uint8_t want=on ? Upgrade(e.original,target) : e.original;
    if(now!=want){Call(c,kSlotSetQuality,want);e.applied=want;}
    if(flip && !hasFlip && !e.flipped){Call(c,kSlotAddFlags,kBodyFlagFlipBackface);e.flipped=true;}
    if(!flip && e.flipped){Call(c,kSlotClearFlags,kBodyFlagFlipBackface);e.flipped=false;}
    const bool keep=e.applied!=e.original || e.flipped;
    if(at>=0) { if(keep)changed[at]=e; else Drop(at); }
    else if(keep && changedCount<kMostChanged)changed[changedCount++]=e;
    else if(keep) {
        // No room: put this one back now rather than leave a change nothing remembers.
        if(e.applied!=e.original)Call(c,kSlotSetQuality,e.original);
        if(e.flipped)Call(c,kSlotClearFlags,kBodyFlagFlipBackface);
    }
}
void ChassisStep(const void* wrapper) noexcept {
    Chassis c{};
    if(!ChassisBody(wrapper,c))return;
    AcquireSRWLockExclusive(&ledgerLock);
    __try { ChassisLocked(wrapper,c); } __finally { ReleaseSRWLockExclusive(&ledgerLock); }
}
}  // namespace

bool InstallBodyQuality() noexcept {
    if(installed)return true;
    WriteTable(false,kFullCastId);
    for(const Site& s:kSites)
        if(!Matches(s.rva,StockBytes(s),StockSize(s))){Log("BODYQUALITY refused: EDF+%#x is not the ragdoll quality read",s.rva);return false;}
    if(image[kWrapperCall]!=0xE8 || image+kWrapperCall+5+At<std::int32_t>(image,kWrapperCall+1)!=image+kWrapperSetQuality) {
        Log("BODYQUALITY refused: EDF+%#x is not the call of SetQuality EDF+%#x",kWrapperCall,kWrapperSetQuality);return false;
    }
    const std::size_t slots[]={kSlotSetQuality,kSlotAddFlags,kSlotClearFlags};
    const unsigned fns[]={kSetQualityFn,kAddFlagsFn,kClearFlagsFn};
    for(int i=0;i<3;++i)
        if(At<const void*>(image,kIfaceVtable+slots[i]*8)!=image+fns[i]) {
            Log("BODYQUALITY refused: write interface slot %u is not EDF+%#x",static_cast<unsigned>(slots[i]),fns[i]);return false;
        }
    unsigned done=0;
    for(const Site& s:kSites) {
        unsigned char cave[kCaveSize];
        const std::size_t n=BuildCave(s,reinterpret_cast<std::uintptr_t>(table),cave);
        // A site done stays (it reads the identity table: stock); the table only changes once all four are in.
        if(!edf::RedirectToCode(image+s.rva,StockBytes(s),StockSize(s),cave,n,edf::Branch::kCall)) {
            Log("BODYQUALITY refused: EDF+%#x could not be redirected (%u of %u in, all stock)",s.rva,done,
                static_cast<unsigned>(kSiteCount));
            return false;
        }
        ++done;
    }
    installed=true;
    RebuildTable();
    Log("BODYQUALITY ragdoll reads=%u (config %d ragdoll=%s chassis=%s flip=%d)",done,wanted.load(),
        kStock[ragdollTarget.load()].name,kStock[chassisTarget.load()].name,flipWanted.load());
    return true;
}

void SetBodyQuality(bool on,int ragdoll,int chassis,bool flip) noexcept {
    // Validate (config.inc) keeps both in 1..13; a value out of it here would be a bug: the stock quality.
    ragdollTarget.store(ragdoll>0 && ragdoll<kPresetCount ? ragdoll : kStatic,std::memory_order_relaxed);
    chassisTarget.store(chassis>0 && chassis<kPresetCount ? chassis : kStatic,std::memory_order_relaxed);
    flipWanted.store(flip,std::memory_order_relaxed);
    wanted.store(on,std::memory_order_relaxed);
    RebuildTable();
}

void BodyQualityFrame() noexcept {
    if(!installed)return;
    const unsigned char* world=nullptr;
    __try {
        const auto* g=At<const unsigned char*>(image,kHavokGlobal);
        world=g && Readable(g,kHknpWorld+8) ? At<const unsigned char*>(g,kHknpWorld) : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){world=nullptr;}
    if(world==checkedWorld.load())return;
    libraryOk.store(false);   // before the new world is the checked one: never the last world's answer for it
    RebuildTable();
    checkedWorld.store(world);
    AcquireSRWLockExclusive(&ledgerLock);
    changedCount=0;   // the last world's bodies are gone with it
    ReleaseSRWLockExclusive(&ledgerLock);
    unsigned bad=0xFF;
    bool ok=false;
    if(world) {
        __try { ok=LibraryIsStock(world,bad); } __except(EXCEPTION_EXECUTE_HANDLER){ok=false;}
        if(ok)Log("BODYQUALITY library verified (world %p)",world);
        else Log("BODYQUALITY library not stock (world %p, preset %u): quality left stock in this world",world,bad);
    }
    libraryOk.store(ok);
    RebuildTable();
}

void BodyQualityChassis(void* wrapper) noexcept {
    if(!installed || !wrapper)return;
    __try { ChassisStep(wrapper); } __except(EXCEPTION_EXECUTE_HANDLER){}
}
}  // namespace crew
