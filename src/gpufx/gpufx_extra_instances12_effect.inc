// efs::common::ren::quad::Texture uses an indexed draw without IA vertex
// streams. The shader fetches mesh and instance data from four structured
// VS views. Preserve their ranges and the original index order; never
// reinterpret the transforms as map bones or a CPU billboard stream.
namespace effect {
namespace {
constexpr UINT fields=14,cbN=5,vsFirst=5,lightFirst=9,indexField=13;
constexpr UINT views=17,proofFirst=13;
constexpr DXGI_FORMAT hdrFormat=DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr UINT counterBytes=16*sizeof(UINT);
constexpr auto shaderRead=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto shaderWrite=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
struct Input {
    ComPtr<ID3D11Buffer> data;
    UINT from=0,size=0,at=0,step=0;
};
struct Identity {
    ProgramState state;
    ComPtr<ID3D11ShaderResourceView> maps[4];
    ComPtr<ID3D11SamplerState> samplers[2];
    ComPtr<ID3D11Texture2D> colour,z;
    ComPtr<ID3D11Buffer> ib;
    const Profile* profile=nullptr;
    DXGI_FORMAT format{};
    D3D11_PRIMITIVE_TOPOLOGY primitive{};
    bool Same(const Identity& b) const noexcept {
        if(!profile || profile!=b.profile || !state.Same(b.state) || primitive!=b.primitive ||
           format!=b.format || colour.Get()!=b.colour.Get() || z.Get()!=b.z.Get() || ib.Get()!=b.ib.Get())return false;
        for(UINT i=0;i<4;++i)if(maps[i].Get()!=b.maps[i].Get())return false;
        for(UINT i=0;i<2;++i)if(samplers[i].Get()!=b.samplers[i].Get())return false;
        return true;
    }
};
struct Draw {
    Identity key;
    Input inputs[fields];
    Material sampled[4];
    D3D11_VIEWPORT viewport{};
    D3D11_RECT clip{};
    D3D11_DEPTH_STENCIL_DESC depthState{};
    D3D11_RENDER_TARGET_BLEND_DESC blend{};
    D3D11_RASTERIZER_DESC raster{};
    FLOAT factors[4]{};
    UINT count=0,copies=0,packed=0;

