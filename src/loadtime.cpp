// The mission load: the shader caches' key fix and the LOADTIME lines (loadtime.h, docs/re/loadtime-re.md).
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "loadtime.h"
#include "hd_stream.h"

#include <Windows.h>
#include <psapi.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <vector>

#include "config.h"
#include "edf_layout.h"
#include "loadtime_logic.h"
#include "weapon_load_activity.h"
#include "memory.h"
#include "plugin_log.h"
#include "worldmap.h"

namespace crew::loadtime {
namespace {
// ---- the key builders and their callers ----
constexpr unsigned kShaderKey=0x1117AA0;   // (key, bytecode, size): +0 the bytecode's hash (0x111EDC0), +8 the size
constexpr unsigned kLayoutKey=0x1117AD0;   // (key, bytecode, size, elements, count): + +0x10 the elements' hash, +0x18 count
constexpr unsigned kShaderKeyCalls[]={0x1161D13,0x1162053};   // the pixel shader's lookup 0x1161CD0, the vertex shader's 0x1162010
constexpr unsigned kLayoutKeyCalls[]={0x115EE5C,0x115F42E};   // the input layout's lookups 0x115ED70 and 0x115F3D0
// push rbx; sub rsp,20h; mov rax,rdx; mov [rcx+8],r8; mov rbx,rcx; mov rdx,r8; mov rcx,rax; call 0x111EDC0; mov [rbx],eax
const unsigned char kShaderKeySig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xC2,0x4C,0x89,0x41,0x08,0x48,0x8B,0xD9,0x49,
                                     0x8B,0xD0,0x48,0x8B,0xC8,0xE8,0x05,0x73,0x00,0x00,0x89,0x03};
// ...; mov ebx,[rsp+50h] (the count); mov rax,rdx; mov [rcx+18h],rbx; mov rsi,rcx; mov [rcx+8],r8
const unsigned char kLayoutKeySig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x8B,0x5C,
                                     0x24,0x50,0x48,0x8B,0xC2,0x48,0x89,0x59,0x18,0x48,0x8B,0xF1,0x4C,0x89,0x41,0x08};
// the key's address into rcx just before each call: lea rcx,[rbp-39h] / [rsp+68h] / [rsp+48h]
const unsigned char kShaderKeyArg[]={0x48,0x8D,0x4D,0xC7};
const unsigned char kLayoutKeyArgA[]={0x48,0x8D,0x4C,0x24,0x68};
const unsigned char kLayoutKeyArgB[]={0x48,0x8D,0x4C,0x24,0x48};

// The renderer, a static object; its device (+0x80) is made by the application's init: null, no cache has an entry.
constexpr std::size_t kRenderer=0x2136FF0,kDevice=0x80,kCacheLock=0x29F4;
constexpr std::size_t kSamplers=0x2A10;                                      // the sampler cache's count (its keys are whole)
constexpr std::size_t kVsData=0x2A20,kVsCount=0x2A30,kPsData=0x2A40,kPsCount=0x2A50,kIlData=0x2A60,kIlCount=0x2A70;

// ---- the resource workers' load ----
// 0x7A1DE0(WorkThread*, const std::wstring* path, int kind, int group): a WorkThread's command (0x7A3E26, the run loop
// 0x7A3D30) and the dependencies it loads in it (0x7A255B, 0x7A284B).
constexpr unsigned kLoad=0x7A1DE0;
constexpr unsigned kLoadCalls[]={0x7A3E26,0x7A255B,0x7A284B};
const unsigned char kLoadSig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0xAC,0x24,0xC8,
                                0xFE,0xFF,0xFF,0x48,0x81,0xEC,0x38,0x02,0x00,0x00};
const unsigned char kLoadArgA[]={0x48,0x8B,0xCB};                                      // mov rcx,rbx (the thread)
const unsigned char kLoadArgB[]={0x48,0x8D,0x95,0x90,0x00,0x00,0x00,0x49,0x8B,0xCF};   // lea rdx,[rbp+90h]; mov rcx,r15
const unsigned char kLoadArgC[]={0x48,0x8D,0x95,0xE0,0x00,0x00,0x00,0x49,0x8B,0xCF};   // lea rdx,[rbp+E0h]; mov rcx,r15

