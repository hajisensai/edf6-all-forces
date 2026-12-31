#include "team_wake.h"
#include "team_wake_logic.h"
#include "config.h"
#include "coop_prefilter.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "edf/host.h"
#include "edf/memory.h"
#include "edf/patch.h"
#include "step_ab.h"
#include <chrono>
#include <cstring>
#include <utility>

namespace crew {
namespace teamwake {
namespace {
struct Fingerprint { unsigned begin,end; std::uint64_t fnv; };
constexpr Fingerprint kSlot9[]{
    {0x31ED40,0x31ED8F,0xC40D10FE25BE0C33}, {0x335110,0x335223,0x798C1D76CF3B93B5},
    {0x3589E0,0x358A05,0x843C3DB93D6020CE}, {0x368250,0x36830E,0xEA663223E8772C88},
    {0x373FC0,0x374229,0x6C24B7FF3E7DF131}, {0x37C6A0,0x37C8A1,0x6DFA79F2231F6DCB},
    {0x37EDF0,0x37EF87,0x95FA0DEFC4E27958}, {0x385240,0x385602,0x6C84A58A64A2A1F4},
    {0x3983C0,0x39858B,0xBF1F6B7791F87DF2}, {0x3A4940,0x3A4AE9,0x83D55699E3AEB6CB},
    {0x3B3BA0,0x3B3ECF,0x34E80DE6EB71A110}, {0x3C0620,0x3C06DE,0x26E84DD1BC5AC166},
    {0x3CBA30,0x3CBBF8,0xFA6F33298CB3E549}, {0x3D5F40,0x3D60EA,0x4843912ADB5C2AD1},
    {0x3E1E40,0x3E213E,0xCBAEADCF33003C50}, {0x3EE070,0x3EE2EC,0xB79172990BB7AC67},
    {0x3F64A0,0x3F6967,0x4DE64AC70026DD4A}, {0x3FB4D0,0x3FB728,0x06E5BEDFDE987026},
    {0x400FD0,0x4011FF,0xBB343D9DF7137342}, {0x40AE10,0x40AE65,0x670DA88BC86E450E},
    {0x4200C0,0x42017F,0x310C74F21745C14C}, {0x4A8F80,0x4A8FCC,0x9DDC48864B2FE5AC},
    {0x4B3790,0x4B38EB,0xFDB2F1730F8FB445}, {0x4BC780,0x4BC8A0,0x56D787758757D68D},
    {0x4C6240,0x4C6647,0xD5742D33B85BAF4B}, {0x4DFF60,0x4E0002,0xF842D856CB01DC2A},
    {0x4E6B70,0x4E6CB1,0xADBCDE7DB30369CB}, {0x4EBAF0,0x4EBC94,0x616806EF42162CC0},
    {0x4EFC50,0x4EFE12,0xC85ECE79C1DFBE93}, {0x4F3600,0x4F37E2,0x0AD90D1348985E1A},
    {0x4F6FB0,0x4F7182,0xF3E8D9162916D8FB}, {0x4F93E0,0x4F9524,0xBDA5329C6815E5D1},
    {0x503A70,0x504714,0xD4935C152D9D7531}, {0x5158A0,0x5158DB,0xD958AF978183A8A5},
    {0x519340,0x519345,0x796068CBF0C373DF}, {0x526E00,0x526E3A,0x224272E6EB553FE5},
    {0x52EDE0,0x52EEB5,0xEB704D6EA4FB6F63}, {0x536EC0,0x53700F,0x25B29D31894463D6},
    {0x53E690,0x53E74E,0x4EE7064BBCB3B674}, {0x54A530,0x54A968,0xC583043BD06B1420},
    {0x555480,0x555573,0xB6E15E2CFACD7F1E}, {0x567250,0x56763E,0x6CEF04C726C1B668},
    {0x572810,0x572D0C,0xDA8E54393D903A1D}, {0x598FD0,0x599649,0x8DA2B241A89F3C98},
    {0x5B6540,0x5B6A02,0x65DDF6F67C757723}, {0x5C4BB0,0x5C4C93,0xF59A5B823E0C1E46},
    {0x5C59E0,0x5C5B63,0x5C92BD16936FDFD6}, {0x5E3B50,0x5E3B6C,0x110FEE9E14A613F4},
    {0x5EAB60,0x5EABC2,0xB368D38474BC72B7}, {0x60ACC0,0x60AE76,0x7D0DC34E22387412},
    {0x612AB0,0x612D0A,0x8C2F11FCA04E28DE}, {0x62ECB0,0x62EE5B,0xB7967C75326C974C},
    {0x644130,0x64434F,0x5755FD16AEE76CDE}, {0x652E70,0x653042,0x01F3DCDB31E02A45},
    {0x673850,0x673A21,0xFC479D2F294DCA2F}
};
constexpr Fingerprint kRequired[]{
    {0x5E1D00,0x5E1E15,0x551EAE3FDACCE80D}, {0x54E3F0,0x54E430,0x65FF79B361F05825},
    {0x548D50,0x548E38,0x386B5FD486F6261D},
    {0x54A970,0x54AA2B,0x74613F37FBD12DE0}, {0x54B010,0x54BA61,0x3B873211A1A51A8D}
};

// Slot 10. The roster needs only that it does nothing of its own with the wake message; EDF6Coop, loaded first, hooks its
// head for damage messages, which the wake is not (coop_prefilter.h).
constexpr Fingerprint kPrefilter{0x54AA50,0x54AABB,0x43093546A0FF1B46};
static_assert(kWake!=0x10000000);

constexpr unsigned kIds[]{
    0x20B3350,0x20B335C,0x20B3360,0x20B33A4,0x20B33C8,0x20B33CC,0x20B33D0,0x20B33D4,
    0x20B33D8,0x20B33DC,0x20B33E0,0x20B3798,0x20B379C,0x20B37A0,0x20B37A4,0x20B37A8,
    0x20B37B4,0x20B37B8,0x20B37BC
};

bool NativeCodeMatches(const Fingerprint& f) noexcept {
    if(!edf::Readable(image+f.begin,f.end-f.begin))return false;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned i=f.begin;i<f.end;++i)hash=(hash^image[i])*1099511628211ull;
    return hash==f.fnv;
}
bool PrefilterMatches() noexcept {
    if(NativeCodeMatches(kPrefilter))return true;
    const auto* const head=image+kPrefilter.begin;
    if(!edf::Readable(head,kPrefilter.end-kPrefilter.begin))return false;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned i=0;i<kPrefilter.end-kPrefilter.begin;++i)
        hash=(hash^(i<sizeof coop_prefilter::kHead ? coop_prefilter::kHead[i] : head[i]))*1099511628211ull;
    const auto* const thunk=coop_prefilter::Jump(head);
    const void* const handler=hash==kPrefilter.fnv && thunk && edf::Readable(thunk,sizeof coop_prefilter::kThunk) ?
        coop_prefilter::Handler(thunk,head+sizeof coop_prefilter::kHead) : nullptr;
    HMODULE owner=nullptr;
    const HMODULE coop=GetModuleHandleW(L"EDF6Coop.dll");
    if(coop && handler && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                             static_cast<LPCWSTR>(handler),&owner) && owner==coop) {
        Log("TEAMWAKE %X carries EDF6Coop's damage pre-filter: wakes pass it untouched",kPrefilter.begin);
        return true;
    }
    Log("TEAMWAKE %X is neither stock nor EDF6Coop's hook: %02X %02X %02X %02X %02X",kPrefilter.begin,
        head[0],head[1],head[2],head[3],head[4]);
    return false;
}

