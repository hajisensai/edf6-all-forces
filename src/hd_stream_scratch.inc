// The two calls are enabled only as a pair and only after ReadDds has
// been installed. Unrelated archives and existing buffers stay native.
namespace scratchio {
using OpenFn=bool(__fastcall*)(scratch::Archive*,const void*);
using GrowFn=bool(__fastcall*)(scratch::Vector*,std::size_t);
using FreeFn=void(__fastcall*)(scratch::Vector*);
thread_local const scratch::Archive* opening=nullptr;
thread_local bool lastQueued=false;
std::atomic<bool> enabled{false};
scratch::Bank buffers;
struct Counters {
    std::atomic<std::uint64_t> opened{0},requested{0},reads{0},hits{0},privateReads{0},failures{0},high{0};
};
Counters counters;
void Drop(scratch::Vector& v) noexcept {
    if(v.data)reinterpret_cast<FreeFn>(image+kDrop)(&v);
}
void Reset() noexcept {
    if(!enabled.load(std::memory_order_acquire))return;
    scratch::Vector old{};
    buffers.Reset(old);
    Drop(old);
}
bool __fastcall Open(scratch::Archive* a,const void* path) {
    const auto* prior=opening;
    opening=enabled.load(std::memory_order_acquire) ? a : nullptr;
    bool ok=false;
    __try {ok=reinterpret_cast<OpenFn>(image+kOpen)(a,path);}
    __finally {opening=prior;}
    return ok;
}
bool __fastcall Reserve(scratch::Vector* v,std::size_t n) {
    if(opening && scratch::MayDefer(*opening,v,n)) {
        counters.opened.fetch_add(1,std::memory_order_relaxed);
        counters.requested.fetch_add(n,std::memory_order_relaxed);
        // The native false branch skips zero fill and keeps the empty
        // vector valid. The archive header has already been installed.
        return false;
    }
    return reinterpret_cast<GrowFn>(image+kGrow)(v,n);
}

std::uintptr_t Read(void* archive,void* destination,std::uint32_t* size,unsigned index) {
    const auto native=reinterpret_cast<ArchiveReadFn>(image+kArchiveRead);
    auto* const a=static_cast<scratch::Archive*>(archive);
    if(!enabled.load(std::memory_order_acquire) || !a || !scratch::Deferred(*a))
        return native(archive,destination,size,index);
    const auto n=scratch::Need(*a,index);
    if(!n) {
        counters.failures.fetch_add(1,std::memory_order_relaxed);
        return 0; // invalid member: never issue a read to an empty buffer
    }
    const auto grow=reinterpret_cast<GrowFn>(image+kGrow);
    scratch::Lease loan{};
    buffers.Take(loan,*a);
    auto& v=loan.view.buffer;
    if(v.data && v.capacity>=n)counters.hits.fetch_add(1,std::memory_order_relaxed);
    else if(!grow(&v,n) || !v.data || v.capacity<n) {
        Drop(v);
        counters.privateReads.fetch_add(1,std::memory_order_relaxed);
        // Allocation pressure: retain an ordinary archive-private buffer.
        if(!grow(&a->buffer,n) || !a->buffer.data || a->buffer.capacity<n) {
            counters.failures.fetch_add(1,std::memory_order_relaxed);
            return 0;
        }
        a->buffer.used=n;
        return native(archive,destination,size,index);
    }
    v.used=n;
    auto peak=counters.high.load(std::memory_order_relaxed);
    while(peak<v.capacity && !counters.high.compare_exchange_weak(peak,v.capacity,std::memory_order_relaxed)){}
    counters.reads.fetch_add(1,std::memory_order_relaxed);
    std::uintptr_t result=0;
    __try {result=native(&loan.view,destination,size,index);}
    __finally {
        const bool ok=(result&255u)!=0;
        if(!ok)++counters.failures;
        buffers.Return(loan,*a,ok);
        Drop(v);
    }
    return result;
}
bool Install() noexcept {
    __try {
        if(!ScratchSupported([](unsigned at,const unsigned char* b,std::size_t n){return Matches(at,b,n);}))return false;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    bool changed=false;
    if(!RedirectCall(image+kOpenSite,image+kOpen,reinterpret_cast<void*>(&Open),changed) || !changed)return false;
    changed=false;
    if(!RedirectCall(image+kScratchSite,image+kGrow,reinterpret_cast<void*>(&Reserve),changed) || !changed)return false;
    enabled.store(true,std::memory_order_release);
    return true;
}
void Report() noexcept {
    if(enabled.load(std::memory_order_acquire))
        Log("HDSTREAM scratch cumulative archives=%llu max_bytes_sum=%llu reads=%llu reused=%llu largest=%llu private=%llu errors=%llu",
            counters.opened.load(),counters.requested.load(),counters.reads.load(),counters.hits.load(),
            counters.high.load(),counters.privateReads.load(),counters.failures.load());
}
} // namespace scratchio
