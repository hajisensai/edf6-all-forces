// Extra map resource packs (map_packs.h; docs/re/streamworld-objects-re.md §5.6).
//
// Open (worker thread, its Havok memory router up the way WorkThread_MapPreLoad 0x11D820 sets it):
//   MapResource made the way the map load makes its own (0x117F90 0x1181C1..0x1182B1, make_shared: a 0x6B8 block from
//   0x12D85B0, control vtable 0x176A178, the object at +0x10: 0x113E60 cache, 0x114340 collision table, 0x1140A0 hasher,
//   0x190010 cache -> MapResource), then the map load's own open 0x190770(MapResource, L"app:/Map/<name>.mac",
//   L"app:/Map/<name>.rab", true): the RAB into +0x18 (0x192870: its MODEL / TEXTURE members built, the textures bound
//   inside the same archive), the MAC's map.mapo (+0x58 / +0x5C: the collision groups), the MAD's collision.hkt into the
//   collision table +0x238 (0x18C5E0); the navmesh files it then asks for are not in a pack (each load returns false,
//   0xDA7C0 / 0x11A57D0). Then 0x18F170 (the map load's "map::async::CreateStaticResource"): each model of the RAB
//   asked of the pack's cache once, so the builds that follow find them made.
// Find (any thread): the 40 calls of 0x18DD30 come here. The cache asked first; on a miss (out null) each open pack's
// cache (+0x60) with the same call. A first hit loads the model, so the packs' own lookups run outside
// the list's lock, counted per pack (map_packs_logic.h LiveList); the close runs outside it too, once none is inside.
// Close (game thread, its own router): the MapResource's shared_ptr let go -> 0x123F30 -> dtor 0x116460 (0x101100 lets
// the RAB's archive go, the collision table and the cached models freed) -> 0x123D40 frees the block. Only once no user
// holds the pack and nothing outside it holds any of its resources (Referencers: the cache entries' shared_ptr counts
// back to what the open left), polled by Tick: out of Find, counted again, then let go. Until then it is still found.
// Terrain (0x1169B0, any thread): its <stem>.fmb lookup 0x18F720 at 0x117084 comes to TerrainLookup: the map's own answer
// (the externals table, then its MAC members by 0x1198D0, which the stock path asks next), else an open pack's MAC
// member, handed back as an entry whose +8 is the member's data (what 0x11708E reads of a 0x18F720 hit).
#include "map_packs.h"
#include "streamworld_atlas.h"
#include "gpufx/gpufx_world_mesh.h"
#include "streamworld_packs.h"   // before Windows.h: std::min in its headers
#include "edf41classes.h"        // AtGameShutdown
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include <new>
#include <Windows.h>
#include <psapi.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include "thread_watch.h"
#include "worker_end.h"
#include "map_packs_logic.h"   // after streamworld_packs.h: Windows.h defines far / near

namespace crew::mappacks {
namespace {
// The lookup and its callers (every reference to 0x18DD30 in EDF.dll is one of these calls).
constexpr unsigned kLookup=0x18DD30;
constexpr unsigned kLookupSites[]={0x119E89,0x13189A,0x13195A,0x131A2C,0x131D7E,0x13E47C,0x13E61D,0x13EE7C,0x13EF2F,0x13EFFE,
                                   0x1454D9,0x1455AA,0x14593F,0x149549,0x14A55F,0x14A59B,0x14A756,0x14EF1C,0x14EFDF,0x14F4B5,
                                   0x14F630,0x152A6F,0x152A9F,0x152E91,0x155934,0x1559F4,0x155E3B,0x155FF8,0x1562C5,0x156375,
                                   0x157E7C,0x15818B,0x158DA8,0x158E94,0x15B857,0x161428,0x16149F,0x16153F,0x1615D8,0x161650};
const unsigned char kLookupSig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C};

// The MapResource (0x117F90's make_shared) and its open.
constexpr unsigned kNew=0x12D85B0,kCacheCtor=0x113E60,kCollisionCtor=0x114340,kHasherCtor=0x1140A0,kCacheOwner=0x190010;
constexpr unsigned kOpen=0x190770,kWarm=0x18F170,kCtrlVtbl=0x176A178,kCtrlDestroy=0x123F30,kCtrlDelete=0x123D40;
const unsigned char kNewSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xEB,0x0F,0x48,0x8B,0xCB,0xE8,0x47};
const unsigned char kCacheCtorSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x4C,0x24,0x08,0x55,0x56,0x57,0x41,0x56,0x41};
const unsigned char kCollisionCtorSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C,0x24,0x20,0x48,0x89,0x4C,0x24,0x08,0x56};
const unsigned char kHasherCtorSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x8B,0xD9,0x45,0x33,0xD2,0x4C,0x8B,0xD9,0x66,0x90};
const unsigned char kCacheOwnerSig[]={0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x60,0x48,0x8B,0x05,0x37,0xF0,0xE5};
const unsigned char kOpenSig[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
const unsigned char kWarmSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57};
const unsigned char kCtrlDestroySig[]={0x48,0x83,0xC1,0x10,0xE9,0x27,0x25,0xFF,0xFF};   // add rcx,0x10; jmp 0x116460
constexpr std::size_t kBlockSize=0x6B8,kObject=0x10;
// MapResource fields (from the object, +0x10 of the block)
constexpr std::size_t kMacData=0x10,kRabOk=0x28,kCache=0x60,kCollision=0x238,kHasher=0x288;
constexpr std::size_t kZeroQwords[]={0x1E0,0x1E8,0x1F0,0x200,0x208,0x210,0x220,0x228,0x230,0x690,0x698,0x6A0};
// The RAB archive holder at MapResource +0x18 {node, owner}: the node's reference count at +0x80 (0x101100 lets one go,
// the node freed at 0; every model the cache builds takes one more, 0x11031E0 from the model ctor 0x185020).
constexpr std::size_t kArchive=0x18,kArchiveRefs=0x80;
// The cache (MapResource +0x60): its CRITICAL_SECTION at +0, the two loaded tables (std::unordered_map, list head at
// +0x70 / +0xB0; a node +0 next, its shared_ptr value at +0x40 / +0x48; 0x18DD30 reads them so).
constexpr std::size_t kLoadedHeads[]={0x70,0xB0};
constexpr std::size_t kNodeValue=0x40,kNodeCtrl=0x48;
// The lookups' type names (0x18DD30's fourth argument as the Preload ctor passes it).
constexpr unsigned kModelType=0x176AB40,kHktType=0x176AB48;
const unsigned char kModelTypeBytes[]={'m',0,'b',0,0,0};
const unsigned char kHktTypeBytes[]={'h',0,'k',0,'t',0,0,0};

