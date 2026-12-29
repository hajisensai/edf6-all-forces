// The frame rate decoupling's pure parts (src/frame_rate_logic.h, docs/re/unlimited-fps-re.md), offline:
//  - FrameRateCap: off / no cap / clamped, and the slot period never letting the rate pass the cap;
//  - the slots on a fake clock: a frame runs only at or after its slot, the rate stays at the cap over a long run with
//    random frame costs, a late frame restarts the slots (no burst), the wait ends exactly at the slot;
//  - the whole loop played out: the game's tick clock (0x11DAE60 as frame_pacing_logic.h reads it) asked only for a frame
//    that runs, so over a long run the steps are exactly the ticks that passed (the simulation keeps 59.94 Hz) at caps
//    61 / 120 / 144 / 240 / 1000 / no cap;
//  - the render phase: 1 on a frame that steps, the part of a tick on one that does not, rising between steps, the
//    shown time continuous across a step to within the slot a step waited;
//  - the rigid interpolation: round trip of rotations, ends exact (0 and 1), the middle of a known turn, mirrored
//    matrices, the shortest arc, cuts (too far, too much turn) and broken matrices refused;
//  - the input edges: random presses over random step / no-step frames: every press reaches the step exactly once and
//    the UI exactly once, where without the shadow the step misses some.
// Exit code 1 when one fails. Built with offline_checks: cmake --build build --target frame_rate_check && build\frame_rate_check.exe
#include "../src/frame_rate_logic.h"
#include "../src/frame_pacing_logic.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