// ---- what the caches line reads (sizes only) ----
constexpr std::size_t kResourceManager=0x20B29A8,kResMapSize=0x118;   // the resource manager's map of loaded resources
constexpr std::size_t kInFlightSize=0x20B3890;                         // its list of loads in flight (head 0x20B3888)
constexpr std::size_t kSound=0x20B2948,kSoundBanks=0xA0;               // the sound system's bank set
constexpr std::size_t kBankCacheSize=0x20B38A8;                        // the bank cache map (0x20B38A0) +8
constexpr std::size_t kCriLoaders=0x2110258,kLoadersInUse=0x8;        // CRI's loader pool
constexpr std::size_t kMissionManager=0x20B28A8,kRmpaCount=0x18;       // the mission's .rmpa list

using ShaderKeyFn=void*(__fastcall*)(void*,const void*,std::size_t);
using LayoutKeyFn=void*(__fastcall*)(void*,const void*,std::size_t,const void*,std::uint32_t);
using LoadFn=std::uintptr_t(__fastcall*)(void*,const void*,int,int);
ShaderKeyFn nextShaderKey[std::size(kShaderKeyCalls)]{};
LayoutKeyFn nextLayoutKey[std::size(kLayoutKeyCalls)]{};
LoadFn nextLoad[std::size(kLoadCalls)]{};
int keyFix=0;                       // the key builders' sites redirected (of 4)
std::atomic<bool> probing{false};

double tickMs=0.0;
LONGLONG Qpc() noexcept { LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart; }
double Ms(LONGLONG ticks) noexcept { return static_cast<double>(ticks)*tickMs; }

template<std::size_t I> void* __fastcall ShaderKey(void* key,const void* code,std::size_t size) {
    std::memset(key,0,kShaderKeyBytes);
    return nextShaderKey[I](key,code,size);
}
template<std::size_t I> void* __fastcall LayoutKey(void* key,const void* code,std::size_t size,const void* elements,
                                                   std::uint32_t count) {
    std::memset(key,0,kLayoutKeyBytes);
    ElementDesc named[kMaxElements];
    // more than D3D11 takes: the layout fails to be made whatever its key
    if(!NormaliseElements(static_cast<const ElementDesc*>(elements),count,named))return nextLayoutKey[I](key,code,size,elements,count);
    return nextLayoutKey[I](key,code,size,named,count);
}
constexpr ShaderKeyFn kShaderKeyHooks[]={&ShaderKey<0>,&ShaderKey<1>};
constexpr LayoutKeyFn kLayoutKeyHooks[]={&LayoutKey<0>,&LayoutKey<1>};

// ---- the workers' loads (any worker thread; the totals under one lock) ----
SRWLOCK workLock=SRWLOCK_INIT;
Buckets buckets;
Slowest slowest;
LONGLONG busy=0;                    // the outermost loads' whole time (the four workers together)
thread_local LONGLONG childTicks=0; // the nested loads' time inside the current one

struct PathView { const wchar_t* s=nullptr; std::size_t n=0; };
// An MSVC std::wstring: 8 characters inline, else a pointer; size +0x10, capacity +0x18.
PathView ViewPath(const void* str) noexcept {
    PathView v;
    if(!str)return v;
    const auto* k=static_cast<const unsigned char*>(str);
    std::size_t cap=0;
    std::memcpy(&v.n,k+0x10,sizeof(v.n));
    std::memcpy(&cap,k+0x18,sizeof(cap));
    v.s=reinterpret_cast<const wchar_t*>(k);
    if(cap>7)std::memcpy(&v.s,k,sizeof(v.s));
    if(!v.s || v.n>0x1000)v=PathView{};
    return v;
}

template<std::size_t I> std::uintptr_t __fastcall Load(void* thread,const void* path,int kind,int group) {
    const PathView v=ViewPath(path);
    const weaponload::Active active(v.s,v.n);
    if(!probing.load(std::memory_order_relaxed))return nextLoad[I](thread,path,kind,group);
    const LONGLONG outer=childTicks;
    childTicks=0;
    const LONGLONG start=Qpc();
    const std::uintptr_t result=nextLoad[I](thread,path,kind,group);
    const LONGLONG whole=Qpc()-start;
    const LONGLONG own=whole>childTicks ? whole-childTicks : 0;
    childTicks=outer+whole;
    char ext[kExtChars];
    ExtensionOf(v.s ? v.s : L"",v.n,ext);
    AcquireSRWLockExclusive(&workLock);
    buckets.Add(ext,static_cast<std::uint64_t>(own));
    if(v.s)slowest.Add(static_cast<std::uint64_t>(own),v.s,v.n);
    if constexpr(I==0)busy+=whole;            // a command; 1 and 2 are its dependencies, inside it
    ReleaseSRWLockExclusive(&workLock);
    return result;
}
constexpr LoadFn kLoadHooks[]={&Load<0>,&Load<1>,&Load<2>};

