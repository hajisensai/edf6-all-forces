// The swap chain in the flip model (the review's latency-5 / gpu-3; docs/re/frame-pacing-re.md), with the frame rate's
// gate (ini FrameRateCap other than 0). The Present is counted on the render thread (PresentHook) and the chain's frame
// statistics read there once a second: the frames the display was actually given, not the loop's count.
//
// The game builds its swap chain in 0x111B220 (callers 0x111B77B at the device's init and 0x111C8EC on a mode change:
// a mode change builds a new chain, there is no ResizeBuffers): the description the renderer keeps at +0xA8..+0xEF is
// copied to the stack (rsp+0x30) and handed to IDXGIFactory::CreateSwapChain at 0x111B340 (`mov rax,[rcx]; call
// [rax+50h]`, rcx the factory renderer+0xF8, rdx the device, r8 the description, r9 the chain's out). The game's
// description is the old blt model: SwapEffect DISCARD, one buffer, Flags ALLOW_MODE_SWITCH. In a window or a borderless
// window every frame then goes through DWM's copy (a refresh more of latency), a variable refresh display cannot follow
// the frame, and nothing above the refresh rate reaches the screen.
//
// Here those 6 bytes call the plugin's CreateSwapChain: FLIP_DISCARD with kBuffers buffers, and ALLOW_TEARING when the
// system has it (IDXGIFactory5::CheckFeatureSupport) and the chain is windowed; then the Present (0x1118B36: `mov rax,
// [rcx]; xor r8d,r8d`, the flags) passes DXGI_PRESENT_ALLOW_TEARING on a frame whose sync interval is 0 (frame_rate.cpp
// SyncHook: a cap above the refresh rate, no cap, the catch-up), so such frames are not held to the refresh either.
// With MSAA the renderer keeps the original multisampled colour target.
// Only the presentation buffers are single-sampled. The game thread
// never resolves them. Unsupported configurations keep the stock blt chain.
//
// The waitable object (latency-5). With the frame gate on (frame_rate.cpp), the chain is made with
// FRAME_LATENCY_WAITABLE_OBJECT and its queue set to ini MaxFrameLatency (the device's setting no longer applies to such
// a chain); the gate waits on the object once it lets a frame run, before it counts the ticks: the frame starts, and
// samples its input and its ticks, when the GPU can take it, not a queued frame earlier. A chain made again (a mode
// change) has a new object; the old one's handle is not closed (the game thread may be waiting on it), one handle a
// mode change.
//
// The Present's leaf is also what the camcorder's capture needs (camcorder_capture.cpp, SwapFlipBeforePresent): the
// frame as the display gets it, the HUD drawn. With FrameRateCap=0 nothing above is installed and the camcorder installs
// the leaf alone (InstallPresent: idempotent, the same leaf; tearingFlags stays 0, so the Present's flags are the game's).
#include "render_transfer11.h"
#include "swap_flip.h"
#include "swap_flip_hud.h"
#include "gpufx/gpufx_ui12_game.h"
#include "render_coverage.h"
#include "config.h"
#include "dx12_present.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "memory.h"
#include "edf/patch.h"
#include <atomic>
#include <cstring>
#include <dxgi1_5.h>
#include <d3d11.h>
#include <wrl/client.h>

namespace crew {
namespace {
constexpr unsigned kCreateCall=0x111B33D,kPresentFlags=0x1118B36;
const unsigned char kCreateSig[]={0x48,0x8B,0x01,0xFF,0x50,0x50};      // mov rax,[rcx]; call [rax+50h]
const unsigned char kPresentSig[]={0x48,0x8B,0x01,0x45,0x33,0xC0};     // mov rax,[rcx]; xor r8d,r8d
constexpr UINT kBuffers=2;

// The Present's flags for a frame with sync interval 0 (read by the leaf stub on the render thread).
volatile UINT tearingFlags=0;
// The waitable object's queue (0: none) and the object of the chain made last.
UINT waitableLatency=0;
std::atomic<HANDLE> waitable{nullptr};
constexpr DWORD kWaitMs=100;   // a lost device or a hidden window does not stall the game thread longer

using CreateFn=HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*,IUnknown*,DXGI_SWAP_CHAIN_DESC*,IDXGISwapChain**);
using PresentFn=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT);

