#include "unit_step.h"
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
#include <algorithm>
#include <cstring>
#include <intrin.h>

namespace crew::unitstep {
namespace {
Batch groups[kMaxBatches]{};
unsigned registered=0,faultLogs=0;
bool installed=false,disabled=false,split=false,wanted=false,noPoolLogged=false,bound=false;
std::uint32_t base=0;
Segment seg{};
struct Counts { unsigned seats,used,cars,casts,castused,rows,faults; AuditCounts audit; };
Counts counts{};
long long started=0;
double tickMs=0;
unsigned rotation=0;
unsigned statsSeconds=0;
std::uint32_t statsBase=0;
OriginShiftHook shift([](const float*) noexcept { Reset(); });

void ConfigureStats(unsigned seconds) noexcept {
    if(statsSeconds==seconds)return;
    unitstats::Reset();
    statsSeconds=seconds;
    if(seconds && seconds*60<=unitstats::kWarm)
        Log("UNITSTATS off: UnitStats=%u s, warm-up=%u s",seconds,unitstats::kWarm/60);
}

long long Tick() noexcept {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
void Print() noexcept {
    if(!rotation && !seg.steps && !counts.faults && !counts.audit.torn && !counts.audit.overrun)return;
    const double n=seg.steps ? seg.steps : 1;
    const unsigned size=(std::min)(seg.steps,4096u);
    const unsigned p=size ? (size*95-1)/100 : 0;
    if(size)std::nth_element(seg.each,seg.each+p,seg.each+size);
    Log("PERF UNITSTEP seg=%u side=%s steps=%u slot4=%.4f p95=%.4f begin=%.4f wait=%.4f guns=%.4f wheels=%.4f "
        "seats=%u used=%u stock=%u cars=%u casts=%u castused=%u caststock=%u rows=%.1f faults=%u torn=%u overrun=%u",
        seg.index,seg.split ? "split" : "stock",seg.steps,seg.slot4/n,seg.each[p],seg.begin/n,seg.wait/n,
        seg.guns/n,seg.wheels/n,counts.seats,counts.used,counts.seats-counts.used,counts.cars,counts.casts,
        counts.castused,counts.casts-counts.castused,counts.rows/n,counts.faults,counts.audit.torn,counts.audit.overrun);
}
void Clear(unsigned index,bool on) noexcept {
    seg={};seg.index=index;seg.split=on;counts={};
}
template<bool audit> bool Execute(Work& ctx,unsigned rows) noexcept {
    Audit check;
    const auto inspect=[&](bool arm) noexcept {
        for(unsigned b=0;b<ctx.size;++b) {
            const unsigned n=ctx.span.first[b+1]-ctx.span.first[b];
            check.Inspect(ctx.batches[b],b,n,arm,counts.audit);
        }
    };
    if constexpr(audit)inspect(true);
    constexpr auto row=audit ? Work::AuditRow : Work::Row;
    const bool dispatched=RunHavokRows(row,&ctx,rows);
    if(!dispatched)row(&ctx,0);
    if constexpr(audit)inspect(false);
    return dispatched;
}
bool Dispatch(const Batch* batches,unsigned size,const Span& span,unsigned workers) noexcept {
    const unsigned rows=RowsFor(span.first[size],workers);
    if(!rows)return false;
    Work ctx{batches,size,span};
    const auto start=started ? Tick() : 0;
    const auto before=counts.audit;
    const bool dispatched=Cfg().unitStepAudit ? Execute<true>(ctx,rows) : Execute<false>(ctx,rows);
    if(started){seg.wait+=(Tick()-start)*tickMs;counts.rows+=rows;}
    const bool corrupt=counts.audit.Changed(before);
    const unsigned errors=ctx.Finish(disabled,corrupt);
    if(errors || corrupt) {
        counts.faults+=errors+unsigned(corrupt);
        if(unitstats::active) {
            unitstats::execution.faults+=errors+unsigned(corrupt);
            unitstats::execution.disabled=true;
        }
        split=wanted=false;
        if(corrupt)Log("UNITSTEP FAULT audit torn=%u overrun=%u",counts.audit.torn-before.torn,
                       counts.audit.overrun-before.overrun);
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
    const auto start=Cfg().perfProbe ? Tick() : 0;
    split=wanted=false;started=0;
    const bool enabled=Cfg().enabled && Cfg().unitDecideMT;
    if(enabled)SeeFrame(nullptr);
    const auto now=SceneStepNow().count;
    const unsigned seconds=static_cast<unsigned>(Cfg().unitStepRotate);
    if(!bound || rotation!=seconds) {
        if(bound) {
            if(start)Print();
            Clear(0,false);
        }
        base=now;bound=true;rotation=seconds;
        seg.split=enabled && !seconds;
    }
    const auto side=SideOf(now-base,seconds);
    const bool on=enabled && side.split;
    if(seg.index!=side.segment || seg.split!=on) {
        if(start)Print();
        Clear(side.segment,on);
    }
    ConfigureStats(static_cast<unsigned>(Cfg().unitStats));
    const unsigned length=statsSeconds*60;
    if(length>unitstats::kWarm) {
        if(!unitstats::active)statsBase=now;
        const auto elapsed=now-statsBase;
        // Statistics own their clock. Only the actual SideOf rotation decides which side ran.
        unitstats::Step(now,elapsed/length,on,elapsed%length,length);
    }
    if(!disabled && (arg.count<1 || arg.remaining<0 || arg.remaining>=arg.count || !(arg.dt>0))) {
        disabled=true;
        ++counts.faults;
        if(unitstats::active)++unitstats::execution.faults;
        Log("UNITSTEP FAULT StepArg dt=%g remaining=%d count=%d",arg.dt,arg.remaining,arg.count);
    }
    if(unitstats::active)unitstats::execution.disabled=disabled;
    if(side.counted)started=start;
    if(!on || disabled)return;
    wanted=true;
    const unsigned workers=HavokRowWorkers();
    if(!workers) {
        if(!noPoolLogged){Log("UNITSTEP no Havok workers");noPoolLogged=true;}
        return;
    }
    FlushObjectUpdates();
    Span span{};
    for(unsigned b=0;b<registered;++b)span.first[b+1]=span.first[b]+groups[b].begin(arg);
    if(started)seg.begin+=(Tick()-started)*tickMs;
    split=Dispatch(groups,registered,span,workers);
    if(split && unitstats::active)++unitstats::execution.dispatched;
}
void __fastcall Slot4End(void* lock) noexcept {
    const auto end=started ? Tick() : 0;
    reinterpret_cast<void(__fastcall*)(void*)>(image+0xDB04B0)(lock);
    if(started) {
        const double ms=(end-started)*tickMs;
        seg.each[seg.steps++%4096]=static_cast<float>(ms);
        seg.slot4+=ms;
        started=0;
    }
    split=false;
}
} // namespace

bool Add(const Batch& b) noexcept {
    if(!installed || registered>=kMaxBatches || !b.begin || !b.item || !b.discard)return false;
    groups[registered++]=b;
    return true;
}
bool Wanted() noexcept { return wanted && !disabled; }
bool Split() noexcept { return split; }
bool RunItems(const char* name,unsigned count,void(*item)(unsigned) noexcept,void(*discard)(unsigned) noexcept) noexcept {
    if(!Wanted())return false;
    const Batch batch{name,nullptr,item,discard};
    return Dispatch(&batch,1,Span{{0,count}},HavokRowWorkers());
}
Timed::Timed(Part p) noexcept : at(started ? Tick() : 0),part(p) {
    if(at && part==Part::wheels)++counts.cars;
}
Timed::~Timed() {
    if(at && started)(part==Part::guns ? seg.guns : seg.wheels)+=(Tick()-at)*tickMs;
}
void Count(Part p,bool used) noexcept {
    if(used && unitstats::active)
        ++(p==Part::guns ? unitstats::execution.used : unitstats::execution.castused);
    if(!started)return;
    if(p==Part::guns){++counts.seats;counts.used+=used;}
    else {++counts.casts;counts.castused+=used;}
}
void Reset() noexcept {
    started=0;bound=split=wanted=false;Clear(0,false);
}
void Report(unsigned) noexcept {
    if(!rotation && Cfg().perfProbe){Print();Clear(0,seg.split);}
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
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    tickMs=1000.0/static_cast<double>(hz.QuadPart);
    installed=true;
    Log("UNITSTEP installed");
    ConfigureStats(static_cast<unsigned>(Cfg().unitStats));
    return true;
}
} // namespace crew::unitstep
