#include "sound_async_core.h"
#include "step_ab_wait.h"

#include <cstdlib>
#include <type_traits>

namespace crew::soundasync {
namespace {

enum Op : std::uint8_t {
    kReset, kClear, kInt, kFloat, kBus, kSend, kStartTime, kCue, kWave,
    kStart, kUpdate, kStop, kPause, kCategory, kTick, kBarrier, kPark, kQuit
};

struct Command {
    std::uint8_t op,which;
    std::uint16_t pad;
    std::int32_t a,b;
    float f;
    void* player;
    std::uint64_t p;
};
static_assert(sizeof(Command)==32 && std::is_trivially_copyable_v<Command>);

Command Make(Op op,void* player=nullptr) noexcept {
    Command cmd{};
    cmd.op=op;
    cmd.player=player;
    return cmd;
}

struct Segment {
    const void* owner;
    bool open;
    unsigned count;
    Command items[48];
};

struct Slot {
    std::atomic<std::uint32_t> state{0};
    std::uint32_t generation=0;
    bool held=false;
    std::atomic<std::uint64_t> real{0};
};

struct Voice {
    std::uint32_t token=kNoPlayback,real=kNoPlayback;
    int listIndex=-1;
};

constexpr unsigned Index(std::uint32_t token) noexcept { return token & (kSlots-1); }
constexpr unsigned Live(std::uint32_t token) noexcept { return ((token>>kSlotBits)<<1)|1u; }

struct Guard {
    SRWLOCK* lock;
    enum class Owner { Producers,WithWorker };
    explicit Guard(SRWLOCK& target,Owner owner=Owner::Producers) noexcept : lock(&target) {
        if (owner==Owner::WithWorker && stepab::Measuring()) {
            if (TryAcquireSRWLockExclusive(lock)) return;
            const stepab::Blocked waiting;
            AcquireSRWLockExclusive(lock);
        } else AcquireSRWLockExclusive(lock);
    }
    void Release() noexcept { ReleaseSRWLockExclusive(lock); lock=nullptr; }
    ~Guard() { if (lock) Release(); }
    Guard(const Guard&)=delete;
    Guard& operator=(const Guard&)=delete;
};

bool WaitForSignal(HANDLE event,HANDLE thread) noexcept {
    HANDLE objects[]={event,thread};
    const auto result=WaitForMultipleObjects(2,objects,FALSE,INFINITE);
    if (result==WAIT_FAILED) std::abort();
    return result==WAIT_OBJECT_0;
}

}  // namespace

struct Engine::Impl {
    const CriTable cri;
    const WorkerState workerState;
    SRWLOCK queue=SRWLOCK_INIT,closing=SRWLOCK_INIT,signaling=SRWLOCK_INIT;
    SRWLOCK running=SRWLOCK_INIT;
    HANDLE wake=nullptr,ended=nullptr,thread=nullptr,parked=nullptr,resume=nullptr;
    std::atomic<bool> inlined{false};
    std::size_t parkTail=0;
    DWORD threadId=0;
    bool idle=false;
    enum class Mode { kNew,kRunning,kClosed };
    std::atomic<Mode> mode{Mode::kNew};

    Slot slots[kSlots];
    unsigned freeSlots[kSlots],head=0,available=kSlots;
    std::vector<Command> pending,batch;
    Stats stats{};
    std::atomic<std::uint64_t> failures{0};
    std::atomic<std::uint64_t> threadCommands{0},inlineCommands{0};

    Voice voices[kSlots];
    std::vector<unsigned> active;

    Impl(const CriTable& table,WorkerState state) : cri(table),workerState(state) {
        for (unsigned i=0;i<kSlots;++i) freeSlots[i]=i;
        pending.reserve(16384);
        batch.reserve(16384);
        active.reserve(kSlots);
    }

    // Only queue is taken by the worker. Its uncontended fast path has no clock reads.
    Guard LockQueue() noexcept { return Guard(queue,Guard::Owner::WithWorker); }

    Segment& Local() const noexcept {
        static thread_local Segment segment{};
        if (segment.owner!=this) {
            segment.owner=this;
            segment.open=false;
            segment.count=0;
        }
        return segment;
    }

    bool Running() const noexcept {
        const auto current=mode.load(std::memory_order_acquire);
        if (current==Mode::kNew) std::abort();
        return current==Mode::kRunning;
    }

    void FlushLocked(Segment& segment) {
        if (!segment.count) return;
        pending.insert(pending.end(),segment.items,segment.items+segment.count);
        stats.commands+=segment.count;
        segment.count=0;
        if (pending.size()>stats.mostPending) stats.mostPending=static_cast<unsigned>(pending.size());
    }