using Slots=std::array<const void*,3>;
struct Entry {
    const void* table=nullptr;
    Slots slots{};
    Class kind=Class::unknown;
    Slots Read() const noexcept { return Rd<Slots>(table,9*sizeof(void*)); }
    void Update(const Slots& now) noexcept {
        slots=now;
        kind=Class::always;
        if(slots[1]!=image+0x54AA50 || slots[2]!=image+0x54A970)return;
        for(const auto& f:kSlot9)if(slots[0]==image+f.begin) {
            kind=Class::inert;
            return;
        }
    }
};
std::array<Entry,512> cache{};
std::array<Entry*,512> registered{};
std::size_t used=0;
bool idsClear=true;

Class ClassifyTable(const void* table) noexcept {
    if(!idsClear || !edf::InImage(image,table,12*sizeof(void*)))return Class::always;
    auto i=((reinterpret_cast<std::uintptr_t>(table)>>3)*0x9E3779B97F4A7C15ull)>>55;
    for(std::size_t n=0;n<cache.size();++n,i=(i+1)&511) {
        Entry& entry=cache[i];
        if(!entry.table) {
            entry.table=table;
            entry.Update(entry.Read());
            registered[used++]=&entry;
        }
        if(entry.table==table)return entry.kind;
    }
    return Class::always;
}

bool ChangedClasses() noexcept {
    bool clear=true;
    for(unsigned id:kIds)clear&=Rd<unsigned>(image,id)!=kWake;
    bool changed=clear!=idsClear;
    if(changed && !clear)Log("TEAMWAKE message id clash");
    idsClear=clear;
    // A removed member can only come back via this scan, since the roster no longer sees its table.
    for(std::size_t i=0;i<used;++i) {
        Entry& entry=*registered[i];
        const auto now=entry.Read();
        if(now!=entry.slots) {
            entry.Update(now);
            changed=true;
        }
    }
    return changed;
}

Rosters rosters(ClassifyTable,ChangedClasses);
void Inserted(void* row,void* o) noexcept { rosters.Inserted(row,o); }
void Erased(void* row,void* o) noexcept { rosters.Erased(row,o); }
void Mismatch(int team,void* o) noexcept {
    static unsigned logged=0;
    if(logged<32) {
        ++logged;
        Log("TEAMWAKE MISMATCH team=%d object=%p",team,o);
    }
}

