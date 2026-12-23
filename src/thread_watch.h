// What a thread was at while a frame took long: on a processor, ready but without one, or standing in a wait, and in which kind;
// and whether another thread (the props' build worker) can have been what it stood for. A thread of its own asks the kernel every few
// milliseconds (NtQueryInformationThread, one thread a call), so nothing is inferred from both merely having been about at once.
//
// The rule (Holds): the time a frame can owe the worker is the time the worker was at a build and the game thread was either in a wait
// (a lock, an event, a page: whichever, the worker may be behind it) or ready with the worker on a processor. A game thread that is
// ready while the worker is not running was kept off by somebody else, and one whose worker has no build owes it nothing.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <cstdint>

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
// Whether the game thread's time can be the worker's (the head of this file). `at`: a build is out and not done.
constexpr bool Holds(bool at,Is game,Is worker) noexcept {
    if(!at || game==Is::kRun)return false;
    return game!=Is::kReady || worker==Is::kRun;
}

struct Shares {
    double run=0,ready=0,page=0,lock=0,wait=0;
    void Add(Is is,double ms) noexcept {
        switch(is) {
        case Is::kRun: run+=ms;break;
        case Is::kReady: ready+=ms;break;
        case Is::kPage: page+=ms;break;
        case Is::kLock: lock+=ms;break;
        case Is::kWait: wait+=ms;break;
        default: break;
        }
    }
    void Add(const Shares& o) noexcept { run+=o.run;ready+=o.ready;page+=o.page;lock+=o.lock;wait+=o.wait; }
};
// A frame's (ms). `held`: what it can owe the worker; what nobody saw (`unseen`) while a build was out is in it too.
struct Frame {
    Shares game,tick,worker;   // the game thread's, its part inside the props' tick, the worker's while at a build
    double at=0,held=0,unseen=0;
    void Add(const Frame& o) noexcept { game.Add(o.game);tick.Add(o.tick);worker.Add(o.worker);at+=o.at;held+=o.held;unseen+=o.unseen; }
};
constexpr double kMostGapMs=25.0;   // two looks further apart say nothing of the time between
struct Look { bool at=false,inTick=false; Is game=Is::kUnknown,worker=Is::kUnknown; };
inline void Account(Frame& f,const Look& l,double ms) noexcept {
    if(ms<=0.0)return;
    if(l.at)f.at+=ms;
    if(ms>kMostGapMs || l.game==Is::kUnknown) {
        f.unseen+=ms;
        if(l.at)f.held+=ms;
        return;
    }
    f.game.Add(l.game,ms);
    if(l.inTick)f.tick.Add(l.game,ms);
    if(l.at)f.worker.Add(l.worker,ms);
    if(Holds(l.at,l.game,l.worker))f.held+=ms;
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

// One game thread watched, one worker at most at a build at a time (streamworld_props.cpp's go one after another).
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
        Step({out_.load(std::memory_order_acquire)>0,inTick_.load(std::memory_order_relaxed),thread_ ? Is::kRun : Is::kUnknown,Is::kUnknown});
        const Frame f=frame_;
        frame_=Frame{};
        ReleaseSRWLockExclusive(&lock_);
        return f;
    }
    long GamePriority() const noexcept { return gamePriority_.load(std::memory_order_relaxed); }
    long WorkerPriority() const noexcept { return workerPriority_.load(std::memory_order_relaxed); }

    // A build asked for (before its thread is made), and over (its thread's last act, or its thread not made).
    void Sent() noexcept { out_.fetch_add(1,std::memory_order_acq_rel); }
    void Over() noexcept { out_.fetch_sub(1,std::memory_order_acq_rel); }
    // The calling thread is the worker while this lives (from when it is its turn).
    class Turn {
    public:
        explicit Turn(Watch& w) noexcept:w_(w) {
            const HANDLE self=GetCurrentProcess();
            HANDLE h=nullptr;
            if(!DuplicateHandle(self,GetCurrentThread(),self,&h,0,FALSE,DUPLICATE_SAME_ACCESS))return;
            w_.Put(h);
        }
        ~Turn(){ w_.Put(nullptr); }
        Turn(const Turn&)=delete;
        Turn& operator=(const Turn&)=delete;
    private:
        Watch& w_;
    };
private:
    static constexpr DWORD kEveryMs=4;
    void Put(HANDLE h) noexcept {
        AcquireSRWLockExclusive(&lock_);
        const HANDLE before=worker_;
        worker_=h;
        ReleaseSRWLockExclusive(&lock_);
        if(before)CloseHandle(before);
    }
    void Step(const Look& l) noexcept {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        Account(frame_,l,frequency_.QuadPart ? static_cast<double>(now.QuadPart-last_.QuadPart)*1000.0/static_cast<double>(frequency_.QuadPart) : 0.0);
        last_=now;
    }
    void LookOnce() noexcept {
        AcquireSRWLockExclusive(&lock_);
        const Seen game=Ask(game_),worker=Ask(worker_);
        gamePriority_.store(game.priority,std::memory_order_relaxed);
        if(worker_)workerPriority_.store(worker.priority,std::memory_order_relaxed);
        Step({out_.load(std::memory_order_acquire)>0,inTick_.load(std::memory_order_relaxed),game.is,worker.is});
        ReleaseSRWLockExclusive(&lock_);
    }
    static DWORD WINAPI Entry(void* self) {
        Watch& w=*static_cast<Watch*>(self);
        while(WaitForSingleObject(w.stop_,kEveryMs)==WAIT_TIMEOUT)w.LookOnce();
        return 0;
    }
    SRWLOCK lock_=SRWLOCK_INIT;   // frame_, last_, worker_
    Frame frame_{};
    LARGE_INTEGER last_{},frequency_{};
    HANDLE game_=nullptr,worker_=nullptr,thread_=nullptr,stop_=nullptr;
    std::atomic<int> out_{0};
    std::atomic<bool> inTick_{false};
    std::atomic<long> gamePriority_{0},workerPriority_{0};
};
}  // namespace crew::threadwatch
