    bool InitOutputs(Stats& s) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;d.NumDescriptors=7*UINT(slots.size());
        MESH12_CHECK(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&rtHeap)),"colour heap");
        auto current=rtHeap->GetCPUDescriptorHandleForHeapStart();
        for(auto& slot:slots)for(auto& handle:slot.rt.views) {
            handle=current;current.ptr+=device->GetDescriptorHandleIncrementSize(d.Type);
        }
        return true;
    }
    bool ColourStateOf(BatchDraw& d,ID3D11BlendState* blend,const D3D11_BLEND_DESC& desc,UINT mask,
                       const FLOAT* factors,Stats& s) noexcept {
        auto& out=*d.paint;
        out.blend=blend;out.state.blend=desc;out.state.samples=mask;
        std::memcpy(out.factors,factors,sizeof(out.factors));
        if(!blend) {
            auto& r=out.state.blend.RenderTarget[0];
            r.RenderTargetWriteMask=15;r.SrcBlend=r.SrcBlendAlpha=D3D11_BLEND_ONE;
            r.DestBlend=r.DestBlendAlpha=D3D11_BLEND_ZERO;r.BlendOp=r.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        } else {
            ComPtr<ID3D11BlendState1> advanced;
            if(SUCCEEDED(blend->QueryInterface(IID_PPV_ARGS(&advanced)))) {
                D3D11_BLEND_DESC1 b{};advanced->GetDesc1(&b);
                for(const auto& rt:b.RenderTarget)if(rt.LogicOpEnable)return Fail(s,"logic operation");
            }
        }
        ComPtr<ID3D11UnorderedAccessView> uav;
        dc->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,7,1,&uav);
        if(uav)return Fail(s,"pixel UAV");
        return true;
    }
    void ColourPSO(D3D12_GRAPHICS_PIPELINE_STATE_DESC& d,const ColourState& state) noexcept {
        d.NumRenderTargets=7;d.SampleMask=state.samples;
        d.BlendState.IndependentBlendEnable=TRUE;
        for(UINT i=0;i<7;++i) {
            d.RTVFormats[i]=kTargets[i];
            const auto& a=state.blend.RenderTarget[state.blend.IndependentBlendEnable ? i : 0];
            auto& b=d.BlendState.RenderTarget[i];
            b.BlendEnable=a.BlendEnable;b.RenderTargetWriteMask=a.RenderTargetWriteMask;
            b.SrcBlend=D3D12_BLEND(a.SrcBlend);b.DestBlend=D3D12_BLEND(a.DestBlend);
            b.SrcBlendAlpha=D3D12_BLEND(a.SrcBlendAlpha);b.DestBlendAlpha=D3D12_BLEND(a.DestBlendAlpha);
            b.BlendOp=D3D12_BLEND_OP(a.BlendOp);b.BlendOpAlpha=D3D12_BLEND_OP(a.BlendOpAlpha);
        }
    }
    bool DestinationsOf(ID3D11RenderTargetView* const* rt,Stats& s) noexcept {
        if(rt[7] || target.slice)return Fail(s,"colour attachment count");
        if(destinations.bound) {
            for(UINT i=0;i<7;++i)if(destinations.views[i].Get()!=rt[i])return Fail(s,"colour attachment changed");
            return true;
        }
        destinations.width=target.width;destinations.height=target.height;
        if(!proof && (target.width!=approvedWidth || target.height!=approvedHeight)) {
            s.rebind="viewport";return Fail(s,"colour viewport changed");
        }
        for(UINT i=0;i<7;++i) {
            if(!rt[i])return Fail(s,"missing colour attachment");
            D3D11_RENDER_TARGET_VIEW_DESC view{};rt[i]->GetDesc(&view);
            ComPtr<ID3D11Resource> surface;rt[i]->GetResource(&surface);
            auto& colour=destinations.real[i];
            MESH12_CHECK(surface.As(&colour),"colour target texture");
            D3D11_TEXTURE2D_DESC d{};colour->GetDesc(&d);
            if(view.Format!=kTargets[i] || view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || view.Texture2D.MipSlice ||
               d.Format!=view.Format || d.Width!=target.width || d.Height!=target.height || d.MipLevels!=1 ||
               d.ArraySize!=1 || d.SampleDesc.Count!=1 || d.SampleDesc.Quality ||
               d.Usage!=D3D11_USAGE_DEFAULT || d.CPUAccessFlags ||
               d.BindFlags!=(D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE) ||
               (d.MiscFlags&~post12::kSharedFlags))return Fail(s,"colour layout");
            for(UINT j=0;j<i;++j)if(destinations.real[j].Get()==colour.Get())return Fail(s,"aliased colour targets");
            destinations.views[i]=rt[i];
            auto* selected=colour.Get();
            if(proof) {
                d.MiscFlags=post12::kSharedFlags;
                MESH12_CHECK(host->CreateTexture2D(&d,nullptr,&destinations.candidate[i]),"proof colour");
                selected=destinations.candidate[i].Get();
                if(!post12::AttachShared(selected))return Fail(s,"proof colour alias");
                if(!i) {
                    d.MiscFlags=0;
                    MESH12_CHECK(host->CreateTexture2D(&d,nullptr,&destinations.before),"prior colour");
                    if(splitAfter) {
                        d.BindFlags=0;
                        MESH12_CHECK(host->CreateTexture2D(&d,nullptr,&destinations.middle),"model checkpoint");
                    }
                }
            }
            if(!post12::BorrowShared(selected,device.Get(),&destinations.output[i]))return Fail(s,"no shared colour");
            const auto gpu=destinations.output[i]->GetDesc();
            if(gpu.Format!=d.Format || gpu.Width!=d.Width || gpu.Height!=d.Height || gpu.DepthOrArraySize!=1 ||
               gpu.MipLevels!=1 || gpu.SampleDesc.Count!=1 || !(gpu.Flags&D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET))
                return Fail(s,"imported colour shape");
        }
        if(proof) {
            Scope scope(dc.Get(),isolated.Get());
            for(UINT i=0;i<7;++i)crew::coverage::Host11(crew::coverage::HostStage::model,dc).CopyResource(destinations.candidate[i].Get(),destinations.real[i].Get());
            crew::coverage::Host11(crew::coverage::HostStage::model,dc).CopyResource(destinations.before.Get(),destinations.real[0].Get());
        }
        destinations.bound=true;return true;
    }
    bool CaptureColours(BatchDraw& d,Stats& s) noexcept {
        for(UINT i=1;i<d.paint->count;++i) {
            auto& m=d.paint->channels[i-1];
            dc->PSGetShaderResources(i,1,&m.colour);dc->PSGetSamplers(i,1,&m.sampler);
            if(!m.colour || !m.sampler)return Fail(s,"unbound model channel");
            m.colour->GetDesc(&m.diffuse);m.sampler->GetDesc(&m.filter);
            if(!SampleImage(m,s))return false;
        }
        return true;
    }
    bool Approve(Stats& s) noexcept {
        if(!s.Exact() || !s.colourBytes || !s.colourChanges ||
           s.colourBytes!=UINT64(target.width)*target.height*36)return false;
        try {approval.resize(draws.size());}catch(...){return Fail(s,"qualification memory",E_OUTOFMEMORY);}
        for(std::size_t i=0;i<draws.size();++i)approval[i].Save(draws[i],constants[i]);
        approvedWidth=target.width;approvedHeight=target.height;
        s.qualified=true;
        return true;
    }
    bool CompareColours(Stats& s) noexcept {
        s.split=splitAfter;s.checkpoint=destinations.sampled;
        if(splitAfter && (!s.checkpoint || !destinations.middle || splitAfter>=s.draws))
            return Fail(s,"missing model checkpoint");
        for(UINT i=0;i<7;++i) {
            D3D11_TEXTURE2D_DESC d{};destinations.real[i]->GetDesc(&d);
            d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            // RT0 alone also needs its original contents and the optional
            // model boundary. No full-frame CPU allocation is needed.
            d.Height=(std::min)(d.Height,UINT(512));
            ComPtr<ID3D11Texture2D> copies[4];
            const UINT count=i ? 2u : (s.checkpoint ? 4u : 3u);
            for(UINT j=0;j<count;++j)MESH12_CHECK(host->CreateTexture2D(&d,nullptr,&copies[j]),"colour readback");
            ID3D11Texture2D* inputs[]{destinations.real[i].Get(),destinations.candidate[i].Get(),
                                      destinations.before.Get(),destinations.middle.Get()};
            const UINT bytes=kTargetBytes[i]*d.Width;
            for(UINT top=0;top<target.height;top+=d.Height) {
                const UINT rows=(std::min)(d.Height,target.height-top);
                const D3D11_BOX area{0,top,0,d.Width,top+rows,1};
                for(UINT j=0;j<count;++j)crew::coverage::Host11(crew::coverage::HostStage::model,dc).CopySubresourceRegion(copies[j].Get(),0,0,0,0,inputs[j],0,&area);
                D3D11_MAPPED_SUBRESOURCE maps[4]{};
                for(UINT j=0;j<count;++j) {
                    const auto hr=dc->Map(copies[j].Get(),0,D3D11_MAP_READ,0,&maps[j]);
                    if(FAILED(hr)) {
                        for(UINT k=0;k<j;++k)dc->Unmap(copies[k].Get(),0);
                        return Fail(s,"colour mapping",hr);
                    }
                }
                for(UINT y=0;y<rows;++y) {
                    const auto row=[&](UINT j) {
                        return static_cast<const unsigned char*>(maps[j].pData)+std::size_t(y)*maps[j].RowPitch;
                    };
                    const auto* a=row(0);const auto* b=row(1);
                    if(std::memcmp(a,b,bytes)) {
                        s.colourMask|=1u<<i;
                        for(UINT x=0;x<bytes;++x)if(a[x]!=b[x]) {
                            if(!s.colourDifferent){s.colourX=x/kTargetBytes[i];s.colourY=top+y;s.colourSlot=i;}
                            ++s.colourDifferent;
                        }
                    }
                    if(!i && std::memcmp(a,row(2),bytes)) {
                        const auto* old=row(2);
                        const auto* mid=s.checkpoint ? row(3) : old;
                        for(UINT x=0;x<bytes;x+=4) {
                            UINT prior,current,checkpoint;
                            std::memcpy(&prior,old+x,4);std::memcpy(&current,a+x,4);
                            std::memcpy(&checkpoint,mid+x,4);
                            s.PrimaryPixel(prior,checkpoint,current);
                        }
                    }
                    s.colourBytes+=bytes;
                }
                for(UINT j=0;j<count;++j)dc->Unmap(copies[j].Get(),0);
            }
        }
        return true;
    }
    void WriteColours(const BatchDraw& draw,ID3D12GraphicsCommandList* list,
                      D3D12_GPU_VIRTUAL_ADDRESS gpu,D3D12_CPU_DESCRIPTOR_HANDLE cb,
                      D3D12_GPU_DESCRIPTOR_HANDLE table,D3D12_CPU_DESCRIPTOR_HANDLE sampler,
                      D3D12_GPU_DESCRIPTOR_HANDLE sampleTable,UINT increment,UINT sampleIncrement) noexcept {
        const auto count=draw.paint->count;
        auto& first=*draw.material;
        for(UINT i=0;i<paint::kChannels;++i) {
            cb.ptr+=increment;
            const auto& m=Channel(draw,i<count ? i : 0);
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            if(i==count && draw.pixel.Structured()) {
                view.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
                view.Buffer.StructureByteStride=4;
                view.Buffer.NumElements=first.parts ? first.damage.Buffer.NumElements : 1u;
                view.Buffer.FirstElement=first.parts ? first.maskOffset/4+first.damage.Buffer.FirstElement : 0;
                device->CreateShaderResourceView(first.parts ? atlas.geometry.Get() : nullptr,&view,cb);
            } else {
                const auto& tex=m.diffuse.Texture2D;
                view.Format=m.diffuse.Format;view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
                view.Texture2D.MostDetailedMip=tex.MostDetailedMip;view.Texture2D.MipLevels=tex.MipLevels;
                device->CreateShaderResourceView(images[m.image].image.texture.Get(),&view,cb);
            }
            WriteSampler(m.filter,sampler);sampler.ptr+=sampleIncrement;
        }
        list->SetGraphicsRootConstantBufferView(2,gpu+first.constantOffset);
        table.ptr+=increment;
        list->SetGraphicsRootDescriptorTable(3,table);list->SetGraphicsRootDescriptorTable(4,sampleTable);
        list->OMSetBlendFactor(draw.paint->factors);
    }
