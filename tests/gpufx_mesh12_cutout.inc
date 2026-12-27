    bool MaskTexture(ComPtr<ID3D11ShaderResourceView>& view,UINT variant,bool tread) {
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=64;d.MipLevels=2;d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(tread) {
            d.Height=32;d.MipLevels=6;d.Format=DXGI_FORMAT_BC1_UNORM;
            D3D11_SUBRESOURCE_DATA levels[6]{};
            std::array<std::array<UINT,16*8*2>,6> data{};
            for(UINT level=0;level<6;++level) {
                const UINT w=((d.Width>>level)+3)/4,h=((d.Height>>level)+3)/4;
                for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x) {
                    const bool white=!variant || (variant>=2 && ((x/2+y/2+variant+level)%2)!=0);
                    auto* b=data[level].data()+2*(y*w+x);
                    b[0]=0xffff0000u;b[1]=white ? 0x55555555u : 0xffffffffu;
                }
                levels[level]={data[level].data(),w*8,0};
            }
            ComPtr<ID3D11Texture2D> texture;
            OK(device->CreateTexture2D(&d,levels,&texture));
            OK(device->CreateShaderResourceView(texture.Get(),nullptr,&view));
            return true;
        }
        if(variant==3 || variant==4) {
            const bool bc3=variant==4;
            d.Format=bc3 ? DXGI_FORMAT_BC3_UNORM_SRGB : DXGI_FORMAT_BC1_UNORM;
            d.MipLevels=1;d.Usage=D3D11_USAGE_IMMUTABLE;
            std::array<UINT,16*16*4> blocks{};
            for(UINT y=0;y<16;++y)for(UINT x=0;x<16;++x) {
                const bool white=(x/2+y/2)%2!=0;
                UINT* b=blocks.data()+(y*16+x)*(bc3 ? 4 : 2);
                if(bc3) {
                    b[0]=white ? 0xffu : 0x924900ffu;b[1]=white ? 0u : 0x24924924u;
                    b[2]=0xffffu;b[3]=white ? 0u : 0x55555555u;
                } else {
                    b[0]=0xffff0000u;b[1]=white ? 0x55555555u : 0xffffffffu;
                }
            }
            const D3D11_SUBRESOURCE_DATA encoded{blocks.data(),bc3 ? 256u : 128u,0};
            ComPtr<ID3D11Texture2D> texture;
            OK(device->CreateTexture2D(&d,&encoded,&texture));
            OK(device->CreateShaderResourceView(texture.Get(),nullptr,&view));
            return true;
        }
        if(variant==5)d.MiscFlags=crew::post12::kSharedFlags;
        std::array<UINT,64*64> values{};
        std::array<UINT,32*32> mip{};
        for(unsigned y=0;y<64;++y)for(unsigned x=0;x<64;++x) {
            const auto bit=variant==0 ? 1u : variant==1 ? 0u : (x/8+y/8+variant)%2;
            values[y*64+x]=bit ? 0xffffffff : 0u;
            if(x<32 && y<32)mip[y*32+x]=0xffaaffff;
        }
        const D3D11_SUBRESOURCE_DATA data[]={{values.data(),64*4,0},{mip.data(),32*4,0}};
        ComPtr<ID3D11Texture2D> texture;
        OK(device->CreateTexture2D(&d,data,&texture));
        if(variant==5)REQUIRE(crew::post12::AttachShared(texture.Get()));
        OK(device->CreateShaderResourceView(texture.Get(),nullptr,&view));
        return true;
    }
    bool Cutout(const std::vector<unsigned char>& vertex,const std::vector<unsigned char>& pixel) {
        const auto v=clip::IdentifyVS(vertex.data(),vertex.size());
        const auto p=clip::IdentifyPS(pixel.data(),pixel.size());
        REQUIRE(v.family==p.family && p.Clips());
        ComPtr<ID3D11VertexShader> program;
        ComPtr<ID3D11PixelShader> mask;
        OK(device->CreateVertexShader(vertex.data(),vertex.size(),nullptr,&program));
        OK(device->CreatePixelShader(pixel.data(),pixel.size(),nullptr,&mask));
        TagVertex(program.Get(),vertex.data(),vertex.size());TagPixel(mask.Get(),pixel.data(),pixel.size());
        struct CV { Vertex base;float normal[3],binormal[3],tangent[3],uv[2],uv1[2]; };
        const CV vertices[]{
            {{{-.8f,-.75f,.3f},{.1f,.2f,.3f,.4f},{0,1,2,3}}, {0,0,1},{0,1,0},{1,0,0},{0,0},{1,1}},
            {{{0,.9f,.25f},{.1f,.2f,.3f,.4f},{0,1,2,3}}, {0,0,1},{0,1,0},{1,0,0},{.5f,1},{.5f,0}},
            {{{.8f,-.75f,.32f},{.1f,.2f,.3f,.4f},{0,1,2,3}}, {0,0,1},{0,1,0},{1,0,0},{1,0},{0,1}}};
        D3D11_INPUT_ELEMENT_DESC layout[8]{};
        UINT n=0;
        layout[n++]=input[0];
        if(v.kind!=Kind::rigid){layout[n++]=input[1];layout[n++]=input[2];}
        if(p.NeedsNormal())layout[n++]={"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,32,D3D11_INPUT_PER_VERTEX_DATA,0};
        if(p.NeedsFrame()) {
            layout[n++]={"BINORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,44,D3D11_INPUT_PER_VERTEX_DATA,0};
            layout[n++]={"TANGENT",0,DXGI_FORMAT_R32G32B32_FLOAT,0,56,D3D11_INPUT_PER_VERTEX_DATA,0};
        }
        layout[n++]={"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,68,D3D11_INPUT_PER_VERTEX_DATA,0};
        if(p.ExtraUV())layout[n++]={"TEXCOORD",1,DXGI_FORMAT_R32G32_FLOAT,0,76,D3D11_INPUT_PER_VERTEX_DATA,0};
        // The V505 profile uses four packed half4 channels, two UV
        // sets, float4 weights and unsigned byte joint identifiers.
        const bool tread=p.hash==0x1392AE5A && v.kind==Kind::skin2;
        struct Track {
            std::uint16_t position[4],normal[4],binormal[4],tangent[4];
            float uv[2],uv2[2],weight[4];unsigned char joints[4];
        };
        static_assert(sizeof(Track)==68);
        const std::uint16_t xyz[][3]{{0xba00,0xba00,0x3400},{0,0x3b00,0x3500},{0x3a00,0xba00,0x3400}};
        Track tracks[3]{};
        if(tread) {
            for(UINT i=0;i<3;++i) {
                auto& t=tracks[i];const auto& u=vertices[i];
                std::memcpy(t.position,xyz[i],6);
                t.position[3]=t.normal[2]=t.binormal[1]=t.tangent[0]=0x3c00;
                std::memcpy(t.uv,u.uv,8);std::memcpy(t.uv2,u.uv1,8);
                std::memcpy(t.weight,u.base.weight,16);
                std::memcpy(t.joints,u.base.joints,4);
            }
            REQUIRE(n==8);
            for(UINT i:{0u,3u,4u,5u}) {
                layout[i].Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
                layout[i].AlignedByteOffset=i ? (i-2)*8 : 0;
            }
            layout[1].AlignedByteOffset=48;layout[2].AlignedByteOffset=64;
            layout[2].Format=DXGI_FORMAT_R8G8B8A8_UINT;
            layout[6].AlignedByteOffset=32;layout[7].AlignedByteOffset=40;
        }
        ComPtr<ID3D11InputLayout> ia;
        OK(device->CreateInputLayout(layout,n,vertex.data(),vertex.size(),&ia));TagLayout(ia.Get(),layout,n);
        ComPtr<ID3D11Buffer> cv,material;
        if(tread){REQUIRE(Buffer(cv,sizeof(tracks),D3D11_BIND_VERTEX_BUFFER,tracks));}
        else REQUIRE(Buffer(cv,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER,vertices));
        float values[64]{};
        for(unsigned i=0;i<64;++i)values[i]=.5f;
        if(p.Structured()) {
            float* origin=values+(p.vectors-2)*4;
            const UINT strides[2]{8,64};
            for(unsigned i=0;i<3;++i){origin[i]=-1.f;origin[i+4]=2.f;}
            std::memcpy(origin+3,strides,4);std::memcpy(origin+7,strides+1,4);
        }
        REQUIRE(Buffer(material,tread ? 64 : sizeof(values),D3D11_BIND_CONSTANT_BUFFER,values));
        ComPtr<ID3D11ShaderResourceView> colours[6],parts;
        for(UINT i=0;i<6;++i)REQUIRE(MaskTexture(colours[i],i,tread));
        if(p.Structured()) {
            D3D11_BUFFER_DESC data{};
            data.BindFlags=D3D11_BIND_SHADER_RESOURCE;data.ByteWidth=1024;
            data.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;data.StructureByteStride=4;
            std::array<UINT,256> partData{};
            for(unsigned i=32;i<160;++i)partData[i]=0x55555555;
            const D3D11_SUBRESOURCE_DATA init{partData.data(),0,0};
            ComPtr<ID3D11Buffer> partBuffer;
            OK(device->CreateBuffer(&data,&init,&partBuffer));
            D3D11_SHADER_RESOURCE_VIEW_DESC sr{};
            sr.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;sr.Buffer.NumElements=128;sr.Buffer.FirstElement=32;
            OK(device->CreateShaderResourceView(partBuffer.Get(),&sr,&parts));
        }
        D3D11_SAMPLER_DESC sample{};
        sample.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sample.AddressU=sample.AddressV=sample.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sample.ComparisonFunc=D3D11_COMPARISON_NEVER;sample.MaxLOD=D3D11_FLOAT32_MAX;sample.MaxAnisotropy=1;
        if(tread){sample.Filter=D3D11_FILTER_ANISOTROPIC;sample.MaxAnisotropy=16;}
        ComPtr<ID3D11SamplerState> sampler;OK(device->CreateSamplerState(&sample,&sampler));
        REQUIRE(Surface(false,false));
        auto draw=[&](UINT variant,UINT step=0) {
            Bind(1.f,step);
            const UINT offset=0,stride=tread ? sizeof(Track) : sizeof(CV);
            dc->IASetVertexBuffers(0,1,cv.GetAddressOf(),&stride,&offset);
            dc->IASetInputLayout(ia.Get());dc->VSSetShader(program.Get(),nullptr,0);
            dc->PSSetShader(mask.Get(),nullptr,0);
            dc->PSSetShaderResources(p.texture,1,colours[variant].GetAddressOf());
            if(p.Structured())dc->PSSetShaderResources(1,1,parts.GetAddressOf());
            dc->PSSetSamplers(0,1,sampler.GetAddressOf());
            dc->PSSetConstantBuffers(2,1,material.GetAddressOf());
            if(p.VertexConstants())dc->VSSetConstantBuffers(2,1,material.GetAddressOf());
            float pose[48]{};
            for(UINT i=0;i<4;++i) {
                auto* bone=pose+12*i;
                bone[0]=bone[5]=bone[10]=1.f;
                bone[3]=step ? .19f*(float(step)-3.f) : 0.f;
                bone[11]=step ? -.02f*float(step) : 0.f;
            }
            values[0]=step ? .12f*float(step) : .5f;
            dc->UpdateSubresource(material.Get(),0,nullptr,values,0,0);
            auto& cb=poses[v.kind==Kind::rigid ? 0 : 1];
            dc->UpdateSubresource(cb.Get(),0,nullptr,pose,0,0);
            dc->VSSetConstantBuffers(1,1,cb.GetAddressOf());
        };
        static bool rejected=false;
        if(!rejected) {
            draw(2);Stats s{};
            REQUIRE(CutoutBound(dc.Get()) && renderer.Begin(dc.Get(),false,s));
            REQUIRE(!renderer.Capture(3,s) && s.failure && !std::strcmp(s.failure,"cutout material"));
            renderer.End(s);
            REQUIRE(!s.executed && !s.replayed && CutoutBound(dc.Get()));
            rejected=true;
        }
        UINT changes[6]{};
        for(UINT variant=0;variant<6;++variant) {
            std::vector<float> stock;
            UINT64 reference=0;
            for(int mode=0;mode<3;++mode) {
                draw(variant);Stats s{};
                REQUIRE(renderer.Begin(dc.Get(),mode==0,s,true));
                if(!renderer.Capture(3,s)) {
                    std::printf("capture fails %08X %s %08lX\n",p.hash,s.failure ? s.failure : "-",s.error);return false;
                }
                renderer.End(s,mode==2);
                if(s.failure || s.different) {
                    std::printf("end fails %08X %s %08lX diff=%u/%u/%u\n",p.hash,s.failure ? s.failure : "-",s.error,s.different,s.changed11,s.changed12);
                    return false;
                }
                REQUIRE(s.clipped==1 && s.copiedDepth==(mode!=2) && s.replayed==(mode==2));
                if(!mode)changes[variant]=s.changed11;
                if(mode==1)REQUIRE(s.reusedCommands);
                REQUIRE(After(program.Get()));
                UINT64 samples=0;
                std::vector<float> surface;
                REQUIRE(Read(surface,samples));
                if(!mode){stock=surface;reference=samples;}
                else REQUIRE(stock==surface && reference==samples);
            }
        }
        // Interleave four cutouts with an ordinary terrain call. The
        // colour SRV reappears non-consecutively; the same material and
        // pose buffers are deliberately overwritten before End.
        std::vector<float> expected;
        UINT64 farExpected=0;
        for(int mode=0;mode<3;++mode) {
            Stats s{};
            REQUIRE(renderer.Begin(dc.Get(),mode==0,s,true));
            for(UINT step=0;step<5;++step) {
                if(step==2) {
                    Bind(1.f,5);dc->PSSetShader(ps.Get(),nullptr,0);
                } else draw(step==1 ? 4u : step==4 ? 5u : 2u,step);
                REQUIRE(renderer.Capture(step==2 ? 6144u : 3u,s));
            }
            renderer.End(s,mode==2);
            REQUIRE(!s.failure && s.clipped==4 && s.draws==5 && s.textures==3 && !s.different);
            REQUIRE(s.replayed==(mode==2));
            if(!mode)REQUIRE(s.Exact());
            REQUIRE(After(program.Get()));
            UINT64 seen=0;
            std::vector<float> surface;
            REQUIRE(Read(surface,seen));
            if(!mode){expected=surface;farExpected=seen;}
            else REQUIRE(surface==expected && seen==farExpected);
        }
        if(tread) {
            // A descriptor-only change invalidates a previously reusable
            // list even if pose, vertex and index bindings are unchanged.
            ComPtr<ID3D11SamplerState> point;
            sample.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;sample.MaxAnisotropy=1;
            OK(device->CreateSamplerState(&sample,&point));
            draw(2);dc->PSSetSamplers(0,1,point.GetAddressOf());
            Stats changed{};
            REQUIRE(renderer.Begin(dc.Get(),true,changed,true) && renderer.Capture(3,changed));
            renderer.End(changed);
            REQUIRE(!changed.reusedCommands && changed.Exact());
        }
        std::printf("clip pixel=%08X skin=%u full=%u empty=%u mask=%u\n",p.hash,UINT(v.kind),changes[0],changes[1],changes[2]);
        REQUIRE((!changes[0])!=(!changes[1]));
        for(UINT i=2;i<6;++i)REQUIRE(changes[i] && changes[i]<changes[0]+changes[1]);
        return true;
    }
    bool Corpus() {
        UINT n=0;REQUIRE(std::fread(&n,4,1,stdin)==1 && n<=96 && n);
        for(UINT i=0;i<n;++i) {
            UINT bytes[2]{};REQUIRE(std::fread(bytes,4,2,stdin)==2 && bytes[0]<=clip::kMaxVertex && bytes[1]<=clip::kMaxPixel);
            std::vector<unsigned char> vertex(bytes[0]),pixel(bytes[1]);
            REQUIRE(std::fread(vertex.data(),1,bytes[0],stdin)==bytes[0]);
            REQUIRE(std::fread(pixel.data(),1,bytes[1],stdin)==bytes[1]);
            REQUIRE(Cutout(vertex,pixel));
        }
        return true;
    }
