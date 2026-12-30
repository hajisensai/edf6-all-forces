// Included in the software-only instance fixture. The two channels
// receive their shaders from the owner's copy of DX11.cpk on stdin.
// The debris test never binds either of the map bone SRVs.
    bool DebrisLayout(const Bytes& v) {
        constexpr auto a=D3D11_INPUT_PER_VERTEX_DATA,b=D3D11_INPUT_PER_INSTANCE_DATA;
        constexpr auto f3=DXGI_FORMAT_R32G32B32_FLOAT,f4=DXGI_FORMAT_R32G32B32A32_FLOAT;
        D3D11_INPUT_ELEMENT_DESC fields[]={
            {"POSITION",0,f3,0,0,a,0},{"NORMAL",0,f3,0,28,a,0},
            {"BINORMAL",0,f3,0,40,a,0},{"TANGENT",0,f3,0,52,a,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,64,a,0},
            {"INSTANCING_rotation_xyzw",0,f4,1,0,b,1},
            {"INSTANCING_trans_xyz_scale_w",0,f4,1,16,b,1},
            {"TEXCOORD",1,DXGI_FORMAT_R32G32_FLOAT,0,64,a,0}};
        if(!colour){fields[1]=fields[5];fields[2]=fields[6];}
        const UINT count=colour?(Stamp(v.data(),v.size())==0x7773442Bu?8u:7u):3u;
        HR(device->CreateInputLayout(fields,count,v.data(),v.size(),&layout));
        KeepLayout(layout.Get(),fields,count);
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=1024;d.Usage=D3D11_USAGE_DYNAMIC;d.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        HR(device->CreateBuffer(&d,nullptr,&stream));
        return true;
    }
    // Debris starts at t0 and map materials start at t2. Structured
    // buffers always follow reflection and shadow views in both ABIs.
    bool DebrisLights(UINT reflection=3,UINT samplerSlot=3,bool array=false) {
        float lighting[100]{};
        for(UINT i=0;i<5;++i)for(UINT k=0;k<4;++k)lighting[i*16+k*5]=1;
        lighting[4*23]=lighting[4*23+1]=.01f;lighting[4*24+1]=1;
        ComPtr<ID3D11Buffer> constants;
        CHECK(Buffer(&constants,lighting,sizeof(lighting),D3D11_BIND_CONSTANT_BUFFER));
        dc->PSSetConstantBuffers(3,1,constants.GetAddressOf());
        for(UINT i=0;i<4;++i) {
            Bytes contents(forward::Bytes(i));
            ComPtr<ID3D11Buffer> items;
            CHECK(Buffer(&items,contents.data(),UINT(contents.size()),D3D11_BIND_SHADER_RESOURCE,forward::Stride(i)));
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};d.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
            d.Buffer.NumElements=forward::Elements(i);
            ComPtr<ID3D11ShaderResourceView> resource;
            HR(device->CreateShaderResourceView(items.Get(),&d,&resource));
            dc->PSSetShaderResources(reflection+2+i,1,resource.GetAddressOf());
        }
        dc->PSSetSamplers(samplerSlot,1,sampler.GetAddressOf());
        for(UINT i=0;i<2;++i) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width=d.Height=4;d.MipLevels=d.SampleDesc.Count=1;
            d.Format=i?DXGI_FORMAT_R32_TYPELESS:DXGI_FORMAT_BC6H_UF16;
            d.ArraySize=i?2u:array?36u:6u;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            if(i)d.BindFlags|=D3D11_BIND_DEPTH_STENCIL;else d.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE;
            D3D11_SUBRESOURCE_DATA contents[36]{};
            float area[16]{};
            if(i)for(auto& sample:area)sample=1;
            for(auto& face:contents)face={area,16,0};
            ComPtr<ID3D11Texture2D> texture;
            HR(device->CreateTexture2D(&d,contents,&texture));
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format=i?DXGI_FORMAT_R32_FLOAT:d.Format;
            srv.ViewDimension=i?D3D11_SRV_DIMENSION_TEXTURE2DARRAY:D3D11_SRV_DIMENSION_TEXTURECUBE;
            if(i){srv.Texture2DArray.ArraySize=2;srv.Texture2DArray.MipLevels=1;}
            else if(array) {
                // Deliberately skip a complete cube and expose more than
                // three cubes to catch fixed eighteen-face copy limits.
                srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
                srv.TextureCubeArray.First2DArrayFace=6;
                srv.TextureCubeArray.NumCubes=5;srv.TextureCubeArray.MipLevels=1;
            } else srv.TextureCube.MipLevels=1;
            ComPtr<ID3D11ShaderResourceView> resource;
            HR(device->CreateShaderResourceView(texture.Get(),&srv,&resource));
            dc->PSSetShaderResources(reflection+i,1,resource.GetAddressOf());
        }
        return true;
    }
    bool DebrisUpload(bool right) {
        // Overwrite the exact same dynamic range. A captured first draw
        // must keep its own stream even when the second draw discards it.
        float pose[4][8]{};
        for(UINT k=1;k<=3;++k) {
            auto& p=pose[k];p[3]=1;p[4]=right?.48f:-.48f;
            p[5]=(float(k)-2.f)*.57f;p[7]=.4f;
        }
        D3D11_MAPPED_SUBRESOURCE dst{};
        HR(dc->Map(stream.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&dst));
        std::memcpy(dst.pData,pose,sizeof(pose));dc->Unmap(stream.Get(),0);
        return true;
    }
    bool DebrisVerify() {
        namespace extra=crew::extra_instances12;
        Renderer renderer;
        Evidence e;
        const auto submit=[&](bool right,UINT n) {
            return DebrisUpload(right) && renderer.Capture(right?extra::cached:extra::uncached,3,n,e,right?2:1);
        };
        const auto original=[&](bool right,UINT n) {
            CHECK(DebrisUpload(right));dc->DrawIndexedInstanced(3,n,0,0,0);return true;
        };
        Bytes initial,left,both,trial,changed;
        Clear();CHECK(Read(initial));CHECK(original(false,2));
        CHECK(Read(left) && left!=initial);CHECK(original(true,2));
        CHECK(Read(both) && both!=left);
        Clear();CHECK(original(false,1));CHECK(original(true,3));
        CHECK(Read(changed) && changed!=both);
        Clear();
        CHECK(!renderer.Begin(dc.Get(),pass,false,e,true));
        CHECK(renderer.Begin(dc.Get(),pass,true,e,true));
        CHECK(submit(false,2) && submit(true,2));
        renderer.End(e);
        std::printf("debris pass=%u colours=%u submitted=%u uploads=%u proof=%llu changed=%llu depth=%llu/%llu "
                    "diff=%llu mask=%02X status=%s hr=%08lX\n",pass,e.Colours(),e.submitted,e.uploads,e.bytes,e.changed,
                    e.originalZ,e.candidateZ,e.different,e.differentMask,e.failure?e.failure:"complete",e.hr);
        CHECK(e.Exact() && e.qualified && !e.published && !e.direct);
        CHECK(e.Colours()==targetCount && e.uploads==2 && e.streams==3 && e.frozenBytes==128);
        CHECK(Read(trial) && trial==both);
        // No proof capability can cross the rigid/map vertex ABI.
        CHECK(!renderer.Begin(dc.Get(),pass,false,e,false));
        Clear();CHECK(renderer.Begin(dc.Get(),pass,false,e,true));
        CHECK(submit(false,1) && submit(true,3));renderer.End(e);
        CHECK(e.published && !e.direct && !e.replayed && !e.proof && !e.bytes && e.submitted==2);
        CHECK(Read(trial) && trial==changed);
        Clear();CHECK(renderer.Begin(dc.Get(),pass,false,e,true));CHECK(submit(false,2));
        CHECK(!renderer.Capture(kMaterial,3,2,e,2));renderer.End(e);
        CHECK(!e.published && e.replayed==1 && !e.submitted);CHECK(Read(trial) && trial==left);
        Clear();CHECK(renderer.Begin(dc.Get(),pass,false,e,true));
        CHECK(submit(false,2) && submit(true,2));renderer.End(e,true);
        CHECK(!e.published && e.replayed==2 && !e.submitted);CHECK(Read(trial) && trial==both);
        Clear();CHECK(renderer.Begin(dc.Get(),pass,false,e,true));
        CHECK(!renderer.Capture(extra::uncached,3,2,e,0));renderer.End(e);
        CHECK(!e.published && !e.submitted);CHECK(Read(trial) && trial==initial);
        CHECK(renderer.Retire());
        return true;
    }
