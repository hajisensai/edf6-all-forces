// The game's own two waits, made to wait (docs/re/frame-pacing-re.md).
//
// The window thread (0x1184460): `while(!quit){ 0x1183880(); Sleep(0); }`. 0x1183880 pumps the window's messages,
// takes GetKeyboardState into 0x21360E0 and, with the mouse locked, the cursor's offset from the window's centre
// into 0x1FEEE20 (then centres it again); the game thread reads both once per frame. Sleep(0) gives the processor
// up only to a ready thread of the same priority, so the loop spins: one core busy the whole time the game runs
// (rip sampler, M001: the thread's CPU 82 s of 90 s, 72 % of its samples in Sleep(0) / PeekMessage).
// Now it waits for input or 1 ms (a high-resolution timer): input still wakes it at once and the mouse offset is a
// sum, so nothing the game reads is later or lost.
//
// The game thread's frame step (0x11A2F43..0x11A2F74): `while(!(n = 0x11DAE60()))Sleep(1);`, where 0x11DAE60 is the
// number of whole 1/59.94 s ticks since the last tick boundary (QueryPerformanceCounter). EDF.dll never raises the
// timer resolution, so Sleep(1) sleeps until the next system tick (15.6 ms by default): the frame's wait rounds up to
// that grid and a frame now and then takes two ticks (33 ms) though the work fits in one. Now it reads the game's own
// tick clock (frame_pacing_logic.h: its start-up QPC 0x2139D10 and last boundary 0x2139D18) and waits once on a
// high-resolution timer until the next boundary, without changing the process's timer resolution; the loop's own
// call to 0x11DAE60 after the wait then finds the tick.
//
// The game thread's wait for the render thread (0x111CC20, every frame from 0x11A305A and some 40 load paths): it
// records a signal command for a fresh auto-reset event, then `while(!0x50E00(&event)){ if(over 1 s) pump; Sleep(0); }`
// where 0x50E00 is WaitForSingleObject(event, 0) == 0. A zero-timeout poll and Sleep(0): the game thread spins one
// core the whole time it waits (docs/re/frame-pacing-re.md). The loop's call to 0x50E00 at 0x111CD49 now waits on the
// same event for up to kFenceWaitMs: it wakes as soon as the render thread signals, and the loop's own 1 s message
// pump still runs (every kFenceWaitMs once past the second instead of every spin).
//
// The DXGI queue: EDF.dll never calls IDXGIDevice1::SetMaximumFrameLatency (its only use of that interface is
// GetAdapter at 0x111B65E), so the CPU may run up to DXGI's default 3 frames ahead of the display. After the game's
// device init 0x111B420 (its only caller 0x11A33DF) the plugin sets ini MaxFrameLatency (default 0: not set) on the device
// (renderer 0x2136FF0 +0x80, the ID3D11Device the init QIs at 0x111B63C). The device is made once; the swap chain it
// rebuilds (0x111B220) keeps the device's setting.
#include "render_transfer11.h"
#include "frame_pacing.h"
#include "frame_pacing_logic.h"
#include "native_material.h"
#include "native_body_math.h"
#include "native_bone_update.h"
#include "scene_draw/measure.h"
#include "scene_draw/view_events.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "plugin_work_probe.h"
#include "netprobe.h"
#include "swap_flip.h"
#include "thread_cpu.h"
#include "memory.h"
#include "edf/patch.h"
#include "edf/step_prefetch.h"
#include <dxgi.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <cstring>
#include <cwchar>

