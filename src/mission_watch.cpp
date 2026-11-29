#include "mission_watch.h"
#include "crash_dump.h"
#include "plugin_log.h"
#include "world.h"
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace crew {
namespace {
std::atomic<const char*> phase{nullptr};
std::atomic<ULONGLONG> phaseAt{0};
std::atomic<DWORD> phaseThread{0};
ULONGLONG lastAt=0;   // the game thread's own: the previous phase's start, for the logged step time
INIT_ONCE watchOnce=INIT_ONCE_STATIC_INIT;
// tests/mission_watch_test.cpp shortens these.
ULONGLONG stuckMs=kMissionPhaseStuckMs,dumpMs=kMissionPhaseDumpMs,stackMs=kMissionPhaseStackMs;
DWORD pollMs=1000;

// Resolved when the watchdog starts, nothing stuck yet: a game thread stuck holding the loader lock would otherwise
// stop the watchdog in LoadLibrary before it wrote anything. This is crash_dump.cpp's serialized service, not the
// raw dbghelp pointer: a hang and a crash must never execute MiniDumpWriteDump concurrently.
MiniDumpWriteDumpFn writeDump=nullptr;
wchar_t dumpPath[MAX_PATH]{};

// The modules a sampled stack names (EDF+0x...: the vanilla-code index's RVAs), their ranges taken when the watchdog
// starts: a sample never asks the loader (a game thread stuck holding the loader lock would stop the watchdog there).
struct ModuleRange { const char* name; std::uintptr_t base,end; };
ModuleRange modules[]={{"EDF",0,0},{"EDF6",0,0},{"VC",0,0},{"ntdll",0,0},{"KERNELBASE",0,0},{"kernel32",0,0},{"ucrtbase",0,0}};
void TakeRange(ModuleRange& m,HMODULE h) noexcept {
    if(!h)return;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(h);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const unsigned char*>(h)+dos->e_lfanew);
    m.base=reinterpret_cast<std::uintptr_t>(h);
    m.end=m.base+nt->OptionalHeader.SizeOfImage;
}
void TakeRanges() noexcept {
    HMODULE self=nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&TakeRanges),&self);
    const HMODULE handles[]={GetModuleHandleW(L"EDF.dll"),GetModuleHandleW(nullptr),self,GetModuleHandleW(L"ntdll.dll"),
                             GetModuleHandleW(L"KERNELBASE.dll"),GetModuleHandleW(L"kernel32.dll"),GetModuleHandleW(L"ucrtbase.dll")};
    static_assert(std::size(handles)==std::size(modules));
    for(std::size_t i=0;i<std::size(modules);++i)TakeRange(modules[i],handles[i]);
}
const ModuleRange* RangeOf(std::uintptr_t at) noexcept {
    for(const auto& m:modules)if(m.base && at>=m.base && at<m.end)return &m;
    return nullptr;
}
// Whether `at` (in a module's image) follows a call: E8 rel32, FF 15 [rip], FF /2 by register or [reg+disp8].
bool AfterCall(const ModuleRange& m,std::uintptr_t at) noexcept {
    if(at<m.base+6)return false;
    const auto* p=reinterpret_cast<const unsigned char*>(at);
    if(p[-5]==0xE8 || (p[-6]==0xFF && p[-5]==0x15))return true;
    if(p[-2]==0xFF && (p[-1]&0xF8)==0xD0)return true;                       // call reg
    if(p[-3]==0x41 && p[-2]==0xFF && (p[-1]&0xF8)==0xD0)return true;        // call r8..r15
    if(p[-3]==0xFF && (p[-2]&0xF8)==0x50)return true;                       // call [reg+disp8]
    return p[-6]==0xFF && (p[-5]&0xF8)==0x90;                               // call [reg+disp32]
}
// The game thread's stack sampled once: suspended only while its context and the top of its stack are copied (no
// lock, no heap, no log under the suspension: it may hold any of them), then resumed; the copy's return addresses into
// the modules above (each after a call instruction: a scan, not an unwind) logged after it. Several samples of one
// long phase (kMissionPhaseStackMs apart) show where it waits or loops: the live record #385's long phases lacked.
void LogStack(const char* stuck,ULONGLONG age,DWORD thread) noexcept {
    if(!thread || thread==GetCurrentThreadId())return;
    const HANDLE t=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_INFORMATION,FALSE,thread);
    if(!t){Log("MISSION phase %s stack after %llu s: thread %lu not opened (error %lu)",stuck,age/1000,thread,GetLastError());return;}
    static std::uintptr_t copy[4096];   // 32 KB from rsp up: the watchdog thread's alone
    CONTEXT c{};
    c.ContextFlags=CONTEXT_CONTROL|CONTEXT_INTEGER;
    std::size_t words=0;
    bool got=false;
    if(SuspendThread(t)!=static_cast<DWORD>(-1)) {
        got=GetThreadContext(t,&c)!=FALSE;
        MEMORY_BASIC_INFORMATION region{};
        if(got && VirtualQuery(reinterpret_cast<const void*>(c.Rsp),&region,sizeof(region)) && region.State==MEM_COMMIT) {
            const std::uintptr_t end=reinterpret_cast<std::uintptr_t>(region.BaseAddress)+region.RegionSize;
            words=(end-c.Rsp)/sizeof(std::uintptr_t);
            if(words>std::size(copy))words=std::size(copy);
            std::memcpy(copy,reinterpret_cast<const void*>(c.Rsp),words*sizeof(std::uintptr_t));
        }
        ResumeThread(t);
    }
    CloseHandle(t);
    if(!got){Log("MISSION phase %s stack after %llu s: thread %lu's context not read",stuck,age/1000,thread);return;}
    char text[900];
    int used=0;
    const auto put=[&](std::uintptr_t at) noexcept {
        const ModuleRange* m=RangeOf(at);
        const int n=m ? _snprintf_s(text+used,sizeof(text)-used,_TRUNCATE," %s+0x%llX",m->name,static_cast<unsigned long long>(at-m->base))
                      : _snprintf_s(text+used,sizeof(text)-used,_TRUNCATE," 0x%llX",static_cast<unsigned long long>(at));
        if(n>0)used+=n;
    };
    put(c.Rip);
    int frames=0;
    for(std::size_t i=0;i<words && frames<kMissionStackFrames && used<static_cast<int>(sizeof(text))-40;++i) {
        const ModuleRange* m=RangeOf(copy[i]);
        if(!m || !AfterCall(*m,copy[i]))continue;
        put(copy[i]);
        ++frames;
    }
    Log("MISSION phase %s stack after %llu s (thread %lu, rip then %d return addresses from rsp up):%s",stuck,age/1000,thread,frames,text);
}