bool CallsTo(unsigned site,unsigned target) noexcept {
    const unsigned char* p=image+site;
    if(!Readable(p,5) || p[0]!=0xE8)return false;
    std::int32_t rel;
    std::memcpy(&rel,p+1,4);
    return p+5+rel==image+target;
}
template<class Fn,std::size_t N> int Redirect(const unsigned (&sites)[N],unsigned target,const Fn (&hooks)[N],
                                              Fn (&next)[N]) noexcept {
    int done=0;
    for(std::size_t i=0;i<N;++i) {
        next[i]=reinterpret_cast<Fn>(image+target);
        bool changed=false;
        if(RedirectCall(image+sites[i],image+target,reinterpret_cast<void*>(hooks[i]),changed))++done;
        else Log("LOADTIME call site %#x %s",sites[i],changed ? "half patched" : "not patched (another hook on it)");
    }
    return done;
}

bool InstallKeyFix() noexcept {
    bool read=Matches(kShaderKey,kShaderKeySig,sizeof(kShaderKeySig)) && Matches(kLayoutKey,kLayoutKeySig,sizeof(kLayoutKeySig)) &&
              Matches(kShaderKeyCalls[0]-4,kShaderKeyArg,sizeof(kShaderKeyArg)) &&
              Matches(kShaderKeyCalls[1]-4,kShaderKeyArg,sizeof(kShaderKeyArg)) &&
              Matches(kLayoutKeyCalls[0]-5,kLayoutKeyArgA,sizeof(kLayoutKeyArgA)) &&
              Matches(kLayoutKeyCalls[1]-5,kLayoutKeyArgB,sizeof(kLayoutKeyArgB));
    for(const unsigned s:kShaderKeyCalls)read=read && CallsTo(s,kShaderKey);
    for(const unsigned s:kLayoutKeyCalls)read=read && CallsTo(s,kLayoutKey);
    if(!read){Log("LOADTIME key fix: the shader caches not as read, not fixed");return false;}
    if(At<void*>(image,kRenderer+kDevice)){Log("LOADTIME key fix: the device is made already (the caches hold stock keys), not fixed");return false;}
    keyFix=Redirect(kShaderKeyCalls,kShaderKey,kShaderKeyHooks,nextShaderKey)+
           Redirect(kLayoutKeyCalls,kLayoutKey,kLayoutKeyHooks,nextLayoutKey);
    return keyFix==4;
}

bool InstallProbe() noexcept {
    bool read=Matches(kLoad,kLoadSig,sizeof(kLoadSig)) && Matches(kLoadCalls[0]-3,kLoadArgA,sizeof(kLoadArgA)) &&
              Matches(kLoadCalls[1]-10,kLoadArgB,sizeof(kLoadArgB)) && Matches(kLoadCalls[2]-10,kLoadArgC,sizeof(kLoadArgC));
    for(const unsigned s:kLoadCalls)read=read && CallsTo(s,kLoad);
    if(!read){Log("LOADTIME the resource workers' load not as read: no per-kind times");return false;}
    const int done=Redirect(kLoadCalls,kLoad,kLoadHooks,nextLoad);
    // a site left stock only loses its loads from the totals; a half patch is logged above
    const bool all=done==static_cast<int>(std::size(kLoadCalls));
    weaponload::allSites.store(all);
    probing.store(all && Cfg().loadTimeProbe,std::memory_order_relaxed);
    return all;
}

// ---- the caches line ----
struct CacheCounts { std::size_t vs=0,vsDup=0,ps=0,psDup=0,il=0,ilDup=0,samplers=0; };

// Copies the keys of one cache (the lock held). `out` has room reserved: nothing is allocated under the game's lock.
void CopyKeys(const unsigned char* renderer,std::size_t data,std::size_t count,std::size_t stride,bool layout,
              std::vector<KeyFields>& out,std::size_t& n) noexcept {
    n=At<std::size_t>(renderer,count);
    const auto* entries=At<const unsigned char*>(renderer,data);
    const std::size_t take=n<out.capacity() ? n : out.capacity();
    if(!entries || !take || !Readable(entries,take*stride))return;
    for(std::size_t i=0;i<take;++i)out.push_back(layout ? LayoutFields(entries+i*stride) : ShaderFields(entries+i*stride));
}

