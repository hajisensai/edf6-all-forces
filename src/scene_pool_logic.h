#pragma once
// 原版 xgs 作业池（0x65B90 建、0x65E90 派发、0x65F10 汇合）的替代调度器（docs/re/scene-pool-re.md）。
// 纯逻辑：只依赖 Windows 同步原语，不碰插件的配置 / 日志 / 补丁；tests/scene_pool_test.cpp 直接跑同一份代码。
//
// 原版每批：派发对池里每个 worker 各做一次 ResetEvent + SetEvent，汇合对每个 worker 各做一次
// WaitForSingleObject(INFINITE)；worker 每次 lock xadd 只领一个下标；调用线程只等不干。
// 这里：
//  - 一个 64 位票据 = 代号 24 位 | 块数 20 位 | 已领 20 位。派发写好描述后一次 store 发布，
//    worker 与调用线程都用 CAS 逐块认领；没块可领时一次性归还本线程的完成数。
//    只要还有一块没有归还，汇合就不会结束，本批描述也不会被改写。
//  - 唤醒：worker 闲下来先短自旋，若还有线程在跑本批就提早休眠，再 WaitOnAddress(票据)；派发只叫醒「块数 − 1」个睡着的 worker，
//    够多时一次 WakeByAddressAll。「宣布要睡 / 发布后读睡眠数」两边都是 seq_cst，不丢唤醒。
//  - 汇合：调用线程先帮着领块跑（help-first），领空后等 pending 归零：短自旋，再 WaitOnAddress(pending)；
//    把 pending 减到 0 的那个 worker 在调用线程宣布要睡时才叫醒它（同样 seq_cst 成对）。
//  - 每块跑 [first, first+n)：能接受区间的原版循环（0x118FC00、0x116F610）一次调用，
//    其余逐个下标调用，与原版 worker 的 fn(arr, i, 1) 一样。
//  - 任何线程跑作业时 MXCSR 都换成本池 worker 的值（新线程的默认值，与原版 worker 相同），跑完换回。
#include <Windows.h>
#include <immintrin.h>
#include <atomic>
#include <cstdint>

