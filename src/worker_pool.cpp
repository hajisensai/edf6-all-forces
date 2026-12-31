// The fork-join pool (src/worker_pool.h has the contract).
#include "worker_pool.h"
#include "step_ab_wait.h"
#include <atomic>
#include <cwchar>
#include <immintrin.h>
#pragma comment(lib,"synchronization.lib")

namespace crew::workers {
namespace {
constexpr int kMostWorkers=8;
constexpr std::uint32_t kRunPiece=2;     // indices a thread takes at a time: soldiers cost unevenly, so small pieces
constexpr int kLanes=static_cast<int>(Lane::Count);
constexpr int kSlots=4;                  // batches of one lane at the same time; one more runs on its caller alone
constexpr int kHelpers[kLanes]={3,6,2};
constexpr int kSpin=400;                 // pauses before the caller sleeps for the last pieces (about 10-20 us)

// Slots are static: a worker may look at one whose batch ended long ago, and learns that from the gate alone.
#pragma warning(push)
#pragma warning(disable:4324)   // padded on purpose: two batches share no cache line
struct alignas(64) Batch {
    // The high bit closes admission. Bits 8..15 are unused permits, bits 0..7 the workers inside.
    static constexpr unsigned closed=1u<<31,permit=1u<<8,active=permit-1;
    std::atomic<unsigned> gate{closed};
    std::atomic<bool> owned{false};           // a caller has the slot
    std::atomic<std::uint64_t> next{0};       // the next index not taken
    std::atomic<std::uint64_t> count{0};      // atomic: Waiting reads it before admission
    std::uint32_t grain=1;
    TaskFn each=nullptr;                      // Run
    RangeFn range=nullptr;                    // ParallelFor
    void* ctx=nullptr;
    unsigned mxcsr=0;
    std::atomic<int> faults{0};
    std::atomic<bool> faultTaken{false};
    Fault first{};

