// edf::Readable (common/memory.cpp): page by page (QueryWorkingSetEx), VirtualQuery for pages not in the working set.
// What it must answer, on real memory of this process:
//   - read / write by the page's protection: read-write, read-only, execute-read, no access, a guard page (and the
//     guard is still there afterwards: Readable never touches the memory), reserved but not committed, freed;
//   - a span is readable only when every page of it is, across page boundaries and past kMaxPages (the region path);
//   - a page out of the working set (trimmed) is still committed and readable;
//   - an answer is kept only for its tick: a page made inaccessible is seen once the tick moves;
//   - null, size 0 and a span that would wrap.
// Then the cost on a 256 MB heap-like region against the old VirtualQuery-per-call way (printed, not asserted: the
// machine's speed is no verdict). Exit code 1 when a check fails.
#include <windows.h>
#include <psapi.h>

#include <chrono>
#include <thread>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

#include "edf/memory.h"
#include "edf/page_prediction.h"
#include "edf/step_prefetch.h"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

constexpr std::size_t kPage = 0x1000;

unsigned char* Alloc(std::size_t pages, DWORD protect) {
    return static_cast<unsigned char*>(VirtualAlloc(nullptr, pages * kPage, MEM_RESERVE | MEM_COMMIT, protect));
}

void WaitTick() {
    const ULONGLONG t = GetTickCount64();
    while (GetTickCount64() == t) Sleep(1);
}

// Two game-thread phases can start a prediction within a single tick.
// A duplicate start must neither consume nor discard the worker's reply.
void CheckRepeatedStart(unsigned char* heap) {
    bool stable=false,kept=false;
    for(int attempt=0;attempt<4 && !stable;++attempt) {
        WaitTick();
        for(unsigned i=0;i<1024;++i)edf::Readable(heap+i*kPage,4);
        WaitTick();
        edf::FinishStepPrefetch();
        edf::TakePrefetchStats();
        const auto tick=GetTickCount64();
        edf::StartStepPrefetch();
        // Unrelated demand outside a window gives the worker time to finish.
        for(unsigned i=0;i<1024;++i)edf::Readable(heap+(i+4096)*kPage,4);
        edf::StartStepPrefetch();
        const auto stats=edf::TakePrefetchStats();
        stable=tick==GetTickCount64() && stats.submitted!=0;
        kept=stats.submitted==1 && !stats.ready && !stats.dropped;
        edf::FinishStepPrefetch();
    }
    Check(stable && kept,"repeated same-tick start keeps the first request for its consumer");
}

// Four live entries in the same PageCache bucket, then a fifth to force
// eviction. Only the five pages under test need committed storage.
void CheckBucket() {
    constexpr unsigned buckets=4096, pages=4*buckets+1;
    auto* region=static_cast<unsigned char*>(VirtualAlloc(nullptr,pages*kPage,MEM_RESERVE,PAGE_NOACCESS));
    if(!region){Check(false,"reserve page-cache collision range");return;}
    auto bucket=[](const void* p) {
        return (reinterpret_cast<std::uintptr_t>(p)/kPage)*0x9E3779B97F4A7C15ull>>52;
    };
    unsigned counts[buckets]{},target=0;
    for(unsigned i=0;i<pages;++i) {
        target=static_cast<unsigned>(bucket(region+i*kPage));
        if(++counts[target]==5)break;
    }
    const void* aliases[5]{};
    DWORD old=0;
    unsigned n=0;
    for(unsigned i=0;i<pages && n<5;++i) {
        auto* p=region+i*kPage;
        if(bucket(p)!=target)continue;
        if(!VirtualAlloc(p,kPage,MEM_COMMIT,PAGE_READWRITE))break;
        p[0]=1;
        if(n%2 && !VirtualProtect(p,kPage,PAGE_READONLY,&old))break;
        aliases[n++]=p;
    }
    Check(n==5,"five private pages hash to the same four-way bucket");
    if(n==5) {
        bool stable=false,ok=true;
        for(int attempt=0;attempt<4 && !stable;++attempt) {
            WaitTick();
            const auto start=GetTickCount64();
            edf::PrefetchReadable(aliases,8,4);
            edf::TakeReadableStats();
            for(unsigned i=0;i<4;++i) {
                ok&=edf::Readable(aliases[i],8);
                ok&=edf::Readable(aliases[i],8,true)==(i%2==0);
            }
            const auto stats=edf::TakeReadableStats();
            stable=start==GetTickCount64();
            if(stable)ok&=stats.asks==8 && stats.pageHits==8 && !stats.wsCalls && !stats.vqCalls;
        }
        Check(stable && ok,"all four same-tick ways hit and retain distinct access bits");
        bool exact=true;
        for(unsigned i=0;i<20;++i)exact&=edf::Readable(aliases[(i+4)%5],8,true)==(((i+4)%5)%2==0);
        Check(exact,"a fifth page cannot inherit an evicted page's permission");
    }
    VirtualFree(region,0,MEM_RELEASE);
    WaitTick();
}

