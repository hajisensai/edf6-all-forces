#include "../render_transfer11.h"
#include "gpufx_cluster12.h"
#include "gpufx_retire12.h"
#include <cstring>
#include <new>

namespace crew::cluster12 {
using Microsoft::WRL::ComPtr;
bool Matches(const void* data,Program code) noexcept {
    if(!data || !code.size)return false;
    UINT h=2166136261u;
    const auto* bytes=static_cast<const unsigned char*>(data);
    for(UINT i=0;i<code.size;++i)h=(h^bytes[i])*16777619u;
    return h==code.hash;
}
namespace {
constexpr UINT tile=65536,side=128,limit=4*tile,resultOffset=limit;
constexpr UINT cameraAt=0,lightingAt=768,lightsAt=1280,historyAt=lightsAt+lightBytes*maxLights;
constexpr UINT offsets[]={cameraAt,lightingAt,lightsAt,historyAt,historyAt+planeBytes,historyAt+2*planeBytes};
constexpr UINT lengths[]={cameraBytes,lightingBytes,maxLights*lightBytes,planeBytes,planeBytes,planeBytes};
static_assert(historyAt+outputBytes<=limit && outputBytes<=tile*2 && side*side*4==tile);
static_assert(!(lightingAt%256) && !(lightsAt%lightBytes));
bool Fail(Stats& s,const char* stage,HRESULT hr=E_INVALIDARG) noexcept {
    s.failure=stage;s.hr=hr;return false;
}
#define CLUSTER_HR(call,stage) do {const auto hr_=(call);if(FAILED(hr_))return Fail(s,stage,hr_);} while(0)
struct Bound {
    ComPtr<ID3D11Buffer> data[6];
    bool Capture(ID3D11DeviceContext* dc,const Command& c,Stats& s) noexcept {
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !c.Valid() || !c.cs ||
           !c.cb[0] || !c.cb[1] || !c.lights || !Matches(c.code,shader))return Fail(s,"contract");
        ComPtr<ID3D11Predicate> predicate;BOOL yes=FALSE;
        dc->GetPredication(&predicate,&yes);
        if(predicate)return Fail(s,"predicated");
        ComPtr<ID3D11ComputeShader> actual;dc->CSGetShader(&actual,nullptr,nullptr);
        if(actual.Get()!=c.cs)return Fail(s,"CS");
        ComPtr<ID3D11DeviceContext1> c1;CLUSTER_HR(dc->QueryInterface(IID_PPV_ARGS(&c1)),"context1");
        for(UINT i=0;i<2;++i) {
            UINT first=0,visible=0;
            c1->CSGetConstantBuffers1(i*2,1,&data[i],&first,&visible);
            if(data[i].Get()!=c.cb[i] || first || visible<lengths[i]/16)return Fail(s,i?"b2":"b0");
        }
        ComPtr<ID3D11ShaderResourceView> input;dc->CSGetShaderResources(0,1,&input);
        if(input.Get()!=c.lights)return Fail(s,"t0");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};input->GetDesc(&view);
        const bool extended=view.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
        if(view.Format!=DXGI_FORMAT_UNKNOWN || (extended?view.BufferEx.Flags!=0:view.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER) ||
           (extended?view.BufferEx.FirstElement:view.Buffer.FirstElement) ||
           (extended?view.BufferEx.NumElements:view.Buffer.NumElements)!=maxLights)return Fail(s,"light view");
        ComPtr<ID3D11Resource> r;input->GetResource(&r);
        if(!r || FAILED(r.As(&data[2])))return Fail(s,"light resource");
        for(UINT axis=0;axis<3;++axis) {
            ComPtr<ID3D11UnorderedAccessView> output;dc->CSGetUnorderedAccessViews(axis,1,&output);
            if(!output || output.Get()!=c.out[axis])return Fail(s,"UAV");
            D3D11_UNORDERED_ACCESS_VIEW_DESC u{};output->GetDesc(&u);
            if(u.ViewDimension!=D3D11_UAV_DIMENSION_BUFFER || u.Format!=DXGI_FORMAT_UNKNOWN ||
               u.Buffer.Flags || u.Buffer.FirstElement || u.Buffer.NumElements!=cells)return Fail(s,"cell view");
            r.Reset();output->GetResource(&r);
            if(!r || FAILED(r.As(&data[axis+3])))return Fail(s,"cell resource");
        }
        for(UINT i=0;i<6;++i) {
            D3D11_BUFFER_DESC d{};data[i]->GetDesc(&d);
            if(d.ByteWidth!=lengths[i] || d.Usage!=D3D11_USAGE_DEFAULT || d.CPUAccessFlags)return Fail(s,"length");
            if(i<2) {
                if(!(d.BindFlags&D3D11_BIND_CONSTANT_BUFFER))return Fail(s,"constant");
            } else if(!(d.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
                      d.StructureByteStride!=(i==2?lightBytes:cellBytes))return Fail(s,"stride");
            for(UINT j=0;j<i;++j)if(data[j].Get()==data[i].Get())return Fail(s,"alias");
        }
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

struct Snapshot {
    ComPtr<ID3D11Buffer> input,published,actual;
    bool Init(ID3D11Device* dev,Stats& s) noexcept {
        D3D11_BUFFER_DESC d{};d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        d.ByteWidth=limit;CLUSTER_HR(dev->CreateBuffer(&d,nullptr,&input),"input proof");
        d.ByteWidth=outputBytes;CLUSTER_HR(dev->CreateBuffer(&d,nullptr,&published),"native proof");
        CLUSTER_HR(dev->CreateBuffer(&d,nullptr,&actual),"stock proof");
        return true;
    }
    static void Capture(ID3D11DeviceContext* dc,ID3D11Buffer* dst,const Bound& b) noexcept {
        for(UINT i=0;i<3;++i)crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopySubresourceRegion(dst,0,i*planeBytes,0,0,b.data[3+i].Get(),0,nullptr);
    }
    void Restore(ID3D11DeviceContext* dc,const Bound& b) const noexcept {
        for(UINT i=0;i<3;++i) {
            const auto offset=offsets[i+3];
            D3D11_BOX region{offset,0,0,offset+planeBytes,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopySubresourceRegion(b.data[3+i].Get(),0,0,0,0,input.Get(),0,&region);
        }
    }
    bool Compare(ID3D11DeviceContext* dc,ID3D12Resource* read,const Command& c,Stats& s) noexcept {
        ID3D11Buffer* resources[]={input.Get(),published.Get(),actual.Get()};
        D3D11_MAPPED_SUBRESOURCE m[3]{};
        for(UINT i=0;i<3;++i) {
            const auto hr=dc->Map(resources[i],0,D3D11_MAP_READ,0,&m[i]);
            if(FAILED(hr)) {
                while(i)dc->Unmap(resources[--i],0);
                return Fail(s,"host map",hr);
            }
        }
        void* pointer=nullptr;
        const D3D12_RANGE range{0,resultOffset+outputBytes};
        const auto hr=read->Map(0,&range,&pointer);
        if(SUCCEEDED(hr)) {
            const auto* host=static_cast<const BYTE*>(m[0].pData);
            const auto* native=static_cast<const BYTE*>(pointer);
            const auto* returned=static_cast<const BYTE*>(m[1].pData);
            const auto* expected=static_cast<const BYTE*>(m[2].pData);
            std::memcpy(&s.hostCount,host+lightingAt+countOffset,4);
            std::memcpy(&s.nativeCount,native+lightingAt+countOffset,4);
            for(UINT i=0;i<6;++i) {
                const auto* a=host+offsets[i];
                const auto* b=native+offsets[i];
                if(std::memcmp(a,b,lengths[i]))for(UINT j=0;j<lengths[i];++j)s.inputDifferent+=a[j]!=b[j];
                s.inputCompared+=lengths[i];
            }
            for(UINT j=0;j<outputBytes;++j) {
                s.changed[j/planeBytes]+=host[historyAt+j]!=expected[j];
                s.returnedDifferent+=returned[j]!=native[resultOffset+j];
                if(!c.count) {
                    if(j%cellBytes>=cellBytes-4)s.flagErrors+=expected[j]!=0;
                    else s.maskErrors+=expected[j]!=host[historyAt+j];
                }
                if(returned[j]==expected[j])continue;
                if(!s.different) {
                    s.first=j;
                    std::memcpy(&s.reference,expected+(j&~3u),4);
                    std::memcpy(&s.candidate,returned+(j&~3u),4);
                }
                ++s.different;
            }
            s.compared=outputBytes;
            const D3D12_RANGE none{};read->Unmap(0,&none);
        }
        for(auto* item:resources)dc->Unmap(item,0);
        if(FAILED(hr))return Fail(s,"native map",hr);
        if(c.count!=s.hostCount || c.count!=s.nativeCount)return Fail(s,"count",E_FAIL);
        if(s.inputDifferent || s.returnedDifferent)return Fail(s,"transfer",E_FAIL);
        if(s.flagErrors || s.maskErrors)return Fail(s,"empty contract",E_FAIL);
        return !s.different || Fail(s,"mask",E_FAIL);
    }
};
struct Packet {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 complete=0;
    bool verifying=false;
};
struct Identity {
    ComPtr<ID3D11ComputeShader> program;
    ComPtr<ID3D11Buffer> data[6];
    bool Same(const Command& c,const Bound& b) const noexcept {
        if(c.cs!=program.Get())return false;
        for(UINT i=0;i<6;++i)if(data[i].Get()!=b.data[i].Get())return false;
        return true;
    }
};
}
struct Renderer::Impl {
    retire12::ReturnFence retirement;
    Identity identity;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11Buffer> pool,linear;
    ComPtr<ID3D11Texture2D> tiled,atlas;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Resource> transfer,packed,outputs[3],readback;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12DescriptorHeap> views;
    Packet packets[16];
    UINT64 serial=0,producer=0;
    UINT unchanged=0;
    bool approved[2]{},rejected[2]{},closed=false;
    ~Impl() noexcept {
        // A pool release can unmap a tile still queued for copy-back
        // after the D3D12 completion signal. Drain on the owning D3D11
        // context at renderer retirement, never during a regular frame.
        if(producer && SUCCEEDED(graphics->GetDeviceRemovedReason()) && SUCCEEDED(device->GetDeviceRemovedReason())) {
            if(SUCCEEDED(crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).Signal(ready11.Get(),producer+1))) {
                crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).Flush();ready->SetEventOnCompletion(producer+1,nullptr);
            } else if(serial && done->GetCompletedValue()<serial) {
                crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
            }
        }

    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        CLUSTER_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        CLUSTER_HR(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Buffer(ComPtr<ID3D12Resource>& buffer,UINT bytes,D3D12_RESOURCE_FLAGS flags,bool cpu,Stats& s) noexcept {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=cpu?D3D12_HEAP_TYPE_READBACK:D3D12_HEAP_TYPE_DEFAULT;
        hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=bytes;d.Height=d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=flags;
        CLUSTER_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,cpu?D3D12_RESOURCE_STATE_COPY_DEST:
                  D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&buffer)),"buffer");
        return true;
    }
    bool Transport(Stats& s) noexcept {
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 options{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{DXGI_FORMAT_R32_UINT,0};
        CLUSTER_HR(graphics->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&options,sizeof(options)),"options");
        CLUSTER_HR(graphics->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof(support)),"tile format");
        if(options.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 ||
           !(support.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))return Fail(s,"tiles",DXGI_ERROR_UNSUPPORTED);
        D3D11_BUFFER_DESC b{};b.ByteWidth=limit;b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        CLUSTER_HR(graphics->CreateBuffer(&b,nullptr,&pool),"pool");
        b.MiscFlags=0;CLUSTER_HR(graphics->CreateBuffer(&b,nullptr,&linear),"linear");
        constexpr UINT capacity=limit/tile;
        D3D11_TEXTURE2D_DESC t{};t.Width=side;t.Height=capacity*side;t.Format=DXGI_FORMAT_R32_UINT;
        t.ArraySize=t.MipLevels=t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        t.MiscFlags=D3D11_RESOURCE_MISC_TILED;
        CLUSTER_HR(graphics->CreateTexture2D(&t,nullptr,&tiled),"tile");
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
        CLUSTER_HR(dc->UpdateTileMappings(tiled.Get(),1,&origin,&area,pool.Get(),1,nullptr,&offset,&capacity,0),"tile map");
        t.MiscFlags=post12::kSharedFlags;t.BindFlags|=D3D11_BIND_RENDER_TARGET;
        CLUSTER_HR(graphics->CreateTexture2D(&t,nullptr,&atlas),"atlas");
        if(!post12::AttachShared(atlas.Get()) || !post12::BorrowShared(atlas.Get(),device.Get(),&transfer))
            return Fail(s,"atlas import",E_NOINTERFACE);
        if(!Buffer(packed,limit,D3D12_RESOURCE_FLAG_NONE,false,s))return false;
        for(auto& buffer:outputs)if(!Buffer(buffer,planeBytes,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,false,s))
            return false;
        return Buffer(readback,resultOffset+outputBytes,D3D12_RESOURCE_FLAG_NONE,true,s);
    }
    bool Init(ID3D11DeviceContext* context,const Command& c,const Bound& b,Stats& s) noexcept {
        owner=context;identity.program=c.cs;
        for(UINT i=0;i<6;++i)identity.data[i]=b.data[i];
        MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
        if(!GlobalMemoryStatusEx(&mem) || mem.ullAvailPageFile<UINT64(limit)*8+(128ull<<20))
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        const HMODULE runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        CLUSTER_HR(base.As(&graphics),"device5");
        CLUSTER_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        CLUSTER_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"isolated state");
        CLUSTER_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,3,0,0,1}};
        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType=params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor={0,0};params[1].Descriptor={2,0};
        params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[2].DescriptorTable={2,ranges};
        D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=3;root.pParameters=params;
        ComPtr<ID3DBlob> blob;
        CLUSTER_HR(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"serialize");
        CLUSTER_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                   IID_PPV_ARGS(&signature)),"signature");
        D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
        ps.pRootSignature=signature.Get();ps.CS={c.code,shader.size};
        CLUSTER_HR(device->CreateComputePipelineState(&ps,IID_PPV_ARGS(&pipeline)),"PSO");
        if(!Transport(s))return false;
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=4;
        hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        CLUSTER_HR(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)),"views");
        auto handle=views->GetCPUDescriptorHandleForHeapStart();
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;srv.Buffer.FirstElement=lightsAt/lightBytes;
        srv.Buffer.StructureByteStride=lightBytes;srv.Buffer.NumElements=maxLights;
        device->CreateShaderResourceView(packed.Get(),&srv,handle);
        for(auto& target:outputs) {
            handle.ptr+=device->GetDescriptorHandleIncrementSize(hd.Type);
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;uav.Buffer.NumElements=cells;
            uav.Buffer.StructureByteStride=cellBytes;
            device->CreateUnorderedAccessView(target.Get(),nullptr,&uav,handle);
        }
        return true;
    }
    bool Record(Packet& p,bool proof,Stats& s) noexcept {
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        p=Packet{};p.verifying=proof;
        CLUSTER_HR(device->CreateCommandAllocator(type,IID_PPV_ARGS(&p.allocator)),"allocator");
        CLUSTER_HR(device->CreateCommandList(0,type,p.allocator.Get(),pipeline.Get(),IID_PPV_ARGS(&p.list)),"list");
        auto* list=p.list.Get();
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,from=D3D12_RESOURCE_STATE_COPY_SOURCE,
                       to=D3D12_RESOURCE_STATE_COPY_DEST,write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        const auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        auto move=[&](ID3D12Resource* r,D3D12_RESOURCE_STATES x,D3D12_RESOURCE_STATES y){
            D3D12_RESOURCE_BARRIER b{};b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,x,y};
            list->ResourceBarrier(1,&b);
        };
        D3D12_TEXTURE_COPY_LOCATION image{},buffer{};
        image.pResource=transfer.Get();image.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        buffer.pResource=packed.Get();buffer.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        buffer.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,side,4*side,1,side*4};
        move(image.pResource,common,from);move(buffer.pResource,common,to);
        list->CopyTextureRegion(&buffer,0,0,0,&image,nullptr);
        move(buffer.pResource,to,from);
        if(proof)list->CopyBufferRegion(readback.Get(),0,packed.Get(),0,limit);
        // The shader only clears ceil(lightCount/32) mask words and
        // the validity flag. Seed all three arrays from the host so the
        // rest of each 260-byte structure remains exactly as received.
        for(UINT i=0;i<3;++i) {
            move(outputs[i].Get(),common,to);
            list->CopyBufferRegion(outputs[i].Get(),0,packed.Get(),offsets[3+i],planeBytes);
            move(outputs[i].Get(),to,write);
        }
        move(buffer.pResource,from,read);
        list->SetComputeRootSignature(signature.Get());list->SetDescriptorHeaps(1,views.GetAddressOf());
        const auto address=packed->GetGPUVirtualAddress();
        list->SetComputeRootConstantBufferView(0,address+cameraAt);
        list->SetComputeRootConstantBufferView(1,address+lightingAt);
        list->SetComputeRootDescriptorTable(2,views->GetGPUDescriptorHandleForHeapStart());
        list->Dispatch(1,cells,1);
        move(buffer.pResource,read,to);
        for(UINT i=0;i<3;++i) {
            move(outputs[i].Get(),write,from);
            list->CopyBufferRegion(packed.Get(),planeBytes*i,outputs[i].Get(),0,planeBytes);
            move(outputs[i].Get(),from,common);
        }
        move(buffer.pResource,to,from);move(image.pResource,from,to);
        if(proof)list->CopyBufferRegion(readback.Get(),resultOffset,packed.Get(),0,outputBytes);
        buffer.PlacedFootprint.Footprint.Height=2*side;
        list->CopyTextureRegion(&image,0,0,0,&buffer,nullptr);
        move(image.pResource,to,common);move(buffer.pResource,from,common);
        CLUSTER_HR(list->Close(),"close");
        return true;
    }
    void Transfer(bool toNative,UINT tiles) const noexcept {
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE region{tiles,FALSE,0,0,0};
        const D3D11_BOX area{0,0,0,side,side*tiles,1};
        if(toNative) {
            crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopyTiles(tiled.Get(),&origin,&region,linear.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
            crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopySubresourceRegion(atlas.Get(),0,0,0,0,tiled.Get(),0,&area);
        } else {
            crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopySubresourceRegion(tiled.Get(),0,0,0,0,atlas.Get(),0,&area);
            crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopyTiles(tiled.Get(),&origin,&region,linear.Get(),0,D3D11_TILE_COPY_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
        }
    }
    bool Submit(Packet& p,const Bound& b,const Command& c,Snapshot* proof,Stats& s) noexcept {
        retirement.touched=true;
        Scope scope(dc.Get(),isolated.Get());
        // GPU copies at the original command boundary, before the
        // renderer can replace the light list for the following view.
        for(UINT i=0;i<6;++i)
            crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopySubresourceRegion(linear.Get(),0,offsets[i],0,0,b.data[i].Get(),0,nullptr);
        if(proof)crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopyResource(proof->input.Get(),linear.Get());
        Transfer(true,4);s.copies11=8;
        const auto next=serial+1;producer=next;
        CLUSTER_HR(crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).Signal(ready11.Get(),next),"producer signal");crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).Flush();
        CLUSTER_HR(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* list=p.list.Get();
        queue->ExecuteCommandLists(1,&list);retirement.unconfirmed=true;s.executed=true;s.copies12=8;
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
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        if(!c.Current())return Fail(s,"session",E_ABORT);
        Transfer(false,2);s.copies11+=2;
        for(UINT i=0;i<3;++i) {
            const D3D11_BOX box{i*planeBytes,0,0,(i+1)*planeBytes,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::cluster,dc).CopySubresourceRegion(b.data[i+3].Get(),0,0,0,0,linear.Get(),0,&box);
            ++s.copies11;
        }
        if(proof) {
            Snapshot::Capture(dc.Get(),proof->published.Get(),b);
            proof->Restore(dc.Get(),b);
        }
        return true;
    }
    bool EmptyControl(const Bound& live,const Command& c,Packet& packet,const Snapshot& original,Stats& s) noexcept {
        // Clone the three original 128-cell arrays. Only the last DWORD
        // of each row differs: the shader must clear it for an empty
        // list, and may not touch any of the other 64 words.
        Bound privateBound;
        ComPtr<ID3D11UnorderedAccessView> views11[3];
        for(UINT i=0;i<3;++i)privateBound.data[i]=live.data[i];
        std::unique_ptr<BYTE[]> seed(new(std::nothrow) BYTE[outputBytes]);
        if(!seed)return Fail(s,"empty seed",E_OUTOFMEMORY);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        CLUSTER_HR(dc->Map(original.input.Get(),0,D3D11_MAP_READ,0,&mapped),"empty source");
        std::memcpy(seed.get(),static_cast<const BYTE*>(mapped.pData)+historyAt,outputBytes);
        dc->Unmap(original.input.Get(),0);
        for(UINT axis=0;axis<3;++axis) {
            auto* data=seed.get()+planeBytes*axis;
            for(UINT row=0;row<cells;++row)
                std::memset(data+cellBytes*(row+1)-4,0xA4+axis,4);
            D3D11_BUFFER_DESC d{};live.data[axis+3]->GetDesc(&d);
            const D3D11_SUBRESOURCE_DATA init{data,0,0};
            CLUSTER_HR(graphics->CreateBuffer(&d,&init,&privateBound.data[axis+3]),"empty clone");
            D3D11_UNORDERED_ACCESS_VIEW_DESC view{};c.out[axis]->GetDesc(&view);
            CLUSTER_HR(graphics->CreateUnorderedAccessView(privateBound.data[axis+3].Get(),&view,&views11[axis]),
                       "empty clone UAV");
        }
        if(!c.Current() || done->GetCompletedValue()<packet.complete)return Fail(s,"empty inactive",E_ABORT);
        Stats proof;
        Snapshot scratch;
        if(!scratch.Init(graphics.Get(),proof))return Fail(s,proof.failure,proof.hr);
        const bool submitted=Submit(packet,privateBound,c,&scratch,proof);
        s.controlExecuted=proof.executed;
        if(!submitted)return Fail(s,proof.failure,proof.hr);
        Scope scope(dc.Get(),isolated.Get());
        ID3D11UnorderedAccessView* targets[]={views11[0].Get(),views11[1].Get(),views11[2].Get()};
        dc->CSSetShader(c.cs,nullptr,0);
        dc->CSSetConstantBuffers(0,1,c.cb);dc->CSSetConstantBuffers(2,1,c.cb+1);
        dc->CSSetShaderResources(0,1,&c.lights);
        dc->CSSetUnorderedAccessViews(0,3,targets,nullptr);
        dc->Dispatch(c.x,c.y,c.z);s.controlOriginal=true;
        dc->ClearState();
        Snapshot::Capture(dc.Get(),scratch.actual.Get(),privateBound);
        if(!c.Current())return Fail(s,"empty cancelled",E_ABORT);
        const bool compared=scratch.Compare(dc.Get(),readback.Get(),c,proof);
        s.control=static_cast<const Comparison&>(proof);
        if(!compared)return Fail(s,proof.failure,proof.hr);
        D3D11_MAPPED_SUBRESOURCE a{},b{};
        CLUSTER_HR(dc->Map(original.input.Get(),0,D3D11_MAP_READ,0,&a),"real inputs");
        const auto hr=dc->Map(scratch.input.Get(),0,D3D11_MAP_READ,0,&b);
        if(FAILED(hr)){dc->Unmap(original.input.Get(),0);return Fail(s,"control inputs",hr);}
        const auto* x=static_cast<const BYTE*>(a.pData);
        const auto* y=static_cast<const BYTE*>(b.pData);
        for(UINT i=0;i<3;++i)
            s.inputSeedErrors+=std::memcmp(x+offsets[i],y+offsets[i],lengths[i])!=0;
        s.inputSeedErrors+=std::memcmp(y+historyAt,seed.get(),outputBytes)!=0;
        dc->Unmap(scratch.input.Get(),0);dc->Unmap(original.input.Get(),0);
        return !s.inputSeedErrors || Fail(s,"control contents",E_FAIL);
    }
    bool Execute(const Bound& b,const Command& c,Stats& s) noexcept {
        const auto profile=unsigned(c.count!=0);
        if(closed || rejected[profile])return Fail(s,"unapproved",E_FAIL);
        const bool live=approved[profile];
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || FAILED(graphics->GetDeviceRemovedReason()) || FAILED(device->GetDeviceRemovedReason())) {
            closed=true;return Fail(s,"device lost",DXGI_ERROR_DEVICE_REMOVED);
        }
        Packet* chosen=nullptr;
        for(auto& p:packets)if(p.complete<=completed) {
            if(p.list && p.verifying==!live){chosen=&p;s.reused=true;break;}
            if(!chosen || p.complete<chosen->complete)chosen=&p;
        }
        if(!chosen)return Fail(s,"ring busy",DXGI_ERROR_WAS_STILL_DRAWING);
        Snapshot test;
        if(!live && !test.Init(graphics.Get(),s)){closed=true;return false;}
        if(!s.reused && !Record(*chosen,!live,s)){closed=true;return false;}
        if(!c.Current())return Fail(s,"session",E_ABORT);
        if(!Submit(*chosen,b,c,live?nullptr:&test,s)){closed=true;return false;}
        if(live){s.committed=s.approved=true;return true;}
        dc->Dispatch(c.x,c.y,c.z);s.original=true;
        {
            Scope scope(dc.Get(),isolated.Get());
            Snapshot::Capture(dc.Get(),test.actual.Get(),b);
            if(!c.Current() || !test.Compare(dc.Get(),readback.Get(),c,s)) {
                rejected[profile]=true;return true;
            }
        }
        if(!c.count && !EmptyControl(b,c,*chosen,test,s)) {
            rejected[profile]=true;return true;
        }
        if(s.Exact(c.count))s.approved=approved[profile]=true;
        else if(!c.count) {
            Fail(s,"control coverage",E_FAIL);rejected[profile]=true;
        } else {
            Fail(s,"unchanged",S_FALSE);
            if(++unchanged>=3)rejected[profile]=true;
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
bool Renderer::Run(ID3D11DeviceContext* context,const Command& c,Stats& s) noexcept {
    s=Stats{};
    if(!c.Current())return Fail(s,"offline",E_ABORT);
    Bound b;
    if(!b.Capture(context,c,s))return false;
    if(state_ && (state_->owner.Get()!=context || !state_->identity.Same(c,b))) {
        if(state_->retirement.unconfirmed || (state_->serial && state_->done->GetCompletedValue()<state_->serial))
            return Fail(s,"resources busy",DXGI_ERROR_WAS_STILL_DRAWING);
        Reset();
    }
    if(!state_) {
        state_.reset(new(std::nothrow) Impl);
        if(!state_)return Fail(s,"allocation",E_OUTOFMEMORY);
        if(!state_->Init(context,c,b,s)) {
            state_.reset(new(std::nothrow) Impl);
            if(state_) {
                state_->owner=context;state_->closed=true;state_->identity.program=c.cs;
                for(UINT i=0;i<6;++i)state_->identity.data[i]=b.data[i];
            }
            return false;
        }
    }
    return state_->Execute(b,c,s);
}
#undef CLUSTER_HR
} // namespace crew::cluster12