namespace {
using namespace crew::framerate;
using u64=std::uint64_t;
int failures=0,checks=0;

void Expect(bool ok,const char* what,double a=0,double b=0) {
    ++checks;
    if(ok)return;
    ++failures;
    std::printf("FAIL %s (%g, %g)\n",what,a,b);
}

void CapSettings() {
    constexpr u64 hz=10'000'000;
    constexpr auto display=LimitFor(kRefresh,144,hz),off=LimitFor(kOff,0,hz),freeRun=LimitFor(kUnlimited,144,hz);
    Expect(display.slots==kUnlimited && display.period==0 && display.vsync,"refresh paces without software slots");
    Expect(off.slots==kOff && off.period==0 && off.vsync,"live off uses tick cadence with sync");
    Expect(freeRun.slots==kUnlimited && freeRun.period==0 && !freeRun.vsync,"unlimited removes both limits");
    Expect(LimitFor(120,144,hz).period==83334 && LimitFor(120,144,hz).vsync &&
           !LimitFor(170,144,hz).vsync && !LimitFor(120,0,hz).vsync,"cap and display decide sync together");
    Expect(FixCap(0)==kOff,"0 is off");
    Expect(FixCap(-1)==kUnlimited,"-1 is no cap");
    Expect(FixCap(-2)==kOff && FixCap(-1000)==kOff,"under -1 is off");
    Expect(FixCap(1)==kRefresh,"1 is the display's refresh rate");
    Expect(FixCap(2)==kOff && FixCap(30)==kOff && FixCap(60)==kOff,"2..60 is off (the game gives 59.94 already)");
    Expect(FixCap(61)==61 && FixCap(120)==120 && FixCap(1000)==1000,"61..1000 as given");
    Expect(FixCap(1001)==1000 && FixCap(100000)==1000,"over 1000 is 1000");
    Expect(PresentPeriod(10'000'000,0)==0 && PresentPeriod(10'000'000,kUnlimited)==0 && PresentPeriod(0,120)==0,"no period off");
    const u64 freqs[]={10'000'000,3'579'545,2'000'000'000,1'000'003};
    for(u64 f:freqs)for(int cap:{61,120,144,165,240,1000}) {
        const u64 p=PresentPeriod(f,cap);
        Expect(p*static_cast<u64>(cap)>=f && (p-1)*static_cast<u64>(cap)<f,"period is the ceiling of freq/cap",static_cast<double>(f),cap);
    }
}

void Slots() {
    const u64 freq=10'000'000;
    for(int cap:{61,120,144,240}) {
        const u64 period=PresentPeriod(freq,cap);
        Gate g{};
        u64 now=123456789,runs=0,start=now;
        std::mt19937_64 rng(static_cast<u64>(cap));
        // A frame's cost: mostly under a slot, now and then over it.
        std::uniform_int_distribution<u64> cost(period/10,period*3/2);
        while(now-start<freq*20) {
            const Gate before=g;
            if(Ready(g,now,cap,period)) {
                Expect(!before.armed || static_cast<std::int64_t>(now-before.next)>=0,"a frame never runs before its slot");
                ++runs;
                now+=cost(rng);
            } else {
                const u64 w=WaitCounts(g,now,cap);
                Expect(w>0,"not ready means a wait",static_cast<double>(w));
                Expect(!Ready(g,now+w-1,cap,period),"not ready one count before the slot");
                now+=w;
            }
        }
        const double rate=static_cast<double>(runs)/20.0;
        Expect(rate<=cap+0.05,"never past the cap",rate,cap);
        Expect(rate>=cap*0.80,"the cap reached when frames are cheap enough on average",rate,cap);
    }
    // Cheap frames: exactly the cap.
    {
        const u64 period=PresentPeriod(freq,144);
        Gate g{};
        u64 now=5,runs=0;
        for(u64 end=now+freq*10;now<end;) {
            if(Ready(g,now,144,period)){++runs;now+=1000;}
            else now+=WaitCounts(g,now,144);
        }
        Expect(runs>=1439 && runs<=1441,"cheap frames run at the cap",static_cast<double>(runs));
    }
    // A long frame: the next runs at once, the one after a whole period later (no catch-up burst).
    {
        const u64 period=PresentPeriod(freq,120);
        Gate g{};
        Expect(Ready(g,1000,120,period),"the first frame runs");
        const u64 late=1000+period*5;
        Expect(Ready(g,late,120,period),"a frame after a long one runs");
        Expect(!Ready(g,late+1,120,period),"...and the next waits");
        Expect(WaitCounts(g,late+1,120)==period-1,"...a whole period after the late one",static_cast<double>(WaitCounts(g,late+1,120)));
    }
    // Slightly late frames keep the slots' phase (no drift).
    {
        const u64 period=PresentPeriod(freq,120);
        Gate g{};
        Ready(g,0,120,period);
        Expect(Ready(g,period+7,120,period) && g.next==2*period,"slightly late keeps the phase",static_cast<double>(g.next));
    }
    // No cap: always ready, no wait.
    {
        Gate g{};
        for(u64 t=0;t<100;++t)Expect(Ready(g,t,kUnlimited,0) && WaitCounts(g,t,kUnlimited)==0,"no cap: every frame runs");
    }
    // QPC near the top of 64 bits: slots across the wrap.
    {
        const u64 period=PresentPeriod(freq,120);
        Gate g{};
        const u64 t0=~0ull-period/2;
        Expect(Ready(g,t0,120,period),"wrap: first");
        Expect(!Ready(g,t0+period/4,120,period),"wrap: before the slot (past the wrap)");
        Expect(Ready(g,t0+period,120,period),"wrap: at the slot");
    }
}

// The game's tick clock (0x11DAE60) on a state: the ticks, moving last the way the game does.
struct GameClock {
    u64 base,last=0,period;
    u64 Count(u64 now) {
        const u64 n=crew::pacing::TicksPassed(now,base,last,period);
        if(n)last+=n*period;
        return n;
    }
};

void Loop() {
    const u64 freq=10'000'000,tick=crew::pacing::TickPeriod(freq);
    for(int cap:{61,120,144,240,1000,kUnlimited}) {
        const u64 period=PresentPeriod(freq,cap);
        GameClock clock{987654321,0,tick};
        Gate g{};
        u64 now=clock.base+11,steps=0,frames=0,presentFrames=0;
        std::mt19937_64 rng(static_cast<u64>(cap+7));
        std::uniform_int_distribution<u64> cost(freq/2000,freq/400);   // 0.5..2.5 ms
        float lastShown=-1.0f;   // the shown time in ticks: steps before the frame + phase - 1
        bool continuous=true;
        u64 stepsSoFar=0;
        while(now-clock.base<freq*30) {
            if(!Ready(g,now,cap,period)){now+=WaitCounts(g,now,cap);continue;}
            const u64 n=clock.Count(now);
            u64 capped=n<3 ? n : 3;   // the loop's min(n, 3)
            const float a=RenderAlpha(capped,now,clock.base,clock.last,tick);
            Expect(a>=0.0f && a<=1.0f,"phase in [0, 1]",a);
            // Render comes before the frame's steps: the pair is (stepsSoFar-1, stepsSoFar).
            const float shown=static_cast<float>(stepsSoFar)-1.0f+a;
            if(lastShown>=0.0f && shown+1e-4f<lastShown)continuous=false;
            // Never more than one tick plus a slot ahead of the last shown (no jump forward).
            if(lastShown>=0.0f && cap!=kUnlimited && shown-lastShown>1.0f+static_cast<float>(period)/static_cast<float>(tick)+1e-3f)
                continuous=false;
            lastShown=shown;
            stepsSoFar+=capped;steps+=n;++frames;
            if(!capped)++presentFrames;
            now+=cost(rng);
        }
        // What the loop really stepped (after its min(n, 3)) against the ticks that passed: `steps` sums the clock's own
        // counts and equals clock.last/tick by construction, so only `stepsSoFar` says whether the gate lost a tick.
        const u64 passed=(now-clock.base)/tick;
        Expect(steps==clock.last/tick,"the clock's counts are its boundaries",static_cast<double>(steps),static_cast<double>(clock.last/tick));
        Expect(stepsSoFar==clock.last/tick,"no counted tick dropped by the loop's min(n, 3)",static_cast<double>(stepsSoFar),static_cast<double>(clock.last/tick));
        Expect(stepsSoFar+1>=passed && stepsSoFar<=passed,"every tick that passed is stepped once",static_cast<double>(stepsSoFar),static_cast<double>(passed));
        const double tickRate=static_cast<double>(stepsSoFar)/(static_cast<double>(now-clock.base)/static_cast<double>(freq));
        Expect(std::fabs(tickRate-59.94)<0.1,"the simulation keeps 59.94 Hz",tickRate,cap);
        Expect(continuous,"the shown time never goes back nor jumps",cap);
        const double rate=static_cast<double>(frames)/30.0;
        if(cap!=kUnlimited)Expect(rate<=cap+0.05 && rate>=std::min(cap,400)*0.9,"frames at the cap",rate,cap);
        Expect(presentFrames>0,"some frames only present",static_cast<double>(presentFrames));
    }
}

// The control for Loop: a gate that counts the ticks first and then skips the frame when its slot has not come drops
// the ticks it counted (0x11DAE60 has already moved its boundary on), so the simulation runs slow. This is why Ready is
// asked before the clock; the check above would not tell the two orders apart if it counted the clock's own sums.
void LoopCountFirst() {
    const u64 freq=10'000'000,tick=crew::pacing::TickPeriod(freq);
    const int cap=61;
    const u64 period=PresentPeriod(freq,cap);
    GameClock clock{987654321,0,tick};
    Gate g{};
    u64 now=clock.base+11,stepped=0;
    std::mt19937_64 rng(3);
    std::uniform_int_distribution<u64> cost(freq/2000,freq/400);
    while(now-clock.base<freq*30) {
        const u64 n=clock.Count(now);
        if(!Ready(g,now,cap,period)){now+=WaitCounts(g,now,cap);continue;}
        stepped+=n<3 ? n : 3;
        now+=cost(rng);
    }
    Expect(stepped<clock.last/tick*99/100,"counting before the gate loses ticks (the order Ready guards against)",
           static_cast<double>(stepped),static_cast<double>(clock.last/tick));
}

// Loads (frame_rate_logic.h LoadingRuns): the gate as GateCount / GateWaitCounts wire it, with a load from 5 s to 15 s.
// While loading no frame runs without ticks and the loop waits to tick boundaries (the game's own cadence); every tick
// is still stepped once; after the load the slots start over from now (no burst for the load's time) and the 0-tick
// frames come back.
void LoadingLoop() {
    Expect(!Loading(0) && !Loading(-1) && !Loading(INT32_MIN),"a count of 0 or under is not a load");
    Expect(Loading(1) && Loading(3),"a count above 0 is a load");
    const u64 freq=10'000'000,tick=crew::pacing::TickPeriod(freq);
    for(int cap:{61,144,1000,kUnlimited}) {
        const u64 period=PresentPeriod(freq,cap);
        GameClock clock{987654321,0,tick};
        Gate g{};
        u64 now=clock.base+11,stepped=0,loadFrames=0,loadZero=0,loadTicks=0,afterFrames=0,afterZero=0,burst=0,waits=0;
        std::mt19937_64 rng(static_cast<u64>(cap+11));
        std::uniform_int_distribution<u64> cost(freq/2000,freq/400);
        const u64 loadFrom=freq*5,loadTo=freq*15,end=freq*25;
        while(now-clock.base<end) {
            const u64 t=now-clock.base;
            const bool loading=Loading(t>=loadFrom && t<loadTo ? 1 : 0);
            u64 n=0;
            if(loading) {
                n=clock.Count(now);
                if(!LoadingRuns(g,n)) {
                    const u64 w=crew::pacing::CountsToBoundary(now,clock.base,clock.last,tick);
                    Expect(w>0 && w<=tick,"loading: a frame without ticks waits to the boundary",static_cast<double>(w));
                    now+=w;++waits;continue;
                }
            } else {
                if(!Ready(g,now,cap,period)){now+=WaitCounts(g,now,cap);continue;}
                n=clock.Count(now);
            }
            const u64 capped=n<3 ? n : 3;
            stepped+=capped;
            if(loading){++loadFrames;loadTicks+=capped;if(!capped)++loadZero;}
            else if(t>=loadTo){++afterFrames;if(!capped)++afterZero;if(t<loadTo+freq/10)++burst;}
            now+=cost(rng);
        }
        const u64 passed=(now-clock.base)/tick;
        Expect(loadZero==0,"loading: no 0-tick frames",static_cast<double>(loadZero),cap);
        Expect(loadFrames>0 && loadFrames<=loadTicks,"loading: every frame steps",static_cast<double>(loadFrames),static_cast<double>(loadTicks));
        Expect(loadFrames>=595 && loadFrames<=601,"loading: about a frame a tick (10 s at 59.94 Hz)",static_cast<double>(loadFrames),cap);
        Expect(waits>0,"loading: the loop waits between ticks",static_cast<double>(waits));
        Expect(stepped+1>=passed && stepped<=passed,"every tick that passed is stepped once over the load",
               static_cast<double>(stepped),static_cast<double>(passed));
        Expect(afterZero>0,"after the load the 0-tick frames are back",static_cast<double>(afterZero),cap);
        if(cap!=kUnlimited)Expect(burst<=static_cast<u64>(cap)/10+2,"after the load no burst: the slots start over",
                                  static_cast<double>(burst),cap);
    }
}

void Alpha() {
    const u64 tick=1000;
    Expect(RenderAlpha(1,500,0,0,tick)==1.0f,"a frame that steps renders the last step");
    Expect(RenderAlpha(3,999,0,0,tick)==1.0f,"catch-up too");
    Expect(RenderAlpha(0,0,0,0,tick)==0.0f,"right on the boundary: the step before");
    Expect(std::fabs(RenderAlpha(0,250,0,0,tick)-0.25f)<1e-6f,"a quarter in");
    Expect(RenderAlpha(0,5000,0,0,tick)==1.0f,"past the tick (not yet counted): held at 1");
    Expect(RenderAlpha(0,5,0,0,0)==1.0f,"no period: 1");
    // Across the wrap of QPC.
    const u64 base=~0ull-100;
    Expect(std::fabs(RenderAlpha(0,base+600,base,0,tick)-0.6f)<1e-6f,"phase across the QPC wrap");
}

// A camera-like rigid matrix: yaw about up, pitch about right, position.
void Make(float m[16],double yaw,double pitch,float x,float y,float z,bool mirror=false) {
    const double cy=std::cos(yaw),sy=std::sin(yaw),cp=std::cos(pitch),sp=std::sin(pitch);
    const double right[3]={cy,0,-sy},fwd[3]={sy*cp,-sp,cy*cp};
    const double up[3]={fwd[1]*right[2]-fwd[2]*right[1],fwd[2]*right[0]-fwd[0]*right[2],fwd[0]*right[1]-fwd[1]*right[0]};
    for(int k=0;k<3;++k){m[k]=static_cast<float>(right[k]);m[4+k]=static_cast<float>(up[k]);m[8+k]=static_cast<float>(fwd[k]*(mirror ? -1 : 1));}
    m[3]=m[7]=m[11]=0.0f;m[12]=x;m[13]=y;m[14]=z;m[15]=1.0f;
}
double MaxDiff(const float a[16],const float b[16]) {
    double d=0;
    for(int i=0;i<16;++i)d=std::fmax(d,std::fabs(static_cast<double>(a[i])-b[i]));
    return d;
}

void Rigid() {
    std::mt19937_64 rng(42);
    std::uniform_real_distribution<double> ang(-3.1,3.1),pit(-1.4,1.4);
    for(int i=0;i<2000;++i) {
        float m[16],r[16];
        Make(m,ang(rng),pit(rng),1,2,3,i%2==1);
        const double s=RigidSign(m);
        Expect(s==(i%2 ? -1.0 : 1.0),"handedness read",s);
        Quat q{};
        Expect(RotationOf(m,s,q),"a rotation has a quaternion");
        RowsOf(q,s,r);
        double d=0;
        for(int k=0;k<12;++k)if(k%4!=3)d=std::fmax(d,std::fabs(static_cast<double>(m[k])-r[k]));
        Expect(d<1e-5,"rotation round trip",d);
    }
    float a[16],b[16],o[16],e[16];
    Make(a,0.0,0.0,0,0,0);Make(b,0.4,0.0,1,0,0);
    Expect(InterpolateRigid(a,b,0.0f,o,10,1) && MaxDiff(o,a)<1e-5,"alpha 0 is the previous",MaxDiff(o,a));
    Expect(InterpolateRigid(a,b,1.0f,o,10,1) && MaxDiff(o,b)<1e-5,"alpha 1 is the current",MaxDiff(o,b));
    Make(e,0.1,0.0,0.25f,0,0);
    Expect(InterpolateRigid(a,b,0.25f,o,10,1) && MaxDiff(o,e)<1e-5,"a quarter of a yaw and a move",MaxDiff(o,e));
    // Pitch and yaw together, mirrored: the middle stays orthonormal and mirrored.
    Make(a,0.3,0.2,0,0,0,true);Make(b,0.5,-0.1,0,1,0,true);
    Expect(InterpolateRigid(a,b,0.5f,o,10,1) && RigidSign(o)==-1.0,"mirrored stays mirrored and rigid");
    // Shortest arc: from just under pi to just over -pi is a small turn.
    Make(a,3.1,0,0,0,0);Make(b,-3.1,0,0,0,0);Make(e,3.1+0.0415926535,0,0,0,0);
    Expect(InterpolateRigid(a,b,0.5f,o,10,0.5f) && MaxDiff(o,e)<1e-4,"the shortest way round",MaxDiff(o,e));
    // Cuts refused.
    Make(a,0,0,0,0,0);Make(b,0,0,50,0,0);
    Expect(!InterpolateRigid(a,b,0.5f,o,10,1),"a teleport is a cut");
    Make(b,2.0,0,0,0,0);
    Expect(!InterpolateRigid(a,b,0.5f,o,10,1),"a big turn is a cut");
    // Mixed handedness, broken matrices, NaN, alpha out of range.
    Make(a,0,0,0,0,0);Make(b,0.1,0,0,0,0,true);
    Expect(!InterpolateRigid(a,b,0.5f,o,10,1),"mirrored against unmirrored refused");
    Make(b,0.1,0,0,0,0);b[0]*=2.0f;
    Expect(!InterpolateRigid(a,b,0.5f,o,10,1),"a scaled matrix refused");
    Make(b,0.1,0,0,0,0);b[5]=std::nanf("");
    Expect(!InterpolateRigid(a,b,0.5f,o,10,1),"NaN refused");
    Make(b,0.1,0,0,0,0);
    Expect(!InterpolateRigid(a,b,1.5f,o,10,1) && !InterpolateRigid(a,b,-0.1f,o,10,1) && !InterpolateRigid(a,b,std::nanf(""),o,10,1),"alpha out of [0, 1] refused");
    // The fourth column comes from the current.
    b[3]=0.0f;b[15]=1.0f;
    Expect(InterpolateRigid(a,b,0.5f,o,10,1) && o[15]==1.0f && o[3]==0.0f,"fourth column from the current");
}

// Stage 4: a scaled root (one length for the three rows), the bones times D, the pose's sum.
void Scaled() {
    float a[16],b[16],o[16],e[16];
    auto scale=[](float* m,float s){for(int i=0;i<3;++i)for(int j=0;j<3;++j)m[i*4+j]*=s;};
    Make(a,0.0,0.0,0,0,0);Make(b,0.4,0.0,1,0,0);Make(e,0.1,0.0,0.25f,0,0);
    scale(a,3.0f);scale(b,3.0f);scale(e,3.0f);
    Expect(InterpolateScaled(a,b,0.25f,o,10,1) && MaxDiff(o,e)<1e-5,"a scaled quarter yaw and move",MaxDiff(o,e));
    Expect(!InterpolateRigid(a,b,0.25f,o,10,1),"which the rigid blend refuses");
    Make(a,0.2,0.1,0,0,0);Make(b,0.2,0.1,0,0,0);Make(e,0.2,0.1,0,0,0);
    scale(a,2.0f);scale(b,4.0f);scale(e,2.5f);
    Expect(InterpolateScaled(a,b,0.25f,o,10,1) && MaxDiff(o,e)<1e-5,"the scale blended too",MaxDiff(o,e));
    Make(a,0.0,0.0,0,0,0);Make(b,0.1,0.0,0,0,0);
    Expect(InterpolateScaled(a,b,0.5f,o,10,1) && RigidSign(o)==1.0,"unscaled stays rigid");
    // The refusal's reason, for the log; kNone exactly when the blend takes the pair.
    Expect(ScaledRefusal(a,b,0.5f,10,1)==Refusal::kNone && RigidRefusal(a,b,0.5f,10,1)==Refusal::kNone,"taken: no reason");
    Expect(RigidRefusal(a,b,1.5f,10,1)==Refusal::kAlpha,"reason: alpha");
    {
        float t[16];std::memcpy(t,b,64);t[12]=50.0f;
        Expect(RigidRefusal(a,t,0.5f,10,1)==Refusal::kMove && !InterpolateRigid(a,t,0.5f,o,10,1),"reason: move");
        Make(t,2.0,0,0,0,0);
        Expect(RigidRefusal(a,t,0.5f,10,1)==Refusal::kTurn && !InterpolateRigid(a,t,0.5f,o,10,1),"reason: turn");
        Make(t,0.1,0,0,0,0,true);
        Expect(RigidRefusal(a,t,0.5f,10,1)==Refusal::kMirrored,"reason: mirrored");
        Make(t,0.1,0,0,0,0);t[0]*=2.0f;
        Expect(RigidRefusal(a,t,0.5f,10,1)==Refusal::kNotRigid && ScaledRefusal(a,t,0.5f,10,1)==Refusal::kNotRigid,
               "reason: not rigid (a squash)");
        Make(t,0.1,0,0,0,0);scale(t,3.0f);
        Expect(RigidRefusal(a,t,0.5f,10,1)==Refusal::kNotRigid && ScaledRefusal(a,t,0.5f,10,1)==Refusal::kNone,
               "a uniform scale: rigid refuses, scaled takes");
    }
    b[0]*=2.0f;b[1]*=2.0f;b[2]*=2.0f;
    Expect(!InterpolateScaled(a,b,0.5f,o,10,1),"a squash (rows of two lengths) refused");
    Make(b,0.1,0.0,0,0,0);scale(b,0.0f);
    Expect(!InterpolateScaled(a,b,0.5f,o,10,1),"a zero scale refused");
    Make(b,0.1,0.0,50,0,0);scale(b,2.0f);scale(a,2.0f);
    Expect(!InterpolateScaled(a,b,0.5f,o,10,1),"a scaled teleport is a cut");
    // D = cur^-1 * shown: the root bone times D is the shown root, a second bone keeps its place relative to the root.
    Make(a,0.0,0.0,0,0,0);Make(b,0.4,0.2,1,2,3);scale(a,1.5f);scale(b,1.5f);
    Expect(InterpolateScaled(a,b,0.5f,e,10,1),"blend for D");
    // The inverse of b (uniform scale s, rotation R, translation t): R^T/s, -t R^T/s.
    float inv[16]={},d[16]={};
    const float s2=1.5f*1.5f;
    for(int i=0;i<3;++i)for(int j=0;j<3;++j)inv[i*4+j]=b[j*4+i]/s2;
    for(int j=0;j<3;++j)inv[12+j]=-(b[12]*inv[j]+b[13]*inv[4+j]+b[14]*inv[8+j]);
    inv[15]=1.0f;
    for(int i=0;i<4;++i)for(int j=0;j<4;++j)
        d[i*4+j]=inv[i*4]*e[j]+inv[i*4+1]*e[4+j]+inv[i*4+2]*e[8+j]+inv[i*4+3]*e[12+j];
    float bones[32];
    std::memcpy(bones,b,64);
    Make(o,0.9,-0.3,4,5,6);
    std::memcpy(bones+16,o,64);
    float rel[16];   // bone 1 in the root's frame before
    for(int i=0;i<4;++i)for(int j=0;j<4;++j)
        rel[i*4+j]=o[i*4]*inv[j]+o[i*4+1]*inv[4+j]+o[i*4+2]*inv[8+j]+o[i*4+3]*inv[12+j];
    const std::uint64_t before=PoseSum(bones,2);
    MulBones(bones,2,d);
    Expect(MaxDiff(bones,e)<1e-4,"the root times D is the shown root",MaxDiff(bones,e));
    float back[16];
    for(int i=0;i<4;++i)for(int j=0;j<4;++j)
        back[i*4+j]=rel[i*4]*e[j]+rel[i*4+1]*e[4+j]+rel[i*4+2]*e[8+j]+rel[i*4+3]*e[12+j];
    Expect(MaxDiff(bones+16,back)<1e-4,"another bone moves with the root",MaxDiff(bones+16,back));
    const std::uint64_t after=PoseSum(bones,2);
    Expect(after!=before,"the sum sees the write");
    bones[17]+=1e-6f;
    Expect(PoseSum(bones,2)!=after,"and a one-ulp rewrite of one bone");
    float swapped[32];
    std::memcpy(swapped,bones+16,64);std::memcpy(swapped+16,bones,64);
    Expect(PoseSum(swapped,2)!=PoseSum(bones,2),"and bones swapped in place");
}

// The input across presentation frames (docs/re/unlimited-fps-re.md §2.4), the order frame_rate.cpp gives it. The game's
// wrapper update (0x1182BC0, one action here) clears the edges and sets them on a change since the last update; the
// game runs it after System::Update, so the step reads the last frame's. With the frame gate the plugin runs it before
// System::Update and only on a frame with ticks; a frame without clears the edges for the UI (ClearForUi). Control: the
// game's own order at a frame rate above the tick rate, where an edge set on a frame without a step is gone before one.
struct Edges { int pressed=0,released=0; };
struct Action {
    bool current=false;
    Edges edges{};
    void Update(bool down) {
        edges={};
        if(down!=current){if(down)edges.pressed=1;else edges.released=1;}
        current=down;
    }
};

void InputEdges() {
    std::mt19937_64 rng(7);
    for(int moved=0;moved<2;++moved) {
        u64 uiSaw=0,stepSaw=0,stepShould=0;
        Action act;
        bool down=false,downAtStep=false;
        for(int frame=0;frame<200000;++frame) {
            // A step one frame in three on average, presses of 1.. frames.
            const u64 ticks=(rng()%3)==0 ? 1 : 0;
            if(!down && rng()%5==0)down=true;
            else if(down && rng()%2==0)down=false;
            if(moved) {
                if(ticks)act.Update(down);
                else act.edges={};
            }
            if(ticks) {
                stepSaw+=static_cast<u64>(act.edges.pressed);
                // A press the step should see: up at the last step, down at this one (the game's own sampling at the
                // tick rate: a tap between two ticks is no press to it either).
                stepShould+=(down && !downAtStep) ? 1u : 0u;
                downAtStep=down;
            }
            if(!moved)act.Update(down);
            uiSaw+=static_cast<u64>(act.edges.pressed);
        }
        if(moved) {
            Expect(stepSaw==stepShould,"wrappers updated before the step: each press a tick samples is seen once",
                   static_cast<double>(stepSaw),static_cast<double>(stepShould));
            Expect(uiSaw==stepSaw,"and the UI sees each of them once",static_cast<double>(uiSaw),static_cast<double>(stepSaw));
        } else {
            Expect(stepSaw<stepShould*9/10,"the game's order above the tick rate misses presses (what the move is for)",
                   static_cast<double>(stepSaw),static_cast<double>(stepShould));
        }
    }
}
void OverloadPaceTests() {
    const u64 freq=10'000'000,tick=crew::pacing::TickPeriod(freq);   // ~16.683 ms
    const u64 ms=freq/1000;
    // 1. Isolated single-frame spike in normal 60/170 Hz play: ZERO ticks dropped, full catch-up!
    {
        OverloadPace op{};
        std::uint32_t clamped=0;
        for(int i=0;i<20;++i) {
            const std::uint32_t n=op.Apply(1,true,clamped);
            Expect(n==1 && clamped==0 && !op.overloaded,"normal 1-tick frame stays unlocked");
            op.NoteWork(5*ms,1,tick);
        }
        // Single 35 ms hitch -> rawTicks=2 arrives. Must allow n=2 catch-up!
        op.NoteWork(35*ms,1,tick);
        std::uint32_t n=op.Apply(2,true,clamped);
        Expect(n==2 && clamped==0 && !op.overloaded,"isolated 35 ms spike still catches up without dropping ticks",n,clamped);
        // Catch-up of 2 cheap ticks finishes in 12 ms (< 2*16.68 ms) -> recovers immediately!
        op.NoteWork(12*ms,2,tick);
        n=op.Apply(1,true,clamped);
        Expect(n==1 && clamped==0 && !op.overloaded && op.slowStreak==0 && op.lateStreak==0,"isolated spike clears streaks");
    }
    // 2. Sustained heavy overload (20.2 ms sim + 2.6 ms render, matching 2026-12-27 Steel Tide):
    //    measure steady-state (t in [1 s, 11 s]) after initial lock-in; vanilla min(n, 3) collapses to
    //    ~15.8 FPS (3.0 steps/frame), while OverloadPace runs ~43.8 FPS (1.0 step/frame).
    auto runOverload=[&](bool enabled,double& outFps,double& outSimSpeed,double& outStepsPerFrame,u64& outClamped) {
        GameClock clock{1000000,0,tick};
        Gate g{};
        OverloadPace op{};
        const u64 slot=PresentPeriod(freq,170);
        const u64 warmEnd=clock.base+freq,measureEnd=warmEnd+freq*10;
        u64 now=clock.base,measureStart=0,frames=0,steps=0;
        outClamped=0;
        while(now<measureEnd) {
            if(!Ready(g,now,170,slot)){now+=WaitCounts(g,now,170);continue;}
            const auto raw=static_cast<std::uint32_t>(clock.Count(now));
            std::uint32_t clamped=0;
            const std::uint32_t n=op.Apply(raw,enabled,clamped);
            const u64 work=2600*(freq/1'000'000)+static_cast<u64>(n)*20200*(freq/1'000'000);   // 2.6 ms + n*20.2 ms
            const u64 frameStart=now;
            now+=work;
            if(n>0)op.NoteWork(work,n,tick);
            if(frameStart>=warmEnd) {
                if(!measureStart)measureStart=frameStart;
                outClamped+=clamped;
                ++frames;
                steps+=n;
            }
        }
        const double secs=static_cast<double>(now-measureStart)/static_cast<double>(freq);
        outFps=static_cast<double>(frames)/secs;
        outSimSpeed=static_cast<double>(steps)/(secs*59.94);
        outStepsPerFrame=static_cast<double>(steps)/static_cast<double>(frames);
    };
    double vanFps=0,vanSim=0,vanSpf=0,optFps=0,optSim=0,optSpf=0;
    u64 vanClamped=0,optClamped=0;
    runOverload(false,vanFps,vanSim,vanSpf,vanClamped);
    runOverload(true,optFps,optSim,optSpf,optClamped);
    Expect(vanClamped==0 && vanFps<17.0 && vanSpf>2.95,"vanilla locks into 3-tick catch-up spiral (~15.8 FPS)",vanFps,vanSpf);
    Expect(optClamped>0 && optFps>40.0 && optSpf<1.05,"OverloadPace delivers >40 FPS (~43.8 FPS, 1 step/frame)",optFps,optSpf);
    Expect(optFps>vanFps*2.5,"OverloadPace gives >2.5x FPS gain under 20.2 ms sustained overload",optFps,vanFps);
    Expect(optSim>vanSim*0.90,"simspeed stays within 10% of vanilla while tripling display responsiveness",optSim,vanSim);

    // 3. Borderline overload (18 ms/step) + clean recovery under 60 Hz VSync (no 0-tick frames, only fast 1-tick work).
    {
        OverloadPace op{};
        std::uint32_t clamped=0;
        op.NoteWork(18*ms,1,tick);
        op.NoteWork(18*ms,1,tick);
        const std::uint32_t n=op.Apply(2,true,clamped);
        Expect(n==1 && clamped==1 && op.overloaded,"borderline 18 ms sustained work enters overload before 2-tick stutter");
        // Combat ends under 60 Hz VSync: work drops to 8 ms (well below 15/16 of 16.68 ms) while rawTicks stays 1.
        for(unsigned i=0;i<OverloadPace::kRecoverFastSteps-1;++i) {
            op.Apply(1,true,clamped);
            op.NoteWork(8*ms,1,tick);
            Expect(op.overloaded,"hysteresis holds overload until kRecoverFastSteps fast steps complete");
        }
        op.Apply(1,true,clamped);
        op.NoteWork(8*ms,1,tick);
        Expect(!op.overloaded,"recovers cleanly from overload under 60 Hz VSync");
    }
    // 4. Uncapped recovery: a single 0-tick frame immediately clears overload.
    {
        OverloadPace op{};
        std::uint32_t clamped=0;
        op.NoteWork(22*ms,1,tick);
        op.NoteWork(22*ms,1,tick);
        op.Apply(2,true,clamped);
        Expect(op.overloaded,"entered overload");
        const std::uint32_t n=op.Apply(0,true,clamped);
        Expect(n==0 && clamped==0 && !op.overloaded,"0-tick frame immediately clears overload");
    }
}
}  // namespace

int main() {
    {
        std::mt19937 random(20261226);
        std::uniform_real_distribution<float> value(-500.0f,500.0f);
        float source[16*64+1],expected[16*64],output[16*64+1],d[16];
        bool exact=true;
        for(int trial=0;trial<256;++trial) {
            for(float& x:source)x=value(random);
            for(float& x:d)x=value(random);
            const float* m=source+1;
            for(int i=0;i<64*16;i+=4)for(int j=0;j<4;++j)
                expected[i+j]=m[i]*d[j]+m[i+1]*d[4+j]+m[i+2]*d[8+j]+m[i+3]*d[12+j];
            crew::framerate::MulBonesTo(m,output+1,64,d);
            crew::framerate::MulBones(source+1,64,d);
            if(std::memcmp(expected,output+1,sizeof(expected)) || std::memcmp(expected,source+1,sizeof(expected)))exact=false;
        }
        Expect(exact,"out-of-place and in-place presentation pose transforms match the scalar rows byte for byte");
    }
    CapSettings();
    Slots();
    Loop();
    LoopCountFirst();
    LoadingLoop();
    Alpha();
    Rigid();
    Scaled();
    InputEdges();
    OverloadPaceTests();
    std::printf("frame_rate_check: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
