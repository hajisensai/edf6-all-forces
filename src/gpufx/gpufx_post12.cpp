#include "../render_transfer11.h"
#include "gpufx_post12.h"
#include "gpufx_retire12.h"
#include "dx12_device.h"
#include "dx12_hub.h"
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <new>

namespace crew::post12 {
namespace {
using Microsoft::WRL::ComPtr;
constexpr unsigned kSlots=4,kDescriptors=5;
constexpr unsigned kStride=D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
constexpr auto kHdr=DXGI_FORMAT_R16G16B16A16_FLOAT;
static_assert(sizeof(Step::b2)==kStride);

struct Key {
    UINT w=0,h=0,sw=0,sh=0;
    DXGI_FORMAT scene=DXGI_FORMAT_UNKNOWN,result=DXGI_FORMAT_UNKNOWN;
    D3D11_SAMPLER_DESC sampler{};
    bool full=false;
    bool operator==(const Key& b) const noexcept {
        return w==b.w && h==b.h && sw==b.sw && sh==b.sh && full==b.full && scene==b.scene &&
               result==b.result && !std::memcmp(&sampler,&b.sampler,sizeof(sampler));
    }
};
struct Endpoints {
    Key key;
    ComPtr<ID3D11Texture2D> scene,result;
    ComPtr<ID3D11Buffer> exposure;
    UINT exposureOffset=0;
    static bool Colour(DXGI_FORMAT f) noexcept {
        return f==kHdr || f==DXGI_FORMAT_R8G8B8A8_UNORM || f==DXGI_FORMAT_R11G11B10_FLOAT ||
               f==DXGI_FORMAT_R10G10B10A2_UNORM;
    }
    static bool Texture(ID3D11Texture2D* t,UINT w,UINT h) noexcept {
        D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
        return d.Width==w && d.Height==h && d.ArraySize==1 && d.MipLevels==1 && d.SampleDesc.Count==1 &&
               d.Usage==D3D11_USAGE_DEFAULT;
    }
    static bool Belongs(ID3D11DeviceChild* resource,ID3D11Device* device) noexcept {
        ComPtr<ID3D11Device> actual;
        resource->GetDevice(&actual);
        return actual.Get()==device;
    }
    bool Read(ID3D11DeviceContext* context,const Frame& f) noexcept {
        if(!f.scene || !f.result)return false;
        ComPtr<ID3D11Device> device;context->GetDevice(&device);
        if(!device || !Belongs(f.scene,device.Get()) || !Belongs(f.result,device.Get()))return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC input{};f.scene->GetDesc(&input);
        D3D11_UNORDERED_ACCESS_VIEW_DESC output{};f.result->GetDesc(&output);
        if(input.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || input.Texture2D.MostDetailedMip ||
           output.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D || output.Texture2D.MipSlice ||
           !Colour(input.Format) || !Colour(output.Format))return false;
        ComPtr<ID3D11Resource> a,b;
        f.scene->GetResource(&a);f.result->GetResource(&b);
        if(!a || !b || a.Get()==b.Get() || FAILED(a.As(&scene)) || FAILED(b.As(&result)))return false;
        D3D11_TEXTURE2D_DESC desc{};scene->GetDesc(&desc);
        key.w=desc.Width;key.h=desc.Height;key.scene=input.Format;key.result=output.Format;
        if(!Texture(scene.Get(),key.w,key.h) || !Texture(result.Get(),key.w,key.h))return false;
        if(!f.settings)return true;
        if(!f.sampler || !f.exposureIn || !f.exposureOut)return false;
        if(!Belongs(f.sampler,device.Get()) || !Belongs(f.exposureIn,device.Get()) ||
           !Belongs(f.exposureOut,device.Get()))return false;
        key.full=true;key.sw=f.scratchWidth;key.sh=f.scratchHeight;
        f.sampler->GetDesc(&key.sampler);
        f.exposureIn->GetDesc(&input);f.exposureOut->GetDesc(&output);
        // 0x113F520 uses BUFFEREX even for structured resources. Its
        // flags must be zero: a raw byte-address view is a different ABI.
        const bool extended=input.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
        if((extended ? input.BufferEx.Flags!=0 : input.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER) ||
           output.ViewDimension!=D3D11_UAV_DIMENSION_BUFFER ||
           input.Format!=DXGI_FORMAT_UNKNOWN || output.Format!=DXGI_FORMAT_UNKNOWN || output.Buffer.Flags ||
           !(extended ? input.BufferEx.NumElements : input.Buffer.NumElements) || !output.Buffer.NumElements ||
           (extended ? input.BufferEx.FirstElement : input.Buffer.FirstElement)!=output.Buffer.FirstElement)return false;
        a.Reset();b.Reset();
        f.exposureIn->GetResource(&a);f.exposureOut->GetResource(&b);
        if(!a || a.Get()!=b.Get() || FAILED(a.As(&exposure)))return false;
        D3D11_BUFFER_DESC bd{};exposure->GetDesc(&bd);
        const auto first=output.Buffer.FirstElement;
        if(bd.Usage!=D3D11_USAGE_DEFAULT || bd.CPUAccessFlags || bd.StructureByteStride!=4 ||
           !(bd.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) || first>=bd.ByteWidth/4 ||
           output.Buffer.NumElements>bd.ByteWidth/4-first ||
           (extended ? input.BufferEx.NumElements : input.Buffer.NumElements)>bd.ByteWidth/4-first)return false;
        exposureOffset=first*4;
        return true;
    }
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> views,rtv;
    UINT viewCapacity=0;
    bool recorded=false;
    std::array<ComPtr<ID3D12Resource>,kImages> images;
    UINT64 complete=0;
};
struct Isolate {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> previous;
    Isolate(ID3D11DeviceContext4* ctx,ID3DDeviceContextState* state) noexcept : dc(ctx) {
        dc->SwapDeviceContextState(state,&previous);
        dc->ClearState();
    }
    ~Isolate() noexcept {
        dc->ClearState();
        dc->SwapDeviceContextState(previous.Get(),nullptr);
    }
};
// CopyTiles is the D3D11 buffer/texture conversion here. It defines the
// linear texel order, unlike reinterpreting an aliased tile pool. Only
// the first texel ever leaves these private allocations.
struct ExposureCopy {
    static constexpr UINT side=128,bytes=D3D11_2_TILED_RESOURCE_TILE_SIZE_IN_BYTES;
    static_assert(side*side*4==bytes);
    ComPtr<ID3D11Buffer> pool,linear;
    ComPtr<ID3D11Texture2D> tile;
    const D3D11_TILED_RESOURCE_COORDINATE origin{};
    const D3D11_TILE_REGION_SIZE region{1,FALSE,0,0,0};
    HRESULT Init(ID3D11Device5* device,ID3D11DeviceContext4* dc) noexcept {
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 options{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{DXGI_FORMAT_R32_UINT,0};
        if(FAILED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&options,sizeof(options))) ||
           options.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 ||
           FAILED(device->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof(support))) ||
           !(support.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))return DXGI_ERROR_UNSUPPORTED;
        D3D11_BUFFER_DESC b{};
        b.ByteWidth=bytes;b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        HRESULT hr=device->CreateBuffer(&b,nullptr,&pool);
        if(FAILED(hr))return hr;
        b.MiscFlags=0;
        hr=device->CreateBuffer(&b,nullptr,&linear);
        if(FAILED(hr))return hr;
        D3D11_TEXTURE2D_DESC d{};
        d.Width=d.Height=side;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R32_UINT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags=D3D11_RESOURCE_MISC_TILED;
        hr=device->CreateTexture2D(&d,nullptr,&tile);
        if(FAILED(hr))return hr;
        D3D11_PACKED_MIP_DESC packed{};
        D3D11_TILE_SHAPE shape{};
        D3D11_SUBRESOURCE_TILING sub{};
        UINT tiles=0,count=1;
        device->GetResourceTiling(tile.Get(),&tiles,&packed,&shape,&count,0,&sub);
        if(tiles!=1 || count!=1 || packed.NumPackedMips || shape.WidthInTexels!=side ||
           shape.HeightInTexels!=side || shape.DepthInTexels!=1 || sub.WidthInTiles!=1 ||
           sub.HeightInTiles!=1 || sub.DepthInTiles!=1 || sub.StartTileIndexInOverallResource)
            return DXGI_ERROR_UNSUPPORTED;
        const UINT offset=0,one=1;
        return dc->UpdateTileMappings(tile.Get(),1,&origin,&region,pool.Get(),1,nullptr,&offset,&one,0);
    }
    void Copy(ID3D11DeviceContext4* dc,const Endpoints& ep,ID3D11Texture2D* word,bool exporting) const noexcept {
        constexpr D3D11_BOX pixel{0,0,0,1,1,1},first{0,0,0,4,1,1};
        if(exporting) {
            const D3D11_BOX selected{ep.exposureOffset,0,0,ep.exposureOffset+4,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::post,dc).CopySubresourceRegion(linear.Get(),0,0,0,0,ep.exposure.Get(),0,&selected);
            crew::coverage::Host11(crew::coverage::HostStage::post,dc).CopyTiles(tile.Get(),&origin,&region,linear.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
            crew::coverage::Host11(crew::coverage::HostStage::post,dc).CopySubresourceRegion(word,0,0,0,0,tile.Get(),0,&pixel);
        } else {
            crew::coverage::Host11(crew::coverage::HostStage::post,dc).CopySubresourceRegion(tile.Get(),0,0,0,0,word,0,&pixel);
            crew::coverage::Host11(crew::coverage::HostStage::post,dc).CopyTiles(tile.Get(),&origin,&region,linear.Get(),0,D3D11_TILE_COPY_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
            crew::coverage::Host11(crew::coverage::HostStage::post,dc).CopySubresourceRegion(ep.exposure.Get(),0,ep.exposureOffset,0,0,linear.Get(),0,&first);
        }
    }
};
// Shared DX11 colour allocations have an immutable COMMON layout.
// Never bind one as a DX12 UAV. Use the same integer coordinates, LOD,
// sampler, exposure and arithmetic order in the final raster pass.
// Explicit mad() changes the last bit on some HDR values.
constexpr char kFinish[]=R"(
Texture2D<float4> Scene : register(t0);
Texture2D<float4> Wide : register(t1);
Texture2D<float4> Narrow : register(t2);
StructuredBuffer<float> Exposure : register(t3);
SamplerState PostFilter : register(s0);
cbuffer Tone : register(b2) {float4 clipWide, levelWide, clipNarrow, levelNarrow;};
float4 Cover(uint vertex:SV_VertexID):SV_Position {
    return float4(vertex==1?3:-1,vertex==2?-3:1,0,1);
}
float4 Plain(float4 location:SV_Position):SV_Target {
    return Scene.Load(int3(uint2(location.xy),0));
}
float4 Compose(float4 location:SV_Position):SV_Target {
    uint width,height;
    Scene.GetDimensions(width,height);
    uint2 pixel=uint2(location.xy);
    float2 uv=float2(pixel)/float2(width,height);
    float3 wide=Wide.SampleLevel(PostFilter,min(uv*clipWide.zw,clipWide.xy),0).rgb;
    float3 narrow=Narrow.SampleLevel(PostFilter,min(uv*clipNarrow.zw,clipNarrow.xy),0).rgb;
    float3 glow=wide*levelWide.x+narrow*levelNarrow.x;
    return float4(Scene.Load(int3(pixel,0)).rgb*Exposure[0]+glow,1);
}
)";
}

