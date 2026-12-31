#include "unit_step_logic.h"
#include "unit_stats.h"
#include "step_ab_logic.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

using namespace crew::unitstep;
namespace {
unsigned checks=0;
#define CHECK(x) do {++checks;if(!(x)){std::printf("failed line %d: %s\n",__LINE__,#x);std::exit(1);}} while(false)
std::atomic<unsigned> hits[1000]{};
unsigned discarded[1000]{};
unsigned failures=0;
volatile int* bad=nullptr;
void Item(unsigned i) noexcept {
    ++hits[i];
    if(i<failures)*bad=7;
}
void Discard(unsigned i) noexcept { ++discarded[i]; }
void Dispatch(unsigned threads,bool partial,unsigned faults) {
    failures=faults;
    for(unsigned i=0;i<1000;++i){hits[i]=0;discarded[i]=0;}
    const Batch batch{"test",nullptr,Item,Discard};
    Work ctx{&batch,1,Span{{0,1000}}};
    std::vector<std::thread> pool;
    if(partial) {
        // Stop at a deterministic boundary so the caller has a nonempty tail.
        for(unsigned i=0;i<threads;++i)pool.emplace_back([&ctx] {
            for(unsigned k=0;k<31;++k)ctx.Next();
        });
        for(auto& t:pool)t.join();
        CHECK(ctx.next==31*threads);
    } else {
        for(unsigned i=0;i<threads;++i)pool.emplace_back(Work::Row,&ctx,i);
        for(auto& t:pool)t.join();
    }
    if(partial)Work::Row(&ctx,0);
    bool disabled=false;
    CHECK(ctx.Finish(disabled)==faults);
    CHECK(disabled==(faults!=0));
    if(faults)CHECK(ctx.faults[0].code==EXCEPTION_ACCESS_VIOLATION);
    for(unsigned i=0;i<1000;++i) {
        CHECK(hits[i]==1);
        CHECK(discarded[i]==unsigned(i<faults || faults>Work::kCapacity));
    }
}
}
int main() {
    for(unsigned n=0;n<=8;++n)for(unsigned mask=0;mask<(1u<<n);++mask) {
        Span span{};
        for(unsigned j=0;j<n;++j)span.first[j+1]=span.first[j]+((mask>>j)&1 ? j+1 : 0);
        unsigned item=0,b=0,i=0;
        for(unsigned j=0;j<n;++j)if((mask>>j)&1)for(unsigned k=0;k<=j;++k) {
            CHECK(Locate(span,n,item++,b,i));CHECK(b==j && i==k);
        }
        CHECK(!Locate(span,n,item,b,i));
    }
    for(unsigned items:{0u,1u,3u,4u,5u,7u,8u,1000u})for(unsigned workers:{0u,1u,7u,31u}) {
        CHECK(BatchSize(items)==(items<5 ? 0u : items));
        const auto n=(std::min)({workers+1,(items+3)/4,16u});
        CHECK(RowsFor(items,workers)==(n<2 ? 0u : n));
    }
    const std::uint32_t base=0xffffff00u;
    using crew::unitstats::Mode;
    using crew::unitstats::ModeOf;
    CHECK(ModeOf(true,false)==Mode::wheels && ModeOf(false,true)==Mode::seats);
    CHECK(ModeOf(false,false)==Mode::stock && ModeOf(true,true)==Mode::split);
    for(unsigned i=0;i<4800;++i) {
        const std::uint32_t step=base+i;
        const auto s=crew::stepab::TurnOf(step-base,crew::stepab::kUnits);
        CHECK(s.segment==i/600 && s.counted==(i%600>=420));
        CHECK(s.on==(i/600%2 ? static_cast<int>(crew::stepab::Item::units) : -1));
    }
    for(unsigned n:{1u,4u,8u}){Dispatch(n,false,0);Dispatch(n,true,0);}
    Dispatch(8,false,3);Dispatch(4,false,65);
    std::printf("unit_step %u checks\n",checks);
}
