    bool Planner(BatchEvidence& e) noexcept {
        ms::Blob shader;
        if(!Compile(planShader,"cs_5_0",shader,e) ||
           !Share(commands,planWidth,headerRows+planRows*tiles,DXGI_FORMAT_R32_UINT,
                  D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,e))return false;
        auto hr=host->CreateShaderResourceView(commands.host.Get(),nullptr,&planInput);
        if(FAILED(hr))return Fail(e,"cell view",hr);
        auto slot=textures->GetCPUDescriptorHandleForHeapStart();
        slot.ptr+=(icons+3)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateUnorderedAccessView(commands.gpu.Get(),nullptr,nullptr,slot);
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(post12::Runtime12(),"D3D12SerializeRootSignature");
        if(!serialize)return Fail(e,"planner signature entry");
        D3D12_ROOT_PARAMETER params[4]{};
        for(UINT i=0;i<2;++i) {
            params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
            params[i].Descriptor.ShaderRegister=i;
        }
        params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,0};
        params[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[3].DescriptorTable={1,&range};
        D3D12_ROOT_SIGNATURE_DESC compute{};
        compute.NumParameters=4;compute.pParameters=params;
        ms::Blob rawRoot;
        hr=serialize(&compute,D3D_ROOT_SIGNATURE_VERSION_1,&rawRoot,nullptr);
        if(FAILED(hr) || FAILED(hr=device->CreateRootSignature(0,rawRoot->GetBufferPointer(),
            rawRoot->GetBufferSize(),IID_PPV_ARGS(&computeRoot))))return Fail(e,"planner signature",hr);
        D3D12_COMPUTE_PIPELINE_STATE_DESC code{};code.pRootSignature=computeRoot.Get();
        code.CS={shader->GetBufferPointer(),shader->GetBufferSize()};
        if(FAILED(hr=device->CreateComputePipelineState(&code,IID_PPV_ARGS(&planner))))return Fail(e,"native planner",hr);
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=(headerRows+planRows*tiles)*planBytes;d.Height=d.SampleDesc.Count=1;
        d.MipLevels=d.DepthOrArraySize=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&arguments));
        if(FAILED(hr))return Fail(e,"argument storage",hr);
        D3D12_INDIRECT_ARGUMENT_DESC cellDraw{};
        cellDraw.Type=D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
        D3D12_COMMAND_SIGNATURE_DESC cellDesc{};
        cellDesc.NumArgumentDescs=1;cellDesc.pArgumentDescs=&cellDraw;cellDesc.ByteStride=sizeof(D3D12_DRAW_ARGUMENTS);
        if(FAILED(hr=device->CreateCommandSignature(&cellDesc,nullptr,IID_PPV_ARGS(&cells))))
            return Fail(e,"cell draw signature",hr);
        D3D12_INDIRECT_ARGUMENT_DESC args[5]{};
        for(UINT i=0;i<3;++i) {
            args[i].Type=D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW;
            args[i].ConstantBufferView.RootParameterIndex=i;
        }
        args[3].Type=D3D12_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW;args[3].VertexBuffer.Slot=0;
        args[4].Type=D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
        D3D12_COMMAND_SIGNATURE_DESC signature{};
        signature.NumArgumentDescs=5;signature.pArgumentDescs=args;signature.ByteStride=4*commandWords;
        hr=device->CreateCommandSignature(&signature,root.Get(),IID_PPV_ARGS(&indirect));
        return SUCCEEDED(hr) || Fail(e,"indirect signature",hr);
    }
    bool Counter(Flight& f,BatchEvidence& e) noexcept {
        if(f.counts)return true;
        D3D11_TEXTURE2D_DESC d{};d.Width=4*tiles;d.Height=d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R32_UINT;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        const auto hr=host->CreateTexture2D(&d,nullptr,&f.counts);
        return SUCCEEDED(hr) || Fail(e,"compact count check",hr);
    }
    bool Counts(Flight& f,BatchEvidence& e,bool proofFrame) noexcept {
        if(!f.report)return true;
        D3D11_MAPPED_SUBRESOURCE data{};
        const auto hr=key.dc->Map(f.counts.Get(),0,D3D11_MAP_READ,proofFrame?0:D3D11_MAP_FLAG_DO_NOT_WAIT,&data);
        if(FAILED(hr))return !proofFrame || Fail(e,"argument counts",hr);
        const auto* v=static_cast<const UINT*>(data.pData);
        UINT count=0,occupied=0,uncertain=0;
        bool ok=v!=nullptr;
        for(UINT i=0;ok && i<tiles;++i) {
            count+=v[i*4];occupied+=v[i*4+1];uncertain+=v[i*4+2];
            ok=v[i*4]<=f.report && v[i*4+3]==f.report;
        }
        key.dc->Unmap(f.counts.Get(),0);
        const UINT grid=((key.width+15)/16)*((key.height+15)/16);
        if(!ok || count<f.report || count>f.report*tiles || occupied>grid || uncertain>count)
            return Fail(e,"incomplete argument counts",E_FAIL);
        if(proofFrame) {
            e.proofDraws=count;e.proofCells=occupied;e.proofFull=grid;
        } else {
            ++e.countedBatches;e.countedInputs+=f.report;e.countedDraws+=count;
            e.dirty+=occupied;e.full+=grid;e.uncertain+=uncertain;
        }
        f.report=0;
        return true;
    }
    static void Transition(ID3D12GraphicsCommandList* list,ID3D12Resource* r,D3D12_RESOURCE_STATES before,
                           D3D12_RESOURCE_STATES after) noexcept {
        D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
        list->ResourceBarrier(1,&b);
    }
    bool Prefix(Flight& f,BatchEvidence& e) noexcept {
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        constexpr auto idle=D3D12_RESOURCE_STATE_COMMON,copy=D3D12_RESOURCE_STATE_COPY_SOURCE,
                       unordered=D3D12_RESOURCE_STATE_UNORDERED_ACCESS,write=D3D12_RESOURCE_STATE_COPY_DEST,
                       read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if(!f.parameters) {
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_UPLOAD;
            heap.CreationNodeMask=heap.VisibleNodeMask=1;
            D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
            d.Width=256+sizeof(ranges);d.Height=d.DepthOrArraySize=d.MipLevels=1;
            d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            const auto hr=device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,
                D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&f.parameters));
            if(FAILED(hr))return Fail(e,"planning parameters",hr);
        }
        HRESULT hr;
        if(f.prefix)hr=f.prefix->Reset(f.allocator.Get(),planner.Get());
        else hr=device->CreateCommandList(0,type,f.allocator.Get(),planner.Get(),IID_PPV_ARGS(&f.prefix));
        if(FAILED(hr))return Fail(e,"planner list",hr);
        auto* list=f.prefix.Get();
        atlas.current=atlas.capacity;
        atlas.Import(list,read,Transition);
        Transition(list,commands.gpu.Get(),idle,unordered);
        auto view=textures->GetGPUDescriptorHandleForHeapStart();
        view.ptr+=UINT64(icons+3)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        list->SetDescriptorHeaps(1,textures.GetAddressOf());list->SetComputeRootSignature(computeRoot.Get());
        list->SetComputeRootConstantBufferView(0,f.parameters->GetGPUVirtualAddress());
        list->SetComputeRootConstantBufferView(1,f.parameters->GetGPUVirtualAddress()+256);
        list->SetComputeRootShaderResourceView(2,native->GetGPUVirtualAddress());
        list->SetComputeRootDescriptorTable(3,view);list->Dispatch(tiles,1,1);
        Transition(list,native.Get(),read,idle);
        Transition(list,commands.gpu.Get(),unordered,copy);
        Transition(list,arguments.Get(),idle,write);
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};
        src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;src.pResource=commands.gpu.Get();
        dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.pResource=arguments.Get();
        dst.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,planWidth,headerRows+planRows*tiles,1,planBytes};
        list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        Transition(list,commands.gpu.Get(),copy,idle);
        Transition(list,arguments.Get(),write,idle);
        hr=list->Close();return SUCCEEDED(hr) || Fail(e,"close planner",hr);
    }
    bool Submit(ID3D12GraphicsCommandList* list,Flight& f,BatchEvidence& e,bool prefix) noexcept {
        auto* dc=key.dc.Get();
        const auto next=sequence+1;
        auto hr=crew::coverage::Host11(crew::coverage::HostStage::hud,dc).Signal(ready.alias.Get(),next);
        if(FAILED(hr))return Fail(e,"11 signal",hr);
        crew::coverage::Host11(crew::coverage::HostStage::hud,dc).Flush();if(FAILED(hr=queue->Wait(ready.fence.Get(),next)))return Fail(e,"12 wait",hr);
        ID3D12CommandList* entry=list;queue->ExecuteCommandLists(1,&entry);
        retirement.unconfirmed=true;
        if(prefix)++e.plans;
        else {++e.lists;e.indirect+=radar?used:1;e.bridge12+=2;}
        if(FAILED(hr=queue->Signal(done.fence.Get(),next))) {
            ready.DrainAfterSignalError(device.Get(),queue.Get(),next);
            retirement.unconfirmed=ready.fence->GetCompletedValue()<next+1;
            return Fail(e,"12 signal",hr);
        }
        sequence=f.sequence=next;retirement.unconfirmed=false;
        hr=done.Wait(device.Get(),dc,next);
        return SUCCEEDED(hr) || Fail(e,"11 wait",hr);
    }
    bool Build(Flight& f,BatchEvidence& e,bool track) noexcept {
        struct Parameters {
            UINT w,h,count,kind;
            UINT64 address,unused;
            float viewport[4];
            D3D11_RECT clip;
        };
        static_assert(sizeof(Parameters)==64);
        const auto& v=key.vp;
        const Parameters params{key.width,key.height,used,radar?1u:IsText(kind)?2u:0u,native->GetGPUVirtualAddress(),0,
                                {v.TopLeftX,v.TopLeftY,v.Width,v.Height},key.clip};
        // Each flight owns its own constant upload. The render thread
        // has already observed its final native completion before reuse.
        void* data=nullptr;const D3D12_RANGE empty{};
        const auto hr=f.parameters->Map(0,&empty,&data);
        if(FAILED(hr))return Fail(e,"planner upload",hr);
        std::memcpy(data,&params,sizeof(params));
        if(IsText(kind))std::memcpy(static_cast<BYTE*>(data)+256,ranges,sizeof(ranges));
        const D3D12_RANGE written{0,IsText(kind)?256+sizeof(ranges):sizeof(params)};
        f.parameters->Unmap(0,&written);
        auto* dc=key.dc.Get();
        // Text includes its vertex arena after the 64 fixed constant rows.
        // The GPU always receives the complete last partially filled tile.
        const UINT bytes=IsText(kind)?textStart+letters*28:used*pitch;
        atlas.current=pages::Layout(bytes);e.streamTiles=atlas.current.tiles;
        atlas.Upload(dc);
        f.report=0;
        if(!Submit(f.prefix.Get(),f,e,true))return false;
        // One tile of the existing scratch pool now serves as read-only
        // command transport. The first 3 rows contain all argument records.
        const D3D11_BOX header{0,0,0,planWidth,headerRows,1};
        crew::coverage::Host11(crew::coverage::HostStage::hud,dc).CopySubresourceRegion(atlas.tiled.Get(),0,0,0,0,commands.host.Get(),0,&header);
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE one{1,FALSE,0,0,0};
        crew::coverage::Host11(crew::coverage::HostStage::hud,dc).CopyTiles(atlas.tiled.Get(),&origin,&one,args11.Get(),0,
                      D3D11_TILE_COPY_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
        if(track) {
            const D3D11_BOX box{0,0,0,4*tiles,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::hud,dc).CopySubresourceRegion(f.counts.Get(),0,0,0,0,commands.host.Get(),0,&box);
            f.report=used;
        }
        return true;
    }
