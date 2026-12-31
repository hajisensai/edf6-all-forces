#include "../src/step_ab.cpp"
#include "../src/step_ab_hooks.cpp"
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

namespace edf {
bool redirectOk=false;
bool RedirectCall(unsigned char*,void*,void*,bool& changed,Claim,const char*) noexcept {
    changed=redirectOk;
    return redirectOk;
}
}

namespace crew {
unsigned char* image=nullptr;
Config settings=[]{Config c{};c.crowdPose=c.objectCommitFold=c.bulletBlocks=c.unitDecideMT=true;c.soundAsync=1;return c;}();   // the items under test; shipped off
std::vector<std::string> lines;
const Config& Cfg() noexcept {return settings;}
void Log(const char* format,...) noexcept {
    char text[2048];
    va_list args;
    va_start(args,format);
    std::vsnprintf(text,sizeof text,format,args);
    va_end(args);
    lines.emplace_back(text);
}
}

namespace crew::stepab {
namespace {
unsigned checks=0;
void Check(bool ok,int line) {
    ++checks;
    if(!ok) {
        std::printf("failed line %d; last log: %s\n",line,lines.empty() ? "" : lines.back().c_str());
        std::exit(1);
    }
}
#define CHECK(x) Check((x),__LINE__)
constexpr unsigned Bit(Item i) { return 1u<<static_cast<unsigned>(i); }
bool Said(const std::string& line,const char* part) { return line.find(part)!=std::string::npos; }

// The schedule, step by step, against the plain list of segments it stands for.
void Rotation(std::initializer_list<Item> items) {
    unsigned bits=0;
    std::vector<Item> order(items);
    for(Item i:items)bits|=Bit(i);
    constexpr std::uint32_t start=0xFFFFFF80u;   // the game's count wraps
    std::uint32_t now=start;
    unsigned number=0;
    for(unsigned cycle=0;cycle<3;++cycle)for(unsigned k=0;k<order.size();++k)for(int half=0;half<2;++half,++number) {
        const Item settles=half ? order[k] : order[(k+order.size()-1)%order.size()];
        const unsigned settle=kKinds[static_cast<unsigned>(settles)].settle;
        for(unsigned i=0;i<settle+kCountedSteps;++i,++now) {
            const Turn t=TurnOf(now-start,bits);
            CHECK(t.segment==number && t.counted==(i>=settle) && t.on==(half ? static_cast<int>(order[k]) : -1));
        }
    }
}

unsigned calibrations=0;
double measured=0;
double FakeRate() noexcept {++calibrations;return measured;}
void Step(std::uint32_t step,unsigned objects=100,bool paused=false) {
    Begin(step,objects);
    if(!paused)Mark(Window::physics);
    End();
}

// A calibration spoiled by a busy machine is asked for again, and the rotation starts at the step it succeeds.
void Calibration() {
    rateOf=&FakeRate;
    Ready(Item::crowdPose,&Config::crowdPose);
    Ready(Item::teamWake,&Config::teamWakeFast);
    Ready(Item::bulletBlocks,&Config::bulletBlocks);
    settings.bulletBlocks=false;
    settings.stepAb=Bit(Item::crowdPose)|Bit(Item::teamWake)|Bit(Item::bulletBlocks)|Bit(Item::sound);
    for(std::uint32_t step=1000;step<1300;++step) {
        Begin(step,100);
        CHECK(!Measuring() && On(Item::crowdPose) && On(Item::teamWake));
        End();
    }
    // Once: each asked item's fate, then the failed calibration.
    CHECK(calibrations==1 && lines.size()==5);
    CHECK(Said(lines[0],"crowdPose: in the rotation") && Said(lines[1],"teamWake: in the rotation"));
    CHECK(Said(lines[2],"bulletBlocks: LEFT OUT, its own switch is off") && Said(lines[3],"sound: LEFT OUT, not installed"));
    CHECK(Said(lines[4],"calibration failed"));
    Begin(1300,100);
    CHECK(calibrations==2 && !Measuring());
    Reset();   // the next mission counts from zero: no waiting for step 1600
    measured=3000;
    Begin(1,100);
    CHECK(calibrations==3 && !Measuring() && mask==(Bit(Item::crowdPose)|Bit(Item::teamWake)));
    CHECK(!On(Item::crowdPose) && !On(Item::teamWake) && On(Item::bulletBlocks) && On(Item::sound));
}

void Waits() {
    Begin(1+60,100);
    CHECK(Measuring());
    Mark(Window::slot4);
    {
        const Blocked outer;
        ::Sleep(20);
        {const Blocked inner;::Sleep(20);}
        CHECK(meter.waitMs==0);   // the inner one adds nothing of its own
    }
    CHECK(meter.waitMs>=30 && meter.depth==0);
    // Another thread's waits and marks are not the step's.
    std::thread([]{ const Blocked other;::Sleep(5);Mark(Window::ai);CHECK(!Measuring() && !meter.depth); }).join();
    const auto once=meter.waitMs;
    {const Blocked again;::Sleep(5);}
    CHECK(meter.waitMs>once);
    const auto all=meter.waitMs;
    Mark(Window::physics);
    CHECK(meter.waitMs==0);
    End();
    {const Blocked outside;CHECK(!meter.depth);}
    const auto& of=segment.windows[static_cast<unsigned>(Window::physics)];
    CHECK(segment.steps==1 && of.blocked==all && of.wall>=all && of.Total()==of.cpu+all);
    CHECK(segment.windows[static_cast<unsigned>(Window::slot4)].blocked==0);
    CHECK(segment.windows[static_cast<unsigned>(Window::rest)].blocked==0);
}

void Steps() {
    // The paused game steps without a simulation; one that left early is forgotten.
    Step(1+61,100,true);
    CHECK(segment.steps==1);
    Begin(1+62,100);
    Mark(Window::physics);
    Begin(1+63,300);
    CHECK(meter.windows[static_cast<unsigned>(Window::physics)].wall==0 && !meter.simulated);
    Mark(Window::physics);
    End();
    CHECK(segment.steps==2 && segment.objects==400);
    const auto before=lines.size();
    Step(1+240);
    CHECK(lines.size()==before+1 && Said(lines.back(),"STEPAB seg=0 on=off steps=2 objects=200 cost="));
    for(const char* name:kWindowNames)CHECK(Said(lines.back(),(std::string(" ")+name+"=").c_str()));
    double from=0,to=0;
    CHECK(sscanf_s(std::strstr(lines.back().c_str(),"from="),"from=%lf to=%lf",&from,&to)==2);
    CHECK(from>1.7e9 && to>=from && to-from<60);
    CHECK(On(Item::crowdPose) && !On(Item::teamWake) && !Measuring());
    Step(1+480);
    CHECK(!On(Item::crowdPose) && !On(Item::teamWake));
    Step(1+720);
    CHECK(!On(Item::crowdPose) && On(Item::teamWake));
    // An item switched on by hand starts the rotation over.
    settings.bulletBlocks=true;
    Begin(1+721,100);
    CHECK(mask==(Bit(Item::crowdPose)|Bit(Item::teamWake)|Bit(Item::bulletBlocks)) && !On(Item::bulletBlocks));
    CHECK(first==1+721 && Said(lines.back(),"sound: LEFT OUT"));
    settings.stepAb=0;
    Begin(1+722,100);
    CHECK(On(Item::crowdPose) && On(Item::bulletBlocks) && !mask);
    Begin(1+723,100);
    CHECK(!Measuring() && !segment.steps);
    settings.stepAb=1;
    Begin(1+724,100);
    CHECK(calibrations==3 && !On(Item::crowdPose));
    Reset();
    CHECK(On(Item::crowdPose));
}

// The frame's work after its steps goes to the segment of a counted step, frames without a step too; nothing else's.
void Frames() {
    const auto frame=[](DWORD ms) { const FrameWork whole(true);const Blocked wait;::Sleep(ms); };
    settings.stepAb=Bit(Item::crowdPose);
    frame(1);
    Begin(1,100);
    Mark(Window::physics);
    End();
    frame(1);   // still settling
    CHECK(!meter.framing && !meter.frames);
    Step(1+60,100,true);
    frame(1);   // the paused game
    CHECK(!meter.frames);
    Begin(1+61,100);
    Mark(Window::physics);
    { const FrameWork inside(true); }
    CHECK(Measuring() && !meter.frames);   // a step's own time stays the step's
    End();
    frame(20);
    { const FrameWork volumes(false);::Sleep(20); }
    frame(0);   // a frame without a step
    CHECK(meter.frames==2 && meter.frame.blocked>=15 && meter.frame.wall>=30 && meter.frame.blocked<meter.frame.wall-15);
    CHECK(!Measuring() && segment.steps==1 && segment.windows[static_cast<unsigned>(Window::rest)].wall<15);
    Step(1+62);
    const double total=meter.frame.Total();
    Step(1+240);   // the next segment settles: the row is out, its frames count for nobody
    unsigned frames=0;
    double each=0,spread=0;
    const char* const at=std::strstr(lines.back().c_str()," frames=");
    CHECK(at && sscanf_s(at," frames=%u frame=%lf framestep=%lf",&frames,&each,&spread)==3);
    CHECK(frames==2 && std::abs(each-total/2)<.001 && std::abs(spread-total/2)<.001 && Said(lines.back(),"steps=2 "));
    frame(1);
    CHECK(!meter.frames && meter.frame.wall==0);
    Reset();
}

// A switch that is a number is on when not 0; an item whose module stopped working leaves the rotation.
void Switches() {
    settings.stepAb=Bit(Item::crowdPose)|Bit(Item::sound);
    settings.perfProbe=2;
    Ready(Item::sound,&Config::perfProbe);
    Begin(1,100);
    CHECK(mask==static_cast<unsigned>(settings.stepAb) && !On(Item::sound));
    settings.perfProbe=0;
    Begin(2,100);
    CHECK(mask==Bit(Item::crowdPose) && On(Item::sound) && Said(lines.back(),"sound: LEFT OUT, its own switch is off"));
    settings.perfProbe=1;
    Begin(3,100);
    CHECK(!On(Item::sound));
    std::thread([]{ Unready(Item::sound); }).join();
    Begin(4,100);
    CHECK(mask==Bit(Item::crowdPose) && On(Item::sound) && Said(lines.back(),"sound: LEFT OUT, not installed"));
    Reset();
}

void Units() {
    settings.stepAb=kUnits;
    settings.unitDecideMT=true;
    Ready(Item::wheels,&Config::unitDecideMT);
    Begin(0,100);
    CHECK(!mask && Said(lines.back(),"units: LEFT OUT, not installed"));
    Ready(Item::seats,&Config::unitDecideMT);
    settings.unitDecideMT=false;
    Begin(1,100);
    CHECK(!mask && Said(lines.back(),"units: LEFT OUT, its own switch is off"));
    settings.unitDecideMT=true;
    for(unsigned i=0;i<2400;++i) {
        Step(i+2);
        const bool on=(i/600)%2!=0;
        CHECK(mask==kUnits && On(Item::wheels)==on && On(Item::seats)==on);
    }
    CHECK(Said(lines.back(),"on=off steps=180"));
    Step(2402);
    CHECK(Said(lines.back(),"on=units steps=180"));
    settings.stepAb=kUnits|kUnitParts;
    // The initial off settles units. The other two off stretches settle the individual turns.
    Step(2500);
    CHECK(!On(Item::wheels) && !On(Item::seats));
    Step(3100);
    CHECK(On(Item::wheels) && !On(Item::seats));
    Step(3580);
    CHECK(!On(Item::wheels) && On(Item::seats));
    Step(4060);
    CHECK(On(Item::wheels) && On(Item::seats));
    Unready(Item::seats);
    Step(4061);
    CHECK(mask==Bit(Item::wheels) && Said(lines.back(),"units: LEFT OUT, not installed"));
    Unready(Item::wheels);
    Step(4062);
    CHECK(!mask && !Measuring());
    Reset();
}

void Slot5WithoutObjectWorkers() {
    static unsigned char sites[kStepCall+5]{};
    image=sites;
    settings.objectUpdateMT=0;
    settings.livePerf=false;
    settings.slot5Work=true;
    settings.stepAb=Bit(Item::slot5);
    CHECK(!Install() && !(ready.load()&Bit(Item::slot5)));
    edf::redirectOk=true;
    CHECK(Install() && !(ready.load()&Bit(Item::commitFold)));
    Step(0);
    CHECK(mask==Bit(Item::slot5) && !On(Item::slot5));
    Step(kKinds[static_cast<unsigned>(Item::slot5)].settle+kCountedSteps);
    CHECK(mask==Bit(Item::slot5) && On(Item::slot5));
    settings.slot5Work=false;
    Step(500);
    CHECK(!mask && Said(lines.back(),"slot5: LEFT OUT, its own switch is off"));
    Reset();
}

int Run() {
    CHECK(TurnOf(12345,0).on==-1 && !TurnOf(12345,0).counted);
    Rotation({Item::crowdPose});
    Rotation({Item::bulletBlocks});
    Rotation({Item::wheels,Item::seats,Item::units});
    Rotation({Item::crowdPose,Item::teamWake,Item::bulletBlocks,Item::commitFold});
    Rotation({Item::crowdPose,Item::enlist,Item::ball,Item::distant,Item::teamWake,Item::bulletBlocks,Item::commitFold,
              Item::wheels,Item::seats,Item::sound,Item::units,Item::slot5});
    const Scale fixed{10,100};
    CHECK(fixed.Wait(70-20,400-100)==2);
    CHECK(fixed.Wait(95-75,900-500)==0);
    Calibration();
    Waits();
    Steps();
    Frames();
    Switches();
    Units();
    Slot5WithoutObjectWorkers();
    std::printf("step_ab: %u assertions\n",checks);
    return 0;
}
}
}
int main() {
    return crew::stepab::Run();
}