namespace crew {
namespace {
constexpr unsigned kPumpSleep=0x11844EA,kTickSleep=0x11A2F65;
// The tick clock TickWait reads: the function the frame step calls after the wait, and its two words in .data.
constexpr unsigned kTickCount=0x11DAE60,kTickBase=0x2139D10,kTickLast=0x2139D18;
// The sites with what loads Sleep's argument before them: `xor ecx,ecx` (0) and `mov ecx,1`.
const unsigned char kPumpArg[]={0x33,0xC9},kTickArg[]={0xB9,0x01,0x00,0x00,0x00};
const unsigned char kPumpSig[]={0xFF,0x15,0x38,0x12,0x5D,0x00};   // call [Sleep]
const unsigned char kTickSig[]={0xFF,0x15,0xBD,0x27,0x5B,0x00};   // call [Sleep]
// The frame step's loop back to the tick count after the wait: `je 0x11A2F60` (frame_pacing_logic.h ForeignTickWait).
constexpr unsigned kTickBranch=0x11A2F74;
const unsigned char kTickBranchSig[]={0x74,0xEA};
// 0x11DAE60 whole (docs/re/frame-pacing-re.md): the arithmetic frame_pacing_logic.h repeats, over kTickBase / kTickLast.
const unsigned char kTickCountSig[]={
    0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8D,0x0D,0xA3,0xEE,0xF5,0x00,0xE8,0x5E,0xBE,0xE8,0xFE,0x48,0x8B,0xD8,0xE8,
    0xE6,0xBE,0xE8,0xFE,0x4C,0x8B,0x05,0x97,0xEE,0xF5,0x00,0x48,0x6B,0xC8,0x64,0x49,0x2B,0xD8,0x48,0xB8,0xC3,0x55,
    0x44,0x60,0xD5,0x06,0xF0,0xAE,0x48,0xF7,0xE1,0x48,0x8B,0xC3,0x4C,0x8B,0xCA,0x33,0xD2,0x49,0xC1,0xE9,0x0C,0x49,
    0xF7,0xF1,0x48,0x83,0xF8,0x01,0x72,0x11,0x48,0x8B,0xC8,0x49,0x0F,0xAF,0xC9,0x4C,0x03,0xC1,0x4C,0x89,0x05,0x5D,
    0xEE,0xF5,0x00,0x48,0x83,0xC4,0x20,0x5B,0xC3};
// The render fence's loop: `xor ecx,ecx; call [Sleep]; lea rcx,[rsp+80h]; call 0x50E00; test al,al; je loop`, and
// 0x50E00 whole: `WaitForSingleObject([rcx],0); sete al`.
constexpr unsigned kFence=0x111CC20,kFenceCall=0x111CD49,kFencePoll=0x50E00,kFenceLoop=0x111CD39;
const unsigned char kFenceLoopSig[]={0x33,0xC9,0xFF,0x15,0xE7,0x89,0x63,0x00,0x48,0x8D,0x8C,0x24,0x80,0x00,0x00,0x00,
    0xE8,0xB2,0x40,0xF3,0xFE,0x84,0xC0,0x74,0x8E};
const unsigned char kFencePollSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x09,0x33,0xD2,0xFF,0x15,0xE9,0x48,0x70,0x01,0x85,
    0xC0,0x0F,0x94,0xC0,0x48,0x83,0xC4,0x28,0xC3};
constexpr DWORD kFenceWaitMs=10;
// The device init's call and the renderer whose +0x80 holds the device.
constexpr unsigned kDeviceInitCall=0x11A33DF,kDeviceInit=0x111B420,kRenderer=0x2136FF0,kRendererDevice=0x80;
constexpr unsigned kRendererChain=0x90;
constexpr unsigned char kMsaaDefaultSig[]={0xC7,0x45,0xE8,0x08,0x00,0x00,0x00,0xC7,0x45,0xEC,0xFF,0xFF,0xFF,0xFF};
constexpr unsigned char kMsaaParamSig[]={0x48,0x8B,0x43,0x28,0x48,0x89,0x44,0x24,0x40};
constexpr unsigned char kMsaaDescSig[]={0x49,0x8B,0x46,0x10,0x48,0x89,0x45,0xD3};
constexpr unsigned char kMsaaEndSig[]={0x45,0x8B,0x4E,0x2C,0x45,0x8B,0x46,0x28};
constexpr unsigned char kMsaaChainSig[]={0x48,0x89,0x9F,0x90,0x00,0x00,0x00};
constexpr LONGLONG kWait=-10000;   // 1 ms, relative, in 100 ns: the window thread's

using SleepFn=void(WINAPI*)(DWORD);
void* gameSleep=nullptr;
bool tickWaitInstalled=false;
// The render fence's completed waits (FenceWait true: every command recorded before the signal executed) and whether
// FenceWait is in the loop to count them (RenderFencesPassed).
std::atomic<std::uint64_t> fencesPassed{0};
std::atomic<bool> fenceCounted{false};

// EDF6VR loaded already, or beside this plugin to be loaded after it (frame_pacing_logic.h ForeignTickWait).
bool EdfVrInstalled() noexcept {
    if(GetModuleHandleW(L"EDF6VR.dll"))return true;
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&EdfVrInstalled),&self))return false;
    wchar_t path[MAX_PATH]{};
    const DWORD n=GetModuleFileNameW(self,path,MAX_PATH);
    if(!n || n>=MAX_PATH)return false;
    wchar_t* const slash=wcsrchr(path,L'\\');
    if(!slash || wcscpy_s(slash+1,static_cast<std::size_t>(path+MAX_PATH-(slash+1)),L"EDF6VR.dll"))return false;
    return GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES;
}
// Umbra::Camera::processVisibility drives a sequence of Commander
// callbacks on the native immediate-context thread. The game Flushes
// repeatedly inside those callbacks as well as at the frame boundary.
// Never hook the device vtable or change the draw/visibility commands.
constexpr unsigned kProcessSite=0x11B5AF9,kProcess=0x12D6116;
constexpr unsigned kCommanderSlot=0x1AE5290,kCommander=0x11E2120,kCommandTable=0x11E435C;
constexpr unsigned kFlushSites[]={0x11E2225,0x11E23E6,0x11E24EC,0x11E2599,0x11E2A6C,0x11E2E25,0x11E35B8,0x11E3A7C,0x11E4101};
constexpr unsigned char kFlushCall[]={0x49,0x8B,0x45,0x10,0x48,0x8B,0x48,0x08,0x48,0x8B,0x01,0xFF,0x90,0x78,0x03,0,0};
constexpr unsigned char kProcessCall[]={0x48,0x8B,0x54,0x24,0x30,0x48,0x8B,0x4C,0x24,0x20,0xE8,0x18,0x06,0x12,0x00};
constexpr unsigned kCommands[]={0x11E21B8,0x11E2247,0x11E3B42,0x11E3E1C,0x11E3FD1,
                                0x11E410C,0x11E41F5,0x11E42E6,0x11E42E6,0x11E4270};