    bool PushLocked(Segment& segment,const Command& cmd) {
        FlushLocked(segment);
        pending.push_back(cmd);
        ++stats.commands;
        if (pending.size()>stats.mostPending) stats.mostPending=static_cast<unsigned>(pending.size());
        if (!idle) return false;
        switch (cmd.op) {
        case kStart: case kStop: case kPause: case kTick: case kBarrier: case kPark: case kQuit:
            idle=false;
            return true;
        default: return false;
        }
    }

    void Signal() noexcept {
        // A poll timeout can consume even the quit command before a delayed sender reaches SetEvent.
        Guard guard(signaling);
        if (wake && !SetEvent(wake)) std::abort();
    }

    void RunInline(Guard& queued,Segment& segment,const Command* cmd) noexcept {
        // Take running in queue order. Its owner never needs queue again, even for a full parameter segment.
        Guard executing(running);
        const auto count=segment.count+(cmd ? 1u : 0u);
        if (!count) return;
        stats.commands+=count;
        queued.Release();
        for (unsigned i=0;i<segment.count;++i) Execute(segment.items[i]);
        segment.count=0;
        if (cmd) Execute(*cmd);
        inlineCommands.store(inlineCommands.load(std::memory_order_relaxed)+count,std::memory_order_relaxed);
    }

    bool Dispatch(Guard& queued,Segment& segment,const Command& cmd) {
        if (!inlined.load(std::memory_order_relaxed)) return PushLocked(segment,cmd);
        RunInline(queued,segment,&cmd);
        return false;
    }

    void Submit(const Command& cmd) {
        auto& segment=Local();
        bool notify=false;
        {
            auto guard=LockQueue();
            if (Running()) notify=Dispatch(guard,segment,cmd);
            else segment.count=0;
        }
        if (notify) Signal();
    }

    void Setting(const Command& cmd) {
        if (!Running()) return;
        auto& segment=Local();
        if (cmd.op==kReset) segment.open=true;
        if (!segment.open) {
            Submit(cmd);
            return;
        }
        if ((cmd.op==kReset && segment.count) || segment.count==48) {
            auto guard=LockQueue();
            if (!Running()) {
                segment.count=0;
                return;
            }
            if (inlined.load(std::memory_order_relaxed)) RunInline(guard,segment,nullptr);
            else FlushLocked(segment);
        }
        segment.items[segment.count++]=cmd;
    }

    void Remove(Voice& voice) noexcept {
        if (voice.listIndex<0) return;
        const auto last=active.back();
        active[voice.listIndex]=last;
        voices[last].listIndex=voice.listIndex;
        active.pop_back();
        voice.listIndex=-1;
    }

    void Finish(std::uint32_t token) noexcept {
        // The producer may have stopped this generation and already reused the slot.
        auto expected=Live(token);
        slots[Index(token)].state.compare_exchange_strong(expected,Live(token)-1);
    }

    void Poll() noexcept {
        if (active.empty()) return;
        cri.lock();
        for (std::size_t i=0;i<active.size();) {
            auto& voice=voices[active[i]];
            if (cri.statusLocked(voice.real)==3) {
                Finish(voice.token);
                Remove(voice);
            } else ++i;
        }
        cri.unlock();
    }

    void BeginVoice(void* player,std::uint32_t token) noexcept {
        const auto index=Index(token);
        auto& voice=voices[index];
        voice.token=token;
        voice.real=cri.start(player);
        if (voice.real==kNoPlayback) {
            ++failures;
            Finish(token);
            return;
        }
        slots[index].real.store((std::uint64_t{token}<<32)|voice.real,std::memory_order_release);
        voice.listIndex=static_cast<int>(active.size());
        active.push_back(index);
    }

    void Control(const Command& cmd,std::uint32_t token) noexcept {
        const auto index=Index(token);
        auto& voice=voices[index];
        if (voice.token!=token) return;
        if (voice.real!=kNoPlayback) {
            if (cmd.op==kPause) cri.pause(voice.real,cmd.a);
            else if (cmd.op==kUpdate) cri.update(cmd.player,voice.real);
            else if (cmd.a) cri.stopNow(voice.real);
            else cri.stop(voice.real);
        }
        if (cmd.op==kStop) {
            Remove(voice);
            voice=Voice{};
            slots[index].real.store(0,std::memory_order_release);
        }
    }

