    // BC5 is not an NT-shareable D3D11 texture format. Preserve its
    // exact 128-bit blocks. D3D11's block-compatible copy stores one
    // UINT4 texel per BC5 block. A D3D12 buffer with matching placed
    // footprints restores the original compressed mip chain. No
    // filtering, decompression, CPU readback or shader substitution.
    bool BlockLink(const D3D11_TEXTURE2D_DESC& d,Sampled& link,Stats& s) noexcept {
        D3D11_TEXTURE2D_DESC block{};
        block.Width=(d.Width+3)/4;block.MipLevels=block.ArraySize=1;
        block.SampleDesc.Count=1;block.Format=DXGI_FORMAT_R32G32B32A32_UINT;
        block.BindFlags=D3D11_BIND_SHADER_RESOURCE;block.MiscFlags=post12::kSharedFlags;
        for(UINT i=0;i<d.MipLevels;++i)block.Height+=BlockCount(d.Height,i);
        MESH12_CHECK(host->CreateTexture2D(&block,nullptr,&link.transfer),"BC5 transfer");
        if(!post12::AttachShared(link.transfer.Get()) ||
           !post12::BorrowShared(link.transfer.Get(),device.Get(),&link.blocks))
            return Fail(s,"BC5 import");
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC native{};
        native.Width=d.Width;native.Height=d.Height;native.DepthOrArraySize=1;
        native.MipLevels=UINT16(d.MipLevels);native.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        native.Format=d.Format;native.SampleDesc.Count=1;
        MESH12_CHECK(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&native,D3D12_RESOURCE_STATE_COMMON,
                     nullptr,IID_PPV_ARGS(&link.texture)),"BC5 destination");
        UINT64 bytes=0;
        device->GetCopyableFootprints(&native,0,d.MipLevels,0,nullptr,nullptr,nullptr,&bytes);
        if(!bytes || bytes==UINT64_MAX)return Fail(s,"BC5 footprints");
        D3D12_RESOURCE_DESC b{};
        b.Width=bytes;b.Height=b.SampleDesc.Count=1;b.DepthOrArraySize=b.MipLevels=1;
        b.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;b.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        MESH12_CHECK(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&b,D3D12_RESOURCE_STATE_COMMON,
                     nullptr,IID_PPV_ARGS(&link.linear)),"BC5 byte buffer");
        return true;
    }
    static UINT BlockCount(UINT size,UINT mip) noexcept {
        return (std::max)(1u,((size>>mip)+3)/4);
    }
    void CopySample(const Sample& item) noexcept {
        const auto& link=item.image;
        if(!link.transfer)return;
        if(!link.blocks){dc->CopyResource(link.transfer.Get(),item.original.Get());return;}
        D3D11_TEXTURE2D_DESC d{};item.original->GetDesc(&d);
        UINT top=0;
        for(UINT mip=0;mip<d.MipLevels;++mip) {
            dc->CopySubresourceRegion(link.transfer.Get(),0,0,top,0,item.original.Get(),mip,nullptr);
            top+=BlockCount(d.Height,mip);
        }
    }
    template<class Barrier>
    void SampleBarrier(ID3D12GraphicsCommandList* list,const Sampled& link,Barrier& barrier) noexcept {
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,src=D3D12_RESOURCE_STATE_COPY_SOURCE;
        constexpr auto dst=D3D12_RESOURCE_STATE_COPY_DEST,read=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        if(!link.blocks){barrier(link.texture.Get(),common,read);return;}
        const auto d=link.texture->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout[D3D12_REQ_MIP_LEVELS]{};
        device->GetCopyableFootprints(&d,0,d.MipLevels,0,layout,nullptr,nullptr,nullptr);
        barrier(link.blocks.Get(),common,src);barrier(link.linear.Get(),common,dst);
        D3D12_TEXTURE_COPY_LOCATION texture{},buffer{};
        texture.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;texture.pResource=link.blocks.Get();
        buffer.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;buffer.pResource=link.linear.Get();
        UINT top=0;
        for(UINT mip=0;mip<d.MipLevels;++mip) {
            const UINT w=BlockCount(UINT(d.Width),mip),h=BlockCount(d.Height,mip);
            buffer.PlacedFootprint=layout[mip];
            buffer.PlacedFootprint.Footprint.Format=DXGI_FORMAT_R32G32B32A32_UINT;
            buffer.PlacedFootprint.Footprint.Width=w;buffer.PlacedFootprint.Footprint.Height=h;
            const D3D12_BOX region{0,top,0,w,top+h,1};
            list->CopyTextureRegion(&buffer,0,0,0,&texture,&region);top+=h;
        }
        barrier(link.blocks.Get(),src,common);barrier(link.linear.Get(),dst,src);
        barrier(link.texture.Get(),common,dst);texture.pResource=link.texture.Get();
        for(UINT mip=0;mip<d.MipLevels;++mip) {
            texture.SubresourceIndex=mip;buffer.PlacedFootprint=layout[mip];
            list->CopyTextureRegion(&texture,0,0,0,&buffer,nullptr);
        }
        barrier(link.texture.Get(),dst,read);barrier(link.linear.Get(),src,common);
    }