// The terrain lookup of 0x1169B0: 0x18F720(MapResource, const std::wstring*) at 0x117084 (the externals table: a hit's
// +8 is the data), then 0x1198D0(MAC, name) on a miss (MAC member entries 0x18 bytes, +4 the data's offset from the MAC).
constexpr unsigned kTerrainFind=0x18F720,kMacFind=0x1198D0,kTerrainSite=0x117084;
const unsigned char kTerrainFindSig[]={0x40,0x53,0x48,0x83,0xEC,0x60,0x48,0x8B,0x05,0x2B,0xF9,0xE5,0x01,0x48,0x33,0xC4};
const unsigned char kMacFindSig[]={0x40,0x57,0x4C,0x63,0x41,0x14,0x48,0x8D,0x41,0x14,0x48,0x8B,0xFA,0x45,0x85,0xC0};
// the bytes after the call: a hit's +8 taken (0x11708E), else [r15+0x10] (the MAC) asked by 0x1198D0 at 0x1170B2
const unsigned char kTerrainAfter[]={0x48,0x85,0xC0,0x74,0x06,0x48,0x8B,0x40,0x08,0xEB,0x3C};
constexpr std::size_t kMemberData=4;

// The thread's Havok memory router (WorkThread_MapPreLoad 0x11D820): 0x979C10 ctor, [0x20B73C8] slot 3 threadInit(router,
// 3), 0x97E510 install; after, 0x97E3E0, slot 4 threadQuit(router, 3), 0x979C40 dtor.
constexpr unsigned kRouterCtor=0x979C10,kMemorySystem=0x983CB0,kRouterInstall=0x97E510,kRouterClear=0x97E3E0,kRouterDtor=0x979C40;
const unsigned char kRouterCtorSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8,0x52,0x84,0x01,0x00,0x33,0xC0};
const unsigned char kMemorySystemSig[]={0x48,0x8B,0x05,0x11,0x37,0x73,0x01,0xC3};
const unsigned char kRouterInstallSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48};
const unsigned char kRouterClearSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7C,0x24,0x18,0x41};
const unsigned char kRouterDtorSig[]={0xE9,0xEB,0x11,0x00,0x00};
constexpr std::size_t kMemorySystemSlotInit=3,kMemorySystemSlotQuit=4;
constexpr int kRouterFlags=3;

using LookupFn=Ref*(__fastcall*)(void*,Ref*,const wchar_t*,const wchar_t*,bool);
using NewFn=void*(__fastcall*)(std::size_t);
using CtorFn=void(__fastcall*)(void*);
using CacheOwnerFn=void(__fastcall*)(void*,void*);
using OpenFn=bool(__fastcall*)(void*,const wchar_t*,const wchar_t*,bool);
using RouterFn=void(__fastcall*)(void*);
using RouterClearFn=void(__fastcall*)();
using MemorySystemFn=void*(__fastcall*)();
using MemorySlotFn=void(__fastcall*)(void*,void*,int);
using TerrainFindFn=const void*(__fastcall*)(unsigned char*,const void*);
using MacFindFn=const int*(__fastcall*)(const unsigned char*,const wchar_t*);

constexpr int kSlots=32;       // a real place's middle: 4 blocks' buildings, their far groups, the trees and the woods' far packs
constexpr std::size_t kNameMost=40;
constexpr ULONGLONG kCountEveryMs=250,kNoteEveryMs=10000;
struct Pack {
    char name[kNameMost+1]{};
    State state=State::kNone;
    int users=0;
    unsigned char* block=nullptr;   // the make_shared block (control at +0, MapResource at +0x10)
    HANDLE worker=nullptr;
    bool opened=false,router=false; // the worker's
    bool published=false;
    bool kept=false;                // the loaded place's own: open until its scene ends, whoever let go (map_packs.h)
    ULONGLONG closingSince=0,lastCount=0,lastNote=0;
    wchar_t mac[64]{},rab[64]{};
    Cost cost;
    std::shared_ptr<const gpufx::worldgeo::StreamNames> wanted;
    std::shared_ptr<const gpufx::worldgeo::Shapes> models;
};
Pack packs[kSlots];

// The packs Find / TerrainLookup fall back on (an open pack's cache, MapResource +0x60, and its MapResource).
LiveList<kSlots> live;
bool hooked=false;

// The packs' indexes (<name>.IDX beside each, read once at install): per kind, a name -> the pack answering it.
struct Known {
    char name[kNameMost+1]{};
    std::shared_ptr<gpufx::worldgeo::StreamNames> wanted;
};
std::vector<Known> known;
std::size_t always=0;           // the first of them: every map's (the rest are the loaded place's, PlacePacks)
// Keyed by the name ASCII-folded to lower case: the cache lookup 0x18DD30 matches regardless of case (a stock record asks
// for ktg_yy_tvtower.mdb, the stock RAB's member is ktg_yy_TVTower.mdb), so the index must too.
using NameIndex=std::array<std::unordered_map<std::wstring,int>,4>;
// The installer builds the common prefix once, before any place can
// be requested. A survey worker reads that immutable prefix and builds
// a separate suffix without touching any active map pack.
NameIndex byName,placeNames;
std::vector<Known> commonPacks;
void FoldCase(std::wstring& s) noexcept {
    for(wchar_t& c:s)if(c>=L'A' && c<=L'Z')c=static_cast<wchar_t>(c-L'A'+L'a');
}

// Leases (Ensure): the pack ids one caller's names asked for.
constexpr int kLeases=64;
struct Lease { bool used=false; int n=0; int ids[kSlots]{}; };
Lease leases[kLeases];

struct Memory { double ws=0.0,priv=0.0,heap=-1.0; };
bool measureHeap=false;     // MeasureHeap
Memory MemoryNow() noexcept {
    PROCESS_MEMORY_COUNTERS_EX m{};
    Memory r;
    if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m)) {
        r.ws=static_cast<double>(m.WorkingSetSize)/(1024.0*1024.0);
        r.priv=static_cast<double>(m.PrivateUsage)/(1024.0*1024.0);
    }
    // The game's allocator (0x12D85B0 -> the CRT's malloc) is the process heap: what is allocated in it now, apart from
    // what the heap keeps committed (a freed block is not given back at once: private alone does not tell the two apart).
    // HeapSummary walks every block under the heap's lock: 80 ms over 2.6 GB on an idle machine, 400 ms in the live run,
    // every thread's malloc waiting. Only for the probe that measures leaks (MeasureHeap), never in play.
    if(!measureHeap)return r;
    HEAP_SUMMARY hs{};
    hs.cb=sizeof hs;
    if(HeapSummary(GetProcessHeap(),0,&hs))r.heap=static_cast<double>(hs.cbAllocated)/(1024.0*1024.0);
    return r;
}

bool askedInScene=false;    // a pack asked for since the last scene's end: its end is said even with none left to close
// What the loaded place's packs hold in memory: the process before the first was asked for and once the last is open (the map loads at
// the same time: an upper bound), and before and after they close at the scene's end (nothing else runs then: the packs' own).
int placeOpening=0;         // asked for, not all open yet: how many so far
Memory placeBefore;
void SayPlace(const char* what,int n,const Memory& from,const Memory& to) noexcept {
    Log("MAPPACK place packs %s n=%d ws_mb=%.1f->%.1f ws_diff=%.1f priv_mb=%.1f->%.1f priv_diff=%.1f",what,n,from.ws,to.ws,to.ws-from.ws,
        from.priv,to.priv,to.priv-from.priv);
}

void DropStrong(unsigned char* c) noexcept {
    if(!c)return;
    if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(c+8))==0) {
        reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(c,0)[0])(c);
        if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(c+0xC))==0)reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(c,0)[1])(c);
    }
}

