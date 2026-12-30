// The scene's objects this period (edf/step_objects.h has why an object in the System's lists reads).
#include "edf/step_objects.h"
#include "edf/hash_index.h"
#include "edf/layout.h"
#include <Windows.h>
#include <intrin.h>
#include <atomic>
#include <algorithm>
#include <cstring>
#include <new>
#include <vector>

namespace stepobj {
namespace {
std::atomic<const void* const*> global{nullptr};
std::atomic<std::uint64_t> period{0};      // 0: no period yet
std::atomic<bool> open{false};             // a frame's release seen and no Close since
std::atomic<DWORD> gameThread{0};
std::atomic<int> releasing{0};           // inside a release or a teardown: its objects are going
// GetCurrentThreadId's own read (the TEB's ClientId.UniqueThread, gs:[0x48] on x64) without the call into kernel32:
// Period is asked once a Lookup (bench:4000: ~2.4 ms a frame of its own).
DWORD ThisThread() noexcept { return __readgsdword(0x48); }

// The copy (game thread only): made for `copiedFor`, of the System `system` with its scene `scene`, `count` objects.
// One open-addressed table of {object, control block, gen}, at most half full. Generation tags make Empty() O(1)
// instead of memset'ing 512 KiB of L2 cache every simulation step.
std::vector<Slot> slots;
std::uint32_t currentGen=1;
// Repeated lists are mostly in the same order but not contiguous in
// memory. These are address-only hardware prefetch hints. Never load a
// node or reuse a control block through this history. The chain under
// the System lock remains the sole authority, even after address reuse.
struct ListHints {
    static constexpr std::size_t kLimit=32768,kAhead=32;
    std::vector<std::uintptr_t> address;
    std::size_t previous=0;
    void Prepare(std::size_t n) noexcept {
        if(n>kLimit)n=kLimit;
        if(n>address.size())try {address.resize(n);}
        catch(const std::bad_alloc&) {previous=0;}
    }
    __forceinline void Warm(std::size_t index) const noexcept {
        if(index<previous)_mm_prefetch(reinterpret_cast<const char*>(address[index]),_MM_HINT_T0);
    }
};
ListHints mainHints,addedHints;
std::size_t slotMask=0,slotCount=0;
std::uint64_t copiedFor=0;
bool copyOk=false;
const unsigned char* copySystem=nullptr;
const void* copyScene=nullptr;
std::uint64_t copyCount=0;
Stats stats{};

constexpr std::uint64_t kMostObjects=1u<<20;

struct ListHead { const unsigned char* head; std::uint64_t size; };
ListHead ListAt(const unsigned char* system,std::size_t at) noexcept {
    return {edf::At<const unsigned char*>(system,at),edf::At<std::uint64_t>(system,at+8)};
}
// The nodes of one list into the copy (the room reserved for them already: no growth, no throw).
bool CopyList(const ListHead& l,ListHints& hints) noexcept {
    if(!l.head || l.size>kMostObjects)return false;
    const unsigned char* node=edf::At<const unsigned char*>(l.head,0);
    const auto tracked=(std::min)(static_cast<std::size_t>(l.size),hints.address.size());
    Slot* const table=slots.data();
    const std::size_t mask=slotMask;
    const std::uint32_t gen=currentGen;
    for(std::size_t i=0;i<ListHints::kAhead && i<hints.previous;++i)hints.Warm(i);
    for(std::uint64_t i=0;i<=l.size;++i) {
        if(!node)return false;
        if(node==l.head){hints.previous=(std::min)(static_cast<std::size_t>(i),tracked);return true;}
        if(i<tracked) {
            hints.Warm(i+ListHints::kAhead);
            hints.address[i]=reinterpret_cast<std::uintptr_t>(node);
        }
        const auto next=edf::At<const unsigned char*>(node,0);
        const void* o=edf::At<const void*>(node,kNodeObject);
        const void* c=edf::At<const void*>(node,kNodeCtrl);
        if(o && c) {
            std::size_t s=edf::HashOf(o)&mask;
            while(table[s].gen==gen && table[s].object!=o)s=(s+1)&mask;
            if(table[s].gen!=gen){table[s]={o,c,gen};++slotCount;}
        }
        node=next;
    }
    return false;   // longer than its size: changed under us
}
bool CopyUnderLock(const ListHead& objects,const ListHead& added) noexcept {
    __try {
        return CopyList(objects,mainHints) && CopyList(added,addedHints);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool Grow(std::size_t size) noexcept {
    try {
        if(slots.size()<size)slots.resize(size);
    } catch(const std::bad_alloc&) { return false; }
    return true;
}
// Empty cleared the previous copy before taking the list lock. resize
// value-initializes new slots. No second full-table clear under the lock.
bool Reserve(std::size_t n) noexcept {
    std::size_t size=64;
    while(size<n*2+2)size*=2;
    // A sparser table shortens probe chains on both insertion and Lookup.
    // Limit the extra room to one doubling up to 512 KiB. Larger scenes
    // and allocation failures retain the original half-full sizing.
    const auto preferred=size<32768 ? size*2 : size;
    if(!Grow(preferred) && (preferred==size || !Grow(size)))return false;
    slotMask=slots.size()-1;
    return true;
}
void Empty() noexcept {
    if(slotCount) {
        if(++currentGen==0) {
            std::memset(slots.data(),0,slots.size()*sizeof(Slot));
            currentGen=1;
        }
        slotCount=0;
    }
}
// This period's copy, made now.
void Copy(const unsigned char* system,const void* scene) noexcept {
    Empty();
    if(system!=copySystem || scene!=copyScene)mainHints.previous=addedHints.previous=0;
    copyOk=false;copySystem=system;copyScene=scene;copyCount=0;
    auto* lock=reinterpret_cast<CRITICAL_SECTION*>(const_cast<unsigned char*>(system)+kLock);
    if(!TryEnterCriticalSection(lock))return;   // another thread holds the lists: no copy this period
    ListHead objects{},added{};
    bool ok=false;
    __try {
        objects=ListAt(system,kObjects);added=ListAt(system,kAdded);
        ok=objects.size<=kMostObjects && added.size<=kMostObjects;
    } __except(EXCEPTION_EXECUTE_HANDLER) { ok=false; }
    ok=ok && Reserve(static_cast<std::size_t>(objects.size+added.size+64));
    if(ok) {
        mainHints.Prepare(static_cast<std::size_t>(objects.size));
        addedHints.Prepare(static_cast<std::size_t>(added.size));
        ok=CopyUnderLock(objects,added);
    }
    LeaveCriticalSection(lock);
    copyOk=ok;
    copyCount=objects.size;
    ++stats.copies;
    if(ok)stats.copied+=slotCount;
    else {Empty();mainHints.previous=addedHints.previous=0;}
}
// Load the publication once per query. A second independent global
// load could race an uninstall between Period() and *where.
__forceinline std::uint64_t CurrentPeriod(const void* const* where) noexcept {
    if(!where || !open.load(std::memory_order_acquire) || releasing.load()>0 ||
       ThisThread()!=gameThread.load(std::memory_order_relaxed))return 0;
    return period.load(std::memory_order_acquire);
}
// Validate the period, System, scene and list count once and prepare the period copy if needed.
bool PrepareTable() noexcept {
    const auto* const* where=global.load(std::memory_order_acquire);
    const std::uint64_t p=CurrentPeriod(where);
    if(!p)return false;
    const unsigned char* system=nullptr;
    const void* scene=nullptr;
    std::uint64_t count=0;
    __try {
        system=reinterpret_cast<const unsigned char*>(*where);
        if(!system)return false;
        scene=edf::At<const void*>(system,kScene);
        count=edf::At<std::uint64_t>(system,kObjects+8);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    if(copiedFor!=p){copiedFor=p;Copy(system,scene);}
    return copyOk && system==copySystem && scene==copyScene && count>=copyCount;
}
// The copy's control block of `object` when the period's copy is good and still the System's, else null.
const void* Lookup(const void* object) noexcept {
    if(!object || !PrepareTable())return nullptr;
    const Slot* const table=slots.data();
    const std::size_t mask=slotMask;
    const std::uint32_t gen=currentGen;
    for(std::size_t i=edf::HashOf(object)&mask;;i=(i+1)&mask) {
        const Slot& c=table[i];
        if(c.gen!=gen){++stats.no;return nullptr;}
        if(c.object==object){++stats.yes;return c.ctrl;}
    }
}
}  // namespace

void Install(const void* const* systemGlobal) noexcept {
    open.store(false);
    releasing.store(0);
    global.store(systemGlobal,std::memory_order_release);
    period.fetch_add(1);
}
void Releasing() noexcept {
    releasing.fetch_add(1);
    period.fetch_add(1);
}
void Released(bool frame) noexcept {
    if(releasing.load()>0)releasing.fetch_sub(1);
    if(frame) {
        gameThread.store(ThisThread(),std::memory_order_relaxed);
        open.store(true);
    }
    period.fetch_add(1);
}
void Close() noexcept {
    open.store(false);
    period.fetch_add(1);
}
std::uint64_t Period() noexcept {
    return CurrentPeriod(global.load(std::memory_order_acquire));
}
bool Trusted(const void* object) noexcept { return Lookup(object)!=nullptr; }
const void* ControlOf(const void* object) noexcept { return Lookup(object); }
bool BeginBatch(Batch& out) noexcept {
    out={};
    if(!PrepareTable() || slots.empty())return false;
    out.table=slots.data();
    out.mask=slotMask;
    out.gen=currentGen;
    return true;
}
void EndBatch(const Batch& batch) noexcept {
    stats.yes+=batch.yes;
    stats.no+=batch.no;
}
bool Has(const void* object) noexcept {
    const void* ctrl=Lookup(object);
    bool yes=false;
    if(ctrl) {
        __try {
            yes=edf::At<std::int32_t>(ctrl,kCtrlUses)>0 &&
                !(edf::At<unsigned char>(object,kObjectFlags)&kRemoved);
        } __except(EXCEPTION_EXECUTE_HANDLER) { yes=false; }
    }
    return yes;
}
Stats TakeStats() noexcept { const Stats s=stats; stats={}; return s; }
}  // namespace stepobj
