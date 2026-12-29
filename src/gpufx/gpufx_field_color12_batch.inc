// Included in the native renderer TU so the single-draw diagnostic and
// the command-list batch use the exact same binding checks and PSO code.
namespace {
constexpr UINT kCopyBudget=16u<<20;
UINT FieldProgram(const Program& p) noexcept {
    if(p.arrays!=2 || p.system!=608 || p.user!=112 || p.outputs!=5)return 0;
    if(p.signature==0xB0CB5EE3 && p.bytes==21292)return 1;
    if(p.signature==0xADDCED94 && p.bytes==14460)return 2;
    return 0;
}
bool Hardware(ID3D11DeviceContext* dc,BatchStats& report) noexcept {
    ComPtr<ID3D11Device> device;dc->GetDevice(&device);
    ComPtr<ID3D11On12Device> translated;
    ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;ComPtr<IDXGIAdapter1> version;
    DXGI_ADAPTER_DESC1 d{};
    if(!device || SUCCEEDED(device.As(&translated)) || FAILED(device.As(&dxgi)) ||
       FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter.As(&version)) || FAILED(version->GetDesc1(&d)) ||
       (d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE) || d.VendorId==0x1414)return false;
    report.adapter=d.VendorId;report.device=d.DeviceId;
    return true;
}
bool ApprovedLayout(const Bindings& b) noexcept {
    static constexpr UINT formats[]={26,26,10,34,10,26,26};
    const auto& k=b.key;
    if(!FieldProgram(k.shader) || !k.blend.IndependentBlendEnable || k.blend.AlphaToCoverageEnable ||
       !(k.samples&1) || k.raster.FillMode!=D3D11_FILL_SOLID || k.raster.CullMode!=D3D11_CULL_BACK ||
       k.raster.FrontCounterClockwise || !k.raster.DepthClipEnable || k.raster.ScissorEnable ||
       k.raster.DepthBias || k.raster.SlopeScaledDepthBias!=0.f || k.raster.DepthBiasClamp!=0.f ||
       b.cb[0].buffer.Get()!=b.cb[2].buffer.Get() || b.cb[0].bytes!=608 || b.cb[1].bytes!=64 ||
       b.cb[3].bytes!=112 || b.viewport.TopLeftX || b.viewport.TopLeftY ||
       b.viewport.Width!=float(k.width) || b.viewport.Height!=float(k.height) ||
       b.viewport.MinDepth!=0.f || b.viewport.MaxDepth!=1.f)return false;
    for(UINT i=0;i<7;++i) {
        const auto& blend=k.blend.RenderTarget[i];
        if(UINT(k.output[i])!=formats[i] || !!blend.BlendEnable!=!!(0x6Fu&(1u<<i)) ||
           blend.RenderTargetWriteMask!=15)return false;
    }
    for(UINT i=0;i<2;++i) {
        const auto& a=k.arrays[i];
        const auto& v=a.view.Texture2DArray;
        if(a.texture.Format!=DXGI_FORMAT_BC1_UNORM || a.view.Format!=DXGI_FORMAT_BC1_UNORM ||
           a.texture.Width!=(1024u>>i) || a.texture.Height!=a.texture.Width ||
           a.texture.MipLevels!=11-i || a.texture.ArraySize!=(i ? 12u : 17u) ||
           v.MostDetailedMip || v.FirstArraySlice || v.ArraySize!=a.texture.ArraySize ||
           v.MipLevels!=a.texture.MipLevels || (a.texture.MiscFlags&D3D11_RESOURCE_MISC_RESOURCE_CLAMP))return false;
    }
    return true;
}
template<class T> bool EqualBytes(const T& a,const T& b) noexcept {
    return !std::memcmp(&a,&b,sizeof(T));
}
bool SameTargets(const Bindings& a,const Bindings& b) noexcept {
    if(a.depth.Get()!=b.depth.Get() || a.vs.Get()!=b.vs.Get())return false;
    for(UINT i=0;i<7;++i)if(a.target[i].Get()!=b.target[i].Get())return false;
    for(UINT i=0;i<2;++i)if(a.textures[i].Get()!=b.textures[i].Get())return false;
    Key k=b.key;k.shader=a.key.shader;
    return EqualBytes(a.key,k);
}
Data& BufferAt(Bindings& b,UINT i) noexcept {
    return i==0 ? b.vb : i==1 ? b.ib : i<6 ? b.cb[i-2] : b.table[i-6];
}
struct Saved {
    Bindings draw{};
    ComPtr<ID3D11Buffer> original[10];
    ComPtr<ID3D11ShaderResourceView> read[6];
    ComPtr<ID3D11SamplerState> samplers[2];
    ComPtr<ID3D11InputLayout> input;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RenderTargetView> targets[7];
    ComPtr<ID3D11DepthStencilView> dsv;

