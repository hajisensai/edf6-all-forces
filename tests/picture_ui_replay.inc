// Optional local-image experiment. Only geometry and texture data invented
// for this fixture are used. Pixel programs still write just SV_Target0.
namespace replayui {
using Buffer=ComPtr<ID3D11Buffer>;

enum class Kind { Panel, Text, Outline };
struct Program {
    ComPtr<ID3D11VertexShader> vs;
    PixelShader ps;
    ComPtr<ID3D11InputLayout> layout;
};
Pixels Receive(UINT size,UINT expected) {
    Pixels bytes(size);
    Check(std::fread(bytes.data(),1,size,stdin)==size,"incomplete shader pair");
    UINT stamp=2166136261u;
    for(auto b:bytes)stamp=(stamp^b)*16777619u;
    Check(stamp==expected,"unexpected material");
    return bytes;
}
struct Programs {
    Program programs[3];
    void Read(ID3D11Device* device) {
        Check(_setmode(_fileno(stdin),_O_BINARY)!=-1,"shader input");
        struct Pair {UINT vs,vertexId,ps,pixelId;};
        constexpr Pair sizes[]={{3788,0x86E32222,840,0x9F4A7028},
                                {3756,0x328D7597,1208,0x53FD40C2},
                                {4144,0x383B40A2,2636,0x0F63D7C4}};
        constexpr auto vertex=D3D11_INPUT_PER_VERTEX_DATA;
        constexpr D3D11_INPUT_ELEMENT_DESC fields[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,vertex,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,vertex,0},
            {"UV_MIN_MAX",0,DXGI_FORMAT_R16G16B16A16_SINT,0,20,vertex,0}};
        for(UINT i=0;i<3;++i) {
            const auto& f=sizes[i];
            const auto vs=Receive(f.vs,f.vertexId),ps=Receive(f.ps,f.pixelId);
            auto& p=programs[i];
            REQUIRE(device->CreateVertexShader(vs.data(),vs.size(),nullptr,&p.vs));
            REQUIRE(device->CreatePixelShader(ps.data(),ps.size(),nullptr,&p.ps));
            REQUIRE(device->CreateInputLayout(fields,i?3:1,vs.data(),vs.size(),&p.layout));
        }
        Check(std::fgetc(stdin)==EOF,"surplus shader input");
    }
};

Buffer Freeze(ID3D11Device* device,UINT bind,const void* values,UINT bytes) {
    D3D11_BUFFER_DESC b{};
    b.ByteWidth=bytes;b.BindFlags=bind;b.Usage=D3D11_USAGE_IMMUTABLE;
    const D3D11_SUBRESOURCE_DATA initial{values,0,0};
    Buffer buffer;
    REQUIRE(device->CreateBuffer(&b,&initial,&buffer));
    return buffer;
}