// The references held on a pack's resources from outside it: over its cache's two loaded tables, per distinct control
// block, its use count less the table entries holding it (OutsideRefs). -1 when the cache is busy (asked again next time).
int Referencers(unsigned char* cache) noexcept {
    static std::vector<unsigned char*> entries;   // the game thread's; its room kept
    auto* const cs=reinterpret_cast<CRITICAL_SECTION*>(cache);
    if(!TryEnterCriticalSection(cs))return -1;
    int refs=-1;
    try {
        entries.clear();
        for(const std::size_t head:kLoadedHeads) {
            unsigned char* const h=At<unsigned char*>(cache,head);
            if(!h)continue;
            for(unsigned char* node=At<unsigned char*>(h,0);node && node!=h;node=At<unsigned char*>(node,0)) {
                unsigned char* const c=At<unsigned char*>(node,kNodeCtrl);
                if(c && At<void*>(node,kNodeValue))entries.push_back(c);
            }
        }
        refs=OutsideRefs(entries,[](unsigned char* c){return *reinterpret_cast<volatile LONG*>(c+8);});
    } catch(...) {
        Log("MAPPACK count: out of memory");
    }
    LeaveCriticalSection(cs);
    return refs;
}
int ArchiveRefs(const unsigned char* res) noexcept {
    const unsigned char* const node=At<const unsigned char*>(res,kArchive);
    return node ? *reinterpret_cast<const volatile int*>(node+kArchiveRefs) : -1;
}
double UsSince(LARGE_INTEGER from) noexcept {
    LARGE_INTEGER now,freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return static_cast<double>(now.QuadPart-from.QuadPart)*1e6/static_cast<double>(freq.QuadPart);
}

bool PrintsOk() noexcept {
    static int state=0;
    if(state)return state==1;
    const bool ok=Matches(kLookup,kLookupSig,sizeof kLookupSig) && Matches(kNew,kNewSig,sizeof kNewSig) &&
                  Matches(kCacheCtor,kCacheCtorSig,sizeof kCacheCtorSig) && Matches(kCollisionCtor,kCollisionCtorSig,sizeof kCollisionCtorSig) &&
                  Matches(kHasherCtor,kHasherCtorSig,sizeof kHasherCtorSig) && Matches(kCacheOwner,kCacheOwnerSig,sizeof kCacheOwnerSig) &&
                  Matches(kOpen,kOpenSig,sizeof kOpenSig) && Matches(kWarm,kWarmSig,sizeof kWarmSig) &&
                  Matches(kCtrlDestroy,kCtrlDestroySig,sizeof kCtrlDestroySig) &&
                  At<const void*>(image,kCtrlVtbl)==image+kCtrlDestroy && At<const void*>(image,kCtrlVtbl+8)==image+kCtrlDelete &&
                  Matches(kModelType,kModelTypeBytes,sizeof kModelTypeBytes) && Matches(kHktType,kHktTypeBytes,sizeof kHktTypeBytes) &&
                  Matches(kTerrainFind,kTerrainFindSig,sizeof kTerrainFindSig) && Matches(kMacFind,kMacFindSig,sizeof kMacFindSig) &&
                  Matches(kTerrainSite+5,kTerrainAfter,sizeof kTerrainAfter) && RouterPrintsOk();
    state=ok ? 1 : 2;
    return ok;
}

bool NameOk(const char* name) noexcept {
    if(!name || !*name)return false;
    std::size_t n=0;
    for(;name[n];++n) {
        const char c=name[n];
        if(n>=kNameMost || !((c>='A' && c<='Z') || (c>='a' && c<='z') || (c>='0' && c<='9') || c=='_'))return false;
    }
    return true;
}

// <game>\Mods\MAP (no trailing slash), or false.
bool PackFolder(wchar_t (&out)[MAX_PATH]) noexcept {
    wchar_t path[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
    wchar_t* slash=n && n<std::size(path) ? wcsrchr(path,L'\\') : nullptr;
    if(!slash)return false;
    *slash=0;
    return _snwprintf_s(out,_TRUNCATE,L"%ls\\Mods\\MAP",path)>=0;
}

// <game>\Mods\MAP\<name>.<ext> is there.
bool FileThere(const char* name,const wchar_t* ext) noexcept {
    wchar_t folder[MAX_PATH],full[MAX_PATH];
    if(!PackFolder(folder) || _snwprintf_s(full,_TRUNCATE,L"%ls\\%hs.%ls",folder,name,ext)<0)return false;
    const DWORD a=GetFileAttributesW(full);
    return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY);
}

// A MapResource made as the map load makes its own (0x117F90 0x1181C1..0x1182B1). The block, or null.
unsigned char* MakeResource() noexcept {
    auto* const block=static_cast<unsigned char*>(reinterpret_cast<NewFn>(image+kNew)(kBlockSize));
    if(!block)return nullptr;
    std::memset(block,0,kBlockSize);
    *reinterpret_cast<std::uint32_t*>(block+8)=1;      // uses
    *reinterpret_cast<std::uint32_t*>(block+0xC)=1;    // weaks
    *reinterpret_cast<const void**>(block)=image+kCtrlVtbl;
    unsigned char* const res=block+kObject;
    reinterpret_cast<CtorFn>(image+kCacheCtor)(res+kCache);
    for(const std::size_t q:kZeroQwords)*reinterpret_cast<std::uint64_t*>(res+q)=0;
    reinterpret_cast<CtorFn>(image+kCollisionCtor)(res+kCollision);
    reinterpret_cast<CtorFn>(image+kHasherCtor)(res+kHasher);
    reinterpret_cast<CacheOwnerFn>(image+kCacheOwner)(res+kCache,res);
    return block;
}

// The shared_ptr's last reference let go: 0x123F30 (the dtor 0x116460), then 0x123D40 (the block freed). True when the
// dtor ran (the use count reached 0 here).
bool DropResource(unsigned char* block) noexcept {
    if(!block)return false;
    if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(block+8))!=0)return false;
    reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(block,0)[0])(block);
    if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(block+0xC))==0)
        reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(block,0)[1])(block);
    return true;
}

