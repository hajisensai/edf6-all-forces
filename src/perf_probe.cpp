// The measurement probes (perf_probe.h; docs/plans/plan-2026-11-24-optimization.md section 3 A).
#include "perf_probe.h"
#include "perf_bodies.h"
#include "perf_wake.h"
#include "present_timing.h"
#include "plugin_work_probe.h"
#include "thread_cpu.h"
#include "havok_primer_history.h"
#include "havok_post_sample.h"
#include "streamworld_shift_logic.h"

#include <dxgi1_4.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>

#include "edf_layout.h"
#include "layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "ground_navigation.h"
#include "memory.h"
#include "edf/patch.h"
#include "edf/step_prefetch.h"
#include "net_counters.h"
#include "object_update_mt.h"
#include "sim_lod.h"
#include "scene_pool.h"
#include "havok_mt.h"
#include "team_wake.h"
#include "bullet_blocks.h"
#include "bullet_expand_cull.h"
#include "bullet_step.h"
#include "particle_throttle.h"
#include "perf_hud.h"
#include "perf_standard.h"
#include "step_ab.h"
#include "frame_pacing.h"
#include "frame_pacing_logic.h"

namespace crew::perfprobe {
namespace {
// The call sites (E8 rel32) and the stock function each calls (EDF.dll, checked by disassembly 2026-11-24).
// The main loop 0x11A2E90 (its frame loop 0x11A2ECA..0x11A3116): tick wait (0x11A2F43..0x11A2F74), the frame's input sample, Application::Update (vtable +8 at
// 0x11A3006), the render fence wait, the Present command.
constexpr unsigned kInputCall=0x11A2FF3,kInput=0x1182A10;
constexpr unsigned kFenceCall=0x11A305A,kFence=0x111CC20;
constexpr unsigned kPresentCall=0x11A309B,kPresentCmd=0x111D890;
// Application::Update 0x705530 -> System::update (rcx system, xmm1 dt, r8d steps); in it the frame's render recording
// (before the steps), and in that Umbra's resolveVisibility (an import jump, 0x11B6B1D).
constexpr unsigned kUpdateCall=0x705715,kUpdate=0x1198DA0;
constexpr unsigned kDrawCall=0x1198FA4,kDraw=0x11978D0;
constexpr unsigned kResolveCall=0x11B6B1D,kResolve=0x12D6110;
// System::update steps Havok before and after object updates. Each native step runs two graphs.
constexpr unsigned kHavokBeforeCall=0x1199359,kHavokAfterCall=0x1199479,kHavokStep=0x11AD780;
constexpr unsigned kHavokBuildCall=0x11AD814,kHavokBuild=0xDAF820;
constexpr unsigned kHavokFinishCall=0x11AD827,kHavokFinish=0xDAFA30;
constexpr unsigned kCollideConstructCall=0xDAF931,kCollideConstruct=0xDAAD40;
constexpr unsigned kCollideDispatchCalls[]={0xDAF9BB,0xDAF9E0};
constexpr unsigned kSolveDispatchCalls[]={0xDAFBF4,0xDAFC19};
constexpr unsigned kCollideSleepCall=0xA0FC48,kCollideSleep=0x9EAE60;
constexpr unsigned kDefaultQueueInterface=0x182EC80,kDefaultQueueMode=0x36C;
constexpr unsigned kModeZeroExecute=0xA0FE74;
constexpr unsigned kTreeBuildTable=0x1C12DB8,kTreeBuildProcess=0x14A37B0;
constexpr unsigned kFullCastTable=0x18C20D8,kFullCastProcess=0xE81D40;
constexpr unsigned kMotionCall=0xE81F2D,kMotionProcess=0xEC1480;
constexpr unsigned kMotionExitCall=0xEC526A,kMotionExit=0xE51ED0;
constexpr unsigned kPostCollideVtable=0x18C1D28;
constexpr unsigned kContactDispatchCall=0xDAC932,kContactDispatch=0xE781D0;
constexpr unsigned kPostCollideSignalCall=0xDACA04,kPostCollideSignal=0xDA9F60;
constexpr unsigned kEventCommandCall=0xE77770,kEventCommand=0x12FE960;
constexpr unsigned kEventListenerCall=0xE75FBB;
constexpr unsigned char kEventListenerSig[]={0x4C,0x8B,0xC5,0x49,0x8B,0xD7,0x41,0xFF,0x51,0x18};
constexpr unsigned kGraphNodes=0x18,kGraphNodeCount=0x20,kGraphEdges=0x328,kGraphEdgeCount=0x330;
constexpr unsigned kGraphNodeStride=0x18,kGraphNodeJob=0x10;
constexpr unsigned char kTaskExecuteSig[]={0x48,0x8D,0x43,0x10,0x48,0x89,0x45,0x88,0x48,0x8D,0x55,
                                            0xA0,0x48,0x8B,0x4B,0x58,0x48,0x8B,0x01,0xFF,0x50,0x10};
// mov rax,[rsi]; lea rdx,[rsp+0x20]; xor r8d,r8d; mov rcx,rsi; call [rax+0xA8]
constexpr unsigned char kCollideDispatchSig[]={0x48,0x8B,0x06,0x48,0x8D,0x54,0x24,0x20,0x45,0x33,0xC0,
                                               0x48,0x8B,0xCE,0xFF,0x90,0xA8,0,0,0};
// The draw submits (system, object, pass in r8d) of the scene's lists, and the mesh draws.
constexpr unsigned kSubmitCalls[]={0x11E255C,0x11E25F9,0x11E3A3F,0x11E4029,0x11E40BC};
constexpr unsigned kSubmit=0x11E1630;
// The game's own profile scopes (perf_hud.h): the end call of each, in perfhud::Scope's order. System::update's step
// phases (begun at 0x11990E0 xgs_scene_object_ai_update, 0x1199215 _pre_update, 0x119933F xgs_havok_update, 0x11993C5
// xgs_scene_object_update, 0x1199546 xgs_scene_camera_update) and the render recording's two (0x119791F
// xgs_scene_object_safe_update, 0x1197A7B xgs_scene_render_command); each end is the next 0x11AA880 call after its begin.
constexpr unsigned kScopeEnd=0x11AA880;
constexpr unsigned kScopeEndCalls[]={0x11991B9,0x1199323,0x1199362,0x119952E,0x1199696,0x1197A35,0x11987D4};
constexpr unsigned kMeshCalls[]={0x1103FD1,0x6C30CB};
constexpr unsigned kMesh=0x10FF4E0;
// Render thread (G line, gpu-5 / gpu-6). Umbra's occlusion query read 0x1631790 (rcx renderer, rdx query, r9 result,
// [rsp+0x20] wait byte; GetData(query,&r,8,flags 0) at 0x1631860, al = the result is in), its one caller the
// Commander's query loop at 0x11E4244. The skin palette 0x11009A0 (inverse bind x pose, then UpdateSubresource of the
// whole buffer), called from the LOD draw 0x1104100 once a pass at 0x1104131.
constexpr unsigned kQueryCall=0x11E4244,kQuery=0x1631790;
constexpr unsigned kPaletteCall=0x1104131,kPalette=0x11009A0;
// Umbra's Commander callback 0x11E2120 (rcx the commander, kept in r13; edx the command, its table at 0x11E435C): its
// command 3 (0x11E3E1C) asks how many objects the query found (Umbra::Commander::getDataCount, the import thunk
// 0x12D61C4, called at 0x11E3E1F with rcx = r13) and walks them (getObjectData / getUserPointer) to the draw; the
// commander's view at +0xE4 (1: the second view the callback treats apart, cmp [r13+0xE4], 1 at 0x11E21C6).
constexpr unsigned kVisibleCall=0x11E3E1F,kDataCount=0x12D61C4;
constexpr std::size_t kCommanderView=0xE4;
// The renderer (lea 0x2136FF0, the Present command's rcx) and its swap chain: the render thread's Present command
// 0x1118AF0 calls [[renderer+0x90]]+0x40 (IDXGISwapChain::Present, slot 8) at 0x1118B45.
constexpr std::size_t kRenderer=0x2136FF0,kSwapChain=0x90;
constexpr unsigned kPresentSlot=8;
// The render loop reads one command function, retires its ring slot,
// calls it, then comes here again. Argument reads go through other sites.
constexpr unsigned kCommandReadCall=0x111B963,kCommandRead=0x51E90;
constexpr unsigned char kCommandLoopSig[]={
    0xFF,0xD7,0xBA,1,0,0,0,0x48,0x8B,0xCB,0xE8,0x28,0x65,0xF3,0xFE,
    0xBA,1,0,0,0,0x48,0x8B,0xCB,0x48,0x8B,0x38,0xE8,0x88,0x65,0xF3,0xFE,0x48,0x85,0xFF,0x75,0xD6};


constexpr double kLateMs=20.0,kSlowMs=33.4;
constexpr unsigned kSlowLinesMax=100;   // a period's SLOW FRAME lines at most (a 30 fps machine: every frame is slow)
constexpr unsigned kPasses=6;           // submits by pass 0..4, then every other pass

using InputFn=void(__fastcall*)(void*);
using UpdateFn=void(__fastcall*)(void*,float,std::uint32_t);
using DrawFn=void(__fastcall*)(void*,std::uint8_t,std::uint8_t);
using PassFn=void*(__fastcall*)(void*,void*,void*,void*);   // all four registers forwarded, rax back
using SubmitFn=void(__fastcall*)(void*,void*,int);
using MeshFn=void(__fastcall*)(void*,void*,int,std::uint8_t,void*);
using PresentFn=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT);
using QueryFn=bool(__fastcall*)(void*,void*,void*,void*,std::uint8_t);
using DataCountFn=int(__fastcall*)(const void*);
using HavokStepFn=void(__fastcall*)(void*,void*,void*,float);
using HavokBuildFn=void(__fastcall*)(void*,void*,void*);
using HavokFinishFn=void(__fastcall*)(void*,void*);
using CollideDispatchFn=void(__fastcall*)(void*,void*,std::uint32_t);
using CollideSleepFn=DWORD(__fastcall*)(void*);

InputFn nextInput=nullptr;
UpdateFn nextUpdate=nullptr;
DrawFn nextDraw=nullptr;
PassFn nextResolve=nullptr,nextFence=nullptr,nextPresentCmd=nullptr;
SubmitFn nextSubmit[std::size(kSubmitCalls)]={};
MeshFn nextMesh[std::size(kMeshCalls)]={};
using ScopeEndFn=void*(__fastcall*)(void*);
ScopeEndFn nextScopeEnd[std::size(kScopeEndCalls)]={};
static_assert(std::size(kScopeEndCalls)==perfhud::kScopes);
PresentFn nextPresent=nullptr;
QueryFn nextQuery=nullptr;
PassFn nextPalette=nullptr;
DataCountFn nextDataCount=nullptr;
HavokStepFn nextHavokStep[2]{};
HavokBuildFn nextHavokBuild=nullptr;
HavokFinishFn nextHavokFinish=nullptr;
HavokBuildFn nextCollideConstruct=nullptr;
CollideSleepFn nextCollideSleep=nullptr;
bool split=false;          // PerfProbe: the frame split hooks are in
bool presentTried=false;
std::atomic<DWORD> gameThread{0};   // the main loop's thread (the frame anchor's), 0 before the first frame
bool anchored=false;                // the frame anchor chained
bool havokTiming=false,havokSplit=false,collideTiming=false,taskTrace=false,contactTrace=false;
unsigned contactImageSize=0;
thread_local bool profileCollide=false,profileCollideSleep=false,profileTaskWaits=false;
unsigned havokPhase=2;    // game thread only: 0 before objects, 1 after, 2 outside either tagged step

double tickMs=0.0;   // ms a QPC tick
LONGLONG Qpc() noexcept { LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart; }

struct HavokPart {
    unsigned calls=0;
    LONGLONG ticks=0,worst=0;
    void Add(LONGLONG elapsed) noexcept {
        ++calls;ticks+=elapsed;
        if(elapsed>worst)worst=elapsed;
    }
};
struct HavokGraphs { HavokPart build,finish; };
// The untagged bucket also keeps the total usable if either step call cannot be redirected.
HavokGraphs havokGraphs[3]{};
struct CollideTimes {
    HavokPart construct,dispatch,sleep;
    unsigned modeZero=0;
};
CollideTimes collideTimes;
thread_local bool timingSolve=false;
HavokPart solveSleep;

struct TaskKind { unsigned vtable;const char* name; };
constexpr TaskKind kCollisionTasks[]={
    {0x18C1D90,"FinalizeNarrowPhaseGrid"},{0x18C1A78,"ProcessNarrowPhaseGrid"},
    {0x18C1AF8,"FinalizeNarrowPhasePairs"},{0x18C2158,"GenSolverTasks"},
    {0x18C2060,"CollideSync"},{0x18C1BF0,"SortFinalizeNarrowPhasePairs"},
    {0x18C4E98,"ProcessNarrowPhasePairs"},{0x18C5698,"ApplyDrag"},
    {0x18C5718,"PrepareNarrowPhase"},{0x18C57E8,"PrepareNarrowPhasePairs"},
    {0x18C59D8,"BuildConstraintJacobians"},{0x18C5968,"PrepareConstraints"},
    {0x18C5AC8,"SolverScheduler"},
    {0x18C1D28,"PostCollide"},{0x18C1CC0,"PreSolve"},{0x18C21E0,"PostSolve"},
    {0x18C1E30,"DeactivationMaintenance"},{0x18C1EE8,"AddActiveBodyPairs"},
    {0x18C1F78,"SolverFactory"},{0x18C1FF8,"SolveFinalize"},{kFullCastTable,"ProcessFullCasts"},
    {kTreeBuildTable,"SimdTreeBuildFirstNLevels"},{0x1C12E10,"SimdTreeBuildRanges"},
    {0x1C21750,"SimdTreeBroadPhaseFinalize"},
};
constexpr unsigned kGraphNodesMax=128,kGraphEdgesMax=512,kTaskSpansMax=1024,kWaitSpansMax=128,kGraphReportsMax=64;
struct GraphEdge { std::uint16_t from,to; };
static_assert(sizeof(GraphEdge)==4);
struct TaskSpan { LONGLONG begin,end;unsigned node;bool worker; };
struct WaitSpan { LONGLONG begin,end; };
constexpr unsigned kContactBuckets=64;
struct ContactBucket {
    unsigned type=0,callback=0,calls=0;
    LONGLONG elapsed=0;
};
struct ContactTrace {
    ContactBucket listeners[kContactBuckets]{};
    unsigned commands[256]{};
    unsigned count=0,dropped=0,dispatches=0;
    LONGLONG dispatch=0,signal=0;
};
thread_local ContactTrace* activeContact=nullptr;
thread_local bool inContactDispatch=false;
struct TaskNodeReport {
    unsigned table=0;
    const char* name=nullptr;
    LONGLONG begin=0,end=0,work=0,duringWait=0;
    unsigned calls=0,workers=0;
    int predecessor=-1;
};
struct GraphReport {
    bool solve=false;
    TaskNodeReport nodes[kGraphNodesMax]{};
    ContactTrace contacts;
    unsigned id=0,count=0,concrete=0,observed=0,dropped=0;
    int tail=-1;
    LONGLONG origin=0,wait=0;
};
struct ActiveTaskGraph {
    const unsigned char* nativeNodes=nullptr;
    ContactTrace contacts;
    unsigned tables[kGraphNodesMax]{};
    const void* tasks[kGraphNodesMax]{};
    const char* names[kGraphNodesMax]{};
    GraphEdge edges[kGraphEdgesMax]{};
    TaskSpan spans[kTaskSpansMax]{};
    WaitSpan waits[kWaitSpansMax]{};
    unsigned id=0,count=0,edgeCount=0,spanCount=0,waitCount=0,dropped=0;
    DWORD owner=0;
    LONGLONG origin=0;
};
SRWLOCK graphLock=SRWLOCK_INIT;
std::atomic<bool> graphActive{false};
struct TaskTraceStorage {
    ActiveTaskGraph graph;
    GraphReport reports[kGraphReportsMax];
};
TaskTraceStorage* taskTraceStorage=nullptr;
unsigned traceSteps[2]{},traceId=0,taskReportCount=0,taskTraceLost=0;
unsigned traceRejected=0;
int rejectedNodes=0,rejectedEdges=0;
const char* rejection=nullptr;

bool CaptureTaskGraph(const void* graph) noexcept {
    if(!taskTrace || (++traceSteps[timingSolve ? 1 : 0]%16)!=0 || graphActive.load(std::memory_order_acquire))return false;
    ++traceRejected;
    rejection="unreadable";
    __try {
        const int count=At<int>(graph,kGraphNodeCount),edgeCount=At<int>(graph,kGraphEdgeCount);
        rejectedNodes=count;rejectedEdges=edgeCount;
        if(count<=0 || count>static_cast<int>(kGraphNodesMax) ||
           edgeCount<0 || edgeCount>static_cast<int>(kGraphEdgesMax)){rejection="size";return false;}
        const auto* nodes=At<const unsigned char*>(graph,kGraphNodes);
        const auto* edges=At<const GraphEdge*>(graph,kGraphEdges);
        if(!nodes || (edgeCount && !edges))return false;
        // The dispatcher has yet to publish these native nodes to workers.
        const void* tasks[kGraphNodesMax]{};
        unsigned tables[kGraphNodesMax]{};
        const char* names[kGraphNodesMax]{};
        for(int i=0;i<count;++i) {
            const void* task=At<const void*>(nodes,static_cast<unsigned>(i)*kGraphNodeStride);
            tasks[i]=task;
            if(!task)continue;
            const void* table=At<const void*>(task,0);
            tables[i]=static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(table)-reinterpret_cast<std::uintptr_t>(image));
            names[i]="Unknown";
            for(const auto& kind:kCollisionTasks)if(table==image+kind.vtable){names[i]=kind.name;break;}
        }
        GraphEdge snapshot[kGraphEdgesMax];
        unsigned validEdges=0,skippedEdges=0;
        for(int i=0;i<edgeCount;++i) {
            const auto& edge=edges[i];
            if(edge.from>=count || edge.to>=count){++skippedEdges;continue;}
            snapshot[validEdges++]=edge;
        }
        AcquireSRWLockExclusive(&graphLock);
        auto& taskGraph=taskTraceStorage->graph;
        taskGraph.id=++traceId;
        taskGraph.contacts={};
        taskGraph.count=static_cast<unsigned>(count);
        taskGraph.edgeCount=validEdges;
        taskGraph.nativeNodes=nodes;
        taskGraph.spanCount=taskGraph.waitCount=0;
        taskGraph.dropped=skippedEdges;
        taskGraph.owner=GetCurrentThreadId();
        taskGraph.origin=Qpc();
        std::memcpy(taskGraph.tasks,tasks,taskGraph.count*sizeof(tasks[0]));
        std::memcpy(taskGraph.tables,tables,taskGraph.count*sizeof(tables[0]));
        std::memcpy(taskGraph.names,names,taskGraph.count*sizeof(names[0]));
        std::memcpy(taskGraph.edges,snapshot,taskGraph.edgeCount*sizeof(snapshot[0]));
        graphActive.store(true,std::memory_order_release);
        ReleaseSRWLockExclusive(&graphLock);
        --traceRejected;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void FinishTaskGraph(bool completed) noexcept {
    AcquireSRWLockExclusive(&graphLock);
    graphActive.store(false,std::memory_order_release);
    ReleaseSRWLockExclusive(&graphLock);
    if(!completed)return;
    if(taskReportCount==kGraphReportsMax){++taskTraceLost;return;}
    const auto& taskGraph=taskTraceStorage->graph;
    auto& report=taskTraceStorage->reports[taskReportCount++];
    report={};
    report.solve=timingSolve;
    report.id=taskGraph.id;
    report.count=taskGraph.count;
    report.origin=taskGraph.origin;
    report.contacts=taskGraph.contacts;
    report.dropped=taskGraph.dropped;
    for(unsigned i=0;i<taskGraph.count;++i) {
        report.nodes[i].table=taskGraph.tables[i];
        report.nodes[i].name=taskGraph.names[i];
        if(taskGraph.tasks[i])++report.concrete;
    }
    for(unsigned i=0;i<taskGraph.waitCount;++i)report.wait+=taskGraph.waits[i].end-taskGraph.waits[i].begin;
    for(unsigned i=0;i<taskGraph.spanCount;++i) {
        const auto& span=taskGraph.spans[i];
        auto& node=report.nodes[span.node];
        if(!node.calls || span.begin<node.begin)node.begin=span.begin;
        if(span.end>node.end)node.end=span.end;
        ++node.calls;
        node.work+=span.end-span.begin;
        if(!span.worker)continue;
        ++node.workers;
        for(unsigned j=0;j<taskGraph.waitCount;++j) {
            const auto& wait=taskGraph.waits[j];
            const auto begin=span.begin>wait.begin ? span.begin : wait.begin;
            const auto end=span.end<wait.end ? span.end : wait.end;
            if(end>begin)node.duringWait+=end-begin;
        }
    }
    for(unsigned i=0;i<report.count;++i) {
        const auto& node=report.nodes[i];
        if(!node.calls)continue;
        ++report.observed;
        if(report.tail<0 || node.end>report.nodes[report.tail].end)report.tail=static_cast<int>(i);
    }
    for(unsigned i=0;i<taskGraph.edgeCount;++i) {
        const auto& edge=taskGraph.edges[i];
        const auto& from=report.nodes[edge.from];
        auto& to=report.nodes[edge.to];
        if(!from.calls || !to.calls || from.end>to.begin)continue;
        if(to.predecessor<0 || from.end>report.nodes[to.predecessor].end)to.predecessor=edge.from;
    }
}

using TaskExecuteFn=std::uintptr_t(__fastcall*)(void*,void*,void*,void*);

// Combat-only timing. No graph copy, per-job scan or lock on the fast
// path. Workers retain values only. The game thread logs after barriers.
struct TreeSample { double cpu=-1.;int leaves=-1;unsigned flags=0,mask=0; };
using perfbodies::CollisionOwner;

#include "havok_primer_watch.inc"

// ProcessFullCasts can process a range of independent motions on
// each worker. Track the costliest one per long job, including its
// incoming velocity. A motion may be shared by several bodies.
struct MotionSeries {
    LONGLONG peak=0;
    unsigned calls=0,motion=0,firstBody=0,quality=0;
    unsigned ownerTable=0,shape=0xFF,properties=0xFFFF;
    unsigned ownerTag=0,dead=0,partQuality=0xFF;
    int part=-1;
    float mark=0,hp=0;
    int iterationLimit=-1;
    float maxLinear=-1.f,maxAngular=-1.f;
    float incoming[6]{},outgoing[6]{};
    primerwatch::Pass pass;
    bool boundsValid=false;
    float pos[3]{},linear[3]{},angular[3]{};
    bool valid=false;
};
using MotionFn=void(__fastcall*)(void*,unsigned,void*);
MotionFn nextMotion=nullptr;
thread_local MotionSeries* runningMotions=nullptr;
thread_local primerwatch::Pass currentPass{};
// One observation at the existing common exit, regardless of the
// number of passes. Both arguments point into this caller's frame
// (0xEC51A1/AF). No stack address, game address or result escapes it.
using MotionExitFn=void(*)(void*,unsigned,const float*,const float*);
void __fastcall MotionExitHook(void* world,unsigned body,const float* linear,const float* angular) {
    const auto* const local=reinterpret_cast<const unsigned char*>(linear)-0x5B0;
    if(runningMotions && static_cast<const void*>(angular)==local+0x5A0) {
        currentPass=primerwatch::DecodePass(At<unsigned>(local,0xCEC),At<unsigned>(local,0xF0),
                                            At<float>(local,0xA90),At<float>(local,0x5C0));
    }
    reinterpret_cast<MotionExitFn>(image+kMotionExit)(world,body,linear,angular);
}
bool InstallMotionExit() noexcept {
    // The only other patched instruction in this function is the
    // independently guarded temporary ID array call at 0xEC23F6.
    const auto matches=[](unsigned begin,unsigned end,std::uint64_t expected) {
        if(!Readable(image+begin,end-begin))return false;
        std::uint64_t hash=14695981039346656037ull;
        for(unsigned i=begin;i<end;++i)hash=(hash^image[i])*1099511628211ull;
        return hash==expected;
    };
    if(!matches(kMotionProcess,0xEC23F6,0x6116B27C21EDF46Aull) ||
       !matches(0xEC23FB,0xEC544F,0xD59B3BE2CCBF6921ull) ||
       !matches(0xE81ED3,0xE81F2D,0xE045B5E1D7A9FBEAull) ||
       !matches(0xE81F32,0xE81F4E,0x488CB49E6C3B87B0ull) ||
       !matches(0xEC7170,0xEC7306,0x6A32A32016089D87ull) ||
       !matches(kMotionExit,0xE51FA0,0x0B1C0E23A6178990ull))return false;
    bool changed=false;
    edf::RedirectCall(image+kMotionExitCall,image+kMotionExit,reinterpret_cast<void*>(&MotionExitHook),changed);
    return changed;
}
struct LongTask {LONGLONG begin,end;unsigned table;DWORD thread;TreeSample tree;MotionSeries motions;};
constexpr unsigned kLongTasks=16;
LongTask longTasks[kLongTasks]{};
SRWLOCK longLock=SRWLOCK_INIT;
LONGLONG longThreshold=0;
unsigned longCount=0;
std::atomic<unsigned> postedCommands{0},postDispatches{0};
bool postedCounted=false;
double cyclesPerMs=0;
__declspec(noinline) void NoteLongTask(LONGLONG begin,LONGLONG end,const void* table,const TreeSample* tree=nullptr,
                                       const MotionSeries* motions=nullptr) noexcept {
    const auto address=reinterpret_cast<std::uintptr_t>(table)-reinterpret_cast<std::uintptr_t>(image);
    const auto v=address<contactImageSize ? static_cast<unsigned>(address) : 0u;
    AcquireSRWLockExclusive(&longLock);
    ++longCount;
    auto* least=&longTasks[0];
    for(auto& t:longTasks)if(t.end-t.begin<least->end-least->begin)least=&t;
    if(end-begin>least->end-least->begin)*least={begin,end,v,GetCurrentThreadId(),tree ? *tree : TreeSample{},motions ? *motions : MotionSeries{}};
    ReleaseSRWLockExclusive(&longLock);
}
// 0x160160F builds one broad-phase layer. Its tree, refitter, work
// buffer and input AABB array are at +8/+28/+70/+48 of that layer.
// Other callers of the same template need not have that layout.
// Snapshot only scalar values before the native task consumes them.
void ReadTree(const void* task,TreeSample& sample) noexcept {
    __try {
        const auto layer=At<std::uintptr_t>(task,0x10)-8;
        if(!layer || At<std::uintptr_t>(task,0x18)!=layer+0x28 ||
           At<std::uintptr_t>(task,0x20)!=layer+0x70 || At<std::uintptr_t>(task,0x48)!=layer+0x48)return;
        const auto* const base=reinterpret_cast<const void*>(layer);
        sample.flags=At<unsigned char>(base,0x1AE0);
        sample.mask=At<unsigned>(base,0x1AE4);
        sample.leaves=At<int>(base,0x50);
    } __except(EXCEPTION_EXECUTE_HANDLER){sample={};}
}
__declspec(noinline) std::uintptr_t TimedTree(TaskExecuteFn original,void* task,void* context,void* a3,void* a4) {
    TreeSample sample;
    ReadTree(task,sample);
    const auto cycles=cyclesPerMs>0. ? threadcpu::Cycles() : 0;
    const auto begin=Qpc();
    const auto result=original(task,context,a3,a4);
    const auto end=Qpc();
    if(end-begin>=longThreshold) {
        const auto last=cycles ? threadcpu::Cycles() : 0;
        if(last>cycles)sample.cpu=static_cast<double>(last-cycles)/cyclesPerMs;
        NoteLongTask(begin,end,image+kTreeBuildTable,&sample);
    }
    return result;
}
// The native callback indexes world+178h with a motion ID and reads
// these two vectors before updating them (0xEC1759). It then starts
// its attached-body walk at motion+48h (0xEC1D90). No game pointers
// survive this call. Only this task has the additional per-motion clock.
void ReadMotion(void* simulation,unsigned index,MotionSeries& sample) noexcept {
    __try {
        const auto* world=At<const unsigned char*>(simulation,8);
        const auto* motion=At<const unsigned char*>(world,0x178)+std::size_t{index}*0x80;
        const auto id=At<unsigned>(motion,0x48);
        const auto* body=At<const unsigned char*>(world,0x38)+std::size_t{id&0xFFFFFFu}*0xB0;
        if(At<unsigned>(body,0x50)!=id || At<unsigned>(body,0x80)!=index)return;
        sample.firstBody=id;
        sample.quality=body[0x89];
        std::memcpy(sample.pos,body+0x30,12);
        std::memcpy(sample.incoming,body+0x60,sizeof sample.incoming);
        std::memcpy(sample.linear,motion+0x60,12);
        std::memcpy(sample.angular,motion+0x70,12);
        sample.valid=true;
    } __except(EXCEPTION_EXECUTE_HANDLER){sample.valid=false;}
}
// Key 0 is the scene owner (0x10828A). The read interface at world+20h
// looks it up in a 16-byte open-addressed property table (0xDAB360,
// 0xE3E770). The hash of zero is zero. Do this only for slow motions,
// without calling game code or retaining any owner or body pointer.
void ClassifySlowMotion(void* simulation,MotionSeries& sample) noexcept {
    __try {
        const auto* world=At<const unsigned char*>(simulation,8);
        if(At<const void*>(world,0x20)!=image+0x18BC9C0)return;
        const auto index=sample.firstBody&0xFFFFFFu;
        if(index>=At<unsigned>(world,0x40))return;
        const auto* body=At<const unsigned char*>(world,0x38)+std::size_t{index}*0xB0;
        if(At<unsigned>(body,0x50)!=sample.firstBody || At<unsigned>(body,0x80)!=sample.motion)return;
        std::memcpy(sample.outgoing,body+0x60,sizeof sample.outgoing);
        sample.boundsValid=true;
        if(const auto* shape=At<const unsigned char*>(body,0x78))sample.shape=shape[0x18];
        // 0xEC1B9C indexes this world's motion properties. Report the
        // configured limits alongside the measured incoming velocities.
        const auto* motion=At<const unsigned char*>(world,0x178)+std::size_t{sample.motion}*0x80;
        sample.properties=At<unsigned short>(motion,0x58);
        const auto* library=At<const unsigned char*>(world,0x928);
        if(library && sample.properties<At<unsigned>(library,0x48)) {
            const auto* entry=At<const unsigned char*>(library,0x40)+sample.properties*0x70;
            sample.maxLinear=At<float>(entry,0x10);
            sample.maxAngular=At<float>(entry,0x14);
            sample.iterationLimit=At<int>(entry,0x64);
        }
        const auto* owner=CollisionOwner(world,index);
        if(!owner)return;
        const auto table=At<std::uintptr_t>(owner,0)-reinterpret_cast<std::uintptr_t>(image);
        if(table<contactImageSize)sample.ownerTable=static_cast<unsigned>(table);
        sample.ownerTag=static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(owner));
        if(table==kVt506) {
            // The 506 backs multiple model families. Match the actual
            // ragdoll part by the complete ID, including generation.
            const auto* v=owner;
            sample.mark=At<float>(v,0x162C);
            sample.dead=v[kDead];
            sample.hp=At<float>(v,kHp);
            const auto* parts=At<const unsigned char*>(v,0x1398);
            const auto n=At<std::size_t>(v,0x13A8);
            if(!parts || n>64)return;
            for(std::size_t j=0;j<n;++j) {
                const auto* p=parts+j*0xC0;
                const auto* wrapper=At<const unsigned char*>(p,0x50);
                if(!wrapper || At<unsigned>(wrapper,0xF0)!=sample.firstBody)continue;
                sample.part=static_cast<int>(j);
                if(const auto* info=At<const unsigned char*>(p,0x40))sample.partQuality=info[0xCC];
                break;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
#include "havok_post_sample.inc"

__declspec(noinline) castcontact::Contacts MotionContacts(const void* simulation,unsigned id) noexcept {
    __try {
        const auto* range=static_cast<const unsigned char*>(simulation)+0x730;
        return castcontact::Inspect(range,At<unsigned>(simulation,0x528),id);
    } __except(EXCEPTION_EXECUTE_HANDLER){return {};}
}

void __fastcall MotionHook(void* simulation,unsigned index,void* scratch) {
    auto* const stats=runningMotions;
    if(!stats){nextMotion(simulation,index,scratch);return;}
    MotionSeries sample;
    ReadMotion(simulation,index,sample);
    currentPass={};
    const auto start=Qpc();
    nextMotion(simulation,index,scratch);
    const auto elapsed=Qpc()-start;
    if(sample.valid) {
        const auto root=primerwatchdata::approach::Lookup(sample.firstBody);
        const bool watched=root<primerwatch::RootIndex::kCapacity;
        const bool inspect=currentPass.exhausted || (watched && currentPass.iterations>1);
        if(inspect)currentPass.contacts=MotionContacts(simulation,sample.firstBody);
        if(currentPass.exhausted)primerwatchdata::NoteLimit(sample.firstBody,currentPass);
        if(watched) {
            const auto& c=currentPass.contacts;
            const primerwatch::Sweep s{currentPass.iterations,c.peer,true,inspect,c.partial,currentPass.exhausted,
                                       primerwatchdata::approach::stage.load(std::memory_order_relaxed)};
            primerwatchdata::approach::sweeps[root].Publish(s,sample.linear,sample.angular);
        }
    }
    ++stats->calls;
    if(elapsed<=stats->peak)return;
    sample.pass=currentPass;
    sample.peak=elapsed;sample.motion=index;sample.calls=stats->calls;
    if(sample.valid && elapsed>=longThreshold/8)ClassifySlowMotion(simulation,sample);
    *stats=sample;
}
__declspec(noinline) std::uintptr_t TimedFullCasts(TaskExecuteFn original,void* task,void* context,void* a3,void* a4) {
    MotionSeries stats;
    auto* const previous=runningMotions;
    runningMotions=&stats;
    const auto begin=Qpc();
    std::uintptr_t result;
    __try { result=original(task,context,a3,a4); }
    __finally { runningMotions=previous; }
    const auto end=Qpc();
    if(end-begin>=longThreshold)NoteLongTask(begin,end,image+kFullCastTable,nullptr,&stats);
    return result;
}
std::uintptr_t __fastcall TimedTask(void* task,void* context,void* a3,void* a4) {
    const auto table=At<const void*>(task,0);
    const auto original=At<TaskExecuteFn>(table,0x10);
    if(table==image+kTreeBuildTable && original==reinterpret_cast<TaskExecuteFn>(image+kTreeBuildProcess))
        return TimedTree(original,task,context,a3,a4);
    if(table==image+kFullCastTable && nextMotion && original==reinterpret_cast<TaskExecuteFn>(image+kFullCastProcess))
        return TimedFullCasts(original,task,context,a3,a4);
    const auto begin=Qpc();
    const auto result=original(task,context,a3,a4);
    const auto end=Qpc();
    if(end-begin>=longThreshold)NoteLongTask(begin,end,table);
    return result;
}
void ReportLongTasks() noexcept {
    if(!longThreshold)return;
    LongTask data[kLongTasks]{};
    AcquireSRWLockExclusive(&longLock);
    const auto count=longCount;
    longCount=0;
    const auto burst=postdata::peak;
    postdata::peak={};
    postdata::largestSeen.store(0,std::memory_order_relaxed);
    for(unsigned i=0;i<kLongTasks;++i){data[i]=longTasks[i];longTasks[i]={};}
    ReleaseSRWLockExclusive(&longLock);
    postdata::Report(burst);
    for(const auto& t:data)if(t.end) {
        const char* name="Unknown";
        for(const auto& kind:kCollisionTasks)if(kind.vtable==t.table){name=kind.name;break;}
        Log("PERF PHYSTASK begin=%lld end=%lld ms=%.4f name=%s table=%X thread=%lu total=%u",
            t.begin,t.end,static_cast<double>(t.end-t.begin)*tickMs,name,t.table,t.thread,count);
        if(t.table==kTreeBuildTable)
            Log("PERF PHYSTREE begin=%lld end=%lld cpu_ms=%.4f leaves=%d flags=%X mask=%X",
                t.begin,t.end,t.tree.cpu,t.tree.leaves,t.tree.flags,t.tree.mask);
        if(t.table==kFullCastTable && t.motions.calls) {
            const auto& m=t.motions;
            const auto speed=[](const float* v) {
                const float n=v[0]*v[0]+v[1]*v[1]+v[2]*v[2];
                return std::isfinite(n) ? std::sqrt(n) : -1.f;
            };
            const auto span=[](const float* raw,float* dimensions) {
                float lo[3],hi[3];
                swshift::AabbOf(raw,lo,hi);
                for(int i=0;i<3;++i)dimensions[i]=swshift::Empty(lo,hi) ? -1.f : hi[i]-lo[i];
            };
            float before[3],after[3];
            span(m.incoming,before);span(m.outgoing,after);
            Log("PERF FULLCAST begin=%lld end=%lld motions=%u peak_ms=%.4f motion=%u first_body=%X valid=%u "
                "quality=%u xyz=%.2f,%.2f,%.2f speed=%.2f angular=%.2f owner_vt=%X shape=%u "
                "iterations=%u limit=%u exhausted=%u fraction=%.6f peer=%X other_peer=%X peer_key=%X self_key=%X "
                "matched=%u scanned=%u partial=%d keys=2",
                t.begin,t.end,m.calls,static_cast<double>(m.peak)*tickMs,m.motion,m.firstBody,m.valid ? 1u : 0u,
                m.quality,m.pos[0],m.pos[1],m.pos[2],speed(m.linear),speed(m.angular),m.ownerTable,m.shape,
                m.pass.iterations,m.pass.limit,m.pass.exhausted ? 1u : 0u,m.pass.fraction,m.pass.contacts.peer,
                m.pass.contacts.other,m.pass.contacts.peerKey,m.pass.contacts.selfKey,m.pass.contacts.matched,
                m.pass.contacts.scanned,m.pass.contacts.partial ? 1 : 0);
            if(m.ownerTable==kVt506)
                Log("PERF CASTOWNER begin=%lld first_body=%X owner=%08X mark=%.0f dead=%u hp=%.1f part=%d source_quality=%u",
                    t.begin,m.firstBody,m.ownerTag,m.mark,m.dead,m.hp,m.part,m.partQuality);
            if(m.boundsValid)
                Log("PERF CASTBOUNDS begin=%lld first_body=%X in=%.3f,%.3f,%.3f out=%.3f,%.3f,%.3f "
                    "properties=%u max_linear=%.2f max_angular=%.2f iteration_limit=%d",
                    t.begin,m.firstBody,before[0],before[1],before[2],after[0],after[1],after[2],
                    m.properties,m.maxLinear,m.maxAngular,m.iterationLimit);
        }
    }
}

__declspec(noinline) std::uintptr_t CapturePostCollide(TaskExecuteFn original,unsigned id,
                                                      void* task,void* context,void* a3,void* a4) {
    ContactTrace sample{};
    auto* const previous=activeContact;
    activeContact=&sample;
    std::uintptr_t result=0;
    __try {
        result=original(task,context,a3,a4);
    } __finally {
        activeContact=previous;
    }
    AcquireSRWLockExclusive(&graphLock);
    auto& graph=taskTraceStorage->graph;
    if(graphActive.load(std::memory_order_relaxed) && id==graph.id)graph.contacts=sample;
    ReleaseSRWLockExclusive(&graphLock);
    return result;
}

std::uintptr_t __fastcall TaskExecuteProbe(void* task,void* context,void* a3,void* a4) {
    const auto original=At<TaskExecuteFn>(At<const void*>(task,0),0x10);
    unsigned id=0,node=0;
    DWORD owner=0;
    if(graphActive.load(std::memory_order_acquire)) {
        AcquireSRWLockShared(&graphLock);
        if(graphActive.load(std::memory_order_relaxed)) {
            const auto& taskGraph=taskTraceStorage->graph;
            // Mode 0 saves job+0x10 at context-0x18. The dispatcher writes the job into node+0x10.
            const auto* const jobData=At<const unsigned char*>(static_cast<const unsigned char*>(context)-0x18,0);
            const auto* const job=jobData-0x10;
            for(;node<taskGraph.count;++node) {
                if(taskGraph.tasks[node]!=task)continue;
                if(At<const void*>(taskGraph.nativeNodes,node*kGraphNodeStride+kGraphNodeJob)!=job)continue;
                id=taskGraph.id;
                owner=taskGraph.owner;
                break;
            }
        }
        ReleaseSRWLockShared(&graphLock);
    }
    if(!id)return original(task,context,a3,a4);
    const auto begin=Qpc();
    const auto result=contactTrace && At<const void*>(task,0)==image+kPostCollideVtable
        ? CapturePostCollide(original,id,task,context,a3,a4)
        : original(task,context,a3,a4);
    const auto end=Qpc();
    const bool worker=owner!=GetCurrentThreadId();
    AcquireSRWLockExclusive(&graphLock);
    auto& taskGraph=taskTraceStorage->graph;
    if(graphActive.load(std::memory_order_relaxed) && id==taskGraph.id) {
        if(taskGraph.spanCount<kTaskSpansMax)taskGraph.spans[taskGraph.spanCount++]={begin,end,node,worker};
        else ++taskGraph.dropped;
    }
    ReleaseSRWLockExclusive(&graphLock);
    return result;
}

void ReportTaskGraphs() noexcept {
    for(unsigned i=0;i<taskReportCount;++i) {
        const auto& graph=taskTraceStorage->reports[i];
        if(graph.solve) {
            Log("PERF SOLVE GRAPH %u nodes %u/%u dropped %u tail %d wait %.3f ms",
                graph.id,graph.observed,graph.concrete,graph.dropped,graph.tail,static_cast<double>(graph.wait)*tickMs);
            for(unsigned j=0;j<graph.count;++j) {
                const auto& node=graph.nodes[j];
                if(!node.calls)continue;
                Log("PERF SOLVE NODE %u index %u %s table=%X calls %u workers %u work %.3f ms withwait %.3f ms "
                    "first %.3f ms last %.3f ms predecessor %d",graph.id,j,node.name,node.table,node.calls,node.workers,
                    static_cast<double>(node.work)*tickMs,static_cast<double>(node.duringWait)*tickMs,
                    static_cast<double>(node.begin-graph.origin)*tickMs,static_cast<double>(node.end-graph.origin)*tickMs,node.predecessor);
            }
            continue;
        }
        Log("PERF COLLIDE GRAPH %u nodes %u/%u dropped %u tail %d wait %.3f ms",
            graph.id,graph.observed,graph.concrete,graph.dropped,graph.tail,static_cast<double>(graph.wait)*tickMs);
        const auto& contact=graph.contacts;
        if(contact.dispatches) {
            Log("PERF COLLIDE CONTACT %u dispatches %u work %.3f ms signal %.3f ms dropped %u",
                graph.id,contact.dispatches,static_cast<double>(contact.dispatch)*tickMs,
                static_cast<double>(contact.signal)*tickMs,contact.dropped);
            for(unsigned j=0;j<std::size(contact.commands);++j)if(contact.commands[j])
                Log("PERF COLLIDE COMMAND %u kind %u calls %u",graph.id,j,contact.commands[j]);
            for(unsigned j=0;j<contact.count;++j) {
                const auto& listener=contact.listeners[j];
                Log("PERF COLLIDE LISTENER %u event %u callback 0x%X calls %u work %.3f ms",graph.id,
                    listener.type,listener.callback,listener.calls,static_cast<double>(listener.elapsed)*tickMs);
            }
        }
        for(unsigned j=0;j<graph.count;++j) {
            const auto& node=graph.nodes[j];
            if(!node.calls)continue;
            Log("PERF COLLIDE NODE %u index %u %s calls %u workers %u work %.3f ms withwait %.3f ms "
                "first %.3f ms last %.3f ms predecessor %d",graph.id,j,node.name,node.calls,node.workers,
                static_cast<double>(node.work)*tickMs,static_cast<double>(node.duringWait)*tickMs,
                static_cast<double>(node.begin-graph.origin)*tickMs,
                static_cast<double>(node.end-graph.origin)*tickMs,node.predecessor);
        }
    }
    if(taskTraceLost)Log("PERF COLLIDE GRAPH lost %u (report buffer full)",taskTraceLost);
    if(traceRejected)Log("PERF COLLIDE GRAPH skipped %u (last %s nodes %d edges %d)",
                         traceRejected,rejection,rejectedNodes,rejectedEdges);
    taskReportCount=taskTraceLost=traceRejected=0;
}

template<unsigned phase>
void __fastcall HavokStepHook(void* context,void* services,void* queue,float dt) {
    const unsigned previous=havokPhase;
    const auto begin=Qpc();
    const auto cycles=cyclesPerMs>0. ? threadcpu::Cycles() : 0;
    const auto commands=postedCommands.load(std::memory_order_relaxed);
    long long postBegin=0;
    const bool postTimed=phase==0 && PostSolveTicks(postBegin);
    const auto dispatches=postDispatches.load(std::memory_order_relaxed);
    const auto build=havokGraphs[phase].build.ticks;
    const auto finish=havokGraphs[phase].finish.ticks;
    havokPhase=phase;
    if(primerwatchdata::count)primerwatchdata::approach::stage.store(phase,std::memory_order_relaxed);
    __try {
        nextHavokStep[phase](context,services,queue,dt);
    } __finally {
        if(primerwatchdata::count)primerwatchdata::approach::stage.store(previous,std::memory_order_relaxed);
        havokPhase=previous;
    }
    const auto end=Qpc();
    const auto took=static_cast<double>(end-begin)*tickMs;
    // Log only outliers, after both native graphs finished, on the game
    // thread. QPC brackets match the frame sampler and the worker stamps.
    const double buildMs=static_cast<double>(havokGraphs[phase].build.ticks-build)*tickMs;
    const double finishMs=static_cast<double>(havokGraphs[phase].finish.ticks-finish)*tickMs;
    if(took>=12.0) {
        const auto last=cycles ? threadcpu::Cycles() : 0;
        const double cpu=last>cycles ? static_cast<double>(last-cycles)/cyclesPerMs : -1.;
        Log("PERF PHYSICS begin=%lld end=%lld phase=%s ms=%.4f collision_ms=%.4f solve_ms=%.4f outside_ms=%.4f cpu_ms=%.4f post_dispatches=%u post_commands=%u",
            begin,end,phase==0 ? "before" : "after",took,buildMs,finishMs,took-buildMs-finishMs,cpu,
            postDispatches.load(std::memory_order_relaxed)-dispatches,postedCommands.load(std::memory_order_relaxed)-commands);
    }
    if constexpr(phase==0) {
        long long postEnd=0;
        const bool measured=PostSolveTicks(postEnd) && postTimed;
        const double postMs=measured ? static_cast<double>(postEnd-postBegin)*tickMs : -1.;
        // Dispatch counts event commands, not unique contacts.
        const long long events=postedCounted ? static_cast<long long>(postedCommands.load(std::memory_order_relaxed)-commands) : -1LL;
        perfbodies::AfterStep({took,buildMs,finishMs,postMs,begin,events});
        if(primerwatchdata::count)primerwatchdata::Step(context);
    }
}

void __fastcall HavokBuildHook(void* world,void* step,void* queue) {
    const LONGLONG start=Qpc();
    const bool previous=profileCollide;
    profileCollide=collideTiming && havokPhase==0;
    __try {
        nextHavokBuild(world,step,queue);
    } __finally {
        profileCollide=previous;
    }
    havokGraphs[havokPhase].build.Add(Qpc()-start);
}

void __fastcall HavokFinishHook(void* world,void* queue) {
    const LONGLONG start=Qpc();
    const bool previous=timingSolve;
    timingSolve=collideTiming && havokPhase==0;
    __try {
        nextHavokFinish(world,queue);
    } __finally {
        timingSolve=previous;
    }
    havokGraphs[havokPhase].finish.Add(Qpc()-start);
}

// Points the call at `rva` to `hook` over whatever it calls now: the stock function, or another hook's near thunk
// (common/memory.cpp AllocateNearThunk: mov rax,imm64; jmp rax) that ends in it. `*next` gets that target first.
bool Chain(unsigned rva,unsigned stock,void* hook,void** next) noexcept {
    __try {
        unsigned char* const site=image+rva;
        if(!Readable(site,5) || site[0]!=0xE8)return false;
        std::int32_t rel=0;std::memcpy(&rel,site+1,sizeof(rel));
        unsigned char* const now=site+5+rel;
        const bool thunk=now!=image+stock && Readable(now,12) && now[0]==0x48 && now[1]==0xB8 && now[10]==0xFF &&
                         now[11]==0xE0;
        if(now!=image+stock && !thunk)return false;
        *next=now;
        bool changed=false;
        // a failed write after the site changed keeps *next: the site calls the hook
        if(RedirectCall(site,now,hook,changed,edf::Claim::kLayered) || changed)return changed;
        *next=nullptr;
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void __fastcall CollideConstructHook(void* world,void* step,void* graph) {
    if(!profileCollide) {
        nextCollideConstruct(world,step,graph);
        return;
    }
    const auto start=Qpc();
    nextCollideConstruct(world,step,graph);
    collideTimes.construct.Add(Qpc()-start);
}

void __fastcall CollideDispatchHook(void* queue,void* graph,std::uint32_t flags) {
    const auto table=At<const unsigned char*>(static_cast<const unsigned char*>(queue),0);
    const auto original=At<CollideDispatchFn>(table,0xA8);
    if(!profileCollide && !timingSolve) {
        original(queue,graph,flags);
        return;
    }
    const bool previous=profileCollideSleep;
    // The audited sleep is specific to the default queue's mode-0 runner.
    profileCollideSleep=table==image+kDefaultQueueInterface &&
                        At<int>(static_cast<const unsigned char*>(queue),kDefaultQueueMode)==0;
    if(profileCollideSleep && !timingSolve)++collideTimes.modeZero;
    const bool wasTracing=profileTaskWaits;
    const bool captured=profileCollideSleep && CaptureTaskGraph(graph);
    profileTaskWaits=captured;
    const auto start=Qpc();
    __try {
        original(queue,graph,flags);
    } __finally {
        profileCollideSleep=previous;
        profileTaskWaits=wasTracing;
        if(captured && AbnormalTermination())FinishTaskGraph(false);
    }
    if(!timingSolve)collideTimes.dispatch.Add(Qpc()-start);
    if(captured)FinishTaskGraph(true);
}

DWORD __fastcall CollideSleepHook(void* event) {
    if(!timingSolve && !profileCollideSleep)return nextCollideSleep(event);
    const auto start=Qpc();
    const DWORD result=nextCollideSleep(event);
    const auto end=Qpc();
    if(timingSolve)solveSleep.Add(end-start);
    else collideTimes.sleep.Add(end-start);
    if(profileTaskWaits) {
        auto& taskGraph=taskTraceStorage->graph;
        if(taskGraph.waitCount<kWaitSpansMax)taskGraph.waits[taskGraph.waitCount++]={start,end};
        else {
            AcquireSRWLockExclusive(&graphLock);
            ++taskGraph.dropped;
            ReleaseSRWLockExclusive(&graphLock);
        }
    }
    return result;
}

template<std::size_t N>
bool InstallIndirectProbe(unsigned call,const unsigned char (&signature)[N],void* hook) noexcept {
    constexpr auto argumentBytes=N-6;
    const auto at=image+call;
    if(!edf::Matches(image,call-argumentBytes,signature,N))return false;
    auto* const thunk=static_cast<unsigned char*>(edf::AllocateNearThunk(at,hook));
    if(!thunk)return false;
    // Preserve the six-byte virtual call's footprint.
    unsigned char code[]={0xE8,0,0,0,0,0x90};
    const auto delta=reinterpret_cast<std::intptr_t>(thunk)-reinterpret_cast<std::intptr_t>(at+5);
    if(delta>=INT32_MIN && delta<=INT32_MAX) {
        const auto rel32=static_cast<std::int32_t>(delta);
        std::memcpy(code+1,&rel32,sizeof(rel32));
        if(edf::PatchCode(at,signature+argumentBytes,code,sizeof(code)))return true;
    }
    VirtualFree(thunk,0,MEM_RELEASE);
    return false;
}

using DispatchContactsFn=std::uintptr_t(__fastcall*)(void*,void*,void*,void*);
using ContactSignalFn=std::uintptr_t(__fastcall*)(void*,void*);
DispatchContactsFn nextContactDispatch=nullptr;
ContactSignalFn nextContactSignal=nullptr,nextEventCommand=nullptr;

std::uintptr_t __fastcall ContactDispatchProbe(void* store,void* stream,void* dispatcher,void* extra) {
    auto* const trace=activeContact;
    if(!trace) {
        if(!longThreshold)return nextContactDispatch(store,stream,dispatcher,extra);
        // 0xE78292 checks store+0x528. Each 32-byte range at
        // store+0x520 contributes its +0xc command count before
        // 0xE782CB consumes and clears it. Count records, not listeners.
        const int ranges=At<int>(store,0x528);
        const auto* p=At<const unsigned char*>(store,0x520);
        if(p && ranges>0 && ranges<=65536) {
            unsigned count=0;
            for(int i=0;i<ranges;++i)count+=At<unsigned>(p,0x20u*static_cast<unsigned>(i)+0xCu);
            postedCommands.fetch_add(count,std::memory_order_relaxed);
            if(count>postsample::kThreshold)
                postdata::Collect(store,stream,dispatcher,p,static_cast<unsigned>(ranges),count);
        }
        postDispatches.fetch_add(1,std::memory_order_relaxed);
        return nextContactDispatch(store,stream,dispatcher,extra);
    }
    const auto begin=Qpc();
    const bool previous=inContactDispatch;
    inContactDispatch=true;
    std::uintptr_t result=0;
    __try {
        result=nextContactDispatch(store,stream,dispatcher,extra);
    } __finally {
        inContactDispatch=previous;
    }
    ++trace->dispatches;
    trace->dispatch+=Qpc()-begin;
    return result;
}

std::uintptr_t __fastcall PostCollideSignalProbe(void* signal,void* world) {
    auto* const trace=activeContact;
    if(!trace)return nextContactSignal(signal,world);
    const auto begin=Qpc();
    const auto result=nextContactSignal(signal,world);
    trace->signal+=Qpc()-begin;
    return result;
}

std::uintptr_t __fastcall EventCommandProbe(void* dispatcher,void* command) {
    if(activeContact && inContactDispatch)++activeContact->commands[At<unsigned char>(command,3)];
    return nextEventCommand(dispatcher,command);
}

std::uintptr_t __fastcall EventListenerProbe(void* listener,void* input,void* event,const void* table) {
    const auto original=At<DispatchContactsFn>(table,0x18);
    auto* const trace=activeContact;
    if(!trace || !inContactDispatch)return original(listener,input,event,const_cast<void*>(table));
    const unsigned type=At<std::uint16_t>(event,4);
    const auto base=reinterpret_cast<std::uintptr_t>(image);
    auto address=reinterpret_cast<std::uintptr_t>(original)-base;
    // Common MemberSlot adapter: use the actual listener when its instructions prove the slot layout.
    constexpr unsigned char adapter[]={0x48,0x8B,0xC1,0x48,0x8B,0x49,0x10,0x48,0xFF,0x60,0x18};
    if(contactImageSize>=sizeof(adapter) && address<=contactImageSize-sizeof(adapter) &&
       edf::Matches(image,address,adapter,sizeof(adapter)))address=At<std::uintptr_t>(listener,0x18)-base;
    const auto callback=address<contactImageSize ? static_cast<unsigned>(address) : 0u;
    unsigned slot=0;
    for(;slot<trace->count;++slot) {
        const auto& item=trace->listeners[slot];
        if(item.type==type && item.callback==callback)break;
    }
    if(slot==kContactBuckets) {
        ++trace->dropped;
        return original(listener,input,event,const_cast<void*>(table));
    }
    auto& item=trace->listeners[slot];
    if(slot==trace->count){item.type=type;item.callback=callback;++trace->count;}
    ++item.calls;
    const auto begin=Qpc();
    const auto result=original(listener,input,event,const_cast<void*>(table));
    item.elapsed+=Qpc()-begin;
    return result;
}

bool InstallEventListenerProbe() noexcept {
    if(!edf::Matches(image,kEventListenerCall,kEventListenerSig,sizeof(kEventListenerSig)))return false;
    auto* const site=image+kEventListenerCall;
    // Recreate mov r8,rbp and mov rdx,r15, then tail-jump to the diagnostic wrapper.
    unsigned char bridge[]={0x4C,0x8B,0xC5,0x49,0x8B,0xD7,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto destination=reinterpret_cast<std::uintptr_t>(&EventListenerProbe);
    std::memcpy(bridge+8,&destination,sizeof(destination));
    auto* const relay=static_cast<unsigned char*>(edf::AllocateNearCode(site,bridge,sizeof(bridge)));
    if(!relay)return false;
    const auto delta=reinterpret_cast<std::intptr_t>(relay)-reinterpret_cast<std::intptr_t>(site+5);
    unsigned char code[]={0xE8,0,0,0,0,0x90,0x90,0x90,0x90,0x90};
    static_assert(sizeof(code)==sizeof(kEventListenerSig));
    if(delta>=INT32_MIN && delta<=INT32_MAX) {
        const auto rel=static_cast<std::int32_t>(delta);
        std::memcpy(code+1,&rel,sizeof(rel));
        if(edf::PatchCode(site,kEventListenerSig,code,sizeof(code)))return true;
    }
    VirtualFree(relay,0,MEM_RELEASE);
    return false;
}

void InstallContactTrace() noexcept {
    const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+At<LONG>(image,0x3C));
    contactImageSize=pe->OptionalHeader.SizeOfImage;
    const bool dispatch=Chain(kContactDispatchCall,kContactDispatch,reinterpret_cast<void*>(&ContactDispatchProbe),
                              reinterpret_cast<void**>(&nextContactDispatch));
    const bool signal=Chain(kPostCollideSignalCall,kPostCollideSignal,reinterpret_cast<void*>(&PostCollideSignalProbe),
                            reinterpret_cast<void**>(&nextContactSignal));
    const bool command=Chain(kEventCommandCall,kEventCommand,reinterpret_cast<void*>(&EventCommandProbe),
                             reinterpret_cast<void**>(&nextEventCommand));
    const bool listener=InstallEventListenerProbe();
    contactTrace=dispatch && signal && command && listener;
    Log("HOOK perf PostCollide dispatch=%d signal=%d command=%d listener=%d",dispatch,signal,command,listener);
}

void InstallCollideProbe() noexcept {
    const bool construct=Chain(kCollideConstructCall,kCollideConstruct,reinterpret_cast<void*>(&CollideConstructHook),
                              reinterpret_cast<void**>(&nextCollideConstruct));
    const bool sleep=Chain(kCollideSleepCall,kCollideSleep,reinterpret_cast<void*>(&CollideSleepHook),
                          reinterpret_cast<void**>(&nextCollideSleep));
    unsigned dispatch=0;
    for(const auto call:kCollideDispatchCalls)
        dispatch+=InstallIndirectProbe(call,kCollideDispatchSig,reinterpret_cast<void*>(&CollideDispatchHook));
    collideTiming=construct && sleep && dispatch==std::size(kCollideDispatchCalls);
    Log("HOOK perf Havok collide construct=%d dispatch=%u/%zu sleep=%d",construct,dispatch,std::size(kCollideDispatchCalls),sleep);
    if(collideTiming && Cfg().perfProbe>=2) {
        taskTraceStorage=new(std::nothrow) TaskTraceStorage{};
        taskTrace=taskTraceStorage &&
            InstallIndirectProbe(kModeZeroExecute,kTaskExecuteSig,reinterpret_cast<void*>(&TaskExecuteProbe));
        if(!taskTrace){delete taskTraceStorage;taskTraceStorage=nullptr;}
        Log("HOOK perf Havok collision tasks=%d (one graph sampled every 16 builds)",taskTrace);
        if(taskTrace) {
            unsigned solveSites=0;
            for(const auto call:kSolveDispatchCalls)
                solveSites+=InstallIndirectProbe(call,kCollideDispatchSig,reinterpret_cast<void*>(&CollideDispatchHook));
            Log("HOOK perf Havok solver dispatch=%u/%zu",solveSites,std::size(kSolveDispatchCalls));
            InstallContactTrace();
        }
    }
}

// --- The frame (game thread only) ---
// The CPU a frame had, Debug only (a HITCH row for a frame of kHitchMs and more): the game thread's own time, the
// whole process's, and the machine's busy / all (GetSystemTimes over every core; kernel includes idle), 100 ns units.
// They tell a hitch's three causes apart: the game thread computing (its CPU near the wall time), the process starved
// by other processes (the machine's cores busy, little of it the game's: 2026-12-01 live run 3, 12-38 s frames while
// other sessions built and ran tests, the game below normal), or waiting with the machine idle (the render thread,
// the driver, a lock, IO).
struct CpuMark { ULONGLONG thread,process,busy,all; };
ULONGLONG Ticks(const FILETIME& t) noexcept { return (static_cast<ULONGLONG>(t.dwHighDateTime)<<32)|t.dwLowDateTime; }
CpuMark CpuNow() noexcept {
    CpuMark m{};
    FILETIME created,exited,kernel,user,idle;
    if(GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))m.thread=Ticks(kernel)+Ticks(user);
    if(GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user))m.process=Ticks(kernel)+Ticks(user);
    if(GetSystemTimes(&idle,&kernel,&user)) {
        m.all=Ticks(kernel)+Ticks(user);
        m.busy=m.all-Ticks(idle);
    }
    return m;
}
constexpr double kHitchMs=1000.0;
unsigned cores=1;   // logical processors (Install)
// A/B only, at process startup. Neither affinity nor priority is changed.
// Stay out of multi-group and heterogeneous topologies.
pacing::CorePair preferred;
pacing::CorePair PreferredCores() noexcept {
    if(GetActiveProcessorGroupCount()!=1)return {};
    DWORD_PTR allowed=0,system=0;
    if(!GetProcessAffinityMask(GetCurrentProcess(),&allowed,&system))return {};
    using Info=SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX;
    alignas(Info) unsigned char bytes[8192];
    DWORD size=sizeof(bytes);
    if(!GetLogicalProcessorInformationEx(RelationProcessorCore,reinterpret_cast<Info*>(bytes),&size))return {};
    std::uint64_t masks[64]{};
    unsigned count=0;
    BYTE efficiency=0;
    for(DWORD pos=0;pos<size;) {
        const auto* info=reinterpret_cast<const Info*>(bytes+pos);
        constexpr size_t minimum=offsetof(Info,Processor)+sizeof(PROCESSOR_RELATIONSHIP);
        if(size-pos<minimum || info->Size<minimum || info->Size>size-pos || info->Relationship!=RelationProcessorCore ||
           info->Processor.GroupCount!=1 || info->Processor.GroupMask[0].Group || count>=std::size(masks))return {};
        if(count && efficiency!=info->Processor.EfficiencyClass)return {};
        efficiency=info->Processor.EfficiencyClass;
        masks[count++]=info->Processor.GroupMask[0].Mask;
        pos+=info->Size;
    }
    return pacing::ChooseCores(masks,count,allowed&system);
}
void Prefer(unsigned logical,const char* role) noexcept {
    static thread_local bool attempted=false;
    if(attempted)return;
    attempted=true;
    PROCESSOR_NUMBER number{},previous{};
    number.Number=static_cast<BYTE>(logical);
    if(SetThreadIdealProcessorEx(GetCurrentThread(),&number,&previous))
        Log("PERF CORE %s=%u previous=%u",role,logical,static_cast<unsigned>(previous.Number));
    else Log("PERF CORE no hint for %s",role);
}

struct Frame { LONGLONG begin,inputEnd,update,draw,resolve,fenceBegin,fence,present; const void* scene; std::uint32_t step; bool open; CpuMark cpu;
    std::uint64_t startCycles,preFenceCycles,viewCycles;
    LONGLONG viewTicks;
    LONGLONG phase[perfhud::kStepScopes]; };
Frame cur{};
// Keep deadline misses separate. Attribute a miss to the first boundary crossing
// the budget, not to the largest component (the render thread overlaps the step).
struct Deadline {
    unsigned frames=0,gameLate=0,fenceLate=0,tailLate=0;
    unsigned cpuFrames=0,cpuLate=0,viewFrames=0;
    double gameCpu=0,viewCpu=0,viewWall=0;
    work::Detail detail{};
    double ms=0,preFence=0,fence=0,tail=0,app=0,draw=0,step=0,phase[perfhud::kStepScopes]{};
};
Deadline deadlines[2][2]{};
// Count exact thresholds before histogram rounding. Separate presentation-only
// frames from frames that ran simulation, including catch-up and long stalls.
struct FrameBudget {
    unsigned bins[1001]{},late=0,frames=0;
    unsigned late170=0,stepped=0,lateStepped=0,catchUp=0;
    unsigned late160=0,lateStepped160=0,gameLate160=0,fenceLate160=0,tailLate160=0;
    timing::Tick elapsedTicks=0,steppedTicks=0,worstTicks=0;
    std::uint64_t simulationSteps=0;
    double worst=0,elapsedMs=0,stepFrameMs=0;
    void Add(double ms,std::uint32_t steps,timing::Tick ticks,bool missed160) noexcept {
        ++frames;
        elapsedTicks+=ticks;
        if(ticks>worstTicks)worstTicks=ticks;
        simulationSteps+=steps;
        if(steps)steppedTicks+=ticks;
        if(missed160){++late160;if(steps)++lateStepped160;}
        elapsedMs+=ms;
        if(steps){++stepped;stepFrameMs+=ms;}
        if(steps>1)++catchUp;
        if(ms>1000.0/170.0){++late170;if(steps)++lateStepped;}
        if(ms>worst)worst=ms;
        if(ms>1000.0/90.0)++late;
        ++bins[ms>=100.0 ? 1000u : ms>0 ? static_cast<unsigned>(ms*10.0) : 0u];
    }
    double Percentile(unsigned count,unsigned p) const noexcept {
        unsigned total=0;
        for(unsigned i=0;i<1000;++i) {
            total+=bins[i];
            if(total*100>=count*p)return (i+1)*.1;
        }
        return 100.;
    }
} frameBudget;
std::uint64_t budgetPeriod=0;
struct Base { unsigned frames,steps,over20,over33,slowLines,slowDropped; double sum,worst; } base{};
struct Split { unsigned frames,noStep; double input,app,draw,resolve,steps,stepCount,fence,present,tail,without; } parts{};
// The current frame and the historical two-frames-back proxy. A render-only
// frame need not have stepped a scene; this is not a tracked pose timestamp.
LONGLONG inputs[3]={};

// The render thread's Present pairs with the frame whose Present command was queued: a single-producer ring.
struct Queued { LONGLONG own,stepped; };
constexpr unsigned kRing=64;
Queued ring[kRing];
std::atomic<unsigned> ringHead{0},ringTail{0};

timing::Tick presentHz=0;
timing::Inbox presentInbox;
timing::Window presentWindow;
std::unique_ptr<timing::Histograms> latency;
// What the draw submits count (whichever thread they run on): relaxed atomics, taken each period.
std::atomic<unsigned> submits[kPasses]={},meshes{0};
// The occlusion query reads (calls, not in yet, the waiting ones and their time) and the skin palettes (calls, time).
std::atomic<unsigned> queries{0},queriesPending{0},queryWaits{0},palettes{0};
std::atomic<long long> queryTicks{0},queryWaitTicks{0},queryWorst{0},paletteTicks{0};
// Umbra's found objects (command 3): the batches and the objects in them, by the commander's view (0, 1, other).
std::atomic<unsigned> collects{0};
std::atomic<unsigned long long> visible[3]={};
// The skinned instances a frame: the distinct poses (the palette's r8) a frame anchor's generation saw, in an
// open-addressed table of (generation << 48 | pointer): a slot of an older generation is free, so a frame starts empty
// without clearing it. A pose past the probe limit counts as new (an over-count, at most the probe misses).
constexpr unsigned kSkinSlots=1u<<14,kSkinProbe=64;
std::atomic<unsigned long long> skinSlots[kSkinSlots]={};
std::atomic<unsigned> skinGen{1},skinned{0};

void Max(std::atomic<long long>& m,long long v) noexcept {
    long long was=m.load(std::memory_order_relaxed);
    while(v>was && !m.compare_exchange_weak(was,v,std::memory_order_relaxed)){}
}

std::uint32_t CloseFrame(LONGLONG now) noexcept {   // the steps the frame took
    const double ms=static_cast<double>(now-cur.begin)*tickMs;
    const SceneStep s=SceneStepNow();
    const std::uint32_t steps=s.scene && s.scene==cur.scene ? s.count-cur.step : 0u;
    const bool missed160=timing::Over160(now-cur.begin,presentHz);
    frameBudget.Add(ms,steps,now-cur.begin,missed160);
    if(ms<1000.0) {
        ++base.frames;base.steps+=steps;base.sum+=ms;base.over20+=ms>kLateMs;base.over33+=ms>kSlowMs;
        if(ms>base.worst)base.worst=ms;
    }
    const bool whole=split && cur.fenceBegin && cur.update;
    double app=0.0,stepMs=0.0,tail=0.0,fence=0.0,draw=0.0;
    if(whole) {
        if(missed160) {
            const auto before=cur.fenceBegin-cur.begin;
            if(timing::Over160(before,presentHz))++frameBudget.gameLate160;
            else if(timing::Over160(before+cur.fence,presentHz))++frameBudget.fenceLate160;
            else ++frameBudget.tailLate160;
        }
        draw=static_cast<double>(cur.draw)*tickMs;
        stepMs=static_cast<double>(cur.update-cur.draw)*tickMs;
        app=static_cast<double>(cur.fenceBegin-cur.inputEnd-cur.update)*tickMs;
        fence=static_cast<double>(cur.fence)*tickMs;
        const double input=static_cast<double>(cur.inputEnd-cur.begin)*tickMs,present=static_cast<double>(cur.present)*tickMs;
        tail=static_cast<double>(now-cur.fenceBegin-cur.fence-cur.present)*tickMs;
        if(Cfg().perfCombat) {
            constexpr double budget=1000.0/170.0;
            const double before=static_cast<double>(cur.fenceBegin-cur.begin)*tickMs;
            auto& row=deadlines[steps!=0][ms>budget];
            ++row.frames;
            row.ms+=ms;row.preFence+=before;row.fence+=fence;row.tail+=tail+present;
            row.app+=app+input;row.draw+=draw;row.step+=stepMs;
            const auto& cost=work::detail;
            row.detail.bullets+=cost.bullets;
            row.detail.watch+=cost.watch;
            row.detail.modules+=cost.modules;
            row.detail.animation+=cost.animation;
            row.detail.scene+=cost.scene;
            row.detail.report+=cost.report;
            if(cyclesPerMs>0. && cur.preFenceCycles) {
                const double cpu=static_cast<double>(cur.preFenceCycles)/cyclesPerMs;
                ++row.cpuFrames;
                row.gameCpu+=cpu;
                if(cpu>budget)++row.cpuLate;
            }
            if(cyclesPerMs>0. && cur.viewCycles && cur.viewTicks>0) {
                ++row.viewFrames;
                row.viewCpu+=static_cast<double>(cur.viewCycles)/cyclesPerMs;
                row.viewWall+=cur.viewTicks*tickMs;
            }
            for(unsigned i=0;i<perfhud::kStepScopes;++i)row.phase[i]+=cur.phase[i]*tickMs;
            if(ms>budget) {
                if(before>budget)++row.gameLate;
                else if(before+fence>budget)++row.fenceLate;
                else ++row.tailLate;
            }
        }
        if(ms<1000.0) {
            ++parts.frames;parts.noStep+=steps==0;parts.input+=input;parts.app+=app;parts.draw+=draw;
            parts.resolve+=static_cast<double>(cur.resolve)*tickMs;parts.steps+=stepMs;parts.stepCount+=steps;
            parts.fence+=fence;parts.present+=present;parts.tail+=tail;parts.without+=input+app+draw+fence+present;
        }
    }
    if(ms>kSlowMs && Cfg().debug) {
        if(base.slowLines>=kSlowLinesMax)++base.slowDropped;
        else if(whole) {
            ++base.slowLines;
            Log("SLOW FRAME %lld %lld %.1f ms, %u steps: app %.1f, draw %.1f, steps %.1f, fence %.1f, tail %.1f",cur.begin,now,
                ms,steps,app,draw,stepMs,fence,tail);
        } else {
            ++base.slowLines;
            Log("SLOW FRAME %lld %lld %.1f ms, %u steps",cur.begin,now,ms,steps);
        }
    }
    if(ms>=kHitchMs && Cfg().debug && cur.cpu.all) {   // not capped: a period of 5 s holds at most 5
        const CpuMark e=CpuNow();
        const double wall=ms*1e4;   // 100 ns units
        const double all=static_cast<double>(e.all-cur.cpu.all);
        Log("HITCH %lld %lld %.1f ms, %u steps: game thread cpu %.1f ms, game process %.2f cores, machine %.2f of %u cores busy",
            cur.begin,now,ms,steps,static_cast<double>(e.thread-cur.cpu.thread)/1e4,
            static_cast<double>(e.process-cur.cpu.process)/wall,
            all>0.0 ? static_cast<double>(e.busy-cur.cpu.busy)/all*cores : 0.0,cores);
    }
    return steps;
}

void TryPresentHook() noexcept;

// DevFrameCap (with Debug): the main loop held to at most this many frames a second at its input sample (once a
// frame, before the frame's steps: the game's fixed step then runs two steps a frame at 30, the game's speed kept; a
// per-step wait would slow the steps and the loop would make up with more of them), a high resolution waitable timer,
// so a run that is not about the frame rate does not drive the GPU flat out.
void CapFrameRate(int cap) noexcept {
    static HANDLE timer=nullptr;
    static LARGE_INTEGER last{},freq{};
    if(cap<=0){last.QuadPart=0;return;}
    if(!freq.QuadPart)QueryPerformanceFrequency(&freq);
    if(!timer)timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
    LARGE_INTEGER now;QueryPerformanceCounter(&now);
    const LONGLONG period=freq.QuadPart/cap;
    if(last.QuadPart && now.QuadPart-last.QuadPart<period) {
        const LONGLONG wait=period-(now.QuadPart-last.QuadPart);
        LARGE_INTEGER due;due.QuadPart=-(wait*10000000LL/freq.QuadPart);   // 100 ns units, relative
        if(timer && due.QuadPart<0 && SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE))WaitForSingleObject(timer,100);
        QueryPerformanceCounter(&now);
    }
    last=now;
}

void __fastcall InputHook(void* input) {
    if(preferred.valid())Prefer(preferred.game,"game");
    CapFrameRate(Cfg().debug ? Cfg().devFrameCap : 0);   // the anchor is in for the panel too: the cap stays Debug's
    const LONGLONG now=Qpc();
    const auto cycles=cyclesPerMs>0. && Cfg().perfCombat ? threadcpu::Cycles() : 0;
    perfprobe::work::gameThread=true;
    gameThread.store(GetCurrentThreadId(),std::memory_order_relaxed);
    // The scene can end without another physics step. The traversal stamp
    // expires on both scene release and mission reset, but not during pause.
    if(primerwatchdata::histories.Pending() &&
       primerwatchdata::histories.Expired(Cfg().debug && Cfg().perfCombat,stepfresh::Now()))
        primerwatchdata::Reset();
    perfhud::FrameMarked(now);
    BulletBlocksFrame();
    unsigned stepped=0;
    if(cur.open)stepped=CloseFrame(now);
    if(perfstandard::on)perfstandard::Frame(stepped);
    const SceneStep s=SceneStepNow();
    cur=Frame{};cur.begin=now;cur.scene=s.scene;cur.step=s.count;cur.open=true;
    cur.startCycles=cycles;
    if(Cfg().perfCombat)work::detail={};
    if(Cfg().debug)cur.cpu=CpuNow();
    inputs[2]=inputs[1];inputs[1]=inputs[0];inputs[0]=now;
    {   // a new frame's skinned instances (generation 0 is the empty slot's)
        unsigned g=(skinGen.load(std::memory_order_relaxed)+1)&0xFFFF;
        skinGen.store(g ? g : 1,std::memory_order_relaxed);
    }
    nextInput(input);
    cur.inputEnd=Qpc();
    if(split)presentInbox.Drain(presentWindow,latency.get(),presentHz);
    if(split && !presentTried)TryPresentHook();
}
void __fastcall UpdateHook(void* system,float dt,std::uint32_t steps) {
    if(perfstandard::on)perfstandard::UpdateBegin();
    const LONGLONG t=Qpc();
    nextUpdate(system,dt,steps);
    cur.update+=Qpc()-t;
    if(perfstandard::on)perfstandard::UpdateEnd();
}
void __fastcall DrawHook(void* system,std::uint8_t a,std::uint8_t b) {
    if(perfstandard::on)perfstandard::DrawBegin();
    const LONGLONG t=Qpc();
    nextDraw(system,a,b);
    cur.draw+=Qpc()-t;
    if(perfstandard::on)perfstandard::DrawEnd();
}
void* __fastcall ResolveHook(void* a,void* b,void* c,void* d) {
    const LONGLONG t=Qpc();
    void* const r=nextResolve(a,b,c,d);
    cur.resolve+=Qpc()-t;
    return r;
}
// One producer (render thread), sampled by the game thread. Keep one
// atomic sample per command type so a report cannot split time from
// count. Low 24 bits: reads, high 40: QPC ticks. No resource retained.
struct CommandSample {
    std::atomic<std::uintptr_t> fn{0};
    std::atomic<std::uint64_t> cost{0};
};
constexpr unsigned kCommandSlots=128;
constexpr std::uint64_t kCostUnit=1ull<<24;
CommandSample commandCosts[kCommandSlots]{};
std::atomic<LONGLONG> readerTicks{};
std::atomic<unsigned> readerDrops{};
using ReadCommandFn=void*(*)(void*,int);
void* ReadCommand(void* reader,int count) noexcept {
    thread_local CommandSample* previous=nullptr;
    thread_local LONGLONG began=0;
    const auto end=Qpc();
    if(previous)previous->cost.fetch_add(static_cast<std::uint64_t>(end-began)*kCostUnit+1,std::memory_order_relaxed);
    previous=nullptr;
    const auto read=Qpc();
    auto* slot=reinterpret_cast<ReadCommandFn>(image+kCommandRead)(reader,count);
    readerTicks.fetch_add(Qpc()-read,std::memory_order_relaxed);
    // The reader has not advanced yet. The slot belongs to this consumer.
    std::uintptr_t fn=0;
    std::memcpy(&fn,slot,sizeof(fn));
    if(fn) {
        unsigned at=static_cast<unsigned>((fn>>4)*2654435761u)&(kCommandSlots-1);
        for(unsigned i=0;i<kCommandSlots;++i,at=(at+1)&(kCommandSlots-1)) {
            auto& entry=commandCosts[at];
            const auto saved=entry.fn.load(std::memory_order_relaxed);
            if(saved && saved!=fn)continue;
            if(!saved)entry.fn.store(fn,std::memory_order_relaxed);
            previous=&entry;
            break;
        }
        if(!previous)readerDrops.fetch_add(1,std::memory_order_relaxed);
        began=Qpc();
    }
    return slot;
}
void ReportCommands(unsigned frames) noexcept {
    struct Row { std::uintptr_t fn;std::uint64_t cost; };
    Row top[8]{};
    std::uint64_t total=0;
    for(auto& e:commandCosts) {
        const auto cost=e.cost.exchange(0,std::memory_order_relaxed);
        if(!cost)continue;
        total+=cost;
        Row row{e.fn.load(std::memory_order_relaxed),cost};
        for(auto& best:top)if(best.cost<row.cost){const auto old=best;best=row;row=old;}
    }
    const auto reads=readerTicks.exchange(0,std::memory_order_relaxed);
    const auto lost=readerDrops.exchange(0,std::memory_order_relaxed);
    const auto flush=TakeWorldFlushStats();
    if(flush.views)Log("PERF FLUSH views=%llu requested=%llu submitted=%llu queries=%llu",
        flush.views,flush.requests,flush.submits,flush.queries);
    if(!total && !lost)return;
    const double scale=tickMs/(frames ? frames : 1u);
    Log("PERF REPLAY frames=%u commands=%llu active=%.4f read=%.4f dropped=%u",frames,total%kCostUnit,
        static_cast<double>(total/kCostUnit)*scale,static_cast<double>(reads)*scale,lost);
    for(const auto& row:top)if(row.cost)
        Log("PERF COMMAND rva=%llX calls=%llu ms=%.4f",row.fn-reinterpret_cast<std::uintptr_t>(image),
            row.cost%kCostUnit,static_cast<double>(row.cost/kCostUnit)*scale);
}

void* __fastcall FenceHook(void* a,void* b,void* c,void* d) {
    if(perfstandard::on)perfstandard::Fence();
    if(!cur.fenceBegin && cur.startCycles) {
        const auto cycles=threadcpu::Cycles();
        if(cycles>cur.startCycles)cur.preFenceCycles=cycles-cur.startCycles;
    }
    const LONGLONG t=Qpc();
    void* const r=nextFence(a,b,c,d);
    if(!cur.fenceBegin)cur.fenceBegin=t;
    cur.fence+=Qpc()-t;
    if(Cfg().perfCombat) {
        cur.viewCycles+=work::views.cycles.exchange(0,std::memory_order_relaxed);
        cur.viewTicks+=work::views.ticks.exchange(0,std::memory_order_relaxed);
    }
    return r;
}
void* __fastcall PresentCmdHook(void* a,void* b,void* c,void* d) {
    const LONGLONG t=Qpc();
    // queued before the command: the render thread may run it at once
    const unsigned head=ringHead.load(std::memory_order_relaxed);
    if(head-ringTail.load(std::memory_order_acquire)<kRing) {
        ring[head%kRing]=Queued{inputs[0],inputs[2]};
        ringHead.store(head+1,std::memory_order_release);
    }
    void* const r=nextPresentCmd(a,b,c,d);
    cur.present+=Qpc()-t;
    return r;
}
void __fastcall SubmitHook(unsigned i,void* system,void* object,int pass) {
    submits[pass>=0 && pass<static_cast<int>(kPasses)-1 ? pass : kPasses-1].fetch_add(1,std::memory_order_relaxed);
    nextSubmit[i](system,object,pass);
}
template<unsigned I> void __fastcall SubmitAt(void* system,void* object,int pass) { SubmitHook(I,system,object,pass); }
template<unsigned I> void __fastcall MeshAt(void* mesh,void* ctx,int pass,std::uint8_t flag,void* cache) {
    meshes.fetch_add(1,std::memory_order_relaxed);
    nextMesh[I](mesh,ctx,pass,flag,cache);
}

bool __fastcall QueryHook(void* renderer,void* query,void* c,void* result,std::uint8_t wait) {
    const LONGLONG t=Qpc();
    const bool in=nextQuery(renderer,query,c,result,wait);
    const LONGLONG d=Qpc()-t;
    queries.fetch_add(1,std::memory_order_relaxed);
    if(!in)queriesPending.fetch_add(1,std::memory_order_relaxed);
    queryTicks.fetch_add(d,std::memory_order_relaxed);Max(queryWorst,d);
    if(wait){queryWaits.fetch_add(1,std::memory_order_relaxed);queryWaitTicks.fetch_add(d,std::memory_order_relaxed);}
    return in;
}
void CountSkinned(const void* pose) noexcept {
    if(!pose)return;
    const unsigned long long ptr=reinterpret_cast<std::uintptr_t>(pose)&0xFFFFFFFFFFFFull;
    const unsigned long long gen=skinGen.load(std::memory_order_relaxed);
    const unsigned long long key=gen<<48|ptr;
    unsigned at=static_cast<unsigned>((ptr>>4)*0x9E3779B1u)&(kSkinSlots-1);
    for(unsigned k=0;k<kSkinProbe;++k,at=(at+1)&(kSkinSlots-1)) {
        unsigned long long v=skinSlots[at].load(std::memory_order_relaxed);
        for(;;) {
            if(v==key)return;                    // seen this frame
            if(v>>48==gen)break;                 // another pose's this frame: the next slot
            if(skinSlots[at].compare_exchange_weak(v,key,std::memory_order_relaxed)) {
                skinned.fetch_add(1,std::memory_order_relaxed);
                return;
            }
        }
    }
    skinned.fetch_add(1,std::memory_order_relaxed);
}
void* __fastcall PaletteHook(void* a,void* b,void* c,void* d) {
    CountSkinned(c);
    const LONGLONG t=Qpc();
    void* const r=nextPalette(a,b,c,d);
    paletteTicks.fetch_add(Qpc()-t,std::memory_order_relaxed);
    palettes.fetch_add(1,std::memory_order_relaxed);
    return r;
}
int __fastcall DataCountHook(const void* commander) {
    const int n=nextDataCount(commander);
    const std::uint32_t view=*reinterpret_cast<const std::uint32_t*>(static_cast<const unsigned char*>(commander)+
                                                                       kCommanderView);
    collects.fetch_add(1,std::memory_order_relaxed);
    if(n>0)visible[view<2 ? view : 2].fetch_add(static_cast<unsigned>(n),std::memory_order_relaxed);
    return n;
}

// --- The render thread's Present ---
// Sample the process budget of the presenting adapter; its advertised
// dedicated capacity cannot show whether a mission released its resources.
// Never retain a device reference across a scene change or shutdown.
void SampleVideoMemory(IDXGISwapChain* chain) noexcept {
    static thread_local ULONGLONG next=0;
    const auto now=GetTickCount64();
    if(now<next)return;
    next=now+5000;
    IDXGIDevice* device=nullptr;
    if(!chain || FAILED(chain->GetDevice(IID_PPV_ARGS(&device))) || !device)return;
    IDXGIAdapter* adapterBase=nullptr;
    const auto found=device->GetAdapter(&adapterBase);
    device->Release();
    if(FAILED(found) || !adapterBase)return;
    IDXGIAdapter3* adapter=nullptr;
    const auto result=adapterBase->QueryInterface(IID_PPV_ARGS(&adapter));
    adapterBase->Release();
    if(FAILED(result) || !adapter)return;
    DXGI_QUERY_VIDEO_MEMORY_INFO local{},shared{};
    if(SUCCEEDED(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&local)) &&
       SUCCEEDED(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL,&shared)))
        Log("PERF VIDEO usage=%llu budget=%llu nonlocal=%llu nonlocal_budget=%llu",
            local.CurrentUsage,local.Budget,shared.CurrentUsage,shared.Budget);
    adapter->Release();
}
HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* chain,UINT sync,UINT flags) {
    SampleVideoMemory(chain);
    if(preferred.valid())Prefer(preferred.render,"render");
    const LONGLONG t=Qpc();
    const HRESULT hr=nextPresent(chain,sync,flags);
    const LONGLONG done=Qpc();
    Queued q{};
    const unsigned tail=ringTail.load(std::memory_order_relaxed);
    if(tail!=ringHead.load(std::memory_order_acquire)) {
        q=ring[tail%kRing];
        ringTail.store(tail+1,std::memory_order_release);
    }
    presentInbox.Push(t,done,q.own,q.stepped);
    if(perfstandard::on)perfstandard::Presented();
    return hr;
}

// The swap chain as the renderer holds it, checked to be one (its own QueryInterface), or null.
IDXGISwapChain* SwapChain() noexcept {
    __try {
        void* const p=At<void*>(image,kRenderer+kSwapChain);
        if(!p || !Readable(p,8))return nullptr;
        void** const vt=*static_cast<void***>(p);
        if(!Readable(vt,(kPresentSlot+1)*sizeof(void*)))return nullptr;
        void* q=nullptr;
        if(FAILED(static_cast<IUnknown*>(p)->QueryInterface(__uuidof(IDXGISwapChain),&q)) || !q)return nullptr;
        static_cast<IUnknown*>(q)->Release();
        return q==p ? static_cast<IDXGISwapChain*>(p) : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}

// Once, with the swap chain made: the adapter and the swap chain as created (gpu-2), and the Present hooked.
void TryPresentHook() noexcept {
    IDXGISwapChain* const chain=SwapChain();
    if(!chain)return;
    presentTried=true;
    DXGI_SWAP_CHAIN_DESC d{};
    if(SUCCEEDED(chain->GetDesc(&d)))
        Log("PERF RENDER swap chain %ux%u %u/%u Hz, %u buffer(s), swap effect %d, flags 0x%X, windowed %d, samples %u",d.BufferDesc.Width,
            d.BufferDesc.Height,d.BufferDesc.RefreshRate.Numerator,d.BufferDesc.RefreshRate.Denominator,d.BufferCount,
            static_cast<int>(d.SwapEffect),d.Flags,static_cast<int>(d.Windowed),d.SampleDesc.Count);
    IDXGIDevice* device=nullptr;
    if(SUCCEEDED(chain->GetDevice(__uuidof(IDXGIDevice),reinterpret_cast<void**>(&device))) && device) {
        IDXGIAdapter* adapter=nullptr;
        DXGI_ADAPTER_DESC a{};
        if(SUCCEEDED(device->GetAdapter(&adapter)) && adapter && SUCCEEDED(adapter->GetDesc(&a)))
            Log("PERF RENDER adapter %ls, %llu MB video memory",a.Description,
                static_cast<unsigned long long>(a.DedicatedVideoMemory>>20));
        if(adapter)adapter->Release();
        device->Release();
    }
    void** const slot=*reinterpret_cast<void***>(chain)+kPresentSlot;
    // nextPresent is written before the slot: the render thread may present at once
    const bool ok=edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&PresentHook),reinterpret_cast<void**>(&nextPresent));
    Log("HOOK perf present=%d (the render thread's Present, input to Present)",ok);
}

