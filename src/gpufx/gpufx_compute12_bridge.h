#pragma once
#include "../render_transfer11.h"
#include "dx12_device.h"
#include "gpufx_compute12.h"
#include "gpufx_compute12_quality.h"
#include <algorithm>
#include <cstring>
#include <new>
#include <cmath>

// No CPU copy on an accepted frame. Export the private DX12 buffers to
// a shared one-tile-wide surface. CopyTiles makes exactly the same bytes
// available to the DX11 draw, indirect args and the acoustic readbacks.
// A tile is one 128 x 128 R32_UINT square. A wider surface would reorder
// scan lines from different tiles in the linear result.
namespace crew::gpufx::compute12::detail {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr UINT kTile=65536,kSide=128,kPitch=kSide*4;
constexpr UINT kBytes=kGpuParticles*static_cast<UINT>(sizeof(GpuParticle));
constexpr UINT kTiles=kBytes/kTile;
static_assert(kTiles*kTile==kBytes && kTiles*kSide<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
inline bool Buffer(ID3D12Device* d,UINT bytes,D3D12_HEAP_TYPE heap,D3D12_RESOURCE_FLAGS flags,
                   ID3D12Resource** dst) noexcept {
    D3D12_HEAP_PROPERTIES props{};props.Type=heap;props.CreationNodeMask=props.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC r{};r.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    r.Width=bytes;r.Height=1;r.MipLevels=r.DepthOrArraySize=1;
    r.SampleDesc.Count=1;r.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;r.Flags=flags;
    const auto state=heap==D3D12_HEAP_TYPE_UPLOAD?D3D12_RESOURCE_STATE_GENERIC_READ:D3D12_RESOURCE_STATE_COMMON;
    return SUCCEEDED(d->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&r,state,nullptr,IID_PPV_ARGS(dst)));
}
inline void Transition(ID3D12GraphicsCommandList* list,ID3D12Resource* resource,
                       D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    list->ResourceBarrier(1,&b);
}
struct BindingScope {
    ID3D11DeviceContext* context;
    ID3D11UnorderedAccessView* views[8]{};
    explicit BindingScope(ID3D11DeviceContext* c) noexcept:context(c) {
        c->CSGetUnorderedAccessViews(0,8,views);
        ID3D11UnorderedAccessView* none[8]{};
        c->CSSetUnorderedAccessViews(0,8,none,nullptr);
    }
    ~BindingScope() {
        context->CSSetUnorderedAccessViews(0,8,views,nullptr);
        for(auto* v:views)if(v)v->Release();
    }
};
struct Block {
    ID3D11Buffer* target=nullptr;
    UINT start=0,offset=0,bytes=0;
    bool sorted=false;
    UINT source=0;
};
// Run only after a real byte mismatch. Compare every defined output
// separately: pressure and final Air can inherit an earlier transport
// difference. The exact words also preserve signed zero and NaN payloads.
inline Difference Inspect(const Block& block,unsigned stage,unsigned key,unsigned i,
                          const Byte* first,const Byte* second,UINT bytes) noexcept {
    Difference d{};
    d.stage=stage;d.key=key;d.bytes=bytes;
    bool floats=true,particle=false,mixed=false;
    switch(static_cast<Stage>(stage)) {
    case Stage::Slots:
        d.region="particles";particle=true;
        d.kernel=(key&1u)?(key>=8?"CsClear+CsSpawn":"CsClear"):
                 (key&2u)?(key>=8?"CsShift+CsSpawn":"CsShift"):"CsSpawn";break;
    case Stage::Air: {
        static constexpr const char* outputs[]{"air","transport","pressure0","pressure1"};
        static constexpr const char* programs[]{"CsProject","CsAdvect","CsJacobi","CsJacobi"};
        const bool control=(key&4096u)!=0;
        if(control&&!i){d.region="control";d.kernel="CsAdvect";break;}
        const auto n=i-unsigned(control);
        if(n<4){d.region=outputs[n];d.kernel=programs[n];}
        break;
    }
    case Stage::Advance:d.region="particles";d.kernel="CsSimulate";particle=true;break;
    case Stage::View: {
        static constexpr const char* outputs[]{"arguments","instances","keys","cover","histogram","misc"};
        static constexpr const char* programs[]{"CsGather","CsGather","CsSortMerge","CsCull","CsCull","CsCap+CsSortLocal"};
        if(i<6){d.region=outputs[i];d.kernel=i==2 && (key&127u)==1u?"CsSortLocal":programs[i];}
        floats=i==1||i==3;mixed=i==5;break;
    }
    default:d.kernel="Copy";d.region=key?"air":"particles";particle=!key;break;
    }
    if(!d.region){d.region="unknown";d.kernel="unknown";}
    const auto ordered=[](unsigned value){return value&0x80000000u?~value:value^0x80000000u;};
    const auto distance=[](unsigned a,unsigned b){return a>b?a-b:b-a;};
    for(UINT j=0;j+4<=bytes;j+=4) {
        unsigned a=0,b=0;
        std::memcpy(&a,first+j,4);std::memcpy(&b,second+j,4);
        if(a==b)continue;
        for(UINT byte=0;byte<4;++byte) {
            if(first[j+byte]==second[j+byte])continue;
            if(!d.changedBytes) {
                d.first=block.start+j+byte;d.offset=block.source+j+byte;
                d.value11=a;d.value12=b;
            }
            ++d.changedBytes;
        }
        const bool fp=particle?((block.source+j)%sizeof(GpuParticle)<72u):floats||(mixed&&j==0);
        const unsigned units=fp?distance(ordered(a),ordered(b)):distance(a,b);
        d.maxUnits=(std::max)(d.maxUnits,units);
        double delta=static_cast<double>(units);
        if(fp) {
            float x=0,y=0;std::memcpy(&x,&a,4);std::memcpy(&y,&b,4);
            if(std::isfinite(x)&&std::isfinite(y))delta=std::fabs(static_cast<double>(x)-y);
            else {++d.nonfinite;delta=0;}
        }
        if(!d.changedWords || delta>d.maxAbs) {
            d.maxAbs=delta;d.maxAt=block.source+j;d.max11=a;d.max12=b;
        }
        ++d.changedWords;
    }
    return d;
}
struct Bridge {
    ComPtr<ID3D11Device5> owner;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D12Resource> linear12,shared12;
    ComPtr<ID3D11Texture2D> shared11,tiled;
    ComPtr<ID3D11Buffer> pool,linear11,nativeRead,originalRead;
    ComPtr<ID3D12Fence> before,done;
    ComPtr<ID3D11Fence> before11,done11;
    Block outputs[8]{};
    UINT length=0,count=0,viewN=0;
    bool validPrefix=false;
    HRESULT readStatus=S_OK;
    void Forget() noexcept {
        for(auto& block:outputs)block={};
        count=length=viewN=0;
    }
    std::uint64_t value=0;
    bool Fence(ID3D12Device* d,ComPtr<ID3D12Fence>& local,ComPtr<ID3D11Fence>& remote) noexcept {
        HANDLE handle=nullptr;
        if(FAILED(d->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&local))) ||
           FAILED(d->CreateSharedHandle(local.Get(),nullptr,GENERIC_ALL,nullptr,&handle)))return false;
        const auto hr=owner->OpenSharedFence(handle,IID_PPV_ARGS(&remote));
        CloseHandle(handle);return SUCCEEDED(hr);
    }
    bool Init(ID3D11Device* base,ID3D12Device* d) noexcept {
        if(FAILED(base->QueryInterface(IID_PPV_ARGS(&owner))))return false;
        ComPtr<ID3D11DeviceContext> immediate;
        owner->GetImmediateContext(&immediate);
        if(!immediate || FAILED(immediate.As(&context)))return false;
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 options{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 format{DXGI_FORMAT_R32_UINT,0};
        if(FAILED(base->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&options,sizeof(options))) ||
           options.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 ||
           FAILED(base->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&format,sizeof(format))) ||
           !(format.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))return false;
        if(!Fence(d,before,before11)||!Fence(d,done,done11) ||
           !Buffer(d,kBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_NONE,&linear12))return false;
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=kSide;desc.Height=kSide*kTiles;desc.MipLevels=desc.DepthOrArraySize=1;
        desc.Format=DXGI_FORMAT_R32_UINT;desc.SampleDesc.Count=1;
        desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        HANDLE h=nullptr;
        if(FAILED(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_SHARED,&desc,D3D12_RESOURCE_STATE_COMMON,
                                              nullptr,IID_PPV_ARGS(&shared12))) ||
           FAILED(d->CreateSharedHandle(shared12.Get(),nullptr,GENERIC_ALL,nullptr,&h)))return false;
        const auto opened=owner->OpenSharedResource1(h,IID_PPV_ARGS(&shared11));
        CloseHandle(h);
        if(FAILED(opened))return false;
        D3D11_TEXTURE2D_DESC actual{};shared11->GetDesc(&actual);
        if(actual.Width!=kSide||actual.Height!=kSide*kTiles||actual.Format!=desc.Format||actual.SampleDesc.Count!=1)return false;
        D3D11_TEXTURE2D_DESC t{};t.Width=kSide;t.Height=kSide*kTiles;
        t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;t.Format=DXGI_FORMAT_R32_UINT;
        t.BindFlags=D3D11_BIND_SHADER_RESOURCE;t.MiscFlags=D3D11_RESOURCE_MISC_TILED;
        D3D11_BUFFER_DESC b{};b.ByteWidth=kBytes;b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        if(FAILED(base->CreateBuffer(&b,nullptr,&pool))||FAILED(base->CreateTexture2D(&t,nullptr,&tiled)))return false;
        D3D11_PACKED_MIP_DESC packed{};D3D11_TILE_SHAPE shape{};D3D11_SUBRESOURCE_TILING sub{};
        UINT tiles=0,number=1;
        owner->GetResourceTiling(tiled.Get(),&tiles,&packed,&shape,&number,0,&sub);
        if(tiles!=kTiles||number!=1||packed.NumPackedMips||shape.WidthInTexels!=kSide||shape.HeightInTexels!=kSide||
           shape.DepthInTexels!=1||sub.WidthInTiles!=1||sub.HeightInTiles!=kTiles||sub.DepthInTiles!=1||
           sub.StartTileIndexInOverallResource)return false;
        constexpr UINT start=0;
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE all{kTiles,FALSE,0,0,0};
        if(FAILED(context->UpdateTileMappings(tiled.Get(),1,&origin,&all,pool.Get(),1,nullptr,&start,&kTiles,0)))return false;
        b.MiscFlags=0;
        if(FAILED(base->CreateBuffer(&b,nullptr,&linear11)))return false;
        b.Usage=D3D11_USAGE_STAGING;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(base->CreateBuffer(&b,nullptr,&nativeRead))&&SUCCEEDED(base->CreateBuffer(&b,nullptr,&originalRead));
    }
    void Open(ID3D12GraphicsCommandList* list) noexcept {
        count=length=viewN=0;
        Transition(list,linear12.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
    }
    // A newly authorized scene may have used its first clear while
    // still in a loading screen. Seed from the actual last host commit.
    // Both possible payloads occupy whole rows and whole 64-KiB tiles.
    bool Import(ID3D12GraphicsCommandList* list,ID3D11Buffer* host,ID3D12Resource* dst,UINT bytes) noexcept {
        if(!host||!bytes||bytes>kBytes||bytes%kTile||!dst||dst->GetDesc().Width<bytes)return false;
        D3D11_BUFFER_DESC desc{};host->GetDesc(&desc);
        ComPtr<ID3D11Device> actual;host->GetDevice(&actual);
        if(actual.Get()!=owner.Get()||desc.ByteWidth<bytes)return false;
        const D3D11_BOX span{0,0,0,bytes,1,1};
        const D3D11_BOX box{0,0,0,kSide,bytes/kPitch,1};
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE region{bytes/kTile,FALSE,0,0,0};
        {
            BindingScope restore(context.Get());
            crew::coverage::Host11(crew::coverage::HostStage::compute,context).CopySubresourceRegion(linear11.Get(),0,0,0,0,host,0,&span);
            crew::coverage::Host11(crew::coverage::HostStage::compute,context).CopyTiles(tiled.Get(),&origin,&region,linear11.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
            crew::coverage::Host11(crew::coverage::HostStage::compute,context).CopySubresourceRegion(shared11.Get(),0,0,0,0,tiled.Get(),0,&box);
        }
        Transition(list,shared12.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(list,dst,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION src{},dest{};
        src.pResource=shared12.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dest.pResource=dst;dest.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dest.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,kSide,bytes/kPitch,1,kPitch};
        const D3D12_BOX area{0,0,0,kSide,bytes/kPitch,1};
        list->CopyTextureRegion(&dest,0,0,0,&src,&area);
        Transition(list,dst,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Transition(list,shared12.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
        return true;
    }
    bool Export(ID3D12GraphicsCommandList* list,ID3D12Resource* src,UINT first,UINT bytes,
                ID3D11Buffer* target,UINT at=0,bool sorted=false) noexcept {
        if(!target||!src||!bytes||count>=8||length>kBytes||bytes>kBytes-length||
           static_cast<UINT64>(first)+bytes>src->GetDesc().Width)return false;
        D3D11_BUFFER_DESC desc{};target->GetDesc(&desc);
        ComPtr<ID3D11Device> host;target->GetDevice(&host);
        if(desc.Usage!=D3D11_USAGE_DEFAULT||desc.CPUAccessFlags||host.Get()!=owner.Get()||
           at>desc.ByteWidth||bytes>desc.ByteWidth-at)return false;
        for(unsigned i=0;i<count;++i)if(outputs[i].target==target)return false;
        outputs[count++]={target,length,at,bytes,sorted,first};
        Transition(list,src,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyBufferRegion(linear12.Get(),length,src,first,bytes);
        Transition(list,src,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        length+=bytes;return true;
    }
    UINT Tiles() const noexcept {return (length+kTile-1)/kTile;}
    void Pack(ID3D12GraphicsCommandList* list) noexcept {
        Transition(list,linear12.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(list,shared12.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};
        src.pResource=linear12.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,kSide,Tiles()*kSide,1,kPitch};
        dst.pResource=shared12.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        Transition(list,shared12.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COMMON);
        Transition(list,linear12.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
    }
    bool Before(ID3D12CommandQueue* q) noexcept {
        ++value;
        if(FAILED(crew::coverage::Host11(crew::coverage::HostStage::compute,context).Signal(before11.Get(),value)))return false;
        crew::coverage::Host11(crew::coverage::HostStage::compute,context).Flush();
        return SUCCEEDED(q->Wait(before.Get(),value));
    }
    bool Receive(ID3D12CommandQueue* q) noexcept {
        if(FAILED(q->Signal(done.Get(),value))||FAILED(crew::coverage::Host11(crew::coverage::HostStage::compute,context).Wait(done11.Get(),value)))return false;
        const D3D11_BOX box{0,0,0,kSide,Tiles()*kSide,1};
        crew::coverage::Host11(crew::coverage::HostStage::compute,context).CopySubresourceRegion(tiled.Get(),0,0,0,0,shared11.Get(),0,&box);
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE region{Tiles(),FALSE,0,0,0};
        crew::coverage::Host11(crew::coverage::HostStage::compute,context).CopyTiles(tiled.Get(),&origin,&region,linear11.Get(),0,D3D11_TILE_COPY_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
        return SUCCEEDED(owner->GetDeviceRemovedReason());
    }
    void Publish() noexcept {
        BindingScope restore(context.Get());
        for(UINT i=0;i<count;++i) {
            const auto& b=outputs[i];
            const D3D11_BOX box{b.start,0,0,b.start+b.bytes,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::compute,context).CopySubresourceRegion(b.target,0,b.offset,0,0,linear11.Get(),0,&box);
        }
    }
    bool Compare(Stats& stats,unsigned inject,unsigned stage,unsigned key,const quality::Input& in) noexcept {
        stats.physics={};stats.differences=0;stats.firstDifference=0;readStatus=S_OK;
        BindingScope restore(context.Get());
        const D3D11_BOX active{0,0,0,length,1,1};
        crew::coverage::Host11(crew::coverage::HostStage::compute,context).CopySubresourceRegion(nativeRead.Get(),0,0,0,0,linear11.Get(),0,&active);
        for(UINT i=0;i<count;++i) {
            const auto& b=outputs[i];
            const D3D11_BOX box{b.offset,0,0,b.offset+b.bytes,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::compute,context).CopySubresourceRegion(originalRead.Get(),0,b.start,0,0,b.target,0,&box);
        }
        D3D11_MAPPED_SUBRESOURCE original{},candidate{};
        readStatus=context->Map(originalRead.Get(),0,D3D11_MAP_READ,0,&original);
        if(FAILED(readStatus))return false;
        readStatus=context->Map(nativeRead.Get(),0,D3D11_MAP_READ,0,&candidate);
        if(FAILED(readStatus)) {
            context->Unmap(originalRead.Get(),0);return false;
        }
        ++stats.shadowReads;validPrefix=false;
        bool complete=true;
        UINT compared=0;
        const auto* first=static_cast<const Byte*>(original.pData);
        const auto* second=static_cast<const Byte*>(candidate.pData);
#ifndef EDF6VehicleCrew_EXPORTS
        // Test the actual byte comparison and offset reporting. The
        // mapped resources stay read-only, and neither solver is changed.
        std::unique_ptr<Byte[]> changed;
        if(inject!=UINT_MAX && length && count) {
            changed.reset(new(std::nothrow) Byte[length]);
            if(changed) {
                std::memcpy(changed.get(),second,length);
                changed[(std::min)(outputs[0].bytes-1,inject)]^=1;
                second=changed.get();
            } else {readStatus=E_OUTOFMEMORY;complete=false;}
        }
#else
        (void)inject;
#endif
        for(UINT i=0;i<count;++i) {
            const auto& b=outputs[i];
            UINT bytes=b.bytes;
            if(b.sorted) {
                // Indirect args are packed first and compared in full.
                UINT live=0;std::memcpy(&live,first+4,4);
                if(live>viewN){readStatus=E_INVALIDARG;complete=false;break;}
                validPrefix=live!=0;bytes=live*static_cast<UINT>(sizeof(Instance));
            }
            quality::Check(stats.physics,in,static_cast<Stage>(stage),key,i,first+b.start,second+b.start,bytes);
            // Byte diagnostics are separate from physical acceptance.
            // Even bit-identical floats must still be finite and in range.
            if(std::memcmp(first+b.start,second+b.start,bytes)!=0) {
                auto& d=stats.difference[stats.differences++];
                d=Inspect(b,stage,key,i,first+b.start,second+b.start,bytes);
                if(stats.differences==1)stats.firstDifference=d.first;
            }
            compared+=bytes;
        }
        context->Unmap(nativeRead.Get(),0);context->Unmap(originalRead.Get(),0);
        if(!complete || !stats.physics.Accepted())return false;
        stats.verifiedBytes+=compared;
        return true;
    }
};
} // namespace crew::gpufx::compute12::detail