// The Present's statistics (render thread writes; the snapshot is read under the lock by the game thread's log line).
SRWLOCK statsLock=SRWLOCK_INIT;
PresentStats published;
std::uint64_t qpcFreq=0,windowStart=0,windowCalls=0;
UINT lastPresentCount=0,lastRefreshCount=0;
LONGLONG lastSyncQpc=0;
unsigned failedCalls=0,occludedCalls=0;
// Called on the render thread before each Present (the camcorder's capture), or null.
std::atomic<SwapFlipPresentFn> beforePresent{nullptr};
// The same for a development probe (smokecap.cpp, SmokeProbeCapture), after the camcorder's, or null.
std::atomic<SwapFlipPresentFn> probePresent{nullptr};
std::atomic<SwapFlipPresentFn> callsPresent{nullptr};
bool presentInstalled=false;   // the leaf at 0x1118B36 (load only: EML6_Load's installs run on one thread)

void SampleStatistics(IDXGISwapChain* chain,std::uint64_t now) noexcept {
    DXGI_FRAME_STATISTICS st{};
    const HRESULT hr=chain->GetFrameStatistics(&st);
    PresentStats out;
    const double seconds=static_cast<double>(now-windowStart)/static_cast<double>(qpcFreq);
    out.calls=seconds>0 ? static_cast<double>(windowCalls)/seconds : 0;
    out.failed=failedCalls;
    out.occluded=occludedCalls;
    out.statsHr=hr;
    if(SUCCEEDED(hr)) {
        const LONGLONG dq=st.SyncQPCTime.QuadPart-lastSyncQpc;
        if(lastSyncQpc && dq>0) {
            const double s=static_cast<double>(dq)/static_cast<double>(qpcFreq);
            out.shown=static_cast<double>(st.PresentCount-lastPresentCount)/s;
            out.refreshes=static_cast<double>(st.SyncRefreshCount-lastRefreshCount)/s;
            out.valid=true;
        }
        lastPresentCount=st.PresentCount;
        lastRefreshCount=st.SyncRefreshCount;
        lastSyncQpc=st.SyncQPCTime.QuadPart;
    }
    else lastSyncQpc=0;
    AcquireSRWLockExclusive(&statsLock);
    published=out;
    ReleaseSRWLockExclusive(&statsLock);
    windowStart=now;
    windowCalls=0;
}

