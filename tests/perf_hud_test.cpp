// The performance panel's means (src/perf_hud.h Means): the step's phases a step, the draw parts and the frame a frame,
// the rest never negative, nothing divided by zero.
#include "perf_hud.h"
#include "plugin_work_probe.h"
#include <thread>

#include <cmath>
#include <cstdio>

namespace {
int failures=0;
void Near(double got,double want,const char* what) {
    if(std::fabs(got-want)>1e-9){std::printf("FAIL %s: %.6f, want %.6f\n",what,got,want);++failures;}
}
}  // namespace

int main() {
    using namespace crew::perfhud;
    {
        crew::perfprobe::work::Combat events;
        auto fire=[&events] {for(int i=0;i<10000;++i)events.Hit(L"giantspider01");};
        std::thread soldier(fire);
        fire();
        soldier.join();
        events.Hit(nullptr);
        const auto counts=events.TakeHits();
        Near(counts.total,20001,"hit total includes unknown sources");
        Near(counts.used,1,"same species shares a single log row");
        Near(counts.sources[0].hits,20000,"all hits from both threads");
        events.Hit(L"frog");
        Near(events.TakeHits().sources[0].hits,1,"a reused bin starts fresh");
        Near(events.TakeHits().total,0,"only count each event once");
        char names[crew::perfprobe::work::HitCounts::bytes];
        Near(counts.Format(names),1,"anonymous hits in batch");
        Near(std::strcmp(names,"giantspider01:20000"),0,"one named row");
        for(const auto* who:{L"GIANTANT01",L"giantspider01",L"giantbee01charge",L"e506_biggrey_af",
                             L"e507_goldufo",L"giantant01",L"?",L"bad:key",L"a_123456789012345678901234567890123456789"})
            events.Hit(who);
        const auto five=events.TakeHits();
        Near(five.total,9,"all hostile hits recorded");
        Near(five.used,5,"five groups only");
        Near(five.Format(names),3,"invalid names not attributed");
        Near(std::strcmp(names,"giantant01:2,giantspider01:1,giantbee01charge:1,e506_biggrey_af:1,e507_goldufo:1"),0,"all five bins");
        for(int i=0;i<18;++i) {
            wchar_t name[]={L'k',static_cast<wchar_t>(L'a'+i),0};
            events.Hit(name);
        }
        events.Hit(L"ka");
        const auto full=events.TakeHits();
        Near(full.used,full.capacity,"bounded source list");
        Near(full.Format(names),18-full.capacity,"over-capacity hits are still counted");
        Near(full.sources[0].hits,2,"full list still accepts known sources");
        events.Hit(L"previous_mission");events.Hit(nullptr);events.Clear();
        Near(events.TakeHits().Format(names),0,"clear between missions");
        Near(std::strcmp(names,"-"),0,"fresh empty row");
        std::atomic<bool> done{false};
        std::thread producer([&]{fire();done.store(true);});
        unsigned total=0,marked=0;
        auto drain=[&] {
            const auto r=events.TakeHits();
            total+=r.total;
            for(unsigned i=0;i<r.used;++i)marked+=r.sources[i].hits;
        };
        while(!done.load()){drain();std::this_thread::yield();}
        producer.join();drain();
        Near(total,10000,"no hit lost crossing publish boundaries");
        Near(marked,total,"named and total events cross windows together");
    }
    {   // 10 frames of 20 ms (1 tick = 1 ms), 30 steps; each step 5 ms in its phases; a frame 2 ms in its draw parts
        Period p{};
        p.frames=10;p.steps=30;p.frameSum=200;p.frameWorst=35;
        p.scope[kAi]=30;p.scope[kPre]=60;p.scope[kHavok]=15;p.scope[kObject]=30;p.scope[kCamera]=15;
        p.scope[kSafe]=5;p.scope[kRender]=15;
        const Readout r=Means(p,1.0);
        Near(r.frameMs,20,"frame");Near(r.worstMs,35,"worst");Near(r.fps,50,"fps");Near(r.stepsPerFrame,3,"steps a frame");
        Near(r.scopeMs[kAi],1,"ai");Near(r.scopeMs[kPre],2,"pre");Near(r.stepMs,5,"step");
        Near(r.scopeMs[kSafe],0.5,"safe");Near(r.scopeMs[kRender],1.5,"render");
        Near(r.restMs,20-3*5-0.5-1.5,"rest");
    }
    {   // the phases over the frame (steps of a frame before the window): the rest is 0, not negative
        Period p{};
        p.frames=1;p.steps=3;p.frameSum=10;p.frameWorst=10;p.scope[kPre]=30;
        Near(Means(p,1.0).restMs,0,"rest clamped");
    }
    {   // nothing yet
        const Readout r=Means(Period{},1.0);
        Near(r.frameMs,0,"no frames");Near(r.stepMs,0,"no steps");Near(r.fps,0,"no fps");
    }
    {   // QPC ticks: 10 MHz
        Period p{};
        p.frames=1;p.frameSum=166667;p.frameWorst=166667;
        Near(Means(p,1e-4).frameMs,16.6667,"ticks to ms");
    }
    if(failures)return 1;
    std::puts("perf hud means ok");
    return 0;
}
