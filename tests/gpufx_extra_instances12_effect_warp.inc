// Real Forward_Instancing quad programmes, one tiny offscreen pass.
// All geometry, textures and transforms are synthetic. Original shader
// bytecode comes from the private pipe, never a checked-in byte array.
struct QuadFixture : Fixture {
    ComPtr<ID3D11Buffer> records;
    UINT variant=0;
    bool InitQuad(const Bytes& v,const Bytes& p,UINT mode) {
        CHECK(mode<4);
        variant=mode;
        const auto& profile=effect::profiles[mode];
        CHECK(Stamp(v.data(),v.size())==profile.vs.id.stamp && Stamp(p.data(),p.size())==profile.ps.id.stamp);
        D3D_FEATURE_LEVEL level{};
        HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,
                             D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                             nullptr,0,D3D11_SDK_VERSION,&device,&level,&dc));
        HR(device->CreateVertexShader(v.data(),v.size(),nullptr,&vs));
        HR(device->CreatePixelShader(p.data(),p.size(),nullptr,&ps));
        effect::Tag(vs.Get(),v.data(),v.size());effect::Tag(ps.Get(),p.data(),p.size());
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        const UINT16 indices[]{0,1,2,1,3,2};
        CHECK(Buffer(&index,indices,sizeof indices,D3D11_BIND_INDEX_BUFFER));
        dc->IASetIndexBuffer(index.Get(),DXGI_FORMAT_R16_UINT,0);
        dc->IASetInputLayout(nullptr);
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        float camera[152]{},params[48]{};
        for(UINT r=0;r<8;++r)for(UINT k=0;k<4;++k)camera[r*16+k*5]=1.f;
        camera[34*4+1]=.5f;camera[34*4+2]=1.f;
        camera[35*4]=.5f;camera[35*4+1]=1.f;camera[35*4+2]=0.f;camera[35*4+3]=0.f;
        const UINT interval=1;std::memcpy(params+1,&interval,sizeof(interval));
        for(UINT k=0;k<4;++k)params[4+k*5]=params[20+k*5]=1.f;
        params[9*4+1]=.1f;params[9*4+3]=.01f;
        params[10*4]=params[10*4+1]=params[10*4+2]=params[10*4+3]=1.f;
        params[11*4]=.2f;params[11*4+1]=.5f;
        CHECK(Buffer(&world,camera,sizeof camera,D3D11_BIND_CONSTANT_BUFFER));
        CHECK(Buffer(&mat,params,sizeof params,D3D11_BIND_CONSTANT_BUFFER));
        dc->VSSetConstantBuffers(0,1,world.GetAddressOf());dc->PSSetConstantBuffers(0,1,world.GetAddressOf());
        dc->VSSetConstantBuffers(2,1,mat.GetAddressOf());dc->PSSetConstantBuffers(2,1,mat.GetAddressOf());
        const float corners[][4]={{-1,1,0,0},{1,1,1,0},{-1,-1,0,1},{1,-1,1,1}};
        const float unit[][12]={{-.4f,0,.45f,0,.22f,.32f,1,0,0,0,0,1},{.4f,0,.45f,0,.22f,.32f,1,0,0,0,0,1}};
        const float composite[][16]={{0,0,0,0,0,0,1,1,0,0,1,1,1,.5f,.5f,.75f},
                                     {0,0,0,0,0,0,1,1,0,0,1,1,.5f,1,.5f,.75f}};
        const UINT lookup[]{0x10000,0,0,0};
        for(UINT i=0;i<4;++i) {
            const void* input[]={corners,unit,composite,lookup};
            const UINT bytes[]={sizeof corners,sizeof unit,sizeof composite,sizeof lookup};
            const UINT step=effect::Step(i);
            ComPtr<ID3D11Buffer> b;
            CHECK(Buffer(&b,input[i],bytes[i],D3D11_BIND_SHADER_RESOURCE,step));
            if(i==1)records=b;
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};d.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
            d.Buffer.NumElements=bytes[i]/step;
            ComPtr<ID3D11ShaderResourceView> view;
            HR(device->CreateShaderResourceView(b.Get(),&d,&view));dc->VSSetShaderResources(i,1,view.GetAddressOf());
        }
        D3D11_TEXTURE2D_DESC d{};
        d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        HR(device->CreateTexture2D(&d,nullptr,&out[0]));
        HR(device->CreateRenderTargetView(out[0].Get(),nullptr,&rtv[0]));
        if(profile.soft) {
            ComPtr<ID3D11Texture2D> axes;ComPtr<ID3D11RenderTargetView> target;
            HR(device->CreateTexture2D(&d,nullptr,&axes));HR(device->CreateRenderTargetView(axes.Get(),nullptr,&target));
            constexpr float pos[]{0,0,20,1};dc->ClearRenderTargetView(target.Get(),pos);
            ComPtr<ID3D11ShaderResourceView> view;
            HR(device->CreateShaderResourceView(axes.Get(),nullptr,&view));
            dc->PSSetShaderResources(profile.lit?2:1,1,view.GetAddressOf());
        }
        d.BindFlags=D3D11_BIND_DEPTH_STENCIL;d.Format=DXGI_FORMAT_R32_TYPELESS;
        HR(device->CreateTexture2D(&d,nullptr,&out[7]));
        D3D11_DEPTH_STENCIL_VIEW_DESC z{};z.Format=DXGI_FORMAT_D32_FLOAT;z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        HR(device->CreateDepthStencilView(out[7].Get(),&z,&dsv));
        for(UINT i:{0u,7u}) {
            out[i]->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;
            d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            HR(device->CreateTexture2D(&d,nullptr,&stage[i]));
        }
        dc->OMSetRenderTargets(1,rtv[0].GetAddressOf(),dsv.Get());
        D3D11_DEPTH_STENCIL_DESC dz{};dz.DepthEnable=TRUE;dz.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        dz.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
        ComPtr<ID3D11DepthStencilState> state;
        HR(device->CreateDepthStencilState(&dz,&state));dc->OMSetDepthStencilState(state.Get(),0);
        D3D11_RASTERIZER_DESC raster{};raster.CullMode=D3D11_CULL_NONE;raster.FillMode=D3D11_FILL_SOLID;
        raster.DepthClipEnable=TRUE;raster.ScissorEnable=TRUE;
        ComPtr<ID3D11RasterizerState> rs;HR(device->CreateRasterizerState(&raster,&rs));dc->RSSetState(rs.Get());
        const D3D11_VIEWPORT viewport{0,0,float(width),float(height),0,1};
        dc->RSSetViewports(1,&viewport);const D3D11_RECT rect{2,3,width-2,height-3};dc->RSSetScissorRects(1,&rect);
        D3D11_BLEND_DESC blend{};auto& target=blend.RenderTarget[0];
        target.RenderTargetWriteMask=15;target.BlendEnable=TRUE;
        target.SrcBlend=D3D11_BLEND_SRC_ALPHA;target.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
        target.SrcBlendAlpha=D3D11_BLEND_ONE;target.DestBlendAlpha=D3D11_BLEND_ZERO;
        target.BlendOp=target.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        ComPtr<ID3D11BlendState> bs;HR(device->CreateBlendState(&blend,&bs));dc->OMSetBlendState(bs.Get(),nullptr,UINT_MAX);
        D3D11_SAMPLER_DESC sm{};sm.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sm.MaxLOD=20.f;
        sm.AddressU=sm.AddressV=sm.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        sm.MaxAnisotropy=1;sm.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
        HR(device->CreateSamplerState(&sm,&sampler));dc->PSSetSamplers(0,1,sampler.GetAddressOf());
        d={};d.Width=d.Height=4;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        UINT rgba[16];for(auto& pixel:rgba)pixel=0xff80b1d3u;
        const D3D11_SUBRESOURCE_DATA content{rgba,16,0};
        ComPtr<ID3D11Texture2D> texture;
        HR(device->CreateTexture2D(&d,&content,&texture));HR(device->CreateShaderResourceView(texture.Get(),nullptr,&tex));
        dc->PSSetShaderResources(0,1,tex.GetAddressOf());
        if(profile.lit) {
            CHECK(DebrisLights());
            ID3D11ShaderResourceView* source[6]{};
            dc->PSGetShaderResources(3,6,source);dc->PSSetShaderResources(1,1,source);
            dc->PSSetShaderResources(profile.soft?3:2,5,source+1);
            dc->PSSetSamplers(1,1,sampler.GetAddressOf());
            for(auto* item:source)if(item)item->Release();
        }
        return true;
    }
    void ClearQuad() {
        constexpr float clear[]{.12f,.15f,.18f,.5f};
        dc->ClearRenderTargetView(rtv[0].Get(),clear);
        dc->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1.f,0);
    }
    bool ReadQuad(Bytes& colourBytes,Bytes& depthBytes) {
        for(UINT i:{0u,7u}) {
            auto& bytes=i?depthBytes:colourBytes;
            bytes.clear();dc->CopyResource(stage[i].Get(),out[i].Get());
            D3D11_MAPPED_SUBRESOURCE m{};HR(dc->Map(stage[i].Get(),0,D3D11_MAP_READ,0,&m));
            for(UINT y=0;y<height;++y) {
                const auto* line=static_cast<const BYTE*>(m.pData)+y*m.RowPitch;
                bytes.insert(bytes.end(),line,line+width*(i?4:8));
            }
            dc->Unmap(stage[i].Get(),0);
        }
        return true;
    }
    bool MakeBC3(UINT word,UINT alpha,ID3D11ShaderResourceView** view) {
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=4096;d.MipLevels=13;d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_BC3_UNORM;d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA levels[13]{};
        std::vector<UINT> blocks[13];
        for(UINT i=0;i<13;++i) {
            const UINT n=(std::max)(1u,1024u>>i);
            blocks[i].resize(n*n*4);
            for(UINT j=0;j<n*n;++j){blocks[i][4*j]=alpha*0x101u;blocks[i][4*j+2]=word;}
            levels[i]={blocks[i].data(),n*16,n*n*16};
        }
        ComPtr<ID3D11Texture2D> texture;
        HR(device->CreateTexture2D(&d,levels,&texture));
        HR(device->CreateShaderResourceView(texture.Get(),nullptr,view));
        return true;
    }
    bool Budget() {
        ComPtr<ID3D11ShaderResourceView> A,B;
        // The lit variants have no light here, so their colour is black: only alpha tells the two apart.
        // Each is one flat value: an alpha edge would filter differently on the two APIs and fail the proof.
        CHECK(MakeBC3(0x0000ffe0,255,&A) && MakeBC3(0x0000001f,128,&B));
        Bytes a,b,live,depth;
        const auto bind=[&](ID3D11ShaderResourceView* view) {
            ClearQuad();dc->PSSetShaderResources(0,1,&view);
        };
        bind(A.Get());dc->DrawIndexedInstanced(6,1,0,0,0);CHECK(ReadQuad(a,depth));
        bind(B.Get());dc->DrawIndexedInstanced(6,1,0,0,0);CHECK(ReadQuad(b,depth));
        CHECK(a!=b);
        effect::Pass budgetPass;effect::Result result;
        const auto step=[&](ID3D11ShaderResourceView* view,const Bytes& baseline,bool proof) {
            bind(view);
            CHECK(budgetPass.Take(dc.Get(),6,1,true,result));
            const auto& e=result.packet;const auto& q=result.hdr;
            std::printf("budget step proof=%d qualified=%d published=%d drawn=%u delta=%u missing=%u extra=%u alpha=%u nonfinite=%u status=%s\n",
                        e.proof,e.qualified,e.published,q.drawn,q.different,q.missing,q.extra,q.alpha,q.nonfinite,e.failure?e.failure:"ok");
            CHECK(proof?(e.proof && e.qualified):(e.published && !e.proof));
            CHECK(ReadQuad(live,depth) && live==baseline);
            return true;
        };
        CHECK(step(A.Get(),a,true));
        CHECK(step(B.Get(),b,true));
        CHECK(step(A.Get(),a,true));
        CHECK(step(A.Get(),a,false));
        CHECK(step(B.Get(),b,false));
        bind(tex.Get());
        for(UINT i=0;i<1000;++i) {
            if(budgetPass.TryRetire(dc.Get()))return true;
            Sleep(1);
        }
        return false;
    }
    bool Oversized() {
        const auto& profile=effect::profiles[variant];
        if(!profile.soft)return true;
        const UINT slot=profile.lit?2u:1u;
        ComPtr<ID3D11ShaderResourceView> original;
        dc->PSGetShaderResources(slot,1,&original);
        CHECK(original);
        Bytes baseline,live,depth;
        ClearQuad();dc->DrawIndexedInstanced(6,1,0,0,0);CHECK(ReadQuad(baseline,depth));
        effect::Pass draw;effect::Result result;
        const auto& e=result.packet;
        ClearQuad();CHECK(draw.Take(dc.Get(),6,1,true,result));
        CHECK(e.proof && e.qualified);
        ClearQuad();CHECK(draw.Take(dc.Get(),6,1,true,result));
        CHECK(e.published && !e.proof);
        CHECK(ReadQuad(live,depth) && live==baseline);

        // Fresh BC3 (100712448 bytes) and position (163840000) each fit alone.
        ComPtr<ID3D11ShaderResourceView> large,position;
        CHECK(MakeBC3(0x0000ffe0,255,&large));
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=3200;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> axes;ComPtr<ID3D11RenderTargetView> target;
        HR(device->CreateTexture2D(&d,nullptr,&axes));
        HR(device->CreateRenderTargetView(axes.Get(),nullptr,&target));
        constexpr float pos[]{0,0,20,1};dc->ClearRenderTargetView(target.Get(),pos);
        HR(device->CreateShaderResourceView(axes.Get(),nullptr,&position));
        dc->PSSetShaderResources(0,1,large.GetAddressOf());
        dc->PSSetShaderResources(slot,1,position.GetAddressOf());
        ClearQuad();const bool used=draw.Take(dc.Get(),6,1,true,result);
        dc->PSSetShaderResources(0,1,tex.GetAddressOf());
        dc->PSSetShaderResources(slot,1,original.GetAddressOf());
        std::printf("oversized used=%d qualified=%d submitted=%u status=%s\n",
                    used,e.qualified,e.submitted,e.failure?e.failure:"ok");
        CHECK(!used && !e.qualified && e.submitted==0);
        CHECK(e.failure && std::strcmp(e.failure,"texture allocation budget")==0);

        ClearQuad();CHECK(draw.Take(dc.Get(),6,1,true,result));
        std::printf("oversized restored published=%d proof=%d\n",e.published,e.proof);
        CHECK(e.published && !e.proof);
        CHECK(ReadQuad(live,depth) && live==baseline);
        ClearQuad();
        for(UINT i=0;i<1000;++i) {
            if(draw.TryRetire(dc.Get()))return true;
            Sleep(1);
        }
        return false;
    }
    bool Test() {
        Bytes before,baseline,single,trial,depth,afterZ;
        ClearQuad();CHECK(ReadQuad(before,depth));
        CHECK(Budget());
        CHECK(Oversized());
        dc->DrawIndexedInstanced(6,2,0,0,0);CHECK(ReadQuad(baseline,afterZ) && depth==afterZ && before!=baseline);
        ClearQuad();dc->DrawIndexedInstanced(6,1,0,0,0);CHECK(ReadQuad(single,afterZ) && before!=single && single!=baseline);
        ClearQuad();
        effect::Pass draw;effect::Result result;
        const bool used=draw.Take(dc.Get(),6,2,true,result);
        const auto& e=result.packet;
        std::printf("quad result used=%d consumed=%d profile=%u submitted=%u approved=%d changed=%u drawn=%u "
                    "delta=%u missing=%u extra=%u alpha=%u nonfinite=%u status=%s hr=%08X\n",
                    used,result.consumed,result.profile,e.submitted,e.qualified,result.hdr.changed,result.hdr.drawn,
                    result.hdr.different,result.hdr.missing,result.hdr.extra,result.hdr.alpha,result.hdr.nonfinite,
                    e.failure?e.failure:"ok",UINT(e.hr));
        CHECK(used && e.submitted && e.qualified && result.checked && result.hdr.Accepted() && !e.published);
        CHECK(ReadQuad(trial,afterZ) && trial==baseline && depth==afterZ);
        ClearQuad();CHECK(draw.Take(dc.Get(),6,1,true,result));
        CHECK(result.packet.published && !result.packet.proof && !result.checked && result.packet.submitted==1);
        CHECK(ReadQuad(trial,afterZ) && single==trial && afterZ==depth);
        ClearQuad();CHECK(!draw.Take(dc.Get(),6,3,true,result) && result.packet.failure);
        CHECK(ReadQuad(trial,afterZ) && trial==before && afterZ==depth);
        ClearQuad();CHECK(!draw.Take(dc.Get(),6,1,false,result));
        CHECK(!result.packet.published && !result.consumed && !result.packet.submitted);
        CHECK(ReadQuad(trial,afterZ) && trial==before && afterZ==depth);
        for(UINT i=0;i<1000;++i) {
            if(draw.TryRetire(dc.Get()))return true;
            Sleep(1);
        }
        return false;
    }
};
