// The measurement of snapshot_probe.h. ini SnapshotProbe (hooks installed at start when not 0; the value itself is read
// live): 0 idle, 1 D1 alone, 2 D2 alone, 3 the rounds: base, D1, D2, base, D1, D2 ...
// SnapshotProbeSeconds a stage, counted in time the steps run (a pause or a load does not count), after
// SnapshotProbeDelay seconds of the mission. The first second of a stage is not measured.
//
// The step, on the simulation thread: from the recording's return (the step loop's start) or the last step's end to the
// return of 0x1193D50, the loop's last call for the step (0x11996B3; not reached while paused). The capture runs after
// it and is timed apart, so `step` compares like with like in all three stages, and `step+capture` is what a step then
// costs. The stock recording still copies the poses too: in the final loop the capture replaces that.
//
// Lines (one of each a stage; every one names its stage and round):
//   SNAPSHOT base / D1 / D2 round N step ...        the simulation's
//   SNAPSHOT D1 round N check ... verdict ...       bits and capture time
//   SNAPSHOT D2 round N picture ... verdict ...     the thread's own time and spacing, written by it
//   SNAPSHOT D2 round N slowdown ... verdict ...    against the base stages on both sides, written when the next one ends
#include "snapshot_probe.h"
#include "config.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "render_record.h"
#include "scene_object.h"
#include "snapshot_capture.h"
#include "snapshot_picture.h"
#include "worker_pool.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace crew::snapshot {
namespace {
// test dword ptr [r14+0CDCh],eax; jne; lea rdx,[rsp+38h]; mov rcx,r14; call 0x1193D50
constexpr unsigned kStepEndCall=0x11996B3,kStepEnd=0x1193D50;
constexpr unsigned char kStepEndSig[]={0x48,0x8D,0x54,0x24,0x38,0x49,0x8B,0xCE,0xE8,0x98,0xA6,0xFF,0xFF};
constexpr double kPictureHz=160.0,kMarginMs=3.0,kSettleMs=1000.0;
constexpr std::uint32_t kSceneryBoxes=4700;      // the steel tide's static draws (docs/notes/steel-tide-160.md's scene)
constexpr std::size_t kMostSamples=1<<17;

enum Stage : int { kIdle,kBase,kD1,kD2 };
constexpr const char* kNames[]={"idle","base","D1","D2"};

double msPerTick=0,ticksPerMs=0;
std::int64_t Now() noexcept { LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart; }

struct Samples {
    std::vector<float> ms;
    double sum=0;
    void Add(double v) noexcept { if(ms.size()<ms.capacity()){ms.push_back(static_cast<float>(v));sum+=v;} }
    void Clear() noexcept { ms.clear();sum=0; }
    double Mean() const noexcept { return ms.empty() ? 0 : sum/static_cast<double>(ms.size()); }
    // Sorts: for the stage's end.
    double At(double p) noexcept {
        if(ms.empty())return 0;
        std::sort(ms.begin(),ms.end());
        return ms[static_cast<std::size_t>(p*static_cast<double>(ms.size()-1))];
    }
};

// The simulation thread's.
struct Sim {
    Stage stage=kIdle;
    unsigned round=0;
    double stageMs=0,missionMs=0;
    std::int64_t mark=0,lastStep=0;
    bool settled=false;
    StepClock clock;
    Samples step,capture;
    double readMs=0,numberMs=0,copyMs=0,objects=0;
    Captured last{};
    unsigned failed=0,restarts=0,odd=0,cut=0,fresh=0;
    // D1's check.
    std::uint64_t checked=0,wrongBones=0,wrongSteps=0,streak=0,bestStreak=0,bones=0,models=0,missing=0,learnt=0,extra=0,boarding=0;
    unsigned moved=0,unchecked=0;
    bool awaiting=false;
    // D2 against its neighbours.
    double baseBefore=0,d2Step=0,d2Total=0;
    unsigned d2Round=0;
} sim;

// The picture thread's, its own; `wanted` and `parked` are the only words between the two.
std::atomic<int> wanted{0};              // the D2 round it runs for, 0: park
std::atomic<bool> parked{true},settledPicture{false};
HANDLE wakePicture=nullptr;

struct PictureStage {
    Samples own,gap,cull,blend,pack;
    std::uint64_t frames=0,none=0,starved=0,jumped=0,faults=0,late=0;
    double visible=0,bones=0,packets=0,groups=0,blended=0,roots=0;
    void Clear() noexcept {
        for(auto* s:{&own,&gap,&cull,&blend,&pack})s->Clear();
        frames=none=starved=jumped=faults=late=0;
        visible=bones=packets=groups=blended=roots=0;
    }
};

void LogPicture(PictureStage& s,int round) noexcept {
    const double n=s.frames ? static_cast<double>(s.frames) : 1.0;
    const double p50=s.own.At(.5),p95=s.own.At(.95),p99=s.own.At(.99),jitter=s.gap.At(.99);
    Log("SNAPSHOT D2 round %d picture frames %llu own mean %.3f p50 %.3f p95 %.3f p99 %.3f ms, spacing error p50 %.3f p99 %.3f ms, "
        "parts cull %.3f blend %.3f pack %.3f ms, verdict %s",round,s.frames,s.own.Mean(),p50,p95,p99,s.gap.At(.5),jitter,
        s.cull.Mean(),s.blend.Mean(),s.pack.Mean(),
        s.frames<1000 ? "TOO SHORT" : p95>7 ? "STOP (p95 > 7)" : p95<=5 && jitter<=1.5 ? "PASS" : "BETWEEN");
    Log("SNAPSHOT D2 round %d picture load roots %.0f visible %.0f blended %.0f bones %.0f packets %.0f groups %.0f; "
        "no view %llu, held at the newest %llu, over one step %llu, late a period %llu, faulted %llu",round,s.roots/n,
        s.visible/n,s.blended/n,s.bones/n,s.packets/n,s.groups/n,s.none,s.starved,s.jumped,s.late,s.faults);
}

bool MakeFrame(Picture& p,const FrameView& v) { try { return p.Make(v); } catch(const std::bad_alloc&) { return false; } }

void RunPicture(Picture& picture,PictureStage& s,HANDLE timer,int round) noexcept {
    const auto period=static_cast<std::int64_t>(1000.0/kPictureHz*ticksPerMs);
    std::int64_t due=Now()+period,last=0;
    s.Clear();
    while(wanted.load(std::memory_order_acquire)==round) {
        // Asleep to a third of a millisecond before, awake for the rest.
        const auto left=due-Now()-static_cast<std::int64_t>(0.3*ticksPerMs);
        if(left>0) {
            LARGE_INTEGER t;
            t.QuadPart=-static_cast<LONGLONG>(static_cast<double>(left)*msPerTick*10000.0);
            if(SetWaitableTimer(timer,&t,0,nullptr,nullptr,FALSE))WaitForSingleObject(timer,INFINITE);
        }
        while(Now()<due)YieldProcessor();
        const auto begin=Now();
        const auto view=AcquireFrameView(begin+period);     // it would be on the screen a period from now
        const bool whole=MakeFrame(picture,view);
        const auto end=Now();
        if(settledPicture.load(std::memory_order_relaxed)) {
            const auto& c=picture.Counts();
            const auto& t=picture.Times();
            if(last)s.gap.Add(std::fabs(static_cast<double>(begin-last-period)*msPerTick));
            if(!view)++s.none;
            else {
                ++s.frames;
                s.own.Add(static_cast<double>(end-begin)*msPerTick);
                s.cull.Add(static_cast<double>(t.culled-t.acquired)*msPerTick);
                s.blend.Add(static_cast<double>(t.blended-t.culled)*msPerTick);
                s.pack.Add(static_cast<double>(t.packed-t.blended)*msPerTick);
                s.starved+=view.starved;s.jumped+=view.gap>1;s.faults+=!whole;
                s.roots+=c.roots;s.visible+=c.visible;s.blended+=c.blended;s.bones+=c.bones;s.packets+=c.packets;s.groups+=c.groups;
            }
            last=begin;
        }
        due+=period;
        if(due<end){++s.late;due=end+period-(end-due)%period;}   // on the same grid, the missed ones left out
    }
    Main().Release();
}

DWORD WINAPI PictureThread(void*) {
    SetThreadDescription(GetCurrentThread(),L"EDF6VehicleCrew picture (measurement)");
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
    const HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    auto stage=std::make_unique<PictureStage>();
    for(auto* s:{&stage->own,&stage->gap,&stage->cull,&stage->blend,&stage->pack})s->ms.reserve(kMostSamples);
    for(;;) {
        WaitForSingleObject(wakePicture,INFINITE);
        const int round=wanted.load(std::memory_order_acquire);
        if(!round || !timer){parked.store(true,std::memory_order_release);continue;}
        parked.store(false,std::memory_order_relaxed);
        auto picture=std::make_unique<Picture>(kSceneryBoxes);
        RunPicture(*picture,*stage,timer,round);
        parked.store(true,std::memory_order_release);
        LogPicture(*stage,round);
    }
}

void LogSim() noexcept {
    auto& s=sim;
    const char* name=kNames[s.stage];
    const auto n=static_cast<double>(s.step.ms.empty() ? 1 : s.step.ms.size());
    const double step=s.step.Mean(),capture=s.capture.Mean();
    Log("SNAPSHOT %s round %u step count %zu mean %.3f p50 %.3f p95 %.3f ms, step+capture mean %.3f ms, listed objects %.0f",name,
        s.round,s.step.ms.size(),step,s.step.At(.5),s.step.At(.95),step+capture,s.objects/n);
    if(s.stage==kD1 || s.stage==kD2) {
        const double p50=s.capture.At(.5),p95=s.capture.At(.95),most=s.capture.At(1);
        Log("SNAPSHOT %s round %u capture mean %.3f p50 %.3f p95 %.3f max %.3f ms (find %.3f, number %.3f, copy %.3f), objects %u models %u "
            "bones %u, new %.2f cut %.2f a step, odd bones %u, failed %u, clock restarts %u",name,s.round,capture,p50,p95,most,
            s.readMs/n,s.numberMs/n,s.copyMs/n,s.last.objects,s.last.models,s.last.bones,s.fresh/n,s.cut/n,s.odd,s.failed,s.restarts);
        if(s.stage==kD1) {
            const double c=s.checked ? static_cast<double>(s.checked) : 1.0;
            const char* verdict=capture>1.5 ? "STOP (capture > 1.5)" : s.wrongBones || s.missing || s.odd ? "DIFFERS" :
                s.bestStreak<1000 ? "TOO SHORT (< 1000 steps in a row)" : p95<=0.8 ? "PASS" : "BETWEEN";
            Log("SNAPSHOT D1 round %u check steps %llu in a row %llu, wrong steps %llu wrong bones %llu of %.0f a step, models %.0f a step, "
                "not captured %llu, first seen %llu, captured only %.1f a step, boarding pose %llu, origin moved %u, steps not drawn %u, verdict %s",
                s.round,s.checked,s.bestStreak,s.wrongSteps,s.wrongBones,static_cast<double>(s.bones)/c,
                static_cast<double>(s.models)/c,s.missing,s.learnt,static_cast<double>(s.extra)/c,s.boarding,s.moved,s.unchecked,verdict);
        }
        LogFindings(name);
        const auto b=Main().Counts();
        Log("SNAPSHOT %s round %u slots published %llu dropped %llu refused %llu cleared %llu (since the start)",name,s.round,b.published,
            b.dropped,b.failed,b.cleared);
    }
    if(s.stage==kD2){s.d2Step=step;s.d2Total=step+capture;s.d2Round=s.round;}
    if(s.stage==kBase) {
        if(s.d2Round && s.baseBefore>0) {
            const double base=0.5*(s.baseBefore+step),slow=100*(s.d2Step/base-1),whole=100*(s.d2Total/base-1);
            Log("SNAPSHOT D2 round %u slowdown step %.3f against base %.3f and %.3f ms: %+.1f%%, with the capture %+.1f%%, verdict %s",
                s.d2Round,s.d2Step,s.baseBefore,step,slow,whole,slow>15 ? "STOP (> 15%)" : slow<=8 ? "PASS" : "BETWEEN");
        }
        s.d2Round=0;s.baseBefore=step;
    }
}

void ClearStage() noexcept {
    auto& s=sim;
    s.stageMs=0;s.settled=false;s.awaiting=false;
    s.step.Clear();s.capture.Clear();
    s.readMs=s.numberMs=s.copyMs=s.objects=0;
    s.failed=s.restarts=s.odd=s.cut=s.fresh=0;
    s.checked=s.wrongBones=s.wrongSteps=s.streak=s.bestStreak=s.bones=s.models=s.missing=s.learnt=s.extra=s.boarding=0;
    s.moved=s.unchecked=0;
}
void Enter(Stage to) noexcept {
    auto& s=sim;
    if(s.stage==kD2){wanted.store(0,std::memory_order_release);settledPicture.store(false);}
    // The numbers hold weak counts on the scene's objects: only while a stage reads them.
    if(s.stage==kD1 || s.stage==kD2)Forget();
    ClearStage();
    s.stage=to;
    s.clock.Reset();
    Listen(to==kD1 || to==kD2);
    if(to==kIdle)return;
    if(to==kBase || !s.round)++s.round;
    if(to==kD2) {
        parked.store(false,std::memory_order_relaxed);
        wanted.store(static_cast<int>(s.round),std::memory_order_release);
        SetEvent(wakePicture);
    }
    Log("SNAPSHOT %s round %u begins",kNames[to],s.round);
}
Stage Next(int mode) noexcept {
    if(mode==1)return kD1;
    if(mode==2)return kD2;
    if(mode!=3)return kIdle;
    // The picture thread ends its last frame on its own; nothing starts it again before a base stage has passed.
    return sim.stage==kBase ? kD1 : sim.stage==kD1 ? kD2 : kBase;
}
bool Belongs(int mode) noexcept {
    return mode==3 ? sim.stage!=kIdle : sim.stage==(mode==1 ? kD1 : mode==2 ? kD2 : kIdle);
}

void AfterStep(const unsigned char* system,std::int64_t end) noexcept {
    auto& s=sim;
    const double since=s.lastStep ? static_cast<double>(end-s.lastStep)*msPerTick : 0;
    s.lastStep=end;
    if(since<1000){s.stageMs+=since;s.missionMs+=since;}
    const int mode=Cfg().snapshotProbe;
    if(!Belongs(mode)) {
        if(s.missionMs<Cfg().snapshotProbeDelay*1000.0 && mode)return;
        if(s.stage!=kIdle)Log("SNAPSHOT %s round %u broken off (SnapshotProbe=%d)",kNames[s.stage],s.round,mode);
        s.baseBefore=0;s.d2Round=0;
        Enter(Next(mode));
    } else if(s.stage!=kIdle && s.stageMs>=Cfg().snapshotProbeSeconds*1000.0) {
        LogSim();
        // A stage alone goes on under the next number.
        if(mode!=3)++s.round;
        if(mode==1){ClearStage();return;}
        Enter(Next(mode));
    }
    if(s.stage==kIdle)return;
    if(!s.settled && s.stageMs>=kSettleMs){s.settled=true;if(s.stage==kD2)settledPicture.store(true);}
    if(s.settled && s.mark) {
        s.step.Add(static_cast<double>(end-s.mark)*msPerTick);
        s.objects+=static_cast<double>(At<std::uint64_t>(system,0x438));
    }
    if(s.stage==kBase)return;
    if(s.awaiting && s.settled)++s.unchecked;   // the step before was not the frame's last: never drawn
    s.awaiting=false;
    const auto begin=Now();
    bool restarted=false;
    const auto moment=s.clock.Step(end,restarted);
    if(restarted)Main().Clear();                // a pause, a load: nothing is blended over it
    SetDelay(static_cast<std::int64_t>(s.clock.Period()+kMarginMs*ticksPerMs));
    Captured c;
    const bool ok=Capture(moment,c);
    const auto done=Now();
    if(!s.settled)return;
    s.restarts+=restarted;
    s.capture.Add(static_cast<double>(done-begin)*msPerTick);
    if(!ok){++s.failed;s.streak=0;return;}
    s.last=c;s.odd+=c.odd;s.cut+=c.cut;s.fresh+=c.fresh;
    s.readMs+=static_cast<double>(c.read-begin)*msPerTick;
    s.numberMs+=static_cast<double>(c.numbered-c.read)*msPerTick;
    s.copyMs+=static_cast<double>(c.copied-c.numbered)*msPerTick;
    s.awaiting=s.stage==kD1;
}

using StepEndFn=void(__fastcall*)(void*,void*);
void __fastcall StepEnd(void* system,void* step) {
    reinterpret_cast<StepEndFn>(image+kStepEnd)(system,step);
    if(!Cfg().snapshotProbe && sim.stage==kIdle)return;
    AfterStep(static_cast<const unsigned char*>(system),Now());
    sim.mark=Now();
}

void RecordBegins() noexcept { if(sim.stage==kD1 || sim.stage==kD2)BeginRecord(); }
void Recorded(void*,const int*,bool first) noexcept {
    auto& s=sim;
    if(!first || s.stage!=kD1 || !s.awaiting || !parked.load(std::memory_order_acquire))return;
    s.awaiting=false;
    Compared c;
    Compare(c);
    if(c.moved){++s.moved;return;}
    if(!c.ran){++s.unchecked;return;}
    ++s.checked;
    s.models+=c.models;s.bones+=c.bones;s.wrongBones+=c.wrong;s.missing+=c.missing;s.learnt+=c.learnt;s.extra+=c.extra;s.boarding+=c.boarding;
    if(c.wrong || c.missing){++s.wrongSteps;s.streak=0;}
    else if(++s.streak>s.bestStreak)s.bestStreak=s.streak;
}
void RecordEnds() noexcept { sim.mark=Now(); }
}  // namespace

