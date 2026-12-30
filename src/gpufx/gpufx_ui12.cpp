// Native execution of the game's six-vertex fullscreen mask. The caller
// has already checked the shader bytes, IA layout producer and draw site.
// D3D12 touches only private surfaces. D3D11 owns all original resources,
// including the DSV compression state used by subsequent game draws.
#include "../render_transfer11.h"
#include "gpufx_ui12.h"
#include "gpufx_retire12.h"
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace crew::ui12 {
namespace {
using Microsoft::WRL::ComPtr;
using Resource=ComPtr<ID3D12Resource>;
using Texture=ComPtr<ID3D11Texture2D>;
using Byte=unsigned char;
bool Refuse(Evidence& e,const char* why,HRESULT hr=E_INVALIDARG) noexcept {
    e.failure=why;e.hr=hr;return false;
}
template<class View> bool TextureOf(View* view,Texture& target,D3D11_TEXTURE2D_DESC& d) noexcept {
    ComPtr<ID3D11Resource> r;
    if(!view)return false;
    view->GetResource(&r);
    if(!r || FAILED(r.As(&target)))return false;
    target->GetDesc(&d);
    return d.Width && d.Height && d.MipLevels==1 && d.ArraySize==1 && d.SampleDesc.Count==1 &&
           !d.SampleDesc.Quality && d.Usage==D3D11_USAGE_DEFAULT && d.CPUAccessFlags==0;
}
unsigned PixelBytes(DXGI_FORMAT f) noexcept {
    switch(f) {
    case DXGI_FORMAT_R8_UNORM:return 1;
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_D16_UNORM:return 2;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_D32_FLOAT:return 4;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:return 8;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:return 16;
    default:return 0;
    }
}
DXGI_FORMAT Family(DXGI_FORMAT f) noexcept {
    switch(f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_UNORM:return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:return DXGI_FORMAT_B8G8R8A8_TYPELESS;
    case DXGI_FORMAT_D32_FLOAT:return DXGI_FORMAT_R32_TYPELESS;
    case DXGI_FORMAT_D16_UNORM:return DXGI_FORMAT_R16_TYPELESS;
    case DXGI_FORMAT_D24_UNORM_S8_UINT:return DXGI_FORMAT_R24G8_TYPELESS;
    default:return f;
    }
}
bool Compatible(DXGI_FORMAT resource,DXGI_FORMAT view) noexcept {
    return PixelBytes(view) && (resource==view || resource==Family(view));
}
struct Key {
    UINT w=0,h=0,sw=0,sh=0;
    DXGI_FORMAT rt=DXGI_FORMAT_UNKNOWN,z=DXGI_FORMAT_UNKNOWN,input=DXGI_FORMAT_UNKNOWN;
    D3D11_SAMPLER_DESC sampler{};
    D3D11_RENDER_TARGET_BLEND_DESC blend{};
    D3D11_DEPTH_STENCIL_DESC test{};
    D3D11_RASTERIZER_DESC raster{};
    D3D11_VIEWPORT view{};
    D3D11_RECT clip{};
    UINT mask=0,stencil=0;
    float factors[4]{};
    FullQuad positions{};
    UINT16 indices[6]{};
    UINT indexed=0; // Key is compared by bytes. Avoid trailing bool padding.
    bool FamilyOf(const Key& b) const noexcept {
        return w==b.w && h==b.h && sw==b.sw && sh==b.sh && rt==b.rt && z==b.z &&
               input==b.input && indexed==b.indexed;
    }
    bool Same(const Key& b) const noexcept {
        // Ignore structure padding written by the driver, not any state
        // that affects rasterization or sampling. Compare actual bytes for
        // every float and the complete uploaded geometry, never a digest.
        return FamilyOf(b) && mask==b.mask && stencil==b.stencil &&
               !std::memcmp(&sampler,&b.sampler,sizeof(sampler)) &&
               !std::memcmp(&blend,&b.blend,offsetof(D3D11_RENDER_TARGET_BLEND_DESC,RenderTargetWriteMask)+1) &&
               !std::memcmp(&test,&b.test,offsetof(D3D11_DEPTH_STENCIL_DESC,StencilWriteMask)+1) &&
               !std::memcmp(&test.FrontFace,&b.test.FrontFace,sizeof(test.FrontFace)) &&
               !std::memcmp(&test.BackFace,&b.test.BackFace,sizeof(test.BackFace)) &&
               !std::memcmp(&raster,&b.raster,sizeof(raster)) &&
               !std::memcmp(&view,&b.view,sizeof(view)) && !std::memcmp(&clip,&b.clip,sizeof(clip)) &&
               !std::memcmp(factors,b.factors,sizeof(factors)) &&
               !std::memcmp(positions,b.positions,VertexBytes()) &&
               (!indexed || !std::memcmp(indices,b.indices,sizeof(indices)));
    }
    UINT VertexBytes() const noexcept {return indexed ? UINT(sizeof(IndexedQuad::vertices)) : UINT(sizeof(positions));}
};
struct Command {
    Key key{};
    Texture source,colour,depth;
    ComPtr<ID3D11ShaderResourceView> sampledView;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    const IndexedQuad* indexed=nullptr;
    Permit permit{};
    bool Capture(ID3D11DeviceContext* dc,const FullQuad& vertices,Evidence& out) noexcept {
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return Refuse(out,"immediate");
        ComPtr<ID3D11GeometryShader> gs;
        ComPtr<ID3D11HullShader> hs;
        ComPtr<ID3D11DomainShader> ds;
        ComPtr<ID3D11Predicate> predicate;
        ComPtr<ID3D11Buffer> vb;
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        UINT stride=0,offset=0;
        dc->IAGetInputLayout(&layout);
        dc->IAGetPrimitiveTopology(&topology);
        dc->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        dc->VSGetShader(&vs,nullptr,nullptr);
        dc->PSGetShader(&ps,nullptr,nullptr);
        dc->GSGetShader(&gs,nullptr,nullptr);
        dc->HSGetShader(&hs,nullptr,nullptr);
        dc->DSGetShader(&ds,nullptr,nullptr);
        BOOL pred=FALSE;
        dc->GetPredication(&predicate,&pred);
        if(!vs || !ps || !layout || !vb || stride!=sizeof(FullVertex) || predicate || gs || ds || hs ||
           topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)return Refuse(out,"program or topology");
        D3D11_BUFFER_DESC v{};
        vb->GetDesc(&v);
        key.indexed=indexed!=nullptr;
        if(v.ByteWidth<key.VertexBytes() || offset>v.ByteWidth-key.VertexBytes())
            return Refuse(out,"vertex extent");
        if(indexed) {
            ComPtr<ID3D11Buffer> ib;DXGI_FORMAT type{};UINT start=0;
            dc->IAGetIndexBuffer(&ib,&type,&start);
            if(offset || v.ByteWidth!=key.VertexBytes() || !ib || start || type!=DXGI_FORMAT_R16_UINT)
                return Refuse(out,"index format");
            D3D11_BUFFER_DESC d{};ib->GetDesc(&d);
            if(d.ByteWidth!=sizeof(key.indices))return Refuse(out,"index extent");
            for(auto i:indexed->indices)if(i>=4)return Refuse(out,"index range");
            std::memcpy(key.positions,indexed->vertices,sizeof(indexed->vertices));
            std::memcpy(key.indices,indexed->indices,sizeof(key.indices));
        } else std::memcpy(key.positions,vertices,sizeof(key.positions));
        for(const auto& pt:key.positions)
            if(!std::isfinite(pt.x+pt.y+pt.z+pt.u+pt.v))return Refuse(out,"coordinates");

        ComPtr<ID3D11RenderTargetView> rt;
        ComPtr<ID3D11DepthStencilView> z;
        ID3D11RenderTargetView* views[8]{};
        dc->OMGetRenderTargets(8,views,&z);
        rt.Attach(views[0]);
        bool extra=false;
        for(unsigned i=1;i<8;++i)if(views[i]){views[i]->Release();extra=true;}
        if(extra || !rt)return Refuse(out,"single target");
        if(indexed && z)return Refuse(out,"indexed depth");
        D3D11_RENDER_TARGET_VIEW_DESC rtv{};
        D3D11_TEXTURE2D_DESC shape{};
        rt->GetDesc(&rtv);
        key.rt=rtv.Format;
        if(rtv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || !TextureOf(rt.Get(),colour,shape) ||
           !Compatible(shape.Format,key.rt))return Refuse(out,"RTV shape");
        out.width=key.w=shape.Width;out.height=key.h=shape.Height;out.samples=shape.SampleDesc.Count;
        out.colour=unsigned(key.rt);
        auto& srv=sampledView;
        dc->PSGetShaderResources(0,1,&srv);
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        if(!srv)return Refuse(out,"missing source");
        srv->GetDesc(&sv);key.input=sv.Format;
        if(sv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || sv.Texture2D.MostDetailedMip!=0 ||
           (sv.Texture2D.MipLevels!=1 && sv.Texture2D.MipLevels!=UINT_MAX) || !TextureOf(srv.Get(),source,shape) ||
           !Compatible(shape.Format,key.input) || source.Get()==colour.Get())return Refuse(out,"source shape");
        out.source=unsigned(sv.Format);key.sw=shape.Width;key.sh=shape.Height;
        ComPtr<ID3D11SamplerState> samp;
        dc->PSGetSamplers(0,1,&samp);
        if(!samp)return Refuse(out,"sampler");
        samp->GetDesc(&key.sampler);
        ComPtr<ID3D11BlendState> blend;
        dc->OMGetBlendState(&blend,key.factors,&key.mask);
        D3D11_BLEND_DESC bd{};
        if(blend) {
            blend->GetDesc(&bd);
            ComPtr<ID3D11BlendState1> b1;
            if(SUCCEEDED(blend.As(&b1))) {
                D3D11_BLEND_DESC1 desc{};
                b1->GetDesc1(&desc);
                if(desc.RenderTarget[0].LogicOpEnable)return Refuse(out,"logic op");
            }
            if(bd.AlphaToCoverageEnable)return Refuse(out,"alpha coverage");
        } else bd.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        key.blend=bd.RenderTarget[0];
        ComPtr<ID3D11DepthStencilState> depthState;
        dc->OMGetDepthStencilState(&depthState,&key.stencil);
        if(depthState)depthState->GetDesc(&key.test);
        else {
            key.test.DepthEnable=TRUE;key.test.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
            key.test.DepthFunc=D3D11_COMPARISON_LESS;
        }
        if(key.test.StencilEnable)return Refuse(out,"stencil");
        if(z && key.test.DepthEnable) {
            D3D11_DEPTH_STENCIL_VIEW_DESC zv{};z->GetDesc(&zv);
            key.z=zv.Format;out.z=unsigned(key.z);
            if(zv.Format!=DXGI_FORMAT_D32_FLOAT || zv.Flags || zv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D ||
               !TextureOf(z.Get(),depth,shape) || !Compatible(shape.Format,key.z) ||
               shape.Width!=key.w || shape.Height!=key.h || depth.Get()==source.Get())
                return Refuse(out,"private DSV shape");
        }
        ComPtr<ID3D11RasterizerState> raster;
        dc->RSGetState(&raster);
        if(raster) {
            raster->GetDesc(&key.raster);
            ComPtr<ID3D11RasterizerState1> r1;
            if(SUCCEEDED(raster.As(&r1))) {
                D3D11_RASTERIZER_DESC1 desc{};
                r1->GetDesc1(&desc);
                if(desc.ForcedSampleCount)return Refuse(out,"forced samples");
            }
            ComPtr<ID3D11RasterizerState2> r2;
            if(SUCCEEDED(raster.As(&r2))) {
                D3D11_RASTERIZER_DESC2 desc{};r2->GetDesc2(&desc);
                if(desc.ConservativeRaster!=D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF)
                    return Refuse(out,"conservative raster");
            }
        } else {
            key.raster.FillMode=D3D11_FILL_SOLID;key.raster.CullMode=D3D11_CULL_BACK;
            key.raster.DepthClipEnable=TRUE;
        }
        UINT count=1;
        dc->RSGetViewports(&count,&key.view);
        if(count!=1 || !(key.view.Width>0 && key.view.Height>0))return Refuse(out,"viewport");
        key.clip={0,0,LONG(key.w),LONG(key.h)};
        if(key.raster.ScissorEnable) {
            count=1;dc->RSGetScissorRects(&count,&key.clip);
            if(count!=1)return Refuse(out,"scissor");
        }
        return true;
    }
};

// A transfer resource is always private to this pass. No external
// depth state or game-owned RTV enters the command list.
struct Bridge {
    Resource gpu;
    Texture host;
    bool Create(ID3D11Device* d,ID3D12Device* native,UINT w,UINT h,DXGI_FORMAT view,bool z) noexcept {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;desc.Format=Family(view);
        desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|(z ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET);
        desc.MiscFlags=post12::kSharedFlags;
        return SUCCEEDED(d->CreateTexture2D(&desc,nullptr,&host)) && post12::AttachShared(host.Get()) &&
               post12::BorrowShared(host.Get(),native,&gpu);
    }
};

struct Snapshot {
    Texture before,actual,trial;
    unsigned pitch=0,height=0;
    bool Init(ID3D11Device* device,ID3D11Texture2D* texture,DXGI_FORMAT view) noexcept {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.BindFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        pitch=desc.Width*PixelBytes(view);height=desc.Height;
        return SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&before)) &&
               SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&actual)) &&
               SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&trial));
    }
    bool Compare(ID3D11DeviceContext* dc,Evidence& e,bool depth) noexcept {
        ID3D11Texture2D* src[]={before.Get(),actual.Get(),trial.Get()};
        D3D11_MAPPED_SUBRESOURCE rows[3]{};
        unsigned n=0;
        for(;n<3;++n)if(FAILED(dc->Map(src[n],0,D3D11_MAP_READ,0,&rows[n])))break;
        bool valid=n==3;
        if(valid)for(auto& row:rows)valid=valid && row.pData && row.RowPitch>=pitch;
        if(valid) {
            const auto ptr=[&](unsigned plane,unsigned y) noexcept {
                return static_cast<const Byte*>(rows[plane].pData)+std::size_t(rows[plane].RowPitch)*y;
            };
            UINT64 delta=0,diff=0;
            for(unsigned y=0;y<height;++y) {
                const auto* old=ptr(0,y);const auto* ref=ptr(1,y);const auto* other=ptr(2,y);
                if(std::memcmp(old,ref,pitch))for(unsigned x=0;x<pitch;++x)delta+=(old[x]!=ref[x]);
                if(std::memcmp(ref,other,pitch))for(unsigned x=0;x<pitch;++x)diff+=(ref[x]!=other[x]);
            }
            e.different+=diff;e.bytes+=UINT64(height)*pitch;
            (depth ? e.changedZ : e.changed)+=delta;
        }
        while(n)dc->Unmap(src[--n],0);
        return valid;
    }
};
#include "gpufx_ui12_mask_check.inc"
struct Link {
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D11Fence> alias;
    // Error paths only. If a live queue fails its normal Signal, use
    // the completed producer wait plus a second value to drain the list
    // before any host alias is released or a private target is reused.
    void DrainAfterSignalError(ID3D12Device* device,ID3D12CommandQueue* queue,UINT64 next) const noexcept {
        if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(fence.Get(),next+1)))
            fence->SetEventOnCompletion(next+1,nullptr);
    }
    HRESULT Wait(ID3D12Device* device,ID3D11DeviceContext4* dc,UINT64 next) const noexcept {
        const auto hr=crew::coverage::Host11(crew::coverage::HostStage::ui,dc).Wait(alias.Get(),next);
        if(FAILED(hr) && SUCCEEDED(device->GetDeviceRemovedReason()))fence->SetEventOnCompletion(next,nullptr);
        return hr;
    }
    bool Create(ID3D12Device* device,ID3D11Device5* host) noexcept {
        HANDLE handle=nullptr;
        if(FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence))) ||
           FAILED(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle)))return false;
        const auto hr=host->OpenSharedFence(handle,IID_PPV_ARGS(&alias));
        CloseHandle(handle);
        return SUCCEEDED(hr);
    }
};
struct Packet {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 sequence=0;
};
} // namespace

