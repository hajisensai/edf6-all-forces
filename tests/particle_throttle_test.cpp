#include "../src/particle_throttle_logic.h"
#include <cstdio>
#include <vector>

namespace {
using namespace crew::particle_throttle;

int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){++failures;std::printf("FAIL: %s\n",what);}
}

void TestStrideCurve() {
    Check(StepStride(0,600)==1,"0 <= softCap -> stride 1");
    Check(StepStride(600,600)==1,"600 <= softCap -> stride 1");
    Check(StepStride(601,600)==2,"601 > softCap -> stride 2");
    Check(StepStride(1199,600)==2,"1199 -> stride 2");
    Check(StepStride(1200,600)==3,"1200 -> stride 3");
    Check(StepStride(1800,600)==4,"1800 -> stride 4");
    Check(StepStride(6900,600)==4,"6900 -> capped at max stride 4");
    Check(StepStride(5000,0)==1,"softCap 0 disables decimation");
}

void TestBelowSoftCap() {
    Controller c;
    const Settings cfg{true,600,1800};
    for(unsigned step=1;step<=3;++step) {
        for(unsigned i=0;i<500;++i) {
            const Decision d=c.OnUpdate(step,0x100000ull+static_cast<std::uintptr_t>(i)*0x430,true,10,cfg);
            Check(!d.skipUpdate,"below softCap never skips");
            Check(!d.stopEmitting,"below hardCap never stops emitting");
        }
    }
    const Stats s=c.TakeStats();
    Check(s.total==1500 && s.ran==1500 && s.skipped==0 && s.capped==0,"below softCap stats exact");
}

void TestHighLoadDecimationAndHardCap() {
    Controller c;
    const Settings cfg{true,100,250};
    // Warm up step 1 with 400 active particle objects so prevStepCount = 400 (stride = 4).
    unsigned cappedStep1=0;
    for(unsigned i=0;i<400;++i) {
        const Decision d=c.OnUpdate(1,0x200000ull+static_cast<std::uintptr_t>(i)*0x430,true,8,cfg);
        if(d.stopEmitting)++cappedStep1;
    }
    Check(cappedStep1==150,"excess over hardCap (400-250) stopped emitting");

    // Over the next 4 steps (steps 2..5), every still-alive particle must run exactly once (stride 4, uniform stagger).
    std::vector<unsigned> runs(400,0);
    unsigned totalSkipped=0;
    for(unsigned step=2;step<=5;++step) {
        for(unsigned i=0;i<400;++i) {
            const Decision d=c.OnUpdate(step,0x200000ull+static_cast<std::uintptr_t>(i)*0x430,true,5,cfg);
            if(d.skipUpdate)++totalSkipped;
            else ++runs[i];
        }
    }
    Check(totalSkipped==1200,"stride 4 skips 75% across 4 steps");
    bool allOnce=true;
    for(unsigned r:runs)if(r!=1)allOnce=false;
    Check(allOnce,"every particle advances once per stride window (no starvation)");
}

void TestFinishedParticleNeverSkipped() {
    Controller c;
    const Settings cfg{true,10,20};
    for(unsigned i=0;i<100;++i)
        c.OnUpdate(1,0x300000ull+static_cast<std::uintptr_t>(i)*0x430,true,4,cfg);
    // Now stride is 4; an already-finished object (emitting=false, aliveCount=0) must never be skipped so it self-deletes.
    for(unsigned step=2;step<=10;++step) {
        const Decision d=c.OnUpdate(step,0x300000ull,false,0,cfg);
        Check(!d.skipUpdate,"finished particle (emitting=0, alive=0) never skipped");
        const auto fading=c.OnUpdate(step,0x300430ull,false,6,cfg);
        Check(!fading.skipUpdate,"a stopped emitter ages at native speed until its last particle expires");
    }
}

void TestCutsceneBudget() {
    Controller c;
    const Settings cfg{true,3,5};
    int scene=0,mission=0;
    for(unsigned step=1;step<=500;++step) {
        for(unsigned i=0;i<3;++i) {
            const Decision d=c.OnUpdate(step,0x300000ull+0x430ull*i,true,4,cfg,&scene);
            Check(!d.skipUpdate && !d.stopEmitting,"cutscene without input uses a new budget each scene step");
        }
    }
    for(unsigned i=0;i<20;++i)c.OnUpdate(500,0x300000ull+0x430ull*i,true,4,cfg,&scene);
    Decision d=c.OnUpdate(500,0x300000ull,true,4,cfg,&mission);
    Check(d.stride==1 && !d.stopEmitting && c.SeenThisStep()==1,"scene change at the same count clears pressure");
    for(unsigned i=0;i<20;++i)c.OnUpdate(500,0x300000ull+0x430ull*i,true,4,cfg,&mission);
    d=c.OnUpdate(0,0x300000ull,true,4,cfg,&mission);
    Check(d.stride==1 && !d.stopEmitting && c.SeenThisStep()==1,"reused scene starts with a fresh budget");
}

void TestDisabledPassesThrough() {
    Controller c;
    const Settings cfg{false,10,20};
    for(unsigned i=0;i<200;++i) {
        const Decision d=c.OnUpdate(1,0x400000ull+static_cast<std::uintptr_t>(i)*0x430,true,5,cfg);
        Check(!d.skipUpdate && !d.stopEmitting,"disabled settings pass everything through");
    }
}
}  // namespace

int main() {
    TestStrideCurve();
    TestBelowSoftCap();
    TestHighLoadDecimationAndHardCap();
    TestFinishedParticleNeverSkipped();
    TestCutsceneBudget();
    TestDisabledPassesThrough();
    if(failures){std::printf("FAILED: %d\n",failures);return 1;}
    std::printf("OK: particle_throttle_test\n");
    return 0;
}