    bool Waiting() const noexcept {
        const auto value=gate.load();
        return !(value&closed) && value>=permit && next.load()<count.load();
    }
    bool Enter() noexcept {
        auto value=gate.load();
        while(!(value&closed) && value>=permit) {
            if(gate.compare_exchange_weak(value,value-permit+1))return true;
        }
        return false;
    }
    // back: the worker goes to a higher lane, another may take its place.
    void Leave(bool back) noexcept {
        auto value=gate.load();
        unsigned to;
        do to=value-1+(back && !(value&closed) ? permit : 0);
        while(!gate.compare_exchange_weak(value,to));
        if((to&(closed|active))==closed)WakeByAddressSingle(&gate);
    }
    // Every index has been taken: no one else in, then the ones inside out.
    void Close() noexcept {
        auto value=gate.fetch_or(closed)|closed;
        if(value&active)for(int i=0;i<kSpin && (value&active);++i){_mm_pause();value=gate.load();}
        while(value&active) {
            WaitOnAddress(&gate,&value,sizeof value,INFINITE);
            value=gate.load();
        }
    }
};
#pragma warning(pop)

Batch batches[kLanes][kSlots];
// Idle workers. A worker counts itself, looks at the batches once more and sleeps; a caller opens its batch, then takes
// workers off the count and posts one credit for each. Taking oneself off again fails only when a credit is coming.
std::atomic<int> idle{0};
HANDLE wake=nullptr;
HANDLE threads[kMostWorkers]{};
std::atomic<int> made{0};                 // workers running
SRWLOCK makeLock=SRWLOCK_INIT;
std::atomic<bool> quit{false};
std::atomic<int> limit{0};
std::atomic<DumpWriter> writer{nullptr};
std::atomic<MINIDUMP_TYPE> dumpType{MiniDumpNormal};
std::atomic<bool> dumpedOnce{false};
thread_local bool inside=false;           // this thread runs a body

bool TakeIdle() noexcept {
    int n=idle.load();
    while(n>0)if(idle.compare_exchange_weak(n,n-1))return true;
    return false;
}
bool WaitingAbove(int lane) noexcept {
    for(int l=0;l<lane;++l)for(const auto& b:batches[l])if(b.Waiting())return true;
    return false;
}

int Workers() noexcept {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    int n=static_cast<int>(si.dwNumberOfProcessors)-1;
    if(n>kMostWorkers)n=kMostWorkers;
    if(n<0)n=0;
    const int cap=limit.load();
    if(cap>0 && n>cap-1)n=cap-1;
    return n;
}

void Dump(EXCEPTION_POINTERS* ep,Fault& fault) noexcept {
    const DumpWriter write=writer.load();
    if(!write || dumpedOnce.exchange(true))return;
    wchar_t dir[MAX_PATH];
    const DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",dir,MAX_PATH);
    if(!n || n>=MAX_PATH-16)return;
    wcscat_s(dir,L"\\CrashDumps");
    CreateDirectoryW(dir,nullptr);
    wchar_t exe[MAX_PATH];
    const DWORD e=GetModuleFileNameW(nullptr,exe,MAX_PATH);
    if(!e || e>=MAX_PATH)return;
    const wchar_t* name=wcsrchr(exe,L'\\');
    name=name ? name+1 : exe;
    wchar_t path[MAX_PATH];
    if(swprintf_s(path,L"%ls\\%ls.%lu.npcmt.dmp",dir,name,GetCurrentProcessId())<=0)return;
    const HANDLE file=CreateFileW(path,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return;
    MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(),ep,FALSE};
    write(GetCurrentProcess(),GetCurrentProcessId(),file,dumpType.load(),&info,nullptr,nullptr);
    CloseHandle(file);
    fault.dumped=true;
}

// The fault's facts kept (the first one's in full) before the stack unwinds; the piece is then abandoned.
int Caught(EXCEPTION_POINTERS* ep,Batch& b,std::uint64_t index) noexcept {
    b.faults.fetch_add(1);
    if(!b.faultTaken.exchange(true)) {
        b.first.code=ep->ExceptionRecord->ExceptionCode;
        b.first.address=ep->ExceptionRecord->ExceptionAddress;
        b.first.index=static_cast<int>(index);
        b.first.thread=GetCurrentThreadId();
        Dump(ep,b.first);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
void CallEach(Batch& b,std::uint64_t index) noexcept {
    __try {
        b.each(b.ctx,static_cast<int>(index));
    } __except(Caught(GetExceptionInformation(),b,index)) {}
}
void CallRange(Batch& b,std::uint64_t begin,std::uint64_t end) noexcept {
    __try {
        b.range(b.ctx,static_cast<std::uint32_t>(begin),static_cast<std::uint32_t>(end));
    } __except(Caught(GetExceptionInformation(),b,begin)) {}
}

// Pieces until none is left (false), or, for a worker of `lane`, until a higher lane waits (true).
bool Drain(Batch& b,int lane) noexcept {
    const auto count=b.count.load(std::memory_order_relaxed);
    const bool outer=inside;
    inside=true;
    bool left=false;
    for(;;) {
        const auto at=b.next.fetch_add(b.grain);
        if(at>=count)break;
        const auto end=at+b.grain<count ? at+b.grain : count;
        if(b.each)for(auto i=at;i<end;++i)CallEach(b,i);
        else CallRange(b,at,end);
        if(lane>0 && WaitingAbove(lane)){left=true;break;}
    }
    inside=outer;
    return left;
}

bool WorkOnce() noexcept {
    for(int lane=0;lane<kLanes;++lane)for(auto& b:batches[lane]) {
        if(!b.Waiting() || !b.Enter())continue;
        // The slot may hold a newer batch by now; admission makes its fields readable either way.
        const unsigned mine=_mm_getcsr();
        _mm_setcsr(b.mxcsr);
        const bool back=Drain(b,lane);
        _mm_setcsr(mine);
        b.Leave(back);
        return true;
    }
    return false;
}

DWORD WINAPI Worker(void*) {
    while(!quit.load()) {
        if(WorkOnce())continue;
        idle.fetch_add(1);
        if(WaitingAbove(kLanes) && TakeIdle())continue;
        WaitForSingleObject(wake,INFINITE);
    }
    return 0;
}

void Make(int want) noexcept {
    if(made.load()>=want)return;
    AcquireSRWLockExclusive(&makeLock);
    if(!wake)wake=CreateSemaphoreW(nullptr,0,0x7FFF,nullptr);
    while(wake && made.load()<want) {
        const HANDLE t=CreateThread(nullptr,256*1024,&Worker,nullptr,0,nullptr);
        if(!t)break;
        threads[made.load()]=t;
        made.fetch_add(1);
    }
    ReleaseSRWLockExclusive(&makeLock);
}

int Dispatch(Lane lane,std::uint32_t count,std::uint32_t grain,TaskFn each,RangeFn range,void* ctx,int helpers,
             Fault* fault) noexcept {
    const int l=static_cast<int>(lane);
    const auto pieces=(static_cast<std::uint64_t>(count)+grain-1)/grain;
    const int most=Workers();
    if(helpers>most)helpers=most;
    if(static_cast<std::uint64_t>(helpers)>pieces-1)helpers=static_cast<int>(pieces-1);
    if(inside)helpers=0;
    if(helpers>0) {
        Make(most);
        if(helpers>made.load())helpers=made.load();
    }
    Batch* b=nullptr;
    if(helpers>0)for(auto& slot:batches[l])if(!slot.owned.load() && !slot.owned.exchange(true)){b=&slot;break;}
    Batch alone;
    if(!b){b=&alone;helpers=0;}
    b->each=each;b->range=range;b->ctx=ctx;b->grain=grain;b->mxcsr=_mm_getcsr();
    b->next.store(0);b->count.store(count);
    b->faults.store(0);b->faultTaken.store(false);b->first={};
    if(helpers>0) {
        b->gate.store(static_cast<unsigned>(helpers)*Batch::permit);
        int post=0;
        while(post<helpers && TakeIdle())++post;
        if(post)ReleaseSemaphore(wake,post,nullptr);
    }
    Drain(*b,0);
    if(helpers>0) {
        const stepab::Blocked waiting;
        b->Close();
    }
    const int faulted=b->faults.load();
    if(fault){*fault=b->first;fault->count=faulted;}
    if(b!=&alone)b->owned.store(false);
    return faulted;
}
}  // namespace

void SetDumpWriter(DumpWriter w,MINIDUMP_TYPE type) noexcept { dumpType.store(type);writer.store(w); }
void SetLimit(int n) noexcept { limit.store(n<0 ? 0 : n); }
int Threads() noexcept { return Workers()+1; }

int ParallelFor(Lane lane,std::uint32_t count,std::uint32_t grain,RangeFn body,void* ctx,Fault* fault) noexcept {
    if(fault)*fault={};
    if(!body || !count || lane>=Lane::Count)return 0;
    return Dispatch(lane,count,grain ? grain : 1,nullptr,body,ctx,kHelpers[static_cast<int>(lane)],fault);
}
int Run(TaskFn fn,void* ctx,int count,Fault* fault) noexcept {
    if(fault)*fault={};
    if(!fn || count<=0)return 0;
    return Dispatch(Lane::Sim,static_cast<std::uint32_t>(count),kRunPiece,fn,nullptr,ctx,kMostWorkers,fault);
}

void Shutdown() noexcept {
    AcquireSRWLockExclusive(&makeLock);
    const int n=made.load();
    if(n) {
        quit.store(true);
        ReleaseSemaphore(wake,n,nullptr);
        WaitForMultipleObjects(static_cast<DWORD>(n),threads,TRUE,INFINITE);
        for(int i=0;i<n;++i){CloseHandle(threads[i]);threads[i]=nullptr;}
        made.store(0);
        CloseHandle(wake);wake=nullptr;
        idle.store(0);
        quit.store(false);
    }
    ReleaseSRWLockExclusive(&makeLock);
}
}  // namespace crew::workers
