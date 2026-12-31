#include "../src/sound_async_core.h"

// Count only the engine's event allocations, excluding the recorder's own gates.
static std::atomic<unsigned> eventCreates{0};
#define CreateEventW(...) (++eventCreates,::CreateEventW(__VA_ARGS__))
#include "../src/sound_async_core.cpp"
#undef CreateEventW

#include <array>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace crew::soundasync {
struct EngineTest {
    static bool ParkConsumed(Engine& engine) {
        return WaitForSingleObject(engine.impl->parked,0)==WAIT_TIMEOUT;
    }

    static bool InlineLocks(Engine& engine) {
        auto& e=*engine.impl;
        if (!TryAcquireSRWLockExclusive(&e.queue)) return false;
        ReleaseSRWLockExclusive(&e.queue);
        if (!TryAcquireSRWLockExclusive(&e.running)) return true;
        ReleaseSRWLockExclusive(&e.running);
        return false;
    }

    static HANDLE NextWake(Engine& engine) {
        // The worker is blocked inside the recorder, so the test can consume the next wake instead.
        auto& e=*engine.impl;
        Guard guard(e.queue);
        if (!ResetEvent(e.wake)) std::abort();
        e.idle=true;
        return e.wake;
    }

    static void Wrap(Engine& engine) {
        auto& e=*engine.impl;
        Guard guard(e.queue);
        e.slots[e.freeSlots[e.head]].generation=kGenerations;
    }
};
}  // namespace crew::soundasync

namespace {
using namespace crew::soundasync;
using Id=std::uint32_t;
int checks=0,failures=0;

void Check(bool ok,const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::fprintf(stderr,"FAILED: %s\n",what);
    }
}

struct Event {
    HANDLE handle=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    Event() { if (!handle) std::abort(); }
    ~Event() { CloseHandle(handle); }
    Event(const Event&)=delete;
    Event& operator=(const Event&)=delete;
    void Signal() { if (!SetEvent(handle)) std::abort(); }
    void Wait() { if (WaitForSingleObject(handle,INFINITE)!=WAIT_OBJECT_0) std::abort(); }
};

enum class Call {
    Reset,Clear,Int,Float,Bus,Send,StartTime,Cue,Wave,Start,Update,Stop,StopNow,Pause,Category
};

Id Bits(float value) {
    Id bits;
    std::memcpy(&bits,&value,sizeof(bits));
    return bits;
}

int players[kPlayers]={1,2,3};

struct Row {
    Call name;
    int player;
    std::int64_t a,b;
    Id bits;
    const void* bank;
    DWORD thread=GetCurrentThreadId();

    Row(Call op,void* p=nullptr,std::int64_t x=0,std::int64_t y=0,float f=0,const void* data=nullptr)
        : name(op),player(p ? *static_cast<int*>(p) : 0),a(x),b(y),bits(Bits(f)),bank(data) {}

    bool operator==(const Row& r) const {
        return name==r.name && player==r.player && a==r.a && b==r.b && bits==r.bits && bank==r.bank;
    }
};

struct ClockRead {
    DWORD thread;
    Id id;
};

struct Audit {
    int locks=0,unlocks=0,queries=0,depth=0,atLock=0;
    bool paired=true,underLock=true,outside=true;
};

struct Recorder {
    static inline Recorder* current=nullptr;
    std::mutex mutex;
    std::vector<Row> rows;
    std::vector<ClockRead> reads;
    std::unordered_map<Id,std::int64_t> times;
    std::unordered_set<Id> ended;
    Audit audit;
    Id next=1000;
    bool fail=false,blocking=false;
    Call target=Call::Start;
    Event entered,release;

    Recorder() { current=this; }
    ~Recorder() { current=nullptr; }

