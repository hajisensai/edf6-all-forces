// Native full motion casts issue synchronous broad-phase queries over
// the expanded swept AABB. Trial in combat profiling only. Both groups
// use exactly one original query per request, in the original order.
namespace hittrial {
constexpr unsigned kMotionCall=0xE81F2D,kMotion=0xEC1480,kQueryCall=0xEC23F6,kQuery=0xE4D480;
using MotionFn=void(*)(void*,unsigned,void*);
using QueryFn=void(*)(void*,const void*,void*);
struct Cost {
    unsigned calls=0,hits=0,kept=0,grew=0;
    LONGLONG ticks=0;
};
struct Series {
    motionhits::Scratch buffer;
    Cost cost[2];
};
thread_local Series* active=nullptr;
thread_local unsigned sequence=0x705533u;
struct Totals {
    std::atomic<unsigned> calls{0},hits{0},kept{0},grew{0};
    std::atomic<LONGLONG> ticks{0};
} totals[2];

void Query(void* world,const void* input,void* output) {
    const auto native=reinterpret_cast<QueryFn>(image+kQuery);
    auto* const trial=active;
    if(!trial || At<const void*>(world,0)!=image+0x18BC9C0)return native(world,input,output);
    const auto* phase=At<const unsigned char*>(world,0x4C0);
    if(!phase || At<const void*>(phase,0)!=image+0x1C21450)return native(world,input,output);
    // Local sequence only. Do not read or consume the simulation RNG.
    sequence^=sequence<<13;sequence^=sequence>>17;sequence^=sequence<<5;
    const bool offer=(sequence&1)!=0;
    LARGE_INTEGER start{},end{};
    QueryPerformanceCounter(&start);
    const bool local=offer && trial->buffer.Offer(output);
    native(world,input,output);
    QueryPerformanceCounter(&end);
    if(offer && !local)return;
    motionhits::Hits list;
    std::memcpy(&list,output,sizeof list);
    auto& entry=trial->cost[local ? 1 : 0];
    entry.ticks+=end.QuadPart-start.QuadPart;
    ++entry.calls;
    entry.hits+=static_cast<unsigned>(list.size);
    if(list.size>0 && list.data==trial->buffer.ids)++entry.kept;
    if(list.data && list.data!=trial->buffer.ids)++entry.grew;
}
void Motion(void* simulation,unsigned motion,void* work) {
    auto* const previous=active;
    alignas(16) Series trial;
    active=&trial;
    __try {reinterpret_cast<MotionFn>(image+kMotion)(simulation,motion,work);}
    __finally {active=previous;}
    for(unsigned i=0;i<2;++i) {
        const auto& cost=trial.cost[i];
        if(!cost.calls)continue;
        auto& t=totals[i];
        t.calls.fetch_add(cost.calls,std::memory_order_relaxed);
        t.hits.fetch_add(cost.hits,std::memory_order_relaxed);
        t.kept.fetch_add(cost.kept,std::memory_order_relaxed);
        t.grew.fetch_add(cost.grew,std::memory_order_relaxed);
        t.ticks.fetch_add(cost.ticks,std::memory_order_relaxed);
    }
}
void Report(double tickMs) noexcept {
    for(unsigned i=0;i<2;++i) {
        auto& t=totals[i];
        const auto calls=t.calls.exchange(0);
        if(calls)Log("PERF HITARRAY local=%u calls=%u hits=%u kept=%u heap=%u ms=%.5f",
                     i,calls,t.hits.exchange(0),t.kept.exchange(0),t.grew.exchange(0),
                     static_cast<double>(t.ticks.exchange(0))*tickMs);
    }
}
bool Supported() noexcept {
    // Input, output, traversal, collector, allocator growth and release
    // are all checked. A mismatch anywhere leaves the engine untouched.
    struct Range {unsigned start,end;std::uint64_t hash;};
    constexpr Range code[]={
        {0xE81D40,0xE82093,0x1504841AB129902Aull},
        {0xEC1480,0xEC544F,0x1DC1494A11E5A08Eull},
        {0xE4D480,0xE4D5CD,0xECF41063653B622Cull},
        {0x16060A0,0x16062F9,0xEBBD70C42BECB389ull},
        {0x15FBA80,0x15FBFE4,0x75B3413D9C41E746ull},
        {0x1605DC0,0x1605EAD,0x3B228A7C11065113ull},
        {0x107320,0x1073A2,0x71FC12B2E67413AAull},
        {0x97C890,0x97CA40,0xAF0C7232DB96B08Dull},
        {0x97B150,0x97B1F3,0xD2DED69D30D3B9Aull},
    };
    for(const auto& range:code)
        if(!solvepairs::MatchesBody(range.start,range.end,range.hash))return false;
    return At<const void*>(image,0x18C20D8+0x10)==image+0xE81D40 &&
           At<const void*>(image,0x1C21450+0x78)==image+0x16060A0;
}
void Install() noexcept {
    if(!Cfg().debug || !Cfg().perfCombat || Cfg().perfProbe>=2 || !Cfg().havokCastCull || !usePool)return;
    if(!Supported()){Log("HAVOKMT motion hit list: signature mismatch, original storage retained");return;}
    bool motion=false,query=false;
    // A query can borrow only within Motion. Either hook alone leaves
    // the storage unchanged. The profiler chains on top of Motion.
    if(RedirectCall(image+kMotionCall,image+kMotion,reinterpret_cast<void*>(&Motion),motion))
        RedirectCall(image+kQueryCall,image+kQuery,reinterpret_cast<void*>(&Query),query);
    Log("HAVOKMT motion hit list trial motion=%d query=%d inline=%u",motion,query,motionhits::kLocalIds);
}
} // namespace hittrial
