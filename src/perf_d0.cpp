// See perf_d0.h. Call sites: docs/re/frame-pacing-re.md, docs/re/effects-update-re.md; tests/perf_d0_native_audit.py
// proves them against the DLL.
#include "perf_d0.h"
#include "gpu_node_time.h"
#include "gpu_timeline.h"

#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <initializer_list>
#include <new>
#include <utility>

#include "config.h"
#include "edf/patch.h"
#include "edf_layout.h"
#include "layout.h"
#include "memory.h"
#include "perf_probe.h"
#include "plugin_log.h"
#include "thread_cpu.h"

namespace crew::perfd0 {
namespace {
using gputime::Phase;
using gputime::kPhases;

// The renderer, its immediate context, and its command ring's writing end.
constexpr unsigned kRenderer=0x2136FF0,kContextAt=0x88,kRingAt=0x28A8;
// The render thread.
constexpr unsigned kCommandReadCall=0x111B963,kCommandRead=0x51E90;
constexpr unsigned kPresentCommand=0x1118AF0,kFlushCommand=0x1118AC0;
constexpr unsigned kViewCommands[]={0x11B5A70,0x11B5B30};
constexpr unsigned kPostCommands[]={0x1126AE0,0x1126C40,0x11B5920,0x1126CE0,0x1125A20};
constexpr unsigned kCommanderSlot=0x1AE5290;
constexpr unsigned kSubmitCalls[]={0x11E255C,0x11E25F9,0x11E3A3F,0x11E4029,0x11E40BC},kSubmit=0x11E1630;
constexpr unsigned kBatchCalls[]={0x11E2572,0x11E260D,0x11E33BB,0x11E358E,0x11E3A55,0x11E403C,0x11E40D2},kBatch=0x11E1590;
constexpr unsigned kViewType=0xE4,kShadowView=2,kBatches=0xC0,kBatchCount=0xD0,kObjectBatch=0x18;
constexpr unsigned kFlushSlot=111;   // ID3D11DeviceContext::Flush
// The game thread.
constexpr unsigned kUpdateCall=0x705715,kUpdate=0x1198DA0;
constexpr unsigned kDrawCall=0x1198FA4,kDraw=0x11978D0;
constexpr unsigned kJobsCall=0x1197A0B,kJobs=0x1197090;
constexpr unsigned kFrontEndCall=0x1197A35,kScopeEnd=0x11AA880;
constexpr unsigned kResolveCall=0x11B6B1D,kResolve=0x12D6110;
constexpr unsigned kUiCall=0x7058B7,kUi=0x11977F0;
constexpr unsigned kPoseCall=0x6C06CB,kBounds=0x11005E0,kBoneCount=0x20;
constexpr unsigned kReserve=0x51D00;
constexpr unsigned char kReserveCode[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x8B,0x41,0x48,0x8B,0xFA};
constexpr double kWindowMs=2000.0;
constexpr ULONGLONG kWalkEveryMs=250;

std::atomic<bool> measuring{false};   // PerfGpuTime==1, taken once a frame by the game thread

std::int64_t Qpc() noexcept {LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart;}
double Ms(std::int64_t ticks) noexcept {
    static const double rate=[]() noexcept {LARGE_INTEGER f;QueryPerformanceFrequency(&f);return 1000.0/static_cast<double>(f.QuadPart);}();
    return static_cast<double>(ticks)*rate;
}
DWORD ThreadId() noexcept {return __readgsdword(0x48);}

struct Stat {double mean=0,median=0,p95=0;};
class Series {
public:
    void Add(double ms) noexcept {
        sum_+=ms;++n_;
        if(kept_<kMost)values_[kept_++]=static_cast<float>(ms);
    }
    Stat Take() noexcept {
        Stat s;
        if(n_) {
            s.mean=sum_/n_;
            const auto at=[this](unsigned i) noexcept {std::nth_element(values_,values_+i,values_+kept_);return static_cast<double>(values_[i]);};
            s.median=at(kept_/2);
            s.p95=at((std::min)(kept_-1,kept_*95/100));
        }
        sum_=0;n_=kept_=0;
        return s;
    }
private:
    static constexpr unsigned kMost=2048;   // 2 s at 1000 fps
    float values_[kMost]{};
    double sum_=0;
    unsigned n_=0,kept_=0;
};

// A line put together in pieces; what does not fit is cut (the log cuts at 1000 as well).
struct Line {
    char text[990]{};
    std::size_t used=0;
    template<class... A> void Add(const char* format,A... args) noexcept {
        const int n=_snprintf_s(text+used,sizeof(text)-used,_TRUNCATE,format,args...);
        used=n<0 ? sizeof(text)-1 : used+static_cast<std::size_t>(n);
    }
    void Add(const char* name,const Stat& s) noexcept {Add(" %s=%.2f/%.2f/%.2f",name,s.mean,s.median,s.p95);}
};

// ---------------------------------------------------------------- the render thread
using CommandFn=void*(__fastcall*)(void*,int);
using CommanderFn=void(__fastcall*)(unsigned char*,unsigned);
using SubmitFn=void*(__fastcall*)(void*,unsigned char*,std::uintptr_t);
using BatchFn=void*(__fastcall*)(unsigned char*,unsigned);
using FlushFn=void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
CommandFn nextCommand=nullptr;
CommanderFn nextCommander=nullptr;
SubmitFn nextSubmit[std::size(kSubmitCalls)]{};
BatchFn nextBatch[std::size(kBatchCalls)]{};
FlushFn nextFlush=nullptr;

struct Waits {
    unsigned n=0;
    std::int64_t wall=0;
    std::uint64_t tsc=0,cycles=0;
    // The part of the wall time the thread had no processor for.
    double WaitMs() const noexcept {
        return tsc ? Ms(wall)*(1.0-(std::min)(1.0,static_cast<double>(cycles)/static_cast<double>(tsc))) : 0.0;
    }
};
struct Timed {
    Waits& to;
    const std::int64_t wall=Qpc();
    const std::uint64_t tsc=__rdtsc(),cycles=threadcpu::Cycles();
    explicit Timed(Waits& w) noexcept : to(w) {}
    ~Timed() {++to.n;to.cycles+=threadcpu::Cycles()-cycles;to.tsc+=__rdtsc()-tsc;to.wall+=Qpc()-wall;}
};
struct ClassRow {const void* table=nullptr;Phase phase=Phase::mesh;};
struct Renderer {
    gputime::Timeline timeline;
    gputime::NodeTime nodeTime;
    gputime::NodeTime::Reading nodes;
    Series phases[kPhases],busy,span;
    double fineBusy=0,fineSpan=0,coarseBusy=0,coarseSpan=0;
    unsigned fine=0,coarse=0,over5=0,over6=0,commands=0,presents=0,flushHooks=0;
    void** flushTable=nullptr;
    bool flushCovered=false;
    std::uint64_t number=0;
    Waits drained,backlog,present;
    std::int64_t windowFrom=0;
    std::uint64_t windowTsc=0;
    ClassRow classes[256]{};
    unsigned known=0;
};
// Never freed: a static destructor would release D3D objects under the loader lock, after the game let the device go.
Renderer* renderer=nullptr;
DWORD renderThread=0;
bool frameOn=false,presentOut=false,shadowView=false,sceneCommand=false,viewSeen=false,uiPart=false;

ID3D11DeviceContext* Context() noexcept {return At<ID3D11DeviceContext*>(image+kRenderer,kContextAt);}
Phase Enter(Phase phase) noexcept {return renderer->timeline.Enter(phase);}
// gpu_mark.h's scopes: other threads' and a shadow view's draws stay what they are.
Phase Mark(Phase phase) noexcept {
    if(!frameOn || ThreadId()!=renderThread)return Phase::other;
    return Enter(phase);
}

// The decorated name of the class a vtable belongs to, or "".
const char* ClassName(const void* table) noexcept {
    if(!Readable(static_cast<const unsigned char*>(table)-8,8))return "";
    const auto* const locator=At<const unsigned char*>(static_cast<const unsigned char*>(table)-8,0);
    if(!Readable(locator,24) || At<std::uint32_t>(locator,0)!=1)return "";
    const auto* const base=locator-At<std::uint32_t>(locator,20);
    const auto* const type=base+At<std::uint32_t>(locator,12);
    return Readable(type+16,96) && std::memcmp(type+16,".?A",3)==0 ? reinterpret_cast<const char*>(type+16) : "";
}
Phase PhaseOf(const char* name) noexcept {
    const auto any=[name](std::initializer_list<const char*> parts) noexcept {
        for(const char* p:parts)if(std::strstr(name,p))return true;
        return false;
    };
    if(any({"AnimationModel"}))return Phase::animated;
    if(any({"Particle","Effect","efs","Efs","FullScreen_","LineStrip","LightRender","Bullet","Splash","Flash","Smoke","Debris"}))return Phase::effects;
    if(any({"MapRenderer","@map@","TreeRenderer","FieldRender","GroupRenderer","Voxel","voxel"}))return Phase::map;
    return Phase::mesh;
}
// The phase of a draw by the object's class; the decal and translucent passes (4, 2, 5) are effects whatever draws in them.
Phase DrawPhase(const void* object,unsigned pass) noexcept {
    if(pass==2 || pass==4 || pass==5)return Phase::effects;
    const void* const table=At<const void*>(object,0);
    const auto from=static_cast<unsigned>((reinterpret_cast<std::uintptr_t>(table)>>3)*2654435761u>>8);
    for(unsigned i=0;i<std::size(renderer->classes);++i) {
        ClassRow& row=renderer->classes[(from+i)%std::size(renderer->classes)];
        if(row.table==table)return row.phase;
        if(row.table)continue;
        if(renderer->known>=std::size(renderer->classes)*3/4)break;
        const char* const name=ClassName(table);
        row={table,PhaseOf(name)};
        ++renderer->known;
        Log("PERF GPU CLASS %s %.90s table=%llX pass=%u",gputime::kPhaseNames[static_cast<unsigned>(row.phase)],name[0] ? name : "?",
            static_cast<unsigned long long>(static_cast<const unsigned char*>(table)-image),pass);
        return row.phase;
    }
    return Phase::mesh;
}

template<unsigned I> void* __fastcall SubmitHook(void* system,unsigned char* object,std::uintptr_t pass) noexcept {
    // One with a batch is only listed here; its batch draws it.
    if(frameOn && !shadowView && !At<void*>(object,kObjectBatch))Enter(DrawPhase(object,static_cast<unsigned>(pass)));
    return nextSubmit[I](system,object,pass);
}
template<unsigned I> void* __fastcall BatchHook(unsigned char* commander,unsigned pass) noexcept {
    if(!frameOn || shadowView)return nextBatch[I](commander,pass);
    if(At<std::uint64_t>(commander,kBatchCount))Enter(DrawPhase(*At<void**>(commander,kBatches),pass));
    void* const back=nextBatch[I](commander,pass);
    Enter(sceneCommand ? Phase::light : Phase::other);
    return back;
}
void __fastcall CommanderHook(unsigned char* commander,unsigned command) noexcept {
    if(!frameOn)return nextCommander(commander,command);
    shadowView=At<unsigned>(commander,kViewType)==kShadowView;
    sceneCommand=!shadowView && command==1;
    Enter(shadowView ? Phase::shadow : sceneCommand ? Phase::light : Phase::other);
    nextCommander(commander,command);
    shadowView=sceneCommand=false;
    Enter(Phase::other);
}
void STDMETHODCALLTYPE FlushHook(ID3D11DeviceContext* context) noexcept {
    if(!frameOn || ThreadId()!=renderThread || context!=renderer->timeline.Context())return nextFlush(context);
    // Through with all that was submitted before: this submission keeps the GPU waiting, the thread waits for nobody but
    // the driver. Else the GPU is behind, and a wait in here is most likely for it.
    Waits& waits=renderer->timeline.Drained() ? renderer->drained : renderer->backlog;
    renderer->timeline.BeforeFlush();
    {
        const Timed timed(waits);
        nextFlush(context);
    }
    renderer->timeline.AfterFlush();
}
// Looked at each frame: a new context may have another table. In a table hooked before, only the function found there then
// is hooked again; any other one in the slot may be somebody's hook on top of this one, and going on top of it in turn
// would be a circle.
void HookFlush(ID3D11DeviceContext* context) noexcept {
    void** const table=*reinterpret_cast<void***>(context);
    void** const slot=table+kFlushSlot;
    if(*slot==reinterpret_cast<void*>(&FlushHook))return;
    const FlushFn before=nextFlush;
    if(table==renderer->flushTable && *slot!=reinterpret_cast<void*>(before)) {
        if(!renderer->flushCovered)Log("PERF GPU flush: another hook is over ours");
        renderer->flushCovered=true;
        return;
    }
    if(renderer->flushHooks>=8)return;
    ++renderer->flushHooks;
    renderer->flushTable=table;
    const bool ok=edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&FlushHook),reinterpret_cast<void**>(&nextFlush));
    if(!ok)nextFlush=before;
    Log("HOOK perf gpu flush=%d",ok);
}