enum class Pass { Paint, Residual, Coverage };
struct Draw {
    Program program;
    Buffer camera,world,colour,vertices;
    ComPtr<ID3D11ShaderResourceView> atlas;
    ComPtr<ID3D11SamplerState> sampler;
    Blend blend{};
    UINT mask=0,stride=0,count=0;
    D3D11_RECT scissor{};
    void Submit(Rig& g,Pass pass) const {
        auto* dc=g.dc.Get();
        dc->IASetPrimitiveTopology(count==4?D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP:D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->IASetInputLayout(program.layout.Get());
        const UINT start=0;
        dc->IASetVertexBuffers(0,1,vertices.GetAddressOf(),&stride,&start);
        dc->RSSetScissorRects(1,&scissor);
        dc->VSSetShader(program.vs.Get(),nullptr,0);
        dc->PSSetShader(program.ps.Get(),nullptr,0);
        ID3D11Buffer* constants[]={camera.Get(),world.Get(),colour.Get()};
        dc->VSSetConstantBuffers(0,3,constants);
        dc->PSSetConstantBuffers(2,1,colour.GetAddressOf());
        dc->PSSetShaderResources(0,1,atlas.GetAddressOf());
        dc->PSSetSamplers(0,1,sampler.GetAddressOf());
        auto eq=blend;
        // In particular the original glyph shader still runs to supply
        // its sampled alpha to INV_SRC_ALPHA on this second pass.
        if(pass!=Pass::Paint)eq.src=eq.srcAlpha=Factor::Zero;
        if(pass==Pass::Coverage)eq.dst=eq.dstAlpha=Factor::Zero;
        g.BlendState(eq,mask);
        dc->Draw(count,0);
    }
};
Draw Make(ID3D11Device* device,const Programs& programs,Kind kind,float x,float y,UINT mask,float alpha=.54f) {
    const bool text=kind!=Kind::Panel;
    Draw p;
    p.program=programs.programs[unsigned(kind)];
    p.mask=mask;p.blend=text?glyph:panel;
    p.scissor={1,1,width-1,height-1};
    float globals[152]{},object[16]{};
    globals[0]=globals[5]=globals[10]=globals[32]=globals[37]=globals[42]=globals[47]=1;
    object[0]=object[5]=object[10]=object[15]=1;
    object[3]=x;object[7]=y;
    const float paper[]={.21f,.47f,.83f,alpha};
    const float ink[]={.93f,.33f,.15f,.72f, .08f,.05f,.10f,.61f, 1.25f,0,0,0};
    p.camera=Freeze(device,D3D11_BIND_CONSTANT_BUFFER,globals,sizeof(globals));
    p.world=Freeze(device,D3D11_BIND_CONSTANT_BUFFER,object,sizeof(object));
    p.colour=Freeze(device,D3D11_BIND_CONSTANT_BUFFER,text?ink:paper,text?UINT(sizeof(ink)):UINT(sizeof(paper)));
    if(!text) {
        const float panelPoints[][3]={{-.79f,.80f,.5f},{.8f,.74f,.5f},{-.75f,-.79f,.5f},{.77f,-.74f,.5f}};
        p.count=4;p.stride=sizeof(panelPoints[0]);
        p.vertices=Freeze(device,D3D11_BIND_VERTEX_BUFFER,panelPoints,sizeof(panelPoints));
        return p;
    }
    // Procedural atlas: several ink levels, including tapered edges.
    constexpr UINT side=64;
    BYTE image[side][side]{};
    for(UINT row=0;row<side;++row)for(UINT col=0;col<side;++col)
        image[row][col]=BYTE(20+(row*37+col*13)%230);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=desc.Height=side;
    desc.Format=DXGI_FORMAT_R8_UNORM;
    desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    desc.Usage=D3D11_USAGE_IMMUTABLE;
    const D3D11_SUBRESOURCE_DATA initial{image,side,0};
    Texture t;
    REQUIRE(device->CreateTexture2D(&desc,&initial,&t));
    REQUIRE(device->CreateShaderResourceView(t.Get(),nullptr,&p.atlas));
    D3D11_SAMPLER_DESC s{};
    s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.MaxAnisotropy=1;s.MaxLOD=D3D11_FLOAT32_MAX;s.ComparisonFunc=D3D11_COMPARISON_NEVER;
    REQUIRE(device->CreateSamplerState(&s,&p.sampler));

    struct Point {float px,py,pz,u,v;short region[4];};
    static_assert(sizeof(Point)==28);
    Point points[6]{};
    constexpr UINT order[]={0,1,2,1,3,2};
    for(UINT i=0;i<6;++i) {
        const bool right=(order[i]&1)!=0,low=(order[i]&2)!=0;
        points[i]={right?.46f:-.51f,low?-.45f:.48f,.5f,right?48.f:9.f,low?41.f:8.f,{9,8,48,41}};
    }
    p.count=6;p.stride=sizeof(Point);
    p.vertices=Freeze(device,D3D11_BIND_VERTEX_BUFFER,points,sizeof(points));
    return p;
}

void Sequence(Rig& g,const std::vector<Draw>& list,bool reference) {
    auto* dc=g.dc.Get();
    ComPtr<ID3DDeviceContextState> saved;
    g.dc1->SwapDeviceContextState(g.isolated.Get(),&saved);
    g.Configure();
    unsigned issued=0;
    const auto pass=[&](Image& target,bool residual) {
        g.Output(target);
        for(const Draw& draw:list){draw.Submit(g,residual?Pass::Residual:Pass::Paint);++issued;}
    };
    if(reference)pass(g.background,false);
    else {
        constexpr float zero[4]{},one[]={1,1,1,1};
        dc->ClearRenderTargetView(g.bias.output.Get(),zero);
        dc->ClearRenderTargetView(g.weight.output.Get(),one);
        pass(g.bias,false);
        pass(g.weight,true);
    }
    dc->ClearState();
    g.dc1->SwapDeviceContextState(saved.Get(),nullptr);
    Check(issued==list.size()*(reference?1u:2u),"one complete ordered sequence per plane");
}

struct Coverage {
    Pixels affected,reset;

