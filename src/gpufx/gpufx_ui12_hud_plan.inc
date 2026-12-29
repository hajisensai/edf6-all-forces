    bool Planner(BatchEvidence& e) noexcept {
        ms::Blob shader;
        if(!Compile(planShader,"cs_5_0",shader,e) ||
           !Share(commands,planWidth,1+planRows*tiles,DXGI_FORMAT_R32_UINT,
                  D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,e))return false;
        D3D11_BUFFER_DESC b{};b.ByteWidth=64;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        auto hr=host->CreateBuffer(&b,nullptr,&dimensions);
        if(FAILED(hr) || FAILED(hr=host->CreateComputeShader(shader->GetBufferPointer(),shader->GetBufferSize(),nullptr,&planner)) ||
           FAILED(hr=host->CreateShaderResourceView(commands.host.Get(),nullptr,&planInput)) ||
           FAILED(hr=host->CreateUnorderedAccessView(commands.host.Get(),nullptr,&planOutput)))return Fail(e,"binning",hr);
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=(1+planRows*tiles)*planBytes;d.Height=d.SampleDesc.Count=1;
        d.MipLevels=d.DepthOrArraySize=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&arguments));
        if(FAILED(hr))return Fail(e,"argument storage",hr);
        b.ByteWidth=sizeof(ranges);
        hr=host->CreateBuffer(&b,nullptr,&textData);
        if(FAILED(hr))return Fail(e,"glyph range storage",hr);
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
    void Build(Flight& f,BatchEvidence& e,bool track) noexcept {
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
        auto* dc=key.dc.Get();
        dc->UpdateSubresource(dimensions.Get(),0,nullptr,&params,0,0);
        if(IsText(kind))dc->UpdateSubresource(textData.Get(),0,nullptr,ranges,0,0);
        dc->CSSetConstantBuffers(1,1,textData.GetAddressOf());
        dc->CSSetShader(planner.Get(),nullptr,0);dc->CSSetConstantBuffers(0,1,dimensions.GetAddressOf());
        dc->CSSetShaderResources(0,1,raw.GetAddressOf());dc->CSSetUnorderedAccessViews(0,1,planOutput.GetAddressOf(),nullptr);
        dc->Dispatch(tiles,1,1);++e.bridge11;dc->ClearState();
        f.report=0;
        if(track) {
            const D3D11_BOX box{0,0,0,4*tiles,1,1};
            dc->CopySubresourceRegion(f.counts.Get(),0,0,0,0,commands.host.Get(),0,&box);
            f.report=used;
        }
    }
