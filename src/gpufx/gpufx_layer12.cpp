#include "../render_transfer11.h"
#include "gpufx_layer12.h"
#include "gpufx_retire12.h"
#include <dxgi1_4.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <new>

namespace crew::layer12 {
bool Matches(const void* data,const Location& expected) noexcept {
    if(!data || !expected.size)return false;
    const auto* bytes=static_cast<const unsigned char*>(data);
    UINT h=2166136261u;
    for(unsigned i=0;i<expected.size;++i)h=(h^bytes[i])*16777619u;
    return h==expected.hash;
}

namespace {
using Microsoft::WRL::ComPtr;
constexpr DXGI_FORMAT format=DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr unsigned stripe=64;
bool Fail(Stats& s,const char* stage,HRESULT hr=E_INVALIDARG) noexcept {
    s.hr=hr;s.failure=stage;return false;
}
#define LAYER_HR(call,stage) do {const auto hr_=(call);if(FAILED(hr_))return Fail(s,stage,hr_);} while(0)

// A generation token lives on the resource, so recycling a COM pointer
// never reuses an approval or requires keeping obsolete cameras alive.
UINT64 Token(ID3D11DeviceChild* object) noexcept {
    static constexpr GUID tag={0x78d323b1,0xb80c,0x468f,{0xa8,0x64,0x50,0xdc,0x83,0x33,0x10,0x6c}};
    static std::atomic<UINT64> next{1};
    UINT64 id=0;UINT length=sizeof(id);
    if(SUCCEEDED(object->GetPrivateData(tag,&length,&id)))return length==sizeof(id)?id:0;
    id=next.fetch_add(1,std::memory_order_relaxed);
    return SUCCEEDED(object->SetPrivateData(tag,sizeof(id),&id))?id:0;
}
struct Key {
    UINT64 source=0,target=0,shader=0;
    Role role=Role::alpha;
    bool direct=false,prior=false;
    bool operator==(const Key& b)const noexcept {
        return source==b.source && target==b.target && shader==b.shader && role==b.role &&
               direct==b.direct && prior==b.prior;
    }
};
struct Approval {
    Key key;
    unsigned trials=0;
    bool passed=false,closed=false;
};

struct Bound {
    ComPtr<ID3D11Texture2D> source,target;
    Key key;
    bool Capture(ID3D11DeviceContext* dc,const Command& c,Stats& s) noexcept {
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !c.source || !c.target ||
           !c.shader || unsigned(c.role)>=2 || !Matches(c.program,programs[unsigned(c.role)]))
            return Fail(s,"program");
        ComPtr<ID3D11Predicate> predicate;
        BOOL value=FALSE;dc->GetPredication(&predicate,&value);
        if(predicate)return Fail(s,"predicated");
        ComPtr<ID3D11ComputeShader> shader;
        ComPtr<ID3D11ShaderResourceView> input;
        ComPtr<ID3D11UnorderedAccessView> output;
        dc->CSGetShader(&shader,nullptr,nullptr);
        dc->CSGetShaderResources(0,1,&input);
        dc->CSGetUnorderedAccessViews(0,1,&output);
        if(shader.Get()!=c.shader || input.Get()!=c.source || output.Get()!=c.target)return Fail(s,"bindings");
        D3D11_SHADER_RESOURCE_VIEW_DESC a{};input->GetDesc(&a);
        D3D11_UNORDERED_ACCESS_VIEW_DESC b{};output->GetDesc(&b);
        if(a.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || a.Format!=format ||
           a.Texture2D.MostDetailedMip || a.Texture2D.MipLevels!=1 ||
           b.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D || b.Format!=format || b.Texture2D.MipSlice)
            return Fail(s,"views");
        ComPtr<ID3D11Resource> i,o;input->GetResource(&i);output->GetResource(&o);
        if(!i || !o || i.Get()==o.Get() || FAILED(i.As(&source)) || FAILED(o.As(&target)))return Fail(s,"textures");
        D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);
        s.w=d.Width;s.h=d.Height;
        if(!c.Covers(s.w,s.h))return Fail(s,"groups");
        for(auto* t:{source.Get(),target.Get()}) {
            t->GetDesc(&d);
            if(d.Width!=s.w || d.Height!=s.h || d.Format!=format || d.MipLevels!=1 ||
               d.ArraySize!=1 || d.SampleDesc.Count!=1 || d.SampleDesc.Quality || d.CPUAccessFlags ||
               d.Usage!=D3D11_USAGE_DEFAULT || (d.MiscFlags && d.MiscFlags!=post12::kSharedFlags))
                return Fail(s,"shape");
        }
        key={Token(source.Get()),Token(target.Get()),Token(shader.Get()),c.role};
        return (key.source && key.target && key.shader) || Fail(s,"identity");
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
    ComPtr<ID3D11Texture2D> before,published,rows[3];
    bool Init(ID3D11Device* device,Stats& s) noexcept {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=s.w;d.Height=s.h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=format;
        LAYER_HR(device->CreateTexture2D(&d,nullptr,&before),"prior copy");
        LAYER_HR(device->CreateTexture2D(&d,nullptr,&published),"published copy");
        d.Height=(std::min)(s.h,stripe);d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(auto& row:rows)LAYER_HR(device->CreateTexture2D(&d,nullptr,&row),"proof staging");
        return true;
    }
    bool Compare(ID3D11DeviceContext* dc,ID3D11Texture2D* actual,const Command& c,Stats& s) noexcept {
        ID3D11Texture2D* images[]={before.Get(),actual,published.Get()};
        for(UINT y=0;y<s.h;y+=stripe) {
            if(!c.Current())return Fail(s,"session changed",E_ABORT);
            D3D11_BOX band{0,y,0,s.w,(std::min)(s.h,y+stripe),1};
            for(UINT i=0;i<3;++i)crew::coverage::Host11(crew::coverage::HostStage::layer,dc).CopySubresourceRegion(rows[i].Get(),0,0,0,0,images[i],0,&band);
            D3D11_MAPPED_SUBRESOURCE data[3]{};
            for(UINT i=0;i<3;++i) {
                const auto hr=dc->Map(rows[i].Get(),0,D3D11_MAP_READ,0,&data[i]);
                if(FAILED(hr)) {
                    while(i)dc->Unmap(rows[--i].Get(),0);
                    return Fail(s,"readback",hr);
                }
            }
            for(UINT j=0;j<band.bottom-y;++j) {
                const auto row=[&](unsigned i){return static_cast<const unsigned char*>(data[i].pData)+j*data[i].RowPitch;};
                const auto *old=row(0),*stock=row(1),*candidate=row(2);
                for(UINT x=0;x<s.w*8;x+=8)s.changed+=std::memcmp(old+x,stock+x,8)!=0;
                if(std::memcmp(stock,candidate,s.w*8))
                    for(UINT x=0;x<s.w*8;++x)s.different+=stock[x]!=candidate[x];
                s.compared+=s.w*8;
            }
            for(auto& row:rows)dc->Unmap(row.Get(),0);
        }
        return !s.different || Fail(s,"colour mismatch",E_FAIL);
    }
};
struct Pair {
    ComPtr<ID3D12Resource> gpu;
    ComPtr<ID3D11Texture2D> host;
};
struct Packet {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> views;
    ComPtr<ID3D12Resource> input,prior;
    Role role=Role::alpha;
    UINT64 complete=0;
};
}

