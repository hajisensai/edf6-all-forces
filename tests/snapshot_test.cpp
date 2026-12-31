// src/snapshot.h: a reader sees whole snapshots only, whatever the two threads' speeds; the writer never waits and never
// finds the slots full; object numbers differ after a reuse; a cut, a birth, a clear and a stall are not blended over.
#include "snapshot.h"
#include "worker_pool.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>

namespace {
using namespace crew::snapshot;
int failures=0;
void Expect(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}

// Every row of step t is a function of t, so a torn or reused block shows.
std::uint32_t Word(std::uint64_t tick,std::uint32_t i) { return static_cast<std::uint32_t>(tick*2654435761u)^(i*40503u); }
constexpr std::uint32_t kShared=64;      // Materials is rewritten every 16th step and referred to between
std::uint32_t RowsOf(std::uint64_t tick) { return 1+static_cast<std::uint32_t>(tick*97%3000); }
struct Fill { std::uint32_t* rows; std::uint64_t tick; };
void FillRows(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept {
    auto& f=*static_cast<Fill*>(ctx);
    for(auto i=begin;i<end;++i)f.rows[i]=Word(f.tick,i);
}
bool Whole(const Snapshot& s) {
    const auto t=s.Header().tick;
    const auto* rows=s.Data<std::uint32_t>(Section::Poses);
    if(!rows || s.Rows(Section::Poses)!=RowsOf(t) || s.Header().qpc!=static_cast<std::int64_t>(t*100))return false;
    for(std::uint32_t i=0;i<RowsOf(t);++i)if(rows[i]!=Word(t,i))return false;
    const auto* shared=s.Data<std::uint32_t>(Section::Materials);
    if(!shared)return s.Rows(Section::Materials)==0;   // the first steps after a clear have none to refer to
    for(std::uint32_t i=0;i<kShared;++i)if(shared[i]!=Word(t&~15ull,i))return false;
    return true;
}

struct Run {
    SnapshotBuffer buffer;
    std::atomic<std::uint64_t> tick{0},clearedAt{0};
    std::atomic<bool> stop{false};
    std::atomic<int> torn{0},order{0},stale{0},views{0},pairs{0};
    int readerSleep=0,writerSleep=0,steps=0,clearEvery=0;
    bool exact=false;
};
bool Write(SnapshotBuffer& b,std::uint64_t t,bool parallel) {
    if(!b.Begin())return false;
    SnapshotWriter w(b);
    Fill f{w.Reserve<std::uint32_t>(Section::Poses,RowsOf(t)),t};
    if(parallel)crew::workers::ParallelFor(crew::workers::Lane::Sim,RowsOf(t),256,&FillRows,&f);
    else FillRows(&f,0,RowsOf(t));
    if((t&15)==0) {
        auto* m=w.Reserve<std::uint32_t>(Section::Materials,kShared);
        for(std::uint32_t i=0;i<kShared;++i)m[i]=Word(t,i);
    } else w.ReusePrevious(Section::Materials);
    SnapshotHeader h;
    h.tick=t;h.qpc=static_cast<std::int64_t>(t*100);
    return b.Publish(h);
}
DWORD WINAPI Reader(void* p) {
    auto& r=*static_cast<Run*>(p);
    std::mt19937 rng(7);
    std::uint64_t last=0;
    while(!r.stop.load()) {
        const auto cleared=r.clearedAt.load();
        const auto now=r.tick.load();
        // Mostly just behind the newest, sometimes long ago or in the future.
        const auto back=static_cast<std::int64_t>(rng()%600)-50;
        const auto moment=static_cast<std::int64_t>(now*100)-back;
        const auto v=r.exact ? r.buffer.AcquireLast(now,.25f) : r.buffer.Acquire(moment);
        if(!v)continue;
        if(r.exact && (v.cur->Header().tick!=now || (v.prev && (v.gap>4u || v.alpha!=.25f))))++r.order;
        ++r.views;
        const auto check=[&] {
            if(!Whole(*v.cur) || (v.prev && !Whole(*v.prev)))++r.torn;
        };
        check();
        if(v.cur->Header().tick<=cleared)++r.stale;
        if(v.prev) {
            ++r.pairs;
            const auto a=v.prev->Header(),b=v.cur->Header();
            if(a.tick>=b.tick || v.gap!=b.tick-a.tick || b.cutAll || v.alpha<0 || v.alpha>1)++r.order;
            // Not across a clear: the first one after it is a cut.
            if(a.tick<=cleared)++r.stale;
        }
        if(r.readerSleep){Sleep(static_cast<DWORD>(r.readerSleep));check();}   // held while the writer laps it
        last=v.cur->Header().tick;
    }
    r.buffer.Release();
    (void)last;
    return 0;
}
void Threads(const char* what,int readerSleep,int writerSleep,int steps,int clearEvery,bool exact=false) {
    auto run=std::make_unique<Run>();
    run->readerSleep=readerSleep;run->writerSleep=writerSleep;run->exact=exact;
    const HANDLE t=CreateThread(nullptr,0,&Reader,run.get(),0,nullptr);
    int written=0;
    for(int i=1;i<=steps;++i) {
        const auto tick=static_cast<std::uint64_t>(i);
        if(clearEvery && i%clearEvery==0) {
            run->buffer.Clear();
            run->clearedAt.store(tick-1);
        }
        written+=Write(run->buffer,tick,i%8==0);
        run->tick.store(tick);
        if(writerSleep && i%16==0)Sleep(static_cast<DWORD>(writerSleep));
    }
    // A fast writer can end before the reader ran: leave it the last ones.
    const auto start=GetTickCount64();
    while(run->views.load()<5 && GetTickCount64()-start<5000)Sleep(1);
    run->stop.store(true);
    WaitForSingleObject(t,INFINITE);
    CloseHandle(t);
    const auto c=run->buffer.Counts();
    std::printf("%s: %d steps, %d views, %d pairs\n",what,written,run->views.load(),run->pairs.load());
    Expect(written==steps && !c.dropped && !c.failed,what);
    Expect(!run->torn.load(),"every view whole, also after being held");
    Expect(!run->order.load(),"the pair in order, its gap and alpha right, no cut inside");
    Expect(!run->stale.load(),"nothing from before a clear");
    Expect(run->views.load()>=5,"the reader ran");
}

void Views() {
    SnapshotBuffer b;
    Expect(!b.Acquire(0),"nothing published: no view");
    for(std::uint64_t t=1;t<=3;++t)Write(b,t,false);
    auto v=b.Acquire(250);
    Expect(v.cur && v.cur->Header().tick==3 && v.prev && v.prev->Header().tick==2 && v.gap==1 && v.alpha==0.5f && !v.starved,
           "between two steps");
    v=b.Acquire(900);
    Expect(v.starved && v.cur->Header().tick==3 && v.alpha==1.f,"past the newest: held there");
    v=b.Acquire(50);
    Expect(v.cur->Header().tick==1 && !v.prev,"before the oldest: it alone");
    // The reader keeps 1; the writer goes on round it.
    for(std::uint64_t t=4;t<=40;++t)Expect(Write(b,t,false),"never full");
    Expect(v.cur->Header().tick==1 && Whole(*v.cur),"the held one untouched");
    b.Release();
    b.Clear();
    Expect(!b.Acquire(4000),"cleared");
    Write(b,41,false);
    v=b.Acquire(4000);
    Expect(v.cur && v.cur->Header().cutAll==1 && !v.prev,"the first after a clear is a cut");
    Write(b,42,false);
    v=b.Acquire(4150);
    Expect(v.prev && v.prev->Header().tick==41 && !v.cur->Header().cutAll,"then pairs again");
    Write(b,45,false);
    v=b.Acquire(4350);
    Expect(v.gap==3 && v.alpha==0.5f,"steps left out: by the gap");
    // Both sides of the interpolation must stay live when the writer wraps.
    for(std::uint64_t t=46;t<=56;++t)Expect(Write(b,t,false),"a reader may hold a pair");
    Expect(v.cur->Header().tick==45 && v.prev->Header().tick==42 && Whole(*v.cur) && Whole(*v.prev),
           "both halves of the pair are pinned");
    b.Release();
    // A section written twice fails that step alone.
    b.Begin();
    b.Reserve(Section::Roots,1,80);b.Reserve(Section::Roots,1,80);
    Expect(!b.Publish({}) && b.Counts().failed==1,"two writers for one section refused");
    Expect(Write(b,57,false),"and the next step goes on");
    Expect(b.Begin() && !b.Reserve(Section::Effects,~0u,~0u) &&
           !b.Publish({}) && b.Counts().failed==2,"an unrepresentable block drops the publication");
    Expect(Write(b,58,false) && Whole(*b.Acquire(5800).cur),"failed allocation does not poison the next step");
}

void ExactStep() {
    SnapshotBuffer b;
    for(std::uint64_t t=1;t<=5;++t)Expect(Write(b,t,false),"publish for exact tick");
    auto v=b.AcquireLast(3,.25f);
    Expect(v && v.cur->Header().tick==3 && v.prev && v.prev->Header().tick==2 &&
           v.gap==1 && v.alpha==.25f,"not always the newest publication");
    v=b.AcquireLast(5,-1.f);
    Expect(v && v.cur->Header().tick==5 && v.prev && v.prev->Header().tick==4 &&
           v.alpha==0.f,"pair at alpha zero");
    for(std::uint64_t t=6;t<=21;++t)Expect(Write(b,t,false),"the writer can wrap a pinned pair");
    Expect(v && v.prev && v.cur->Header().tick==5 && v.prev->Header().tick==4 &&
           Whole(*v.cur) && Whole(*v.prev),"the exact pair remains live");
    Expect(!b.AcquireLast(3,.25f) && !b.AcquireLast(22,.25f),"no stale or future substitute");
    v=b.AcquireLast(21,1.5f);
    Expect(v && v.alpha==1.f && v.prev && v.prev->Header().tick==20,"alpha cannot extrapolate");
    Write(b,25,false);
    v=b.AcquireLast(25,.5f);
    Expect(v && v.prev && v.gap==4 && v.alpha==.5f,"four-step gap is allowed");
    Write(b,30,false);v=b.AcquireLast(30,.5f);
    Expect(v && !v.prev && v.alpha==1.f,"larger gap never interpolates");
    SnapshotHeader h;h.tick=31;h.cutAll=1;
    Expect(b.Begin() && b.Publish(h),"explicit cut");
    v=b.AcquireLast(31,.1f);
    Expect(v && !v.prev && v.alpha==1.f,"a cut is current alone");
    b.Clear();
    Expect(!b.AcquireLast(31,.5f),"cleared window");
    Write(b,1,false);
    v=b.AcquireLast(1,.5f);
    Expect(v && !v.prev && v.alpha==1.f,"new mission cannot pair with a recycled number");
}

int holds=0,drops=0;
std::map<void*,int> weak;
void Hold(void* c) noexcept { ++holds;++weak[c]; }
void Drop(void* c) noexcept { ++drops;--weak[c]; }

// A random crowd over few addresses: births, deaths and addresses used again within one step.
void Ids() {
    std::mt19937 rng(1231);
    {
        ObjectIds ids(&Hold,&Drop);
        struct Life { std::uintptr_t control=0; ObjId id; };
        constexpr int kPlaces=200;
        std::vector<Life> live(kPlaces);
        std::vector<ObjId> all;                    // every number ever given
        std::map<std::pair<std::uint32_t,std::uint32_t>,std::uintptr_t> owner;
        std::uintptr_t nextControl=0x1000;
        bool ok=true;
        SnapshotBuffer b;
        RowIndex rows;
        std::vector<ObjId> before;
        for(int step=1;step<=3000;++step) {
            for(auto& l:live) {
                const auto dice=rng()%100;
                if(dice<4)l.control=0;                                     // gone
                else if(dice<8 || (!l.control && dice<40))l.control=nextControl+=16;   // born, or another in its place
            }
            std::vector<ObjId> now;
            for(int i=0;i<kPlaces;++i) {
                auto& l=live[static_cast<std::size_t>(i)];
                if(!l.control)continue;
                bool fresh=false;
                const auto id=ids.Take(reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x100000+i*64)),reinterpret_cast<void*>(l.control),fresh);
                auto& o=owner[{id.slot,id.generation}];
                ok&=fresh ? o==0 : o==l.control;                          // a number belongs to one life
                o=l.control;
                ok&=id.generation!=0;
                now.push_back(id);
            }
            ids.Sweep();
            ok&=ids.Size()==now.size() && ids.Slots()<=kPlaces*2;
            // Pairing: exactly the ones in both steps, whatever their order.
            std::shuffle(now.begin(),now.end(),rng);
            b.Begin();
            auto* r=static_cast<RootRow*>(b.Reserve(Section::Roots,static_cast<std::uint32_t>(now.size()*2),sizeof(RootRow)));
            for(std::size_t i=0;i<now.size();++i)for(std::uint16_t p=0;p<2;++p) {
                r[i*2+p]={};
                r[i*2+p].id=now[i];r[i*2+p].part=p;r[i*2+p].parts=2;
            }
            SnapshotHeader h;
            h.tick=static_cast<std::uint64_t>(step);h.qpc=step*100;
            b.Publish(h);
            const auto v=b.Acquire(step*100-50);
            if(v.prev) {
                rows.Build(v.prev);
                const auto* cur=v.cur->Data<RootRow>(Section::Roots);
                for(std::uint32_t i=0;i<v.cur->Rows(Section::Roots);++i) {
                    const auto* old=rows.Find(cur[i]);
                    const bool there=std::find(before.begin(),before.end(),cur[i].id)!=before.end();
                    ok&=there==(old!=nullptr) && (!old || (old->id==cur[i].id && old->part==cur[i].part));
                }
            } else ok&=step==1;
            before=now;
        }
        Expect(ok,"3000 steps of births, deaths and reused addresses: one number a life, pairs by it alone");
    }
    bool even=holds==drops;
    for(const auto& w:weak)even&=w.second==0;
    Expect(even && holds>1000,"every weak count given back");
}

