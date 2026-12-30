#include "../render_transfer11.h"
#include "gpufx_cloud12.h"
#include <atomic>
#include "../render_coverage.h"
#include "dx12_device.h"
#include "gpufx_shared12.h"
#include <cstring>
#include <cmath>
#include <new>

namespace crew::gpufx {
namespace {
using Microsoft::WRL::ComPtr;
constexpr DXGI_FORMAT kCloudFormat=DXGI_FORMAT_R16G16B16A16_FLOAT;
std::atomic<std::uint64_t> cloudGeneration{1};
// Thread identifiers may be reused after exit. This token has no
// destructor and is only initialized during ordinary render callbacks.
std::uint64_t RecordingThread() noexcept {
    static std::atomic<std::uint64_t> next{1};
    static thread_local const auto token=next.fetch_add(1,std::memory_order_relaxed);
    return token;
}
constexpr UINT kFrames=8; // four in-flight frames, both split-screen views
static_assert(Cloud12::frameBytes%D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT==0);

struct Surface {
    ComPtr<ID3D12Resource> texture;
    ComPtr<ID3D11Texture2D> alias;
    ComPtr<ID3D11ShaderResourceView> srv;
};
struct Geometry {
    ComPtr<ID3D12Resource> data;
    unsigned char* mapped=nullptr;
    UINT64 capacity=0;
    std::vector<std::weak_ptr<const scars::Patch>> patches;
    ~Geometry() noexcept {
        if(mapped && data) {
            const D3D12_RANGE none{};
            data->Unmap(0,&none);
        }
    }
    bool Matches(const scars::Visible& visible) const noexcept {
        if(!data || patches.size()!=visible.size())return false;
        for(std::size_t i=0;i<visible.size();++i)
            if(!visible[i] || visible[i]->moving || patches[i].lock()!=visible[i])return false;
        return true;
    }
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12CommandAllocator> groundAllocator;
    ComPtr<ID3D12GraphicsCommandList> groundList;
    ComPtr<ID3D12Resource> colour;
    std::shared_ptr<Geometry> stream;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    ComPtr<ID3D12CommandAllocator> packAllocator;
    ComPtr<ID3D12GraphicsCommandList> packList;
    ComPtr<ID3D12Resource> packSource,packTarget;
    D3D12_CPU_DESCRIPTOR_HANDLE packRtv{},sourceCpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE sourceGpu{};
    D3D12_VIEWPORT groundViewport{};
    bool groundRecorded=false,packRecorded=false;
    ComPtr<ID3D12CommandAllocator> airAllocator;
    ComPtr<ID3D12GraphicsCommandList> airList;
    ComPtr<ID3D12Resource> destination,historyInput,historyLight;
    ComPtr<ID3D12Fence> historyFence;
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

void RevokeCloudScene() noexcept {cloudGeneration.fetch_add(1,std::memory_order_release);}

struct Cloud12::Impl {
    ID3D11DeviceContext* ownerContext=nullptr; // backed by the strong immediate-context interface below
    retire12::ReturnFence retirement;
    std::uint64_t recordingThread=0;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> signal11,wait11;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12PipelineState> groundPipeline;
    ComPtr<ID3D12PipelineState> packPipeline;
    ComPtr<ID3D12RootSignature> airSignature;
    ComPtr<ID3D12PipelineState> airPipeline;
    ComPtr<ID3D12DescriptorHeap> airViews,airTargets;
    UINT cursor=0,last=0;
    bool canCompose=false,hasCloud=false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC groundState{};
    std::weak_ptr<Geometry> lastStream;
    ComPtr<ID3D12DescriptorHeap> views,targets;
    ComPtr<ID3D12Resource> constants;
    unsigned char* upload=nullptr;
    Surface depth,cloud;
    Slot slots[kFrames];
    UINT depthWidth=0,depthHeight=0;
    DXGI_FORMAT depthFormat=DXGI_FORMAT_UNKNOWN;
    UINT64 serial=0;
    const char* fault=nullptr;

