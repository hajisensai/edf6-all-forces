// What a thread was at while a frame took long: on a processor, ready but without one, or standing in a wait, and in which kind;
// and whether one of the plugin's own workers (Who) can have been what it stood for. A thread of its own asks the kernel every few
// milliseconds (NtQueryInformationThread, one thread a call), so nothing is inferred from both merely having been about at once.
//
// The rule (Holds): the time a frame can owe the workers is the time one of them was at work and the game thread was either in a wait
// (a lock, an event, a page: whichever, a worker may be behind it) or ready with a worker on a processor, or with one whose state is
// not known. A game thread that is ready while no worker runs was kept off by somebody else, and one with no worker at work owes them
// nothing. What a wait outside that is for is not known here.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <initializer_list>

namespace crew::threadwatch {
enum class Is { kRun, kReady, kPage, kLock, kWait, kUnknown };
// KTHREAD_STATE and KWAIT_REASON as the kernel numbers them (the same since Windows 8).
constexpr Is Of(ULONG state,ULONG reason) noexcept {
    switch(state) {
    case 2: return Is::kRun;
    case 1: case 3: case 7: return Is::kReady;   // ready, standby, deferred ready
    case 6: return Is::kPage;                    // its kernel stack paged out
    case 5: break;
    default: return Is::kUnknown;
    }
    switch(reason) {
    case 1: case 2: case 8: case 9: case 18: case 19: case 39: return Is::kPage;            // free page, page in, virtual memory, page out, physical fault
    case 21: case 27: case 28: case 29: case 34: case 35: case 37: return Is::kLock;       // keyed event, resource, push lock, mutexes, alert by thread id (critical sections, SRW)
    case 30: case 31: case 32: case 33: case 38: return Is::kReady;                        // quantum end, dispatch, preempted, yield
    default: return Is::kWait;
    }
}
// Whether the game thread's time can be the workers' (the head of this file). `at`: one is at work; `worker`: Together's.
constexpr bool Holds(bool at,Is game,Is worker) noexcept {
    if(!at || game==Is::kRun)return false;
    return game!=Is::kReady || worker==Is::kRun || worker==Is::kUnknown;
}

// Two workers' states as one's: whichever can hold the game thread most.
constexpr Is Together(Is a,Is b) noexcept {
    for(const Is is:{Is::kRun,Is::kUnknown,Is::kReady,Is::kPage,Is::kLock})if(a==is || b==is)return is;
    return Is::kWait;
}

struct Shares {
    double run=0,ready=0,page=0,lock=0,wait=0,unknown=0;
    void Add(Is is,double ms) noexcept {
        switch(is) {
        case Is::kRun: run+=ms;break;
        case Is::kReady: ready+=ms;break;
        case Is::kPage: page+=ms;break;
        case Is::kLock: lock+=ms;break;
        case Is::kWait: wait+=ms;break;
        default: unknown+=ms;break;
        }
    }
    void Add(const Shares& o) noexcept { run+=o.run;ready+=o.ready;page+=o.page;lock+=o.lock;wait+=o.wait;unknown+=o.unknown; }
};
enum Who { kProps,kGround,kPlace,kPack,kObjects,kWhos };   // the props' builds, the ground's, a real place's heights, a pack's open, the objects probe
// A frame's (ms). `held`: what it can owe the workers; what nobody saw (`unseen`) while one was at work is in it too.
struct Frame {
    Shares game,tick,worker;     // the game thread's, its part inside the props' tick, the workers' (as one's) while at work: together `at`
    double at=0,held=0,unseen=0;
    double tickHeld=0;           // the waits inside the props' tick that are in `held`
    double by[kWhos]{};          // `at` by worker (two at once: in both)
    void Add(const Frame& o) noexcept {
        game.Add(o.game);tick.Add(o.tick);worker.Add(o.worker);at+=o.at;held+=o.held;unseen+=o.unseen;tickHeld+=o.tickHeld;
        for(int i=0;i<kWhos;++i)by[i]+=o.by[i];
    }
};
constexpr double kMostGapMs=25.0;   // two looks further apart say nothing of the time between
struct Look { bool at=false,inTick=false; Is game=Is::kUnknown,worker=Is::kUnknown; unsigned who=0; };   // who: a bit each at work
inline void Account(Frame& f,const Look& l,double ms) noexcept {
    if(ms<=0.0)return;
    if(l.at)f.at+=ms;
    for(int i=0;i<kWhos;++i)if(l.who>>i&1u)f.by[i]+=ms;
    if(ms>kMostGapMs || l.game==Is::kUnknown) {
        f.unseen+=ms;
        if(l.at){f.held+=ms;f.worker.Add(Is::kUnknown,ms);}
        return;
    }
    f.game.Add(l.game,ms);
    if(l.inTick)f.tick.Add(l.game,ms);
    if(l.at)f.worker.Add(l.worker,ms);
    if(!Holds(l.at,l.game,l.worker))return;
    f.held+=ms;
    if(l.inTick && l.game!=Is::kReady)f.tickHeld+=ms;
}

struct Seen { Is is=Is::kUnknown; long priority=0; };
inline Seen Ask(HANDLE thread) noexcept {
    struct Info {   // SYSTEM_THREAD_INFORMATION
        LARGE_INTEGER kernel,user,created;
        ULONG waitTime;
        void* start;
        HANDLE process,id;
        LONG priority,basePriority;
        ULONG switches,state,reason;
    };
    static_assert(sizeof(Info)==0x50);
    using QueryFn=LONG(NTAPI*)(HANDLE,int,void*,ULONG,ULONG*);
    static const QueryFn query=reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationThread")));
    constexpr int kSystemThreadInformation=40;
    Info i{};
    if(!thread || !query || query(thread,kSystemThreadInformation,&i,sizeof i,nullptr)<0)return {};
    return {Of(i.state,i.reason),i.priority};
}

// One game thread watched, and every worker of ours it was told of (Started: a thread that ends with its work; Standing: one that stays
// and says when it is at some). A thread is at work from before its first instruction to its end, so one that has not come to a
// processor yet, or is on its way out, is seen too.
class Watch {
public:
    // Game thread. The watch started (false: no thread, nothing is seen and every frame says so).
    bool Start() noexcept {
        if(thread_)return true;
        const HANDLE self=GetCurrentProcess();
        if(!DuplicateHandle(self,GetCurrentThread(),self,&game_,0,FALSE,DUPLICATE_SAME_ACCESS))return false;
        stop_=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        QueryPerformanceFrequency(&frequency_);
        QueryPerformanceCounter(&last_);
        thread_=stop_ ? CreateThread(nullptr,0,&Entry,this,0,nullptr) : nullptr;
        if(thread_){SetThreadPriority(thread_,THREAD_PRIORITY_TIME_CRITICAL);return true;}   // a few microseconds a look, on time on a busy machine
        if(stop_)CloseHandle(stop_);
        CloseHandle(game_);
        stop_=game_=nullptr;
        return false;
    }
    void Stop() noexcept {
        if(!thread_)return;
        SetEvent(stop_);
        WaitForSingleObject(thread_,INFINITE);
        CloseHandle(thread_);CloseHandle(stop_);CloseHandle(game_);
        thread_=stop_=game_=nullptr;
    }
    bool On() const noexcept { return thread_!=nullptr; }
    void InTick(bool in) noexcept { inTick_.store(in,std::memory_order_relaxed); }
    // The frame that ends now, the next begun.
    Frame Close() noexcept {
        AcquireSRWLockExclusive(&lock_);
        Step(thread_ ? LookAt(Is::kRun) : Look{});   // no watch: not seen
        const Frame f=frame_;
        frame_=Frame{};
        ReleaseSRWLockExclusive(&lock_);
        return f;
    }
    long GamePriority() const noexcept { return gamePriority_.load(std::memory_order_relaxed); }
    long WorkerPriority() const noexcept { return workerPriority_.load(std::memory_order_relaxed); }