    bool Structured(ID3D11DeviceContext* host,bool vs,UINT i,Result& result) noexcept {
        auto& e=result.packet;
        ComPtr<ID3D11ShaderResourceView> view;
        if(vs)host->VSGetShaderResources(i,1,&view);
        else host->PSGetShaderResources(key.profile->Textures()+i,1,&view);
        if(!view)return Fail(e,vs?"absent VS view":"absent light view");
        D3D11_SHADER_RESOURCE_VIEW_DESC d{};view->GetDesc(&d);
        const bool extended=d.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
        if(d.Format!=DXGI_FORMAT_UNKNOWN || (extended ? d.BufferEx.Flags!=0 :
           d.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER))return Fail(e,"structured view");
        const UINT first=extended?d.BufferEx.FirstElement:d.Buffer.FirstElement;
        const UINT n=extended?d.BufferEx.NumElements:d.Buffer.NumElements;
        auto& block=inputs[(vs?vsFirst:lightFirst)+i];
        ComPtr<ID3D11Resource> resource;view->GetResource(&resource);
        INSTANCE_HR(resource.As(&block.data),"structured buffer");
        const auto b=Describe(block.data.Get());
        const UINT stride=b.StructureByteStride;
        result.structured[(vs?0:4)+i]=stride;
        if(!(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
           !(vs?VertexRange(i,stride,first,n,b.ByteWidth,copies):forward::Structured(i,stride,first,n,b.ByteWidth)))
            return Fail(e,vs?"VS range":"cluster range");
        block.step=stride;block.from=first*stride;block.size=n*stride;
        if(!vs)e.lightBytes+=block.size;
        return true;
    }
    bool Capture(ID3D11DeviceContext4* host,Result& result) noexcept {
        auto& e=result.packet;
        auto& s=key.state;
        host->VSGetShader(&s.vs,nullptr,nullptr);host->PSGetShader(&s.ps,nullptr,nullptr);
        Signature vs{},ps{};
        if(!Read(s.vs.Get(),kIdentifier,vs) || !Read(s.ps.Get(),kIdentifier,ps) ||
           !(key.profile=Pair(vs,ps)))return Fail(e,"unverified quad program");
        const auto& profile=*key.profile;
        result.profile=UINT(&profile-profiles);
        host->IAGetPrimitiveTopology(&key.primitive);result.topology=UINT(key.primitive);
        if(key.primitive!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST &&
           key.primitive!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)return Fail(e,"quad topology");
        ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11DomainShader> ds;ComPtr<ID3D11HullShader> hs;
        host->GSGetShader(&gs,nullptr,nullptr);host->DSGetShader(&ds,nullptr,nullptr);host->HSGetShader(&hs,nullptr,nullptr);
        BOOL p=FALSE;ComPtr<ID3D11Predicate> predicate;host->GetPredication(&predicate,&p);
        if(gs || ds || hs || predicate)return Fail(e,"conditional or extra shader stage");
        ID3D11Buffer* outputs[D3D11_SO_BUFFER_SLOT_COUNT]{};
        host->SOGetTargets(D3D11_SO_BUFFER_SLOT_COUNT,outputs);
        bool stream=false;
        for(auto* v:outputs)if(v){v->Release();stream=true;}
        if(stream)return Fail(e,"stream output");
        UINT n=1;host->RSGetViewports(&n,&viewport);
        if(n!=1 || !(viewport.Width>0 && viewport.Height>0))return Fail(e,"viewport");
        host->RSGetState(&s.raster);
        raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_BACK;raster.DepthClipEnable=TRUE;
        if(s.raster) {
            s.raster->GetDesc(&raster);
            ComPtr<ID3D11RasterizerState1> newer;
            if(SUCCEEDED(s.raster.As(&newer))) {
                D3D11_RASTERIZER_DESC1 ext{};newer->GetDesc1(&ext);
                if(ext.ForcedSampleCount)return Fail(e,"sample override");
            }
        }
        if(raster.FillMode!=D3D11_FILL_SOLID || raster.AntialiasedLineEnable)return Fail(e,"raster mode");
        if(raster.ScissorEnable){host->RSGetScissorRects(&n,&clip);if(n!=1)return Fail(e,"scissor");}
        UINT reference=0;
        host->OMGetDepthStencilState(&s.z,&reference);
        depthState.DepthEnable=TRUE;depthState.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        depthState.DepthFunc=D3D11_COMPARISON_LESS;
        if(s.z)s.z->GetDesc(&depthState);
        result.depthFlags=(UINT(depthState.DepthEnable)<<8)|(UINT(depthState.DepthWriteMask)<<4)|UINT(depthState.DepthFunc);
        if(depthState.StencilEnable || (depthState.DepthEnable && depthState.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO))
            return Fail(e,"writable depth or stencil");
        UINT sampleMask=0;
        host->OMGetBlendState(&s.blend,factors,&sampleMask);
        if(sampleMask!=UINT_MAX)return Fail(e,"masked samples");
        blend.RenderTargetWriteMask=15;
        if(s.blend) {
            D3D11_BLEND_DESC d{};s.blend->GetDesc(&d);
            if(d.AlphaToCoverageEnable)return Fail(e,"alpha to coverage");
            ComPtr<ID3D11BlendState1> modern;
            if(SUCCEEDED(s.blend.As(&modern))) {
                D3D11_BLEND_DESC1 ext{};modern->GetDesc1(&ext);
                if(ext.RenderTarget[0].LogicOpEnable)return Fail(e,"logic operations");
            }
            blend=d.RenderTarget[0];
        }
        result.blend=blend.BlendEnable?(UINT(blend.SrcBlend)<<8)|UINT(blend.DestBlend):0;
        if(!blend.RenderTargetWriteMask)return Fail(e,"no target write");
        ID3D11RenderTargetView* raw[8]{};
        ComPtr<ID3D11DepthStencilView> z;
        host->OMGetRenderTargets(8,raw,&z);
        ComPtr<ID3D11RenderTargetView> output;
        for(UINT i=0;i<8;++i)if(raw[i]) {
            result.mask|=1u<<i;
            if(i)raw[i]->Release();else output.Attach(raw[i]);
        }
        if(result.mask!=1)return Fail(e,"HDR target set");
        D3D11_RENDER_TARGET_VIEW_DESC to{};output->GetDesc(&to);
        result.format=UINT(to.Format);
        if(to.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || to.Texture2D.MipSlice || to.Format!=hdrFormat)
            return Fail(e,"HDR view");
        ComPtr<ID3D11Resource> colour;output->GetResource(&colour);
        INSTANCE_HR(colour.As(&key.colour),"colour image");
        D3D11_TEXTURE2D_DESC desc{};key.colour->GetDesc(&desc);
        e.width=desc.Width;e.height=desc.Height;
        if(desc.Format!=hdrFormat || desc.SampleDesc.Count!=1 || desc.SampleDesc.Quality || desc.ArraySize!=1 ||
           desc.MipLevels!=1 || desc.Usage!=D3D11_USAGE_DEFAULT || UINT64(desc.Width)*desc.Height>16777216)
            return Fail(e,"colour extent");
        if(!raster.ScissorEnable)clip={0,0,LONG(e.width),LONG(e.height)};
        if(depthState.DepthEnable) {
            if(!z)return Fail(e,"no depth target");
            D3D11_DEPTH_STENCIL_VIEW_DESC zd{};z->GetDesc(&zd);
            if(zd.Format!=DXGI_FORMAT_D32_FLOAT || zd.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D ||
               zd.Texture2D.MipSlice || (zd.Flags&~D3D11_DSV_READ_ONLY_DEPTH))return Fail(e,"depth view");
            ComPtr<ID3D11Resource> resource;z->GetResource(&resource);
            INSTANCE_HR(resource.As(&key.z),"depth image");
            D3D11_TEXTURE2D_DESC zdesc{};key.z->GetDesc(&zdesc);
            if(zdesc.Format!=DXGI_FORMAT_R32_TYPELESS || zdesc.Width!=e.width || zdesc.Height!=e.height ||
               zdesc.SampleDesc.Count!=1 || zdesc.SampleDesc.Quality || zdesc.ArraySize!=1 || zdesc.MipLevels!=1)
                return Fail(e,"depth extent");
        }
        auto& ib=inputs[indexField];
        host->IAGetIndexBuffer(&ib.data,&key.format,&ib.from);key.ib=ib.data;
        const auto indexDesc=Describe(ib.data.Get());
        result.indexWidth=key.format==DXGI_FORMAT_R16_UINT?2u:key.format==DXGI_FORMAT_R32_UINT?4u:0u;
        if(!result.indexWidth || ib.from%result.indexWidth || !(indexDesc.BindFlags&D3D11_BIND_INDEX_BUFFER) ||
           UINT64(count)*result.indexWidth+ib.from>indexDesc.ByteWidth)return Fail(e,"indices");
        ib.size=count*result.indexWidth;ib.step=result.indexWidth;
        constexpr UINT registerIndex[]{0,2,0,2,3};
        for(UINT i=0;i<cbN;++i)if(profile.Constants(i)) {
            auto& part=inputs[i];UINT first=0,slots=0;
            if(i<2)host->VSGetConstantBuffers1(registerIndex[i],1,&part.data,&first,&slots);
            else host->PSGetConstantBuffers1(registerIndex[i],1,&part.data,&first,&slots);
            const auto b=Describe(part.data.Get());
            result.cb[i]=b.ByteWidth;
            if(b.BindFlags!=D3D11_BIND_CONSTANT_BUFFER || first || slots<profile.Constants(i)/16 ||
               b.ByteWidth<profile.Constants(i) || b.ByteWidth>65536 || b.ByteWidth%16 ||
               (i==4 && b.ByteWidth!=forward::lightingBytes))return Fail(e,"constant range");
            part.step=256;part.size=b.ByteWidth;
        }
        for(UINT i=0;i<4;++i) {
            if(!Structured(host,true,i,result))return false;
            if(profile.lit && !Structured(host,false,i,result))return false;
        }
        for(UINT i=0;i<profile.Textures();++i) {
            auto& m=sampled[i];
            host->PSGetShaderResources(i,1,&m.view);
            if(!m.view)return Fail(e,"missing texture");
            m.view->GetDesc(&m.desc);key.maps[i]=m.view;
            if(i<profile.Samplers()) {
                host->PSGetSamplers(i,1,&m.sampler);key.samplers[i]=m.sampler;
                if(!m.sampler)return Fail(e,"missing sampler");
            }
        }
        for(UINT i=0;i<fields;++i) {
            auto& part=inputs[i];
            if(!part.size)continue;
            const auto bytes=i<cbN ? (part.size+255u)&~255u : part.size;
            part.at=forward::Place(packed,part.step,bytes,kMaxBytes);
            if(part.at==UINT_MAX)return Fail(e,"input capacity");
            packed=part.at+bytes;
        }
        e.packedBytes=packed;e.indices=UINT64(count)*copies;e.instances=copies;
        return true;
    }
};
inline ImageKind Kind(const Profile& profile,UINT slot) noexcept {
    if(!slot)return ImageKind::Colour;
    if(profile.lit && slot==1)return ImageKind::Environment;
    if(profile.lit && slot+1==profile.Textures())return ImageKind::Shadow;
    return ImageKind::ViewPosition;
}
} // namespace

void Tag(ID3D11DeviceChild* shader,const void* data,SIZE_T n) noexcept {
    if(!shader)return;
    const auto* code=Recognize(data,n);
    if(code && SUCCEEDED(shader->SetPrivateData(kCode,code->id.bytes,data)))
        shader->SetPrivateData(kIdentifier,sizeof(code->id),&code->id);
}

struct Pass::State : Images {
    using Resource=ComPtr<ID3D12Resource>;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> start11,end11;
    ComPtr<ID3D12RootSignature> graphics,compare;
    ComPtr<ID3D12PipelineState> pipeline,checker;
    ComPtr<ID3D12DescriptorHeap> srv,samplers,rtv,dsv;
    ComPtr<ID3D11Buffer> zeros;
    extra_instances12::transport::Atlas atlas;
    Link work,depthCopy,stock;
    Resource prior,counters,blank,readback;
    struct Qualified {
        Identity key;
        ComPtr<ID3D12PipelineState> pipeline;
    };
    static constexpr UINT kMaxQualified=32;
    std::vector<Qualified> qualifiedList;
    UINT stride=0,filters=0;
    UINT64 serial=0,epoch=0;
    bool active=false,blocked=false,unsignalled=false;
    retire12::ReturnFence tail;
    bool Idle() noexcept {
        if(unsignalled) {
            if(FAILED(device->GetDeviceRemovedReason()))return true;
            if(FAILED(queue->Signal(done.Get(),serial)))return false;
            unsignalled=false;
        }
        return !serial || done->GetCompletedValue()>=serial;
    }
    bool Valid() const noexcept {return geometry12::Current() && epoch==geometry12::ticket;}
    bool SignatureOf(bool checking,Evidence& e) noexcept {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(post12::Runtime12(),"D3D12SerializeRootSignature");
        if(!serialize)return Fail(e,"serialize unavailable",E_NOINTERFACE);
        const D3D12_DESCRIPTOR_RANGE ranges[]={
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,4,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,8,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,2,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,1,3,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,3,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,0}};
        D3D12_ROOT_PARAMETER parameters[8]{};
        if(!checking)for(UINT i=0;i<4;++i) {
            parameters[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
            parameters[i].Descriptor={2*(i&1),0};
            parameters[i].ShaderVisibility=i<2?D3D12_SHADER_VISIBILITY_VERTEX:D3D12_SHADER_VISIBILITY_PIXEL;
        }
        for(UINT i=0;i<(checking?2u:4u);++i) {
            auto& p=parameters[checking?i:i+4];
            p.ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable={1,&ranges[checking?i+4:i]};
            p.ShaderVisibility=checking?D3D12_SHADER_VISIBILITY_ALL:
                i?D3D12_SHADER_VISIBILITY_PIXEL:D3D12_SHADER_VISIBILITY_VERTEX;
        }
        const D3D12_ROOT_SIGNATURE_DESC desc{checking?2u:8u,parameters,0,nullptr,
            checking?D3D12_ROOT_SIGNATURE_FLAG_NONE:D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
        ComPtr<ID3DBlob> bytes;
        INSTANCE_HR(serialize(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,nullptr),"root serialize");
        auto& out=checking?compare:graphics;
        INSTANCE_HR(device->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),
                                               IID_PPV_ARGS(&out)),"root signature");
        return true;
    }
    bool MakeBuffer(UINT bytes,D3D12_HEAP_TYPE type,D3D12_RESOURCE_STATES initial,
                    D3D12_RESOURCE_FLAGS flags,Resource& target,Evidence& e) noexcept {
        D3D12_HEAP_PROPERTIES props{};props.Type=type;
        props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=bytes;d.Height=d.SampleDesc.Count=1;d.DepthOrArraySize=d.MipLevels=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;d.Flags=flags;
        INSTANCE_HR(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,initial,
                    nullptr,IID_PPV_ARGS(&target)),"proof counter buffer");
        return true;
    }
    bool Init(ID3D11DeviceContext* context,Evidence& e) noexcept {
        owner=context;epoch=geometry12::ticket;
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        INSTANCE_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        INSTANCE_HR(base.As(&host),"device5");
        INSTANCE_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared hub");
        if(!Fence(ready,start11,e) || !Fence(done,end11,e))return false;
        const auto level=base->GetFeatureLevel();
        const UINT flags=base->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        INSTANCE_HR(host->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                                                      nullptr,&isolated),"isolation");
        if(!SignatureOf(false,e) || !SignatureOf(true,e) ||
           !Heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,views,true,srv,e) ||
           !Heap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,2,true,samplers,e) ||
           !Heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1,false,rtv,e) || !Heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1,false,dsv,e))
            return false;
        stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        filters=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        INSTANCE_HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)),"allocator");
        INSTANCE_HR(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,
                                            IID_PPV_ARGS(&list)),"list");
        INSTANCE_HR(list->Close(),"close initial");
        static constexpr Byte zero[forward::lightingView-forward::lightingBytes]{};
        // The immutable copy source needs a valid bind flag on WARP,
        // just like the same lighting tail used by the map renderer.
        D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(zero);b.Usage=D3D11_USAGE_IMMUTABLE;
        b.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        const D3D11_SUBRESOURCE_DATA init{zero,0,0};
        INSTANCE_HR(host->CreateBuffer(&b,&init,&zeros),"CB3 padding");
        if(!MakeBuffer(counterBytes,D3D12_HEAP_TYPE_DEFAULT,common,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,counters,e) ||
           !MakeBuffer(counterBytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,D3D12_RESOURCE_FLAG_NONE,blank,e) ||
           !MakeBuffer(counterBytes,D3D12_HEAP_TYPE_READBACK,dst,D3D12_RESOURCE_FLAG_NONE,readback,e))return false;
        const D3D12_RANGE none{};
        void* mapped=nullptr;
        INSTANCE_HR(blank->Map(0,&none,&mapped),"clear staging");
        std::memset(mapped,0,counterBytes);blank->Unmap(0,nullptr);
        ComPtr<ID3DBlob> code;
        INSTANCE_HR(D3DCompile(ui12::trails::compare,sizeof(ui12::trails::compare)-1,"HDR coverage",nullptr,nullptr,
                               "main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,
                               &code,nullptr),"proof shader");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature=compare.Get();desc.CS={code->GetBufferPointer(),code->GetBufferSize()};
        INSTANCE_HR(device->CreateComputePipelineState(&desc,IID_PPV_ARGS(&checker)),"proof pipeline");
        return true;
    }
    static bool Bytes(ID3D11DeviceChild* shader,const Code& code,Byte* target,UINT capacity) noexcept {
        UINT n=code.id.bytes;
        return shader && n<=capacity && SUCCEEDED(shader->GetPrivateData(kCode,&n,target)) &&
            n==code.id.bytes && Stamp(target,n)==code.id.stamp;
    }
    bool Build(const Draw& drawInput,Evidence& e) noexcept {
        const auto& k=drawInput.key;
        const auto& p=*k.profile;
        Byte v[9204]{},f[15916]{};
        if(!Bytes(k.state.vs.Get(),p.vs,v,sizeof v) || !Bytes(k.state.ps.Get(),p.ps,f,sizeof f))
            return Fail(e,"quad shader identity changed");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature=graphics.Get();d.VS={v,p.vs.id.bytes};d.PS={f,p.ps.id.bytes};
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        if(k.primitive==D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)
            d.IBStripCutValue=k.format==DXGI_FORMAT_R16_UINT ? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF :
                                                            D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF;
        d.SampleMask=UINT_MAX;d.SampleDesc.Count=1;
        d.DSVFormat=k.z?DXGI_FORMAT_D32_FLOAT:DXGI_FORMAT_UNKNOWN;
        d.NumRenderTargets=1;d.RTVFormats[0]=hdrFormat;
        const auto& r=drawInput.raster;
        auto& raster=d.RasterizerState;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        auto& z=d.DepthStencilState;
        z.DepthEnable=drawInput.depthState.DepthEnable;z.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
        z.DepthFunc=D3D12_COMPARISON_FUNC(drawInput.depthState.DepthFunc);
        z.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        z.BackFace=z.FrontFace;
        const auto& in=drawInput.blend;auto& out=d.BlendState.RenderTarget[0];
        out.RenderTargetWriteMask=in.RenderTargetWriteMask;out.BlendEnable=in.BlendEnable;
        out.SrcBlend=in.BlendEnable?D3D12_BLEND(in.SrcBlend):D3D12_BLEND_ONE;
        out.DestBlend=in.BlendEnable?D3D12_BLEND(in.DestBlend):D3D12_BLEND_ZERO;
        out.BlendOp=in.BlendEnable?D3D12_BLEND_OP(in.BlendOp):D3D12_BLEND_OP_ADD;
        out.SrcBlendAlpha=in.BlendEnable?D3D12_BLEND(in.SrcBlendAlpha):D3D12_BLEND_ONE;
        out.DestBlendAlpha=in.BlendEnable?D3D12_BLEND(in.DestBlendAlpha):D3D12_BLEND_ZERO;
        out.BlendOpAlpha=in.BlendEnable?D3D12_BLEND_OP(in.BlendOpAlpha):D3D12_BLEND_OP_ADD;
        pipeline.Reset();
        INSTANCE_HR(device->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&pipeline)),"quad pipeline");
        return true;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(UINT i) const noexcept {
        auto h=srv->GetCPUDescriptorHandleForHeapStart();h.ptr+=i*stride;return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE Gpu(UINT i) const noexcept {
        auto h=srv->GetGPUDescriptorHandleForHeapStart();h.ptr+=i*stride;return h;
    }
    void ProofDescriptors() noexcept {
        D3D12_SHADER_RESOURCE_VIEW_DESC v{};
        v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;v.Texture2D.MipLevels=1;
        v.Format=hdrFormat;v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        device->CreateShaderResourceView(prior.Get(),&v,Cpu(proofFirst));
        device->CreateShaderResourceView(stock.gpu.Get(),&v,Cpu(proofFirst+1));
        device->CreateShaderResourceView(work.gpu.Get(),&v,Cpu(proofFirst+2));
        D3D12_UNORDERED_ACCESS_VIEW_DESC output{};
        output.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;output.Format=DXGI_FORMAT_R32_UINT;
        output.Buffer.NumElements=16;
        device->CreateUnorderedAccessView(counters.Get(),nullptr,&output,Cpu(proofFirst+3));
    }
    bool Targets(const Draw& x,Evidence& e) noexcept {
        if(!e.proof)return true;
        const auto area=UINT64(e.width)*e.height;
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        if(!GlobalMemoryStatusEx(&memory) || memory.ullAvailPageFile<area*28+(256ull<<20))
            return Fail(e,"effect proof budget",E_OUTOFMEMORY);
        D3D11_TEXTURE2D_DESC d{};
        d.Width=e.width;d.Height=e.height;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=hdrFormat;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        if(work.host) {
            D3D11_TEXTURE2D_DESC existing{};work.host->GetDesc(&existing);
            if(existing.Width!=d.Width || existing.Height!=d.Height){work={};depthCopy={};qualifiedList.clear();}
        }
        if(!work.host) {
            if(!work.Create(host.Get(),device.Get(),d,e)){work={};return false;}
            device->CreateRenderTargetView(work.gpu.Get(),nullptr,rtv->GetCPUDescriptorHandleForHeapStart());
        }
        if(x.key.z && !depthCopy.host) {
            auto z=d;z.Format=DXGI_FORMAT_R32_TYPELESS;
            z.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL;
            if(!depthCopy.Create(host.Get(),device.Get(),z,e)){depthCopy={};return false;}
            D3D12_DEPTH_STENCIL_VIEW_DESC d32{};
            d32.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;d32.Format=DXGI_FORMAT_D32_FLOAT;
            d32.Flags=D3D12_DSV_FLAG_READ_ONLY_DEPTH;
            device->CreateDepthStencilView(depthCopy.gpu.Get(),&d32,dsv->GetCPUDescriptorHandleForHeapStart());
        }
        stock={};prior.Reset();
        if(!post12::BorrowShared(x.key.colour.Get(),device.Get(),&stock.gpu)) {
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            if(!stock.Create(host.Get(),device.Get(),d,e))return false;
        }
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC native{};native.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        native.Width=e.width;native.Height=e.height;native.Format=hdrFormat;
        native.MipLevels=native.DepthOrArraySize=1;native.SampleDesc.Count=1;
        INSTANCE_HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&native,common,
                                       nullptr,IID_PPV_ARGS(&prior)),"before image");
        ProofDescriptors();
        return true;
    }
    void Descriptors(const Draw& x) noexcept {
        const auto& p=*x.key.profile;
        for(UINT i=0;i<12;++i) {
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            const auto n=i<4?i:i-4;
            ID3D12Resource* source=nullptr;
            if(i<4 || (p.lit && n>=p.Textures() && n<p.Textures()+4)) {
                const auto& data=x.inputs[i<4?vsFirst+n:lightFirst+n-p.Textures()];
                v.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
                v.Buffer.StructureByteStride=data.step;v.Buffer.FirstElement=data.at/data.step;
                v.Buffer.NumElements=data.size/data.step;
                source=atlas.geometry.Get();
            } else {
                v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
                v.Texture2D.MipLevels=1;v.Format=hdrFormat;
                if(n<p.Textures()) {
                    const auto& m=x.sampled[n];
                    DescribeView(m,Kind(p,n),v);source=images[m.image].copy.gpu.Get();
                }
            }
            device->CreateShaderResourceView(source,&v,Cpu(i));
        }
        const auto address=atlas.geometry->GetGPUVirtualAddress();
        const D3D12_CONSTANT_BUFFER_VIEW_DESC light{address+x.inputs[4].at,forward::lightingView};
        device->CreateConstantBufferView(p.lit?&light:nullptr,Cpu(12));
        auto handle=samplers->GetCPUDescriptorHandleForHeapStart();
        for(UINT i=0;i<2;++i) {
            D3D11_SAMPLER_DESC state{};x.key.samplers[i<p.Samplers()?i:0]->GetDesc(&state);
            D3D12_SAMPLER_DESC d{};d.Filter=D3D12_FILTER(state.Filter);
            d.AddressU=D3D12_TEXTURE_ADDRESS_MODE(state.AddressU);
            d.AddressV=D3D12_TEXTURE_ADDRESS_MODE(state.AddressV);
            d.AddressW=D3D12_TEXTURE_ADDRESS_MODE(state.AddressW);
            d.MipLODBias=state.MipLODBias;d.MaxAnisotropy=state.MaxAnisotropy;
            d.ComparisonFunc=D3D12_COMPARISON_FUNC(state.ComparisonFunc);
            std::memcpy(d.BorderColor,state.BorderColor,sizeof d.BorderColor);
            d.MinLOD=state.MinLOD;d.MaxLOD=state.MaxLOD;
            device->CreateSampler(&d,handle);handle.ptr+=filters;
        }
    }
    void Upload(const Draw& x) noexcept {
        Scope isolate(dc.Get(),isolated.Get());
        for(UINT i=0;i<fields;++i) {
            const auto& part=x.inputs[i];
            if(!part.size)continue;
            const D3D11_BOX box{part.from,0,0,part.from+part.size,1,1};
            coverage::Host11(coverage::HostStage::effects,dc).CopySubresourceRegion(atlas.raw.Get(),0,part.at,0,0,part.data.Get(),0,i<cbN?nullptr:&box);
            if(i==4)coverage::Host11(coverage::HostStage::effects,dc).CopySubresourceRegion(atlas.raw.Get(),0,part.at+part.size,0,0,zeros.Get(),0,nullptr);
        }
        atlas.Upload(dc.Get());
        const UINT texCount=x.key.profile->Textures();
        for(UINT i=0;i<texCount;++i) {
            const UINT idx=x.sampled[i].image;
            bool dup=false;
            for(UINT j=0;j<i;++j)if(x.sampled[j].image==idx){dup=true;break;}
            if(!dup)RefreshImage(images[idx]);
        }
        coverage::Host11(coverage::HostStage::effects,dc).CopyResource(work.host.Get(),x.key.colour.Get());
        if(x.key.z)coverage::Host11(coverage::HostStage::effects,dc).CopyResource(depthCopy.host.Get(),x.key.z.Get());
    }
    void Compare(Evidence& e) noexcept {
        auto* cmd=list.Get();
        Move(cmd,work.gpu.Get(),render,shaderRead);Move(cmd,stock.gpu.Get(),common,shaderRead);
        Move(cmd,counters.Get(),common,dst);
        cmd->CopyBufferRegion(counters.Get(),0,blank.Get(),0,counterBytes);
        Move(cmd,counters.Get(),dst,shaderWrite);
        cmd->SetComputeRootSignature(compare.Get());cmd->SetPipelineState(checker.Get());
        cmd->SetComputeRootDescriptorTable(0,Gpu(proofFirst));cmd->SetComputeRootDescriptorTable(1,Gpu(proofFirst+3));
        cmd->Dispatch((e.width+7)/8,(e.height+7)/8,1);
        Move(cmd,counters.Get(),shaderWrite,src);
        cmd->CopyBufferRegion(readback.Get(),0,counters.Get(),0,counterBytes);
        Move(cmd,counters.Get(),src,common);
        Move(cmd,work.gpu.Get(),shaderRead,common);Move(cmd,stock.gpu.Get(),shaderRead,common);
        Move(cmd,prior.Get(),shaderRead,common);
    }
    bool Record(const Draw& x,Evidence& e) noexcept {
        INSTANCE_HR(allocator->Reset(),"allocator reset");
        INSTANCE_HR(list->Reset(allocator.Get(),pipeline.Get()),"list reset");
        auto* cmd=list.Get();
        atlas.Import(cmd,read|pixel,Move);
        const UINT texCount=x.key.profile->Textures();
        for(UINT i=0;i<texCount;++i) {
            const UINT idx=x.sampled[i].image;
            bool dup=false;
            for(UINT j=0;j<i;++j)if(x.sampled[j].image==idx){dup=true;break;}
            if(!dup)RecordImage(images[idx]);
        }
        if(e.proof) {
            Move(cmd,work.gpu.Get(),common,src);Move(cmd,prior.Get(),common,dst);
            cmd->CopyResource(prior.Get(),work.gpu.Get());
            Move(cmd,work.gpu.Get(),src,render);Move(cmd,prior.Get(),dst,shaderRead);
        } else Move(cmd,work.gpu.Get(),common,render);
        if(x.key.z)Move(cmd,depthCopy.gpu.Get(),common,D3D12_RESOURCE_STATE_DEPTH_READ);
        cmd->SetGraphicsRootSignature(graphics.Get());
        ID3D12DescriptorHeap* heaps[]={srv.Get(),samplers.Get()};cmd->SetDescriptorHeaps(2,heaps);
        const auto colour=rtv->GetCPUDescriptorHandleForHeapStart(),z=dsv->GetCPUDescriptorHandleForHeapStart();
        cmd->OMSetRenderTargets(1,&colour,TRUE,x.key.z?&z:nullptr);
        const auto base=atlas.geometry->GetGPUVirtualAddress();
        for(UINT i=0;i<4;++i)if(x.inputs[i].size)
            cmd->SetGraphicsRootConstantBufferView(i,base+x.inputs[i].at);
        cmd->SetGraphicsRootDescriptorTable(4,Gpu(0));cmd->SetGraphicsRootDescriptorTable(5,Gpu(4));
        cmd->SetGraphicsRootDescriptorTable(6,samplers->GetGPUDescriptorHandleForHeapStart());
        cmd->SetGraphicsRootDescriptorTable(7,Gpu(12));
        D3D12_INDEX_BUFFER_VIEW ib{base+x.inputs[indexField].at,x.inputs[indexField].size,x.key.format};
        cmd->IASetPrimitiveTopology(x.key.primitive);cmd->IASetIndexBuffer(&ib);
        const auto& v=x.viewport;
        const D3D12_VIEWPORT viewport{v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth};
        cmd->RSSetViewports(1,&viewport);cmd->RSSetScissorRects(1,&x.clip);
        cmd->OMSetBlendFactor(x.factors);
        cmd->DrawIndexedInstanced(x.count,x.copies,0,0,0);
        if(x.key.z)Move(cmd,depthCopy.gpu.Get(),D3D12_RESOURCE_STATE_DEPTH_READ,common);
        for(UINT i=0;i<texCount;++i) {
            const UINT idx=x.sampled[i].image;
            bool dup=false;
            for(UINT j=0;j<i;++j)if(x.sampled[j].image==idx){dup=true;break;}
            if(!dup)Move(cmd,images[idx].copy.gpu.Get(),pixel,common);
        }
        Move(cmd,atlas.geometry.Get(),read|pixel,common);
        if(e.proof)Compare(e);
        else Move(cmd,work.gpu.Get(),render,common);
        INSTANCE_HR(list->Close(),"list close");
        return true;
    }
    bool Resolve(Result& result) noexcept {
        auto& e=result.packet;
        // The readback is just the sixteen coverage counters. No steady
        // state frame waits for the CPU or reads pixel data.
        HANDLE eventHandle=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!eventHandle)return Fail(e,"proof event",HRESULT_FROM_WIN32(GetLastError()));
        const auto hr=done->SetEventOnCompletion(serial,eventHandle);
        const DWORD answer=SUCCEEDED(hr)?WaitForSingleObject(eventHandle,2500):WAIT_FAILED;
        CloseHandle(eventHandle);
        if(answer!=WAIT_OBJECT_0 || done->GetCompletedValue()!=serial)
            return Fail(e,"proof timeout",FAILED(hr)?hr:E_ABORT);
        const D3D12_RANGE input{0,counterBytes},none{};
        void* values=nullptr;
        INSTANCE_HR(readback->Map(0,&input,&values),"proof mapping");
        UINT bins[16]{};std::memcpy(bins,values,sizeof bins);readback->Unmap(0,&none);
        auto& q=result.hdr;
        q.proof=q.submitted=q.consumed=true;q.checks=1;q.width=e.width;q.height=e.height;
        q.pixels=bins[0];q.changed=bins[1];q.drawn=bins[2];q.different=bins[3];
        q.missing=bins[4];q.extra=bins[5];q.alpha=bins[6];q.nonfinite=bins[7];
        std::memcpy(&q.peakAbs,bins+8,4);std::memcpy(&q.peakRel,bins+9,4);
        std::memcpy(&q.peakDisplay,bins+10,4);
        q.noticeable=bins[11];q.leaks=bins[12];q.power=bins[13];q.cluster=bins[14];q.overflow=bins[15];
        e.bytes=UINT64(q.pixels)*8;e.changed=q.changed;e.alphaChanged=q.alpha;
        e.delta.visibilityChanges=UINT64(q.missing)+q.extra;result.checked=true;
        stock={};prior.Reset();
        if(const auto* rejection=q.Reject())return Fail(e,rejection,E_FAIL);
        if(!q.changed)return Fail(e,"empty",S_FALSE);
        return true;
    }
    bool Run(Draw& x,bool allow,Result& result) {
        auto& e=result.packet;
        if(!Valid() || blocked || tail.tail)return Fail(e,"expired scene",E_ABORT);
        if(!Idle())return Fail(e,"in flight",DXGI_ERROR_WAS_STILL_DRAWING);
        if(!x.Capture(dc.Get(),result))return false;
        const auto& profile=*x.key.profile;
        ID3D12PipelineState* matched=nullptr;
        for(const auto& q:qualifiedList)if(q.key.Same(x.key)){matched=q.pipeline.Get();break;}
        e.proof=!matched;
        if(!e.proof && !allow)return Fail(e,"proof only",S_FALSE);
        if(!e.proof) {
            pipeline=matched;
        } else {
            if(!Build(x,e))return false;
        }
        const auto prepare=[&](unsigned i) {
            auto& m=x.sampled[i];
            if(!PrepareImage(m,Kind(profile,i),e))
                return imagesFull?extra_instances12::Prepared::full:extra_instances12::Prepared::failed;
            if(images[m.image].source.Get()==x.key.colour.Get()) {
                Fail(e,"feedback texture");return extra_instances12::Prepared::failed;
            }
            return extra_instances12::Prepared::ready;
        };
        const auto fits=[&] {
            // Replace the first capacity miss with the result for an empty generation.
            e.failure=nullptr;e.hr=S_OK;
            ImageKey keys[4]{};
            UINT64 total=0;
            for(UINT i=0;i<profile.Textures();++i) {
                UINT64 bytes=0;
                if(!ImageCost(x.sampled[i],Kind(profile,i),bytes,e,keys[i]))return false;
                if(std::find(keys,keys+i,keys[i])==keys+i)total+=bytes;
            }
            return total<=extra_instances12::imageBudget || Fail(e,"texture allocation budget");
        };
        // Only a proof can allocate, and Idle() above has retired the last list.
        // Approvals name images of this generation, so both go together.
        const auto evict=[&] {
            qualifiedList.clear();images.clear();textureBytes=0;
        };
        if(!extra_instances12::PrepareAll(profile.Textures(),prepare,fits,evict))return false;
        result.images=UINT(images.size());
        if(!Targets(x,e))return false;
        INSTANCE_HR(atlas.Ensure(host.Get(),dc.Get(),device.Get(),x.packed),"quad stream transfer");
        Descriptors(x);
        if(!Record(x,e)){blocked=true;return false;}
        if(!Valid())return Fail(e,"revoked before upload",E_ABORT);
        tail.touched=true;
        Upload(x);
        if(e.proof) {
            dc->DrawIndexedInstanced(x.count,x.copies,0,0,0);
            coverage::Count(site,coverage::Op::DrawIndexedInstanced,coverage::Path::Game11);
            result.consumed=true;
            if(stock.host) {
                Scope isolate(dc.Get(),isolated.Get());
                coverage::Host11(coverage::HostStage::effects,dc).CopyResource(stock.host.Get(),x.key.colour.Get());
            }
        }
        const auto next=serial+1;
        const auto sent=coverage::Host11(coverage::HostStage::effects,dc).Signal(start11.Get(),next);
        if(FAILED(sent)){blocked=true;return Fail(e,"producer signal",sent);}
        coverage::Host11(coverage::HostStage::effects,dc).Flush();
        const auto waited=queue->Wait(ready.Get(),next);
        if(FAILED(waited)){blocked=true;return Fail(e,"producer wait",waited);}
        if(!Valid())return Fail(e,"revoked before submit",E_ABORT);
        ID3D12CommandList* workList[]{list.Get()};queue->ExecuteCommandLists(1,workList);
        e.draws=e.submitted=1;
        for(UINT i=0;i<profile.Textures();++i) {
            auto& texture=images[x.sampled[i].image];
            if(texture.desc.Usage==D3D11_USAGE_IMMUTABLE && !texture.uploaded) {
                texture.uploaded=true;
                if(texture.cacheImmutable && texture.source && texture.copy.gpu)
                    post12::StoreImmutable12(texture.source.Get(),texture.copy.gpu.Get());
            }
        }
        serial=next;const auto hr=queue->Signal(done.Get(),next);
        if(FAILED(hr)){unsignalled=blocked=true;return Fail(e,"native signal",hr);}
        const auto hr11=coverage::Host11(coverage::HostStage::effects,dc).Wait(end11.Get(),next);
        if(FAILED(hr11)){blocked=true;return Fail(e,"native handoff",hr11);}
        if(e.proof) {
            if(!Resolve(result))return false;
            if(!Valid())return Fail(e,"stale proof",E_ABORT);
            try {
                if(qualifiedList.size()>=kMaxQualified)qualifiedList.erase(qualifiedList.begin());
                qualifiedList.push_back({x.key,pipeline});
            }catch(...){}
            e.qualified=true;
            return true;
        }
        if(!Valid())return Fail(e,"revoked before return",E_ABORT);
        {
            Scope isolate(dc.Get(),isolated.Get());
            coverage::Host11(coverage::HostStage::effects,dc).CopyResource(x.key.colour.Get(),work.host.Get());
        }
        result.consumed=e.published=true;
        return true;
    }
};

