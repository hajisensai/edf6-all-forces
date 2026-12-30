// Renderer::Impl, isolated D3D state. Draw to a private depth copy for self-occlusion.
ComPtr<ID3D11Buffer> wormVB,wormIB,wormCB;
ComPtr<ID3D11VertexShader> wormVS;
ComPtr<ID3D11PixelShader> wormPS;
ComPtr<ID3D11InputLayout> wormLayout;
ComPtr<ID3D11DepthStencilState> wormDepth[2];
ComPtr<ID3D11DepthStencilView> wormDS;
worm::Header wormHeader{};
bool wormTried=false;
bool PrepareWorm() {
    HMODULE dll=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(kShaders),&dll))return false;
    auto res=FindResourceW(dll,MAKEINTRESOURCEW(901),MAKEINTRESOURCEW(10));
    if(!res || SizeofResource(dll,res)<sizeof(wormHeader))return false;
    auto data=static_cast<const unsigned char*>(LockResource(LoadResource(dll,res)));
    if(!data)return false;
    std::memcpy(&wormHeader,data,sizeof(wormHeader));
    if(wormHeader.magic!=0x3130574d || sizeof(wormHeader)+28ull*wormHeader.vertices+4ull*wormHeader.indices!=SizeofResource(dll,res))return false;
    for(auto r:wormHeader.range)if(r.first+std::uint64_t(r.count)>wormHeader.indices)return false;
    D3D11_BUFFER_DESC b{};b.ByteWidth=28*wormHeader.vertices;b.Usage=D3D11_USAGE_IMMUTABLE;b.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init{data+sizeof(wormHeader),0,0};
    if(FAILED(device->CreateBuffer(&b,&init,&wormVB)))return false;
    init.pSysMem=data+sizeof(wormHeader)+b.ByteWidth;b.ByteWidth=wormHeader.indices*4;b.BindFlags=D3D11_BIND_INDEX_BUFFER;
    if(FAILED(device->CreateBuffer(&b,&init,&wormIB)))return false;
    b.ByteWidth=64;b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    if(FAILED(device->CreateBuffer(&b,nullptr,&wormCB)))return false;
    D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
    for(int k=0;k<2;k++){
        ds.DepthFunc=k?D3D11_COMPARISON_GREATER_EQUAL:D3D11_COMPARISON_LESS_EQUAL;
        if(FAILED(device->CreateDepthStencilState(&ds,&wormDepth[k])))return false;
    }
    dxbc::Code v,p;
    const D3D11_INPUT_ELEMENT_DESC elements[]={
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0}};
    return Compile("WormVs","vs_5_0",v) && Compile("WormPs","ps_5_0",p)
        && SUCCEEDED(device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&wormVS))
        && SUCCEEDED(device->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&wormPS))
        && SUCCEEDED(device->CreateInputLayout(elements,3,v->GetBufferPointer(),v->GetBufferSize(),&wormLayout));
}
void DrawWorm(ID3D11DeviceContext* ctx,ID3D11RenderTargetView* target,bool reversed) {
    if(!wormTried){wormTried=true;if(!PrepareWorm())return;}
    if(!wormLayout)return;
    if(!wormDS){
        D3D11_DEPTH_STENCIL_VIEW_DESC d{};d.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;d.Format=depthViewFormat;
        if(FAILED(device->CreateDepthStencilView(depthCopy.Get(),&d,&wormDS)))return;
    }
    worm::Frame draw;worm::Snapshot(draw);
    if(!draw.count)return;
    ctx->OMSetRenderTargets(1,&target,wormDS.Get());
    ctx->OMSetDepthStencilState(wormDepth[reversed?1:0].Get(),0);
    ctx->OMSetBlendState(nullptr,nullptr,~0u);
    ctx->IASetInputLayout(wormLayout.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT stride=28,offset=0;
    ctx->IASetVertexBuffers(0,1,wormVB.GetAddressOf(),&stride,&offset);
    ctx->IASetIndexBuffer(wormIB.Get(),DXGI_FORMAT_R32_UINT,0);
    ctx->VSSetShader(wormVS.Get(),nullptr,0);ctx->PSSetShader(wormPS.Get(),nullptr,0);
    ctx->VSSetConstantBuffers(5,1,wormCB.GetAddressOf());
    for(unsigned i=0;i<draw.count;i++){
        const auto& obj=draw.list[i];
        const auto r=wormHeader.range[obj.part];
        ctx->UpdateSubresource(wormCB.Get(),0,nullptr,&obj,0,0);
        ctx->DrawIndexed(r.count,r.first,0);
        crew::coverage::Count(crew::coverage::Channel::mech_worm,crew::coverage::Op::DrawIndexed,crew::coverage::Path::Extra11);
    }
    worm::Drawn();
    ctx->OMSetRenderTargets(1,&target,testView.Get());
    ctx->OMSetBlendState(blend.Get(),nullptr,~0u);
    ctx->OMSetDepthStencilState(noDepth.Get(),0);
    ID3D11Buffer* empty=nullptr;
    ctx->IASetVertexBuffers(0,1,&empty,&stride,&offset);
    ctx->IASetIndexBuffer(nullptr,DXGI_FORMAT_UNKNOWN,0);
    ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->VSSetShader(vs.Get(),nullptr,0);
}
