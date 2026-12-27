#include "gpufx_cloud12.h"
#include "dx12_device.h"
#include <cstring>
#include <new>

namespace crew::gpufx {
namespace {
using Microsoft::WRL::ComPtr;
constexpr DXGI_FORMAT kCloudFormat=DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr UINT kFrames=8; // four in-flight frames, both split-screen views
static_assert(Cloud12::frameBytes%D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT==0);

struct Surface {
    ComPtr<ID3D12Resource> texture;
    ComPtr<ID3D11Texture2D> alias;
    ComPtr<ID3D11ShaderResourceView> srv;
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 submitted=0;
};
D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* texture,D3D12_RESOURCE_STATES from,
                                  D3D12_RESOURCE_STATES to) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={texture,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};
    return b;
}
}

struct Cloud12::Impl {
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> signal11,wait11;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12DescriptorHeap> views,targets;
    ComPtr<ID3D12Resource> constants;
    unsigned char* upload=nullptr;
    Surface depth,cloud;
    Slot slots[kFrames];
    UINT depthWidth=0,depthHeight=0;
    DXGI_FORMAT depthFormat=DXGI_FORMAT_UNKNOWN;
    UINT64 serial=0;
    const char* fault=nullptr;

    ~Impl() noexcept {
        // The device context retains its DX11 references. Keep the command
        // lists, descriptors and upload heap until the DX12 work also retires.
        if(serial && done->GetCompletedValue()<serial &&
           SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(graphics->GetDeviceRemovedReason())) {
            context->Flush();
            done->SetEventOnCompletion(serial,nullptr);
        }
        if(upload)constants->Unmap(0,nullptr);
    }