// The open, on its own thread. No fault handler (as streamworld_objects.cpp's builds): a fault inside the game's open may
// hold one of its locks, and the dump says more than a game left half-locked.
DWORD WINAPI OpenThread(void* arg) {
    Pack* const p=static_cast<Pack*>(arg);
    alignas(16) unsigned char router[kRouterSize]{};
    p->router=RouterUp(router);
    if(p->router) {
        LARGE_INTEGER t0;
        QueryPerformanceCounter(&t0);
        unsigned char* const res=p->block+kObject;
        gpufx::worldgeo::StreamCapture geometry(p->wanted.get());
        reinterpret_cast<OpenFn>(image+kOpen)(res,p->mac,p->rab,true);
        p->cost.openUs=UsSince(t0);
        p->opened=At<const void*>(res,kMacData)!=nullptr && At<std::uint8_t>(res,kRabOk)!=0;
        if(p->opened) {
            QueryPerformanceCounter(&t0);
            reinterpret_cast<CtorFn>(image+kWarm)(res);
            p->cost.warmUs=UsSince(t0);
            p->models=geometry.Finish();
            if(p->models) {
                const auto& physical=p->models->physical;
                Log("MAPPACK geometry name=%s expected=%zu physical=%zu surfaces=%zu skirts=%zu bytes=%zu ignored=%u rejected=%u "
                    "bad_name=%u null_holder=%u bad_header=%u build_failed=%u no_draft=%u unbound=%u dropped=%u ambiguous=%u",
                    p->name,p->wanted->expected.size(),physical.size(),p->models->names.size(),
                    p->models->skirts.size(),geometry.Retained(),geometry.ignored,geometry.rejected,geometry.badName,
                    geometry.nullHolder,geometry.badHeader,geometry.failedBuild,geometry.noDraft,geometry.unbound,
                    geometry.dropped,geometry.ambiguous);
                if(physical.size()!=p->wanted->expected.size() || geometry.ambiguous) {
                    unsigned shown=0;
                    for(const auto& key:p->wanted->expected) {
                        const auto found=physical.find(key);
                        if(found!=physical.end() && !found->second.empty())continue;
                        Log("MAPPACK missing geometry name=%s key=%ls reason=%s",p->name,key.c_str(),geometry.MissingWhy(key));
                        if(++shown>=8)break;
                    }
                }
            }
        }
        RouterDown(router);
    }
    return 0;
}

void Publish(Pack& p) noexcept {
    live.Add(static_cast<int>(&p-packs),p.block+kObject+kCache,p.block+kObject);
    p.published=true;
}
// Out of Find: no lookup starts in it any more (one inside may still be loading from it: live.Idle).
void Withdraw(Pack& p) noexcept {
    live.Remove(static_cast<int>(&p-packs));
    p.published=false;
}

// The MapResource let go (game thread, the pack out of Find): its dtor and the memory around it logged.
void Close(Pack& p,int refs) noexcept {
    unsigned char* const res=p.block+kObject;
    p.cost.archiveRefs=ArchiveRefs(res);
    p.cost.refsAtClose=refs;
    p.cost.drainMs=p.closingSince ? static_cast<double>(GetTickCount64()-p.closingSince) : 0.0;
    const Memory before=MemoryNow();
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    p.cost.dtor=DropResource(p.block);
    p.cost.closeUs=UsSince(t0);
    const Memory after=MemoryNow();
    Log("MAPPACK close name=%s dtor=%d us=%.0f drain_ms=%.0f referencers=%d base=%d archive_refs=%d ws_mb=%.1f->%.1f priv_mb=%.1f->%.1f heap_mb=%.1f->%.1f",
        p.name,p.cost.dtor ? 1 : 0,p.cost.closeUs,p.cost.drainMs,refs,p.cost.baseRefs,p.cost.archiveRefs,before.ws,after.ws,before.priv,after.priv,
        before.heap,after.heap);
    p.cost.wsBefore=before.ws;p.cost.privBefore=before.priv;p.cost.wsAfter=after.ws;p.cost.privAfter=after.priv;
    p.cost.heapBefore=before.heap;p.cost.heapAfter=after.heap;
    p.block=nullptr;
    p.wanted.reset();p.models.reset();
    p.state=State::kNone;
    p.users=0;
    p.closingSince=0;
}

// A pack no user holds (game thread): closed when nothing outside it holds any of its resources. Counted while it is
// still found; at the base count it goes out of Find and is counted again (a lookup that took a reference in between
// puts it back, as does one still loading from it), so no lookup can find it once it is let go. `atOnce` false: counted at most
// every kCountEveryMs. True when it was closed.
bool TryClose(Pack& p,bool atOnce) noexcept {
    const ULONGLONG now=GetTickCount64();
    if(!atOnce && now-p.lastCount<kCountEveryMs)return false;
    p.lastCount=now;
    unsigned char* const cache=p.block+kObject+kCache;
    int refs=Referencers(cache);
    if(refs>=0 && refs<=p.cost.baseRefs) {
        Withdraw(p);
        refs=live.Idle(static_cast<int>(&p-packs)) ? Referencers(cache) : -1;
        if(refs>=0 && refs<=p.cost.baseRefs){Close(p,refs);return true;}
        Publish(p);
    }
    if(now-p.lastNote>=kNoteEveryMs) {
        p.lastNote=now;
        Log("MAPPACK closing name=%s waiting_ms=%llu referencers=%d base=%d archive_refs=%d (its resources still held: kept open)",p.name,
            static_cast<unsigned long long>(now-p.closingSince),refs,p.cost.baseRefs,ArchiveRefs(p.block+kObject));
    }
    return false;
}

// The worker's end taken (game thread): published, failed, or closed at once when every user went meanwhile (nothing
// could have found it).
void Finish(Pack& p) noexcept {
    if(p.state!=State::kOpening || !workerend::Take(p.worker))return;   // its thread over, never waited for (worker_end.h)
    const Memory after=MemoryNow();
    if(p.opened)p.cost.baseRefs=Referencers(p.block+kObject+kCache);
    Log("MAPPACK open name=%s ok=%d router=%d open_us=%.0f warm_us=%.0f base_referencers=%d archive_refs=%d ws_mb=%.1f->%.1f priv_mb=%.1f->%.1f heap_mb=%.1f->%.1f",
        p.name,p.opened ? 1 : 0,p.router ? 1 : 0,p.cost.openUs,p.cost.warmUs,p.cost.baseRefs,p.opened ? ArchiveRefs(p.block+kObject) : -1,
        p.cost.wsBefore,after.ws,p.cost.privBefore,after.priv,p.cost.heapBefore,after.heap);
    p.cost.wsAfter=after.ws;p.cost.privAfter=after.priv;p.cost.heapAfter=after.heap;
    if(!p.opened) {
        // A half-open MapResource is what the map load leaves on its own failure too (0x117F90 lets it go the same way).
        if(p.router)DropResource(p.block);
        p.block=nullptr;   // (no router: the open never ran, the bare MapResource is left rather than freed off-router)
        p.state=State::kFailed;
        return;
    }
    if(p.cost.baseRefs<0) {
        // The cache was busy right after the open: nothing outside holds the pack yet (it is not found), so none.
        p.cost.baseRefs=0;
    }
    if(p.users<=0){Close(p,0);return;}
    p.state=State::kOpen;
    Publish(p);
}

Ref* Hook(void* cache,Ref* out,const wchar_t* name,const wchar_t* type,bool flag) noexcept { return Find(cache,out,name,type,flag); }