    void Block(Call op) {
        std::lock_guard guard(mutex);
        target=op;
        blocking=true;
    }
    void End(Id id) {
        std::lock_guard guard(mutex);
        ended.insert(id);
    }
    void FailNext() {
        std::lock_guard guard(mutex);
        fail=true;
    }
    void Time(Id id,std::int64_t ms) {
        std::lock_guard guard(mutex);
        times[id]=ms;
    }
    std::vector<Row> Rows() {
        std::lock_guard guard(mutex);
        return rows;
    }
    std::vector<ClockRead> Reads() {
        std::lock_guard guard(mutex);
        return reads;
    }
    static Id Record(Row row) {
        auto& r=*current;
        std::unique_lock guard(r.mutex);
        if (r.audit.depth) r.audit.outside=false;
        Id id=kNoPlayback;
        if (row.name==Call::Start) {
            if (!r.fail) id=r.next++;
            r.fail=false;
            row.a=id;
        }
        r.rows.push_back(row);
        if (r.blocking && row.name==r.target) {
            r.blocking=false;
            guard.unlock();
            r.entered.Signal();
            r.release.Wait();
        }
        return id;
    }

    template<int N> static void __fastcall Int(void* p,int v) { Record({Call::Int,p,N,v}); }
    template<int N> static void __fastcall Float(void* p,float v) { Record({Call::Float,p,N,0,v}); }
    template<int N> static void __fastcall Bus(void* p,int bus,float v) { Record({Call::Bus,p,N,bus,v}); }

    static CriTable Table() {
        return {
            [](void* p){ Record({Call::Reset,p}); },
            [](void* p){ Record({Call::Clear,p}); },
            {Int<0>,Int<1>,Int<2>,Int<3>,Int<4>,Int<5>,Int<6>,Int<7>},
            {Float<0>,Float<1>,Float<2>,Float<3>},
            {Bus<0>,Bus<1>},
            [](void* p,int c,int s,float f){ Record({Call::Send,p,c,s,f}); },
            [](void* p,std::int64_t ms){ Record({Call::StartTime,p,ms}); },
            [](void* p,void* bank,int v){ Record({Call::Cue,p,v,0,0,bank}); },
            [](void* p,void* bank,int v){ Record({Call::Wave,p,v,0,0,bank}); },
            [](void* p){ return Record({Call::Start,p}); },
            [](void* p,Id id){ Record({Call::Update,p,id}); },
            [](Id id){ Record({Call::Stop,nullptr,id}); },
            [](Id id){ Record({Call::StopNow,nullptr,id}); },
            [](Id id,int v){ Record({Call::Pause,nullptr,id,v}); },
            [](Id id,float f){ Record({Call::Category,nullptr,id,0,f}); },
            []{
                std::lock_guard guard(current->mutex);
                auto& a=current->audit;
                if (a.depth++!=0) a.paired=false;
                ++a.locks;
                a.atLock=a.queries;
            },
            []{
                std::lock_guard guard(current->mutex);
                auto& a=current->audit;
                if (--a.depth!=0 || a.queries==a.atLock) a.paired=false;
                ++a.unlocks;
            },
            [](Id id){
                std::lock_guard guard(current->mutex);
                auto& a=current->audit;
                if (a.depth!=1) a.underLock=false;
                ++a.queries;
                return current->ended.count(id) ? 3 : 2;
            },
            [](Id id)->std::int64_t {
                std::lock_guard guard(current->mutex);
                current->reads.push_back({GetCurrentThreadId(),id});
                return current->times.at(id);
            }
        };
    }
};

struct Fixture {
    Recorder r;
    Engine e{Recorder::Table()};
    Fixture() { Check(e.Open(),"open"); }
};

void WaitDrain(Engine& e,HANDLE wake,std::uint64_t before) {
    if (WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0) std::abort();
    Check(e.Read().drains==before+1,"one barrier enqueued");
}