    bool TryRetire(ID3D11DeviceContext* current) noexcept {
        // No new submissions after this poll. Slot colours, the packed
        // targets, previous scar geometry and the depth copy remain owned
        // until both the GPU list and the host's final sampling have retired.
        return retirement.Poll(current,ownerContext,context.Get(),ready.Get(),signal11.Get(),done.Get(),serial,
                               retire12::ReturnFence::Mode::Handoff);
    }
    ~Impl() noexcept {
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
        D3D12_DESCRIPTOR_RANGE sceneRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,19,0,0};
        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor={0,0};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable={1,&depthRange};
        params[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
        params[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable={1,&sceneRange};
        params[2].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC root{};
        root.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        root.NumParameters=3;root.pParameters=params;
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
        groundState=pso;groundState.VS={};groundState.PS={};
        return Check(device->CreateGraphicsPipelineState(&pso,IID_PPV_ARGS(&pipeline)),"DX12 cloud graphics PSO");
    }
    bool Init(ID3D11DeviceContext* ctx,const void* vs,std::size_t vsBytes,const void* ps,std::size_t psBytes) noexcept {
        const HMODULE runtime=dx12::Runtime();
        ComPtr<ID3D11Device> base;
        ctx->GetDevice(&base);
        if(!Check(base.As(&graphics),"DX11 cloud device5") ||
           !Check(ctx->QueryInterface(IID_PPV_ARGS(&context)),"DX11 cloud context4") ||
           !Check(dx12::Hub::Acquire(base.Get(),device,queue),"DX12 cloud shared hub") ||
           !Fence(ready,signal11) || !Fence(done,wait11) || !Pipeline(runtime,vs,vsBytes,ps,psBytes) ||
           !Texture(cloud,width,height,kCloudFormat))return false;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.NumDescriptors=1+2*kFrames;heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if(!Check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&targets)),"DX12 cloud RTV heap"))return false;
        device->CreateRenderTargetView(cloud.texture.Get(),nullptr,targets->GetCPUDescriptorHandleForHeapStart());
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heap.NumDescriptors=1+kFrames;
        heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if(!Check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)),"DX12 cloud SRV heap"))return false;
        D3D12_HEAP_PROPERTIES props{};
        props.Type=D3D12_HEAP_TYPE_UPLOAD;
        props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=2*kFrames*frameBytes;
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
        canCompose=false;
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
        auto rtv=targets->GetCPUDescriptorHandleForHeapStart();
        const UINT increment=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        auto srv=views->GetCPUDescriptorHandleForHeapStart();
        auto gpu=views->GetGPUDescriptorHandleForHeapStart();
        const UINT nextView=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        for(UINT i=0;i<kFrames;++i) {
            rtv.ptr+=increment;slots[i].rtv=rtv;
            slots[i].packRtv={rtv.ptr+kFrames*increment};
            srv.ptr+=nextView;gpu.ptr+=nextView;
            slots[i].sourceCpu=srv;slots[i].sourceGpu=gpu;
            if(!Record(slots[i],i*frameBytes)){failure=fault;return false;}
        }
        depthWidth=w;depthHeight=h;depthFormat=format;
        return true;
    }
    bool GroundState(const Ground& ground) noexcept {
        if(groundPipeline)return true;
        if(!ground.vs || !ground.vsBytes || !ground.ps || !ground.psBytes)return false;
        auto pso=groundState;
        pso.VS={ground.vs,ground.vsBytes};pso.PS={ground.ps,ground.psBytes};
        auto& rt=pso.BlendState.RenderTarget[0];
        rt.BlendEnable=TRUE;rt.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
        rt.SrcBlendAlpha=D3D12_BLEND_ZERO;rt.DestBlendAlpha=D3D12_BLEND_ONE;
        rt.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_RED|D3D12_COLOR_WRITE_ENABLE_GREEN|D3D12_COLOR_WRITE_ENABLE_BLUE;
        const D3D12_INPUT_ELEMENT_DESC input{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,
                                             D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0};
        pso.InputLayout={&input,1};
        return SUCCEEDED(device->CreateGraphicsPipelineState(&pso,IID_PPV_ARGS(&groundPipeline)));
    }
    bool Upload(Slot& slot,const scars::Visible& visible) noexcept {
        static_assert(sizeof(scars::Vertex)==16 && sizeof(scars::Patch::Index)==4);
        if(auto previous=lastStream.lock();previous && previous->Matches(visible)) {
            slot.stream=std::move(previous);
            return true;
        }
        // Static patches are immutable. A repaint publishes a new patch.
        // Moving clods are always copied, in the original draw order.
        UINT64 bytes=0;bool moving=false;
        for(const auto& p:visible) {
            if(!p || p->vertices.empty() || p->vertices.size()>UINT_MAX/16 ||
               (p->moving ? p->vertices.size()>scars::kMovingVertices :
                            p->indices.empty() || p->indices.size()>UINT_MAX/4))return false;
            moving|=p->moving;
            bytes+=p->vertices.size()*16+(p->moving ? 0 : p->indices.size()*4);
            if(bytes>UINT_MAX)return false;
        }
        if(!bytes)return false;
        try {
            // A different in-flight list can still be reading a reused
            // immutable stream. Never overwrite that list's upload.
            if(slot.stream.use_count()!=1)slot.stream=std::make_shared<Geometry>();
            slot.stream->patches.clear();
            if(!moving)slot.stream->patches.reserve(visible.size());
        } catch(...) {return false;}
        auto& stream=*slot.stream;
        if(stream.capacity<bytes) {
            D3D12_HEAP_PROPERTIES props{};
            props.Type=D3D12_HEAP_TYPE_UPLOAD;props.CreationNodeMask=props.VisibleNodeMask=1;
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=(bytes+65535)&~UINT64(65535);
            d.Height=d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ComPtr<ID3D12Resource> data;
            const D3D12_RANGE noRead{};
            void* mapped=nullptr;
            if(FAILED(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_GENERIC_READ,
                                                     nullptr,IID_PPV_ARGS(&data))) ||
               FAILED(data->Map(0,&noRead,&mapped)))return false;
            if(stream.mapped && stream.data)stream.data->Unmap(0,&noRead);
            stream.data=std::move(data);stream.mapped=static_cast<unsigned char*>(mapped);stream.capacity=d.Width;
        }
        auto* dst=stream.mapped;
        for(const auto& p:visible) {
            const auto vb=p->vertices.size()*16;
            std::memcpy(dst,p->vertices.data(),vb);dst+=vb;
            if(!p->moving) {
                const auto ib=p->indices.size()*4;
                std::memcpy(dst,p->indices.data(),ib);dst+=ib;
            }
            if(!moving)stream.patches.emplace_back(p);
        }
        if(!moving)lastStream=slot.stream;
        return true;
    }
    unsigned GroundList(Slot& slot,UINT64 offset,Ground& ground) noexcept {
        const auto refuse=[&](const char* why){ground.failure=why;return 0u;};
        ComPtr<ID3D12Resource> colour;
        if(!ground.patches || !ground.viewport ||
           !post12::BorrowShared(ground.colour,device.Get(),&colour))return refuse("DX12 ground HDR not shared");
        const auto d=colour->GetDesc();
        if(d.Width!=depthWidth || d.Height!=depthHeight || d.Format!=kCloudFormat || d.MipLevels!=1 ||
           d.DepthOrArraySize!=1 || d.SampleDesc.Count!=1 || !(d.Flags&D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET))
            return refuse("DX12 ground target");
        const auto* v=ground.viewport;
        const D3D12_VIEWPORT viewport{v[0],v[1],v[2],v[3],ground.minDepth,ground.maxDepth};
        if(slot.groundRecorded && slot.colour.Get()==colour.Get() && slot.stream &&
           !std::memcmp(&slot.groundViewport,&viewport,sizeof(viewport)) && slot.stream->Matches(*ground.patches))
            return UINT(ground.patches->size());
        slot.groundRecorded=false;
        if(!GroundState(ground))return refuse("DX12 ground PSO");
        if(!Upload(slot,*ground.patches))return refuse("DX12 ground stream");
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!slot.groundList) {
            if(FAILED(device->CreateCommandAllocator(type,IID_PPV_ARGS(&slot.groundAllocator))) ||
               FAILED(device->CreateCommandList(0,type,slot.groundAllocator.Get(),groundPipeline.Get(),
                                               IID_PPV_ARGS(&slot.groundList))))return refuse("DX12 ground list");
        } else if(FAILED(slot.groundAllocator->Reset()) ||
                  FAILED(slot.groundList->Reset(slot.groundAllocator.Get(),groundPipeline.Get())))
            return refuse("DX12 ground reset");
        if(slot.colour.Get()!=colour.Get()) {
            slot.colour=std::move(colour);
            device->CreateRenderTargetView(slot.colour.Get(),nullptr,slot.rtv);
        }
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        constexpr auto read=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_RENDER_TARGET;
        auto* list=slot.groundList.Get();
        const D3D12_RESOURCE_BARRIER begin[]={Transition(depth.texture.Get(),common,read),Transition(slot.colour.Get(),common,write)};
        list->ResourceBarrier(2,begin);
        list->SetGraphicsRootSignature(signature.Get());
        list->SetDescriptorHeaps(1,views.GetAddressOf());
        list->SetGraphicsRootConstantBufferView(0,constants->GetGPUVirtualAddress()+offset);
        list->SetGraphicsRootDescriptorTable(1,views->GetGPUDescriptorHandleForHeapStart());
        const D3D12_RECT clip{0,0,LONG(depthWidth),LONG(depthHeight)};
        list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&clip);
        list->OMSetRenderTargets(1,&slot.rtv,FALSE,nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        auto address=slot.stream->data->GetGPUVirtualAddress();
        for(const auto& p:*ground.patches) {
            const D3D12_VERTEX_BUFFER_VIEW vb{address,UINT(p->vertices.size()*16),16};
            list->IASetVertexBuffers(0,1,&vb);
            address+=vb.SizeInBytes;
            if(p->moving)list->DrawInstanced(UINT(p->vertices.size()),1,0,0);
            else {
                const D3D12_INDEX_BUFFER_VIEW ib{address,UINT(p->indices.size()*4),DXGI_FORMAT_R32_UINT};
                list->IASetIndexBuffer(&ib);address+=ib.SizeInBytes;
                list->DrawIndexedInstanced(UINT(p->indices.size()),1,0,0,0);
            }
        }
        const D3D12_RESOURCE_BARRIER end[]={Transition(slot.colour.Get(),write,common),Transition(depth.texture.Get(),read,common)};
        list->ResourceBarrier(2,end);
        if(FAILED(list->Close()))return refuse("DX12 ground close");
        slot.groundRecorded=true;slot.groundViewport=viewport;
        return UINT(ground.patches->size());
    }
    bool RecordPack(Slot& slot,UINT64 offset,RayPack& pack) noexcept {
        const auto refuse=[&](const char* why){pack.failure=why;return false;};
        ComPtr<ID3D12Resource> hdr;
        ComPtr<ID3D12Device> owner;
        if(!pack.destination || FAILED(pack.destination->GetDevice(IID_PPV_ARGS(&owner))) ||
           owner.Get()!=device.Get())return refuse("DX12 pack device");
        if(!post12::BorrowShared(pack.colour,device.Get(),&hdr))return refuse("DX12 pack HDR not shared");
        // The ring's CBV address and descriptor locations are constant.
        // Re-record only when the actual scene or DXR slot changes.
        if(slot.packRecorded && slot.packSource.Get()==hdr.Get() && slot.packTarget.Get()==pack.destination)return true;
        slot.packRecorded=false;
        const auto input=hdr->GetDesc(),output=pack.destination->GetDesc();
        if(input.Format!=kCloudFormat || input.Width!=depthWidth || input.Height!=depthHeight ||
           input.MipLevels!=1 || input.DepthOrArraySize!=1 || input.SampleDesc.Count!=1 ||
           (input.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) || hdr.Get()==pack.destination ||
           output.Format!=kCloudFormat || output.Width!=width || output.Height!=height ||
           output.MipLevels!=1 || output.DepthOrArraySize!=1 || output.SampleDesc.Count!=1 ||
           !(output.Flags&D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET))return refuse("DX12 pack layout");
        if(!packPipeline) {
            auto pso=groundState;
            pso.VS={pack.vs,pack.vsBytes};pso.PS={pack.ps,pack.psBytes};
            if(FAILED(device->CreateGraphicsPipelineState(&pso,IID_PPV_ARGS(&packPipeline))))return refuse("DX12 pack PSO");
        }
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!slot.packList) {
            if(FAILED(device->CreateCommandAllocator(type,IID_PPV_ARGS(&slot.packAllocator))) ||
               FAILED(device->CreateCommandList(0,type,slot.packAllocator.Get(),packPipeline.Get(),IID_PPV_ARGS(&slot.packList))))
                return refuse("DX12 pack list");
        } else if(FAILED(slot.packAllocator->Reset()) || FAILED(slot.packList->Reset(slot.packAllocator.Get(),packPipeline.Get())))
            return refuse("DX12 pack reset");
        if(slot.packSource.Get()!=hdr.Get()) {
            slot.packSource=std::move(hdr);
            device->CreateShaderResourceView(slot.packSource.Get(),nullptr,slot.sourceCpu);
        }
        if(slot.packTarget.Get()!=pack.destination) {
            slot.packTarget=pack.destination;
            device->CreateRenderTargetView(slot.packTarget.Get(),nullptr,slot.packRtv);
        }
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        constexpr auto read=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_RENDER_TARGET;
        auto* list=slot.packList.Get();
        const D3D12_RESOURCE_BARRIER begin[]={Transition(slot.packSource.Get(),common,read),
            Transition(depth.texture.Get(),common,read),Transition(slot.packTarget.Get(),common,write)};
        list->ResourceBarrier(3,begin);
        list->SetGraphicsRootSignature(signature.Get());
        list->SetDescriptorHeaps(1,views.GetAddressOf());
        list->SetGraphicsRootConstantBufferView(0,constants->GetGPUVirtualAddress()+offset);
        list->SetGraphicsRootDescriptorTable(1,views->GetGPUDescriptorHandleForHeapStart());
        list->SetGraphicsRootDescriptorTable(2,slot.sourceGpu);
        const D3D12_VIEWPORT vp{0,0,float(width),float(height),0,1};
        const D3D12_RECT clip{0,0,width,height};
        list->RSSetViewports(1,&vp);list->RSSetScissorRects(1,&clip);
        list->OMSetRenderTargets(1,&slot.packRtv,FALSE,nullptr);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3,1,0,0);
        const D3D12_RESOURCE_BARRIER end[]={Transition(slot.packSource.Get(),read,common),
            Transition(depth.texture.Get(),read,common),Transition(slot.packTarget.Get(),write,common)};
        list->ResourceBarrier(3,end);
        if(FAILED(list->Close()))return refuse("DX12 pack close");
        slot.packRecorded=true;
        return true;
    }
    #include "gpufx_atmosphere12.inc"
    bool Submit(const void* frame,const char*& failure,Ground* ground,RayPack* pack,bool drawCloud) noexcept {
        canCompose=false;
        if(pack){pack->completion={};pack->drawn=false;}
        const auto index=cursor;
        Slot& s=slots[index];
        const UINT64 completed=done->GetCompletedValue();
        if(completed==UINT64_MAX){failure=fault="DX12 cloud device removed";return false;}
        if(completed<s.submitted){failure="DX12 cloud upload busy";return false;}
        if(!ground){s.colour.Reset();s.stream.reset();s.groundRecorded=false;}
        std::memcpy(upload+index*frameBytes,frame,frameBytes);
        const auto count=ground ? GroundList(s,index*frameBytes,*ground) : 0u;
        if(!pack){s.packSource.Reset();s.packTarget.Reset();s.packRecorded=false;}
        bool capture=false;
        if(pack) {
            // A failed mark upload must be replayed on DX11 before the
            // pack is drawn. Never trace a scene missing its terrain marks.
            if(ground && !count)pack->failure="DX11 ground required";
            else capture=RecordPack(s,index*frameBytes,*pack);
        }
        // One signaler per fence. The DX11 wait precedes its sampling of
        // the output and its next depth copy, so both textures can be reused
        // across frames and eyes without a CPU wait or a second depth image.
        const UINT64 next=serial+1;
        if(!Check(crew::coverage::Host11(crew::coverage::HostStage::cloud,context).Signal(signal11.Get(),next),"DX11 cloud signal")){failure=fault;return false;}
        crew::coverage::Host11(crew::coverage::HostStage::cloud,context).Flush();
        if(!Check(queue->Wait(ready.Get(),next),"DX12 cloud wait")){failure=fault;return false;}
        ID3D12CommandList* commands[3]{};
        UINT lists=0;
        if(drawCloud)commands[lists++]=s.list.Get();
        if(count)commands[lists++]=s.groundList.Get();
        if(capture)commands[lists++]=s.packList.Get();
        if(lists)queue->ExecuteCommandLists(lists,commands);
        retirement.unconfirmed=true;
        if(coverage::Enabled()) {
            if(drawCloud)coverage::Count(crew::coverage::Channel::cloud,coverage::Op::DrawInstanced,coverage::Path::Extra12);
            if(capture)coverage::Count(crew::coverage::Channel::ray_pack,coverage::Op::DrawInstanced,coverage::Path::Bridge12);
            if(count && ground && ground->patches)for(const auto& patch:*ground->patches)
                coverage::Count(crew::coverage::Channel::scars,patch->moving?coverage::Op::DrawInstanced:coverage::Op::DrawIndexedInstanced,
                                coverage::Path::Extra12);
        }
        if(ground)ground->drawn=count;
        if(pack)pack->drawn=capture;
        if(!Check(queue->Signal(done.Get(),next),"DX12 cloud signal")){failure=fault;return false;}
        s.submitted=serial=next;
        if(capture)pack->completion={pack->destination,done.Get(),next};
        last=index;cursor=(index+1)%kFrames;
        hasCloud=drawCloud;canCompose=true;
        retirement.unconfirmed=false;
        return true;
    }
    ID3D11ShaderResourceView* Acquire(const char*& failure) noexcept {
        if(!Check(crew::coverage::Host11(crew::coverage::HostStage::cloud,context).Wait(wait11.Get(),serial),"DX11 cloud wait")){failure=fault;return nullptr;}
        return cloud.srv.Get();
    }
};