// "<key> <msgs>/<bytes> B" for each row used, zeroed (the keys stay: a channel keeps its row).
int NetRows(netcount::Row* rows,const char* keyFormat,char* out,std::size_t size) noexcept {
    int n=0;
    for(unsigned i=0;i<netcount::kRows;++i) {
        const unsigned long long k=rows[i].key.load(std::memory_order_relaxed);
        const unsigned m=rows[i].msgs.exchange(0,std::memory_order_relaxed);
        const unsigned long long b=rows[i].bytes.exchange(0,std::memory_order_relaxed);
        if(!k || !m || static_cast<std::size_t>(n)>=size)continue;
        char key[24];std::snprintf(key,sizeof(key),keyFormat,static_cast<unsigned>(k-1));
        const int w=std::snprintf(out+n,size-n,"%s%s %u/%llu B",n ? ", " : "",key,m,b);
        if(w>0)n+=w;
    }
    return n;
}
}  // namespace

void ObserveKeyframedRoot(const unsigned char* container,bool vehicle) noexcept {
    if(havokSplit && longThreshold && GetCurrentThreadId()==gameThread.load(std::memory_order_relaxed) &&
       Cfg().debug && Cfg().perfCombat)primerwatchdata::approach::Register(container,vehicle);
}
void FollowPrimerDeath(unsigned owner,float mark,const unsigned (&ids)[primerwatch::kBodies]) noexcept {
    if(!havokSplit || !longThreshold || GetCurrentThreadId()!=gameThread.load(std::memory_order_relaxed) ||
       !Cfg().debug || !Cfg().perfCombat)return;
    primerwatchdata::Begin(owner,mark,ids);
}

