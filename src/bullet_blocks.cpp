#include "bullet_blocks.h"
#include "config.h"
#include "step_ab.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "edf/memory.h"
#include <atomic>
#include <cstring>
#include <iterator>
#include <new>

namespace crew {
namespace blocks {
namespace {
constexpr std::size_t kPage=65536;
constexpr unsigned kNew=0x12D85B0,kFreeSlot=0x17562D0;
constexpr unsigned kSites[]={
    0x2724AE,0x22FE46,0x108728,0x10874C,0x2823DA,
    0x1241EC,0x124214,0x236C8C,0x236CB4,0x543F5C,0x543F84,0x115E6C5,0x115E6E9
};
// Different classes and worker counters must not share a cache line.
struct alignas(64) Bucket {
    SLIST_HEADER head;
    unsigned char padding[64-sizeof(SLIST_HEADER)];
};
Bucket buckets[std::size(kClasses)]{};
std::uint8_t pageClass[kArena/kPage]{};
unsigned char* base=nullptr;
SRWLOCK pageLock=SRWLOCK_INIT;
std::atomic<unsigned> pages{0};
bool fullLogged=false;
void* freeNext=nullptr;
std::atomic<bool> enabled{false},debug{false};

// Only the owning thread writes its counters. Keep them after thread exit so
// a worker ending between frame samples cannot make the totals go backwards.
using Count=unsigned long long;
struct alignas(64) Counters {
    std::atomic<Count> takes{0},gives{0},fallbacks{0};
    Counters* next=nullptr;
    unsigned char padding[64-3*sizeof(std::atomic<Count>)-sizeof(Counters*)];
};
std::atomic<Counters*> workers{nullptr};
Counters* Register() noexcept {
    auto* c=new(std::nothrow) Counters;
    if(!c)return nullptr;
    c->next=workers.load(std::memory_order_relaxed);
    while(!workers.compare_exchange_weak(c->next,c,std::memory_order_release,std::memory_order_relaxed)){}
    return c;
}
void Add(std::atomic<Count> Counters::*field) noexcept {
    thread_local Counters* const mine=Register();
    if(mine) {
        auto& n=mine->*field;
        n.store(n.load(std::memory_order_relaxed)+1,std::memory_order_release);
    }
}
struct Totals { Count takes,gives,fallbacks; };
Totals sampled{},reported{};

SLIST_ENTRY* Refill(std::size_t cls) noexcept {
    auto* head=&buckets[cls].head;
    AcquireSRWLockExclusive(&pageLock);
    // Another thread may have filled this class while we waited.
    SLIST_ENTRY* entry=InterlockedPopEntrySList(head);
    bool logFull=false;
    if(!entry && base) {
        const unsigned page=pages.load(std::memory_order_relaxed);
        if(page==std::size(pageClass)) {
            logFull=!fullLogged;
            fullLogged=true;
        } else if(auto* start=static_cast<unsigned char*>(VirtualAlloc(base+page*kPage,kPage,MEM_COMMIT,PAGE_READWRITE))) {
            pageClass[page]=static_cast<std::uint8_t>(cls);
            pages.store(page+1,std::memory_order_relaxed);
            const std::size_t stride=kClasses[cls];
            entry=reinterpret_cast<SLIST_ENTRY*>(start);
            auto* first=reinterpret_cast<SLIST_ENTRY*>(start+stride);
            auto* last=first;
            for(std::size_t off=2*stride;off<kPage;off+=stride) {
                last->Next=reinterpret_cast<SLIST_ENTRY*>(start+off);
                last=last->Next;
            }
            InterlockedPushListSListEx(head,first,last,static_cast<ULONG>(kPage/stride-1));
        }
    }
    ReleaseSRWLockExclusive(&pageLock);
    if(logFull)Log("BULLETBLOCKS arena full, falling back to stock allocation");
    return entry;
}

constexpr LONG64 kFreed=0x52657475726E6564LL;
LONG64* Marker(void* p) noexcept { return static_cast<LONG64*>(p)+1; }

void* __fastcall New(std::size_t size) {
    if(enabled.load(std::memory_order_relaxed)) {
        if(void* p=Take(size))return p;
        Add(&Counters::fallbacks);
    }
    return reinterpret_cast<void*(__fastcall*)(std::size_t)>(image+kNew)(size);
}
void __cdecl Free(void* p) {
    if(Owns(p))Give(p);
    else reinterpret_cast<void(__cdecl*)(void*)>(freeNext)(p);
}

bool Validate() noexcept {
    constexpr struct { unsigned begin,end; std::uint64_t hash; } ranges[]={
        {0x12D85B0,0x12D85EC,0x0F0A756E16D857D2ull},
        {0x12D85EC,0x12D85F1,0x5134B2D7ED328B16ull},
        {0x2724A0,0x2724CF,0xD00C9C11EA9BB968ull}
    };
    for(const auto& r:ranges) {
        if(!edf::Readable(image+r.begin,r.end-r.begin))return false;
        std::uint64_t hash=14695981039346656037ull;
        for(unsigned i=r.begin;i<r.end;++i)hash=(hash^image[i])*1099511628211ull;
        if(hash!=r.hash)return false;
    }
    constexpr unsigned char jump[]={0xFF,0x25,0xE4,0xBA,0x47,0x00};
    if(!edf::Readable(image+kFreeSlot,sizeof(void*)) || !edf::Readable(image+0x12DA7E6,sizeof(jump)) ||
       std::memcmp(image+0x12DA7E6,jump,sizeof(jump)))return false;
    for(unsigned rva:kSites) {
        if(!edf::Readable(image+rva,5) || image[rva]!=0xE8)return false;
        std::int32_t delta;
        std::memcpy(&delta,image+rva+1,sizeof(delta));
        if(static_cast<std::int64_t>(rva)+5+delta!=kNew)return false;
    }
    return true;
}

template<class Redirect> bool Install(Redirect redirect) noexcept {
    if(!image || !Validate())return false;
    if(!base) {
        base=static_cast<unsigned char*>(VirtualAlloc(nullptr,kArena,MEM_RESERVE,PAGE_READWRITE));
        if(!base)return false;
        for(auto& b:buckets)InitializeSListHead(&b.head);
    }
    auto** slot=reinterpret_cast<void**>(image+kFreeSlot);
    // Even a rolled-back installation can have outstanding blocks.
    if(!freeNext && !edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&Free),&freeNext))return false;
    BulletBlocksFrame();
    struct Call { unsigned char before[5],after[5]; };
    Call saved[std::size(kSites)]{};
    std::size_t done=0;
    for(unsigned rva:kSites) {
        auto* at=image+rva;
        auto& call=saved[done];
        std::memcpy(call.before,at,5);
        bool changed=false;
        const bool ok=redirect(at,image+kNew,reinterpret_cast<void*>(&New),changed);
        if(changed) {
            std::memcpy(call.after,at,5);
            ++done;
        }
        if(ok && changed)continue;
        enabled.store(false,std::memory_order_relaxed);
        while(done) {
            --done;
            if(!edf::PatchCode(image+kSites[done],saved[done].after,saved[done].before,5))
                Log("BULLETBLOCKS rollback failed at %X",kSites[done]);
        }
        return false;
    }
    return true;
}
}  // namespace