void ReportGpu(double windowMs) noexcept {
    Renderer& r=*renderer;
    const auto c=r.timeline.Take();
    const std::uint64_t tsc=__rdtsc();
    const double tscMs=windowMs>0 ? static_cast<double>(tsc-r.windowTsc)/windowMs : 0.0;
    const unsigned frames=r.fine+r.coarse;
    if(frames) {
        Line line;
        line.Add("PERF GPU frames=%u fps=%.1f mean/median/p95 ms:",frames,r.presents*1000.0/windowMs);
        line.Add("busy",r.busy.Take());
        line.Add("span",r.span.Take());
        line.Add(" over5=%.0f%% over6.25=%.0f%% |",100.0*r.over5/frames,100.0*r.over6/frames);
        for(unsigned i=0;i<kPhases;++i)line.Add(gputime::kPhaseNames[i],r.phases[i].Take());
        Log("%s",line.text);
    }
    Line line;
    line.Add("PERF GPU CHECK");
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if(auto* const context=r.timeline.Context())context->GetDevice(&device);
    const auto now=r.nodeTime.Read(device.Get());
    if(now.ok && r.nodes.ok && r.presents) {
        const auto each=[&](unsigned i) noexcept {
            return now.running[i]>r.nodes.running[i] ? static_cast<double>(now.running[i]-r.nodes.running[i])/10000.0/r.presents : 0.0;};
        double all=0;
        for(unsigned i=0;i<now.nodes;++i)all+=each(i);
        line.Add(" process=%.2f",all);
        for(unsigned i=0;i<now.nodes;++i)if(each(i)>=0.01)line.Add(" engine%u=%.2f",i,each(i));
        line.Add(" MHz=%u/%u",now.mhz,now.maxMhz);
    }else line.Add(" process=? (ok=%d)",now.ok);
    r.nodes=now;
    const double per=r.presents ? 1.0/r.presents : 0.0;
    line.Add(" | flush/frame drained n=%.1f ms=%.3f wait=%.3f backlog n=%.1f ms=%.3f wait=%.3f present ms=%.3f wait=%.3f",
             r.drained.n*per,Ms(r.drained.wall)*per,r.drained.WaitMs()*per,r.backlog.n*per,Ms(r.backlog.wall)*per,
             r.backlog.WaitMs()*per,Ms(r.present.wall)*per,r.present.WaitMs()*per);
    line.Add(" | cost cpu=%.3f ms/frame stamps=%.0f commands=%.0f",tscMs>0 ? static_cast<double>(c.cycles)/tscMs*per : 0.0,
             static_cast<double>(c.stamps)*per,r.commands*per);
    if(r.fine && r.coarse)
        line.Add(" gpu busy=%+.3f span=%+.3f (fine %u - coarse %u)",r.fineBusy/r.fine-r.coarseBusy/r.coarse,
                 r.fineSpan/r.fine-r.coarseSpan/r.coarse,r.fine,r.coarse);
    line.Add(" | skipped=%u disjoint=%u backwards=%u truncated=%u rebuilds=%u failures=%u created=%u notReady=%u",c.skipped,c.disjoint,
             c.backwards,c.truncated,c.rebuilds,c.failures,c.created,c.notReady);
    Log("%s",line.text);
    r.fineBusy=r.fineSpan=r.coarseBusy=r.coarseSpan=0;
    r.fine=r.coarse=r.over5=r.over6=r.commands=r.presents=0;
    r.drained=r.backlog=r.present={};
    r.windowTsc=tsc;
}