    bool Same(Bindings& next,ID3D11DeviceContext* dc) const noexcept {
        if(!SameTargets(draw,next) || draw.count!=next.count || draw.ps.Get()!=next.ps.Get() ||
           !EqualBytes(draw.key.shader,next.key.shader) || !EqualBytes(draw.views,next.views) ||
           !EqualBytes(draw.sampler,next.sampler) || !EqualBytes(draw.viewport,next.viewport) ||
           !EqualBytes(draw.scissor,next.scissor) || !EqualBytes(draw.factors,next.factors) ||
           draw.stencil!=next.stencil)return false;
        ComPtr<ID3D11InputLayout> layout;dc->IAGetInputLayout(&layout);
        if(layout.Get()!=input.Get())return false;
        for(UINT i=0;i<10;++i)if(original[i].Get()!=BufferAt(next,i).buffer.Get())return false;
        return true;
    }
    bool Prepare(Bindings& current,ID3D11DeviceContext* dc,ID3D11Device* device,UINT offset) noexcept {
        draw=current;
        dc->IAGetInputLayout(&input);dc->RSGetState(&raster);
        dc->OMGetBlendState(&blend,nullptr,nullptr);
        dc->OMGetDepthStencilState(&depth,nullptr);
        ID3D11RenderTargetView* rt[7]{};
        dc->OMGetRenderTargets(7,rt,&dsv);
        for(UINT i=0;i<7;++i)targets[i].Attach(rt[i]);
        if(!input || !dsv || !blend || !depth)return false;
        for(UINT i=0;i<2;++i) {
            dc->PSGetShaderResources(i,1,&read[i]);
            dc->PSGetSamplers(i,1,&samplers[i]);
            if(!read[i] || !samplers[i])return false;
        }
        for(UINT i=0;i<10;++i) {
            auto& b=BufferAt(draw,i);
            original[i]=b.buffer;
            b.begin+=offset;
            if(i==4) {
                // VS b0 and PS b0 refer to the same live bytes at this
                // draw. Their descriptors remain separate.
                b.buffer=draw.cb[0].buffer;b.begin=draw.cb[0].begin;
                continue;
            }
            D3D11_BUFFER_DESC d{};
            d.ByteWidth=b.bytes;d.BindFlags=i==0 ? D3D11_BIND_VERTEX_BUFFER :
                i==1 ? D3D11_BIND_INDEX_BUFFER : i<6 ? D3D11_BIND_CONSTANT_BUFFER : D3D11_BIND_SHADER_RESOURCE;
            if(i>=6) {
                d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                d.StructureByteStride=kTableStrides[i-6];
            }
            if(FAILED(device->CreateBuffer(&d,nullptr,&b.buffer)))return false;
            if(i>=6 && FAILED(device->CreateShaderResourceView(b.buffer.Get(),&draw.views[i-6],&read[i-4])))return false;
        }
        return true;
    }
    // These GPU copies occur at the original DrawIndexed, before EDF
    // mutates world, material, ID or geometry for the next submission.
    void Freeze(ID3D11DeviceContext* dc) noexcept {
        for(UINT i=0;i<10;++i)if(i!=4)crew::coverage::Host11(crew::coverage::HostStage::terrain_color,dc).CopyResource(BufferAt(draw,i).buffer.Get(),original[i].Get());
    }
    void Play(ID3D11DeviceContext* dc,ID3D11RenderTargetView* const* rt,ID3D11DepthStencilView* view) const noexcept {
        dc->OMSetRenderTargets(7,rt,view);
        dc->OMSetBlendState(blend.Get(),draw.factors,draw.key.samples);
        dc->OMSetDepthStencilState(depth.Get(),draw.stencil);
        dc->RSSetState(raster.Get());dc->RSSetViewports(1,&draw.viewport);
        dc->RSSetScissorRects(1,&draw.scissor);
        dc->IASetInputLayout(input.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        constexpr UINT zero=0;
        dc->IASetVertexBuffers(0,1,draw.vb.buffer.GetAddressOf(),&kStride,&zero);
        dc->IASetIndexBuffer(draw.ib.buffer.Get(),DXGI_FORMAT_R16_UINT,0);
        dc->VSSetShader(draw.vs.Get(),nullptr,0);dc->PSSetShader(draw.ps.Get(),nullptr,0);
        dc->VSSetConstantBuffers(0,1,draw.cb[0].buffer.GetAddressOf());
        dc->VSSetConstantBuffers(1,1,draw.cb[1].buffer.GetAddressOf());
        dc->PSSetConstantBuffers(0,1,draw.cb[2].buffer.GetAddressOf());
        dc->PSSetConstantBuffers(2,1,draw.cb[3].buffer.GetAddressOf());
        for(UINT i=0;i<6;++i)dc->PSSetShaderResources(i,1,read[i].GetAddressOf());
        for(UINT i=0;i<2;++i)dc->PSSetSamplers(i,1,samplers[i].GetAddressOf());
        dc->DrawIndexed(draw.count,0,0);
    }
};
}