#pragma warning(push)
#pragma warning(disable:4324)   // alignas 填充
namespace crew::scenepool {
using Loop=void(*)(void*,int,int);

// ---- 票据 ----
constexpr unsigned kEpochBits=24,kCountBits=20,kCursorBits=20;
constexpr std::uint64_t kCursorMask=(1ull<<kCursorBits)-1,kCountMask=(1ull<<kCountBits)-1;
constexpr unsigned kMaxChunks=static_cast<unsigned>(kCountMask);
constexpr std::uint64_t MakeTicket(std::uint32_t epoch,unsigned count,unsigned cursor) noexcept {
    return (std::uint64_t{epoch}<<(kCountBits+kCursorBits))|(std::uint64_t{count}<<kCursorBits)|cursor;
}
constexpr std::uint32_t EpochOf(std::uint64_t t) noexcept {return static_cast<std::uint32_t>(t>>(kCountBits+kCursorBits));}
constexpr unsigned CountOf(std::uint64_t t) noexcept {return static_cast<unsigned>((t>>kCursorBits)&kCountMask);}
constexpr unsigned CursorOf(std::uint64_t t) noexcept {return static_cast<unsigned>(t&kCursorMask);}
constexpr bool Claimable(std::uint64_t t) noexcept {return CursorOf(t)<CountOf(t);}
constexpr std::uint32_t NextEpoch(std::uint32_t e) noexcept {return (e+1)&((1u<<kEpochBits)-1);}

// 每块的宽度：参与线程（worker + 调用线程）每人大约 4 块，最多 64 个作业一块；块数不超过票据能放下的。
constexpr int ChunkWidth(int jobs,unsigned participants) noexcept {
    if(jobs<=0)return 1;
    int w=jobs/static_cast<int>(participants*4);
    if(w<1)w=1;
    if(w>64)w=64;
    while(static_cast<unsigned>((jobs-1)/w+1)>kMaxChunks)w*=2;
    return w;
}
constexpr unsigned Chunks(int jobs,int width) noexcept {return jobs<=0 ? 0u : static_cast<unsigned>((jobs-1)/width+1);}

struct Stats {
    std::atomic<unsigned> batches{0},inlined{0},jobs{0},chunks{0},callerChunks{0},wakes{0},joinSleeps{0};
    std::atomic<long long> ticks{0},waitTicks{0};
    void Reset() noexcept {
        batches=0;inlined=0;jobs=0;chunks=0;callerChunks=0;wakes=0;joinSleeps=0;ticks=0;waitTicks=0;
    }
};

inline long long Qpc() noexcept {LARGE_INTEGER v;QueryPerformanceCounter(&v);return v.QuadPart;}

struct alignas(64) Pool {
    // ---- 热字段各占一行 ----
    alignas(64) std::atomic<std::uint64_t> ticket{0};
    alignas(64) std::atomic<int> pending{0};        // 已发布、尚未报告完成的块
    std::atomic<int> joinWaiting{0};                // 调用线程宣布要睡在 pending 上
    alignas(64) std::atomic<int> sleepers{0};       // 宣布要睡在 ticket 上的 worker
    std::atomic<bool> quit{false};
    // ---- 本批描述：派发线程在发布前写，CAS 领到块的线程只在跑这一块时读 ----
    alignas(64) Loop loop=nullptr;
    void* data=nullptr;
    int jobs=0,width=1;
    unsigned fullChunks=0;                         // 前缀用 width，最后一轮用更小的块平衡收尾
    int tailWidth=1;
    bool ranges=false;
    // ---- 配置（Init 后不变）----
    unsigned workers=0;
    unsigned mxcsr=0x1F80;
    long long workerSpinTicks=0,joinSpinTicks=0;    // QPC 刻度
    std::atomic<bool> busy{false};                  // 一个派发线程独占（派发到汇合）
    std::uint32_t epoch=0;                          // 只由持有 busy 的线程改
    Stats stats;
    bool measure=false;

    void SetSpin(double workerUs,double joinUs) noexcept {
        LARGE_INTEGER f;QueryPerformanceFrequency(&f);
        workerSpinTicks=static_cast<long long>(workerUs*1e-6*static_cast<double>(f.QuadPart));
        joinSpinTicks=static_cast<long long>(joinUs*1e-6*static_cast<double>(f.QuadPart));
    }

    // 一块作业；MXCSR 由调用者换好。
    void RunChunk(unsigned chunk) const noexcept {
        const int part=chunk<fullChunks ? width : tailWidth;
        const int first=chunk<fullChunks ? static_cast<int>(chunk)*width :
            static_cast<int>(fullChunks)*width+static_cast<int>(chunk-fullChunks)*tailWidth;
        const int n=(jobs-first<part) ? jobs-first : part;
        if(ranges)loop(data,first,n);
        else for(int i=0;i<n;++i)loop(data,first+i,1);
    }
    // 仍然逐块认领，不预占以后的块。pending 只有汇合需要，不参与分配。
    // CAS 第一次成功后，至少一块尚未归还，故此轮不会跨批。每个参与者只需
    // 一次 RMW 发布所有写入，归还后不得再读 loop、data、measure 等描述。
    void Drain(std::uint64_t& t,bool caller) noexcept {
        int finished=0;
        while(Claimable(t)) {
            if(!ticket.compare_exchange_weak(t,t+1,std::memory_order_acq_rel,std::memory_order_acquire))continue;
            RunChunk(CursorOf(t));
            ++finished;
            t=ticket.load(std::memory_order_acquire);
        }
        if(!finished)return;
        if(caller && measure)stats.callerChunks.fetch_add(static_cast<unsigned>(finished),std::memory_order_relaxed);
        if(pending.fetch_sub(finished,std::memory_order_seq_cst)==finished && joinWaiting.load(std::memory_order_seq_cst))
            WakeByAddressSingle(&pending);
    }

