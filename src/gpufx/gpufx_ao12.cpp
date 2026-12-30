#include "../render_transfer11.h"
#include "gpufx_ao12.h"
#include "gpufx_retire12.h"
#include "gpufx_ao12_axis.h"
#include "../render_coverage.h"
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <new>

namespace crew::ao12 {
using Microsoft::WRL::ComPtr;
UINT Stamp(const void* data,UINT length) noexcept {
    if(!data)return 0;
    UINT h=2166136261u;
    const auto* p=static_cast<const unsigned char*>(data);
    for(UINT i=0;i<length;++i)h=(h^p[i])*16777619u;
    return h;
}
bool Plan::Append(Kernel k,UINT x,UINT y,UINT z) noexcept {
    if(unsigned(k)>=kCount || !x || !y || x>65535 || y>65535 || z!=1 || Clear() ||
       (k==Kernel::clear ? count!=0 : k!=At(count)) || count==UINT_MAX)return false;
    auto& g=groups[unsigned(k)];
    if(g.x && (g.x!=x || g.y!=y))return false;
    g={x,y};++count;
    return true;
}
bool Plan::Valid(UINT w,UINT h,UINT sw,UINT sh) const noexcept {
    if(w<2 || h<2 || w>16384 || h>16384 || !sw || !sh || sw>8192 || sh>8192)return false;
    const UINT x=w/2,y=h/2;
    const auto& g=groups[unsigned(At(0))];
    if(g.x!=(x+7)/8 || g.y!=(y+7)/8)return false;
    if(Clear())return count==1;
    if(x>sw || y>sh || count<3 || !(count&1) || groups[1].y!=y || groups[2].x!=x ||
       !groups[1].x || groups[1].x>x || !groups[2].y || groups[2].y>y)return false;
    return count==3 || (groups[3].x==(x+119)/120 && groups[3].y==y &&
                        groups[4].x==x && groups[4].y==(y+119)/120);
}
bool Frame::Update(Constants cb,const void* input,UINT size) noexcept {
    const auto id=unsigned(cb);
    if(id>=4 || !input || size!=sizes[id] || (updated&(1u<<id)))return false;
    std::memcpy(data[id],input,size);updated|=1u<<id;return true;
}
void Difference::Inspect(UINT plane,UINT row,UINT width,const unsigned char* ref,
                         const unsigned char* other) noexcept {
    if(!std::memcmp(ref,other,width*4))return;
    const bool half=plane!=unsigned(Texture::z);
    const UINT size=half?2u:4u,sign=half?0x8000u:0x80000000u;
    const auto order=[sign](UINT word) {return (word&sign)?sign-(word&(sign-1)):sign+word;};
    const auto decode=[half](UINT bits)->double {
        if(!half) {float f;std::memcpy(&f,&bits,4);return double(f);}
        const int exponent=(bits>>10)&31;
        if(exponent==31)return INFINITY;
        const double fraction=double(bits&1023)+(exponent?1024.:0.);
        return std::ldexp(bits&0x8000?-fraction:fraction,exponent?exponent-25:-24);
    };
    for(UINT x=0;x<width;++x) {
        if(!std::memcmp(ref+4*x,other+4*x,4))continue;
        ++pixels;
        for(UINT j=0;j<4;++j)bytes+=ref[4*x+j]!=other[4*x+j];
        for(UINT j=0;j<4;j+=size) {
            Point p{x,row,j/size};
            std::memcpy(&p.reference,ref+4*x+j,size);std::memcpy(&p.candidate,other+4*x+j,size);
            if(p.reference==p.candidate)continue;
            if(!channels)first=peak=p;
            ++channels;
            const auto a=order(p.reference),b=order(p.candidate);
            maxSteps=(std::max)(maxSteps,a>b?a-b:b-a);
            const double actual=decode(p.candidate),expected=decode(p.reference);
            if(!std::isfinite(actual) || !std::isfinite(expected)){++special;continue;}
            const double delta=std::abs(actual-expected);
            if(delta>maxAbsolute){maxAbsolute=delta;peak=p;}
        }
    }
}

namespace {
constexpr UINT stride=D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
constexpr UINT stripe=64;
constexpr UINT result=unsigned(Texture::b);
bool Fail(Stats& s,const char* stage,HRESULT hr=E_INVALIDARG) noexcept {
    s.failure=stage;s.hr=hr;return false;
}
#define AO_HR(call,stage) do {const auto hr_=(call);if(FAILED(hr_))return Fail(s,stage,hr_);} while(0)

bool ValidAxes(const Frame& f) noexcept {
    // Read only the fields consumed by the programs. In particular the
    // last two words of clip and blur can be stack padding.
    constexpr UINT fields[]={2,8,11,2};
    for(UINT block=0;block<4;++block)for(UINT i=0;i<fields[block];++i) {
        if(block==unsigned(Constants::settings) && (i==6 || i==7))continue;
        float value;std::memcpy(&value,f.data[block]+4*i,4);
        if(!std::isfinite(value))return false;
    }
    const auto* settings=f.data[unsigned(Constants::settings)];
    float cosine;UINT count=0,spacing=0;
    std::memcpy(&cosine,settings+12,4);std::memcpy(&count,settings+24,4);std::memcpy(&spacing,settings+28,4);
    return std::abs(cosine)<=1.f && count && spacing && UINT64(count)*spacing<64;
}

UINT64 Token(ID3D11DeviceChild* value) noexcept {
    static constexpr GUID tag={0xd8bc7453,0x246a,0x40b5,{0xb1,0x63,0x30,0xb4,0xe8,0x03,0xee,0x38}};
    static std::atomic<UINT64> next{1};
    UINT64 token=0;UINT n=sizeof(token);
    if(SUCCEEDED(value->GetPrivateData(tag,&n,&token)))return n==sizeof(token)?token:0;
    token=next.fetch_add(1,std::memory_order_relaxed);
    return SUCCEEDED(value->SetPrivateData(tag,sizeof(token),&token))?token:0;
}
struct Key {
    std::array<UINT64,kTextures+kCount+1> owners{};
    Plan plan{};
    bool operator==(const Key& b) const noexcept {
        return owners==b.owners && plan.count==b.plan.count &&
               !std::memcmp(plan.groups,b.plan.groups,sizeof(plan.groups));
    }
    bool Capture(ID3D11DeviceContext* dc,const Frame& f,Stats& s) noexcept {
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !f.stock)return Fail(s,"context");
        ComPtr<ID3D11Predicate> predicate;BOOL want=FALSE;dc->GetPredication(&predicate,&want);
        if(predicate)return Fail(s,"predicated");
        ComPtr<ID3D11Device> device;dc->GetDevice(&device);
        auto add=[&](UINT index,ID3D11DeviceChild* value) {
            if(!value)return false;
            ComPtr<ID3D11Device> actual;value->GetDevice(&actual);
            if(actual.Get()!=device.Get())return false;
            owners[index]=Token(value);
            return owners[index]!=0;
        };
        plan=f.plan;
        for(UINT i=0;i<kTextures;++i) {
            auto* t=f.textures[i];
            if(!add(i,t))return Fail(s,"owner");
            for(UINT j=0;j<i;++j)if(t==f.textures[j])return Fail(s,"alias");
            D3D11_TEXTURE2D_DESC d{};t->GetDesc(&d);
            if(d.MipLevels!=1 || d.ArraySize!=1 || d.SampleDesc.Count!=1 || d.SampleDesc.Quality ||
               d.Usage!=D3D11_USAGE_DEFAULT || d.CPUAccessFlags || !(d.BindFlags&D3D11_BIND_SHADER_RESOURCE) ||
               (d.MiscFlags && d.MiscFlags!=post12::kSharedFlags))return Fail(s,"texture");
            if(!i) {
                if(d.Format!=DXGI_FORMAT_R32_TYPELESS && d.Format!=formats[i])return Fail(s,"depth format");
                s.w=d.Width;s.h=d.Height;
            } else {
                if(i==1){s.sw=d.Width;s.sh=d.Height;}
                if(d.Format!=formats[i] || d.Width!=s.sw || d.Height!=s.sh ||
                   !(d.BindFlags&D3D11_BIND_UNORDERED_ACCESS))return Fail(s,"scratch");
            }
        }
        if(!plan.Valid(s.w,s.h,s.sw,s.sh))return Fail(s,"plan");
        if(!plan.Clear() && (f.updated!=15 || (plan.count>3 && !add(kTextures+kCount,f.filter))))
            return Fail(s,"parameters");
        if(!plan.Clear() && !ValidAxes(f))return Fail(s,"axis domain");
        for(UINT i=0;i<kCount;++i)if(plan.groups[i].x) {
            if(!add(kTextures+i,f.shaders[i]) || Stamp(f.code[i],programs[i].size)!=programs[i].hash)
                return Fail(s,"shader");
        }
        return true;
    }
};
struct Approval {
    Key key;
    bool passed=false,closed=false;
    unsigned attempts=0;
};
struct Isolate {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> previous;
    Isolate(ID3D11DeviceContext4* c,ID3DDeviceContextState* state) noexcept:dc(c) {
        dc->SwapDeviceContextState(state,&previous);dc->ClearState();
    }
    ~Isolate() noexcept {dc->ClearState();dc->SwapDeviceContextState(previous.Get(),nullptr);}
};
struct Proof {
    struct Check {
        ComPtr<ID3D11Texture2D> before,trial,rows[3];
    } images[kTextures];
    bool Init(ID3D11Device* device,const Frame& f,Stats& s) noexcept {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=s.sw;d.Height=s.sh;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        for(UINT i=1;i<kTextures;++i)if(f.plan.Writes(i)) {
            auto& image=images[i];d.Format=formats[i];
            AO_HR(device->CreateTexture2D(&d,nullptr,&image.before),"proof before");
            AO_HR(device->CreateTexture2D(&d,nullptr,&image.trial),"proof candidate");
            auto staging=d;
            staging.Usage=D3D11_USAGE_STAGING;staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            staging.Height=(std::min)(stripe,s.sh);
            for(auto& row:image.rows)AO_HR(device->CreateTexture2D(&staging,nullptr,&row),"proof staging");
        }
        return true;
    }
    bool Compare(ID3D11DeviceContext* dc,const Frame& f,Stats& s) noexcept {
        for(UINT i=1;i<kTextures;++i)if(f.plan.Writes(i)) {
            auto& image=images[i];
            ID3D11Texture2D* src[]={image.before.Get(),f.textures[i],image.trial.Get()};
            for(UINT y=0;y<s.sh;y+=stripe) {
                if(!f.Current())return Fail(s,"session",E_ABORT);
                const D3D11_BOX box{0,y,0,s.sw,(std::min)(s.sh,y+stripe),1};
                for(UINT j=0;j<3;++j)crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopySubresourceRegion(image.rows[j].Get(),0,0,0,0,src[j],0,&box);
                D3D11_MAPPED_SUBRESOURCE m[3]{};
                for(UINT j=0;j<3;++j) {
                    const auto hr=dc->Map(image.rows[j].Get(),0,D3D11_MAP_READ,0,&m[j]);
                    if(FAILED(hr)) {
                        while(j)dc->Unmap(image.rows[--j].Get(),0);
                        return Fail(s,"proof map",hr);
                    }
                }
                for(UINT p=0;p<box.bottom-y;++p) {
                    auto get=[&](UINT j){return static_cast<const unsigned char*>(m[j].pData)+p*m[j].RowPitch;};
                    const auto *before=get(0),*stock=get(1),*trial=get(2);
                    for(UINT x=0;x<s.sw*4;x+=4)s.changed[i]+=std::memcmp(before+x,stock+x,4)!=0;
                    s.planes[i].Inspect(i,y+p,s.sw,stock,trial);
                    s.compared+=s.sw*4;
                }
                for(auto& row:image.rows)dc->Unmap(row.Get(),0);
            }
            s.different+=s.planes[i].bytes;
        }
        return !s.different || Fail(s,"pixels",E_FAIL);
    }
};
struct Image {
    ComPtr<ID3D11Texture2D> host;
    ComPtr<ID3D12Resource> shared,work;
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> sampler;
    UINT64 samplerId=0,complete=0;
    Plan plan;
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
    enum class Bind : UINT {root,table,immediate};
    ComPtr<ID3D12RootSignature> signatures[3];
    ComPtr<ID3D12PipelineState> pipelines[3][kCount];
    ComPtr<ID3DBlob> axes[2];
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12DescriptorHeap> views;
    ComPtr<ID3D12Resource> constants;
    Image images[kTextures];
    std::array<Approval,32> approvals{};
    static constexpr UINT slots=4;
    Slot packets[slots];
    unsigned char* mapped=nullptr;
    UINT w=0,h=0,sw=0,sh=0;
    UINT64 serial=0;
    bool software=false,stopped=false;
    ~Impl() noexcept {
        if(serial && done->GetCompletedValue()<serial && SUCCEEDED(graphics->GetDeviceRemovedReason()) &&
           SUCCEEDED(device->GetDeviceRemovedReason())) {
            crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
        }
        if(mapped)constants->Unmap(0,nullptr);
    }
    bool Budget(bool initial,const Plan& p,Stats& s) const noexcept {
        const UINT64 work=initial ? UINT64(w)*h*4+UINT64(sw)*sh*24 : 0;
        const UINT64 planes=p.Clear()?1u:3u;
        const UINT64 proof=UINT64(sw)*sh*8*planes;
        const UINT64 staging=UINT64(sw)*(std::min)(sh,stripe)*12*planes;
        MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
        if(!GlobalMemoryStatusEx(&mem) || mem.ullAvailPageFile<work+proof+staging+(128ull<<20))
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        if(!software) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            AO_HR(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info),"budget");
            if(info.CurrentUsage>=info.Budget || info.Budget-info.CurrentUsage<work+proof+(32ull<<20))
                return Fail(s,"local reserve",E_OUTOFMEMORY);
        }
        return true;
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        AO_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        AO_HR(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Target(UINT i,Stats& s) noexcept {
        auto& image=images[i];
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width=i?sw:w;d.Height=i?sh:h;d.Format=formats[i];
        d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        AO_HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_SHARED,&d,D3D12_RESOURCE_STATE_COMMON,
              nullptr,IID_PPV_ARGS(&image.shared)),"bridge");
        HANDLE handle=nullptr;
        AO_HR(device->CreateSharedHandle(image.shared.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"bridge handle");
        const auto hr=graphics->OpenSharedResource1(handle,IID_PPV_ARGS(&image.host));CloseHandle(handle);
        if(FAILED(hr))return Fail(s,"bridge import",hr);
        D3D11_TEXTURE2D_DESC got{};image.host->GetDesc(&got);
        if(got.Width!=d.Width || got.Height!=d.Height || got.Format!=d.Format ||
           got.MipLevels!=1 || got.ArraySize!=1 || got.SampleDesc.Count!=1)return Fail(s,"bridge shape");
        if(i) {
            d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            AO_HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,
                  nullptr,IID_PPV_ARGS(&image.work)),"private UAV");
        }
        return true;
    }
    bool Init(ID3D11DeviceContext* context,const Frame& f,Stats& s) noexcept {
        owner=context;w=s.w;h=s.h;sw=s.sw;sh=s.sh;
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> parent;
        AO_HR(base.As(&graphics),"device5");
        AO_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        AO_HR(base.As(&dxgi),"DXGI");
        AO_HR(dxgi->GetAdapter(&parent),"adapter");
        AO_HR(parent.As(&adapter),"adapter3");
        DXGI_ADAPTER_DESC1 desc{};
        AO_HR(adapter->GetDesc1(&desc),"adapter shape");
        software=(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
        if(!Budget(true,f.plan,s))return false;
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        AO_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"isolated state");
        AO_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;
        for(UINT i=0;i<kTextures;++i)if(!Target(i,s))return false;
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=4*(kCount+slots);
        hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        AO_HR(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)),"descriptor heap");
        auto hnd=views->GetCPUDescriptorHandleForHeapStart();
        const auto size=device->GetDescriptorHandleIncrementSize(hd.Type);
        D3D12_SHADER_RESOURCE_VIEW_DESC empty{};
        empty.Format=DXGI_FORMAT_R32_FLOAT;empty.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        empty.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;empty.Texture2D.MipLevels=1;
        for(UINT i=0;i<kCount;++i) {
            for(UINT j=0;j<3;++j) {
                const Texture src=!j?bindings[i].src:j==2 && Kernel(i)==Kernel::alongY?Texture::a:Texture::none;
                if(src==Texture::none)device->CreateShaderResourceView(nullptr,&empty,hnd);
                else {
                    const auto& t=images[unsigned(src)];
                    device->CreateShaderResourceView(src==Texture::depth?t.shared.Get():t.work.Get(),nullptr,hnd);
                }
                hnd.ptr+=size;
            }
            device->CreateUnorderedAccessView(images[unsigned(bindings[i].dst)].work.Get(),nullptr,nullptr,hnd);
            hnd.ptr+=size;
        }
        D3D12_HEAP_PROPERTIES upload{};
        upload.Type=D3D12_HEAP_TYPE_UPLOAD;upload.CreationNodeMask=upload.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=slots*4*stride;d.Height=1;
        d.SampleDesc.Count=d.MipLevels=d.DepthOrArraySize=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        AO_HR(device->CreateCommittedResource(&upload,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_GENERIC_READ,
              nullptr,IID_PPV_ARGS(&constants)),"upload");
        D3D12_RANGE none{};void* p=nullptr;
        AO_HR(constants->Map(0,&none,&p),"map");mapped=static_cast<unsigned char*>(p);
        for(UINT i=0;i<slots*4;++i) {
            const D3D12_CONSTANT_BUFFER_VIEW_DESC cb{constants->GetGPUVirtualAddress()+i*stride,stride};
            device->CreateConstantBufferView(&cb,hnd);hnd.ptr+=size;
        }
        return true;
    }
    bool Signature(Bind mode,Stats& s) noexcept {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(post12::Runtime12(),"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"serialize",E_NOINTERFACE);
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,3,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,3},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,1,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,1,1,0,0}};
        D3D12_ROOT_PARAMETER params[4]{};
        for(UINT i=0;i<2;++i) {
            auto& p=params[i];
            if(mode==Bind::root) {
                p.ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;p.Descriptor={i,0};
            } else if(mode==Bind::table) {
                p.ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;p.DescriptorTable={1,ranges+3+i};
            } else {
                p.ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;p.Constants={i,0,12};
            }
        }
        params[2].ParameterType=params[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable={2,ranges};params[3].DescriptorTable={1,ranges+2};
        D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=4;root.pParameters=params;
        ComPtr<ID3DBlob> blob;
        AO_HR(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"root serialize");
        AO_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
              IID_PPV_ARGS(&signatures[unsigned(mode)])),"signature");
        return true;
    }
    bool Record(UINT index,const Frame& f,const Key& key,Stats& s,UINT single=UINT_MAX,Bind mode=Bind::root) noexcept {
        auto& p=packets[index];p=Slot{};p.samplerId=key.owners.back();p.plan=f.plan;
        auto& signature=signatures[unsigned(mode)];
        auto& shaders=pipelines[unsigned(mode)];
        if(!signature && !Signature(mode,s))return false;
        for(UINT i=0;i<kCount;++i)if(f.plan.groups[i].x && !shaders[i] &&
                                        (single==UINT_MAX || unsigned(f.plan.At(single))==i)) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
            ps.pRootSignature=signature.Get();ps.CS={f.code[i],programs[i].size};
            if(i==unsigned(Kernel::alongX) || i==unsigned(Kernel::alongY)) {
                // The four other programs and the D3D11 reference still
                // use the verified game blobs. No shader becomes eligible
                // for live use until every affected image matches.
                const bool x=i==unsigned(Kernel::alongX);
                auto& compiled=axes[x?0:1];
                if(!compiled) {
                    const D3D_SHADER_MACRO macros[]={{"HORIZONTAL",x?"1":"0"},{nullptr,nullptr}};
                    constexpr UINT flags=D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|
                                         D3DCOMPILE_OPTIMIZATION_LEVEL3;
                    AO_HR(D3DCompile(axisSource,sizeof(axisSource)-1,"AO axis",macros,nullptr,"main","cs_5_0",
                                     flags,0,&compiled,nullptr),"axis compile");
                }
                ps.CS={compiled->GetBufferPointer(),compiled->GetBufferSize()};
            }
            AO_HR(device->CreateComputePipelineState(&ps,IID_PPV_ARGS(&shaders[i])),"PSO");
        }
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        AO_HR(device->CreateCommandAllocator(type,IID_PPV_ARGS(&p.allocator)),"allocator");
        AO_HR(device->CreateCommandList(0,type,p.allocator.Get(),nullptr,IID_PPV_ARGS(&p.list)),"list");
        auto* list=p.list.Get();
        list->SetComputeRootSignature(signature.Get());
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;heap.NumDescriptors=1;
        heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        AO_HR(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&p.sampler)),"sampler heap");
        D3D12_SAMPLER_DESC samp{};
        if(f.plan.count>3) {
            D3D11_SAMPLER_DESC a{};f.filter->GetDesc(&a);
            samp.Filter=D3D12_FILTER(a.Filter);samp.AddressU=D3D12_TEXTURE_ADDRESS_MODE(a.AddressU);
            samp.AddressV=D3D12_TEXTURE_ADDRESS_MODE(a.AddressV);samp.AddressW=D3D12_TEXTURE_ADDRESS_MODE(a.AddressW);
            samp.MaxAnisotropy=a.MaxAnisotropy;samp.ComparisonFunc=D3D12_COMPARISON_FUNC(a.ComparisonFunc);
            samp.MipLODBias=a.MipLODBias;samp.MinLOD=a.MinLOD;samp.MaxLOD=a.MaxLOD;
            std::memcpy(samp.BorderColor,a.BorderColor,sizeof(a.BorderColor));
        } else {
            samp.Filter=D3D12_FILTER_MIN_MAG_MIP_POINT;samp.MaxAnisotropy=1;
            samp.ComparisonFunc=D3D12_COMPARISON_FUNC_NEVER;
            samp.AddressU=samp.AddressV=samp.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        }
        device->CreateSampler(&samp,p.sampler->GetCPUDescriptorHandleForHeapStart());
        ID3D12DescriptorHeap* heaps[]={views.Get(),p.sampler.Get()};
        list->SetDescriptorHeaps(2,heaps);
        list->SetComputeRootDescriptorTable(3,p.sampler->GetGPUDescriptorHandleForHeapStart());
        const auto table=views->GetGPUDescriptorHandleForHeapStart();
        const UINT step=4*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const auto cb=constants->GetGPUVirtualAddress()+stride*4*index;
        const auto bind=[&](UINT slot,Constants id) {
            const auto i=unsigned(id);
            if(mode==Bind::root)list->SetComputeRootConstantBufferView(slot,cb+stride*i);
            else if(mode==Bind::table) {
                auto handle=table;
                handle.ptr+=(kCount+index)*step+i*(step/4);
                list->SetComputeRootDescriptorTable(slot,handle);
            } else list->SetComputeRoot32BitConstants(slot,12,f.data[i],0);
        };
        bind(1,Constants::settings);
        using State=D3D12_RESOURCE_STATES;
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,src=D3D12_RESOURCE_STATE_COPY_SOURCE,
                       dst=D3D12_RESOURCE_STATE_COPY_DEST,uav=D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                       read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const auto move=[&](ID3D12Resource* r,State from,State to) {
            if(from==to)return;
            D3D12_RESOURCE_BARRIER b{};
            b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};
            list->ResourceBarrier(1,&b);
        };
        State state[kTextures]{};
        const auto change=[&](Texture t,State to) {
            const auto i=unsigned(t);
            move(i?images[i].work.Get():images[i].shared.Get(),state[i],to);
            state[i]=to;
        };
        // A split view may use only a corner of these physical textures.
        // Preserve every texel and the previous contents outside the pass.
        for(UINT i=1;i<kTextures;++i)if(f.plan.Writes(i)) {
            auto& t=images[i];
            move(t.shared.Get(),common,src);change(Texture(i),dst);
            list->CopyResource(t.work.Get(),t.shared.Get());
        }
        for(UINT i=0;i<f.plan.count;++i) {
            if(single!=UINT_MAX && i!=single)continue;
            const auto k=f.plan.At(i);const UINT id=unsigned(k);
            const auto& binding=bindings[id];
            if(binding.src!=Texture::none)change(binding.src,read);
            if(k==Kernel::alongY)change(Texture::a,read);
            change(binding.dst,uav);
            list->SetPipelineState(shaders[id].Get());
            auto start=table;start.ptr+=id*step;
            list->SetComputeRootDescriptorTable(2,start);
            bind(0,binding.cb);
            const auto groups=f.plan.groups[id];list->Dispatch(groups.x,groups.y,1);
        }
        for(UINT i=1;i<kTextures;++i)if(f.plan.Writes(i)) {
            auto& t=images[i];
            change(Texture(i),src);move(t.shared.Get(),src,dst);
            list->CopyResource(t.shared.Get(),t.work.Get());
            change(Texture(i),common);move(t.shared.Get(),dst,common);
        }
        change(Texture::depth,common);
        if(single!=UINT_MAX)p.plan=Plan{}; // a diagnostic list can never stand in for a full plan
        AO_HR(list->Close(),"close");
        return true;
    }
    bool Submit(UINT slot,const Frame& f,Proof* proof,Stats& s) noexcept {
        retirement.touched=true;
        auto& p=packets[slot];
        for(UINT i=0;i<4;++i)std::memcpy(mapped+(slot*4+i)*stride,f.data[i],sizes[i]);
        Isolate scope(dc.Get(),isolated.Get());
        if(!f.plan.Clear()) {
            // Read the original D32's R32_FLOAT view through a regular
            // host copy. The original DSV is never written on DX12.
            crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(images[0].host.Get(),f.textures[0]);++s.copies11;
        }
        for(UINT i=1;i<kTextures;++i)if(f.plan.Writes(i)) {
            if(proof)crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(proof->images[i].before.Get(),f.textures[i]);
            crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(images[i].host.Get(),f.textures[i]);++s.copies11;
        }
        const auto next=serial+1;
        AO_HR(crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).Signal(ready11.Get(),next),"producer signal");
        crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).Flush();
        AO_HR(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* list=p.list.Get();queue->ExecuteCommandLists(1,&list);retirement.unconfirmed=true;
        s.issued=true;
        const auto signalled=queue->Signal(done.Get(),next);
        if(FAILED(signalled)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),next+1))) {
                ready->SetEventOnCompletion(next+1,nullptr);
                retirement.unconfirmed=ready->GetCompletedValue()<next+1;
            }
            return Fail(s,"consumer signal",signalled);
        }
        p.complete=serial=next;
        retirement.unconfirmed=false;
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        if(!f.Current())return Fail(s,"session",E_ABORT);
        // No host target changes before the whole list has been accepted.
        for(UINT i=1;i<kTextures;++i)if(f.plan.Writes(i)) {
            crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(f.textures[i],images[i].host.Get());++s.copies11;s.copies12+=2;
            if(proof) {
                crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(proof->images[i].trial.Get(),f.textures[i]);
                crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(f.textures[i],proof->images[i].before.Get());
            }
        }
        s.dispatches=f.plan.count;
        return true;
    }
    // Run only after a failed proof. All writes below are to private
    // clones. Both APIs see the same incoming pixels at each individual
    // step, so an upstream discrepancy cannot taint the next comparison.
    bool Trace(UINT slot,const Key& key,const Frame& original,Proof& proof,Stats& report,Stats& s) noexcept {
        s.w=w;s.h=h;s.sw=sw;s.sh=sh;
        if(!original.Current())return Fail(s,"session",E_ABORT);
        if(!Budget(false,original.plan,s))return false;
        Frame isolatedFrame=original;
        ComPtr<ID3D11Texture2D> stock[kTextures],trial[kTextures];
        ComPtr<ID3D11ShaderResourceView> reads[kTextures];
        ComPtr<ID3D11UnorderedAccessView> writes[kTextures];
        ComPtr<ID3D11Buffer> constants11[4];
        for(UINT i=0;i<kTextures;++i) {
            if(i && !original.plan.Writes(i))continue;
            if(!i && original.plan.Clear())continue;
            if(i) {
                D3D11_TEXTURE2D_DESC d{};
                original.textures[i]->GetDesc(&d);d.MiscFlags=0;
                AO_HR(graphics->CreateTexture2D(&d,nullptr,&stock[i]),"trace stock");
                AO_HR(graphics->CreateTexture2D(&d,nullptr,&trial[i]),"trace trial");
                AO_HR(graphics->CreateUnorderedAccessView(stock[i].Get(),nullptr,&writes[i]),"trace UAV");
                isolatedFrame.textures[i]=trial[i].Get();
                crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(stock[i].Get(),proof.images[i].before.Get());
                crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(trial[i].Get(),proof.images[i].before.Get());
            } else stock[i]=original.textures[i];
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.Format=formats[i];
            view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;
            AO_HR(graphics->CreateShaderResourceView(stock[i].Get(),&view,&reads[i]),"trace SRV");
        }
        if(!original.plan.Clear())for(UINT i=0;i<4;++i) {
            D3D11_BUFFER_DESC b{};b.ByteWidth=sizes[i];b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA data{original.data[i],0,0};
            AO_HR(graphics->CreateBuffer(&b,&data,&constants11[i]),"trace constant");
        }
        const auto compare=[&](UINT plane,ID3D11Texture2D* a,ID3D11Texture2D* b,Difference& diff) noexcept {
            auto& row=proof.images[plane].rows;
            for(UINT y=0;y<sh;y+=stripe) {
                if(!original.Current())return Fail(s,"session",E_ABORT);
                const D3D11_BOX region{0,y,0,sw,(std::min)(y+stripe,sh),1};
                crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopySubresourceRegion(row[0].Get(),0,0,0,0,a,0,&region);
                crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopySubresourceRegion(row[1].Get(),0,0,0,0,b,0,&region);
                D3D11_MAPPED_SUBRESOURCE p{},q{};
                AO_HR(dc->Map(row[0].Get(),0,D3D11_MAP_READ,0,&p),"trace first map");
                const auto hr=dc->Map(row[1].Get(),0,D3D11_MAP_READ,0,&q);
                if(FAILED(hr)){dc->Unmap(row[0].Get(),0);return Fail(s,"trace second map",hr);}
                for(UINT j=0;j<region.bottom-y;++j)
                    diff.Inspect(plane,y+j,sw,static_cast<const unsigned char*>(p.pData)+j*p.RowPitch,
                                 static_cast<const unsigned char*>(q.pData)+j*q.RowPitch);
                dc->Unmap(row[1].Get(),0);dc->Unmap(row[0].Get(),0);
            }
            return true;
        };
        for(UINT step=0;step<original.plan.count;++step) {
            if(step>=kTraceSteps)return Fail(s,"trace limit");
            if(!original.Current())return Fail(s,"session",E_ABORT);
            if(done->GetCompletedValue()<packets[slot].complete)return Fail(s,"trace in flight",DXGI_ERROR_WAS_STILL_DRAWING);
            if(!Record(slot,isolatedFrame,key,s,step)){packets[slot]=Slot{};return false;}
            if(!Submit(slot,isolatedFrame,nullptr,s))return false;
            coverage::Count(coverage::Channel::ambient_occlusion,coverage::Op::Dispatch,coverage::Path::Proof12);
            const auto k=original.plan.At(step);
            const UINT index=unsigned(k);
            const auto& b=bindings[index];
            const UINT dst=unsigned(b.dst);
            {
                Isolate scope(dc.Get(),isolated.Get());
                dc->CSSetShader(original.shaders[index],nullptr,0);
                if(k!=Kernel::clear) {
                    ID3D11ShaderResourceView* from[]={reads[unsigned(b.src)].Get(),nullptr,
                        k==Kernel::alongY?reads[unsigned(Texture::a)].Get():nullptr};
                    ID3D11Buffer* cb[]={constants11[unsigned(b.cb)].Get(),constants11[unsigned(Constants::settings)].Get()};
                    dc->CSSetConstantBuffers(0,2,cb);dc->CSSetShaderResources(0,3,from);
                    if(k==Kernel::blurX || k==Kernel::blurY)dc->CSSetSamplers(0,1,&original.filter);
                }
                dc->CSSetUnorderedAccessViews(0,1,writes[dst].GetAddressOf(),nullptr);
                const auto group=original.plan.groups[index];
                dc->Dispatch(group.x,group.y,1);
                coverage::Count(coverage::Channel::ambient_occlusion,coverage::Op::Dispatch,coverage::Path::Proof11);
            }
            if(!compare(dst,stock[dst].Get(),trial[dst].Get(),report.isolated[step]))return false;
            ++report.traced;
            if(k==Kernel::alongX || k==Kernel::alongY) {
                // Distinguish root-CBV lowering from arithmetic differences
                // without changing any program or issuing a second live draw.
                const UINT axis=k==Kernel::alongX?0u:1u;
                for(auto mode:{Bind::table,Bind::immediate}) {
                    if(!original.Current())return Fail(s,"session",E_ABORT);
                    crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(trial[dst].Get(),proof.images[dst].before.Get());
                    if(done->GetCompletedValue()<packets[slot].complete)return Fail(s,"binding in flight");
                    if(!Record(slot,isolatedFrame,key,s,step,mode)){packets[slot]=Slot{};return false;}
                    if(!Submit(slot,isolatedFrame,nullptr,s))return false;
                    coverage::Count(coverage::Channel::ambient_occlusion,coverage::Op::Dispatch,coverage::Path::Proof12);
                    auto& change=mode==Bind::table?report.table[axis]:report.immediate[axis];
                    if(!compare(dst,stock[dst].Get(),trial[dst].Get(),change))return false;
                }
                ++report.axisTrials;
            }
            crew::coverage::Host11(crew::coverage::HostStage::occlusion,dc).CopyResource(trial[dst].Get(),stock[dst].Get());
        }
        for(UINT i=1;i<kTextures;++i)if(original.plan.Writes(i))
            if(!compare(i,original.textures[i],stock[i].Get(),report.stock[i]))return false;
        report.checkedStock=true;
        return true;
    }
    bool Execute(const Frame& f,const Key& key,Stats& s) noexcept {
        if(stopped)return Fail(s,"closed",E_FAIL);
        const auto complete=done->GetCompletedValue();
        if(complete==UINT64_MAX || FAILED(graphics->GetDeviceRemovedReason()) || FAILED(device->GetDeviceRemovedReason())) {
            stopped=true;return Fail(s,"device lost",DXGI_ERROR_DEVICE_REMOVED);
        }
        Approval* ticket=nullptr;
        for(auto& entry:approvals) {
            if(entry.key==key){ticket=&entry;break;}
            if(!ticket && !entry.key.owners[0])ticket=&entry;
        }
        if(!ticket || ticket->closed)return Fail(s,ticket?"unverified":"profile limit",E_FAIL);
        ticket->key=key;
        UINT slot=slots;
        for(UINT i=0;i<slots;++i) {
            auto& p=packets[i];if(p.complete>complete)continue;
            if(p.list && p.plan.count==f.plan.count && p.samplerId==key.owners.back() &&
               !std::memcmp(p.plan.groups,f.plan.groups,sizeof(p.plan.groups))) {
                s.reused=true;slot=i;break;
            }
            if(slot==slots || p.complete<packets[slot].complete)slot=i;
        }
        if(slot==slots)return Fail(s,"ring busy",DXGI_ERROR_WAS_STILL_DRAWING);
        if(!s.reused && !Record(slot,f,key,s)) {
            packets[slot]=Slot{};ticket->closed=true;return false;
        }
        Proof proof;
        if(!ticket->passed && (!Budget(false,f.plan,s) || !proof.Init(graphics.Get(),f,s))) {
            ticket->closed=true;return false;
        }
        if(!f.Current())return Fail(s,"session",E_ABORT);
        if(!Submit(slot,f,ticket->passed?nullptr:&proof,s)){stopped=true;return false;}
        if(ticket->passed){s.committed=s.approved=true;return true;}
        // Restore the stock function's complete binding sequence on the
        // exact original inputs. Its output remains live on every proof.
        f.stock(f.argument);
        s.original=true;++ticket->attempts;
        {
            Isolate scope(dc.Get(),isolated.Get());
            if(!proof.Compare(dc.Get(),f,s))ticket->closed=true;
            else if(s.Exact(f.plan))s.approved=ticket->passed=true;
            else {
                Fail(s,"no output coverage",S_FALSE);
                if(ticket->attempts>=3)ticket->closed=true;
            }
        }
        if(s.different && s.compared==UINT64(sw)*sh*(f.plan.Clear()?4:12)) {
            Stats diagnostics;
            if(!Trace(slot,key,f,proof,s,diagnostics)) {
                s.traceFailure=diagnostics.failure;s.traceHR=diagnostics.hr;
            }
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
bool Renderer::Run(ID3D11DeviceContext* context,const Frame& f,Stats& s) noexcept {
    s=Stats{};
    if(!f.Current())return Fail(s,"inactive",E_ABORT);
    Key key;
    if(!key.Capture(context,f,s))return false;
    if(!state_ || state_->owner.Get()!=context || state_->w!=s.w || state_->h!=s.h ||
       state_->sw!=s.sw || state_->sh!=s.sh) {
        if(state_ && (state_->retirement.unconfirmed || (state_->serial && state_->done->GetCompletedValue()<state_->serial)))
            return Fail(s,"resize pending",DXGI_ERROR_WAS_STILL_DRAWING);
        std::unique_ptr<Impl> next(new(std::nothrow) Impl);
        if(!next)return Fail(s,"allocation",E_OUTOFMEMORY);
        if(state_ && state_->owner.Get()==context)next->approvals=state_->approvals;
        state_=std::move(next);
        if(!state_->Init(context,f,s)) {
            state_.reset(new(std::nothrow) Impl);
            if(state_) {
                state_->owner=context;state_->stopped=true;
                state_->w=s.w;state_->h=s.h;state_->sw=s.sw;state_->sh=s.sh;
            }
            return false;
        }
    }
    return state_->Execute(f,key,s);
}
#undef AO_HR
} // namespace crew::ao12