struct WorldView {
    void* camera;
    void* commander;
    unsigned command;
    pacing::WorldFlushPolicy policy;
    unsigned requests,submits,queries;
};
// Every verified view consumes its recorded scene mode. Only activeView
// opts in to batching and the other optional pacing work at render time.
thread_local WorldView* verifiedView=nullptr;
thread_local WorldView* activeView=nullptr;
std::atomic<bool> batchReady{false};
namespace trialsurface {
std::atomic<bool> wantViewport{false};
std::atomic<unsigned> windowEdge{};
void Viewport(ID3D11DeviceContext*,const void*) noexcept;
}
std::atomic<std::uint64_t> flushViews{},flushRequests{},flushSubmits{},flushQueries{};

// Only bypass confirmed no-op handlers during a verified world view.
// Rendering outside that scope retains the original material dispatcher.
void ApplyMaterial(unsigned char* ctx,unsigned char* effect,std::uint64_t technique,std::uint64_t pass) {
    if(activeView)material::Apply(image,ctx,effect,technique,pass);
    else reinterpret_cast<material::MaterialFn>(image+material::kMaterials)(ctx,effect,technique,pass);
}
constexpr unsigned materialSites[]={0x10FF59C,0x10FF77C,0x10FF8FE,0x10FFA3D,0x1154736,0x1154B46,0x115521E,0x115579F,0x1155A2D};
unsigned InstallMaterials() noexcept {
    if(!material::Matches(image))return 0;
    unsigned n=0;
    for(const auto site:materialSites) {
        bool changed=false;
        if(edf::RedirectCall(image+site,image+material::kMaterials,reinterpret_cast<void*>(&ApplyMaterial),changed) && changed) {
            ++n;
        }
    }
    return n;
}
void ProcessView(void* camera,void* commander) {
    const auto& cfg=Cfg();
    WorldView view{camera,commander,~0u,{0,UmbraLatentQueriesActive(),static_cast<unsigned>(cfg.worldFlushEvery)},0,0,0};
    auto* const outer=verifiedView;
    auto* const previous=activeView;
    const bool installed=scenedraw::ViewsInstalled();
    verifiedView=installed ? &view : nullptr;
    activeView=cfg.enabled && cfg.frameRateCap ? verifiedView : nullptr;
    const auto cycles=!previous && activeView && cfg.debug && cfg.perfCombat ? threadcpu::Cycles() : 0;
    const auto start=cycles ? perfprobe::work::Now() : 0;
    const bool predict=activeView && !previous && edf::BeginRenderPrefetch();
    const bool palettes=(activeView || previous) && BeginPaletteView();
    scenedraw::NoteView(true);
    if(installed)scenedraw::NoteViewEdge(camera,static_cast<unsigned char*>(commander),true);
    __try {
        reinterpret_cast<void(*)(void*,void*)>(image+kProcess)(camera,commander);
    } __finally {
        scenedraw::NoteView(false);
        if(installed)scenedraw::NoteViewEdge(camera,static_cast<unsigned char*>(commander),false);
        if(palettes)EndPaletteView(Cfg().debug && (Cfg().perfCombat || Cfg().perfProbe));
        if(predict)edf::EndRenderPrefetch();
        activeView=previous;
        verifiedView=outer;
    }
    if(cycles) {
        const auto ticks=perfprobe::work::Now()-start;
        const auto end=threadcpu::Cycles();
        if(end>cycles && ticks>0) {
            perfprobe::work::views.cycles.fetch_add(end-cycles,std::memory_order_relaxed);
            perfprobe::work::views.ticks.fetch_add(ticks,std::memory_order_relaxed);
        }
    }
    if(view.requests && Cfg().perfProbe) {
        flushViews.fetch_add(1,std::memory_order_relaxed);
        flushRequests.fetch_add(view.requests,std::memory_order_relaxed);
        flushSubmits.fetch_add(view.submits,std::memory_order_relaxed);
        flushQueries.fetch_add(view.queries,std::memory_order_relaxed);
    }
}
void WorldCommand(unsigned char* commander,unsigned command) {
    auto* const view=verifiedView;
    const auto before=view ? view->command : ~0u;
    if(view)view->command=view->commander==commander ? command : ~0u;
    scenedraw::NoteBarrier(command);
    if(view && view->commander==commander && scenedraw::SkipCommand(commander,command)) {
        view->command=before;
        return;
    }
    __try {
        reinterpret_cast<void(*)(void*,unsigned)>(image+kCommander)(commander,command);
        if(view && view->commander==commander && command==3)scenedraw::NoteCollected(view->camera,commander);
    } __finally {
        if(view)view->command=before;
    }
}
void WorldFlush(ID3D11DeviceContext* context) noexcept {
    if(auto* const view=activeView) {
        // Without the depth prepass command 4 never runs, so command 1 must take the one-time viewport check.
        if((view->command==4 || view->command==1) && (trialsurface::wantViewport.load(std::memory_order_acquire) ||
                                                      trialsurface::windowEdge.load(std::memory_order_acquire)))
            trialsurface::Viewport(context,view->commander);
        ++view->requests;
        if(!view->policy.Submit(view->command))return;
        ++view->submits;
        if(view->command==5)++view->queries;
    }
    crew::coverage::Host11(crew::coverage::HostStage::world,context).Flush();
}
bool InstallWorldFlush() noexcept {
    if(!tickWaitInstalled || EdfVrInstalled() || !edf::Matches(image,kProcessSite-10,kProcessCall,sizeof(kProcessCall)) ||
       !edf::Matches(image,kCommandTable,reinterpret_cast<const unsigned char*>(kCommands),sizeof(kCommands)))return false;
    for(auto site:kFlushSites)if(!edf::Matches(image,site-11,kFlushCall,sizeof(kFlushCall)))return false;
    auto** const slot=reinterpret_cast<void**>(image+kCommanderSlot);
    if(*slot!=image+kCommander)return false;
    auto* const thunk=edf::AllocateNearThunk(image+kFlushSites[0],reinterpret_cast<void*>(&WorldFlush));
    if(!thunk)return false;
    // Install the scope last. A partial install can only forward Flush.
    for(auto site:kFlushSites)
        if(!edf::RedirectToThunk(image+site,kFlushCall+11,6,thunk))return false;
    if(!edf::PatchVtableSlot(slot,image+kCommander,reinterpret_cast<void*>(&WorldCommand)))return false;
    bool changed=false;
    if(!edf::RedirectCall(image+kProcessSite,image+kProcess,reinterpret_cast<void*>(&ProcessView),changed))return false;
    if(changed)Log("PACING native material sites=%u",InstallMaterials());
    batchReady.store(changed,std::memory_order_release);
    return changed;
}