    // `thread` is a worker's (just made, best still suspended: MakeWorker) until it ends. Any thread.
    void Started(Who who,HANDLE thread) noexcept { Put(who,thread,nullptr); }
    // The calling thread is a worker for good, at work while `busy` says so.
    void Standing(Who who,const std::atomic<bool>& busy) noexcept { Put(who,GetCurrentThread(),&busy); }
private:
    static constexpr DWORD kEveryMs=4;
    static constexpr int kMostWorkers=64;
    struct Worker { HANDLE thread=nullptr; Who who=kProps; const std::atomic<bool>* busy=nullptr; };
    void Put(Who who,HANDLE thread,const std::atomic<bool>* busy) noexcept {
        const HANDLE self=GetCurrentProcess();
        HANDLE h=nullptr;
        const bool mine=DuplicateHandle(self,thread,self,&h,0,FALSE,DUPLICATE_SAME_ACCESS)!=FALSE;
        AcquireSRWLockExclusive(&lock_);
        Sweep();
        if(mine && workers_<kMostWorkers)worker_[workers_++]={h,who,busy};
        else {lost_=true;if(mine)CloseHandle(h);}
        ReleaseSRWLockExclusive(&lock_);
    }
    void Sweep() noexcept {   // those that ended
        int n=0;
        for(int i=0;i<workers_;++i) {
            if(WaitForSingleObject(worker_[i].thread,0)==WAIT_OBJECT_0)CloseHandle(worker_[i].thread);
            else worker_[n++]=worker_[i];
        }
        workers_=n;
    }
    Look LookAt(Is game) noexcept {
        Sweep();
        // One that could not be put on the list may be at work for ever: nothing is said to be free of it.
        Look l{lost_,inTick_.load(std::memory_order_relaxed),game,lost_ ? Is::kUnknown : Is::kWait,0};
        for(int i=0;i<workers_;++i) {
            const Worker& w=worker_[i];
            if(w.busy && !w.busy->load(std::memory_order_acquire))continue;
            const Seen seen=Ask(w.thread);
            l.at=true;
            l.who|=1u<<w.who;
            l.worker=Together(l.worker,seen.is);
            if(w.who==kProps)workerPriority_.store(seen.priority,std::memory_order_relaxed);
        }
        return l;
    }
    void Step(const Look& l) noexcept {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        Account(frame_,l,frequency_.QuadPart ? static_cast<double>(now.QuadPart-last_.QuadPart)*1000.0/static_cast<double>(frequency_.QuadPart) : 0.0);
        last_=now;
    }
    void LookOnce() noexcept {
        AcquireSRWLockExclusive(&lock_);
        const Seen game=Ask(game_);
        gamePriority_.store(game.priority,std::memory_order_relaxed);
        Step(LookAt(game.is));
        ReleaseSRWLockExclusive(&lock_);
    }
    static DWORD WINAPI Entry(void* self) {
        Watch& w=*static_cast<Watch*>(self);
        while(WaitForSingleObject(w.stop_,kEveryMs)==WAIT_TIMEOUT)w.LookOnce();
        return 0;
    }
    SRWLOCK lock_=SRWLOCK_INIT;   // frame_, last_, worker_, workers_, lost_
    Frame frame_{};
    LARGE_INTEGER last_{},frequency_{};
    HANDLE game_=nullptr,thread_=nullptr,stop_=nullptr;
    Worker worker_[kMostWorkers]{};
    int workers_=0;
    bool lost_=false;
    std::atomic<bool> inTick_{false};
    std::atomic<long> gamePriority_{0},workerPriority_{0};
};
inline Watch watch;   // the plugin's one: the game thread and all of its workers (started while the props' probe runs)

// A worker made and on the watch's list before its first instruction. Null: not made.
inline HANDLE MakeWorker(Watch& w,Who who,LPTHREAD_START_ROUTINE run,void* arg) noexcept {
    const HANDLE t=CreateThread(nullptr,0,run,arg,CREATE_SUSPENDED,nullptr);
    if(!t)return nullptr;
    w.Started(who,t);
    ResumeThread(t);
    return t;
}
}  // namespace crew::threadwatch