// Force an index collision at the last bucket and at least two flushes.
void CheckPrefetchBatch() {
    constexpr unsigned wanted=137;
    auto* mem=Alloc(1024,PAGE_READWRITE);
    if(!mem){Check(false,"prefetch test allocation");return;}
    const void* ptrs[wanted*2]{};
    unsigned count=0,colliding=0;
    for(unsigned k=0;k<2;++k)for(unsigned i=0;i<1024 && count<wanted;++i) {
        auto* p=mem+kPage*i;
        const bool tail=((reinterpret_cast<std::uintptr_t>(p)/kPage)*0x9E3779B97F4A7C15ull>>57)==127;
        if(tail!=(k==0))continue;
        colliding+=tail;
        p[0]=1;
        ptrs[2*count]=p;ptrs[2*count+1]=p+4;
        ++count;
    }
    WaitTick();
    edf::TakeReadableStats();
    edf::PrefetchReadable(ptrs,8,wanted*2);
    const auto requests=edf::TakeReadableStats();
    Check(colliding>=2 && count==wanted && requests.wsPages==wanted && requests.wsCalls==3,
          "colliding and repeated pages are queried once per pending batch, including after flush");
    edf::ReadSpan spans[]={{mem+kPage-8,16},{mem,8},{mem+kPage,8},{mem+8,0},
                           {nullptr,16},{mem,~std::size_t{0}}};
    DWORD old=0;
    const bool changed=VirtualProtect(mem+kPage,kPage,PAGE_READONLY,&old)!=FALSE;
    WaitTick();
    edf::TakeReadableStats();
    edf::PrefetchReadableSpans(spans,6);
    const auto mixed=edf::TakeReadableStats();
    Check(changed && mixed.wsCalls==1 && mixed.wsPages==2 && edf::Readable(mem+kPage-8,16) &&
          !edf::Readable(mem+kPage-8,16,true) && edf::Readable(mem,8,true),
          "spans straddling a read-only page keep independent permissions and ignore invalid ranges");
    VirtualFree(mem,0,MEM_RELEASE);
    WaitTick();
}

// The old Readable: VirtualQuery per region, no cache (its cache hardly ever hit, see memory.cpp).
bool OldReadable(const void* ptr, std::size_t size) {
    auto at = reinterpret_cast<std::uintptr_t>(ptr);
    const auto end = at + size;
    while (at < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return false;
        at = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}
}  // namespace