    // ---- worker 线程主循环（Stop 后返回）----
    void WorkerMain() noexcept {
        std::uint64_t t=ticket.load(std::memory_order_acquire);
        for(;;) {
            if(quit.load(std::memory_order_acquire))return;
            if(Claimable(t)) {
                // The preceding animation or scene range may have left
                // exception flags set. Start every new batch clean.
                _mm_setcsr(mxcsr);
                Drain(t,false);
                continue;
            }
            // 没得领：短自旋等下一批（批与批常常挨着），再睡。
            const std::uint64_t seen=t;
            if(workerSpinTicks>0) {
                const auto now=Qpc();
                const auto until=now+workerSpinTicks;
                const auto early=now+workerSpinTicks/4;
                for(unsigned i=1;;++i) {
                    _mm_pause();
                    t=ticket.load(std::memory_order_acquire);
                    if(t!=seen)break;
                    if((i&31)==0) {
                        // 本批已领空且还未完成，新批尚不能发布。这里的 pending
                        // 只影响自旋时长，睡前仍按原协议登记并复查票据。
                        const auto at=Qpc();
                        if(at>=until || (at>=early && pending.load(std::memory_order_relaxed)>0))break;
                    }
                }
                if(t!=seen)continue;
            }
            sleepers.fetch_add(1,std::memory_order_seq_cst);
            t=ticket.load(std::memory_order_seq_cst);
            if(t==seen && !quit.load(std::memory_order_seq_cst)) {
                std::uint64_t compare=seen;
                WaitOnAddress(&ticket,&compare,sizeof(compare),INFINITE);
            }
            sleepers.fetch_sub(1,std::memory_order_seq_cst);
            t=ticket.load(std::memory_order_acquire);
        }
    }

    // 关闭（只用于测试与插件卸载前）：叫醒所有 worker，让它们返回。调用者再等线程句柄。
    void Stop() noexcept {
        quit.store(true,std::memory_order_seq_cst);
        ticket.fetch_add(std::uint64_t{1}<<(kCountBits+kCursorBits),std::memory_order_seq_cst);
        WakeByAddressAll(&ticket);
    }

    // ---- 派发线程 ----
    // 占用本池；已被占用（别的线程正在派发，或本线程嵌套）返回 false，调用者走原版。
    bool Acquire() noexcept {return !busy.exchange(true,std::memory_order_acquire);}

    // 发布一批（已 Acquire）。jobs>0。help：调用线程汇合时会自己领块（少叫醒一个 worker）。
    void Publish(Loop fn,void* records,int count,bool rangeLoop,bool help=true) noexcept {
        loop=fn;data=records;jobs=count;ranges=rangeLoop;
        width=ChunkWidth(count,workers+1);
        unsigned chunks=Chunks(count,width);
        fullChunks=chunks;
        tailWidth=width;
        // 模型动画的单项耗时不均。保留大块前缀，只把最后一轮拆细；
        // 下标连续且逐块领取，尾段块数放不进票据时用原来的划分。
        const unsigned wave=workers+1;
        if(width>=16 && chunks>wave) {
            const unsigned prefix=chunks-wave;
            const int left=count-static_cast<int>(prefix)*width;
            const int smaller=width/4;
            const unsigned tail=Chunks(left,smaller);
            if(tail<=kMaxChunks-prefix) {
                fullChunks=prefix;
                tailWidth=smaller;
                chunks=prefix+tail;
            }
        }
        pending.store(static_cast<int>(chunks),std::memory_order_relaxed);
        epoch=NextEpoch(epoch);
        ticket.store(MakeTicket(epoch,chunks,0),std::memory_order_seq_cst);
        if(measure) {
            stats.batches.fetch_add(1,std::memory_order_relaxed);
            stats.jobs.fetch_add(static_cast<unsigned>(count),std::memory_order_relaxed);
            stats.chunks.fetch_add(chunks,std::memory_order_relaxed);
        }
        // 调用线程自己会领一块时只为其余的块叫人。
        const unsigned want=help ? chunks-1 : chunks;
        if(want==0)return;
        const int asleep=sleepers.load(std::memory_order_seq_cst);
        if(asleep<=0)return;
        if(want>=static_cast<unsigned>(asleep))WakeByAddressAll(&ticket);
        else for(unsigned i=0;i<want;++i)WakeByAddressSingle(&ticket);
        if(measure)stats.wakes.fetch_add(want<static_cast<unsigned>(asleep) ? want : static_cast<unsigned>(asleep),std::memory_order_relaxed);
    }

