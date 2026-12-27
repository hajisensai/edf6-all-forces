// 插件场景作业池（src/scene_pool_logic.h）的离线并发检查，不需要游戏：
//  ① 每个作业恰好跑一次，汇合返回时全部跑完、写入对调用线程可见（成千上万批，作业数 1..5000，各种 worker 数）；
//  ② 不丢唤醒：worker 全部睡下后再派发，批与批之间随机停顿（跨过自旋窗口），不带帮手的汇合（help=false）也必须完成；
//  ③ 区间与逐个调用两种作业形状；MXCSR：作业看到的是池的值，调用线程的值在汇合后复原；
//  ④ 忙时回退：池被占用时 Acquire 失败（插件据此走原版），释放后可再用；
//  ⑤ Stop 叫醒所有睡着的 worker 并让它们退出。
// 任何一批卡住超过 10 秒判失败（看门狗），不无限挂起。
#include "scene_pool_logic.h"
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

namespace {
using namespace crew::scenepool;
int failures=0;
#define CHECK(cond,...) do{if(!(cond)){std::printf("FAIL %s:%d: ",__FILE__,__LINE__);std::printf(__VA_ARGS__);std::puts("");++failures;}}while(0)

struct Batch {
    std::vector<int> hits;      // 普通 int：靠汇合的 acquire 看到 worker 的写入
    std::atomic<int> badMxcsr{0};
    unsigned want=0;
};
void RangeJob(void* data,int first,int count) {
    auto* b=static_cast<Batch*>(data);
    if((_mm_getcsr()&0xFFC0)!=(b->want&0xFFC0))b->badMxcsr.fetch_add(1,std::memory_order_relaxed);
    for(int i=0;i<count;++i)b->hits[static_cast<std::size_t>(first+i)]+=1;
}
void SingleJob(void* data,int index,int count) {
    auto* b=static_cast<Batch*>(data);
    if(count!=1)b->badMxcsr.fetch_add(1000,std::memory_order_relaxed);
    b->hits[static_cast<std::size_t>(index)]+=1;
}

std::atomic<bool> stuck{false};
std::atomic<long long> heartbeat{0};
void Watchdog(std::atomic<bool>& quit) {
    long long last=-1;
    int still=0;
    while(!quit.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const long long now=heartbeat.load();
        still=now==last ? still+1 : 0;
        last=now;
        if(still>=20) {
            std::puts("FAIL: a batch has not finished in 10 s (lost wake-up or deadlock)");
            std::fflush(stdout);
            std::_Exit(1);
        }
    }
}

struct Running {
    Pool* pool;
    std::vector<std::thread> threads;
    Running(Pool& p,unsigned workers,double spinUs,double joinUs) : pool(&p) {
        p.workers=workers;
        p.mxcsr=0x1F80|0x8040;   // FTZ + DAZ：与调用线程默认值不同，检查作业看到的是池的值
        p.SetSpin(spinUs,joinUs);
        for(unsigned i=0;i<workers;++i)threads.emplace_back([&p]{p.WorkerMain();});
    }
    ~Running() {
        pool->Stop();
        for(auto& t:threads)t.join();
    }
};

void RunBatches(unsigned workers,double spinUs,double joinUs,int batches,bool help,bool ranges,int maxJobs,bool pauses,unsigned seed) {
    Pool p;
    Running r(p,workers,spinUs,joinUs);
    p.measure=true;
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> jobsDist(2,maxJobs);
    std::uniform_int_distribution<int> pauseDist(0,400);
    Batch b;
    b.want=p.mxcsr;
    const unsigned callerCsr=_mm_getcsr();
    for(int n=0;n<batches;++n) {
        const int jobs=jobsDist(rng);
        b.hits.assign(static_cast<std::size_t>(jobs),0);
        CHECK(p.Acquire(),"batch %d: pool busy before dispatch",n);
        p.Publish(ranges ? &RangeJob : &SingleJob,&b,jobs,ranges,help);
        p.Join(help);
        int bad=0;
        for(int i=0;i<jobs;++i)if(b.hits[static_cast<std::size_t>(i)]!=1)++bad;
        CHECK(bad==0,"workers=%u batch %d jobs=%d: %d jobs not run exactly once",workers,n,jobs,bad);
        CHECK(p.pending.load()==0,"batch %d: pending %d after join",n,p.pending.load());
        CHECK(_mm_getcsr()==callerCsr,"batch %d: caller MXCSR %#x after join (was %#x)",n,_mm_getcsr(),callerCsr);
        heartbeat.fetch_add(1);
        if(failures>20)return;
        if(pauses) {
            const int us=pauseDist(rng);
            if(us>385)std::this_thread::sleep_for(std::chrono::milliseconds(1));   // 让 worker 过了自旋窗口睡下
            else {const auto until=std::chrono::steady_clock::now()+std::chrono::microseconds(us);while(std::chrono::steady_clock::now()<until){}}
        }
    }
    CHECK(b.badMxcsr.load()==0,"workers=%u: %d jobs ran with a foreign MXCSR or a range on the single-index loop",workers,b.badMxcsr.load());
    CHECK(p.stats.batches.load()==static_cast<unsigned>(batches),"batches counted %u of %d",p.stats.batches.load(),batches);
    if(!help)CHECK(p.stats.callerChunks.load()==0,"help=false but the caller ran %u chunks",p.stats.callerChunks.load());
}

// 所有 worker 一定睡下（不自旋）后才派发：唤醒必须送达。help=false 时没人叫醒就永远等不完（看门狗判失败）。
void SleepingWorkers() {
    Pool p;
    Running r(p,7,0.0,0.0);
    Batch b;b.want=p.mxcsr;
    for(int n=0;n<300;++n) {
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        // A worker can wake spuriously and register again between two reads.
        // Check the observation that ended the wait, including on timeout.
        int asleep;
        while((asleep=p.sleepers.load())<7 && std::chrono::steady_clock::now()<until)std::this_thread::yield();
        CHECK(asleep==7,"round %d: only %d of 7 workers asleep",n,asleep);
        const int jobs=1+n%40;
        b.hits.assign(static_cast<std::size_t>(jobs),0);
        CHECK(p.Acquire(),"round %d: busy",n);
        p.Publish(&RangeJob,&b,jobs,true,false);
        p.Join(false);
        int bad=0;
        for(int i=0;i<jobs;++i)if(b.hits[static_cast<std::size_t>(i)]!=1)++bad;
        CHECK(bad==0,"round %d: %d jobs not run exactly once",n,bad);
        heartbeat.fetch_add(1);
    }
    CHECK(p.stats.callerChunks.load()==0,"caller ran chunks with help=false");
}

void CompletionBatches() {
    Pool p;
    p.measure=true;
    p.epoch=(1u<<kEpochBits)-1;
    struct Observed {
        Pool* pool;
        unsigned calls=0,items=0;
        bool early=false;
    } seen{&p};
    const auto run=[](void* ptr,int first,int count) {
        auto& b=*static_cast<Observed*>(ptr);
        ++b.calls;
        b.early|=b.pool->pending.load()!=static_cast<int>(CountOf(b.pool->ticket.load()));
        b.early|=static_cast<unsigned>(first)!=b.items;
        b.items+=static_cast<unsigned>(count);
    };
    CHECK(p.Acquire(),"completion batch acquire");
    p.Publish(run,&seen,1301,true);
    p.Join();
    CHECK(!seen.early && seen.items==1301 && seen.calls>1,"one participant reports after its last ordered chunk");
    CHECK(p.stats.callerChunks.load()==seen.calls && !p.pending.load() && p.epoch==0,
          "exact chunk totals and publication on epoch wrap");
}

void LateWorker() {
    // One worker holds the first chunk. The caller must be able to take
    // every other chunk, then wait for that worker's final publication.
    struct Gate {
        std::atomic<bool> first{false},release{false};
        int values[128]{};
    } gate;
    const auto run=[](void* ptr,int first,int count) {
        auto& g=*static_cast<Gate*>(ptr);
        if(first==0) {
            g.first.store(true);
            while(!g.release.load())std::this_thread::yield();
        }
        for(int i=first;i<first+count;++i)g.values[i]=i+1;
    };
    Pool p;
    Running r(p,1,0,0);
    p.measure=true;
    CHECK(p.Acquire(),"late worker acquire");
    p.Publish(run,&gate,128,true);
    while(!gate.first.load())std::this_thread::yield();
    int left=-1;
    std::thread unblock([&]{
        while(!p.joinWaiting.load())std::this_thread::yield();
        left=p.pending.load();
        gate.release.store(true);
    });
    p.Join();
    unblock.join();
    CHECK(left==1 && !p.pending.load() && !p.joinWaiting.load(),"join waits for exactly the in-flight chunk");
    CHECK(p.stats.callerChunks.load()+1==p.stats.chunks.load(),"helped chunks counted once");
    for(int i=0;i<128;++i)CHECK(gate.values[i]==i+1,"missing joined write at %d",i);
}

void BusyFallback() {
    Pool p;
    Running r(p,3,10.0,10.0);
    CHECK(p.Acquire(),"first acquire");
    CHECK(!p.Acquire(),"second acquire while busy must fail (nested / other thread goes stock)");
    Batch b;b.want=p.mxcsr;b.hits.assign(100,0);
    p.Publish(&RangeJob,&b,100,true,true);
    // 另一个线程此时来派发：拿不到
    bool other=true;
    std::thread([&]{other=p.Acquire();}).join();
    CHECK(!other,"another thread acquired a busy pool");
    p.Join(true);
    CHECK(p.Acquire(),"acquire after join");
    p.busy.store(false);
    // 内联：不碰票据
    const auto before=p.ticket.load();
    b.hits.assign(1,0);
    const unsigned callerCsr=_mm_getcsr();
    p.RunInline(&RangeJob,&b,1,true,true);
    CHECK(b.hits[0]==1 && p.ticket.load()==before,"inline run");
    CHECK(_mm_getcsr()==callerCsr,"inline restores MXCSR");
    CHECK(b.badMxcsr.load()==0,"inline job saw the pool MXCSR");
}

void FloatingPointIsolation() {
    // Sticky flags are caller-visible even when both control words
    // already agree. Protect the game thread and following batches.
    const auto saved=_mm_getcsr();
    const auto setFlags=[](void*,int,int){_mm_setcsr(_mm_getcsr()|0x21u);};
    Pool p;
    _mm_setcsr(p.mxcsr);
    p.RunInline(setFlags,nullptr,1,true,false);
    CHECK(_mm_getcsr()==p.mxcsr,"inline callback leaked floating-point flags");
    _mm_setcsr(p.mxcsr);
    CHECK(p.Acquire(),"caller flags acquire");
    p.Publish(setFlags,nullptr,1,true);
    p.Join();
    CHECK(_mm_getcsr()==p.mxcsr,"caller callback leaked floating-point flags");
    _mm_setcsr(saved);
    Pool single;
    Running r(single,1,0.0,0.0);
    CHECK(single.Acquire(),"worker flags acquire");
    single.Publish(setFlags,nullptr,1,true,false);
    single.Join(false);
    unsigned observed=0;
    CHECK(single.Acquire(),"worker next batch acquire");
    single.Publish([](void* value,int,int){*static_cast<unsigned*>(value)=_mm_getcsr();},&observed,1,true,false);
    single.Join(false);
    CHECK(observed==single.mxcsr,"previous worker batch left flags in next batch");
}

void Width() {
    CHECK(ChunkWidth(1,16)==1 && ChunkWidth(64,16)==1 && ChunkWidth(640,16)==10 && ChunkWidth(100000,16)==64,"chunk width");
    CHECK(Chunks(640,10)==64 && Chunks(641,10)==65 && Chunks(0,1)==0,"chunks");
    const std::uint64_t t=MakeTicket(0xABCDEF,12345,678);
    CHECK(EpochOf(t)==0xABCDEF && CountOf(t)==12345 && CursorOf(t)==678 && Claimable(t),"ticket fields");
    CHECK(!Claimable(MakeTicket(1,5,5)),"exhausted ticket");
    CHECK(NextEpoch((1u<<kEpochBits)-1)==0,"epoch wraps");
    // Exhaust mostly small, uneven tails and also the ticket's maximum
    // sizes. Range callbacks check their bounds without allocating the jobs.
    struct Coverage {int end=0;bool bad=false;};
    const auto checkRange=[](void* ptr,int first,int n){
        auto& seen=*static_cast<Coverage*>(ptr);
        if(first!=seen.end || n<=0 || first<0 || first>INT_MAX-n)seen.bad=true;
        else seen.end+=n;
    };
    Pool p;
    constexpr int fullTicket=static_cast<int>(kMaxChunks)*64;
    for(const unsigned workers:{1u,4u,15u,64u}) {
        p.workers=workers;
        for(const int count:{1,17,129,255,256,257,608,1350,1601,7901,65537,fullTicket,INT_MAX}) {
            Coverage seen;
            CHECK(p.Acquire(),"range cover acquire");
            p.Publish(checkRange,&seen,count,true);
            p.Join();
            CHECK(!seen.bad && seen.end==count,"range cover %u workers, %d items, reached %d",workers,count,seen.end);
            if(count==fullTicket)CHECK(CountOf(p.ticket.load())==kMaxChunks,"full ticket retains the unsplit range count");
        }
    }
}

void Stops() {
    // Running 的析构就是 Stop + join：睡着的 worker 必须醒来退出（否则看门狗判失败）
    for(int i=0;i<50;++i) {
        Pool p;
        {
            Running r(p,5,0.0,0.0);
            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while(p.sleepers.load()<5 && std::chrono::steady_clock::now()<until)std::this_thread::yield();
        }
        heartbeat.fetch_add(1);
    }
}
}  // namespace

