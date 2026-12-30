// Included in crew::ui12::trails. Interop carries only copies. One
// 128-texel-wide vertical stack preserves linear 64 KiB tile order on
// both APIs. The proof shader can inspect the result but never prepares
// input values. Keep the tile pool and the original render state apart.
struct Transfers {
    ComPtr<ID3D11Buffer> pool,linear;
    Texture tiles;
    Bridge shared;
    Resource packed;
    bool Init(ID3D11Device5* host,ID3D11DeviceContext4* dc,ID3D12Device* device,TrailEvidence& e) noexcept {
        constexpr UINT count=Inputs::tiles,width=Inputs::side,height=width*count;
        constexpr UINT bytes=Inputs::tile*count;
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 opts{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fmt{DXGI_FORMAT_R32_UINT,0};
        if(FAILED(host->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&opts,sizeof opts)) ||
           FAILED(host->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&fmt,sizeof fmt)) ||
           opts.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 || !(fmt.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))
            return Fail(e,"strip transport unsupported",DXGI_ERROR_UNSUPPORTED);
        D3D11_BUFFER_DESC b{};b.ByteWidth=bytes;b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        HRESULT hr;
        if(FAILED(hr=host->CreateBuffer(&b,nullptr,&pool)))return Fail(e,"strip pool",hr);
        b.MiscFlags=0;
        if(FAILED(hr=host->CreateBuffer(&b,nullptr,&linear)))return Fail(e,"strip linear",hr);
        D3D11_TEXTURE2D_DESC d{};d.Format=DXGI_FORMAT_R32_UINT;d.Width=width;d.Height=height;
        d.ArraySize=d.SampleDesc.Count=d.MipLevels=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags=D3D11_RESOURCE_MISC_TILED;
        if(FAILED(hr=host->CreateTexture2D(&d,nullptr,&tiles)))return Fail(e,"strip tiles",hr);
        D3D11_PACKED_MIP_DESC packedMips{};D3D11_TILE_SHAPE shape{};D3D11_SUBRESOURCE_TILING sub{};
        UINT n=1,total=0;
        host->GetResourceTiling(tiles.Get(),&total,&packedMips,&shape,&n,0,&sub);
        if(total!=count || n!=1 || packedMips.NumPackedMips || shape.WidthInTexels!=width ||
           shape.HeightInTexels!=width || shape.DepthInTexels!=1 || sub.WidthInTiles!=1 ||
           sub.HeightInTiles!=count || sub.DepthInTiles!=1 || sub.StartTileIndexInOverallResource)
            return Fail(e,"strip swizzle");
        d.MiscFlags=post12::kSharedFlags;
        if(FAILED(hr=host->CreateTexture2D(&d,nullptr,&shared.host)) ||
           !post12::AttachShared(shared.host.Get()) ||
           !post12::BorrowShared(shared.host.Get(),device,&shared.gpu))
            return Fail(e,"strip transfer",FAILED(hr)?hr:E_NOINTERFACE);
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC buffer{};buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width=bytes;buffer.Height=buffer.DepthOrArraySize=buffer.MipLevels=1;
        buffer.SampleDesc.Count=1;buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if(FAILED(hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,
              D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&packed))))return Fail(e,"strip constants",hr);
        D3D11_TILED_RESOURCE_COORDINATE origin{};
        D3D11_TILE_REGION_SIZE size{count,FALSE,0,0,0};
        const UINT first=0;
        if(FAILED(hr=dc->UpdateTileMappings(tiles.Get(),1,&origin,&size,pool.Get(),1,nullptr,&first,&count,0)))
            return Fail(e,"strip map",hr);
        return true;
    }
    void Upload(ID3D11DeviceContext4* dc,const Draw& c,TrailEvidence& e) const noexcept {
        const auto copy=[&](const Inputs::Span& part,UINT dst,ID3D11Buffer* source) {
            if(!part.bytes)return;
            const D3D11_BOX box{part.src,0,0,part.src+part.bytes,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopySubresourceRegion(linear.Get(),0,dst,0,0,source,0,&box);
            ++e.copies11;
        };
        for(UINT i=0;i<6;++i)copy(c.input.cb[i],Inputs::constant[i],c.cb[i].Get());
        for(UINT i=0;i<4;++i)copy(c.input.buffer[i],Inputs::storage[i],c.lights[i].Get());
        const UINT count=c.input.Tiles();
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE area{count,FALSE,0,0,0};
        crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopyTiles(tiles.Get(),&origin,&area,linear.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
        const D3D11_BOX region{0,0,0,Inputs::side,Inputs::side*count,1};
        crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopySubresourceRegion(shared.host.Get(),0,0,0,0,tiles.Get(),0,&region);
        e.copies11+=2;e.packed=true;e.packedBytes=c.input.used;
    }
    void Copy(ID3D12GraphicsCommandList* list,const Inputs& input) const noexcept {
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};
        src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;src.pResource=shared.gpu.Get();
        dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.pResource=packed.Get();
        dst.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,Inputs::side,Inputs::side*input.Tiles(),1,Inputs::side*4};
        const D3D12_BOX area{0,0,0,Inputs::side,Inputs::side*input.Tiles(),1};
        list->CopyTextureRegion(&dst,0,0,0,&src,&area);
    }
};