struct Renderer::Impl {
    retire12::ReturnFence retirement;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> pipeline[2];
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12Resource> work;
    Pair fallback,returned;
    std::array<Approval,16> approvals{};
    Packet packets[6];
    UINT w=0,h=0;
    UINT64 serial=0;
    bool software=false,stopped=false;
    ~Impl() noexcept {
        if(serial && done->GetCompletedValue()<serial && SUCCEEDED(graphics->GetDeviceRemovedReason()) &&
           SUCCEEDED(device->GetDeviceRemovedReason())) {
            crew::coverage::Host11(crew::coverage::HostStage::layer,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
        }
    }
    bool Budget(UINT localImages,bool proof,Stats& s) const noexcept {
        const UINT64 bytes=UINT64(w)*h*8*(localImages+(proof?2u:0u));
        const UINT64 staging=proof?UINT64(w)*(std::min)(stripe,h)*8*3:0;
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        if(!GlobalMemoryStatusEx(&memory) || memory.ullAvailPageFile<bytes+staging+(128ull<<20))
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        if(!software) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            LAYER_HR(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info),"memory query");
            if(info.Budget<info.CurrentUsage || info.Budget-info.CurrentUsage<bytes+(32ull<<20))
                return Fail(s,"local reserve",E_OUTOFMEMORY);
        }
        return true;
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        LAYER_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        LAYER_HR(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Image(ComPtr<ID3D12Resource>& gpu,ComPtr<ID3D11Texture2D>* alias,Stats& s) noexcept {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Width=w;d.Height=h;d.Format=format;d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        d.Flags=alias ? D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET :
                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        LAYER_HR(device->CreateCommittedResource(&heap,alias ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE,&d,
                  D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&gpu)),"image");
        if(!alias)return true;
        HANDLE handle=nullptr;
        LAYER_HR(device->CreateSharedHandle(gpu.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"image handle");
        const auto hr=graphics->OpenSharedResource1(handle,IID_PPV_ARGS(alias->ReleaseAndGetAddressOf()));CloseHandle(handle);
        if(FAILED(hr))return Fail(s,"image import",hr);
        D3D11_TEXTURE2D_DESC got{};(*alias)->GetDesc(&got);
        return (got.Width==w && got.Height==h && got.Format==format && got.ArraySize==1 &&
                got.MipLevels==1 && got.SampleDesc.Count==1) || Fail(s,"image import shape");
    }
    bool Init(ID3D11DeviceContext* context,Stats& s) noexcept {
        owner=context;w=s.w;h=s.h;
        const HMODULE runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> parent;
        LAYER_HR(base.As(&graphics),"device5");
        LAYER_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        LAYER_HR(base.As(&dxgi),"DXGI");
        LAYER_HR(dxgi->GetAdapter(&parent),"adapter");
        LAYER_HR(parent.As(&adapter),"adapter3");
        DXGI_ADAPTER_DESC1 desc{};
        LAYER_HR(adapter->GetDesc1(&desc),"adapter shape");
        software=(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
        if(!Budget(2,true,s))return false;
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        LAYER_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"isolated state");
        LAYER_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format,D3D12_FORMAT_SUPPORT1_NONE,D3D12_FORMAT_SUPPORT2_NONE};
        LAYER_HR(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support)),"support");
        if(!(support.Support2&D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) ||
           !(support.Support2&D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE))return Fail(s,"typed UAV",DXGI_ERROR_UNSUPPORTED);
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,1}};
        D3D12_ROOT_PARAMETER params{};
        params.ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params.DescriptorTable={2,ranges};
        D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=1;root.pParameters=&params;
        ComPtr<ID3DBlob> blob;
        LAYER_HR(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"root serialize");
        LAYER_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                  IID_PPV_ARGS(&signature)),"signature");
        return Fence(ready,ready11,s) && Fence(done,done11,s) &&
               Image(work,nullptr,s) && Image(returned.gpu,std::addressof(returned.host),s);
    }
    bool Record(Packet& p,const Command& c,ID3D12Resource* source,ID3D12Resource* prior,Stats& s) noexcept {
        p=Packet{};p.role=c.role;p.input=source;p.prior=prior;
        auto& shader=pipeline[unsigned(c.role)];
        if(!shader) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
            ps.pRootSignature=signature.Get();ps.CS={c.program,programs[unsigned(c.role)].size};
            LAYER_HR(device->CreateComputePipelineState(&ps,IID_PPV_ARGS(&shader)),"pipeline");
        }
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;d.NumDescriptors=2;d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        LAYER_HR(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&p.views)),"descriptors");
        auto handle=p.views->GetCPUDescriptorHandleForHeapStart();
        device->CreateShaderResourceView(source,nullptr,handle);
        handle.ptr+=device->GetDescriptorHandleIncrementSize(d.Type);
        device->CreateUnorderedAccessView(work.Get(),nullptr,nullptr,handle);
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        LAYER_HR(device->CreateCommandAllocator(type,IID_PPV_ARGS(&p.allocator)),"allocator");
        LAYER_HR(device->CreateCommandList(0,type,p.allocator.Get(),shader.Get(),IID_PPV_ARGS(&p.list)),"list");
        auto* list=p.list.Get();
        const auto transition=[&](ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b) {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,b};
            list->ResourceBarrier(1,&barrier);
        };
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,src=D3D12_RESOURCE_STATE_COPY_SOURCE,
                       dst=D3D12_RESOURCE_STATE_COPY_DEST,uav=D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                       read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        // The alpha kernel reads the previous RGBA at u0, the history
        // kernel overwrites every pixel. Shared resources are never UAVs.
        if(prior) {
            transition(prior,common,src);transition(work.Get(),common,dst);
            list->CopyResource(work.Get(),prior);
            transition(prior,src,common);
        }
        transition(work.Get(),prior?dst:common,uav);
        transition(source,common,read);
        list->SetComputeRootSignature(signature.Get());
        list->SetDescriptorHeaps(1,p.views.GetAddressOf());
        list->SetComputeRootDescriptorTable(0,p.views->GetGPUDescriptorHandleForHeapStart());
        list->Dispatch(c.x,c.y,c.z);
        transition(source,read,common);transition(work.Get(),uav,src);
        transition(returned.gpu.Get(),common,dst);
        list->CopyResource(returned.gpu.Get(),work.Get());
        transition(work.Get(),src,common);transition(returned.gpu.Get(),dst,common);
        LAYER_HR(list->Close(),"close");
        return true;
    }
    bool Submit(Packet& p,const Bound& b,Proof* proof,Stats& s) noexcept {
        retirement.touched=true;
        Scope scope(dc.Get(),isolated.Get());
        if(proof)crew::coverage::Host11(crew::coverage::HostStage::layer,dc).CopyResource(proof->before.Get(),b.target.Get());
        if(!s.sourceDirect){crew::coverage::Host11(crew::coverage::HostStage::layer,dc).CopyResource(fallback.host.Get(),b.source.Get());++s.copies11;}
        if(p.prior && !s.priorDirect){crew::coverage::Host11(crew::coverage::HostStage::layer,dc).CopyResource(returned.host.Get(),b.target.Get());++s.copies11;}
        const auto next=serial+1;
        LAYER_HR(crew::coverage::Host11(crew::coverage::HostStage::layer,dc).Signal(ready11.Get(),next),"producer signal");
        crew::coverage::Host11(crew::coverage::HostStage::layer,dc).Flush();
        LAYER_HR(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* list=p.list.Get();
        queue->ExecuteCommandLists(1,&list);retirement.unconfirmed=true;s.issued=true;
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
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::layer,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        // This is the first and only normal write to the host target.
        // Replaying the alpha shader after a direct store would mix twice.
        crew::coverage::Host11(crew::coverage::HostStage::layer,dc).CopyResource(b.target.Get(),returned.host.Get());
        ++s.copies11;s.copies12=p.prior?2u:1u;
        if(proof) {
            // Examine the actual published resource, not just our private
            // result. Restore the incoming alpha before the stock dispatch.
            crew::coverage::Host11(crew::coverage::HostStage::layer,dc).CopyResource(proof->published.Get(),b.target.Get());
            crew::coverage::Host11(crew::coverage::HostStage::layer,dc).CopyResource(b.target.Get(),proof->before.Get());
        }
        return true;
    }
    bool Execute(Bound& b,const Command& c,Stats& s) noexcept {
        if(stopped)return Fail(s,"closed",E_FAIL);
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || FAILED(graphics->GetDeviceRemovedReason()) || FAILED(device->GetDeviceRemovedReason())) {
            stopped=true;return Fail(s,"removed",DXGI_ERROR_DEVICE_REMOVED);
        }
        ComPtr<ID3D12Resource> source,prior;
        s.sourceDirect=b.key.direct=post12::BorrowShared(b.source.Get(),device.Get(),&source);
        if(c.role==Role::alpha)s.priorDirect=b.key.prior=post12::BorrowShared(b.target.Get(),device.Get(),&prior);
        for(auto* r:{source.Get(),prior.Get()})if(r) {
            const auto d=r->GetDesc();
            if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.Width!=w || d.Height!=h ||
               d.MipLevels!=1 || d.DepthOrArraySize!=1 || d.SampleDesc.Count!=1 || d.Format!=format ||
               !(d.Flags&D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS))return Fail(s,"import shape");
        }
        Approval* entry=nullptr;
        for(auto& a:approvals) {
            if(a.key==b.key){entry=&a;break;}
            if(!entry && !a.key.source)entry=&a;
        }
        if(!entry || entry->closed)return Fail(s,entry?"unverified":"identity limit",E_FAIL);
        entry->key=b.key;
        Proof proof;
        if(!entry->passed) {
            if(!Budget(!source && !fallback.gpu?1u:0u,true,s) || !proof.Init(graphics.Get(),s)) {
                entry->closed=true;return false;
            }
        }
        if(!source) {
            if(!fallback.gpu && !Image(fallback.gpu,std::addressof(fallback.host),s)) {
                stopped=true;return false;
            }
            source=fallback.gpu;
        }
        if(c.role==Role::alpha && !prior)prior=returned.gpu;
        if(source.Get()==prior.Get() || source.Get()==returned.gpu.Get() ||
           (source->GetDesc().Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))return Fail(s,"source alias");
        Packet* packet=nullptr;
        for(auto& p:packets)if(p.complete<=completed) {
            if(p.list && p.role==c.role && p.input.Get()==source.Get() && p.prior.Get()==prior.Get()) {
                packet=&p;s.reused=true;break;
            }
            if(!packet || p.complete<packet->complete)packet=&p;
        }
        if(!packet)return Fail(s,"busy",DXGI_ERROR_WAS_STILL_DRAWING);
        if(!s.reused && !Record(*packet,c,source.Get(),prior.Get(),s)) {
            *packet=Packet{};entry->closed=true;return false;
        }
        if(!c.Current())return Fail(s,"session changed",E_ABORT);
        if(!Submit(*packet,b,entry->passed?nullptr:&proof,s)) {
            stopped=true;return false;
        }
        if(entry->passed){s.committed=s.approved=true;return true;}
        // This original invocation is the only one the next pass sees.
        dc->Dispatch(c.x,c.y,c.z);
        s.original=true;++entry->trials;
        Scope scope(dc.Get(),isolated.Get());
        if(!proof.Compare(dc.Get(),b.target.Get(),c,s))entry->closed=true;
        else if(s.Exact())entry->passed=s.approved=true;
        else {
            Fail(s,"no changed pixels",S_FALSE);
            if(entry->trials>=3)entry->closed=true;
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
void Renderer::Reset() noexcept {state_.reset();}
bool Renderer::Run(ID3D11DeviceContext* dc,const Command& c,Stats& s) noexcept {
    s=Stats{};
    if(!c.Current())return Fail(s,"inactive session",E_ABORT);
    Bound b;
    if(!b.Capture(dc,c,s))return false;
    const bool resize=state_ && (state_->owner.Get()!=dc || state_->w!=s.w || state_->h!=s.h);
    if(resize) {
        if(state_->retirement.unconfirmed || (state_->serial && state_->done->GetCompletedValue()<state_->serial))
            return Fail(s,"resize pending",DXGI_ERROR_WAS_STILL_DRAWING);
    }
    if(!state_ || resize) {
        std::unique_ptr<Impl> next(new(std::nothrow) Impl);
        if(!next)return Fail(s,"allocation",E_OUTOFMEMORY);
        // Keep the bounded decisions across split views on this device.
        // Each new texture gets a distinct token even at the same size.
        if(state_ && state_->owner.Get()==dc)next->approvals=state_->approvals;
        state_=std::move(next);
        if(!state_->Init(dc,s)) {
            // The unsupported shape stays closed without pinning a
            // partially allocated pair of full-resolution images.
            state_.reset(new(std::nothrow) Impl);
            if(state_) {state_->owner=dc;state_->w=s.w;state_->h=s.h;state_->stopped=true;}
            return false;
        }
    }
    return state_->Execute(b,c,s);
}
#undef LAYER_HR
} // namespace crew::layer12