GateWaitFn gateWait=nullptr;   // set once at load, before the main loop runs
std::uint64_t qpcFreq=0,tickPeriod=0;

// One timer per thread (set and waited on by its own thread only), closed when the thread ends.
struct ThreadTimer {
    HANDLE h=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    ThreadTimer()=default;
    ThreadTimer(const ThreadTimer&)=delete;
    ThreadTimer& operator=(const ThreadTimer&)=delete;
    ~ThreadTimer(){if(h)CloseHandle(h);}
};
HANDLE Timer() noexcept {
    thread_local ThreadTimer timer;
    return timer.h;
}

bool Arm(HANDLE timer,LONGLONG due100ns) noexcept {
    LARGE_INTEGER due;due.QuadPart=due100ns;
    return SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)!=FALSE;
}

void WINAPI PumpWait(DWORD ms) noexcept {
    const HANDLE timer=Timer();
    if(!timer || !Arm(timer,kWait)){reinterpret_cast<SleepFn>(gameSleep)(ms);return;}
    MsgWaitForMultipleObjectsEx(1,&timer,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
}

// Called only while 0x11DAE60 has just returned 0, on the game thread, the only one that writes the two words.
void WINAPI TickWait(DWORD ms) noexcept {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if(gateWait) {   // the frame gate's slot, not the tick (frame_rate.cpp)
        const std::uint64_t counts=gateWait(static_cast<std::uint64_t>(now.QuadPart));
        if(!counts)return;
        const auto sleep=pacing::SleepCounts(counts,qpcFreq,Cfg().frameRateCap);
        if(sleep) {
            const HANDLE timer=Timer();
            if(!timer || !Arm(timer,-static_cast<LONGLONG>(pacing::CountsTo100ns(sleep,qpcFreq)))){reinterpret_cast<SleepFn>(gameSleep)(ms);return;}
            WaitForSingleObject(timer,INFINITE);
        }
        if(sleep<counts) {
            LARGE_INTEGER at;
            do {
                YieldProcessor();
                QueryPerformanceCounter(&at);
            } while(static_cast<std::uint64_t>(at.QuadPart)-static_cast<std::uint64_t>(now.QuadPart)<counts);
        }
        return;
    }
    const std::uint64_t base=*reinterpret_cast<const std::uint64_t*>(image+kTickBase);
    const std::uint64_t last=*reinterpret_cast<const std::uint64_t*>(image+kTickLast);
    const std::uint64_t counts=pacing::CountsToBoundary(static_cast<std::uint64_t>(now.QuadPart),base,last,tickPeriod);
    if(!counts)return;   // the boundary came between the game's count and ours: its next count finds it
    const std::uint64_t due=pacing::CountsTo100ns(counts,qpcFreq);   // under one tick: fits a LONGLONG
    const HANDLE timer=Timer();
    if(!timer || !Arm(timer,-static_cast<LONGLONG>(due))){reinterpret_cast<SleepFn>(gameSleep)(ms);return;}
    WaitForSingleObject(timer,INFINITE);
}
// 0x50E00's place in the fence loop: whether the render thread has signalled, now waiting for it.
bool FenceWait(const HANDLE* event) noexcept {
    if(WaitForSingleObject(*event,kFenceWaitMs)!=WAIT_OBJECT_0)return false;
    fencesPassed.fetch_add(1,std::memory_order_release);
    return true;
}

void SetFrameLatency(void* renderer) noexcept {
    IUnknown* const device=*reinterpret_cast<IUnknown* const*>(static_cast<unsigned char*>(renderer)+kRendererDevice);
    if(!device){Log("LATENCY the device init returned no device: the DXGI queue left as it is");return;}
    IDXGIDevice1* dxgi=nullptr;
    HRESULT hr=device->QueryInterface(__uuidof(IDXGIDevice1),reinterpret_cast<void**>(&dxgi));
    if(FAILED(hr) || !dxgi){Log("LATENCY no IDXGIDevice1 (0x%08lX): the DXGI queue left as it is",static_cast<unsigned long>(hr));return;}
    UINT before=0;
    if(FAILED(dxgi->GetMaximumFrameLatency(&before)))before=0;
    const UINT want=static_cast<UINT>(Cfg().maxFrameLatency);
    hr=dxgi->SetMaximumFrameLatency(want);
    dxgi->Release();
    if(FAILED(hr))Log("LATENCY SetMaximumFrameLatency(%u) failed (0x%08lX): %u frames queued at most",want,static_cast<unsigned long>(hr),before);
    else Log("LATENCY max frame latency %u (was %u)",want,before);
}

using DeviceInitFn=bool(*)(void*,void*);
// Only drive.py's temporary offline test session may run this experiment.
// Do not rely on plugin load order: drive installs the session marker
// before launching the process and removes it after the process exits.
bool MsaaSession() noexcept {
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&MsaaSession),&self))return false;
    wchar_t path[MAX_PATH]{};
    const DWORD n=GetModuleFileNameW(self,path,MAX_PATH);
    if(!n || n>=MAX_PATH)return false;
    wchar_t* const slash=wcsrchr(path,L'\\');
    if(!slash || wcscpy_s(slash+1,static_cast<std::size_t>(path+MAX_PATH-(slash+1)),L"EDF6Autopilot.session.json"))return false;
    const DWORD flags=GetFileAttributesW(path);
    return flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_DIRECTORY);
}
int TestMsaa() noexcept {
    const auto& c=Cfg();
    if(!pacing::MeasurementMsaa(c.perfMsaa,c.debug,c.perfCombat || c.perfProbe>0,c.frameRateFlip))return 0;
    if(!MsaaSession() || EdfVrInstalled() ||
       !edf::Matches(image,0x7006BE,kMsaaDefaultSig,sizeof(kMsaaDefaultSig)) ||
       !edf::Matches(image,0x11A33C7,kMsaaParamSig,sizeof(kMsaaParamSig)) ||
       !edf::Matches(image,0x111B527,kMsaaDescSig,sizeof(kMsaaDescSig)) ||
       !edf::Matches(image,0x111B7D3,kMsaaEndSig,sizeof(kMsaaEndSig)) ||
       !edf::Matches(image,0x111B362,kMsaaChainSig,sizeof(kMsaaChainSig))) {
        Log("PERF MSAA refused: no compatible offline measurement session");
        return 0;
    }
    return c.perfMsaa;
}
// The marker taken at installation is held for this one process. A reload
// cannot start, change or persist the experiment while a mission runs.
int testSamples=0;
#include "frame_pacing_surface.inc"
void ReportSamples(void* renderer,unsigned original) noexcept {
    auto* chain=At<IDXGISwapChain*>(renderer,kRendererChain);
    DXGI_SWAP_CHAIN_DESC desc{};
    ID3D11Texture2D* buffer=nullptr;
    if(!chain || FAILED(chain->GetDesc(&desc)) ||
       FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&buffer))) || !buffer) {
        Log("PERF MSAA refused: no presentation buffer");
        return;
    }
    D3D11_TEXTURE2D_DESC texture{};
    buffer->GetDesc(&texture);
    buffer->Release();
    if(desc.SwapEffect!=DXGI_SWAP_EFFECT_DISCARD || texture.Width!=desc.BufferDesc.Width ||
       texture.Height!=desc.BufferDesc.Height || texture.Format!=desc.BufferDesc.Format ||
       texture.SampleDesc.Count!=desc.SampleDesc.Count || texture.SampleDesc.Quality!=desc.SampleDesc.Quality) {
        Log("PERF MSAA refused: swap chain and back buffer disagree");
        return;
    }
    Log("PERF MSAA requested=%d original=%u actual=%u quality=%u",
        testSamples,original,texture.SampleDesc.Count,texture.SampleDesc.Quality);
}
// 0x111B420(renderer, params): makes the device and the swap chain, true when it did.
bool DeviceInitHook(void* renderer,void* params) {
    pacing::DeviceParams copy{};
    const bool trial=testSamples && renderer==image+kRenderer && pacing::SampleCopy(params,testSamples,copy);
    const bool surface=trialsurface::requested && trialsurface::Arm(renderer,params);
    const bool made=reinterpret_cast<DeviceInitFn>(image+kDeviceInit)(renderer,trial ? &copy : params);
    if(surface)trialsurface::ReportDevice(renderer,made);
    if(trial && made)ReportSamples(renderer,At<unsigned>(params,0x10));
    else if(testSamples)Log("PERF MSAA refused: setup parameters or device initialization");
    if(made && Cfg().maxFrameLatency)SetFrameLatency(renderer);
    return made;
}
}  // namespace