// Enable only with both ends of the input phase installed. Multiple
// steps in one presentation have separate input and physics phases.
bool inputScopes=false,inputPrefetch=false;

// A profile scope's end (perf_hud.h): the stock end writes +0x18, then the scope (the caller's stack object) is read.
template<unsigned I> void* __fastcall ScopeEndAt(void* scope) {
    void* const r=nextScopeEnd[I](scope);
    const auto* const p=static_cast<const unsigned char*>(scope);
    long long begin=0,end=0;
    std::memcpy(&begin,p+0x10,sizeof(begin));std::memcpy(&end,p+0x18,sizeof(end));
    perfhud::ScopeEnded(I,end-begin);
    if constexpr(I<perfhud::kStepScopes) {
        cur.phase[I]+=end-begin;
        if(perfstandard::on)perfstandard::PhaseEnd(I);
    }
    if constexpr(I==perfhud::kAi)stepab::Mark(stepab::Window::ai);
    if constexpr(I==perfhud::kPre)stepab::Mark(stepab::Window::slot4);
    if constexpr(I==perfhud::kHavok)stepab::Mark(stepab::Window::physics);
    if constexpr(I==perfhud::kCamera)stepab::End();
    // These boundaries are active with and without diagnostic logging.
    // No frame or step waits for the speculative OS query.
    if constexpr(I==perfhud::kSafe || I==perfhud::kRender)edf::FinishStepPrefetch();
    if constexpr(I==perfhud::kAi) {
        if(inputScopes && !inputPrefetch && Cfg().objectUpdateMT && Cfg().havokMultithread && ObjectUpdateWorkersReady())
            inputPrefetch=edf::BeginInputPrefetch();
    }
    if constexpr(I==perfhud::kPre) {
        if(inputPrefetch)edf::EndInputPrefetch();
        inputPrefetch=false;
    }
    return r;
}
// The performance panel's scopes and the frame anchor, whatever Debug says (PerfHud is read live): all of them or the
// panel has nothing.
bool InstallScopes() noexcept {
    // each hook's next is the global it calls through, written by Chain before the site is
    const bool anchor=Chain(kInputCall,kInput,reinterpret_cast<void*>(&InputHook),reinterpret_cast<void**>(&nextInput));
    void* const hooks[]={reinterpret_cast<void*>(&ScopeEndAt<0>),reinterpret_cast<void*>(&ScopeEndAt<1>),
                         reinterpret_cast<void*>(&ScopeEndAt<2>),reinterpret_cast<void*>(&ScopeEndAt<3>),
                         reinterpret_cast<void*>(&ScopeEndAt<4>),reinterpret_cast<void*>(&ScopeEndAt<5>),
                         reinterpret_cast<void*>(&ScopeEndAt<6>)};
    static_assert(std::size(hooks)==std::size(kScopeEndCalls));
    unsigned n=0;
    for(unsigned i=0;i<std::size(kScopeEndCalls);++i)
        n+=Chain(kScopeEndCalls[i],kScopeEnd,hooks[i],reinterpret_cast<void**>(&nextScopeEnd[i]));
    inputScopes=anchor && n==std::size(kScopeEndCalls);
    perfhud::ScopesChained(inputScopes);
    Log("HOOK perf frame=%d scopes=%u/%zu (the performance panel, PerfHud: frames at the main loop's input sample, the "
        "step's phases, the render recording's parts)",anchor,n,std::size(kScopeEndCalls));
    return anchor;
}

