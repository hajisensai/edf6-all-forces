// The observer receives snapshots only. No game runtime, equipment
// changes, fake damage callbacks or movement commands are used here.
#include "streamworld_shift_recovery.h"
#include <cstdio>
using namespace swshift::recovery;
namespace {
int tests=0,failures=0;
#define CHECK(c) do{++tests;if(!(c)){++failures;std::printf("FAIL %d %s\n",__LINE__,#c);}}while(0)
Reading Standing(unsigned ms,double hp=500.) {
    Reading r{};r.ms=ms;r.hp=hp;r.maximum=500.;r.verified=r.standby=r.instances=18;r.support=true;
    return r;
}
Reading Down(unsigned ms,double hp=380.) {
    Reading r{};r.ms=ms;r.hp=hp;r.maximum=500.;r.fallen=true;r.verified=r.dynamic=r.joined=18;
    r.speed=6.75;r.movement=.085;r.animated=12;
    return r;
}
void Successful() {
    Trace t;
    CHECK(t.Record(Standing(100))==Event::Ready);
    CHECK(t.Record(Standing(120,380.))==Event::Loss);
    CHECK(t.Record(Down(136))==Event::Fallen);
    CHECK(t.Record(Down(153))==Event::None);
    CHECK(t.Record(Down(170))==Event::Motion);
    CHECK(t.Record(Standing(1200,380.))==Event::Rising);
    for(unsigned i=1;i<=5;++i)CHECK(t.Record(Standing(1200+i*16,380.))==Event::None);
    CHECK(!t.done);
    Reading unsteady=Standing(1296,380.);unsteady.support=false;
    CHECK(t.Record(unsteady)==Event::None);
    CHECK(t.Record(Standing(1312,380.))==Event::Rising);
    for(unsigned i=1;i<16;++i)CHECK(t.Record(Standing(1312+i*16,380.))==Event::None);
    CHECK(t.Record(Standing(1568,380.))==Event::Recovered);
    CHECK(t.done && t.motionSteps==2 && t.activeSteps==3 && t.lastLoss==120. && t.standingSteps==17);
}
void Refusals() {
    for(int i=0;i<11;++i) {
        Trace t;
        CHECK(t.Record(Standing(123))==Event::Ready);
        for(unsigned n=1;n<10;++n) {
            auto r=Down(123+16*n);
            if(i==0)r.verified=17;
            if(i==1)r.dynamic=17;
            if(i==2)r.joined=17;
            if(i==3){r.joined=17;r.queued=1;}
            if(i==4)r.hp=0.;
            if(i==5)r.maximum=999.;
            if(i==6)r.fallen=false;
            if(i==7)r.instances=1;
            if(i==8)r.animated=0;
            if(i==9)r.movement=0.;
            if(i==10)r.speed=0.;
            t.Record(r);
        }
        for(unsigned n=0;n<30;++n)t.Record(Standing(1000+n*20,380.));
        CHECK(!t.done);
    }
    Trace old;
    CHECK(old.Record(Standing(1))==Event::Ready);
    CHECK(old.Record(Standing(5,380.))==Event::Loss);
    CHECK(old.Record(Down(1100))==Event::None);
    CHECK(!old.downAt);
    Trace noLoss;
    CHECK(noLoss.Record(Standing(10))==Event::Ready);
    CHECK(noLoss.Record(Down(30,500.))==Event::None);
    CHECK(!noLoss.downAt);
    Trace partial;
    CHECK(partial.Record(Standing(10))==Event::Ready);
    CHECK(partial.Record(Down(30))==Event::Fallen);
    CHECK(partial.Record(Standing(1500,380.))==Event::Invalid);
}
}
int main() {
    Successful();Refusals();
    std::printf("streamworld_shift_recovery: %d checks, %d failures\n",tests,failures);
    return failures ? 1 : 0;
}
