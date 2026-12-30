// Keep all source views (including the cube faces, LOD range and native
// sampler) on the same frame. Only an independent D3D12 image can be a
// UAV. A failed interop handoff cannot publish a partial sky.
#include "../render_transfer11.h"
#include "gpufx_sky12.h"
#include "gpufx_retire12.h"
#include "gpufx_sky12_math.h"
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <new>

namespace crew::sky12 {
bool Matches(const void* bytes,const Program& p) noexcept {
    if(!bytes || !p.size)return false;
    const auto* data=static_cast<const unsigned char*>(bytes);
    UINT h=2166136261u;
    for(UINT i=0;i<p.size;++i)h=(h^data[i])*16777619u;
    return h==p.hash;
}
namespace {
using Microsoft::WRL::ComPtr;
bool Fail(Stats& s,const char* stage,HRESULT hr=E_INVALIDARG) noexcept {
    s.failure=stage;s.hr=hr;return false;
}
#define SKY_HR(call,stage) do {const auto hr_=(call);if(FAILED(hr_))return Fail(s,stage,hr_);} while(0)
UINT64 Token(ID3D11DeviceChild* r) noexcept {
    static constexpr GUID key={0x9be98725,0xddcc,0x45af,{0xb0,0x07,0x21,0x64,0x0f,0x50,0x92,0xac}};
    static std::atomic<UINT64> next{1};
    UINT64 id=0;UINT size=sizeof(id);
    if(SUCCEEDED(r->GetPrivateData(key,&size,&id)))return size==sizeof(id)?id:0;
    id=next.fetch_add(1,std::memory_order_relaxed);
    return SUCCEEDED(r->SetPrivateData(key,sizeof(id),&id))?id:0;
}
struct Key {
    UINT w=0,h=0,x=0,y=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    std::array<UINT64,5> tokens{};
    bool operator==(const Key& b) const noexcept {
        return w==b.w && h==b.h && x==b.x && y==b.y && format==b.format && tokens==b.tokens;
    }
};
struct Material {
    ComPtr<ID3D11Texture2D> texture;
    D3D11_TEXTURE2D_DESC d{};
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    UINT64 Bytes() const noexcept {
        // Conservative upper bound including every mip and all cube
        // faces. Block-compressed textures have at most 16 bytes/block.
        const UINT fmt=unsigned(srv.Format);
        const bool compressed=(fmt>=70 && fmt<=84) || (fmt>=94 && fmt<=99);
        const UINT unit=compressed?16u:fmt<=4?16u:fmt<=8?12u:fmt<=22?8u:fmt>=60 && fmt<=65?1u:
                        fmt>=48 && fmt<=59?2u:4u;
        UINT64 total=0;
        for(UINT level=0;level<d.MipLevels;++level) {
            auto w=(std::max)(1u,d.Width>>level),h=(std::max)(1u,d.Height>>level);
            if(compressed){w=(w+3)/4;h=(h+3)/4;}
            total+=UINT64(w)*h*unit*d.ArraySize;
        }
        return total;
    }
    bool Get(ID3D11ShaderResourceView* input,UINT i,Stats& s) noexcept {
        const bool cube=i==2;
        srv.ViewDimension=cube?D3D12_SRV_DIMENSION_TEXTURECUBE:D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if(!input) {
            srv.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
            if(cube)srv.TextureCube.MipLevels=1;
            else srv.Texture2D.MipLevels=1;
            return true;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};input->GetDesc(&view);
        s.inputs[i]=UINT(view.Format);s.mask|=1u<<i;
        if(view.ViewDimension!=(cube?D3D11_SRV_DIMENSION_TEXTURECUBE:D3D11_SRV_DIMENSION_TEXTURE2D))
            return Fail(s,"texture view");
        ComPtr<ID3D11Resource> resource;input->GetResource(&resource);
        if(!resource || FAILED(resource.As(&texture)))return Fail(s,"texture type");
        texture->GetDesc(&d);s.sizes[i]=d.Width;s.mips[i]=d.MipLevels;
        if(!d.Width || !d.Height || !d.MipLevels || d.MipLevels>15 || d.ArraySize!=(cube?6u:1u) ||
           d.SampleDesc.Count!=1 || d.SampleDesc.Quality ||
           (d.Usage!=D3D11_USAGE_DEFAULT && d.Usage!=D3D11_USAGE_IMMUTABLE) || d.CPUAccessFlags ||
           (d.MiscFlags&(D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX|D3D11_RESOURCE_MISC_TILED|D3D11_RESOURCE_MISC_RESOURCE_CLAMP)) ||
           (cube && (!(d.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE) || d.Width!=d.Height)))
            return Fail(s,"texture shape");
        const UINT first=cube?view.TextureCube.MostDetailedMip:view.Texture2D.MostDetailedMip;
        UINT count=cube?view.TextureCube.MipLevels:view.Texture2D.MipLevels;
        if(first>=d.MipLevels)return Fail(s,"first mip");
        if(count==UINT_MAX)count=d.MipLevels-first;
        if(!count || count>d.MipLevels-first)return Fail(s,"mips");
        srv.Format=view.Format;
        if(cube){srv.TextureCube.MostDetailedMip=first;srv.TextureCube.MipLevels=count;}
        else {srv.Texture2D.MostDetailedMip=first;srv.Texture2D.MipLevels=count;}
        return true;
    }
};
struct Bound {
    Key key;
    UINT64 targetId=0;
    D3D11_SAMPLER_DESC sampler{};
    Material source[3];
    ComPtr<ID3D11Texture2D> target;
    bool Capture(ID3D11DeviceContext* dc,const Command& cmd,Stats& s) noexcept {
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !cmd.Groups() || !cmd.output ||
           !cmd.cs || !cmd.constants || !cmd.sampler || !Matches(cmd.program,shader))
            return Fail(s,"contract");
        ComPtr<ID3D11Predicate> predicate;BOOL match=FALSE;dc->GetPredication(&predicate,&match);
        if(predicate)return Fail(s,"predicated");
        ComPtr<ID3D11ComputeShader> cs;
        ComPtr<ID3D11SamplerState> filter;
        ComPtr<ID3D11UnorderedAccessView> output;
        dc->CSGetShader(&cs,nullptr,nullptr);
        dc->CSGetSamplers(1,1,&filter);dc->CSGetUnorderedAccessViews(0,1,&output);
        if(cs.Get()!=cmd.cs || filter.Get()!=cmd.sampler || output.Get()!=cmd.output)return Fail(s,"bindings");
        key.tokens[3]=Token(cs.Get());key.tokens[4]=Token(filter.Get());
        if(!key.tokens[3] || !key.tokens[4])return Fail(s,"program identity");
        filter->GetDesc(&sampler);
        ComPtr<ID3D11DeviceContext1> c1;SKY_HR(dc->QueryInterface(IID_PPV_ARGS(&c1)),"context1");
        UINT first=0,length=0;
        ComPtr<ID3D11Buffer> cb;c1->CSGetConstantBuffers1(0,1,&cb,&first,&length);
        if(cb.Get()!=cmd.constants || first || length<kBytes/16)return Fail(s,"constant range");
        D3D11_BUFFER_DESC buffer{};cb->GetDesc(&buffer);
        if(buffer.ByteWidth!=kBytes || buffer.Usage!=D3D11_USAGE_DEFAULT ||
           !(buffer.BindFlags&D3D11_BIND_CONSTANT_BUFFER))return Fail(s,"constant size");
        D3D11_UNORDERED_ACCESS_VIEW_DESC view{};output->GetDesc(&view);
        s.format=UINT(view.Format);
        ComPtr<ID3D11Resource> dest;output->GetResource(&dest);
        if(!dest || FAILED(dest.As(&target)) || view.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D ||
           view.Texture2D.MipSlice || (view.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT &&
           view.Format!=DXGI_FORMAT_R11G11B10_FLOAT && view.Format!=DXGI_FORMAT_R8G8B8A8_UNORM &&
           view.Format!=DXGI_FORMAT_R10G10B10A2_UNORM))return Fail(s,"output view");
        D3D11_TEXTURE2D_DESC d{};target->GetDesc(&d);
        s.w=key.w=d.Width;s.h=key.h=d.Height;key.format=view.Format;
        key.x=cmd.x;key.y=cmd.y;s.partial=cmd.Partial(s.w,s.h);
        if(!s.w || !s.h || d.Format!=view.Format || d.MipLevels!=1 || d.ArraySize!=1 || d.SampleDesc.Count!=1 ||
           d.SampleDesc.Quality || d.Usage!=D3D11_USAGE_DEFAULT || d.CPUAccessFlags ||
           (d.MiscFlags && d.MiscFlags!=post12::kSharedFlags) || !(targetId=Token(target.Get())))
            return Fail(s,"output shape");
        for(UINT i=0;i<3;++i) {
            ComPtr<ID3D11ShaderResourceView> input;
            dc->CSGetShaderResources(3+i,1,&input);
            if(input.Get()!=cmd.inputs[i])return Fail(s,"input binding");
            if(!source[i].Get(input.Get(),i,s))return false;
            if(input && (!(key.tokens[i]=Token(input.Get())) || source[i].texture.Get()==target.Get()))
                return Fail(s,"texture identity");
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
constexpr UINT stripe=64;
UINT PixelBytes(UINT format) noexcept {return format==DXGI_FORMAT_R16G16B16A16_FLOAT?8u:4u;}
struct Proof {
    ComPtr<ID3D11Texture2D> before,published,rows[3];
    bool Init(ID3D11Device* device,Stats& s) noexcept {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=s.w;d.Height=s.h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT(s.format);
        SKY_HR(device->CreateTexture2D(&d,nullptr,&before),"prior copy");
        SKY_HR(device->CreateTexture2D(&d,nullptr,&published),"published copy");
        d.Height=(std::min)(s.h,stripe);d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(auto& row:rows)SKY_HR(device->CreateTexture2D(&d,nullptr,&row),"proof staging");
        return true;
    }
    bool Compare(ID3D11DeviceContext* dc,ID3D11Texture2D* actual,const Command& command,Stats& s) noexcept {
        ID3D11Texture2D* images[]={before.Get(),actual,published.Get()};
        const UINT pixel=PixelBytes(s.format);
        for(UINT y=0;y<s.h;y+=stripe) {
            if(!command.Current())return Fail(s,"session",E_ABORT);
            D3D11_BOX band{0,y,0,s.w,(std::min)(s.h,y+stripe),1};
            for(UINT i=0;i<3;++i)crew::coverage::Host11(crew::coverage::HostStage::sky,dc).CopySubresourceRegion(rows[i].Get(),0,0,0,0,images[i],0,&band);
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
                for(UINT x=0;x<s.w*pixel;x+=pixel)s.changed+=std::memcmp(old+x,stock+x,pixel)!=0;
                if(std::memcmp(stock,candidate,s.w*pixel))for(UINT x=0;x<s.w*pixel;++x) {
                    if(stock[x]==candidate[x])continue;
                    if(!s.different) {
                        const UINT unit=pixel==8?2:s.format==DXGI_FORMAT_R8G8B8A8_UNORM?1:4;
                        s.firstX=x/pixel;s.firstY=y+j;s.channel=(x%pixel)/unit;
                        std::memcpy(&s.reference,stock+x-x%unit,unit);
                        std::memcpy(&s.candidate,candidate+x-x%unit,unit);
                    }
                    ++s.different;
                }
                s.compared+=s.w*pixel;
            }
            for(auto& row:rows)dc->Unmap(row.Get(),0);
        }
        return !s.different || Fail(s,"colour mismatch",E_FAIL);
    }
};
// NT handles cannot carry every BC format. Copy encoded 4x4 blocks as
// uint texels into one ordinary shared image. A placed footprint then
// restores each face and mip without sampling or recompressing it.
struct Blocks {
    struct Plane {UINT x=0,y=0,w=0,h=0;D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};};
    Plane planes[90]{}; // at most 6 faces and 15 mip levels
    UINT count=0;
    FaceStaging staging;
    D3D11_TEXTURE2D_DESC atlas{};
    D3D12_RESOURCE_DESC shape{};
    ComPtr<ID3D12Resource> raw,texture;
    bool Plan(ID3D12Device* device,const Material& m,UINT64& bytes,Stats& s) noexcept {
        const auto fmt=m.srv.Format;
        if(!((fmt>=DXGI_FORMAT_BC1_TYPELESS && fmt<=DXGI_FORMAT_BC5_SNORM) ||
             (fmt>=DXGI_FORMAT_BC6H_TYPELESS && fmt<=DXGI_FORMAT_BC7_UNORM_SRGB)))return true;
        const auto& d=m.d;
        if((d.Width|d.Height)&3)return Fail(s,"BC base size");
        const bool narrow=fmt==DXGI_FORMAT_BC1_UNORM || fmt==DXGI_FORMAT_BC1_UNORM_SRGB ||
                          fmt==DXGI_FORMAT_BC4_UNORM || fmt==DXGI_FORMAT_BC4_SNORM;
        shape.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;shape.Format=fmt;
        shape.Width=d.Width;shape.Height=d.Height;shape.SampleDesc.Count=1;
        shape.DepthOrArraySize=UINT16(d.ArraySize);shape.MipLevels=UINT16(d.MipLevels);
        const auto dim=[](UINT size,UINT mip) {return (std::max)(1u,((size>>mip)+3)/4);};
        UINT slice=0;
        for(UINT miplevel=0;miplevel<d.MipLevels;++miplevel)slice+=dim(d.Height,miplevel);
        const UINT rows=16384/slice;
        if(!rows)return Fail(s,"BC rows");
        const UINT columns=(d.ArraySize+rows-1)/rows;
        atlas.Width=dim(d.Width,0)*columns;atlas.Height=slice*((d.ArraySize+columns-1)/columns);
        if(atlas.Width>16384 || atlas.Height>16384)return Fail(s,"BC atlas");
        atlas.MipLevels=atlas.ArraySize=atlas.SampleDesc.Count=1;
        atlas.Format=narrow?DXGI_FORMAT_R16G16B16A16_UINT:DXGI_FORMAT_R32G32B32A32_UINT;
        for(UINT face=0;face<d.ArraySize;++face) {
            UINT y=face/columns*slice;
            for(UINT mip=0;mip<d.MipLevels;++mip) {
                auto& p=planes[count];p.x=face%columns*dim(d.Width,0);p.y=y;
                p.w=dim(d.Width,mip);p.h=dim(d.Height,mip);y+=p.h;
                UINT64 length=0;
                device->GetCopyableFootprints(&shape,count,1,0,&p.layout,nullptr,nullptr,&length);
                if(!staging.Place(mip,length,p.layout.Offset))return Fail(s,"BC footprint");
                ++count;
            }
        }
        bytes+=staging.capacity+UINT64(atlas.Width)*atlas.Height*(narrow?8:16);
        return true;
    }
    bool Allocate(ID3D12Device* device,Stats& s) noexcept {
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC b{};b.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;b.Width=staging.capacity;
        b.Height=b.SampleDesc.Count=b.DepthOrArraySize=b.MipLevels=1;b.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        SKY_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&b,D3D12_RESOURCE_STATE_COMMON,
               nullptr,IID_PPV_ARGS(&raw)),"BC staging");
        SKY_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&shape,D3D12_RESOURCE_STATE_COMMON,
               nullptr,IID_PPV_ARGS(&texture)),"BC texture");
        return true;
    }
    void Copy(ID3D11DeviceContext* dc,ID3D11Texture2D* dst,ID3D11Texture2D* src) const noexcept {
        for(UINT i=0;i<count;++i) {
            const auto& p=planes[i];
            crew::coverage::Host11(crew::coverage::HostStage::sky,dc).CopySubresourceRegion(dst,0,p.x,p.y,0,src,i,nullptr);
        }
    }
    template<class Transition>
    void Record(ID3D12GraphicsCommandList* list,ID3D12Resource* shared,Transition move) const noexcept {
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,from=D3D12_RESOURCE_STATE_COPY_SOURCE,
                       to=D3D12_RESOURCE_STATE_COPY_DEST;
        move(shared,common,from);move(raw.Get(),common,to);move(texture.Get(),common,to);
        D3D12_TEXTURE_COPY_LOCATION in{},transfer{},out{};
        in.pResource=shared;in.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        transfer.pResource=raw.Get();transfer.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        out.pResource=texture.Get();out.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        FaceStaging::Record(shape.DepthOrArraySize,shape.MipLevels,[&](UINT i){
            const auto& p=planes[i];
            const D3D12_BOX region{p.x,p.y,0,p.x+p.w,p.y+p.h,1};
            transfer.PlacedFootprint=p.layout;
            auto& fp=transfer.PlacedFootprint.Footprint;
            fp.Width=p.w;fp.Height=p.h;fp.Format=atlas.Format;
            list->CopyTextureRegion(&transfer,0,0,0,&in,&region);
        },[&](UINT i){
            transfer.PlacedFootprint=planes[i].layout;
            out.SubresourceIndex=i;
            list->CopyTextureRegion(&out,0,0,0,&transfer,nullptr);
        },[&](bool reading){
            move(raw.Get(),reading?to:from,reading?from:to);
        });
        move(shared,from,common);move(raw.Get(),from,common);move(texture.Get(),to,common);
    }
};
struct Bridge {
    ComPtr<ID3D12Resource> gpu;
    ComPtr<ID3D11Texture2D> host;
    bool direct=false;
    Blocks blocks;
    ID3D12Resource* Texture() const noexcept {return blocks.texture?blocks.texture.Get():gpu.Get();}
    bool Create(ID3D11Device* device,ID3D12Device* native,D3D11_TEXTURE2D_DESC d,UINT flags,Stats& s) noexcept {
        d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=flags;d.CPUAccessFlags=0;
        // D3D11 forbids TEXTURECUBE on NT-shared resources. Transport a
        // six-slice array with the same layout and make the cube SRV on
        // D3D12. Every face and mip is copied in native subresource order.
        d.MiscFlags=post12::kSharedFlags;
        SKY_HR(device->CreateTexture2D(&d,nullptr,&host),"bridge");
        return (post12::AttachShared(host.Get()) && post12::BorrowShared(host.Get(),native,&gpu)) ||
               Fail(s,"bridge import",E_NOINTERFACE);
    }
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    UINT64 complete=0;
};
struct Ticket {
    UINT64 id=0;
    UINT attempts=0;
    bool approved=false,closed=false;
};
}
struct Renderer::Impl {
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
    ComPtr<ID3D12DescriptorHeap> views,sampler;
    ComPtr<ID3D12Resource> work,constants;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    Bridge src[3],result;
    static constexpr UINT stride=D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
    static constexpr UINT count=4;
    Slot slots[count];
    Ticket proofs[8]{};
    UINT64 serial=0,bytes=0;
    retire12::ReturnFence retirement;
    unsigned char* upload=nullptr;
    bool software=false,closed=false;
    ~Impl() noexcept {
        if(serial && done->GetCompletedValue()<serial && SUCCEEDED(graphics->GetDeviceRemovedReason()) &&
           SUCCEEDED(device->GetDeviceRemovedReason())) {
            crew::coverage::Host11(crew::coverage::HostStage::sky,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
        }
        if(upload)constants->Unmap(0,nullptr);
    }
    bool Budget(bool initial,Stats& s) noexcept {
        const UINT64 pixel=PixelBytes(s.format);
        const UINT64 local=UINT64(s.w)*s.h*pixel*2+(initial?bytes:0);
        const UINT64 staging=UINT64(s.w)*(std::min)(stripe,s.h)*pixel*3;
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        if(!GlobalMemoryStatusEx(&memory) || memory.ullAvailPageFile<local+staging+(128ull<<20))
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        if(!software) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            SKY_HR(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info),"adapter budget");
            if(info.Budget<info.CurrentUsage || info.Budget-info.CurrentUsage<local+(32ull<<20))
                return Fail(s,"local reserve",E_OUTOFMEMORY);
        }
        return true;
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        SKY_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        SKY_HR(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Sources(const Bound& b,Stats& s) noexcept {
        bytes=UINT64(s.w)*s.h*PixelBytes(s.format)*2;
        for(UINT i=0;i<3;++i) {
            const auto& material=b.source[i];
            if(!material.texture)continue;
            D3D12_FEATURE_DATA_FORMAT_SUPPORT f{material.srv.Format,D3D12_FORMAT_SUPPORT1_NONE,D3D12_FORMAT_SUPPORT2_NONE};
            SKY_HR(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&f,sizeof(f)),"source support");
            if(!(f.Support1&D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE))return Fail(s,"sampling");
            if(post12::BorrowShared(material.texture.Get(),device.Get(),&src[i].gpu)) {
                const auto d=src[i].gpu->GetDesc();
                if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.Width!=material.d.Width ||
                   d.Height!=material.d.Height || d.MipLevels!=material.d.MipLevels || d.SampleDesc.Count!=1 ||
                   d.Format!=material.d.Format || d.DepthOrArraySize!=material.d.ArraySize ||
                   (d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
                   !(d.Flags&D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS))return Fail(s,"source import shape");
                src[i].direct=true;
                for(UINT j=0;j<i;++j)if(src[j].gpu.Get()==src[i].gpu.Get()) {
                    // A shared sun/halo atlas must be transitioned once.
                    src[i].direct=false;src[i].gpu.Reset();break;
                }
            }
            if(!src[i].direct) {
                bytes+=material.Bytes();
                if(!src[i].blocks.Plan(device.Get(),material,bytes,s))return false;
            }
        }
        if(!Budget(true,s))return false;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heap.NumDescriptors=4;
        heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        SKY_HR(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)),"views");
        auto handle=views->GetCPUDescriptorHandleForHeapStart();
        const UINT step=device->GetDescriptorHandleIncrementSize(heap.Type);
        for(UINT i=0;i<3;++i) {
            const auto& m=b.source[i];
            auto& packed=src[i].blocks;
            if(m.texture && !src[i].direct) {
                if(packed.count && !packed.Allocate(device.Get(),s))return false;
                if(!src[i].Create(graphics.Get(),device.Get(),packed.count?packed.atlas:m.d,
                                  D3D11_BIND_SHADER_RESOURCE,s))return false;
            }
            device->CreateShaderResourceView(src[i].Texture(),&m.srv,handle);
            handle.ptr+=step;
        }
        D3D11_TEXTURE2D_DESC d{};b.target->GetDesc(&d);
        if(!result.Create(graphics.Get(),device.Get(),d,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,s))return false;
        D3D12_RESOURCE_DESC image{};
        image.Width=s.w;image.Height=s.h;image.Format=key.format;image.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        image.SampleDesc.Count=image.DepthOrArraySize=image.MipLevels=1;
        image.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        SKY_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&image,D3D12_RESOURCE_STATE_COMMON,
               nullptr,IID_PPV_ARGS(&work)),"private target");
        device->CreateUnorderedAccessView(work.Get(),nullptr,nullptr,handle);
        heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;heap.NumDescriptors=1;
        SKY_HR(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&sampler)),"sampler heap");
        const auto& filter=b.sampler;
        D3D12_SAMPLER_DESC a{};
        a.Filter=D3D12_FILTER(filter.Filter);a.AddressU=D3D12_TEXTURE_ADDRESS_MODE(filter.AddressU);
        a.AddressV=D3D12_TEXTURE_ADDRESS_MODE(filter.AddressV);a.AddressW=D3D12_TEXTURE_ADDRESS_MODE(filter.AddressW);
        a.MaxAnisotropy=filter.MaxAnisotropy;a.ComparisonFunc=D3D12_COMPARISON_FUNC_NEVER;
        a.MipLODBias=filter.MipLODBias;a.MinLOD=filter.MinLOD;a.MaxLOD=filter.MaxLOD;
        std::memcpy(a.BorderColor,filter.BorderColor,sizeof(a.BorderColor));
        device->CreateSampler(&a,sampler->GetCPUDescriptorHandleForHeapStart());
        return true;
    }
    bool Init(ID3D11DeviceContext* context,const Bound& b,const Command& cmd,Stats& s) noexcept {
        owner=context;key=b.key;
        const HMODULE runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> parent;
        SKY_HR(base.As(&graphics),"device5");
        SKY_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        SKY_HR(base.As(&dxgi),"DXGI");
        SKY_HR(dxgi->GetAdapter(&parent),"adapter");
        SKY_HR(parent.As(&adapter),"adapter3");
        DXGI_ADAPTER_DESC1 desc{};
        SKY_HR(adapter->GetDesc1(&desc),"adapter shape");
        software=(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        SKY_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"isolated state");
        SKY_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{key.format,D3D12_FORMAT_SUPPORT1_NONE,D3D12_FORMAT_SUPPORT2_NONE};
        SKY_HR(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support)),"target support");
        if(!(support.Support2&D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE))return Fail(s,"target store",DXGI_ERROR_UNSUPPORTED);
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,3,3,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,3},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,1,0,0}};
        D3D12_ROOT_PARAMETER p[3]{};
        p[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;p[0].Descriptor={0,0};
        p[1].ParameterType=p[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable={2,ranges};p[2].DescriptorTable={1,ranges+2};
        D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=3;root.pParameters=p;
        ComPtr<ID3DBlob> blob;
        SKY_HR(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"root serialize");
        SKY_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
               IID_PPV_ARGS(&signature)),"signature");
        D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};
        ps.pRootSignature=signature.Get();ps.CS={cmd.program,shader.size};
        ComPtr<ID3DBlob> adjusted;
        if(!software && desc.VendorId==0x10DE) {
            constexpr UINT compileFlags=D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3;
            SKY_HR(D3DCompile(skyMath,sizeof(skyMath)-1,"sky_system",nullptr,nullptr,"main","cs_5_0",
                   compileFlags,0,&adjusted,nullptr),"sky math");
            ps.CS={adjusted->GetBufferPointer(),adjusted->GetBufferSize()};
        }
        SKY_HR(device->CreateComputePipelineState(&ps,IID_PPV_ARGS(&pipeline)),"sky PSO");
        if(!Sources(b,s))return false;
        D3D12_RESOURCE_DESC d{};
        d.Width=count*stride;d.Height=d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_UPLOAD;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        SKY_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_GENERIC_READ,
               nullptr,IID_PPV_ARGS(&constants)),"upload");
        void* address=nullptr;D3D12_RANGE empty{};
        SKY_HR(constants->Map(0,&empty,&address),"map");
        upload=static_cast<unsigned char*>(address);
        return true;
    }
    bool Record(UINT i,Stats& s) noexcept {
        auto& p=slots[i];
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        SKY_HR(device->CreateCommandAllocator(type,IID_PPV_ARGS(&p.allocator)),"allocator");
        SKY_HR(device->CreateCommandList(0,type,p.allocator.Get(),pipeline.Get(),IID_PPV_ARGS(&p.list)),"list");
        auto* list=p.list.Get();
        const auto move=[&](ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b) {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,b};
            list->ResourceBarrier(1,&barrier);
        };
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,from=D3D12_RESOURCE_STATE_COPY_SOURCE,
                       to=D3D12_RESOURCE_STATE_COPY_DEST,read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                       write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        for(auto& input:src)if(input.gpu) {
            if(input.blocks.count)input.blocks.Record(list,input.gpu.Get(),move);
            move(input.Texture(),common,read);
        }
        if(s.partial) {
            move(result.gpu.Get(),common,from);move(work.Get(),common,to);
            list->CopyResource(work.Get(),result.gpu.Get());
        }
        move(work.Get(),s.partial?to:common,write);
        list->SetComputeRootSignature(signature.Get());
        ID3D12DescriptorHeap* heaps[]={views.Get(),sampler.Get()};
        list->SetDescriptorHeaps(2,heaps);
        list->SetComputeRootConstantBufferView(0,constants->GetGPUVirtualAddress()+i*stride);
        list->SetComputeRootDescriptorTable(1,views->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRootDescriptorTable(2,sampler->GetGPUDescriptorHandleForHeapStart());
        list->Dispatch(key.x,key.y,1);
        for(auto& input:src)if(input.gpu)move(input.Texture(),read,common);
        move(work.Get(),write,from);move(result.gpu.Get(),s.partial?from:common,to);
        list->CopyResource(result.gpu.Get(),work.Get());
        move(work.Get(),from,common);move(result.gpu.Get(),to,common);
        SKY_HR(list->Close(),"close");
        return true;
    }
    bool Submit(UINT i,const Bound& b,const Command& cmd,Proof* proof,Stats& s) noexcept {
        Scope restore(dc.Get(),isolated.Get());
        retirement.touched=true;
        auto& p=slots[i];
        std::memcpy(upload+i*stride,cmd.data,kBytes);
        if(proof)crew::coverage::Host11(crew::coverage::HostStage::sky,dc).CopyResource(proof->before.Get(),b.target.Get());
        for(UINT j=0;j<3;++j) {
            if(src[j].direct)s.direct|=1u<<j;
            auto& packed=src[j].blocks;
            s.copies12+=packed.count*2;
            // DEFAULT textures can be updated between two views even
            // when the SRV identity and dimensions are unchanged.
            if(src[j].host && (!serial || b.source[j].d.Usage!=D3D11_USAGE_IMMUTABLE)) {
                if(packed.count) {
                    packed.Copy(dc.Get(),src[j].host.Get(),b.source[j].texture.Get());
                    s.copies11+=packed.count;
                } else {
                    crew::coverage::Host11(crew::coverage::HostStage::sky,dc).CopyResource(src[j].host.Get(),b.source[j].texture.Get());++s.copies11;
                }
            }
        }
        if(s.partial){crew::coverage::Host11(crew::coverage::HostStage::sky,dc).CopyResource(result.host.Get(),b.target.Get());++s.copies11;}
        const auto next=serial+1;
        SKY_HR(crew::coverage::Host11(crew::coverage::HostStage::sky,dc).Signal(ready11.Get(),next),"producer signal");
        crew::coverage::Host11(crew::coverage::HostStage::sky,dc).Flush();
        SKY_HR(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* list=p.list.Get();queue->ExecuteCommandLists(1,&list);
        retirement.unconfirmed=true;
        s.executed=true;
        const auto hr=queue->Signal(done.Get(),next);
        if(FAILED(hr)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),next+1))) {
                ready->SetEventOnCompletion(next+1,nullptr);
                retirement.unconfirmed=ready->GetCompletedValue()<next+1;
            }
            return Fail(s,"consumer signal",hr);
        }
        serial=p.complete=next;
        retirement.unconfirmed=false;
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::sky,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        if(!cmd.Current())return Fail(s,"session",E_ABORT);
        crew::coverage::Host11(crew::coverage::HostStage::sky,dc).CopyResource(b.target.Get(),result.host.Get());++s.copies11;s.copies12+=s.partial?2:1;
        if(proof) {
            crew::coverage::Host11(crew::coverage::HostStage::sky,dc).CopyResource(proof->published.Get(),b.target.Get());
            crew::coverage::Host11(crew::coverage::HostStage::sky,dc).CopyResource(b.target.Get(),proof->before.Get());
        }
        return true;
    }
    bool Execute(const Bound& b,const Command& cmd,Stats& s,UINT& attempts) noexcept {
        if(closed)return Fail(s,"closed",E_FAIL);
        const auto complete=done->GetCompletedValue();
        if(complete==UINT64_MAX || FAILED(device->GetDeviceRemovedReason()) || FAILED(graphics->GetDeviceRemovedReason())) {
            closed=true;return Fail(s,"device lost",DXGI_ERROR_DEVICE_REMOVED);
        }
        s.resident=bytes;
        Ticket* ticket=nullptr;
        for(auto& t:proofs) {
            if(t.id==b.targetId){ticket=&t;break;}
            if(!ticket && !t.id)ticket=&t;
        }
        if(!ticket || ticket->closed || (!ticket->approved && attempts>=16))return Fail(s,"not certified",E_FAIL);
        ticket->id=b.targetId;
        UINT slot=count;
        for(UINT i=0;i<count;++i)if(slots[i].complete<=complete){slot=i;break;}
        if(slot==count)return Fail(s,"ring busy",DXGI_ERROR_WAS_STILL_DRAWING);
        s.reused=slots[slot].list!=nullptr;
        if(!s.reused && !Record(slot,s)){closed=true;return false;}
        Proof proof;
        if(!ticket->approved && (!Budget(false,s) || !proof.Init(graphics.Get(),s))) {
            ticket->closed=true;return false;
        }
        if(!cmd.Current())return Fail(s,"session",E_ABORT);
        if(!Submit(slot,b,cmd,ticket->approved?nullptr:&proof,s)){closed=true;return false;}
        if(ticket->approved){s.committed=s.approved=true;return true;}
        dc->Dispatch(cmd.x,cmd.y,cmd.z);s.original=true;
        ++attempts;++ticket->attempts;
        Scope restore(dc.Get(),isolated.Get());
        if(!proof.Compare(dc.Get(),b.target.Get(),cmd,s))ticket->closed=true;
        else if(s.Exact())s.approved=ticket->approved=true;
        else {
            Fail(s,"no coverage",S_FALSE);
            if(ticket->attempts>=3)ticket->closed=true;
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
void Renderer::Reset() noexcept {state_.reset();attempts_=0;}
bool Renderer::Run(ID3D11DeviceContext* context,const Command& c,Stats& s) noexcept {
    s=Stats{};
    if(!c.Current())return Fail(s,"inactive",E_ABORT);
    Bound b;
    if(!b.Capture(context,c,s))return false;
    if(state_ && (state_->owner.Get()!=context || !(state_->key==b.key))) {
        if(state_->retirement.unconfirmed || (state_->serial && state_->done->GetCompletedValue()<state_->serial))
            return Fail(s,"view pending",DXGI_ERROR_WAS_STILL_DRAWING);
        if(state_->owner.Get()!=context)attempts_=0;
        state_.reset();
    }
    if(!state_) {
        if(attempts_>=16)return Fail(s,"view limit",E_FAIL);
        state_.reset(new(std::nothrow) Impl);
        if(!state_)return Fail(s,"renderer",E_OUTOFMEMORY);
        if(!state_->Init(context,b,c,s)) {
            state_.reset(new(std::nothrow) Impl);
            if(state_){state_->owner=context;state_->key=b.key;state_->closed=true;}
            return false;
        }
    }
    return state_->Execute(b,c,s,attempts_);
}
#undef SKY_HR
} // namespace crew::sky12