// --- terrain ---
// An MSVC std::wstring as 0x18F720 reads it (the text inline below 8 units, else at +0; +0x10 size, +0x18 capacity).
struct WStr { union { wchar_t buf[8]; const wchar_t* ptr; }; std::size_t size; std::size_t cap; };
const wchar_t* TextOf(const void* s) noexcept {
    const auto* const w=static_cast<const WStr*>(s);
    return w->cap>7 ? w->ptr : w->buf;
}
WStr WStrOf(const wchar_t* text) noexcept {
    WStr w{};
    w.size=std::wcslen(text);
    if(w.size<8) {
        std::wmemcpy(w.buf,text,w.size+1);
        w.cap=7;
    } else {
        w.ptr=text;
        w.cap=w.size;
    }
    return w;
}
// The MAC member `name` of `mac` (a MARC: 0x1198D0), its data, or null.
const unsigned char* MemberData(const unsigned char* mac,const wchar_t* name) noexcept {
    if(!mac)return nullptr;
    const int* const e=reinterpret_cast<MacFindFn>(image+kMacFind)(mac,name);
    if(!e || !e[kMemberData/4])return nullptr;
    return mac+e[kMemberData/4];
}
// An open pack's MAC member `name`, or null.
const unsigned char* PackMember(const wchar_t* name) noexcept {
    const unsigned char* d=nullptr;
    live.Any([&](const unsigned char* res){d=MemberData(At<const unsigned char*>(res,kMacData),name);return d!=nullptr;});
    return d;
}
// The entry handed back for a pack's member: 0x11708E reads its +8 at once on the same thread.
struct Entry { const void* unused; const unsigned char* data; };
thread_local Entry packEntry;

const void* __fastcall TerrainLookup(unsigned char* res,const void* name) noexcept {
    const void* const hit=reinterpret_cast<TerrainFindFn>(image+kTerrainFind)(res,name);
    if(hit || !live.Count())return hit;
    const wchar_t* const text=TextOf(name);
    if(MemberData(At<const unsigned char*>(res,kMacData),text))return nullptr;   // the stock path's 0x1198D0 finds it next
    const unsigned char* const data=PackMember(text);
    if(!data) {
        // The caller reads the miss unchecked (0x1170B7): what died is said first. Missing is the gate that keeps it away.
        Log("MAPPACK terrain miss name=%ls: neither the map nor an open pack has it (0x1170B7 reads it unchecked)",text);
        FlushLog();
        return nullptr;
    }
    packEntry=Entry{nullptr,data};
    return &packEntry;
}

// A redirected call put back on `stock` (its thunk freed).
void PutBack(unsigned site,unsigned stock) noexcept {
    unsigned char* const at=image+site;
    unsigned char now[5],back[5];
    std::memcpy(now,at,sizeof now);
    std::int32_t rel=0;
    std::memcpy(&rel,now+1,sizeof rel);
    void* const thunk=at+5+rel;
    back[0]=now[0];
    const auto to=static_cast<std::int32_t>((image+stock)-(at+5));
    std::memcpy(back+1,&to,sizeof to);
    if(edf::PatchCode(at,now,back,sizeof now) && thunk!=image+stock)VirtualFree(thunk,0,MEM_RELEASE);
}

// --- the indexes ---
bool KindOf(const char* word,std::size_t n,Kind& out) noexcept {
    static const struct { const char* word; Kind kind; } kWords[]={{"mb",Kind::kModel},{"hkt",Kind::kCollision},{"tex",Kind::kTexture},
                                                                    {"mac",Kind::kMember}};
    for(const auto& w:kWords) {
        if(std::strlen(w.word)==n && std::strncmp(w.word,word,n)==0){out=w.kind;return true;}
    }
    return false;
}
constexpr char kIndexMagic[]="EDF6 map pack index 1";

enum class IndexRead { kPack, kOther, kSkipped };

// One <name>.IDX read (docs/re/streamworld-objects-re.md §5.7): its names filed under its pack. kOther (not logged): the
// file does not start with kIndexMagic, an .IDX of another format sharing the folder (the texture pool's _SHARED.IDX,
// src/texture_pool.cpp), not a pack and none of this service's business. kSkipped (logged): a pack index whose pack
// files are not all there or whose lines are bad. Throws only std::bad_alloc (ReadIndexes catches it).
IndexRead ReadIndex(const wchar_t* path,const char* pack,std::vector<Known>& entries,NameIndex& index,
                    bool place) {
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE){Log("MAPPACK index %s skipped: cannot be opened",pack);return IndexRead::kSkipped;}
    LARGE_INTEGER size{};
    std::string text;
    bool ok=GetFileSizeEx(f,&size) && size.QuadPart>0 && size.QuadPart<(64ll<<20);
    if(ok) {
        try {text.resize(static_cast<std::size_t>(size.QuadPart));}
        catch(...) {CloseHandle(f);throw;}
        DWORD got=0;
        ok=ReadFile(f,text.data(),static_cast<DWORD>(text.size()),&got,nullptr) && got==text.size();
    }
    CloseHandle(f);
    const std::size_t magic=sizeof kIndexMagic-1;
    if(!ok){Log("MAPPACK index %s skipped: cannot be read",pack);return IndexRead::kSkipped;}
    if(text.compare(0,magic,kIndexMagic)!=0 || text.size()<=magic || text[magic]!='\n')return IndexRead::kOther;
    // Only a pack index is held to the pack-name rule (an .IDX of another format may be named anything).
    if(!NameOk(pack)){Log("MAPPACK index %s skipped: a pack name is [A-Za-z0-9_], at most 40",pack);return IndexRead::kSkipped;}
    for(const wchar_t* ext:{L"MAC",L"RAB",L"MAD"}) {
        if(!FileThere(pack,ext)){Log("MAPPACK index %s skipped: Mods\\MAP\\%s.%ls is not there",pack,pack,ext);return IndexRead::kSkipped;}
    }
    const int id=static_cast<int>(entries.size());
    Known k;
    std::snprintf(k.name,sizeof k.name,"%s",pack);
    entries.push_back(k);
    int names=0,dups=0;
    std::size_t at=magic+1;
    while(at<text.size()) {
        std::size_t end=text.find('\n',at);
        if(end==std::string::npos)end=text.size();
        const std::size_t tab=text.find('\t',at);
        Kind kind{};
        if(tab!=std::string::npos && tab<end && tab+1<end && KindOf(text.data()+at,tab-at,kind)) {
            const int len=static_cast<int>(end-tab-1);
            std::wstring name(static_cast<std::size_t>(len),L'\0');
            const int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data()+tab+1,len,name.data(),len);
            if(n>0) {
                name.resize(static_cast<std::size_t>(n));
                FoldCase(name);
                const auto type=static_cast<int>(kind);
                const auto duplicate=[&](const auto& it) {
                    if(dups++==0)Log("MAPPACK index %s: %ls is %s's already (the first index read answers it)",
                                      pack,it->first.c_str(),entries[static_cast<std::size_t>(it->second)].name);
                };
                const auto& base=byName[type];
                const auto first=place ? base.find(name) : base.end();
                if(first!=base.end())duplicate(first);
                else {
                    const auto [it,fresh]=index[type].emplace(std::move(name),id);
                    if(fresh)++names;
                    else if(it->second!=id)duplicate(it);
                }
            }
        } else if(end>at) {
            Log("MAPPACK index %s: a line not \"<mb|hkt|tex|mac>\\t<name>\" at byte %zu: the index skipped",pack,at);
            for(auto& map:index) {
                for(auto it=map.begin();it!=map.end();)it=it->second==id ? map.erase(it) : std::next(it);
            }
            entries.pop_back();
            return IndexRead::kSkipped;
        }
        at=end+1;
    }
    Log("MAPPACK index %s names=%d duplicates=%d",pack,names,dups);
    return IndexRead::kPack;
}

