// The plugin's own crash dump: src/crash_dump.h says what it catches and what it cannot.
#include "crash_dump.h"
#include "log.h"
#include "edf/patch.h"
#include <Psapi.h>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace crew {
void Log(const char* format,...) noexcept;
// A direct append of already formatted text (plugin.cpp): no normal logging/CRT formatting locks. It is called only
// after the dump attempt, so diagnostic output can never prevent the primary crash evidence from being produced.
void CrashLog(const char* text,std::size_t size) noexcept;

namespace {
INIT_ONCE writerOnce=INIT_ONCE_STATIC_INIT;
MiniDumpWriteDumpFn writer=nullptr;
INIT_ONCE serviceOnce=INIT_ONCE_STATIC_INIT;

BOOL CALLBACK ResolveWriter(PINIT_ONCE,void*,void**) noexcept {
    if(const HMODULE dbghelp=LoadLibraryExW(L"dbghelp.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32))writer=reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp,"MiniDumpWriteDump"));
    return TRUE;
}

// The crash being written: the first thread to get here owns it; any other crashing thread waits for the dump (the
// process is not torn down under it) and goes on to the next filter, so one process writes one dump.
struct Request {
    const char* kind=nullptr;
    EXCEPTION_POINTERS* ep=nullptr;
    DWORD thread=0;
};
Request request;
std::atomic<DWORD> owner{0};
HANDLE go=nullptr,done=nullptr;   // the dumping thread's start, and the dump's end (manual reset: every waiter)
DWORD dumperId=0;
// ExitProcess can remove the dump worker before a DLL's final D3D release
// faults. Its event can then never arrive. Keep its real handle (like the
// service events, for process lifetime) and wait for either outcome.
HANDLE dumpWorker=nullptr;
DWORD WaitForDump(HANDLE event,DWORD timeout) noexcept {
    const HANDLE objects[]={event,dumpWorker};
    return WaitForMultipleObjects(2,objects,FALSE,timeout);
}
HANDLE hangGo=nullptr,hangDone=nullptr;
// Only ordinary dump submitters take this lock. The crash path and worker never acquire it, even if a watchdog
// itself faults while submitting a hang dump. The submitter waits until completion, keeping these pointers alive.
SRWLOCK hangSubmitLock=SRWLOCK_INIT;
struct HangRequest {
    HANDLE process=nullptr,file=nullptr;
    DWORD pid=0;
    MINIDUMP_TYPE type=MiniDumpNormal;
    PMINIDUMP_EXCEPTION_INFORMATION exception=nullptr;
    PMINIDUMP_USER_STREAM_INFORMATION streams=nullptr;
    PMINIDUMP_CALLBACK_INFORMATION callback=nullptr;
    BOOL result=FALSE;
    DWORD error=0;
} hangRequest;
BOOL WINAPI SerializedWrite(HANDLE,DWORD,HANDLE,MINIDUMP_TYPE,PMINIDUMP_EXCEPTION_INFORMATION,
                             PMINIDUMP_USER_STREAM_INFORMATION,PMINIDUMP_CALLBACK_INFORMATION) noexcept;
// The dump of a crash in a big game takes a few seconds; a dumping thread that never ends (the crashed thread held a
// lock it needs) lets the crash go on to Windows after this.
constexpr DWORD kDumpWaitMs=60000;
wchar_t dumpPath[MAX_PATH]{};
std::atomic<bool> installed{false};
// EDF6AutoTurret's log flush (common/log.h kCrashFlush), looked up at installation and at each mission start (the
// plugins load in either order), never while crashing. The module is pinned: the pointer stays good to the end.
std::atomic<edf::logfile::CrashFlushFn> peerFlush{nullptr};

void FindLogPeer() noexcept {
    if(peerFlush.load())return;
    HMODULE peer=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN,edf::logfile::kCrashFlushDll,&peer))return;
    const auto flush=reinterpret_cast<edf::logfile::CrashFlushFn>(GetProcAddress(peer,edf::logfile::kCrashFlush));
    if(!flush)return;
    peerFlush.store(flush);
    Log("CRASHDUMP %ls's buffered log lines are written on a crash too",edf::logfile::kCrashFlushDll);
}

// The filter set before ours (the game exe's CRT filter) or after it (through the redirect): called after the dump.
std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> behind{nullptr};
std::atomic<DWORD> chaining{0};   // the thread calling the filter behind: a filter there that calls ours again ends
bool redirected=false;

// The stack an overflowed thread keeps for its exception: the frame Windows pushes (its CONTEXT, sized by the CPU's
// XSAVE state: 3.4 KB with AVX-512), the dispatch down to UnhandledExceptionFilter and ours (2.4 KB), our wait, and
// before all of them any other module's first-chance vectored handler. Windows' default is only what is left of the
// last pages below the faulting frame: 12-16 KB, 8.7-10.5 KB of it still free at our wait on Windows 11 26200, the
// amount moving from run to run with where the overflow lands in the last frame (the stack's start is randomized).
// When it runs out, the fault there cannot be delivered and Windows ends the process with 0xC0000005 before a dump
// (the signature of crash_dump's occasional CI failure). SetThreadStackGuarantee makes it kOverflowStack: for the
// installing thread and each thread started after the install (OnThreadStart, a TLS callback, so a thread of the exe
// or of this DLL alike), only on 1 MB stacks or more (every CreateThread without STACK_SIZE_PARAM_IS_A_RESERVATION:
// EDF.dll's threads), where it costs 3% of the stack; a smaller stack someone reserved on purpose keeps Windows' default.
constexpr ULONG kOverflowStack=32*1024;
constexpr ULONG_PTR kGuaranteedReserve=1024*1024;
bool GuaranteeStack() noexcept {
    ULONG_PTR low=0,high=0;
    GetCurrentThreadStackLimits(&low,&high);
    if(high-low<kGuaranteedReserve)return false;
    ULONG size=kOverflowStack;
    return SetThreadStackGuarantee(&size)!=FALSE;
}

// A stack overflow's filter behind runs on the dumping thread. The overflowed thread has only the guarantee above
// (and where it has none, what Windows' default leaves), less what ran before our filter. A filter behind ours
// needs far more than our wait: even TerminateProcess(GetCurrentProcess()) first runs RtlReportSilentProcessExit
// (2.7 KB of stack on Windows 11 26200), and the game's are the CRT's, Steam's or an overlay's. Running one there was
// a second, undeliverable access violation: the process ended with 0xC0000005 and no filter behind ran.
// The overflowed thread only waits (SetEvent + WaitForSingleObject: the same depth as its wait for the dump) and
// returns what the filter behind returned; that filter sees the crashed thread's EXCEPTION_POINTERS, which stay valid
// while the thread waits, but runs as the dumping thread.
struct ChainRequest {
    LPTOP_LEVEL_EXCEPTION_FILTER filter=nullptr;
    EXCEPTION_POINTERS* ep=nullptr;
    LONG result=EXCEPTION_CONTINUE_SEARCH;
} chainRequest;
HANDLE chainGo=nullptr,chainDone=nullptr;
SRWLOCK chainLock=SRWLOCK_INIT;   // overflowed threads only: one request in the slot at a time
// The slot's request: the dumping thread takes a pending one (running), or the overflowed thread takes it back
// (cancelled) when the dumping thread did not get to it in kDumpWaitMs, and calls the filter behind itself.
enum : int { kChainIdle, kChainPending, kChainRunning, kChainCancelled };
std::atomic<int> chainState{kChainIdle};

constexpr DWORD kStatusFatalAppExit=0x40000015;              // what abort() reports (STATUS_FATAL_APP_EXIT)
constexpr DWORD kStatusInvalidCrtParameter=0xC0000417;       // STATUS_INVALID_CRUNTIME_PARAMETER

// The module holding `address` and the offset in it, without the loader lock (a crash inside the loader holds it):
// the image's allocation base and its mapped file's name.
void Where(const void* address,wchar_t* name,std::size_t capacity,unsigned long long& offset) noexcept {
    wcscpy_s(name,capacity,L"?");
    offset=reinterpret_cast<std::uintptr_t>(address);
    MEMORY_BASIC_INFORMATION mbi{};
    if(!address || !VirtualQuery(address,&mbi,sizeof(mbi)) || mbi.Type!=MEM_IMAGE)return;
    wchar_t path[MAX_PATH]{};
    const DWORD length=K32GetMappedFileNameW(GetCurrentProcess(),mbi.AllocationBase,path,MAX_PATH);
    if(!length || length>=MAX_PATH)return;
    const wchar_t* slash=wcsrchr(path,L'\\');
    wcscpy_s(name,capacity,slash ? slash+1 : path);
    offset=reinterpret_cast<std::uintptr_t>(address)-reinterpret_cast<std::uintptr_t>(mbi.AllocationBase);
}

// Fixed storage and integer/UTF-16 formatting, without printf/locale/heap locks: any of those may be owned by the
// crashed thread. Truncation affects only the diagnostic line; the dump has already been attempted at this point.
struct CrashLine {
    char text[4096]{};
    std::size_t size=0;
    void Put(char c) noexcept { if(size<sizeof(text))text[size++]=c; }
    CrashLine& Text(const char* s) noexcept { while(*s)Put(*s++);return *this; }
    CrashLine& Wide(const wchar_t* s) noexcept {
        while(*s) {
            unsigned c=*s++;
            if(c>=0xD800 && c<=0xDBFF && *s>=0xDC00 && *s<=0xDFFF)c=0x10000+((c-0xD800)<<10)+(*s++-0xDC00);
            if(c<0x80)Put(static_cast<char>(c));
            else if(c<0x800){Put(static_cast<char>(0xC0|(c>>6)));Put(static_cast<char>(0x80|(c&63)));}
            else {
                if(c>=0x10000){Put(static_cast<char>(0xF0|(c>>18)));Put(static_cast<char>(0x80|((c>>12)&63)));}
                else Put(static_cast<char>(0xE0|(c>>12)));
                Put(static_cast<char>(0x80|((c>>6)&63)));Put(static_cast<char>(0x80|(c&63)));
            }
        }
        return *this;
    }
    CrashLine& Number(unsigned long long value,unsigned base=10,unsigned width=0) noexcept {
        char digits[32];unsigned n=0;
        do { digits[n++]="0123456789ABCDEF"[value%base];value/=base; } while(value);
        while(width>n){Put('0');--width;}
        while(n)Put(digits[--n]);
        return *this;
    }
    CrashLine& Hex(unsigned long long value) noexcept { return Text("0x").Number(value,16); }
};

// The dump itself, on the dumping thread (or the crashed one when that thread could not be started). Dump first:
// even the ordinary logger's first Log call can deadlock when the faulting thread owns its buffer or CRT lock.
void Write() noexcept {
    const MiniDumpWriteDumpFn write=writer;   // resolved during installation; no InitOnce/loader lock here
    bool opened=false,ok=false;
    DWORD error=0;
    LARGE_INTEGER size{};
    if(write && dumpPath[0]) {
        const HANDLE file=CreateFileW(dumpPath,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file!=INVALID_HANDLE_VALUE) {
            opened=true;
            MINIDUMP_EXCEPTION_INFORMATION info{request.thread,request.ep,FALSE};
            ok=SerializedWrite(GetCurrentProcess(),GetCurrentProcessId(),file,kDumpType,request.ep ? &info : nullptr,nullptr,nullptr)!=FALSE;
            error=ok ? 0 : GetLastError();
            GetFileSizeEx(file,&size);
            CloseHandle(file);
        } else error=GetLastError();
    }
    const EXCEPTION_RECORD* record=request.ep ? request.ep->ExceptionRecord : nullptr;
    const DWORD code=record ? record->ExceptionCode : 0;
    wchar_t module[MAX_PATH];
    unsigned long long offset=0;
    Where(record ? record->ExceptionAddress : nullptr,module,std::size(module),offset);
    CrashLine line;
    line.Text("CRASH ").Text(request.kind).Text(": exception ").Number(code,16,8).Text(" at ").Wide(module).Text("+").Hex(offset);
    if(record && code==EXCEPTION_ACCESS_VIOLATION && record->NumberParameters>=2) {
        line.Text(record->ExceptionInformation[0]==0 ? ", reading " : record->ExceptionInformation[0]==8 ? ", executing " : ", writing ")
            .Hex(record->ExceptionInformation[1]);
    }
    line.Text(", thread ").Number(request.thread).Text("; dump ").Wide(dumpPath[0] ? dumpPath : L"(no path)").Text("\r\n");
    if(!write || !dumpPath[0])line.Text("CRASH dump not written: ").Text(write ? "no dump path" : "no dbghelp MiniDumpWriteDump");
    else if(!opened)line.Text("CRASH dump not written: ").Wide(dumpPath).Text(" (error ").Number(error).Text(")");
    else if(ok)line.Text("CRASH dump written: ").Wide(dumpPath).Text(", ").Number(static_cast<unsigned long long>(size.QuadPart)>>10)
        .Text(" KB (exception ").Number(code,16,8).Text(" at ").Wide(module).Text("+").Hex(offset).Text(", thread ").Number(request.thread).Text(")");
    else line.Text("CRASH dump failed: ").Wide(dumpPath).Text(", MiniDumpWriteDump error ").Number(error).Text(" (")
        .Number(static_cast<unsigned long long>(size.QuadPart)>>10).Text(" KB written)");
    line.Text("\r\n");
    CrashLog(line.text,line.size);
    if(const edf::logfile::CrashFlushFn flush=peerFlush.load())flush();   // EDF6AutoTurret's buffered lines (log.h)
}

DWORD WINAPI Dumper(void*) noexcept {
    const HANDLE pending[]={go,chainGo,hangGo};   // a pending crash (its dump, then its chain) before the next hang
    for(;;) {
        const DWORD event=WaitForMultipleObjects(3,pending,FALSE,INFINITE);
        if(event==WAIT_OBJECT_0) {
            Write();
            SetEvent(done);
        } else if(event==WAIT_OBJECT_0+1) {
            int expected=kChainPending;
            if(!chainState.compare_exchange_strong(expected,kChainRunning))continue;   // taken back by its thread
            const DWORD me=GetCurrentThreadId();
            chaining.store(me);
            chainRequest.result=chainRequest.filter(chainRequest.ep);
            chaining.store(0);
            chainState.store(kChainIdle);
            SetEvent(chainDone);
        } else if(event==WAIT_OBJECT_0+2) {
            hangRequest.result=SerializedWrite(hangRequest.process,hangRequest.pid,hangRequest.file,hangRequest.type,
                                                hangRequest.exception,hangRequest.streams,hangRequest.callback);
            hangRequest.error=hangRequest.result ? 0 : GetLastError();
            SetEvent(hangDone);
        } else return 0;
    }
}

BOOL CALLBACK StartService(PINIT_ONCE,void*,void**) noexcept {
    if(!writer)return TRUE;
    done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    go=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    hangDone=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    hangGo=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    chainGo=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    chainDone=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    const HANDLE thread=go && done && hangGo && hangDone && chainGo && chainDone ?
        CreateThread(nullptr,0,&Dumper,nullptr,0,&dumperId) : nullptr;
    if(thread)dumpWorker=thread;
    else {
        for(const HANDLE event:{go,done,hangGo,hangDone,chainGo,chainDone})if(event)CloseHandle(event);
        go=done=hangGo=hangDone=chainGo=chainDone=nullptr;
        dumperId=0;
    }
    return TRUE;
}

// The only call into dbghelp lives on the worker. Ordinary callers submit a fixed-slot request and retain their
// file/context until it completes. A crash signals its separate event, so it never waits on an ordinary submitter's
// lock. If dbghelp hangs, the existing crash timeout releases Windows; starting another concurrent call is unsafe.
BOOL WINAPI SerializedWrite(HANDLE process,DWORD pid,HANDLE file,MINIDUMP_TYPE type,PMINIDUMP_EXCEPTION_INFORMATION exception,
                             PMINIDUMP_USER_STREAM_INFORMATION streams,PMINIDUMP_CALLBACK_INFORMATION callback) noexcept {
    if(!writer || !dumperId){SetLastError(ERROR_NOT_READY);return FALSE;}
    if(GetCurrentThreadId()==dumperId)return writer(process,pid,file,type,exception,streams,callback);
    AcquireSRWLockExclusive(&hangSubmitLock);
    hangRequest={process,file,pid,type,exception,streams,callback,FALSE,0};
    const BOOL submitted=SetEvent(hangGo);
    const DWORD wait=submitted ? WaitForDump(hangDone,INFINITE) : WAIT_FAILED;
    const BOOL result=wait==WAIT_OBJECT_0 ? hangRequest.result : FALSE;
    const DWORD error=wait==WAIT_OBJECT_0 ? hangRequest.error : wait==WAIT_OBJECT_0+1 ? ERROR_NOT_READY : GetLastError();
    ReleaseSRWLockExclusive(&hangSubmitLock);
    SetLastError(error);
    return result;
}

// Small on the crashed thread's stack (a stack overflow leaves it little): the dump is written by the dumping thread.
void Capture(const char* kind,EXCEPTION_POINTERS* ep) noexcept {
    const DWORD me=GetCurrentThreadId();
    if(me==dumperId)return;                  // the dumping thread itself crashed
    DWORD expected=0;
    if(!owner.compare_exchange_strong(expected,me)) {
        if(expected!=me && done)WaitForDump(done,kDumpWaitMs);
        return;
    }
    request.kind=kind;request.ep=ep;request.thread=me;
    if(go && SetEvent(go))WaitForDump(done,kDumpWaitMs);
    else {
        Write();
        if(done)SetEvent(done);
    }
}

LONG CallBehind(LPTOP_LEVEL_EXCEPTION_FILTER next,EXCEPTION_POINTERS* ep) noexcept {
    const DWORD me=GetCurrentThreadId();
    chaining.store(me);
    const LONG result=next(ep);
    chaining.store(0);
    return result;
}

// A stack overflow: the filter behind called by the dumping thread (ChainRequest says why), the overflowed thread
// waiting for its answer. Only a dumping thread that is still busy kDumpWaitMs later (a dump that never ends) leaves
// the call to the overflowed thread, as before.
LONG CallBehindElsewhere(LPTOP_LEVEL_EXCEPTION_FILTER next,EXCEPTION_POINTERS* ep) noexcept {
    AcquireSRWLockExclusive(&chainLock);
    chainRequest.filter=next;chainRequest.ep=ep;chainRequest.result=EXCEPTION_CONTINUE_SEARCH;
    chainState.store(kChainPending);
    bool ran=false;
    if(SetEvent(chainGo)) {
        if(WaitForDump(chainDone,kDumpWaitMs)==WAIT_OBJECT_0)ran=true;
        else {
            int expected=kChainPending;
            // Not taken back: the dumping thread is calling it now, as long as that filter takes.
            if(!chainState.compare_exchange_strong(expected,kChainCancelled)) {
                // A dead worker may already have entered the callback. Never
                // invoke it a second time on the overflowing thread.
                const DWORD completed=WaitForDump(chainDone,INFINITE);
                ran=completed==WAIT_OBJECT_0 || completed==WAIT_OBJECT_0+1;
            }
        }
    } else chainState.store(kChainCancelled);
    const LONG result=ran ? chainRequest.result : CallBehind(next,ep);
    ReleaseSRWLockExclusive(&chainLock);
    return result;
}

LONG WINAPI Filter(EXCEPTION_POINTERS* ep) noexcept {
    const DWORD me=GetCurrentThreadId();
    if(chaining.load()==me)return EXCEPTION_CONTINUE_SEARCH;   // the filter behind called ours again
    Capture("unhandled exception",ep);
    const LPTOP_LEVEL_EXCEPTION_FILTER next=behind.load();
    if(!next || next==&Filter)return EXCEPTION_CONTINUE_SEARCH;
    const bool overflow=ep && ep->ExceptionRecord && ep->ExceptionRecord->ExceptionCode==EXCEPTION_STACK_OVERFLOW;
    if(overflow && chainGo && me!=dumperId)return CallBehindElsewhere(next,ep);
    return CallBehind(next,ep);   // any other crash: the filter behind on the crashed thread itself
}

// kernelbase!SetUnhandledExceptionFilter redirected here: a filter set after ours goes behind it, and its caller gets
// back what it would have replaced (the filter behind; never ours, so nothing chains back into it).
LPTOP_LEVEL_EXCEPTION_FILTER WINAPI SetFilterRedirect(LPTOP_LEVEL_EXCEPTION_FILTER filter) noexcept {
    if(filter==&Filter)return behind.load();
    const LPTOP_LEVEL_EXCEPTION_FILTER before=behind.exchange(filter);
    wchar_t caller[MAX_PATH],target[MAX_PATH];
    unsigned long long at=0,to=0;
    Where(_ReturnAddress(),caller,std::size(caller),at);
    Where(reinterpret_cast<const void*>(filter),target,std::size(target),to);
    Log("CRASHDUMP SetUnhandledExceptionFilter(%ls+%#llx) from %ls+%#llx: it runs after the plugin's dump",target,to,caller,at);
    return before;
}

// The first bytes of kernelbase!SetUnhandledExceptionFilter replaced by a jump to SetFilterRedirect (mov rax,imm64;
// jmp rax). The original is never called again, so nothing of it is kept. Not over a jump someone else put there.
// Written by edf::PatchCode, over the bytes read here (claimed for this file in the code owner registry): it may run
// under the loader lock, and the only lock PatchCode takes is the registry's SRW lock, a leaf one (held over its own
// scan, nothing called under it, the conflict sink called after it is let go), so it cannot wait on the loader.
bool Redirect() noexcept {
    const HMODULE kernelbase=GetModuleHandleW(L"kernelbase.dll");
    auto* at=kernelbase ? reinterpret_cast<unsigned char*>(GetProcAddress(kernelbase,"SetUnhandledExceptionFilter")) : nullptr;
    if(!at){Log("CRASHDUMP kernelbase!SetUnhandledExceptionFilter not found: the filter is put back at each mission start");return false;}
    if(at[0]==0xE9 || at[0]==0xEB || at[0]==0xCC || (at[0]==0xFF && at[1]==0x25) || (at[0]==0x48 && at[1]==0xB8)) {
        Log("CRASHDUMP kernelbase!SetUnhandledExceptionFilter already starts with a jump (%02X %02X): left alone, the filter "
            "is put back at each mission start",at[0],at[1]);
        return false;
    }
    unsigned char jump[12]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto target=reinterpret_cast<std::uintptr_t>(&SetFilterRedirect);
    std::memcpy(jump+2,&target,sizeof(target));
    unsigned char stock[sizeof(jump)];
    std::memcpy(stock,at,sizeof(stock));
    if(!edf::PatchCode(at,stock,jump,sizeof(jump))){Log("CRASHDUMP redirect: not written (error %lu)",GetLastError());return false;}
    return true;
}

// abort() / std::terminate(): the CRT raises SIGABRT first (then fast-fails or exits). The context is the handler's
// own, so the dump's stack is raise <- abort <- terminate <- whoever called it.
using SignalHandler=void(__cdecl*)(int);
using SignalFn=SignalHandler(__cdecl*)(int,SignalHandler);
SignalFn ucrtSignal=nullptr;
std::atomic<SignalHandler> ucrtAbortBefore{nullptr},ownAbortBefore{nullptr};

bool Chains(SignalHandler h) noexcept { return h && h!=SIG_DFL && h!=SIG_IGN && h!=SIG_ERR; }

__declspec(noinline) void CaptureHere(const char* kind,DWORD code) noexcept {
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode=code;
    record.ExceptionFlags=EXCEPTION_NONCONTINUABLE;
    record.ExceptionAddress=reinterpret_cast<void*>(context.Rip);
    EXCEPTION_POINTERS ep{&record,&context};
    Capture(kind,&ep);
}

void __cdecl OnUcrtAbort(int signal) {
    CaptureHere("abort() in the game's CRT (ucrtbase)",kStatusFatalAppExit);
    if(const SignalHandler h=ucrtAbortBefore.load();Chains(h))h(signal);
}
void __cdecl OnOwnAbort(int signal) {
    CaptureHere("abort() in the plugin",kStatusFatalAppExit);
    if(const SignalHandler h=ownAbortBefore.load();Chains(h))h(signal);
}

// An invalid CRT parameter: with no handler the CRT fast-fails (_invoke_watson). A handler someone else set decides
// for itself (it may return, and the call then fails with EINVAL: no crash, no dump).
using InvalidParameterFn=void(__cdecl*)(const wchar_t*,const wchar_t*,const wchar_t*,unsigned,std::uintptr_t);
using SetInvalidParameterFn=InvalidParameterFn(__cdecl*)(InvalidParameterFn);
SetInvalidParameterFn ucrtSetInvalid=nullptr;
InvalidParameterFn ucrtWatson=nullptr;
std::atomic<InvalidParameterFn> ucrtInvalidBefore{nullptr};

void __cdecl OnUcrtInvalidParameter(const wchar_t* expression,const wchar_t* function,const wchar_t* file,unsigned line,
                                    std::uintptr_t reserved) {
    if(const InvalidParameterFn h=ucrtInvalidBefore.load()){h(expression,function,file,line,reserved);return;}
    CaptureHere("invalid parameter to the game's CRT (ucrtbase)",kStatusInvalidCrtParameter);
    if(ucrtWatson)ucrtWatson(expression,function,file,line,reserved);
    __fastfail(FAST_FAIL_INVALID_ARG);
}
void __cdecl OnOwnInvalidParameter(const wchar_t*,const wchar_t*,const wchar_t*,unsigned,std::uintptr_t) {
    CaptureHere("invalid parameter to the plugin's CRT",kStatusInvalidCrtParameter);
    __fastfail(FAST_FAIL_INVALID_ARG);
}

// ucrtbase's SIGABRT handler and invalid parameter handler ours again, the ones found there chained (EOSSDK and
// others call signal() themselves). True when they are ours.
bool ClaimUcrt(bool log) noexcept {
    bool ok=true;
    if(ucrtSignal) {
        const SignalHandler before=ucrtSignal(SIGABRT,&OnUcrtAbort);
        if(before!=&OnUcrtAbort) {
            if(before!=SIG_ERR)ucrtAbortBefore.store(before);
            if(log && Chains(before))Log("CRASHDUMP ucrtbase's SIGABRT handler had been replaced (%p): chained after ours",
                                         reinterpret_cast<void*>(before));
            ok=before!=SIG_ERR;
        }
    } else ok=false;
    if(ucrtSetInvalid) {
        const InvalidParameterFn before=ucrtSetInvalid(&OnUcrtInvalidParameter);
        if(before!=&OnUcrtInvalidParameter) {
            ucrtInvalidBefore.store(before);
            if(log && before)Log("CRASHDUMP ucrtbase's invalid parameter handler had been replaced (%p): it decides first",
                                 reinterpret_cast<void*>(before));
        }
    } else ok=false;
    return ok;
}

// <folder>\<exe name>.<pid>.plugin.dmp
bool MakePath(const wchar_t* folder) noexcept {
    wchar_t dir[MAX_PATH];
    if(folder)wcscpy_s(dir,folder);
    else {
        const DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",dir,MAX_PATH);
        if(!n || n>=MAX_PATH-16)return false;
        wcscat_s(dir,L"\\CrashDumps");
    }
    CreateDirectoryW(dir,nullptr);   // there already, or made now; a failure shows when the dump is created
    wchar_t exe[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,exe,MAX_PATH);
    if(!n || n>=MAX_PATH)return false;
    const wchar_t* name=wcsrchr(exe,L'\\');
    name=name ? name+1 : exe;
    return swprintf_s(dumpPath,L"%ls\\%ls.%lu.plugin.dmp",dir,name,GetCurrentProcessId())>0;
}
}  // namespace