void Tokens() {
    Fixture f;
    auto& e=f.e;
    Check(e.Open(),"already open");
    Id tokens[3]{};
    for (unsigned i=0;i<3;++i) {
        tokens[i]=e.Start(players+i);
        Check(tokens[i]>0 && tokens[i]<=0x7FFFFFFFu && tokens[i]!=kNoPlayback,"positive token");
        Check(e.Playing(tokens[i]),"live on return");
        for (unsigned j=0;j<i;++j) Check(tokens[i]!=tokens[j],"distinct token");
    }
    e.Drain();
    for (unsigned i=0;i<3;++i) Check(e.Real(tokens[i])==1000+i,"real id");
}

std::vector<Row> Direct() {
    Recorder reference;
    const auto c=Recorder::Table();
    for (int i=0;i<2;++i) {
        auto* p=players+i;
        c.reset(p);
        c.setInt[3](p,-40+i);
        c.setFloat[0](p,-0.0f);
        c.setCue(p,players+2,37+i);
        const auto id=c.start(p);
        c.setFloat[1](p,0.251f);
        c.update(p,id);
        c.pause(id,i);
    }
    c.stop(1000);
    c.stopNow(1001);
    c.category(0xFFFFFFF1u,-0.625f);
    return reference.Rows();
}

void Order() {
    const auto expected=Direct();
    Fixture f;
    auto& e=f.e;
    Id token[2]{};
    for (int i=0;i<2;++i) {
        auto* p=players+i;
        e.Reset(p);
        e.Set(p,IntSet::kPriority,-40+i);
        e.Set(p,FloatSet::kPitch,-0.0f);
        e.SetCue(p,players+2,37+i);
        token[i]=e.Start(p);
        e.Set(p,FloatSet::kVolume,0.251f);
        e.Update(p,token[i]);
        e.Pause(token[i],i);
    }
    e.Stop(token[0],false);
    e.Stop(token[1],true);
    e.Category(0xFFFFFFF1u,-0.625f);
    e.Drain();
    const auto actual=f.r.Rows();
    Check(actual.size()==expected.size(),"row count");
    for (std::size_t i=0;i<actual.size();++i) {
        Check(i<expected.size() && actual[i]==expected[i],"direct CRI row");
        Check(actual[i].thread==actual.front().thread && actual[i].thread!=GetCurrentThreadId(),"one sound thread");
    }
    e.Stop(token[0],true);
    e.Drain();
    Check(f.r.Rows()==expected,"duplicate stop ignored");
}

void Segments() {
    Fixture f;
    auto& e=f.e;
    auto* p=players;
    std::vector<Row> expected{{Call::Reset,p},{Call::Clear,p},{Call::Reset,p}};
    e.Reset(p);
    e.Clear(p);
    e.Reset(p);
    for (int i=0;i<55;++i) {
        e.Set(p,BusSet::kOffset,i,-0.75f);
        expected.emplace_back(Call::Bus,p,1,i,-0.75f);
    }
    e.SendLevel(p,3,7,0.125f);
    e.StartTime(p,0x123456789LL);
    e.SetWave(p,players+1,51);
    e.Category(4,0.75f);
    e.Set(p,BusSet::kLevel,5,0.5f);
    const auto t=e.Start(p);
    e.Reset(p);
    e.Clear(p);
    e.Update(p,t);
    e.Drain();
    expected.insert(expected.end(),{
        {Call::Send,p,3,7,0.125f},{Call::StartTime,p,0x123456789LL},{Call::Wave,p,51,0,0,players+1},
        {Call::Category,nullptr,4,0,0.75f},{Call::Bus,p,0,5,0.5f},{Call::Start,p,1000},
        {Call::Reset,p},{Call::Clear,p},{Call::Update,p,1000}
    });
    Check(f.r.Rows()==expected,"reset, full segment, category and update preserve parameters");
}

void Blocked() {
    Fixture f;
    auto& e=f.e;
    f.r.Block(Call::Start);
    e.Start(players);
    f.r.entered.Wait();
    const auto t=e.Start(players+1);
    Check(e.Playing(t) && e.Real(t)==kNoPlayback,"queued start visible");
    e.Stop(t,false);
    Check(!e.Playing(t),"queued stop visible");
    f.r.release.Signal();
    e.Drain();
    Check(f.r.Rows()==std::vector<Row>{{Call::Start,players,1000},{Call::Start,players+1,1001},
                                      {Call::Stop,nullptr,1001}},"immediate stop still reaches CRI");
}