void Install() noexcept {
    LARGE_INTEGER hz;QueryPerformanceFrequency(&hz);
    presentHz=hz.QuadPart;
    tickMs=1000.0/static_cast<double>(hz.QuadPart);
    {SYSTEM_INFO si{};GetSystemInfo(&si);cores=si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1u;}
    if(Cfg().debug && Cfg().perfCombat && Cfg().perfPreferCores)preferred=PreferredCores();
    const bool anchor=InstallScopes();
    anchored=anchor;
    if(!Cfg().debug)return;
    Log("PERF QPC %lld Hz; frame anchor %d (the main loop's input sample: frame times, steps a frame, SLOW FRAME)",
        hz.QuadPart,anchor);
    if(!anchor || (!Cfg().perfProbe && !Cfg().perfCombat))return;
    if(Cfg().perfCombat)cyclesPerMs=threadcpu::Rate()*1000.;
    // The frame split: all or none (a frame's parts must add up).
    const bool whole=Chain(kUpdateCall,kUpdate,reinterpret_cast<void*>(&UpdateHook),reinterpret_cast<void**>(&nextUpdate)) &&
        Chain(kDrawCall,kDraw,reinterpret_cast<void*>(&DrawHook),reinterpret_cast<void**>(&nextDraw)) &&
        Chain(kResolveCall,kResolve,reinterpret_cast<void*>(&ResolveHook),reinterpret_cast<void**>(&nextResolve)) &&
        Chain(kFenceCall,kFence,reinterpret_cast<void*>(&FenceHook),reinterpret_cast<void**>(&nextFence)) &&
        Chain(kPresentCall,kPresentCmd,reinterpret_cast<void*>(&PresentCmdHook),reinterpret_cast<void**>(&nextPresentCmd));
    split=whole;
    if(split)latency.reset(new(std::nothrow) timing::Histograms);
    // These are two graph calls per step, not per-contact instrumentation.
    // Keep the phase split in combat-only mode, otherwise a single 500 ms
    // frame cannot be attributed without first reproducing it under a heavier probe.
    const bool build=Chain(kHavokBuildCall,kHavokBuild,reinterpret_cast<void*>(&HavokBuildHook),reinterpret_cast<void**>(&nextHavokBuild));
    const bool finish=Chain(kHavokFinishCall,kHavokFinish,reinterpret_cast<void*>(&HavokFinishHook),reinterpret_cast<void**>(&nextHavokFinish));
    havokTiming=build && finish;
    if(havokTiming) {
        const bool before=Chain(kHavokBeforeCall,kHavokStep,reinterpret_cast<void*>(&HavokStepHook<0>),
                                reinterpret_cast<void**>(&nextHavokStep[0]));
        const bool after=Chain(kHavokAfterCall,kHavokStep,reinterpret_cast<void*>(&HavokStepHook<1>),
                               reinterpret_cast<void**>(&nextHavokStep[1]));
        havokSplit=before && after;
        if(havokSplit && Cfg().perfProbe)InstallCollideProbe();
        if(havokSplit && Cfg().perfCombat && Cfg().perfProbe<2) {
            const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+At<LONG>(image,0x3C));
            contactImageSize=pe->OptionalHeader.SizeOfImage;
            longThreshold=hz.QuadPart/500;  // 2 ms
            const bool tasks=InstallIndirectProbe(kModeZeroExecute,kTaskExecuteSig,reinterpret_cast<void*>(&TimedTask));
            if(!tasks)longThreshold=0;
            constexpr unsigned char ranges[]={0x45,0x39,0xBC,0x24,0x28,0x05,0x00,0x00};
            constexpr unsigned char rangeData[]={0x4D,0x8B,0x84,0x24,0x20,0x05,0x00,0x00,0x4C,0x03,0xC3,0x45,0x39,0x78,0x0C};
            constexpr unsigned char stride[]={0xFF,0xC7,0x48,0x83,0xC3,0x20};
            const bool contacts=edf::Matches(image,0xE78292,ranges,sizeof ranges) &&
                edf::Matches(image,0xE782B0,rangeData,sizeof rangeData) && edf::Matches(image,0xE78301,stride,sizeof stride) &&
                Chain(kContactDispatchCall,kContactDispatch,reinterpret_cast<void*>(&ContactDispatchProbe),
                      reinterpret_cast<void**>(&nextContactDispatch));
            constexpr unsigned char indexArg[]={0x48,0x03,0xF6,0x8B,0x54,0xF0,0x20};
            constexpr unsigned char velocity[]={0x49,0x8B,0x47,8,0x4C,0x8B,0xA8,0x78,1,0,0,0x4C,3,0xEE};
            constexpr unsigned char firstBody[]={0x41,0x8B,0x7D,0x48};
            const bool moving=tasks && At<void*>(image,kFullCastTable+0x10)==image+kFullCastProcess &&
                edf::Matches(image,0xE81F26,indexArg,sizeof indexArg) && edf::Matches(image,0xEC1759,velocity,sizeof velocity) &&
                edf::Matches(image,0xEC1D90,firstBody,sizeof firstBody) &&
                Chain(kMotionCall,kMotionProcess,reinterpret_cast<void*>(&MotionHook),reinterpret_cast<void**>(&nextMotion));
            const bool iterationProbe=moving && InstallMotionExit();
            postedCounted=contacts && longThreshold!=0;
            if(Cfg().perfProbe==1)perfwake::Install(contactImageSize);
            Log("HOOK perf physics outliers tasks=%d post_commands=%d motions=%d iterations=%d",tasks,contacts,moving,iterationProbe);
        }
        Log("HOOK perf Havok build=%d finish=%d before=%d after=%d",build,finish,before,after);
    } else {
        Log("HOOK perf Havok build=%d finish=%d",build,finish);
    }
    if(!Cfg().perfProbe) {
        Log("HOOK perf split=%d (combat timing only)",whole);
        return;
    }
    // a site chained before one failed stays chained: its hook only times and calls through
    void* const submitHooks[]={reinterpret_cast<void*>(&SubmitAt<0>),reinterpret_cast<void*>(&SubmitAt<1>),
                               reinterpret_cast<void*>(&SubmitAt<2>),reinterpret_cast<void*>(&SubmitAt<3>),
                               reinterpret_cast<void*>(&SubmitAt<4>)};
    static_assert(std::size(submitHooks)==std::size(kSubmitCalls));
    unsigned subs=0,mesh=0;
    for(unsigned i=0;i<std::size(kSubmitCalls);++i) {
        subs+=Chain(kSubmitCalls[i],kSubmit,submitHooks[i],reinterpret_cast<void**>(&nextSubmit[i]));
    }
    void* const meshHooks[]={reinterpret_cast<void*>(&MeshAt<0>),reinterpret_cast<void*>(&MeshAt<1>)};
    static_assert(std::size(meshHooks)==std::size(kMeshCalls));
    for(unsigned i=0;i<std::size(kMeshCalls);++i) {
        mesh+=Chain(kMeshCalls[i],kMesh,meshHooks[i],reinterpret_cast<void**>(&nextMesh[i]));
    }
    Log("HOOK perf split=%d submits=%u/%zu meshes=%u/%zu (PerfProbe=1: the frame's parts, the draw counts)",whole,subs,
        std::size(kSubmitCalls),mesh,std::size(kMeshCalls));
    if(whole && inputScopes)perfstandard::Start();   // the PERF STD rows: every boundary they count between is in
    bool commands=false;
    if(edf::Matches(image,kCommandReadCall-10,kCommandLoopSig,sizeof(kCommandLoopSig)))
        edf::RedirectCall(image+kCommandReadCall,image+kCommandRead,reinterpret_cast<void*>(&ReadCommand),commands);
    Log("HOOK perf render command read=%d",commands);
    const bool query=Chain(kQueryCall,kQuery,reinterpret_cast<void*>(&QueryHook),reinterpret_cast<void**>(&nextQuery));
    const bool palette=Chain(kPaletteCall,kPalette,reinterpret_cast<void*>(&PaletteHook),reinterpret_cast<void**>(&nextPalette));
    const bool found=Chain(kVisibleCall,kDataCount,reinterpret_cast<void*>(&DataCountHook),
                           reinterpret_cast<void**>(&nextDataCount));
    Log("HOOK perf queries=%d palettes=%d visible=%d (PerfProbe=1: the occlusion query reads, the skin palettes, Umbra's "
        "found objects)",query,palette,found);

}

