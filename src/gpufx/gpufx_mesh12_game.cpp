// Capture two indexed call sites in the native model helper and, only
// by explicit request, the verified terrain depth site in the same
// ordered run. No device vtable or foreign draws.
#include "gpufx_mesh12_game.h"
#include "gpufx_field_color12_batch.h"
#include "gpufx_material12_install.h"
#include "gpufx_instance12_game.h"
#include "gpufx_extra_instances12_game.h"
#include "gpufx_mesh12_session.h"
#include "gpufx_mesh12_coverage.h"
#include "../hd_stream.h"
#include "gpufx_mesh12_paint.h"
#include "gpufx_mesh12_paint_plan.h"
#include "dx12_device.h"
#include "gpufx_mesh12_plan.h"
#include "../continuous_laser_logic.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../fp_skin_gpu.h"
#include "../thermal.h"
#include <atomic>
#include <unordered_map>
#include <wrl/client.h>
#include <cstring>
#include <cwchar>

namespace crew {bool FirstPersonNativeAnimationDraw(const void* vtable) noexcept;}
namespace crew::mesh12 {
namespace {
using Byte=unsigned char;
constexpr unsigned kLod=0x1103DA0;
using LodFn=void(*)(Byte*,Byte*,int,Byte*,Byte*,std::uint8_t);
std::atomic<bool> installed{false};
std::atomic<bool> opaqueEndReady{false};
bool joinedColour=false;
bool streamDepth=false;
bool opaqueGrassNoop=false;
static_assert(opaque::Choice::capacity*paint::kChannels==D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE);
std::atomic<UINT64> resetEpoch{0};
bool enabled[2]{},grouped[2]{},proof=false,joint=false,cutout=false,focus=false,dense=false;
// A development-only fingerprint of unhandled materials. Bound objects
// are read before the prefix is returned, without a GPU readback.
bool diagnose=false;
constexpr GUID kDiagnostic={0x7b3bcced,0x8e84,0x4d26,{0xaa,0x27,0x54,0xa9,0xca,0x4e,0xf3,0x6f}};
struct Signature {UINT bytes=0,stamp=0;};
void Remember(ID3D11DeviceChild* shader,const void* data,SIZE_T length) noexcept {
    if(!diagnose || !shader || !data || !length || length>UINT_MAX)return;
    const Signature code{UINT(length),Stamp(data,length)};
    shader->SetPrivateData(kDiagnostic,sizeof(code),&code);
}
Signature Identity(ID3D11DeviceChild* shader) noexcept {
    Signature id{};
    UINT bytes=sizeof(id);
    if(shader)shader->GetPrivateData(kDiagnostic,&bytes,&id);
    return id;
}
void Material(ID3D11DeviceContext* dc,int pass) noexcept {
    using Microsoft::WRL::ComPtr;
    static thread_local UINT64 signatures[32]{};
    static thread_local UINT count=0;
    if(!dc || count>=32)return;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
    const auto v=Identity(vs.Get()),p=Identity(ps.Get());
    const auto key=(UINT64(v.stamp)<<32)|p.stamp;
    for(UINT i=0;i<count;++i)if(signatures[i]==key)return;
    signatures[count++]=key;
    ComPtr<ID3D11ShaderResourceView> tex,extra;
    dc->PSGetShaderResources(0,1,&tex);dc->PSGetShaderResources(1,1,&extra);
    D3D11_TEXTURE2D_DESC t{};D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    if(tex) {
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> image2d;
        tex->GetDesc(&view);tex->GetResource(&resource);
        if(resource && SUCCEEDED(resource.As(&image2d)))image2d->GetDesc(&t);
    }
    ComPtr<ID3D11Buffer> vertex,vcb,pcb;
    UINT stride=0,offset=0;
    dc->IAGetVertexBuffers(0,1,&vertex,&stride,&offset);
    dc->VSGetConstantBuffers(2,1,&vcb);dc->PSGetConstantBuffers(2,1,&pcb);
    D3D11_BUFFER_DESC a{},b{};if(vcb)vcb->GetDesc(&a);if(pcb)pcb->GetDesc(&b);
    ComPtr<ID3D11SamplerState> sampler;dc->PSGetSamplers(0,1,&sampler);
    D3D11_SAMPLER_DESC sample{};if(sampler)sampler->GetDesc(&sample);
    Log("MESH12 material pass=%d vs=%08X/%u ps=%08X/%u stride=%u cb2=%u/%u same=%d "
        "t0=%u/%u extent=%ux%u mips=%u usage=%u flags=%X/%X t1=%d sampler=%u anisotropy=%u",
        pass,v.stamp,v.bytes,p.stamp,p.bytes,stride,a.ByteWidth,b.ByteWidth,vcb && vcb.Get()==pcb.Get(),
        unsigned(view.Format),unsigned(t.Format),t.Width,t.Height,t.MipLevels,unsigned(t.Usage),t.BindFlags,
        t.MiscFlags,extra!=nullptr,unsigned(sample.Filter),sample.MaxAnisotropy);
}
struct Totals {
    std::uint64_t models=0,seen=0,indices=0,eligible=0,batches=0,native=0,nativeIndices=0,fallback=0;
    unsigned viewModels=0,previous=0,skip=0,tests=0,exact=0,rejects=0;
    bool used=false,failed=false;
    std::uint64_t owners=0,joined=0,depthBytes=0;
    unsigned longest=0,reused=0,mixedExact=0,maxPages=0;
    std::uint64_t pages=0,split=0;
    std::uint64_t packed=0,savedPalette=0,savedTransfer=0;
    std::uint64_t lists=0,saved=0,fieldReplay=0,cutoutDraws=0,cutoutNative=0,cutoutExact=0,textures=0;
    std::uint64_t fieldSeen=0,fieldIndices=0,fieldAccepted=0,fieldNative=0,fieldNativeIndices=0,mixed=0;
    std::uint64_t extraBatches=0,extraDraws=0,busy=0,protectedSlots=0,tiledBytes=0,tiledPages=0;
    unsigned transfers=0,peakTransfers=0;
    bool Choose(unsigned view,bool possible,bool ordered=false) noexcept {
        if(possible)++viewModels;
        if((used && !(streamDepth && ordered)) || failed || !possible)return false;
        if(!proof)return true;
        return viewModels>skip && tests<12 && (exact<4 || (joint && !focus && mixedExact<2)) && view>=4 && (view-4)%17==0;
    }
};
struct Scene {
    Renderer renderer;
    field12::SpanHistory<continuous::ViewKey,Weights> history,shadowHistory;
    DensePlan plan,shadows;
    DensePlan& Planning(int stage) noexcept {return stage==3 ? shadows : plan;}
    const void* commander=nullptr;
    const Byte* const* list=nullptr;
    std::size_t length=0;
    std::uint64_t planned=0,missed=0;
    UINT64 epoch=0;
    unsigned pendingViews=0;
    bool Fresh() const noexcept {
        return geometry12::Current() && epoch==resetEpoch.load(std::memory_order_acquire);
    }
    Totals pass[2];
    unsigned views=0;
};
thread_local Scene scene;
// Optional read-only census for direct, unmasked opaque LOD draws.
// Sampling never changes slots, records shader data or reads the GPU.
struct ColourProgram {
    Signature vs{},ps{};
    UINT64 draws=0,indices=0;
};
struct ColourCensus {
    ColourProgram types[128]{};
    UINT used=0;
    UINT64 models=0,draws=0,indices=0,sampled=0,overflow=0;
    void Record(ID3D11DeviceContext* dc,UINT n) noexcept {
        using Microsoft::WRL::ComPtr;
        ++draws;indices+=n;
        if(scene.views>1200 && scene.views%251>3)return;
        ++sampled;
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        const auto v=Identity(vs.Get()),p=Identity(ps.Get());
        for(unsigned i=0;i<used;++i) {
            auto& program=types[i];
            if(program.vs.stamp==v.stamp && program.ps.stamp==p.stamp &&
               program.vs.bytes==v.bytes && program.ps.bytes==p.bytes) {
                ++program.draws;program.indices+=n;return;
            }
        }
        if(used>=128){++overflow;return;}
        const auto id=used++;
        types[id]={v,p,1,n};
        ComPtr<ID3D11Buffer> vertex,index;
        UINT stride=0,vo=0,io=0;
        DXGI_FORMAT format{};
        dc->IAGetVertexBuffers(0,1,&vertex,&stride,&vo);dc->IAGetIndexBuffer(&index,&format,&io);
        D3D11_BUFFER_DESC vb{},ib{};
        if(vertex)vertex->GetDesc(&vb);
        if(index)index->GetDesc(&ib);
        UINT c[2][4]{};
        for(unsigned i=0;i<4;++i) {
            ComPtr<ID3D11Buffer> a,b;
            dc->VSGetConstantBuffers(i,1,&a);dc->PSGetConstantBuffers(i,1,&b);
            D3D11_BUFFER_DESC x{},y{};
            if(a)a->GetDesc(&x);
            if(b)b->GetDesc(&y);
            c[0][i]=x.ByteWidth;c[1][i]=y.ByteWidth;
        }
        Log("MESHCOLOR12 program id=%u vs=%08X/%u ps=%08X/%u stride=%u offsets=%u/%u format=%u "
            "bind=%X/%X usage=%u/%u cbVS=%u,%u,%u,%u cbPS=%u,%u,%u,%u",
            id,v.stamp,v.bytes,p.stamp,p.bytes,stride,vo,io,unsigned(format),vb.BindFlags,ib.BindFlags,
            unsigned(vb.Usage),unsigned(ib.Usage),c[0][0],c[0][1],c[0][2],c[0][3],c[1][0],c[1][1],c[1][2],c[1][3]);
        UINT width[8]{},height[8]{},mips[8]{},formats[8]{},dims[8]{},bits=0;
        for(unsigned i=0;i<8;++i) {
            ComPtr<ID3D11ShaderResourceView> srv;
            dc->PSGetShaderResources(i,1,&srv);
            if(!srv)continue;
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};srv->GetDesc(&view);
            formats[i]=unsigned(view.Format);dims[i]=unsigned(view.ViewDimension);
            ComPtr<ID3D11Resource> r;ComPtr<ID3D11Texture2D> texture;
            srv->GetResource(&r);
            if(r && SUCCEEDED(r.As(&texture))) {
                D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
                width[i]=d.Width;height[i]=d.Height;mips[i]=d.MipLevels;
                if(d.MiscFlags&D3D11_RESOURCE_MISC_SHARED_NTHANDLE)bits|=1u<<i;
            }
        }
        ComPtr<ID3D11SamplerState> sampler;
        dc->PSGetSamplers(0,1,&sampler);
        D3D11_SAMPLER_DESC samp{};if(sampler)sampler->GetDesc(&samp);
        Log("MESHCOLOR12 textures id=%u dims=%u,%u,%u,%u,%u,%u,%u,%u formats=%u,%u,%u,%u,%u,%u,%u,%u "
            "sizes=%ux%u/%u,%ux%u/%u,%ux%u/%u,%ux%u/%u,%ux%u/%u,%ux%u/%u,%ux%u/%u,%ux%u/%u shared=%02X filter=%u/%u",
            id,dims[0],dims[1],dims[2],dims[3],dims[4],dims[5],dims[6],dims[7],
            formats[0],formats[1],formats[2],formats[3],formats[4],formats[5],formats[6],formats[7],
            width[0],height[0],mips[0],width[1],height[1],mips[1],width[2],height[2],mips[2],width[3],height[3],mips[3],
            width[4],height[4],mips[4],width[5],height[5],mips[5],width[6],height[6],mips[6],width[7],height[7],mips[7],
            bits,unsigned(samp.Filter),samp.MaxAnisotropy);
        ID3D11RenderTargetView* outputs[8]{};
        ComPtr<ID3D11DepthStencilView> depth;
        dc->OMGetRenderTargets(8,outputs,&depth);
        UINT rt=0,shared=0;
        for(UINT i=0;i<8;++i)if(outputs[i]) {
            rt|=1u<<i;
            ComPtr<ID3D11Resource> r;
            ComPtr<ID3D11Texture2D> texture;
            outputs[i]->GetResource(&r);outputs[i]->Release();
            if(r && SUCCEEDED(r.As(&texture))) {
                D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
                if(d.MiscFlags&D3D11_RESOURCE_MISC_SHARED_NTHANDLE)shared|=1u<<i;
            }
        }
        ComPtr<ID3D11BlendState> blend;
        ComPtr<ID3D11DepthStencilState> state;
        UINT sampleMask=0;
        dc->OMGetBlendState(&blend,nullptr,&sampleMask);dc->OMGetDepthStencilState(&state,nullptr);
        D3D11_BLEND_DESC b{};if(blend)blend->GetDesc(&b);
        D3D11_DEPTH_STENCIL_DESC d{};
        d.DepthEnable=TRUE;d.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;d.DepthFunc=D3D11_COMPARISON_LESS;
        if(state)state->GetDesc(&d);
        UINT writes=0,blending=0;
        for(UINT i=0;i<8;++i) {
            const auto& target=b.RenderTarget[b.IndependentBlendEnable ? i : 0];
            writes|=UINT(blend ? target.RenderTargetWriteMask : 15)<<(i*4);
            if(target.BlendEnable)blending|=1u<<i;
        }
        Log("MESHCOLOR12 state id=%u targets=%02X shared=%02X blend=%02X writes=%08X alpha=%d samples=%08X "
            "depth=%d test=%u write=%u stencil=%d",id,rt,shared,blending,writes,b.AlphaToCoverageEnable,sampleMask,
            depth && d.DepthEnable,unsigned(d.DepthFunc),unsigned(d.DepthWriteMask),d.StencilEnable);
    }
    void Report() const noexcept {
        if(!scene.views || !draws || scene.views%1200)return;
        Log("MESHCOLOR12 coverage views=%u models=%llu draws=%llu indices=%llu sampled=%llu variants=%u overflow=%llu",
            scene.views,models,draws,indices,sampled,used,overflow);
        if(scene.views==1200 || scene.views%6000==0)
            for(unsigned i=0;i<used;++i)Log("MESHCOLOR12 frequency views=%u id=%u draws=%llu indices=%llu",
                                          scene.views,i,types[i].draws,types[i].indices);
    }
};
thread_local ColourCensus census;
thread_local ID3D11DeviceContext* collecting=nullptr;
bool inspectColour=false;
bool ColourHardware(ID3D11DeviceContext* dc) noexcept {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;dc->GetDevice(&device);
    ComPtr<ID3D11On12Device> other;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter1> base;
    DXGI_ADAPTER_DESC1 desc{};
    return device && FAILED(device.As(&other)) && SUCCEEDED(device.As(&dxgi)) &&
           SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&base)) &&
           SUCCEEDED(base->GetDesc1(&desc)) && !(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE);
}
#include "gpufx_mesh12_paint_game.inc"
struct Run {
    Totals* total;
    ID3D11DeviceContext* context;
    int pass;
    bool candidate,open,first;
    unsigned count,owners;
    Stats result;
    unsigned fields=0,fieldIndices=0;
    std::size_t firstField=0;
    MarkDepth mark=nullptr;
    bool ordered=false,preferred=false;
    unsigned reserve=0;

