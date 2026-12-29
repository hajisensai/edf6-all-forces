// What a thread was at while a frame took long: on a processor, ready but without one, or standing in a wait, and in which kind;
// and whether one of the plugin's own workers (Who) can have been what it stood for. A thread of its own asks the kernel every few
// milliseconds (NtQueryInformationThread, one thread a call), so nothing is inferred from both merely having been about at once.
//
// The rule (Holds): the time a frame can owe the workers is the time one of them was at work and
//  - the game thread stood at a lock (or slept in a spin lock's back-off) or a page, or in any wait inside the props' tick; or
//  - it stood in another wait and the render thread, which it waits for every frame (0x111CC20), was at a lock itself, or its state is
//    not known: a worker holding the renderer's own lock holds the game thread that way (docs/notes/streamworld-props.md); or
//  - it, or the render thread it waits for, was ready with a worker on a processor, or with one whose state is not known.
// A thread that is ready while no worker runs was kept off by somebody else, and with no worker at work the frame owes them nothing. The
// rest of what the game thread waited while one was at work is said (`beside`), not theirs: neither it nor the render thread was at a lock.
// A third thread the game waits for and that stands at a worker's lock is not seen by this.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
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
    case 4: case 11: return Is::kLock;           // a sleep: the renderer's spin lock (+0x29F4) backs off by Sleep(1), not told from another
    case 30: case 31: case 32: case 33: case 38: return Is::kReady;                        // quantum end, dispatch, preempted, yield
    default: return Is::kWait;
    }
}
// Whether the game thread's time can be the workers' (the head of this file). `at`: one is at work; `worker`: Together's.
constexpr bool Holds(bool at,bool inTick,Is game,Is worker,Is render) noexcept {
    if(!at)return false;
    const bool takes=worker==Is::kRun || worker==Is::kUnknown;
    switch(game) {
    case Is::kRun: return false;
    case Is::kReady: return takes;
    case Is::kWait: return inTick || render==Is::kLock || render==Is::kUnknown || (render==Is::kReady && takes);
    default: return true;
    }
}

// Two workers' states as one's: whichever can hold the game thread most.
constexpr Is Together(Is a,Is b) noexcept {
    for(const Is is:{Is::kRun,Is::kUnknown,Is::kReady,Is::kPage,Is::kLock})if(a==is || b==is)return is;
    return Is::kWait;
}

constexpr int kReasons=48;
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
    Shares render;               // the render thread's
    double beside=0;             // the game thread's waits with a worker at work that are not in `held`
    double why[kReasons]{},renderWhy[kReasons]{};   // the two threads' waits by the kernel's reason number (KWAIT_REASON)
    double by[kWhos]{};          // `at` by worker (two at once: in both)
    void Add(const Frame& o) noexcept {
        game.Add(o.game);tick.Add(o.tick);worker.Add(o.worker);at+=o.at;held+=o.held;unseen+=o.unseen;tickHeld+=o.tickHeld;
        render.Add(o.render);beside+=o.beside;
        for(int i=0;i<kReasons;++i){why[i]+=o.why[i];renderWhy[i]+=o.renderWhy[i];}
        for(int i=0;i<kWhos;++i)by[i]+=o.by[i];
    }
};
constexpr double kMostGapMs=25.0;   // two looks further apart say nothing of the time between
struct Look {
    bool at=false,inTick=false;
    Is game=Is::kUnknown,worker=Is::kUnknown;
    unsigned who=0;   // a bit each at work
    Is render=Is::kUnknown;
    int why=-1,renderWhy=-1;   // the wait's reason number, -1: in none
};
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
    f.render.Add(l.render,ms);
    if(l.why>=0 && l.why<kReasons)f.why[l.why]+=ms;
    if(l.renderWhy>=0 && l.renderWhy<kReasons)f.renderWhy[l.renderWhy]+=ms;
    if(l.inTick)f.tick.Add(l.game,ms);
    if(l.at)f.worker.Add(l.worker,ms);
    if(!Holds(l.at,l.inTick,l.game,l.worker,l.render)) {
        if(l.at && l.game==Is::kWait)f.beside+=ms;
        return;
    }
    f.held+=ms;
    if(l.inTick && l.game!=Is::kReady)f.tickHeld+=ms;
}

// The three longest of a frame's waits as "reason:ms,...", "-" without any.
inline void Reasons(const double (&why)[kReasons],char* out,std::size_t size) noexcept {
    int put=0;
    double below=1e300;
    int last=-1;
    std::snprintf(out,size,"-");
    for(int n=0;n<3;++n) {
        int top=-1;
        for(int i=0;i<kReasons;++i)
            if(why[i]>=0.5 && (why[i]<below || (why[i]==below && i>last)) && (top<0 || why[i]>why[top]))top=i;
        if(top<0)return;
        const int k=std::snprintf(out+put,size-static_cast<std::size_t>(put),"%s%d:%.0f",n ? "," : "",top,why[top]);
        if(k<0 || put+k>=static_cast<int>(size))return;
        put+=k;below=why[top];last=top;
    }
}

struct Seen { Is is=Is::kUnknown; long priority=0,base=0; int why=-1; };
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
    return {Of(i.state,i.reason),i.priority,i.basePriority,i.state==5 ? static_cast<int>(i.reason) : -1};
}

