// Exercise both stock lighting variants with a real 52-byte stream, a
// nonzero shadow-array base and all four structured views starting at row 1.
// No render device is created by the CPU --contracts entry.
struct ShadowLoan {
    using Request=crew::lighting12::ShadowRequest;
    inline static thread_local ShadowLoan* current=nullptr;
    ComPtr<ID3D12Device> d;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Resource> array;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Resource> upload;
    Request key{};
    UINT calls=0;
    bool revoke=false;
    ~ShadowLoan(){current=nullptr;}
    static bool Access(const Request& source,ID3D12Resource** out) noexcept {
        auto* at=current;
        if(!out || !at || !at->key.Same(source))return false;
        if(++at->calls==2 && at->revoke)return false;
        return SUCCEEDED(at->array.CopyTo(out));
    }
    bool Init(Fixture& f,ID3D11Texture2D* shadow) {
        HR(crew::dx12::Hub::Acquire(f.d.Get(),d,queue));
        key={f.dc.Get(),f.hdr.Get(),shadow,d.Get(),queue.Get(),DXGI_FORMAT_R32_FLOAT,16,16,1,2};
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC tex{};tex.Format=DXGI_FORMAT_R32_FLOAT;tex.Width=tex.Height=16;
        tex.DepthOrArraySize=3;tex.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        tex.MipLevels=1;tex.SampleDesc.Count=1;
        HR(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&tex,D3D12_RESOURCE_STATE_COPY_DEST,
                                       nullptr,IID_PPV_ARGS(&array)));
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT at[3]{};
        D3D12_RESOURCE_DESC staging{};
        staging.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;staging.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        staging.Height=staging.MipLevels=staging.DepthOrArraySize=1;staging.SampleDesc.Count=1;
        d->GetCopyableFootprints(&tex,0,3,0,at,nullptr,nullptr,&staging.Width);
        heap.Type=D3D12_HEAP_TYPE_UPLOAD;
        HR(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&staging,D3D12_RESOURCE_STATE_GENERIC_READ,
                                       nullptr,IID_PPV_ARGS(&upload)));
        const D3D12_RANGE empty{};void* memory=nullptr;HR(upload->Map(0,&empty,&memory));
        for(UINT i=0;i<3;++i)for(UINT row=0;row<16;++row) {
            const auto start=at[i].Offset+row*at[i].Footprint.RowPitch;
            auto* dst=reinterpret_cast<float*>(static_cast<BYTE*>(memory)+start);
            std::fill_n(dst,16,(i&1)?.92f:.04f);
        }
        upload->Unmap(0,nullptr);
        HR(d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
        HR(d->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&list)));
        D3D12_TEXTURE_COPY_LOCATION image{},source{};
        image.pResource=array.Get();image.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        source.pResource=upload.Get();source.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        for(UINT i=0;i<3;++i) {
            image.SubresourceIndex=i;source.PlacedFootprint=at[i];
            list->CopyTextureRegion(&image,0,0,0,&source,nullptr);
        }
        D3D12_RESOURCE_BARRIER end{};end.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        end.Transition={array.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                        D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COMMON};
        list->ResourceBarrier(1,&end);HR(list->Close());
        ID3D12CommandList* held=list.Get();queue->ExecuteCommandLists(1,&held);
        current=this;
        return true;
    }
};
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
            const bool early=f.shared && phase;
            if(early) {
                ID3D11Buffer* emptyBuffer=nullptr;const UINT zero=0;
                f.dc->IASetVertexBuffers(0,1,&emptyBuffer,&zero,&zero);
                f.dc->IASetIndexBuffer(nullptr,DXGI_FORMAT_R16_UINT,0);
            }
            const bool got=early?f.renderer.BeforeUpload(f.dc.Get(),shaders,f.t,e,{})
                                :f.renderer.Take(f.dc.Get(),shaders,f.t,true,e);
            CHECK(e.bypassed==early);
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
        ShadowLoan loan;
        CHECK(loan.Init(f,shadow.Get()));
        for(UINT pass=0;pass<3;++pass) {
            CHECK(Bind(f,0,!pass));
            f.t.shadowAccess=&ShadowLoan::Access;loan.calls=0;loan.revoke=pass==2;
            const bool consumed=f.renderer.Take(f.dc.Get(),shaders,f.t,true,e);
            CHECK(loan.calls==2 && e.borrowedShadow && !e.shadowCopies);
            if(pass==0)CHECK(consumed && e.Accepted() && e.changed && !e.published);
            if(pass==1)CHECK(consumed && e.published && !e.proof);
            if(pass==2) {
                CHECK(!consumed && !e.submitted && !e.published && !e.consumed && e.hr==E_ABORT);
                f.dc->DrawIndexed(10,0,0);
            }
        }
        CHECK(f.Read(native));
        for(UINT pass=0;pass<3;++pass) {
            CHECK(Bind(f,0,!pass));f.dc->DrawIndexed(10,0,0);
        }
        CHECK(f.Read(reference));
        CHECK(native==reference && f.renderer.Reset());
        std::puts("lit12 private shadow lease, second-check revocation and original blend order passed");
        return true;
    }
};