int main() {
    using edf::Readable;
    {
        using namespace edf::prediction;
        static Trail trail{};
        static std::uintptr_t history[4][kTrace]{};
        history[3][2]=0x2000;
        history[3][3]=0x9000;
        trail.Remember(0x2000,3,2);
        unsigned n=0;
        const auto* hint=trail.After(0x2000,history,0,4,0,0,n);
        Check(hint && n==1 && hint[0]==0x9000,"predict the next page across the ring boundary");
        Check(!trail.After(0x2000,history,3,4,4,4,n) && !n,"do not read a row being rewritten");
        Check(!trail.After(0x2000,history,2,4,4,3,n),"last page in an old row has no follower");
        history[3][2]=0x3000;
        Check(!trail.After(0x2000,history,0,4,0,0,n),"mismatched history cannot supply a hint");
    }
    CheckBucket();
    CheckPrefetchBatch();
    {
        // Synthesize two addresses sharing the 14-bit prediction hash.
        // No synthetic page is queried or dereferenced in this check.
        using namespace edf::prediction;
        std::vector<std::uintptr_t> first(kBuckets,0),trace;
        for(std::uintptr_t i=1;i<=kBuckets+1;++i) {
            const auto bucket=i*0x9E3779B97F4A7C15ull>>50;
            if(first[bucket]) {
                trace={first[bucket],i*kPage,first[bucket],i*kPage};
                break;
            }
            first[bucket]=i*kPage;
        }
        struct Request { PSAPI_WORKING_SET_EX_INFORMATION pages[kTrace]; };
        auto request=std::make_unique<Request>();
        auto& pages=request->pages;
        auto reply=std::make_unique<ReplyIndex>();
        unsigned count=CollectIndexed(trace.data(),static_cast<unsigned>(trace.size()),pages,*reply);
        Check(count==2 && reinterpret_cast<std::uintptr_t>(pages[0].VirtualAddress)==trace[0] &&
              reinterpret_cast<std::uintptr_t>(pages[1].VirtualAddress)==trace[1],
              "worker keeps both colliding pages and discards only exact repeats");
        struct ResultEntry {std::uintptr_t pageAllows;};
        ResultEntry replies[]={{trace[0]},{trace[1]|11u}};
        const ResultEntry prefix[]={{trace[0]}};
        Check(!reply->Find(prefix,trace[0],0) && reply->Find(prefix,trace[0],1)==1 &&
              !reply->Find(prefix,trace[1],1),"unpublished collision stays outside the readable prefix");
        Check(reply->Find(replies,trace[0])==1 && reply->Find(replies,trace[1])==2,
              "reply index passes a nonresident collision without stopping early");
        replies[1].pageAllows=trace[1];
        Check(reply->Find(replies,trace[1])==2 && !reply->Find(replies,trace[1]+kPage),
              "consumed answer remains a collision marker only");
        count=CollectIndexed(trace.data(),0,pages,*reply);
        Check(!count && !reply->Find(replies,trace[0]) && !reply->Find(replies,trace[1]),
              "a recycled reply never references the old batch");
        trace.clear();
        // Each trace repeats some pages and the two traces overlap. The
        // last quarter of the accepted request must come from trace two.
        for(unsigned pass=0;pass<2;++pass)for(std::uintptr_t i=0;i<kTrace;++i)
            trace.push_back((1+i%(3*kTrace/4)+pass*kTrace/2)*kPage);
        for(auto& entry:pages)entry.VirtualAttributes.Flags=~std::uintptr_t(0);
        count=Collect(trace.data(),static_cast<unsigned>(trace.size()),pages);
        bool ordered=count==kTrace;
        for(unsigned i=0;i<count;++i)ordered=ordered &&
            reinterpret_cast<std::uintptr_t>(pages[i].VirtualAddress)==(i+1)*kPage && !pages[i].VirtualAttributes.Flags;
        Check(ordered,"worker caps at one trace in demand order, with no old protection bits");
        // Force a near-full worker reply with many probe chains. For
        // every boundary it must behave as if the rest never existed.
        std::vector<std::uintptr_t> scattered;
        for(std::uintptr_t i=1;i<=kTrace;++i)scattered.push_back(i*997*kPage);
        count=CollectIndexed(scattered.data(),kTrace,pages,*reply);
        std::vector<ResultEntry> installed;
        bool partial=count==kTrace;
        for(unsigned ready:{0u,128u,640u,1152u,2176u,4224u,7808u,kTrace}) {
            while(installed.size()<ready)installed.push_back({scattered[installed.size()]|11u});
            for(unsigned i=0;i<kTrace;++i)
                partial&=reply->Find(installed,scattered[i],ready)==(i<ready ? i+1 : 0u);
        }
        Check(partial,"prefix publication preserves exactly the visible collision chains");
        unsigned priority=0;
        count=Collect(trace.data(),static_cast<unsigned>(trace.size()),pages,kTrace,&priority);
        Check(priority==3*kTrace/4 && count==priority+kExtra,
              "optional older traversal excludes duplicates and has a distinct page limit");
        count=Collect(trace.data(),5,pages,5,&priority);
        Check(priority==count && count==5,"ordinary traces stay primary");
        count=Collect(trace.data(),0,pages,0,&priority);
        Check(!priority && !count,"empty history has no active entries");
    }
    DWORD old0 = 0;
    unsigned char* rw = Alloc(4, PAGE_READWRITE);
    rw[0] = 1;
    Check(Readable(rw, 16) && Readable(rw, 16, true), "read-write page: readable and writable");
    Check(Readable(rw, 4 * kPage, true), "four read-write pages whole");
    {   // the page path is the one taken: a touched page is in the working set
        PSAPI_WORKING_SET_EX_INFORMATION w{};
        w.VirtualAddress = rw;
        Check(K32QueryWorkingSetEx(GetCurrentProcess(), &w, sizeof w) && w.VirtualAttributes.Valid,
              "a touched page is in the working set (QueryWorkingSetEx answers it: the page path)");
    }
    {   // two pages 32 MB apart share a cache slot (8192 entries): each answered as itself
        constexpr std::size_t kSlots = 8192;
        unsigned char* far1 = Alloc(kSlots + 1, PAGE_READWRITE);
        far1[0] = far1[kSlots * kPage] = 1;
        VirtualProtect(far1 + kSlots * kPage, kPage, PAGE_READONLY, &old0);
        WaitTick();
        bool same = true;
        for (int i = 0; i < 4; ++i)
            same = same && Readable(far1, 8, true) && !Readable(far1 + kSlots * kPage, 8, true) &&
                   Readable(far1 + kSlots * kPage, 8);
        Check(same, "two pages in one cache slot, asked in turn: each answered as itself");
    }
    {   // the image: this exe's code is readable, not writable; its read-only data too
        const auto* code = reinterpret_cast<const unsigned char*>(&main);
        Check(Readable(code, 16) && !Readable(code, 16, true), "image code: readable, not writable");
        static const char kConst[] = "read-only data";
        Check(Readable(kConst, sizeof kConst) && !Readable(kConst, sizeof kConst, true),
              "image read-only data: readable, not writable");
        edf::RegisterReadOnlyImage(GetModuleHandleW(nullptr));
        WaitTick();
        edf::TakeReadableStats();
        const bool roFast = Readable(code, 16) && Readable(kConst, sizeof kConst);
        const auto roStats = edf::TakeReadableStats();
        Check(roFast && roStats.wsCalls == 0 && roStats.vqCalls == 0,
              "registered read-only image sections bypass working-set and VirtualQuery calls");
        Check(!Readable(code, 16, true) && !Readable(kConst, sizeof kConst, true),
              "registered read-only image sections are still reported not writable");
    }

    unsigned char* ro = Alloc(1, PAGE_READWRITE);
    ro[0] = 1;
    DWORD old = 0;
    VirtualProtect(ro, kPage, PAGE_READONLY, &old);
    WaitTick();
    Check(Readable(ro, 8) && !Readable(ro, 8, true), "read-only page: readable, not writable");

    unsigned char* rx = Alloc(1, PAGE_READWRITE);
    rx[0] = 0xC3;
    VirtualProtect(rx, kPage, PAGE_EXECUTE_READ, &old);
    WaitTick();
    Check(Readable(rx, 1) && !Readable(rx, 1, true), "execute-read page: readable, not writable");

    unsigned char* na = Alloc(1, PAGE_NOACCESS);
    Check(!Readable(na, 1) && !Readable(na, 1, true), "no-access page: neither");
    unsigned char* xo = Alloc(1, PAGE_READWRITE);
    xo[0] = 0xC3;
    VirtualProtect(xo, kPage, PAGE_EXECUTE, &old0);
    WaitTick();
    Check(!Readable(xo, 1), "execute-only page: not readable");

    unsigned char* guard = Alloc(1, PAGE_READWRITE | PAGE_GUARD);
    Check(!Readable(guard, 8), "guard page: not readable");
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(guard, &mbi, sizeof mbi);
    Check((mbi.Protect & PAGE_GUARD) != 0, "guard page: the guard is still there after the ask");

    auto* reserved = static_cast<unsigned char*>(VirtualAlloc(nullptr, kPage * 4, MEM_RESERVE, PAGE_READWRITE));
    Check(!Readable(reserved, 8) && !Readable(reserved + kPage * 2, 8), "reserved, not committed: not readable");

    // a span over a readable page and a no-access one
    unsigned char* two = Alloc(2, PAGE_READWRITE);
    two[0] = two[kPage] = 1;
    VirtualProtect(two + kPage, kPage, PAGE_NOACCESS, &old);
    WaitTick();
    Check(Readable(two + kPage - 8, 8), "the last bytes before the no-access page");
    Check(!Readable(two + kPage - 8, 16), "a span into the no-access page");

    // past kMaxPages (16): the region path, a hole in the middle seen
    unsigned char* big = Alloc(40, PAGE_READWRITE);
    for (std::size_t i = 0; i < 40; ++i) big[i * kPage] = 1;
    Check(Readable(big, 40 * kPage, true), "40 read-write pages whole");
    VirtualProtect(big + 20 * kPage, kPage, PAGE_NOACCESS, &old);
    WaitTick();
    Check(!Readable(big, 40 * kPage), "40 pages with a no-access one in the middle");
    Check(!Readable(big + 18 * kPage, 4 * kPage), "4 pages over the hole (the page path)");

    // out of the working set: still committed
    unsigned char* trimmed = Alloc(2, PAGE_READWRITE);
    trimmed[0] = trimmed[kPage] = 1;
    K32EmptyWorkingSet(GetCurrentProcess());
    PSAPI_WORKING_SET_EX_INFORMATION ws{};
    ws.VirtualAddress = trimmed;
    K32QueryWorkingSetEx(GetCurrentProcess(), &ws, sizeof ws);
    std::printf("     (the trimmed page is %sin the working set)\n", ws.VirtualAttributes.Valid ? "still " : "not ");
    Check(Readable(trimmed, 2 * kPage, true), "trimmed pages: readable and writable");
    Check(Readable(trimmed, 2 * kPage, true), "trimmed pages asked again (kept for the tick)");
    VirtualProtect(trimmed, kPage, PAGE_NOACCESS, &old0);
    WaitTick();
    Check(!Readable(trimmed, 8), "a trimmed page made no-access: seen once the tick moved");

    // kept for the tick only
    unsigned char* later = Alloc(1, PAGE_READWRITE);
    later[0] = 1;
    Check(Readable(later, 8), "a page asked once");
    VirtualProtect(later, kPage, PAGE_NOACCESS, &old);
    WaitTick();
    Check(!Readable(later, 8), "made no-access: seen once the tick moved");
    VirtualProtect(later, kPage, PAGE_READWRITE, &old);
    VirtualFree(rx, 0, MEM_RELEASE);
    WaitTick();
    Check(!Readable(rx, 1), "freed: not readable once the tick moved");

    Check(!Readable(nullptr, 1), "null");
    Check(Readable(rw, 0), "size 0 at a readable page");
    Check(!Readable(reinterpret_cast<void*>(UINTPTR_MAX - 4), 16), "a span that would wrap");

    // the cost: random small reads over a 256 MB committed, touched region (a game heap)
    constexpr std::size_t kHeapPages = 256 * 1024 * 1024 / kPage;
    unsigned char* heap = Alloc(kHeapPages, PAGE_READWRITE);
    if (heap) {
        for (std::size_t i = 0; i < kHeapPages; ++i) heap[i * kPage] = 1;
        constexpr int kAsks = 20000, kOldAsks = 200;   // the old way is ~0.3 ms an ask: a few are enough
        std::uint64_t x = 88172645463325252ull;
        auto pick = [&] {
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            return heap + (x % (kHeapPages * kPage - 0x200));
        };
        int okNew = 0, okOld = 0;
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kAsks; ++i) okNew += Readable(pick(), 0x100);
        auto t1 = std::chrono::steady_clock::now();
        for (int i = 0; i < kOldAsks; ++i) okOld += OldReadable(pick(), 0x100);
        auto t2 = std::chrono::steady_clock::now();
        Check(okNew == kAsks && okOld == kOldAsks, "every ask in the heap readable, both ways");
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count() / kAsks;
        const double usOld = std::chrono::duration<double, std::micro>(t2 - t1).count() / kOldAsks;
        std::printf("     cost per ask in a 256 MB region: %.2f us now, %.2f us the old way (x%.0f)\n", us, usOld,
                    us > 0 ? usOld / us : 0.0);
        CheckRepeatedStart(heap);
        // A worker queries residency only. A later tick must not trust
        // its stale permissions even if the batch is still in flight.
        WaitTick();
        for(unsigned i=0;i<1024;++i)Readable(heap+i*kPage,4);
        WaitTick();
        Readable(heap,4);
        edf::StartStepPrefetch();
        unsigned char* const changed=heap+710*kPage;
        VirtualProtect(changed,kPage,PAGE_NOACCESS,&old);
        WaitTick();
        edf::FinishStepPrefetch();
        Check(!Readable(changed,4),"stale worker answer cannot resurrect a protected page");
        Check(Readable(heap+702*kPage,4,true),"unaffected page after worker handoff");
        // Alternating disjoint input / update page sets span two ticks.
        // Permissions for an older candidate must be asked again.
        for(unsigned i=0;i<600;++i)Readable(heap+(i+2000)*kPage,8);
        WaitTick();
        for(unsigned i=0;i<600;++i)Readable(heap+(i+3000)*kPage,8);
        unsigned char* const split=heap+2300*kPage;
        VirtualProtect(split,kPage,PAGE_READONLY,&old);
        WaitTick();
        edf::StartStepPrefetch();
        for(unsigned i=0;i<64;++i)Readable(heap+(i+3000)*kPage,8);
        edf::FinishStepPrefetch();
        Check(Readable(split,4) && !Readable(split,4,true),"older candidates carry no old write permission");
        Check(!Readable(split-8,16,true),"mixed-page write checks every new protection");
        // The object loop spans a tick. A hot list may start an
        // additional asynchronous batch but must still revalidate all
        // pages, including one that is now protected.
        edf::TakePrefetchStats();
        unsigned char* const cold=heap+5000*kPage;
        edf::ObjectPrefetchWindow(true);
        bool valid=true;
        for(unsigned pass=0;pass<5;++pass) {
            WaitTick();
            for(unsigned i=0;i<1300;++i)valid&=Readable(cold+i*kPage,8,true);
        }
        Check(valid && edf::TakePrefetchStats().during>0,"object-phase misses start fresh working-set queries");
        VirtualProtect(cold+1024*kPage,kPage,PAGE_NOACCESS,&old);
        VirtualProtect(cold+1026*kPage,kPage,PAGE_READONLY,&old);
        WaitTick();
        for(unsigned i=0;i<1024;++i)Readable(cold+i*kPage,8);
        Check(!Readable(cold+1024*kPage-4,8),"object phase never reuses a stale read permission");
        Check(Readable(cold+1026*kPage,4) && !Readable(cold+1026*kPage-4,8,true),
              "object phase never reuses a stale write permission");
        edf::ObjectPrefetchWindow(false);
        edf::TakePrefetchStats();
        WaitTick();
        for(unsigned i=0;i<1024;++i)Readable(cold+i*kPage,8);
        Check(!edf::TakePrefetchStats().during,"closing the object phase stops demand scheduling");
        edf::FinishStepPrefetch();
        edf::ObjectPrefetchWindow(true);
        Check(!edf::BeginRenderPrefetch(),"object and render prefetch do not share the same window");
        edf::ObjectPrefetchWindow(false);
        edf::TakePrefetchStats();
        Check(edf::BeginInputPrefetch(),"input phase opens after the object window");
        Check(!edf::BeginInputPrefetch() && !edf::BeginRenderPrefetch(),"no nested input or render stream");
        for(unsigned pass=0;pass<3;++pass) {
            WaitTick();
            for(unsigned i=0;i<1024;++i)valid&=Readable(cold+i*kPage,8,true);
            valid&=!Readable(cold+1024*kPage-4,8) && !Readable(cold+1026*kPage-4,8,true);
        }
        edf::EndInputPrefetch();
        Check(valid && edf::TakePrefetchStats().during>0,"input phase revalidates mixed permissions each tick");
        WaitTick();
        for(unsigned i=0;i<1024;++i)Readable(cold+i*kPage,8);
        Check(!edf::TakePrefetchStats().during,"closing input stops demand scheduling");
        bool okRender=true;
        std::thread renderer([&] {
            for(unsigned pass=0;pass<5;++pass) {
                WaitTick();
                if(!edf::BeginRenderPrefetch()){okRender=false;return;}
                okRender&=!edf::BeginRenderPrefetch();
                for(unsigned i=0;i<1200;++i)okRender&=Readable(heap+(i+8192)*kPage,8);
                okRender&=!Readable(cold+1024*kPage,8);
                okRender&=!Readable(cold+1026*kPage,8,true);
                edf::EndRenderPrefetch();
            }
            okRender&=edf::TakePrefetchStats().submitted>0;
        });
        for(unsigned i=0;i<5;++i) {
            WaitTick();
            edf::StartStepPrefetch();
            for(unsigned j=0;j<1024;++j)valid&=Readable(heap+(j+12288)*kPage,8,true);
            edf::FinishStepPrefetch();
        }
        renderer.join();
        Check(valid && okRender && edf::TakePrefetchStats().submitted>0,"independent render and game prefetch");
        Check(edf::BeginRenderPrefetch(),"render window can change threads");
        edf::EndRenderPrefetch();
        VirtualFree(heap, 0, MEM_RELEASE);
    }
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
