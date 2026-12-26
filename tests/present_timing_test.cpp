#include "present_timing.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>

using namespace crew::perfprobe::timing;
namespace {
int failures=0;
#define CHECK(test) do {if(!(test)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#test);}}while(0)
constexpr Tick hz=1000000;
constexpr double tickMs=1000./hz;
bool Near(double a,double b) {return std::fabs(a-b)<1e-8;}

void Boundaries() {
    static_assert(!Over160(62500,10000000) && Over160(62501,10000000));
    static_assert(!Over160(62500,10000001) && Over160(62501,10000001));
    static_assert(!Over160(62499,9999999) && Over160(62500,9999999));
    Inbox q;
    Window w;
    Histograms h;
    q.Push(9000,10000,8000,0);
    q.Drain(w,&h,hz);
    CHECK(w.presents==1 && w.gapCount==0 && !w.paired && !w.unpaired);
    CHECK(w.GapMs(tickMs)==0 && h.gap.Percentile(w.gapCount,95)==-1.);
    q.Push(14000,15000,13000,0);
    q.Push(19000,20000,18000,8000);
    q.Drain(w,&h,hz);
    CHECK(w.presents==3 && w.gapCount==2 && w.paired==1 && !w.unpaired && w.late160==0);
    CHECK(Near(w.GapMs(tickMs),5) && w.callTicks==3000 && w.callWorst==1000);
    CHECK(w.ownTicks==2000 && w.prev2Ticks==12000 && w.prev2Worst==12000);
    CHECK(Near(h.own.Percentile(w.paired,95),2) && Near(h.prev2.Percentile(w.paired,99),12));

    // The first call after a report *does* have a previous Present.
    w={};h.Clear();
    q.Push(27000,28000,26000,13000);
    q.Drain(w,&h,hz);
    CHECK(w.presents==1 && w.gapCount==1 && Near(w.GapMs(tickMs),8));
    CHECK(Near(h.gap.Percentile(w.gapCount,99),8));
    q.Push(34000,35000,0,0); // unpaired: count only call and gap
    q.Drain(w,&h,hz);
    CHECK(w.presents==2 && w.paired==1 && w.unpaired==1 && w.gapCount==2 && w.late160==2);
    CHECK(Near(w.GapMs(tickMs),7.5) && w.gapWorst==8000);
    CHECK(Near(h.prev2.Percentile(w.paired,95),15) && !q.TakeDropped());
}
void Distribution() {
    Inbox q;
    Window w;
    Histograms h;
    Tick t=1000000;
    q.Push(t,t,t,0);
    q.Drain(w,&h,hz);w={};
    for(int i=1;i<=100;++i) {
        t+=i*100;
        q.Push(t-1,t,t-i*200,t-i*3000);
        q.Drain(w,&h,hz);
    }
    CHECK(w.gapCount==100 && w.paired==100 && Near(w.GapMs(tickMs),5.05));
    CHECK(Near(h.gap.Percentile(100,95),9.5) && Near(h.gap.Percentile(100,99),9.9));
    CHECK(Near(h.own.Percentile(100,95),19) && Near(h.own.Percentile(100,99),19.8));
    CHECK(Near(h.prev2.Percentile(100,95),285) && Near(h.prev2.Percentile(100,99),297));
    h.Clear();
    h.gap.Add(7000,10000000);
    CHECK(Near(h.gap.Percentile(1,99),.7));
    h.gap.Add(7001,10000000);
    CHECK(Near(h.gap.Percentile(2,99),.8));
    h.Clear();
    for(Tick ticks:{0,1,255990,256000,256010,4096000,13648200})h.gap.Add(ticks,hz);
    CHECK(Near(h.gap.Percentile(7,1),0) && Near(h.gap.Percentile(7,25),.1));
    CHECK(Near(h.gap.Percentile(7,50),256) && Near(h.gap.Percentile(7,70),257));
    CHECK(Near(h.gap.Percentile(7,85),4096) && Near(h.gap.Percentile(7,99),13648.2));
}
void Pressure() {
    // Exhaust the queue without a consumer. Keep existing samples, expose
    // any loss, and use the last actual Present as the next gap's anchor.
    Inbox q;Window w;
    for(int i=1;i<=500;++i)q.Push(i*10-2,i*10,i*10-4,i*10-6);
    q.Drain(w,nullptr,hz);
    const unsigned drops=q.TakeDropped();
    CHECK(drops && w.presents+drops==500 && !q.TakeDropped());
    w={};q.Push(5008,5010,5006,5004);q.Drain(w,nullptr,hz);
    CHECK(w.gapCount==1 && w.gapTicks==10 && w.paired==1 && w.prev2Ticks==6);

    std::atomic<bool> done{false};
    constexpr unsigned count=200000;
    std::thread render([&]{
        for(unsigned i=1;i<=count;++i) {
            const Tick t=5010+i*10;
            q.Push(t-2,t,t-4,t-6);
        }
        done.store(true,std::memory_order_release);
    });
    w={};
    while(!done.load(std::memory_order_acquire))q.Drain(w,nullptr,hz);
    render.join();q.Drain(w,nullptr,hz);
    CHECK(w.presents && w.presents+q.TakeDropped()==count && w.gapCount==w.presents && w.paired==w.presents);
    CHECK(w.callTicks==2*w.presents && w.gapTicks==10*w.presents && w.prev2Ticks==6*w.presents);
}
}
int main() {
    Boundaries();Distribution();Pressure();
    std::printf("present_timing: %d failures\n",failures);
    return failures ? 1 : 0;
}