MiniDumpWriteDumpFn MiniDumpWriter() noexcept {
    InitOnceExecuteOnce(&writerOnce,&ResolveWriter,nullptr,nullptr);
    InitOnceExecuteOnce(&serviceOnce,&StartService,nullptr,nullptr);
    return writer && dumperId ? &SerializedWrite : nullptr;
}

bool InstallCrashDump(const wchar_t* folder) noexcept {
    if(installed.exchange(true))return true;
    const bool path=MakePath(folder);
    const bool dbghelp=MiniDumpWriter()!=nullptr;   // now, nothing crashed yet
    behind.store(SetUnhandledExceptionFilter(&Filter));
    redirected=Redirect();
    // The game's CRT (EDF.dll, EDF6.exe and most modules use ucrtbase.dll) and the plugin's own static one.
    if(const HMODULE ucrt=GetModuleHandleW(L"ucrtbase.dll")) {
        ucrtSignal=reinterpret_cast<SignalFn>(GetProcAddress(ucrt,"signal"));
        ucrtSetInvalid=reinterpret_cast<SetInvalidParameterFn>(GetProcAddress(ucrt,"_set_invalid_parameter_handler"));
        ucrtWatson=reinterpret_cast<InvalidParameterFn>(GetProcAddress(ucrt,"_invoke_watson"));
    }
    const bool ucrt=ClaimUcrt(true);
    FindLogPeer();
    ownAbortBefore.store(std::signal(SIGABRT,&OnOwnAbort));
    _set_invalid_parameter_handler(&OnOwnInvalidParameter);
    // This thread's; the threads started from now on get theirs in OnThreadStart (installed is already set). Threads
    // already running keep Windows' default: only a thread itself can set its guarantee.
    const bool guaranteed=GuaranteeStack();
    Log("CRASHDUMP installed: %ls (dbghelp %d, dumping thread %d, filter kept first %s, ucrtbase abort/invalid parameter %d, "
        "stack overflow guarantee %lu KB on this thread %d)",path ? dumpPath : L"(no path)",dbghelp,go!=nullptr,
        redirected ? "by redirect" : "at each mission start",ucrt,kOverflowStack>>10,guaranteed);
    return path && dbghelp;
}