void Read() noexcept {
    Renderer& r=*renderer;
    gputime::Frame frames[gputime::Timeline::kSlots];
    const unsigned n=r.timeline.Collect(frames,gputime::Timeline::kSlots);
    for(unsigned i=0;i<n;++i) {
        const auto& f=frames[i];
        if(f.truncated)continue;
        const double busy=f.Busy();
        r.busy.Add(busy);r.span.Add(f.whole);
        r.over5+=busy>5.0;r.over6+=busy>6.25;
        if(f.coarse) {++r.coarse;r.coarseBusy+=busy;r.coarseSpan+=f.whole;continue;}
        ++r.fine;r.fineBusy+=busy;r.fineSpan+=f.whole;
        for(unsigned p=0;p<kPhases;++p)r.phases[p].Add(f.ms[p]);
    }
}

// Between two frames: the Present command has returned, the next command is about to run.
void Turn() noexcept {
    Renderer& r=*renderer;
    const std::int64_t now=Qpc();
    if(frameOn) {
        ++r.presents;
        r.timeline.End();
        Read();
    }
    frameOn=shadowView=sceneCommand=viewSeen=uiPart=false;
    if(!measuring.load(std::memory_order_relaxed)) {
        if(r.windowFrom) {r.timeline.Release();r.nodes={};r.windowFrom=0;Log("PERF GPU idle");}
        return;
    }
    auto* const context=Context();
    if(!context)return;
    HookFlush(context);
    if(!r.windowFrom) {
        r.timeline.Take();
        r.windowFrom=now;r.windowTsc=__rdtsc();
        r.fine=r.coarse=r.presents=0;
    }else if(const double ms=Ms(now-r.windowFrom);ms>=kWindowMs) {
        ReportGpu(ms);
        r.windowFrom=now;
    }
    // Frames without the phases' stamps, one in four, tell what those cost.
    r.timeline.Begin(context,++r.number%4==0);
    frameOn=true;   // with no slot free the frame is counted, not timed
}

