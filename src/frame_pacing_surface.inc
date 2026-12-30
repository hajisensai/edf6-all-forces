// Included in frame_pacing.cpp's anonymous namespace. Enabled by one
// hidden, pre-armed offline process only. Do not change the desktop,
// window size, enumeration of display modes, input or saved options.
namespace trialsurface {
using Size=pacing::TrialExtent;
using ReadSize=void(*)(unsigned*,unsigned*);
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr auto full=pacing::kMeasureExtent;
constexpr unsigned kPhysical=0x1183310,kVisible=0x1183260,kContent=0x11832A0;
constexpr unsigned kOriginX=0x1183250,kOriginY=0x1183290;
constexpr unsigned kFrameEnd=0x11A30BC;
bool requested=false;
std::atomic<bool> active{false};
struct Snapshot {
    Size source,client,visible,content,offset;
    HWND window=nullptr;
    unsigned mode=0;
    bool device=false,wide=false;
} setup;

bool Requested() noexcept {
    wchar_t value[32]{};
    const DWORD n=GetEnvironmentVariableW(L"EDF6_MEASURE_SURFACE",value,32);
    if(!n || n>=32 || std::wcscmp(value,L"3840x2160x8"))return false;
    const auto& c=Cfg();
    const bool ok=pacing::MeasurementSurface(true,c.enabled,c.debug,
        c.perfCombat || c.perfProbe>0 || c.gpuFxProbe,c.nativePresent12,c.frameD3D12,
        c.perfMsaa!=0,MsaaSession(),EdfVrInstalled());
    if(!ok)Log("PERF SURFACE refused reason=measurement-gate");
    return ok;
}
bool OfflineLaunch() noexcept {
    const auto driver=GetModuleHandleW(L"EDF6Autopilot.dll");
    if(!driver || !MsaaSession())return false;
    const auto address=GetProcAddress(driver,"EDF6Autopilot_OfflineRunV1");
    using Verify=bool(__cdecl*)() noexcept;
    Verify verify=nullptr;
    static_assert(sizeof(address)==sizeof(verify));
    std::memcpy(&verify,&address,sizeof(verify));
    return verify && verify();
}
Size Original(unsigned getter) noexcept {
    Size result{};
    reinterpret_cast<ReadSize>(image+getter)(&result.w,&result.h);
    return result;
}
using ReadOrigin=unsigned(*)();
Size WindowOrigin() noexcept {
    return {reinterpret_cast<ReadOrigin>(image+kOriginX)(),reinterpret_cast<ReadOrigin>(image+kOriginY)()};
}
bool PhysicalUnchanged() noexcept {
    return Original(kPhysical)==setup.source && (!setup.wide ||
           (Original(kVisible)==setup.visible && Original(kContent)==setup.content && WindowOrigin()==setup.offset));
}
bool HiddenWindow(HWND window,Size& size) noexcept {
    RECT client{},bounds{};
    DWORD process=0;
    if(!window || !GetWindowThreadProcessId(window,&process) || process!=GetCurrentProcessId() ||
       !GetClientRect(window,&client) || !GetWindowRect(window,&bounds) ||
       client.right<=client.left || client.bottom<=client.top)return false;
    size={unsigned(client.right-client.left),unsigned(client.bottom-client.top)};
    const int x=GetSystemMetrics(SM_XVIRTUALSCREEN),y=GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int width=GetSystemMetrics(SM_CXVIRTUALSCREEN),height=GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return width>0 && height>0 && (bounds.left>=x+width || bounds.right<=x || bounds.top>=y+height || bounds.bottom<=y);
}
struct Site { unsigned call,getter,fingerprint; };
// Eight bytes of argument setup and the original E8 at each call.
// Do not redirect the global getters. In particular 0xDE0C3 records
// options, and 0x111A9A7/0x111C464/0x111C788 query real display modes.
constexpr Site kSites[]={
    // Safe frame, device, mode checks, scratch creation and frame-end recheck.
    {0x1118473,0x1183310,0x9ADDA38C},
    {0x111B48D,0x1183310,0x6519F31D},
    {0x111C62A,0x1183310,0x9665EA17},
    {0x111C8A7,0x1183310,0xB8C81C08},
    {0x1127546,0x1183310,0x979CFA47},
    {0x11A30BC,0x1183310,0x98769DE4},
    // UI draw-space transforms. Mouse and keyboard paths stay physical.
    {0x7D5BD0,0x1183310,0xBE874430},
    {0x95D989,0x1183310,0x6FB71A6D},
    {0x95DE95,0x1183310,0x68487F3B},
    {0x95E253,0x1183310,0xB9F32FD9},
    // Screen rectangles and camera viewports.
    {0xF7F32,0x1183260,0x208F6A6B},
    {0x70584C,0x1183260,0x8E2ABBA1},
    {0x705BA6,0x1183260,0xD2919680},
    {0x7D89FC,0x1183260,0x7AEBD981},
    {0x801596,0x1183260,0x706857DD},
    {0x118D8C2,0x1183260,0x72F8E293},
    {0x118E995,0x1183260,0x7DB62473},
    // Matching content rectangle, including the actual colour wrapper
    // whose size drives all native slot 0 view/target allocations.
    {0xF7F23,0x11832A0,0x99C96962},
    {0x1120FA6,0x11832A0,0xF771C608},
    {0x118D8B5,0x11832A0,0x6DEAB048},
    {0x118E988,0x11832A0,0xA6E0D7D9},
};
// Extra visual consumers for a wide hidden client. Never redirect the
// coordinate getters themselves. Input at 0x8150D5, 0x8150E4, 0x967DCE,
// 0x96A5CF and the saved option and monitor paths remain physical.
constexpr Site kOrigins[]={
    // End viewport, application frame rectangles and HUD clipping.
    {0xF7F37,0x1183290,0xE5DED7E9},
    {0xF7F3E,0x1183250,0xDF12CED1},
    {0x705851,0x1183290,0x6E815E32},
    {0x705858,0x1183250,0xF2013691},
    {0x705BAB,0x1183290,0x6A7784A4},
    {0x705BB2,0x1183250,0xBF787FF4},
    {0x7D90B7,0x1183250,0x1AB27829},
    {0x7D90BE,0x1183290,0x7FF7904B},
    // Swap-chain setup, renderer state and mode rechecks.
    {0x111B373,0x1183290,0x8D7C7501},
    {0x111B37B,0x1183250,0xB1C0E634},
    {0x111BE6A,0x1183290,0xC728418B},
    {0x111BE72,0x1183250,0xCC110FF7},
    {0x111C62F,0x1183290,0x48DB7EE8},
    {0x111C636,0x1183250,0x9BEC0006},
    {0x111C8AC,0x1183290,0x9A54F785},
    {0x111C8B3,0x1183250,0x545FA0B7},
    // Camera and final UI viewport. All 20 sites are verified before
    // writing even the first extent call, since their guards overlap.
    {0x118D8C7,0x1183290,0x988F5933},
    {0x118D8CE,0x1183250,0xAA5607EE},
    {0x118E99A,0x1183290,0x34DC4161},
    {0x118E9A1,0x1183250,0x480D8384},
};
static_assert(std::size(kOrigins)==20);
bool Fingerprint(unsigned start,unsigned length,unsigned expected) noexcept {
    if(!Readable(image+start,length))return false;
    unsigned hash=2166136261u;
    for(unsigned i=0;i<length;++i)hash=(hash^image[start+i])*16777619u;
    return hash==expected;
}
bool KnownLayout() noexcept {
    if(!Fingerprint(kPhysical,17,0x581156A9) || !Fingerprint(kVisible,43,0x246F2634) ||
       !Fingerprint(kContent,17,0x4BA5C935) || !Fingerprint(0x11997D1,16,0x96209AFB) ||
       !edf::Matches(image,0x7006BE,kMsaaDefaultSig,sizeof(kMsaaDefaultSig)) ||
       !edf::Matches(image,0x11A33C7,kMsaaParamSig,sizeof(kMsaaParamSig)) ||
       !edf::Matches(image,0x111B527,kMsaaDescSig,sizeof(kMsaaDescSig)) ||
       !edf::Matches(image,0x111B7D3,kMsaaEndSig,sizeof(kMsaaEndSig)) ||
       !edf::Matches(image,0x111B362,kMsaaChainSig,sizeof(kMsaaChainSig)))return false;
    for(const auto& site:kSites)if(!Fingerprint(site.call-8,13,site.fingerprint)) {
        Log("PERF SURFACE refused reason=changed-call rva=%X",site.call);
        return false;
    }
    return true;
}
bool KnownOrigins() noexcept {
    if(!Fingerprint(kOriginX,16,0x1343E885) || !Fingerprint(kOriginY,16,0xAD79AAD1) ||
       !Fingerprint(0x111B369,26,0x87D24D91) || !Fingerprint(0x11997B3,51,0x16FDA19B))return false;
    for(const auto& site:kOrigins)if(!Fingerprint(site.call-8,18,site.fingerprint)) {
        Log("PERF SURFACE refused reason=changed-origin rva=%X",site.call);
        return false;
    }
    return true;
}
template<unsigned Getter>
unsigned MeasureOrigin() noexcept {
    return active.load(std::memory_order_acquire) ? 0u : reinterpret_cast<ReadOrigin>(image+Getter)();
}
void AuditFrame() noexcept;
template<unsigned Getter,bool FrameEnd=false>
void Measure(unsigned* w,unsigned* h) noexcept {
    if constexpr(FrameEnd)if(active.load(std::memory_order_acquire))AuditFrame();
    if(!active.load(std::memory_order_acquire)) {
        reinterpret_cast<ReadSize>(image+Getter)(w,h);
        return;
    }
    *w=full.w;*h=full.h;
}
bool Arm(void* renderer,void* params) noexcept {
    if(renderer!=image+kRenderer || !params || !Readable(params,sizeof(pacing::DeviceParams)) ||
       !batchReady.load(std::memory_order_acquire) || !KnownLayout()) {
        Log("PERF SURFACE refused reason=layout-or-world");
        return false;
    }
    setup.window=At<HWND>(params,8);
    setup.mode=At<unsigned>(params,0x24);
    setup.source=Original(kPhysical);
    setup.visible=Original(kVisible);setup.content=Original(kContent);
    setup.wide=setup.source==pacing::kWideClient;
    if(setup.wide && !KnownOrigins()) {
        Log("PERF SURFACE refused reason=wide-layout");
        return false;
    }
    setup.offset=setup.wide ? WindowOrigin() : Size{};
    const bool hidden=HiddenWindow(setup.window,setup.client),offline=OfflineLaunch();
    const auto samples=At<unsigned>(params,0x10),quality=At<unsigned>(params,0x14);
    const bool ready=pacing::MeasurementWindow(setup.source,setup.visible,setup.content,setup.mode,samples,quality,
                                               hidden,offline,setup.client,setup.offset);
    Log("PERF SURFACE request=3840x2160x8 source=%ux%u client=%ux%u mode=%u samples=%u quality=%08X "
        "hidden=%d driver=%d eligible=%d",setup.source.w,setup.source.h,setup.client.w,setup.client.h,
        setup.mode,samples,quality,hidden,offline,ready);
    if(!ready)return false;
    // Install with forwarding enabled. If any write is refused, all
    // earlier hooks keep calling the original getters for this process.
    for(const auto& site:kSites) {
        ReadSize handler=site.call==kFrameEnd ? &Measure<kPhysical,true> :
            site.getter==kPhysical ? &Measure<kPhysical> : site.getter==kVisible ? &Measure<kVisible> : &Measure<kContent>;
        bool changed=false;
        if(!edf::RedirectCall(image+site.call,image+site.getter,reinterpret_cast<void*>(handler),changed) || !changed) {
            Log("PERF SURFACE refused reason=site rva=%X",site.call);return false;
        }
    }
    if(setup.wide)for(const auto& site:kOrigins) {
        const ReadOrigin handler=site.getter==kOriginX ? &MeasureOrigin<kOriginX> : &MeasureOrigin<kOriginY>;
        bool changed=false;
        if(!edf::RedirectCall(image+site.call,image+site.getter,reinterpret_cast<void*>(handler),changed) || !changed) {
            Log("PERF SURFACE refused reason=origin-site rva=%X",site.call);return false;
        }
    }
    active.store(true,std::memory_order_release);
    return true;
}
bool Surface(const Byte* wrapper,Size& extent,UINT& samples,DXGI_FORMAT& format) noexcept {
    if(!wrapper || !Readable(wrapper,0x18))return false;
    const auto* const record=At<const Byte*>(wrapper,0x10);
    if(!record || !Readable(record,0x28))return false;
    auto* const texture=At<ID3D11Texture2D*>(record,0);
    if(!texture || !Readable(texture,sizeof(void*)))return false;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    extent={desc.Width,desc.Height};samples=desc.SampleDesc.Count;format=desc.Format;
    return extent.w==At<unsigned>(record,0x20) && extent.h==At<unsigned>(record,0x24);
}
void ReportDevice(void* renderer,bool made) noexcept {
    if(!made) {
        active.store(false,std::memory_order_release);
        Log("PERF SURFACE refused reason=device-init");return;
    }
    auto* chain=At<IDXGISwapChain*>(renderer,kRendererChain);
    DXGI_SWAP_CHAIN_DESC desc{};
    ComPtr<ID3D11Texture2D> source;
    ComPtr<ID3D12Resource> back;
    if(!chain || FAILED(chain->GetDesc(&desc)) || FAILED(CaptureBackBuffer(chain,&source)) ||
       !source || FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back))) || !back) {
        Log("PERF SURFACE refused reason=back-buffer");return;
    }
    D3D11_TEXTURE2D_DESC colour{};source->GetDesc(&colour);
    const auto physical=back->GetDesc();
    const Size internal{At<unsigned>(renderer,0x44),At<unsigned>(renderer,0x48)};
    Size client{},wrapper{};
    UINT samples=0;DXGI_FORMAT format{};
    const bool held=Surface(At<const Byte*>(renderer,0xA0),wrapper,samples,format);
    const bool same=HiddenWindow(setup.window,client) && client==setup.client && PhysicalUnchanged();
    // The renderer stores top and left at 0x50 and 0x54 respectively.
    const Size origin{At<unsigned>(renderer,0x54),At<unsigned>(renderer,0x50)};
    if(setup.wide)Log("PERF SURFACE isolate=%ux%u visible=%ux%u content=%ux%u offset=%u,%u "
                      "visual=%ux%u origin=%u,%u sites=%u",setup.source.w,setup.source.h,
                      setup.visible.w,setup.visible.h,setup.content.w,setup.content.h,setup.offset.w,setup.offset.h,
                      internal.w,internal.h,origin.w,origin.h,unsigned(std::size(kOrigins)));
    setup.device=(!setup.wide || origin==Size{}) && held && wrapper==full && samples==8 && format==colour.Format &&
        desc.OutputWindow==setup.window && desc.SampleDesc.Count==1 && physical.Format==desc.BufferDesc.Format &&
        colour.Format==physical.Format && physical.Width==full.w &&
        pacing::MeasurementResult(internal,{colour.Width,colour.Height},colour.SampleDesc.Count,
            {desc.BufferDesc.Width,desc.BufferDesc.Height},{unsigned(physical.Width),physical.Height},
            physical.SampleDesc.Count,desc.Windowed!=FALSE,same);
    Log("PERF SURFACE device=%ux%u wrapper=%ux%u colour=%ux%ux%u chain=%ux%ux%u present=%llux%ux%u "
        "client=%ux%u unchanged=%d verified=%d",internal.w,internal.h,wrapper.w,wrapper.h,
        colour.Width,colour.Height,colour.SampleDesc.Count,desc.BufferDesc.Width,desc.BufferDesc.Height,
        desc.SampleDesc.Count,static_cast<unsigned long long>(physical.Width),physical.Height,physical.SampleDesc.Count,
        client.w,client.h,same,setup.device);
}
// Two extra, read-only surveys bracket the bounded software sample.
// Re-read the swap chain and both D3D12 resources on its render thread.
// This has its own log namespace and cannot fill a missing whole-run sample.
void WindowOutput(ID3D11DeviceContext* dc,unsigned edge,const D3D11_VIEWPORT& vp,UINT count,bool correct) noexcept {
    auto* chain=At<IDXGISwapChain*>(image+kRenderer,kRendererChain);
    DXGI_SWAP_CHAIN_DESC desc{};
    ComPtr<ID3D11Texture2D> source;
    ComPtr<ID3D12Resource> back[2];
    const char* label=edge==1 ? "before" : "after";
    if(!chain || FAILED(chain->GetDesc(&desc)) || FAILED(CaptureBackBuffer(chain,&source)) || !source ||
       desc.BufferCount!=2 || FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back[0]))) || !back[0] ||
       FAILED(chain->GetBuffer(1,IID_PPV_ARGS(&back[1]))) || !back[1] || back[0].Get()==back[1].Get()) {
        Log("RVIEW output=%s verified=0",label);return;
    }
    ComPtr<ID3D11Device> owner;
    ComPtr<ID3D11DeviceContext> context;
    source->GetDevice(&owner);
    if(owner)owner->GetImmediateContext(&context);
    D3D11_TEXTURE2D_DESC c{};source->GetDesc(&c);
    unsigned matched=0;
    for(const auto& slot:back) {
        const auto surface=slot->GetDesc();
        if(surface.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && surface.Width==full.w &&
           surface.Height==full.h && surface.Format==c.Format && surface.DepthOrArraySize==1 &&
           surface.MipLevels==1 && surface.SampleDesc.Count==1 && !surface.SampleDesc.Quality)++matched;
    }
    const bool valid=correct && matched==2 && context.Get()==dc && desc.OutputWindow==setup.window &&
        desc.Windowed && desc.SwapEffect==DXGI_SWAP_EFFECT_FLIP_DISCARD && desc.SampleDesc.Count==1 &&
        !desc.SampleDesc.Quality && desc.BufferDesc.Width==full.w && desc.BufferDesc.Height==full.h &&
        c.Width==full.w && c.Height==full.h && c.MipLevels==1 && c.ArraySize==1 &&
        c.Format==desc.BufferDesc.Format && c.SampleDesc.Count==8 && c.SampleDesc.Quality==UINT_MAX;
    Log("RVIEW output=%s chain=%ux%ux%u buffers=%u/%u flip=%u windowed=%d colour=%ux%ux%u "
        "format=%u quality=%08X viewport=%.0fx%.0f origin=%.0f,%.0f count=%u sameContext=%d verified=%d",
        label,desc.BufferDesc.Width,desc.BufferDesc.Height,desc.SampleDesc.Count,matched,desc.BufferCount,
        unsigned(desc.SwapEffect),desc.Windowed,c.Width,c.Height,c.SampleDesc.Count,unsigned(c.Format),
        c.SampleDesc.Quality,double(vp.Width),double(vp.Height),double(vp.TopLeftX),double(vp.TopLeftY),count,
        context.Get()==dc,valid);
}
void Viewport(ID3D11DeviceContext* dc,const void* commander) noexcept {
    if(!dc || !commander || At<unsigned>(commander,0xE4)!=0)return;
    D3D11_VIEWPORT vp{};UINT count=1;
    dc->RSGetViewports(&count,&vp);
    const bool correct=count==1 && vp.TopLeftX==0.f && vp.TopLeftY==0.f &&
                       vp.Width==float(full.w) && vp.Height==float(full.h);
    const auto edge=windowEdge.exchange(0,std::memory_order_acq_rel);
    if(wantViewport.exchange(false,std::memory_order_acq_rel)) {
        Log("PERF SURFACE viewport=%.0fx%.0f origin=%.0f,%.0f count=%u verified=%d",
            double(vp.Width),double(vp.Height),double(vp.TopLeftX),double(vp.TopLeftY),count,correct);
    }
    if(edge)WindowOutput(dc,edge,vp,count,correct);
}
unsigned CountPlanes(const Byte* owner,unsigned first,unsigned count,Size expected,DXGI_FORMAT format) noexcept {
    if(!owner)return 0;
    unsigned matched=0;
    for(unsigned i=0;i<count;++i) {
        Size size{};UINT samples=0;DXGI_FORMAT type{};
        if(Surface(owner+first+0x20*i,size,samples,type) && size==expected && samples==1 &&
           (format==DXGI_FORMAT_UNKNOWN || format==type))++matched;
    }
    return matched;
}
void AuditFrame() noexcept {
    // Game thread, after the frame has been handed to the renderer.
    // Read actual texture descriptors only from the live primary slot.
    static unsigned frame=0;
    static bool reported=false,seen=false,sentBefore=false,sentAfter=false;
    const bool regular=++frame%((reported) ? 600u : 30u)==0;
    const bool capture=coverage::Requested(),recording=capture && coverage::Enabled();
    if(recording)seen=true;
    const bool before=capture && !seen && !sentBefore && regular;
    const bool after=capture && seen && !recording && !sentAfter && !windowEdge.load(std::memory_order_acquire);
    if(!regular && !after)return;
    if(!ConfirmedOfflineSession()) {
        if(InSession()) {
            active.store(false,std::memory_order_release);
            wantViewport.store(false,std::memory_order_release);
            windowEdge.store(0,std::memory_order_release);
            Log("PERF SURFACE refused reason=network");
        }
        return;
    }
    if(!setup.device)return;
    const auto* system=At<const Byte*>(image,0x20B2958);
    const auto* scratch=At<const Byte*>(image,0x2139A98);
    if(!system || !Readable(system+0x4D0,0x188))return;
    const auto* slot=system+0x4D0;
    if(!At<std::uint64_t>(slot,0x20) || !At<void*>(slot,0x28))return;
    const auto* buffers=At<const Byte*>(slot,0x178);
    if(!buffers || !Readable(buffers,0x128) || !scratch || !Readable(scratch+0xBD8,0x80))return;
    const Size render{At<unsigned>(slot,0x44),At<unsigned>(slot,0x48)};
    const Size area{At<unsigned>(slot,0x3C),At<unsigned>(slot,0x40)};
    Size client{};
    const Size origin{At<unsigned>(slot,0x34),At<unsigned>(slot,0x38)};
    const Size screen{At<unsigned>(image+kRenderer,0x54),At<unsigned>(image+kRenderer,0x50)};
    const bool same=HiddenWindow(setup.window,client) && client==setup.client && PhysicalUnchanged();
    const auto hdr=CountPlanes(slot,0x68,3,full,DXGI_FORMAT_R16G16B16A16_FLOAT)+
                   CountPlanes(slot,0xD0,2,full,DXGI_FORMAT_R16G16B16A16_FLOAT);
    const auto depth=CountPlanes(slot,0x110,2,full,DXGI_FORMAT_R32_TYPELESS);
    const auto mrt=CountPlanes(buffers,0x18,8,full,DXGI_FORMAT_UNKNOWN);
    const auto half=CountPlanes(scratch,0xBD8,4,{full.w/2,full.h/2},DXGI_FORMAT_R16G16B16A16_FLOAT);
    const bool valid=same && area==full && render==full && hdr==5 && depth==2 && mrt==8 && half==4 &&
                     (!setup.wide || (origin==Size{} && screen==Size{}));
    if(before || after) {
        const bool exact=valid && origin==Size{} && screen==Size{};
        Log("RVIEW targets=%s extent=%ux%u rect=%ux%u hdr=%u/5 depth=%u/2 gbuffer=%u/8 "
            "scratch=%u/4 slot=%u,%u renderer=%u,%u client=%ux%u physical=%d offline=1 verified=%d",
            before?"before":"after",render.w,render.h,area.w,area.h,hdr,depth,mrt,half,
            origin.w,origin.h,screen.w,screen.h,client.w,client.h,same,exact);
        if(before)sentBefore=true;else sentAfter=true;
        if(exact)windowEdge.store(before?1u:2u,std::memory_order_release);
    }
    if(!regular)return;
    if(setup.wide && (valid || !reported))
        Log("PERF SURFACE slotOrigin=%u,%u screenOrigin=%u,%u physical=%d",origin.w,origin.h,screen.w,screen.h,same);
    if(valid || !reported)Log("PERF SURFACE targets=%ux%u rect=%ux%u hdr=%u/5 depth=%u/2 gbuffer=%u/8 "
        "scratch=%u/4 half=1920x1080 client=%ux%u unchanged=%d offline=1 verified=%d",render.w,render.h,
        area.w,area.h,hdr,depth,mrt,half,client.w,client.h,same,valid);
    if(!valid && reported)Log("PERF SURFACE refused reason=target-change");
    reported=valid;
    if(valid)wantViewport.store(true,std::memory_order_release);
}
} // namespace trialsurface