CacheCounts ReadCaches() {
    CacheCounts c;
    const unsigned char* renderer=image+kRenderer;
    if(!At<void*>(renderer,kDevice))return c;
    std::vector<KeyFields> vs,ps,il;
    // sized from the counts now, with room for what a loading worker may add before the lock is ours
    vs.reserve(At<std::size_t>(renderer,kVsCount)+256);
    ps.reserve(At<std::size_t>(renderer,kPsCount)+256);
    il.reserve(At<std::size_t>(renderer,kIlCount)+256);
    // the renderer's own lock, as the lookups take it (0x115EE80: lock cmpxchg 0 -> -1, Sleep(1) every 1024 tries)
    auto* lock=reinterpret_cast<volatile LONG*>(image+kRenderer+kCacheLock);
    for(unsigned tries=1;InterlockedCompareExchange(lock,-1,0)!=0;++tries)if(!(tries&1023))Sleep(1);
    CopyKeys(renderer,kVsData,kVsCount,kShaderEntry,false,vs,c.vs);
    CopyKeys(renderer,kPsData,kPsCount,kShaderEntry,false,ps,c.ps);
    CopyKeys(renderer,kIlData,kIlCount,kLayoutEntry,true,il,c.il);
    c.samplers=At<std::size_t>(renderer,kSamplers);
    InterlockedExchange(lock,0);
    c.vsDup=Duplicates(vs);c.psDup=Duplicates(ps);c.ilDup=Duplicates(il);
    return c;
}

// A size read through a pointer global (0: the object not made or not readable).
template<class T> long long SizeVia(std::size_t global,std::size_t offset) noexcept {
    const auto* object=At<const unsigned char*>(image,global);
    if(!object || !Readable(object+offset,sizeof(T)))return -1;
    return static_cast<long long>(At<T>(object,offset));
}

// ---- the process ----
struct Process { ULONGLONG cpu=0,ioRead=0; };
Process ReadProcess() noexcept {
    Process p;
    FILETIME created,exited,kernel,user;
    if(GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user)) {
        const auto ticks=[](const FILETIME& f){ return (static_cast<ULONGLONG>(f.dwHighDateTime)<<32)|f.dwLowDateTime; };
        p.cpu=ticks(kernel)+ticks(user);   // 100 ns
    }
    IO_COUNTERS io{};
    if(GetProcessIoCounters(GetCurrentProcess(),&io))p.ioRead=io.ReadTransferCount;
    return p;
}

// ---- the load's state (game thread) ----
enum class Phase : unsigned char { idle,loading,watching };
Phase phase=Phase::idle;
LONGLONG releasedAt=0,startAt=0,preloadAt=0,pluginAt=0,watchFrom=0,lastFrame=0;
bool fromRelease=false,livePending=false;
unsigned loads=0;
Process processAt;
FirstFrames first;
constexpr double kWatchMs=10000.0;

void ResetWorkers() noexcept {
    AcquireSRWLockExclusive(&workLock);
    buckets=Buckets{};slowest=Slowest{};busy=0;
    ReleaseSRWLockExclusive(&workLock);
}

void LogFirst(const char* cut) noexcept {
    Log("LOADTIME first10s frames=%u worst=%.1f over50=%u over100=%u%s",first.frames,first.worst,first.over50,first.over100,cut);
    phase=Phase::idle;
}