// 0x1120EE0 acquires the colour texture and makes its RTV. Redirect
// only that call. Capture, overlays and DXGI still see the presented
// buffer. The swap chain owns its private target through COM, so no old
// target survives a device rebuild through a plugin cache.
using Microsoft::WRL::ComPtr;
constexpr unsigned kColourCall=0x1120F17;
constexpr unsigned char kColourSig[]={0x48,0x8B,0xCB,0xFF,0x50,0x48};
constexpr unsigned char kColourArgs[]={0x4C,0x8D,0x05,0x9B,0xA5,0x91,0x00,0x33,0xD2};
constexpr GUID kMultisampleTarget={0x56732baf,0xb652,0x4bee,{0x90,0x2e,0x8c,0xb3,0xa7,0xe9,0xad,0x6a}};
bool colourHook=false,nativeRequested=false;
ComPtr<ID3D11Texture2D> ColourOf(IDXGISwapChain* chain) noexcept {
    ComPtr<ID3D11Texture2D> target;
    UINT size=sizeof(ID3D11Texture2D*);
    if(FAILED(chain->GetPrivateData(kMultisampleTarget,&size,target.GetAddressOf())))return {};
    return target;
}
// The game first draws the composited colour, then unbinds all targets
// at 0x1126FCD. The HUD refresh compares SampleDesc.Count at 0x705790.
// Its allocator copies the *whole* pair at 0x7034D5 into a D24S8 desc
// and binds that depth view with the game colour at 0x7057FC. Reporting
// the resolve buffer here makes this an invalid 8x RTV + 1x DSV pair.
// Leave the actual swap chain, capture callers and original DSV untouched.
constexpr unsigned kHudAllocate=0x7034AE,kHudRefresh=0x705755;
constexpr unsigned char kHudAllocateSig[]={0x48,0x8B,0x01,0xFF,0x50,0x60};
constexpr unsigned char kHudRefreshSig[]={0x48,0x8D,0x55,0xD7,0xFF,0x50,0x60};
bool hudHooks=false;
template<bool Allocate>
HRESULT STDMETHODCALLTYPE HudDesc(IDXGISwapChain* chain,DXGI_SWAP_CHAIN_DESC* desc) noexcept {
    const HRESULT hr=chain->GetDesc(desc);
    if(FAILED(hr) || !desc || !hudHooks || desc->SampleDesc.Count!=1 ||
       desc->SwapEffect!=DXGI_SWAP_EFFECT_FLIP_DISCARD)return hr;
    auto colour=ColourOf(chain);
    if(colour) {
        D3D11_TEXTURE2D_DESC target{};colour->GetDesc(&target);
        if(flip::HudDescription(*desc,target)) {
            static std::atomic<bool> recorded{};
            if(!recorded.load(std::memory_order_relaxed) && !recorded.exchange(true,std::memory_order_relaxed))
                Log("FLIP HUD %s extent=%ux%u samples=%u/%u format=%u",
                    Allocate?"allocate":"refresh",target.Width,target.Height,target.SampleDesc.Count,
                    target.SampleDesc.Quality,unsigned(target.Format));
        }
    }
    return hr;
}
bool HudSite(unsigned rva,unsigned length,unsigned expected) noexcept {
    if(!Readable(image+rva,length))return false;
    unsigned h=2166136261u;
    for(unsigned i=0;i<length;++i)h=(h^image[rva+i])*16777619u;
    return h==expected;
}
// The original 0x11255D0 consumes seven single-sample colour targets.
// Its temporary bind inherited the previous pass's depth, including the
// HUD's 8x D24S8. Between this bind and the seven-null restore there is
// only 0x113D390 with mask 0x1fc (colour slots 0..6). It clears views
// by address from native+0x30. No draw or depth/stencil clear can run.
// Null only the temporary DSV argument so 0x113E710 updates both caches
// and OM consistently. Keep the second load from [rbx+0x6C8] intact.
constexpr unsigned kColourClearDepth=0x11256DD;
constexpr unsigned char kInheritDepth[]={0x4C,0x8B,0x8B,0xC8,0x06,0x00,0x00};
constexpr unsigned char kColourOnly[]={0x41,0xB9,0x00,0x00,0x00,0x00,0x90}; // mov r9d,0; nop
static_assert(sizeof kInheritDepth==sizeof kColourOnly);
bool InstallColourClear() noexcept {
    return HudSite(0x11255D0,0x201,0x8461F963) && HudSite(0x113E710,0x129,0xBE093B32) &&
           HudSite(0x113D390,0xD7,0x07C5A4A6) &&
           edf::PatchCode(image+kColourClearDepth,kInheritDepth,kColourOnly,sizeof kColourOnly);
}
bool InstallHudSamples() noexcept {
    constexpr unsigned kDummyDescCall=0x1120DE2;
    constexpr unsigned char kDummyDescArgs[]={0x48,0x8B,0x03,0x48,0x8D,0x55,0xE7};
    constexpr unsigned char kDummyDescSig[]={0x48,0x8B,0xCB,0xFF,0x50,0x60};
    if(!edf::Matches(image,kDummyDescCall-sizeof(kDummyDescArgs),kDummyDescArgs,sizeof(kDummyDescArgs)) ||
       !edf::Matches(image,kDummyDescCall,kDummyDescSig,sizeof(kDummyDescSig)))return false;
    // Validate all three consumers before writing any. A partial redirect
    // still delegates verbatim, and creation falls back to the blt chain.
    if(!HudSite(0x703480,0xB2,0x95587BF3) || !HudSite(0x70573B,0xC6,0x652C1251) ||
       !edf::Matches(image,kHudAllocate,kHudAllocateSig,sizeof kHudAllocateSig) ||
       !edf::Matches(image,kHudRefresh,kHudRefreshSig,sizeof kHudRefreshSig))return false;
    unsigned char allocate[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    // Restore lea rdx,[rbp-29h] displaced at the second GetDesc site.
    unsigned char refresh[]={0x48,0x8D,0x55,0xD7,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto a=reinterpret_cast<std::uintptr_t>(&HudDesc<true>);
    const auto b=reinterpret_cast<std::uintptr_t>(&HudDesc<false>);
    std::memcpy(allocate+2,&a,sizeof a);std::memcpy(refresh+6,&b,sizeof b);
    unsigned char dummy[]={0x48,0x8B,0xCB,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    std::memcpy(dummy+5,&a,sizeof a);
    return edf::RedirectToCode(image+kDummyDescCall,kDummyDescSig,sizeof kDummyDescSig,dummy,sizeof dummy) &&
           edf::RedirectToCode(image+kHudAllocate,kHudAllocateSig,sizeof kHudAllocateSig,allocate,sizeof allocate) &&
           edf::RedirectToCode(image+kHudRefresh,kHudRefreshSig,sizeof kHudRefreshSig,refresh,sizeof refresh);
}
HRESULT STDMETHODCALLTYPE ColourHook(IDXGISwapChain* chain,UINT index,REFIID iid,void** out) {
    if(index==0 && out && iid==__uuidof(ID3D11Texture2D)) {
        auto target=ColourOf(chain);
        if(target){*out=target.Detach();return S_OK;}
    }
    return chain->GetBuffer(index,iid,out);
}
bool PrepareColour(IUnknown* unknown,const DXGI_SWAP_CHAIN_DESC& desc,ID3D11Texture2D** out) noexcept {
    if(!colourHook || (desc.SampleDesc.Count>1 && !hudHooks) || !desc.Windowed || !desc.BufferDesc.Width || !desc.BufferDesc.Height ||
       !(desc.BufferUsage&DXGI_USAGE_RENDER_TARGET_OUTPUT) ||
       (desc.BufferUsage&DXGI_USAGE_UNORDERED_ACCESS))return false;
    const auto format=desc.BufferDesc.Format;
    if(format!=DXGI_FORMAT_R8G8B8A8_UNORM && format!=DXGI_FORMAT_B8G8R8A8_UNORM &&
       format!=DXGI_FORMAT_R10G10B10A2_UNORM && format!=DXGI_FORMAT_R16G16B16A16_FLOAT)return false;
    ComPtr<ID3D11Device> dev;
    if(FAILED(unknown->QueryInterface(IID_PPV_ARGS(&dev))))return false;
    UINT support=0;
    if(FAILED(dev->CheckFormatSupport(format,&support)) || !(support&D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE))return false;
    D3D11_TEXTURE2D_DESC d{};
    d.Width=desc.BufferDesc.Width;d.Height=desc.BufferDesc.Height;
    d.MipLevels=1;d.ArraySize=1;d.SampleDesc=desc.SampleDesc;d.Format=format;
    d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET;
    if(desc.BufferUsage&DXGI_USAGE_SHADER_INPUT)d.BindFlags|=D3D11_BIND_SHADER_RESOURCE;
    if(ui12::NeedsHudSource() && d.SampleDesc.Count==8 && d.SampleDesc.Quality==UINT_MAX &&
       d.Format==DXGI_FORMAT_R8G8B8A8_UNORM && !(d.BindFlags&D3D11_BIND_SHADER_RESOURCE)) {
        auto trial=d;trial.BindFlags|=D3D11_BIND_SHADER_RESOURCE;
        if(SUCCEEDED(dev->CreateTexture2D(&trial,nullptr,out)))return true;
        Log("FLIP HUD optional SRV unavailable, keeping the original render target");
    }
    return SUCCEEDED(dev->CreateTexture2D(&d,nullptr,out));
}

void ResolveColour(IDXGISwapChain* chain) noexcept {
    auto colour=ColourOf(chain);
    if(!colour)return;
    ComPtr<ID3D11Texture2D> back;
    if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back))))return;
    D3D11_TEXTURE2D_DESC a{},b{};
    colour->GetDesc(&a);back->GetDesc(&b);
    if(a.Width!=b.Width || a.Height!=b.Height || a.Format!=b.Format || b.SampleDesc.Count!=1)return;
    ComPtr<ID3D11Device> dev;
    colour->GetDevice(&dev);
    ComPtr<ID3D11DeviceContext> context;
    dev->GetImmediateContext(&context);
    crew::coverage::Host11(crew::coverage::HostStage::flip,context).ResolveSubresource(back.Get(),0,colour.Get(),0,a.Format);
    static bool logged=false;
    if(!logged){logged=true;Log("FLIP resolved %ux%u MSAA %u to presentation buffer",a.Width,a.Height,a.SampleDesc.Count);}
}