bool Owns(const void* p) noexcept {
    return reinterpret_cast<std::uintptr_t>(p)-reinterpret_cast<std::uintptr_t>(base)<kArena;
}
void* Take(std::size_t size) noexcept {
    if(size>kClasses[std::size(kClasses)-1])return nullptr;
    std::size_t cls=0;
    while(size>kClasses[cls])++cls;
    auto* p=InterlockedPopEntrySList(&buckets[cls].head);
    if(!p)p=Refill(cls);
    if(!p)return nullptr;
    // Clear a previous debug mark even if Debug has since been switched off.
    if(*Marker(p)==kFreed)*Marker(p)=0;
    Add(&Counters::takes);
    return p;
}
void Give(void* p) noexcept {
    if(debug.load(std::memory_order_relaxed) && InterlockedExchange64(Marker(p),kFreed)==kFreed) {
        Log("BULLETBLOCKS double free %p",p);
        return;
    }
    const auto page=(static_cast<unsigned char*>(p)-base)/kPage;
    Add(&Counters::gives);
    InterlockedPushEntrySList(&buckets[pageClass[page]].head,static_cast<SLIST_ENTRY*>(p));
}
}  // namespace blocks

bool InstallBulletBlocks() noexcept {
    const bool ok=blocks::Install([](unsigned char* at,void* stock,void* replacement,bool& changed) noexcept {
        return edf::RedirectCall(at,stock,replacement,changed);
    });
    if(ok)stepab::Ready(stepab::Item::bulletBlocks,&Config::bulletBlocks);
    Log("HOOK BULLETBLOCKS installed=%d",ok);
    return ok;
}

void BulletBlocksFrame() noexcept {
    using namespace blocks;
    const auto& cfg=Cfg();
    enabled.store(cfg.bulletBlocks && stepab::On(stepab::Item::bulletBlocks),std::memory_order_relaxed);
    debug.store(cfg.debug,std::memory_order_relaxed);
    Totals t{};
    // A return can race this sample on a different worker from its take.
    // Sample returns first, then include even workers registered during that pass.
    for(auto* c=workers.load(std::memory_order_acquire);c;c=c->next)
        t.gives+=c->gives.load(std::memory_order_acquire);
    for(auto* c=workers.load(std::memory_order_acquire);c;c=c->next) {
        t.takes+=c->takes.load(std::memory_order_relaxed);
        t.fallbacks+=c->fallbacks.load(std::memory_order_relaxed);
    }
    sampled=t;
}

void ReportBulletBlocks(unsigned frames) noexcept {
    using namespace blocks;
    Log("PERF BULLETBLOCKS %u frames: takes=%llu gives=%llu live=%lld committed=%u KB fallbacks=%llu",
        frames,sampled.takes-reported.takes,sampled.gives-reported.gives,
        static_cast<long long>(sampled.takes)-static_cast<long long>(sampled.gives),
        pages.load(std::memory_order_relaxed)*64,sampled.fallbacks-reported.fallbacks);
    reported=sampled;
}
}  // namespace crew
