#include "occlusion.h"
#include "occlusion_logic.h"
#include "occlusion_shader.h"
#include "view_events.h"
#include "measure.h"
#include "../config.h"
#include "../plugin_log.h"
#include "edf/layout.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <chrono>

namespace crew::scenedraw {
namespace occlusion {
namespace {
using edf::At;
using Microsoft::WRL::ComPtr;
using Clock=std::chrono::steady_clock;
using Frame=std::uint64_t;
constexpr unsigned kView=0xE0;

struct Slot {
    ComPtr<ID3D11Texture2D> texture;
    Frame pending=0;
    Camera camera{};
    Constants grid{};
};
struct History {
    void* key=nullptr;
    Frame used=0,frame=0,built=0;
    Slot slots[3];
    Pyramid pyramid;
    void Invalidate() noexcept {
        for(auto& slot:slots)slot.pending=0;
        built=0;
        pyramid.valid=false;
    }
};
struct Resources {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11Texture2D> copy,output;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    D3D11_TEXTURE2D_DESC desc{};
    UINT sourceWidth=0,sourceHeight=0,sourceSamples=0;
};
struct View {
    void* key;
    const unsigned char* view;
    Frame frame;
    bool debug;
    bool counted=false;
};
struct Stats {
    Clock::time_point since=Clock::now();
    unsigned views=0,unusable=0,usable=0;
    Frame tested=0,hidden=0,age=0;
    Clock::duration elapsed{};
};
History histories[4];
Frame serial=0;
Resources gpu;
std::vector<View> stack;
Stats stats;
bool enabled=false;
std::atomic<bool> resetRequested{false};

// The view and opaque producers are installed only at load. A live ini
// change can disable them but cannot supply a missing hook.
bool Ready(const Config& cfg) noexcept {
    return cfg.enabled && cfg.sceneOcclusion==3 && cfg.gpuFx && cfg.frameRateCap &&
        ViewsInstalled() && opaqueInstalled.load(std::memory_order_acquire) &&
        sceneFrame.load(std::memory_order_acquire)!=0;
}

// Only the render thread owns the slots and the view stack. A mission reset
// can arrive between the view edge and collection, before the next capture.
bool CheckHistory() noexcept {
    auto* device=ViewDevice();
    const bool changed=device!=gpu.device.Get();
    if(changed || resetRequested.load(std::memory_order_acquire)) {
        resetRequested.exchange(false,std::memory_order_acq_rel);
        for(auto& h:histories) {
            h.Invalidate();
            h.key=nullptr;
            h.used=0;
            if(changed)for(auto& slot:h.slots)slot.texture.Reset();
        }
        for(auto& v:stack)v.key=nullptr;
        stats=Stats{};
        if(changed) {
            gpu=Resources{};
            gpu.device=device;
            if(device)device->GetImmediateContext(&gpu.immediate);
        }
    }
    return device!=nullptr;
}

enum class Reason { target,sampling,viewport,resources,upload,readback,count };
void Reject(Reason reason,const char* why,unsigned value=0) noexcept {
    static bool reported[static_cast<unsigned>(Reason::count)]{};
    auto& once=reported[static_cast<unsigned>(reason)];
    if(!once) {
        once=true;
        Log("OCCL skipped %s (%u)",why,value);
    }
}

void Unsupported(DXGI_FORMAT format) noexcept {
    static std::vector<DXGI_FORMAT> reported;
    if(std::find(reported.begin(),reported.end(),format)!=reported.end())return;
    reported.push_back(format);
    Log("OCCL skipped depth format (%u)",format);
}

History& BeginHistory(void* key,Frame frame) noexcept {
    History* h=histories;
    for(auto& item:histories) {
        if(item.key==key) {h=&item;break;}
        if(item.used<h->used)h=&item;
    }
    if(h->key!=key) {
        h->Invalidate();
        h->key=key;
    }
    h->used=++serial;
    h->frame=frame;
    if(frame-h->built>3)h->pyramid.valid=false;
    for(auto& slot:h->slots)if(frame-slot.pending>3)slot.pending=0;
    return *h;
}

History* Current(const unsigned char* view) noexcept {
    if(stack.empty() || stack.back().view!=view || !stack.back().key || !CheckHistory())return nullptr;
    for(auto& h:histories)if(h.key==stack.back().key && h.frame==stack.back().frame)return &h;
    return nullptr;
}

void Poll(History& h) noexcept {
    // An older completed copy still helps when the newest one is in flight.
    Frame before=h.frame;
    for(;;) {
        Slot* latest=nullptr;
        for(auto& s:h.slots)
            if(s.pending && s.pending<before && (!latest || latest->pending<s.pending))latest=&s;
        if(!latest)return;
        before=latest->pending;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT hr=gpu.immediate->Map(latest->texture.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
        if(hr==DXGI_ERROR_WAS_STILL_DRAWING)continue;
        latest->pending=0;
        if(FAILED(hr)) {
            Reject(Reason::readback,"staging map",static_cast<unsigned>(hr));
            continue;
        }
        auto& p=h.pyramid;
        const auto& grid=latest->grid;
        p.camera=latest->camera;
        p.wide=grid.wide;p.high=grid.high;
        p.tileX=static_cast<float>(grid.width)/(2*grid.tile);
        p.tileY=static_cast<float>(grid.height)/(2*grid.tile);
        Build(p,static_cast<const float*>(mapped.pData),mapped.RowPitch);
        gpu.immediate->Unmap(latest->texture.Get(),0);
        h.built=before;
        for(auto& s:h.slots)if(s.pending<=before)s.pending=0;
        return;
    }
}

void ViewEdge(void* camera,unsigned char* commander,bool begin) noexcept {
    if(!begin) {
        if(stack.empty())return;
        const bool debug=stack.back().debug;
        stack.pop_back();
        if(debug && stats.views && Clock::now()-stats.since>=std::chrono::seconds(5)) {
            Log("OCCL views=%u tested=%llu hidden=%llu unusable=%u age=%.2f ms=%.3f",
                stats.views,stats.tested,stats.hidden,stats.unusable,
                stats.usable ? static_cast<double>(stats.age)/stats.usable : 0.,
                std::chrono::duration<double,std::milli>(stats.elapsed).count()/stats.views);
            stats=Stats{};
        }
        return;
    }
    const auto& cfg=Cfg();
    const auto* view=commander ? commander+kView : nullptr;
    stack.push_back({nullptr,view,0,false});
    if(!Ready(cfg)) {
        if(enabled) {
            for(auto& h:histories)h.Invalidate();
            for(auto& v:stack)v.key=nullptr;
            enabled=false;
            stats=Stats{};
        }
        return;
    }
    enabled=true;
    if(!camera || !view || At<int>(view,4)!=0)return;
    const auto start=cfg.debug ? Clock::now() : Clock::time_point{};
    const auto frame=sceneFrame.load(std::memory_order_acquire);
    if(!frame || !CheckHistory())return;
    auto& h=BeginHistory(camera,frame);
    stack.back()={camera,view,h.frame,!!cfg.debug};
    Poll(h);
    if(cfg.debug) {
        ++stats.views;
        stats.elapsed+=Clock::now()-start;
    }
}

bool Grid(ID3D11DeviceContext* context,const D3D11_TEXTURE2D_DESC& src,Constants& g) noexcept {
    UINT n=1;
    D3D11_VIEWPORT v{};
    context->RSGetViewports(&n,&v);
    if(!n || !(v.TopLeftX>=0 && v.TopLeftY>=0 && v.Width>0 && v.Height>0 &&
        v.TopLeftX+v.Width<=src.Width && v.TopLeftY+v.Height<=src.Height &&
        v.MinDepth==0 && v.MaxDepth==1))return false;
    for(float f:{v.TopLeftX,v.TopLeftY,v.Width,v.Height})if(std::floor(f)!=f)return false;
    g.left=static_cast<unsigned>(v.TopLeftX);g.top=static_cast<unsigned>(v.TopLeftY);
    g.width=static_cast<unsigned>(v.Width);g.height=static_cast<unsigned>(v.Height);
    g.tile=8;
    while(g.width>kMostWide*g.tile || g.height>kMostHigh*g.tile)g.tile+=8;
    g.wide=(g.width+g.tile-1)/g.tile;
    g.high=(g.height+g.tile-1)/g.tile;
    return true;
}

bool Prepare(D3D11_TEXTURE2D_DESC src,DXGI_FORMAT format,Slot& slot) noexcept {
    auto* device=gpu.device.Get();
    if(!gpu.shader && !CreateShader(device,&gpu.shader))return false;
    if(!gpu.constants) {
        D3D11_BUFFER_DESC cb{sizeof(Constants),D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
        if(FAILED(device->CreateBuffer(&cb,nullptr,&gpu.constants)))return false;
    }
    D3D11_TEXTURE2D_DESC reduced{kMostWide,kMostHigh,1,1,DXGI_FORMAT_R32_FLOAT,{1,0},
                              D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS,0,0};
    if(!gpu.output && FAILED(device->CreateTexture2D(&reduced,nullptr,&gpu.output)))return false;
    if(!gpu.uav && FAILED(device->CreateUnorderedAccessView(gpu.output.Get(),nullptr,&gpu.uav)))return false;
    if(!slot.texture) {
        reduced.Usage=D3D11_USAGE_STAGING;
        reduced.BindFlags=0;
        reduced.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateTexture2D(&reduced,nullptr,&slot.texture)))return false;
    }
    if(!gpu.copy || src.Width!=gpu.desc.Width || src.Height!=gpu.desc.Height ||
        src.Format!=gpu.desc.Format || src.MipLevels!=gpu.desc.MipLevels) {
        gpu.srv.Reset();
        src.Usage=D3D11_USAGE_DEFAULT;
        src.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        src.CPUAccessFlags=src.MiscFlags=0;
        if(FAILED(device->CreateTexture2D(&src,nullptr,gpu.copy.ReleaseAndGetAddressOf())))return false;
        gpu.desc=src;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format=format;
    srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels=1;
    return gpu.srv || SUCCEEDED(device->CreateShaderResourceView(gpu.copy.Get(),&srv,&gpu.srv));
}

void Dispatch(ID3D11DeviceContext* c,const Constants& g) noexcept {
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    ComPtr<ID3D11Buffer> cb;
    ID3D11ClassInstance* classes[D3D11_SHADER_MAX_INTERFACES]{};
    UINT count=D3D11_SHADER_MAX_INTERFACES;
    c->CSGetShader(&shader,classes,&count);
    c->CSGetShaderResources(0,1,&srv);
    c->CSGetUnorderedAccessViews(0,1,&uav);
    c->CSGetConstantBuffers(0,1,&cb);
    c->CSSetShader(gpu.shader.Get(),nullptr,0);
    c->CSSetShaderResources(0,1,gpu.srv.GetAddressOf());
    c->CSSetUnorderedAccessViews(0,1,gpu.uav.GetAddressOf(),nullptr);
    c->CSSetConstantBuffers(0,1,gpu.constants.GetAddressOf());
    c->Dispatch((g.wide+7)/8,(g.high+7)/8,1);
    c->CSSetConstantBuffers(0,1,cb.GetAddressOf());
    c->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
    c->CSSetShaderResources(0,1,srv.GetAddressOf());
    c->CSSetShader(shader.Get(),classes,count);
    for(UINT i=0;i<count;++i)if(classes[i])classes[i]->Release();
}

void Capture(ID3D11DeviceContext* c,History& h,const Camera& camera) noexcept {
    ComPtr<ID3D11Device> device;
    c->GetDevice(&device);
    if(device.Get()!=gpu.device.Get())return;
    ComPtr<ID3D11DepthStencilView> dsv;
    c->OMGetRenderTargets(0,nullptr,&dsv);
    if(!dsv)return Reject(Reason::target,"no depth target");
    D3D11_DEPTH_STENCIL_VIEW_DESC view{};
    dsv->GetDesc(&view);
    const bool msaa=view.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DMS ||
        view.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY;
    if(!msaa && view.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D && view.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2DARRAY)
        return Reject(Reason::target,"depth view",view.ViewDimension);
    ComPtr<ID3D11Resource> depth;
    dsv->GetResource(&depth);
    D3D11_TEXTURE2D_DESC src{};
    static_cast<ID3D11Texture2D*>(depth.Get())->GetDesc(&src);
    // Track the bound source, not the last successful copy: MSAA never reaches Prepare.
    if(src.Width!=gpu.sourceWidth || src.Height!=gpu.sourceHeight || src.SampleDesc.Count!=gpu.sourceSamples) {
        for(auto& history:histories)history.Invalidate();
        gpu.sourceWidth=src.Width;
        gpu.sourceHeight=src.Height;
        gpu.sourceSamples=src.SampleDesc.Count;
    }
    if(msaa)return Reject(Reason::sampling,"multisampled depth");
    if(view.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D || view.Texture2D.MipSlice)
        return Reject(Reason::target,"depth view",view.ViewDimension);
    if(src.SampleDesc.Count!=1 || src.ArraySize!=1)return Reject(Reason::sampling,"depth samples or array");
    Slot* freeSlot=nullptr;
    for(auto& slot:h.slots) {
        if(slot.pending==h.frame)return;
        if(!slot.pending)freeSlot=&slot;
    }
    if(!freeSlot || !Perspective(camera))return;
    const auto sourceFormat=src.Format;
    DXGI_FORMAT format;
    switch(src.Format) {
    case DXGI_FORMAT_R32_TYPELESS:case DXGI_FORMAT_D32_FLOAT:
        src.Format=DXGI_FORMAT_R32_TYPELESS;format=DXGI_FORMAT_R32_FLOAT;break;
    case DXGI_FORMAT_R24G8_TYPELESS:case DXGI_FORMAT_D24_UNORM_S8_UINT:
        src.Format=DXGI_FORMAT_R24G8_TYPELESS;format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;break;
    default:return Unsupported(src.Format);
    }
    Constants g{};
    if(!Grid(c,src,g))return Reject(Reason::viewport,"viewport");
    g.increasing=camera.proj[14]<0;
    if(!Prepare(src,format,*freeSlot))return Reject(Reason::resources,"resources");
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if(FAILED(c->Map(gpu.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped)))return Reject(Reason::upload,"constants");
    std::memcpy(mapped.pData,&g,sizeof(g));
    c->Unmap(gpu.constants.Get(),0);
    c->CopyResource(gpu.copy.Get(),depth.Get());
    Dispatch(c,g);
    const D3D11_BOX box{0,0,0,g.wide,g.high,1};
    c->CopySubresourceRegion(freeSlot->texture.Get(),0,0,0,0,gpu.output.Get(),0,&box);
    freeSlot->pending=h.frame;
    freeSlot->grid=g;
    freeSlot->camera=camera;
    static bool reported=false;
    if(!reported && Cfg().debug) {
        Log("OCCL source samples=%u format=%u",src.SampleDesc.Count,static_cast<unsigned>(sourceFormat));
        reported=true;
    }
}

void Opaque(ID3D11DeviceContext* context,const unsigned char* view) noexcept {
    if(!context || !view || !Ready(Cfg()) || At<int>(view,4)!=0)return;
    auto* h=Current(view);
    if(!h)return;
    const bool debug=stack.back().debug;
    const auto start=debug ? Clock::now() : Clock::time_point{};
    Capture(context,*h,At<Camera>(view,0x20));
    if(debug)stats.elapsed+=Clock::now()-start;
}

void Collected(void* camera,unsigned char* commander) noexcept {
    if(!camera || !commander || !Ready(Cfg()) || At<int>(commander,kView+4)!=0)return;
    auto* h=Current(commander+kView);
    if(!h || h->key!=camera)return;
    const bool debug=stack.back().debug;
    const auto start=debug ? Clock::now() : Clock::time_point{};
    const auto age=h->frame-h->built;
    Translation translation;
    const bool usable=age>0 && age<=3 &&
        Usable(h->pyramid,At<Camera>(commander,kView+0x20),static_cast<unsigned>(age),translation);
    if(debug && !stack.back().counted) {
        stack.back().counted=true;
        if(usable) {++stats.usable;stats.age+=age;}
        else ++stats.unusable;
    }
    if(usable) {
        for(unsigned offset:{0x20u,0x40u,0x60u,0xA0u}) {
            auto** nodes=At<unsigned char**>(commander,offset);
            if(!nodes)continue;
            const auto count=At<std::uint64_t>(commander,offset+0x10);
            std::uint64_t kept=0;
            for(std::uint64_t i=0;i<count;++i) {
                auto* node=nodes[i];
                if(node) {
                    float centre[3];
                    std::memcpy(centre,node+0x50,sizeof(centre));
                    if(Hidden(h->pyramid,centre,At<float>(node,0x64),translation))continue;
                }
                if(kept!=i)nodes[kept]=node;
                ++kept;
            }
            if(kept!=count)edf::Put(commander,offset+0x10,kept);
            if(debug) {stats.tested+=count;stats.hidden+=count-kept;}
        }
    }
    if(debug)stats.elapsed+=Clock::now()-start;
}
}  // namespace
}  // namespace occlusion

void ResetOcclusion() noexcept {
    occlusion::resetRequested.store(true,std::memory_order_release);
}

void RefreshOcclusion() noexcept {
    if(onCollected.load(std::memory_order_acquire)!=occlusion::Collected)return;
    enum class State { off,inactive,active };
    static std::atomic<State> previous{State::off};
    const auto& cfg=Cfg();
    const auto state=!cfg.enabled || cfg.sceneOcclusion!=3 ? State::off :
        occlusion::Ready(cfg) ? State::active : State::inactive;
    if(previous.exchange(state)==state)return;
    ResetOcclusion();
    if(state==State::inactive)Log("OCCL inactive: needs GpuFx=1 and FrameRateCap>60");
}

void InstallOcclusion() noexcept {
    // Registration is single-threaded at load. Check both exclusive slots before adding the shared edge.
    if(onCollected.load() || onOpaque.load() || !AddViewEdge(occlusion::ViewEdge)) {
        Log("OCCL skipped: callbacks occupied");
        return;
    }
    onCollected.store(occlusion::Collected,std::memory_order_release);
    onOpaque.store(occlusion::Opaque,std::memory_order_release);
    RefreshOcclusion();
}
}  // namespace crew::scenedraw