bool MeasurementSurfaceActive() noexcept { return trialsurface::active.load(std::memory_order_acquire); }
bool FramePacingTickWaitInstalled() noexcept { return tickWaitInstalled; }
bool scenedraw::ViewsInstalled() noexcept { return batchReady.load(std::memory_order_acquire); }
ID3D11Device* scenedraw::ViewDevice() noexcept {
    return edf::At<ID3D11Device*>(image+kRenderer,kRendererDevice);
}
bool RenderFencesPassed(std::uint64_t& count) noexcept {
    count=fencesPassed.load(std::memory_order_acquire);
    return fenceCounted.load(std::memory_order_acquire);
}
bool WaitRenderFence() noexcept {
    if(!fenceCounted.load(std::memory_order_acquire))return false;
    reinterpret_cast<void(__fastcall*)(void*)>(image+kFence)(image+kRenderer);
    return true;
}
void SetFramePacingGate(GateWaitFn wait) noexcept { gateWait=wait; }

WorldFlushStats TakeWorldFlushStats() noexcept {
    return {flushViews.exchange(0),flushRequests.exchange(0),flushSubmits.exchange(0),flushQueries.exchange(0)};
}

bool InstallRenderFence() noexcept {
    if(!image)return false;
    bool changed=false,ok=false;
    if(!edf::Matches(image,kFenceLoop,kFenceLoopSig,sizeof(kFenceLoopSig)) ||
       !edf::Matches(image,kFencePoll,kFencePollSig,sizeof(kFencePollSig)))
        Log("PACING the render fence loop 0x111CC20 is not as read (another hook?): left as it is");
    else ok=edf::RedirectCall(image+kFenceCall,image+kFencePoll,reinterpret_cast<void*>(&FenceWait),changed);
    fenceCounted.store(ok,std::memory_order_release);
    Log("PACING render fence wait=%d world flush batching=%d",ok,ok && InstallWorldFlush());
    return ok;
}