    void Execute(const Command& cmd) noexcept {
        switch (cmd.op) {
        case kReset: cri.reset(cmd.player); break;
        case kClear: cri.clear(cmd.player); break;
        case kInt: cri.setInt[cmd.which](cmd.player,cmd.a); break;
        case kFloat: cri.setFloat[cmd.which](cmd.player,cmd.f); break;
        case kBus: cri.setBus[cmd.which](cmd.player,cmd.a,cmd.f); break;
        case kSend: cri.sendLevel(cmd.player,cmd.a,cmd.b,cmd.f); break;
        case kStartTime: cri.startTime(cmd.player,static_cast<std::int64_t>(cmd.p)); break;
        case kCue: cri.setCue(cmd.player,reinterpret_cast<void*>(cmd.p),cmd.a); break;
        case kWave: cri.setWave(cmd.player,reinterpret_cast<void*>(cmd.p),cmd.a); break;
        case kStart: BeginVoice(cmd.player,static_cast<std::uint32_t>(cmd.p)); break;
        case kUpdate: case kStop: case kPause: Control(cmd,static_cast<std::uint32_t>(cmd.p)); break;
        case kCategory: cri.category(static_cast<std::uint32_t>(cmd.p),cmd.f); break;
        case kTick: Poll(); break;
        case kBarrier: if (!SetEvent(reinterpret_cast<HANDLE>(cmd.p))) std::abort(); break;
        default: std::abort();
        }
    }

    void TakeOver() noexcept {
        // The park event hands us the unexecuted batch suffix. Producers still append to pending
        // until this queue-locked handoff. Later producers must take running behind us, so neither
        // part can be skipped, replayed by the worker, or overtaken by an inline command.
        auto queued=LockQueue();
        Guard executing(running);
        inlined.store(true);
        queued.Release();
        for (auto i=parkTail;i<batch.size();++i) Execute(batch[i]);
        for (const auto& cmd:pending) Execute(cmd);
        inlineCommands+=batch.size()-parkTail+pending.size();
        pending.clear();
    }

    void ResumeLocked() noexcept {
        Guard executing(running);
        inlined.store(false);
        if (!SetEvent(resume)) std::abort();
    }

    static DWORD WINAPI Run(void* context) noexcept {
        auto& self=*static_cast<Impl*>(context);
        SetThreadDescription(GetCurrentThread(),L"EDF6 sound");
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
        if (self.workerState) self.workerState(true);
        Process(self);
        if (self.workerState) self.workerState(false);
        // Close may destroy the engine as soon as this event is set.
        if (!SetEvent(self.ended)) std::abort();
        return 0;
    }