// The packs some place's list (<map>.PACKS) has: a place's own, not read until its map loads. 45 places' names together are
// about a million; a mission uses one's.
std::set<std::string> ListedPacks(const wchar_t* folder) {
    std::set<std::string> out;
    wchar_t pattern[MAX_PATH];
    if(_snwprintf_s(pattern,_TRUNCATE,L"%ls\\*.PACKS",folder)<0)return out;
    WIN32_FIND_DATAW fd;
    const HANDLE h=FindFirstFileW(pattern,&fd);
    if(h==INVALID_HANDLE_VALUE)return out;
    do {
        std::vector<streamworld::packs::File> files;
        if(!streamworld::packs::ReadList(std::wstring(folder)+L"\\"+fd.cFileName,files)){Log("MAPPACK list %ls: not a place's pack list",fd.cFileName);continue;}
        for(std::string& p:streamworld::packs::Packs(files))out.insert(std::move(p));
    } while(FindNextFileW(h,&fd));
    FindClose(h);
    return out;
}

void ReadIndexes() noexcept {
    try {
        known.clear();
        for(auto& map:byName)map.clear();
        wchar_t folder[MAX_PATH],pattern[MAX_PATH];
        if(!PackFolder(folder) || _snwprintf_s(pattern,_TRUNCATE,L"%ls\\*.IDX",folder)<0)return;
        WIN32_FIND_DATAW fd;
        HANDLE h=FindFirstFileW(pattern,&fd);
        if(h==INVALID_HANDLE_VALUE){Log("MAPPACK indexes=0 (no Mods\\MAP\\*.IDX)");return;}
        const std::set<std::string> listed=ListedPacks(folder);
        int others=0;
        do {
            if(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
            char pack[MAX_PATH];
            const int n=WideCharToMultiByte(CP_UTF8,0,fd.cFileName,-1,pack,sizeof pack,nullptr,nullptr);
            char* const dot=n>0 ? std::strrchr(pack,'.') : nullptr;
            if(!dot)continue;
            *dot=0;
            if(listed.count(pack))continue;
            wchar_t path[MAX_PATH];
            if(_snwprintf_s(path,_TRUNCATE,L"%ls\\%ls",folder,fd.cFileName)<0)continue;
            if(ReadIndex(path,pack,known,byName,false)==IndexRead::kOther)++others;
        } while(FindNextFileW(h,&fd));
        FindClose(h);
        always=known.size();commonPacks=known;
        Log("MAPPACK indexes=%zu other_idx=%d (not pack indexes, e.g. the texture pool's _SHARED.IDX) places' packs=%zu (read with their maps)",
            known.size(),others,listed.size());
    } catch(...) {
        known.clear();commonPacks.clear();always=0;
        for(auto& map:byName)map.clear();
        Log("MAPPACK indexes dropped: out of memory reading them");
    }
}

// `name` is one of the loaded place's own packs (PlacePacks).
bool OfPlace(const char* name) noexcept {
    for(std::size_t i=always;i<known.size();++i)if(std::strcmp(known[i].name,name)==0)return true;
    return false;
}

int LookupIndex(const NameIndex& place,Kind kind,const wchar_t* name) {
    const auto type=static_cast<int>(kind);
    std::wstring key(name ? name : L"");
    FoldCase(key);
    const auto& map=byName[type];
    const auto it=map.find(key);
    if(it!=map.end())return it->second;
    const auto hit=place[type].find(key);
    return hit==place[type].end() ? -1 : hit->second;
}
int PackIndexOf(Kind kind,const wchar_t* name) noexcept {
    try {return LookupIndex(placeNames,kind,name);}
    catch(...) {return -1;}
}
void SelectGeometry(std::vector<Known>& entries,int number,const wchar_t* name,bool render) {
    if(number<0 || static_cast<std::size_t>(number)>=entries.size())return;
    auto& filter=entries[static_cast<std::size_t>(number)].wanted;
    if(!filter)filter=std::make_shared<gpufx::worldgeo::StreamNames>();
    else if(filter.use_count()>1)filter=std::make_shared<gpufx::worldgeo::StreamNames>(*filter);
    filter->render=render;
    filter->Want(name);
}
}  // namespace

struct PreparedPlace {
    std::vector<Known> entries;
    NameIndex names;
    std::size_t listed=0;
};

std::shared_ptr<PreparedPlace> PreparePlacePacks(const std::vector<std::string>& packNames,
                                                 const std::atomic<bool>& cancel) {
    if(cancel.load(std::memory_order_acquire))return {};
    auto result=std::make_shared<PreparedPlace>();
    result->entries=commonPacks;
    result->listed=packNames.size();
    wchar_t folder[MAX_PATH];
    if(!packNames.empty() && !PackFolder(folder))return {};
    for(const auto& name:packNames) {
        if(cancel.load(std::memory_order_acquire) || !NameOk(name.c_str()))return {};
        const std::wstring path=std::wstring(folder)+L"\\"+std::wstring(name.begin(),name.end())+L".IDX";
        if(ReadIndex(path.c_str(),name.c_str(),result->entries,result->names,true)!=IndexRead::kPack)return {};
    }
    return result;
}
int PackNumber(const PreparedPlace& prepared,Kind kind,const wchar_t* name) {
    return LookupIndex(prepared.names,kind,name);
}
void WantGeometry(PreparedPlace& prepared,int number,const wchar_t* name,bool render) {
    SelectGeometry(prepared.entries,number,name,render);
}
void ActivatePlacePacks(PreparedPlace& prepared) noexcept {
    if(!hooked)return;
    for(Pack& p:packs)p.kept=false;
    known.swap(prepared.entries);placeNames.swap(prepared.names);
    if(prepared.listed)Log("MAPPACK the place's packs read=%zu listed=%zu",known.size()-always,prepared.listed);
}

bool RouterPrintsOk() noexcept {
    return Matches(kRouterCtor,kRouterCtorSig,sizeof kRouterCtorSig) && Matches(kMemorySystem,kMemorySystemSig,sizeof kMemorySystemSig) &&
           Matches(kRouterInstall,kRouterInstallSig,sizeof kRouterInstallSig) && Matches(kRouterClear,kRouterClearSig,sizeof kRouterClearSig) &&
           Matches(kRouterDtor,kRouterDtorSig,sizeof kRouterDtorSig);
}
bool RouterUp(unsigned char* router) noexcept {
    void* const sys=reinterpret_cast<MemorySystemFn>(image+kMemorySystem)();
    if(!sys)return false;
    reinterpret_cast<RouterFn>(image+kRouterCtor)(router);
    reinterpret_cast<MemorySlotFn>(At<void**>(sys,0)[kMemorySystemSlotInit])(sys,router,kRouterFlags);
    reinterpret_cast<RouterFn>(image+kRouterInstall)(router);
    return true;
}
void RouterDown(unsigned char* router) noexcept {
    reinterpret_cast<RouterClearFn>(image+kRouterClear)();
    void* const sys=reinterpret_cast<MemorySystemFn>(image+kMemorySystem)();
    reinterpret_cast<MemorySlotFn>(At<void**>(sys,0)[kMemorySystemSlotQuit])(sys,router,kRouterFlags);
    reinterpret_cast<RouterFn>(image+kRouterDtor)(router);
}

