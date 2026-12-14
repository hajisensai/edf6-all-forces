// Extra map resource packs (map_packs.h; docs/streamworld-objects-re.md §5.6).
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
// cache (+0x60) with the same call. Packs published / withdrawn under an SRW lock held only around the list (the close
// itself runs outside it: the dtor takes the game's own locks).
// Close (game thread, its own router): the MapResource's shared_ptr let go -> 0x123F30 -> dtor 0x116460 (0x192D50 lets
// the RAB's archive go, the collision table and the cached models freed) -> 0x123D40 frees the block.
#include "map_packs.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include <Windows.h>
#include <psapi.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>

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

constexpr int kSlots=8;
constexpr std::size_t kNameMost=40;
struct Pack {
    char name[kNameMost+1]{};
    State state=State::kNone;
    int users=0;
    unsigned char* block=nullptr;   // the make_shared block (control at +0, MapResource at +0x10)
    HANDLE worker=nullptr;
    std::atomic<bool> done{false};
    bool opened=false,router=false; // the worker's
    wchar_t mac[64]{},rab[64]{};
    Cost cost;
};
Pack packs[kSlots];

// The caches Find falls back on (an open pack's MapResource +0x60), written only under listLock.
SRWLOCK listLock=SRWLOCK_INIT;
void* liveCache[kSlots]{};
std::atomic<int> liveCount{0};
bool hooked=false;

struct Memory { double ws=0.0,priv=0.0; };
Memory MemoryNow() noexcept {
    PROCESS_MEMORY_COUNTERS_EX m{};
    Memory r;
    if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m)) {
        r.ws=static_cast<double>(m.WorkingSetSize)/(1024.0*1024.0);
        r.priv=static_cast<double>(m.PrivateUsage)/(1024.0*1024.0);
    }
    return r;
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
                  RouterPrintsOk();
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

// <game>\Mods\MAP\<name>.<ext> is there.
bool FileThere(const char* name,const wchar_t* ext) noexcept {
    wchar_t path[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
    wchar_t* slash=n && n<std::size(path) ? wcsrchr(path,L'\\') : nullptr;
    if(!slash)return false;
    *slash=0;
    wchar_t full[MAX_PATH];
    if(_snwprintf_s(full,_TRUNCATE,L"%ls\\Mods\\MAP\\%hs.%ls",path,name,ext)<0)return false;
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

// The shared_ptr's last reference let go: 0x123F30 (the dtor 0x116460), then 0x123D40 (the block freed).
void DropResource(unsigned char* block) noexcept {
    if(!block)return;
    if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(block+8))!=0)return;
    reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(block,0)[0])(block);
    if(InterlockedDecrement(reinterpret_cast<volatile LONG*>(block+0xC))==0)
        reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(block,0)[1])(block);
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
        reinterpret_cast<OpenFn>(image+kOpen)(res,p->mac,p->rab,true);
        p->cost.openUs=UsSince(t0);
        p->opened=At<const void*>(res,kMacData)!=nullptr && At<std::uint8_t>(res,kRabOk)!=0;
        if(p->opened) {
            QueryPerformanceCounter(&t0);
            reinterpret_cast<CtorFn>(image+kWarm)(res);
            p->cost.warmUs=UsSince(t0);
        }
        RouterDown(router);
    }
    p->done.store(true,std::memory_order_release);
    return 0;
}

void Publish(Pack& p) noexcept {
    AcquireSRWLockExclusive(&listLock);
    const int id=static_cast<int>(&p-packs);
    liveCache[id]=p.block+kObject+kCache;
    liveCount.fetch_add(1,std::memory_order_release);
    ReleaseSRWLockExclusive(&listLock);
}
bool Withdraw(Pack& p) noexcept {
    AcquireSRWLockExclusive(&listLock);
    const int id=static_cast<int>(&p-packs);
    const bool was=liveCache[id]!=nullptr;
    if(was){liveCache[id]=nullptr;liveCount.fetch_sub(1,std::memory_order_release);}
    ReleaseSRWLockExclusive(&listLock);
    return was;
}

// The pack let go (game thread): out of Find first, then the MapResource.
void Close(Pack& p) noexcept {
    Withdraw(p);
    const Memory before=MemoryNow();
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    DropResource(p.block);
    p.cost.closeUs=UsSince(t0);
    const Memory after=MemoryNow();
    Log("MAPPACK close name=%s us=%.0f ws_mb=%.1f->%.1f priv_mb=%.1f->%.1f",p.name,p.cost.closeUs,before.ws,after.ws,before.priv,after.priv);
    p.cost.wsBefore=before.ws;p.cost.privBefore=before.priv;p.cost.wsAfter=after.ws;p.cost.privAfter=after.priv;
    p.block=nullptr;
    p.state=State::kNone;
    p.users=0;
}

// The worker's end taken (game thread): published, failed, or closed at once when every user went meanwhile.
void Finish(Pack& p) noexcept {
    if(p.state!=State::kOpening || !p.done.load(std::memory_order_acquire))return;
    WaitForSingleObject(p.worker,INFINITE);
    CloseHandle(p.worker);
    p.worker=nullptr;
    const Memory after=MemoryNow();
    Log("MAPPACK open name=%s ok=%d router=%d open_us=%.0f warm_us=%.0f ws_mb=%.1f->%.1f priv_mb=%.1f->%.1f",p.name,p.opened ? 1 : 0,
        p.router ? 1 : 0,p.cost.openUs,p.cost.warmUs,p.cost.wsBefore,after.ws,p.cost.privBefore,after.priv);
    p.cost.wsAfter=after.ws;p.cost.privAfter=after.priv;
    if(!p.opened) {
        // A half-open MapResource is what the map load leaves on its own failure too (0x117F90 lets it go the same way).
        if(p.router)DropResource(p.block);
        p.block=nullptr;   // (no router: the open never ran, the bare MapResource is left rather than freed off-router)
        p.state=State::kFailed;
        return;
    }
    p.state=State::kOpen;
    if(p.users<=0){Close(p);return;}
    Publish(p);
}

