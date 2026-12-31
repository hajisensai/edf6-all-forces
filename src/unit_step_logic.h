#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>

namespace crew::unitstep {
struct StepArg { float dt; std::int32_t remaining,count; std::uint32_t step; };
static_assert(sizeof(StepArg)==16);
constexpr unsigned kMaxBatches=8,kMaxRows=16,kSettleSteps=60;
struct Fault { unsigned count; unsigned long code; const void* at; unsigned batch,item; };
struct Batch {
    const char* name;
    unsigned(*begin)(const StepArg&) noexcept;
    void(*item)(unsigned) noexcept;
    void(*discard)(unsigned) noexcept;
};
struct Span { unsigned first[kMaxBatches+1]; };
inline bool Locate(const Span& span,unsigned batches,unsigned item,unsigned& batch,unsigned& index) noexcept {
    for(unsigned b=0;b<batches;++b)if(item<span.first[b+1]) {
        batch=b;index=item-span.first[b];return true;
    }
    return false;
}
constexpr unsigned RowsFor(unsigned items,unsigned workers) noexcept {
    unsigned n=items/4+(items%4!=0);
    if(n>kMaxRows)n=kMaxRows;
    if(n>workers)n=workers+1;
    return n<2 ? 0 : n;
}
struct Side { bool split,counted; unsigned segment; };
constexpr Side SideOf(std::uint32_t steps,unsigned seconds) noexcept {
    if(!seconds)return {true,true,0};
    const unsigned length=(seconds>60 ? 60 : seconds)*60;
    const unsigned segment=steps/length;
    return {(segment&1)!=0,steps%length>=kSettleSteps,segment};
}
struct Segment {
    unsigned index,steps; bool split;
    double slot4,begin,wait,guns,wheels;
    float each[4096];
};

struct Work {
    const Batch* batches;
    unsigned size;
    Span span;
    std::atomic<unsigned> next{0},errors{0};
    static constexpr unsigned kCapacity=64;
    Fault faults[kCapacity]{};

    int Record(EXCEPTION_POINTERS* info,unsigned b,unsigned i) noexcept {
        const unsigned n=errors.fetch_add(1,std::memory_order_relaxed);
        const auto& record=*info->ExceptionRecord;
        if(n<kCapacity)faults[n]={n+1,record.ExceptionCode,record.ExceptionAddress,b,i};
        return EXCEPTION_EXECUTE_HANDLER;
    }
    void RunItem(unsigned b,unsigned i) noexcept {
        __try { batches[b].item(i); }
        __except(Record(GetExceptionInformation(),b,i)) { return; }
    }
    bool Next() noexcept {
        const unsigned n=next.fetch_add(1,std::memory_order_relaxed);
        unsigned b,i;
        if(!Locate(span,size,n,b,i))return false;
        RunItem(b,i);
        return true;
    }
    static void Row(void* context,unsigned) noexcept {
        auto& w=*static_cast<Work*>(context);
        while(w.Next()) {}
    }
    // The pool has joined. Overflow invalidates every reply, including successes.
    unsigned Finish(bool& disabled) const noexcept {
        const unsigned count=errors.load();
        if(count)disabled=true;
        if(count>kCapacity) {
            for(unsigned b=0;b<size;++b)
                for(unsigned i=0;i<span.first[b+1]-span.first[b];++i)batches[b].discard(i);
        } else for(unsigned n=0;n<count;++n)batches[faults[n].batch].discard(faults[n].item);
        return count;
    }
};
} // namespace crew::unitstep
