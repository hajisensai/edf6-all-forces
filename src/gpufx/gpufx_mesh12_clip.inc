    bool SampleImage(Material& input,Stats& s) noexcept {
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> source;
        input.colour->GetResource(&resource);
        MESH12_CHECK(resource.As(&source),"material type");
        D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);
        const auto& srv=input.diffuse;
        if(d.SampleDesc.Count!=1 || d.ArraySize!=1 || d.BindFlags!=D3D11_BIND_SHADER_RESOURCE ||
           (d.MiscFlags&~post12::kSharedFlags) || d.CPUAccessFlags || d.Usage==D3D11_USAGE_DYNAMIC ||
           srv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || srv.Texture2D.MostDetailedMip>=d.MipLevels)
            return Fail(s,"material extent");
        for(std::size_t i=0;i<images.size();++i)if(images[i].original.Get()==source.Get()) {
            input.image=UINT(i);return true;
        }
        Sample entry{};entry.original=source;
        auto& alias=entry.image;
        // Original SRV aliases are strictly read-only. Never repurpose
        // one as a scratch texture. The dispatcher preserves the bytes
        // of all mips, including compressed and sRGB views.
        bool borrowed=post12::BorrowShared(source.Get(),device.Get(),&alias.texture);
        if(!borrowed && d.Usage==D3D11_USAGE_IMMUTABLE) {
            // D3D11_USAGE_IMMUTABLE contents can never change after creation;
            // reuse the DX12 texture uploaded on a prior submit on the same hub.
            ComPtr<ID3D12Resource> cached;
            UINT sz=sizeof(ID3D12Resource*);
            if(SUCCEEDED(source->GetPrivateData(kImmutableTexture12,&sz,cached.GetAddressOf())) &&
               sz==sizeof(ID3D12Resource*) && cached) {
                ComPtr<ID3D12Device> cachedDevice;
                const auto cd=cached->GetDesc();
                if(SUCCEEDED(cached->GetDevice(IID_PPV_ARGS(&cachedDevice))) && cachedDevice.Get()==device.Get() &&
                   cd.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && cd.Width==d.Width && cd.Height==d.Height &&
                   cd.MipLevels==d.MipLevels && cd.Format==d.Format && cd.DepthOrArraySize==1 &&
                   cd.SampleDesc.Count==1) {
                    alias.texture=std::move(cached);
                    borrowed=true;
                }
            }
            if(!borrowed)entry.cacheImmutable=true;
        }
        if(!borrowed) {
            if(!entry.cacheImmutable) {
                for(const auto& slot:slots)for(const auto& old:slot.materials)if(old.transfer && !alias.transfer) {
                    const auto prior=old.texture->GetDesc();
                    if(prior.Width!=d.Width || prior.Height!=d.Height || prior.MipLevels!=d.MipLevels ||
                       prior.Format!=d.Format)continue;
                    bool used=false;
                    for(const auto& activeImage:images)used|=activeImage.image.texture.Get()==old.texture.Get();
                    if(!used)alias=old;
                }
            }
            if(!alias.transfer && BlockTransport(d.Format)!=DXGI_FORMAT_UNKNOWN) {
                if(!BlockLink(d,alias,s))return false;
            } else if(!alias.transfer) {
                d.MiscFlags=post12::kSharedFlags;d.Usage=D3D11_USAGE_DEFAULT;
                const auto hr=host->CreateTexture2D(&d,nullptr,&alias.transfer);
                if(FAILED(hr)) {
                    s.failedFormat=UINT(d.Format);s.failedView=UINT(srv.Format);
                    s.failedWidth=d.Width;s.failedHeight=d.Height;s.failedMips=d.MipLevels;
                    return Fail(s,"material transfer",hr);
                }
                if(!post12::AttachShared(alias.transfer.Get()) ||
                   !post12::BorrowShared(alias.transfer.Get(),device.Get(),&alias.texture))
                    return Fail(s,"material import");
            }
        }
        if(!alias.texture || alias.texture->GetDesc().Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)
            return Fail(s,"material SRV");
        input.image=UINT(images.size());
        try {images.push_back(std::move(entry));}catch(...){return Fail(s,"material list",E_OUTOFMEMORY);}
        return true;
    }
    bool SnapshotMaterial(BatchDraw& draw,Buffers& cb,Stats& s) noexcept {
        const auto& type=draw.pixel;
        if(!type.Clips())return true;
        if(activeClips>=D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE/(painting ? paint::kChannels : 1u))return Fail(s,"sampler capacity");
        draw.material.reset(new(std::nothrow) Material);
        if(!draw.material)return Fail(s,"material state",E_OUTOFMEMORY);
        auto& input=*draw.material;
        auto& frozen=cb.material;
        dc->PSGetShaderResources(type.texture,1,&input.colour);
        dc->PSGetSamplers(0,1,&input.sampler);
        if(!input.colour || !input.sampler)return Fail(s,"material bindings");
        input.colour->GetDesc(&input.diffuse);input.sampler->GetDesc(&input.filter);
        ComPtr<ID3D11Buffer> constantsPS;
        UINT first=0,length=0;
        dc->PSGetConstantBuffers1(2,1,&constantsPS,&first,&length);
        if(!constantsPS || first)return Fail(s,"material CB2");
        D3D11_BUFFER_DESC c{};constantsPS->GetDesc(&c);
        if(c.ByteWidth<type.vectors*16 || c.ByteWidth>65536 || c.ByteWidth/16>length)
            return Fail(s,"material constants");
        if(type.VertexConstants()) {
            ComPtr<ID3D11Buffer> constantsVS;
            dc->VSGetConstantBuffers1(2,1,&constantsVS,&first,&length);
            if(constantsVS.Get()!=constantsPS.Get() || first || c.ByteWidth/16>length)
                return Fail(s,"material UV state");
        }
        if(!Freeze(frozen.constants,frozen.bytes,constantsPS.Get(),c.ByteWidth,s))return false;
        if(type.Structured()) {
            ComPtr<ID3D11ShaderResourceView> mask;
            dc->PSGetShaderResources(painting ? draw.paint->count : 1u,1,&mask);
            if(mask) {
                ComPtr<ID3D11Resource> source;
                ComPtr<ID3D11Buffer> data;
                mask->GetDesc(&input.damage);mask->GetResource(&source);
                MESH12_CHECK(source.As(&data),"damage resource");
                D3D11_BUFFER_DESC b{};data->GetDesc(&b);
                auto& view=input.damage;
                if(view.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX && !view.BufferEx.Flags) {
                    const auto d=view.BufferEx;
                    view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
                    view.Buffer.FirstElement=d.FirstElement;view.Buffer.NumElements=d.NumElements;
                }
                if(view.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER || view.Format!=DXGI_FORMAT_UNKNOWN ||
                   !(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) || b.StructureByteStride!=4 ||
                   !b.ByteWidth || b.ByteWidth%4 || b.ByteWidth>kMaxRows*kPitch ||
                   view.Buffer.FirstElement>=b.ByteWidth/4 || view.Buffer.NumElements>b.ByteWidth/4-view.Buffer.FirstElement)
                    return Fail(s,"damage view");
                if(!frozen.parts || frozen.partBytes!=b.ByteWidth) {
                    frozen.parts.Reset();frozen.partsView.Reset();
                    b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                    b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;b.CPUAccessFlags=0;
                    MESH12_CHECK(host->CreateBuffer(&b,nullptr,&frozen.parts),"damage snapshot");
                    frozen.partBytes=b.ByteWidth;
                }
                crew::coverage::Host11(crew::coverage::HostStage::model,dc).CopyResource(frozen.parts.Get(),data.Get());
                if(!frozen.partsView || std::memcmp(&frozen.partsDesc,&view,sizeof(view))!=0) {
                    frozen.partsView.Reset();
                    MESH12_CHECK(host->CreateShaderResourceView(frozen.parts.Get(),&view,&frozen.partsView),"damage SRV");
                    frozen.partsDesc=view;
                }
                input.parts=frozen.partsView;
            }
        }
        return SampleImage(input,s);
    }
    void WriteMaterial(const BatchDraw& draw,const Material& input,ID3D12GraphicsCommandList* list,
                       D3D12_GPU_VIRTUAL_ADDRESS gpu,D3D12_CPU_DESCRIPTOR_HANDLE cb,
                       D3D12_GPU_DESCRIPTOR_HANDLE table,D3D12_CPU_DESCRIPTOR_HANDLE sampler,
                       D3D12_GPU_DESCRIPTOR_HANDLE sampleTable,UINT increment) noexcept {
        auto* texture=images[input.image].image.texture.Get();
        const auto& tex=input.diffuse.Texture2D;
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Format=input.diffuse.Format;
        view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MostDetailedMip=tex.MostDetailedMip;view.Texture2D.MipLevels=tex.MipLevels;
        for(UINT i=0;i<3;++i) {
            cb.ptr+=increment;
            if(i==1 && draw.pixel.Structured()) {
                D3D12_SHADER_RESOURCE_VIEW_DESC mask{};
                mask.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
                mask.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                mask.Buffer.StructureByteStride=4;
                mask.Buffer.NumElements=input.parts ? input.damage.Buffer.NumElements : 1u;
                mask.Buffer.FirstElement=input.parts ? input.maskOffset/4+input.damage.Buffer.FirstElement : 0;
                device->CreateShaderResourceView(input.parts ? atlas.geometry.Get() : nullptr,&mask,cb);
            } else device->CreateShaderResourceView(texture,&view,cb);
        }
        WriteSampler(input.filter,sampler);
        list->SetGraphicsRootConstantBufferView(2,gpu+input.constantOffset);
        table.ptr+=increment;
        list->SetGraphicsRootDescriptorTable(3,table);
        list->SetGraphicsRootDescriptorTable(4,sampleTable);
    }
    void WriteSampler(const D3D11_SAMPLER_DESC& src,D3D12_CPU_DESCRIPTOR_HANDLE sampler) noexcept {
        D3D12_SAMPLER_DESC dst{};
        dst.Filter=D3D12_FILTER(src.Filter);
        dst.AddressU=D3D12_TEXTURE_ADDRESS_MODE(src.AddressU);
        dst.AddressV=D3D12_TEXTURE_ADDRESS_MODE(src.AddressV);
        dst.AddressW=D3D12_TEXTURE_ADDRESS_MODE(src.AddressW);
        dst.MipLODBias=src.MipLODBias;dst.MaxAnisotropy=src.MaxAnisotropy;
        dst.ComparisonFunc=D3D12_COMPARISON_FUNC(src.ComparisonFunc);
        std::memcpy(dst.BorderColor,src.BorderColor,sizeof(dst.BorderColor));
        dst.MinLOD=src.MinLOD;dst.MaxLOD=src.MaxLOD;
        device->CreateSampler(&dst,sampler);
    }