struct ManagerLock {
    CRITICAL_SECTION* lock;
    explicit ManagerLock(void* mgr) noexcept :
        lock(reinterpret_cast<CRITICAL_SECTION*>(static_cast<unsigned char*>(mgr)+target_grid::kMgrLock)) {
        EnterCriticalSection(lock);
    }
    ~ManagerLock() { LeaveCriticalSection(lock); }
};
using Clock=std::chrono::steady_clock;
Clock::duration elapsed{};
unsigned timingDepth=0;
struct Timer {
    bool active;
    Clock::time_point start{};
    explicit Timer(bool enabled) noexcept : active(enabled) {
        if(active && !timingDepth++)start=Clock::now();
    }
    ~Timer() {
        if(active && !--timingDepth)elapsed+=Clock::now()-start;
    }
};

using BroadcastFn=void(__fastcall*)(void*,int,unsigned,void*);
void* stockNext=nullptr;
bool wasStock=false;

void __fastcall Broadcast5E1D00(void* mgr,int team,unsigned message,void* payload) {
    if(team==-1)return;
    ManagerLock guard(mgr);
    if(team<0 || static_cast<std::uint64_t>(team)>=Rd<std::uint64_t>(mgr,target_grid::kMgrTeamCount)) {
        Log("TEAMWAKE team out of range %d",team);
        return;
    }
    const auto& cfg=Cfg();
    Timer timer(cfg.perfProbe!=0);
    if(!cfg.teamWakeFast || !stepab::On(stepab::Item::teamWake)) {
        wasStock=true;
        if(ChangedClasses())rosters.ResleptAll();
        const auto* rows=Rd<const unsigned char*>(mgr,target_grid::kMgrRows);
        const auto count=Rd<std::uint64_t>(rows+static_cast<std::size_t>(team)*target_grid::kRowBytes,target_grid::kRowSize);
        ++rosters.stats.broadcasts;
        rosters.stats.members+=count;
        rosters.stats.visited+=count;
        reinterpret_cast<BroadcastFn>(stockNext)(mgr,team,message,payload);
        return;
    }
    if(wasStock) {
        wasStock=false;
        rosters.ResleptAll();
    }
    rosters.mismatch=cfg.debug ? Mismatch : nullptr;
    rosters.Broadcast(mgr,team,message,payload);
}

void __fastcall Reactivate(void* o) {
    reinterpret_cast<void(__fastcall*)(void*)>(image+0x548D50)(o);
    if(Rd<unsigned char>(o,target_grid::kObjSearchable))return;
    if(void* mgr=Rd<void*>(image,0x20B2978)) {
        ManagerLock guard(mgr);
        rosters.ResleptAll();
    }
}

bool Refuse(unsigned address) noexcept {
    Log("TEAMWAKE REFUSED %X",address);
    return false;
}
}  // namespace
}  // namespace teamwake

bool InstallTeamWake() noexcept {
    using namespace teamwake;
    if(!image || !TargetGridInstalled())return Refuse(0x5E0C52);
    for(const auto& f:kRequired)if(!NativeCodeMatches(f))return Refuse(f.begin);
    if(!PrefilterMatches())return Refuse(kPrefilter.begin);
    for(const auto& f:kSlot9)if(!NativeCodeMatches(f))return Refuse(f.begin);

    constexpr unsigned char entry[]{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x18,0x56,0x57,0x41,0x56};
    unsigned char call[5];
    std::memcpy(call,image+0x54B6AC,sizeof(call));
    bool changed=false;
    if(!edf::RedirectCall(image+0x54B6AC,image+0x548D50,reinterpret_cast<void*>(&Reactivate),changed) || !changed)
        return Refuse(0x54B6AC);
    if(!edf::DetourEntry(image+0x5E1D00,entry,sizeof(entry),reinterpret_cast<void*>(&Broadcast5E1D00),&stockNext)) {
        unsigned char now[5];
        std::memcpy(now,image+0x54B6AC,sizeof(now));
        if(!edf::PatchCode(image+0x54B6AC,now,call,sizeof(call)))Log("TEAMWAKE rollback failed 54B6AC");
        return Refuse(0x5E1D00);
    }
    SetTeamSetListener({Inserted,Erased});
    stepab::Ready(stepab::Item::teamWake,&Config::teamWakeFast);
    Log("TEAMWAKE installed");
    return true;
}

void ReportTeamWake(unsigned frames) noexcept {
    using namespace teamwake;
    void* const mgr=stockNext ? Rd<void*>(image,0x20B2978) : nullptr;
    if(!mgr)return;
    Stats s;
    Clock::duration spent{};
    {
        // Broadcasts count under the manager lock, from any thread.
        ManagerLock guard(mgr);
        s=std::exchange(rosters.stats,{});
        spent=std::exchange(elapsed,{});
    }
    if(!frames || !Cfg().perfProbe)return;
    const double ms=std::chrono::duration<double,std::milli>(spent).count();
    Log("PERF TEAMWAKE %u frames: broadcasts %llu, members %llu, visited %llu, rebuilds %llu, "
        "shadow checked/mismatched %llu/%llu, wall %.4f ms/frame",
        frames,s.broadcasts,s.members,s.visited,s.rebuilds,s.checked,s.mismatched,ms/frames);
}
}  // namespace crew
