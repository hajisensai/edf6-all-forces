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
    std::atomic<std::uint64_t> allocations{0},retries{0},recovered{0},unexpected{0};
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

std::uintptr_t Read(void* archive,void* destination,std::uint32_t* size,unsigned index,std::uint64_t& generation) noexcept {
    const auto run=scratch::Run(buffers,enabled.load(std::memory_order_acquire),
                                static_cast<scratch::Archive*>(archive),destination,size,index,
                                reinterpret_cast<GrowFn>(image+kGrow),
                                reinterpret_cast<ArchiveReadFn>(image+kArchiveRead),&Drop);
    generation=run.generation;
    if(run.borrowed) {
        if(run.capacity)++counters.reads;
        if(run.reused)++counters.hits;
        auto peak=counters.high.load(std::memory_order_relaxed);
        while(peak<run.capacity && !counters.high.compare_exchange_weak(peak,run.capacity,std::memory_order_relaxed)){}
    }
    if(run.allocations)counters.allocations.fetch_add(run.allocations,std::memory_order_relaxed);
    if(run.held)++counters.privateReads;
    if(run.retried) {
        ++counters.retries;
        if(run.Success())++counters.recovered;
    }
    if(run.unexpected)++counters.unexpected;
    if(!run.Success())++counters.failures;
    return run.result;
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
        Log("HDSTREAM scratch cumulative archives=%llu max_bytes_sum=%llu reads=%llu reused=%llu largest=%llu private=%llu errors=%llu "
            "bad_alloc=%llu retries=%llu recovered=%llu foreign=%llu",
            counters.opened.load(),counters.requested.load(),counters.reads.load(),counters.hits.load(),
            counters.high.load(),counters.privateReads.load(),counters.failures.load(),counters.allocations.load(),
            counters.retries.load(),counters.recovered.load(),counters.unexpected.load());
}
} // namespace scratchio