    void Refusal(const Stats& s) noexcept {
        if(++total->rejects<=4 || total->rejects%4096==0)
            Log("MESH12 refused pass=%d view=%u reason=%s hr=%08lX rejects=%u prefix=%u required=%llu",
                pass,scene.views,s.failure ? s.failure : "unknown",s.error,total->rejects,count,s.requiredBytes);
    }
    void Finish() noexcept {
        if(!open)return;
        open=false;candidate=false;
        scene.renderer.End(result,!scene.Fresh());
        if(!count)return;
        auto& t=*total;
        t.used=true;
        if(result.replayed){t.fallback+=count-fields;t.fieldReplay+=fields;}
        if(result.failure)Refusal(result);
        if(result.copiedDepth) {
            auto& plan=scene.Planning(pass);
            if(ordered && plan.history && preferred)plan.Handoff(count,result.indices,owners);
            if(t.transfers++) {++t.extraBatches;t.extraDraws+=count;}
            if(t.transfers>t.peakTransfers)t.peakTransfers=t.transfers;
            ++t.batches;t.owners+=owners;t.joined+=owners>1;t.reused+=result.reusedDepth;
            t.depthBytes+=std::uint64_t(result.width)*result.height*8;
            t.pages+=result.pages;t.split+=result.pages>1;
            t.tiledBytes+=result.tiledBytes;t.tiledPages+=result.tiledPages;
            if(result.pages>t.maxPages)t.maxPages=result.pages;
            t.lists+=result.reusedCommands;t.saved+=result.savedGeometry;
            t.packed+=result.bytes;t.savedPalette+=result.savedPalette;t.savedTransfer+=result.savedTransfer;
            t.cutoutDraws+=result.clipped;t.textures+=result.textures;
            if(result.clipped==count && result.Exact())++t.cutoutExact;
            if(owners>t.longest)t.longest=owners;
            if(fields && count>fields){++t.mixed;t.mixedExact+=result.Exact();}
            if(!proof) {
                t.native+=count-fields;t.nativeIndices+=result.indices-fieldIndices;
                t.cutoutNative+=result.clipped;
                t.fieldNative+=fields;t.fieldNativeIndices+=fieldIndices;
                if(fields && mark)mark(firstField,fields);
            }
        }
        if(proof) {
            ++t.tests;
            t.exact+=result.Exact();
            t.failed=result.different || (result.executed && !result.compared);
            Log("MESH12 proof pass=%d view=%u count=%u indices=%u kinds=%02X extent=%ux%u slice=%u "
                "compared=%d changed=%u/%u different=%u first=%u,%u z=%08X/%08X status=%s hr=%08lX "
                "tests=%u exact=%u owners=%u reused=%d field=%u model=%u mixedExact=%u "
                "cutouts=%u textures=%u cutoutExact=%llu",pass,scene.views,count,result.indices,result.kinds,result.width,result.height,
                result.slice,result.compared,result.changed11,result.changed12,result.different,result.x,result.y,
                result.reference,result.candidate,result.failure ? result.failure : result.different ? "different" :
                result.Exact() ? "identical" : "no coverage",result.error,t.tests,t.exact,owners,result.reusedDepth,fields,count-fields,t.mixedExact,
                result.clipped,result.textures,t.cutoutExact);
        } else if(result.copiedDepth && (t.batches<=3 || t.batches%300==0)) {
            Log("MESH12 submitted pass=%d view=%u count=%u indices=%u kinds=%02X extent=%ux%u slice=%u "
                "directDepth=0 copiedDepth=%d bytes=%u owners=%u reused=%d field=%u model=%u cutouts=%u textures=%u pages=%u",pass,scene.views,count,result.indices,result.kinds,
                result.width,result.height,result.slice,result.copiedDepth,result.bytes,owners,result.reusedDepth,fields,count-fields,result.clipped,result.textures,result.pages);
        }
    }
    bool Add(ID3D11DeviceContext* dc,UINT n,UINT start,INT base,unsigned origin,bool terrain=false,
             std::size_t event=0,MarkDepth commit=nullptr) noexcept {
        if(!scene.Fresh()){Finish();candidate=false;return false;}
        auto& t=*total;
        auto& plan=scene.Planning(pass);
        const bool measure=ordered && plan.history;
        if(terrain){++t.fieldSeen;t.fieldIndices+=n;}
        else {++t.seen;t.indices+=n;}
        if(!candidate){if(measure)plan.Observe(n,terrain);return false;}
        // A visible body elsewhere in a mixed batch is not evidence
        // that an alpha-tested part affected the depth surface.
        if(focus && (terrain || !CutoutBound(dc))){Finish();return false;}
        if(dc!=context || start || base) {Finish();candidate=false;return false;}
        if(!open) {
            if(!scene.renderer.Begin(dc,proof,result,cutout,reserve)) {
                if(streamDepth && result.error==DXGI_ERROR_WAS_STILL_DRAWING) {
                    ++t.busy;
                    // Include the first denied row too. Otherwise the
                    // heaviest late owner looks cheap in the next view.
                    if(measure){plan.crowded=true;plan.Observe(n,terrain);}
                    if(result.failure && !std::strcmp(result.failure,"preferred run reserved"))++t.protectedSlots;
                } else Refusal(result);
                candidate=false;t.used=true;return false;
            }
            open=true;
        }
        Stats why{};
        if(!scene.renderer.Capture(n,why,origin)) {
            // Preserve submission order. Finish the accepted prefix
            // before the original unsupported material can write Z.
            if(diagnose && t.rejects<256)Material(dc,pass);
            if(measure)plan.CloseRun();
            Refusal(why);Finish();return false;
        }
        if(measure)plan.Observe(n,terrain);
        if(first){first=false;++owners;}
        ++count;
        if(terrain) {
            if(!fields){firstField=event;mark=commit;}
            else if(event!=firstField+fields || commit!=mark)mark=nullptr;
            ++fields;fieldIndices+=n;++t.fieldAccepted;
        } else ++t.eligible;
        return true;
    }
};
thread_local Run* current=nullptr;
thread_local Run span{};
thread_local Sequence sequence{};
thread_local const void* fieldOwner=nullptr;
thread_local bool firstFieldDraw=false;
template<unsigned Origin>
void STDMETHODCALLTYPE Indexed(ID3D11DeviceContext* dc,UINT n,UINT start,INT base) noexcept {
    if(!scene.Fresh()) {
        if(current){current->Finish();current->candidate=false;}
        span.Finish();
        if(colourMode!=Mode::off)paintControl.Boundary("session");
        dc->DrawIndexed(n,start,base);
        coverage::geometry::Original(Origin);
        return;
    }
    if(collecting && !current) {
        if(dc!=collecting || start || base) {
            if(joinedColour) {
                paintControl.InvalidArguments();
            } else if(paintControl.active)paintControl.Abort("draw arguments changed");
        } else if(inspectColour)census.Record(dc,n);
        else if(paintControl.Take(dc,n,Origin))return;
    }
    if(!current || !current->Add(dc,n,start,base,Origin)) {
        dc->DrawIndexed(n,start,base);
        coverage::geometry::Original(Origin);
    }
}
void Lod(Byte* level,Byte* ctx,int pass,Byte* skin,Byte* pose,std::uint8_t flag) {
    const auto draw=reinterpret_cast<LodFn>(image+kLod);
    const bool actor=sequence.Consume(pass);
    const auto previous=current;
    if(!scene.Fresh()) {
        if(previous){previous->Finish();previous->candidate=false;}
        span.Finish();
        if(colourMode!=Mode::off)paintControl.Boundary("session");
        draw(level,ctx,pass,skin,pose,flag);return;
    }
    const bool colour=(inspectColour || colourMode!=Mode::off) && pass==1 && scene.views && ctx && level &&
                      !flag && !fpskin::Active() && !thermal::WantsCapture();
    const void* model=nullptr;
    if(joinedColour) {
        model=paintControl.order.Consume(ctx,pass);
        if(!colour || previous || collecting) {
            if(model)paintControl.order.obscured=true;
            model=nullptr;
        }
        if(!model)paintControl.Boundary("outside opaque sequence");
    }
    if(previous) {
        previous->Finish();previous->candidate=false;
        current=nullptr;
        __try {draw(level,ctx,pass,skin,pose,flag);}
        __finally {current=previous;}
        return;
    }
    if(collecting && paintControl.active)paintControl.Abort("nested model");
    if(colour) {
        span.Finish();
        auto* const outer=collecting;
        collecting=outer ? nullptr : At<ID3D11DeviceContext*>(ctx,8);
        if(collecting) {
            if(inspectColour)++census.models;
            else paintControl.Open(level,collecting,model);
        } else if(model)paintControl.Boundary("missing immediate context");
        __try {draw(level,ctx,pass,skin,pose,flag);}
        __finally {
            if(collecting && !inspectColour)paintControl.Close(model!=nullptr);
            collecting=outer;
        }
        return;
    }
    if((pass!=0 && pass!=3) || !enabled[pass==3] || !scene.views || !ctx || !level || flag ||
       fpskin::Active() || thermal::WantsCapture()) {
        span.Finish();
        draw(level,ctx,pass,skin,pose,flag);return;
    }
    auto* const dc=At<ID3D11DeviceContext*>(ctx,8);
    if(!actor || span.context!=dc || span.pass!=pass)span.Finish();
    auto& t=scene.pass[pass==3];++t.models;
    const auto meshes=At<std::uint64_t>(level,0xC0);
    auto& plan=scene.Planning(pass);
    const bool scheduled=plan.history!=nullptr;
    const auto option=DepthAdmission::Select(streamDepth,actor,scheduled,plan.rangeValid,
                                              plan.armed,plan.chosen!=0);
    const bool choose=scene.Fresh() && t.Choose(scene.views,meshes>=((focus || scheduled || (actor && streamDepth)) ? 1u : 2u),actor)
                      && option.admit;
    Run one{&t,dc,pass,choose,false,true,0,0,{}};
    one.reserve=plan.Keep(option.reserve);one.preferred=scheduled && plan.armed;
    if(actor && !span.open){span=one;span.ordered=true;}
    current=actor ? &span : &one;
    current->first=true;
    __try {draw(level,ctx,pass,skin,pose,flag);}
    __finally {
        current=nullptr;
        if(!actor)one.Finish();
    }
}

