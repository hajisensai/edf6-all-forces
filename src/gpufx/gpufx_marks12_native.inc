// This code operates on one pre-sorted engine list. An input update,
// failed bridge or unrecognized program drains the pending prefix on
// D3D11 before returning the rejected draw to the original call site.
namespace {
constexpr UINT tile=D3D11_2_TILED_RESOURCE_TILE_SIZE_IN_BYTES,side=128,limit=128*tile;
static_assert(tile==side*side*4);
constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
constexpr auto copyTo=D3D12_RESOURCE_STATE_COPY_DEST,copyFrom=D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr auto readTexture=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr UINT cap=256,ring=6,maxBindings=6;
constexpr DXGI_FORMAT formats[]{DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
                               DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,
                               DXGI_FORMAT_R11G11B10_FLOAT};
constexpr UINT sizes[]{4,4,8,4,8,4,4};
bool Fail(Stats& s,const char* name,HRESULT hr=E_INVALIDARG) noexcept {
    s.failure=name;s.hr=hr;return false;
}
#define MARK_HR(expr,name) do{const HRESULT hr_=(expr);if(FAILED(hr_))return Fail(s,name,hr_);}while(0)
void Change(ID3D12GraphicsCommandList* l,ID3D12Resource* r,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER b{};b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    l->ResourceBarrier(1,&b);
}
struct Isolation {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> previous;
    Isolation(ID3D11DeviceContext4* c,ID3DDeviceContextState* clean) noexcept : dc(c) {
        dc->SwapDeviceContextState(clean,&previous);dc->ClearState();
    }
    ~Isolation() noexcept {dc->ClearState();dc->SwapDeviceContextState(previous.Get(),nullptr);}
};
struct Targets {
    ComPtr<ID3D11RenderTargetView> views[7];
    ComPtr<ID3D11Texture2D> actual[7],depth;
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D12Resource> alias[7];
    UINT w=0,h=0;
    bool Get(ID3D11DeviceContext* c,ID3D12Device* device,Stats& s) noexcept {
        ID3D11RenderTargetView* outputs[8]{};ComPtr<ID3D11DepthStencilView> z;
        c->OMGetRenderTargets(8,outputs,&z);
        ComPtr<ID3D11RenderTargetView> rt[8];for(UINT i=0;i<8;++i)rt[i].Attach(outputs[i]);
        // DecalManager leaves the position / object ID texture (slot 4)
        // unbound. Slot 5 is still attached even for a PS that skips it.
        if(rt[7] || !z)return Fail(s,"target count");
        if(rt[4]) {
            ComPtr<ID3D11BlendState> blend;UINT mask=0;FLOAT factors[4]{};
            c->OMGetBlendState(&blend,factors,&mask);
            if(!blend)return Fail(s,"writable position");
            D3D11_BLEND_DESC bs{};blend->GetDesc(&bs);
            if(bs.RenderTarget[bs.IndependentBlendEnable?4:0].RenderTargetWriteMask)return Fail(s,"writable position");
        }
        if(dsv) {
            if(dsv.Get()!=z.Get())return Fail(s,"depth changed");
            for(UINT i=0;i<7;++i)if(views[i].Get()!=rt[i].Get())return Fail(s,"colour changed");
            return true;
        }
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};z->GetDesc(&dv);
        if(dv.Format!=DXGI_FORMAT_D32_FLOAT || dv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D || dv.Texture2D.MipSlice)
            return Fail(s,"depth view");
        ComPtr<ID3D11Resource> source;z->GetResource(&source);
        MARK_HR(source.As(&depth),"depth texture");dsv=z;
        D3D11_TEXTURE2D_DESC d{};depth->GetDesc(&d);
        if(d.MipLevels!=1 || d.ArraySize!=1 || d.Format!=DXGI_FORMAT_R32_TYPELESS ||
           d.SampleDesc.Count!=1 || d.SampleDesc.Quality)return Fail(s,"depth layout");
        w=s.width=d.Width;h=s.height=d.Height;
        for(UINT i=0;i<7;++i) {
            if(i==4){views[i]=rt[i];continue;}
            if(!rt[i])return Fail(s,"missing target");
            views[i]=rt[i];
            D3D11_RENDER_TARGET_VIEW_DESC v{};rt[i]->GetDesc(&v);
            if(v.Format!=formats[i] || v.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || v.Texture2D.MipSlice)
                return Fail(s,"target view");
            rt[i]->GetResource(source.ReleaseAndGetAddressOf());MARK_HR(source.As(&actual[i]),"target texture");
            actual[i]->GetDesc(&d);
            if(d.Format!=v.Format || d.MipLevels!=1 || d.ArraySize!=1 || d.Width!=w || d.Height!=h ||
               d.SampleDesc.Count!=1 || d.SampleDesc.Quality || !post12::BorrowShared(actual[i].Get(),device,&alias[i]))
                return Fail(s,"target alias");
            const auto gpu=alias[i]->GetDesc();
            if(!(gpu.Flags&D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) ||
               !(gpu.Flags&D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) || gpu.Format!=v.Format ||
               gpu.Width!=w || gpu.Height!=h || gpu.DepthOrArraySize!=1 || gpu.MipLevels!=1)
                return Fail(s,"incompatible alias");
        }
        return true;
    }
};
struct PacketState {
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11InputLayout> layout;
    D3D11_DEPTH_STENCIL_DESC ds=CD3D11_DEPTH_STENCIL_DESC(D3D11_DEFAULT);
    D3D11_RASTERIZER_DESC rs=CD3D11_RASTERIZER_DESC(D3D11_DEFAULT);
    D3D11_BLEND_DESC bs=CD3D11_BLEND_DESC(D3D11_DEFAULT);
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    DXGI_FORMAT format{};
    UINT mask=0;
    const Material* material=nullptr;
    bool Same(const PacketState& a) const noexcept {
        return a.material==material && a.vs.Get()==vs.Get() && a.ps.Get()==ps.Get() &&
               a.depth.Get()==depth.Get() && a.raster.Get()==raster.Get() && a.blend.Get()==blend.Get() &&
               a.layout.Get()==layout.Get() && a.mask==mask && a.format==format && a.topology==topology;
    }
};
struct Frozen {
    ComPtr<ID3D11Buffer> cb[4];
    bool Save(ID3D11Device5* device,ID3D11DeviceContext4* c,UINT i,ID3D11Buffer* original,UINT need,Stats& s) noexcept {
        if(!original)return Fail(s,"missing CB");
        D3D11_BUFFER_DESC d{};original->GetDesc(&d);
        if(d.ByteWidth<need*16 || d.ByteWidth>65536 || d.BindFlags!=D3D11_BIND_CONSTANT_BUFFER)return Fail(s,"CB extent");
        if(Width(cb[i].Get())!=d.ByteWidth) {
            d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=d.MiscFlags=0;
            MARK_HR(device->CreateBuffer(&d,nullptr,cb[i].ReleaseAndGetAddressOf()),"CB snapshot");
        }
        crew::coverage::Host11(crew::coverage::HostStage::marks,c).CopyResource(cb[i].Get(),original);return true;
    }
};
struct Draw {
    PacketState state;
    ComPtr<ID3D11Buffer> vb,ib,rain;
    ComPtr<ID3D11ShaderResourceView> sources[6];
    ComPtr<ID3D11SamplerState> samplers[4];
    D3D11_SHADER_RESOURCE_VIEW_DESC srv[6]{};
    D3D11_VIEWPORT viewport{};
    D3D11_RECT scissor{};
    FLOAT factors[4]{};
    UINT ref=0,stride=0,vo=0,io=0,count=0,stream=0,indices=0,cb[4]{},texture[6]{},rainOffset=0,rainCount=0;
    ID3D12PipelineState* pso=nullptr;
    bool Capture(const Request& r,ID3D11DeviceContext4* c,ID3D11Device5* device,Frozen& frozen,Stats& s) noexcept {
        count=r.indices;
        c->VSGetShader(&state.vs,nullptr,nullptr);c->PSGetShader(&state.ps,nullptr,nullptr);
        const auto* material=Match(Shader(state.vs.Get()),Shader(state.ps.Get()));
        if(!material)return Fail(s,"unknown program");
        state.material=material;
        ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        ComPtr<ID3D11Predicate> predicate;BOOL enabled=FALSE;c->GetPredication(&predicate,&enabled);
        ID3D11Buffer* so[4]{};c->SOGetTargets(4,so);
        bool streamOutput=false;for(auto* b:so)if(b){b->Release();streamOutput=true;}
        if(gs || hs || ds || predicate || streamOutput)return Fail(s,"additional stage");
        c->IAGetInputLayout(&state.layout);
        c->IAGetVertexBuffers(0,1,&vb,&stride,&vo);c->IAGetIndexBuffer(&ib,&state.format,&io);
        c->IAGetPrimitiveTopology(&state.topology);
        if(!r.layout || !r.layout(state.layout.Get(),stride) || !vb || !ib || stride!=24 || vo>=Width(vb.Get()) ||
           state.topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP || count<3 ||
           (state.format!=DXGI_FORMAT_R16_UINT && state.format!=DXGI_FORMAT_R32_UINT) ||
           UINT64(io)+UINT64(count)*(state.format==DXGI_FORMAT_R16_UINT?2:4)>Width(ib.Get()))return Fail(s,"geometry");
        c->OMGetDepthStencilState(&state.depth,&ref);if(state.depth)state.depth->GetDesc(&state.ds);
        c->RSGetState(&state.raster);if(state.raster)state.raster->GetDesc(&state.rs);
        c->OMGetBlendState(&state.blend,factors,&state.mask);
        if(state.blend) {
            state.blend->GetDesc(&state.bs);
            ComPtr<ID3D11BlendState1> extended;
            if(SUCCEEDED(state.blend.As(&extended))) {
                D3D11_BLEND_DESC1 d{};extended->GetDesc1(&d);
                for(const auto& output:d.RenderTarget)if(output.LogicOpEnable)return Fail(s,"logic operation");
            }
        }
        if(!state.ds.DepthEnable || state.ds.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO || state.ds.StencilEnable ||
           state.rs.FillMode!=D3D11_FILL_SOLID || state.bs.AlphaToCoverageEnable)return Fail(s,"pipeline state");
        UINT n=0;c->RSGetViewports(&n,nullptr);
        if(n!=1)return Fail(s,"viewport");
        c->RSGetViewports(&n,&viewport);
        scissor={0,0,LONG(s.width),LONG(s.height)};
        if(state.rs.ScissorEnable) {
            c->RSGetScissorRects(&n,nullptr);if(n!=1)return Fail(s,"scissor");
            c->RSGetScissorRects(&n,&scissor);
        }
        const UINT rows[]{material->id==2 || material->id==3?7u:12u,3,7,material->userRows};
        for(UINT i=0;i<4;++i) {
            ComPtr<ID3D11Buffer> constant;UINT first=0,length=0;
            if(i<2)c->VSGetConstantBuffers1(i,1,&constant,&first,&length);
            else c->PSGetConstantBuffers1(i==2?0:2,1,&constant,&first,&length);
            if(first || length<rows[i])return Fail(s,"constant range");
            if(!frozen.Save(device,c,i,constant.Get(),rows[i],s))return false;
        }
        for(UINT i=0;i<material->samplers;++i) {
            c->PSGetSamplers(i,1,&samplers[i]);if(!samplers[i])return Fail(s,"sampler");
        }
        for(UINT i=0;i<material->textures+UINT(material->rainBuffer);++i) {
            c->PSGetShaderResources(i,1,&sources[i]);if(!sources[i])return Fail(s,"missing input");
            auto& v=srv[i];sources[i]->GetDesc(&v);
            if(i==material->textures) {
                ComPtr<ID3D11Resource> storage;sources[i]->GetResource(&storage);
                MARK_HR(storage.As(&rain),"rain lookup");
                D3D11_BUFFER_DESC b{};rain->GetDesc(&b);
                const bool ex=v.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
                if(b.StructureByteStride!=4 || !(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
                   (ex?v.BufferEx.Flags!=0:v.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER))return Fail(s,"rain view");
                rainCount=ex?v.BufferEx.NumElements:v.Buffer.NumElements;
                if(!rainCount || (UINT64(ex?v.BufferEx.FirstElement:v.Buffer.FirstElement)+rainCount)*4>b.ByteWidth)
                    return Fail(s,"rain extent");
            } else if(v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D)return Fail(s,"texture view");
        }
        return true;
    }
    void Replay(ID3D11DeviceContext4* c,const Frozen& frozen) const noexcept {
        c->IASetInputLayout(state.layout.Get());c->IASetPrimitiveTopology(state.topology);
        c->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&vo);c->IASetIndexBuffer(ib.Get(),state.format,io);
        c->OMSetDepthStencilState(state.depth.Get(),ref);c->OMSetBlendState(state.blend.Get(),factors,state.mask);
        c->RSSetState(state.raster.Get());c->RSSetViewports(1,&viewport);c->RSSetScissorRects(1,&scissor);
        c->VSSetShader(state.vs.Get(),nullptr,0);c->PSSetShader(state.ps.Get(),nullptr,0);
        ID3D11Buffer* vs[]{frozen.cb[0].Get(),frozen.cb[1].Get()};
        c->VSSetConstantBuffers(0,2,vs);c->PSSetConstantBuffers(0,1,frozen.cb[2].GetAddressOf());
        c->PSSetConstantBuffers(2,1,frozen.cb[3].GetAddressOf());
        ID3D11ShaderResourceView* inputs[6]{};for(UINT j=0;j<6;++j)inputs[j]=sources[j].Get();
        ID3D11SamplerState* filters[4]{};for(UINT j=0;j<4;++j)filters[j]=samplers[j].Get();
        c->PSSetShaderResources(0,6,inputs);c->PSSetSamplers(0,4,filters);
        c->DrawIndexed(count,0,0);
    }
};
struct Pipeline {
    PacketState key;
    ComPtr<ID3D12PipelineState> object;
    bool Create(ID3D12Device* d,ID3D12RootSignature* root,const PacketState& b,Stats& s) noexcept {
        key=b;
        BYTE vs[3748]{},ps[10940]{};UINT vn=sizeof vs,pn=sizeof ps;
        MARK_HR(b.vs->GetPrivateData(code,&vn,vs),"VS");
        MARK_HR(b.ps->GetPrivateData(code,&pn,ps),"PS");
        const auto* v=Identify(vs,vn);const auto* p=Identify(ps,pn);
        if(!v || !p || Match(v->hash,p->hash)!=b.material)return Fail(s,"program identity");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};state.pRootSignature=root;
        state.VS={vs,vn};state.PS={ps,pn};
        const D3D12_INPUT_ELEMENT_DESC position{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,
            D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0};
        state.InputLayout={&position,1};state.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        state.IBStripCutValue=b.format==DXGI_FORMAT_R16_UINT?D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF:
                                                             D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF;
        state.SampleDesc.Count=1;state.SampleMask=b.mask;
        state.DSVFormat=DXGI_FORMAT_D32_FLOAT;state.NumRenderTargets=7;
        auto& z=state.DepthStencilState;z.DepthEnable=TRUE;z.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
        z.DepthFunc=D3D12_COMPARISON_FUNC(b.ds.DepthFunc);
        z.FrontFace=z.BackFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        auto& r=state.RasterizerState;
        r.FillMode=D3D12_FILL_MODE(b.rs.FillMode);r.CullMode=D3D12_CULL_MODE(b.rs.CullMode);
        r.FrontCounterClockwise=b.rs.FrontCounterClockwise;r.DepthBias=b.rs.DepthBias;
        r.DepthBiasClamp=b.rs.DepthBiasClamp;r.SlopeScaledDepthBias=b.rs.SlopeScaledDepthBias;
        r.DepthClipEnable=b.rs.DepthClipEnable;r.MultisampleEnable=b.rs.MultisampleEnable;
        r.AntialiasedLineEnable=b.rs.AntialiasedLineEnable;
        state.BlendState.IndependentBlendEnable=TRUE;
        for(UINT i=0;i<7;++i) {
            state.RTVFormats[i]=i==4?DXGI_FORMAT_R8_UNORM:formats[i];
            const auto& a=b.bs.RenderTarget[b.bs.IndependentBlendEnable?i:0];auto& out=state.BlendState.RenderTarget[i];
            out.BlendEnable=a.BlendEnable;
            out.RenderTargetWriteMask=(i!=4 && (b.material->outputs&(1u<<i)))?a.RenderTargetWriteMask:0;
            out.SrcBlend=D3D12_BLEND(a.SrcBlend);out.DestBlend=D3D12_BLEND(a.DestBlend);out.BlendOp=D3D12_BLEND_OP(a.BlendOp);
            out.SrcBlendAlpha=D3D12_BLEND(a.SrcBlendAlpha);out.DestBlendAlpha=D3D12_BLEND(a.DestBlendAlpha);
            out.BlendOpAlpha=D3D12_BLEND_OP(a.BlendOpAlpha);
        }
        MARK_HR(d->CreateGraphicsPipelineState(&state,IID_PPV_ARGS(&object)),"marks PSO");return true;
    }
};
struct Image {
    ComPtr<ID3D11Texture2D> bridge;
    ComPtr<ID3D12Resource> gpu;
    bool Open(ID3D11Device* d,ID3D12Device* gpuDevice,D3D11_TEXTURE2D_DESC desc,Stats& s) noexcept {
        desc.Usage=D3D11_USAGE_DEFAULT;desc.MiscFlags=post12::kSharedFlags;desc.CPUAccessFlags=0;
        MARK_HR(d->CreateTexture2D(&desc,nullptr,&bridge),"shared image");
        return (post12::AttachShared(bridge.Get()) && post12::BorrowShared(bridge.Get(),gpuDevice,&gpu)) ||
               Fail(s,"image import",E_NOINTERFACE);
    }
};
struct Sample {
    ComPtr<ID3D11Texture2D> original;
    Image image;
    int role=-1;
    bool cacheImmutable=false;
};
struct Packet {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> views,samplers;
    Image depth,discard;
    ComPtr<ID3D12Resource> targets[7];
    std::vector<Image> input;
    UINT capacity=0;
    UINT64 complete=0;
};
struct Proof {
    Image trial[7];
    ComPtr<ID3D11Texture2D> prior;
    UINT witness=0;
    std::vector<BYTE> visible;
    bool Init(ID3D11Device* d,ID3D12Device* device,const Targets& t,Stats& s) noexcept {
        // Rain deliberately exports zero alpha to albedo. Measure its
        // actual visible effect in the specular attachment instead.
        witness=s.mask==(1u<<3)?1u:0u;
        MEMORYSTATUSEX available{};available.dwLength=sizeof available;
        if(!GlobalMemoryStatusEx(&available) || available.ullAvailPageFile<UINT64(t.w)*t.h*40+(256ull<<20))
            return Fail(s,"proof reserve",E_OUTOFMEMORY);
        try {visible.resize(UINT64(t.w)*t.h);}
        catch(...){return Fail(s,"visibility memory",E_OUTOFMEMORY);}
        for(UINT i=0;i<7;++i) {
            if(i==4)continue;
            D3D11_TEXTURE2D_DESC desc{};t.actual[i]->GetDesc(&desc);
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
            if(!trial[i].Open(d,device,desc,s))return false;
            if(i==witness) {
                desc.BindFlags=desc.MiscFlags=0;
                MARK_HR(d->CreateTexture2D(&desc,nullptr,&prior),"proof baseline");
            }
        }
        return true;
    }
    bool Read(ID3D11DeviceContext* c,ID3D11Device* d,const Targets& t,Stats& s) noexcept {
        for(UINT step=0;step<7;++step) {
            const UINT i=step<2?(step^witness):step;
            if(i==4)continue;
            D3D11_TEXTURE2D_DESC desc{};t.actual[i]->GetDesc(&desc);
            desc.BindFlags=desc.MiscFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.Usage=D3D11_USAGE_STAGING;
            desc.Height=(std::min)(desc.Height,128u);
            ComPtr<ID3D11Texture2D> staging[3];const UINT count=i==witness?3:2;
            for(UINT j=0;j<count;++j)MARK_HR(d->CreateTexture2D(&desc,nullptr,&staging[j]),"staging strip");
            ID3D11Texture2D* source[]{t.actual[i].Get(),trial[i].bridge.Get(),prior.Get()};
            const UINT bytes=t.w*sizes[i];
            for(UINT y=0;y<t.h;y+=desc.Height) {
                const UINT rows=(std::min)(desc.Height,t.h-y);
                const D3D11_BOX area{0,y,0,t.w,y+rows,1};
                for(UINT j=0;j<count;++j)crew::coverage::Host11(crew::coverage::HostStage::marks,c).CopySubresourceRegion(staging[j].Get(),0,0,0,0,source[j],0,&area);
                D3D11_MAPPED_SUBRESOURCE map[3]{};
                for(UINT j=0;j<count;++j) {
                    const auto hr=c->Map(staging[j].Get(),0,D3D11_MAP_READ,0,&map[j]);
                    if(FAILED(hr)) {
                        while(j)c->Unmap(staging[--j].Get(),0);
                        return Fail(s,"proof map",hr);
                    }
                }
                for(UINT row=0;row<rows;++row) {
                    auto line=[&](UINT j){return static_cast<const BYTE*>(map[j].pData)+map[j].RowPitch*row;};
                    const auto* a=line(0);const auto* b=line(1);
                    auto* coverage=visible.data()+UINT64(y+row)*t.w;
                    if(i==witness)for(UINT j=0;j<bytes;j+=sizes[i]) {
                        const bool original=std::memcmp(a+j,line(2)+j,sizes[i])!=0;
                        const bool candidate=std::memcmp(b+j,line(2)+j,sizes[i])!=0;
                        coverage[j/sizes[i]]=original && candidate;
                        s.changed+=original;s.colour.visibilityChanges+=original!=candidate;
                    }
                    s.compared+=bytes;
                    if(!std::memcmp(a,b,bytes))continue;
                    s.differing|=1u<<i;
                    for(UINT j=0;j<bytes;j+=sizes[i])if(std::memcmp(a+j,b+j,sizes[i])) {
                        const UINT x=j/sizes[i];
                        if(!s.different){s.x=x;s.y=y+row;s.plane=i;}
                        UINT delta=0;for(UINT k=0;k<sizes[i];++k)delta+=a[j+k]!=b[j+k];
                        s.different+=delta;
                        // Colour and normal rounding is allowed only on
                        // pixels independently covered by both executions.
                        // Keep alpha, position, IDs and extra targets exact.
                        const bool alpha=i==2 && std::memcmp(a+j+6,b+j+6,2);
                        s.colour.Record(coverage[x] && !alpha?i:8u,a+j,b+j,delta);
                    }
                }
                for(UINT j=0;j<count;++j)c->Unmap(staging[j].Get(),0);
            }
        }
        return (!s.different || s.colour.Safe(s.different,s.differing)) || Fail(s,"material output",E_FAIL);
    }
};
struct Block {
    ID3D11Buffer* object=nullptr;
    UINT bytes=0,offset=0;
};
}
struct Renderer::Impl {
    retire12::ReturnFence retirement;
    static constexpr UINT maxTransfer=2u<<20;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11Buffer> pool,linear;
    ComPtr<ID3D11Texture2D> tiled,atlas;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Resource> transfer,packed;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12DescriptorHeap> zHeap,rtHeap;
    UINT64 serial=0,producer=0,generation=0;
    bool closed=false;
    UINT tiles=0,count=0,used=0,entries=0,approved=0,misses=0;
    UINT qualifiedW=0,qualifiedH=0;
    Request first{};
    Targets target;
    Packet packets[ring];
    Pipeline pipelines[48];
    Draw items[cap];
    Frozen snapshots[cap];
    Block blocks[cap*7];
    std::vector<Sample> images;
    ~Impl() noexcept {
        // A pool release can unmap a tile still queued for copy-back
        // after the D3D12 completion signal. Drain on the owning D3D11
        // context at renderer retirement, never during a regular frame.
        if(producer && SUCCEEDED(graphics->GetDeviceRemovedReason()) && SUCCEEDED(device->GetDeviceRemovedReason())) {
            if(SUCCEEDED(crew::coverage::Host11(crew::coverage::HostStage::marks,dc).Signal(ready11.Get(),producer+1))) {
                crew::coverage::Host11(crew::coverage::HostStage::marks,dc).Flush();ready->SetEventOnCompletion(producer+1,nullptr);
            } else if(serial && done->GetCompletedValue()<serial) {
                crew::coverage::Host11(crew::coverage::HostStage::marks,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
            }
        }
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        MARK_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        MARK_HR(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Buffer(ComPtr<ID3D12Resource>& buffer,UINT bytes,D3D12_RESOURCE_FLAGS flags,bool upload,Stats& s) noexcept {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=upload?D3D12_HEAP_TYPE_UPLOAD:D3D12_HEAP_TYPE_DEFAULT;
        hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=bytes;d.Height=d.SampleDesc.Count=d.DepthOrArraySize=d.MipLevels=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=flags;
        MARK_HR(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,upload?D3D12_RESOURCE_STATE_GENERIC_READ:
                  D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&buffer)),"buffer");
        return true;
    }
    bool Transport(UINT capacity,Stats& s) noexcept {
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 options{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{DXGI_FORMAT_R32_UINT,0};
        MARK_HR(graphics->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&options,sizeof(options)),"options");
        MARK_HR(graphics->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&support,sizeof(support)),"tile format");
        if(options.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 ||
           !(support.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))return Fail(s,"tiles",DXGI_ERROR_UNSUPPORTED);
        D3D11_BUFFER_DESC b{};b.ByteWidth=capacity*tile;b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        MARK_HR(graphics->CreateBuffer(&b,nullptr,&pool),"pool");
        b.MiscFlags=0;MARK_HR(graphics->CreateBuffer(&b,nullptr,&linear),"linear");
        D3D11_TEXTURE2D_DESC t{};t.Width=side;t.Height=capacity*side;t.Format=DXGI_FORMAT_R32_UINT;
        t.ArraySize=t.MipLevels=t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        t.MiscFlags=D3D11_RESOURCE_MISC_TILED;
        MARK_HR(graphics->CreateTexture2D(&t,nullptr,&tiled),"tile");
        D3D11_PACKED_MIP_DESC mip{};D3D11_TILE_SHAPE shape{};D3D11_SUBRESOURCE_TILING sub{};
        UINT total=0,n=1;
        graphics->GetResourceTiling(tiled.Get(),&total,&mip,&shape,&n,0,&sub);
        if(total!=capacity || n!=1 || mip.NumPackedMips || shape.WidthInTexels!=side ||
           shape.HeightInTexels!=side || shape.DepthInTexels!=1 || sub.WidthInTiles!=1 ||
           sub.HeightInTiles!=capacity || sub.DepthInTiles!=1 || sub.StartTileIndexInOverallResource)
            return Fail(s,"tile shape");
        const UINT offset=0;
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE area{capacity,FALSE,0,0,0};
        MARK_HR(dc->UpdateTileMappings(tiled.Get(),1,&origin,&area,pool.Get(),1,nullptr,&offset,&capacity,0),"tile map");
        t.MiscFlags=post12::kSharedFlags;t.BindFlags|=D3D11_BIND_RENDER_TARGET;
        MARK_HR(graphics->CreateTexture2D(&t,nullptr,&atlas),"atlas");
        if(!post12::AttachShared(atlas.Get()) || !post12::BorrowShared(atlas.Get(),device.Get(),&transfer))
            return Fail(s,"atlas import",E_NOINTERFACE);
        tiles=capacity;
        return Buffer(packed,capacity*tile,D3D12_RESOURCE_FLAG_NONE,false,s);
    }
    bool Init(ID3D11DeviceContext* context,Stats& s) noexcept {
        owner=context;
        MEMORYSTATUSEX mem{};mem.dwLength=sizeof(mem);
        if(!GlobalMemoryStatusEx(&mem) || mem.ullAvailPageFile<UINT64(maxTransfer)*8+(128ull<<20))
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        const HMODULE runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        MARK_HR(base.As(&graphics),"device5");
        MARK_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
                         D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        MARK_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"isolated state");
        MARK_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;