struct PresentClock {std::int64_t wall=0;std::uint64_t tsc=0,cycles=0;} presentFrom;
void Command(std::uintptr_t rva) noexcept {
    renderThread=ThreadId();
    if(presentOut) {
        presentOut=false;
        if(frameOn) {
            Waits& w=renderer->present;
            ++w.n;w.cycles+=threadcpu::Cycles()-presentFrom.cycles;w.tsc+=__rdtsc()-presentFrom.tsc;w.wall+=Qpc()-presentFrom.wall;
        }
        Turn();
    }
    if(rva==kPresentCommand) {
        presentOut=true;
        if(frameOn) {
            Enter(Phase::present);
            presentFrom={Qpc(),__rdtsc(),threadcpu::Cycles()};
        }
        return;
    }
    if(!frameOn)return;
    ++renderer->commands;
    if(std::find(std::begin(kViewCommands),std::end(kViewCommands),rva)!=std::end(kViewCommands)) {
        viewSeen=true;uiPart=false;
        Enter(Phase::other);
    }else if(std::find(std::begin(kPostCommands),std::end(kPostCommands),rva)!=std::end(kPostCommands)) {
        Enter(Phase::post);
    }else if(rva==kFlushCommand) {
        // The view's last command. What it flushes is still the view's.
        if(viewSeen)uiPart=true;
    }else Enter(uiPart ? Phase::ui : Phase::other);
}
void* __fastcall CommandHook(void* reader,int count) noexcept {
    void* const slot=nextCommand(reader,count);
    const auto fn=At<std::uintptr_t>(slot,0);
    if(fn)Command(fn-reinterpret_cast<std::uintptr_t>(image));
    return slot;
}

// ---------------------------------------------------------------- the game thread
enum Part : unsigned {kOutside,kLead,kFront,kBack,kSteps,kAfter,kParts};
constexpr const char* kPartNames[kParts]={"outside","lead","front","back","step","ui"};
std::atomic<unsigned> part{kOutside};
DWORD gameThread=0;