    // Separate diagnostic passes on the tiny fixture, never part of the
    // replay cost. The original geometry, clip, shaders and sample mask
    // are used; only the blend output is changed to mark covered samples.
    void Measure(Rig& g,const std::vector<Draw>& draws) {
        ComPtr<ID3DDeviceContextState> saved;
        g.dc1->SwapDeviceContextState(g.isolated.Get(),&saved);
        g.Configure();
        constexpr float one[]={1,1,1,1};
        for(auto* image:{&g.bias,&g.weight}) {
            g.dc->ClearRenderTargetView(image->output.Get(),one);
            g.Output(*image);
            for(const auto& draw:draws) {
                if(image==&g.weight && draw.blend.dstAlpha!=Factor::Zero)continue;
                draw.Submit(g,Pass::Coverage);
            }
        }
        g.dc->ClearState();
        g.dc1->SwapDeviceContextState(saved.Get(),nullptr);
        g.Read(g.bias,affected);g.Read(g.weight,reset);
    }
    ReplayCoverage Verify(Rig& g) const {
        Pixels colour,k;
        g.Read(g.bias,colour);g.Read(g.weight,k);
        Check(affected.size()==reset.size() && colour.size()==k.size() && colour.size()==reset.size(),
              "per-sample coverage sizes");
        ReplayCoverage result;
        unsigned mixed=0;
        for(std::size_t pixel=0;pixel<colour.size();pixel+=4*g.samples) {
            unsigned active=0;
            for(unsigned i=0;i<g.samples;++i) {
                const auto p=pixel+i*4;
                const bool touched=!affected[p],overwrite=!reset[p];
                bool changed=false;
                for(unsigned ch=0;ch<4;++ch)
                    changed|=colour[p+ch]!=0 || k[p+ch]!=255;
                ++result.tested;
                result.touched+=touched;result.reset+=overwrite;active+=touched;
                result.different+=touched!=changed || (overwrite && (!touched || k[p+3]!=0));
            }
            mixed+=active>0 && active<g.samples;
        }
        Check(result.touched && result.touched<result.tested,"nontrivial coverage");
        Check(g.samples==1 || mixed>0,"a resolved pixel cannot stand in for a coverage mask");
        return result;
    }
};

void RejectSideEffects(Rig& g) {
    // Never replay a real state whose outcome depends on a depth test or
    // stencil mask, even when its colour equation is a supported panel.
    for(UINT mode=0;mode<4;++mode) {
        D3D11_DEPTH_STENCIL_DESC d{};
        d.DepthEnable=mode<2;
        d.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        d.DepthWriteMask=mode==0?D3D11_DEPTH_WRITE_MASK_ZERO:D3D11_DEPTH_WRITE_MASK_ALL;
        d.StencilEnable=mode>=2;
        d.StencilReadMask=d.StencilWriteMask=0xff;
        const auto pass=mode==2?D3D11_STENCIL_OP_KEEP:D3D11_STENCIL_OP_REPLACE;
        d.BackFace=d.FrontFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,pass,D3D11_COMPARISON_EQUAL};
        ComPtr<ID3D11DepthStencilState> state;
        REQUIRE(g.device->CreateDepthStencilState(&d,&state));
        D3D11_DEPTH_STENCIL_DESC inspected{};
        state->GetDesc(&inspected);
        Evidence unsafe{true,true};
        unsafe.frozenDraws=unsafe.deterministic=unsafe.sameCoverage=true;
        unsafe.depthOrStencil=inspected.DepthEnable || inspected.StencilEnable;
        Check(!Plan(Path::Replay).Append(panel,unsafe),"DSV observer or writer");
    }
}

void Backdrop(Rig& g,unsigned i) {
    g.Ground();
    if(i==1)g.Stroke({opaque,{.34f,.87f,.52f,1},full});
    if(i==2)g.Stroke({opaque,{.88f,.14f,.06f,.13f},{3,0,width,height},0x7bu});
    if(i==3)g.Stroke({opaque,{0,0,0,0},full});
}

enum class Outcome { Accepted, AlphaError, ColourError };