void NaturalEnd() {
    Fixture f;
    auto& e=f.e;
    const auto t=e.Start(players);
    e.Drain();
    f.r.End(1000);
    e.Tick();
    e.Drain();
    Check(!e.Playing(t) && e.Real(t)==1000,"ended voice retains id");
    e.Stop(t,false);
    e.Drain();
    Check(f.r.Rows()==std::vector<Row>{{Call::Start,players,1000},{Call::Stop,nullptr,1000}},"stop after end");
    Check(e.Real(t)==kNoPlayback,"stopped voice cleared");
}

void FailedStart() {
    Fixture f;
    auto& e=f.e;
    f.r.FailNext();
    const auto t=e.Start(players);
    e.Drain();
    Check(!e.Playing(t) && e.Real(t)==kNoPlayback,"failed start cleared");
    Check(e.Read().startFailed==1,"failure counted");
    e.Reset(players);
    e.Clear(players);
    e.Update(players,t);
    e.Pause(t,1);
    e.Stop(t,true);
    e.Drain();
    Check(f.r.Rows()==std::vector<Row>{{Call::Start,players,kNoPlayback},{Call::Reset,players},{Call::Clear,players}},
          "failed playback keeps settings only");
}

void Reuse() {
    Fixture f;
    auto& e=f.e;
    const auto a=e.Start(players);
    e.Stop(a,false);
    for (unsigned i=1;i<kSlots;++i) {
        const auto t=e.Start(players);
        Check(t!=kNoPlayback,"slot rotation");
        e.Stop(t,true);
    }
    const auto b=e.Start(players);
    Check((a&8191)==(b&8191) && a!=b,"FIFO reuse advances generation");
    Check(!e.Playing(a) && e.Playing(b),"only new generation live");
    e.MarkEnded(a);
    Check(e.Playing(b),"stale end cannot finish a reused slot");
    e.Stop(a,false);
    e.Update(players,a);
    e.Pause(a,1);
    Check(e.Playing(b),"stale stop ignored");
    e.Drain();
    Check(e.Real(a)==kNoPlayback && e.Real(b)==1000+kSlots,"generation guards real id");
    const auto rows=f.r.Rows();
    Check(rows.size()==2*kSlots+1 && rows.back()==Row(Call::Start,players,1000+kSlots),"no stale commands on B");
}

void Capacity() {
    Fixture f;
    auto& e=f.e;
    Id first=kNoPlayback;
    for (unsigned i=0;i<kSlots;++i) {
        const auto t=e.Start(players);
        Check(t!=kNoPlayback && e.Playing(t),"capacity");
        if (!i) first=t;
    }
    e.Reset(players);
    e.Clear(players);
    Check(e.Start(players)==kNoPlayback,"out of slots");
    Check(e.Read().exhausted==1 && e.Read().mostLive==kSlots,"exhaustion counted");
    e.Stop(first,true);
    Check(e.Start(players)!=kNoPlayback,"slot recovered");
    e.Drain();
    Check(f.r.Rows().size()==kSlots+2,"exhausted start discards segment");
}

void Wrap() {
    Fixture f;
    EngineTest::Wrap(f.e);
    const auto t=f.e.Start(players);
    Check((t>>kSlotBits)==1 && t>0 && t!=kNoPlayback,"generation wraps to one");
}