// <this DLL's folder>\EDF6VehicleCrew.hang.dmp: Mods\Plugins, where the installer's "send the logs" looks.
bool DumpPath(wchar_t* out,std::size_t capacity) noexcept {
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&DumpPath),&self))return false;
    const DWORD n=GetModuleFileNameW(self,out,static_cast<DWORD>(capacity));
    wchar_t* slash=n && n<capacity ? wcsrchr(out,L'\\') : nullptr;
    return slash && (*++slash=0,wcscat_s(out,capacity,L"EDF6VehicleCrew.hang.dmp")==0);
}

// The process's threads and stacks, and the memory they point at: enough for where each one waits, not a full dump.
void WriteHangDump(const char* stuck) noexcept {
    if(!writeDump || !dumpPath[0]){Log("MISSION stuck dump: not written (no dbghelp MiniDumpWriteDump or no path)");return;}
    const HANDLE file=CreateFileW(dumpPath,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE){Log("MISSION stuck dump: %ls not written (error %lu)",dumpPath,GetLastError());return;}
    const BOOL ok=writeDump(GetCurrentProcess(),GetCurrentProcessId(),file,kDumpType,nullptr,nullptr,nullptr);
    const DWORD error=ok ? 0 : GetLastError();
    LARGE_INTEGER size{};
    GetFileSizeEx(file,&size);
    CloseHandle(file);
    if(ok)Log("MISSION stuck dump: %ls, %lld KB (phase %s; every thread's stack)",dumpPath,size.QuadPart>>10,stuck);
    else Log("MISSION stuck dump: MiniDumpWriteDump failed (error %lu)",error);
}

DWORD WINAPI Watch(void*) noexcept {
    const char* seen=nullptr;   // the phase (and its start) this loop last looked at
    ULONGLONG seenAt=0;
    bool logged=false,dumped=false;
    ULONGLONG nextStack=0;   // the age of the seen phase's next stack sample
    for(;;) {
        Sleep(pollMs);
        const char* now=phase.load();
        const ULONGLONG at=phaseAt.load();
        if(now!=seen || at!=seenAt) {
            // A new phase (or none): the one reported stuck, if it was, ended.
            if(logged)Log("MISSION phase %s ended after %llu s",seen,((now ? at : GetTickCount64())-seenAt)/1000);
            seen=now;seenAt=at;logged=false;nextStack=stackMs;
        }
        if(!now)continue;
        const ULONGLONG age=GetTickCount64()-at;
        if(age>=nextStack && nextStack<=stackMs*kMissionStackSamples) {
            nextStack+=stackMs;
            LogStack(now,age,phaseThread.load());
        }
        if(!logged && age>=stuckMs) {
            logged=true;
            Log("MISSION phase %s still running after %llu s (game thread %lu)",now,age/1000,phaseThread.load());
            LogMemory("stuck mission phase");
        }
        if(logged && !dumped && age>=dumpMs) {
            dumped=true;
            Log("MISSION phase %s: writing a dump after %llu s",now,age/1000);
            WriteHangDump(now);
        }
    }
}

BOOL CALLBACK StartWatch(PINIT_ONCE,void*,void**) noexcept {
    writeDump=MiniDumpWriter();
    TakeRanges();
    if(!DumpPath(dumpPath,std::size(dumpPath)))dumpPath[0]=0;
    const HANDLE t=CreateThread(nullptr,0,&Watch,nullptr,0,nullptr);
    if(t)CloseHandle(t);
    return TRUE;
}
}  // namespace

void WatchMissionPhase(const char* next) noexcept {
    InitOnceExecuteOnce(&watchOnce,&StartWatch,nullptr,nullptr);
    const ULONGLONG now=GetTickCount64();
    const char* previous=phase.load();
    if(next)Log("MISSION phase %s (%s %llu ms)",next,previous ? previous : "since none",previous ? now-lastAt : 0ull);
    else if(previous)Log("MISSION phases done (%s %llu ms)",previous,now-lastAt);
    lastAt=now;
    phaseThread.store(GetCurrentThreadId());
    phaseAt.store(now);
    phase.store(next);
}
}  // namespace crew