        D3D12_ROOT_PARAMETER params[6]{};
        constexpr UINT cbSlots[]{0,1,0,2};
        for(UINT i=0;i<4;++i) {
            params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[i].Descriptor={cbSlots[i],0};
            params[i].ShaderVisibility=i<2?D3D12_SHADER_VISIBILITY_VERTEX:D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_DESCRIPTOR_RANGE ranges[]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,6,0,0,0},
                                        {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,4,0,0,0}};
        for(UINT i=0;i<2;++i) {
            auto& t=params[4+i];t.ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            t.DescriptorTable={1,&ranges[i]};t.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=6;root.pParameters=params;
        root.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> blob;
        MARK_HR(serialize(&root,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"root serialize");
        MARK_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&signature)),"root");
        D3D12_DESCRIPTOR_HEAP_DESC h{};h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;h.NumDescriptors=ring;
        MARK_HR(device->CreateDescriptorHeap(&h,IID_PPV_ARGS(&zHeap)),"depth heap");
        h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;h.NumDescriptors=ring*7;
        MARK_HR(device->CreateDescriptorHeap(&h,IID_PPV_ARGS(&rtHeap)),"render target heap");
        return Transport(maxTransfer/tile,s);
    }
    bool Current() const noexcept {
        return first.Current() && first.surfaces && generation && generation==first.surfaces->Generation(owner.Get());
    }
    bool PipelineFor(Draw& a,Stats& s) noexcept {
        for(auto& p:pipelines) {
            if(!p.object) {
                if(!p.Create(device.Get(),signature.Get(),a.state,s))return false;
            } else if(!p.key.Same(a.state))continue;
            a.pso=p.object.Get();return true;
        }
        return Fail(s,"PSO limit");
    }
    bool Plan(ID3D11Buffer* b,UINT& offset,bool shared,Stats& s) noexcept {
        if(shared)for(UINT i=0;i<entries;++i)if(blocks[i].object==b){offset=blocks[i].offset;return true;}
        const UINT bytes=Width(b);
        offset=(used+255u)&~255u;
        if(!bytes || entries>=cap*7 || offset>=maxTransfer || bytes>maxTransfer-offset)return Fail(s,"packet capacity");
        blocks[entries++]={b,bytes,offset};used=offset+bytes;
        return true;
    }
    bool Resolve(Draw& a,UINT slot,Stats& s) noexcept {
        const auto& m=*a.state.material;
        const int role=slot+1==m.textures?2:
            m.id==3?(slot==2?1:-1):slot==0?0:(m.id==2 && slot==3)?1:-1;
        ComPtr<ID3D11Resource> storage;a.sources[slot]->GetResource(&storage);
        ComPtr<ID3D11Texture2D> texture;MARK_HR(storage.As(&texture),"material image");
        for(UINT i=0;i<images.size();++i)if(images[i].original.Get()==texture.Get()) {
            if(images[i].role!=role)return Fail(s,"material role");
            a.texture[slot]=i;return true;
        }
        D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        const auto& v=a.srv[slot];
        if(desc.ArraySize!=1 || desc.SampleDesc.Count!=1 || desc.SampleDesc.Quality ||
           (desc.Usage!=D3D11_USAGE_DEFAULT && desc.Usage!=D3D11_USAGE_IMMUTABLE) || desc.CPUAccessFlags)
            return Fail(s,"material shape");
        Sample sample;sample.original=texture;sample.role=role;
        if(role>=0) {
            if(v.Texture2D.MostDetailedMip || desc.Width!=target.w || desc.Height!=target.h ||
               desc.MipLevels!=1 || v.Format!=decal12::outputs[role] ||
               !first.surfaces->Borrow(owner.Get(),generation,UINT(role),texture.Get(),device.Get(),&sample.image.gpu))
                return Fail(s,"stale surfaces");
            s.inputs|=1u<<role;
        } else if(!post12::BorrowShared(texture.Get(),device.Get(),&sample.image.gpu) &&
                  !(desc.Usage==D3D11_USAGE_IMMUTABLE &&
                    post12::FindImmutable12(texture.Get(),device.Get(),desc,desc.ArraySize,desc.Format,&sample.image.gpu))) {
            if(images.size()>=48)return Fail(s,"texture limit");
            sample.cacheImmutable=desc.Usage==D3D11_USAGE_IMMUTABLE;
            switch(v.Format) {
            case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8G8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM:
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:case DXGI_FORMAT_BC2_UNORM:
            case DXGI_FORMAT_BC2_UNORM_SRGB:case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:break;
            default:return Fail(s,"unsupported texture");
            }
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            if(ReusesImage(sample.cacheImmutable)) {
                for(auto& p:packets) {
                    for(const auto& previous:p.input)if(previous.bridge) {
                        D3D11_TEXTURE2D_DESC t{};previous.bridge->GetDesc(&t);
                        if(t.Width!=desc.Width || t.Height!=desc.Height || t.MipLevels!=desc.MipLevels || t.Format!=desc.Format)continue;
                        bool busy=false;
                        for(const auto& current:images)if(current.image.bridge.Get()==previous.bridge.Get()){busy=true;break;}
                        if(!busy){sample.image=previous;break;}
                    }
                    if(sample.image.bridge)break;
                }
            }
            if(!sample.image.bridge && !sample.image.Open(graphics.Get(),device.Get(),desc,s))return false;
            ++s.uploads;
        }
        for(const auto& destination:target.alias)
            if(sample.image.gpu.Get()==destination.Get())return Fail(s,"read/write alias");
        a.texture[slot]=UINT(images.size());
        try {images.push_back(std::move(sample));}catch(...){return Fail(s,"material storage",E_OUTOFMEMORY);}
        return true;
    }
    bool Push(const Request& request,Stats& s) noexcept {
        if(closed || count>=cap)return Fail(s,"group unavailable");
        if(!count){first=request;generation=first.surfaces->Generation(owner.Get());}
        if(!Current() || request.session!=first.session || request.surfaces!=first.surfaces)return Fail(s,"lease",E_ABORT);
        if(!target.Get(owner.Get(),device.Get(),s))return false;
        Draw item;auto& frozen=snapshots[count];
        if(!item.Capture(request,dc.Get(),graphics.Get(),frozen,s) || !PipelineFor(item,s))return false;
        for(UINT i=0;i<4;++i)if(!Plan(frozen.cb[i].Get(),item.cb[i],false,s))return false;
        if(!Plan(item.vb.Get(),item.stream,true,s) || !Plan(item.ib.Get(),item.indices,true,s) ||
           (item.rain && !Plan(item.rain.Get(),item.rainOffset,true,s)))return false;
        for(UINT i=0;i<item.state.material->textures;++i)if(!Resolve(item,i,s))return false;
        s.mask|=1u<<item.state.material->id;
        items[count++]=std::move(item);s.recorded=count;s.bytes=used;return true;
    }
    void Replay(Stats& s) noexcept {
        if(!count)return;
        Isolation scope(dc.Get(),isolated.Get());
        ID3D11RenderTargetView* rt[7]{};for(UINT i=0;i<7;++i)rt[i]=target.views[i].Get();
        dc->OMSetRenderTargets(7,rt,target.dsv.Get());
        for(UINT i=0;i<count;++i)items[i].Replay(dc.Get(),snapshots[i]);
        s.original+=count;
    }
    void Clear() noexcept {
        while(count)items[--count]={};
        first={};target={};entries=used=0;generation=0;images.clear();
    }
    bool Reserve(Packet& p,Proof* proof,Stats& s) noexcept {
        if(!p.depth.bridge || p.depth.gpu->GetDesc().Width!=target.w || p.depth.gpu->GetDesc().Height!=target.h) {
            p.depth={};
            for(const auto& q:packets)if(q.depth.bridge) {
                const auto d=q.depth.gpu->GetDesc();
                if(d.Width==target.w && d.Height==target.h){p.depth=q.depth;break;}
            }
            if(!p.depth.bridge) {
                D3D11_TEXTURE2D_DESC desc{};target.depth->GetDesc(&desc);
                desc.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
                if(!p.depth.Open(graphics.Get(),device.Get(),desc,s))return false;
            }
        }
        // All six original PS signatures declare o4. The engine leaves
        // this position/ID slot unbound. Keep a write-disabled private
        // R8 target so the PSO still has a legal typed output there.
        if(!p.discard.bridge || p.discard.gpu->GetDesc().Width!=target.w || p.discard.gpu->GetDesc().Height!=target.h) {
            p.discard={};
            for(const auto& q:packets)if(q.discard.bridge) {
                const auto d=q.discard.gpu->GetDesc();
                if(d.Width==target.w && d.Height==target.h){p.discard=q.discard;break;}
            }
            if(!p.discard.bridge) {
                D3D11_TEXTURE2D_DESC d{};d.Width=target.w;d.Height=target.h;
                d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R8_UNORM;
                d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
                if(!p.discard.Open(graphics.Get(),device.Get(),d,s))return false;
            }
        }
        for(UINT i=0;i<7;++i)p.targets[i]=i==4?p.discard.gpu:proof?proof->trial[i].gpu:target.alias[i];
        if(p.capacity<count) {
            p.capacity=0;
            D3D12_DESCRIPTOR_HEAP_DESC h{};h.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;h.NumDescriptors=count*6;
            MARK_HR(device->CreateDescriptorHeap(&h,IID_PPV_ARGS(p.views.ReleaseAndGetAddressOf())),"views");
            h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;h.NumDescriptors=count*4;
            MARK_HR(device->CreateDescriptorHeap(&h,IID_PPV_ARGS(p.samplers.ReleaseAndGetAddressOf())),"samplers");
            p.capacity=count;
        }
        try {
            p.input.clear();p.input.reserve(images.size());
            for(const auto& a:images)p.input.push_back(a.image);
        }catch(...){return Fail(s,"descriptor lifetime",E_OUTOFMEMORY);}
        return true;
    }
    void DrawItem(ID3D12GraphicsCommandList* list,const Packet& p,UINT i) noexcept {
        auto& a=items[i];list->SetPipelineState(a.pso);
        const UINT viewStep=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto cpu=p.views->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=i*6*viewStep;
        auto gpu=p.views->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=i*6*viewStep;
        for(UINT n=0;n<6;++n) {
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            ID3D12Resource* data=nullptr;
            if(n==4 && a.rain) {
                v.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;v.Buffer.StructureByteStride=4;
                v.Buffer.NumElements=a.rainCount;
                const auto& view=a.srv[4];
                v.Buffer.FirstElement=a.rainOffset/4+(view.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX?
                                                     view.BufferEx.FirstElement:view.Buffer.FirstElement);
                data=packed.Get();
            } else {
                v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
                if(n<a.state.material->textures) {
                    v.Format=a.srv[n].Format;v.Texture2D.MostDetailedMip=a.srv[n].Texture2D.MostDetailedMip;
                    v.Texture2D.MipLevels=a.srv[n].Texture2D.MipLevels;
                    data=p.input[a.texture[n]].gpu.Get();
                } else {v.Format=DXGI_FORMAT_R8G8B8A8_UNORM;v.Texture2D.MipLevels=1;}
            }
            device->CreateShaderResourceView(data,&v,cpu);cpu.ptr+=viewStep;
        }
        list->SetGraphicsRootDescriptorTable(4,gpu);
        const UINT filterStep=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        cpu=p.samplers->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=i*4*filterStep;
        gpu=p.samplers->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=i*4*filterStep;
        for(UINT n=0;n<4;++n) {
            D3D11_SAMPLER_DESC original{};a.samplers[n<a.state.material->samplers?n:0]->GetDesc(&original);
            D3D12_SAMPLER_DESC f{};f.Filter=D3D12_FILTER(original.Filter);
            f.AddressU=D3D12_TEXTURE_ADDRESS_MODE(original.AddressU);f.AddressV=D3D12_TEXTURE_ADDRESS_MODE(original.AddressV);
            f.AddressW=D3D12_TEXTURE_ADDRESS_MODE(original.AddressW);f.MipLODBias=original.MipLODBias;
            f.MaxAnisotropy=original.MaxAnisotropy;f.ComparisonFunc=D3D12_COMPARISON_FUNC(original.ComparisonFunc);
            std::memcpy(f.BorderColor,original.BorderColor,sizeof f.BorderColor);
            f.MinLOD=original.MinLOD;f.MaxLOD=original.MaxLOD;
            device->CreateSampler(&f,cpu);cpu.ptr+=filterStep;
        }
        list->SetGraphicsRootDescriptorTable(5,gpu);
        const auto base=packed->GetGPUVirtualAddress();
        for(UINT j=0;j<4;++j)list->SetGraphicsRootConstantBufferView(j,base+a.cb[j]);
        const auto& o=a.viewport;
        const D3D12_VIEWPORT v{o.TopLeftX,o.TopLeftY,o.Width,o.Height,o.MinDepth,o.MaxDepth};
        list->RSSetViewports(1,&v);list->RSSetScissorRects(1,&a.scissor);
        list->OMSetBlendFactor(a.factors);list->OMSetStencilRef(a.ref);
        const D3D12_VERTEX_BUFFER_VIEW vb{base+a.stream+a.vo,Width(a.vb.Get())-a.vo,a.stride};
        const D3D12_INDEX_BUFFER_VIEW ib{base+a.indices+a.io,Width(a.ib.Get())-a.io,a.state.format};
        list->IASetPrimitiveTopology(a.state.topology);list->IASetVertexBuffers(0,1,&vb);list->IASetIndexBuffer(&ib);
        list->DrawIndexedInstanced(a.count,1,0,0,0);
    }
    UINT Tiles() const noexcept {return (used+tile-1)/tile;}
    bool Record(Packet& p,UINT slot,Stats& s) noexcept {
        constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(p.list) {
            MARK_HR(p.allocator->Reset(),"allocator reset");
            MARK_HR(p.list->Reset(p.allocator.Get(),nullptr),"list reset");
        } else {
            MARK_HR(device->CreateCommandAllocator(direct,IID_PPV_ARGS(&p.allocator)),"allocator");
            MARK_HR(device->CreateCommandList(0,direct,p.allocator.Get(),nullptr,IID_PPV_ARGS(&p.list)),"list");
        }
        auto* l=p.list.Get();
        D3D12_TEXTURE_COPY_LOCATION tex{},buffer{};
        tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;tex.pResource=transfer.Get();
        buffer.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;buffer.pResource=packed.Get();
        buffer.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,side,side*Tiles(),1,side*4};
        const D3D12_BOX box{0,0,0,side,side*Tiles(),1};
        Change(l,transfer.Get(),common,copyFrom);Change(l,packed.Get(),common,copyTo);
        l->CopyTextureRegion(&buffer,0,0,0,&tex,&box);
        const auto read=D3D12_RESOURCE_STATE_INDEX_BUFFER|D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER|readTexture;
        Change(l,transfer.Get(),copyFrom,common);Change(l,packed.Get(),copyTo,read);
        for(const auto& image:p.input)Change(l,image.gpu.Get(),common,readTexture);
        for(const auto& out:p.targets)if(out)Change(l,out.Get(),common,D3D12_RESOURCE_STATE_RENDER_TARGET);
        Change(l,p.depth.gpu.Get(),common,D3D12_RESOURCE_STATE_DEPTH_READ);
        auto depth=zHeap->GetCPUDescriptorHandleForHeapStart();
        depth.ptr+=slot*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D32_FLOAT;dv.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        dv.Flags=D3D12_DSV_FLAG_READ_ONLY_DEPTH;
        device->CreateDepthStencilView(p.depth.gpu.Get(),&dv,depth);
        const auto step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        auto firstOutput=rtHeap->GetCPUDescriptorHandleForHeapStart();firstOutput.ptr+=slot*step*7;
        auto handle=firstOutput;
        for(UINT i=0;i<7;++i) {
            D3D12_RENDER_TARGET_VIEW_DESC d{};d.Format=i==4?DXGI_FORMAT_R8_UNORM:formats[i];d.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
            device->CreateRenderTargetView(p.targets[i].Get(),&d,handle);handle.ptr+=step;
        }
        l->OMSetRenderTargets(7,&firstOutput,TRUE,&depth);
        l->SetGraphicsRootSignature(signature.Get());
        ID3D12DescriptorHeap* heaps[]{p.views.Get(),p.samplers.Get()};l->SetDescriptorHeaps(2,heaps);
        for(UINT i=0;i<count;++i)DrawItem(l,p,i);
        Change(l,p.depth.gpu.Get(),D3D12_RESOURCE_STATE_DEPTH_READ,common);
        for(const auto& out:p.targets)if(out)Change(l,out.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,common);
        for(const auto& image:p.input)Change(l,image.gpu.Get(),readTexture,common);
        Change(l,packed.Get(),read,common);
        MARK_HR(l->Close(),"close");
        return true;
    }
    bool Submit(Packet& packet,Proof* proof,Stats& s) noexcept {
        retirement.touched=true;
        Isolation scope(dc.Get(),isolated.Get());
        for(UINT i=0;i<entries;++i)crew::coverage::Host11(crew::coverage::HostStage::marks,dc).CopySubresourceRegion(linear.Get(),0,blocks[i].offset,0,0,blocks[i].object,0,nullptr);
        const D3D11_TILED_RESOURCE_COORDINATE origin{};
        const D3D11_TILE_REGION_SIZE region{Tiles(),FALSE,0,0,0};
        const D3D11_BOX box{0,0,0,side,side*Tiles(),1};
        crew::coverage::Host11(crew::coverage::HostStage::marks,dc).CopyTiles(tiled.Get(),&origin,&region,linear.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
        crew::coverage::Host11(crew::coverage::HostStage::marks,dc).CopySubresourceRegion(atlas.Get(),0,0,0,0,tiled.Get(),0,&box);
        crew::coverage::Host11(crew::coverage::HostStage::marks,dc).CopyResource(packet.depth.bridge.Get(),target.depth.Get());
        for(const auto& entry:images)if(entry.image.bridge)crew::coverage::Host11(crew::coverage::HostStage::marks,dc).CopyResource(entry.image.bridge.Get(),entry.original.Get());
        if(proof) {
            crew::coverage::Host11(crew::coverage::HostStage::marks,dc).CopyResource(proof->prior.Get(),target.actual[proof->witness].Get());
            for(UINT i=0;i<7;++i)if(i!=4)crew::coverage::Host11(crew::coverage::HostStage::marks,dc).CopyResource(proof->trial[i].bridge.Get(),target.actual[i].Get());
        }
        const auto next=++producer;
        // The same immediate context already queued Wait for the exact
        // decal image publication. This single edge orders every input.
        MARK_HR(crew::coverage::Host11(crew::coverage::HostStage::marks,dc).Signal(ready11.Get(),next),"producer signal");crew::coverage::Host11(crew::coverage::HostStage::marks,dc).Flush();
        MARK_HR(queue->Wait(ready.Get(),next),"producer wait");
        if(!Current())return Fail(s,"revoked",E_ABORT);
        retirement.unconfirmed=true;
        ID3D12CommandList* list=packet.list.Get();queue->ExecuteCommandLists(1,&list);
        s.executed=count;s.proof=proof!=nullptr;
        for(auto& entry:images) {
            if(!entry.cacheImmutable || !entry.original || !entry.image.bridge || !entry.image.gpu)continue;
            post12::StoreImmutable12(entry.original.Get(),entry.image.gpu.Get());
            // The cache owns this copy now. Keep the native reference for the
            // GPU, drop every writable alias so no later group can fill it.
            for(auto& item:packets)for(auto& input:item.input)
                if(input.bridge.Get()==entry.image.bridge.Get())input.bridge.Reset();
            entry.image.bridge.Reset();
        }
        const auto signal=queue->Signal(done.Get(),next);
        if(FAILED(signal)) {
            // A directly blended list is never re-issued after submission.
            // Retire outstanding work only in the failed synchronization path.
            ++producer;closed=true;
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),producer)) &&
               SUCCEEDED(ready->SetEventOnCompletion(producer,nullptr))) {
                retirement.unconfirmed=false;if(!proof)s.committed=count;
            }
            return Fail(s,"consumer signal",signal);
        }
        serial=packet.complete=next;
        retirement.unconfirmed=false;
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::marks,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            closed=true;
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(done->SetEventOnCompletion(next,nullptr)) && !proof)
                s.committed=count;
            return Fail(s,"consumer wait",wait);
        }
        if(!proof)s.committed=count;
        return true;
    }
    bool Execute(Stats& s) noexcept {
        if(!Current())return Fail(s,"expired",E_ABORT);
        const auto doneValue=done->GetCompletedValue();
        if(doneValue==UINT64_MAX || FAILED(graphics->GetDeviceRemovedReason()) || FAILED(device->GetDeviceRemovedReason())) {
            closed=true;return Fail(s,"device removed",DXGI_ERROR_DEVICE_REMOVED);
        }
        UINT slot=0;while(slot<ring && packets[slot].complete>doneValue)++slot;
        if(slot==ring)return Fail(s,"busy",DXGI_ERROR_WAS_STILL_DRAWING);
        auto& p=packets[slot];
        if(target.w!=qualifiedW || target.h!=qualifiedH) {
            approved=misses=0;qualifiedW=target.w;qualifiedH=target.h;
        }
        const bool checking=(s.mask&approved)!=s.mask;
        if(checking && misses>=3 && misses++%120)return Fail(s,"await coverage",S_FALSE);
        Proof proof;
        if(checking && !proof.Init(graphics.Get(),device.Get(),target,s))return false;
        if(!Reserve(p,checking?&proof:nullptr,s))return false;
        if(!Record(p,slot,s)){p=Packet{};closed=true;return false;}
        if(!Submit(p,checking?&proof:nullptr,s))return false;
        if(!checking){s.approved=true;return true;}
        Replay(s);
        Isolation guard(dc.Get(),isolated.Get());
        const bool read=proof.Read(dc.Get(),graphics.Get(),target,s);
        for(auto& out:p.targets)out.Reset();
        if(!read){closed=true;return false;}
        if(!Current())return Fail(s,"expired proof",E_ABORT);
        if(!s.Qualified()){++misses;return Fail(s,"no coverage",S_FALSE);}
        approved|=s.mask;misses=0;s.approved=true;
        return true;
    }
    void Abort(Stats& s) noexcept {
        if(!s.original && (!s.executed || s.proof))Replay(s);
        Clear();
    }
};
Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
bool Renderer::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!state_)return true;
    auto& p=*state_;
    if(p.count || !p.retirement.Poll(context,p.owner.Get(),p.dc.Get(),p.ready.Get(),p.ready11.Get(),p.done.Get(),p.serial))
        return false;
    p.producer=0;Reset();return true;
}
void Renderer::Reset() noexcept {
    if(state_ && state_->count){Stats s{};state_->Abort(s);}
    state_.reset();
}
bool Renderer::Add(const Request& r,Stats& s) noexcept {
    if(state_ && (state_->owner.Get()!=r.context || state_->retirement.tail)) {
        state_->Abort(s);
        return Fail(s,"context changed",E_ABORT);
    }
    if(!r.context || !r.surfaces || !r.Current() || !r.surfaces->Generation(r.context) ||
       r.context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE) {
        if(state_)state_->Abort(s);
        return Fail(s,"no current decal surfaces",E_ABORT);
    }
    if(!state_) {
        state_.reset(new(std::nothrow) Impl);
        if(!state_)return Fail(s,"storage",E_OUTOFMEMORY);
        if(!state_->Init(r.context,s)){state_->closed=true;return false;}
    }
    if(!state_->Push(r,s)){state_->Abort(s);return false;}
    return true;
}
void Renderer::Finish(Stats& s) noexcept {
    if(!state_ || !state_->count)return;
    if(!state_->Execute(s))state_->Abort(s);else state_->Clear();
}
void Renderer::Cancel(Stats& s) noexcept {
    if(state_)state_->Abort(s);
}
#undef MARK_HR