Pass::Pass() noexcept=default;
Pass::~Pass() noexcept {
    // The live adapter owns this through the bounded render retirement
    // queue. A standalone fixture must also never free submitted work.
    if(state_ && !state_->Idle())(void)state_.release();
}
bool Pass::TryRetire(ID3D11DeviceContext* current) noexcept {
    if(!state_)return true;
    auto& s=*state_;
    if(s.active || !current || s.owner.Get()!=current)return false;
    if(s.unsignalled && !s.Idle())return false;
    s.tail.unconfirmed=s.unsignalled;
    if(!s.tail.Poll(current,s.owner.Get(),s.dc.Get(),s.ready.Get(),s.start11.Get(),s.done.Get(),s.serial))return false;
    state_.reset();return true;
}
bool Pass::Take(ID3D11DeviceContext* context,UINT count,UINT copies,bool allow,Result& result) noexcept {
    result={};
    auto& e=result.packet;
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
       !Request(count,copies,0,0,0) || !geometry12::Current())return Fail(e,"quad scope");
    if(state_ && (state_->owner.Get()!=context || state_->active))return Fail(e,"context changed");
    if(!state_) {
        std::unique_ptr<State> pending(new(std::nothrow) State);
        if(!pending)return Fail(e,"quad allocation",E_OUTOFMEMORY);
        if(!pending->Init(context,e))return false;
        state_=std::move(pending);
    }
    auto& s=*state_;s.active=true;
    try {
        Draw command{};
        command.count=count;command.copies=copies;
        s.Run(command,allow,result);
    } catch(...) {Fail(e,"quad input storage",E_OUTOFMEMORY);}
    s.active=false;
    if(e.submitted) {
        coverage::Count(site,coverage::Op::DrawIndexedInstanced,
            e.proof?coverage::Path::Proof12:e.published?coverage::Path::Native12:coverage::Path::Extra12);
        if(e.proof)coverage::Count(coverage::Channel::particles,coverage::Op::Dispatch,coverage::Path::Proof12);
        if(e.published)coverage::Published(site,coverage::Op::DrawIndexedInstanced,1,1);
    }
    return result.consumed;
}
} // namespace effect