bool ChainCall(unsigned rva,unsigned stock,void* hook,void** next) noexcept { return Chain(rva,stock,hook,next); }
DWORD GameThread() noexcept { return gameThread.load(std::memory_order_relaxed); }
bool FrameAnchored() noexcept { return anchored; }

Frames TakeFrames() noexcept {
    const Frames f{base.frames,base.steps,base.over20,base.over33,base.sum,base.worst};
    if(base.slowDropped)Log("SLOW FRAME %u more not logged (at most %u lines a period)",base.slowDropped,kSlowLinesMax);
    if(frameBudget.frames && Cfg().debug)
        Log("PERF90 frames=%u late=%u p50=%.1f p95=%.1f p99=%.1f max=%.2f",frameBudget.frames,frameBudget.late,
            frameBudget.Percentile(frameBudget.frames,50),frameBudget.Percentile(frameBudget.frames,95),
            frameBudget.Percentile(frameBudget.frames,99),frameBudget.worst);
    if(frameBudget.frames && Cfg().debug)
        Log("PERF170 frames=%u late=%u elapsed_ms=%.6f stepped=%u late_stepped=%u stepped_ms=%.6f catchup=%u max=%.2f",
            frameBudget.frames,frameBudget.late170,frameBudget.elapsedMs,frameBudget.stepped,frameBudget.lateStepped,
            frameBudget.stepFrameMs,frameBudget.catchUp,frameBudget.worst);
    ++budgetPeriod;
    if(frameBudget.frames && Cfg().debug)
        Log("PERF160 frames=%u late=%u ticks=%lld hz=%lld stepped=%u late_stepped=%u stepped_ticks=%lld steps=%llu "
            "catchup=%u max_ticks=%lld crossed=%u/%u/%u period=%llu",
            frameBudget.frames,frameBudget.late160,frameBudget.elapsedTicks,presentHz,
            frameBudget.stepped,frameBudget.lateStepped160,frameBudget.steppedTicks,frameBudget.simulationSteps,
            frameBudget.catchUp,frameBudget.worstTicks,frameBudget.gameLate160,frameBudget.fenceLate160,
            frameBudget.tailLate160,budgetPeriod);
    frameBudget={};
    base=Base{};
    return f;
}