Ref* Hook(void* cache,Ref* out,const wchar_t* name,const wchar_t* type,bool flag) noexcept { return Find(cache,out,name,type,flag); }

// A redirected call put back on 0x18DD30 (its thunk freed).
void PutBack(unsigned site) noexcept {
    unsigned char* const at=image+site;
    unsigned char now[5],stock[5];
    std::memcpy(now,at,sizeof now);
    std::int32_t rel=0;
    std::memcpy(&rel,now+1,sizeof rel);
    void* const thunk=at+5+rel;
    stock[0]=now[0];
    const auto back=static_cast<std::int32_t>((image+kLookup)-(at+5));
    std::memcpy(stock+1,&back,sizeof back);
    if(edf::PatchCode(at,now,stock,sizeof now) && thunk!=image+kLookup)VirtualFree(thunk,0,MEM_RELEASE);
}
}  // namespace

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
    if(out->ptr || liveCount.load(std::memory_order_acquire)==0)return r;
    AcquireSRWLockShared(&listLock);
    bool own=false;
    for(void* c:liveCache)own=own || c==cache;   // a pack's own lookups stay in the pack
    for(int i=0;i<kSlots && !own && !out->ptr;++i) {
        if(!liveCache[i])continue;
        out->ptr=nullptr;out->ctrl=nullptr;
        lookup(liveCache[i],out,name,type,flag);
    }
    ReleaseSRWLockShared(&listLock);
    return r;
}

bool InstallMapPacks() noexcept {
    if(hooked)return true;
    if(!PrintsOk()){Log("MAPPACK refused: EDF.dll's map resource code is not what this was written for (no extra packs)");return false;}
    std::size_t done=0;
    for(const unsigned site:kLookupSites) {
        bool changed=false;
        const bool ok=RedirectCall(image+site,image+kLookup,reinterpret_cast<void*>(&Hook),changed);
        if(changed)++done;
        if(!ok || !changed) {
            for(std::size_t i=done;i-->0;)PutBack(kLookupSites[i]);
            Log("MAPPACK refused: lookup call %#x could not be redirected (all put back): no extra packs",site);
            return false;
        }
    }
    hooked=true;
    Log("MAPPACK lookup calls=%zu redirected",done);
    return true;
}
bool Installed() noexcept { return hooked; }

int Request(const char* name) noexcept {
    if(!hooked){Log("MAPPACK request %s refused: the lookup calls are not redirected",name ? name : "?");return -1;}
    if(!NameOk(name)){Log("MAPPACK request refused: a pack name is [A-Za-z0-9_], at most 40");return -1;}
    for(Pack& p:packs) {
        if(p.state==State::kNone || p.state==State::kFailed || _stricmp(p.name,name)!=0)continue;
        Finish(p);
        if(p.state==State::kOpen || p.state==State::kOpening){++p.users;return static_cast<int>(&p-packs);}
    }
    for(const wchar_t* ext:{L"MAC",L"RAB",L"MAD"}) {
        if(!FileThere(name,ext)){Log("MAPPACK request %s: Mods\\MAP\\%s.%ls is not there (not opened)",name,name,ext);return -1;}
    }
    Pack* slot=nullptr;
    for(Pack& p:packs) {
        Finish(p);
        if(!slot && (p.state==State::kNone || p.state==State::kFailed))slot=&p;
    }
    if(!slot){Log("MAPPACK request %s: all %d pack slots taken",name,kSlots);return -1;}
    Pack& p=*slot;
    std::snprintf(p.name,sizeof p.name,"%s",name);
    p.cost=Cost{};
    const Memory before=MemoryNow();
    p.cost.wsBefore=before.ws;p.cost.privBefore=before.priv;
    _snwprintf_s(p.mac,_TRUNCATE,L"app:/Map/%hs.mac",name);
    _snwprintf_s(p.rab,_TRUNCATE,L"app:/Map/%hs.rab",name);
    p.block=MakeResource();
    if(!p.block){Log("MAPPACK request %s: no memory for its MapResource",name);p.state=State::kFailed;return -1;}
    p.users=1;
    p.opened=false;p.router=false;
    p.done.store(false,std::memory_order_relaxed);
    p.state=State::kOpening;
    p.worker=CreateThread(nullptr,0,&OpenThread,&p,0,nullptr);
    if(!p.worker) {
        Log("MAPPACK request %s: CreateThread failed",name);
        DropResource(p.block);
        p.block=nullptr;
        p.state=State::kFailed;
        return -1;
    }
    Log("MAPPACK request name=%s opening",name);
    return static_cast<int>(&p-packs);
}

State Poll(int id) noexcept {
    if(id<0 || id>=kSlots)return State::kNone;
    Finish(packs[id]);
    return packs[id].state;
}

void Release(int id) noexcept {
    if(id<0 || id>=kSlots)return;
    Pack& p=packs[id];
    if(p.users<=0)return;
    if(--p.users>0)return;
    Finish(p);
    if(p.state==State::kOpen)Close(p);   // still opening: Finish closes it when the worker is done
}

Cost CostOf(int id) noexcept { return id>=0 && id<kSlots ? packs[id].cost : Cost{}; }
}  // namespace crew::mappacks
