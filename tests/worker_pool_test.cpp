// src/worker_pool.cpp: every index runs exactly once for every thread count, faults stay in their call and come
// back, the workers compute with the caller's MXCSR, and the pool survives a shutdown.
#include "jet_hearing.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <immintrin.h>
#include <vector>

namespace {
int failures=0;
void Expect(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}

struct Count { std::vector<std::atomic<int>>* hits; std::atomic<DWORD>* other; DWORD caller; bool expectWorker; };
void Hit(void* ctx,int i) noexcept {
    auto* c=static_cast<Count*>(ctx);
    (*c->hits)[static_cast<std::size_t>(i)].fetch_add(1);
    if(GetCurrentThreadId()!=c->caller)c->other->store(GetCurrentThreadId());
    else if(i==0 && c->expectWorker && !c->other->load()) {
        // Leave work for a worker even on a busy runner. A broken pool must still fail, not hang.
        const auto start=GetTickCount64();
        while(!c->other->load() && GetTickCount64()-start<5000)Sleep(1);
    }
}

void Faulty(void* ctx,int i) noexcept {
    auto* hits=static_cast<std::vector<std::atomic<int>>*>(ctx);
    if(i==7) {
        volatile int* null=nullptr;
        *null=1;   // an access violation in one call
    }
    (*hits)[static_cast<std::size_t>(i)].fetch_add(1);
}

struct Bits { std::uint32_t out[64]; float a[64]; };
void Divide(void* ctx,int i) noexcept {
    auto* b=static_cast<Bits*>(ctx);
    volatile float n=b->a[i],d=3.0f;
    const float q=n/d;
    std::memcpy(&b->out[i],&q,4);
}

// Repeated short jobs can finish on the caller before a worker runs.
// Reuse each context immediately and interleave single-thread jobs.
struct ShortBatch {
    std::atomic<int> hits[65]{};
    std::atomic<bool> returned{false};
    std::atomic<int> bad{0},active{0};
    DWORD caller;
    int count,limit;
};
void ShortTask(void* ctx,int i) noexcept {
    auto& b=*static_cast<ShortBatch*>(ctx);
    if(b.returned.load() || i<0 || i>=b.count || (b.limit==1 && GetCurrentThreadId()!=b.caller)) {
        ++b.bad;
        return;
    }
    if(++b.active>b.limit)++b.bad;
    if((i&7)==7)SwitchToThread();
    ++b.hits[i];
    if(b.returned.load())++b.bad;
    --b.active;
}
void ShortRuns() {
    ShortBatch slots[3]{};
    bool ok=true;
    for(int n=0;n<20000;++n) {
        auto& s=slots[n%3];
        s.caller=GetCurrentThreadId();s.count=1+(n*29)%65;
        s.limit=1+n%9;
        for(auto& x:s.hits)x.store(0);
        s.returned.store(false);
        crew::workers::SetLimit(s.limit);
        ok&=crew::workers::Run(&ShortTask,&s,s.count)==0;
        s.returned.store(true);
        ok&=!s.active.load();
        for(int i=0;i<65;++i)ok&=s.hits[i].load()==(i<s.count ? 1 : 0);
        if(n%503==502)crew::workers::Shutdown();
    }
    crew::workers::Shutdown();
    for(auto& s:slots)ok&=!s.bad.load();
    Expect(ok,"20000 short jobs: join before reuse, respect admission limit, drain late wakes at shutdown");
}
void Hearing() {
    namespace mix=crew::jetmix;
    namespace engine=crew::engine;
    constexpr int capacity=137;
    std::vector<engine::Trail> trails(capacity);
    mix::Source sources[capacity]{};
    std::vector<mix::Hearing> ref(capacity),got(capacity);
    float cam[20]={},vel[3]={11.f,-10.f,37.f};
    cam[4]=cam[9]=cam[14]=cam[19]=1.f;
    for(unsigned i=0;i<capacity;++i) {
        for(unsigned j=0;j<(i%13 ? 755u : 0u);++j) {
            engine::Sample x{};
            x.ms=j*16u;
            x.pos[0]=static_cast<float>(i*41u)-2700.f;
            x.pos[2]=static_cast<float>(j*9u)-4200.f;
            x.vel[2]=243.f;x.nose[2]=1.f;
            x.in.v[engine::kRpm]=static_cast<float>(900u+j*2u);
            x.in.v[engine::kLoad]=static_cast<float>(i%5)*.25f;
            engine::Push(trails[i],x);
        }
        sources[i]={&trails[i],i%7 ? &engine::kJetAi : &engine::kJetPlayer,&ref[i],static_cast<float>(i%9)*.15f};
    }
    for(int count:{0,1,3,31,48,66,76,capacity}) {
        mix::Batch batch{sources,count,cam,vel,12100,8000.f,8};
        for(int i=0;i<count;++i)sources[i].output=&ref[i];
        Expect(mix::Prepare(batch,false)==0,"serial mix");
        for(int i=0;i<count;++i)sources[i].output=&got[i];
        for(int threads:{1,2,4,0})for(int grain:{1,4,8,16}) {
            crew::workers::SetLimit(threads);
            batch.grain=grain;
            for(auto& h:got)h=mix::Hearing{};
            Expect(mix::Prepare(batch,true)==0,"parallel mix completed");
            bool same=true;
            for(int i=0;i<count;++i) {
                const auto& a=ref[static_cast<std::size_t>(i)];
                const auto& b=got[static_cast<std::size_t>(i)];
                same&=a.r==b.r && !std::memcmp(&a.p,&b.p,sizeof a.p) && a.cone==b.cone && a.farGain==b.farGain &&
                      a.doppler==b.doppler && !std::memcmp(&a.in,&b.in,sizeof a.in) && !std::memcmp(a.rel,b.rel,sizeof a.rel) &&
                      a.n==b.n && !std::memcmp(a.h,b.h,sizeof(*a.h)*static_cast<std::size_t>(a.n)) &&
                      a.loud==b.loud && a.need==b.need;
            }
            Expect(same,"same jet arrival, placement, layers, ranking weight and voice count");
        }
    }
    crew::workers::SetLimit(0);
}

void Counts(int limit,int count) {
    crew::workers::SetLimit(limit);
    std::vector<std::atomic<int>> hits(static_cast<std::size_t>(count));
    std::atomic<DWORD> other{0};
    const bool expectWorker=crew::workers::Threads()>1 && count>8;
    Count c{&hits,&other,GetCurrentThreadId(),expectWorker};
    for(int round=0;round<50;++round) {
        for(auto& h:hits)h.store(0);
        crew::workers::Fault f;
        const int faults=crew::workers::Run(&Hit,&c,count,&f);
        c.expectWorker=false;   // only the first round waits for participation
        Expect(faults==0 && f.count==0,"no faults");
        bool once=true;
        for(auto& h:hits)once=once && h.load()==1;
        Expect(once,"every index exactly once");
    }
    if(limit==1)Expect(other.load()==0,"limit 1 runs on the caller alone");
    else if(expectWorker)Expect(other.load()!=0,"a worker took a share");
}

// Several threads at once, each with its own lane and its own short batches over reused memory.
struct Ranges {
    std::atomic<int> hits[513]{};
    std::atomic<int> active{0},most{0},bad{0};
    std::atomic<bool> returned{true};
    std::uint32_t count=0,grain=1;
};
void RangeTask(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept {
    auto& r=*static_cast<Ranges*>(ctx);
    if(r.returned.load() || begin>=end || end>r.count || end-begin>r.grain){++r.bad;return;}
    const int now=++r.active;
    for(int m=r.most.load();now>m && !r.most.compare_exchange_weak(m,now);){}
    for(auto i=begin;i<end;++i)++r.hits[i];
    if((begin&31)==0)SwitchToThread();
    if(r.returned.load())++r.bad;
    --r.active;
}
struct Submit { crew::workers::Lane lane; int rounds; int helpers; std::atomic<bool> ok{true}; };
DWORD WINAPI Submitter(void* p) {
    auto& s=*static_cast<Submit*>(p);
    static thread_local Ranges r[2];
    for(int n=0;n<s.rounds;++n) {
        auto& x=r[n&1];
        x.count=1+static_cast<std::uint32_t>(n*37)%513;x.grain=1+static_cast<std::uint32_t>(n)%9;
        for(auto& h:x.hits)h.store(0);
        x.returned.store(false);
        const int faults=crew::workers::ParallelFor(s.lane,x.count,x.grain,&RangeTask,&x);
        x.returned.store(true);
        bool ok=!faults && !x.active.load() && !x.bad.load() && x.most.load()<=s.helpers+1;
        for(std::uint32_t i=0;i<513;++i)ok&=x.hits[i].load()==(i<x.count ? 1 : 0);
        if(!ok){s.ok.store(false);break;}
    }
    return 0;
}
void Lanes() {
    using crew::workers::Lane;
    crew::workers::SetLimit(0);
    // Two threads a lane, then six on one lane (more than its slots: the rest run alone).
    for(int pass=0;pass<2;++pass) {
        Submit s[6]{{Lane::Frame,8000,3},{Lane::Sim,8000,6},{Lane::Background,8000,2},
                    {Lane::Frame,8000,3},{Lane::Sim,8000,6},{Lane::Background,8000,2}};
        HANDLE t[6]{};
        for(int i=0;i<6;++i) {
            if(pass){s[i].lane=Lane::Sim;s[i].helpers=6;}
            t[i]=CreateThread(nullptr,0,&Submitter,&s[i],0,nullptr);
        }
        WaitForMultipleObjects(6,t,TRUE,INFINITE);
        bool ok=true;
        for(int i=0;i<6;++i){CloseHandle(t[i]);ok&=s[i].ok.load();}
        Expect(ok,pass ? "six callers on one lane" : "six callers on three lanes: once each, joined, within the lane's helpers");
    }
    crew::workers::Shutdown();
}

// Every worker busy: a Frame batch still gets helpers at the next piece, long before the busy batches end.
struct Slow { std::atomic<int> begun{0}; std::atomic<bool> stop{false}; };
void SlowPiece(void* ctx,std::uint32_t,std::uint32_t) noexcept {
    auto& s=*static_cast<Slow*>(ctx);
    if(s.stop.load())return;
    ++s.begun;
    Sleep(1);
}
DWORD WINAPI SlowCaller(void* p) {
    crew::workers::ParallelFor(crew::workers::Lane::Sim,100000,1,&SlowPiece,p);
    return 0;
}
struct Helped { DWORD caller; std::atomic<bool> other{false}; };
void WantHelp(void* ctx,std::uint32_t,std::uint32_t) noexcept {
    auto& h=*static_cast<Helped*>(ctx);
    if(GetCurrentThreadId()!=h.caller){h.other.store(true);return;}
    const auto start=GetTickCount64();
    while(!h.other.load() && GetTickCount64()-start<5000)Sleep(0);
}
void Overtakes() {
    if(crew::workers::Threads()<2)return;
    Slow slow[2];
    HANDLE t[2]{};
    // Two Sim batches want twelve helpers, there are at most eight workers: none is idle.
    for(int i=0;i<2;++i)t[i]=CreateThread(nullptr,0,&SlowCaller,&slow[i],0,nullptr);
    for(auto& s:slow)while(s.begun.load()<20)Sleep(1);
    bool ok=true;
    for(int i=0;i<20;++i) {
        Helped h{GetCurrentThreadId()};
        crew::workers::ParallelFor(crew::workers::Lane::Frame,2,1,&WantHelp,&h);
        ok&=h.other.load();
    }
    bool running=true;
    for(auto& s:slow){running&=!s.stop.load();s.stop.store(true);}
    WaitForMultipleObjects(2,t,TRUE,INFINITE);
    for(auto h:t)CloseHandle(h);
    Expect(ok && running,"a Frame batch is helped while Sim batches hold every worker");
}

struct Nest { std::atomic<int> sum{0}; std::atomic<int> foreign{0}; };
struct Inner { Nest* nest; DWORD thread; };
void InnerPiece(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept {
    auto& i=*static_cast<Inner*>(ctx);
    if(GetCurrentThreadId()!=i.thread)++i.nest->foreign;
    i.nest->sum+=static_cast<int>(end-begin);
}
void OuterPiece(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept {
    Inner i{static_cast<Nest*>(ctx),GetCurrentThreadId()};
    for(auto n=begin;n<end;++n)crew::workers::ParallelFor(crew::workers::Lane::Sim,50,4,&InnerPiece,&i);
}
void RangeFault(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept {
    if(begin==12){volatile int* null=nullptr;*null=1;}
    static_cast<std::atomic<int>*>(ctx)->fetch_add(static_cast<int>(end-begin));
}
void Ranged() {
    Nest n;
    Expect(!crew::workers::ParallelFor(crew::workers::Lane::Sim,100,3,&OuterPiece,&n) && n.sum.load()==5000 && !n.foreign.load(),
           "a call from inside a body runs on that thread");
    std::atomic<int> ran{0};
    crew::workers::Fault f;
    Expect(crew::workers::ParallelFor(crew::workers::Lane::Sim,40,4,&RangeFault,&ran,&f)==1 && ran.load()==36 &&
           f.index==12 && f.code==EXCEPTION_ACCESS_VIOLATION,"a fault costs its own piece");
    Expect(!crew::workers::ParallelFor(crew::workers::Lane::Sim,0,4,&RangeFault,&ran),"nothing to do");
}
}  // namespace

int main() {
    for(const int n:{1,2,3,7,64,301})Counts(1,n);
    for(const int n:{1,2,3,7,64,301})Counts(0,n);
    Counts(2,100);

    {   // a fault ends its own call only
        crew::workers::SetLimit(0);
        std::vector<std::atomic<int>> hits(40);
        crew::workers::Fault f;
        const int faults=crew::workers::Run(&Faulty,&hits,40,&f);
        Expect(faults==1 && f.count==1,"one fault counted");
        Expect(f.index==7 && f.code==EXCEPTION_ACCESS_VIOLATION,"the fault's index and code");
        Expect(!f.dumped,"no writer: no dump");
        int ran=0;
        for(auto& h:hits)ran+=h.load();
        Expect(ran==39 && hits[7].load()==0,"the other calls ran");
    }

    {   // the caller's rounding mode on every thread
        Bits ref{},got{};
        for(int i=0;i<64;++i)ref.a[i]=got.a[i]=1.0f+static_cast<float>(i)*0.37f;
        const unsigned old=_mm_getcsr();
        _mm_setcsr((old&~_MM_ROUND_MASK)|_MM_ROUND_UP);
        crew::workers::SetLimit(1);
        crew::workers::Run(&Divide,&ref,64);
        crew::workers::SetLimit(0);
        crew::workers::Run(&Divide,&got,64);
        _mm_setcsr(old);
        Expect(std::memcmp(ref.out,got.out,sizeof ref.out)==0,"same bits with the caller's MXCSR");
        Bits nearest{};
        for(int i=0;i<64;++i)nearest.a[i]=ref.a[i];
        crew::workers::Run(&Divide,&nearest,64);
        Expect(std::memcmp(ref.out,nearest.out,sizeof ref.out)!=0,"the rounding mode reached the tasks");
    }

    ShortRuns();
    Lanes();
    Overtakes();
    Ranged();
    Hearing();
    crew::workers::Shutdown();
    Counts(0,64);   // made again after a shutdown
    crew::workers::Shutdown();

    if(failures){std::printf("worker_pool: %d failure(s)\n",failures);return 1;}
    std::printf("worker_pool: ok (%d threads)\n",crew::workers::Threads());
    return 0;
}
