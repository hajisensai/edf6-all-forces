// Included in crew::ui12::trails after Move. The immutable BC stream
// crosses as a copy, not as a D3D11 compute pass. Decode all mip levels
// on the same native command list immediately before the first sample.
struct Unpack {
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;

    bool Init(ID3D12Device* device,TrailEvidence& e) noexcept {
        if(pipeline)return true;
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(post12::Runtime12(),"D3D12SerializeRootSignature");
        if(!serialize)return Fail(e,"BC serializer",E_NOINTERFACE);
        Blob shader,bytes;
        if(!Compile(unpack,shader,e))return false;
        constexpr D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
                                                    {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,8,0,0,0}};
        D3D12_ROOT_PARAMETER args[2]{};
        for(UINT i=0;i<2;++i) {
            args[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            args[i].DescriptorTable={1,ranges+i};
        }
        D3D12_ROOT_SIGNATURE_DESC def{};def.NumParameters=2;def.pParameters=args;
        auto hr=serialize(&def,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,nullptr);
        if(FAILED(hr) || FAILED(hr=device->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),
                                                                IID_PPV_ARGS(&root))))return Fail(e,"BC signature",hr);
        D3D12_COMPUTE_PIPELINE_STATE_DESC p{};p.pRootSignature=root.Get();
        p.CS={shader->GetBufferPointer(),shader->GetBufferSize()};
        hr=device->CreateComputePipelineState(&p,IID_PPV_ARGS(&pipeline));
        return SUCCEEDED(hr) || Fail(e,"BC pipeline",hr);
    }
    bool Prepare(ID3D12Device* device,Input& input,TrailEvidence& e) noexcept {
        if(!Init(device,e))return false;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width=input.key.w;d.Height=input.key.h;d.DepthOrArraySize=1;d.MipLevels=UINT16(input.key.mips);
        d.Format=input.key.format;d.SampleDesc.Count=1;
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        auto hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,
                                                 nullptr,IID_PPV_ARGS(&input.compressed));
        if(FAILED(hr))return Fail(e,"private BC texture",hr);
        D3D12_RESOURCE_DESC b{};b.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;b.Height=b.MipLevels=b.DepthOrArraySize=1;
        b.SampleDesc.Count=1;b.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        device->GetCopyableFootprints(&d,0,d.MipLevels,0,input.footprints,nullptr,nullptr,&b.Width);
        if(!b.Width || b.Width>(UINT64(8)<<20))return Fail(e,"BC copy range");
        hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&b,D3D12_RESOURCE_STATE_COMMON,
                                            nullptr,IID_PPV_ARGS(&input.linear));
        if(FAILED(hr))return Fail(e,"BC upload buffer",hr);
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,
                                                 nullptr,IID_PPV_ARGS(&input.expanded));
        if(FAILED(hr))return Fail(e,"BC expansion image",hr);
        const UINT levels=(input.key.mips+7u)&~7u;
        D3D12_DESCRIPTOR_HEAP_DESC views{};views.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        views.NumDescriptors=1+levels;views.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if(FAILED(hr=device->CreateDescriptorHeap(&views,IID_PPV_ARGS(&input.decode))))return Fail(e,"BC views",hr);
        input.pitch=device->GetDescriptorHandleIncrementSize(views.Type);
        auto slot=input.decode->GetCPUDescriptorHandleForHeapStart();
        device->CreateShaderResourceView(input.compressed.Get(),nullptr,slot);
        for(UINT i=0;i<levels;++i) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};u.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;u.Format=d.Format;
            const bool bound=i<input.key.mips;
            u.Texture2D.MipSlice=bound?i:0;
            slot.ptr+=input.pitch;
            device->CreateUnorderedAccessView(bound?input.expanded.Get():nullptr,nullptr,&u,slot);
        }
        return true;
    }
    void Record(ID3D12GraphicsCommandList* list,const Input& src,TrailEvidence& e) const noexcept {
        constexpr auto idle=D3D12_RESOURCE_STATE_COMMON,write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        // Shared multi-mip BC images are unavailable on some adapters.
        // Carry the exact blocks in a uint atlas and restore the original
        // BC footprint, including tail mips smaller than one 4x4 block.
        constexpr auto from=D3D12_RESOURCE_STATE_COPY_SOURCE,to=D3D12_RESOURCE_STATE_COPY_DEST;
        Move(list,src.copy.gpu.Get(),idle,from);
        Move(list,src.linear.Get(),idle,to);
        D3D12_TEXTURE_COPY_LOCATION block{},bytes{};
        block.pResource=src.copy.gpu.Get();block.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        bytes.pResource=src.linear.Get();bytes.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        UINT y=0;
        for(UINT i=0;i<src.key.mips;++i) {
            bytes.PlacedFootprint=src.footprints[i];
            auto& fp=bytes.PlacedFootprint.Footprint;
            fp.Format=src.key.BlockFormat();fp.Width=src.key.Cols(i);fp.Height=src.key.Rows(i);
            const D3D12_BOX region{0,y,0,fp.Width,y+fp.Height,1};
            list->CopyTextureRegion(&bytes,0,0,0,&block,&region);y+=fp.Height;
        }
        Move(list,src.copy.gpu.Get(),from,idle);
        Move(list,src.linear.Get(),to,from);
        Move(list,src.compressed.Get(),idle,to);
        block.pResource=src.compressed.Get();
        for(UINT i=0;i<src.key.mips;++i) {
            block.SubresourceIndex=i;bytes.PlacedFootprint=src.footprints[i];
            list->CopyTextureRegion(&block,0,0,0,&bytes,nullptr);
        }
        Move(list,src.linear.Get(),from,idle);
        Move(list,src.compressed.Get(),to,read);
        Move(list,src.expanded.Get(),idle,write);
        list->SetPipelineState(pipeline.Get());
        list->SetComputeRootSignature(root.Get());
        list->SetDescriptorHeaps(1,src.decode.GetAddressOf());
        const auto start=src.decode->GetGPUDescriptorHandleForHeapStart();
        list->SetComputeRootDescriptorTable(0,start);
        for(UINT i=0;i<src.key.mips;i+=8) {
            auto first=start;first.ptr+=UINT64(i+1)*src.pitch;
            list->SetComputeRootDescriptorTable(1,first);
            list->Dispatch(((std::max)(1u,src.key.w>>i)+7)/8,((std::max)(1u,src.key.h>>i)+7)/8,1);
            ++e.decodeDispatches;e.unpacked+=(std::min)(8u,src.key.mips-i);
        }
        Move(list,src.expanded.Get(),write,idle);
        Move(list,src.compressed.Get(),read,idle);
    }
};