struct Compositor::State {
    Key key{};
    Pair original{};
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Device5> host;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12DescriptorHeap> inputs,filters,colours,depths;
    Bridge sampled,colour,z;
    ComPtr<ID3D11ShaderResourceView> directView;
    bool BorrowSource(const Command& c) noexcept {
        Resource alias;
        if(!post12::BorrowShared(c.source.Get(),device.Get(),&alias))return false;
        const auto desc=alias->GetDesc();
        if(desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.Width!=key.sw || desc.Height!=key.sh ||
           desc.DepthOrArraySize!=1 || desc.MipLevels!=1 || desc.SampleDesc.Count!=1 || desc.SampleDesc.Quality ||
           !Compatible(desc.Format,key.input) || (desc.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
           !(desc.Flags&D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS))return false;
        sampled.gpu=std::move(alias);
        return true;
    }
    bool DirectMatches(const Command& c) const noexcept {
        if(!directView)return true;
        Resource current;
        return c.sampledView.Get()==directView.Get() && c.source.Get()==sampled.host.Get() &&
               post12::BorrowShared(c.source.Get(),device.Get(),&current) && current.Get()==sampled.gpu.Get();
    }
    Resource vertices;
    Link started,done;
    ComPtr<ID3D11DeviceContext> owner;
    retire12::ReturnFence retirement;
    Packet packets[3];
    UINT64 sequence=0;
    bool approved=false,rejected=false,busy=false;
    bool Same(const Command& c,const Pair& code,ID3D11DeviceContext* context) const noexcept {
        return dc.Get()==context && c.layout.Get()==layout.Get() && c.vs.Get()==vs.Get() && c.ps.Get()==ps.Get() &&
            key.Same(c.key) && code.vs.data==original.vs.data && code.ps.data==original.ps.data &&
            code.vs.bytes==original.vs.bytes && code.ps.bytes==original.ps.bytes;
    }
    bool Complete() const noexcept {
        return !sequence || (done.fence && done.fence->GetCompletedValue()>=sequence);
    }
    ~State() noexcept {
        if(Complete())return;
        // Teardown only. No wait in a live draw, busy ring or view change.
        HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!event)return;
        if(SUCCEEDED(done.fence->SetEventOnCompletion(sequence,event)))WaitForSingleObject(event,INFINITE);
        CloseHandle(event);
    }
    bool Heap(ComPtr<ID3D12DescriptorHeap>& heap,D3D12_DESCRIPTOR_HEAP_TYPE type,bool shader=false) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC d{};d.Type=type;d.NumDescriptors=1;
        d.Flags=shader ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        return SUCCEEDED(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&heap)));
    }
    bool Targets(const Command& command,bool mayBorrow,Evidence& e) noexcept {
        if(!Heap(inputs,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,true) ||
           !Heap(colours,D3D12_DESCRIPTOR_HEAP_TYPE_RTV))return Refuse(e,"view heaps");
        // Only a live SRV that the owner has already exported is eligible.
        // The source stays read-only. Neither game-owned attachment is imported.
        if(mayBorrow && BorrowSource(command)) {
            sampled.host=command.source;
            directView=command.sampledView;
        } else if(!sampled.Create(host.Get(),device.Get(),key.sw,key.sh,key.input,false))return Refuse(e,"input bridge");
        const auto format=(!key.indexed && key.rt==DXGI_FORMAT_R16G16B16A16_FLOAT && key.z==DXGI_FORMAT_D32_FLOAT) ?
            DXGI_FORMAT_R16G16B16A16_TYPELESS:key.rt;
        if(!colour.Create(host.Get(),device.Get(),key.w,key.h,format,false)) {
            colour={};
            if(format==key.rt || !colour.Create(host.Get(),device.Get(),key.w,key.h,key.rt,false))
                return Refuse(e,"colour bridge");
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Format=key.input;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
        device->CreateShaderResourceView(sampled.gpu.Get(),&srv,inputs->GetCPUDescriptorHandleForHeapStart());
        D3D12_RENDER_TARGET_VIEW_DESC rtv{};
        rtv.Format=key.rt;rtv.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
        device->CreateRenderTargetView(colour.gpu.Get(),&rtv,colours->GetCPUDescriptorHandleForHeapStart());
        if(key.z!=DXGI_FORMAT_UNKNOWN) {
            if(!Heap(depths,D3D12_DESCRIPTOR_HEAP_TYPE_DSV) ||
               !z.Create(host.Get(),device.Get(),key.w,key.h,key.z,true))return Refuse(e,"depth bridge");
            D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
            dsv.Format=key.z;dsv.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
            device->CreateDepthStencilView(z.gpu.Get(),&dsv,depths->GetCPUDescriptorHandleForHeapStart());
        }
        return true;
    }
    bool Streams(Evidence& e) noexcept {
        if(!Heap(filters,D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,true))return Refuse(e,"sampler heap");
        D3D12_SAMPLER_DESC sampler{};
        const auto& s=key.sampler;
        sampler.Filter=D3D12_FILTER(s.Filter);
        sampler.AddressU=D3D12_TEXTURE_ADDRESS_MODE(s.AddressU);
        sampler.AddressV=D3D12_TEXTURE_ADDRESS_MODE(s.AddressV);
        sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE(s.AddressW);
        sampler.MipLODBias=s.MipLODBias;sampler.MaxAnisotropy=s.MaxAnisotropy;
        sampler.ComparisonFunc=D3D12_COMPARISON_FUNC(s.ComparisonFunc);
        std::memcpy(sampler.BorderColor,s.BorderColor,sizeof(s.BorderColor));
        sampler.MinLOD=s.MinLOD;sampler.MaxLOD=s.MaxLOD;
        device->CreateSampler(&sampler,filters->GetCPUDescriptorHandleForHeapStart());
        D3D12_RESOURCE_DESC vb{};
        vb.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        vb.Width=key.VertexBytes()+(key.indexed?sizeof(key.indices):0);vb.Height=1;
        vb.DepthOrArraySize=vb.MipLevels=1;vb.SampleDesc.Count=1;vb.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=D3D12_HEAP_TYPE_UPLOAD;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        auto hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&vb,D3D12_RESOURCE_STATE_GENERIC_READ,
                                              nullptr,IID_PPV_ARGS(&vertices));
        if(FAILED(hr))return Refuse(e,"vertex buffer",hr);
        D3D12_RANGE empty{};
        void* mapped=nullptr;
        if(FAILED(hr=vertices->Map(0,&empty,&mapped)))return Refuse(e,"vertex mapping",hr);
        std::memcpy(mapped,key.positions,key.VertexBytes());
        if(key.indexed)std::memcpy(static_cast<Byte*>(mapped)+key.VertexBytes(),key.indices,sizeof(key.indices));
        vertices->Unmap(0,nullptr);
        return true;
    }
    bool Pipeline(HMODULE runtime,Evidence& e) noexcept {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Refuse(e,"signature entry");
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,0,0,0}};
        D3D12_ROOT_PARAMETER items[2]{};
        for(unsigned j=0;j<2;++j) {
            items[j].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            items[j].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
            items[j].DescriptorTable={1,&ranges[j]};
        }
        D3D12_ROOT_SIGNATURE_DESC sig{};
        sig.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        sig.NumParameters=2;sig.pParameters=items;
        ComPtr<ID3DBlob> raw;
        auto hr=serialize(&sig,D3D_ROOT_SIGNATURE_VERSION_1,&raw,nullptr);
        if(FAILED(hr) || FAILED(hr=device->CreateRootSignature(0,raw->GetBufferPointer(),raw->GetBufferSize(),
                                                               IID_PPV_ARGS(&root))))return Refuse(e,"root signature",hr);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature=root.Get();p.VS={original.vs.data,original.vs.bytes};p.PS={original.ps.data,original.ps.bytes};
        p.SampleMask=key.mask;p.SampleDesc.Count=1;
        p.NumRenderTargets=1;p.RTVFormats[0]=key.rt;p.DSVFormat=key.z;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        const D3D12_INPUT_ELEMENT_DESC ia[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        p.InputLayout={ia,2};
        const auto& r=key.raster;
        auto& raster=p.RasterizerState;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        raster.AntialiasedLineEnable=r.AntialiasedLineEnable;
        auto& ds=p.DepthStencilState;
        ds.DepthEnable=key.z!=DXGI_FORMAT_UNKNOWN;
        ds.DepthWriteMask=ds.DepthEnable ? D3D12_DEPTH_WRITE_MASK(key.test.DepthWriteMask) : D3D12_DEPTH_WRITE_MASK_ZERO;
        ds.DepthFunc=ds.DepthEnable ? D3D12_COMPARISON_FUNC(key.test.DepthFunc) : D3D12_COMPARISON_FUNC_ALWAYS;
        ds.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        ds.BackFace=ds.FrontFace;
        const auto& b=key.blend;
        auto& mix=p.BlendState.RenderTarget[0];
        mix.BlendEnable=b.BlendEnable;mix.RenderTargetWriteMask=b.RenderTargetWriteMask;
        mix.LogicOp=D3D12_LOGIC_OP_NOOP;
        mix.SrcBlend=b.BlendEnable ? D3D12_BLEND(b.SrcBlend) : D3D12_BLEND_ONE;
        mix.DestBlend=b.BlendEnable ? D3D12_BLEND(b.DestBlend) : D3D12_BLEND_ZERO;
        mix.BlendOp=b.BlendEnable ? D3D12_BLEND_OP(b.BlendOp) : D3D12_BLEND_OP_ADD;
        mix.SrcBlendAlpha=b.BlendEnable ? D3D12_BLEND(b.SrcBlendAlpha) : D3D12_BLEND_ONE;
        mix.DestBlendAlpha=b.BlendEnable ? D3D12_BLEND(b.DestBlendAlpha) : D3D12_BLEND_ZERO;
        mix.BlendOpAlpha=b.BlendEnable ? D3D12_BLEND_OP(b.BlendOpAlpha) : D3D12_BLEND_OP_ADD;
        hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&pipeline));
        return SUCCEEDED(hr) || Refuse(e,"pipeline",hr);
    }
    bool Init(ID3D11DeviceContext* context,const Command& c,const Pair& code,bool mayBorrow,Evidence& e) noexcept {
        key=c.key;original=code;vs=c.vs;ps=c.ps;layout=c.layout;
        ComPtr<ID3D11Device> base;
        owner=context;context->GetDevice(&base);
        if(!base || FAILED(base.As(&host)) || FAILED(context->QueryInterface(IID_PPV_ARGS(&dc))))
            return Refuse(e,"graphics context");
        const auto runtime=post12::Runtime12();
        auto hr=dx12::Hub::Acquire(base.Get(),device,queue);
        if(FAILED(hr))return Refuse(e,"native hub",hr);
        if(!started.Create(device.Get(),host.Get()) || !done.Create(device.Get(),host.Get()))return Refuse(e,"fences");
        return Targets(c,mayBorrow,e) && Streams(e) && Pipeline(runtime,e);
    }
    // Share private attachments only when the device, dimensions, typed
    // views and imported source match. No duplicate full-sized colour or
    // depth allocations. A queue and its 11->12->11 waits preserve order
    // even when different variants have lists in flight simultaneously.
    bool Variant(const State& first,const Command& c,const Pair& code,Evidence& e) noexcept {
        if(!first.key.FamilyOf(c.key) || !first.DirectMatches(c))return Refuse(e,"variant inputs");
        key=c.key;original=code;vs=c.vs;ps=c.ps;layout=c.layout;
        owner=first.owner;host=first.host;dc=first.dc;device=first.device;queue=first.queue;
        inputs=first.inputs;colours=first.colours;depths=first.depths;
        sampled=first.sampled;colour=first.colour;z=first.z;directView=first.directView;
        if(!started.Create(device.Get(),host.Get()) || !done.Create(device.Get(),host.Get()))
            return Refuse(e,"variant fences");
        return Streams(e) && Pipeline(post12::Runtime12(),e);
    }
    bool Record(Packet& entry,Evidence& e) noexcept {
        if(entry.list){e.reused=true;return true;}
        constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
        auto hr=device->CreateCommandAllocator(direct,IID_PPV_ARGS(&entry.allocator));
        if(FAILED(hr) || FAILED(hr=device->CreateCommandList(0,direct,entry.allocator.Get(),pipeline.Get(),
                                                            IID_PPV_ARGS(&entry.list))))return Refuse(e,"commands",hr);
        auto* list=entry.list.Get();
        constexpr auto idle=D3D12_RESOURCE_STATE_COMMON,shader=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto rt=D3D12_RESOURCE_STATE_RENDER_TARGET,write=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        D3D12_RESOURCE_BARRIER barriers[3]{};
        auto prepare=[&](UINT index,ID3D12Resource* r,D3D12_RESOURCE_STATES next) {
            auto& b=barriers[index];b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,idle,next};
        };
        prepare(0,sampled.gpu.Get(),shader);prepare(1,colour.gpu.Get(),rt);
        if(z.gpu)prepare(2,z.gpu.Get(),write);
        const UINT n=z.gpu ? 3u : 2u;
        list->ResourceBarrier(n,barriers);
        list->SetGraphicsRootSignature(root.Get());
        ID3D12DescriptorHeap* heaps[]={inputs.Get(),filters.Get()};
        list->SetDescriptorHeaps(2,heaps);
        list->SetGraphicsRootDescriptorTable(0,inputs->GetGPUDescriptorHandleForHeapStart());
        list->SetGraphicsRootDescriptorTable(1,filters->GetGPUDescriptorHandleForHeapStart());
        const auto rtv=colours->GetCPUDescriptorHandleForHeapStart();
        D3D12_CPU_DESCRIPTOR_HANDLE dsv{};
        if(depths)dsv=depths->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1,&rtv,FALSE,depths ? &dsv : nullptr);
        list->OMSetBlendFactor(key.factors);
        list->OMSetStencilRef(key.stencil);
        const auto& v=key.view;
        const D3D12_VIEWPORT view{v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth};
        list->RSSetViewports(1,&view);
        list->RSSetScissorRects(1,&key.clip);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_VERTEX_BUFFER_VIEW vb{vertices->GetGPUVirtualAddress(),key.VertexBytes(),sizeof(FullVertex)};
        list->IASetVertexBuffers(0,1,&vb);
        if(key.indexed) {
            const D3D12_INDEX_BUFFER_VIEW ib{vertices->GetGPUVirtualAddress()+key.VertexBytes(),
                                             sizeof(key.indices),DXGI_FORMAT_R16_UINT};
            list->IASetIndexBuffer(&ib);
            list->DrawIndexedInstanced(6,1,0,0,0);
        } else list->DrawInstanced(6,1,0,0);
        for(unsigned i=0;i<n;++i)std::swap(barriers[i].Transition.StateBefore,barriers[i].Transition.StateAfter);
        list->ResourceBarrier(n,barriers);
        hr=list->Close();
        return SUCCEEDED(hr) || Refuse(e,"close",hr);
    }
    bool Run(const Command& c,bool allowCommit,Evidence& e) noexcept {
        e.known=approved;
        if(rejected || busy)return Refuse(e,"closed candidate");
        e.directSource=directView.Get()!=nullptr;
        const auto complete=done.fence->GetCompletedValue();
        if(complete==UINT64_MAX){rejected=true;return Refuse(e,"removed device",DXGI_ERROR_DEVICE_REMOVED);}
        Packet* entry=nullptr;
        for(auto& p:packets)if(!p.sequence || p.sequence<=complete){entry=&p;break;}
        if(!entry)return Refuse(e,"in flight",DXGI_ERROR_WAS_STILL_DRAWING);
        if(!Record(*entry,e)){rejected=true;return false;}
        Snapshot rgb,depth;
        e.proof=!approved;
        if(approved && !allowCommit)return false;
        if(!c.permit.Current() || (c.indexed && !c.indexed->Current()))return Refuse(e,"session",E_ABORT);
        MaskCheck compare;
        const bool hdrProof=e.proof && !key.indexed && key.rt==DXGI_FORMAT_R16G16B16A16_FLOAT &&
                            key.z==DXGI_FORMAT_D32_FLOAT;
        if(hdrProof && !MaskCheck::Reserve(key.w,key.h,1)) {
            rejected=true;return Refuse(e,"mask proof budget",E_OUTOFMEMORY);
        }
        const bool compact=hdrProof && compare.Init(host.Get(),colour.host.Get(),z.host.Get());
        // Never hold a partially allocated GPU proof alongside a legacy
        // capture on a device lacking one of the typed views.
        if(hdrProof && !compact) {
            compare={};
            if(!MaskCheck::Reserve(key.w,key.h,3)) {
                rejected=true;return Refuse(e,"mask readback budget",E_OUTOFMEMORY);
            }
        }
        if(e.proof && !compact && (!rgb.Init(host.Get(),c.colour.Get(),key.rt) ||
                      (c.depth && !depth.Init(host.Get(),c.depth.Get(),key.z)))) {
            rejected=true;return Refuse(e,"private reference");
        }
        retirement.touched=true;
        if(e.proof && !compact) {
            crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(rgb.before.Get(),c.colour.Get());
            if(c.depth)crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(depth.before.Get(),c.depth.Get());
        }
        // Read exactly what the original draw would have sampled this
        // frame. The later D3D11 copy is on the same immediate context.
        if(!directView)crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(sampled.host.Get(),c.source.Get());
        crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(colour.host.Get(),c.colour.Get());
        if(c.depth)crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(z.host.Get(),c.depth.Get());
        const auto next=sequence+1;
        HRESULT hr=crew::coverage::Host11(crew::coverage::HostStage::ui,dc).Signal(started.alias.Get(),next);
        if(FAILED(hr)){rejected=true;return Refuse(e,"signal source",hr);}
        crew::coverage::Host11(crew::coverage::HostStage::ui,dc).Flush();
        hr=queue->Wait(started.fence.Get(),next);
        if(FAILED(hr)){rejected=true;return Refuse(e,"wait source",hr);}
        ID3D12CommandList* list=entry->list.Get();
        queue->ExecuteCommandLists(1,&list);
        e.issued=true;retirement.unconfirmed=true;
        hr=queue->Signal(done.fence.Get(),next);
        if(FAILED(hr)){
            started.DrainAfterSignalError(device.Get(),queue.Get(),next);
            retirement.unconfirmed=started.fence->GetCompletedValue()<next+1;
            rejected=true;return Refuse(e,"signal mask",hr);
        }
        sequence=entry->sequence=next;retirement.unconfirmed=false;
        hr=done.Wait(device.Get(),dc.Get(),next);
        if(FAILED(hr)){rejected=true;return Refuse(e,"wait mask",hr);}
        if(!c.permit.Current() || (c.indexed && !c.indexed->Current()))return Refuse(e,"session",E_ABORT);
        if(e.proof) {
            // Reference remains the one and only draw on the host
            // image. A failed readback must never draw a second time.
            if(compact)compare.Compare(dc.Get(),c,e,0);
            if(key.indexed) {
                // Validate the published texture too. Restore every
                // original pixel before blending the reference.
                crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(c.colour.Get(),colour.host.Get());
                crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(rgb.trial.Get(),c.colour.Get());
                crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(c.colour.Get(),rgb.before.Get());
                dc->DrawIndexed(6,0,0);
            } else dc->Draw(6,0);
            e.consumed=true;
            bool read=false;
            if(compact) {
                compare.Compare(dc.Get(),c,e,1);
                read=compare.Read(dc.Get(),e);
            } else {
                crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(rgb.actual.Get(),c.colour.Get());
                if(!key.indexed)crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(rgb.trial.Get(),colour.host.Get());
                if(c.depth) {
                    crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(depth.actual.Get(),c.depth.Get());
                    crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(depth.trial.Get(),z.host.Get());
                }
                read=rgb.Compare(dc.Get(),e,false) && (!c.depth || depth.Compare(dc.Get(),e,true));
            }
            if(!read) {
                Refuse(e,"readback");rejected=true;
            } else if(e.different) {
                Refuse(e,"different",E_FAIL);rejected=true;
            } else if(e.Exact()) {
                approved=true;
            }
            e.known=approved;
        } else {
            // A private, already approved command produced both images.
            // Keep the D3D11 DSV exclusively on its original device.
            crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(c.colour.Get(),colour.host.Get());
            if(c.depth)crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(c.depth.Get(),z.host.Get());
            e.consumed=e.committed=true;
        }
        return e.consumed;
    }
};