using UpdateFn=void(__fastcall*)(void*,float,std::uint32_t);
using DrawFn=std::uintptr_t(__fastcall*)(void*,std::uint8_t,std::uint8_t);
using PassFn=void*(__fastcall*)(void*,void*,void*,void*);
using ReserveFn=void*(__fastcall*)(const unsigned char*,int);
UpdateFn nextUpdate=nullptr;
DrawFn nextDraw=nullptr;
PassFn nextJobs=nullptr,nextFrontEnd=nullptr,nextResolve=nullptr,nextUi=nullptr,nextPose=nullptr;
ReserveFn nextReserve=nullptr;

struct Particles {std::uint64_t standard=0,line=0,efs=0,strip=0,weather=0,leaves=0,objects=0;bool ok=false;};
struct Game {
    Series front,jobs,back,resolve;
    unsigned frames=0,steps=0,stepFrames=0;
    std::int64_t windowFrom=0,backFrom=0,jobTicks=0,resolveTicks=0;
    std::uint64_t windowTsc=0,cost=0,walkCost=0;   // time stamp counter ticks
    std::uint64_t writes[kParts]{},slots[kParts]{};
    Particles last,peak;
    ULONGLONG walkedAt=0;
    unsigned walks=0;
} game;
std::atomic<unsigned> bones{0},skeletons{0},workerWrites[kParts]{};

// A writer of the ring: up to four return addresses, the nearest first. One in a module of our own is its offset there
// with kOurs, one anywhere else kElsewhere.
constexpr unsigned kDepth=4,kOurs=0x80000000u,kElsewhere=0xFFFFFFFFu;
struct Chain {unsigned at[kDepth]{};unsigned part=0;bool worker=false,told=false;std::uint64_t n=0,total=0;};
struct Chains {
    SRWLOCK lock=SRWLOCK_INIT;
    Chain rows[512]{};
    unsigned used=0,lost=0;
    std::uint64_t cycles=0;
} chains;
std::uintptr_t ownBegin=0,ownEnd=0,gameEnd=0;
std::uintptr_t SizeOf(const unsigned char* module) noexcept {
    const auto* const dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    return reinterpret_cast<const IMAGE_NT_HEADERS*>(module+dos->e_lfanew)->OptionalHeader.SizeOfImage;
}
unsigned Place(const void* at) noexcept {
    const auto p=reinterpret_cast<std::uintptr_t>(at),base=reinterpret_cast<std::uintptr_t>(image);
    if(p>=base && p<gameEnd)return static_cast<unsigned>(p-base);
    if(p>=ownBegin && p<ownEnd)return static_cast<unsigned>(p-ownBegin)|kOurs;
    return kElsewhere;
}
__declspec(noinline) void NoteChain(unsigned where,bool worker) noexcept {
    const std::uint64_t from=__rdtsc();
    void* frames[kDepth]{};
    Chain chain;
    // Past this function and the hook.
    const unsigned n=RtlCaptureStackBackTrace(2,kDepth,frames,nullptr);
    for(unsigned i=0;i<n;++i)chain.at[i]=Place(frames[i]);
    chain.part=where;chain.worker=worker;
    unsigned key=where*2+worker;
    for(unsigned at:chain.at)key=(key^at)*16777619u;
    AcquireSRWLockExclusive(&chains.lock);
    unsigned i=0;
    for(;i<std::size(chains.rows);++i) {
        Chain& row=chains.rows[(key+i)%std::size(chains.rows)];
        if(!row.total) {
            if(chains.used>=std::size(chains.rows)*7/8) {++chains.lost;break;}
            row=chain;++chains.used;
        }else if(std::memcmp(row.at,chain.at,sizeof(row.at)) || row.part!=where || row.worker!=worker)continue;
        ++row.n;++row.total;
        break;
    }
    chains.cycles+=__rdtsc()-from;
    ReleaseSRWLockExclusive(&chains.lock);
}
// Hundreds of thousands of calls a second while recording: that part only counts, on the game thread without a lock.
void* __fastcall ReserveHook(const unsigned char* ring,int count) noexcept {
    if(measuring.load(std::memory_order_relaxed) && ring==image+kRenderer+kRingAt) {
        const unsigned where=part.load(std::memory_order_relaxed);
        if(ThreadId()==gameThread) {
            ++game.writes[where];game.slots[where]+=static_cast<unsigned>(count);
            if(where==kSteps || where==kAfter)NoteChain(where,false);
        }else{
            // Jobs of the recording may write as often as the game thread does there: one in 64 is told by name.
            const unsigned n=workerWrites[where].fetch_add(1,std::memory_order_relaxed);
            if((where!=kFront && where!=kBack) || n%64==0)NoteChain(where,true);
        }
    }
    return nextReserve(ring,count);
}