void Clock() {
    StepClock c(100.0);
    bool restarted=false;
    std::mt19937 rng(3);
    c.Step(0,restarted);
    Expect(restarted,"the first starts it");
    // Frames of two steps in a burst, late by up to 40.
    double now=0;std::int64_t last=0;
    bool steady=true;
    for(int i=0;i<2000;++i) {
        now+=200;
        for(int k=0;k<2;++k) {
            const auto t=c.Step(static_cast<std::int64_t>(now+rng()%40+k),restarted);
            if(i>200){const auto d=t-last;steady&=d>60 && d<140 && !restarted;}
            last=t;
        }
    }
    Expect(steady,"bursts come out evenly");
    // The simulation at half speed: followed, not outrun.
    int restarts=0;
    bool onward=true;
    for(int i=0;i<4000;++i) {
        now+=200;
        const auto t=c.Step(static_cast<std::int64_t>(now),restarted);
        restarts+=restarted;onward&=t>last;last=t;
    }
    Expect(!restarts && onward,"slowing down is no stall and never goes back");
    Expect(c.Period()>190 && c.Period()<210 && now-static_cast<double>(last)<100,"a slow simulation's own rate");
    now+=5000;
    c.Step(static_cast<std::int64_t>(now),restarted);
    Expect(restarted,"a stall starts it again");
}
}  // namespace

int main() {
    Views();
    ExactStep();
    Threads("exact tick between publications",0,0,20000,37,true);
    Threads("fast writer, fast reader",0,0,60000,0);
    Threads("fast writer, slow reader",7,0,60000,0);
    Threads("slow writer, fast reader",0,1,6000,0);
    Threads("both paced, cleared often",1,1,8000,37);
    Threads("fast writer cleared often",0,0,60000,11);
    Ids();
    Clock();
    crew::workers::Shutdown();
    if(failures){std::printf("snapshot: %d failure(s)\n",failures);return 1;}
    std::printf("snapshot: ok\n");
    return 0;
}