bool InstallProbe() noexcept {
    if(!Cfg().snapshotProbe)return false;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    msPerTick=1000.0/static_cast<double>(f.QuadPart);ticksPerMs=1.0/msPerTick;
    if(!edf::Matches(image,kStepEndCall-8,kStepEndSig,sizeof kStepEndSig)) {
        Log("SNAPSHOT refused: the step's last call (0x%X) is not the stock code",kStepEndCall);return false;
    }
    if(!Listen(false)){Log("SNAPSHOT refused: the recording's loop is not the plugin's (BONES scene record)");return false;}
    if(!renderrecord::Install()){Log("SNAPSHOT refused: the render recording is not hooked");return false;}
    try { sim.step.ms.reserve(kMostSamples);sim.capture.ms.reserve(kMostSamples); }
    catch(const std::bad_alloc&) { return false; }
    sim.clock=StepClock(static_cast<double>(f.QuadPart)*100.0/5994.0);
    wakePicture=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    const HANDLE t=wakePicture ? CreateThread(nullptr,0,&PictureThread,nullptr,0,nullptr) : nullptr;
    if(!t){Log("SNAPSHOT refused: no picture thread");return false;}
    CloseHandle(t);
    bool changed=false;
    if(!edf::RedirectCall(image+kStepEndCall,image+kStepEnd,reinterpret_cast<void*>(&StepEnd),changed) || !changed) {
        Log("SNAPSHOT refused: the step's last call (0x%X) could not be redirected",kStepEndCall);return false;
    }
    renderrecord::Set(renderrecord::Slot::kSnapshot,&RecordBegins);
    renderrecord::SetProject(renderrecord::Slot::kSnapshot,&Recorded);
    renderrecord::SetAfter(renderrecord::Slot::kSnapshot,&RecordEnds);
    Log("SNAPSHOT measurement installed: SnapshotProbe=%d, %d s a stage after %d s, pool threads %d",Cfg().snapshotProbe,
        Cfg().snapshotProbeSeconds,Cfg().snapshotProbeDelay,workers::Threads());
    return true;
}

void ProbeSceneOver() noexcept {
    if(sim.stage==kIdle)return;
    Log("SNAPSHOT %s round %u broken off: the scene is over",kNames[sim.stage],sim.round);
    Enter(kIdle);
    sim.baseBefore=0;sim.d2Round=0;sim.missionMs=0;sim.lastStep=sim.mark=0;
}
void ResetProbe() noexcept {
    ProbeSceneOver();
    sim.missionMs=0;sim.lastStep=sim.mark=0;
}
}  // namespace crew::snapshot