void* __fastcall PoseHook(void* skeleton,void* b,void* c,void* d) noexcept {
    if(measuring.load(std::memory_order_relaxed)) {
        bones.fetch_add(At<unsigned>(skeleton,kBoneCount),std::memory_order_relaxed);
        skeletons.fetch_add(1,std::memory_order_relaxed);
    }
    return nextPose(skeleton,b,c,d);
}
void* __fastcall JobsHook(void* a,void* b,void* c,void* d) noexcept {
    const std::int64_t from=Qpc();
    void* const back=nextJobs(a,b,c,d);
    game.jobTicks=Qpc()-from;
    return back;
}
void* __fastcall FrontEndHook(void* a,void* b,void* c,void* d) noexcept {
    void* const back=nextFrontEnd(a,b,c,d);
    game.backFrom=Qpc();
    part.store(kBack,std::memory_order_relaxed);
    return back;
}
void* __fastcall ResolveHook(void* a,void* b,void* c,void* d) noexcept {
    const std::int64_t from=Qpc();
    void* const back=nextResolve(a,b,c,d);
    game.resolveTicks+=Qpc()-from;
    return back;
}
std::uintptr_t __fastcall DrawHook(void* system,std::uint8_t a,std::uint8_t b) noexcept {
    if(!measuring.load(std::memory_order_relaxed))return nextDraw(system,a,b);
    game.jobTicks=game.resolveTicks=game.backFrom=0;
    part.store(kFront,std::memory_order_relaxed);
    const std::int64_t from=Qpc();
    const auto back=nextDraw(system,a,b);
    const std::int64_t to=Qpc();
    part.store(kSteps,std::memory_order_relaxed);
    if(game.backFrom) {
        game.front.Add(Ms(game.backFrom-from));game.back.Add(Ms(to-game.backFrom));
        game.jobs.Add(Ms(game.jobTicks));game.resolve.Add(Ms(game.resolveTicks));
    }
    return back;
}
void* __fastcall UiHook(void* a,void* b,void* c,void* d) noexcept {
    part.store(kAfter,std::memory_order_relaxed);
    void* const back=nextUi(a,b,c,d);
    part.store(kOutside,std::memory_order_relaxed);
    return back;
}