void Report(unsigned frames) noexcept {
    perfbodies::Report();
    for(unsigned step=0;step<2;++step)for(unsigned late=0;late<2;++late) {
        auto& d=deadlines[step][late];
        if(!d.frames)continue;
        const double n=d.frames;
        Log("PERF LIMIT step=%u late=%u n=%u crossed=%u/%u/%u ms=%.4f before=%.4f fence=%.4f tail=%.4f "
            "app=%.4f draw=%.4f step_ms=%.4f phases=%.4f/%.4f/%.4f/%.4f/%.4f "
            "game_cpu=%u/%u/%.4f views=%u/%.4f/%.4f detail=%.4f/%.4f/%.4f/%.4f/%.4f/%.4f",step,late,d.frames,
            d.gameLate,d.fenceLate,d.tailLate,d.ms/n,d.preFence/n,d.fence/n,d.tail/n,d.app/n,d.draw/n,d.step/n,
            d.phase[0]/n,d.phase[1]/n,d.phase[2]/n,d.phase[3]/n,d.phase[4]/n,
            d.cpuFrames,d.cpuLate,d.cpuFrames ? d.gameCpu/d.cpuFrames : 0.,
            d.viewFrames,d.viewFrames ? d.viewWall/d.viewFrames : 0.,d.viewFrames ? d.viewCpu/d.viewFrames : 0.,
            d.detail.bullets*tickMs/n,d.detail.watch*tickMs/n,d.detail.modules*tickMs/n,
            d.detail.animation*tickMs/n,d.detail.scene*tickMs/n,d.detail.report*tickMs/n);
        d={};
    }
    if(Cfg().debug && split && parts.frames) {
        const double n=parts.frames;
        Log("PERF FRAME %u frames split, %u without a step: a frame input %.2f, app %.2f, draw %.2f (umbra resolve %.2f), "
            "steps %.2f (%.2f a step), fence wait %.2f, present command %.3f, tail %.2f ms (the tick wait in it); "
            "without the steps and the tail %.2f ms",parts.frames,parts.noStep,parts.input/n,parts.app/n,parts.draw/n,
            parts.resolve/n,parts.steps/n,parts.stepCount>0 ? parts.steps/parts.stepCount : 0.0,parts.fence/n,
            parts.present/n,parts.tail/n,parts.without/n);
    }
    if(Cfg().debug && Cfg().perfProbe)ReportCommands(frames);
    parts=Split{};
    if(havokTiming) {
        const auto report=[](const char* phase,const HavokGraphs& graphs) noexcept {
            if(!graphs.build.calls || !graphs.finish.calls)return;
            Log("PERF HAVOK %sbuild %u calls %.3f ms total max %.3f ms, finish %u calls %.3f ms total max %.3f ms",
                phase,graphs.build.calls,static_cast<double>(graphs.build.ticks)*tickMs,
                static_cast<double>(graphs.build.worst)*tickMs,graphs.finish.calls,
                static_cast<double>(graphs.finish.ticks)*tickMs,static_cast<double>(graphs.finish.worst)*tickMs);
        };
        auto total=havokGraphs[2];
        for(unsigned i=0;i<2;++i) {
            const auto& graphs=havokGraphs[i];
            total.build.calls+=graphs.build.calls;total.build.ticks+=graphs.build.ticks;
            if(graphs.build.worst>total.build.worst)total.build.worst=graphs.build.worst;
            total.finish.calls+=graphs.finish.calls;total.finish.ticks+=graphs.finish.ticks;
            if(graphs.finish.worst>total.finish.worst)total.finish.worst=graphs.finish.worst;
        }
        report("",total);
        if(havokSplit) {
            report("before ",havokGraphs[0]);
            report("after ",havokGraphs[1]);
        }
    }
    if(collideTiming && collideTimes.construct.calls) {
        const auto& c=collideTimes;
        Log("PERF COLLIDE construct %u calls %.3f ms, dispatch %u calls %.3f ms, mode0 %u, sleep %u calls %.3f ms",
            c.construct.calls,static_cast<double>(c.construct.ticks)*tickMs,c.dispatch.calls,
            static_cast<double>(c.dispatch.ticks)*tickMs,c.modeZero,c.sleep.calls,static_cast<double>(c.sleep.ticks)*tickMs);
        collideTimes={};
    }
    if(solveSleep.calls) {
        Log("PERF SOLVE sleeps=%u ms=%.3f max=%.3f",solveSleep.calls,
            static_cast<double>(solveSleep.ticks)*tickMs,static_cast<double>(solveSleep.worst)*tickMs);
        solveSleep={};
    }
    ReportLongTasks();
    ReportWorldTasks(tickMs);
    if(taskTrace)ReportTaskGraphs();
    ReportObjectUpdateMT(frames);
    simlod::Report(frames);
    ReportScenePool(frames);
    ReportTeamWake(frames);
    ReportBulletBlocks(frames);
    ReportBulletExpandCull(frames);
    ReportBulletStep(frames);
    ReportParticleThrottle(frames);
    for(auto& graphs:havokGraphs)graphs={};
    presentInbox.Drain(presentWindow,latency.get(),presentHz);
    const unsigned p=presentWindow.presents,u=presentWindow.unpaired,pr=presentWindow.paired;
    const unsigned dropped=presentInbox.TakeDropped();
    const double pt=static_cast<double>(presentWindow.callTicks)*tickMs;
    const double pw=static_cast<double>(presentWindow.callWorst)*tickMs;
    const double gw=static_cast<double>(presentWindow.gapWorst)*tickMs;
    const double ot=static_cast<double>(presentWindow.ownTicks)*tickMs;
    const double st=static_cast<double>(presentWindow.prev2Ticks)*tickMs;
    const double sw=static_cast<double>(presentWindow.prev2Worst)*tickMs;
    unsigned sub[kPasses];
    for(unsigned i=0;i<kPasses;++i)sub[i]=submits[i].exchange(0,std::memory_order_relaxed);
    const unsigned me=meshes.exchange(0,std::memory_order_relaxed);
    if(Cfg().debug && p) {
        const double f=frames ? frames : 1.0;
        Log("PERF RENDER %u presents: the call %.2f ms (worst %.2f), %.2f ms apart (worst %.2f); input to present %.1f ms "
            "(the frame's own sample), %.1f ms (worst %.1f; the sample its scene was stepped with, two frames back), %u "
            "unpaired; submits a frame by pass %.0f %.0f %.0f %.0f %.0f, other %.0f; mesh draws a frame %.0f",p,pt/p,pw,
            presentWindow.GapMs(tickMs),gw,pr ? ot/pr : 0.0,pr ? st/pr : 0.0,sw,u,sub[0]/f,sub[1]/f,sub[2]/f,sub[3]/f,sub[4]/f,
            sub[5]/f,me/f);
        const unsigned gaps=presentWindow.gapCount;
        Log("PERF PRESENT160 period=%llu presents=%u gaps=%u late=%u gap_ticks=%lld max_ticks=%lld "
            "paired=%u own_ticks=%lld prev2_ticks=%lld dropped=%u",
            budgetPeriod,p,gaps,presentWindow.late160,presentWindow.gapTicks,presentWindow.gapWorst,
            pr,presentWindow.ownTicks,presentWindow.prev2Ticks,dropped);
        Log("PERF LATENCY presents=%u gaps=%u gap_p95=%.1f gap_p99=%.1f paired=%u own_p95=%.1f own_p99=%.1f "
            "prev2_p95=%.1f prev2_p99=%.1f dropped=%u",p,gaps,
            latency ? latency->gap.Percentile(gaps,95) : -1.,latency ? latency->gap.Percentile(gaps,99) : -1.,pr,
            latency ? latency->own.Percentile(pr,95) : -1.,latency ? latency->own.Percentile(pr,99) : -1.,
            latency ? latency->prev2.Percentile(pr,95) : -1.,latency ? latency->prev2.Percentile(pr,99) : -1.,dropped);
    }
    if(latency && p)latency->Clear();
    presentWindow={};
    const unsigned q=queries.exchange(0,std::memory_order_relaxed),qp=queriesPending.exchange(0,std::memory_order_relaxed);
    const unsigned qw=queryWaits.exchange(0,std::memory_order_relaxed),pa=palettes.exchange(0,std::memory_order_relaxed);
    const double qt=static_cast<double>(queryTicks.exchange(0,std::memory_order_relaxed))*tickMs;
    const double qwt=static_cast<double>(queryWaitTicks.exchange(0,std::memory_order_relaxed))*tickMs;
    const double qx=static_cast<double>(queryWorst.exchange(0,std::memory_order_relaxed))*tickMs;
    const double pat=static_cast<double>(paletteTicks.exchange(0,std::memory_order_relaxed))*tickMs;
    if(Cfg().debug && (q || pa)) {
        const double f=frames ? frames : 1.0;
        Log("PERF GPU a frame: occlusion query reads %.1f (%.1f not in yet, %.1f waiting), %.3f ms (waiting %.3f, worst "
            "call %.2f); skin palettes %.1f, %.3f ms",q/f,qp/f,qw/f,qt/f,qwt/f,qx,pa/f,pat/f);
    }
    const unsigned co=collects.exchange(0,std::memory_order_relaxed),sk=skinned.exchange(0,std::memory_order_relaxed);
    unsigned long long vis[3];
    for(unsigned i=0;i<3;++i)vis[i]=visible[i].exchange(0,std::memory_order_relaxed);
    if(Cfg().debug && (co || sk)) {
        const double f=frames ? frames : 1.0;
        Log("PERF VISIBLE a frame: umbra collects %.1f, visible %.0f (view 0 %.0f, view 1 %.0f, other %.0f), skinned "
            "instances %.0f",co/f,static_cast<double>(vis[0]+vis[1]+vis[2])/f,static_cast<double>(vis[0])/f,
            static_cast<double>(vis[1])/f,static_cast<double>(vis[2])/f,sk/f);
    }
    char out[700],in[700];
    const int no=NetRows(netcount::out,"head 0x%08X",out,sizeof(out)),ni=NetRows(netcount::in,"head 0x%08X",in,sizeof(in));
    const unsigned w=netcount::walks.exchange(0,std::memory_order_relaxed);
    const double wt=static_cast<double>(netcount::walkTicks.exchange(0,std::memory_order_relaxed))*tickMs;
    if(Cfg().debug && (no || ni || w))
        Log("PERF NET CHANNELS out: %s; in: %s; world walks %u (%.2f ms, %.2f a frame)",no ? out : "none",ni ? in : "none",w,
            wt,frames ? static_cast<double>(w)/frames : 0.0);
}

}  // namespace crew::perfprobe
