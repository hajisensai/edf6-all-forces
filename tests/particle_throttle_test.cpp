#include "../src/particle_throttle_logic.h"
#include "../src/particle_ring.h"
#include <limits>
#include <array>
#include <cstring>
#if defined(_WIN32)
#include <Windows.h>
#endif
#include <cstdio>
#include <vector>

namespace {
using namespace crew::particle_throttle;

int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){++failures;std::printf("FAIL: %s\n",what);}
}

void TestParticleRing() {
    namespace ring=crew::particle_ring;
    ring::SessionStamp seen{};
    int sys=0,scene=0;
    bool offline=true;
    unsigned calls=0;
    const auto confirm=[&]{++calls;return offline;};
    Check(seen.Offline(&sys,&scene,41,100,confirm) && seen.Offline(&sys,&scene,41,100,confirm) &&
          calls==1,"one authorization for the current traversal");
    offline=false;
    Check(!seen.Offline(&sys,&scene,41,100+(1ull<<32),confirm) && calls==2,
          "same addresses and ordinal in a new mission require new offline proof");
    Check(!seen.Offline(&sys,nullptr,41,101,confirm),"unknown scene is not offline proof");
    ring::Emitter e{};
    ring::Entry source[8]{};
    ring::Snapshot out[8]{};
    for(auto& row:out)for(auto& b:row.pad)b=0xa5;
    e.entries=source;e.out=out;e.first=6;e.count=6;e.capacity=e.room=8;
    e.frames=8;e.drag=.5f;e.acceleration[0]=2.f;
    for(unsigned i=0;i<8;++i) {
        auto& p=source[i];
        p.draw.position[0]=static_cast<float>(i);p.draw.position[3]=7.f;
        p.draw.size=1.f;p.draw.color[3]=2.f;p.velocity[0]=1.f;p.velocity[3]=2.f;
        p.colorRate[1]=-2.f;p.rate=4.f;p.remaining=8;
    }
    source[6].remaining=0;source[1].remaining=1;source[7].remaining=2;
    Check(ring::Eligible<true>(e) && ring::Eligible<false>(e),"wrapped preallocated emitter");
    ring::Update(e);
    Check(e.first==7 && e.count==5 && !e.repeats && source[1].remaining==0,"trim only the dead prefix");
    Check(source[7].draw.position[0]==8 && source[7].velocity[0]==2.5f && source[7].draw.color[1]==0 &&
          source[7].draw.position[3]==7 && source[7].velocity[3]==2,"advance once with unchanged homogeneous fields");
    Check(source[4].remaining==8 && source[5].remaining==8,"inactive tail retained");
    ring::Prepare(e);
    Check(e.written==4 && out[0].position[0]==8 && out[1].position[0]==1 && out[2].position[0]==3 &&
          out[3].position[0]==4 && out[0].color[3]==1 && out[0].frame==4,"ordered compact snapshot");
    Check(out[0].pad[5]==0xa5 && e.center[0]==4.5f && e.extent[0]==4.5f,"bounds and untouched padding");
    auto bad=e;
    bad.first=8;
    Check(!ring::Eligible<true>(bad) && !ring::Eligible<false>(bad),"stale head");
    bad=e;bad.count=9;Check(!ring::Eligible<true>(bad),"oversized population");
    bad=e;bad.capacity=0;Check(!ring::Eligible<true>(bad),"zero capacity");
    bad=e;bad.room=4;Check(!ring::Eligible<false>(bad),"reserve goes to native");
    bad=e;bad.out=reinterpret_cast<ring::Snapshot*>(source);
    Check(!ring::Eligible<false>(bad),"alias stays native");
    bad=e;bad.entries=nullptr;
    Check(!ring::Eligible<true>(bad) && !ring::Eligible<false>(bad),"no cached ring after replacement");
    bad=e;bad.emits=1;bad.interval=1;bad.repeats=1;
    Check(!ring::Eligible<true>(bad),"any pass that could spawn stays native");
    bad.interval=2;
    Check(ring::Eligible<true>(bad),"two passes without spawn");
    const auto csr=_mm_getcsr();
    _mm_setcsr(csr&~0x80u);
    Check(!ring::Eligible<true>(e),"unmasked exceptions stay native");
    _mm_setcsr(csr);
    source[7].draw.size=std::numeric_limits<float>::infinity();
    Check(!ring::Eligible<false>(e) && !ring::Eligible<true>(e),"infinite size stays native");
    source[7].draw.size=1.f;source[2].velocity[1]=std::numeric_limits<float>::quiet_NaN();
    Check(!ring::Eligible<true>(e),"NaN velocity stays native");
    source[2].velocity[1]=0;
    ring::Update(bad);
    Check(!bad.interval && !bad.repeats && bad.first==0 && bad.count==4 && source[0].remaining==5 &&
          source[0].draw.frame==7,"multiple passes keep timing, expiry and frame limit");
}

