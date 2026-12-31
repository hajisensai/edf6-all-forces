// Memory primitives shared by EDF6VehicleCrew and EDF6AutoTurret: one copy (the two plugins had drifted
// apart: only one had the region cache and the E9 tail-jump redirect).
#include "edf/memory.h"
#include "edf/step_prefetch.h"
#include "edf/page_prediction.h"
#include <memory>
#include <atomic>
#include <psapi.h>
#include <algorithm>
#include <cstring>
namespace edf {
// The plugin asks this many times per object per frame (WastedFire / PickTarget per gunner per enemy, the jets' and
// crews' frames): hundreds to thousands of asks a frame in a battle.
//
// VirtualQuery was the answer and the cost: it describes the run of like pages from the asked page to the end of the
// region, so the kernel walks the page tables over all of it, and a game heap region is hundreds of MB. With ~100
// ants and the NPC tanks fighting them it was 35% of the game thread, with the grand battle 47% (~7 ms a frame;
// tools/perfrun.py, 2026-11-07). Its answer was also cached badly: the run starts at the asked page, so a pointer
// lower in the same region never hit, and asked again from there to the end.
//
// So the pages themselves are asked: QueryWorkingSetEx tells each page's protection, in time by the number of pages
// asked, not by the region. It knows only pages in the working set (Valid); any other page (paged out, reserved,
// free, a guard page, whose PTE is never valid) is asked with VirtualQuery as before. The answers are kept per thread
// by page for the tick (each frame or so), as the regions were, so a page freed and remapped is asked again.
// Why the tick and not the game frame (weighed 2026-11-08, stress:100 at 131 ms a frame re-asking pages ~8 times a
// frame): the tick (GetTickCount64, ~16 ms) is the longest a page's answer is trusted, and a window no longer than it
// is the condition (a page the game decommits meanwhile is read on our word). A frame window bounded by it ("the
// shorter of the two": a new epoch when the frame or the tick moves) answers from the cache exactly as the tick alone
// at stress (a frame there spans ~8 ticks, the tick moves first every time) and less at 60 fps (frame ~= tick: their
// two edges both end a window); only a window longer than the tick saves asks, and that is the trust this code does
// not give. Besides, memory.cpp is both plugins' and any thread's (AutoTurret, Coop callbacks, the plugins' own
// threads): a frame epoch would be the game thread's notion pushed into a shared primitive. So the asks are cut where
// they are made instead: PrefetchReadable for a batch, and no ask for an object known live (seat.h IsAnyPlayerSelf).
// Not a probing read: touching a PAGE_GUARD page (a thread's stack guard) would take the guard away.
namespace {
constexpr std::uintptr_t kPage=0x1000;
// What a page allows, as Readable checks it: 0 nothing (or not known), else these bits.
constexpr unsigned char kRead=1,kWrite=2;
unsigned char Allows(DWORD protect) noexcept {
    if(protect&(PAGE_NOACCESS|PAGE_GUARD)) return 0;
    switch(protect&0xff) {
    case PAGE_READWRITE: case PAGE_WRITECOPY: case PAGE_EXECUTE_READWRITE: case PAGE_EXECUTE_WRITECOPY:
        return kRead|kWrite;
    case PAGE_READONLY: case PAGE_EXECUTE_READ:
        return kRead;
    default:
        return 0;
    }
}

// Four ways per bucket. Game arenas separated by powers of two used to
// evict one another before the next vehicle in the same step.
struct StepPrefetch;
struct PageCache {
    static constexpr int kSize=16384,kWays=4;
    static_assert(kSize/kWays==(1<<12),"page bucket hash uses the top twelve bits");
    struct Entry { std::uintptr_t pageAllows; ULONGLONG tick; };
    Entry e[kSize];
    struct Reply {
        prediction::ReplyIndex index;
        Entry pages[prediction::kTrace];
        ULONGLONG stamp;
        unsigned valid,history;
        Entry* Lookup(std::uintptr_t page,unsigned published) noexcept {
            const unsigned id=index.Find(pages,page,published);
            // bit 3: current, resident and answered by the worker. A
            // nonresident page has no permission until the normal OS path.
            if(!id || !(pages[id-1].pageAllows&8u))return nullptr;
            return pages+id-1;
        }
    };
    Reply* reply;
    ULONGLONG replyTick;
    __declspec(noinline) Entry* Prediction(std::uintptr_t page,Reply& answers,unsigned published) noexcept {
        auto* known=answers.Lookup(page,published);
        if(!known)return nullptr;
        // Populate hot TLS buckets on demand only. Do not evict any
        // current demand entry just to promote a worker answer.
        auto& dest=Slot(page);
        if(dest.tick==answers.stamp)return known;
        dest=*known;
        known->pageAllows=page;
        return &dest;
    }
    __forceinline Entry* Bucket(std::uintptr_t page) noexcept {
        const auto first=((page/kPage)*0x9E3779B97F4A7C15ull >> 52)*kWays;
        return e+first;
    }
    // Search without ranking replacement candidates. Slot zero dominates
    // dense walks. For a collision, pick the first matching way in reverse
    // order so MSVC can use conditional moves on the same cache line.
    __forceinline Entry* Find(std::uintptr_t page) noexcept {
        static_assert(kWays==4,"the unrolled lookup must cover the entire bucket");
        auto* set=Bucket(page);
        if((set[0].pageAllows&~(kPage-1))==page)return set;
        Entry* hit=(set[3].pageAllows&~(kPage-1))==page ? set+3 : nullptr;
        if((set[2].pageAllows&~(kPage-1))==page)hit=set+2;
        if((set[1].pageAllows&~(kPage-1))==page)hit=set+1;
        return hit;
    }
    __declspec(noinline) Entry* Partial(std::uintptr_t page,ULONGLONG now) noexcept;
    __forceinline Entry* Current(std::uintptr_t page,ULONGLONG now) noexcept {
        auto* hit=Find(page);
        if(hit && hit->tick==now)return hit;
        if(replyTick==now && reply)return Prediction(page,*reply,prediction::kTrace);
        return window ? Partial(page,now) : nullptr;
    }
    __forceinline Entry& Slot(std::uintptr_t page) noexcept {
        if(auto* hit=Find(page))return *hit;
        auto* set=Bucket(page);
        auto* oldest=set;
        for(int i=1;i<kWays;++i)if(set[i].tick<oldest->tick)oldest=&set[i];
        return *oldest;
    }
    // Adjacent queries in last tick's traversal are candidates for a batch
    // on the next miss. Save addresses only, never access rights. No touching
    // the pages and no VirtualQuery for speculative addresses.
    static constexpr unsigned kTrace=prediction::kTrace;
    PrefetchStats prefetched;
    StepPrefetch* window;
    bool renderHistory;
    // Heavy steps straddle two OS ticks. If the last tick only saw
    // post-physics pages, the one before it still has the input pages.
    // Keep a third history for large battles. A fixed step spanning
    // several OS ticks can otherwise forget the input phase before
    // the next one. It is consumed by the worker only, at lower priority.
    // Every permission still comes from this tick's working-set query.
    std::uintptr_t recent[4][kTrace];
    prediction::Trail trail;
    unsigned writing,count,previous,older,third,cursor;
    ULONGLONG traceTick,priorTick,thirdTick;
    void Rotate(ULONGLONG now) noexcept {
        if(traceTick==now)return;
        if(count==0) {
            // An idle OS tick (or back-to-back BeginPrediction before any new
            // demand asks) must not push an empty slice and evict real history.
            traceTick=now;
            return;
        }
        // Heavy battles (Steel Tide / stress) span 35-100 ms per frame. Retaining
        // candidate page *addresses* (never access flags or permissions, which are
        // always queried fresh on the current tick) keeps background prefetch and
        // batching active instead of dropping to 1-page syscalls below 31 FPS.
        third=!renderHistory && now-thirdTick<=768u ? older : 0;
        older=now-priorTick<=512u ? previous : 0;
        previous=now-traceTick<=256u ? count : 0;
        thirdTick=priorTick;priorTick=traceTick;traceTick=now;
        cursor=count=0;
        writing=(writing+1)&3u;
    }
    unsigned Available() const noexcept {return previous+older;}
    std::uintptr_t Candidate(unsigned i) const noexcept {
        return i<previous ? recent[(writing+3)&3u][i]
                          : recent[(writing+2)&3u][i-previous];
    }
    void Observe(std::uintptr_t page,ULONGLONG now) noexcept {
        Rotate(now);
        if(count<kTrace) {
            trail.Remember(page,writing,count);
            recent[writing][count++]=page;
        }
    }
};
// Immutable read-only PE sections registered once at load (EDF.dll .text / .rdata).
// Read-only Readable(ptr, size, false) inside these ranges succeeds without TLS or OS queries.
struct ReadOnlyRange { std::uintptr_t begin,end; };
constexpr unsigned kMaxReadOnlyRanges=8;
ReadOnlyRange readOnlyRanges[kMaxReadOnlyRanges]{};
std::atomic<unsigned> readOnlyRangeCount{0};
std::atomic<bool> memoryDetaching{false};

__forceinline bool InReadOnlyImage(std::uintptr_t at,std::uintptr_t end) noexcept {
    const unsigned n=readOnlyRangeCount.load(std::memory_order_acquire);
    for(unsigned i=0;i<n;++i) {
        if(at>=readOnlyRanges[i].begin && end<=readOnlyRanges[i].end)return true;
    }
    return false;
}

// Made on a thread's first ask, freed when the thread ends (a game or Coop thread that comes and goes leaks nothing).
struct PageCacheOwner {
    PageCache* pages=nullptr;
    bool tried=false;
    ~PageCacheOwner() { if(pages){delete pages->reply;VirtualFree(pages,0,MEM_RELEASE);} }
};
// Trivial TLS pointer keeps MSVC's dynamic TLS guard (_Init_thread_header) off the hot path.
thread_local PageCache* tlsPages=nullptr;
__declspec(noinline) PageCache* InitPages() noexcept {
    thread_local PageCacheOwner owner;
    if(!owner.pages && !owner.tried) {
        owner.tried=true;
        owner.pages=static_cast<PageCache*>(VirtualAlloc(nullptr,sizeof(PageCache),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    }
    tlsPages=owner.pages;
    return tlsPages;
}
__forceinline PageCache* Pages() noexcept {
    return tlsPages ? tlsPages : InitPages();
}

thread_local ReadableStats stats{};
std::uint64_t Qpc() noexcept { LARGE_INTEGER t; QueryPerformanceCounter(&t); return static_cast<std::uint64_t>(t.QuadPart); }

// VirtualQuery's answer for the pages from `at`, the old way: the region cache, then the call.
struct Region { std::uintptr_t base,end; DWORD state,protect; };
bool Query(std::uintptr_t at,MEMORY_BASIC_INFORMATION& mbi,ULONGLONG now) noexcept {
    constexpr int kKept=32;
    thread_local Region kept[kKept];
    thread_local int count=0,next=0;
    thread_local ULONGLONG tick=0;
    if(now!=tick){tick=now;count=0;next=0;}
    for(int i=0;i<count;++i)
        if(at>=kept[i].base && at<kept[i].end) {
            mbi.BaseAddress=reinterpret_cast<void*>(kept[i].base);mbi.RegionSize=kept[i].end-kept[i].base;
            mbi.State=kept[i].state;mbi.Protect=kept[i].protect;
            return true;
        }
    const std::uint64_t t0=Qpc();
    const bool ok=VirtualQuery(reinterpret_cast<void*>(at),&mbi,sizeof(mbi))!=0;
    ++stats.vqCalls;stats.vqTicks+=Qpc()-t0;
    if(!ok)return false;
    const auto base=reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
    kept[next]={base,base+mbi.RegionSize,mbi.State,mbi.Protect};
    next=(next+1)%kKept;
    if(count<kKept)++count;
    return true;
}

bool ReadableByRegion(std::uintptr_t at,std::uintptr_t end,unsigned char need,ULONGLONG now) noexcept {
    while(at<end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if(!Query(at,mbi,now) || mbi.State!=MEM_COMMIT || (Allows(mbi.Protect)&need)!=need) return false;
        const auto next=reinterpret_cast<std::uintptr_t>(mbi.BaseAddress)+mbi.RegionSize;
        if(next<=at) return false;
        at=next;
    }
    return true;
}

// The pages asked at once (an object, a few KB at most); a longer span is asked by region.
constexpr std::uintptr_t kMaxPages=16;
// PrefetchReadable's pages a call (the stack array's size).
constexpr int kPrefetchPages=64;

// What a page asked of the working set allows, kept in `cache` for the tick `now`.
unsigned char Record(PageCache& cache,const PSAPI_WORKING_SET_EX_INFORMATION& ask,ULONGLONG now,
                     unsigned char need=0) noexcept {
    const auto page=reinterpret_cast<std::uintptr_t>(ask.VirtualAddress);
    unsigned char allows=0;
    if(ask.VirtualAttributes.Valid) {
        allows=Allows(static_cast<DWORD>(ask.VirtualAttributes.Win32Protection));
    } else {
        // Not in the working set (paged out, never touched, reserved, free, a guard page): VirtualQuery's answer,
        // kept like any other for the tick (Readable never touches the page, so it stays out and would be asked
        // again every time: a trimmed working set would be the old cost back).
        MEMORY_BASIC_INFORMATION mbi{};
        if(Query(page,mbi,now) && mbi.State==MEM_COMMIT) allows=Allows(mbi.Protect);
    }
    // A successful demand check already called Observe for this page.
    // Mark it in the same slot write; speculative and denied pages stay unmarked.
    const auto observed=need && (allows&need)==need ? 4u : 0u;
    cache.Slot(page)={page|allows|observed,now};
    return allows;
}
}  // namespace

namespace {
// Private storage, never a reference to the producing thread's TLS. The
// query only transfers page addresses and OS-reported access bits.
// Reuses a single OS threadpool work item (zero per-tick heap allocations).
struct StepPrefetch {
    enum State : unsigned { kIdle=0,kRunning=1,kDone=2 };
    std::uintptr_t candidates[3*PageCache::kTrace]{};
    PSAPI_WORKING_SET_EX_INFORMATION pages[PageCache::kTrace]{};
    unsigned length=0,primary=0,count=0,primaryCount=0;
    ULONGLONG stamp=0,scheduled=0;
    std::unique_ptr<PageCache::Reply> reply;
    // Publication is one way. Once a prefix has been released only the
    // stream owner may promote its entries or mark them consumed. The
    // worker never visits that prefix again.
    std::atomic<unsigned> published{0};
    std::atomic<unsigned> state{kIdle};
    bool result=false;
    PTP_WORK work=nullptr;
    ~StepPrefetch() {
        if(work && !memoryDetaching.load(std::memory_order_acquire)) {
            WaitForThreadpoolWorkCallbacks(work,TRUE);
            CloseThreadpoolWork(work);
        }
    }
    static VOID CALLBACK WorkProc(PTP_CALLBACK_INSTANCE,PVOID context,PTP_WORK) noexcept {
        auto* self=static_cast<StepPrefetch*>(context);
        self->result=self->Query();
        self->state.store(kDone,std::memory_order_release);
    }
    bool Submit() noexcept {
        if(!work)work=CreateThreadpoolWork(&WorkProc,this,nullptr);
        if(!work)return false;
        result=false;
        state.store(kRunning,std::memory_order_release);
        SubmitThreadpoolWork(work);
        return true;
    }
    bool Query() noexcept {
        // Never point a worker at TLS. The previous private table is
        // returned at a successful handoff and recycled on the next query.
        if(!reply)reply.reset(new(std::nothrow) PageCache::Reply);
        if(!reply)return false;
        count=prediction::CollectIndexed(candidates,length,pages,reply->index,primary,&primaryCount);
        stamp=GetTickCount64();
        reply->stamp=stamp;
        reply->valid=reply->history=0;
        // A single 8192-page syscall holds even the first addresses
        // hostage. Release a small prefix, then amortize the remaining
        // calls in larger batches. Never refresh the batch's timestamp.
        for(unsigned first=0;first<count;) {
            if(first && stamp!=GetTickCount64())return false;
            const unsigned end=(std::min)(count,first+(first || count<=512 ? 512u : 128u));
            const DWORD bytes=static_cast<DWORD>(sizeof(pages[0])*(end-first));
            if(!K32QueryWorkingSetEx(GetCurrentProcess(),pages+first,bytes))return false;
            for(unsigned i=first;i<end;++i) {
                const auto& answer=pages[i];
                const auto page=reinterpret_cast<std::uintptr_t>(answer.VirtualAddress);
                const bool history=i>=primaryCount;
                auto bits=page;
                if(answer.VirtualAttributes.Valid) {
                    bits|=Allows(static_cast<DWORD>(answer.VirtualAttributes.Win32Protection))|(history ? 24u : 8u);
                    ++reply->valid;
                    reply->history+=history;
                }
                reply->pages[i]={bits,stamp};
            }
            first=end;
            if(first<count)published.store(first,std::memory_order_release);
        }
        return true;
    }
} stepPrefetch,renderPrefetch;
std::atomic_flag renderBusy=ATOMIC_FLAG_INIT;

PageCache::Entry* PageCache::Partial(std::uintptr_t page,ULONGLONG now) noexcept {
    auto& q=*window;
    // The sole game owner or the current renderBusy holder owns the
    // request and recycles it only after accepting kDone. The acquire also
    // covers reply allocation, the complete immutable index and the stamp.
    if(q.state.load(std::memory_order_acquire)==StepPrefetch::kIdle)return nullptr;
    const unsigned ready=q.published.load(std::memory_order_acquire);
    if(!ready || q.stamp!=now || now!=GetTickCount64())return nullptr;
    return Prediction(page,*q.reply,ready);
}

void BeginPrediction(PageCache* cache,ULONGLONG now,StepPrefetch& q) noexcept {
    const unsigned st=q.state.load(std::memory_order_acquire);
    if(st!=StepPrefetch::kIdle) {
        // A second start in this tick cannot launch another request.
        // Leave the first reply for the next finish or demand check.
        if(q.scheduled==now)return;
        if(st==StepPrefetch::kRunning)return;
        q.state.store(StepPrefetch::kIdle,std::memory_order_relaxed);
        ++cache->prefetched.dropped;
    }
    cache->Rotate(now);
    if(q.scheduled==now || cache->Available()<256 || cache->cursor+128>cache->Available())return;
    // Contiguous copies instead of a random walk through the live
    // page cache on the calling thread. No pointer into TLS leaves the thread.
    const unsigned first=(std::min)(cache->cursor,cache->previous);
    const unsigned second=cache->cursor-first;
    const unsigned w=cache->writing;
    q.length=cache->previous-first;
    std::memcpy(q.candidates,cache->recent[(w+3)&3u]+first,q.length*sizeof(std::uintptr_t));
    std::memcpy(q.candidates+q.length,cache->recent[(w+2)&3u]+second,(cache->older-second)*sizeof(std::uintptr_t));
    q.length+=cache->older-second;
    q.primary=q.length;
    if(cache->third && q.length<2*PageCache::kTrace && &q==&stepPrefetch) {
        std::memcpy(q.candidates+q.length,cache->recent[(w+1)&3u],cache->third*sizeof(std::uintptr_t));
        q.length+=cache->third;
    }
    q.published.store(0,std::memory_order_relaxed);
    if(q.Submit()) {
        q.scheduled=now;
        ++cache->prefetched.submitted;
        if(cache->window)++cache->prefetched.during;
    }
}

void AcceptPrediction(PageCache* cache,ULONGLONG now,StepPrefetch& q) noexcept {
    if(q.state.load(std::memory_order_acquire)!=StepPrefetch::kDone)return;
    const bool success=q.result;
    q.state.store(StepPrefetch::kIdle,std::memory_order_relaxed);
    if(!success || q.stamp!=now || now!=GetTickCount64()) {++cache->prefetched.dropped;return;}
    ++cache->prefetched.ready;
    if(cache->window)++cache->prefetched.accepted;
    // One ownership swap replaces a burst of up to 8192 main-thread
    // bucket lookups. Only already verified answers for this tick may
    // be consulted. A later request cannot mutate a published table.
    auto* previous=cache->reply;
    cache->reply=q.reply.release();
    cache->replyTick=cache->reply->stamp;
    q.reply.reset(previous);
    cache->prefetched.historyInstalled+=cache->reply->history;
    cache->prefetched.installed+=cache->reply->valid;
}

// Each cache belongs to one thread, which also owns its request
// stream for the duration of the window. Workers never touch the cache.
void PumpPredictions(PageCache* cache,ULONGLONG now) noexcept {
    auto& q=*cache->window;
    if(q.state.load(std::memory_order_acquire)==StepPrefetch::kDone)AcceptPrediction(cache,now,q);
    if(cache->traceTick!=now && q.scheduled!=now)BeginPrediction(cache,now,q);
}
}  // namespace

void ObjectPrefetchWindow(bool open) noexcept {
    if(auto* cache=Pages())cache->window=open ? &stepPrefetch : nullptr;
}
bool BeginInputPrefetch() noexcept {
    auto* cache=Pages();
    if(!cache || cache->window)return false;
    cache->window=&stepPrefetch;
    const auto now=GetTickCount64();
    AcceptPrediction(cache,now,stepPrefetch);
    // A miss in AI may already have rotated the trace into this tick.
    // The unqueried suffix is still useful to the vehicle input loop.
    BeginPrediction(cache,now,stepPrefetch);
    return true;
}
void EndInputPrefetch() noexcept {
    if(auto* cache=Pages();cache && cache->window==&stepPrefetch)cache->window=nullptr;
}
bool BeginRenderPrefetch() noexcept {
    auto* cache=Pages();
    if(!cache || cache->window || renderBusy.test_and_set(std::memory_order_acquire))return false;
    cache->renderHistory=true;
    cache->window=&renderPrefetch;
    PumpPredictions(cache,GetTickCount64());
    return true;
}
void EndRenderPrefetch() noexcept {
    auto* cache=Pages();
    if(!cache || cache->window!=&renderPrefetch)return;
    cache->window=nullptr;
    renderBusy.clear(std::memory_order_release);
}
void StartStepPrefetch() noexcept {
    if(auto* cache=Pages())BeginPrediction(cache,GetTickCount64(),stepPrefetch);
}
void FinishStepPrefetch() noexcept {
    if(auto* cache=Pages())AcceptPrediction(cache,GetTickCount64(),stepPrefetch);
}

PrefetchStats TakePrefetchStats() noexcept {
    auto* const cache=Pages();
    if(!cache)return {};
    const auto was=cache->prefetched;
    cache->prefetched={};
    return was;
}

namespace {
__forceinline void NoteHit(PageCache& cache,PageCache::Entry& hit,std::uintptr_t page,ULONGLONG now) noexcept {
    if(!(hit.pageAllows&4u)){
        if(hit.pageAllows&8u) {
            ++cache.prefetched.hits;
            cache.prefetched.historyHits+=(hit.pageAllows&16u)!=0;
        }
        hit.pageAllows|=4u;cache.Observe(page,now);
    }
    ++stats.pageHits;
}

// Keep the request array, security cookie and system-call bookkeeping
// off the hot path. All pages before first were checked by the caller.
__declspec(noinline) bool QueryPages(PageCache* cache,std::uintptr_t first,std::uintptr_t last,
                                      std::uintptr_t at,std::uintptr_t end,unsigned char need,ULONGLONG now) noexcept {
    // Poll only on the slow path. If the worker has already answered,
    // recheck the range against those replies before asking the OS.
    if(cache->window)PumpPredictions(cache,now);
    // Rotate before probing trail.After so the very first miss of a new OS tick
    // still matches last tick's traversal instead of falling through to cursor[0].
    cache->Rotate(now);
    unsigned remaining=0;
    const auto* follow=cache->Available()>=256 && cache->traceTick==now ?
        cache->trail.After(first,cache->recent,cache->writing,cache->previous,cache->older,cache->third,remaining) : nullptr;
    PSAPI_WORKING_SET_EX_INFORMATION ask[kPrefetchPages];
    int asked=0;
    for(std::uintptr_t page=first;;page+=kPage) {
        if(auto* hit=cache->Current(page,now)) {
            NoteHit(*cache,*hit,page,now);
            if((hit->pageAllows&need)!=need) return false;
        } else {
            cache->Observe(page,now);
            ask[asked]={};
            ask[asked].VirtualAddress=reinterpret_cast<void*>(page);
            ++asked;
        }
        if(page==last) break;
    }
    if(!asked)return true;
    const int required=asked;
    const bool workerBusy=cache->window && cache->window->state.load(std::memory_order_relaxed)!=StepPrefetch::kIdle;
    if(follow) {
        // Ask the OS once for the required pages and a suffix of this same
        // traversal. Never renew old access flags. Speculative replies cannot
        // displace an entry already checked this tick.
        const int maxFollow=workerBusy ? (std::min)(kPrefetchPages,required+24) : kPrefetchPages;
        const unsigned stop=(std::min)(remaining,96u);
        for(unsigned i=0;i<stop && asked<maxFollow;++i) {
            const auto candidate=follow[i];
            if((candidate>=first && candidate<=last) || cache->Current(candidate,now))continue;
            ask[asked++]={reinterpret_cast<void*>(candidate),{}};
        }
    }
    if(asked==required && cache->Available()>=256 && cache->cursor<cache->Available()) {
        // The background query already has a copy of the trace. Ask
        // a moderate prefix while it is in flight, always including
        // every required page. Outside that interval use the full batch.
        const int maxAsk=workerBusy ? 24 : kPrefetchPages;
        const unsigned stop=(std::min)(cache->Available(),cache->cursor+128);
        while(cache->cursor<stop && asked<maxAsk) {
            const auto candidate=cache->Candidate(cache->cursor++);
            if(candidate>=first && candidate<=last)continue;
            if(cache->Current(candidate,now))continue;
            ask[asked]={};
            ask[asked++].VirtualAddress=reinterpret_cast<void*>(candidate);
        }
    }
    const std::uint64_t t0=Qpc();
    const bool got=K32QueryWorkingSetEx(GetCurrentProcess(),ask,static_cast<DWORD>(asked*sizeof(ask[0])))!=0;
    ++stats.wsCalls;stats.wsPages+=static_cast<unsigned>(asked);stats.wsTicks+=Qpc()-t0;
    if(!got) return ReadableByRegion(at,end,need,now);
    for(int i=required;i<asked;++i) {
        if(!ask[i].VirtualAttributes.Valid)continue;
        const auto page=reinterpret_cast<std::uintptr_t>(ask[i].VirtualAddress);
        auto& slot=cache->Slot(page);
        if(slot.tick==now)continue;
        slot={page|Allows(static_cast<DWORD>(ask[i].VirtualAttributes.Win32Protection)),now};
    }
    for(int i=0;i<required;++i)
        if((Record(*cache,ask[i],now,need)&need)!=need)return false;
    return true;
}
}  // namespace

void BeginMemoryDetach() noexcept {
    memoryDetaching.store(true,std::memory_order_release);
}

void RegisterReadOnlyImage(HMODULE module) noexcept {
    if(!module)return;
    __try {
        const auto base=reinterpret_cast<std::uintptr_t>(module);
        const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if(dos->e_magic!=IMAGE_DOS_SIGNATURE)return;
        const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(base+static_cast<std::uintptr_t>(dos->e_lfanew));
        if(nt->Signature!=IMAGE_NT_SIGNATURE)return;
        const auto* sec=IMAGE_FIRST_SECTION(nt);
        const unsigned sections=nt->FileHeader.NumberOfSections;
        unsigned count=readOnlyRangeCount.load(std::memory_order_acquire);
        for(unsigned i=0;i<sections && count<kMaxReadOnlyRanges;++i) {
            const DWORD ch=sec[i].Characteristics;
            if(!(ch&IMAGE_SCN_MEM_READ) || (ch&(IMAGE_SCN_MEM_WRITE|IMAGE_SCN_MEM_DISCARDABLE)))continue;
            const std::size_t vsize=sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
            if(!vsize)continue;
            const std::uintptr_t b=base+sec[i].VirtualAddress;
            const std::uintptr_t e=(b+vsize+kPage-1)&~(kPage-1);
            if(count>0 && readOnlyRanges[count-1].end==b) {
                readOnlyRanges[count-1].end=e;
            } else {
                bool dup=false;
                for(unsigned j=0;j<count;++j)if(readOnlyRanges[j].begin<=b && readOnlyRanges[j].end>=e){dup=true;break;}
                if(!dup)readOnlyRanges[count++]={b,e};
            }
        }
        readOnlyRangeCount.store(count,std::memory_order_release);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

bool Readable(const void* ptr,std::size_t size,bool writable) noexcept {
    const auto at=reinterpret_cast<std::uintptr_t>(ptr);
    if (!at || size>UINTPTR_MAX-at) return false;
    const auto end=at+size;
    if(end==at) return true;
    ++stats.asks;
    if(!writable && InReadOnlyImage(at,end)) {
        ++stats.pageHits;
        return true;
    }
    const unsigned char need=writable ? kRead|kWrite : kRead;
    const ULONGLONG now=GetTickCount64();
    const std::uintptr_t first=at&~(kPage-1),last=(end-1)&~(kPage-1);
    PageCache* cache=Pages();
    if(first==last && cache) {
        auto* hit=cache->Current(first,now);
        if(!hit)return QueryPages(cache,first,first,at,end,need,now);
        NoteHit(*cache,*hit,first,now);
        return (hit->pageAllows&need)==need;
    }
    if(last-first>=kMaxPages*kPage || !cache) return ReadableByRegion(at,end,need,now);
    for(std::uintptr_t page=first;;page+=kPage) {
        auto* hit=cache->Current(page,now);
        if(!hit)
            return QueryPages(cache,page,last,at,end,need,now);
        NoteHit(*cache,*hit,page,now);
        if((hit->pageAllows&need)!=need)return false;
        if(page==last)return true;
    }
}
namespace {
// The pages of the spans added that the cache has not this tick, asked of the working set kPrefetchPages at a time.
class PrefetchBatch {
public:
    explicit PrefetchBatch(PageCache& cache) noexcept : cache_(cache),now_(GetTickCount64()) {}
    ~PrefetchBatch() { Flush(); }
    PrefetchBatch(const PrefetchBatch&)=delete;
    PrefetchBatch& operator=(const PrefetchBatch&)=delete;
    void Add(const void* ptr,std::size_t size) noexcept {
        const auto at=reinterpret_cast<std::uintptr_t>(ptr);
        if(!at || !size || size>UINTPTR_MAX-at) return;
        if(InReadOnlyImage(at,at+size)) return;
        const std::uintptr_t first=at&~(kPage-1),last=(at+size-1)&~(kPage-1);
        if((last-first)/kPage+1>kMaxPages) return;   // Readable asks such a span by region
        for(std::uintptr_t page=first;;page+=kPage) {
            if(!cache_.Current(page,now_)) {
                // Preserve first-use order. The index contains only one-based positions in
                // this pending OS request, never access permissions or past page answers.
                const auto home=static_cast<unsigned>(((page/kPage)*0x9E3779B97F4A7C15ull)>>57);
                auto slot=home;
                while(index_[slot] && reinterpret_cast<std::uintptr_t>(ask_[index_[slot]-1].VirtualAddress)!=page)
                    slot=(slot+1u)&127u;
                if(!index_[slot]) {
                    if(asked_==kPrefetchPages){Flush();slot=home;}
                    ask_[asked_]={reinterpret_cast<void*>(page),{}};
                    index_[slot]=static_cast<unsigned char>(++asked_);
                }
            }
            if(page==last) break;
        }
    }
    void Flush() noexcept {
        if(!asked_) return;
        const std::uint64_t t0=Qpc();
        const bool got=K32QueryWorkingSetEx(GetCurrentProcess(),ask_,static_cast<DWORD>(asked_*sizeof(ask_[0])))!=0;
        ++stats.wsCalls;stats.wsPages+=static_cast<unsigned>(asked_);stats.wsTicks+=Qpc()-t0;
        if(got) for(int i=0;i<asked_;++i) Record(cache_,ask_[i],now_);   // refused: nothing kept, each Readable asks as before
        asked_=0;
        std::memset(index_,0,sizeof(index_));
    }
private:
    // The table always has a free slot, including the lookup before a full batch flush.
    static_assert(kPrefetchPages<=64);
    unsigned char index_[128]{};
    PageCache& cache_;
    const ULONGLONG now_;
    PSAPI_WORKING_SET_EX_INFORMATION ask_[kPrefetchPages];
    int asked_=0;
};
}  // namespace
void PrefetchReadable(const void* const* ptrs,std::size_t size,int n) noexcept {
    PageCache* cache=Pages();
    if(!cache || !ptrs || n<=0 || !size) return;
    PrefetchBatch batch(*cache);
    for(int k=0;k<n;++k) batch.Add(ptrs[k],size);
}
void PrefetchReadableSpans(const ReadSpan* spans,int n) noexcept {
    PageCache* cache=Pages();
    if(!cache || !spans || n<=0) return;
    PrefetchBatch batch(*cache);
    for(int k=0;k<n;++k) batch.Add(spans[k].ptr,spans[k].size);
}
ReadableStats TakeReadableStats() noexcept { const ReadableStats s=stats; stats={}; return s; }
namespace {
// `code` into a fresh read-write page of ours, the page then made executable (and read-only): the page, or null with
// the page given back.
void* SealCode(unsigned char* page,const unsigned char* code,std::size_t size) noexcept {
    std::memcpy(page,code,size);
    DWORD previous=0;
    if(!VirtualProtect(page,0x1000,PAGE_EXECUTE_READ,&previous)) {
        VirtualFree(page,0,MEM_RELEASE);
        return nullptr;
    }
    FlushInstructionCache(GetCurrentProcess(),page,size);
    return page;
}
// A fresh read-write page within a rel32's reach of `anchor`, or null.
unsigned char* NearPage(const void* anchor) noexcept {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const auto granularity=info.dwAllocationGranularity ? info.dwAllocationGranularity : 0x10000;
    const auto base=reinterpret_cast<std::uintptr_t>(anchor) & ~static_cast<std::uintptr_t>(granularity-1);
    // A rel32 reaches +/-2GB; stay well inside that on both sides of the anchor.
    constexpr std::uintptr_t kReach=0x60000000;
    unsigned char* page=nullptr;
    for(std::uintptr_t step=granularity; step<kReach && !page; step+=granularity) {
        if(base>step)
            page=static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(base-step),0x1000,
                MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        if(!page)
            page=static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(base+step),0x1000,
                MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    }
    return page;
}
}  // namespace
void* AllocateNearCode(const void* anchor,const unsigned char* code,std::size_t size) noexcept {
    if(!anchor || !code || !size || size>0x1000) return nullptr;
    unsigned char* const page=NearPage(anchor);
    return page ? SealCode(page,code,size) : nullptr;
}
void* AllocateNearData(const void* anchor,const void* data,std::size_t size) noexcept {
    if(!anchor || !data || !size || size>0x1000) return nullptr;
    unsigned char* const page=NearPage(anchor);
    if(page) std::memcpy(page,data,size);
    return page;
}
void* AllocateCodeAbove(const void* from,const void* below,const unsigned char* code,std::size_t size) noexcept {
    if(!from || !below || !code || !size || size>0x1000) return nullptr;
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const std::uintptr_t grain=info.dwAllocationGranularity ? info.dwAllocationGranularity : 0x10000;
    const auto end=reinterpret_cast<std::uintptr_t>(below);
    for(std::uintptr_t at=(reinterpret_cast<std::uintptr_t>(from)+grain-1)&~(grain-1);at+0x1000<=end;at+=grain) {
        auto* page=static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(at),0x1000,MEM_RESERVE|MEM_COMMIT,
                                                            PAGE_READWRITE));
        if(!page) continue;
        if(reinterpret_cast<std::uintptr_t>(page)!=at) { VirtualFree(page,0,MEM_RELEASE); continue; }
        return SealCode(page,code,size);
    }
    return nullptr;
}
void* AllocateNearThunk(const void* anchor,void* target) noexcept {
    if(!target) return nullptr;
    unsigned char thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto address=reinterpret_cast<std::uintptr_t>(target);
    std::memcpy(thunk+2,&address,sizeof(address));
    return AllocateNearCode(anchor,thunk,sizeof(thunk));
}

bool RedirectCall(unsigned char* callSite,void* expectedTarget,void* replacement,bool& changed,Claim kind,
                  const char* owner) noexcept {
    changed=false;
    __try {
        if(!callSite || !expectedTarget || !replacement) return false;
        ClaimCode(callSite,5,kind,owner);   // before the bytes are looked at: a second owner is told even when refused
        // A call (E8) or a tail jump (E9): the same rel32, the hook returns where the target would.
        if(!Readable(callSite,5) || (callSite[0]!=0xE8 && callSite[0]!=0xE9)) return false;
        std::int32_t relative=0;
        std::memcpy(&relative,callSite+1,sizeof(relative));
        if(callSite+5+relative!=static_cast<unsigned char*>(expectedTarget)) return false;
        auto thunk=AllocateNearThunk(callSite,replacement);
        if(!thunk) return false;
        const auto delta=static_cast<unsigned char*>(thunk)-(callSite+5);
        if(delta>0x7FFFFFF0 || delta<-0x7FFFFFF0) { VirtualFree(thunk,0,MEM_RELEASE); return false; }
        const auto next=static_cast<std::int32_t>(delta);
        DWORD previous=0;
        if(!VirtualProtect(callSite,5,PAGE_EXECUTE_READWRITE,&previous)) { VirtualFree(thunk,0,MEM_RELEASE); return false; }
        std::memcpy(callSite+1,&next,sizeof(next));
        changed=true;
        DWORD restored=0;
        const bool ok=VirtualProtect(callSite,5,previous,&restored)!=0;
        FlushInstructionCache(GetCurrentProcess(),callSite,5);
        return ok;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

}  // namespace edf
