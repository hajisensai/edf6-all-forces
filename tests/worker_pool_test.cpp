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
    Hearing();
    crew::workers::Shutdown();
    Counts(0,64);   // made again after a shutdown
    crew::workers::Shutdown();

    if(failures){std::printf("worker_pool: %d failure(s)\n",failures);return 1;}
    std::printf("worker_pool: ok (%d threads)\n",crew::workers::Threads());
    return 0;
}