    // 汇合（已 Publish）：帮着跑，等最后几块跑完，释放本池。返回后本批每个作业都已跑完，其写入对本线程可见。
    // help=false：只等（A/B 测量用），作业全由 worker 跑。
    void Join(bool help=true) noexcept {
        if(help || workers==0) {
            const unsigned saved=_mm_getcsr();
            if(saved!=mxcsr)_mm_setcsr(mxcsr);
            std::uint64_t t=ticket.load(std::memory_order_acquire);
            if(EpochOf(t)==epoch)Drain(t,true);
            // Even when the caller entered with the pool's MXCSR,
            // a job may have raised sticky floating-point flags.
            _mm_setcsr(saved);
        }
        const long long idle=measure ? Qpc() : 0;
        if(pending.load(std::memory_order_acquire)!=0) {
            if(joinSpinTicks>0) {
                const long long until=Qpc()+joinSpinTicks;
                for(unsigned i=1;pending.load(std::memory_order_acquire)!=0;++i) {
                    _mm_pause();
                    if((i&31)==0 && Qpc()>=until)break;
                }
            }
            // 自旋期间已经完成就不写等待标志。登记后仍用 seq_cst 复查，
            // 包括虚假唤醒后的每次重试，和最后一名完成者的通知配对。
            if(pending.load(std::memory_order_acquire)!=0) {
                joinWaiting.store(1,std::memory_order_seq_cst);
                for(;;) {
                    int v=pending.load(std::memory_order_seq_cst);
                    if(v==0)break;
                    if(measure)stats.joinSleeps.fetch_add(1,std::memory_order_relaxed);
                    WaitOnAddress(&pending,&v,sizeof(v),INFINITE);
                }
                joinWaiting.store(0,std::memory_order_relaxed);
            }
        }
        // pending 的最后一次减（seq_cst RMW）与这里的读同步：各块的写入此后可见。
        std::atomic_thread_fence(std::memory_order_acquire);
        if(measure)stats.waitTicks.fetch_add(Qpc()-idle,std::memory_order_relaxed);
        busy.store(false,std::memory_order_release);
    }

    // 少量作业：调用线程直接跑（同样换 MXCSR），不碰票据，不需 Acquire。
    void RunInline(Loop fn,void* records,int count,bool rangeLoop,bool counted) noexcept {
        const unsigned saved=_mm_getcsr();
        if(saved!=mxcsr)_mm_setcsr(mxcsr);
        if(rangeLoop)fn(records,0,count);
        else for(int i=0;i<count;++i)fn(records,i,1);
        _mm_setcsr(saved);
        if(counted) {
            stats.inlined.fetch_add(1,std::memory_order_relaxed);
            stats.jobs.fetch_add(static_cast<unsigned>(count),std::memory_order_relaxed);
        }
    }
};

// 作业数少于它就由调用线程直接跑：一个作业时唤醒任何线程都只是开销。
constexpr int kInlineBelow=2;
}  // namespace crew::scenepool
#pragma warning(pop)