bool InstallFrameLatency() noexcept {
    if(!image)return false;
    testSamples=TestMsaa();
    trialsurface::requested=trialsurface::Requested();
    if(!Cfg().maxFrameLatency && !testSamples && !trialsurface::requested){Log("LATENCY MaxFrameLatency=0: the DXGI queue left at the game's (3)");return false;}
    bool changed=false;
    const bool ok=edf::RedirectCall(image+kDeviceInitCall,image+kDeviceInit,reinterpret_cast<void*>(&DeviceInitHook),changed);
    if(!ok)Log("LATENCY the device init call 0x11A33DF is not as read (another hook?): the DXGI queue left as it is");
    return ok;
}

bool InstallFramePacing() noexcept {
    if(!image)return false;
    const HANDLE probe=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    if(!probe){Log("PACING no high-resolution timer (error %lu): the game's waits left as they are",GetLastError());return false;}
    CloseHandle(probe);
    // Each wait on its own: PumpWait reads no tick clock, so the clock's signature and period gate TickWait only.
    bool pump=false,tick=false;
    if(edf::Matches(image,kPumpSleep-sizeof(kPumpArg),kPumpArg,sizeof(kPumpArg)))
        pump=edf::RedirectImportCall(image+kPumpSleep,kPumpSig,reinterpret_cast<void*>(&PumpWait),&gameSleep);
    else Log("PACING the window thread's wait is not as read (another hook?): left as it is");
    const pacing::Foreign foreign=pacing::ForeignTickWait(image+kTickSleep,kTickSig,image+kTickBranch,kTickBranchSig,EdfVrInstalled());
    if(foreign==pacing::Foreign::kVr)
        Log("PACING EDF6VR is installed (it removes the frame step's wait itself in a mission): the wait left to it, no frame gate");
    else if(foreign!=pacing::Foreign::kNone)
        Log("PACING the frame step's %s (0x%X) is not the game's (an FPS unlimiter patch?): the wait left to it, no frame gate",
            foreign==pacing::Foreign::kWait ? "wait" : "loop branch",foreign==pacing::Foreign::kWait ? kTickSleep : kTickBranch);
    else if(!edf::Matches(image,kTickSleep-sizeof(kTickArg),kTickArg,sizeof(kTickArg)))
        Log("PACING the frame step's wait is not as read (another hook?): left as it is");
    else if(!edf::Matches(image,kTickCount,kTickCountSig,sizeof(kTickCountSig)))
        Log("PACING the tick clock 0x11DAE60 is not as read (another MOD or hook?): the frame step's wait left as it is");
    else {
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);   // fixed at boot; 0x11DAE60 asks it each call (0x66D60) for the same value
        qpcFreq=static_cast<std::uint64_t>(freq.QuadPart);
        tickPeriod=pacing::TickPeriod(qpcFreq);
        if(!tickPeriod)Log("PACING QPC frequency %llu: no tick period, the frame step's wait left as it is",qpcFreq);
        else tick=edf::RedirectImportCall(image+kTickSleep,kTickSig,reinterpret_cast<void*>(&TickWait),&gameSleep);
    }
    tickWaitInstalled=tick;
    Log("PACING window thread wait=%d, frame step wait=%d",pump,tick);
    return pump && tick;
}
}  // namespace crew
