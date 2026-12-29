#include "gpufx_field12.h"
#include "gpufx_mesh12_coverage.h"
#include "gpufx_mesh12_session.h"
#include "gpufx_shared12.h"
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace crew::field12 {
namespace {
using Microsoft::WRL::ComPtr;
constexpr UINT kSlots=4,kWords=1024,kPitch=kWords*4;
static_assert(kPitch%D3D12_TEXTURE_DATA_PITCH_ALIGNMENT==0);
// An index buffer is not an NT-shareable DX11 resource. Preserve the
// exact bytes on the GPU, including vertex data, index width and b0.
constexpr char kPack[]=
    "ByteAddressBuffer src:register(t0);RWTexture2D<uint> dst:register(u0);"
    "[numthreads(64,1,1)] void main(uint3 id:SV_DispatchThreadID){"
    "dst[id.xy]=src.Load(4*(id.x+1024*id.y));}";
struct Shared {
    ComPtr<ID3D12Resource> gpu;
    ComPtr<ID3D11Texture2D> host;
};
struct Mesh {
    UINT vertex=0,index=0,vbytes=0,ibytes=0;
    bool newVertex=false;
};
// A closed list refers to our packed atlas and geometry buffer, never
// to the source objects. Cache the actual recorded arguments, not source
// buffer identities. Camera, depth, vertex and index bytes remain live.
struct Recorded {
    Mesh mesh;
    DXGI_FORMAT format;
    UINT count;
    float world[16];
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 complete=0;
    std::vector<Recorded> encoded;
    D3D11_VIEWPORT viewport{};
    UINT rows=0; // zero invalidates the list, including on atlas growth
};
struct Key {
    UINT width=0,height=0;
    D3D11_RASTERIZER_DESC raster{};
    D3D11_DEPTH_STENCIL_DESC test{};
    bool allowPaired=true;
    bool Same(const Key& k) const noexcept {
        return width==k.width && height==k.height && allowPaired==k.allowPaired &&
               !std::memcmp(&raster,&k.raster,sizeof(raster)) && !std::memcmp(&test,&k.test,sizeof(test));
    }
};
struct Layout {
    std::vector<Mesh> meshes;
    UINT rows=0,indices=0;
    bool Matches(const Slot& slot,const Frame& frame) const noexcept {
        if(frame.compare || slot.rows!=rows || slot.encoded.size()!=meshes.size() ||
           std::memcmp(&frame.viewport,&slot.viewport,sizeof(slot.viewport)))return false;
        for(std::size_t i=0;i<meshes.size();++i) {
            const auto& m=meshes[i];const auto& d=frame.draws[i];const auto& e=slot.encoded[i];
            if(e.mesh.vertex!=m.vertex || e.mesh.index!=m.index || e.mesh.vbytes!=m.vbytes ||
               e.mesh.ibytes!=m.ibytes || e.mesh.newVertex!=m.newVertex || e.format!=d.format ||
               e.count!=d.count || std::memcmp(e.world,d.world,sizeof(e.world)))return false;
        }
        return true;
    }
    void Remember(Slot& slot,const Frame& frame) const noexcept {
        if(frame.compare)return;
        try {slot.encoded.resize(meshes.size());}catch(...){return;}
        for(std::size_t i=0;i<meshes.size();++i) {
            const auto& d=frame.draws[i];auto& e=slot.encoded[i];
            e.mesh=meshes[i];e.format=d.format;e.count=d.count;
            std::memcpy(e.world,d.world,sizeof(e.world));
        }
        slot.viewport=frame.viewport;slot.rows=rows;
    }
    bool Build(const Frame& frame) noexcept {
        D3D11_BUFFER_DESC cb{};frame.system->GetDesc(&cb);
        if(!(cb.BindFlags&D3D11_BIND_CONSTANT_BUFFER) || cb.ByteWidth<192 || cb.ByteWidth>65536)return false;
        UINT64 cursor=cb.ByteWidth;
        try {meshes.resize(frame.draws.size());}catch(...){return false;}
        ID3D11Buffer* last=nullptr;
        UINT offset=0;
        D3D11_BUFFER_DESC vb{},ib{};
        indices=0;
        for(std::size_t i=0;i<frame.draws.size();++i) {
            const auto& draw=frame.draws[i];
            if(!draw.vb || !draw.ib || !draw.count || draw.count%3 ||
               (draw.format!=DXGI_FORMAT_R16_UINT && draw.format!=DXGI_FORMAT_R32_UINT))return false;
            const bool fresh=draw.vb.Get()!=last;
            if(fresh) {
                draw.vb->GetDesc(&vb);
                if(!(vb.BindFlags&D3D11_BIND_VERTEX_BUFFER) || !vb.ByteWidth || vb.ByteWidth%kStride)return false;
                offset=UINT(cursor);cursor+=vb.ByteWidth;
                last=draw.vb.Get();
            }
            draw.ib->GetDesc(&ib);
            const UINT bytes=draw.format==DXGI_FORMAT_R16_UINT ? 2u : 4u;
            if(!(ib.BindFlags&D3D11_BIND_INDEX_BUFFER) || draw.count>ib.ByteWidth/bytes)return false;
            meshes[i]={offset,UINT(cursor),vb.ByteWidth,ib.ByteWidth,fresh};
            cursor=(cursor+ib.ByteWidth+3)&~UINT64(3);
            if(cursor>UINT64(kPitch)*D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return false;
            indices+=draw.count;
        }
        rows=UINT((cursor+kPitch-1)/kPitch);
        return true;
    }
};
struct Scope {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> old;
    Scope(ID3D11DeviceContext4* c,ID3DDeviceContextState* state) noexcept : dc(c) {
        dc->SwapDeviceContextState(state,&old);dc->ClearState();
    }
    ~Scope() noexcept {dc->ClearState();dc->SwapDeviceContextState(old.Get(),nullptr);}
};
}

struct Renderer::Impl {
    Key key;
    Layout layout;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11ComputeShader> pack;
    ComPtr<ID3D11Buffer> raw;
    ComPtr<ID3D11ShaderResourceView> source;
    ComPtr<ID3D11UnorderedAccessView> packed;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    ComPtr<ID3D12DescriptorHeap> views;
    ComPtr<ID3D12Resource> privateDepth,geometry;
    ComPtr<ID3D12QueryHeap> query;
    ComPtr<ID3D12Resource> readback;
    Shared z,atlas;
    D3D12_CPU_DESCRIPTOR_HANDLE dsv{};
    Slot slots[kSlots];
    UINT capacity=0;
    UINT64 serial=0;
    HRESULT error=S_OK;
    const char* fault=nullptr;
    retire12::ReturnFence retirement;
    bool recording=false;
    bool TryRetire(ID3D11DeviceContext* current) noexcept {
        return !recording && retirement.Poll(current,owner.Get(),context.Get(),ready.Get(),
                                              ready11.Get(),done.Get(),serial);
    }
    bool Check(HRESULT hr,const char* stage) noexcept {
        if(SUCCEEDED(hr))return true;
        fault=stage;error=hr;return false;
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias) noexcept {
        HANDLE handle=nullptr;
        if(!Check(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"field fence") ||
           !Check(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"field fence handle"))return false;
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));
        CloseHandle(handle);
        return Check(hr,"field fence import");
    }
    bool Resource(D3D12_RESOURCE_DESC d,ComPtr<ID3D12Resource>& out,bool shared=false) noexcept {
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;
        return Check(device->CreateCommittedResource(&hp,shared ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE,
                     &d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&out)),"field allocation");
    }
    bool Share(Shared& out,UINT w,UINT h,DXGI_FORMAT format,bool writable) noexcept {
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;d.Format=format;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        if(writable)d.Flags|=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        HANDLE handle=nullptr;
        if(!Resource(d,out.gpu,true) ||
           !Check(device->CreateSharedHandle(out.gpu.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"field texture handle"))return false;
        const auto hr=graphics->OpenSharedResource1(handle,IID_PPV_ARGS(&out.host));
        CloseHandle(handle);
        return Check(hr,"field texture import");
    }
    bool Capacity(UINT rows) noexcept {
        if(rows<=capacity)return true;
        if(serial && done->GetCompletedValue()<serial)return false;
        UINT amount=1;
        while(amount<rows)amount*=2;
        for(auto& slot:slots)slot.rows=0;
        source.Reset();raw.Reset();packed.Reset();atlas=Shared{};geometry.Reset();
        D3D11_BUFFER_DESC b{};
        b.ByteWidth=amount*kPitch;b.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format=DXGI_FORMAT_R32_TYPELESS;view.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;
        view.BufferEx.NumElements=amount*kWords;view.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
        D3D12_RESOURCE_DESC vb{};
        vb.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;vb.Width=b.ByteWidth;vb.Height=1;vb.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if(!Check(graphics->CreateBuffer(&b,nullptr,&raw),"field raw buffer") ||
           !Check(graphics->CreateShaderResourceView(raw.Get(),&view,&source),"field raw SRV") ||
           !Share(atlas,kWords,amount,DXGI_FORMAT_R32_UINT,true) ||
           !Check(graphics->CreateUnorderedAccessView(atlas.host.Get(),nullptr,&packed),"field transfer UAV") ||
           !Resource(vb,geometry))return false;
        capacity=amount;return true;
    }
    bool Pipeline(HMODULE runtime,const Programs& code) noexcept {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Check(E_NOINTERFACE,"field root serializer");
        D3D12_ROOT_PARAMETER parameters[2]{};
        parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        parameters[0].Descriptor={0,0};
        parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[1].Constants={1,0,16};
        parameters[0].ShaderVisibility=parameters[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters=2;signature.pParameters=parameters;
        signature.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> blob;
        if(!Check(serialize(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"field serialize") ||
           !Check(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)),
                  "field root"))return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature=root.Get();p.VS={code.vertex,sizeof(code.vertex)};p.PS={code.pixel,sizeof(code.pixel)};
        p.SampleMask=0xffffffffu;p.SampleDesc.Count=1;p.DSVFormat=DXGI_FORMAT_D32_FLOAT;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        const D3D12_INPUT_ELEMENT_DESC element{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,
                                                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0};
        p.InputLayout={&element,1};
        auto& raster=p.RasterizerState;
        const auto& r=key.raster;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        raster.AntialiasedLineEnable=r.AntialiasedLineEnable;
        auto& ds=p.DepthStencilState;
        ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D12_COMPARISON_FUNC(key.test.DepthFunc);
        ds.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        ds.BackFace=ds.FrontFace;
        return Check(device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&pso)),"field graphics PSO");
    }
    bool Init(const Programs& code) noexcept {
        if(!code.Valid())return Check(E_INVALIDARG,"field shader version");
        const HMODULE runtime=post12::Runtime12();
        const auto create=dx12::Entry<decltype(&D3D12CreateDevice)>(runtime,"D3D12CreateDevice");
        if(!create)return Check(E_NOINTERFACE,"field DX12 runtime");
        ComPtr<ID3D11Device> base;owner->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        const auto level=base->GetFeatureLevel();
        const UINT flags=(base->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED) ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        D3D12_COMMAND_QUEUE_DESC q{};q.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        ComPtr<ID3DBlob> bridge;
        if(!Check(owner.As(&context),"field context4") || !Check(base.As(&graphics),"field device5") ||
           !Check(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"field context state") ||
           !Check(base.As(&dxgi),"field DXGI") || !Check(dxgi->GetAdapter(&adapter),"field adapter") ||
           !Check(create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"field device") ||
           !Check(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)),"field queue") ||
           !Fence(ready,ready11) || !Fence(done,done11) || !Pipeline(runtime,code) ||
           !Check(D3DCompile(kPack,sizeof(kPack)-1,"field pack",nullptr,nullptr,"main","cs_5_0",
                  D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&bridge,nullptr),"field pack compile") ||
           !Check(graphics->CreateComputeShader(bridge->GetBufferPointer(),bridge->GetBufferSize(),nullptr,&pack),"field pack shader"))return false;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;heap.NumDescriptors=1;
        if(!Check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)),"field DSV heap"))return false;
        dsv=views->GetCPUDescriptorHandleForHeapStart();
        return Target();
    }
    bool Paired() noexcept {
        // The DX11 depth buffer and its compression metadata must always
        // stay under DX11 ownership. An external DEPTH_WRITE can leave
        // later native LESS_EQUAL tests using stale hierarchical depth,
        // even after COMMON and the cross-device fence have completed.
        // Only DX11 copies touch the original, one whole selected slice
        // each way. DX12 never gets a reference to the original resource.
        D3D11_TEXTURE2D_DESC d{};
        d.Width=key.width;d.Height=key.height;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R32_TYPELESS;
        d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags=post12::kSharedFlags;
        Shared candidate;
        if(FAILED(graphics->CreateTexture2D(&d,nullptr,&candidate.host)) ||
           !post12::AttachShared(candidate.host.Get()) ||
           !post12::BorrowShared(candidate.host.Get(),device.Get(),&candidate.gpu))return false;
        z=std::move(candidate);
        return true;
    }
    bool Target() noexcept {
        if(!key.allowPaired || !Paired()) {
            // Some drivers only support sharing an ordinary R32 texture.
            // In that case use two extra copies on the DX12 queue.
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=key.width;d.Height=key.height;
            d.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;d.Format=DXGI_FORMAT_R32_TYPELESS;
            if(!Share(z,key.width,key.height,DXGI_FORMAT_R32_FLOAT,false) || !Resource(d,privateDepth))return false;
        }
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D32_FLOAT;dv.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(privateDepth ? privateDepth.Get() : z.gpu.Get(),&dv,dsv);
        return true;
    }
    bool Coverage() noexcept {
        if(query && readback)return true;
        D3D12_QUERY_HEAP_DESC desc{};
        desc.Type=D3D12_QUERY_HEAP_TYPE_OCCLUSION;desc.Count=1;
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_READBACK;
        hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=sizeof(UINT64);
        d.Height=d.MipLevels=d.DepthOrArraySize=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return Check(device->CreateQueryHeap(&desc,IID_PPV_ARGS(&query)),"field probe query") &&
            Check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr,IID_PPV_ARGS(&readback)),"field probe samples");
    }
    bool Record(Slot& slot,const Frame& frame) noexcept {
        constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!slot.allocator) {
            if(!Check(device->CreateCommandAllocator(direct,IID_PPV_ARGS(&slot.allocator)),"field allocator") ||
               !Check(device->CreateCommandList(0,direct,slot.allocator.Get(),pso.Get(),IID_PPV_ARGS(&slot.list)),"field list"))return false;
        } else if(!Check(slot.allocator->Reset(),"field allocator reset") ||
                  !Check(slot.list->Reset(slot.allocator.Get(),pso.Get()),"field list reset"))return false;
        auto* list=slot.list.Get();
        auto* depth=privateDepth ? privateDepth.Get() : z.gpu.Get();
        using State=D3D12_RESOURCE_STATES;
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE,dst=D3D12_RESOURCE_STATE_COPY_DEST;
        constexpr auto draw=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER|D3D12_RESOURCE_STATE_INDEX_BUFFER;
        constexpr auto write=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        auto change=[&](ID3D12Resource* resource,State from,State to) {
            D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};
            list->ResourceBarrier(1,&b);
        };
        if(!privateDepth)change(depth,common,write);
        else {
            change(z.gpu.Get(),common,src);change(depth,common,dst);
            list->CopyResource(depth,z.gpu.Get());
            change(depth,dst,write);
        }
        change(atlas.gpu.Get(),common,src);change(geometry.Get(),common,dst);
        D3D12_TEXTURE_COPY_LOCATION from{},to{};
        from.pResource=atlas.gpu.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource=geometry.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,kWords,layout.rows,1,kPitch};
        const D3D12_BOX region{0,0,0,kWords,layout.rows,1};
        list->CopyTextureRegion(&to,0,0,0,&from,&region);
        change(geometry.Get(),dst,draw);change(atlas.gpu.Get(),src,common);
        const auto gpu=geometry->GetGPUVirtualAddress();
        list->SetGraphicsRootSignature(root.Get());
        list->SetGraphicsRootConstantBufferView(0,gpu);
        const auto& v=frame.viewport;
        const D3D12_VIEWPORT vp{v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth};
        const D3D12_RECT clip{0,0,LONG(key.width),LONG(key.height)};
        list->RSSetViewports(1,&vp);list->RSSetScissorRects(1,&clip);
        list->OMSetRenderTargets(0,nullptr,FALSE,&dsv);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if(frame.compare)list->BeginQuery(query.Get(),D3D12_QUERY_TYPE_OCCLUSION,0);
        for(std::size_t i=0;i<frame.draws.size();++i) {
            const auto& d=frame.draws[i];const auto& m=layout.meshes[i];
            if(m.newVertex) {
                const D3D12_VERTEX_BUFFER_VIEW vertex{gpu+m.vertex,m.vbytes,kStride};
                list->IASetVertexBuffers(0,1,&vertex);
            }
            const D3D12_INDEX_BUFFER_VIEW index{gpu+m.index,m.ibytes,d.format};
            list->IASetIndexBuffer(&index);
            list->SetGraphicsRoot32BitConstants(1,16,d.world,0);
            list->DrawIndexedInstanced(d.count,1,0,0,0);
        }
        if(frame.compare) {
            list->EndQuery(query.Get(),D3D12_QUERY_TYPE_OCCLUSION,0);
            list->ResolveQueryData(query.Get(),D3D12_QUERY_TYPE_OCCLUSION,0,1,readback.Get(),0);
        }
        if(!privateDepth)change(depth,write,common);
        else {
            change(depth,write,src);change(z.gpu.Get(),src,dst);
            list->CopyResource(z.gpu.Get(),depth);
            change(z.gpu.Get(),dst,common);change(depth,src,common);
        }
        change(geometry.Get(),draw,common);
        return Check(list->Close(),"field list close");
    }
    void Pack(const Frame& frame) noexcept {
        // All resources are from the current submissions, not a stale
        // copy retained across terrain deformation or a world-origin shift.
        // The ZPass reads b0's view/projection in the first 192 bytes.
        // EDF's per-object 0x112D0F0 toggle changes a later field; the
        // 0x112E650 refresh leaves these matrices unchanged throughout.
        context->CopySubresourceRegion(raw.Get(),0,0,0,0,frame.system.Get(),0,nullptr);
        for(std::size_t i=0;i<frame.draws.size();++i) {
            const auto& d=frame.draws[i];const auto& m=layout.meshes[i];
            if(m.newVertex)context->CopySubresourceRegion(raw.Get(),0,m.vertex,0,0,d.vb.Get(),0,nullptr);
            context->CopySubresourceRegion(raw.Get(),0,m.index,0,0,d.ib.Get(),0,nullptr);
        }
        context->CSSetShader(pack.Get(),nullptr,0);
        context->CSSetShaderResources(0,1,source.GetAddressOf());
        context->CSSetUnorderedAccessViews(0,1,packed.GetAddressOf(),nullptr);
        context->Dispatch(kWords/64,layout.rows,1);
        coverage::geometry::Pack(frame.compare);
        context->ClearState();
    }
    bool Execute(ID3D11Texture2D* target,UINT subresource,const Frame& frame,Stats& stats) noexcept {
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || FAILED(device->GetDeviceRemovedReason()) || FAILED(graphics->GetDeviceRemovedReason()))
            return Check(DXGI_ERROR_DEVICE_REMOVED,"field device removed");
        if(!layout.Build(frame)){stats.failure="field source buffers";return false;}
        if(!Capacity(layout.rows)){stats.failure="field resizing";return false;}
        // Neither reuse nor reset a command list until execution has
        // retired. On a miss replace the oldest available list.
        Slot* available=nullptr;
        bool reuse=false;
        for(auto& candidate:slots) {
            if(candidate.complete>completed)continue;
            if(layout.Matches(candidate,frame)){available=&candidate;reuse=true;break;}
            if(!available || candidate.complete<available->complete)available=&candidate;
        }
        if(!available){stats.failure="field ring busy";return false;}
        auto& slot=*available;
        if(!reuse) {
            slot.rows=0;
            if((frame.compare && !Coverage()) || !Record(slot,frame))return false;
            layout.Remember(slot,frame);
        }
        Scope restore(context.Get(),isolated.Get());
        // A cascaded shadow map uses a single slice of a D32 array.
        // Copy only that complete subresource. Adjacent cascades stay live.
        retirement.touched=true;
        context->CopySubresourceRegion(z.host.Get(),0,0,0,0,target,subresource,nullptr);
        Pack(frame);
        const auto next=serial+1;
        if(!Check(context->Signal(ready11.Get(),next),"field signal"))return false;
        context->Flush();
        if(!Check(queue->Wait(ready.Get(),next),"field producer wait"))return false;
        ID3D12CommandList* lists[]{slot.list.Get()};
        if(!geometry12::Current()){stats.failure="offline session changed";return false;}
        queue->ExecuteCommandLists(1,lists);
        retirement.unconfirmed=true;
        const bool signalled=Check(queue->Signal(done.Get(),next),"field done");
        if(signalled){slot.complete=serial=next;retirement.unconfirmed=false;}
        const bool publish=signalled && Check(context->Wait(done11.Get(),serial),"field consumer wait");
        if(publish)context->CopySubresourceRegion(target,subresource,0,0,0,z.host.Get(),0,nullptr);
        coverage::geometry::Submitted(coverage::geometry::field,UINT(frame.draws.size()),frame.compare,publish);
        if(!publish)return false;
        if(frame.compare) {
            if(!Check(done->SetEventOnCompletion(serial,nullptr),"field probe completion") ||
               !Check(device->GetDeviceRemovedReason(),"field probe device"))return false;
            void* data=nullptr;
            const D3D12_RANGE range{0,sizeof(UINT64)},empty{};
            if(!Check(readback->Map(0,&range,&data),"field probe map"))return false;
            std::memcpy(&stats.samples,data,sizeof(stats.samples));readback->Unmap(0,&empty);
        }
        stats.reusedCommands=reuse;
        stats.pairedDepth=!privateDepth;
        stats.depthCopies=privateDepth ? 4u : 2u;
        stats.depthBytes=UINT64(key.width)*key.height*4*stats.depthCopies;
        stats.issued=UINT(frame.draws.size());stats.indices=layout.indices;stats.bytes=layout.rows*kPitch;
        return true;
    }
};
Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
void Renderer::Collect(ID3D11DeviceContext* context) noexcept {decltype(state_)::Collect(context);}
void Renderer::Reset() noexcept {
    if(state_ && !state_->recording && !state_.Retire(state_->owner.Get()))state_.Defer();
}
bool Renderer::Run(ID3D11DeviceContext* context,const Programs& code,const Frame& frame,Stats& stats) noexcept {
    stats=Stats{};
    if(frame.additional){stats.failure="field single depth transfer per view";return false;}
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !frame.depth || !frame.system ||
       frame.draws.empty() || !frame.test.DepthEnable || frame.test.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ALL ||
       frame.test.StencilEnable || frame.raster.ScissorEnable || !frame.viewport.Width || !frame.viewport.Height) {
        stats.failure="field pipeline";return false;
    }
    D3D11_DEPTH_STENCIL_VIEW_DESC view{};frame.depth->GetDesc(&view);
    ComPtr<ID3D11Resource> resource;frame.depth->GetResource(&resource);
    ComPtr<ID3D11Texture2D> target;
    const bool array=view.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    const UINT slice=array ? view.Texture2DArray.FirstArraySlice : 0;
    // A whole-array DSV is also valid. The verified vertex program writes
    // only SV_Position and no geometry shader is bound, so layer zero of
    // that view is the sole destination, relative to FirstArraySlice.
    if(view.Format!=DXGI_FORMAT_D32_FLOAT || view.Flags ||
       (array ? !view.Texture2DArray.ArraySize : view.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D) ||
       (array ? view.Texture2DArray.MipSlice : view.Texture2D.MipSlice) || !resource || FAILED(resource.As(&target))) {
        stats.failure="field depth view";return false;
    }
    D3D11_TEXTURE2D_DESC d{};target->GetDesc(&d);
    if(d.MipLevels!=1 || slice>=d.ArraySize || d.SampleDesc.Count!=1) {stats.failure="field depth shape";return false;}
    stats.slice=slice;
    const Key key{d.Width,d.Height,frame.raster,frame.test,frame.allowPaired};
    if(state_ && state_->recording){stats.failure="nested field submission";return false;}
    if(state_ && state_->owner.Get()!=context)state_.Defer();
    if(state_ && !state_->key.Same(key)) {
        if(state_->serial && state_->done->GetCompletedValue()<state_->serial) {
            stats.failure="field resize pending";return false;
        }
        Reset();
    }
    if(!state_) {
        if(!state_.Acquire(context)){stats.failure="field retirement capacity";return false;}
        state_->owner=context;state_->key=key;state_->Init(code);
    }
    state_->recording=true;
    const bool executed=!state_->fault && state_->Execute(target.Get(),slice,frame,stats);
    state_->recording=false;
    if(executed)return true;
    if(state_->fault) {
        stats.failure=state_->fault;stats.error=state_->error;
        if(state_->device && (!state_->serial || state_->done->GetCompletedValue()>=state_->serial)) {
            Reset();
            if(state_.Acquire(context)) {
                state_->owner=context;state_->key=key;state_->fault=stats.failure;state_->error=stats.error;
            }
        }
    }
    return false;
}
#include "gpufx_field12_probe.inc"
} // namespace crew::field12
