#include "unit_step.h"
#include "step_ab.h"
#include "unit_stats.h"
#include "unit_stats_logic.h"
#include "config.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "havok_mt.h"
#include "object_update_mt.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene.h"
#include <cstdio>
#include <cstring>
#include <intrin.h>

namespace crew::unitstep {
namespace {
Batch groups[kMaxBatches]{};
unsigned registered=0,faultLogs=0;
bool installed=false,disabled=false,split=false,noPoolLogged=false;
AuditCounts auditCounts{};
unsigned statsSeconds=0;
OriginShiftHook shift([](const float*) noexcept { Reset(); });

void ConfigureStats(unsigned seconds) noexcept {
    if(statsSeconds==seconds)return;
    unitstats::Reset();
    statsSeconds=seconds;
    if(seconds && seconds*60<=unitstats::kWarm)
        Log("UNITSTATS off: UnitStats=%u s, warm-up=%u s",seconds,unitstats::kWarm/60);
}

int Note(char* buffer,std::size_t size) noexcept {
    const auto n=adoption;
    adoption={};
    return std::snprintf(buffer,size,"units seats=%u used=%u casts=%u castused=%u",n.seats,n.used,n.casts,n.castused);
}
void Disable() noexcept {
    disabled=true;
    split=false;
    stepab::Unready(stepab::Item::wheels);
    stepab::Unready(stepab::Item::seats);
}
template<bool audit> bool Execute(Work& ctx,unsigned rows) noexcept {
    Audit check;
    const auto inspect=[&](bool arm) noexcept {
        for(unsigned b=0;b<ctx.size;++b) {
            const unsigned n=ctx.span.first[b+1]-ctx.span.first[b];
            check.Inspect(ctx.batches[b],b,n,arm,auditCounts);
        }
    };
    if constexpr(audit)inspect(true);
    constexpr auto row=audit ? Work::AuditRow : Work::Row;
    // RunHavokRows scopes stepab::Blocked to the dispatch and join inside the pool.
    const bool dispatched=RunHavokRows(row,&ctx,rows);
    if(!dispatched)row(&ctx,0);
    if constexpr(audit)inspect(false);
    return dispatched;
}
bool Dispatch(const Batch* batches,unsigned size,const Span& span,unsigned workers) noexcept {
    const unsigned rows=RowsFor(span.first[size],workers);
    if(!rows)return false;
    Work ctx{batches,size,span};
    const auto before=auditCounts;
    const bool dispatched=Cfg().unitStepAudit ? Execute<true>(ctx,rows) : Execute<false>(ctx,rows);
    const bool corrupt=auditCounts.Changed(before);
    const unsigned errors=ctx.Finish(disabled,corrupt);
    if(errors || corrupt) {
        if(unitstats::active) {
            unitstats::execution.faults+=errors+unsigned(corrupt);
            unitstats::execution.disabled=true;
        }
        Disable();
        if(corrupt)Log("UNITSTEP FAULT audit torn=%u overrun=%u",auditCounts.torn-before.torn,
                       auditCounts.overrun-before.overrun);
        for(unsigned n=0;n<errors && faultLogs<8;++n,++faultLogs) {
            const auto& f=ctx.faults[n];
            Log("UNITSTEP FAULT %s %u %08lX %p",batches[f.batch].name,f.item,f.code,f.at);
        }
    }
    return dispatched && !disabled;
}
__declspec(noinline) void __fastcall StepLists(void* system) noexcept {
    const auto arg=*reinterpret_cast<const StepArg*>(static_cast<unsigned char*>(_AddressOfReturnAddress())+8+0x38);
    reinterpret_cast<void(__fastcall*)(void*)>(image+0x1195F20)(system);
    split=false;
    const bool enabled=Cfg().enabled && Cfg().unitDecideMT;
    const bool wheels=enabled && stepab::On(stepab::Item::wheels);
    const bool seats=enabled && stepab::On(stepab::Item::seats);
    ConfigureStats(static_cast<unsigned>(Cfg().unitStats));
    const unsigned length=statsSeconds*60;
    if(wheels || seats || length>unitstats::kWarm)SeeFrame(nullptr);
    if(length>unitstats::kWarm)
        unitstats::Step(SceneStepNow().count,unitstats::ModeOf(wheels,seats),length);
    if(!disabled && (arg.count<1 || arg.remaining<0 || arg.remaining>=arg.count || !(arg.dt>0))) {
        Disable();
        if(unitstats::active)++unitstats::execution.faults;
        Log("UNITSTEP FAULT StepArg dt=%g remaining=%d count=%d",arg.dt,arg.remaining,arg.count);
    }
    if(unitstats::active)unitstats::execution.disabled=disabled;
    if(disabled || (!wheels && !seats))return;
    const unsigned workers=HavokRowWorkers();
    if(!workers) {
        if(!noPoolLogged){Log("UNITSTEP no Havok workers");noPoolLogged=true;}
        return;
    }
    FlushObjectUpdates();
    Span span{};
    for(unsigned b=0;b<registered;++b)span.first[b+1]=span.first[b]+groups[b].begin(arg);
    split=Dispatch(groups,registered,span,workers);
    if(split && unitstats::active)++unitstats::execution.dispatched;
}
void __fastcall Slot4End(void* lock) noexcept {
    reinterpret_cast<void(__fastcall*)(void*)>(image+0xDB04B0)(lock);
    split=false;
}
} // namespace

bool Add(const Batch& b) noexcept {
    if(!installed || registered>=kMaxBatches || !b.begin || !b.item || !b.discard)return false;
    groups[registered++]=b;
    return true;
}
bool Split() noexcept { return split; }
void Reset() noexcept {
    split=false;
    adoption={};
}
bool Install() noexcept {
    constexpr unsigned char lea[]={0x48,0x8D,0x54,0x24,0x38,0xFF,0x50,0x38};
    constexpr unsigned char original[][5]={{0xE8,0xE9,0xCC,0xFF,0xFF},{0xE8,0x37,0x72,0xC1,0xFF}};
    constexpr unsigned sites[]={0x1199232,0x1199274},targets[]={0x1195F20,0xDB04B0};
    void* hooks[]={reinterpret_cast<void*>(&StepLists),reinterpret_cast<void*>(&Slot4End)};
    if(!image || std::memcmp(image+0x119912C,lea,sizeof lea)){Log("UNITSTEP off: 119912C");return false;}
    for(unsigned i=0;i<2;++i) {
        bool changed=false;
        auto* site=image+sites[i];
        if(std::memcmp(site,original[i],5) || !edf::RedirectCall(site,image+targets[i],hooks[i],changed) || !changed) {
            Log("UNITSTEP off: %X",sites[i]);
            for(unsigned j=0;j<i+unsigned(changed);++j) {
                auto* at=image+sites[j];
                if(!edf::PatchCode(at,at,original[j],5))Log("UNITSTEP rollback failed %X",sites[j]);
            }
            return false;
        }
    }
    stepab::AddNote(&Note);
    installed=true;
    Log("UNITSTEP installed");
    ConfigureStats(static_cast<unsigned>(Cfg().unitStats));
    return true;
}
} // namespace crew::unitstep