struct Renderer::Impl {
    retire12::ReturnFence retirement;
    Key key;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> shaders[kKernels],finish;
    ComPtr<ID3D12DescriptorHeap> samplers;
    ComPtr<ID3D12Resource> local[kImages],word,constants;
    ComPtr<ID3D11Texture2D> input,output,exposure;
    ExposureCopy bridge;
    Slot slots[kSlots];
    unsigned char* upload=nullptr;
    UINT64 serial=0,readyValue=0,scratchBytes=0;
    unsigned privateScratch=0;
    HRESULT error=S_OK;
    const char* fault=nullptr;
    ~Impl() noexcept {
        if(readyValue && SUCCEEDED(graphics->GetDeviceRemovedReason()) && SUCCEEDED(device->GetDeviceRemovedReason())) {
            // The DX12 completion fence precedes the DX11 copy back.
            // In particular, releasing a tile pool can unmap a tile that
            // is still queued for that copy. Retire the mapping on its
            // own context at destruction only, not on individual draws.
            if(bridge.tile && SUCCEEDED(crew::coverage::Host11(crew::coverage::HostStage::post,dc).Signal(ready11.Get(),readyValue+1))) {
                crew::coverage::Host11(crew::coverage::HostStage::post,dc).Flush();
                ready->SetEventOnCompletion(readyValue+1,nullptr);
            } else if(serial && done->GetCompletedValue()<serial) {
                crew::coverage::Host11(crew::coverage::HostStage::post,dc).Flush();
                done->SetEventOnCompletion(serial,nullptr);
            }
        }
        if(upload)constants->Unmap(0,nullptr);
    }
    bool Check(HRESULT hr,const char* stage) noexcept {
        if(SUCCEEDED(hr))return true;
        fault=stage;error=hr;return false;
    }
    bool Fence(ComPtr<ID3D12Fence>& f,ComPtr<ID3D11Fence>& other) noexcept {
        HANDLE handle=nullptr;
        if(!Check(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&f)),"post fence") ||
           !Check(device->CreateSharedHandle(f.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"post fence handle"))return false;
        const HRESULT hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&other));
        CloseHandle(handle);
        return Check(hr,"post fence import");
    }
    bool Allocate(D3D12_RESOURCE_DESC d,ComPtr<ID3D12Resource>& r,bool shared=false,bool cpu=false) noexcept {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=cpu ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
        hp.CreationNodeMask=hp.VisibleNodeMask=1;
        d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        return Check(device->CreateCommittedResource(&hp,shared ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE,&d,
                     cpu ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&r)),
                     "post GPU allocation");
    }
    bool SharedTexture(ComPtr<ID3D11Texture2D>& other,ComPtr<ID3D12Resource>& r,UINT w,UINT h,DXGI_FORMAT fmt) noexcept {
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;d.Format=fmt;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        HANDLE handle=nullptr;
        if(!Allocate(d,r,true) ||
           !Check(device->CreateSharedHandle(r.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"post texture handle"))return false;
        const HRESULT hr=graphics->OpenSharedResource1(handle,IID_PPV_ARGS(&other));
        CloseHandle(handle);
        if(!Check(hr,"post texture import"))return false;
        D3D11_TEXTURE2D_DESC got{};other->GetDesc(&got);
        return Check(got.Format==fmt && Endpoints::Texture(other.Get(),w,h) ? S_OK : E_INVALIDARG,"post texture shape");
    }
    bool Resources() noexcept {
        if(!key.full)return true;
        if(!Check(bridge.Init(graphics.Get(),dc.Get()),"post exposure tile") ||
           !SharedTexture(exposure,word,1,1,DXGI_FORMAT_R32_UINT))return false;
        D3D12_RESOURCE_DESC d{};
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;d.Height=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Format=DXGI_FORMAT_UNKNOWN;
        return Allocate(d,local[unsigned(Image::exposure)]);
    }
    bool PrivateImage(Image id,ComPtr<ID3D12Resource>& dst) noexcept {
        if(id==Image::scene)return SharedTexture(input,dst,key.w,key.h,key.scene);
        if(id==Image::result)return SharedTexture(output,dst,key.w,key.h,key.result);
        const auto extent=ScratchExtent(id,key.w,key.h,key.sw,key.sh);
        if(!extent.width || !extent.height)return Check(E_INVALIDARG,"post private extent");
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width=extent.width;d.Height=extent.height;d.Format=kHdr;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if(!Allocate(d,dst))return false;
        ++privateScratch;scratchBytes+=extent.Bytes();
        return true;
    }
    bool Borrow(ID3D11Texture2D* host,Image id,ComPtr<ID3D12Resource>& result) noexcept {
        if(!host || (id!=Image::scene && id!=Image::result))return false;
        ComPtr<ID3D12Resource> resource;
        if(!BorrowShared(host,device.Get(),&resource))return false;
        const auto d=resource->GetDesc();
        if(d.Format!=kHdr || d.DepthOrArraySize!=1 || d.MipLevels!=1 || d.SampleDesc.Count!=1 ||
           d.Width!=key.w || d.Height!=key.h)return false;
        if(id==Image::scene) {
            if(key.scene!=d.Format || (d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))return false;
        } else if(key.result!=d.Format || !(d.Flags&D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET))return false;
        result=std::move(resource);
        return true;
    }
    // A slot's prior command list must have retired before we replace its
    // references. Different eyes and same-size reallocations need distinct
    // descriptors, even when the viewport dimensions haven't changed.
    bool Bind(Slot& slot,UINT index,const Endpoints& ep,const Frame& frame,const Plan& plan,Stats& status) noexcept {
        ID3D11Texture2D* host[kImages]={ep.scene.Get(),frame.scratch[0],frame.scratch[1],
                                      frame.scratch[2],frame.scratch[3],nullptr,ep.result.Get()};
        std::array<ComPtr<ID3D12Resource>,kImages> selected;
        // Check the original identities before replacing intermediates
        // with local allocations. A rejected plan must not adapt exposure.
        if(frame.useShared && key.full)for(unsigned i=0;i<kImages;++i) {
            if(!host[i])continue;
            for(unsigned j=0;j<i;++j)if(host[i]==host[j]) {
                status.failure="post aliased views";return false;
            }
        }
        bool changed=!slot.recorded;
        for(unsigned i=0;i<kImages;++i) {
            const auto id=Image(i);
            if(!key.full && id!=Image::scene && id!=Image::result)continue;
            if(frame.useShared && Borrow(host[i],id,selected[i])) {
                if(id==Image::scene)++status.directInputs;
                else ++status.directOutputs;
            } else {
                if(!local[i] && !PrivateImage(id,local[i]))return false;
                selected[i]=local[i];
            }
            changed|=selected[i].Get()!=slot.images[i].Get();
            for(unsigned j=0;j<i;++j)if(selected[j].Get()==selected[i].Get()) {
                status.failure="post aliased views";return false;
            }
        }
        if(!changed)return true;
        // Reuse existing allocator, command list and descriptor heaps in place
        // instead of destroying and recreating D3D12 objects on every view switch.
        slot.recorded=false;
        slot.images=std::move(selected);
        if(!Descriptors(plan,slot) || !Record(slot,plan,index))return false;
        slot.recorded=true;
        return true;
    }
    bool Pipelines(HMODULE runtime,const Programs& code) noexcept {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Check(E_NOINTERFACE,"post root serializer");
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,4,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,4},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,0,0,0}};
        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[0].Descriptor={2,0};
        params[1].ParameterType=params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable={2,ranges};params[2].DescriptorTable={1,ranges+2};
        D3D12_ROOT_SIGNATURE_DESC root{};
        root.NumParameters=key.full ? 3u : 2u;root.pParameters=params;
        ComPtr<ID3DBlob> blob;
        if(!Check(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"post root serialize") ||
           !Check(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                  IID_PPV_ARGS(&signature)),"post root signature"))return false;
        for(unsigned i=0;i<kKernels;++i) {
            if(!key.full || i==unsigned(Kernel::plain) || i==unsigned(Kernel::combine))continue;
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature=signature.Get();desc.CS={code.bytes[i],locations[i].length};
            if(!Check(device->CreateComputePipelineState(&desc,IID_PPV_ARGS(&shaders[i])),"post compute PSO"))return false;
        }
        return FinalPipeline();
    }
    bool FinalPipeline() noexcept {
        constexpr unsigned flags=D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3;
        ComPtr<ID3DBlob> v,p;
        if(!Check(D3DCompile(kFinish,sizeof(kFinish)-1,"post",nullptr,nullptr,"Cover","vs_5_0",flags,0,&v,nullptr),"post vertex") ||
           !Check(D3DCompile(kFinish,sizeof(kFinish)-1,"post",nullptr,nullptr,key.full ? "Compose" : "Plain","ps_5_0",
                             flags,0,&p,nullptr),"post pixel"))return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature=signature.Get();
        pso.VS={v->GetBufferPointer(),v->GetBufferSize()};
        pso.PS={p->GetBufferPointer(),p->GetBufferSize()};
        auto& blend=pso.BlendState.RenderTarget[0];
        blend.SrcBlend=blend.SrcBlendAlpha=D3D12_BLEND_ONE;
        blend.DestBlend=blend.DestBlendAlpha=D3D12_BLEND_ZERO;
        blend.BlendOp=blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        blend.LogicOp=D3D12_LOGIC_OP_NOOP;blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.SampleMask=0xffffffffu;
        pso.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;pso.RasterizerState.DepthClipEnable=TRUE;
        pso.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        pso.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        pso.DepthStencilState.BackFace=pso.DepthStencilState.FrontFace;
        pso.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets=1;pso.RTVFormats[0]=key.result;pso.SampleDesc.Count=1;
        return Check(device->CreateGraphicsPipelineState(&pso,IID_PPV_ARGS(&finish)),"post graphic PSO");
    }
    bool Descriptors(const Plan& plan,Slot& slot) noexcept {
        const auto& textures=slot.images;
        auto& views=slot.views;
        const UINT needed=plan.count*kDescriptors;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heap.NumDescriptors=needed;
        heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if(!views || slot.viewCapacity<needed) {
            views.Reset();slot.viewCapacity=0;
            if(!Check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)),"post view heap"))return false;
            slot.viewCapacity=needed;
        }
        const auto stride=device->GetDescriptorHandleIncrementSize(heap.Type);
        auto handle=views->GetCPUDescriptorHandleForHeapStart();
        for(unsigned i=0;i<plan.count;++i) {
            const auto& d=plan.steps[i];
            for(const auto id:d.src) {
                if(id==Image::none) {
                    D3D12_SHADER_RESOURCE_VIEW_DESC empty{};
                    empty.Format=kHdr;empty.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
                    empty.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;empty.Texture2D.MipLevels=1;
                    device->CreateShaderResourceView(nullptr,&empty,handle);
                } else if(id==Image::exposure) {
                    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
                    srv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
                    srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    srv.Buffer.NumElements=1;srv.Buffer.StructureByteStride=4;
                    device->CreateShaderResourceView(textures[unsigned(id)].Get(),&srv,handle);
                } else device->CreateShaderResourceView(textures[unsigned(id)].Get(),nullptr,handle);
                handle.ptr+=stride;
            }
            if(d.dst==Image::result) {
                // The shared root table has five entries. Keep a null
                // descriptor in its unused final slot, never the RTV.
                D3D12_UNORDERED_ACCESS_VIEW_DESC nullWrite{};
                nullWrite.Format=kHdr;nullWrite.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
                device->CreateUnorderedAccessView(nullptr,nullptr,&nullWrite,handle);
                if(!slot.rtv) {
                    D3D12_DESCRIPTOR_HEAP_DESC target{};target.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;target.NumDescriptors=1;
                    if(!Check(device->CreateDescriptorHeap(&target,IID_PPV_ARGS(&slot.rtv)),"post RTV heap"))return false;
                }
                device->CreateRenderTargetView(textures[unsigned(d.dst)].Get(),nullptr,slot.rtv->GetCPUDescriptorHandleForHeapStart());
            } else if(d.dst==Image::exposure) {
                D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
                uav.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;uav.Buffer.NumElements=1;uav.Buffer.StructureByteStride=4;
                device->CreateUnorderedAccessView(textures[unsigned(d.dst)].Get(),nullptr,&uav,handle);
            } else device->CreateUnorderedAccessView(textures[unsigned(d.dst)].Get(),nullptr,nullptr,handle);
            handle.ptr+=stride;
        }
        if(!key.full || samplers)return true;
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;heap.NumDescriptors=1;
        if(!Check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&samplers)),"post sampler heap"))return false;
        const auto& src=key.sampler;
        D3D12_SAMPLER_DESC s{};
        s.Filter=D3D12_FILTER(src.Filter);s.AddressU=D3D12_TEXTURE_ADDRESS_MODE(src.AddressU);
        s.AddressV=D3D12_TEXTURE_ADDRESS_MODE(src.AddressV);s.AddressW=D3D12_TEXTURE_ADDRESS_MODE(src.AddressW);
        s.MipLODBias=src.MipLODBias;s.MaxAnisotropy=src.MaxAnisotropy;s.ComparisonFunc=D3D12_COMPARISON_FUNC(src.ComparisonFunc);
        std::memcpy(s.BorderColor,src.BorderColor,sizeof(s.BorderColor));s.MinLOD=src.MinLOD;s.MaxLOD=src.MaxLOD;
        device->CreateSampler(&s,samplers->GetCPUDescriptorHandleForHeapStart());
        return true;
    }
    void CopyExposure(ID3D12GraphicsCommandList* list,bool toBuffer) noexcept {
        D3D12_TEXTURE_COPY_LOCATION buffer{},tex{};
        buffer.pResource=local[unsigned(Image::exposure)].Get();
        buffer.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        buffer.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,1,1,1,D3D12_TEXTURE_DATA_PITCH_ALIGNMENT};
        tex.pResource=word.Get();tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(toBuffer ? &buffer : &tex,0,0,0,toBuffer ? &tex : &buffer,nullptr);
    }
    bool Record(Slot& slot,const Plan& plan,UINT index) noexcept {
        const auto& views=slot.views;
        const auto& textures=slot.images;
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!slot.allocator) {
            if(!Check(device->CreateCommandAllocator(type,IID_PPV_ARGS(&slot.allocator)),"post allocator") ||
               !Check(device->CreateCommandList(0,type,slot.allocator.Get(),nullptr,IID_PPV_ARGS(&slot.list)),"post list"))return false;
        } else if(!Check(slot.allocator->Reset(),"post allocator reset") ||
                  !Check(slot.list->Reset(slot.allocator.Get(),nullptr),"post list reset"))return false;
        auto* list=slot.list.Get();
        list->SetComputeRootSignature(signature.Get());
        ID3D12DescriptorHeap* heaps[]={views.Get(),samplers.Get()};
        list->SetDescriptorHeaps(key.full ? 2u : 1u,heaps);
        if(key.full)list->SetComputeRootDescriptorTable(2,samplers->GetGPUDescriptorHandleForHeapStart());
        auto table=views->GetGPUDescriptorHandleForHeapStart();
        const UINT stepSize=kDescriptors*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto cb=constants->GetGPUVirtualAddress()+index*kStride*kMaxSteps;
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE,dst=D3D12_RESOURCE_STATE_COPY_DEST;
        using State=D3D12_RESOURCE_STATES;
        State states[kImages+1]{};
        dx12::BarrierBatch<kImages+1> barriers;
        auto stage=[&](unsigned id,State after) noexcept {
            if(states[id]==after)return;
            barriers.Transition(list,id==kImages ? word.Get() : textures[id].Get(),states[id],after);
            states[id]=after;
        };
        if(key.full) {
            stage(kImages,src);stage(unsigned(Image::exposure),dst);
            barriers.Flush(list);
            CopyExposure(list,true);
        }
        for(unsigned i=0;i<plan.count;++i) {
            const auto& d=plan.steps[i];
            if(d.dst==Image::result) {
                for(auto id:d.src)if(id!=Image::none)stage(unsigned(id),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                stage(unsigned(d.dst),D3D12_RESOURCE_STATE_RENDER_TARGET);
                barriers.Flush(list);
                list->SetGraphicsRootSignature(signature.Get());
                list->SetGraphicsRootConstantBufferView(0,cb);
                list->SetGraphicsRootDescriptorTable(1,table);
                if(key.full)list->SetGraphicsRootDescriptorTable(2,samplers->GetGPUDescriptorHandleForHeapStart());
                list->SetPipelineState(finish.Get());
                const auto target=slot.rtv->GetCPUDescriptorHandleForHeapStart();
                const D3D12_VIEWPORT viewport{0.f,0.f,float(key.w),float(key.h),0.f,1.f};
                const D3D12_RECT rect{0,0,LONG(key.w),LONG(key.h)};
                list->OMSetRenderTargets(1,&target,FALSE,nullptr);
                list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&rect);
                list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                list->DrawInstanced(3,1,0,0);
                continue;
            }
            for(auto id:d.src)if(id!=Image::none)stage(unsigned(id),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            stage(unsigned(d.dst),D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            barriers.Flush(list);
            list->SetPipelineState(shaders[unsigned(d.kernel)].Get());
            list->SetComputeRootConstantBufferView(0,cb);
            list->SetComputeRootDescriptorTable(1,table);
            list->Dispatch(d.x,d.y,1);
            table.ptr+=stepSize;cb+=kStride;
        }
        if(key.full) {
            stage(kImages,dst);stage(unsigned(Image::exposure),src);
            barriers.Flush(list);
            CopyExposure(list,false);
        }
        for(unsigned i=0;i<=kImages;++i)stage(i,common);
        barriers.Flush(list);
        return Check(list->Close(),"post close");
    }
    bool Init(ID3D11DeviceContext* context,const Programs& code) noexcept {
        if(!code.Valid())return Check(E_INVALIDARG,"post shader version");
        const HMODULE runtime=Runtime12();
        ComPtr<ID3D11Device> base;
        context->GetDevice(&base);
        const auto level=base->GetFeatureLevel();
        const UINT flags=(base->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED) ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        if(!Check(base.As(&graphics),"post device5") ||
           !Check(context->QueryInterface(IID_PPV_ARGS(&dc)),"post context4") ||
           !Check(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"post state") ||
           !Check(dx12::Hub::Acquire(base.Get(),device,queue),"post DX12 shared hub") ||
           !Fence(ready,ready11) || !Fence(done,done11) || !Pipelines(runtime,code) ||
           !Resources())return false;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=kStride*kMaxSteps*kSlots;d.Height=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_RANGE none{};
        void* data=nullptr;
        if(!Allocate(d,constants,false,true) || !Check(constants->Map(0,&none,&data),"post map"))return false;
        upload=static_cast<unsigned char*>(data);
        return true;
    }
    bool Execute(const Endpoints& ep,const Frame& frame,const Plan& plan,Stats& status) noexcept {
        const UINT index=UINT(serial%kSlots);
        auto& slot=slots[index];
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || FAILED(graphics->GetDeviceRemovedReason()) || FAILED(device->GetDeviceRemovedReason()))
            return Check(DXGI_ERROR_DEVICE_REMOVED,"post device removed");
        if(completed<slot.complete){status.failure="post upload busy";return false;}
        if(!Bind(slot,index,ep,frame,plan,status))return false;
        for(unsigned i=0;i<plan.count;++i)
            std::memcpy(upload+kStride*(index*kMaxSteps+i),plan.steps[i].b2,kStride);
        retirement.touched=true;
        Isolate restore(dc.Get(),isolated.Get());
        if(!status.directInputs)crew::coverage::Host11(crew::coverage::HostStage::post,dc).CopyResource(input.Get(),ep.scene.Get());
        if(key.full) {
            bridge.Copy(dc.Get(),ep,exposure.Get(),true);
            status.exposureExports=1;
        }
        const auto next=serial+1;
        readyValue=next;
        if(!Check(crew::coverage::Host11(crew::coverage::HostStage::post,dc).Signal(ready11.Get(),readyValue),"post producer signal"))return false;
        crew::coverage::Host11(crew::coverage::HostStage::post,dc).Flush();
        if(!Check(queue->Wait(ready.Get(),readyValue),"post producer wait"))return false;
        ID3D12CommandList* lists[]={slot.list.Get()};
        queue->ExecuteCommandLists(1,lists);
        retirement.unconfirmed=true;
        status.draws=1;status.dispatches=plan.count-status.draws;
        if(!Check(queue->Signal(done.Get(),next),"post consumer signal")) {
            // If the queue is still alive, drain its writes before the
            // caller can replay on the original textures. No exposure
            // value has been copied back to the host at this point.
            ++readyValue;
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),readyValue))) {
                ready->SetEventOnCompletion(readyValue,nullptr);
                retirement.unconfirmed=ready->GetCompletedValue()<readyValue;
            }
            return false;
        }
        slot.complete=serial=next;
        retirement.unconfirmed=false;
        if(!Check(crew::coverage::Host11(crew::coverage::HostStage::post,dc).Wait(done11.Get(),next),"post consumer wait")) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return false;
        }
        // A direct output is already in the host texture. The next producer
        // signal follows both reads, even if the two eyes share a queue.
        if(!status.directOutputs)crew::coverage::Host11(crew::coverage::HostStage::post,dc).CopyResource(ep.result.Get(),output.Get());
        if(key.full) {
            bridge.Copy(dc.Get(),ep,exposure.Get(),false);
            status.exposureImports=1;
            std::memcpy(status.finalConstants,plan.steps[plan.count-1].b2,sizeof(status.finalConstants));
        }
        status.privateScratch=privateScratch;status.scratchBytes=scratchBytes;
        return true;
    }
};

Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
bool Renderer::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!state_)return true;
    auto& p=*state_;
    if(!p.retirement.Poll(context,p.owner.Get(),p.dc.Get(),p.ready.Get(),p.ready11.Get(),p.done.Get(),p.serial))return false;
    // The host's last exposure import and all tile reads have completed.
    p.readyValue=0;
    Reset();
    return true;
}
void Renderer::Reset() noexcept {state_.reset();}
bool Renderer::Run(ID3D11DeviceContext* context,const Programs& code,const Frame& frame,Stats& stats) noexcept {
    stats=Stats{};
    Endpoints ep{};
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !ep.Read(context,frame)) {
        stats.failure="post endpoints";return false;
    }
    // Swapping to the isolated copy state must not turn a conditional
    // dispatch into an unconditional update of exposure or live colour.
    ComPtr<ID3D11Predicate> predicate;
    BOOL predicateValue=FALSE;
    context->GetPredication(&predicate,&predicateValue);
    if(predicate){stats.failure="post predicated";return false;}
    stats.width=ep.key.w;stats.height=ep.key.h;
    Plan plan{};
    if(!plan.Build(ep.key.w,ep.key.h,ep.key.sw,ep.key.sh,frame.settings)) {
        stats.failure="post parameters";return false;
    }
    if(state_ && state_->retirement.unconfirmed) {
        stats.failure="post submission pending";stats.error=DXGI_ERROR_WAS_STILL_DRAWING;
        return false;
    }
    if(state_ && state_->owner.Get()!=context)Reset();
    if(state_ && !(state_->key==ep.key)) {
        if(state_->serial && state_->done->GetCompletedValue()<state_->serial) {
            stats.failure="post resize pending";return false;
        }
        Reset();
    }
    if(!state_) {
        state_.reset(new(std::nothrow) Impl);
        if(!state_){stats.failure="post allocation";return false;}
        state_->key=ep.key;state_->owner=context;
        state_->Init(context,code);
    }
    if(!state_->fault && state_->Execute(ep,frame,plan,stats))return true;
    if(state_->fault) {
        stats.failure=state_->fault;stats.error=state_->error;
        // This includes lazy texture and descriptor allocations in Bind.
        // Drop partial GPU resources, retaining a marker to avoid retries.
        if(state_->device && !state_->retirement.unconfirmed &&
           (!state_->serial || state_->done->GetCompletedValue()>=state_->serial)) {
            state_.reset(new(std::nothrow) Impl);
            if(state_) {
                state_->key=ep.key;state_->owner=context;
                state_->fault=stats.failure;state_->error=stats.error;
            }
        }
    }
    return false;
}
} // namespace crew::post12