// The game's renderer keeps the ids of the two threads it serves (0x111B420, 0x111B8E0; checked by the installer that sets this): null
// before, and then the calling thread stands for the game's.
inline std::atomic<const unsigned char*> renderer{nullptr};
constexpr std::size_t kGameThread=0x28,kRenderThread=0x2928;
inline DWORD ThreadOf(std::size_t at) noexcept {
    const unsigned char* const r=renderer.load(std::memory_order_acquire);
    return r ? *reinterpret_cast<const volatile DWORD*>(r+at) : 0;
}
// A worker that holds a lock the game or the render thread comes to must not be the one of them that is kept off the processor: none of
// ours runs below them, and one that takes the renderer's or the resources' own locks (Takes) runs one above for as long as it lives (its
// end is under the loader's lock). They do some tens of ms of work in ten seconds, a pack's open apart.
constexpr int Level(int game,int render,int above) noexcept {
    const int most=(game==THREAD_PRIORITY_ERROR_RETURN || (render!=THREAD_PRIORITY_ERROR_RETURN && render>game)) ? render : game;
    if(most==THREAD_PRIORITY_ERROR_RETURN)return THREAD_PRIORITY_NORMAL+above;
    return most+above<=THREAD_PRIORITY_HIGHEST ? most+above : most>THREAD_PRIORITY_HIGHEST ? most : THREAD_PRIORITY_HIGHEST;
}
constexpr int Takes(Who who) noexcept { return who==kProps || who==kPack || who==kObjects ? 1 : 0; }
inline int PriorityOf(DWORD id) noexcept {
    const HANDLE t=id ? OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,id) : nullptr;
    if(!t)return THREAD_PRIORITY_ERROR_RETURN;
    const int p=GetThreadPriority(t);
    CloseHandle(t);
    return p;
}
inline int LevelOf(Who who) noexcept {
    const DWORD game=ThreadOf(kGameThread);
    return Level(game ? PriorityOf(game) : GetThreadPriority(GetCurrentThread()),PriorityOf(ThreadOf(kRenderThread)),Takes(who));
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
        const DWORD draws=ThreadOf(kRenderThread);
        render_=draws ? OpenThread(THREAD_QUERY_INFORMATION,FALSE,draws) : nullptr;   // null: its state is not known, and so said
        stop_=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        QueryPerformanceFrequency(&frequency_);
        QueryPerformanceCounter(&last_);
        thread_=stop_ ? CreateThread(nullptr,0,&Entry,this,0,nullptr) : nullptr;
        if(thread_){SetThreadPriority(thread_,THREAD_PRIORITY_TIME_CRITICAL);return true;}   // a few microseconds a look, on time on a busy machine
        if(stop_)CloseHandle(stop_);
        if(render_)CloseHandle(render_);
        CloseHandle(game_);
        stop_=game_=render_=nullptr;
        return false;
    }
    void Stop() noexcept {
        if(!thread_)return;
        SetEvent(stop_);
        WaitForSingleObject(thread_,INFINITE);
        CloseHandle(thread_);CloseHandle(stop_);CloseHandle(game_);
        if(render_)CloseHandle(render_);
        thread_=stop_=game_=render_=nullptr;
    }
    bool On() const noexcept { return thread_!=nullptr; }
    void InTick(bool in) noexcept { inTick_.store(in,std::memory_order_relaxed); }
    // The frame that ends now, the next begun.
    Frame Close() noexcept {
        AcquireSRWLockExclusive(&lock_);
        Step(thread_ ? LookAt({Is::kRun}) : Look{});   // no watch: not seen
        const Frame f=frame_;
        frame_=Frame{};
        ReleaseSRWLockExclusive(&lock_);
        return f;
    }
    // As last seen: the scheduler's now, and the base it goes back to. Of the props' build thread for the workers.
    struct Priority { std::atomic<long> now{0},base{0}; void Put(const Seen& s) noexcept { now.store(s.priority,std::memory_order_relaxed);base.store(s.base,std::memory_order_relaxed); } };
    Priority game,render,worker;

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
    Look LookAt(const Seen& gameSeen) noexcept {
        Sweep();
        const Seen drawn=Ask(render_);
        if(render_)render.Put(drawn);
        // One that could not be put on the list may be at work for ever: nothing is said to be free of it.
        Look l{lost_,inTick_.load(std::memory_order_relaxed),gameSeen.is,lost_ ? Is::kUnknown : Is::kWait,0,drawn.is,gameSeen.why,drawn.why};
        for(int i=0;i<workers_;++i) {
            const Worker& w=worker_[i];
            if(w.busy && !w.busy->load(std::memory_order_acquire))continue;
            const Seen seen=Ask(w.thread);
            l.at=true;
            l.who|=1u<<w.who;
            l.worker=Together(l.worker,seen.is);
            if(w.who==kProps)worker.Put(seen);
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
        const Seen seen=Ask(game_);
        game.Put(seen);
        Step(LookAt(seen));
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
    HANDLE game_=nullptr,render_=nullptr,thread_=nullptr,stop_=nullptr;
    Worker worker_[kMostWorkers]{};
    int workers_=0;
    bool lost_=false;
    std::atomic<bool> inTick_{false};
};
inline Watch watch;   // the plugin's one: the game thread and all of its workers (started while the props' probe runs)

// A worker made, at its level and on the watch's list before its first instruction. Null: not made.
inline HANDLE MakeWorker(Watch& w,Who who,LPTHREAD_START_ROUTINE run,void* arg) noexcept {
    const HANDLE t=CreateThread(nullptr,0,run,arg,CREATE_SUSPENDED,nullptr);
    if(!t)return nullptr;
    SetThreadPriority(t,LevelOf(who));
    w.Started(who,t);
    ResumeThread(t);
    return t;
}
}  // namespace crew::threadwatch