void Concurrent() {
    Fixture f;
    auto& e=f.e;
    std::array<std::thread,8> producers;
    for (int i=0;i<8;++i) {
        producers[i]=std::thread([&e,i]{
            auto* p=players+i%kPlayers;
            for (int j=0;j<2000;++j) {
                const int tag=i*2000+j;
                e.Reset(p);
                e.Set(p,IntSet::kVoicePool,tag);
                e.Set(p,FloatSet::kVolume,static_cast<float>(tag));
                e.SetCue(p,players+i%kPlayers,tag);
                const auto token=e.Start(p);
                e.Stop(token,false);
            }
        });
    }
    for (auto& producer:producers) producer.join();
    e.Drain();
    const auto rows=f.r.Rows();
    int starts=0,stops=0;
    std::array<bool,16000> seen{};
    for (std::size_t i=0;i<rows.size();++i) {
        const auto& row=rows[i];
        if (row.name==Call::Stop) ++stops;
        if (row.name!=Call::Start) continue;
        ++starts;
        Check(i>=4,"complete start segment");
        if (i<4) continue;
        const auto tag=rows[i-3].b;
        Check(tag>=0 && tag<16000,"tag in range");
        if (tag<0 || tag>=16000) continue;
        Check(!seen[tag],"unique tag");
        seen[tag]=true;
        auto* p=players+(tag/2000)%kPlayers;
        Check(rows[i-4]==Row(Call::Reset,p) && rows[i-3]==Row(Call::Int,p,0,tag) &&
              rows[i-2]==Row(Call::Float,p,1,0,static_cast<float>(tag)) && rows[i-1]==Row(Call::Cue,p,tag,0,0,p) &&
              row.player==*p,"contiguous start segment");
    }
    Check(starts==16000 && stops==16000 && rows.size()==96000,"all concurrent commands");
}

void Barrier() {
    Fixture f;
    auto& e=f.e;
    f.r.Block(Call::Start);
    e.Start(players);
    f.r.entered.Wait();
    e.Category(8,1.0f);
    std::atomic<bool> returned{false};
    const auto wake=EngineTest::NextWake(e);
    std::thread waiter([&]{ e.Drain(); returned=true; });
    WaitDrain(e,wake,0);
    Check(!returned,"drain waits for earlier work");
    f.r.release.Signal();
    waiter.join();
    Check(returned && f.r.Rows()==std::vector<Row>{{Call::Start,players,1000},{Call::Category,nullptr,8,0,1.0f}},
          "barrier releases after earlier work");
}

void TickBarrier() {
    Fixture f;
    auto& e=f.e;
    for (Id i=0;i<200;++i) {
        const auto t=e.Start(players);
        e.Drain();
        Check(e.Real(t)==1000+i && e.Playing(t),"active before tick");
        f.r.Block(Call::Pause);
        e.Pause(t,1);
        f.r.entered.Wait();
        f.r.End(1000+i);
        const auto before=e.Read().drains;
        e.Tick();
        bool live=true;
        const auto wake=EngineTest::NextWake(e);
        std::thread waiter([&]{
            e.Drain();
            live=e.Playing(t);
        });
        WaitDrain(e,wake,before);
        f.r.release.Signal();
        waiter.join();
        Check(!live,"tick visible at barrier return");
        e.Stop(t,false);
    }
}

void Closing() {
    Fixture f;
    auto& e=f.e;
    std::array<Id,100> tokens{};
    for (auto& t:tokens) t=e.Start(players);
    e.Close();
    e.Drain();
    const auto rows=f.r.Rows();
    Check(rows.size()==100,"close drains all commands");
    for (unsigned i=0;i<tokens.size();++i) {
        Check(i<rows.size() && rows[i]==Row(Call::Start,players,1000+i),"close order");
        Check(!e.Playing(tokens[i]),"closed state");
        e.Stop(tokens[i],true);
    }
    Check(!e.Open() && e.Start(players)==kNoPlayback,"closed permanently");
    e.Tick();
    e.Drain();
    e.Close();
    Check(f.r.Rows()==rows,"no work after close");
}

