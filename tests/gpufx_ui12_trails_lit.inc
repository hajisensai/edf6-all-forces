// Exercise both stock lighting variants with a real 52-byte stream, a
// nonzero shadow-array base and all four structured views starting at row 1.
// No render device is created by the CPU --contracts entry.
struct LitFixture {
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> ia;
    ComPtr<ID3D11ShaderResourceView> srv[5];
    Texture shadow;
    Buffer c2,c3,lists[4];
    Pair shaders{};
    bool vertex=false;

    bool Init(Fixture& f,const Material& m,unsigned index) {
        const auto& mat=crew::lit12::profiles[index];
        vertex=mat.vertexLights;
        const auto* p=reinterpret_cast<const BYTE*>(m.image);
        CHECK(Stamp(p+mat.vs.rva,mat.vs.size)==mat.vs.hash && Stamp(p+mat.ps.rva,mat.ps.size)==mat.ps.hash);
        shaders={{p+mat.vs.rva,mat.vs.size},{p+mat.ps.rva,mat.ps.size}};
        auto* d=f.d.Get();
        HR(d->CreateVertexShader(shaders.vs.data,shaders.vs.bytes,nullptr,&vs));
        HR(d->CreatePixelShader(shaders.ps.data,shaders.ps.bytes,nullptr,&ps));
        const D3D11_INPUT_ELEMENT_DESC layout[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"PARTICLE_PARAM",0,DXGI_FORMAT_R32G32B32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,D3D11_INPUT_PER_VERTEX_DATA,0}};
        HR(d->CreateInputLayout(layout,vertex?3u:4u,shaders.vs.data,shaders.vs.bytes,&ia));
        D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        b.ByteWidth=vertex?96:32;
        HR(d->CreateBuffer(&b,nullptr,&c2));b.ByteWidth=400;
        HR(d->CreateBuffer(&b,nullptr,&c3));
        D3D11_TEXTURE2D_DESC t{};t.Width=t.Height=16;t.ArraySize=3;
        t.SampleDesc.Count=t.MipLevels=1;t.Format=DXGI_FORMAT_R32_TYPELESS;
        t.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&t,nullptr,&shadow));
        D3D11_SHADER_RESOURCE_VIEW_DESC tex{};tex.Format=DXGI_FORMAT_R32_FLOAT;
        tex.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DARRAY;tex.Texture2DArray={0,1,1,2};
        HR(d->CreateShaderResourceView(shadow.Get(),&tex,&srv[0]));
        for(UINT i=0;i<4;++i) {
            const UINT count=i?128:2048;
            b.ByteWidth=(count+1)*(i?260:64);b.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            b.StructureByteStride=i?260:64;b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            HR(d->CreateBuffer(&b,nullptr,&lists[i]));
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
            view.Buffer.FirstElement=1;view.Buffer.NumElements=count;
            HR(d->CreateShaderResourceView(lists[i].Get(),&view,&srv[i+1]));
        }
        return true;
    }
    bool Bind(Fixture& f,UINT phase,bool clear) {
        f.Begin(0,phase%3,true,false,true,clear);
        auto* dc=f.dc.Get();
        dc->IASetInputLayout(ia.Get());
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        std::array<float,152> camera{};
        camera[0]=camera[5]=camera[10]=camera[32]=camera[37]=camera[42]=camera[47]=1;
        camera[16]=camera[21]=camera[26]=1;camera[27]=-1;
        const UINT size[]={Fixture::w,Fixture::h};
        std::memcpy(camera.data()+80,size,sizeof(size));
        camera[85]=-1;camera[88]=.54f;camera[89]=.71f;camera[90]=.32f;
        camera[132]=.21f;camera[133]=.28f;camera[134]=.34f;
        dc->UpdateSubresource(f.constant[0].Get(),0,nullptr,camera.data(),0,0);
        float t[24]{.78f,.96f,.77f,.6f,1,1,.02f,.025f,.4f,.5f,.55f,1};
        dc->UpdateSubresource(c2.Get(),0,nullptr,t,0,0);
        float lights[100]{};
        for(UINT base:{0u,36u}){
            for(UINT projection:{0u,16u})for(UINT axis:{0u,5u,10u})lights[base+projection+axis]=1;
            lights[base+32]=base?10.f:.5f;
        }
        lights[92]=.2f;lights[95]=.5f;lights[99]=1.f;
        const UINT count=1;std::memcpy(lights+77,&count,sizeof(count));
        dc->UpdateSubresource(c3.Get(),0,nullptr,lights,0,0);
        dc->VSSetConstantBuffers(2,1,c2.GetAddressOf());dc->PSSetConstantBuffers(2,1,c2.GetAddressOf());
        dc->PSSetConstantBuffers(0,1,f.constant[0].GetAddressOf());
        if(vertex)dc->VSSetConstantBuffers(3,1,c3.GetAddressOf());else dc->PSSetConstantBuffers(3,1,c3.GetAddressOf());
        for(UINT i=0;i<3;++i) {
            ComPtr<ID3D11DepthStencilView> layer;
            D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
            v.Format=DXGI_FORMAT_D32_FLOAT;v.Texture2DArray={0,i,1};
            HR(f.d->CreateDepthStencilView(shadow.Get(),&v,&layer));
            dc->ClearDepthStencilView(layer.Get(),D3D11_CLEAR_DEPTH,((i+phase)&1)?.92f:.04f,0);
        }
        std::vector<float> light(16*2049,0.f);
        float* a=light.data()+16;
        a[1]=1.f;a[2]=-1.5f;a[3]=6.f;a[4]=.45f;a[5]=.24f;a[6]=.1f;a[7]=1.f/6;a[14]=1.f;a[15]=1.f;
        dc->UpdateSubresource(lists[0].Get(),0,nullptr,light.data(),0,0);
        std::vector<UINT> mask(65*129,0);
        for(UINT i=1;i<=128;++i)mask[65*i]=mask[65*i+64]=(phase%3!=1);
        for(UINT i=1;i<4;++i)dc->UpdateSubresource(lists[i].Get(),0,nullptr,mask.data(),0,0);
        for(UINT i=0;i<5;++i) {
            if(vertex)dc->VSSetShaderResources(i,1,srv[i].GetAddressOf());
            else dc->PSSetShaderResources(i+1,1,srv[i].GetAddressOf());
        }
        for(UINT i=0;i<8;++i) {
            FLOAT* p=f.vertices+13*i;
            FLOAT sprite[10]{};MakeParticle(sprite,i);
            std::memcpy(p,sprite,7*sizeof(float));
            p[7]=p[9]=0;p[8]=1;
            std::memcpy(p+10,sprite+7,3*sizeof(float));
        }
        constexpr UINT16 ids[]={0,1,2,3,3,4,4,5,6,7};std::memcpy(f.indices,ids,sizeof(ids));
        const D3D11_BOX vb{16,0,0,16+sizeof(f.vertices),1,1},ib{8,0,0,8+sizeof(f.indices),1,1};
        dc->UpdateSubresource(f.vb.Get(),0,&vb,f.vertices,0,0);dc->UpdateSubresource(f.ib.Get(),0,&ib,f.indices,0,0);
        f.t={f.vertices,f.indices,8,52,10,vertex?TrailLighting::Vertex:TrailLighting::Pixel};
        return true;
    }
    bool CheckDraws(Fixture& f) {
        TrailEvidence e;
        CHECK(Bind(f,0,true));
        ID3D11Buffer* empty=nullptr;
        if(vertex)f.dc->VSSetConstantBuffers(3,1,&empty);else f.dc->PSSetConstantBuffers(3,1,&empty);
        CHECK(!f.renderer.Take(f.dc.Get(),shaders,f.t,true,e) && !e.submitted && !e.consumed);
        for(UINT phase=0;phase<4;++phase) {
            CHECK(Bind(f,phase,!phase));
            const bool got=f.renderer.Take(f.dc.Get(),shaders,f.t,true,e);
            std::printf("lit12 direct=%u vertex=%u phase=%u coverage=%u/%u errors=%u/%u lightMask=%x "
                "published=%u hr=%08lX reason=%s\n",e.direct,vertex,phase,e.changed,e.drawn,e.different,e.missing,
                e.lightMask,e.published,e.hr,e.failure?e.failure:"ok");
            CHECK(got && e.submitted && e.consumed && e.direct==f.shared && e.lightMask==31 && e.shadowCopies==2);
            CHECK(!phase?e.Accepted() && !e.published:e.published && !e.proof);
            ComPtr<ID3D11ShaderResourceView> still;
            if(vertex)f.dc->VSGetShaderResources(3,1,&still);else f.dc->PSGetShaderResources(4,1,&still);
            CHECK(still.Get()==srv[3].Get());
        }
        std::vector<BYTE> native,reference;CHECK(f.Read(native));
        for(UINT phase=0;phase<4;++phase) {
            CHECK(Bind(f,phase,!phase));f.dc->DrawIndexed(10,0,0);
        }
        CHECK(f.Read(reference));
        CHECK(native==reference && f.renderer.Reset());
        return true;
    }
};
