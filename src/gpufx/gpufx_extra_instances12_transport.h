// Buffer transport for native draws and dispatches. One column of 64-KiB
// tiles maps a linear sequence to 128-texel R32_UINT rows. A wider
// column would change the order of rows in a tile. Only copies cross
// the host boundary: no host compute shader, dispatch or CPU mapping.
#pragma once
#include "../render_transfer11.h"
#include "gpufx_shared12.h"
#include <array>
#include <utility>

namespace crew::extra_instances12::transport {
inline constexpr UINT side=128,pitch=side*4,tile=pitch*side;
inline constexpr UINT perPage=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION/side;
inline constexpr UINT page=tile*perPage,maxPages=8,limit=maxPages*page;
static_assert(tile==65536 && pitch%D3D12_TEXTURE_DATA_PITCH_ALIGNMENT==0 &&
              tile%D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT==0 && limit==(64u<<20));

struct Span {
    UINT offset=0,tiles=0;
    constexpr UINT Height() const noexcept {return side*tiles;}
    constexpr UINT Bytes() const noexcept {return tile*tiles;}
};
struct Layout {
    UINT tiles=0;
    constexpr explicit Layout(UINT n=0) noexcept :tiles(n && n<=limit ? (n+tile-1)/tile : 0) {}
    constexpr UINT Bytes() const noexcept {return tiles*tile;}
    constexpr UINT Pages() const noexcept {return (tiles+perPage-1)/perPage;}
    constexpr Span Part(UINT index) const noexcept {
        if(index>=Pages())return {};
        const auto left=tiles-index*perPage;
        return {index*page,left>perPage?perPage:left};
    }
};

struct Atlas {
    template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Link {Ptr<ID3D11Texture2D> host;Ptr<ID3D12Resource> gpu;};
    using Links=std::array<Link,maxPages>;
    Links links{};
    Ptr<ID3D11Buffer> raw,pool;
    Ptr<ID3D11Texture2D> tiled;
    Ptr<ID3D12Resource> geometry;
    Layout capacity{},current{};