void Locking() {
    Fixture f;
    auto& e=f.e;
    const auto a=e.Start(players);
    const auto b=e.Start(players+1);
    e.Tick();
    e.Drain();
    f.r.End(1000);
    f.r.End(1001);
    e.Tick();
    e.Drain();
    Check(!e.Playing(a) && !e.Playing(b),"poll checks swapped entry");
    e.Stop(a,false);
    e.Stop(b,true);
    e.Drain();
    e.Close();
    const auto& audit=f.r.audit;
    Check(audit.locks>0 && audit.locks==audit.unlocks && audit.depth==0 && audit.paired,"paired nonempty locks");
    Check(audit.queries>=4 && audit.underLock,"status only under lock");
    Check(audit.outside,"no command under lock");
    Check(f.r.Reads().empty(),"poll never asks time");
}

void DirectTime() {
    Fixture f;
    auto& e=f.e;
    const auto t=e.Start(players);
    e.Drain();
    f.r.Time(1000,1234);
    Check(e.TimeMs(t)==1234,"first time is real");
    f.r.Time(1000,1500);
    Check(e.TimeMs(t)==1500,"time uncached");
    const auto reads=f.r.Reads();
    Check(reads.size()==2 && e.Read().drains==1,"started time needs no barrier");
    for (const auto& read:reads) Check(read.id==1000 && read.thread==GetCurrentThreadId(),"time on caller");
}

void QueuedTime(bool fail) {
    Fixture f;
    auto& e=f.e;
    f.r.Block(Call::Start);
    e.Start(players);
    f.r.entered.Wait();
    if (fail) f.r.FailNext();
    f.r.Time(1001,2345);
    const auto t=e.Start(players+1);
    const auto before=e.Read().drains;
    std::int64_t result=0;
    DWORD caller=0;
    const auto wake=EngineTest::NextWake(e);
    std::thread waiter([&]{
        caller=GetCurrentThreadId();
        result=e.TimeMs(t);
    });
    WaitDrain(e,wake,before);
    f.r.release.Signal();
    waiter.join();
    e.Drain();
    const auto reads=f.r.Reads();
    if (fail) {
        Check(result==-1 && reads.empty(),"queued failure needs no time call");
    } else {
        Check(result==2345,"queued first time");
        Check(reads.size()==1 && reads[0].id==1001 && reads[0].thread==caller,"queued time on caller");
    }
}

void InvalidTime() {
    Fixture f;
    auto& e=f.e;
    const auto a=e.Start(players);
    const auto b=e.Start(players);
    const auto c=e.Start(players);
    e.Drain();
    e.Stop(a,false);
    Check(e.TimeMs(a)==-1,"stopped time");
    f.r.End(1001);
    e.Tick();
    e.Drain();
    Check(e.TimeMs(b)==-1,"ended time");
    Check(e.TimeMs(kNoPlayback)==-1,"invalid time");
    e.Close();
    Check(e.TimeMs(c)==-1,"closed time");
    Check(f.r.Reads().empty(),"invalid times never reach CRI");
}

void ParkBoundary() {
    Fixture f;
    auto& e=f.e;
    f.r.Block(Call::Start);
    const auto token=e.Start(players);
    f.r.entered.Wait();
    e.Category(1,1);
    f.r.Block(Call::Category);
    const auto wake=EngineTest::NextWake(e);
    bool early=false;
    std::thread producer([&]{
        if (WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0) std::abort();
        // These two calls must follow park in its batch. The second gate pins that batch
        // before the worker acknowledges park, leaving the last two in pending.
        e.Category(2,1);
        e.Pause(token,1);
        f.r.release.Signal();
        f.r.entered.Wait();
        early=e.Read().inlineCommands!=0;
        e.Category(3,1);
        e.Update(players,token);
        f.r.release.Signal();
    });
    e.SetInline(true);
    producer.join();
    const std::vector<Row> expected{{Call::Start,players,1000},{Call::Category,nullptr,1,0,1},
        {Call::Category,nullptr,2,0,1},{Call::Pause,nullptr,1000,1},
        {Call::Category,nullptr,3,0,1},{Call::Update,players,1000}};
    const auto rows=f.r.Rows();
    Check(!early && e.Inline() && rows==expected,"both park tails completed in order before return");
    for (std::size_t i=0;i<rows.size();++i)
        Check((rows[i].thread==GetCurrentThreadId())==(i>=2),"only the switcher executes the park tails");
    const auto s=e.Read();
    Check(s.threadCommands==3 && s.inlineCommands==4 && s.commands==7,"park counted on the worker");
    e.SetInline(false);
    e.Stop(token,true);
    e.Drain();
    const auto after=f.r.Rows();
    Check(after.size()==expected.size()+1 && after.back()==Row(Call::StopNow,nullptr,1000) &&
          after.back().thread==after.front().thread,"resume on the same worker without replay");
}