    bool Check(HRESULT hr,const char* stage) noexcept {
        if(SUCCEEDED(hr))return true;
        fault=stage;
        return false;
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias) noexcept {
        HANDLE handle=nullptr;
        if(!Check(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"DX12 cloud fence") ||
           !Check(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"DX12 cloud fence handle"))return false;
        const HRESULT hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));
        CloseHandle(handle);
        return Check(hr,"DX11 cloud fence import");
    }
    bool Texture(Surface& s,UINT w,UINT h,DXGI_FORMAT format) noexcept {
        D3D12_HEAP_PROPERTIES props{};
        props.Type=D3D12_HEAP_TYPE_DEFAULT;
        props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width=w;d.Height=h;d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;d.Format=format;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        HANDLE handle=nullptr;
        if(!Check(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_SHARED,&d,D3D12_RESOURCE_STATE_COMMON,
                  nullptr,IID_PPV_ARGS(&s.texture)),"DX12 cloud texture") ||
           !Check(device->CreateSharedHandle(s.texture.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"DX12 cloud handle"))return false;
        const HRESULT hr=graphics->OpenSharedResource1(handle,IID_PPV_ARGS(&s.alias));
        CloseHandle(handle);
        return Check(hr,"DX11 cloud texture import") &&
               Check(graphics->CreateShaderResourceView(s.alias.Get(),nullptr,&s.srv),"DX11 cloud SRV");
    }
    bool Pipeline(HMODULE runtime,const void* vs,std::size_t vsBytes,const void* ps,std::size_t psBytes) noexcept {
        // The exact HazeVs and PsCloud DXBC used by the fallback. The only
        // data read by the cloud shader are the Frame cbuffer and Depth.Load.
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Check(E_NOINTERFACE,"DX12 cloud serializer");
        D3D12_DESCRIPTOR_RANGE depthRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,2,0,0};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor={0,0};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable={1,&depthRange};
        params[0].ShaderVisibility=params[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC root{};
        root.NumParameters=2;root.pParameters=params;
        ComPtr<ID3DBlob> blob;
        if(!Check(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"DX12 cloud root serialization") ||
           !Check(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                  IID_PPV_ARGS(&signature)),"DX12 cloud root"))return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature=signature.Get();
        pso.VS={vs,vsBytes};pso.PS={ps,psBytes};
        auto& blend=pso.BlendState.RenderTarget[0];
        blend.SrcBlend=blend.SrcBlendAlpha=D3D12_BLEND_ONE;
        blend.DestBlend=blend.DestBlendAlpha=D3D12_BLEND_ZERO;
        blend.BlendOp=blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        blend.LogicOp=D3D12_LOGIC_OP_NOOP;
        blend.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.SampleMask=0xffffffffu;
        pso.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable=TRUE;
        pso.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        pso.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,
                                         D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        pso.DepthStencilState.BackFace=pso.DepthStencilState.FrontFace;
        pso.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets=1;pso.RTVFormats[0]=kCloudFormat;pso.SampleDesc.Count=1;
        return Check(device->CreateGraphicsPipelineState(&pso,IID_PPV_ARGS(&pipeline)),"DX12 cloud graphics PSO");
    }
    bool Init(ID3D11DeviceContext* ctx,const void* vs,std::size_t vsBytes,const void* ps,std::size_t psBytes) noexcept {
        static const HMODULE runtime=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto create=dx12::Entry<decltype(&D3D12CreateDevice)>(runtime,"D3D12CreateDevice");
        if(!create)return Check(E_NOINTERFACE,"DX12 cloud runtime");
        ComPtr<ID3D11Device> base;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ctx->GetDevice(&base);
        D3D12_COMMAND_QUEUE_DESC direct{};
        direct.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!Check(base.As(&graphics),"DX11 cloud device5") ||
           !Check(ctx->QueryInterface(IID_PPV_ARGS(&context)),"DX11 cloud context4") ||
           !Check(base.As(&dxgi),"DX11 cloud DXGI") ||
           !Check(dxgi->GetAdapter(&adapter),"DX11 cloud adapter") ||
           !Check(create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"DX12 cloud device") ||
           !Check(device->CreateCommandQueue(&direct,IID_PPV_ARGS(&queue)),"DX12 cloud direct queue") ||
           !Fence(ready,signal11) || !Fence(done,wait11) || !Pipeline(runtime,vs,vsBytes,ps,psBytes) ||
           !Texture(cloud,width,height,kCloudFormat))return false;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.NumDescriptors=1;heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if(!Check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&targets)),"DX12 cloud RTV heap"))return false;
        device->CreateRenderTargetView(cloud.texture.Get(),nullptr,targets->GetCPUDescriptorHandleForHeapStart());
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if(!Check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)),"DX12 cloud SRV heap"))return false;
        D3D12_HEAP_PROPERTIES props{};
        props.Type=D3D12_HEAP_TYPE_UPLOAD;
        props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=kFrames*frameBytes;
        d.Height=d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_RANGE empty{};
        void* data=nullptr;
        if(!Check(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_GENERIC_READ,
                  nullptr,IID_PPV_ARGS(&constants)),"DX12 cloud upload") ||
           !Check(constants->Map(0,&empty,&data),"DX12 cloud map"))return false;
        upload=static_cast<unsigned char*>(data);
        return true;
    }

    // The viewport, PSO, barriers and GPU addresses stay fixed until a
    // resize. Record each slot once. Only its constants change per draw.
    bool Record(Slot& s,std::size_t offset) noexcept {
        const auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!Check(device->CreateCommandAllocator(type,IID_PPV_ARGS(&s.allocator)),"DX12 cloud allocator") ||
           !Check(device->CreateCommandList(0,type,s.allocator.Get(),pipeline.Get(),IID_PPV_ARGS(&s.list)),"DX12 cloud list"))return false;
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        constexpr auto read=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_RENDER_TARGET;
        const D3D12_RESOURCE_BARRIER begin[]={Transition(depth.texture.Get(),common,read),Transition(cloud.texture.Get(),common,write)};
        s.list->ResourceBarrier(2,begin);
        s.list->SetGraphicsRootSignature(signature.Get());
        s.list->SetDescriptorHeaps(1,views.GetAddressOf());
        s.list->SetGraphicsRootConstantBufferView(0,constants->GetGPUVirtualAddress()+offset);
        s.list->SetGraphicsRootDescriptorTable(1,views->GetGPUDescriptorHandleForHeapStart());
        const D3D12_VIEWPORT viewport{0,0,float(width),float(height),0,1};
        const D3D12_RECT rect{0,0,width,height};
        const auto target=targets->GetCPUDescriptorHandleForHeapStart();
        s.list->RSSetViewports(1,&viewport);
        s.list->RSSetScissorRects(1,&rect);
        s.list->OMSetRenderTargets(1,&target,FALSE,nullptr);
        s.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        s.list->DrawInstanced(3,1,0,0);
        const D3D12_RESOURCE_BARRIER end[]={Transition(cloud.texture.Get(),write,common),Transition(depth.texture.Get(),read,common)};
        s.list->ResourceBarrier(2,end);
        return Check(s.list->Close(),"DX12 cloud close");
    }
    bool Prepare(UINT w,UINT h,DXGI_FORMAT format,const char*& failure) noexcept {
        if(fault){failure=fault;return false;}
        const UINT64 completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || FAILED(device->GetDeviceRemovedReason()) || FAILED(graphics->GetDeviceRemovedReason())) {
            failure=fault="DX12 cloud device removed";return false;
        }
        if(depthWidth==w && depthHeight==h && depthFormat==format)return true;
        if(completed<serial){failure="DX12 cloud resize pending";return false;}
        for(auto& slot:slots)slot=Slot{};
        depth=Surface{};
        if(!Texture(depth,w,h,format)){failure=fault;return false;}
        device->CreateShaderResourceView(depth.texture.Get(),nullptr,views->GetCPUDescriptorHandleForHeapStart());
        for(UINT i=0;i<kFrames;++i)if(!Record(slots[i],i*frameBytes)){failure=fault;return false;}
        depthWidth=w;depthHeight=h;depthFormat=format;
        return true;
    }
    bool Submit(const void* frame,const char*& failure) noexcept {
        const auto index=serial%kFrames;
        Slot& s=slots[index];
        const UINT64 completed=done->GetCompletedValue();
        if(completed==UINT64_MAX){failure=fault="DX12 cloud device removed";return false;}
        if(completed<s.submitted){failure="DX12 cloud upload busy";return false;}
        std::memcpy(upload+index*frameBytes,frame,frameBytes);
        // One signaler per fence. The DX11 wait precedes its sampling of
        // the output and its next depth copy, so both textures can be reused
        // across frames and eyes without a CPU wait or a second depth image.
        const UINT64 next=serial+1;
        if(!Check(context->Signal(signal11.Get(),next),"DX11 cloud signal")){failure=fault;return false;}
        context->Flush();
        if(!Check(queue->Wait(ready.Get(),next),"DX12 cloud wait")){failure=fault;return false;}
        ID3D12CommandList* commands[]{s.list.Get()};
        queue->ExecuteCommandLists(1,commands);
        if(!Check(queue->Signal(done.Get(),next),"DX12 cloud signal")){failure=fault;return false;}
        s.submitted=serial=next;
        return true;
    }
    ID3D11ShaderResourceView* Acquire(const char*& failure) noexcept {
        if(!Check(context->Wait(wait11.Get(),serial),"DX11 cloud wait")){failure=fault;return nullptr;}
        return cloud.srv.Get();
    }
};