Cloud12::Cloud12() noexcept=default;
Cloud12::~Cloud12() noexcept=default;
void Cloud12::Collect(ID3D11DeviceContext* context) noexcept {
    retire12::ThreadOwner<Impl>::Collect(context);
}
void Cloud12::ReleaseDevice(ID3D11DeviceContext* context) noexcept {
    // Only a normal reset on the original render thread may post a marker
    // on the retiring device. Destructors just transfer the existing owner.
    if(impl_ && (impl_->recordingThread!=RecordingThread() || !impl_.Retire(context)))impl_.Defer();
}
void Cloud12::RetireScene(ID3D11DeviceContext* context) noexcept {
    const auto now=cloudGeneration.load(std::memory_order_acquire);
    if(!context || now==generation_)return;
    if(!impl_.Retire(context))impl_.Defer();
    generation_=now;fault_=nullptr;
}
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
    RetireScene(context);
    if(fault_){failure=fault_;return false;}
    if(!impl_) {
        if(!impl_.Acquire(context)){failure="DX12 cloud allocation";return false;}
        impl_->ownerContext=context;
        if(!impl_->Init(context,vs,vsBytes,ps,psBytes)) {
            failure=fault_=impl_->fault;
            if(!impl_.Retire(context))impl_.Defer();
            return false;
        }
    }
    if(impl_->ownerContext!=context){failure="DX12 cloud context changed";return false;}
    if(!impl_->Prepare(w,h,raw,failure))return false;
    // Depth() can be consumed by the host before Submit is reached.
    impl_->recordingThread=RecordingThread();
    impl_->retirement.touched=true;
    return true;
}
ID3D11Texture2D* Cloud12::Depth() const noexcept {return impl_->depth.alias.Get();}
ID3D11ShaderResourceView* Cloud12::DepthView() const noexcept {return impl_->depth.srv.Get();}
bool Cloud12::Submit(const void* frame,const char*& failure,Ground* ground,RayPack* pack,bool drawCloud) noexcept {
    return impl_->Submit(frame,failure,ground,pack,drawCloud);
}
bool Cloud12::Composite(Atmosphere& air) noexcept {
    if(!impl_ || generation_!=cloudGeneration.load(std::memory_order_acquire)) {
        air.failure="retired cloud view";return false;
    }
    return impl_->Composite(air);
}
ID3D11ShaderResourceView* Cloud12::Acquire(const char*& failure) noexcept {return impl_->Acquire(failure);}
} // namespace crew::gpufx