void RepeatedPark() {
    Fixture f;
    auto& e=f.e;
    const auto created=eventCreates.load();
    for (unsigned round=1;round<=1000;++round) {
        e.Category(round,1);
        e.SetInline(true);
        // The worker publishes its count through kPark before acknowledging this round.
        const auto s=e.Read();
        Check(e.Inline() && s.threadCommands==2*round && s.inlineCommands==0,
              "worker completed this round's category and park before handoff");
        Check(EngineTest::ParkConsumed(e),"no park signal carried into the next round");
        e.SetInline(false);
    }
    Check(eventCreates.load()==created,"mode switches allocate no events after open");
}

void InlineLifetime() {
    Recorder r;
    Engine e(Recorder::Table());
    e.SetInline(true);
    Check(!e.Inline() && e.Open(),"no park before open");
    const auto t=e.Start(players);
    e.SetInline(true);
    const auto before=e.Read().commands;
    e.SetInline(true);
    Check(e.Inline() && e.Read().commands==before && e.Real(t)==1000,"park once after earlier start");
    r.Time(1000,4321);
    Check(e.TimeMs(t)==4321,"inline time on a carried token");
    e.Drain();
    Check(e.Read().commands==before && e.Read().drains==1,"inline drain needs no barrier");
    r.End(1000);
    e.Tick();
    Check(!e.Playing(t) && e.TimeMs(t)==-1,"inline poll completes immediately");
    e.Stop(t,false);
    const auto next=e.Start(players);
    Check(e.Playing(next) && e.Real(next)==1001,"inline start has a real id on return");
    e.Close();
    e.SetInline(true);
    Check(!e.Inline() && !e.Playing(next) && !e.Open(),"inline close resumed and closed permanently");
    const auto s=e.Read();
    Check(s.threadCommands==3 && s.inlineCommands==3 && s.commands==6,"quit runs on resumed worker");
}

void InlineLocks() {
    Fixture f;
    auto& e=f.e;
    e.SetInline(true);
    f.r.Block(Call::Start);
    Id token=kNoPlayback;
    DWORD caller=0;
    std::thread producer([&]{
        caller=GetCurrentThreadId();
        token=e.Start(players);
    });
    f.r.entered.Wait();
    Check(EngineTest::InlineLocks(e),"inline CRI holds running and leaves queue available");
    f.r.release.Signal();
    e.Drain();
    producer.join();
    const auto rows=f.r.Rows();
    Check(rows.size()==1 && rows.front().thread==caller && e.Real(token)==1000,"producer runs its own start");
}

enum class PlaybackMode { Thread,Inline,Switch };

