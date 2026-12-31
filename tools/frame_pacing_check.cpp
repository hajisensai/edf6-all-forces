// The frame step's wait for the next tick (src/frame_pacing_logic.h, frame_pacing.cpp TickWait) against the game's tick
// clock 0x11DAE60 written out here as the disassembly reads (docs/re/frame-pacing-re.md), offline:
//  - the period: freq*100/5994 is what the compiler's multiply by 0xAEF006D5604455C3 >> 76 gives, for the usual QPC
//    frequencies and random ones;
//  - the boundary: right after a boundary a whole period to wait, exactly on it and past it (one tick or many) none,
//    and on random states the clock gives 0 ticks one count before what TickWait waits for and 1 at it;
//  - QPC wrapping around: the start-up reading near 2^64 and now past 0, the boundary before and after the wrap;
//  - the due time in 100 ns: rounded up (never before the boundary), exact where the frequency divides, no overflow;
//  - the loop played out on a fake clock: each frame whose work ends inside a tick waits once and steps one tick.
// Exit code 1 when one fails. Built with offline_checks: cmake --build build --target frame_pacing_check && build\frame_pacing_check.exe
#include "../src/frame_pacing_logic.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

namespace {
using namespace crew::pacing;
using u64=std::uint64_t;
int failures=0,checks=0;

void Expect(bool ok,const char* what,u64 a=0,u64 b=0) {
    ++checks;
    if(ok)return;
    ++failures;
    std::printf("FAIL %s (%llu, %llu)\n",what,static_cast<unsigned long long>(a),static_cast<unsigned long long>(b));
}
void SurfaceMeasurement() {
    for(unsigned flags=0;flags<512;++flags) {
        const bool allow=MeasurementSurface(flags&1,flags&2,flags&4,flags&8,flags&16,flags&32,flags&64,flags&128,flags&256);
        Expect(allow==(flags==159),"only explicit offline native 4K measurement",flags);
    }
    constexpr TrialExtent desktop{1920,1080},other{1280,720},full=kMeasureExtent;
    for(auto s:{desktop,full})for(unsigned mode=0;mode<5;++mode)
        Expect(MeasurementWindow(s,s,s,mode,8,0xffffffffu,true,true)==(mode==0 || mode==2),
               "only non-exclusive modes",mode);
    Expect(!MeasurementWindow(other,other,other,0,8,0xffffffffu,true,true),"unknown desktop size");
    Expect(!MeasurementWindow(desktop,other,desktop,2,8,0xffffffffu,true,true),"cropped viewport");
    Expect(!MeasurementWindow(desktop,desktop,other,2,8,0xffffffffu,true,true),"letterbox mismatch");
    Expect(!MeasurementWindow(desktop,desktop,desktop,0,1,0xffffffffu,true,true),"no multisampling");
    Expect(!MeasurementWindow(desktop,desktop,desktop,0,8,0,true,true),"foreign sample pattern");
    Expect(!MeasurementWindow(desktop,desktop,desktop,0,8,0xffffffffu,false,true),"visible window");
    Expect(!MeasurementWindow(desktop,desktop,desktop,0,8,0xffffffffu,true,false),"not an offline launch");
    // Observe the physical 16:9 content, both possible visible regions
    // and their *different* physical origins. Only rendering uses 0,0.
    constexpr TrialExtent wide=kWideClient,bar{512,0};
    for(unsigned cropped=0;cropped<2;++cropped)for(unsigned mask=0;mask<512;++mask) {
        const auto visible=cropped ? desktop : wide;
        const auto offset=cropped ? bar : TrialExtent{};
        const bool allowed=MeasurementWindow(wide,mask&1 ? visible : other,mask&2 ? desktop : wide,
            mask&4 ? 2 : 0,mask&8 ? 8 : 4,mask&16 ? 0xffffffffu : 0,(mask&32)!=0,(mask&64)!=0,
            mask&128 ? wide : desktop,mask&256 ? offset : TrialExtent{256,0});
        Expect(allowed==(mask==511),"hidden wide client requires a coherent original layout",mask,cropped);
    }
    Expect(!MeasurementWindow(wide,desktop,desktop,2,8,0xffffffffu,true,true,wide,{}),"missing side bars");
    Expect(!MeasurementWindow(wide,wide,desktop,2,8,0xffffffffu,true,true,wide,bar),"raw viewport with offset");
    Expect(!MeasurementWindow(wide,wide,wide,2,8,0xffffffffu,true,true,wide,{}),"unverified native crop");
    for(unsigned mask=0;mask<256;++mask) {
        const bool ok=MeasurementResult(mask&1 ? full : desktop,mask&2 ? full : desktop,mask&4 ? 8 : 1,
            mask&8 ? full : desktop,mask&16 ? full : desktop,mask&32 ? 1 : 8,mask&64,mask&128);
        Expect(ok==(mask==255),"require actual 4K scene and presentation dimensions",mask);
    }
}

// 0x11DAE81..0x11DAEA1: rcx = freq*100; rdx:rax = rcx*0xAEF006D5604455C3; r9 = rdx >> 12.
u64 GamePeriod(u64 freq) {
    u64 high=0;
    _umul128(freq*100u,0xAEF006D5604455C3ull,&high);
    return high>>12;
}

// 0x11DAE60 itself on a state {base, last}: returns the ticks and moves last the way the game does.
struct GameClock {
    u64 base,last,freq;
    u64 Count(u64 now) {
        const u64 period=GamePeriod(freq);
        const u64 n=(now-base-last)/period;
        if(n>=1)last+=n*period;
        return n;
    }
};

void Period() {
    for(u64 f:{10'000'000ull,3'579'545ull,2'441'406ull,1'000'000'000ull,14'318'180ull,24'000'000ull})
        Expect(TickPeriod(f)==GamePeriod(f),"the period is the game's at a usual frequency",TickPeriod(f),GamePeriod(f));
    Expect(TickPeriod(10'000'000)==166'833,"10 MHz: a tick is 166833 counts (1/59.94 s)",TickPeriod(10'000'000));
    std::mt19937_64 rng(7);
    for(int i=0;i<200000;++i){
        const u64 f=rng()>>(rng()%57+7);   // freq*100 must not wrap for the plain division to be the game's
        Expect(TickPeriod(f)==GamePeriod(f),"the period is the game's at a random frequency",f);
    }
}

void Boundary() {
    const u64 freq=10'000'000,period=TickPeriod(freq),base=123'456'789,last=40*period;
    const u64 edge=base+last+period;   // the next boundary
    Expect(CountsToBoundary(base+last,base,last,period)==period,"right after a boundary: a whole tick to wait");
    Expect(CountsToBoundary(base+last+1,base,last,period)==period-1,"one count after it");
    Expect(CountsToBoundary(edge-1,base,last,period)==1,"one count before the next");
    Expect(CountsToBoundary(edge,base,last,period)==0,"exactly on the boundary: no wait");
    Expect(TicksPassed(edge,base,last,period)==1,"exactly on the boundary the game counts one tick");
    Expect(CountsToBoundary(edge+5,base,last,period)==0,"past the boundary: no wait");
    Expect(CountsToBoundary(edge+3*period+7,base,last,period)==0,"several ticks past: no wait");
    Expect(TicksPassed(edge+3*period+7,base,last,period)==4,"several ticks past the game counts them all");
    Expect(CountsToBoundary(edge,base,last,0)==0 && TicksPassed(edge,base,last,0)==0,"no period: nothing to wait for");

    std::mt19937_64 rng(11);
    for(int i=0;i<200000;++i){
        const u64 f=1'000'000+rng()%2'000'000'000,p=TickPeriod(f);
        GameClock clock{rng(),(rng()%1'000'000)*p,f};   // any start-up reading (wrapping included), any boundary
        const u64 now=clock.base+clock.last+rng()%p;   // inside the tick: 0x11DAE60 just returned 0
        if(clock.Count(now)!=0){Expect(false,"inside the tick the game counts none",now);continue;}
        const u64 wait=CountsToBoundary(now,clock.base,clock.last,p);
        Expect(wait>=1 && wait<=p,"inside a tick: between one count and one tick",wait,p);
        GameClock early=clock;
        Expect(early.Count(now+wait-1)==0,"one count before the wait ends: still no tick",wait);
        Expect(clock.Count(now+wait)==1,"when the wait ends: one tick",wait);
        Expect(CountsToBoundary(now+wait,clock.base,clock.last,p)==p,"after the step: the next whole tick ahead");
    }
}

void Wrap() {
    const u64 freq=10'000'000,period=TickPeriod(freq);
    // Start-up just under 2^64: the boundary itself lies before the wrap, now after it.
    const u64 base=~u64{0}-period/2,last=0;
    const u64 now=base+period/4;   // still before the wrap
    Expect(now>base,"the reading before the wrap");
    Expect(CountsToBoundary(now,base,last,period)==period-period/4,"before the wrap: the rest of the tick");
    const u64 after=base+period-3;   // past 0: wrapped
    Expect(after<base,"the reading after the wrap");
    Expect(CountsToBoundary(after,base,last,period)==3,"across the wrap: three counts left");
    Expect(CountsToBoundary(base+period,base,last,period)==0 && TicksPassed(base+period,base,last,period)==1,
           "the boundary after the wrap is on time");
    // The boundary past the wrap and the game's own step across it.
    GameClock clock{u64{0}-10*period+period/2,9*period,freq};   // the next boundary at period/2 past 0
    const u64 inTick=clock.base+clock.last+period/3;   // before the wrap
    const u64 wait=CountsToBoundary(inTick,clock.base,clock.last,period);
    Expect(inTick+wait<inTick,"the boundary lies past the wrap");
    Expect(clock.Count(inTick+wait-1)==0 && clock.Count(inTick+wait)==1,"the game steps exactly there across the wrap");
}

void DueTime() {
    Expect(CountsTo100ns(0,10'000'000)==0,"no counts: no wait");
    Expect(CountsTo100ns(1,10'000'000)==1,"10 MHz: a count is 100 ns");
    Expect(CountsTo100ns(166'833,10'000'000)==166'833,"10 MHz: a tick is its counts");
    Expect(CountsTo100ns(1,3'000'000)==4,"3 MHz: a count rounded up to 400 ns",CountsTo100ns(1,3'000'000));
    Expect(CountsTo100ns(3,3'000'000)==10,"3 MHz: three counts exactly 1 us");
    Expect(CountsTo100ns(1,1'000'000'000)==1,"1 GHz: a count still waits 100 ns");
    Expect(CountsTo100ns(~u64{0},1)==UINT64_MAX,"a quotient past 64 bits is the most there is");
    std::mt19937_64 rng(13);
    for(int i=0;i<200000;++i){
        const u64 f=1+rng()%4'000'000'000ull,c=1+rng()%(TickPeriod(f)+1);
        const u64 due=CountsTo100ns(c,f);
        // due*f >= c*10^7 > (due-1)*f, in 128 bits.
        u64 h1=0,h2=0,h3=0;
        const u64 l1=_umul128(due,f,&h1),l2=_umul128(c,10'000'000u,&h2),l3=_umul128(due-1,f,&h3);
        const bool notEarly=h1>h2 || (h1==h2 && l1>=l2),tight=h3<h2 || (h3==h2 && l3<l2);
        Expect(notEarly,"the due time never ends before the boundary",c,f);
        Expect(tight,"the due time is the least that does",c,f);
    }
}

// The frame step on a fake clock: work, `while(!(n=0x11DAE60())) TickWait();`, with the timer ending `late` after due.
void Loop() {
    for(u64 freq:{10'000'000ull,3'579'545ull,1'000'000'000ull}){
        const u64 period=TickPeriod(freq);
        GameClock clock{~u64{0}-50*period,0,freq};   // wraps during the run
        u64 now=clock.base;
        std::mt19937_64 rng(freq);
        int waits=0,frames=0,ticks=0;
        for(int frame=0;frame<5000;++frame){
            now+=rng()%(period-freq/10'000-2);   // the frame's work: ends inside the tick after the last wait's lateness
            u64 n=clock.Count(now);
            while(!n){
                const u64 due=CountsTo100ns(CountsToBoundary(now,clock.base,clock.last,period),freq);
                // The timer: due*100 ns as counts (rounded up as the kernel's clock would reach it), then a latency.
                u64 h=0;const u64 l=_umul128(due,freq,&h);u64 r=0;
                u64 counts=_udiv128(h,l,10'000'000u,&r);
                counts+=(r?1u:0u)+rng()%(freq/10'000);   // up to 0.1 ms late
                now+=counts;
                ++waits;
                n=clock.Count(now);
            }
            ++frames;ticks+=static_cast<int>(n);
        }
        Expect(waits==frames,"each frame inside a tick waits exactly once",static_cast<u64>(waits),static_cast<u64>(frames));
        Expect(ticks==frames,"and steps exactly one tick",static_cast<u64>(ticks),static_cast<u64>(frames));
    }
}
// EDF6VR / an FPS unlimiter on the frame step's wait (frame_pacing_logic.h ForeignTickWait): the game's bytes and no
// EDF6VR are the only "none"; EDF6VR wins over the bytes (it patches later); each byte of either site counts.
void ForeignWaits() {
    const unsigned char waitSig[6]={0xFF,0x15,0xBD,0x27,0x5B,0x00},branchSig[2]={0x74,0xEA};
    const unsigned char nops[6]={0x90,0x90,0x90,0x90,0x90,0x90};
    unsigned char wait[6],branch[2];
    std::memcpy(wait,waitSig,6);std::memcpy(branch,branchSig,2);
    Expect(ForeignTickWait(wait,waitSig,branch,branchSig,false)==Foreign::kNone,"the game's bytes, no EDF6VR: ours");
    Expect(ForeignTickWait(wait,waitSig,branch,branchSig,true)==Foreign::kVr,"EDF6VR beside us, bytes still the game's: its");
    Expect(ForeignTickWait(nops,waitSig,nops,branchSig,false)==Foreign::kWait,"the unlimiter's NOPs: not ours");
    Expect(ForeignTickWait(nops,waitSig,nops,branchSig,true)==Foreign::kVr,"EDF6VR named first");
    for(int i=0;i<6;++i) {
        std::memcpy(wait,waitSig,6);wait[i]^=0x01;
        Expect(ForeignTickWait(wait,waitSig,branch,branchSig,false)==Foreign::kWait,"one wait byte changed",static_cast<u64>(i));
    }
    std::memcpy(wait,waitSig,6);
    for(int i=0;i<2;++i) {
        std::memcpy(branch,branchSig,2);branch[i]^=0x01;
        Expect(ForeignTickWait(wait,waitSig,branch,branchSig,false)==Foreign::kBranch,"one branch byte changed",static_cast<u64>(i));
    }
    // Our own redirect (call rel32 + nop) at the wait is "not the game's" too: asked once, before TickWait goes in.
    const unsigned char ours[6]={0xE8,0x10,0x20,0x30,0x40,0x90};
    Expect(ForeignTickWait(ours,waitSig,branchSig,branchSig,false)==Foreign::kWait,"a redirected wait is not the game's");
}
}  // namespace

int main() {
    // Normal users, unrelated diagnostic modes and different presentation
    // paths never enter the isolated 4x/8x experiment.
    for(int count=-2;count<18;++count)for(unsigned flags=0;flags<16;++flags) {
        const bool on=MeasurementMsaa(count,(flags&1)!=0,(flags&2)!=0,(flags&4)!=0,(flags&8)!=0);
        Expect(on==((count==4 || count==8) && flags==3),"MSAA test admission");
    }
    DeviceParams original{},copy{};
    std::memset(&original,0xA5,sizeof(original));
    original.samples=8;original.quality=0xFFFFFFFFu;
    const DeviceParams baseline=original;
    for(int count:{8,4,4,8}) {
        Expect(SampleCopy(&original,count,copy),"MSAA test request");
        Expect(copy.samples==static_cast<unsigned>(count),"MSAA requested count");
        copy.samples=8;
        Expect(!std::memcmp(&original,&baseline,sizeof(original)) &&
               !std::memcmp(&copy,&baseline,sizeof(copy)),"MSAA changes only the copy count");
    }
    Expect(!SampleCopy(nullptr,4,copy) && !SampleCopy(&original,2,copy),"invalid MSAA inputs");
    original.quality=0;Expect(!SampleCopy(&original,4,copy),"unknown quality stays native");
    original.quality=0xFFFFFFFFu;original.samples=1;Expect(!SampleCopy(&original,8,copy),"foreign cap stays native");
    constexpr u64 pairs[]{3,12,48,192,768,3072},overlap[]{1,2,4,8,10};
    const auto p=ChooseCores(pairs,6,0xFFF);
    Expect(p.valid() && p.game==10 && p.render==8,"prefer independent physical cores");
    const auto few=ChooseCores(pairs,6,0xAA);
    Expect(few.game==7 && few.render==5,"respect restricted process mask");
    Expect(!ChooseCores(pairs,6,0x3F).valid() && !ChooseCores(overlap,5,0xFF).valid(),"no hints for too few or overlapping cores");
    SurfaceMeasurement();
    Period();
    Boundary();
    Wrap();
    DueTime();
    Loop();
    ForeignWaits();
    Expect(SleepCounts(1500,10000000,200)==0,"a short high-rate slot finishes without arming a timer");
    Expect(SleepCounts(50000,10000000,200)==48000,"a 200 Hz slot reserves at most 200 us");
    Expect(SleepCounts(10000,10000000,1000)==9500,"a 1000 Hz slot reserves at most 50 us");
    for(int cap:{-1,0,1,60,144,165})
        Expect(SleepCounts(15000,10000000,cap)==15000,"lower rates and unlimited retain the original timer");
    WorldFlushPolicy policy{};
    for(unsigned i=0;i<65;++i) {
        Expect(!policy.Submit(0) && !policy.Submit(1),"draw setup can batch");
        Expect(policy.Submit(4)==(i%8==0),"bounded draw submission",i);
        Expect(policy.Submit(5),"shared call always submits occlusion queries",i);
    }
    WorldFlushPolicy latentPolicy{0,true};
    for(unsigned i=0;i<16;++i) {
        Expect(!latentPolicy.Submit(5),"latent queries skip mid-view command 5 flush",i);
        Expect(latentPolicy.Submit(4)==(i%8==0),"latent policy preserves bounded draw submission",i);
    }
    for(unsigned i=0;i<32;++i)if(i!=0 && i!=1 && i!=4)
        Expect(policy.Submit(i),"unknown and non-draw commands submit immediately",i);
    Expect(policy.Submit(~0u),"foreign or nested command outside scope");
    policy={};
    Expect(policy.Submit(4),"first draw of a fresh view submits");
    const auto checkInterval=[](bool latent,unsigned every,unsigned expected) {
        WorldFlushPolicy view{0,latent,every};
        Expect(!view.Submit(0),"command 0 batches",latent,every);
        Expect(!view.Submit(1),"command 1 batches",latent,every);
        Expect(view.Submit(2),"command 2 submits",latent,every);
        Expect(view.Submit(5)==!latent,"only synchronous queries submit",latent,every);
        unsigned submitted=0;
        for(unsigned i=0;i<100;++i) {
            const bool flush=view.Submit(4);
            if(i==0)Expect(flush,"first draw submits at every interval",latent,every);
            if(flush)++submitted;
        }
        Expect(submitted==expected,"submissions per 100 draw batches",latent,every);
    };
    checkInterval(true,8,13);
    checkInterval(true,32,4);
    checkInterval(true,0,1);
    checkInterval(false,8,13);
    checkInterval(false,32,13);
    checkInterval(false,0,13);
    if(failures){std::printf("frame pacing: %d of %d checks failed\n",failures,checks);return 1;}
    std::printf("frame pacing: %d checks ok\n",checks);
    return 0;
}
