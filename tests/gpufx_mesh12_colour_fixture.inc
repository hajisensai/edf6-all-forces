    // Exact deferred MRT formats, independent blend masks, a live DSV
    // and per-draw palette/material updates. Only local programs from the
    // test input are used. All geometry and texture samples are synthetic.
    struct Outputs {
        ComPtr<ID3D11Texture2D> colour[7],copies[7];
        ComPtr<ID3D11RenderTargetView> rtv[7];
        ComPtr<ID3D11BlendState> blend;
        ID3D11RenderTargetView* targets[7]{};
        static constexpr DXGI_FORMAT formats[]={DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,
            DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
            DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT};
        bool Init(ID3D11Device* dev,bool shared) {
            D3D11_BLEND_DESC b{};b.IndependentBlendEnable=TRUE;
            for(UINT i=0;i<7;++i) {
                auto& rt=b.RenderTarget[i];
                rt.BlendEnable=!!(0x6Fu&(1u<<i));rt.RenderTargetWriteMask=15;
                rt.SrcBlend=rt.SrcBlendAlpha=D3D11_BLEND_ONE;rt.DestBlend=rt.DestBlendAlpha=D3D11_BLEND_ZERO;
                rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
                D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.SampleDesc.Count=d.MipLevels=d.ArraySize=1;
                d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;d.Format=formats[i];
                d.MiscFlags=shared ? crew::post12::kSharedFlags : 0;
                OK(dev->CreateTexture2D(&d,nullptr,&colour[i]));
                if(shared)REQUIRE(crew::post12::AttachShared(colour[i].Get()));
                OK(dev->CreateRenderTargetView(colour[i].Get(),nullptr,&rtv[i]));
                targets[i]=rtv[i].Get();
                d.MiscFlags=d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.Usage=D3D11_USAGE_STAGING;
                OK(dev->CreateTexture2D(&d,nullptr,&copies[i]));
            }
            OK(dev->CreateBlendState(&b,&blend));
            return true;
        }
        void Bind(ID3D11DeviceContext* c,ID3D11DepthStencilView* surface,float zvalue) {
            c->OMSetRenderTargets(7,targets,surface);
            for(UINT i=0;i<7;++i) {
                const float clear[]{.05f*float(i+1),.25f,.75f,1.f};
                c->ClearRenderTargetView(targets[i],clear);
            }
            c->ClearDepthStencilView(surface,D3D11_CLEAR_DEPTH,zvalue,0);
            c->OMSetBlendState(blend.Get(),nullptr,~0u);
        }
        bool Read(ID3D11DeviceContext* c,ID3D11Texture2D* depthTexture,ID3D11Texture2D* depthCopy,
                  std::vector<unsigned char>& out) {
            ID3D11RenderTargetView* active[7]{};
            c->OMGetRenderTargets(7,active,nullptr);
            bool same=true;
            for(UINT i=0;i<7;++i) {
                same&=active[i]==targets[i];
                if(active[i])active[i]->Release();
            }
            REQUIRE(same);
            c->OMSetRenderTargets(0,nullptr,nullptr);
            out.resize(std::size_t(width)*height*40);
            auto* dst=out.data();
            for(UINT i=0;i<8;++i) {
                auto* staging=i==7 ? depthCopy : copies[i].Get();
                c->CopyResource(staging,i==7 ? depthTexture : colour[i].Get());
                D3D11_MAPPED_SUBRESOURCE m{};OK(c->Map(staging,0,D3D11_MAP_READ,0,&m));
                const UINT row=width*((i==2 || i==4) ? 8u : 4u);
                for(UINT y=0;y<height;++y) {
                    std::memcpy(dst,static_cast<const unsigned char*>(m.pData)+std::size_t(y)*m.RowPitch,row);
                    dst+=row;
                }
                c->Unmap(staging,0);
            }
            REQUIRE(dst==out.data()+out.size());
            return true;
        }
    };
    bool ModelTexture(ComPtr<ID3D11ShaderResourceView>& view,UINT channel,bool tread,bool character,bool hd=false) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=tread ? 64u : 128u;d.Height=tread ? 32u : 128u;d.MipLevels=tread ? 6u : 7u;
        d.ArraySize=d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        d.Format=channel==1 ? DXGI_FORMAT_BC5_UNORM : channel==5 ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_BC1_UNORM;
        if(character) {
            d.Width=d.Height=channel==1 ? 512u : 1024u;
            d.MipLevels=channel==1 ? 10u : 11u;
            d.Format=channel==1 ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_BC1_UNORM;
        }
        if(hd){d.Width=d.Height=2048;d.MipLevels=12;}
        const bool wide=d.Format!=DXGI_FORMAT_BC1_UNORM;
        D3D11_SUBRESOURCE_DATA mips[12]{};
        std::vector<UINT> levels[12];
        for(UINT level=0;level<d.MipLevels;++level) {
            const UINT w=((d.Width>>level)+3)/4,h=((d.Height>>level)+3)/4;
            levels[level].resize(w*h*(wide ? 4u : 2u));
            for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x) {
                UINT* b=levels[level].data()+(y*w+x)*(wide ? 4u : 2u);
                const bool light=(x/3+y/4+channel+level)%2!=0;
                if(d.Format==DXGI_FORMAT_BC5_UNORM) {
                    b[0]=light ? 0x9080 : 0x9090;b[1]=0;b[2]=0x7a7a;b[3]=0;
                } else {
                    if(wide){b[0]=0xe0e0;b[1]=0;b+=2;}
                    b[0]=0x4231d7dbu;b[1]=light ? 0 : 0x55555555u;
                }
            }
            mips[level]={levels[level].data(),w*(wide ? 16u : 8u),0};
        }
        ComPtr<ID3D11Texture2D> texture;
        OK(device->CreateTexture2D(&d,mips,&texture));
        OK(device->CreateShaderResourceView(texture.Get(),nullptr,&view));
        return true;
    }
    bool AdditionalPart(ComPtr<ID3D11ShaderResourceView>& view,DXGI_FORMAT format) {
        // The additional mesh after the four stock 403 draws uses
        // cockpit textures. Exercise a separate 16x16 mip chain and
        // valid BC7 mode-6 blocks with different endpoint selectors.
        D3D11_TEXTURE2D_DESC d{};
        d.Width=d.Height=16;d.MipLevels=4;d.ArraySize=d.SampleDesc.Count=1;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.Format=format;
        const bool narrow=format==DXGI_FORMAT_BC4_UNORM || format==DXGI_FORMAT_BC1_UNORM;
        D3D11_SUBRESOURCE_DATA mips[5]{};
        std::array<std::array<UINT,64>,5> levels{};
        for(UINT mip=0;mip<d.MipLevels;++mip) {
            const UINT side=((16u>>mip)+3)/4;
            for(UINT block=0;block<side*side;++block) {
                auto* b=levels[mip].data()+block*(narrow ? 2 : 4);
                if(format==DXGI_FORMAT_BC7_UNORM || format==DXGI_FORMAT_BC7_UNORM_SRGB) {
                    b[0]=0xD59C5A40;b[1]=0xFFFE475Bu^(mip<<11);
                    b[2]=0x24518A6Bu+block*96u;b[3]=0x3C416221u^(block<<9);
                } else if(format==DXGI_FORMAT_BC5_UNORM) {
                    b[0]=b[2]=0x8080;b[1]=b[3]=0;
                } else if(format==DXGI_FORMAT_BC4_UNORM) {
                    b[0]=0xE7891ABDu;b[1]=0xA6A6ECD1u+block;
                } else {b[0]=0x4231d7dbu;b[1]=0x55555555u;}
            }
            mips[mip]={levels[mip].data(),side*(narrow ? 8u : 16u),0};
        }
        ComPtr<ID3D11Texture2D> object;
        OK(device->CreateTexture2D(&d,mips,&object));
        OK(device->CreateShaderResourceView(object.Get(),nullptr,&view));
        return true;
    }
    bool Paint(const std::vector<unsigned char>& vertex,const std::vector<unsigned char>& pixel,Outputs& out) {
        const auto v=paint::IdentifyVS(vertex.data(),vertex.size());
        const auto p=paint::IdentifyPS(pixel.data(),pixel.size());
        REQUIRE(p.textures && v.family==p.code.family);
        ComPtr<ID3D11VertexShader> program;
        ComPtr<ID3D11PixelShader> colour;
        OK(device->CreateVertexShader(vertex.data(),vertex.size(),nullptr,&program));
        OK(device->CreatePixelShader(pixel.data(),pixel.size(),nullptr,&colour));
        paint::TagVertex(program.Get(),vertex.data(),vertex.size());paint::TagPixel(colour.Get(),pixel.data(),pixel.size());
        const bool tread=p.code.VertexConstants(),two=p.code.ExtraUV();
        const bool character=p.code.hash==0x0DB11EDC || p.code.hash==0x4C5D6B29;
        const bool cockpit=p.code.hash==0x942732B2 && v.kind==Kind::skin1;
        const bool upgrade=p.code.hash==0x0B391C92 && v.kind==Kind::skin1;
        const UINT stride=two || cockpit ? 68u : 60u;
        std::array<unsigned char,68*3> geometry{};
        const std::uint16_t xyz[][4]{{0xba00,0xba00,0x3400,0x3c00},{0,0x3b00,0x3500,0x3c00},{0x3a00,0xba00,0x3400,0x3c00}};
        for(UINT i=0;i<3;++i) {
            auto* ptr=geometry.data()+stride*i;
            std::memcpy(ptr,xyz[i],8);
            const std::uint16_t unit=0x3c00;
            std::memcpy(ptr+12,&unit,2);std::memcpy(ptr+18,&unit,2);std::memcpy(ptr+24,&unit,2);
            const float uv[]{.5f*float(i),i==1 ? 1.f : 0.f};
            std::memcpy(ptr+32,uv,8);if(two)std::memcpy(ptr+40,uv,8);
            const float weight[]{.1f,.2f,.3f,.4f};
            const unsigned char joints[]{0,1,2,3};
            std::memcpy(ptr+stride-20,weight,16);std::memcpy(ptr+stride-4,joints,4);
        }
        D3D11_INPUT_ELEMENT_DESC elements[8]{};UINT n=0;
        auto attribute=[&](const char* name,DXGI_FORMAT format,UINT offset,UINT index=0u) {
            elements[n++]={name,index,format,0,offset,D3D11_INPUT_PER_VERTEX_DATA,0};
        };
        attribute("POSITION",DXGI_FORMAT_R16G16B16A16_FLOAT,0);
        if(v.kind!=Kind::rigid) {
            attribute("BLENDWEIGHT",DXGI_FORMAT_R32G32B32A32_FLOAT,stride-20);
            attribute("BLENDINDICES",DXGI_FORMAT_R8G8B8A8_UINT,stride-4);
        }
        attribute("NORMAL",DXGI_FORMAT_R16G16B16A16_FLOAT,8);
        attribute("BINORMAL",DXGI_FORMAT_R16G16B16A16_FLOAT,16);
        attribute("TANGENT",DXGI_FORMAT_R16G16B16A16_FLOAT,24);
        attribute("TEXCOORD",DXGI_FORMAT_R32G32_FLOAT,32);
        if(two)attribute("TEXCOORD",DXGI_FORMAT_R32G32_FLOAT,40,1);
        ComPtr<ID3D11InputLayout> layout;
        OK(device->CreateInputLayout(elements,n,vertex.data(),vertex.size(),&layout));
        TagLayout(layout.Get(),elements,n);
        ComPtr<ID3D11Buffer> verts,cb1,cb2;
        REQUIRE(Buffer(verts,stride*3,D3D11_BIND_VERTEX_BUFFER,geometry.data()));
        REQUIRE(Buffer(cb1,v.kind==Kind::rigid ? 64u : (cockpit || upgrade) ? 9216u : character ? 4368u : 528u,
                       D3D11_BIND_CONSTANT_BUFFER));
        ComPtr<ID3D11Buffer> panelVB,panelIB;
        if(cockpit || upgrade) {
            // Fifth 68-byte cockpit panel and fourth 60-byte turret.
            // Preserve their measured index counts and binding sizes.
            const UINT w=cockpit ? 34u : 32u,h=cockpit ? 24u : 68u;
            std::vector<unsigned char> panel((w+1)*(h+1)*stride);
            std::vector<std::uint16_t> triangles;
            for(UINT y=0;y<=h;++y)for(UINT x=0;x<=w;++x) {
                const auto k=std::uint16_t(y*(w+1)+x);
                auto* row=panel.data()+std::size_t(k)*stride;
                std::memcpy(row,geometry.data(),stride);
                const auto px=std::uint16_t(x<17 ? 0xb000+(17-x)*120 : 0x3000+(x-17)*120);
                const auto py=std::uint16_t(y<h/2 ? 0xb000+(h/2-y)*56 : 0x3000+(y-h/2)*56);
                std::memcpy(row,&px,2);std::memcpy(row+2,&py,2);
                const float uv[]{float(x)/float(w),float(y)/float(h)};
                std::memcpy(row+32,uv,8);if(cockpit)std::memcpy(row+40,uv,8);
                if(x<w && y<h)for(UINT delta:{0u,w+1,1u,1u,w+1,w+2})triangles.push_back(std::uint16_t(k+delta));
            }
            for(UINT corner:{0u,w-1,(h-1)*(w+1),(h-1)*(w+1)+w-1}) {
                for(UINT offset:{0u,w+1,w+2})triangles.push_back(std::uint16_t(corner+offset));
                if(upgrade)break;
            }
            REQUIRE(triangles.size()==(cockpit ? 4908u : 13059u));
            REQUIRE(Buffer(panelVB,UINT(panel.size()),D3D11_BIND_VERTEX_BUFFER,panel.data()));
            REQUIRE(Buffer(panelIB,UINT(triangles.size()*2),D3D11_BIND_INDEX_BUFFER,triangles.data()));
        }
        REQUIRE(Buffer(cb2,p.code.vectors*16,D3D11_BIND_CONSTANT_BUFFER));
        ComPtr<ID3D11ShaderResourceView> texture[8],parts;
        for(UINT i=0;i<p.textures;++i)REQUIRE(ModelTexture(texture[i],i,tread,character));
        const bool extra=p.code.hash==0x942732B2 || p.code.hash==0x0B391C92;
        const UINT calls=extra ? 5u : 3u;
        ComPtr<ID3D11ShaderResourceView> additional[3];
        if(extra) {
            REQUIRE(AdditionalPart(additional[0],p.code.hash==0x942732B2 ? DXGI_FORMAT_BC7_UNORM : DXGI_FORMAT_BC7_UNORM_SRGB));
            REQUIRE(AdditionalPart(additional[1],DXGI_FORMAT_BC5_UNORM));
            REQUIRE(AdditionalPart(additional[2],p.code.hash==0x942732B2 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_BC4_UNORM));
        }
        if(p.code.Structured()) {
            D3D11_BUFFER_DESC desc{};desc.ByteWidth=1024;desc.StructureByteStride=4;
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            std::array<UINT,256> masks{};masks.fill(0x55555555u);
            D3D11_SUBRESOURCE_DATA init{masks.data(),0,0};
            ComPtr<ID3D11Buffer> mask;
            OK(device->CreateBuffer(&desc,&init,&mask));
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;view.BufferEx.NumElements=128;view.BufferEx.FirstElement=32;
            OK(device->CreateShaderResourceView(mask.Get(),&view,&parts));
        }
        D3D11_SAMPLER_DESC sample{};
        sample.Filter=D3D11_FILTER_ANISOTROPIC;sample.MaxAnisotropy=16;
        sample.AddressU=sample.AddressV=sample.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        sample.ComparisonFunc=D3D11_COMPARISON_NEVER;sample.MaxLOD=D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> sampler;
        OK(device->CreateSamplerState(&sample,&sampler));
        auto draw=[&](UINT frame,UINT order,float clear) {
            if(!order) {
                out.Bind(dc.Get(),depth[0].Get(),clear);
                dc->OMSetDepthStencilState(depthState.Get(),0);dc->RSSetState(raster.Get());
                D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};
                dc->RSSetViewports(1,&vp);
                dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                const UINT offset=0;
                dc->IASetVertexBuffers(0,1,verts.GetAddressOf(),&stride,&offset);
                dc->IASetIndexBuffer(ib[0].Get(),DXGI_FORMAT_R16_UINT,0);
                dc->IASetInputLayout(layout.Get());dc->VSSetShader(program.Get(),nullptr,0);
                dc->PSSetShader(colour.Get(),nullptr,0);
                for(UINT i=0;i<p.textures;++i) {
                    dc->PSSetShaderResources(i,1,texture[i].GetAddressOf());
                    dc->PSSetSamplers(i,1,sampler.GetAddressOf());
                }
                if(parts)dc->PSSetShaderResources(p.textures,1,parts.GetAddressOf());
            }
            if(order==4)for(UINT i=0;i<3;++i)dc->PSSetShaderResources(i,1,additional[i].GetAddressOf());
            if((cockpit && order==4) || (upgrade && order==3)) {
                const UINT offset=0;dc->IASetVertexBuffers(0,1,panelVB.GetAddressOf(),&stride,&offset);
                dc->IASetIndexBuffer(panelIB.Get(),DXGI_FORMAT_R16_UINT,0);
            }
            float sys[152]{},pose[2304]{},user[128]{};
            sys[0]=sys[5]=sys[10]=sys[15]=sys[32]=sys[37]=sys[42]=sys[47]=1.f;
            sys[3]=float(frame)*.014f;sys[80]=sys[81]=sys[82]=sys[83]=1.f;
            for(unsigned i=0;i<11;++i) {
                float* b=pose+i*12;b[0]=b[5]=.45f;b[10]=1.f;b[3]=extra ? -.64f+.32f*float(order) : -.55f+.55f*float(order);b[11]=.01f*float(frame);
            }
            for(auto& x:user)x=.5f;
            user[0]=.2f+.1f*float(order)+.05f*float(frame);
            if(p.code.Structured()) {
                float* origin=user+(p.code.vectors-2)*4;
                const UINT strides[2]{8,64};
                for(unsigned i=0;i<3;++i){origin[i]=-1.f;origin[i+4]=2.f;}
                std::memcpy(origin+3,strides,4);std::memcpy(origin+7,strides+1,4);
            }
            dc->UpdateSubresource(camera.Get(),0,nullptr,sys,0,0);
            dc->UpdateSubresource(cb1.Get(),0,nullptr,pose,0,0);
            dc->UpdateSubresource(cb2.Get(),0,nullptr,user,0,0);
            dc->VSSetConstantBuffers(0,1,camera.GetAddressOf());dc->VSSetConstantBuffers(1,1,cb1.GetAddressOf());
            if(tread)dc->VSSetConstantBuffers(2,1,cb2.GetAddressOf());
            dc->PSSetConstantBuffers(0,1,camera.GetAddressOf());dc->PSSetConstantBuffers(2,1,cb2.GetAddressOf());
        };
        Renderer render;
        Stats refusal{};
        REQUIRE(!render.BeginColour(dc.Get(),false,refusal));
        std::vector<unsigned char> expected;
        for(UINT phase=0;phase<9;++phase) {
            const bool proof=phase<2,baseline=phase==2,cancel=phase==4,partial=phase==5;
            const auto frame=phase<2 ? 0u : 1u;
            Stats s{};
            if(!baseline)REQUIRE(render.BeginColour(dc.Get(),proof,s));
            for(UINT i=0;i<calls;++i) {
                draw(frame,i,!phase ? 0.f : 1.f);
                if(phase>=7) {
                    const float changed[]{.2f,.3f,.4f,.5f};
                    dc->OMSetBlendState(out.blend.Get(),changed,~0u);
                }
                REQUIRE(paint::Supported(dc.Get()));
                const UINT indexCount=cockpit && i==4 ? 4908u : upgrade && i==3 ? 13059u : 3u;
                if(baseline || (partial && i>0)){dc->DrawIndexed(indexCount,0,0);continue;}
                if(!render.Capture(indexCount,s)) {
                    std::printf("paint capture %08X ordinal=%u count=%u %s hr=%08lX\n",
                                p.code.hash,i,indexCount,s.failure ? s.failure : "-",s.error);
                    return false;
                }
                if(partial)render.End(s);
            }
            if(!baseline && !partial)render.End(s,cancel);
            if(s.failure && !partial) {
                std::printf("paint submit %08X %s hr=%08lX\n",p.code.hash,s.failure,s.error);
                return false;
            }
            if(proof) {
                REQUIRE(s.draws==calls && (!extra || s.textures==6) && (!cockpit || s.indices==4920));
                std::printf("paint ps=%08X kind=%u phase=%u colourBytes=%llu pixels=%llu delta=%llu/%u mask=%02X\n",
                    p.code.hash,UINT(v.kind),phase,s.colourBytes,s.colourChanges,s.colourDifferent,s.different,s.colourMask);
                REQUIRE(s.colourBytes==UINT64(width)*height*36 && !s.colourDifferent && !s.different);
                REQUIRE(s.Exact()==(phase==1) && render.ColourQualified()==(phase==1));
            }
            if(phase==3 || phase>=6) {
                REQUIRE(s.executed && s.copiedDepth && !s.compared && !s.replayed);
                // The first live list and changed factors must be
                // recorded. A matching, fully retired list is reused.
                REQUIRE(s.reusedCommands==(phase==6 || phase==8));
            }
            if(cancel || partial)REQUIRE(!s.executed && s.replayed);
            if(!proof) {
                // A further native D3D11 draw consumes the same live
                // targets before a copy, clear or staging map.
                draw(3,1,1.f);dc->DrawIndexed(3,0,0);
                std::vector<unsigned char> actual;REQUIRE(out.Read(dc.Get(),z.Get(),read.Get(),actual));
                if(baseline)expected=actual;
                else REQUIRE(actual==expected);
            }
            render.RetireColour();
        }
        REQUIRE(render.ColourQualified());
        if(upgrade) {
            // Same owner, layout, geometry and shaders. Only t0 of
            // draw four is exchanged for the 2048/12-mip HD texture.
            ComPtr<ID3D11ShaderResourceView> high;
            REQUIRE(ModelTexture(high,0,false,false,true));
            std::vector<unsigned char> original;
            for(UINT phase=0;phase<4;++phase) {
                Stats s{};
                if(phase)REQUIRE(render.BeginColour(dc.Get(),phase==2,s));
                for(UINT i=0;i<calls;++i) {
                    draw(1,i,1.f);
                    if(i==3)dc->PSSetShaderResources(0,1,high.GetAddressOf());
                    const UINT countNow=i==3 ? 13059u : 3u;
                    if(!phase || (phase==1 && i>3)){dc->DrawIndexed(countNow,0,0);continue;}
                    Stats problem{};
                    if(phase==1 && i==3) {
                        REQUIRE(!render.Capture(countNow,problem));
                        REQUIRE(problem.rebind && !std::strcmp(problem.rebind,"texture") && !problem.changedSlot);
                        REQUIRE(problem.oldWidth==128 && problem.oldHeight==128 && problem.oldMips==7);
                        REQUIRE(problem.newWidth==2048 && problem.newHeight==2048 && problem.newMips==12);
                        render.End(s,true);
                        REQUIRE(s.draws==3 && s.replayed && !s.executed && !s.failure && !render.ColourQualified());
                        dc->DrawIndexed(countNow,0,0);
                    } else REQUIRE(render.Capture(countNow,problem));
                }
                if(phase>=2)render.End(s);
                std::vector<unsigned char> observed;REQUIRE(out.Read(dc.Get(),z.Get(),read.Get(),observed));
                if(!phase)original=observed;
                else REQUIRE(observed==original);
                if(phase==1) {
                    REQUIRE(!render.BeginColour(dc.Get(),false,refusal));
                    const auto deadline=GetTickCount64()+3000;
                    while(!render.Retire() && GetTickCount64()<deadline)SwitchToThread();
                    REQUIRE(render.Retire());
                }
                if(phase==2)REQUIRE(s.qualified && s.Exact() && render.ColourQualified());
                if(phase==3)REQUIRE(s.executed && s.copiedDepth && !s.replayed && s.draws==calls);
            }
            std::puts("mesh12 HD 128/7 to 2048/12 on draw 4: ordered prefix 3, fresh proof and publication ok");
        }
        const auto deadline=GetTickCount64()+3000;
        while(!render.Retire() && GetTickCount64()<deadline)SwitchToThread();
        REQUIRE(render.Retire() && !render.ColourQualified());
        REQUIRE(!render.BeginColour(dc.Get(),false,refusal));
        if(!extra && calls==3) {
            // Each model is independently visible. In the real frame
            // the second model has different live camera/pose bytes.
            // It follows the first without a clear or a second handoff.
            Renderer::Certificate first,second,absent;
            REQUIRE(!render.BeginVerified(dc.Get(),absent,refusal));
            for(UINT packet=0;packet<2;++packet) {
                Stats trial{};
                REQUIRE(render.BeginColour(dc.Get(),true,trial));
                for(UINT i=0;i<calls;++i) {
                    draw(packet,i,1.f);REQUIRE(render.Capture(3,trial));
                }
                render.End(trial);
                REQUIRE(trial.Exact() && trial.qualified);
                REQUIRE(render.SaveColour(packet ? second : first) && !render.ColourQualified());
                REQUIRE(!render.BeginColour(dc.Get(),false,refusal));
            }
            Renderer foreign;
            REQUIRE(!foreign.BeginVerified(dc.Get(),first,refusal));
            for(UINT phase=0;phase<4;++phase) {
                Stats submitted{};
                const bool rollback=phase==2;
                if(phase)REQUIRE(render.BeginVerified(dc.Get(),phase==3 ? second : first,submitted));
                for(UINT packet=0;packet<2;++packet) {
                    if(packet && phase)REQUIRE(render.AppendVerified(phase==3 ? first : second));
                    for(UINT i=0;i<calls;++i) {
                        // All three orders use the same immutable mesh.
                        // Never replay the fixture's clear on packet two.
                        draw(packet ? 3u : 1u,packet ? 1u+(i%2) : i,1.f);
                        if(!phase){dc->DrawIndexed(3,0,0);continue;}
                        REQUIRE(render.Capture(3,submitted));
                        if(!packet && !i)REQUIRE(!render.AppendVerified(second));
                    }
                }
                if(phase) {
                    render.End(submitted,rollback);
                    REQUIRE(submitted.executed==!rollback && submitted.copiedDepth==!rollback &&
                            submitted.replayed==rollback && submitted.draws==6 && !submitted.compared);
                }
                draw(5,1,1.f);dc->DrawIndexed(3,0,0);
                std::vector<unsigned char> observed;REQUIRE(out.Read(dc.Get(),z.Get(),read.Get(),observed));
                if(!phase)expected=observed;else REQUIRE(observed==expected);
            }
            const auto stop=GetTickCount64()+3000;
            while(!render.Retire() && GetTickCount64()<stop)SwitchToThread();
            REQUIRE(render.Retire() && !first && !second);
            REQUIRE(!render.BeginVerified(dc.Get(),first,refusal));
            std::puts("mesh12 adjacent sealed models, same-frame consumer, cancellation and stale receipt checks passed");
        }
        return true;
    }
    bool PaintCorpus() {
        Outputs out{};
        REQUIRE(Surface(false,false) && out.Init(device.Get(),true));
        UINT count=0;REQUIRE(std::fread(&count,4,1,stdin)==1 && count && count<=96);
        for(UINT i=0;i<count;++i) {
            UINT sizes[2]{};
            REQUIRE(std::fread(sizes,4,2,stdin)==2 && sizes[0]<=clip::kMaxVertex && sizes[1]<=paint::kMaxPS);
            std::vector<unsigned char> vertex(sizes[0]),pixel(sizes[1]);
            REQUIRE(std::fread(vertex.data(),1,vertex.size(),stdin)==vertex.size());
            REQUIRE(std::fread(pixel.data(),1,pixel.size(),stdin)==pixel.size());
            REQUIRE(Paint(vertex,pixel,out));
        }
        return true;
    }