struct Batch::Impl {
    using Engine=Renderer::State;
    // Share the bounded engine slots with single diagnostic draws. A
    // verified private engine can be draining while its live successor
    // uses a separate queue and independently owned descriptors.
    retire12::ThreadOwner<Engine,6> engine{"terrain-batch-engine"};
    std::unique_ptr<Engine::Reference> reference;
    ComPtr<ID3D11Texture2D> prior;
    ComPtr<ID3D12PipelineState> programs[kMaxMeshes];
    Saved packets[kMaxMeshes];
    const void* owner=nullptr;
    ID3D11DeviceContext* dc=nullptr;
    Work work{};
    BatchStats result{};
    bool open=false,approved=false,stopped=false,measuring=false,retiring=false,certificateOnly=false;
    UINT validated=0;
    ComPtr<ID3D11Query> liveQuery[kMaxMeshes],copyQuery[kMaxMeshes];
    bool visible=true;
    bool TryRetire(ID3D11DeviceContext* current) noexcept {
        if(!current || current!=dc || open || measuring)return false;
        retiring=true;
        return engine.Retire(current);
    }
    void CloseQuery() noexcept {
        if(measuring) {
            dc->End(liveQuery[work.count-1].Get());
            measuring=false;
        }
    }
    void Replay(bool proof) noexcept {
        if(!work.count)return;
        auto& e=*engine.Get();
        Scope restore(e.context.Get(),e.isolated.Get());
        ID3D11RenderTargetView* rt[7]{};
        for(UINT i=0;i<7;++i)rt[i]=proof ? reference->views[i].Get() : packets[0].targets[i].Get();
        auto* const depth=proof ? reference->dsv.Get() : packets[0].dsv.Get();
        for(UINT i=0;i<work.count;++i) {
            if(proof)dc->Begin(copyQuery[i].Get());
            packets[i].Play(dc,rt,depth);
            if(proof)coverage::geometry::FieldReference();
            else coverage::geometry::Original(coverage::geometry::field);
            if(proof)dc->End(copyQuery[i].Get());
        }
        if(!proof)result.replayed=work.count;
    }
    void CancelSession() noexcept {
        if(!open)return;
        CloseQuery();
        // The proof already issued its original rows. After a real
        // queue submission the seven live targets cannot be replayed.
        if(result.held && !work.submitted)Replay(false);
        result.cancelled=true;result.submitted=work.submitted;
        result.approved=approved=false;
        result.reason="offline session changed";
        reference.reset();prior.Reset();open=false;
        // Keep all in-flight resources until Retire checks their fence.
    }
    bool Fail(const char* why,bool fatal=false) noexcept {
        CloseQuery();
        result.reason=why;
        result.submitted=work.submitted;
        if(engine)result.gpu.status=engine->error;
        // Do not issue a second draw if the direct queue could have
        // written even one of the seven colour destinations.
        if(result.held && !work.submitted)Replay(false);
        if(fatal || work.submitted || approved)stopped=true;
        reference.reset();prior.Reset();
        // Even a failed private comparison may still own submitted
        // work. Keep the engine and all saved input rows together until
        // the enclosing batch retires on its original render context.
        open=false;
        return false;
    }
    bool Pipeline(Engine& e,UINT i) {
        const auto& b=packets[i].draw;
        for(UINT j=0;j<i;++j)if(packets[j].draw.ps.Get()==b.ps.Get()) {
            programs[i]=programs[j];return true;
        }
        if(!i)programs[0]=e.pso;
        else if(!e.BuildPSO(b,programs[i]))return false;
        return true;
    }
    bool SetEngine(bool proof) {
        auto& b=packets[0].draw;
        auto* e=engine.Acquire(dc);
        if(!e)return false;
        e->owner=dc;e->key=b.key;e->verification=proof;
        e->vsKey=b.vs;e->psKey=b.ps;
        if(!e->Init(b) || (e->availableTargets&127u)!=127u || e->sharedTextures!=3 ||
           e->sharedTargets!=(proof ? 0u : 127u) || !e->z.host || !e->depth ||
           e->z.host.Get()==b.depth.Get())return false;
        if(!proof && (!e->Capacity(work.rows) || e->z.gpu))return false;
        e->retirement.touched=true;
        return true;
    }
    bool Initial() {
        auto& e=*engine.Get();
        const auto& first=packets[0];
        const auto& b=first.draw;
        reference=std::make_unique<Engine::Reference>();
        auto& r=*reference;
        D3D11_QUERY_DESC q{};q.Query=D3D11_QUERY_OCCLUSION;
        for(UINT i=0;i<result.expected;++i)
            if(FAILED(e.graphics->CreateQuery(&q,&copyQuery[i])) ||
               FAILED(e.graphics->CreateQuery(&q,&liveQuery[i])))return false;
        Scope restore(e.context.Get(),e.isolated.Get());
        for(UINT i=0;i<8;++i) {
            auto* const src=i<7 ? b.target[i].Get() : b.depth.Get();
            D3D11_TEXTURE2D_DESC d{};src->GetDesc(&d);
            d.MiscFlags=0;
            if(FAILED(e.graphics->CreateTexture2D(&d,nullptr,&r.targets[i])))return false;
            crew::coverage::Host11(crew::coverage::HostStage::terrain_color,dc).CopyResource(r.targets[i].Get(),src);
            if(i<7) {
                D3D11_RENDER_TARGET_VIEW_DESC v{};first.targets[i]->GetDesc(&v);
                if(!e.colours[i].host || FAILED(e.graphics->CreateRenderTargetView(r.targets[i].Get(),&v,&r.views[i])))
                    return false;
                crew::coverage::Host11(crew::coverage::HostStage::terrain_color,dc).CopyResource(e.colours[i].host.Get(),src);
                if(!i) {
                    if(FAILED(e.graphics->CreateTexture2D(&d,nullptr,&prior)))return false;
                    crew::coverage::Host11(crew::coverage::HostStage::terrain_color,dc).CopyResource(prior.Get(),src);
                }
            } else {
                D3D11_DEPTH_STENCIL_VIEW_DESC v{};first.dsv->GetDesc(&v);
                if(FAILED(e.graphics->CreateDepthStencilView(r.targets[i].Get(),&v,&r.dsv)) ||
                   FAILED(e.graphics->CreateTexture2D(&d,nullptr,&r.priorDepth)))return false;
                crew::coverage::Host11(crew::coverage::HostStage::terrain_color,dc).CopyResource(e.z.host.Get(),src);crew::coverage::Host11(crew::coverage::HostStage::terrain_color,dc).CopyResource(r.priorDepth.Get(),src);
            }
        }
        return true;
    }
    bool Observe() noexcept {
        auto& e=*engine.Get();
        auto& s=result.gpu;
        UINT64 samples[kMaxMeshes]{};
        if(!e.QueryResult(s,work.count,samples))return false;
        for(UINT i=0;i<work.count;++i)if(samples[i])result.visibleMask|=1u<<i;
        if(certificateOnly && result.visibleMask!=(1u<<work.count)-1) {
            // A hidden member disqualifies the whole leaf. Compare the
            // existing live visibility queries now, without another draw,
            // eight full-frame readbacks or a positive qualification.
            // The mask can select *future* trials, never publications.
            for(UINT i=0;i<work.count;++i) {
                UINT64 live=0;
                if(!e.Samples(liveQuery[i].Get(),live))return false;
                s.liveSamples+=live;
                if(live!=samples[i])s.inputs|=1u<<14;
            }
            visible=false;s.original=true;result.screened=true;
            return true;
        }
        Replay(true);
        Scope restore(e.context.Get(),e.isolated.Get());
        UINT64 scratch=0;
        const auto& b=packets[0].draw;
        if(!e.Compare(prior.Get(),e.colours[0],scratch,s.coverage))return false;
        for(UINT i=0;i<8;++i)if(!e.CompareSlot(b,*reference,i,s))return false;
        for(UINT i=0;i<work.count;++i) {
            UINT64 original=0,copy=0;
            if(!e.Samples(copyQuery[i].Get(),copy) || !e.Samples(liveQuery[i].Get(),original) ||
               !e.Inputs(*work.items[i],s))return false;
            liveQuery[i].Reset();copyQuery[i].Reset();
            if(samples[i]!=copy || copy!=original)s.inputs|=1u<<14;
            if(!samples[i])visible=false;
            s.liveSamples+=original;s.privateSamples+=copy;
            Log("FIELDCOLOR12 batchMember i=%u ps=%08X indices=%u live=%llu private11=%llu private12=%llu",
                i,work.items[i]->key.shader.signature,work.items[i]->count,original,copy,samples[i]);
        }
        s.original=true;
        return true;
    }
    bool Take(ID3D11DeviceContext* context,UINT n) {
        if(!open)return false;
        CloseQuery();
        if(context!=dc || work.count>=result.expected)return Fail("unexpected mesh");
        Bindings live{};
        if(const char* why=live.Capture(dc,n))return Fail(why);
        if(!ApprovedLayout(live))return Fail("unqualified terrain layout");
        // The snapshot represents all visible inputs, including index
        // and indirect state. SO, predication and extra shader stages
        // cannot be inferred from the field constants.
        ID3D11Buffer* streams[4]{};
        dc->SOGetTargets(4,streams);
        bool stream=false;
        for(auto* buffer:streams)if(buffer){stream=true;buffer->Release();}
        if(stream)return Fail("stream output");
        ComPtr<ID3D11UnorderedAccessView> uav;
        dc->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,7,1,&uav);
        if(uav)return Fail("pixel UAV");
        const UINT i=work.count;
        auto& page=packets[i];
        // Preserve the 80-byte splat/material alignment as well as the
        // 256-byte constant alignment, even on a later atlas segment.
        const UINT baseRows=(work.rows+4)/5*5;
        if(UINT64(baseRows+live.rows)*kPitch>kCopyBudget)return Fail("snapshot capacity");
        if(!approved) {
            if(i && !SameTargets(packets[0].draw,live))return Fail("changed field destinations");
            ComPtr<ID3D11Device> device;dc->GetDevice(&device);
            if(!device || !page.Prepare(live,dc,device.Get(),baseRows*kPitch))return Fail("snapshot resources");
            if(!i && (!SetEngine(true) || !Initial()))return Fail("proof surfaces");
            if(!Pipeline(*engine.Get(),i))return Fail("proof pipeline");
        } else if(!page.Same(live,dc))return Fail("live mesh changed");
        page.Freeze(dc);
        work.items[i]=&page.draw;
        work.pipelines[i]=programs[i].Get();
        work.rows=baseRows+live.rows;
        ++work.count;work.indices+=n;
        result.recorded=work.count;result.programs|=FieldProgram(live.key.shader);
        if(!approved) {
            dc->Begin(liveQuery[i].Get());measuring=true;
            return false;
        }
        ++result.held;
        return true;
    }
    void Finish(bool abort) {
        if(!open)return;
        if(!geometry12::Current()){CancelSession();return;}
        CloseQuery();
        if(abort || work.count!=result.expected){Fail("incomplete field loop");return;}
        auto& s=result.gpu;
        // Capture the actual validated target before the proof engine
        // retires. Release builds do not run the debug surface sampler.
        result.width=engine->key.width;result.height=engine->key.height;
        if(!engine->Execute(packets[0].draw,s,!approved,&work)) {
            if(!work.submitted && !engine->fault && !geometry12::Current()){CancelSession();return;}
            Fail(engine->fault ? engine->fault : s.reason ? s.reason : "record rejected",true);return;
        }
        result.submitted=work.submitted;
        if(engine->fault){Fail(engine->fault,true);return;}
        if(!approved) {
            if(!Observe()){Fail("batch readback",true);return;}
            reference.reset();prior.Reset();
            if(result.screened && !s.Invalid() && !s.compared && s.samples==s.liveSamples) {
                Fail("incomplete coverage");return;
            }
            if(s.Invalid() || s.compared!=UINT64(engine->key.width)*engine->key.height*40) {
                Fail("batch mismatch",true);return;
            }
            if(!visible || !s.coverage){Fail("incomplete coverage");return;}
            if(!engine.Retire(dc))engine.Defer();
            if(!certificateOnly) {
                if(!SetEngine(false)){Fail("shared publication unavailable",true);return;}
                for(UINT i=0;i<work.count;++i)if(!Pipeline(*engine.Get(),i)){Fail("shared PSO",true);return;}
            }
            validated=work.count;
            approved=true;
        }
        result.approved=approved;result.complete=true;
        open=false;
    }
};