std::vector<Row> Replay(PlaybackMode mode) {
    Fixture f;
    auto& e=f.e;
    unsigned seed=731;
    const auto pick=[&](unsigned n) {
        seed=seed*1664525u+1013904223u;
        return (seed>>8)%n;
    };
    std::array<Id,24> tokens;
    tokens.fill(kNoPlayback);
    e.SetInline(mode==PlaybackMode::Inline);
    unsigned switches=0,failed=0;
    for (int group=0;group<1000;++group) {
        const auto flip=pick(12);
        for (unsigned i=0;i<12;++i) {
            if (mode==PlaybackMode::Switch && i==flip) {
                e.SetInline(!e.Inline());
                Check(e.Inline()==(++switches%2==1),"random mode transition");
            }
            const auto index=pick(static_cast<unsigned>(tokens.size()));
            auto& t=tokens[index];
            auto* p=players+index%kPlayers;
            const auto op=pick(6);
            if (t==kNoPlayback) {
                if (pick(9)==0) {
                    e.Drain();
                    f.r.FailNext();
                    ++failed;
                }
                e.Reset(p);
                e.Set(p,IntSet::kPriority,group);
                e.SetCue(p,players,static_cast<int>(index));
                t=e.Start(p);
            } else if (op<2) {
                e.Stop(t,op==1);
                t=kNoPlayback;
            } else if (op<4) {
                e.Pause(t,op==3);
            } else {
                e.Set(p,FloatSet::kVolume,static_cast<float>(group));
                e.Update(p,t);
            }
        }
    }
    for (auto t:tokens) e.Stop(t,true);
    e.Drain();
    const auto s=e.Read();
    Check(failed && failed==s.startFailed,"random start failures exercised");
    Check(s.commands==s.threadCommands+s.inlineCommands,"all submitted commands executed");
    if (mode==PlaybackMode::Switch) Check(switches==1000 && s.inlineCommands>0,"one thousand switches");
    if (mode==PlaybackMode::Thread) Check(!s.inlineCommands,"default run stays on worker");
    auto rows=f.r.Rows();
    if (mode!=PlaybackMode::Switch)
        for (const auto& row:rows) Check((row.thread==GetCurrentThreadId())==(mode==PlaybackMode::Inline),
                                       "CRI runs on the selected thread");
    return rows;
}

void RandomOrder() {
    const auto reference=Replay(PlaybackMode::Thread);
    for (auto mode:{PlaybackMode::Inline,PlaybackMode::Switch}) {
        const auto actual=Replay(mode);
        Check(actual.size()==reference.size(),"random CRI call count");
        for (std::size_t i=0;i<reference.size();++i)
            Check(i<actual.size() && actual[i]==reference[i],"random CRI call and arguments");
    }
}

void ConcurrentSwitch() {
    Fixture f;
    auto& e=f.e;
    constexpr unsigned rounds=200,width=64;
    Event go[2],done[2];
    std::thread producers[2];
    for (unsigned n=0;n<2;++n) producers[n]=std::thread([&,n]{
        for (unsigned i=0;i<rounds;++i) {
            go[n].Wait();
            for (unsigned j=0;j<width;++j) e.Category(2*(i*width+j)+n,1);
            done[n].Signal();
        }
    });
    for (unsigned i=0;i<rounds;++i) {
        for (auto& event:go) event.Signal();
        e.SetInline(i%2==0);
        for (auto& event:done) event.Wait();
    }
    for (auto& producer:producers) producer.join();
    e.Drain();
    const auto rows=f.r.Rows();
    unsigned next[2]={0,1};
    for (const auto& row:rows) {
        auto& tag=next[row.a&1];
        Check(row==Row(Call::Category,nullptr,tag,0,1),"producer sequence without gaps or duplicates");
        tag+=2;
    }
    Check(rows.size()==2*rounds*width && next[0]==rows.size() && next[1]==rows.size()+1,"both producers complete");
}

}  // namespace

int main() {
    ParkBoundary();
    RepeatedPark();
    InlineLifetime();
    InlineLocks();
    RandomOrder();
    ConcurrentSwitch();
    Tokens();
    Order();
    Segments();
    Blocked();
    NaturalEnd();
    FailedStart();
    Reuse();
    Capacity();
    Wrap();
    Concurrent();
    Barrier();
    TickBarrier();
    Closing();
    Locking();
    DirectTime();
    QueuedTime(false);
    QueuedTime(true);
    InvalidTime();
    std::printf("checks=%d failures=%d\n",checks,failures);
    return failures ? 1 : 0;
}