HRESULT STDMETHODCALLTYPE LayoutHook(ID3D11Device* device,const D3D11_INPUT_ELEMENT_DESC* elements,
                                     UINT count,const void* code,SIZE_T bytes,ID3D11InputLayout** out) noexcept {
    const auto hr=device->CreateInputLayout(elements,count,code,bytes,out);
    if(SUCCEEDED(hr) && out && *out) {
        TagLayout(*out,elements,count);
        instance12::TagLayout(*out,elements,count);
        extra_instances12::TagLayout(*out,elements,count);
    }
    return hr;
}

bool Fingerprint(unsigned start,unsigned length,unsigned stamp) noexcept {
    return edf::Readable(image+start,length) && Stamp(image+start,length)==stamp;
}
bool Dispatch(unsigned site,const Byte* expected,std::size_t size,std::size_t preserve,
              std::uintptr_t address,edf::Branch branch=edf::Branch::kCall) noexcept {
    // Preserve the final LEA/MOV of RDX for the two input-layout sites.
    // All other argument registers and stack slots already match the ABI.
    Byte thunk[20]{};
    if(preserve+12>sizeof(thunk))return false;
    std::memcpy(thunk,expected,preserve);
    thunk[preserve]=0x48;thunk[preserve+1]=0xb8;
    std::memcpy(thunk+preserve+2,&address,sizeof(address));
    thunk[preserve+10]=0xff;thunk[preserve+11]=0xe0;
    return edf::RedirectToCode(image+site,expected,size,thunk,preserve+12,branch)!=nullptr;
}
}
void OnVertex(ID3D11VertexShader* vs,const void* data,SIZE_T length) noexcept {
    if(installed.load(std::memory_order_acquire)) {
        TagVertex(vs,data,length);Remember(vs,data,length);
        if(colourMode!=Mode::off)paint::TagVertex(vs,data,length);
    }
}
void OnPixel(ID3D11PixelShader* ps,const void* data,SIZE_T length) noexcept {
    if(installed.load(std::memory_order_acquire)) {
        TagPixel(ps,data,length);Remember(ps,data,length);
        if(colourMode!=Mode::off)paint::TagPixel(ps,data,length);
    }
}
bool Batching() noexcept {
    return installed.load(std::memory_order_acquire) && (grouped[0] || grouped[1]);
}
void OpaqueEndInstalled() noexcept {
    opaqueEndReady.store(true,std::memory_order_release);
}
void BeforeOpaque(const void* system,const void* object,int pass,bool thermalOverride) noexcept {
    if(!installed.load(std::memory_order_acquire) || !joinedColour ||
       !opaqueEndReady.load(std::memory_order_acquire))return;
    auto& order=paintControl.order;
    if(!scene.Fresh()){
        fieldcolor::AdvanceOpaque(nullptr,nullptr,false);paintControl.Boundary("session");order={};return;
    }
    const auto* base=static_cast<const Byte*>(system);
    const auto* item=static_cast<const Byte*>(object);
    const auto* native=base ? At<const void*>(base,0x10) : nullptr;
    const auto count=base ? At<std::size_t>(base,0x30) : 0;
    auto* list=base ? At<const void* const*>(base,0x20) : nullptr;
    if(!order.started && (!count || count>opaque::Order::maxLength ||
       !list || !Readable(list,count*sizeof(void*))))list=nullptr;
    auto role=opaque::Role::barrier;
    bool directField=false;
    if(thermalOverride || !item || pass!=1 || collecting || current)order.obscured=true;
    if(pass==1 && !thermalOverride && item && !collecting && !current && scene.Fresh()) {
        // +18 is a pure append. The stock grass collector checks
        // pass!=0 and returns immediately. Neither gets a model ticket.
        const auto* vt=At<const Byte*>(item,0);
        if(At<const void*>(item,0x18))role=opaque::Role::append;
        else if(opaqueGrassNoop && vt==image+0x178CEC8 && At<Byte*>(vt,8)==image+0x167620)
            role=opaque::Role::append;
        else if(FirstPersonNativeAnimationDraw(vt))role=opaque::Role::actor;
        else directField=vt && At<const Byte*>(vt,8)==image+0x10EE90;
    }
    const bool carry=order.Before(system,native,list,count,object,role);
    // A model and a terrain packet cannot simultaneously own the
    // deferred outputs. Drain before entering any unknown callback.
    fieldcolor::AdvanceOpaque(system,item,directField && order.valid && !order.obscured);
    if(!carry) {
        if(!streamColour) {
            ++paintControl.plan.census.barriers;
            if(paintControl.second)++paintControl.second->plan.census.barriers;
        }
        paintControl.Boundary("opaque boundary");
    }
}
void EndOpaque() noexcept {
    if(!installed.load(std::memory_order_acquire) || !joinedColour)return;
    paintControl.EndList();
    fieldcolor::AdvanceOpaque(nullptr,nullptr,false);
}
bool SelectView(const continuous::ViewKey& key) noexcept {
    if(!Batching() || !joint || !grouped[0])return false;
    if(dense && scene.Fresh()) {
        scene.plan.Start(scene.history.ForView(key));
        if(streamDepth && grouped[1])scene.shadows.Start(scene.shadowHistory.ForView(key));
    }
    // The joint path owns this pass. Do not simultaneously learn an
    // empty standalone view from a block never offered to field12.
    return true;
}
namespace {
DispatchKind Identify(const Byte* obj,Classifier classify) noexcept {
    if(!obj)return DispatchKind::other;
    const auto type=classify(obj);
    if(type==field12::Submission::queued)return DispatchKind::queue;
    if(joint && type==field12::Submission::terrain)return DispatchKind::terrain;
    if(!At<void*>(obj,0x18) && FirstPersonNativeAnimationDraw(At<const void*>(obj,0)))
        return DispatchKind::actor;
    return DispatchKind::other;
}
void AdvancePlan(const Byte* commander,const Byte* object,DispatchKind kind,Classifier classify,int pass) noexcept {
    auto& plan=scene.Planning(pass);
    // Fingerprinted loops 0x11E400B and 0x11E4099 iterate the same
    // commander's +60/+70 or +20/+30 list respectively.
    const unsigned offset=pass==3 ? 0x20 : 0x60;
    if(!plan.open) {
        auto& main=scene.pass[pass==3];
        scene.commander=commander;
        // A hardware stream validates each new list independently. Its
        // preferred group remains a slot reservation, never permission
        // to reorder a draw. Keep legacy proof scheduling unchanged.
        const bool consider=commander && (streamDepth || !main.used) && !main.failed &&
            (!proof || (scene.views>=4 && (scene.views-4)%17==0 && main.tests<12));
        scene.length=consider ? At<std::size_t>(commander,offset+0x10) : 0;
        scene.list=consider ? At<const Byte* const*>(commander,offset) : nullptr;
        const bool valid=scene.list && scene.length && scene.length<=65536 &&
            Readable(scene.list,scene.length*sizeof(Byte*));
        plan.Block(scene.length,valid,[&](std::size_t i){return Identify(scene.list[i],classify);},
                   [&](std::size_t i){return scene.list[i];});
    }
    const bool matched=!plan.rangeValid || (commander && commander==scene.commander && plan.index<scene.length &&
        At<const Byte* const*>(commander,offset)==scene.list && At<std::size_t>(commander,offset+0x10)==scene.length &&
        scene.list[plan.index]==object);
    if(!matched)span.Finish();
    plan.Enter(kind,matched,object);
    if(!plan.rangeValid || (!streamDepth && !plan.armed && kind!=DispatchKind::queue))span.Finish();
}
}
bool BeforeSubmit(const void* commander,const void* object,int pass,Classifier classify) noexcept {
    fieldOwner=nullptr;firstFieldDraw=false;
    if(!scene.Fresh()){EndRun();return joint && (pass==0 || pass==3) && grouped[pass==3];}
    if(current){current->Finish();current->candidate=false;EndRun();return false;}
    DispatchKind action=DispatchKind::other;
    if(commander && object && classify && (pass==0 || pass==3) && grouped[pass==3]) {
        action=Identify(static_cast<const Byte*>(object),classify);
        if(action==DispatchKind::terrain){fieldOwner=object;firstFieldDraw=true;}
    }
    if(!sequence.Advance(commander,pass,action))span.Finish();
    if((pass==0 || pass==3) && scene.Planning(pass).history && classify)
        AdvancePlan(static_cast<const Byte*>(commander),static_cast<const Byte*>(object),action,classify,pass);
    return joint && (pass==0 || pass==3) && grouped[pass==3];
}
bool Terrain(ID3D11DeviceContext* dc,UINT count,int pass,const void* object,std::size_t event,MarkDepth mark) noexcept {
    if(!joint || (pass!=0 && pass!=3) || !grouped[pass==3] || !scene.views)return false;
    if(!object || object!=fieldOwner || sequence.stage!=pass || current) {
        span.Finish();return false;
    }
    if(span.open && (span.context!=dc || span.pass!=pass))span.Finish();
    if(firstFieldDraw) {
        firstFieldDraw=false;
        auto& t=scene.pass[pass==3];
        auto& plan=scene.Planning(pass);
        const bool scheduled=plan.history!=nullptr;
        const auto option=DepthAdmission::Select(streamDepth,true,scheduled,plan.rangeValid,
                                                  plan.armed,plan.chosen!=0);
        const bool choose=scene.Fresh() && t.Choose(scene.views,true,true) && option.admit;
        if(!span.open) {
            span=Run{&t,dc,pass,choose,false,true,0,0,{}};
            span.ordered=true;span.reserve=plan.Keep(option.reserve);span.preferred=scheduled && plan.armed;
        }
        span.first=true;
    }
    return span.Add(dc,count,0,0,coverage::geometry::field,true,event,mark);
}
void EndRun() noexcept {
    sequence={};fieldOwner=nullptr;firstFieldDraw=false;
    span.Finish();
    span.context=nullptr;span.candidate=false;
    scene.plan.EndBlock();scene.shadows.EndBlock();scene.commander=nullptr;scene.list=nullptr;scene.length=0;
}
void RequestReset() noexcept {
    resetEpoch.fetch_add(1,std::memory_order_release);
}
void BeginView() noexcept {
    if(!installed.load(std::memory_order_acquire))return;
    EndRun();
    if(!scene.Fresh() && colourMode!=Mode::off)paintControl.Boundary("session");
    if(scene.plan.history) {
        auto& plan=scene.plan;
        if(plan.active && plan.scans) {
            ++scene.planned;scene.missed+=!plan.chosen;
            if(scene.planned<=3 || scene.planned%127==0)
                Log("MESH12 plan views=%llu blocks=%u active=%u scans=%u passed=%u picked=%u "
                    "target=%u deadline=%u modelCost=%u fieldCost=%u "
                    "best=%llu/%llu taken=%llu/%llu missed=%llu estimate=%u/%u",
                    scene.planned,plan.blocks,plan.active,plan.scans,plan.passed,plan.chosen,
                    plan.history->target,plan.history->deadline,plan.history->model,plan.history->field,
                    plan.peak.draws,plan.peak.indices,plan.picked.draws,plan.picked.indices,scene.missed,plan.hits,plan.lookups);
        }
        if(scene.plan.scans || !streamDepth)scene.plan.Learn();
        else scene.plan.history=nullptr;
    }
    if(scene.shadows.history) {
        if(scene.shadows.scans)scene.shadows.Learn();
        else scene.shadows.history=nullptr;
    }
    const auto epoch=resetEpoch.load(std::memory_order_acquire);
    if(scene.epoch!=epoch) {
        // A replacement device can be announced after WorldBegin.
        // Until both queues have retired, current views stay on DX11.
        // Old scene hints, seals and owner tokens never select a draw.
        if(!scene.pendingViews) {
            scene.history={};scene.plan={};scene.shadowHistory={};scene.shadows={};
            paintControl.Invalidate();
        }
        const bool depthIdle=scene.renderer.Retire();
        const bool colourIdle=paintControl.Retire();
        if(depthIdle && colourIdle) {
            Log("MESH12 retired epoch=%llu pendingViews=%u",epoch,scene.pendingViews);
            scene.pendingViews=0;scene.epoch=epoch;
        } else ++scene.pendingViews;
    }
    for(unsigned i=0;i<2;++i)if(enabled[i]) {
        auto& t=scene.pass[i];
        if(scene.views && (scene.views==4 || scene.views%120==0))
            Log("MESH12 coverage pass=%u views=%u models=%llu seenDraws=%llu seenIndices=%llu "
                "accepted=%llu batches=%llu native=%llu nativeIndices=%llu replayed=%llu "
                "refused=%u tests=%u exact=%u proof=%d owners=%llu merged=%llu longest=%u reused=%u depthBytes=%llu "
                "fieldSeen=%llu fieldIndices=%llu fieldAccepted=%llu fieldNative=%llu fieldNativeIndices=%llu "
                "mixed=%llu mixedExact=%u fieldReplayed=%llu reusedLists=%llu savedGeometry=%llu "
                "cutouts=%llu cutoutNative=%llu cutoutExact=%llu textures=%llu "
                "packedBytes=%llu savedPalette=%llu savedTransfer=%llu pages=%llu split=%llu maxPages=%u",i*3,scene.views,t.models,t.seen,t.indices,
                t.eligible,t.batches,t.native,t.nativeIndices,t.fallback,t.rejects,t.tests,t.exact,proof,
                t.owners,t.joined,t.longest,t.reused,t.depthBytes,t.fieldSeen,t.fieldIndices,t.fieldAccepted,
                t.fieldNative,t.fieldNativeIndices,t.mixed,t.mixedExact,t.fieldReplay,t.lists,t.saved,
                t.cutoutDraws,t.cutoutNative,t.cutoutExact,t.textures,t.packed,t.savedPalette,t.savedTransfer,t.pages,t.split,t.maxPages);
        if(streamDepth && scene.views && !(scene.views%120))
            Log("MESH12 segments pass=%u views=%u batches=%llu additional=%llu additionalDraws=%llu "
                "peak=%u busy=%llu reserved=%llu tiledBytes=%llu tiledPages=%llu",
                i*3,scene.views,t.batches,t.extraBatches,t.extraDraws,
                t.peakTransfers,t.busy,t.protectedSlots,t.tiledBytes,t.tiledPages);
        t.previous=t.viewModels;t.viewModels=0;t.used=false;t.transfers=0;
        t.skip=t.previous && !focus && (i || !dense) ? (37*t.tests)%t.previous : 0;
    }
    if(inspectColour)census.Report();
    else if(colourMode!=Mode::off && scene.Fresh())paintControl.BeginView();
    ++scene.views;
}
bool InstallLayoutsOnly() noexcept {
    if(!image)return false;
    static material12::Once sites;
    return sites.Run([]() noexcept {
        constexpr Byte first[]={0x48,0x8d,0x55,0xc0,0xff,0x50,0x58};
        constexpr Byte second[]={0x48,0x8b,0xd6,0xff,0x50,0x58};
        const auto layout=reinterpret_cast<std::uintptr_t>(&LayoutHook);
        return Fingerprint(0x115EF3A,0x2A,0x20927036) && Fingerprint(0x115F514,0x2B,0x16C7B312) &&
            Dispatch(0x115EF5D,first,sizeof(first),4,layout) && Dispatch(0x115F539,second,sizeof(second),3,layout);
    });
}
bool Install(bool probe,bool mainDepth,bool shadowDepth,bool allowDense,bool release) noexcept {
    if(!image || installed.load(std::memory_order_acquire))return false;
    if(release && (!mainDepth || !shadowDepth || !allowDense))return false;
    wchar_t setting[16]{};
    const auto n=release ? 0u : GetEnvironmentVariableW(L"EDF6_MESH12",setting,16);
    if(!release && (!n || n>=16))return false;
    joint=release || !std::wcscmp(setting,L"jointproof") || !std::wcscmp(setting,L"joint");
    proof=!release && probe && (!std::wcscmp(setting,L"proof") || !std::wcscmp(setting,L"jointproof"));
    if(!release && !proof && std::wcscmp(setting,L"native") && std::wcscmp(setting,L"joint"))return false;
    if(!proof && !mainDepth && !shadowDepth)return false;
    if(!retire12::Listen(&Renderer::Collect))return false;
    geometry12::session.RequireOffline();
    // The existing palette uploader at 0x1104131, rigid upload at
    // 0x1103F78, first-person/thermal and timing chain at 0x1103FD1,
    // and material dispatcher at 0x10FF59C remain independently owned.
    const bool verified=Fingerprint(0x1104136,0x34,0xEF7F4A92) &&
        Fingerprint(kLod,0x1D8,0x5577B016) && Fingerprint(0x1103F7D,0x54,0x3C7ADD59) &&
        Fingerprint(0x1103FD6,0x28,0x6F2EBC94) && Fingerprint(0x10FFAC0,0xA0,0x8DD21D22) &&
        Fingerprint(0x10FF549,0x13,0xFC04D020) && Fingerprint(0x10FF5B4,0x13,0xFC04D020);
    constexpr Byte indexed[]={0x48,0x8b,0x01,0xff,0x50,0x60};
    constexpr Byte tail[]={0xe9,0x36,0xfc,0xff,0xff};
    const auto installIndexed=[&](unsigned site,unsigned origin,std::uintptr_t entry) {
        if(!Dispatch(site,indexed,sizeof(indexed),0,entry))return false;
        // A later hook can fail independently. This one still forwards
        // the actual DrawIndexed and must not be installed twice.
        coverage::Owner(origin);
        return true;
    };
    const bool hooks=verified && InstallLayoutsOnly() &&
        installIndexed(0x10FF556,coverage::geometry::modelA,
            reinterpret_cast<std::uintptr_t>(&Indexed<coverage::geometry::modelA>)) &&
        installIndexed(0x10FF5C1,coverage::geometry::modelB,
            reinterpret_cast<std::uintptr_t>(&Indexed<coverage::geometry::modelB>)) &&
        Dispatch(0x1104165,tail,sizeof(tail),0,reinterpret_cast<std::uintptr_t>(&Lod),edf::Branch::kJump);
    enabled[0]=hooks && (proof || mainDepth);
    enabled[1]=hooks && (proof || shadowDepth);
    // The verified Z paths of AnimationModel perform exactly one direct
    // LOD call. Foreign wrappers, queued model families and command exits
    // are not permitted to carry a pending direct draw across the boundary.
    const bool sequenceKnown=hooks && Fingerprint(0x6BF9F0,0x180,0xB36315E4) &&
        Fingerprint(0x1104100,0x31,0x6E1C5103) && Fingerprint(0x11E1630,0x146,0xAD11EE92);
    grouped[0]=sequenceKnown && mainDepth;
    grouped[1]=sequenceKnown && shadowDepth;
    wchar_t clipMode[8]{};
    const auto requested=release ? 0u : GetEnvironmentVariableW(L"EDF6_MESH12_CLIP",clipMode,8);
    focus=proof && requested==5 && !std::wcscmp(clipMode,L"focus");
    cutout=release || focus || (requested==1 && clipMode[0]==L'1');
    wchar_t planning[2]{};
    dense=allowDense && grouped[0] && joint && !focus &&
        (release || (GetEnvironmentVariableW(L"EDF6_MESH12_DENSE",planning,2)==1 && planning[0]==L'1'));
    diagnose=probe && !release;
    wchar_t colour[12]=L"joint";
    inspectColour=hooks && diagnose && GetEnvironmentVariableW(L"EDF6_MESH_COLOR12",colour,12)==7 &&
                  !std::wcscmp(colour,L"inspect");
    if(inspectColour)Log("MESHCOLOR12 inspect=1");
    else if(hooks && (release || diagnose)) {
        const auto size=release ? 5u : GetEnvironmentVariableW(L"EDF6_MESH_COLOR12",colour,12);
        if(size==5 && !std::wcscmp(colour,L"proof"))colourMode=Mode::proof;
        else if(size==6 && !std::wcscmp(colour,L"native"))colourMode=Mode::native;
        else if((size==5 && !std::wcscmp(colour,L"joint")) || (size==10 && !std::wcscmp(colour,L"jointproof"))) {
            // Exclude the two separately owned calls at 255C and 2572.
            // The optional material update at 6BFA78 writes only a
            // damage buffer, captured at each row by SnapshotMaterial.
            // Native palette history may have chained the E8 at
            // 113F8ED. Verify its setup, return and underlying writer.
            joinedColour=sequenceKnown && Fingerprint(0x11E253C,0x20,0x5B6A5A8E) &&
                Fingerprint(0x11E2561,0x11,0x9F71342D) && Fingerprint(0x11E1776,0x1C,0x31A627BC) &&
                Fingerprint(0x6CD340,0x32,0xD2406F38) && Fingerprint(0x113F850,0x10,0xA4DE8C95) &&
                Fingerprint(0x113F890,0x5D,0x08C5F7C2) && image[0x113F8ED]==0xE8 &&
                Fingerprint(0x113F8F2,0x12,0x24F4E22B) && Fingerprint(0x113D240,0xB,0xDF088481);
            opaqueGrassNoop=joinedColour && Fingerprint(0x167620,9,0xA2C65BF7) &&
                edf::Readable(image+0x1677DE,1) && image[0x1677DE]==0xC3;
            if(joinedColour)colourMode=size==10 ? Mode::proof : Mode::native;
            else Log("MESHCOLOR12 joint unavailable: changed opaque dispatcher");
        }
        streamColour=release && joinedColour && colourMode==Mode::native;
        if(colourMode!=Mode::off)Log("MESHCOLOR12 inspect=0 proof=1 publish=%d joint=%d ledger=%u lanes=%u grassNoop=%d",
            colourMode==Mode::native,joinedColour,streamColour ? 3u : joinedColour ? 2u : 1u,
            !streamColour && joinedColour && colourMode==Mode::native ? 2u : 1u,opaqueGrassNoop);
    }
    const bool ready=hooks && (!release || (joinedColour && dense && grouped[0] && grouped[1]));
    if(!ready) {
        enabled[0]=enabled[1]=grouped[0]=grouped[1]=joinedColour=false;
        colourMode=Mode::off;streamColour=false;
    }
    streamDepth=ready && release && !proof;
    installed.store(ready,std::memory_order_release);
    Log("MESH12 installed=%d verified=%d proof=%d main=%d shadow=%d grouping=%d/%d joint=%d clip=%d focus=%d dense=%d",
        ready,verified,proof,enabled[0],enabled[1],grouped[0],grouped[1],joint,cutout,focus,dense);
    return ready;
}
} // namespace crew::mesh12