// Each thread started after the install: its stack overflow guarantee (GuaranteeStack), set on the thread itself.
// The first one set is logged, once a process, with where the thread starts: the TLS callback running in the game
// (EDF6VehicleCrew.dll loaded by EDFModLoader, DisableThreadLibraryCalls) is seen in a tester's log. Not a
// "CRASHDUMP installed" line (tools/testhub.py _INSTALLED). The loader lock is held here: Where and Log take only
// their own locks and the loader's (held already); the log writer thread never waits on the loader.
std::atomic<bool> threadGuaranteeLogged{false};
void NTAPI OnThreadStart(void*,DWORD reason,void*) noexcept {
    if(reason!=DLL_THREAD_ATTACH || !installed.load() || !GuaranteeStack())return;
    if(threadGuaranteeLogged.exchange(true))return;
    using QueryThreadFn=LONG(NTAPI*)(HANDLE,ULONG,void*,ULONG,ULONG*);
    void* start=nullptr;
    const auto query=reinterpret_cast<QueryThreadFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationThread"));
    if(query)query(GetCurrentThread(),9,&start,sizeof(start),nullptr);   // 9: ThreadQuerySetWin32StartAddress
    wchar_t module[MAX_PATH];
    unsigned long long offset=0;
    Where(start,module,std::size(module),offset);
    Log("CRASHDUMP stack overflow guarantee %lu KB set by the TLS callback on a thread started after the install "
        "(thread %lu, start %ls+%#llx); logged for the first such thread only",
        kOverflowStack>>10,GetCurrentThreadId(),module,offset);
}

void CheckCrashFilter() noexcept {
    if(!installed.load())return;
    if(!redirected) {
        const LPTOP_LEVEL_EXCEPTION_FILTER before=SetUnhandledExceptionFilter(&Filter);
        if(before!=&Filter) {
            behind.store(before);
            wchar_t module[MAX_PATH];
            unsigned long long offset=0;
            Where(reinterpret_cast<const void*>(before),module,std::size(module),offset);
            Log("CRASHDUMP the top-level filter had been replaced by %ls+%#llx: ours first again, that one after it",module,offset);
        }
    }
    ClaimUcrt(true);
    FindLogPeer();
}
}  // namespace crew

// The TLS callback of the module crash_dump.cpp is linked into (EDF6VehicleCrew.dll, or a test's exe): the loader
// calls it on every thread start, DisableThreadLibraryCalls or not (the module has static TLS).
#pragma comment(linker,"/INCLUDE:_tls_used")
#pragma comment(linker,"/INCLUDE:crewCrashStackTls")
#pragma section(".CRT$XLF",long,read)
extern "C" __declspec(allocate(".CRT$XLF")) const PIMAGE_TLS_CALLBACK crewCrashStackTls=&crew::OnThreadStart;
