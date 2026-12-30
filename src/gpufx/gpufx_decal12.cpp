// Compute the decal surface data only. DecalManager still selects the
// projection, scene depth and G-buffer views, then submits its materials.
#include "../render_transfer11.h"
#include "gpufx_decal12.h"
#include "gpufx_retire12.h"
#include <dxgi1_4.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <new>

namespace crew::decal12 {
using Microsoft::WRL::ComPtr;
bool Matches(const void* data,Program expected) noexcept {
    if(!data || !expected.size)return false;
    const auto* bytes=static_cast<const unsigned char*>(data);
    UINT hash=2166136261u;
    for(UINT i=0;i<expected.size;++i)hash=(hash^bytes[i])*16777619u;
    return hash==expected.hash;
}
bool Command::Extent(UINT& w,UINT& h) const noexcept {
    float v[2]{};std::memcpy(v,data,sizeof(v));
    for(float d:v)if(!std::isfinite(d) || d<1.f || d>16384.f || std::floor(d)!=d)return false;
    w=UINT(v[0]);h=UINT(v[1]);
    return x==(w+7)/8 && y==(h+7)/8 && z==1;
}
namespace {
constexpr UINT stripe=128;
using Texture=ComPtr<ID3D11Texture2D>;
bool Fail(Stats& s,const char* stage,HRESULT hr=E_INVALIDARG) noexcept {
    s.hr=hr;s.failure=stage;return false;
}
#define DECAL_HR(call,stage) do {const HRESULT hr_=(call);if(FAILED(hr_))return Fail(s,stage,hr_);} while(0)
UINT64 Token(ID3D11DeviceChild* r) noexcept {
    static constexpr GUID guid={0x321d00db,0x442c,0x4d97,{0xa2,0xb2,0xe3,0x89,0xb3,0x72,0x4f,0x16}};
    static std::atomic<UINT64> next{1};
    UINT64 id=0;UINT size=sizeof(id);
    if(SUCCEEDED(r->GetPrivateData(guid,&size,&id)))return size==sizeof(id)?id:0;
    id=next.fetch_add(1,std::memory_order_relaxed);
    return SUCCEEDED(r->SetPrivateData(guid,sizeof(id),&id))?id:0;
}
UINT Bytes(DXGI_FORMAT format) noexcept {return format==DXGI_FORMAT_R16G16B16A16_FLOAT?8u:4u;}
bool Colour(DXGI_FORMAT format) noexcept {
    return format==DXGI_FORMAT_R16G16B16A16_FLOAT || format==DXGI_FORMAT_R11G11B10_FLOAT ||
           format==DXGI_FORMAT_R8G8B8A8_UNORM || format==DXGI_FORMAT_R10G10B10A2_UNORM;
}
struct Key {
    std::array<UINT64,7> ids{};
    UINT activeW=0,activeH=0,version=0;
    bool operator==(const Key& b) const noexcept {
        return ids==b.ids && activeW==b.activeW && activeH==b.activeH && version==b.version;
    }
};
struct Bound {
    Key key;
    Texture source[3],target[3];
    D3D11_TEXTURE2D_DESC input[3]{};
    static bool Plain(const D3D11_TEXTURE2D_DESC& d) noexcept {
        return d.MipLevels==1 && d.ArraySize==1 && d.SampleDesc.Count==1 && !d.SampleDesc.Quality &&
               d.Usage==D3D11_USAGE_DEFAULT && !d.CPUAccessFlags && (!d.MiscFlags || d.MiscFlags==post12::kSharedFlags);
    }
    bool Capture(ID3D11DeviceContext* dc,const Command& c,Stats& s) noexcept {
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !c.shader || !c.constants ||
           !c.Extent(s.activeW,s.activeH))return Fail(s,"parameters");
        const auto& code=c.length==stock.size?stock:projected;
        if(c.length!=code.size || !Matches(c.program,code))return Fail(s,"shader version");
        key.activeW=s.activeW;key.activeH=s.activeH;key.version=c.length;
        ComPtr<ID3D11ComputeShader> cs;dc->CSGetShader(&cs,nullptr,nullptr);
        if(cs.Get()!=c.shader || !(key.ids[6]=Token(cs.Get())))return Fail(s,"shader");
        ComPtr<ID3D11Predicate> predicate;BOOL flag=FALSE;
        dc->GetPredication(&predicate,&flag);if(predicate)return Fail(s,"predicated");
        ComPtr<ID3D11DeviceContext1> c1;DECAL_HR(dc->QueryInterface(IID_PPV_ARGS(&c1)),"context1");
        ComPtr<ID3D11Buffer> cb;UINT first=0,visible=0;c1->CSGetConstantBuffers1(0,1,&cb,&first,&visible);
        if(cb.Get()!=c.constants || first || visible<constantBytes/16)return Fail(s,"b0");
        D3D11_BUFFER_DESC bd{};cb->GetDesc(&bd);
        if(bd.ByteWidth!=constantBytes || bd.Usage!=D3D11_USAGE_DEFAULT ||
           !(bd.BindFlags&D3D11_BIND_CONSTANT_BUFFER))return Fail(s,"b0 shape");
        for(UINT i=0;i<3;++i) {
            ComPtr<ID3D11ShaderResourceView> src;
            ComPtr<ID3D11UnorderedAccessView> dst;
            dc->CSGetShaderResources(i,1,&src);dc->CSGetUnorderedAccessViews(i,1,&dst);
            if(!src || !dst || src.Get()!=c.source[i] || dst.Get()!=c.target[i])return Fail(s,"bindings");
            D3D11_SHADER_RESOURCE_VIEW_DESC r{};src->GetDesc(&r);s.formats[i]=UINT(r.Format);
            D3D11_UNORDERED_ACCESS_VIEW_DESC u{};dst->GetDesc(&u);
            if(r.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || r.Texture2D.MostDetailedMip ||
               (r.Texture2D.MipLevels!=1 && r.Texture2D.MipLevels!=UINT_MAX) ||
               (i?!Colour(r.Format):r.Format!=DXGI_FORMAT_R32_FLOAT) ||
               u.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D || u.Texture2D.MipSlice ||
               u.Format!=outputs[i])return Fail(s,"views");
            ComPtr<ID3D11Resource> a,b;src->GetResource(&a);dst->GetResource(&b);
            if(!a || !b || FAILED(a.As(&source[i])) || FAILED(b.As(&target[i])))return Fail(s,"texture type");
            auto& in=input[i];source[i]->GetDesc(&in);
            D3D11_TEXTURE2D_DESC out{};target[i]->GetDesc(&out);
            if(i==0){s.w=out.Width;s.h=out.Height;}
            if(!Plain(in) || !Plain(out) || (in.Format!=r.Format && (i || in.Format!=DXGI_FORMAT_R32_TYPELESS)) ||
               in.Width<s.activeW || in.Height<s.activeH || out.Width<s.activeW || out.Height<s.activeH ||
               out.Width!=s.w || out.Height!=s.h || out.Format!=outputs[i])return Fail(s,"shape");
            if(!(key.ids[i]=Token(src.Get())) || !(key.ids[i+3]=Token(dst.Get())))return Fail(s,"identity");
        }
        for(UINT i=0;i<3;++i)for(UINT j=0;j<3;++j)
            if(source[i].Get()==target[j].Get() || (i!=j && (source[i].Get()==source[j].Get() ||
               target[i].Get()==target[j].Get())))return Fail(s,"aliased");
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

struct Bridge {
    Texture host;
    ComPtr<ID3D12Resource> gpu;
    bool Make(ID3D11Device* dev,ID3D12Device* native,UINT w,UINT h,DXGI_FORMAT format,Stats& s) noexcept {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=format;
        d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;d.MiscFlags=post12::kSharedFlags;
        DECAL_HR(dev->CreateTexture2D(&d,nullptr,&host),"bridge");
        return (post12::AttachShared(host.Get()) && post12::BorrowShared(host.Get(),native,&gpu)) ||
               Fail(s,"bridge import",E_NOINTERFACE);
    }
};
struct Proof {
    Texture rows[2][2];
    bool Init(ID3D11Device* device,Stats& s) noexcept {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=s.w;d.Height=(std::min)(s.h,stripe);d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(UINT i=0;i<2;++i) {
            d.Format=outputs[2*i];
            for(auto& row:rows[i])DECAL_HR(device->CreateTexture2D(&d,nullptr,&row),"staging");
        }
        return true;
    }
    // Validate actual host publication in bounded bands. Before the
    // stock dispatch every affected region is restored. Afterwards,
    // compare the authoritative output with the published candidate.
    bool Inspect(ID3D11DeviceContext* dc,const Bound& b,const Bridge* returned,const Command& c,
                 bool publish,Stats& s) noexcept {
        for(UINT i=0;i<3;++i) {
            auto* dst=b.target[i].Get();
            auto* bridge=returned[i].host.Get();
            const UINT bytes=Bytes(outputs[i]),pitch=bytes*s.w;
            auto& row=rows[i==2?1:0];
            for(UINT y=0;y<s.h;y+=stripe) {
                if(!c.Current())return Fail(s,"session",E_ABORT);
                const auto lines=(std::min)(stripe,s.h-y);
                const D3D11_BOX band{0,y,0,s.w,y+lines,1};
                crew::coverage::Host11(crew::coverage::HostStage::decal,dc).CopySubresourceRegion(row[0].Get(),0,0,0,0,dst,0,&band);
                if(publish) {
                    const D3D11_BOX local{0,0,0,s.w,lines,1};
                    crew::coverage::Host11(crew::coverage::HostStage::decal,dc).CopySubresourceRegion(dst,0,0,y,0,bridge,0,&band);
                    crew::coverage::Host11(crew::coverage::HostStage::decal,dc).CopySubresourceRegion(bridge,0,0,y,0,dst,0,&band);
                    crew::coverage::Host11(crew::coverage::HostStage::decal,dc).CopySubresourceRegion(dst,0,0,y,0,row[0].Get(),0,&local);
                }
                crew::coverage::Host11(crew::coverage::HostStage::decal,dc).CopySubresourceRegion(row[1].Get(),0,0,0,0,bridge,0,&band);
                D3D11_MAPPED_SUBRESOURCE a{},v{};
                DECAL_HR(dc->Map(row[0].Get(),0,D3D11_MAP_READ,0,&a),"proof map");
                const auto hr=dc->Map(row[1].Get(),0,D3D11_MAP_READ,0,&v);
                if(FAILED(hr)){dc->Unmap(row[0].Get(),0);return Fail(s,"proof comparison",hr);}
                for(UINT j=0;j<lines;++j) {
                    const auto* from=static_cast<const BYTE*>(a.pData)+j*a.RowPitch;
                    const auto* to=static_cast<const BYTE*>(v.pData)+j*v.RowPitch;
                    if(!publish)s.compared+=pitch;
                    if(!std::memcmp(from,to,pitch))continue;
                    for(UINT x=0;x<pitch;++x)if(from[x]!=to[x]) {
                        if(publish){++s.changed[i];continue;}
                        if(!s.Differences()) {
                            const UINT channel=i==2?4:2;
                            s.plane=i;s.firstX=x/bytes;s.firstY=y+j;s.lane=(x%bytes)/channel;
                            std::memcpy(&s.reference,from+x-x%channel,channel);
                            std::memcpy(&s.candidate,to+x-x%channel,channel);
                        }
                        ++s.different[i];
                    }
                }
                for(auto& t:row)dc->Unmap(t.Get(),0);
            }
        }
        return !s.Differences() || Fail(s,"different",E_FAIL);
    }
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 complete=0;
};
}
struct Renderer::Impl {
    retire12::ReturnFence retirement;
    Key key;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12DescriptorHeap> views;
    ComPtr<ID3D12Resource> work[3],constants;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    Bridge src[3],returned[3];
    static constexpr UINT stride=D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT,count=4;
    Slot slots[count];
    UINT64 bytes=0,serial=0;
    unsigned char* upload=nullptr;
    UINT direct=0,trials=0;
    bool approved=false,closed=false,partial=false;
    ~Impl() noexcept {
        if(serial && done->GetCompletedValue()<serial && SUCCEEDED(graphics->GetDeviceRemovedReason()) &&
           SUCCEEDED(device->GetDeviceRemovedReason())) {
            crew::coverage::Host11(crew::coverage::HostStage::decal,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
        }
        if(upload)constants->Unmap(0,nullptr);
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        DECAL_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        DECAL_HR(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Allocate(const Bound& b,Stats& s) noexcept {
        bytes=UINT64(s.w)*s.h*40;
        partial=s.w!=s.activeW || s.h!=s.activeH;
        for(UINT i=0;i<3;++i) {
            const auto& d=b.input[i];
            // Never transfer ownership of a live depth-stencil surface.
            // Read a complete single-sample R32 copy on the D3D11 side.
            if(i && post12::BorrowShared(b.source[i].Get(),device.Get(),&src[i].gpu)) {
                const auto g=src[i].gpu->GetDesc();
                if(g.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || g.Format!=d.Format ||
                   g.Width!=d.Width || g.Height!=d.Height || g.MipLevels!=1 || g.SampleDesc.Count!=1 ||
                   g.DepthOrArraySize!=1 || (g.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
                   !(g.Flags&D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS))return Fail(s,"shared view");
                for(UINT j=1;j<i;++j)if(src[i].gpu.Get()==src[j].gpu.Get())return Fail(s,"shared alias");
                direct|=1u<<i;
            } else bytes+=UINT64(d.Width)*d.Height*Bytes(DXGI_FORMAT(s.formats[i]));
        }
        s.resident=bytes;s.direct=direct;
        const UINT64 staging=UINT64(s.w)*(std::min)(stripe,s.h)*24;
        MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
        if(!GlobalMemoryStatusEx(&mem) || mem.ullAvailPageFile<bytes+staging+(128ull<<20))
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        DXGI_ADAPTER_DESC1 info{};
        DECAL_HR(adapter->GetDesc1(&info),"adapter info");
        if(!(info.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)) {
            DXGI_QUERY_VIDEO_MEMORY_INFO local{};
            DECAL_HR(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&local),"budget");
            if(local.CurrentUsage>=local.Budget || local.Budget-local.CurrentUsage<bytes+(32ull<<20))
                return Fail(s,"local reserve",E_OUTOFMEMORY);
        }
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=6;
        hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        DECAL_HR(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)),"views");
        auto start=views->GetCPUDescriptorHandleForHeapStart();
        const UINT step=device->GetDescriptorHandleIncrementSize(hd.Type);
        for(UINT i=0;i<3;++i) {
            const auto& d=b.input[i];
            if(!src[i].gpu && !src[i].Make(graphics.Get(),device.Get(),d.Width,d.Height,DXGI_FORMAT(s.formats[i]),s))
                return false;
            device->CreateShaderResourceView(src[i].gpu.Get(),nullptr,start);start.ptr+=step;
        }
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
        for(UINT i=0;i<3;++i) {
            if(!returned[i].Make(graphics.Get(),device.Get(),s.w,s.h,outputs[i],s))return false;
            D3D12_RESOURCE_DESC d{};
            d.Width=s.w;d.Height=s.h;d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Format=outputs[i];
            d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            DECAL_HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,
                    nullptr,IID_PPV_ARGS(&work[i])),"private output");
            device->CreateUnorderedAccessView(work[i].Get(),nullptr,nullptr,start);start.ptr+=step;
        }
        return true;
    }
    bool Init(ID3D11DeviceContext* context,const Bound& b,const Command& c,Stats& s) noexcept {
        owner=context;key=b.key;
        const HMODULE runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> parent;
        DECAL_HR(base.As(&graphics),"device5");
        DECAL_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        DECAL_HR(base.As(&dxgi),"DXGI");
        DECAL_HR(dxgi->GetAdapter(&parent),"adapter");
        DECAL_HR(parent.As(&adapter),"adapter3");
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        DECAL_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"isolated state");
        DECAL_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,3,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,3,0,0,3}};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[0].Descriptor={0,0};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[1].DescriptorTable={2,ranges};
        D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=2;root.pParameters=params;
        ComPtr<ID3DBlob> blob;
        DECAL_HR(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"serialize");
        DECAL_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                 IID_PPV_ARGS(&signature)),"signature");
        D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
        ps.pRootSignature=signature.Get();ps.CS={c.program,c.length};
        DECAL_HR(device->CreateComputePipelineState(&ps,IID_PPV_ARGS(&pipeline)),"PSO");
        if(!Allocate(b,s))return false;
        D3D12_RESOURCE_DESC d{};
        d.Width=count*stride;d.Height=d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_UPLOAD;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        DECAL_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_GENERIC_READ,
               nullptr,IID_PPV_ARGS(&constants)),"upload");
        void* address=nullptr;D3D12_RANGE empty{};
        DECAL_HR(constants->Map(0,&empty,&address),"map");
        upload=static_cast<unsigned char*>(address);
        return true;
    }
    bool Record(UINT i,const Command& c,Stats& s) noexcept {
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        auto& p=slots[i];
        DECAL_HR(device->CreateCommandAllocator(type,IID_PPV_ARGS(&p.allocator)),"allocator");
        DECAL_HR(device->CreateCommandList(0,type,p.allocator.Get(),pipeline.Get(),IID_PPV_ARGS(&p.list)),"commands");
        auto* list=p.list.Get();
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,from=D3D12_RESOURCE_STATE_COPY_SOURCE,
                       to=D3D12_RESOURCE_STATE_COPY_DEST,read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                       write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        auto move=[&](ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b){
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,b};
            list->ResourceBarrier(1,&barrier);
        };
        for(UINT j=0;j<3;++j) {
            move(src[j].gpu.Get(),common,read);
            if(partial) {
                move(returned[j].gpu.Get(),common,from);move(work[j].Get(),common,to);
                list->CopyResource(work[j].Get(),returned[j].gpu.Get());
            }
            move(work[j].Get(),partial?to:common,write);
        }
        list->SetComputeRootSignature(signature.Get());
        list->SetDescriptorHeaps(1,views.GetAddressOf());
        list->SetComputeRootConstantBufferView(0,constants->GetGPUVirtualAddress()+stride*i);
        list->SetComputeRootDescriptorTable(1,views->GetGPUDescriptorHandleForHeapStart());
        list->Dispatch(c.x,c.y,c.z);
        for(UINT j=0;j<3;++j) {
            move(src[j].gpu.Get(),read,common);move(work[j].Get(),write,from);
            move(returned[j].gpu.Get(),partial?from:common,to);
            list->CopyResource(returned[j].gpu.Get(),work[j].Get());
            move(work[j].Get(),from,common);move(returned[j].gpu.Get(),to,common);
        }
        DECAL_HR(list->Close(),"close");
        return true;
    }
    bool Submit(UINT index,const Command& c,const Bound& b,Proof* proof,Stats& s) noexcept {
        retirement.touched=true;
        Scope restore(dc.Get(),isolated.Get());
        auto& p=slots[index];std::memcpy(upload+stride*index,c.data,constantBytes);
        for(UINT i=0;i<3;++i) {
            if(!(direct&(1u<<i))){crew::coverage::Host11(crew::coverage::HostStage::decal,dc).CopyResource(src[i].host.Get(),b.source[i].Get());++s.copies11;}
            if(partial){crew::coverage::Host11(crew::coverage::HostStage::decal,dc).CopyResource(returned[i].host.Get(),b.target[i].Get());++s.copies11;}
        }
        const auto next=serial+1;
        DECAL_HR(crew::coverage::Host11(crew::coverage::HostStage::decal,dc).Signal(ready11.Get(),next),"producer signal");crew::coverage::Host11(crew::coverage::HostStage::decal,dc).Flush();
        DECAL_HR(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* list=p.list.Get();queue->ExecuteCommandLists(1,&list);retirement.unconfirmed=true;s.executed=true;
        s.copies12=partial?6:3;
        const auto signal=queue->Signal(done.Get(),next);
        if(FAILED(signal)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),next+1))) {
                ready->SetEventOnCompletion(next+1,nullptr);
                retirement.unconfirmed=ready->GetCompletedValue()<next+1;
            }
            return Fail(s,"consumer signal",signal);
        }
        p.complete=serial=next;
        retirement.unconfirmed=false;
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::decal,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        if(!c.Current())return Fail(s,"session",E_ABORT);
        if(proof)return proof->Inspect(dc.Get(),b,returned,c,true,s);
        for(UINT i=0;i<3;++i)crew::coverage::Host11(crew::coverage::HostStage::decal,dc).CopyResource(b.target[i].Get(),returned[i].host.Get());
        s.copies11+=3;return true;
    }
    bool Execute(const Command& c,const Bound& b,Stats& s,UINT& attempts) noexcept {
        if(closed || (!approved && attempts>=12))return Fail(s,"unapproved",E_FAIL);
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || FAILED(device->GetDeviceRemovedReason()) || FAILED(graphics->GetDeviceRemovedReason())) {
            closed=true;return Fail(s,"device lost",DXGI_ERROR_DEVICE_REMOVED);
        }
        UINT i=0;
        while(i<count && slots[i].complete>completed)++i;
        if(i==count)return Fail(s,"busy",DXGI_ERROR_WAS_STILL_DRAWING);
        s.direct=direct;s.resident=bytes;s.reused=slots[i].list!=nullptr;
        if(!s.reused && !Record(i,c,s)){closed=true;return false;}
        Proof proof;
        if(!approved && !proof.Init(graphics.Get(),s)){closed=true;return false;}
        if(!c.Current())return Fail(s,"session",E_ABORT);
        if(!Submit(i,c,b,approved?nullptr:&proof,s)){closed=true;return false;}
        if(approved){s.approved=s.committed=true;return true;}
        dc->Dispatch(c.x,c.y,c.z);
        s.original=true;++trials;++attempts;
        Scope restore(dc.Get(),isolated.Get());
        if(!proof.Inspect(dc.Get(),b,returned,c,false,s))closed=true;
        else if(s.Exact())approved=s.approved=true;
        else {
            Fail(s,"no coverage",S_FALSE);
            if(trials>=3)closed=true;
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
    Reset();
    return true;
}
void Renderer::Reset() noexcept {Revoke();state_.reset();attempts_=0;}
bool Renderer::Run(ID3D11DeviceContext* context,const Command& c,Stats& s,bool publish) noexcept {
    Revoke();
    s=Stats{};
    if(!c.Current())return Fail(s,"session",E_ABORT);
    Bound b;
    if(!b.Capture(context,c,s))return false;
    if(state_ && (state_->owner.Get()!=context || !(state_->key==b.key))) {
        if(state_->retirement.unconfirmed || (state_->serial && state_->done->GetCompletedValue()<state_->serial))
            return Fail(s,"view pending",DXGI_ERROR_WAS_STILL_DRAWING);
        if(state_->owner.Get()!=context)attempts_=0;
        state_.reset();
    }
    if(!state_) {
        if(attempts_>=12)return Fail(s,"view limit",E_FAIL);
        state_.reset(new(std::nothrow) Impl);
        if(!state_)return Fail(s,"renderer",E_OUTOFMEMORY);
        if(!state_->Init(context,b,c,s)) {
            state_.reset(new(std::nothrow) Impl);
            if(state_){state_->owner=context;state_->key=b.key;state_->closed=true;}
            return false;
        }
    }
    const bool taken=state_->Execute(c,b,s,attempts_);
    if(publish && taken && s.committed && s.approved && !s.failure && c.Current()) {
        // Submit succeeded, the producer's D3D11 wait and every original
        // output copy are already on the immediate-context timeline.
        for(UINT i=0;i<3;++i) {
            surfaces_.original_[i]=b.target[i];
            surfaces_.transfer_[i]=state_->returned[i].host;
        }
        surfaces_.session_=c.session;surfaces_.active_=c.allowed;
        surfaces_.device_=state_->device;surfaces_.context_=context;
    }
    return taken;
}
#undef DECAL_HR
} // namespace crew::decal12