void Exercise(Rig& g,const char* label,std::vector<Draw> draws,Outcome expected) {
    Plan plan(Path::Replay);
    Evidence e{true,true};
    e.frozenDraws=e.deterministic=e.sameCoverage=true;
    for(const auto& draw:draws) {
        Check(plan.Append(draw.blend,e),"replay eligibility");
        Check(!Plan(Path::Dual).Append(draw.blend,e),"no MRT override for stock shader");
    }
    struct Snapshot {Pixels base,flatBase,direct,flatDirect;};
    constexpr unsigned frames=4;
    Snapshot references[frames];
    Coverage mask;
    mask.Measure(g,draws);
    for(unsigned i=0;i<frames;++i) {
        auto& s=references[i];
        Backdrop(g,i);
        g.Read(g.background,s.base);g.Read(g.background,s.flatBase,true);
        Sequence(g,draws,true);
        g.Read(g.background,s.direct);g.Read(g.background,s.flatDirect,true);
    }
    const unsigned count=unsigned(draws.size());
    g.dc->OMSetRenderTargets(1,g.background.output.GetAddressOf(),g.originalStencil.Get());
    Sequence(g,draws,false);
    std::vector<Draw>().swap(draws);
    ComPtr<ID3D11RenderTargetView> current;
    ComPtr<ID3D11DepthStencilView> depth;
    g.dc->OMGetRenderTargets(1,&current,&depth);
    Check(current.Get()==g.background.output.Get() && depth.Get()==g.originalStencil.Get(),"replay restored original targets");
    Pixels untouched;
    g.Read(g.background,untouched);
    Check(untouched==references[frames-1].direct,"replay left original colour untouched");
    const auto coverage=mask.Verify(g);
    const bool independent=coverage.Independent(width*height*g.samples);
    Check(independent==(expected!=Outcome::AlphaError) && !coverage.different,"every active sample has its own reset test");

    const Target target{1,1,1,width,height,UINT(format),g.samples,g.samples==1?0u:~0u,1,1};
    unsigned rgb=0,alpha=0,resolved=0,missing=0;
    Cache cache;
    Check(cache.Begin({true,true,true},target,1,42,true,plan.Selected())==Action::Record,"preflight");
    Receipt proof{42,true,true,true,{},{},coverage};
    bool accepted=independent;
    for(unsigned i=0;i<frames;++i) {
        const auto& s=references[i];
        Backdrop(g,i);
        g.Composite(true);
        Pixels result,flat;
        g.Read(g.background,result);g.Read(g.background,flat,true);
        const auto d=Compare(s.direct,result,s.base),f=Compare(s.flatDirect,flat,s.flatBase);
        rgb=(std::max)({rgb,d.rgb,f.rgb});alpha=(std::max)(alpha,d.alpha);
        resolved=(std::max)(resolved,f.alpha);
        missing+=d.missing+d.outside+f.missing+f.outside;
        const bool exact=!d.alpha && !f.alpha && !d.missing && !d.outside && !f.missing && !f.outside &&
                         d.rgb<=1 && f.rgb<=1;
        // Keep a failing witness even when a later backdrop happens
        // to match. Do not publish until all four comparisons finish.
        if(!i || !exact){proof.samples=d;proof.resolved=f;}
        accepted&=exact;
        Check(!cache.CanCompose(target,1),"no partial publication");
        if(i==3)Check(exact,"a black backdrop by itself would falsely admit text");
    }
    std::printf("%ux %s: draws=%u+%u frames=%u RGB=%u alpha=%u/%u missingOrExtra=%u reset=%llu/%llu %s\n",
                g.samples,label,count,count,frames,rgb,alpha,resolved,missing,coverage.reset,coverage.touched,
                accepted?"qualified subset":"rejected");
    Check(!missing && accepted==(expected==Outcome::Accepted),"no spill and correct aggregate decision");
    Check(cache.Finish(proof)==accepted && cache.CanCompose(target,1)==accepted,
          "reject any failed witness across all backdrops");
    if(expected==Outcome::AlphaError)Check(alpha && resolved,"alpha counterexample before and after resolve");
    else Check(!alpha && !resolved,"alpha unchanged across all backdrops");
    Check((rgb>1)==(expected==Outcome::ColourError),"accumulated UNORM error must be detected");
}

void Run(Rig& g,const Programs& programs) {
    const auto surface=[&](Kind kind,float x=0,float y=0,UINT mask=~0u) {
        return Make(g.device.Get(),programs,kind,x,y,mask);
    };
    RejectSideEffects(g);
    Exercise(g,"panel",{surface(Kind::Panel)},Outcome::Accepted);
    Exercise(g,"overlapping panels",{surface(Kind::Panel),surface(Kind::Panel,.25f,.21f,0x5du)},Outcome::Accepted);
    Exercise(g,"text",{surface(Kind::Text)},Outcome::AlphaError);
    Exercise(g,"outline",{surface(Kind::Outline)},Outcome::AlphaError);
    Exercise(g,"panel + text",{surface(Kind::Panel),surface(Kind::Text,0,0,0x5du)},Outcome::Accepted);
    Exercise(g,"panel + outline",{surface(Kind::Panel),surface(Kind::Outline)},Outcome::Accepted);
    Exercise(g,"partial backdrop",{surface(Kind::Panel,-.47f),surface(Kind::Text,.23f)},Outcome::AlphaError);
    if(g.samples>1)
        Exercise(g,"partial sample mask",{surface(Kind::Panel,0,0,0x0fu),surface(Kind::Text)},Outcome::AlphaError);
    // A one-code alpha leaves some background values unchanged on every
    // original draw, but the separately rounded weights can accumulate.
    const auto faint=Make(g.device.Get(),programs,Kind::Panel,0,0,~0u,1.f/255);
    Exercise(g,"stacked faint panels",std::vector<Draw>(8,faint),Outcome::ColourError);
}
} // namespace replayui
