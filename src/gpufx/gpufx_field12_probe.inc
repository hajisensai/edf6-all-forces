// Only the explicit single-draw diagnostic and the fixture enter here.
// The active colour/depth targets, shaders and bindings are restored,
// and neither depth replay can write the game's actual DSV.
bool CompareDepth(ID3D11DeviceContext* dc,const Programs& code,UINT count,const float* matrix,
                  Comparison& proof) noexcept {
    proof=Comparison{};
    auto fail=[&](const char* why,HRESULT hr=E_INVALIDARG) {
        proof.result.failure=why;proof.result.error=hr;return false;
    };
    if(!dc || !matrix || !code.Valid() || !count || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)
        return fail("depth probe input");
    Frame f{};f.compare=true;
    Draw d{};d.count=count;d.Transform(matrix);
    ComPtr<ID3D11Buffer> boundWorld;
    dc->VSGetConstantBuffers(0,1,&f.system);dc->VSGetConstantBuffers(1,1,&boundWorld);
    UINT stride=0,vOffset=0,iOffset=0;
    dc->IAGetVertexBuffers(0,1,&d.vb,&stride,&vOffset);dc->IAGetIndexBuffer(&d.ib,&d.format,&iOffset);
    D3D11_PRIMITIVE_TOPOLOGY topology{};dc->IAGetPrimitiveTopology(&topology);
    if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || stride!=kStride || vOffset || iOffset ||
       !f.system || !boundWorld || !d.vb || !d.ib)return fail("depth probe geometry");
    ComPtr<ID3D11Predicate> predicate;BOOL condition=FALSE;
    dc->GetPredication(&predicate,&condition);
    if(predicate)return fail("depth probe predication");
    ComPtr<ID3D11DepthStencilView> original,reference;
    dc->OMGetRenderTargets(0,nullptr,&original);
    if(!original)return fail("depth probe no DSV");
    D3D11_DEPTH_STENCIL_VIEW_DESC view{};original->GetDesc(&view);
    if(view.Format!=DXGI_FORMAT_D32_FLOAT || view.Flags || view.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D ||
       view.Texture2D.MipSlice)return fail("depth probe DSV layout");
    ComPtr<ID3D11Resource> surface;original->GetResource(&surface);
    ComPtr<ID3D11Texture2D> host;
    if(!surface || FAILED(surface.As(&host)))return fail("depth probe source");
    D3D11_TEXTURE2D_DESC desc{};host->GetDesc(&desc);
    if(desc.ArraySize!=1 || desc.MipLevels!=1 || desc.SampleDesc.Count!=1)return fail("depth probe extent");
    ComPtr<ID3D11DepthStencilState> test;
    ComPtr<ID3D11RasterizerState> raster;
    UINT stencil=0,num=1,mask=0;
    dc->OMGetBlendState(nullptr,nullptr,&mask);
    dc->OMGetDepthStencilState(&test,&stencil);
    dc->RSGetState(&raster);dc->RSGetViewports(&num,&f.viewport);
    if(!test || !raster || num!=1 || !(mask&1))return fail("depth probe state");
    test->GetDesc(&f.test);raster->GetDesc(&f.raster);
    if(f.test.StencilEnable || !f.test.DepthEnable || f.test.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ALL ||
       f.test.DepthFunc!=D3D11_COMPARISON_LESS_EQUAL || f.raster.ScissorEnable)return fail("depth probe test");
    ComPtr<ID3D11Device> base;dc->GetDevice(&base);
    ComPtr<ID3D11Device1> device;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3DDeviceContextState> state;
    if(!base || FAILED(base.As(&device)) || FAILED(dc->QueryInterface(IID_PPV_ARGS(&context))))
        return fail("depth probe interfaces");
    const auto level=base->GetFeatureLevel();
    const auto flags=(base->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED) ?
        D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    if(FAILED(device->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&state)))
        return fail("depth probe isolation");
    ComPtr<ID3D11Texture2D> a,b,staging[3];
    if(FAILED(device->CreateTexture2D(&desc,nullptr,&a)) || FAILED(device->CreateTexture2D(&desc,nullptr,&b)) ||
       FAILED(device->CreateDepthStencilView(a.Get(),&view,&reference)) ||
       FAILED(device->CreateDepthStencilView(b.Get(),&view,&f.depth)))return fail("depth probe private DSV");
    desc.MiscFlags=desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    for(auto& stage:staging)if(FAILED(device->CreateTexture2D(&desc,nullptr,&stage)))return fail("depth probe staging");
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    const D3D11_INPUT_ELEMENT_DESC element={"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    if(FAILED(device->CreateVertexShader(code.vertex,sizeof(code.vertex),nullptr,&vs)) ||
       FAILED(device->CreatePixelShader(code.pixel,sizeof(code.pixel),nullptr,&ps)) ||
       FAILED(device->CreateInputLayout(&element,1,code.vertex,sizeof(code.vertex),&layout)))return fail("depth probe shaders");
    ComPtr<ID3D11Query> query;
    const D3D11_QUERY_DESC queryDesc{D3D11_QUERY_OCCLUSION,0};
    if(FAILED(device->CreateQuery(&queryDesc,&query)))return fail("depth probe samples");
    ComPtr<ID3D11Buffer> constants;
    D3D11_BUFFER_DESC cb{};boundWorld->GetDesc(&cb);
    if(cb.ByteWidth!=sizeof(d.world))return fail("depth probe b1 extent");
    cb.MiscFlags=cb.BindFlags=0;cb.Usage=D3D11_USAGE_STAGING;cb.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    if(FAILED(device->CreateBuffer(&cb,nullptr,&constants)))return fail("depth probe b1 staging");
    Scope restore(context.Get(),state.Get());
    crew::coverage::Host11(crew::coverage::HostStage::terrain,dc).CopyResource(staging[0].Get(),host.Get());
    crew::coverage::Host11(crew::coverage::HostStage::terrain,dc).CopyResource(a.Get(),host.Get());crew::coverage::Host11(crew::coverage::HostStage::terrain,dc).CopyResource(b.Get(),host.Get());
    crew::coverage::Host11(crew::coverage::HostStage::terrain,dc).CopyResource(constants.Get(),boundWorld.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if(FAILED(dc->Map(constants.Get(),0,D3D11_MAP_READ,0,&mapped)))return fail("depth probe b1 read");
    proof.sameWorld=!std::memcmp(mapped.pData,d.world,sizeof(d.world));
    std::memcpy(d.world,mapped.pData,sizeof(d.world)); // compare the identical bound matrix even on a mismatch
    dc->Unmap(constants.Get(),0);
    try {f.draws.push_back(d);}catch(...){return fail("depth probe memory",E_OUTOFMEMORY);}
    dc->OMSetRenderTargets(0,nullptr,reference.Get());dc->OMSetDepthStencilState(test.Get(),stencil);
    dc->RSSetState(raster.Get());dc->RSSetViewports(1,&f.viewport);
    dc->IASetInputLayout(layout.Get());dc->IASetPrimitiveTopology(topology);
    dc->IASetVertexBuffers(0,1,d.vb.GetAddressOf(),&stride,&vOffset);
    dc->IASetIndexBuffer(d.ib.Get(),d.format,iOffset);
    dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
    dc->VSSetConstantBuffers(0,1,f.system.GetAddressOf());dc->VSSetConstantBuffers(1,1,boundWorld.GetAddressOf());
    dc->Begin(query.Get());dc->DrawIndexed(count,0,0);dc->End(query.Get());
    coverage::geometry::FieldReference();
    dc->ClearState();
    crew::coverage::Host11(crew::coverage::HostStage::terrain,dc).CopyResource(staging[1].Get(),a.Get());
    Renderer renderer;
    if(!renderer.Run(dc,code,f,proof.result))return false;
    if(proof.result.directDepth || !proof.result.depthCopies)return fail("depth probe missing isolation");
    crew::coverage::Host11(crew::coverage::HostStage::terrain,dc).CopyResource(staging[2].Get(),b.Get());
    D3D11_MAPPED_SUBRESOURCE rows[3]{};
    unsigned got=0;
    for(;got<3;++got)if(FAILED(dc->Map(staging[got].Get(),0,D3D11_MAP_READ,0,&rows[got])))break;
    if(got==3)for(UINT y=0;y<desc.Height;++y) {
        const auto line=[&](UINT i) {
            return reinterpret_cast<const UINT*>(static_cast<const unsigned char*>(rows[i].pData)+y*rows[i].RowPitch);
        };
        const auto* source=line(0);const auto* left=line(1);const auto* right=line(2);
        for(UINT x=0;x<desc.Width;++x) {
            proof.changed11+=source[x]!=left[x];proof.changed12+=source[x]!=right[x];
            if(left[x]==right[x])continue;
            if(!proof.different++) {
                proof.firstX=x;proof.firstY=y;
                std::memcpy(&proof.reference,left+x,4);std::memcpy(&proof.candidate,right+x,4);
            }
            const auto diff=left[x]>right[x] ? left[x]-right[x] : right[x]-left[x];
            proof.maxUlp=(std::max)(proof.maxUlp,diff);
        }
    }
    for(unsigned i=0;i<got;++i)dc->Unmap(staging[i].Get(),0);
    if(got!=3)return fail("depth probe map");
    if(dc->GetData(query.Get(),&proof.samples11,sizeof(proof.samples11),0)!=S_OK)return fail("depth probe query read");
    return true;
}
