// Native physics patches for the stock EDF.dll:
//  1. Rigid-body table growth: the stock automatic +0x1000 resize becomes proportional (cur/8) growth.
//  2. Motion-property ID limit: ID 0xFFFF is the failure sentinel, so allocation is capped below it and
//     exhausted requests fall back to the built-in presets (pop guard + weak-wrapper renewal included).
//  3. Static body pose commits skip the quaternion that only the dynamic branch reads.
//  4. Body notifications return early when both listener lists are empty.
//  5. Collision proxy pose publication prefetches the body ID and world reference.
//  6. Motion-property deduplication compares only an index of the shared (flag 0) entries.
//  7. Lock-on cone test (0x22DF30) skips the redundant 4x4 stack transpose and avoids atan2f on out-of-cone enemies.
//  8. Umbra occlusion query read (0x1631790) polls with D3D11_ASYNC_GETDATA_DONOTFLUSH first, avoiding per-query flushes.
//  9. Bullet broadphase collector (0x232AA0) caches RTTI vtable casts, skips atomic weak_ptr lock when owner!=target,
//     and inlines stock hknpWorld body-property lookups.
// 10. Cling contact callback (0x6DAC10) deduplicates the double 0x11AD2E0 lookup and inlines stock hknpWorld property reads.
#include "native_body_math.h"
#include "config.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "scene_draw/view_events.h"
#include "scene_draw/measure.h"
#include <d3d11.h>
#include <intrin.h>
#include <algorithm>
#include "edf/memory.h"
#include "edf/patch.h"
#include <atomic>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace crew {
namespace {
bool NativeCodeMatches(unsigned begin,unsigned end,std::uint64_t expected) noexcept {
    const auto* const code=image+begin;
    const unsigned bytes=end-begin;
    if(!edf::Readable(code,bytes))return false;
    std::uint64_t fingerprint=14695981039346656037ull;
    for(unsigned i=0;i<bytes;++i)fingerprint=(fingerprint^code[i])*1099511628211ull;
    return fingerprint==expected;
}

constexpr unsigned kMotionEntrySize=0x70;
constexpr int kMotionSearchLimit=0xFFFF;
constexpr unsigned kMotionAdd=0xE15190,kMotionReserve=0xE15C40;
constexpr int kMotionSlots=kMotionSearchLimit;   // ID 0xFFFF is the failure sentinel.
constexpr unsigned kMotionPop=0xE152B5;
constexpr unsigned char kMotionPopStock[]{
    0x81,0xFF,0xFF,0xFF,0xFF,0,0x74,0x3B,0x0F,0x1F,0,0x48,0x8B,0x4B,0x40,0x44,0x8B,0xCF,
    0x49,0x6B,0xD1,0x70,0x8B,0x0C,0x0A,0x8D,0x90,0,0,0,1,0x33,0xC8,0x81,0xE1,0xFF,0xFF,0xFF,0,
    0x33,0xCA,0xF0,0x0F,0xB1,0x4B,0x5C,0x74,0x3F,0x8B,0x43,0x5C,0x8B,0xF8,0x81,0xE7,0xFF,0xFF,0xFF,0,
    0x81,0xFF,0xFF,0xFF,0xFF,0,0x75,0xC8,
};
constexpr unsigned kMotionRetryCompare=0xE152F0-kMotionPop;
constexpr unsigned kMotionGrowthCall=0x11AE93C;
constexpr unsigned kMotionObjectCall=0x11ACF89;
constexpr unsigned kMotionWeakStart=0x11AD047,kMotionWeakExpire=0x11AD060,kMotionWeakCreate=0x11AD080;
constexpr unsigned char kMotionWeakStock[]{
    0x74,0x2B,0x41,0x8B,0x40,0x08,0x85,0xC0,0x74,0x23,0x8D,0x50,1,0xF0,0x41,0x0F,0xB1,0x50,8,
    0x74,0x10,0x85,0xC0,0x75,0xF1,0x49,0x89,0x36,0x4D,0x89,0x4E,8,0xE9,0x71,1,0,0,
};
constexpr unsigned char kMotionWeakRenew[]{
    0x74,0x17,0x41,0x8B,0x40,0x08,0x85,0xC0,0x74,0x0F,0x8D,0x50,1,0xF0,0x41,0x0F,0xB1,0x50,8,
    0x74,0x10,0x85,0xC0,0x75,0xF1,
    0x83,0xBC,0x24,0x98,0,0,0,5, // cmp dword ptr [rsp+98h],5
    0x72,0x16,0xEB,0x08,         // jb create wrapper; jmp stock empty result
};
static_assert(sizeof(kMotionWeakStock)==sizeof(kMotionWeakRenew));
static_assert(kMotionWeakStart+2+kMotionWeakRenew[1]==kMotionWeakExpire);
static_assert(kMotionWeakExpire+10+kMotionWeakRenew[34]==kMotionWeakCreate);

constexpr unsigned kMotionRelease=0xE15670,kMotionReleaseCall=0xDA90CB;
using AddMotionFn=std::uint16_t*(__fastcall*)(unsigned char*,std::uint16_t*,const unsigned char*);
using ReserveMotionFn=int*(__fastcall*)(unsigned char*,int*,int);
using ReleaseMotionFn=void(__fastcall*)(unsigned char*,std::uint16_t);

int* __fastcall CapMotionGrowth(unsigned char* library,int* out,int wanted) {
    if(edf::At<int>(library,0x48)>=kMotionSlots) {
        *out=static_cast<int>(0x80040200u);   // The native reserve function's failure value.
        return out;
    }
    return reinterpret_cast<ReserveMotionFn>(image+kMotionReserve)(library,out,wanted<kMotionSlots ? wanted : kMotionSlots);
}

std::uint16_t* __fastcall AddObjectMotionProperties(unsigned char* library,std::uint16_t* out,const unsigned char* key) {
    auto* const result=reinterpret_cast<AddMotionFn>(image+kMotionAdd)(library,out,key);
    if(*out!=kMotionSlots || edf::At<int>(library,0x48)<kMotionSlots)return result;

    static std::atomic<bool> reported{false};
    if(!reported.load(std::memory_order_relaxed) && !reported.exchange(true,std::memory_order_relaxed))
        Log("PHYSICS motion property IDs exhausted: using built-in presets for new objects");

    // These constructors consume the ID immediately. Only the built-in slots outlive both
    // xgs-owned bodies and native controllers that do not retain an xgs property handle.
    const auto* row=edf::At<const unsigned char*>(library,0x40);
    for(std::uint16_t i=0;i<5;++i,row+=kMotionEntrySize) {
        if(!std::memcmp(row+4,key+4,kMotionEntrySize-4)) {
            *out=i;
            return result;
        }
    }
    // The native stationary, dynamic and zero-gravity presets remain valid past exhaustion.
    *out=edf::At<float>(key,0x10)==0.0f && edf::At<float>(key,0x14)==0.0f ? 0 :
         edf::At<float>(key,8)==0.0f ? 2 : 1;
    return result;
}

void __fastcall ReleaseMotionProperties(unsigned char* library,std::uint16_t id) {
    // Native controllers can hold a preset after exhaustion, but unlike xgs they use the raw release API.
    if((id<5 || id==kMotionSlots) && edf::At<int>(library,0x48)>=kMotionSlots)return;
    reinterpret_cast<ReleaseMotionFn>(image+kMotionRelease)(library,id);
}

bool InstallMotionIdLimit() noexcept {
    enum class Target { add,grow,release };
    struct Call {
        unsigned site;
        Target target;
        unsigned char stock[5];
        unsigned char code[5]{0xE8,0,0,0,0};
    };
    Call calls[]{
        {kMotionObjectCall,Target::add,{0xE8,0x02,0x82,0xC6,0xFF}},
        {0xDE39E2,Target::add,{0xE8,0xA9,0x17,0x03,0}},
        {0xE167E6,Target::add,{0xE8,0xA5,0xE9,0xFF,0xFF}},
        {kMotionGrowthCall,Target::grow,{0xE8,0xFF,0x72,0xC6,0xFF}},
        {kMotionReleaseCall,Target::release,{0xE8,0xA0,0xC5,0x06,0}},
    };
    constexpr unsigned last=static_cast<unsigned>(sizeof(calls)/sizeof(calls[0]))-1;
    constexpr unsigned char savedId[]{0x44,0x0F,0xB7,0x8C,0x24,0x80,0,0,0,0x44,0x89,0x8C,0x24,0x98,0,0,0};
    if(!edf::Matches(image,kMotionPop,kMotionPopStock,sizeof(kMotionPopStock)) ||
       !edf::Matches(image,kMotionObjectCall+5,savedId,sizeof(savedId)) ||
       !edf::Matches(image,kMotionWeakStart,kMotionWeakStock,sizeof(kMotionWeakStock)))return false;
    for(const auto& call:calls)
        if(!edf::Matches(image,call.site,call.stock,sizeof(call.stock)))return false;
    void* const thunks[]{
        edf::AllocateNearThunk(image+kMotionObjectCall,reinterpret_cast<void*>(&AddObjectMotionProperties)),
        edf::AllocateNearThunk(image+kMotionGrowthCall,reinterpret_cast<void*>(&CapMotionGrowth)),
        edf::AllocateNearThunk(image+kMotionReleaseCall,reinterpret_cast<void*>(&ReleaseMotionProperties)),
    };
    if(!thunks[0] || !thunks[1] || !thunks[2]) {
        for(auto* thunk:thunks)if(thunk)VirtualFree(thunk,0,MEM_RELEASE);
        return false;
    }

    unsigned installed=0;
    for(;installed<=last;++installed) {
        auto& call=calls[installed];
        const auto delta=reinterpret_cast<std::intptr_t>(thunks[static_cast<unsigned>(call.target)])-
                         reinterpret_cast<std::intptr_t>(image+call.site+sizeof(call.code));
        if(delta<INT32_MIN || delta>INT32_MAX)break;
        const auto offset=static_cast<std::int32_t>(delta);
        std::memcpy(call.code+1,&offset,sizeof(offset));
        if(!edf::PatchCode(image+call.site,call.stock,call.code,sizeof(call.code)))break;
    }
    unsigned char guarded[sizeof(kMotionPopStock)];
    std::memcpy(guarded,kMotionPopStock,sizeof(guarded));
    guarded[4]=guarded[kMotionRetryCompare+4]=0;
    guarded[6]=0x73;                     // jae: the sentinel and higher indices cannot be allocated.
    guarded[kMotionRetryCompare+6]=0x72; // jb: recheck the same bound after a failed compare/exchange.
    // Preset wrappers leave their weak map entry behind when the last owner is destroyed.
    // Renew expired preset wrappers in the stock creation path before allowing those IDs as fallbacks.
    const bool weakPatched=installed>last && edf::PatchCode(image+kMotionWeakStart,kMotionWeakStock,
                                                           kMotionWeakRenew,sizeof(kMotionWeakStock));
    if(weakPatched && edf::PatchCode(image+kMotionPop,kMotionPopStock,guarded,sizeof(guarded)))return true;

    bool restored=!weakPatched || edf::PatchCode(image+kMotionWeakStart,kMotionWeakRenew,kMotionWeakStock,
                                               sizeof(kMotionWeakStock));
    while(installed) {
        const auto& call=calls[--installed];
        restored=edf::PatchCode(image+call.site,call.code,call.stock,sizeof(call.stock)) && restored;
    }
    if(restored)for(auto* thunk:thunks)VirtualFree(thunk,0,MEM_RELEASE);
    return false;
}

// Shared motion-property index. The stock add 0xE15190 deduplicates a request whose flag word is 0 by scanning every
// row from ID 0 and comparing all 28 words; flagged (exclusive) rows and the free-list links never match except a
// free row whose link happens to be 0. Keep, per library, the ascending IDs whose flag word was 0 when last written,
// and compare only those. The list is a superset: every write that can turn a row's flag word into 0 (the add's copy,
// the in-place update's copy, the slot release) refreshes the row's membership under the library's lock, and the
// lookup still checks id<count, the flag word and the whole record, so stale IDs never match.
constexpr unsigned kMotionSearch=0xE151B5,kMotionSearchMiss=0xE15213,kMotionSearchHit=0xE151F1;
constexpr unsigned kMotionCopy=0xDCF870,kMotionAllocCopy=0xE1539B,kMotionUpdateCopy=0xE15D64;
constexpr unsigned kMotionSlotRelease=0xE154F0,kMotionSlotReleaseCall=0xE15714;
constexpr unsigned kMotionBuild=0xE155D0,kMotionBuildCalls[]{0xDA2637,0x11AD45B};
constexpr unsigned kMotionSearchCheck=0xE151AC;
constexpr unsigned char kMotionSearchStock[]{
    0x45,0x33,0xED,0x44,0x39,0x6D,0x00,0x75,0x5E,0x4C,0x63,0x5B,0x48,0x45,0x8B,0xD5,0x4C,0x8B,0x4B,0x40,0x4D,0x85,
    0xDB,0x7E,0x4E,0x45,0x8B,0xC5,0x4C,0x2B,0xCD,0x0F,0x1F,0x44,0x00,0x00,0x49,0x8B,0xD5,0x48,0x8B,0xCD,0x8B,0x01,
    0x41,0x39,0x04,0x09,0x75,0x26,0x48,0xFF,0xC2,0x48,0x83,0xC1,0x04,0x48,0x83,0xFA,0x1C,0x7C,0xEB,0x41,0x83,0xFA,
    0xFF,0x74,0x22,0x66,0x45,0x89,0x14,0x24,0x49,0x8B,0xC4,0x48,0x83,0xC4,0x28,0x41,0x5D,0x41,0x5C,0x5D,0x5B,0xC3,
    0x41,0xFF,0xC2,0x49,0xFF,0xC0,0x49,0x83,0xC1,0x70,0x4D,0x3B,0xC3,0x7C,0xBD,
};
static_assert(kMotionSearchCheck+sizeof(kMotionSearchStock)==kMotionSearchMiss);
constexpr unsigned kMotionSearchSkip=kMotionSearch-kMotionSearchCheck;
// The allocation's copy: rcx = row, rdx = key, rbx = library, di = the new ID.
constexpr unsigned char kMotionAllocCopyStock[]{
    0x48,0x8B,0x53,0x40,0x0F,0xB7,0xC7,0x48,0x6B,0xC8,0x70,0x48,0x03,0xCA,0x48,0x8B,0xD5,0xE8,0xD0,0xA4,0xFB,0xFF,
};
static_assert(0xE1538A+sizeof(kMotionAllocCopyStock)==kMotionAllocCopy+5);
using MotionCopyFn=void*(__fastcall*)(unsigned char*,const unsigned char*);
using MotionSlotReleaseFn=void*(__fastcall*)(unsigned char*,void*,int);
using MotionBuildFn=void*(__fastcall*)(unsigned char*,float);

struct MotionIndex {
    SRWLOCK lock=SRWLOCK_INIT;
    std::vector<std::uint32_t> shared;  // ascending
    bool complete=true;                 // false after an allocation failure: the lookup scans the table instead
};
SRWLOCK motionIndexesLock=SRWLOCK_INIT;
std::unordered_map<const unsigned char*,MotionIndex*>* motionIndexes=nullptr;  // never freed: no teardown race
std::atomic<bool> motionIndexFailed{false};

const unsigned char* MotionRow(const unsigned char* library,std::uint32_t id) noexcept {
    return edf::At<const unsigned char*>(library,0x40)+static_cast<std::size_t>(id)*kMotionEntrySize;
}

bool SharedMotionRow(const unsigned char* library,std::uint32_t id) noexcept {
    return static_cast<std::int64_t>(id)<edf::At<int>(library,0x48) && edf::At<std::uint32_t>(MotionRow(library,id),0)==0;
}

// The stock scan's answer (first equal row), for a library whose index could not be kept.
int ScanSharedMotion(const unsigned char* library,const unsigned char* key) noexcept {
    const int count=edf::At<int>(library,0x48);
    const auto* row=edf::At<const unsigned char*>(library,0x40);
    for(int id=0;id<count;++id,row+=kMotionEntrySize)
        if(!std::memcmp(row,key,kMotionEntrySize))return id;
    return -1;
}

// Under the index's exclusive lock.
void RebuildMotionIndex(MotionIndex& index,const unsigned char* library) noexcept {
    index.shared.clear();
    index.complete=true;
    try {
        const int count=edf::At<int>(library,0x48);
        for(int id=0;id<count;++id)
            if(!edf::At<std::uint32_t>(MotionRow(library,static_cast<std::uint32_t>(id)),0))
                index.shared.push_back(static_cast<std::uint32_t>(id));
    } catch(...) {
        index.shared.clear();
        index.complete=false;
    }
}

// Under the index's exclusive lock, after the row was written.
void RefreshMotionRow(MotionIndex& index,const unsigned char* library,std::uint32_t id) noexcept {
    if(!index.complete)return;
    auto& ids=index.shared;
    const auto at=std::lower_bound(ids.begin(),ids.end(),id);
    const bool listed=at!=ids.end() && *at==id;
    if(SharedMotionRow(library,id)==listed)return;
    if(listed) {
        ids.erase(at);
        return;
    }
    try {
        ids.insert(at,id);
    } catch(...) {
        ids.clear();
        index.complete=false;
    }
}

// The library's index, made (from the rows as they are) on first use. Null when nothing could be allocated: all
// libraries then use the stock scan, since an index made later would have missed the unlocked writes.
MotionIndex* MotionIndexOf(const unsigned char* library) noexcept {
    if(motionIndexFailed.load(std::memory_order_acquire))return nullptr;
    MotionIndex* index=nullptr;
    AcquireSRWLockShared(&motionIndexesLock);
    if(motionIndexes) {
        const auto found=motionIndexes->find(library);
        if(found!=motionIndexes->end())index=found->second;
    }
    ReleaseSRWLockShared(&motionIndexesLock);
    if(index)return index;
    AcquireSRWLockExclusive(&motionIndexesLock);
    try {
        if(!motionIndexes)motionIndexes=new std::unordered_map<const unsigned char*,MotionIndex*>();
        auto& slot=(*motionIndexes)[library];
        if(!slot) {
            auto* const made=new MotionIndex();
            AcquireSRWLockExclusive(&made->lock);
            RebuildMotionIndex(*made,library);
            ReleaseSRWLockExclusive(&made->lock);
            slot=made;
        }
        index=slot;
    } catch(...) {
        motionIndexFailed.store(true,std::memory_order_release);
        index=nullptr;
    }
    ReleaseSRWLockExclusive(&motionIndexesLock);
    return index;
}

// Replaces the scan at 0xE151B5 (the request's flag word is already known to be 0). The lowest equal ID, or -1.
int __fastcall FindSharedMotion(const unsigned char* library,const unsigned char* key) noexcept {
    auto* const index=MotionIndexOf(library);
    if(!index)return ScanSharedMotion(library,key);
    AcquireSRWLockShared(&index->lock);
    int found=-1;
    if(!index->complete) {
        found=ScanSharedMotion(library,key);
    } else {
        const int count=edf::At<int>(library,0x48);
        const auto* const rows=edf::At<const unsigned char*>(library,0x40);
        for(const auto id:index->shared) {
            if(static_cast<std::int64_t>(id)>=count)break;
            const auto* const row=rows+static_cast<std::size_t>(id)*kMotionEntrySize;
            if(!edf::At<std::uint32_t>(row,0) && !std::memcmp(row,key,kMotionEntrySize)) {
                found=static_cast<int>(id);
                break;
            }
        }
    }
    ReleaseSRWLockShared(&index->lock);
    return found;
}

// The stock row copy 0xDCF870 at the add (0xE1539B) and in-place update (0xE15D64), with the row's membership.
void __fastcall CopyMotionRow(unsigned char* row,const unsigned char* key,unsigned char* library,unsigned id) noexcept {
    const auto copy=reinterpret_cast<MotionCopyFn>(image+kMotionCopy);
    auto* const index=MotionIndexOf(library);
    if(!index) {
        copy(row,key);
        return;
    }
    AcquireSRWLockExclusive(&index->lock);
    copy(row,key);
    RefreshMotionRow(*index,library,id);
    ReleaseSRWLockExclusive(&index->lock);
}

// 0xE15670's slot release 0xE154F0 (slots = library + 0x40). A freed row's flag word becomes its free-list link,
// which is 0 when slot 0 heads the list, so the row's membership is read back rather than dropped.
void* __fastcall ReleaseMotionSlot(unsigned char* slots,void* out,int id) noexcept {
    const auto release=reinterpret_cast<MotionSlotReleaseFn>(image+kMotionSlotRelease);
    auto* const library=slots-0x40;
    auto* const index=MotionIndexOf(library);
    if(!index)return release(slots,out,id);
    AcquireSRWLockExclusive(&index->lock);
    auto* const result=release(slots,out,id);
    if(id>=0)RefreshMotionRow(*index,library,static_cast<std::uint32_t>(id));
    ReleaseSRWLockExclusive(&index->lock);
    return result;
}

// The preset build 0xE155D0 right after the library's constructor: drop what a previous library at this address left.
// Not held across the build, whose adds take the lock themselves.
void* __fastcall BuildMotionLibrary(unsigned char* library,float scale) noexcept {
    if(auto* const index=MotionIndexOf(library)) {
        AcquireSRWLockExclusive(&index->lock);
        RebuildMotionIndex(*index,library);
        ReleaseSRWLockExclusive(&index->lock);
    }
    return reinterpret_cast<MotionBuildFn>(image+kMotionBuild)(library,scale);
}

// The copy call sites pass the library and ID the native code keeps in nonvolatile registers.
bool RedirectMotionCopy(unsigned site,const unsigned char (&load)[7]) noexcept {
    unsigned char code[7+12]{};
    std::memcpy(code,load,sizeof(load));
    code[7]=0x48;
    code[8]=0xB8;                       // mov rax,CopyMotionRow
    auto* const target=reinterpret_cast<void*>(&CopyMotionRow);
    std::memcpy(code+9,&target,sizeof(target));
    code[17]=0xFF;
    code[18]=0xE0;                      // jmp rax
    auto* const thunk=edf::AllocateNearCode(image+site,code,sizeof(code));
    if(!thunk)return false;
    bool changed=false;
    edf::RedirectCall(image+site,image+kMotionCopy,thunk,changed);
    if(changed)return true;
    VirtualFree(thunk,0,MEM_RELEASE);
    return false;
}

bool InstallMotionSharedIndex() noexcept {
    const auto callsTo=[](unsigned site,unsigned target) {
        return image[site]==0xE8 && static_cast<std::int64_t>(site)+5+edf::At<std::int32_t>(image,site+1)==target;
    };
    if(!edf::Matches(image,kMotionSearchCheck,kMotionSearchStock,sizeof(kMotionSearchStock)) ||
       !edf::Matches(image,0xE1538A,kMotionAllocCopyStock,sizeof(kMotionAllocCopyStock)) ||
       !NativeCodeMatches(kMotionCopy,0xDCF88D,0xA905479664AE9D65ull) ||
       !NativeCodeMatches(0xE15CC0,kMotionUpdateCopy,0xBD5D54D22E0B2620ull) ||
       !callsTo(kMotionUpdateCopy,kMotionCopy) ||
       !NativeCodeMatches(0xE15670,kMotionSlotReleaseCall,0xB273EE4CE737448Eull) ||
       !callsTo(kMotionSlotReleaseCall,kMotionSlotRelease) ||
       !NativeCodeMatches(kMotionSlotRelease,0xE155C2,0xBF8766940690D700ull) ||
       !NativeCodeMatches(kMotionBuild,0xE15668,0xB6D53C944025361Bull))return false;
    for(const auto call:kMotionBuildCalls)
        if(!callsTo(call,kMotionBuild))return false;

    // Every writer first: the lookup may only trust the list once all of them keep it.
    constexpr unsigned char allocLoad[7]{0x4C,0x8B,0xC3,0x44,0x0F,0xB7,0xCF};   // mov r8,rbx; movzx r9d,di
    constexpr unsigned char updateLoad[7]{0x4C,0x8B,0xC5,0x44,0x0F,0xB7,0xCB};  // mov r8,rbp; movzx r9d,bx
    if(!RedirectMotionCopy(kMotionAllocCopy,allocLoad) || !RedirectMotionCopy(kMotionUpdateCopy,updateLoad))return false;
    bool changed=false;
    edf::RedirectCall(image+kMotionSlotReleaseCall,image+kMotionSlotRelease,reinterpret_cast<void*>(&ReleaseMotionSlot),
                      changed);
    if(!changed)return false;
    for(const auto call:kMotionBuildCalls) {
        changed=false;
        edf::RedirectCall(image+call,image+kMotionBuild,reinterpret_cast<void*>(&BuildMotionLibrary),changed);
        if(!changed)return false;
    }

    auto* const site=image+kMotionSearch;
    auto* const thunk=edf::AllocateNearThunk(site,reinterpret_cast<void*>(&FindSharedMotion));
    if(!thunk)return false;
    // mov rcx,rbx; mov rdx,rbp; call FindSharedMotion; test eax,eax; js miss; mov r10d,eax; jmp hit (stores r10w)
    unsigned char code[kMotionSearchHit-kMotionSearch];   // the stock hit tail at 0xE151F1 stays
    std::memset(code,0xCC,sizeof(code));
    constexpr unsigned char head[]{0x48,0x8B,0xCB,0x48,0x8B,0xD5,0xE8,0,0,0,0,0x85,0xC0,0x78,0,0x44,0x8B,0xD0,0xEB,0};
    std::memcpy(code,head,sizeof(head));
    const auto delta=reinterpret_cast<std::intptr_t>(thunk)-reinterpret_cast<std::intptr_t>(site+11);
    if(delta<INT32_MIN || delta>INT32_MAX) {
        VirtualFree(thunk,0,MEM_RELEASE);
        return false;
    }
    const auto rel32=static_cast<std::int32_t>(delta);
    std::memcpy(code+7,&rel32,sizeof(rel32));
    code[14]=static_cast<unsigned char>(kMotionSearchMiss-(kMotionSearch+15));
    code[19]=static_cast<unsigned char>(kMotionSearchHit-(kMotionSearch+20));
    if(edf::PatchCode(site,kMotionSearchStock+kMotionSearchSkip,code,sizeof(code)))return true;
    VirtualFree(thunk,0,MEM_RELEASE);
    return false;
}

constexpr unsigned kBodyGrowthListener=0x11AE980,kBodyGrowthCall=0x11AE99F;
constexpr unsigned kBodyResize=0xE42730,kBodyArrayResize=0xE42FE0;
constexpr unsigned kBodyGrowthStep=0x1000,kBodyGrowthMaxStep=0x8000,kBodyRecordBytes=0xB0;
constexpr unsigned kBodyCapacityLimit=(INT32_MAX-0x20u)/kBodyRecordBytes;
constexpr unsigned kBodyCommitBytesPerSlot=512;
using BodyResizeFn=void*(__fastcall*)(void*,void*,void*,int);

// Only the stock automatic-growth request is eligible. Explicit reserves and unusual sizes retain their arguments.
int BodyGrowthCapacity(int current,int requested,std::uint64_t availableCommit) noexcept {
    if(current<=0 || static_cast<std::int64_t>(current)+kBodyGrowthStep!=requested)return requested;
    const auto count=static_cast<unsigned>(current);
    const auto proportional=(count/8+kBodyGrowthStep-1)&~(kBodyGrowthStep-1);
    if(proportional<=kBodyGrowthStep)return requested;
    const auto step=(std::min)(proportional,kBodyGrowthMaxStep);
    const auto target=static_cast<std::uint64_t>(count)+step;
    // The native body-buffer byte count is signed. Also allow room for side tables during relocation.
    if(target>kBodyCapacityLimit || target*kBodyCommitBytesPerSlot>availableCommit)return requested;
    return static_cast<int>(target);
}

void* __fastcall GrowBodyCapacity(void* manager,void* result,void* external,int requested) {
    if(!external) {
        const int current=edf::At<int>(manager,0x18);
        if(BodyGrowthCapacity(current,requested,UINT64_MAX)!=requested) {
            MEMORYSTATUSEX memory{};
            memory.dwLength=sizeof(memory);
            if(GlobalMemoryStatusEx(&memory))
                requested=BodyGrowthCapacity(current,requested,memory.ullAvailPageFile);
        }
    }
    return reinterpret_cast<BodyResizeFn>(image+kBodyResize)(manager,result,external,requested);
}

bool InstallBodyCapacityGrowth() noexcept {
    if(!NativeCodeMatches(kBodyGrowthListener,0x11AE9A9,0xA18F36A1E1457D94ull) ||
       !NativeCodeMatches(kBodyResize,0xE42782,0x93EA381687190B60ull) ||
       !NativeCodeMatches(0xE43190,0xE432AE,0xDFAC3BCDCEE283E0ull))return false;
    bool changed=false;
    edf::RedirectCall(image+kBodyGrowthCall,image+kBodyResize,reinterpret_cast<void*>(&GrowBodyCapacity),changed);
    return changed;
}

constexpr unsigned kBodyQuaternionCall=0xE51651,kNativeBodyQuaternion=0x98BF30;
constexpr unsigned char kBodyQuaternionStock[]{0xE8,0xDA,0xA8,0xB3,0xFF};

bool InstallStaticBodyQuaternionSkip() noexcept {
    // The changed-pose path leaves the hknpBody in rdi until it notifies the world.
    constexpr unsigned char setter[]{
        0x48,0x8D,0x4C,0x24,0x30,0x48,0x8B,0xD6,0x4C,0x89,0xBC,0x24,0xA8,0,0,0,
        0xE8,0xDA,0xA8,0xB3,0xFF,0x4D,0x8B,0xC6,0x48,0x8B,0xD6,0x48,0x8B,0xCF,
        0xE8,0x5C,0x80,0xF9,0xFF,0x8B,0x84,0x24,0xB0,0,0,0,0x4C,0x8D,0x44,0x24,0x30,
        0x45,0x33,0xC9,0x89,0x44,0x24,0x20,0x48,0x8B,0xD7,0x49,0x8D,0x4D,0xE8,0xE8,0xDD,0xEF,0xF5,0xFF,
    };
    constexpr unsigned char motionId[]{0x8B,0xBA,0x80,0,0,0};
    constexpr unsigned char motionBranch[]{0x85,0xFF,0x0F,0x84,0x2E,0x07,0,0};
    constexpr unsigned char staticUpdate[]{0x49,0x8B,0xCE,0xE8,0x73,0x88,0x03,0};
    constexpr unsigned char dynamicQuaternion[]{0x4D,0x85,0xC9,0x0F,0x84,0x64,1,0,0,0x41,0x0F,0x10,0x9E,
        0xA0,0,0,0,0x41,0x0F,0x10,0x29};
    constexpr unsigned char quaternionSig[]{0x40,0x53,0x48,0x83,0xEC,0x10,0xF3,0x0F,0x10,0x1A,0x0F,0x57,0xC0};
    if(!edf::Matches(image,0xE51641,setter,sizeof(setter)) ||
       !edf::Matches(image,0xDB06CB,motionId,sizeof(motionId)) ||
       !edf::Matches(image,0xDB07DF,motionBranch,sizeof(motionBranch)) ||
       !edf::Matches(image,0xDB0F15,staticUpdate,sizeof(staticUpdate)) ||
       !edf::Matches(image,0xDB0911,dynamicQuaternion,sizeof(dynamicQuaternion)) ||
       !edf::Matches(image,kNativeBodyQuaternion,quaternionSig,sizeof(quaternionSig)))return false;

    // Motion ID zero goes directly to the static update without reading the supplied quaternion.
    // Use the home space for MXCSR and keep the native math when FP exceptions are unmasked.
    unsigned char code[]{
        0x83,0xBF,0x80,0,0,0,0,          // cmp dword ptr [rdi+80h],0
        0x75,0x16,                     // jne stock
        0x0F,0xAE,0x5C,0x24,0x08,       // stmxcsr [rsp+8]
        0x8B,0x44,0x24,0x08,            // mov eax,[rsp+8]
        0x25,0x80,0x1F,0,0,            // and eax,1f80h
        0x3D,0x80,0x1F,0,0,            // cmp eax,1f80h
        0x75,0x01,0xC3,                // jne stock; ret
        0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0,
    };
    auto* const site=image+kBodyQuaternionCall;
    auto* const original=image+kNativeBodyQuaternion;
    std::memcpy(code+33,&original,sizeof(original));
    auto* const thunk=edf::AllocateNearCode(site,code,sizeof(code));
    if(!thunk)return false;
    const auto delta=reinterpret_cast<std::intptr_t>(thunk)-reinterpret_cast<std::intptr_t>(site+5);
    if(delta>=INT32_MIN && delta<=INT32_MAX) {
        unsigned char call[]{0xE8,0,0,0,0};
        const auto rel32=static_cast<std::int32_t>(delta);
        std::memcpy(call+1,&rel32,sizeof(rel32));
        if(edf::PatchCode(site,kBodyQuaternionStock,call,sizeof(call)))return true;
    }
    VirtualFree(thunk,0,MEM_RELEASE);
    return false;
}

constexpr unsigned kBodySignalStart=0xE51683,kBodySignalDone=0xE51793;
constexpr unsigned char kBodySignalStock[]{
    0x49,0x8B,0x85,0x60,0x07,0,0,0x4D,0x8D,0xB5,0x60,0x07,0,0,
    0x48,0x83,0xE0,0xFD,0x48,0x83,0xC8,0x01,0x48,0x8B,0xC8,
    0x49,0x89,0x85,0x60,0x07,0,0,0x48,0x83,0xE1,0xFC,0x74,0x50,0x0F,0x1F,0x80,0,0,0,0,
};
constexpr unsigned char kBodySignalEmptyGate[]{
    0x4D,0x8D,0xB5,0x60,0x07,0,0,  // lea r14,[r13+760h]
    0x49,0x8B,0x06,                // mov rax,[r14]
    0x48,0x85,0xC0,0x75,0x0E,      // test rax,rax; jne dispatch
    0x49,0x83,0xBD,0xB8,0x07,0,0,0,// cmp qword ptr [r13+7b8h],0
    0x0F,0x84,0xF3,0,0,0,          // je 0xE51793, the shared epilogue
    0x24,0xFD,0x0C,0x01,           // dispatch: clear bit 1 and set bit 0
    0x48,0x8B,0xC8,0x49,0x89,0x06, // mov rcx,rax; mov [r14],rax
    0x48,0x83,0xE1,0xFC,0x74,0x49, // and rcx,-4; je 0xE516F9
};
static_assert(sizeof(kBodySignalStock)==sizeof(kBodySignalEmptyGate));
static_assert(kBodySignalStart+sizeof(kBodySignalStock)==0xE516B0);
static_assert(kBodySignalStart+29+kBodySignalEmptyGate[25]==kBodySignalDone);

bool InstallEmptyBodySignalGate() noexcept {
    constexpr unsigned char second[]{
        0x49,0x8B,0x85,0xB8,0x07,0,0,0x48,0x83,0xE0,0xFD,0x48,0x83,0xC8,1,0x48,0x8B,0xC8,
        0x49,0x89,0x85,0xB8,0x07,0,0,0x48,0x83,0xE1,0xFC,0x74,0x4E,
    };
    constexpr unsigned char epilogue[]{
        0x0F,0x28,0x74,0x24,0x50,0x0F,0x28,0x7C,0x24,0x40,0x48,0x83,0xC4,0x60,0x41,0x5E,0x41,0x5D,
        0x5F,0x5E,0x5B,0xC3,
    };
    if(!edf::Matches(image,0xE5170B,second,sizeof(second)) ||
       !edf::Matches(image,kBodySignalDone,epilogue,sizeof(epilogue)))return false;
    // The empty heads have no dispatch state. A listener or any flag keeps both original traversals.
    // The shared epilogue is also used by the stock tolerance check. r12 and r15 have only been saved.
    return edf::PatchCode(image+kBodySignalStart,kBodySignalStock,kBodySignalEmptyGate,sizeof(kBodySignalStock));
}

constexpr unsigned kPoseSetter=0x109B50,kPoseSetterCall=0x6EDC0C;
constexpr unsigned char kPoseSetterStock[]{
    0x41,0x0F,0x28,0x00,0x0F,0x29,0x42,0x60,0x41,0x0F,0x28,0x48,0x10,0x0F,0x29,0x4A,
    0x70,0x41,0x0F,0x28,0x40,0x20,0x0F,0x29,0x82,0x80,0x00,0x00,0x00,0x41,0x0F,0x28,
    0x48,0x30,0x0F,0x29,0x8A,0x90,0x00,0x00,0x00,0xC3,
};
constexpr unsigned char kPoseSetterSite[]{
    0x48,0x8B,0x93,0xB0,0x00,0x00,0x00,0x48,0x8D,0x8E,0x10,0x01,0x00,0x00,0x4C,0x8D,
    0x44,0x24,0x60,0xE8,0x3F,0xBF,0xA1,0xFF,
};
constexpr unsigned char kPoseCompoundSubmit[]{
    0x48,0x8D,0x8E,0x10,0x01,0x00,0x00,0xE8,0x28,0xBF,0xA1,0xFF,0x48,0x8B,0x8E,0xC0,
    0x00,0x00,0x00,0x48,0x8B,0x49,0x58,0xE8,0x48,0x28,0x6C,0x00,
};

bool InstallEarlyProxyBodyPrefetch() noexcept {
    constexpr unsigned callOffset=kPoseSetterCall-0x6EDBF9;
    if(!edf::Matches(image,kPoseSetter,kPoseSetterStock,sizeof(kPoseSetterStock)) ||
       !edf::Matches(image,kPoseSetterCall-callOffset,kPoseSetterSite,sizeof(kPoseSetterSite)) ||
       !edf::Matches(image,0x6EDC4C,kPoseCompoundSubmit,sizeof(kPoseCompoundSubmit)))return false;
    // Warm the body ID and world reference during pose publication, before the later compound walk.
    constexpr unsigned char prefetch[]{
        0x48,0x8B,0x42,0x10,
        0x0F,0x18,0x88,0xF0,0,0,0,
        0x0F,0x18,0x88,0,1,0,0,
    };
    unsigned char code[sizeof(prefetch)+sizeof(kPoseSetterStock)];
    std::memcpy(code,prefetch,sizeof(prefetch));
    std::memcpy(code+sizeof(prefetch),kPoseSetterStock,sizeof(kPoseSetterStock));
    auto* const site=image+kPoseSetterCall;
    auto* const thunk=edf::AllocateNearCode(site,code,sizeof(code));
    if(!thunk)return false;
    const auto delta=reinterpret_cast<std::intptr_t>(thunk)-reinterpret_cast<std::intptr_t>(site+5);
    if(delta>=INT32_MIN && delta<=INT32_MAX) {
        unsigned char call[]{0xE8,0,0,0,0};
        const auto rel32=static_cast<std::int32_t>(delta);
        std::memcpy(call+1,&rel32,sizeof(rel32));
        if(edf::PatchCode(site,kPoseSetterSite+callOffset,call,sizeof(call)))return true;
    }
    VirtualFree(thunk,0,MEM_RELEASE);
    return false;
}

// 7. Vanilla lock-on cone test (0x22DF30): checks target flags, team relation (0x22DC10), range, front hemisphere,
//    then yaw and pitch against cone+0x40 / +0x44. The stock code transposes the 4x4 cone matrix onto the stack and
//    recomputes dot(row2, d), then calls atan2f even for enemies far outside the cone. Computing dot(row0/1, d)
//    directly and screening with a conservative 1.0005*tan(maxAngle) bound skips the transpose and out-of-cone atan2f
//    while calling the stock 0x12DA90C (atan2f) for every in-cone or near-boundary target for bit-identical outputs.
constexpr unsigned kLockConeFn=0x22DF30,kLockConeEnd=0x22E17A;
constexpr unsigned kLockConeTargetCheck=0x22DC10,kStockAtan2f=0x12DA90C;
constexpr unsigned kLockConeCalls[]{0x22E5F8,0x6941C3,0x6964C2};
using LockTargetCheckFn=bool(__fastcall*)(const unsigned char*,std::uint32_t);
using StockAtan2fFn=float(__cdecl*)(float,float);

struct TanCache { float angle=-1.0f,bound=0.0f; };
inline float ConservativeTan(TanCache& cache,float maxAngle) noexcept {
    if(cache.angle!=maxAngle) {
        cache.angle=maxAngle;
        cache.bound=std::tan(maxAngle)*1.0005f+1.0e-6f;
    }
    return cache.bound;
}

bool __fastcall LockConeFastPath(float* out,const unsigned char* target,const unsigned char* cone) noexcept {
    if(!target[0x2A])return false;
    const std::uint32_t kind=edf::At<std::uint32_t>(target,0);
    if(kind==0) {
        if(!(cone[0x58]&1u))return false;
    } else if(kind==1) {
        if(!(cone[0x58]&2u))return false;
    }
    if(!reinterpret_cast<LockTargetCheckFn>(image+kLockConeTargetCheck)(target,edf::At<std::uint32_t>(cone,0x54)))
        return false;

    const float dx=edf::At<float>(target,0x10)-edf::At<float>(cone,0x30);
    const float dy=edf::At<float>(target,0x14)-edf::At<float>(cone,0x34);
    const float dz=edf::At<float>(target,0x18)-edf::At<float>(cone,0x38);
    const float targetScale=edf::At<float>(target,0x20);
    const float maxRange=edf::At<float>(cone,0x50)*targetScale;
    const float distSq=(dy*dy+dx*dx)+dz*dz;
    if(distSq>maxRange*maxRange)return false;

    const float lz=(edf::At<float>(cone,0x24)*dy+edf::At<float>(cone,0x20)*dx)+edf::At<float>(cone,0x28)*dz;
    if(0.0f>lz)return false;

    const float maxYaw=edf::At<float>(cone,0x40);
    const float lx=(edf::At<float>(cone,0x00)*dx+edf::At<float>(cone,0x04)*dy)+edf::At<float>(cone,0x08)*dz;
    thread_local TanCache yawCache,pitchCache;
    if(lz>1.0e-20f && maxYaw>=0.0f && maxYaw<1.50f) {
        if(std::fabs(lx)>lz*ConservativeTan(yawCache,maxYaw))return false;
    }
    const auto atan2Stock=reinterpret_cast<StockAtan2fFn>(image+kStockAtan2f);
    const float yaw=(lx==0.0f && lz==0.0f) ? 0.0f : std::fabs(atan2Stock(lx,lz));
    if(yaw>maxYaw)return false;

    const float maxPitch=edf::At<float>(cone,0x44);
    const float ly=(edf::At<float>(cone,0x10)*dx+edf::At<float>(cone,0x14)*dy)+edf::At<float>(cone,0x18)*dz;
    if(lz>1.0e-20f && maxPitch>=0.0f && maxPitch<1.50f) {
        if(std::fabs(ly)>lz*ConservativeTan(pitchCache,maxPitch))return false;
    }
    const float pitch=(ly==0.0f && lz==0.0f) ? 0.0f : std::fabs(atan2Stock(ly,lz));
    if(pitch>maxPitch)return false;

    out[0]=yaw;
    out[1]=pitch;
    out[4]=lz/targetScale;
    return true;
}

bool InstallLockConeFastPath() noexcept {
    if(!NativeCodeMatches(kLockConeFn,kLockConeEnd,0xCFF8A0E27767DECEull))return false;
    const auto callsTarget=[](unsigned site,unsigned target) noexcept {
        return edf::Readable(image+site,5) && image[site]==0xE8 &&
               static_cast<std::int64_t>(site)+5+edf::At<std::int32_t>(image,site+1)==target;
    };
    for(const unsigned site:kLockConeCalls)if(!callsTarget(site,kLockConeFn))return false;
    unsigned patched=0;
    for(const unsigned site:kLockConeCalls) {
        bool changed=false;
        if(edf::RedirectCall(image+site,image+kLockConeFn,reinterpret_cast<void*>(&LockConeFastPath),changed) && changed)
            ++patched;
    }
    return patched==sizeof(kLockConeCalls)/sizeof(kLockConeCalls[0]);
}

// 8. Umbra occlusion query read (0x1631790, called only from Commander at 0x11E4244):
//    The stock function calls _Xtime_get_ticks() three times before polling and calls ID3D11DeviceContext::GetData
//    with flags=0 (forcing an implicit command-buffer Flush on every pending query, up to ~317 times/frame).
//    Poll with D3D11_ASYNC_GETDATA_DONOTFLUSH first; on wait==0 return immediately on S_FALSE with zero flushes
//    and zero clock calls. On wait==1, flush at most once so a same-frame query can never deadlock, then poll
//    with DONOTFLUSH until ready, device-removed, or the timeout elapses. On timeout (never on device-removed),
//    return true with *outPixels=100 (> 0xA at 0x11E4255) so Umbra treats the cell conservatively visible rather
//    than consuming its -1 sentinel as occluded (which would cause disappearing geometry).
constexpr unsigned kOcclQueryFn=0x1631790,kOcclQueryEnd=0x16318E4,kOcclQueryCall=0x11E4244;
using StockOcclQueryFn=bool(__fastcall*)(unsigned char*,void* const*,unsigned char*,std::uint64_t*,std::uint8_t);
std::atomic<bool> umbraLatentInstalled{false};
std::atomic<bool> sceneReady{false};

struct SceneView {
    unsigned char* commander;
    int mode;
    bool replacePrepass=false;
    bool opaqueStarted=false;
};
thread_local std::vector<SceneView> sceneViews;
thread_local int recordingMode=-1;
thread_local int queuedMode=-1;

int EffectiveSceneOcclusion(bool beginView=false) noexcept {
    if(!sceneReady.load(std::memory_order_acquire))return 0;
    if(!beginView) {
        if(recordingMode>=0)return recordingMode;
        if(!sceneViews.empty())return sceneViews.back().mode;
    }
    const auto& cfg=Cfg();
    if(!cfg.enabled || (!cfg.frameRateCap && cfg.sceneOcclusion>=2))return 0;
    return cfg.sceneOcclusion;
}

// 11B6B14 resolves visibility on the producer. 11B5AF9 processes it later on the
// render thread. Keep the snapshot with this command, even for two queued views
// of the same camera. Both copy routines skip padding +18..+1F between the three
// pointers and the aligned view block. Only the type-0 producer writes this byte.
using RecordViewFn=void(__fastcall*)(void*,void*,void*);
using CopyViewFn=void*(__fastcall*)(unsigned char*,const unsigned char*);
void __fastcall RecordMainView(void* world,void* queue,void* view) {
    const int saved=recordingMode;
    recordingMode=EffectiveSceneOcclusion(true);
    __try {
        reinterpret_cast<RecordViewFn>(image+0x11B6AA0)(world,queue,view);
    } __finally {
        recordingMode=saved;
    }
}
void* __fastcall QueueMainView(unsigned char* dst,const unsigned char* src) {
    auto* const result=reinterpret_cast<CopyViewFn>(image+0x11B41F0)(dst,src);
    dst[0x18]=static_cast<unsigned char>(EffectiveSceneOcclusion());
    return result;
}
void* __fastcall ReadQueuedView(unsigned char* dst,const unsigned char* src) {
    auto* const result=reinterpret_cast<CopyViewFn>(image+0x11B51F0)(dst,src);
    queuedMode=edf::At<int>(dst,0x24)==0 && sceneReady.load(std::memory_order_acquire) ? src[0x18] : -1;
    return result;
}
void SceneViewEdge(void*,unsigned char* commander,bool begin) noexcept {
    if(!begin) {
        sceneViews.pop_back();
        return;
    }
    const int mode=queuedMode>=0 ? queuedMode : EffectiveSceneOcclusion(true);
    queuedMode=-1;
    sceneViews.push_back({commander,mode});
}
bool ReplacePrepass(unsigned pass) noexcept {
    return pass==1 && !sceneViews.empty() && sceneViews.back().replacePrepass;
}

bool __fastcall ReadOcclusionQueryFast(unsigned char* renderer,void* const* queryWrap,unsigned char* renderCtx,
                                       std::uint64_t* outPixels,std::uint8_t wait) noexcept {
    if(edf::At<std::int32_t>(queryWrap,8)!=0)
        return reinterpret_cast<StockOcclQueryFn>(image+kOcclQueryFn)(renderer,queryWrap,renderCtx,outPixels,wait);
    auto* const ctx=edf::At<ID3D11DeviceContext*>(renderCtx,8);
    auto* const query=static_cast<ID3D11Asynchronous*>(queryWrap[0]);
    auto* const lock=reinterpret_cast<volatile LONG*>(renderer+0x29F0);
    const auto pollOnce=[&](UINT flags) noexcept -> HRESULT {
        unsigned spins=1;
        while(_InterlockedCompareExchange(lock,-1,0)!=0) {
            if((spins&1023u)==0)Sleep(1);
            else _mm_pause();
            ++spins;
        }
        const HRESULT hr=ctx->GetData(query,outPixels,sizeof(std::uint64_t),flags);
        _InterlockedExchange(lock,0);
        return hr;
    };
    const auto isDeviceRemoved=[](HRESULT hr) noexcept {
        return (static_cast<std::uint32_t>(hr)+0x7785FFFBu)<=2u;
    };

    HRESULT hr=pollOnce(D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if(hr==S_OK)return true;
    if(isDeviceRemoved(hr)){*outPixels=0;return false;}
    if(!wait)return false;
    if(EffectiveSceneOcclusion()==1){*outPixels=100;return true;}

    const ULONGLONG waitBudgetMs=umbraLatentInstalled.load(std::memory_order_relaxed) ? 2ull : 1000ull;
    const ULONGLONG deadline=GetTickCount64()+waitBudgetMs;
    hr=pollOnce(0);   // flush at most once so same-frame queries are submitted to the GPU
    if(hr==S_OK)return true;
    if(isDeviceRemoved(hr)){*outPixels=0;return false;}
    unsigned waits=0;
    while(GetTickCount64()<deadline) {
        if((++waits&63u)==0)SwitchToThread();
        else _mm_pause();
        hr=pollOnce(D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(hr==S_OK)return true;
        if(isDeviceRemoved(hr)){*outPixels=0;return false;}
    }
    // Never return false on timeout when wait==1: EDF.dll+0x11E4249 skips setResult() and Umbra reads
    // sentinel -1 as occluded (<= 0). Report conservatively visible (> 0xA at EDF.dll+0x11E4255).
    *outPixels=100ull;
    return true;
}

bool InstallOcclusionQueryFastPath() noexcept {
    if(!NativeCodeMatches(kOcclQueryFn,kOcclQueryEnd,0x012A9C24B03883FFull))return false;
    if(!edf::Readable(image+kOcclQueryCall,5) || image[kOcclQueryCall]!=0xE8 ||
       static_cast<std::int64_t>(kOcclQueryCall)+5+edf::At<std::int32_t>(image,kOcclQueryCall+1)!=kOcclQueryFn)
        return false;
    bool changed=false;
    return edf::RedirectCall(image+kOcclQueryCall,image+kOcclQueryFn,
                             reinterpret_cast<void*>(&ReadOcclusionQueryFast),changed) && changed;
}

// 11. Umbra Camera::setProperties (0x12D611C -> IAT 0x1756888):
//     EDF.dll configures every camera with 0x0B (frustum | occlusion | contribution) without LATENT_QUERIES (0x04),
//     forcing same-frame CHC waits (18+ ms GPU pipeline drain on heavy scenes). GraphicsServices::allocateQueryObject
//     (0x11E45A0) dynamically allocates ID3D11Query objects on the heap, so enabling LATENT_QUERIES |
//     CONSERVATIVE_LATENT_QUERIES (0x84) whenever occlusion culling (0x02) is active lets Umbra read previous-frame
//     queries with zero GPU stall while conservative expansion suppresses fast-camera pop-in.
constexpr unsigned kUmbraSetPropsThunk=0x12D611C;
constexpr unsigned kMainSetPropsCall=0x11B6B14;
constexpr unsigned kUmbraSetPropsCalls[]={0x11B6800,kMainSetPropsCall,0x11B6FF9,0x11B71C4,0x11D4526};
using UmbraSetPropsFn=void(__fastcall*)(void*,unsigned);

void __fastcall SetUmbraCameraPropertiesFast(void* camera,unsigned props) noexcept {
    if(props&0x02u)props|=0x84u;
    reinterpret_cast<UmbraSetPropsFn>(image+kUmbraSetPropsThunk)(camera,props);
}

void __fastcall SetMainCameraPropertiesFast(void* camera,unsigned props) noexcept {
    if(EffectiveSceneOcclusion()>=2)props&=~0x86u;
    SetUmbraCameraPropertiesFast(camera,props);
}

bool SkipMainPrepass(unsigned char* commander,unsigned command) noexcept {
    if((command!=4 && command!=1) || sceneViews.empty())return false;
    auto& view=sceneViews.back();
    if(view.commander!=commander || view.mode<2 || edf::At<int>(commander,0xE4)!=0)return false;
    // Several command-4 batches still lead to just one opaque traversal. With
    // occlusion disabled Umbra may omit command 4 entirely; command 1 is the
    // last opportunity to arm the same work. Never append on a second traversal.
    view.replacePrepass=!view.opaqueStarted;
    if(command==1) {
        view.opaqueStarted=true;
        return false;
    }
    // The skipped draw normally empties this list before the next collection.
    edf::Put(commander,0x70,std::uint64_t{0});
    return true;
}

bool RedirectCamera(unsigned site,UmbraSetPropsFn hook,bool& changed) noexcept {
    return edf::RedirectCall(image+site,image+kUmbraSetPropsThunk,reinterpret_cast<void*>(hook),changed);
}

template<class Redirect> bool InstallUmbraLatentQueries(const Redirect& redirect) noexcept {
    constexpr unsigned char kThunkBytes[6]{0xFF,0x25,0x66,0x07,0x48,0x00};
    if(!edf::Readable(image+kUmbraSetPropsThunk,sizeof(kThunkBytes)) ||
       std::memcmp(image+kUmbraSetPropsThunk,kThunkBytes,sizeof(kThunkBytes))!=0)return false;
    for(const unsigned site:kUmbraSetPropsCalls) {
        if(!edf::Readable(image+site,5) || image[site]!=0xE8 ||
           static_cast<std::int64_t>(site)+5+edf::At<std::int32_t>(image,site+1)!=kUmbraSetPropsThunk)
            return false;
    }
    unsigned patched=0;
    for(const unsigned site:kUmbraSetPropsCalls) {
        bool changed=false;
        const auto hook=site==kMainSetPropsCall ? &SetMainCameraPropertiesFast : &SetUmbraCameraPropertiesFast;
        if(redirect(site,hook,changed) && changed)++patched;
    }
    if(patched!=sizeof(kUmbraSetPropsCalls)/sizeof(kUmbraSetPropsCalls[0]))return false;
    umbraLatentInstalled.store(true,std::memory_order_release);
    return true;
}

// 12. LeafRenderer::Billboard::Draw_Slot02 (0x16C890, vtable slot 0x178FBB0):
//     Called from 0x16CA90 during Umbra Cmd 4 (pass==0, ~25x/frame), deferred G-buffer (pass==1, 1x/frame),
//     and shadow pass (pass==3). On pass==0, 0x16C890 runs the compute shader 0x16AE40 on every non-empty group
//     and then skips drawing (0x16C9B6: test edi, edi; je 0x16ca3b). Every intermediate pass==0 dispatch is
//     overwritten before pass==1 ever reads the vertex UAV (83+ redundant dispatches/frame on heavy scenes).
//     Defer pass==0 and run 0x16AE40 once per non-empty group right before pass==1 draws.
constexpr unsigned kBillboardDrawSlot=0x178FBB0,kBillboardDrawFn=0x16C890,kBillboardDrawEnd=0x16CA75;
constexpr unsigned kBillboardCsCall=0x16C9B1,kBillboardCsFn=0x16AE40;
using BillboardDrawFn=void(__fastcall*)(unsigned char*,void*,unsigned,void*);
using BillboardCsFn=void(__fastcall*)(unsigned char*,void*,void*);

struct DeferredBillboards {
    unsigned char* items[16]{};
    unsigned count=0;
    bool Push(unsigned char* self) noexcept {
        for(unsigned i=0;i<count;++i)if(items[i]==self)return true;
        if(count>=16)return false;
        items[count++]=self;
        return true;
    }
    bool Take(unsigned char* self) noexcept {
        for(unsigned i=0;i<count;++i)if(items[i]==self) {
            items[i]=items[--count];
            return true;
        }
        return false;
    }
};
thread_local DeferredBillboards deferredBillboards;

void __fastcall BillboardDrawSlot02Fast(unsigned char* self,void* renderCtx,unsigned pass,void* camera) {
    if(pass==0u) {
        if(edf::At<std::uint64_t>(self,0x28)==0)return;
        if(deferredBillboards.Push(self))return;
    } else if(pass==1u) {
        // Without pass 0 there is no deferred entry to refresh the camera-facing vertices.
        const bool deferred=deferredBillboards.Take(self);
        if(deferred || ReplacePrepass(pass)) {
            auto* const begin=edf::At<unsigned char*>(self,0x18);
            const auto count=edf::At<std::uint64_t>(self,0x28);
            const auto cs=reinterpret_cast<BillboardCsFn>(image+kBillboardCsFn);
            for(std::uint64_t i=0;i<count;++i) {
                auto* const group=begin+i*0xA0u;
                if(edf::At<std::uint64_t>(group,0x38)!=0)cs(group,renderCtx,camera);
            }
        }
    } else {
        deferredBillboards.Take(self);
    }
    reinterpret_cast<BillboardDrawFn>(image+kBillboardDrawFn)(self,renderCtx,pass,camera);
}

bool InstallBillboardPass0Dedup() noexcept {
    if(!NativeCodeMatches(kBillboardDrawFn,kBillboardDrawEnd,0x2974FCA6ED30DD9Dull))return false;
    if(!edf::Readable(image+kBillboardCsCall,5) || image[kBillboardCsCall]!=0xE8 ||
       static_cast<std::int64_t>(kBillboardCsCall)+5+edf::At<std::int32_t>(image,kBillboardCsCall+1)!=kBillboardCsFn)
        return false;
    auto** const slot=reinterpret_cast<void**>(image+kBillboardDrawSlot);
    if(!edf::Readable(slot,sizeof(void*)) || *slot!=image+kBillboardDrawFn)return false;
    return edf::PatchVtableSlot(slot,image+kBillboardDrawFn,reinterpret_cast<void*>(&BillboardDrawSlot02Fast));
}

// Commander submits bit-28 nodes at 11E255C, drains batched nodes at 11E2572,
// then 11E2589 -> Map +38 -> 170FED draws the two leaf renderers. The normal
// group reset is later (11E3A6C -> Map +58 -> 1716A0), not between passes 0/1.
void __fastcall CollectTreeCard(unsigned char* tree,void* context,unsigned pass,void* view) {
    if(pass!=0 && !ReplacePrepass(pass))return;
    const auto collect=edf::At<BillboardDrawFn>(edf::At<void*>(tree,0),0x30);
    collect(tree,context,0,view);
}
using CollectLeavesFn=void(__fastcall*)(void*,unsigned,float,void*);
void __fastcall CollectTreeLeaves(void* tree,unsigned lod,float fraction,unsigned pass) {
    if(pass==0 || pass==3 || ReplacePrepass(pass))
        reinterpret_cast<CollectLeavesFn>(image+0x178010)(tree,lod,fraction,nullptr);
}
void __fastcall ComputeTreeLeaves(unsigned char* group,void* context,void* camera,unsigned pass) {
    if(pass==0 || pass==3 || ReplacePrepass(pass))
        reinterpret_cast<BillboardCsFn>(image+0x16B370)(group,context,camera);
}
void __fastcall CollectGrass(unsigned char* block,void* context,unsigned pass,void* view) {
    // The entire GrassBlock slot is pass-0-only. Keep its distance checks and
    // 16778F submission (also used by terrain destruction) in the native body.
    reinterpret_cast<BillboardDrawFn>(image+0x167620)(block,context,ReplacePrepass(pass) ? 0 : pass,view);
}

// Replace a complete condition + call at an existing Win64 call boundary.
// The prefix only moves arguments into volatile registers. The original
// function still owns its stack, unwind information, LOD tests and loop.
bool PatchTreeCall(unsigned site,unsigned end,void* hook,std::initializer_list<unsigned char> args) noexcept {
    const auto size=end-site;
    if(size>edf::kMostRedirectBytes || size<args.size()+5)return false;
    unsigned char stock[edf::kMostRedirectBytes],code[edf::kMostRedirectBytes];
    std::memcpy(stock,image+site,size);
    std::copy(args.begin(),args.end(),code);
    auto* const thunk=edf::AllocateNearThunk(image+site,hook);
    if(!thunk)return false;
    if(edf::BuildRedirect(image+site+args.size(),size-args.size(),thunk,edf::Branch::kCall,code+args.size()) &&
       edf::PatchCode(image+site,stock,code,size))return true;
    VirtualFree(thunk,0,MEM_RELEASE);
    return false;
}
const char* InstallTreePasses() noexcept {
    if(!NativeCodeMatches(0x17A020,0x17A155,0xE4C7AA60D0438940ull))return "tree collection";
    if(!NativeCodeMatches(0x17A170,0x17A605,0xE1046E6129582EC7ull))return "skinned tree collection";
    if(!NativeCodeMatches(0x16CB10,0x16CCF5,0x9B734236849E9A1Full) ||
       !edf::Readable(image+0x178FB88,sizeof(void*)) || edf::At<void*>(image,0x178FB88)!=image+0x16CB10)
        return "leaf draw";
    if(!NativeCodeMatches(0x167620,0x1677DF,0xF11FB475189CA1B6ull))return "grass collection";
    auto* const card=reinterpret_cast<void*>(&CollectTreeCard);
    if(!PatchTreeCall(0x17A0E1,0x17A0EC,card,{}))return "17A0E1";
    if(!PatchTreeCall(0x17A249,0x17A257,card,{0x49,0x8B,0xCE}))return "17A249"; // tree from r14
    // Keep edx (LOD) and xmm2 (fraction), supply the pass from edi in r9d.
    if(!PatchTreeCall(0x17A112,0x17A123,reinterpret_cast<void*>(&CollectTreeLeaves),
                      {0x44,0x8B,0xCF}))return "17A112";
    // Inside the original 0xA8 loop, after +38 and before +A0. The four
    // arguments are group (rbx-16), context (rsi), camera (r14), pass (ebp).
    if(!PatchTreeCall(0x16CC1B,0x16CC33,reinterpret_cast<void*>(&ComputeTreeLeaves),
                      {0x48,0x8D,0x4B,0xF0,0x48,0x8B,0xD6,0x4D,0x8B,0xC6,0x44,0x8B,0xCD}))return "16CC1B";
    auto** const grass=reinterpret_cast<void**>(image+0x178CED0);
    if(!edf::Readable(grass,sizeof(void*)) ||
       !edf::PatchVtableSlot(grass,image+0x167620,reinterpret_cast<void*>(&CollectGrass)))return "grass block slot";
    return nullptr;
}

bool InstallSceneCall(unsigned site,unsigned stock,void* hook) noexcept {
    bool changed=false;
    return edf::Readable(image+site,5) && image[site]==0xE8 &&
           edf::RedirectCall(image+site,image+stock,hook,changed) && changed;
}

const char* InstallSceneViews() noexcept {
    if(!scenedraw::ViewsInstalled())return "ProcessView/WorldCommand";
    if(const char* failure=InstallTreePasses())return failure;
    if(!NativeCodeMatches(0x11B41F0,0x11B43CC,0xDBD1115950D74CD6ull) ||
       !NativeCodeMatches(0x11B51F0,0x11B5409,0xCBC0BD0EC566A7B3ull))return "view command layout";
    if(!InstallSceneCall(0x1198656,0x11B6AA0,reinterpret_cast<void*>(&RecordMainView)))return "record view";
    if(!InstallSceneCall(0x11B6DDA,0x11B41F0,reinterpret_cast<void*>(&QueueMainView)))return "queue view";
    if(!InstallSceneCall(0x11B5ABD,0x11B51F0,reinterpret_cast<void*>(&ReadQueuedView)))return "read view";
    if(!scenedraw::AddViewEdge(&SceneViewEdge))return "view edges";
    scenedraw::SkipFn empty=nullptr;
    if(!scenedraw::onSkip.compare_exchange_strong(empty,&SkipMainPrepass))return "command callback";
    return nullptr;
}

// The latent-query optimization has its own lifetime. Even a redirect which
// wrote successfully but failed to restore protection must leave mode 0 active.
template<class Redirect> unsigned InstallSceneOcclusion(const Redirect& redirect) noexcept {
    const bool query=InstallOcclusionQueryFastPath();
    const bool cameras=InstallUmbraLatentQueries(redirect);
    const bool billboard=InstallBillboardPass0Dedup();
    const char* const failure=!query ? "query" : !cameras ? "camera properties" :
                              !billboard ? "billboard draw" : InstallSceneViews();
    if(failure)Log("SceneOcclusion disabled: %s",failure);
    else {
        sceneReady.store(true,std::memory_order_release);
        Log("SceneOcclusion ready");
    }
    return query+cameras+billboard+(failure==nullptr);
}

// ---- Shared stock hknpWorld reader + body property map inline reader (0xDAC200, 0xDAC070, 0xDAB360, 0xE3E770) ----
constexpr unsigned kStockReaderVtable=0x18BC9C0;
constexpr unsigned kPhysicsSystemGlobal=0x20B2958,kTeamRelationGlobal=0x20B2978;
constexpr unsigned kBulletAddBodySlot=0x179E128,kBulletAddBodyFn=0x232AA0,kBulletAddBodyEnd=0x232E72;
constexpr unsigned kBulletAddBodyBase=0x109DA0,kBulletBarrierCheck=0x22E800,kBulletDistThresh=0x17659F8;
constexpr unsigned kRtDynamicCastFn=0x12DA7AA;
constexpr unsigned kRttiSceneObj=0x2006450,kRttiGameObj=0x2006400,kRttiHumanBase=0x2016A98;
constexpr unsigned kClingContactFn=0x6DAC10,kClingContactEnd=0x6DAE4E;
constexpr unsigned kClingGetManifold=0xDD2480,kClingNormal=0x11BADB0,kClingPoint=0x11BADF0,kClingDiscard=0xD6A2F0;

using StockValidFn=int(__fastcall*)(const void*,std::uint32_t);
using StockHasPropFn=bool(__fastcall*)(const void*,std::uint32_t,std::uint16_t);
using StockGetPropFn=const void*(__fastcall*)(const void*,std::uint32_t,std::uint16_t,std::size_t);
using RtDynamicCastFn=void*(__cdecl*)(void*,std::int32_t,void*,void*,std::int32_t);

// Live lookup into hknpWorld's hkPointerMap (0xE3E770) with a thread-local slot-offset hint.
// Never caches the value pointer itself: hknpWorld can replace a property buffer pointer in-place
// inside `elem` when body properties grow while (reader, elem, numElems, hashMod) stay unchanged.
inline const unsigned char* LookupPropLive(const unsigned char* reader,std::uint16_t key,std::size_t& hintOff) noexcept {
    const auto* const elem=edf::At<const unsigned char*>(reader,0xB8);
    const int hashMod=edf::At<int>(reader,0xC4);
    if(hashMod<=0 || !elem)return nullptr;
    const std::uint32_t mod=static_cast<std::uint32_t>(hashMod);
    const std::size_t off=hintOff;
    if((off>>4)<=mod && edf::At<std::uint16_t>(elem,off)==key)
        return edf::At<const unsigned char*>(elem,off+8u);
    const std::uint32_t h=static_cast<std::uint32_t>(key)*0x9E3779B1u;
    std::uint32_t slot=_byteswap_ulong(h)&mod;
    for(;;) {
        const std::size_t curOff=static_cast<std::size_t>(slot)*16u;
        const std::uint16_t cur=edf::At<std::uint16_t>(elem,curOff);
        if(cur==0xFFFFu)return nullptr;
        if(cur==key){hintOff=curOff;return edf::At<const unsigned char*>(elem,curOff+8u);}
        slot=(slot+1u)&mod;
    }
}

struct ThreadPropHints {
    std::size_t off0=0,off2=0,off5=0,off9=0,off8000=0,off8001=0,offOther=0;
    const unsigned char* Get(const unsigned char* reader,std::uint16_t key) noexcept {
        switch(key) {
        case 0: return LookupPropLive(reader,key,off0);
        case 2: return LookupPropLive(reader,key,off2);
        case 5: return LookupPropLive(reader,key,off5);
        case 9: return LookupPropLive(reader,key,off9);
        case 0x8000: return LookupPropLive(reader,key,off8000);
        case 0x8001: return LookupPropLive(reader,key,off8001);
        default: return LookupPropLive(reader,key,offOther);
        }
    }
};
thread_local ThreadPropHints propHints;

inline bool PropHasBit(const unsigned char* prop,std::uint32_t bodyId) noexcept {
    if(!prop)return false;
    const std::uint32_t idx=bodyId&0xFFFFFFu;
    if(idx>=edf::At<std::uint32_t>(prop,0x18))return false;
    const auto* const bits=edf::At<const std::uint32_t*>(prop,8);
    return ((bits[idx>>5]>>(idx&31u))&1u)!=0u;
}
inline const void* PropDataAt(const unsigned char* prop,std::uint32_t bodyId,std::size_t elemSize) noexcept {
    if(!PropHasBit(prop,bodyId))return nullptr;
    const std::uint32_t idx=bodyId&0xFFFFFFu;
    return edf::At<const unsigned char*>(prop,0x20)+static_cast<std::size_t>(idx)*elemSize;
}
inline bool StockBodyValid(const unsigned char* reader,std::uint32_t bodyId) noexcept {
    const std::uint32_t idx=bodyId&0xFFFFFFu;
    if(idx==0xFFFFFFu || idx>=edf::At<std::uint32_t>(reader,0x20))return false;
    const auto* const bodies=edf::At<const unsigned char*>(reader,0x18);
    const auto* const b=bodies+static_cast<std::size_t>(idx)*0xB0;
    return (b[0x54]&3u)!=0u && edf::At<std::uint32_t>(b,0x50)==bodyId;
}
inline const unsigned char* StockBodyWrapper(const unsigned char* world,std::uint32_t bodyId) noexcept {
    const auto* const hknp=edf::At<const unsigned char*>(world,0x58);
    const auto* const reader=hknp+0x20;
    if(edf::At<const void*>(reader,0)==image+kStockReaderVtable) {
        if(!StockBodyValid(reader,bodyId))return nullptr;
        const auto* const slot=PropDataAt(propHints.Get(reader,0x8001),bodyId,8);
        return slot ? edf::At<const unsigned char*>(slot,0) : nullptr;
    }
    const auto* const vt=edf::At<void* const*>(reader,0);
    if(!reinterpret_cast<StockValidFn>(vt[0x68/8])(reader,bodyId))return nullptr;
    const auto* const slot=reinterpret_cast<StockGetPropFn>(vt[0xE8/8])(reader,bodyId,0x8001,8);
    return slot ? edf::At<const unsigned char*>(slot,0) : nullptr;
}
inline bool ReaderHasProp(const unsigned char* reader,std::uint32_t bodyId,std::uint16_t key) noexcept {
    if(edf::At<const void*>(reader,0)==image+kStockReaderVtable)
        return PropHasBit(propHints.Get(reader,key),bodyId);
    return reinterpret_cast<StockHasPropFn>(edf::At<void* const*>(reader,0)[0xE0/8])(reader,bodyId,key);
}
inline const void* ReaderGetProp8(const unsigned char* reader,std::uint32_t bodyId,std::uint16_t key) noexcept {
    if(edf::At<const void*>(reader,0)==image+kStockReaderVtable)
        return PropDataAt(propHints.Get(reader,key),bodyId,8);
    return reinterpret_cast<StockGetPropFn>(edf::At<void* const*>(reader,0)[0xE8/8])(reader,bodyId,key,8);
}

// Lock-free direct-mapped vtable -> dynamic_cast offset cache (1024 slots).
// State encoding: 0=empty, 1=writing, otherwise published vtable pointer (always >= 0x10000).
struct VtableCastCache {
    static constexpr unsigned kSlots=1024,kMask=kSlots-1;
    struct Entry {
        std::atomic<std::uintptr_t> vt{0};
        std::int32_t delta=0;
        std::uint8_t ok=0;
    };
    Entry entries[kSlots]{};

    static unsigned Slot(std::uintptr_t vt) noexcept {
        return static_cast<unsigned>(((vt>>3)*0x9E3779B97F4A7C15ull)>>54)&kMask;
    }
    unsigned char* Cast(void* obj,unsigned srcRtti,unsigned dstRtti) noexcept {
        if(!obj)return nullptr;
        const auto vt=edf::At<std::uintptr_t>(obj,0);
        if(vt>=0x10000u) {
            Entry& e=entries[Slot(vt)];
            const std::uintptr_t cur=e.vt.load(std::memory_order_acquire);
            if(cur==vt)return e.ok ? static_cast<unsigned char*>(obj)+e.delta : nullptr;
            void* const res=reinterpret_cast<RtDynamicCastFn>(image+kRtDynamicCastFn)(
                obj,0,image+srcRtti,image+dstRtti,0);
            if(cur==0) {
                std::uintptr_t expect=0;
                if(e.vt.compare_exchange_strong(expect,1u,std::memory_order_acq_rel)) {
                    if(res) {
                        const auto diff=reinterpret_cast<std::intptr_t>(res)-reinterpret_cast<std::intptr_t>(obj);
                        if(diff>=INT32_MIN && diff<=INT32_MAX) {
                            e.delta=static_cast<std::int32_t>(diff);
                            e.ok=1;
                            e.vt.store(vt,std::memory_order_release);
                        } else {
                            e.vt.store(0,std::memory_order_release);
                        }
                    } else {
                        e.delta=0;
                        e.ok=0;
                        e.vt.store(vt,std::memory_order_release);
                    }
                }
            }
            return static_cast<unsigned char*>(res);
        }
        return static_cast<unsigned char*>(reinterpret_cast<RtDynamicCastFn>(image+kRtDynamicCastFn)(
            obj,0,image+srcRtti,image+dstRtti,0));
    }
};
VtableCastCache castGameObj,castHumanBase;

bool StockReaderFingerprintsMatch() noexcept {
    return NativeCodeMatches(0xDAC200,0xDAC234,0x52B86E4E8BFBCCCEull) &&
           NativeCodeMatches(0xDAC070,0xDAC0DA,0xDC698D936C4A35F6ull) &&
           NativeCodeMatches(0xDAB360,0xDAB3F9,0xD1E1A4A52F786C96ull) &&
           NativeCodeMatches(0xE3E770,0xE3E7E1,0x44DF076A08030DF3ull) &&
           NativeCodeMatches(0x108200,0x108259,0x0C133FEE72185680ull) &&
           NativeCodeMatches(0x11AD2E0,0x11AD340,0xD69F3A18130C4667ull);
}

// 9. Bullet_Collector_AddBody fast path (0x232AA0): exact logic with cached RTTI casts, zero-atomic owner fast-reject,
//    and inlined stock hknpWorld property lookups.
void __fastcall BulletCollectorAddBodyFast(void* collector,std::uint32_t bodyId) {
    const auto* const core=edf::At<const unsigned char*>(collector,0x88);
    const auto* const sys=edf::At<const unsigned char*>(image,kPhysicsSystemGlobal);
    const auto* const bodyObj=StockBodyWrapper(sys+0x10,bodyId);
    if(!bodyObj) {
        reinterpret_cast<void(__fastcall*)(void*,std::uint32_t)>(image+kBulletAddBodyFn)(collector,bodyId);
        return;
    }
    const auto* const w2=edf::At<const unsigned char*>(bodyObj,0x100);
    const auto* const reader2=edf::At<const unsigned char*>(w2,0x58)+0x20;
    const std::uint32_t id2=edf::At<std::uint32_t>(bodyObj,0xF0);
    const auto* const objSlot=ReaderGetProp8(reader2,id2,0);
    void* const sceneObj=objSlot ? edf::At<void*>(objSlot,0) : nullptr;
    unsigned char* gameObj=nullptr;
    if(sceneObj) {
        gameObj=castGameObj.Cast(sceneObj,kRttiSceneObj,kRttiGameObj);
        if(!(core[0xAF4]&0x80u)) {
            if(edf::At<const void*>(core,0x9A8)==sceneObj) {
                auto* const ctrl=edf::At<unsigned char*>(core,0x9B0);
                if(ctrl) {
                    auto* const uses=reinterpret_cast<volatile LONG*>(ctrl+8);
                    LONG cur=*uses;
                    while(cur!=0) {
                        const LONG prev=_InterlockedCompareExchange(uses,cur+1,cur);
                        if(prev==cur) {
                            const bool same=edf::At<const void*>(core,0x9A8)==sceneObj;
                            if(_InterlockedDecrement(uses)==0) {
                                using Vfn=void(__fastcall*)(void*);
                                edf::At<Vfn>(edf::At<const void*>(ctrl,0),0)(ctrl);
                                if(_InterlockedDecrement(reinterpret_cast<volatile LONG*>(ctrl+0xC))==0)
                                    edf::At<Vfn>(edf::At<const void*>(ctrl,0),8)(ctrl);
                            }
                            if(same)return;
                            break;
                        }
                        cur=prev;
                    }
                }
            }
        }
        if((edf::At<std::uint32_t>(core,0xAF4)&0x1000u)!=0u && gameObj && gameObj[0x2E8]!=0u)return;
    }
    const bool hasProp2=ReaderHasProp(reader2,id2,2);
    bool skipTeam=false;
    if(!hasProp2) {
        const std::uint64_t val=reinterpret_cast<std::uintptr_t>(sceneObj);
        std::uint64_t h=0xCBF29CE484222325ull;
        for(unsigned shift=0;shift<64;shift+=8)h=(h^((val>>shift)&0xFFu))*0x100000001B3ull;
        const std::uint64_t bucket=h&edf::At<std::uint64_t>(core,0x7F0);
        const auto* const end=edf::At<const unsigned char*>(core,0x7C8);
        const auto* const vec=edf::At<const unsigned char* const*>(core,0x7D8);
        const auto* node=vec[bucket*2u+1u];
        if(node!=end) {
            const auto* const last=vec[bucket*2u];
            bool found=false;
            for(;;) {
                if(edf::At<const void*>(node,0x10)==sceneObj){found=true;break;}
                if(node==last)break;
                node=edf::At<const unsigned char*>(node,8);
            }
            if(found) {
                if(gameObj)return;
                skipTeam=true;
            }
        }
    }
    if(!skipTeam && gameObj && (core[0xA27]!=0u || core[0xA28]!=0u)) {
        const int targetTeam=edf::At<int>(gameObj,0x314);
        const int bulletTeam=edf::At<int>(core,0xA00);
        if(targetTeam!=-1 && bulletTeam!=-1) {
            const auto* const relMgr=edf::At<const unsigned char*>(image,kTeamRelationGlobal);
            const auto* const rows=edf::At<const unsigned char*>(relMgr,0x38);
            const auto* const row=edf::At<const int*>(rows,static_cast<std::size_t>(targetTeam)*0x38u+0x18u);
            if(row[bulletTeam]==1) {
                if(core[0xA29]!=0u)return;
                if((edf::At<std::uint32_t>(gameObj,0x380)&0x100000u)==0u)return;
            }
        }
    }
    if(core[0xA2A]!=0u && gameObj && castHumanBase.Cast(gameObj,kRttiGameObj,kRttiHumanBase)!=nullptr)return;
    if(edf::At<float>(core,0x788)>edf::At<float>(image,kBulletDistThresh) && ReaderHasProp(reader2,id2,5))return;
    if(edf::At<int>(core,0xB04)==3 && ReaderHasProp(reader2,id2,9))return;
    if(hasProp2) {
        const auto* const p2=ReaderGetProp8(reader2,id2,2);
        if(p2) {
            using BarrierFn=bool(__fastcall*)(const void*,int);
            if(!reinterpret_cast<BarrierFn>(image+kBulletBarrierCheck)(edf::At<const void*>(p2,0),edf::At<int>(core,0xA00)))
                return;
        }
    }
    reinterpret_cast<void(__fastcall*)(void*,std::uint32_t)>(image+kBulletAddBodyBase)(collector,bodyId);
}

std::atomic<bool> bulletFastReady{false};

bool InstallBulletCollectorFastPath() noexcept {
    if(!StockReaderFingerprintsMatch())return false;
    if(!NativeCodeMatches(kBulletAddBodyFn,kBulletAddBodyEnd,0x98F30590651A01B4ull))return false;
    auto** const slot=reinterpret_cast<void**>(image+kBulletAddBodySlot);
    if(!edf::Readable(slot,sizeof(void*)) || *slot!=image+kBulletAddBodyFn)return false;
    // jet_hooks.cpp (InstallBulletPass) is the sole owner of vtable slot 0x179E128 and chains
    // onto BulletCollectorFastPath() instead of stock 0x232AA0 when verified.
    bulletFastReady.store(true,std::memory_order_release);
    return true;
}

// 10. CharacterControl_Cling contact callback (0x6DAC10): deduplicates the double 0x11AD2E0 lookup and inlines
//     stock hknpWorld property reads inside Havok's serial PostCollide critical path.
void __fastcall ClingContactFast(unsigned char* ctrl,unsigned char* info,unsigned char* event) noexcept {
    auto* const p20=edf::At<unsigned char*>(event,0x20);
    if(p20) {
        const std::uint16_t old=edf::At<std::uint16_t>(p20,0x3E);
        const std::uint16_t hi=static_cast<std::uint8_t>((((old>>4)&0xFEu)|6u)<<4);
        const std::uint16_t updated=static_cast<std::uint16_t>((old&0xFF1Fu)|hi);
        edf::Put(p20,0x3E,updated);
    }
    const auto* const sys=edf::At<const unsigned char*>(image,kPhysicsSystemGlobal);
    const std::uint32_t otherId=edf::At<std::uint32_t>(event,edf::At<int>(info,0x20)==0 ? 8u : 0xCu);
    const auto* const bodyObj=StockBodyWrapper(sys+0x10,otherId);
    if(!bodyObj || bodyObj[0x28]!=0u)return;
    const std::uint8_t evType=event[0x10];
    if(evType==0u || (evType>2u && evType!=4u))return;

    alignas(16) unsigned char manifoldBuf[0x80];
    using ManifoldFn=void*(__fastcall*)(unsigned char*,void*,void*);
    void* const manifold=reinterpret_cast<ManifoldFn>(image+kClingGetManifold)(event,edf::At<void*>(info,0),manifoldBuf);

    const auto* const w2=edf::At<const unsigned char*>(bodyObj,0x100);
    const auto* const reader2=edf::At<const unsigned char*>(w2,0x58)+0x20;
    bool skip=ReaderHasProp(reader2,edf::At<std::uint32_t>(bodyObj,0xF0),0x8000);

    alignas(16) float normal[4];
    using NormalFn=void(__fastcall*)(float*,unsigned char*,void*);
    reinterpret_cast<NormalFn>(image+kClingNormal)(normal,info,manifold);

    auto* const filter=ctrl+0xC0;
    const auto* const fvt=edf::At<void* const*>(filter,0);
    using FilterOnFn=bool(__fastcall*)(void*);
    using FilterCheckFn=bool(__fastcall*)(void*,const void*,const float*);
    if(reinterpret_cast<FilterOnFn>(fvt[0x28/8])(filter) &&
       !reinterpret_cast<FilterCheckFn>(fvt[0x08/8])(filter,bodyObj,normal))
        skip=true;

    auto* const cb=edf::At<unsigned char*>(ctrl,0x100);
    if(cb) {
        alignas(16) float pt[4];
        using PointFn=void(__fastcall*)(float*,void*);
        reinterpret_cast<PointFn>(image+kClingPoint)(pt,manifold);
        struct alignas(16) CbArg {
            std::uint32_t bodyId;
            std::uint32_t pad;
            unsigned char* event;
            void* manifold;
            std::uint64_t pad2;
            float point[4];
        };
        static_assert(offsetof(CbArg,event)==8 && offsetof(CbArg,manifold)==0x10 && offsetof(CbArg,point)==0x20);
        CbArg arg{};
        arg.bodyId=edf::At<std::uint32_t>(event,edf::At<int>(info,0x20)==0 ? 8u : 0xCu);
        arg.event=event;
        arg.manifold=manifold;
        std::memcpy(arg.point,pt,sizeof(pt));
        using CbFn=int(__fastcall*)(void*,const CbArg*);
        const int res=reinterpret_cast<CbFn>(edf::At<void* const*>(cb,0)[0x20/8])(cb,&arg);
        if(res==1)return;
        if(res==2) {
            auto* const m20=edf::At<unsigned char*>(event,0x20);
            if(m20) {
                const auto addr=static_cast<std::uintptr_t>(edf::At<std::uint16_t>(m20,0x28))+
                                edf::At<std::uintptr_t>(m20,0x20);
                if(addr)reinterpret_cast<void(__fastcall*)(std::uintptr_t)>(image+kClingDiscard)(addr);
            }
            return;
        }
    }
    if(!skip) {
        const __m128 cur=_mm_loadu_ps(reinterpret_cast<const float*>(ctrl+0x90));
        const __m128 sum=_mm_add_ps(cur,_mm_load_ps(normal));
        const __m128 keepW=_mm_load_ss(reinterpret_cast<const float*>(ctrl+0x9C));
        __m128 out=_mm_shuffle_ps(sum,sum,0x93);
        out=_mm_move_ss(out,keepW);
        out=_mm_shuffle_ps(out,out,0x39);
        _mm_storeu_ps(reinterpret_cast<float*>(ctrl+0x90),out);
        ctrl[0x73]=1;
    }
}

bool InstallClingContactFastPath() noexcept {
    if(!StockReaderFingerprintsMatch())return false;
    if(!NativeCodeMatches(kClingContactFn,kClingContactEnd,0x74E3E20511FAC3BAull))return false;
    constexpr unsigned char kPrologue[5]{0x40,0x53,0x55,0x56,0x57};
    auto* const site=image+kClingContactFn;
    if(!edf::Readable(site,sizeof(kPrologue)) || std::memcmp(site,kPrologue,sizeof(kPrologue))!=0)return false;
    auto* const thunk=edf::AllocateNearThunk(site,reinterpret_cast<void*>(&ClingContactFast));
    if(!thunk)return false;
    const auto delta=reinterpret_cast<std::intptr_t>(thunk)-reinterpret_cast<std::intptr_t>(site+5);
    if(delta<INT32_MIN || delta>INT32_MAX){VirtualFree(thunk,0,MEM_RELEASE);return false;}
    unsigned char jmp[5]{0xE9,0,0,0,0};
    const auto rel=static_cast<std::int32_t>(delta);
    std::memcpy(jmp+1,&rel,4);
    if(!edf::PatchCode(site,kPrologue,jmp,sizeof(jmp))){VirtualFree(thunk,0,MEM_RELEASE);return false;}
    return true;
}
}

bool UmbraLatentQueriesActive() noexcept {
    return umbraLatentInstalled.load(std::memory_order_acquire);
}

BulletAddBodyFn BulletCollectorFastPath() noexcept {
    return bulletFastReady.load(std::memory_order_acquire) ? &BulletCollectorAddBodyFast : nullptr;
}

unsigned InstallNativeBodyMath() noexcept {
    if(!image)return 0;
    unsigned installed=0;
    installed+=InstallMotionIdLimit();
    installed+=InstallMotionSharedIndex();
    installed+=InstallBodyCapacityGrowth();
    installed+=InstallStaticBodyQuaternionSkip();
    installed+=InstallEmptyBodySignalGate();
    installed+=InstallEarlyProxyBodyPrefetch();
    installed+=InstallLockConeFastPath();
    installed+=InstallSceneOcclusion(RedirectCamera);
    installed+=InstallBulletCollectorFastPath();
    installed+=InstallClingContactFastPath();
    return installed;
}
}