Ref* Find(void* cache,Ref* out,const wchar_t* name,const wchar_t* type,bool flag) noexcept {
    const auto lookup=reinterpret_cast<LookupFn>(image+kLookup);
    Ref* const r=lookup(cache,out,name,type,flag);
    if(out->ptr || !live.Count())return r;
    LiveList<kSlots>::Pass in;
    if(!live.Enter(cache,in))return r;   // a pack's own lookups stay in the pack
    for(int k=0;k<in.n && !out->ptr;++k) {
        out->ptr=nullptr;out->ctrl=nullptr;
        lookup(in.caches[k],out,name,type,flag);
    }
    live.Leave(in);
    return r;
}

// The scene the game is shut down in has no end of its own (SceneOver): this is the word of it.
static void GameOver() noexcept {
    int open=0;
    for(const Pack& p:packs)open+=p.state!=State::kNone && p.state!=State::kFailed ? 1 : 0;
    Log("MAPPACK game over: asked_in_scene=%d open=%d",askedInScene ? 1 : 0,open);
}

bool InstallMapPacks() noexcept {
    if(hooked)return true;
    if(!PrintsOk()){Log("MAPPACK refused: EDF.dll's map resource code is not what this was written for (no extra packs)");return false;}
    struct Site { unsigned at,stock; void* to; };
    Site sites[std::size(kLookupSites)+1];
    std::size_t count=0;
    for(const unsigned at:kLookupSites) {
        const auto target=streamatlas::IsArraySite(at) ? &streamatlas::ResolveArray : &Hook;
        sites[count++]=Site{at,kLookup,reinterpret_cast<void*>(target)};
    }
    sites[count++]=Site{kTerrainSite,kTerrainFind,reinterpret_cast<void*>(&TerrainLookup)};
    std::size_t done=0;
    for(const Site& s:sites) {
        bool changed=false;
        const bool ok=RedirectCall(image+s.at,image+s.stock,s.to,changed);
        if(changed)++done;
        if(!ok || !changed) {
            for(std::size_t i=done;i-->0;)PutBack(sites[i].at,sites[i].stock);
            Log("MAPPACK refused: call %#x could not be redirected (all put back): no extra packs",s.at);
            return false;
        }
    }
    hooked=true;
    edf41c::AtGameShutdown(&GameOver);
    Log("MAPPACK lookup calls=%zu redirected (the terrain lookup 0x117084 among them)",done);
    ReadIndexes();
    return true;
}
bool Installed() noexcept { return hooked; }

void PlacePacks(const std::vector<std::string>& packNames) noexcept {
    if(!hooked)return;
    try {
        for(auto& k:known)k.wanted.reset();
        for(auto& map:placeNames)map.clear();
        if(known.size()>always)known.resize(always);
        for(Pack& p:packs)p.kept=false;   // another place's: closed as any other now
        wchar_t folder[MAX_PATH];
        if(packNames.empty() || !PackFolder(folder))return;
        int read=0;
        for(const std::string& p:packNames) {
            const std::wstring path=std::wstring(folder)+L"\\"+std::wstring(p.begin(),p.end())+L".IDX";
            if(ReadIndex(path.c_str(),p.c_str(),known,placeNames,true)==IndexRead::kPack)++read;
        }
        Log("MAPPACK the place's packs read=%d listed=%zu",read,packNames.size());
    } catch(...) {
        Log("MAPPACK the place's packs: out of memory reading their indexes");
    }
}

int Request(const char* name) noexcept {
    if(!hooked){Log("MAPPACK request %s refused: the lookup calls are not redirected",name ? name : "?");return -1;}
    if(!NameOk(name)){Log("MAPPACK request refused: a pack name is [A-Za-z0-9_], at most 40");return -1;}
    for(Pack& p:packs) {
        if(p.state==State::kNone || p.state==State::kFailed || _stricmp(p.name,name)!=0)continue;
        Finish(p);
        if(p.state==State::kOpen || p.state==State::kOpening){++p.users;return static_cast<int>(&p-packs);}
        if(p.state==State::kClosing) {
            // Taken back before it closed: still found, its resources as they were.
            p.users=1;
            p.state=State::kOpen;
            p.closingSince=0;
            p.kept=OfPlace(name);
            askedInScene=true;
            Log("MAPPACK request name=%s taken back while %s",name,p.kept ? "kept for the scene" : "closing");
            return static_cast<int>(&p-packs);
        }
    }
    for(const wchar_t* ext:{L"MAC",L"RAB",L"MAD"}) {
        if(!FileThere(name,ext)){Log("MAPPACK request %s: Mods\\MAP\\%s.%ls is not there (not opened)",name,name,ext);return -1;}
    }
    for(Pack& p:packs)Finish(p);
    const int slot=SlotFor(kSlots,[](int i){return packs[i].state==State::kNone || packs[i].state==State::kFailed;},
                           [](int i){return packs[i].state==State::kClosing && TryClose(packs[i],true);});
    if(slot<0){Log("MAPPACK request %s: all %d pack slots taken",name,kSlots);return -1;}
    Pack& p=packs[slot];
    std::snprintf(p.name,sizeof p.name,"%s",name);
    p.cost=Cost{};
    const Memory before=MemoryNow();
    p.cost.wsBefore=before.ws;p.cost.privBefore=before.priv;p.cost.heapBefore=before.heap;
    _snwprintf_s(p.mac,_TRUNCATE,L"app:/Map/%hs.mac",name);
    _snwprintf_s(p.rab,_TRUNCATE,L"app:/Map/%hs.rab",name);
    p.block=MakeResource();
    if(!p.block){Log("MAPPACK request %s: no memory for its MapResource",name);p.state=State::kFailed;return -1;}
    p.users=1;
    p.kept=OfPlace(name);
    p.opened=false;p.router=false;p.published=false;
    p.closingSince=0;p.lastCount=0;p.lastNote=0;
    p.models.reset();p.wanted.reset();
    for(const auto& k:known)if(k.wanted && _stricmp(k.name,name)==0){p.wanted=k.wanted;break;}
    p.state=State::kOpening;
    p.worker=threadwatch::MakeWorker(threadwatch::watch,threadwatch::kPack,&OpenThread,&p);
    if(!p.worker) {
        Log("MAPPACK request %s: CreateThread failed",name);
        DropResource(p.block);
        p.block=nullptr;
        p.state=State::kFailed;
        return -1;
    }
    askedInScene=true;
    if(p.kept && !placeOpening++)placeBefore=before;
    Log("MAPPACK request name=%s opening",name);
    return static_cast<int>(&p-packs);
}

State Poll(int id) noexcept {
    if(id<0 || id>=kSlots)return State::kNone;
    Finish(packs[id]);
    if(packs[id].state==State::kClosing && !packs[id].kept)TryClose(packs[id],false);
    return packs[id].state;
}

void Release(int id) noexcept {
    if(id<0 || id>=kSlots)return;
    Pack& p=packs[id];
    if(p.users<=0)return;
    if(--p.users>0)return;
    Finish(p);   // still opening: Finish closes it when the worker is done (nothing found it)
    if(p.state!=State::kOpen)return;
    p.state=State::kClosing;
    p.closingSince=GetTickCount64();
    p.lastCount=0;
    p.lastNote=p.closingSince;
}