// The live particles of the objects that own them (docs/re/effects-update-re.md section 8, which also lists what is not in
// here). After the steps: the update jobs are in, the lists stand until the next Update.
constexpr unsigned kSystem=0x20B2958,kObjects=0x3D0,kObjectCount=0x3D8,kFlags=0x18,kDeleted=4;
const void* seenEmitters[4096];
bool FirstTime(const void* emitter) noexcept {
    auto at=(reinterpret_cast<std::uintptr_t>(emitter)>>4)*2654435761u>>8;
    for(unsigned i=0;i<64;++i,++at) {
        const void*& row=seenEmitters[at%std::size(seenEmitters)];
        if(row==emitter)return false;
        if(!row) {row=emitter;return true;}
    }
    return true;
}
std::uint64_t EfsParticles(const unsigned char* instance) noexcept {
    if(!instance)return 0;
    const auto* const head=At<const unsigned char*>(instance,0x30);
    if(!head)return 0;
    std::uint64_t n=0,left=At<std::uint64_t>(instance,0x38);
    for(auto* node=At<const unsigned char*>(head,0);node && node!=head && left;node=At<const unsigned char*>(node,0),--left) {
        const auto* const group=At<const unsigned char*>(node,0x10);
        const auto* const parts=group ? At<const unsigned char*>(group,0x70) : nullptr;
        if(!parts)continue;
        const auto* const end=At<const unsigned char*>(parts,0x50);
        for(auto* set=At<const unsigned char*>(parts,0x48);set && set<end;set+=0xB8) {
            const auto* const last=At<const unsigned char*>(set,0x50);
            for(auto* p=At<const unsigned char*>(set,0x48);p && p<last;p+=0x10)
                if(const auto* const emitter=At<const unsigned char*>(p,0);emitter && FirstTime(emitter))n+=At<std::uint64_t>(emitter,0x90);
        }
    }
    return n;
}
Particles WalkParticles() noexcept {
    Particles out;
    std::memset(seenEmitters,0,sizeof(seenEmitters));
    __try {
        const auto* const system=At<const unsigned char*>(image,kSystem);
        const auto* const head=system ? At<const unsigned char*>(system,kObjects) : nullptr;
        if(!head)return out;
        std::uint64_t left=At<std::uint64_t>(system,kObjectCount);
        for(auto* node=At<const unsigned char*>(head,0);node!=head && left;node=At<const unsigned char*>(node,0),--left) {
            const auto* const object=At<const unsigned char*>(node,0x10);
            if(!object || (object[kFlags]&kDeleted))continue;
            ++out.objects;
            switch(At<std::uintptr_t>(object,0)-reinterpret_cast<std::uintptr_t>(image)) {
            case 0x17A8F88: out.standard+=At<std::uint64_t>(object,0x330);break;
            case 0x17A8840: out.line+=At<std::uint64_t>(object,0x2E0);break;
            case 0x17A8930: out.strip+=At<std::uint64_t>(object,0x2D0);break;
            case 0x17A8478: case 0x17F1D10: out.efs+=EfsParticles(At<const unsigned char*>(object,0x1B0));break;
            case 0x176B0A8: out.efs+=EfsParticles(At<const unsigned char*>(object,0x270));break;
            case 0x17A7B10: case 0x17A7C10: out.weather+=At<std::uint64_t>(object,0x470);break;
            case 0x17A7D78: case 0x17A8048: out.weather+=At<std::uint64_t>(object,0x480);break;
            case 0x17A8788: out.leaves+=At<std::uint32_t>(object,0x2A0);break;
            default: break;
            }
        }
        out.ok=true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {out.ok=false;}
    return out;
}

void ChainText(const Chain& chain,char* out,std::size_t size) noexcept {
    std::size_t used=0;
    out[0]=0;
    for(unsigned at:chain.at) {
        if(!at)break;
        const char* const gap=used ? "<" : "";
        const int n=at==kElsewhere ? _snprintf_s(out+used,size-used,_TRUNCATE,"%s?",gap) :
                    _snprintf_s(out+used,size-used,_TRUNCATE,"%s%s%X",gap,at&kOurs ? "plugin+" : "",at&~kOurs);
        if(n<0)break;
        used+=static_cast<std::size_t>(n);
    }
}
void ReportChains(unsigned steps) noexcept {
    static Chain fresh[64],top[10];
    unsigned news=0,tops=0,used=0,lost=0;
    AcquireSRWLockExclusive(&chains.lock);
    for(auto& row:chains.rows) {
        if(!row.total)continue;
        if(!row.told && news<std::size(fresh)) {row.told=true;fresh[news++]=row;}
        if(row.n) {
            unsigned at=tops<std::size(top) ? tops++ : static_cast<unsigned>(std::size(top));
            for(;at>0 && top[at-1].n<row.n;--at)if(at<std::size(top))top[at]=top[at-1];
            if(at<std::size(top))top[at]=row;
        }
        row.n=0;
    }
    used=chains.used;lost=chains.lost;
    game.cost+=chains.cycles;chains.cycles=0;
    ReleaseSRWLockExclusive(&chains.lock);
    char text[96];
    for(unsigned i=0;i<news;++i) {
        ChainText(fresh[i],text,sizeof(text));
        Log("PERF RING NEW part=%s thread=%s from=%s",kPartNames[fresh[i].part],fresh[i].worker ? "worker" : "game",text);
    }
    if(!tops)return;
    Line line;
    line.Add("PERF RING writers=%u lost=%u steps=%u top:",used,lost,steps);
    for(unsigned i=0;i<tops;++i) {
        ChainText(top[i],text,sizeof(text));
        line.Add(" %s%s %s x%llu",kPartNames[top[i].part],top[i].worker ? "(worker)" : "",text,static_cast<unsigned long long>(top[i].n));
    }
    Log("%s",line.text);
}
void ReportGame(double windowMs) noexcept {
    ReportChains(game.steps);
    const std::uint64_t tsc=__rdtsc();
    const double tscMs=static_cast<double>(tsc-game.windowTsc)/windowMs,per=1.0/(std::max)(1u,game.frames);
    Line line;
    line.Add("PERF D0 frames=%u steps=%u stepFrames=%u record mean/median/p95 ms:",game.frames,game.steps,game.stepFrames);
    line.Add("front",game.front.Take());
    line.Add("frontJobs",game.jobs.Take());
    line.Add("back",game.back.Take());
    line.Add("backCull",game.resolve.Take());
    line.Add(" | ring writes/slots");
    for(unsigned i=0;i<kParts;++i) {
        const double by=i==kSteps ? 1.0/(std::max)(1u,game.steps) : per;
        line.Add(" %s=%.1f/%.1f",kPartNames[i],static_cast<double>(game.writes[i])*by,static_cast<double>(game.slots[i])*by);
        if(const unsigned n=workerWrites[i].exchange(0,std::memory_order_relaxed))line.Add("+worker%.1f",n*by);
        game.writes[i]=game.slots[i]=0;
    }
    const auto& p=game.last;
    line.Add(" (step: a step, the others a frame) | bones=%.0f skeletons=%.0f a frame",bones.exchange(0,std::memory_order_relaxed)*per,
             skeletons.exchange(0,std::memory_order_relaxed)*per);
    line.Add(" | particles now=%llu peak=%llu std=%llu line=%llu efs=%llu; strip=%llu weather=%llu leaves=%llu objects=%llu ok=%d",
             p.standard+p.line+p.efs,game.peak.standard,p.standard,p.line,p.efs,p.strip,p.weather,p.leaves,p.objects,p.ok);
    line.Add(" | cost ring=%.3f walk=%.3f ms/frame",static_cast<double>(game.cost)/tscMs*per,static_cast<double>(game.walkCost)/tscMs*per);
    Log("%s",line.text);
    game.frames=game.steps=game.stepFrames=game.walks=0;
    game.cost=game.walkCost=0;game.peak={};
    game.windowTsc=tsc;
}
// The counter's own price in the recording, where it is too short to be timed call by call: the same work, many times.
double CountCost() noexcept {
    static volatile std::uint64_t a,b;
    const std::uint64_t from=__rdtsc();
    for(unsigned i=0;i<4096;++i)
        if(measuring.load(std::memory_order_relaxed) && ThreadId()==gameThread) {a=a+1;b=b+part.load(std::memory_order_relaxed);}
    return static_cast<double>(__rdtsc()-from)/4096.0;
}
void __fastcall UpdateHook(void* system,float dt,std::uint32_t steps) noexcept {
    const bool on=Cfg().perfGpuTime==1;
    if(on!=measuring.load(std::memory_order_relaxed)) {
        gameThread=ThreadId();
        measuring.store(on,std::memory_order_relaxed);
        game.windowFrom=0;
        Log("PERF D0 %s",on ? "measures" : "idle");
    }
    if(!on)return nextUpdate(system,dt,steps);
    const std::int64_t now=Qpc();
    if(!game.windowFrom) {game.windowFrom=now;game.windowTsc=__rdtsc();}
    else if(const double ms=Ms(now-game.windowFrom);ms>=kWindowMs) {
        game.cost+=static_cast<std::uint64_t>(CountCost()*static_cast<double>(game.writes[kFront]+game.writes[kBack]+game.writes[kLead]+game.writes[kOutside]));
        ReportGame(ms);
        game.windowFrom=now;
    }
    part.store(kLead,std::memory_order_relaxed);
    nextUpdate(system,dt,steps);
    part.store(kOutside,std::memory_order_relaxed);
    ++game.frames;game.steps+=steps;game.stepFrames+=steps!=0;
    if(const ULONGLONG tick=GetTickCount64();tick-game.walkedAt>=kWalkEveryMs) {
        game.walkedAt=tick;
        const std::uint64_t from=__rdtsc();
        game.last=WalkParticles();
        game.walkCost+=__rdtsc()-from;++game.walks;
        game.peak.standard=(std::max)(game.peak.standard,game.last.standard+game.last.line+game.last.efs);
    }
}

template<class Hook,class Fn> bool ChainTo(unsigned site,unsigned stock,Hook hook,Fn* next) noexcept {
    return perfprobe::ChainCall(site,stock,reinterpret_cast<void*>(hook),reinterpret_cast<void**>(next));
}
template<unsigned... I> unsigned ChainSubmits(std::integer_sequence<unsigned,I...>) noexcept {
    return (0u+...+(ChainTo(kSubmitCalls[I],kSubmit,static_cast<SubmitFn>(&SubmitHook<I>),&nextSubmit[I]) ? 1u : 0u));
}
template<unsigned... I> unsigned ChainBatches(std::integer_sequence<unsigned,I...>) noexcept {
    return (0u+...+(ChainTo(kBatchCalls[I],kBatch,static_cast<BatchFn>(&BatchHook<I>),&nextBatch[I]) ? 1u : 0u));
}
}  // namespace