Batch::Batch() noexcept=default;
Batch::~Batch() noexcept=default;
void Batch::Collect(ID3D11DeviceContext* context) noexcept {
    decltype(state_)::Collect(context);LeafStream::Collect(context);
}
bool Batch::Open(ID3D11DeviceContext* dc,const void* owner,UINT meshes,bool certificateOnly) noexcept {
    if(!dc || !owner || meshes<(certificateOnly ? 1u : 2u) || meshes>kMaxMeshes || Active() || Stopped())return false;
    if(Approved() && (certificateOnly || state_->certificateOnly))return false;
    if(!Approved()) {
        if(state_ && !state_.Retire(dc))state_.Defer();
        if(!state_.Acquire(dc))return false;
        state_->owner=owner;state_->dc=dc;state_->certificateOnly=certificateOnly;
        if(!Hardware(dc,state_->result)){state_->Fail("unsupported adapter",true);return false;}
    } else if(owner!=state_->owner || state_->dc!=dc || meshes!=state_->validated)return false;
    auto& b=*state_.Get();
    if(b.approved) {
        // A second viewport may draw the same object with a different
        // G-buffer. Do not use or invalidate the first view's proof.
        ComPtr<ID3D11RenderTargetView> color;
        ComPtr<ID3D11DepthStencilView> depth;
        dc->OMGetRenderTargets(1,&color,&depth);
        if(color.Get()!=b.packets[0].targets[0].Get() || depth.Get()!=b.packets[0].dsv.Get())return false;
    }
    const auto vendor=b.result.adapter,chip=b.result.device;
    b.result={};b.work={};b.result.adapter=vendor;b.result.device=chip;
    b.result.expected=meshes;b.result.proof=!b.approved;b.open=true;
    return true;
}
bool Batch::Take(ID3D11DeviceContext* context,UINT count) noexcept {
    if(!Active())return false;
    try {return state_->Take(context,count);}
    catch(...){return state_->Fail("snapshot allocation",true);}
}
void Batch::Finish(bool abort) noexcept {
    if(!Active())return;
    try {state_->Finish(abort);}
    catch(...){state_->Fail("field submission exception",true);}
}
void Batch::CancelSession() noexcept {
    if(state_)state_->CancelSession();
}
bool Batch::Retire() noexcept {
    if(Active())return false;
    return !state_ || state_.Retire(state_->dc);
}
bool Batch::Active() const noexcept {return state_ && state_->open;}
bool Batch::Approved() const noexcept {return state_ && state_->approved && !state_->stopped && !state_->retiring;}
bool Batch::Stopped() const noexcept {return state_ && state_->stopped;}
#include "gpufx_field_color12_stream.inc"
const BatchStats& Batch::Report() const noexcept {
    static const BatchStats empty{};
    return state_ ? state_->result : empty;
}