Cloud12::Cloud12() noexcept=default;
Cloud12::~Cloud12() noexcept=default;
bool Cloud12::Prepare(ID3D11DeviceContext* context,unsigned w,unsigned h,unsigned format,
                      const void* vs,std::size_t vsBytes,const void* ps,std::size_t psBytes,
                      const char*& failure) noexcept {
    failure=nullptr;
    // Only formats for which the full depth bits copy directly into a
    // single-plane shared SRV. Keep packed depth/stencil on the DX11 path.
    DXGI_FORMAT raw=DXGI_FORMAT_UNKNOWN;
    if(format==DXGI_FORMAT_D32_FLOAT)raw=DXGI_FORMAT_R32_FLOAT;
    else if(format==DXGI_FORMAT_D16_UNORM)raw=DXGI_FORMAT_R16_UNORM;
    else {failure="DX12 cloud packed depth";return false;}
    if(fault_){failure=fault_;return false;}
    if(!impl_) {
        impl_.reset(new(std::nothrow) Impl);
        if(!impl_){failure="DX12 cloud allocation";return false;}
        if(!impl_->Init(context,vs,vsBytes,ps,psBytes)) {
            failure=fault_=impl_->fault;
            impl_.reset();
            return false;
        }
    }
    return impl_->Prepare(w,h,raw,failure);
}
ID3D11Texture2D* Cloud12::Depth() const noexcept {return impl_->depth.alias.Get();}
ID3D11ShaderResourceView* Cloud12::DepthView() const noexcept {return impl_->depth.srv.Get();}
bool Cloud12::Submit(const void* frame,const char*& failure) noexcept {return impl_->Submit(frame,failure);}
ID3D11ShaderResourceView* Cloud12::Acquire(const char*& failure) noexcept {return impl_->Acquire(failure);}
} // namespace crew::gpufx