// In place of the chain's Present at 0x1118B45 (`call [rax+40h]`: the leaf stub at 0x1118B36 loads rax with
// presentTable, whose slot 8 is this), render thread. The chain's own Present, then the counts.
HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* chain,UINT sync,UINT flags) {
    auto presenter=nativeRequested ? present12::Presenter::Of(chain) : ComPtr<present12::Presenter>{};
    if(colourHook && !presenter)ResolveColour(chain);
    if(flags&DXGI_PRESENT_ALLOW_TEARING) {
        BOOL exclusive=FALSE;
        if(sync || FAILED(chain->GetFullscreenState(&exclusive,nullptr)) || exclusive)flags&=~DXGI_PRESENT_ALLOW_TEARING;
    }
    if(const SwapFlipPresentFn before=beforePresent.load(std::memory_order_acquire))before(chain);
    if(const SwapFlipPresentFn probe=probePresent.load(std::memory_order_acquire))probe(chain);
    if(const SwapFlipPresentFn calls=callsPresent.load(std::memory_order_acquire))calls(chain);
    if(presenter) {
        const auto submitted=presenter->Submit(chain);
        if(FAILED(submitted)) {
            if(!failedCalls++)Log("PRESENT12 submission failed hr=%08lX",submitted);
            coverage::Present(chain,false);
            return submitted;
        }
        if(presenter->Frames()==1 || !(presenter->Frames()%600))
            Log("PRESENT12 direct frames=%llu ring_waits=%u",presenter->Frames(),presenter->Waits());
    }
    const HRESULT hr=reinterpret_cast<PresentFn>((*reinterpret_cast<void***>(chain))[8])(chain,sync,flags);
    coverage::Present(chain,hr==S_OK && !(flags&DXGI_PRESENT_TEST));
    if(hr==DXGI_STATUS_OCCLUDED)++occludedCalls;
    else if(FAILED(hr))++failedCalls;
    ++windowCalls;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const auto t=static_cast<std::uint64_t>(now.QuadPart);
    if(!windowStart)windowStart=t;
    else if(t-windowStart>=qpcFreq)SampleStatistics(chain,t);
    return hr;
}
void* presentTable[9]={nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,reinterpret_cast<void*>(&PresentHook)};

