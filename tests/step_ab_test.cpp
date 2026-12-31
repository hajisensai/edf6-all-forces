#include "../src/step_ab.cpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace crew {
Config settings{};
char lastLog[2048]{};
unsigned logs=0;
const Config& Cfg() noexcept {return settings;}
void Log(const char* format,...) noexcept {
    va_list args;
    va_start(args,format);
    std::vsnprintf(lastLog,sizeof lastLog,format,args);
    va_end(args);
    ++logs;
}
}

namespace crew::stepab {
namespace {
unsigned checks=0;
void Check(bool ok,int line) {
    ++checks;
    if(!ok){std::printf("failed line %d\n",line);std::exit(1);}
}
#define CHECK(x) Check((x),__LINE__)

void Rotation(unsigned items,std::initializer_list<int> order) {
    constexpr std::uint32_t start=0xFFFFFF80u;
    for(unsigned elapsed=0;elapsed<20*300;++elapsed) {
        const std::uint32_t now=start+elapsed;
        const Turn t=TurnOf(now-start,items);
        const unsigned index=elapsed/300;
        CHECK(t.rotating==(items!=0));
        CHECK(t.counted==(items && elapsed%300>=60));
        CHECK(t.segment==(items ? index : 0));
        CHECK(t.on==(items && (index&1) ? order.begin()[(index/2)%order.size()] : -1));
    }
}

unsigned calibrations=0;
double measured=0;
double FakeRate() noexcept {++calibrations;return measured;}

// A calibration spoiled by a busy machine is asked for again, and the rotation starts at the step it succeeds.
void Calibration() {
    rateOf=&FakeRate;
    settings.stepAb=5;
    for(std::uint32_t step=1000;step<1300;++step) {
        Begin(step);
        CHECK(!measuring && On(Item::pose) && On(Item::ball));
        End();
    }
    CHECK(calibrations==1 && logs==1);
    Begin(1300);
    CHECK(calibrations==2 && !measuring);
    Reset();            // the next mission counts from zero: no waiting for step 1600
    measured=3000;
    Begin(1);
    CHECK(calibrations==3 && !measuring && !On(Item::pose) && On(Item::enlist) && !On(Item::ball));
    Begin(1+60);
    CHECK(measuring);
    {
        Blocked outer;
        Sleep(20);
        const auto before=waitMs;
        {Blocked inner;Sleep(20);}
        CHECK(waitMs==before);   // the inner one adds nothing of its own
    }
    CHECK(waitMs>=30 && blockedDepth==0);
    const auto once=waitMs;
    {Blocked again;Sleep(5);}
    CHECK(waitMs>once);
    End();
    {Blocked outside;CHECK(!outside.outer);}
    CHECK(segment.steps==1 && segment.blocked==waitMs && segment.wall>=segment.blocked && !blockedDepth);
    Begin(1+300);
    CHECK(On(Item::pose) && !On(Item::ball) && std::strstr(lastLog,"STEPAB seg=0 on=-1 steps=1 "));
    Begin(1+600);
    CHECK(!On(Item::pose) && !On(Item::ball));
    Begin(1+900);
    CHECK(!On(Item::pose) && On(Item::ball));
    settings.stepAb=0;
    Begin(1+901);
    CHECK(On(Item::pose) && On(Item::ball) && !mask);
    settings.stepAb=1;
    Begin(1+902);
    CHECK(calibrations==3 && !On(Item::pose));
    Reset();
    CHECK(On(Item::pose));
}

int Run() {
    Rotation(0,{});
    Rotation(1,{0});
    Rotation(5,{0,2});
    Rotation(15,{0,1,2,3});
    const Scale fixed{10,100};
    Segment s{};
    const double one=fixed.Wait(70-20,400-100),two=fixed.Wait(95-75,900-500);
    CHECK(one==2);
    CHECK(two==0);
    fixed.Accumulate(s,150-10,1000-100,one+two);
    CHECK(s.cost==11 && s.cpu==9 && s.blocked==2 && s.wall==14 && s.steps==1);
    fixed.Accumulate(s,300-200,1500-1200,0);
    CHECK(s.cost==14 && s.cpu==12 && s.blocked==2 && s.wall==24 && s.steps==2);
    Calibration();
    std::printf("step_ab: %u assertions\n",checks);
    return 0;
}
}
}
int main() {
    return crew::stepab::Run();
}
