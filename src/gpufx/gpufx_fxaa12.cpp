// 0x11785F0 is a single-sample FXAA draw between two HDR viewport
// textures. It does not replace multisample scene rendering or a resolve.
#include "../render_transfer11.h"
#include "gpufx_fxaa12.h"
#include <dxgi1_4.h>
#include <cmath>
#include <cstring>
#include <new>

namespace crew::fxaa12 {
bool Verified(const void* bytes,const Location& location) noexcept {
    if(!bytes || !location.bytes)return false;
    UINT value=2166136261u;
    const auto* data=static_cast<const unsigned char*>(bytes);
    for(UINT j=0;j<location.bytes;++j)value=(value^data[j])*16777619u;
    return value==location.hash;
}
bool Quartet(const ui12::IndexedQuad& quad) noexcept {
    UINT used=0;
    for(auto i:quad.indices) {
        if(i>=4)return false;
        used|=1u<<i;
    }
    for(UINT a:{0u,3u}) {
        const auto* t=quad.indices+a;
        if(t[0]==t[1] || t[0]==t[2] || t[1]==t[2])return false;
    }
    for(const auto& v:quad.vertices)if(!std::isfinite(v.x+v.y+v.z+v.u+v.v))return false;
    return used==15;
}
namespace {
using Microsoft::WRL::ComPtr;
bool Fail(ui12::Evidence& e,const char* stage,HRESULT hr=E_INVALIDARG) noexcept {
    e.hr=hr;e.failure=stage;return false;
}
constexpr auto format=DXGI_FORMAT_R16G16B16A16_FLOAT;
struct Inputs {
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> vb,ib;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11ShaderResourceView> source;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11SamplerState> sampler;
    D3D11_VIEWPORT viewport{};
    D3D11_RECT rect{};
    bool Same(const Inputs& b)const noexcept {
        return layout.Get()==b.layout.Get() && vb.Get()==b.vb.Get() && ib.Get()==b.ib.Get() &&
               vs.Get()==b.vs.Get() && ps.Get()==b.ps.Get() && source.Get()==b.source.Get() &&
               target.Get()==b.target.Get() && sampler.Get()==b.sampler.Get() &&
               !std::memcmp(&viewport,&b.viewport,sizeof(viewport)) && !std::memcmp(&rect,&b.rect,sizeof(rect));
    }
    bool Capture(ID3D11DeviceContext* dc,const Draw& d,ui12::Evidence& e) noexcept {
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || d.count!=6 || d.start || d.base ||
           d.program.vs.bytes!=programs[0].bytes || d.program.ps.bytes!=programs[1].bytes ||
           !Verified(d.program.vs.data,programs[0]) || !Verified(d.program.ps.data,programs[1]))return Fail(e,"contract");
        UINT stride=0,start=0,offset=0;
        DXGI_FORMAT index{};
        dc->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        dc->IAGetIndexBuffer(&ib,&index,&start);dc->IAGetInputLayout(&layout);
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        dc->PSGetSamplers(0,1,&sampler);dc->PSGetShaderResources(0,1,&source);
        dc->OMGetRenderTargets(1,&target,nullptr);
        UINT n=1;dc->RSGetViewports(&n,&viewport);
        if(n!=1)return Fail(e,"viewport");
        n=1;dc->RSGetScissorRects(&n,&rect);
        if(!vb || !ib || !layout || !vs || !ps || !sampler || !source || !target ||
           vb.Get()!=d.vb || ib.Get()!=d.ib || layout.Get()!=d.layout || vs.Get()!=d.vs || ps.Get()!=d.ps ||
           source.Get()!=d.source || target.Get()!=d.destination || sampler.Get()!=d.sampler ||
           stride!=sizeof(ui12::FullVertex) || offset || start || index!=DXGI_FORMAT_R16_UINT)
            return Fail(e,"bindings");
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};source->GetDesc(&srv);
        D3D11_RENDER_TARGET_VIEW_DESC rtv{};target->GetDesc(&rtv);
        ComPtr<ID3D11Resource> a,b;source->GetResource(&a);target->GetResource(&b);
        ComPtr<ID3D11Texture2D> src,dst;
        if(!a || !b || a.Get()==b.Get() || FAILED(a.As(&src)) || FAILED(b.As(&dst)))return Fail(e,"texture");
        D3D11_TEXTURE2D_DESC i{},o{};src->GetDesc(&i);dst->GetDesc(&o);
        e.width=o.Width;e.height=o.Height;e.samples=o.SampleDesc.Count;e.colour=unsigned(rtv.Format);e.source=unsigned(srv.Format);
        if(srv.Format!=format || rtv.Format!=format || srv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D ||
           rtv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || i.Format!=format || o.Format!=format ||
           !o.Width || !o.Height || i.Width!=o.Width || i.Height!=o.Height ||
           i.SampleDesc.Count!=1 || o.SampleDesc.Count!=1 || i.SampleDesc.Quality || o.SampleDesc.Quality ||
           i.ArraySize!=1 || o.ArraySize!=1 || i.MipLevels!=1 || o.MipLevels!=1)
            return Fail(e,"single-sample HDR");
        return true;
    }
};
bool Reserve(ID3D11Device* device,ui12::Evidence& e) noexcept {
    const UINT64 bytes=UINT64(e.width)*e.height*8;
    MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
    if(!GlobalMemoryStatusEx(&memory) || memory.ullAvailPageFile<bytes*5+(128ull<<20))
        return Fail(e,"commit reserve",E_OUTOFMEMORY);
    ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> parent;ComPtr<IDXGIAdapter3> adapter;
    DXGI_ADAPTER_DESC1 desc{};
    if(FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&parent)) ||
       FAILED(parent.As(&adapter)) || FAILED(adapter->GetDesc1(&desc)))return Fail(e,"adapter");
    if(!(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)) {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if(FAILED(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)) ||
           info.CurrentUsage>info.Budget || info.Budget-info.CurrentUsage<bytes*2+(32ull<<20))
            return Fail(e,"local reserve",E_OUTOFMEMORY);
    }
    return true;
}
bool Read(ID3D11Device* device,ID3D11DeviceContext* dc,ID3D11Buffer* buffer,UINT binding,void* bytes,UINT count) noexcept {
    D3D11_BUFFER_DESC d{};buffer->GetDesc(&d);
    if(d.ByteWidth!=count || d.BindFlags!=binding || d.Usage!=D3D11_USAGE_DEFAULT || d.CPUAccessFlags ||
       d.MiscFlags || d.StructureByteStride)return false;
    d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.BindFlags=0;
    ComPtr<ID3D11Buffer> staging;
    if(FAILED(device->CreateBuffer(&d,nullptr,&staging)))return false;
    crew::coverage::Host11(crew::coverage::HostStage::fxaa,dc).CopyResource(staging.Get(),buffer);
    D3D11_MAPPED_SUBRESOURCE m{};
    if(FAILED(dc->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)))return false;
    std::memcpy(bytes,m.pData,count);dc->Unmap(staging.Get(),0);
    return true;
}
}
struct Renderer::Impl {
    ComPtr<ID3D11DeviceContext> context;
    struct View {
        ui12::Compositor renderer;
        ui12::IndexedQuad quad;
        Inputs last;
        UINT64 used=0;
        unsigned empty=0;
        bool blocked=false;
    };
    // The game's four viewport slots can alternate every render. Do
    // not treat that as a device reset or re-read geometry each time.
    View views[4];
    UINT64 generation=0,serial=0;
    UINT proofs=0;
    bool Submit(ID3D11DeviceContext* dc,const Draw& d,const Inputs& inputs,ui12::Evidence& e) noexcept {
        View* selected=&views[0];
        for(auto& v:views) {
            if(v.last.Same(inputs)){selected=&v;break;}
            if(v.used<selected->used)selected=&v;
        }
        auto& v=*selected;
        auto& quad=v.quad;
        if(!v.last.Same(inputs)) {
            if(proofs>=12)return Fail(e,"view limit");
            if(!v.renderer.Reset())return Fail(e,"retiring",DXGI_ERROR_WAS_STILL_DRAWING);
            v.last=inputs;v.empty=0;v.blocked=true;
            ComPtr<ID3D11Device> device;dc->GetDevice(&device);
            if(!Reserve(device.Get(),e))return false;
            if(d.allowed && !d.allowed(d.session))return Fail(e,"session",E_ABORT);
            // These are the original viewport's 80-byte VB and 12-byte IB,
            // fixed by 0x1178510 at creation. Never embed the game's mesh.
            if(!Read(device.Get(),dc,inputs.vb.Get(),D3D11_BIND_VERTEX_BUFFER,quad.vertices,sizeof(quad.vertices)) ||
               !Read(device.Get(),dc,inputs.ib.Get(),D3D11_BIND_INDEX_BUFFER,quad.indices,sizeof(quad.indices)) ||
               !Quartet(quad))return Fail(e,"geometry");
            v.blocked=false;
        }
        if(v.blocked)return Fail(e,"unapproved",E_FAIL);
        v.used=++serial;
        quad.allowed=d.allowed;quad.session=d.session;
        const bool consumed=v.renderer.TakeIndexed(dc,d.program,quad,true,e);
        if(e.proof) {
            ++proofs;
            if(e.failure || e.different || (!e.Exact() && ++v.empty>=3) || proofs>12)v.blocked=true;
        }
        return consumed;
    }
};

Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
bool Renderer::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!state_)return true;
    if(!context || state_->context.Get()!=context)return false;
    bool complete=true;
    for(auto& v:state_->views)if(!v.renderer.TryRetire(context))complete=false;
    if(complete)Reset();
    return complete;
}
void Renderer::Reset() noexcept {state_.reset();}
bool Renderer::Run(ID3D11DeviceContext* dc,const Draw& d,ui12::Evidence& e) noexcept {
    e={};
    if(d.allowed && !d.allowed(d.session))return Fail(e,"session",E_ABORT);
    Inputs inputs;
    if(!inputs.Capture(dc,d,e))return false;
    if(!state_ || state_->context.Get()!=dc || state_->generation!=d.session) {
        state_.reset(new(std::nothrow) Impl);
        if(!state_)return Fail(e,"allocation",E_OUTOFMEMORY);
        state_->context=dc;state_->generation=d.session;
    }
    return state_->Submit(dc,d,inputs,e);
}
} // namespace crew::fxaa12