void LogLoad(LONGLONG now) {
    ++loads;
    Log("LOADTIME mission=%d n=%u ms=%.0f from=%s",worldmapui::CurrentMission(),loads,Ms(now-startAt),fromRelease ? "release" : "preload");
    if(fromRelease)Log("LOADTIME stage release-to-preload ms=%.0f",Ms(preloadAt-releasedAt));
    Log("LOADTIME stage preload ms=%.0f (the game's player preload and the plugin's mission start)",Ms(pluginAt-preloadAt));
    Log("LOADTIME stage to-first-frame ms=%.0f",Ms(now-pluginAt));
    Buckets b;Slowest s;LONGLONG work=0;
    AcquireSRWLockExclusive(&workLock);
    b=buckets;s=slowest;work=busy;
    ReleaseSRWLockExclusive(&workLock);
    if(probing.load(std::memory_order_relaxed)) {
        for(const Bucket& k:b.kinds)
            if(k.n)Log("LOADTIME stage worker ext=%s n=%u ms=%.0f",k.ext,k.n,Ms(static_cast<LONGLONG>(k.ticks)));
        Log("LOADTIME stage worker-total n=%u ms=%.0f wall=%.0f",b.Count(),Ms(work),Ms(now-startAt));
        for(const Slow& w:s.top)if(w.ticks)Log("LOADTIME slow %.0f %ls",Ms(static_cast<LONGLONG>(w.ticks)),w.path);
    }
    const Process p=ReadProcess();
    PROCESS_MEMORY_COUNTERS_EX mem{};
    GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem));
    DWORD handles=0;
    GetProcessHandleCount(GetCurrentProcess(),&handles);
    constexpr double kMb=1024.0*1024.0;
    Log("LOADTIME process cpu_ms=%.0f io_read_mb=%.0f private_mb=%.0f handles=%lu",
        static_cast<double>(p.cpu-processAt.cpu)/1e4,static_cast<double>(p.ioRead-processAt.ioRead)/kMb,mem.PrivateUsage/kMb,handles);
    const CacheCounts c=ReadCaches();
    const long long bankCache=Readable(image+kBankCacheSize,8) ? static_cast<long long>(At<std::size_t>(image,kBankCacheSize)) : -1;
    const long long inFlight=Readable(image+kInFlightSize,8) ? static_cast<long long>(At<std::size_t>(image,kInFlightSize)) : -1;
    Log("LOADTIME caches vs=%zu vs_dup=%zu ps=%zu ps_dup=%zu il=%zu il_dup=%zu sampler=%zu resmap=%lld inflight=%lld banks=%lld "
        "bankcache=%lld loaders=%lld rmpa=%lld keyfix=%d",c.vs,c.vsDup,c.ps,c.psDup,c.il,c.ilDup,c.samplers,
        SizeVia<std::size_t>(kResourceManager,kResMapSize),inFlight,SizeVia<std::size_t>(kSound,kSoundBanks),bankCache,
        SizeVia<std::int32_t>(kCriLoaders,kLoadersInUse),SizeVia<std::size_t>(kMissionManager,kRmpaCount),keyFix);
}

void Arm(LONGLONG now) noexcept {
    ResetWorkers();
    processAt=ReadProcess();
    startAt=now;
}
}  // namespace

bool Install() noexcept {
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    tickMs=1000.0/static_cast<double>(hz.QuadPart);
    const auto& c=Cfg();
    if(!c.enabled){Log("HOOK loadtime off (Enabled=0)");return false;}
    const bool hd=hdstream::Install();
    const bool fix=c.shaderCacheKeyFix && InstallKeyFix();
    if(c.livePerf)Log("LIVEPERF armed");
    const bool workers=InstallProbe();  // NPC arms need the recursive load scopes even with timings off.
    const bool probe=workers && c.loadTimeProbe;
    Log("HOOK loadtime key fix=%d/4%s probe=%d%s",keyFix,c.shaderCacheKeyFix ? "" : " (ShaderCacheKeyFix=0)",probe ? 1 : 0,
        c.loadTimeProbe ? "" : " (LoadTimeProbe=0)");
    return hd || fix || workers;
}

bool SampleLoad() noexcept {
    const bool enabled=Cfg().loadTimeProbe;
    probing.store(enabled && weaponload::allSites.load(),std::memory_order_relaxed);
    if(!enabled) {
        phase=Phase::idle;
        releasedAt=0;
    }
    return enabled;
}

void SceneReleased() noexcept {
    livePending=false;
    if(!SampleLoad())return;
    const LONGLONG now=Qpc();
    if(phase==Phase::watching)LogFirst(" cut=release");
    phase=Phase::idle;
    releasedAt=now;
    Arm(now);
}

void PreloadEntered() noexcept {
    hdstream::Preload();
    livePending=Cfg().livePerf;
    if(phase==Phase::loading || !SampleLoad())return;
    const LONGLONG now=Qpc();
    if(phase==Phase::watching)LogFirst(" cut=preload");
    fromRelease=releasedAt!=0;
    if(!fromRelease)Arm(now);       // the first mission, a RETRY: the load starts here
    preloadAt=pluginAt=now;
    phase=Phase::loading;
}

void PluginPhasesDone() noexcept {
    if(phase==Phase::loading)pluginAt=Qpc();
}

void Frame() noexcept {
    hdstream::Frame();
    // MissionMgr already says running while the loading screen is up. This is the first
    // actual world frame after preload, including when the timing probe itself is off.
    if(livePending) {
        livePending=false;
        Log("LIVEPERF ready");
    }
    if(phase==Phase::idle)return;
    const LONGLONG now=Qpc();
    if(phase==Phase::loading) {
        LogLoad(now);
        releasedAt=0;
        first=FirstFrames{};
        watchFrom=lastFrame=now;
        phase=Phase::watching;
        return;
    }
    first.Add(Ms(now-lastFrame));
    lastFrame=now;
    if(Ms(now-watchFrom)>=kWatchMs)LogFirst("");
}
}  // namespace crew::loadtime