Compositor::Compositor() noexcept=default;
Compositor::~Compositor() noexcept=default;
bool Compositor::CanRetire(ID3D11DeviceContext* context) const noexcept {
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    for(UINT i=0;i<used_;++i)
        if(context!=slots_[i]->owner.Get() || !slots_[i]->Complete())return false;
    return true;
}
bool Compositor::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!CanRetire(context))return false;
    bool complete=true;
    for(UINT i=0;i<used_;++i) {
        auto& s=*slots_[i];s.busy=true;
        if(!s.retirement.Poll(context,s.owner.Get(),s.dc.Get(),s.started.fence.Get(),s.started.alias.Get(),
                              s.done.fence.Get(),s.sequence))complete=false;
    }
    return complete;
}
bool Compositor::Retire() noexcept {
    bool idle=true;
    for(UINT i=0;i<used_;++i) {
        auto& slot=*slots_[i];slot.busy=true;
        if(slot.directView) {
            // Lists keep the native import alive. Release all retained host
            // views immediately so a swapchain recreation cannot be pinned.
            slot.directView.Reset();slot.sampled.host.Reset();
        }
        if(!slot.Complete())idle=false;
    }
    if(!idle)return false;
    for(UINT i=0;i<used_;++i){slots_[i].reset();history_[i]={};}
    used_=0;
    return true;
}
bool Compositor::Reset() noexcept {
    privateOnly_=false;changes_=0;ordinal_=0;
    return Retire();
}
bool Compositor::Take(ID3D11DeviceContext* dc,const Pair& code,const FullQuad& vertices,
                      bool allowCommit,Evidence& e,Permit permit) noexcept {
    return Submit(dc,code,vertices,nullptr,allowCommit,e,permit);
}
bool Compositor::TakeIndexed(ID3D11DeviceContext* dc,const Pair& code,const IndexedQuad& quad,
                             bool allowCommit,Evidence& e) noexcept {
    const FullQuad empty{};
    return Submit(dc,code,empty,&quad,allowCommit,e,{});
}
bool Compositor::Submit(ID3D11DeviceContext* dc,const Pair& code,const FullQuad& vertices,
                        const IndexedQuad* indexed,bool allowCommit,Evidence& e,Permit permit) noexcept {
    e={};
    if(!permit.Current())return Refuse(e,"session",E_ABORT);
    Command current;
    current.permit=permit;
    current.indexed=indexed;
    if(!code.vs.data || !code.vs.bytes || !code.ps.data || !code.ps.bytes)return Refuse(e,"shader data");
    if(!current.Capture(dc,vertices,e))return false;
    const auto ordinal=++ordinal_;
    // Changing the source identity invalidates *every* certificate that
    // referred to the import. A private snapshot is re-proved for this
    // generation. An alternating blend state needs no such invalidation.
    if(used_) {
        auto& first=*slots_[0];
        const bool sourceChanged=!first.DirectMatches(current);
        const bool shapes=first.dc.Get()!=dc || !first.key.FamilyOf(current.key);
        const bool indexedChange=indexed && !first.Same(current,code,dc);
        if(first.busy || sourceChanged || shapes || indexedChange) {
            if(!indexed && changes_>=2) {
                e.saturated=true;
                return Refuse(e,"attachment change budget");
            }
            if(sourceChanged)privateOnly_=true;
            if(!Retire())return Refuse(e,"view changed",DXGI_ERROR_WAS_STILL_DRAWING);
            if(!indexed)++changes_;
        }
    }
    UINT slot=0;
    while(slot<used_ && !slots_[slot]->Same(current,code,dc))++slot;
    e.cached=slot<used_;
    if(!e.cached) {
        if(used_==capacity_) {
            e.saturated=true;
            return Refuse(e,"mask key capacity");
        }
        std::unique_ptr<State> next(new(std::nothrow) State);
        if(!next)return Refuse(e,"state allocation",E_OUTOFMEMORY);
        if(used_) {
            if(!next->Variant(*slots_[0],current,code,e))return false;
        } else if(!next->Init(dc,current,code,!privateOnly_,e))return false;
        slots_[slot]=std::move(next);++used_;
        e.revalidated=privateOnly_;
        auto& h=history_[slot];
        h.blend=current.key.blend.BlendEnable!=FALSE;
        h.source=current.key.blend.SrcBlend;h.destination=current.key.blend.DestBlend;
        h.depth=current.key.test.DepthFunc;
    }
    e.key=slot+1;
    auto& h=history_[slot];
    auto& active=*slots_[slot];
    const bool taken=active.Run(current,allowCommit,e);
    h.Record(ordinal,taken,e);
    if(!indexed && h.empty>=3)active.rejected=true;
    return taken;
}
} // namespace crew::ui12

#include "gpufx_ui12_ms.inc"
#include "gpufx_ui12_trails.inc"
#include "gpufx_ui12_hud.inc"