bool TearingSupported(IDXGIFactory* factory) noexcept {
    IDXGIFactory5* f5=nullptr;
    if(FAILED(factory->QueryInterface(__uuidof(IDXGIFactory5),reinterpret_cast<void**>(&f5))) || !f5)return false;
    BOOL allow=FALSE;
    const bool ok=SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&allow,sizeof(allow))) && allow;
    f5->Release();
    return ok;
}

HRESULT CreateSwapChainHook(IDXGIFactory* factory,IUnknown* device,DXGI_SWAP_CHAIN_DESC* desc,IDXGISwapChain** out) {
    const auto create=reinterpret_cast<CreateFn>((*reinterpret_cast<void***>(factory))[10]);
    tearingFlags=0;
    waitable.store(nullptr);
    ComPtr<ID3D11Texture2D> colour;
    if((desc->SampleDesc.Count>1 || nativeRequested) && !PrepareColour(device,*desc,colour.GetAddressOf())) {
        Log("FLIP kept blt: %ux%u format=%u samples=%u usage=%x windowed=%d",
            desc->BufferDesc.Width,desc->BufferDesc.Height,static_cast<unsigned>(desc->BufferDesc.Format),
            desc->SampleDesc.Count,desc->BufferUsage,desc->Windowed);
        return create(factory,device,desc,out);
    }
    DXGI_SWAP_CHAIN_DESC flip=*desc;
    if(colour)flip.SampleDesc={1,0};
    flip.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
    flip.BufferCount=kBuffers;
    const bool tearing=flip.Windowed && TearingSupported(factory);
    if(tearing)flip.Flags|=DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    if(waitableLatency)flip.Flags|=DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    HRESULT hr=E_NOINTERFACE;
    if(nativeRequested && colour && out && flip.Windowed) {
        hr=present12::Presenter::Create(factory,colour.Get(),flip,out);
        D3D11_TEXTURE2D_DESC actual{};
        colour->GetDesc(&actual);
        Log("PRESENT12 direct %ux%u source_samples=%u format=%u status=%08lX %s",
            actual.Width,actual.Height,actual.SampleDesc.Count,static_cast<unsigned>(actual.Format),
            hr,SUCCEEDED(hr) ? "active" : "unavailable");
    }
    if(FAILED(hr)) {
        if(desc->SampleDesc.Count==1)colour.Reset();
        hr=create(factory,device,&flip,out);
    }
    if(SUCCEEDED(hr)) {
        if(colour && FAILED((*out)->SetPrivateDataInterface(kMultisampleTarget,colour.Get()))) {
            (*out)->Release();*out=nullptr;
            Log("FLIP unable to retain the multisample colour target, reverting to blt");
            return create(factory,device,desc,out);
        }
        tearingFlags=tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u;
        HANDLE object=nullptr;
        if(waitableLatency && out && *out) {
            IDXGISwapChain2* chain2=nullptr;
            if(SUCCEEDED((*out)->QueryInterface(__uuidof(IDXGISwapChain2),reinterpret_cast<void**>(&chain2))) && chain2) {
                if(SUCCEEDED(chain2->SetMaximumFrameLatency(waitableLatency)))object=chain2->GetFrameLatencyWaitableObject();
                chain2->Release();
            }
            waitable.store(object);
        }
        Log("FLIP swap chain %ux%u: flip discard, %u buffers, windowed %d, tearing %d, waitable %d (queue %u) "
            "(the game asked: effect %u, %u buffer(s), flags 0x%X)",
            flip.BufferDesc.Width,flip.BufferDesc.Height,flip.BufferCount,flip.Windowed,tearing,object!=nullptr,
            waitableLatency,static_cast<unsigned>(desc->SwapEffect),desc->BufferCount,desc->Flags);
        return hr;
    }
    Log("FLIP the flip swap chain was refused (0x%08X): created as the game asks",static_cast<unsigned>(hr));
    return create(factory,device,desc,out);
}