int main() {
    std::atomic<bool> quit{false};
    std::thread dog(Watchdog,std::ref(quit));
    Width();
    CompletionBatches();
    FloatingPointIsolation();
    LateWorker();
    BusyFallback();
    SleepingWorkers();
    Stops();
    const unsigned hw=std::thread::hardware_concurrency();
    const unsigned many=hw>2 ? hw-1 : 3;
    RunBatches(1,20.0,50.0,1000,true,true,600,true,1);
    RunBatches(3,20.0,50.0,1000,true,false,300,true,2);
    RunBatches(many,20.0,50.0,2000,true,true,5000,true,3);
    RunBatches(many,0.0,0.0,2000,true,true,2000,true,4);        // 不自旋：每批都走睡眠 / 唤醒
    RunBatches(many,20.0,50.0,1500,false,true,2000,true,5);     // 调用线程不帮忙
    RunBatches(many,0.0,0.0,1500,false,true,500,true,6);
    RunBatches(15,20.0,50.0,3000,true,true,300,false,7);        // 原版机器的 15 个 worker，批批紧挨
    RunBatches(31,5.0,5.0,1000,true,true,3000,true,8);          // 超订（多于核数的 worker）
    quit=true;
    dog.join();
    if(failures){std::printf("scene pool: %d failures\n",failures);return 1;}
    std::puts("scene pool: all checks passed");
    return 0;
}