void Tick() noexcept {
    for(Pack& p:packs)Finish(p);
    if(placeOpening && std::none_of(std::begin(packs),std::end(packs),[](const Pack& p){return p.state==State::kOpening;})) {
        SayPlace("open",placeOpening,placeBefore,MemoryNow());
        placeOpening=0;
    }
    const int next=NextToClose(kSlots,[](int i){return Closing{packs[i].state==State::kClosing,packs[i].kept,packs[i].lastCount};},
                               GetTickCount64(),kCountEveryMs);
    if(next>=0)TryClose(packs[next],true);
}

void SceneOver() noexcept {
    int closed=0,left=0,ofPlace=0;
    const Memory before=MemoryNow();
    for(Pack& p:packs) {
        const bool kept=p.kept;
        // The scene's end alone: nobody asks for it any more, and one left open would hold its slot in the next scene.
        if(p.state==State::kOpening && p.users<=0 && p.worker)WaitForSingleObject(p.worker,INFINITE);
        Finish(p);
        p.kept=false;
        if(p.state==State::kClosing && TryClose(p,true)){++closed;ofPlace+=kept ? 1 : 0;continue;}
        if(p.state==State::kNone || p.state==State::kFailed)continue;
        ++left;
        Log("MAPPACK scene over: %s still open, users=%d referencers=%d (-1: its cache busy) base=%d",p.name,p.users,
            p.state==State::kOpening ? 0 : Referencers(p.block+kObject+kCache),p.cost.baseRefs);
    }
    if(closed || left || askedInScene)Log("MAPPACK scene over: closed=%d still_open=%d of %d slots",closed,left,kSlots);
    if(ofPlace)SayPlace("closed",ofPlace,before,MemoryNow());
    askedInScene=false;placeOpening=0;
}

void MeasureHeap(bool on) noexcept { measureHeap=on; }

Cost CostOf(int id) noexcept { return id>=0 && id<kSlots ? packs[id].cost : Cost{}; }

int PackNumber(Kind kind,const wchar_t* name) noexcept { return PackIndexOf(kind,name); }

void WantGeometry(int number,const wchar_t* name,bool render) noexcept {
    try {SelectGeometry(known,number,name,render);} catch(...) {}
}
std::shared_ptr<const gpufx::worldgeo::Shapes> Geometry(int number) noexcept {
    if(number<0 || static_cast<std::size_t>(number)>=known.size())return {};
    const auto* name=known[static_cast<std::size_t>(number)].name;
    for(const auto& p:packs)if(p.state==State::kOpen && !_stricmp(p.name,name))return p.models;
    return {};
}

int Ensure(const Name* names,int count) noexcept {
    int want[kSlots];   // the known packs asked (an index's position)
    int wanted=0;
    for(int k=0;k<count;++k) {
        const int i=PackIndexOf(names[k].kind,names[k].name);
        bool have=i<0;
        for(int j=0;j<wanted && !have;++j)have=want[j]==i;
        if(have)continue;
        if(wanted==kSlots){Log("MAPPACK ensure refused: the names are in more than %d packs",kSlots);return -1;}
        want[wanted++]=i;
    }
    return EnsurePacks(want,wanted);
}

int EnsurePacks(const int* want,int wanted) noexcept {
    int lease=-1;
    for(int i=0;i<kLeases && lease<0;++i)if(!leases[i].used)lease=i;
    if(lease<0){Log("MAPPACK ensure refused: all %d leases taken",kLeases);return -1;}
    if(wanted>kSlots){Log("MAPPACK ensure refused: %d packs asked, more than %d",wanted,kSlots);return -1;}
    Lease& l=leases[lease];
    l=Lease{};
    for(int j=0;j<wanted;++j) {
        if(want[j]<0 || static_cast<std::size_t>(want[j])>=known.size()) {
            Log("MAPPACK ensure: pack number %d is not an index read (the lease's others let go)",want[j]);
            for(int k=0;k<l.n;++k)Release(l.ids[k]);
            l=Lease{};
            return -1;
        }
        const char* const pack=known[static_cast<std::size_t>(want[j])].name;
        const int id=Request(pack);
        if(id<0) {
            Log("MAPPACK ensure: pack %s could not be requested (the lease's others let go)",pack);
            for(int k=0;k<l.n;++k)Release(l.ids[k]);
            l=Lease{};
            return -1;
        }
        l.ids[l.n++]=id;
    }
    l.used=true;
    Log("MAPPACK ensure lease=%d packs=%d",lease,l.n);
    return lease;
}

LeaseState PollLease(int lease) noexcept {
    if(lease<0 || lease>=kLeases || !leases[lease].used)return LeaseState::kNone;
    const Lease& l=leases[lease];
    bool waiting=false;
    for(int k=0;k<l.n;++k) {
        const State s=Poll(l.ids[k]);
        if(s==State::kOpening)waiting=true;
        else if(s!=State::kOpen)return LeaseState::kFailed;
    }
    return waiting ? LeaseState::kWaiting : LeaseState::kReady;
}

void ReleaseLease(int lease) noexcept {
    if(lease<0 || lease>=kLeases || !leases[lease].used)return;
    Lease& l=leases[lease];
    for(int k=0;k<l.n;++k)Release(l.ids[k]);
    l=Lease{};
}

int LeasePacks(int lease,int* ids,int most) noexcept {
    if(lease<0 || lease>=kLeases || !leases[lease].used)return 0;
    const Lease& l=leases[lease];
    int n=0;
    for(;n<l.n && n<most;++n)ids[n]=l.ids[n];
    return n;
}

const wchar_t* Missing(void* cache,unsigned char* resource,const Name* names,int count,Ref* held) noexcept {
    const wchar_t* missing=nullptr;
    for(int k=0;k<count;++k) {
        const Name& n=names[k];
        bool found=false;
        switch(n.kind) {
        case Kind::kModel:
        case Kind::kCollision: {
            Ref out{};
            Find(cache,&out,n.name,reinterpret_cast<const wchar_t*>(image+(n.kind==Kind::kModel ? kModelType : kHktType)),false);
            found=out.ptr!=nullptr;
            if(found && held)held[k]=out;
            else DropStrong(out.ctrl);
            break;
        }
        case Kind::kMember: {
            const WStr w=WStrOf(n.name);
            found=reinterpret_cast<TerrainFindFn>(image+kTerrainFind)(resource,&w)!=nullptr ||
                  MemberData(At<const unsigned char*>(resource,kMacData),n.name)!=nullptr;
            if(!found && live.Count())found=PackMember(n.name)!=nullptr;
            break;
        }
        case Kind::kTexture:
            // Not asked by name by a Preload: the RAB's open binds each model's textures inside the same archive.
            found=true;
            break;
        }
        if(!found && !missing)missing=n.name;
    }
    return missing;
}

const char* PackOf(Kind kind,const wchar_t* name) noexcept {
    const int i=PackIndexOf(kind,name);
    return i>=0 ? known[static_cast<std::size_t>(i)].name : nullptr;
}
}  // namespace crew::mappacks