#if defined(_WIN32)
// Optional --dll path: compare the arithmetic, untouched bytes and MXCSR
// with the supported native CPU routines. The two supplied arrays belong
// to this process. No call can spawn, reserve, publish or reach a device.
bool NativeRing(const char* path) {
    namespace ring=crew::particle_ring;
    auto* const base=reinterpret_cast<unsigned char*>(LoadLibraryExA(path,nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!base)return false;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46 || nt->OptionalHeader.SizeOfImage!=0x22CE000)return false;
    const auto known=[&](unsigned start,unsigned stop,std::uint64_t expected) {
        auto hash=14695981039346656037ull;
        for(;start<stop;++start)hash=(hash^base[start])*1099511628211ull;
        return hash==expected;
    };
    if(!known(0x302960,0x302D04,0x381554CD329F8C46ull) ||
       !known(0x302EE0,0x303131,0x1C352DCA4131960Bull) ||
       !known(0x1769300,0x1769320,0x7F88A6E85FE8A0E5ull) ||
       !known(0x1C36A70,0x1C36A80,0x6D16EEF64A45DFC5ull) ||
       !known(0x17A6A10,0x17A6A20,0x6B8F438E0D1094A7ull) ||
       !known(0x1C36994,0x1C36998,0x4B72477F9C5C2F98ull))return false;
    using Routine=void(__fastcall*)(ring::Emitter*);
    const auto update=reinterpret_cast<Routine>(base+0x302EE0);
    const auto prepare=reinterpret_cast<Routine>(base+0x302960);
    unsigned seed=841177,advanced=0,prepared=0;
    const auto random=[&](){seed=seed*1664525u+1013904223u;return seed>>8;};
    const auto value=[&](){return static_cast<float>(static_cast<int>(random())-8388608)/1048576.f;};
    using Entries=std::array<ring::Entry,64>;
    using Draws=std::array<ring::Snapshot,64>;
    Entries stock{},actual{};
    Draws stockDraw{},actualDraw{};
    const auto old=_mm_getcsr();
    for(unsigned control:{0x1f80u,0x3f80u,0x5f80u,0x7f80u,0x9fc0u,0xbfc0u,0xdfc0u,0xffc0u}) {
        for(unsigned trial=0;trial<2048;++trial) {
            ring::Emitter a{};
            a.entries=stock.data();a.out=stockDraw.data();
            a.capacity=4+random()%61;
            a.first=random()%a.capacity;
            a.count=trial%3 ? 4+random()%(a.capacity-3) : a.capacity;
            a.room=a.capacity;a.written=random()%a.capacity;
            a.emits=static_cast<ring::B>(trial&1);a.interval=4;
            a.repeats=trial%17 ? trial%4 : ~0u;
            a.frames=random()%513;a.drag=value();
            for(auto& component:a.acceleration)component=value();
            for(auto& p:stock) {
                for(unsigned i=0;i<4;++i) {
                    p.draw.position[i]=value();p.draw.color[i]=value();p.draw.aux[i]=value();
                    p.velocity[i]=value();p.colorRate[i]=value();
                }
                p.draw.phase=value();p.draw.size=value();p.deltaAngle=value();p.deltaSize=value();
                p.draw.frame=static_cast<ring::B>(random());
                p.animation=value();p.rate=value();
                p.remaining=trial%19 ? random()%31-8u : 0;
            }
            if(trial%7==0)stock[a.first].colorRate[0]=std::numeric_limits<float>::denorm_min();
            if(trial%11==0)stock[a.first].draw.position[0]=-0.f;
            std::memset(stockDraw.data(),0xa5,sizeof(stockDraw));
            auto b=a;actual=stock;actualDraw=stockDraw;
            b.entries=actual.data();b.out=actualDraw.data();
            for(unsigned phase=0;phase<3;++phase) {
                const bool step=phase==1;
                _mm_setcsr(control);
                (step ? update : prepare)(&a);
                const auto expectedFlags=_mm_getcsr();
                _mm_setcsr(control);
                if(step && ring::Eligible<true>(b)){ring::Update(b);++advanced;}
                else if(!step && ring::Eligible<false>(b)){ring::Prepare(b);++prepared;}
                else (step ? update : prepare)(&b);
                const auto actualFlags=_mm_getcsr();
                _mm_setcsr(old);
                auto view=b;view.entries=a.entries;view.out=a.out;
                if(expectedFlags!=actualFlags || std::memcmp(&a,&view,sizeof(a)) ||
                   std::memcmp(stock.data(),actual.data(),sizeof(stock)) ||
                   std::memcmp(stockDraw.data(),actualDraw.data(),sizeof(stockDraw))) {
                    std::printf("particle_ring mismatch control=%x trial=%u phase=%u\n",control,trial,phase);
                    return false;
                }
            }
        }
    }
    std::printf("particle_ring native differential advance=%u prepare=%u\n",advanced,prepared);
    return advanced==16384 && prepared>=16384;
}
#endif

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

int main(int argc,char** argv) {
#if defined(_WIN32)
    if(argc==3 && !std::strcmp(argv[1],"--dll"))Check(NativeRing(argv[2]),"original ring differential");
    else if(argc!=1)return 2;
#else
    (void)argc;(void)argv;
#endif
    TestParticleRing();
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
