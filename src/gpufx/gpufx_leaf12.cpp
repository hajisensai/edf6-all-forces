// The map's two LeafRenderer kernels produce 80-byte vertex records.
// Keep the host buffer, materials, geometry shader and downstream draw.
#include "../render_transfer11.h"
#include "gpufx_leaf12.h"
#include "gpufx_retire12.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <new>

namespace crew::leaf12 {
using Microsoft::WRL::ComPtr;
bool Matches(const void* data,Program p) noexcept {
    if(!data || !p.size)return false;
    const auto* bytes=static_cast<const unsigned char*>(data);
    UINT h=2166136261u;for(UINT i=0;i<p.size;++i)h=(h^bytes[i])*16777619u;
    return h==p.hash;
}
bool Plan::Add(UINT slot,UINT stride,UINT first,UINT elements,UINT width) noexcept {
    constexpr UINT strides[2][5]={{0,0,0,16,32},{208,68,96,16,48}};
    if(unsigned(kind)>1 || !slot || slot>5 || !stride || strides[unsigned(kind)][slot-1]!=stride ||
       !elements || (UINT64(first)+elements)*stride>width || srv[slot-1].bytes || output.bytes)return false;
    // The 68-byte structure in t2 is not a power-of-two alignment.
    const UINT64 start=(UINT64(used)+stride-1)/stride*stride;
    const UINT64 bytes=UINT64(elements)*stride;
    if(start+bytes>limit)return false;
    srv[slot-1]={first*stride,UINT(start),UINT(bytes),stride};
    used=UINT(start+bytes);return true;
}
bool Plan::Finish(UINT first,UINT elements,UINT width,UINT groups) noexcept {
    if(unsigned(kind)>1 || output.bytes || !elements || (UINT64(first)+elements)*80>width)return false;
    for(UINT i=kind==Kind::billboard?3u:0u;i<5;++i)if(!srv[i].bytes)return false;
    const auto n=srv[4].Count();
    if((n+31)/32!=groups)return false;
    // Billboard stores precisely 4 vertices per t5 record. The leaf
    // kernel uses explicit scatter offsets and may leave holes, so take
    // the entire original UAV interval as input before computing.
    const UINT active=kind==Kind::billboard?n*4:elements;
    if(active>elements || UINT64(active)*80>limit)return false;
    if(kind==Kind::leaf && UINT64(used)+active*80>limit)return false;
    output={first*80,used,active*80,80};
    if(kind==Kind::leaf)used+=output.bytes;
    return true;
}
namespace {
bool Fail(Stats& s,const char* stage,HRESULT hr=E_INVALIDARG) noexcept {
    s.failure=stage;s.hr=hr;return false;
}
#define LEAF_HR(call,stage) do {const auto hr_=(call);if(FAILED(hr_))return Fail(s,stage,hr_);} while(0)
struct Bound {
    Plan plan;
    ComPtr<ID3D11Buffer> inputs[5],output;
    bool Capture(ID3D11DeviceContext* dc,const Command& c,Stats& s) noexcept {
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || unsigned(c.kind)>1 || !c.target ||
           !c.cb || !c.shader || !c.x || c.x>65535 || c.y!=1 || c.z!=1 ||
           !Matches(c.code,programs[unsigned(c.kind)]))return Fail(s,"contract");
        ComPtr<ID3D11Predicate> predicate;BOOL pred=FALSE;
        dc->GetPredication(&predicate,&pred);if(predicate)return Fail(s,"predicated");
        ComPtr<ID3D11ComputeShader> shader;
        ComPtr<ID3D11UnorderedAccessView> uav;
        ComPtr<ID3D11Buffer> cb;
        dc->CSGetShader(&shader,nullptr,nullptr);
        dc->CSGetUnorderedAccessViews(0,1,&uav);
        ComPtr<ID3D11DeviceContext1> c1;LEAF_HR(dc->QueryInterface(IID_PPV_ARGS(&c1)),"context1");
        UINT start=0,length=0;c1->CSGetConstantBuffers1(0,1,&cb,&start,&length);
        if(shader.Get()!=c.shader || uav.Get()!=c.target || cb.Get()!=c.cb || start || length<2)
            return Fail(s,"bindings");
        D3D11_BUFFER_DESC b{};cb->GetDesc(&b);
        if(b.ByteWidth!=sizeof(c.constants) || b.Usage!=D3D11_USAGE_DEFAULT ||
           !(b.BindFlags&D3D11_BIND_CONSTANT_BUFFER))return Fail(s,"constant");
        D3D11_UNORDERED_ACCESS_VIEW_DESC out{};uav->GetDesc(&out);
        ComPtr<ID3D11Resource> r;uav->GetResource(&r);
        if(!r || FAILED(r.As(&output)) || out.Format!=DXGI_FORMAT_UNKNOWN ||
           out.ViewDimension!=D3D11_UAV_DIMENSION_BUFFER || out.Buffer.Flags)return Fail(s,"UAV");
        plan.kind=c.kind;
        for(UINT i=c.kind==Kind::billboard?3u:0u;i<5;++i) {
            ComPtr<ID3D11ShaderResourceView> view;dc->CSGetShaderResources(1+i,1,&view);
            if(!view)return Fail(s,"missing SRV");
            D3D11_SHADER_RESOURCE_VIEW_DESC in{};view->GetDesc(&in);
            const bool ex=in.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
            if(in.Format!=DXGI_FORMAT_UNKNOWN || (ex?in.BufferEx.Flags!=0:in.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER))
                return Fail(s,"input format");
            r.Reset();view->GetResource(&r);
            if(!r || FAILED(r.As(&inputs[i])) || inputs[i].Get()==output.Get())return Fail(s,"alias");
            inputs[i]->GetDesc(&b);
            const UINT first=ex?in.BufferEx.FirstElement:in.Buffer.FirstElement;
            const UINT elements=ex?in.BufferEx.NumElements:in.Buffer.NumElements;
            if(!(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
               !plan.Add(i+1,b.StructureByteStride,first,elements,b.ByteWidth))return Fail(s,"input bounds");
        }
        output->GetDesc(&b);
        if(b.Usage!=D3D11_USAGE_DEFAULT || !(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
           b.StructureByteStride!=80 || !plan.Finish(out.Buffer.FirstElement,out.Buffer.NumElements,b.ByteWidth,c.x))
            return Fail(s,"output bounds");
        s.elements=plan.srv[4].Count();s.vertices=plan.output.Count();s.bytes=plan.output.bytes;s.tiles=plan.Tiles();
        return true;
    }
};
struct Scope {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> previous;
    Scope(ID3D11DeviceContext4* context,ID3DDeviceContextState* isolated) noexcept:dc(context) {
        dc->SwapDeviceContextState(isolated,&previous);dc->ClearState();
    }
    ~Scope() noexcept {
        dc->ClearState();dc->SwapDeviceContextState(previous.Get(),nullptr);
    }
};

struct Proof {
    ComPtr<ID3D11Buffer> before,trial,actual;
    bool Make(ID3D11Device* dev,Stats& s) noexcept {
        D3D11_BUFFER_DESC d{};d.Usage=D3D11_USAGE_STAGING;d.ByteWidth=s.bytes;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        LEAF_HR(dev->CreateBuffer(&d,nullptr,&before),"before");
        LEAF_HR(dev->CreateBuffer(&d,nullptr,&trial),"trial");
        LEAF_HR(dev->CreateBuffer(&d,nullptr,&actual),"actual");
        return true;
    }
    bool Compare(ID3D11DeviceContext* dc,Stats& s) noexcept {
        ID3D11Buffer* buffers[]={before.Get(),trial.Get(),actual.Get()};
        D3D11_MAPPED_SUBRESOURCE mapped[3]{};
        for(UINT i=0;i<3;++i) {
            const auto hr=dc->Map(buffers[i],0,D3D11_MAP_READ,0,&mapped[i]);
            if(FAILED(hr)) {
                while(i)dc->Unmap(buffers[--i],0);
                return Fail(s,"map",hr);
            }
        }
        const auto* old=static_cast<const BYTE*>(mapped[0].pData);
        const auto* a=static_cast<const BYTE*>(mapped[1].pData);
        const auto* b=static_cast<const BYTE*>(mapped[2].pData);
        for(UINT i=0;i<s.bytes;++i) {
            s.changed+=old[i]!=b[i];
            if(a[i]==b[i])continue;
            if(!s.different) {
                s.first=i;
                std::memcpy(&s.candidate,a+(i&~3u),4);
                std::memcpy(&s.reference,b+(i&~3u),4);
            }
            ++s.different;
        }
        s.compared=s.bytes;
        for(auto* item:buffers)dc->Unmap(item,0);
        return !s.different || Fail(s,"vertex mismatch",E_FAIL);
    }
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    Plan plan;
    UINT64 complete=0;
    bool Same(const Plan& other)const noexcept {
        if(!list || plan.kind!=other.kind || plan.output.bytes!=other.output.bytes)return false;
        for(UINT i=0;i<5;++i)if(plan.srv[i].bytes!=other.srv[i].bytes)return false;
        return true;
    }
};
struct Approval {
    ComPtr<ID3D11ComputeShader> shader;
    UINT attempts=0;
    bool approved=false,closed=false;
};
}
struct Renderer::Impl {
    retire12::ReturnFence retirement;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11Buffer> pool,linear;
    ComPtr<ID3D11Texture2D> tiled,atlas;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Resource> transfer,packed,output,constants;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> kernels[2];
    ComPtr<ID3D12DescriptorHeap> views;
    Approval passes[2]{};
    static constexpr UINT slots=64,cbStride=D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
    Slot packets[slots];
    unsigned char* mapped=nullptr;
    UINT64 serial=0,producer=0;
    bool closed=false;
    ~Impl() noexcept {
        // A pool release can unmap a tile still queued for copy-back
        // after the D3D12 completion signal. Drain on the owning D3D11
        // context at renderer retirement, never during a regular frame.
        if(producer && SUCCEEDED(graphics->GetDeviceRemovedReason()) && SUCCEEDED(device->GetDeviceRemovedReason())) {
            if(SUCCEEDED(crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).Signal(ready11.Get(),producer+1))) {
                crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).Flush();ready->SetEventOnCompletion(producer+1,nullptr);
            } else if(serial && done->GetCompletedValue()<serial) {
                crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
            }
        }
        if(mapped)constants->Unmap(0,nullptr);
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        LEAF_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        LEAF_HR(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Buffer(ComPtr<ID3D12Resource>& buffer,UINT bytes,D3D12_RESOURCE_FLAGS flags,bool upload,Stats& s) noexcept {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=upload?D3D12_HEAP_TYPE_UPLOAD:D3D12_HEAP_TYPE_DEFAULT;
        hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=bytes;d.Height=d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=flags;
        LEAF_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,upload?D3D12_RESOURCE_STATE_GENERIC_READ:
                  D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&buffer)),"buffer");
        return true;
    }
    bool Transport(Stats& s) noexcept {
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 options{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{DXGI_FORMAT_R32_UINT,0};
        LEAF_HR(graphics->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&options,sizeof(options)),"options");
        LEAF_HR(graphics->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof(support)),"tile format");
        if(options.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 ||
           !(support.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))return Fail(s,"tiles",DXGI_ERROR_UNSUPPORTED);
        D3D11_BUFFER_DESC b{};b.ByteWidth=limit;b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        LEAF_HR(graphics->CreateBuffer(&b,nullptr,&pool),"pool");
        b.MiscFlags=0;LEAF_HR(graphics->CreateBuffer(&b,nullptr,&linear),"linear");
        constexpr UINT capacity=limit/tile;
        D3D11_TEXTURE2D_DESC t{};t.Width=side;t.Height=capacity*side;t.Format=DXGI_FORMAT_R32_UINT;
        t.ArraySize=t.MipLevels=t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        t.MiscFlags=D3D11_RESOURCE_MISC_TILED;
        LEAF_HR(graphics->CreateTexture2D(&t,nullptr,&tiled),"tile");
        D3D11_PACKED_MIP_DESC mip{};D3D11_TILE_SHAPE shape{};D3D11_SUBRESOURCE_TILING sub{};
        UINT total=0,n=1;
        graphics->GetResourceTiling(tiled.Get(),&total,&mip,&shape,&n,0,&sub);
        if(total!=capacity || n!=1 || mip.NumPackedMips || shape.WidthInTexels!=side ||
           shape.HeightInTexels!=side || shape.DepthInTexels!=1 || sub.WidthInTiles!=1 ||
           sub.HeightInTiles!=capacity || sub.DepthInTiles!=1 || sub.StartTileIndexInOverallResource)
            return Fail(s,"tile shape");
        const UINT offset=0;
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE area{capacity,FALSE,0,0,0};
        LEAF_HR(dc->UpdateTileMappings(tiled.Get(),1,&origin,&area,pool.Get(),1,nullptr,&offset,&capacity,0),"tile map");
        t.MiscFlags=post12::kSharedFlags;t.BindFlags|=D3D11_BIND_RENDER_TARGET;
        LEAF_HR(graphics->CreateTexture2D(&t,nullptr,&atlas),"atlas");
        if(!post12::AttachShared(atlas.Get()) || !post12::BorrowShared(atlas.Get(),device.Get(),&transfer))
            return Fail(s,"atlas import",E_NOINTERFACE);
        return Buffer(packed,limit,D3D12_RESOURCE_FLAG_NONE,false,s) &&
               Buffer(output,limit,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,false,s);
    }
    bool Init(ID3D11DeviceContext* context,Stats& s) noexcept {
        owner=context;
        MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
        if(!GlobalMemoryStatusEx(&mem) || mem.ullAvailPageFile<UINT64(limit)*8+(128ull<<20))
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        const HMODULE runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        LEAF_HR(base.As(&graphics),"device5");
        LEAF_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        LEAF_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"isolated state");
        LEAF_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,5,1,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,5}};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[0].Descriptor={0,0};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[1].DescriptorTable={2,ranges};
        D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=2;root.pParameters=params;
        ComPtr<ID3DBlob> blob;
        LEAF_HR(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"root serialize");
        LEAF_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
               IID_PPV_ARGS(&signature)),"signature");
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;d.NumDescriptors=6*slots;d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        LEAF_HR(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&views)),"heap");
        if(!Transport(s) || !Buffer(constants,slots*cbStride,D3D12_RESOURCE_FLAG_NONE,true,s))return false;
        D3D12_RANGE none{};void* p=nullptr;
        LEAF_HR(constants->Map(0,&none,&p),"map");mapped=static_cast<unsigned char*>(p);
        return true;
    }
    bool Record(UINT slot,const Plan& plan,const Command& cmd,Stats& s) noexcept {
        const UINT type=unsigned(cmd.kind);
        if(!kernels[type]) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC p{};p.pRootSignature=signature.Get();
            p.CS={cmd.code,programs[type].size};
            LEAF_HR(device->CreateComputePipelineState(&p,IID_PPV_ARGS(&kernels[type])),"leaf PSO");
        }
        auto& packet=packets[slot];
        constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(packet.list) {
            LEAF_HR(packet.allocator->Reset(),"allocator reset");
            LEAF_HR(packet.list->Reset(packet.allocator.Get(),kernels[type].Get()),"list reset");
        } else {
            LEAF_HR(device->CreateCommandAllocator(direct,IID_PPV_ARGS(&packet.allocator)),"allocator");
            LEAF_HR(device->CreateCommandList(0,direct,packet.allocator.Get(),kernels[type].Get(),
                   IID_PPV_ARGS(&packet.list)),"list");
        }
        packet.plan=plan;
        auto* list=packet.list.Get();
        const auto stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto cpu=views->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=6*stride*slot;
        auto gpu=views->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=6*stride*slot;
        for(const auto& span:plan.srv) {
            D3D12_SHADER_RESOURCE_VIEW_DESC d{};d.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            d.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            d.Buffer.StructureByteStride=span.bytes?span.stride:4;
            d.Buffer.NumElements=span.bytes?span.Count():1;
            d.Buffer.FirstElement=span.dst/d.Buffer.StructureByteStride;
            device->CreateShaderResourceView(span.bytes?packed.Get():nullptr,&d,cpu);
            cpu.ptr+=stride;
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements=plan.output.Count();u.Buffer.StructureByteStride=80;
        device->CreateUnorderedAccessView(output.Get(),nullptr,&u,cpu);
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,from=D3D12_RESOURCE_STATE_COPY_SOURCE,
                       to=D3D12_RESOURCE_STATE_COPY_DEST,read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                       write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        auto move=[&](ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b) {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,b};list->ResourceBarrier(1,&barrier);
        };
        D3D12_TEXTURE_COPY_LOCATION tex{},buffer{};
        tex.pResource=transfer.Get();tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        buffer.pResource=packed.Get();buffer.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        buffer.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,side,side*plan.Tiles(),1,side*4};
        const D3D12_BOX input{0,0,0,side,side*plan.Tiles(),1};
        move(transfer.Get(),common,from);move(packed.Get(),common,to);
        list->CopyTextureRegion(&buffer,0,0,0,&tex,&input);
        if(plan.kind==Kind::leaf) {
            move(packed.Get(),to,from);move(output.Get(),common,to);
            list->CopyBufferRegion(output.Get(),0,packed.Get(),plan.output.dst,plan.output.bytes);
            move(packed.Get(),from,read);move(output.Get(),to,write);
        } else {
            move(packed.Get(),to,read);move(output.Get(),common,write);
        }
        list->SetComputeRootSignature(signature.Get());
        list->SetDescriptorHeaps(1,views.GetAddressOf());
        list->SetComputeRootConstantBufferView(0,constants->GetGPUVirtualAddress()+slot*cbStride);
        list->SetComputeRootDescriptorTable(1,gpu);
        list->Dispatch(cmd.x,1,1);
        move(packed.Get(),read,common);move(output.Get(),write,from);move(transfer.Get(),from,to);
        buffer.pResource=output.Get();
        buffer.PlacedFootprint.Footprint.Height=((plan.output.bytes+tile-1)/tile)*side;
        list->CopyTextureRegion(&tex,0,0,0,&buffer,nullptr);
        move(output.Get(),from,common);move(transfer.Get(),to,common);
        LEAF_HR(list->Close(),"close");
        return true;
    }
    static D3D11_BOX Region(const Span& v) noexcept {return {v.src,0,0,v.src+v.bytes,1,1};}
    void Transfer(bool toNative,UINT tiles) const noexcept {
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE region{tiles,FALSE,0,0,0};
        const D3D11_BOX area{0,0,0,side,side*tiles,1};
        if(toNative) {
            crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopyTiles(tiled.Get(),&origin,&region,linear.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
            crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(atlas.Get(),0,0,0,0,tiled.Get(),0,&area);
        } else {
            crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(tiled.Get(),0,0,0,0,atlas.Get(),0,&area);
            crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopyTiles(tiled.Get(),&origin,&region,linear.Get(),0,D3D11_TILE_COPY_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
        }
    }
    bool Submit(UINT slot,const Bound& b,const Command& cmd,Proof* proof,Stats& s) noexcept {
        retirement.touched=true;
        auto& p=packets[slot];
        std::memcpy(mapped+slot*cbStride,cmd.constants,sizeof(cmd.constants));
        Scope scope(dc.Get(),isolated.Get());
        const auto& dest=b.plan.output;
        const auto out=Region(dest);
        if(proof)crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(proof->before.Get(),0,0,0,0,b.output.Get(),0,&out);
        for(UINT i=0;i<5;++i) {
            const auto& v=b.plan.srv[i];if(!v.bytes)continue;
            const auto box=Region(v);
            crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(linear.Get(),0,v.dst,0,0,b.inputs[i].Get(),0,&box);
            ++s.copies11;
        }
        if(b.plan.kind==Kind::leaf) {
            crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(linear.Get(),0,dest.dst,0,0,b.output.Get(),0,&out);
            ++s.copies11;
        }
        Transfer(true,b.plan.Tiles());s.copies11+=2;
        const auto next=serial+1;producer=next;
        LEAF_HR(crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).Signal(ready11.Get(),next),"producer signal");
        crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).Flush();LEAF_HR(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* list=p.list.Get();queue->ExecuteCommandLists(1,&list);retirement.unconfirmed=true;
        s.executed=true;s.copies12=b.plan.kind==Kind::leaf?3u:2u;
        const auto signal=queue->Signal(done.Get(),next);
        if(FAILED(signal)) {
            ++producer;
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),producer))) {
                ready->SetEventOnCompletion(producer,nullptr);
                retirement.unconfirmed=ready->GetCompletedValue()<producer;
            }
            return Fail(s,"consumer signal",signal);
        }
        serial=p.complete=next;
        retirement.unconfirmed=false;
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        if(!cmd.Current())return Fail(s,"session",E_ABORT);
        Transfer(false,(dest.bytes+tile-1)/tile);s.copies11+=2;
        const D3D11_BOX packedResult{0,0,0,dest.bytes,1,1};
        crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(b.output.Get(),0,dest.src,0,0,linear.Get(),0,&packedResult);
        ++s.copies11;
        if(proof) {
            crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(proof->trial.Get(),0,0,0,0,b.output.Get(),0,&out);
            crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(b.output.Get(),0,dest.src,0,0,proof->before.Get(),0,nullptr);
        }
        return true;
    }
    bool Execute(const Bound& b,const Command& c,Stats& s) noexcept {
        if(closed)return Fail(s,"device closed",E_FAIL);
        auto& approval=passes[unsigned(c.kind)];
        if(approval.shader.Get()!=c.shader) {
            approval=Approval{};approval.shader=c.shader;
        }
        if(approval.closed)return Fail(s,"unapproved",E_FAIL);
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || FAILED(device->GetDeviceRemovedReason()) || FAILED(graphics->GetDeviceRemovedReason())) {
            closed=true;return Fail(s,"device lost",DXGI_ERROR_DEVICE_REMOVED);
        }
        UINT slot=slots;
        for(UINT i=0;i<slots;++i) {
            const auto& p=packets[i];
            if(p.complete>completed)continue;
            if(p.Same(b.plan)){slot=i;s.reused=true;break;}
            if(slot==slots || p.complete<packets[slot].complete)slot=i;
        }
        if(slot==slots)return Fail(s,"ring busy",DXGI_ERROR_WAS_STILL_DRAWING);
        Proof proof;
        if(!approval.approved && !proof.Make(graphics.Get(),s)){approval.closed=true;return false;}
        if(!s.reused && !Record(slot,b.plan,c,s)){packets[slot]=Slot{};approval.closed=true;return false;}
        if(!c.Current())return Fail(s,"session",E_ABORT);
        if(!Submit(slot,b,c,approval.approved?nullptr:&proof,s)){closed=true;return false;}
        if(approval.approved){s.approved=s.committed=true;return true;}
        dc->Dispatch(c.x,1,1);s.original=true;++approval.attempts;
        Scope isolate(dc.Get(),isolated.Get());
        const auto region=Region(b.plan.output);
        crew::coverage::Host11(crew::coverage::HostStage::leaf,dc).CopySubresourceRegion(proof.actual.Get(),0,0,0,0,b.output.Get(),0,&region);
        if(!c.Current() || !proof.Compare(dc.Get(),s))approval.closed=true;
        else if(s.Exact())s.approved=approval.approved=true;
        else {
            Fail(s,"no coverage",S_FALSE);
            if(approval.attempts>=3)approval.closed=true;
        }
        return true;
    }
};
Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
bool Renderer::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!state_)return true;
    auto& p=*state_;
    if(!p.retirement.Poll(context,p.owner.Get(),p.dc.Get(),p.ready.Get(),p.ready11.Get(),p.done.Get(),p.serial))return false;
    p.producer=0; // the host tail is proved complete. No second, blocking drain on destruction.
    Reset();
    return true;
}
void Renderer::Reset() noexcept {state_.reset();}
bool Renderer::Run(ID3D11DeviceContext* dc,const Command& c,Stats& s) noexcept {
    s=Stats{};
    if(!c.Current())return Fail(s,"inactive",E_ABORT);
    Bound b;
    if(!b.Capture(dc,c,s))return false;
    if(state_ && state_->owner.Get()!=dc) {
        if(state_->retirement.unconfirmed)return Fail(s,"view pending",DXGI_ERROR_WAS_STILL_DRAWING);
        Reset();
    }
    if(!state_) {
        state_.reset(new(std::nothrow) Impl);
        if(!state_)return Fail(s,"state",E_OUTOFMEMORY);
        if(!state_->Init(dc,s)) {
            state_.reset(new(std::nothrow) Impl);
            if(state_){state_->owner=dc;state_->closed=true;}
            return false;
        }
    }
    return state_->Execute(b,c,s);
}
#undef LEAF_HR
} // namespace crew::leaf12