void Install() noexcept {
    if(!Cfg().perfGpuTime)return;
    if(!Cfg().debug) {Log("HOOK perf d0: PerfGpuTime needs Debug=1");return;}
    renderer=new(std::nothrow) Renderer;
    if(!renderer)return;
    HMODULE own=nullptr;
    if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<const wchar_t*>(&Install),&own)) {
        ownBegin=reinterpret_cast<std::uintptr_t>(own);
        ownEnd=ownBegin+SizeOf(reinterpret_cast<const unsigned char*>(own));
    }
    gameEnd=reinterpret_cast<std::uintptr_t>(image)+SizeOf(image);
    // Each only calls through until the game thread's first Update sets `measuring`; one missing leaves its own figure out.
    const bool draw=ChainTo(kDrawCall,kDraw,&DrawHook,&nextDraw);
    const bool jobs=ChainTo(kJobsCall,kJobs,&JobsHook,&nextJobs);
    const bool front=ChainTo(kFrontEndCall,kScopeEnd,&FrontEndHook,&nextFrontEnd);
    const bool resolve=ChainTo(kResolveCall,kResolve,&ResolveHook,&nextResolve);
    const bool ui=ChainTo(kUiCall,kUi,&UiHook,&nextUi);
    const bool pose=ChainTo(kPoseCall,kBounds,&PoseHook,&nextPose);
    const bool ring=edf::DetourEntry(image+kReserve,kReserveCode,sizeof(kReserveCode),reinterpret_cast<void*>(&ReserveHook),
                                     reinterpret_cast<void**>(&nextReserve));
    const bool commander=edf::ChainVtableSlot(reinterpret_cast<void**>(image+kCommanderSlot),reinterpret_cast<void*>(&CommanderHook),
                                              reinterpret_cast<void**>(&nextCommander));
    const unsigned submits=ChainSubmits(std::make_integer_sequence<unsigned,static_cast<unsigned>(std::size(kSubmitCalls))>{});
    const unsigned batches=ChainBatches(std::make_integer_sequence<unsigned,static_cast<unsigned>(std::size(kBatchCalls))>{});
    const bool command=ChainTo(kCommandReadCall,kCommandRead,&CommandHook,&nextCommand);
    const bool update=ChainTo(kUpdateCall,kUpdate,&UpdateHook,&nextUpdate);
    gputime::markFn.store(&Mark,std::memory_order_release);
    Log("HOOK perf d0 update=%d draw=%d jobs=%d front=%d resolve=%d ui=%d pose=%d ring=%d commander=%d submits=%u/%zu batches=%u/%zu command=%d "
        "mode=%d",update,draw,jobs,front,resolve,ui,pose,ring,commander,submits,std::size(kSubmitCalls),batches,std::size(kBatchCalls),command,
        Cfg().perfGpuTime);
}
}  // namespace crew::perfd0