    static void Process(Impl& self) noexcept {
        std::uint64_t completed=0;
        for (;;) {
            bool timedOut=false;
            AcquireSRWLockExclusive(&self.queue);
            if (self.pending.empty()) {
                self.idle=true;
                ReleaseSRWLockExclusive(&self.queue);
                const auto result=WaitForSingleObject(self.wake,self.active.empty() ? INFINITE : kIdlePollMs);
                if (result==WAIT_FAILED) std::abort();
                timedOut=result==WAIT_TIMEOUT;
                AcquireSRWLockExclusive(&self.queue);
                self.idle=false;
            }
            self.batch.swap(self.pending);
            if (!self.batch.empty()) ++self.stats.batches;
            ReleaseSRWLockExclusive(&self.queue);

            // Publish counts at batch boundaries and before waking a waiter, not on every playback call.
            std::size_t count=self.batch.size();
            for (std::size_t i=0;i<count;++i) {
                const auto& cmd=self.batch[i];
                if (cmd.op<kBarrier) {
                    self.Execute(cmd);
                    continue;
                }
                self.threadCommands.store(completed+i+1,std::memory_order_relaxed);
                if (cmd.op==kQuit) return;
                if (cmd.op==kPark) {
                    count=i+1;
                    self.parkTail=count;
                    const auto resumeEvent=self.resume;
                    if (!SetEvent(self.parked)) std::abort();
                    if (WaitForSingleObject(resumeEvent,INFINITE)!=WAIT_OBJECT_0) std::abort();
                    timedOut=false;
                    break;
                }
                self.Execute(cmd);
            }
            completed+=count;
            self.threadCommands.store(completed,std::memory_order_relaxed);
            self.batch.clear();
            if (timedOut) self.Poll();
        }
    }
};

Engine::Engine(const CriTable& cri,WorkerState state) noexcept : impl(std::make_unique<Impl>(cri,state)) {}
Engine::~Engine() { Close(); }

bool Engine::Open() noexcept {
    auto& e=*impl;
    auto guard=e.LockQueue();
    if (e.mode==Impl::Mode::kClosed) return false;
    if (e.thread) return true;
    e.wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    e.ended=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    e.parked=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    e.resume=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if (e.wake && e.ended && e.parked && e.resume) e.thread=CreateThread(nullptr,0,Impl::Run,&e,0,&e.threadId);
    if (!e.thread) {
        if (e.wake) CloseHandle(e.wake);
        if (e.ended) CloseHandle(e.ended);
        if (e.parked) CloseHandle(e.parked);
        if (e.resume) CloseHandle(e.resume);
        e.wake=e.ended=e.parked=e.resume=nullptr;
        return false;
    }
    e.mode=Impl::Mode::kRunning;
    return true;
}

bool Engine::Inline() const noexcept {
    return impl->inlined.load(std::memory_order_acquire);
}

void Engine::SetInline(bool on) noexcept {
    auto& e=*impl;
    if (Inline()==on) return;
    Guard closeGuard(e.closing);
    bool notify;
    {
        auto guard=e.LockQueue();
        if (e.mode!=Impl::Mode::kRunning) return;
        if (!on) return e.ResumeLocked();
        notify=e.PushLocked(e.Local(),Make(kPark));
    }
    if (notify) e.Signal();
    // Under closing, each kPark has one acknowledgement consumed before the next handoff.
    {
        const stepab::Blocked waiting;
        if (!WaitForSignal(e.parked,e.thread)) std::abort();
    }
    e.TakeOver();
}

void Engine::Close() noexcept {
    auto& e=*impl;
    Guard closeGuard(e.closing);
    bool notify=false;
    {
        Guard guard(e.queue);
        if (e.mode==Impl::Mode::kClosed) return;
        if (Inline()) e.ResumeLocked();
        e.mode=Impl::Mode::kClosed;
        auto& segment=e.Local();
        if (!e.thread) return;
        notify=e.PushLocked(segment,Make(kQuit));
    }
    if (notify) e.Signal();
    // A thread exiting under the loader lock may not reach its signaled state until after Close.
    WaitForSignal(e.ended,e.thread);
    for (auto& slot:e.slots) slot.state.fetch_and(~1u,std::memory_order_release);
    Guard guard(e.signaling);
    CloseHandle(e.thread);
    CloseHandle(e.ended);
    CloseHandle(e.parked);
    CloseHandle(e.resume);
    CloseHandle(e.wake);
    e.wake=nullptr;
}

void Engine::Drain() noexcept {
    auto& e=*impl;
    HANDLE barrier=nullptr,worker=nullptr;
    bool notify=false;
    {
        auto guard=e.LockQueue();
        if (e.mode!=Impl::Mode::kRunning) return;
        if (GetCurrentThreadId()==e.threadId) std::abort();
        ++e.stats.drains;
        if (Inline()) return e.RunInline(guard,e.Local(),nullptr);
        // Close can release its thread handle while this caller is still waiting.
        if (!DuplicateHandle(GetCurrentProcess(),e.thread,GetCurrentProcess(),&worker,SYNCHRONIZE,FALSE,0)) std::abort();
        barrier=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if (!barrier) std::abort();
        auto cmd=Make(kBarrier);
        cmd.p=reinterpret_cast<std::uint64_t>(barrier);
        notify=e.PushLocked(e.Local(),cmd);
    }
    if (notify) e.Signal();
    {
        const stepab::Blocked waiting;
        WaitForSignal(barrier,worker);
    }
    CloseHandle(worker);
    CloseHandle(barrier);
}

void Engine::Reset(void* player) noexcept { impl->Setting(Make(kReset,player)); }
void Engine::Clear(void* player) noexcept { impl->Setting(Make(kClear,player)); }

void Engine::Set(void* player,IntSet which,int value) noexcept {
    auto cmd=Make(kInt,player);
    cmd.which=static_cast<std::uint8_t>(which);
    cmd.a=value;
    impl->Setting(cmd);
}

void Engine::Set(void* player,FloatSet which,float value) noexcept {
    auto cmd=Make(kFloat,player);
    cmd.which=static_cast<std::uint8_t>(which);
    cmd.f=value;
    impl->Setting(cmd);
}

void Engine::Set(void* player,BusSet which,int bus,float value) noexcept {
    auto cmd=Make(kBus,player);
    cmd.which=static_cast<std::uint8_t>(which);
    cmd.a=bus;
    cmd.f=value;
    impl->Setting(cmd);
}

void Engine::SendLevel(void* player,int channel,int speaker,float value) noexcept {
    auto cmd=Make(kSend,player);
    cmd.a=channel;
    cmd.b=speaker;
    cmd.f=value;
    impl->Setting(cmd);
}

void Engine::StartTime(void* player,std::int64_t ms) noexcept {
    auto cmd=Make(kStartTime,player);
    cmd.p=static_cast<std::uint64_t>(ms);
    impl->Setting(cmd);
}

void Engine::SetCue(void* player,void* acb,int cue) noexcept {
    auto cmd=Make(kCue,player);
    cmd.a=cue;
    cmd.p=reinterpret_cast<std::uint64_t>(acb);
    impl->Setting(cmd);
}

void Engine::SetWave(void* player,void* awb,int wave) noexcept {
    auto cmd=Make(kWave,player);
    cmd.a=wave;
    cmd.p=reinterpret_cast<std::uint64_t>(awb);
    impl->Setting(cmd);
}

std::uint32_t Engine::Start(void* player) noexcept {
    auto& e=*impl;
    auto& segment=e.Local();
    segment.open=false;
    std::uint32_t token;
    bool notify;
    {
        auto guard=e.LockQueue();
        if (!e.Running()) {
            segment.count=0;
            return kNoPlayback;
        }
        if (!e.available) {
            ++e.stats.exhausted;
            segment.count=0;
            return kNoPlayback;
        }
        const unsigned index=e.freeSlots[e.head];
        e.head=(e.head+1)%kSlots;
        --e.available;
        auto& slot=e.slots[index];
        if (++slot.generation>kGenerations) slot.generation=1;
        slot.held=true;
        token=(slot.generation<<kSlotBits)|index;
        slot.real.store(0,std::memory_order_relaxed);
        slot.state.store(Live(token),std::memory_order_release);
        auto cmd=Make(kStart,player);
        cmd.p=token;
        ++e.stats.starts;
        if (kSlots-e.available>e.stats.mostLive) e.stats.mostLive=kSlots-e.available;
        notify=e.Dispatch(guard,segment,cmd);
    }
    if (notify) e.Signal();
    return token;
}

void Engine::Update(void* player,std::uint32_t token) noexcept {
    auto cmd=Make(kUpdate,player);
    cmd.p=token;
    impl->Submit(cmd);
    impl->Local().open=false;
}

void Engine::Stop(std::uint32_t token,bool now) noexcept {
    if (token==kNoPlayback) return;
    auto& e=*impl;
    bool notify=false;
    {
        auto guard=e.LockQueue();
        const bool running=e.Running();
        const auto index=Index(token);
        auto& slot=e.slots[index];
        if (!slot.held || slot.generation!=(token>>kSlotBits)) return;
        slot.held=false;
        slot.state.fetch_and(~1u,std::memory_order_release);
        e.freeSlots[(e.head+e.available)%kSlots]=index;
        ++e.available;
        if (running) {
            auto cmd=Make(kStop);
            cmd.p=token;
            cmd.a=now;
            notify=e.Dispatch(guard,e.Local(),cmd);
        }
    }
    if (notify) e.Signal();
}

void Engine::Pause(std::uint32_t token,int paused) noexcept {
    auto cmd=Make(kPause);
    cmd.p=token;
    cmd.a=paused;
    impl->Submit(cmd);
}

void Engine::Category(std::uint32_t category,float volume) noexcept {
    auto cmd=Make(kCategory);
    cmd.p=category;
    cmd.f=volume;
    impl->Submit(cmd);
}

void Engine::Tick() noexcept { impl->Submit(Make(kTick)); }

void Engine::MarkEnded(std::uint32_t token) noexcept {
    if (token!=kNoPlayback) impl->Finish(token);
}

bool Engine::Playing(std::uint32_t token) const noexcept {
    return token!=kNoPlayback && impl->slots[Index(token)].state.load(std::memory_order_acquire)==Live(token);
}

std::uint32_t Engine::Real(std::uint32_t token) const noexcept {
    const auto value=impl->slots[Index(token)].real.load(std::memory_order_acquire);
    return value && (value>>32)==token ? static_cast<std::uint32_t>(value) : kNoPlayback;
}

std::int64_t Engine::TimeMs(std::uint32_t token) noexcept {
    if (!Playing(token)) return -1;
    auto id=Real(token);
    if (id==kNoPlayback) {
        Drain();
        if (!Playing(token)) return -1;
        id=Real(token);
        if (id==kNoPlayback) return -1;
    }
    return impl->cri.timeMs(id);
}

Stats Engine::Read() const noexcept {
    auto guard=impl->LockQueue();
    auto result=impl->stats;
    result.startFailed=impl->failures.load();
    result.threadCommands=impl->threadCommands.load(std::memory_order_relaxed);
    result.inlineCommands=impl->inlineCommands.load(std::memory_order_relaxed);
    return result;
}

}  // namespace crew::soundasync