// A `call to; nop` in place of the 6 bytes `expected` at `rva`.
bool callTo(unsigned rva,const void* to,const unsigned char* expected) noexcept {
    unsigned char* const site=image+rva;
    const auto delta=static_cast<const unsigned char*>(to)-(site+5);
    if(delta>0x7FFFFFF0 || delta<-0x7FFFFFF0)return false;
    unsigned char code[6]={0xE8,0,0,0,0,0x90};
    const auto rel=static_cast<std::int32_t>(delta);
    std::memcpy(code+1,&rel,4);
    return edf::PatchCode(site,expected,code,sizeof(code));
}

// The Present's flags, a leaf (once): `mov rax,&presentTable (in place of the chain's vtable: the `call [rax+40h]` that
// follows at 0x1118B45 goes to PresentHook; nothing between touches rax); xor r8d,r8d; pextrd r10d,xmm0,2 (the sync
// interval, about to go to edx); test r10d,r10d; jnz 1f; mov r10,&tearingFlags; mov r8d,[r10]; 1: ret`.
bool InstallPresent() noexcept {
    if(presentInstalled)return true;
    if(!edf::Matches(image,kPresentFlags,kPresentSig,sizeof(kPresentSig))) {
        Log("FLIP the swap chain's Present is not where docs/re/frame-pacing-re.md has it: not hooked");
        return false;
    }
    unsigned char leaf[]={0x48,0xB8,0,0,0,0,0,0,0,0,0x45,0x33,0xC0,0x66,0x41,0x0F,0x3A,0x16,0xC2,0x02,0x45,0x85,0xD2,
                          0x75,0x0D,0x49,0xBA,0,0,0,0,0,0,0,0,0x45,0x8B,0x02,0xC3};
    const auto table=reinterpret_cast<std::uintptr_t>(&presentTable[0]);
    const auto flags=reinterpret_cast<std::uintptr_t>(&tearingFlags);
    std::memcpy(leaf+2,&table,sizeof(table));
    std::memcpy(leaf+27,&flags,sizeof(flags));
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    qpcFreq=static_cast<std::uint64_t>(freq.QuadPart);
    void* const presentStub=edf::AllocateNearCode(image+kPresentFlags,leaf,sizeof(leaf));
    if(!presentStub || !callTo(kPresentFlags,presentStub,kPresentSig))return false;
    presentInstalled=true;
    return true;
}
}  // namespace

