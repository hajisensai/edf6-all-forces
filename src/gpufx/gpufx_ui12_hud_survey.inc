// Included by the explicit survey only. Track the actual depth, stencil,
// alpha and rasterizer state of each distinct 8x HUD emitter.
namespace hudsurvey {
struct State {
    UINT site=0,vs=0,ps=0,topology=0,stride=0,indexed=0;
    UINT depth=0,write=0,func=0,stencil=0,ref=0,readMask=0,writeMask=0;
    D3D11_DEPTH_STENCILOP_DESC front{},back{};
    UINT srcAlpha=0,dstAlpha=0,opAlpha=0,op=0,blend=0,cull=0,scissor=0,ms=0;
};
struct Family {
    State value{};UINT64 calls=0,run=0,longest=0,changes=0;
    UINT minimum=UINT_MAX,maximum=0,last=0;
};
struct Census {
    Family groups[96]{};
    UINT count=0,prior=UINT_MAX;
    UINT64 calls=0,overflow=0;
    void Record(State s) noexcept {
        // The radar advances its stencil reference every frame. Keep
        // that dynamic value in the observations, not in the group key.
        const auto reference=s.ref;s.ref=0;
        ++calls;
        UINT id=0;
        while(id<count && std::memcmp(&groups[id].value,&s,sizeof s))++id;
        if(id==std::size(groups)){++overflow;prior=UINT_MAX;return;}
        auto& g=groups[id];
        if(id==count){g.value=s;++count;}
        if(reference<g.minimum)g.minimum=reference;
        if(reference>g.maximum)g.maximum=reference;
        if(g.calls && g.last!=reference)++g.changes;
        g.last=reference;
        ++g.calls;g.run=prior==id?g.run+1:1;
        if(g.run>g.longest)g.longest=g.run;
        prior=id;
        if(g.calls==1 || g.calls==100 || !(g.calls%20000)) {
            const auto& f=s.front;const auto& b=s.back;
            Log("UI12 hudState group=%u site=%X vs=%08X ps=%08X topo=%u stride=%u indexed=%u "
                "depth=%u/%u/%u stencil=%u/%u/%X/%X front=%u/%u/%u/%u back=%u/%u/%u/%u "
                "blend=%u/%u alpha=%u/%u/%u cull=%u scissor=%u ms=%u calls=%llu run=%llu overflow=%llu refs=%u/%u changes=%llu",
                id,s.site,s.vs,s.ps,s.topology,s.stride,s.indexed,s.depth,s.write,s.func,
                s.stencil,reference,s.readMask,s.writeMask,
                f.StencilFunc,f.StencilFailOp,f.StencilDepthFailOp,f.StencilPassOp,
                b.StencilFunc,b.StencilFailOp,b.StencilDepthFailOp,b.StencilPassOp,
                s.blend,s.op,s.srcAlpha,s.dstAlpha,s.opAlpha,s.cull,s.scissor,s.ms,g.calls,g.longest,overflow,g.minimum,g.maximum,g.changes);
        }
    }
};
thread_local Census census;
void Observe(ID3D11DeviceContext* dc,const Key& key) noexcept {
    if(key.samples!=8 || key.z!=45 || key.rt!=28 || key.slots!=1){census.prior=UINT_MAX;return;}
    State s{};s.site=key.caller;s.vs=key.vs;s.ps=key.ps;s.topology=key.topology;
    s.stride=key.stride;s.indexed=key.indexed;
    ComPtr<ID3D11DepthStencilState> test;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RasterizerState> raster;
    dc->OMGetDepthStencilState(&test,&s.ref);dc->OMGetBlendState(&blend,nullptr,nullptr);
    dc->RSGetState(&raster);
    if(test) {
        D3D11_DEPTH_STENCIL_DESC d{};test->GetDesc(&d);
        s.depth=d.DepthEnable;s.write=d.DepthWriteMask;s.func=d.DepthFunc;s.stencil=d.StencilEnable;
        s.readMask=d.StencilReadMask;s.writeMask=d.StencilWriteMask;s.front=d.FrontFace;s.back=d.BackFace;
    } else {s.depth=1;s.write=1;s.func=D3D11_COMPARISON_LESS;}
    if(blend) {
        D3D11_BLEND_DESC d{};blend->GetDesc(&d);const auto& a=d.RenderTarget[0];
        s.blend=a.BlendEnable;s.op=a.BlendOp;s.srcAlpha=a.SrcBlendAlpha;s.dstAlpha=a.DestBlendAlpha;s.opAlpha=a.BlendOpAlpha;
    }
    if(raster) {
        D3D11_RASTERIZER_DESC d{};raster->GetDesc(&d);
        s.cull=d.CullMode;s.scissor=d.ScissorEnable;s.ms=d.MultisampleEnable;
    } else s.cull=D3D11_CULL_BACK;
    census.Record(s);
}
} // namespace hudsurvey
