// Included inside gpufx_ui12_game.cpp's private namespace. Explicit
// developer survey only. This path never takes ownership of a draw.
namespace survey {
constexpr UINT indexedSite=0x113EDF3;
enum class Family : UINT {other,mask,solid,image2d,glyph};
struct Key {
    UINT caller=0,exactCaller=0,indexed=0,deferred=0,kind=0,vs=0,ps=0;
    UINT topology=0,stride=0,index=0;
    UINT slots=0,uavs=0,rt=0,w=0,h=0,samples=0,quality=0,z=0;
    UINT source=0,sw=0,sh=0,mips=0,srcSamples=0,misc=0;
    UINT vc[3]{},pc[3]{};
    UINT blend=0,srcBlend=0,dstBlend=0,write=0,mask=0;
};
struct Group {
    Key key{};
    UINT64 count=0,elements=0,runs=0,lastRun=0,longest=0,logged=0;
};
struct Totals {
    static constexpr UINT cap=256;
    Group groups[cap];
    UINT used=0,previous=cap;
    UINT64 calls=0,indexed=0,unknown=0,overflow=0,mask=0,solid=0,textured=0,glyph=0;
    UINT64 noTarget=0,simple=0,multi=0,eight=0,other=0,deferred=0,unresolved=0,composite=0;
    unsigned generation=0;
    bool inRun=false;
    UINT64 run=0,runs=0,maxRun=0;
    void Flush() noexcept {
        if(!calls)return;
        for(UINT i=0;i<used;++i) {
            auto& g=groups[i];if(g.logged==g.count)continue;
            g.logged=g.count;
            const auto& k=g.key;
            Log("UI12 survey group=%u draws=%llu elements=%llu runs=%llu longest=%llu site=%X exact=%u "
                "indexed=%u deferred=%u kind=%u vs=%08X ps=%08X topo=%u stride=%u ib=%u "
                "rtv=%X uav=%X dest=%ux%u/%u samples=%u/%u depth=%u src=%ux%u/%u/%u mips=%u misc=%X "
                "vc=%u/%u/%u pc=%u/%u/%u blend=%u/%u/%u/%X mask=%X",
                i,g.count,g.elements,g.runs,g.longest,k.caller,k.exactCaller,k.indexed,k.deferred,
                k.kind,k.vs,k.ps,k.topology,k.stride,k.index,k.slots,k.uavs,k.w,k.h,k.rt,k.samples,k.quality,
                k.z,k.sw,k.sh,k.source,k.srcSamples,k.mips,k.misc,k.vc[0],k.vc[1],k.vc[2],k.pc[0],k.pc[1],k.pc[2],
                k.blend,k.srcBlend,k.dstBlend,k.write,k.mask);
        }
        Log("UI12 survey summary thread=%u generation=%u calls=%llu Draw=%llu DrawIndexed=%llu "
            "mask=%llu solid=%llu texture=%llu glyph=%llu other=%llu zero=%llu single=%llu multi=%llu "
            "eight=%llu unknownTarget=%llu deferred=%llu composite=%llu runs8=%llu longest8=%llu "
            "groups=%u overflow=%llu indirect=%llu",
            GetCurrentThreadId(),generation,calls,calls-indexed,indexed,mask,solid,textured,glyph,unknown,
            noTarget,simple,multi,eight,other,deferred,composite,runs,maxRun,used,overflow,unresolved);
    }
    void Add(const Key& k,UINT n) noexcept {
        ++calls;indexed+=k.indexed;unresolved+=!k.exactCaller;
        switch(Family(k.kind)) {
        case Family::mask:++mask;break;
        case Family::solid:++solid;break;
        case Family::image2d:++textured;break;
        case Family::glyph:++glyph;break;
        default:++unknown;break;
        }
        if(k.deferred)++deferred;
        else if(!k.slots)++noTarget;
        else if(k.samples==1)++simple;
        else if(k.samples>1)++multi;
        else ++other;
        if(k.samples==8) {
            ++eight;
            if(!inRun){++runs;run=0;inRun=true;}
            if(++run>maxRun)maxRun=run;
            if(k.kind==UINT(Family::image2d) && !k.indexed && k.topology==5 && n==4 &&
               k.source==10 && k.rt==28 && !k.blend)++composite;
        } else inRun=false;
        UINT i=0;
        while(i<used && std::memcmp(&groups[i].key,&k,sizeof(k)))++i;
        if(i==cap)++overflow;
        else {
            auto& g=groups[i];
            if(i==used){g.key=k;++used;}
            ++g.count;g.elements+=n;
            if(i!=previous){++g.runs;g.lastRun=0;}
            if(++g.lastRun>g.longest)g.longest=g.lastRun;
        }
        previous=i;
        if(calls==1 || calls==1000 || calls%60000==0 || (k.kind==UINT(Family::mask) && mask==1))Flush();
    }
};
// Both signatures are checked before installing. At either replacement
// call, the upload helper has six pushes plus 0x68 bytes of locals.
// Non-indexed geometry also passes through the 0x113D4D0 adapter, which
// pushes one GPR and reserves 0x40. Unknown and tail callers stay marked.
UINT Origin(const void* returnSlot,bool indexed,UINT& exact) noexcept {
    __try {
        auto* stack=static_cast<const Byte* const*>(returnSlot);
        if(stack[0]!=image+(indexed?indexedSite:kDraw)+5)return 0;
        const auto* address=stack[0xA0/sizeof(void*)];
        if(address==image+0x113D521)address=stack[0xF0/sizeof(void*)];
        const auto n=reinterpret_cast<std::uintptr_t>(address)-reinterpret_cast<std::uintptr_t>(image);
        if(n<5 || n>0x1700000)return 0;
        if(address[-5]==0xE8) {
            const auto rel=At<int>(address-4,0);
            const auto target=std::int64_t(n)+rel;
            if(target==0x113D470 || target==0x113D4D0) {
                exact=1;return UINT(n)-5;
            }
        }
        return UINT(n);
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
void Widths(ID3D11DeviceContext* dc,bool vertex,UINT (&out)[3]) noexcept {
    ID3D11Buffer* buffers[3]{};
    if(vertex)dc->VSGetConstantBuffers(0,3,buffers);
    else dc->PSGetConstantBuffers(0,3,buffers);
    for(UINT i=0;i<3;++i)if(auto* cb=buffers[i]) {
        D3D11_BUFFER_DESC d{};cb->GetDesc(&d);out[i]=d.ByteWidth;cb->Release();
    }
}
void Bindings(ID3D11DeviceContext* dc,Key& k) noexcept {
    if(dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE){k.deferred=1;return;}
    ComPtr<ID3D11VertexShader> vertex;ComPtr<ID3D11PixelShader> pixel;
    dc->VSGetShader(&vertex,nullptr,nullptr);dc->PSGetShader(&pixel,nullptr,nullptr);
    const auto vs=Identity(vertex.Get()),ps=Identity(pixel.Get());k.vs=vs.stamp;k.ps=ps.stamp;
    if(k.vs==0x64957DBA && k.ps==0x57B4C9AA)k.kind=UINT(Family::mask);
    if(k.vs==0x86E32222 && k.ps==0x9F4A7028)k.kind=UINT(Family::solid);
    if(k.vs==0x839C0D55 && k.ps==0xA98615E9)k.kind=UINT(Family::image2d);
    if(k.vs==0x383B40A2 && k.ps==0x0F63D7C4)k.kind=UINT(Family::glyph);
    D3D11_PRIMITIVE_TOPOLOGY topology{};dc->IAGetPrimitiveTopology(&topology);k.topology=topology;
    ComPtr<ID3D11Buffer> buffer;
    UINT offset=0;dc->IAGetVertexBuffers(0,1,&buffer,&k.stride,&offset);
    if(k.indexed) {
        DXGI_FORMAT format{};buffer.Reset();
        dc->IAGetIndexBuffer(&buffer,&format,&offset);k.index=format;
    }
    ID3D11RenderTargetView* rt[8]{};
    ComPtr<ID3D11DepthStencilView> depth;
    dc->OMGetRenderTargets(8,rt,&depth);
    for(UINT i=0;i<8;++i)if(rt[i]) {
        if(!k.slots) {
            const auto d=Shape(rt[i]);D3D11_RENDER_TARGET_VIEW_DESC v{};rt[i]->GetDesc(&v);
            k.w=d.Width;k.h=d.Height;k.rt=v.Format;k.samples=d.SampleDesc.Count;k.quality=d.SampleDesc.Quality;
        }
        k.slots|=1u<<i;rt[i]->Release();
    }
    if(!k.slots) {
        ID3D11UnorderedAccessView* outputs[8]{};
        dc->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,8,outputs);
        for(UINT i=0;i<8;++i)if(outputs[i]){k.uavs|=1u<<i;outputs[i]->Release();}
    }
    if(depth) {D3D11_DEPTH_STENCIL_VIEW_DESC d{};depth->GetDesc(&d);k.z=d.Format;}
    ComPtr<ID3D11ShaderResourceView> input;
    dc->PSGetShaderResources(0,1,&input);
    if(input) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};input->GetDesc(&v);
        const auto d=Shape(input.Get());
        k.sw=d.Width;k.sh=d.Height;k.source=v.Format;k.mips=d.MipLevels;k.srcSamples=d.SampleDesc.Count;k.misc=d.MiscFlags;
    }
    ComPtr<ID3D11BlendState> blend;float factors[4]{};
    dc->OMGetBlendState(&blend,factors,&k.mask);
    if(blend) {
        D3D11_BLEND_DESC d{};blend->GetDesc(&d);const auto& b=d.RenderTarget[0];
        k.blend=b.BlendEnable;k.srcBlend=b.SrcBlend;k.dstBlend=b.DestBlend;k.write=b.RenderTargetWriteMask;
    } else k.write=D3D11_COLOR_WRITE_ENABLE_ALL;
    Widths(dc,true,k.vc);Widths(dc,false,k.pc);
}
#include "gpufx_ui12_hud_survey.inc"
thread_local std::unique_ptr<Totals> totals;
void Observe(ID3D11DeviceContext* dc,UINT n,bool indexed,const void* caller,const Byte* state=nullptr) noexcept {
    if(!totals)totals.reset(new(std::nothrow) Totals);
    if(!totals)return;
    const auto now=epoch.load(std::memory_order_acquire);
    if(totals->generation!=now){totals->Flush();totals->generation=now;}
    Key k{};
    k.indexed=indexed;k.caller=Origin(caller,indexed,k.exactCaller);
    Bindings(dc,k);
    if(bindings::active && !k.deferred) {
        if(bindings::trace.clearing)++bindings::trace.drawsInside;
        hudsurvey::Observe(dc,k);
    }
    if(state && !k.deferred)bindings::Inspect(dc,state,k.caller,k.vs,k.samples);
    totals->Add(k,n);
}
void STDMETHODCALLTYPE Indexed(ID3D11DeviceContext* dc,UINT n,UINT start,INT base) {
    if(enabled.load(std::memory_order_acquire)) {
        if(selected==Mode::Survey)Observe(dc,n,true,_AddressOfReturnAddress());
        else hudgame::Flush();
        if(!start && !base) {
            if(litSurvey && lit12::Try(dc,n))return;
            if(selected!=Mode::Survey && trailgame::Try(dc,n,true))return;
        }
    }
    dc->DrawIndexed(n,start,base);
    coverage::Count(indexedSite+3,coverage::Op::DrawIndexed,coverage::Path::Game11);
}
bool InstallIndexed() noexcept {
    // A partial trail installation may already own this call site. The
    // second subscriber must share the exact same terminal, not patch it.
    static bool installed=false;
    if(installed)return true;
    constexpr Byte expected[]={0x48,0x8B,0x01,0xFF,0x50,0x60};
    Byte thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Indexed);
    std::memcpy(thunk+2,&fn,sizeof(fn));
    const bool hooked=edf::RedirectToCode(image+indexedSite,expected,sizeof(expected),thunk,sizeof(thunk))!=nullptr;
    if(hooked){coverage::Owner(indexedSite+3);installed=true;}
    return hooked;
}
} // namespace survey