long CaptureBackBuffer(IDXGISwapChain* chain,ID3D11Texture2D** out) noexcept {
    if(!chain || !out)return E_POINTER;
    *out=nullptr;
    if(nativeRequested) {
        UINT n=sizeof(*out);
        if(SUCCEEDED(chain->GetPrivateData(present12::kColour,&n,out)) && *out)return S_OK;
    }
    return chain->GetBuffer(0,IID_PPV_ARGS(out));
}

bool SwapFlipBeforePresent(SwapFlipPresentFn fn) noexcept {
    if(!InstallPresent())return false;
    beforePresent.store(fn,std::memory_order_release);
    return true;
}

bool SwapFlipProbePresent(SwapFlipPresentFn fn) noexcept {
    if(!InstallPresent())return false;
    probePresent.store(fn,std::memory_order_release);
    return true;
}

bool SwapFlipCallsPresent(SwapFlipPresentFn fn) noexcept {
    if(!InstallPresent())return false;
    callsPresent.store(fn,std::memory_order_release);
    return true;
}

void SwapFlipUseWaitable(unsigned latency) noexcept { waitableLatency=latency; }

PresentStats SwapFlipPresentStats() noexcept {
    AcquireSRWLockShared(&statsLock);
    const PresentStats out=published;
    ReleaseSRWLockShared(&statsLock);
    return out;
}

void SwapFlipWait() noexcept {
    const HANDLE object=waitable.load(std::memory_order_relaxed);
    if(object)WaitForSingleObject(object,kWaitMs);
}

bool InstallSwapFlip(bool flipModel) noexcept {
    nativeRequested=Cfg().nativePresent12 && !Cfg().frameD3D12;
    if(!edf::Matches(image,kCreateCall,kCreateSig,sizeof(kCreateSig)) ||
       (!presentInstalled && !edf::Matches(image,kPresentFlags,kPresentSig,sizeof(kPresentSig)))) {
        Log("FLIP the swap chain's creation or Present is not where docs/re/frame-pacing-re.md has them: blt model kept");
        return false;
    }
    // The creation: `movabs rax,hook; jmp rax`, called in place of `mov rax,[rcx]; call [rax+50h]` (the hook returns to
    // the game as CreateSwapChain would).
    unsigned char jump[12]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto hook=reinterpret_cast<std::uintptr_t>(&CreateSwapChainHook);
    std::memcpy(jump+2,&hook,sizeof(hook));
    void* const createStub=edf::AllocateNearCode(image+kCreateCall,jump,sizeof(jump));
    if(!createStub)return false;
    // The Present first: tearingFlags is 0 until a chain with tearing exists.
    if(!InstallPresent())return false;
    // The colour-only clear also precedes the game's ordinary blt HUD.
    Log("FLIP colour clear isolated=%d",InstallColourClear());
    // The flip model is a developer switch (the review of #386): a windowed chain with tearing that the game turns
    // exclusive in place (SetFullscreenState at 0x111CAC3 / 0x111BF4D, no rebuild) fails its Present with the tearing
    // flag; the rebuild 0x111B220 leaves +0x90 null when both creations fail; a minimised window's waitable object never
    // fires. None of it is tested on the real game: players keep the game's blt chain (sync interval 1 is enough for
    // the display's refresh rate).
    if(!flipModel)return true;
    if(edf::Matches(image,kColourCall-sizeof(kColourArgs),kColourArgs,sizeof(kColourArgs)) &&
       edf::Matches(image,kColourCall,kColourSig,sizeof(kColourSig))) {
        // Restore the displaced rcx=rbx (chain), preserve edx/r8/r9.
        unsigned char leaf[]={0x48,0x8B,0xCB,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
        const auto fn=reinterpret_cast<std::uintptr_t>(&ColourHook);
        std::memcpy(leaf+5,&fn,sizeof(fn));
        void* const stub=edf::AllocateNearCode(image+kColourCall,leaf,sizeof(leaf));
        colourHook=stub && callTo(kColourCall,stub,kColourSig);
    }
    if(colourHook) {
        hudHooks=InstallHudSamples();
        Log("FLIP HUD samples installed=%d",hudHooks);
    }
    return callTo(kCreateCall,createStub,kCreateSig);
}
}  // namespace crew