    // An ordered submission may reuse the same linear scratch and GPU
    // buffer across multiple 64-MiB spans. Each span's shared textures
    // have an independent lifetime until the consumer has finished.
    static HRESULT AllocateLinks(ID3D11Device5* host,ID3D12Device* device,Layout size,Links& out) noexcept {
        if(!host || !device || !size.tiles || size.Pages()>maxPages)return E_INVALIDARG;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=side;desc.Format=DXGI_FORMAT_R32_UINT;
        desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=post12::kSharedFlags;
        Links allocated{};
        for(UINT i=0;i<size.Pages();++i) {
            auto& link=allocated[i];
            desc.Height=size.Part(i).Height();
            const auto hr=host->CreateTexture2D(&desc,nullptr,&link.host);
            if(FAILED(hr))return hr;
            if(!post12::AttachShared(link.host.Get()) ||
               !post12::BorrowShared(link.host.Get(),device,&link.gpu))return E_NOINTERFACE;
        }
        out=std::move(allocated);
        return S_OK;
    }
    HRESULT Init(ID3D11Device5* host,ID3D11DeviceContext4* dc,ID3D12Device* device,Layout size) noexcept {
        if(!host || !dc || !device || !size.tiles || size.Pages()>maxPages)return E_INVALIDARG;
        constexpr auto format=DXGI_FORMAT_R32_UINT;
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 options{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{format,0};
        if(FAILED(host->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&options,sizeof(options))) ||
           options.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 ||
           FAILED(host->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof(support))) ||
           !(support.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))return DXGI_ERROR_UNSUPPORTED;
        const auto scratch=size.Part(0);
        D3D11_BUFFER_DESC b{};b.ByteWidth=size.Bytes();
        auto hr=host->CreateBuffer(&b,nullptr,&raw);
        if(FAILED(hr))return hr;
        b.ByteWidth=scratch.Bytes();b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        hr=host->CreateBuffer(&b,nullptr,&pool);
        if(FAILED(hr))return hr;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=side;desc.Height=scratch.Height();desc.Format=format;
        desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=D3D11_RESOURCE_MISC_TILED;
        hr=host->CreateTexture2D(&desc,nullptr,&tiled);
        if(FAILED(hr))return hr;
        UINT tiles=0,n=1;
        D3D11_PACKED_MIP_DESC mips{};D3D11_TILE_SHAPE shape{};D3D11_SUBRESOURCE_TILING sub{};
        host->GetResourceTiling(tiled.Get(),&tiles,&mips,&shape,&n,0,&sub);
        if(tiles!=scratch.tiles || n!=1 || mips.NumPackedMips || shape.WidthInTexels!=side ||
           shape.HeightInTexels!=side || shape.DepthInTexels!=1 || sub.WidthInTiles!=1 ||
           sub.HeightInTiles!=tiles || sub.DepthInTiles!=1 || sub.StartTileIndexInOverallResource)
            return DXGI_ERROR_UNSUPPORTED;
        hr=AllocateLinks(host,device,size,links);
        if(FAILED(hr))return hr;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC buffer{};buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width=size.Bytes();buffer.Height=buffer.DepthOrArraySize=buffer.MipLevels=1;
        buffer.SampleDesc.Count=1;buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COMMON,
                                           nullptr,IID_PPV_ARGS(&geometry));
        if(FAILED(hr))return hr;
        const UINT first=0;
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE entire{tiles,FALSE,0,0,0};
        hr=dc->UpdateTileMappings(tiled.Get(),1,&origin,&entire,pool.Get(),1,nullptr,&first,&tiles,0);
        if(SUCCEEDED(hr))capacity=current=size;
        return hr;
    }
    HRESULT Ensure(ID3D11Device5* host,ID3D11DeviceContext4* dc,ID3D12Device* device,UINT used) noexcept {
        const Layout next(used);
        if(!next.tiles)return E_INVALIDARG;
        if(next.tiles<=capacity.tiles){current=next;return S_OK;}
        Atlas fresh;
        const auto hr=fresh.Init(host,dc,device,next);
        if(SUCCEEDED(hr))*this=std::move(fresh);
        return hr;
    }
    void Upload(ID3D11DeviceContext4* dc) const noexcept {Upload(dc,current,links);}
    void Upload(ID3D11DeviceContext4* dc,Layout size,const Links& sheet) const noexcept {
        // Keep one tile pool even at full capacity. Each page has its own
        // shared texture, copied out before the next scratch overwrite.
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        for(UINT i=0;i<size.Pages();++i) {
            const auto part=size.Part(i);
            const D3D11_TILE_REGION_SIZE region{part.tiles,FALSE,0,0,0};
            crew::coverage::Host11(crew::coverage::HostStage::shared_pages,dc).CopyTiles(tiled.Get(),&origin,&region,raw.Get(),part.offset,
                          D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
            const D3D11_BOX box{0,0,0,side,part.Height(),1};
            crew::coverage::Host11(crew::coverage::HostStage::shared_pages,dc).CopySubresourceRegion(sheet[i].host.Get(),0,0,0,0,tiled.Get(),0,&box);
        }
    }
    template<class Transition>
    void Import(ID3D12GraphicsCommandList* list,D3D12_RESOURCE_STATES use,Transition move) const noexcept {
        Import(list,D3D12_RESOURCE_STATE_COMMON,use,move,current,links);
    }
    template<class Transition>
    void Import(ID3D12GraphicsCommandList* list,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES use,
                Transition move,Layout size,const Links& sheet) const noexcept {
        move(list,geometry.Get(),before,D3D12_RESOURCE_STATE_COPY_DEST);
        for(UINT i=0;i<size.Pages();++i) {
            const auto part=size.Part(i);
            auto* shared=sheet[i].gpu.Get();
            move(list,shared,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION src{},dst{};
            src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;src.pResource=shared;
            dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.pResource=geometry.Get();
            dst.PlacedFootprint.Offset=part.offset;
            dst.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,side,part.Height(),1,pitch};
            const D3D12_BOX box{0,0,0,side,part.Height(),1};
            list->CopyTextureRegion(&dst,0,0,0,&src,&box);
            move(list,shared,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
        }
        move(list,geometry.Get(),D3D12_RESOURCE_STATE_COPY_DEST,use);
    }
};
// CopyTextureRegion must see both transitions before touching a page.
inline void CopyBarrier(ID3D12GraphicsCommandList* list,ID3D12Resource* object,
                        D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition={object,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    list->ResourceBarrier(1,&barrier);
}
} // namespace crew::extra_instances12::transport
