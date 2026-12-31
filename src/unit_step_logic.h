#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <cstring>

namespace crew::unitstep {
struct StepArg { float dt; std::int32_t remaining,count; std::uint32_t step; };
static_assert(sizeof(StepArg)==16);
constexpr unsigned kMaxBatches=8,kMaxRows=16,kSettleSteps=60;
struct Fault { unsigned count; unsigned long code; const void* at; unsigned batch,item; };
extern thread_local bool onItem;
using AddInput=void(*)(const void*,std::size_t) noexcept;
#pragma warning(push)
#pragma warning(disable:4324) // Keep adjacent replies on different cache lines.
template<class T> struct alignas(64) Output {
    unsigned char before[64];
    T value;
    unsigned char after[64];
    Output() noexcept : value{} {}
    bool Guard(bool arm) noexcept {
        if(arm) {
            std::memset(before,0xA5,sizeof before);
            std::memset(after,0x5A,sizeof after);
            return true;
        }
        for(unsigned j=0;j<64;++j)if(before[j]!=0xA5 || after[j]!=0x5A)return false;
        return true;
    }
};
#pragma warning(pop)
struct Batch {
    const char* name;
    unsigned(*begin)(const StepArg&) noexcept;
    void(*item)(unsigned) noexcept;
    void(*discard)(unsigned) noexcept;
    void(*inputs)(AddInput) noexcept=nullptr;
    bool(*guard)(unsigned,bool) noexcept=nullptr;
};
struct AuditCounts {
    unsigned torn,overrun;
    bool Changed(const AuditCounts& before) const noexcept {
        return torn!=before.torn || overrun!=before.overrun;
    }
};
struct Audit {
    std::uint64_t before[kMaxBatches];
    static inline thread_local std::uint64_t hash;
    static void Add(const void* p,std::size_t size) noexcept {
        const auto* bytes=static_cast<const unsigned char*>(p);
        for(std::size_t i=0;i<size;++i)hash=(hash^bytes[i])*1099511628211ull;
    }
    bool Inspect(const Batch& batch,unsigned b,unsigned count,bool arm,AuditCounts& stats) noexcept {
        if(!count)return false;
        if(batch.guard)for(unsigned i=0;i<count;++i)if(!batch.guard(i,arm))++stats.overrun;
        if(!batch.inputs)return false;
        hash=14695981039346656037ull;
        batch.inputs(Add);
        if(arm)before[b]=hash;
        else if(before[b]!=hash){++stats.torn;return true;}
        return false;
    }
};
struct Span { unsigned first[kMaxBatches+1]; };
inline bool Locate(const Span& span,unsigned batches,unsigned item,unsigned& batch,unsigned& index) noexcept {
    for(unsigned b=0;b<batches;++b)if(item<span.first[b+1]) {
        batch=b;index=item-span.first[b];return true;
    }
    return false;
}
constexpr unsigned kItemsPerRow=4;
constexpr unsigned BatchSize(std::size_t items) noexcept {
    return items>kItemsPerRow ? static_cast<unsigned>(items) : 0;
}
constexpr unsigned RowsFor(unsigned items,unsigned workers) noexcept {
    unsigned n=items/kItemsPerRow+(items%kItemsPerRow!=0);
    if(n>kMaxRows)n=kMaxRows;
    if(n>workers)n=workers+1;
    return n<2 ? 0 : n;
}
struct Side { bool split,counted; unsigned segment; };
constexpr Side SideOf(std::uint32_t steps,unsigned seconds) noexcept {
    if(!seconds)return {true,true,0};
    const unsigned length=(seconds>60 ? 60 : seconds)*60;
    const unsigned segment=steps/length;
    return {((segment+1)&2)!=0,steps%length>=kSettleSteps,segment};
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
    template<bool audit=false> void RunItem(unsigned b,unsigned i) noexcept {
        if constexpr(audit)onItem=true;
        __try { batches[b].item(i); }
        __except(Record(GetExceptionInformation(),b,i)) {
            if constexpr(audit)onItem=false;
            return;
        }
        if constexpr(audit)onItem=false;
    }
    template<bool audit=false> bool Next() noexcept {
        const unsigned n=next.fetch_add(1,std::memory_order_relaxed);
        unsigned b,i;
        if(!Locate(span,size,n,b,i))return false;
        RunItem<audit>(b,i);
        return true;
    }
    static void Row(void* context,unsigned) noexcept {
        auto& w=*static_cast<Work*>(context);
        while(w.Next()) {}
    }
    static void AuditRow(void* context,unsigned) noexcept {
        auto& w=*static_cast<Work*>(context);
        while(w.Next<true>()) {}
    }
    // The pool has joined. Overflow invalidates every reply, including successes.
    unsigned Finish(bool& disabled,bool auditFailed=false) const noexcept {
        const unsigned count=errors.load();
        if(count || auditFailed)disabled=true;
        if(count>kCapacity || auditFailed) {
            for(unsigned b=0;b<size;++b)
                for(unsigned i=0;i<span.first[b+1]-span.first[b];++i)batches[b].discard(i);
        } else for(unsigned n=0;n<count;++n)batches[faults[n].batch].discard(faults[n].item);
        return count;
    }
};
} // namespace crew::unitstep
