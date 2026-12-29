// Optional render-thread observation at the game's immediate quad and
// text draw site. Preserve the engine's mapping, cursor, state cache and
// IA setup. No other calls to ID3D11DeviceContext::Draw are intercepted.
#include "gpufx_ui12_game.h"
#include "gpufx_retire12.h"
#include "gpufx_ui12.h"
#include "gpufx_ui12_ms.h"
#include "gpufx_ui12_trails.h"
#include "gpufx_ui12_hud.h"
#include "gpufx_lit12_game.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include "../config.h"
#include "../frame_pacing.h"
#include <wrl/client.h>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <intrin.h>
#include <new>

namespace crew::ui12 {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr unsigned kFull=0x1176DD7,kStream=0x113D4D0,kDraw=0x113EE05;
constexpr GUID kCode={0xb0db11ac,0xd2e0,0x4ccd,{0x88,0x59,0x2d,0x44,0xf7,0x58,0xe8,0x3e}};
struct Id {UINT stamp=0,bytes=0;};
std::atomic<bool> enabled{};
std::atomic<unsigned> epoch{};
std::atomic<bool> offline{};
bool official=false,officialHud=false,telemetry=false,litSurvey=false;
bool Current(UINT64 token) noexcept {
    return offline.load(std::memory_order_acquire) &&
           epoch.load(std::memory_order_acquire)==token;
}
constexpr UINT kVertex=0x1FE5260,kPixel=0x1FE54D0;
constexpr UINT kVertexBytes=0x270,kPixelBytes=0x304;
enum class Mode {Inspect,Proof,Native,Survey};
Mode selected=Mode::Inspect;
unsigned Stamp(const void* data,std::size_t size) noexcept {
    const auto* bytes=static_cast<const Byte*>(data);
    unsigned h=2166136261u;
    for(std::size_t i=0;i<size;++i)h=(h^bytes[i])*16777619u;
    return h;
}
bool Match(unsigned rva,unsigned size,unsigned hash) noexcept {
    return Readable(image+rva,size) && Stamp(image+rva,size)==hash;
}
Id Identity(ID3D11DeviceChild* shader) noexcept {
    Id id{};
    UINT size=sizeof id;
    if(!shader || FAILED(shader->GetPrivateData(kCode,&size,&id)) || size!=sizeof id)return {};
    return id;
}
struct Dispatch {
    const Byte* native;
    const void* vertices;
    UINT count,stride,generation;
};
thread_local const Dispatch* pending=nullptr;
struct Group {
    unsigned vs,ps,stride,samples,target,texture,topology;
};
struct Counter {
    Group seen[96]{};
    UINT64 requests=0,draws=0,full=0,observed=0;
    unsigned unique=0;
};
thread_local Counter counter;

template<class View> D3D11_TEXTURE2D_DESC Shape(View* view) noexcept {
    D3D11_TEXTURE2D_DESC desc{};
    ComPtr<ID3D11Resource> item;
    ComPtr<ID3D11Texture2D> tex;
    if(view) {
        view->GetResource(&item);
        if(item && SUCCEEDED(item.As(&tex)))tex->GetDesc(&desc);
    }
    return desc;
}
namespace hudgame {void Flush() noexcept;}
// At thread detach a ThreadOwner only hands off its slot. COM objects,
// pending HUD snapshots and GPU command storage stay off the loader lock.
template<class Session>
Session* Acquire(retire12::ThreadOwner<Session>& owner,ID3D11DeviceContext* dc) noexcept {
    if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return nullptr;
    const auto current=epoch.load(std::memory_order_acquire);
    if(auto* slot=owner.Get()) {
        if(slot->generation==current)return slot;
        // Keep an unconfirmed or still active generation private. Its
        // successor stays stock until the old owner's final marker passes.
        if(!owner.Retire(dc))return nullptr;
    }
    auto* slot=owner.Acquire(dc);
    if(slot)slot->generation=current;
    return slot;
}
template<class Session>
void Collect(retire12::ThreadOwner<Session>& owner,ID3D11DeviceContext* dc) noexcept {
    retire12::ThreadOwner<Session>::Collect(dc);
    if(auto* slot=owner.Get();slot && slot->generation!=epoch.load(std::memory_order_acquire))
        owner.Retire(dc);
}
namespace trailgame {bool Try(ID3D11DeviceContext*,UINT,bool) noexcept;}
#include "gpufx_ui12_bindings.inc"
#include "gpufx_ui12_survey.inc"
void Inspect(ID3D11DeviceContext* dc,UINT count,UINT start,bool full) noexcept {
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> vb;
    ComPtr<ID3D11RenderTargetView> output;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11ShaderResourceView> input;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11DepthStencilState> ds;
    ComPtr<ID3D11RasterizerState> rs;
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    UINT stride=0,offset=0;
    dc->VSGetShader(&vs,nullptr,nullptr);
    dc->PSGetShader(&ps,nullptr,nullptr);
    dc->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
    dc->IAGetPrimitiveTopology(&topology);
    dc->OMGetRenderTargets(1,&output,&depth);
    dc->PSGetShaderResources(0,1,&input);
    D3D11_RENDER_TARGET_VIEW_DESC dest{};
    D3D11_SHADER_RESOURCE_VIEW_DESC source{};
    if(output)output->GetDesc(&dest);
    if(input)input->GetDesc(&source);
    const auto d=Shape(output.Get()),s=Shape(input.Get());
    const auto v=Identity(vs.Get()),p=Identity(ps.Get());
    auto& totals=counter;
    ++totals.observed;
    const Group key{v.stamp,p.stamp,stride,d.SampleDesc.Count,unsigned(dest.Format),unsigned(source.Format),unsigned(topology)};
    bool log=full && (totals.full<=3 || !(totals.full%600));
    if(!full && totals.unique<std::size(totals.seen)) {
        bool found=false;
        for(unsigned i=0;i<totals.unique;++i)if(!std::memcmp(&key,&totals.seen[i],sizeof key)){found=true;break;}
        if(!found){log=true;totals.seen[totals.unique++]=key;}
    }
    if(!log)return;
    UINT sampleMask=0,ref=0;
    FLOAT factor[4]{};
    dc->PSGetSamplers(0,1,&sampler);
    dc->OMGetBlendState(&blend,factor,&sampleMask);
    dc->OMGetDepthStencilState(&ds,&ref);
    dc->RSGetState(&rs);
    D3D11_SAMPLER_DESC samp{};
    D3D11_BLEND_DESC mix{};
    D3D11_DEPTH_STENCIL_DESC test{};
    D3D11_RASTERIZER_DESC raster{};
    if(sampler)sampler->GetDesc(&samp);
    if(blend)blend->GetDesc(&mix);
    if(ds)ds->GetDesc(&test);
    if(rs)rs->GetDesc(&raster);
    D3D11_VIEWPORT vp{};
    UINT n=1;
    dc->RSGetViewports(&n,&vp);
    const auto& rt=mix.RenderTarget[0];
    Log("UI12 inspect full=%d n=%u+%u topology=%u stride=%u+%u vs=%08X/%u ps=%08X/%u "
        "dest=%ux%u/%u/%u samples=%u/%u misc=%X source=%ux%u/%u/%u mips=%u usage=%u bind=%X miscIn=%X "
        "viewport=%u/%.1f,%.1f,%.1f,%.1f depth=%d/%d/%d blend=%d/%u/%u/%u/%X mask=%08X "
        "filter=%u/%u/%u cull=%u clip=%d requests=%llu fullDraws=%llu",
        full,count,start,unsigned(topology),stride,offset,v.stamp,v.bytes,p.stamp,p.bytes,
        d.Width,d.Height,unsigned(d.Format),unsigned(dest.Format),d.SampleDesc.Count,d.SampleDesc.Quality,d.MiscFlags,
        s.Width,s.Height,unsigned(s.Format),unsigned(source.Format),s.MipLevels,unsigned(s.Usage),s.BindFlags,s.MiscFlags,
        n,double(vp.TopLeftX),double(vp.TopLeftY),double(vp.Width),double(vp.Height),depth.Get()!=nullptr,
        ds ? test.DepthEnable : 1,test.StencilEnable,rt.BlendEnable,unsigned(rt.SrcBlend),unsigned(rt.DestBlend),
        unsigned(rt.BlendOp),unsigned(rt.RenderTargetWriteMask),sampleMask,unsigned(samp.Filter),unsigned(samp.AddressU),
        unsigned(samp.AddressV),unsigned(raster.CullMode),raster.ScissorEnable,totals.requests,totals.full);
}

// The immutable shaders are read from this same verified game image.
// The only target is 0x1176DD7 inside the 6 x 20B post-mask draw.
struct InUse {
    bool& busy;
    explicit InUse(bool& value) noexcept:busy(value){busy=true;}
    ~InUse() noexcept {busy=false;}
};
struct FullPass {
    Compositor renderer;
    bool busy=false;
    unsigned generation=0;
    bool stopped=false,confirmed=false,retiring=false;
    UINT64 tests=0,committed=0,reused=0,refused=0;
    void Report(const char* phase) const noexcept {
        if(!telemetry)return;
        for(UINT key=1;key<=renderer.Keys();++key) {
            const auto& h=*renderer.History(key);
            Log("UI12 maskKey generation=%u set=%u key=%u active=%u capacity=%u phase=%s "
                "blend=%u/%u/%u depthFunc=%u first=%llu last=%llu calls=%llu proofs=%llu "
                "submitted=%llu reused=%llu fallback=%llu approved=%d",
                generation,renderer.Changes(),key,renderer.Keys(),Compositor::capacity,phase,
                h.blend,h.source,h.destination,h.depth,h.first,h.last,h.calls,h.proofs,h.submitted,
                h.reused,h.refused,h.approved);
        }
    }
    bool TryRetire(ID3D11DeviceContext* dc) noexcept {
        if(busy || !renderer.TryRetire(dc))return false;
        Report("retire");
        return true;
    }
    bool Handle(ID3D11DeviceContext* dc,const Dispatch& d) noexcept {
        if(busy)return false;
        InUse guard(busy);
        if(retiring)retiring=!renderer.Reset();
        if(retiring || stopped || (confirmed && selected==Mode::Proof))return false;
        if(d.count!=6 || d.stride!=20 || !d.vertices || d.generation!=generation || !Current(d.generation))return false;
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        const auto v=Identity(vs.Get()),p=Identity(ps.Get());
        if(v.stamp!=0x64957DBA || v.bytes!=kVertexBytes || p.stamp!=0x57B4C9AA || p.bytes!=kPixelBytes) {
            if(telemetry && !refused++)Log("UI12 refused fullscreen shaders %08X/%08X",v.stamp,p.stamp);
            return false;
        }
        FullQuad vertices;
        std::memcpy(vertices,d.vertices,sizeof(vertices));
        const Pair code{{image+kVertex,kVertexBytes},{image+kPixel,kPixelBytes}};
        Evidence e{};
        const bool taken=renderer.Take(dc,code,vertices,selected==Mode::Native,e,{Current,generation});
        if(e.proof && e.consumed)coverage::Count(kDraw+3,coverage::Op::Draw,coverage::Path::Game11);
        if(e.comparisons)coverage::Count(kDraw+3,coverage::Op::Dispatch,coverage::Path::Proof11,e.comparisons);
        if(e.issued)coverage::Count(kDraw+3,coverage::Op::DrawInstanced,
            e.committed?coverage::Path::Native12:e.proof?coverage::Path::Proof12:coverage::Path::Extra12);
        if(e.issued && e.committed)coverage::Published(kDraw+3,coverage::Op::DrawInstanced,1,1);
        if(e.proof) {
            ++tests;
            confirmed=e.Exact();
            if(e.failure && selected==Mode::Proof)stopped=true;
            if(telemetry)Log("UI12 proof n=%llu extent=%ux%u samples=%u colour=%u depth=%u src=%u "
                "changed=%llu/%llu compared=%llu different=%llu approved=%d consumed=%d result=%s hr=%08lX directSource=%d revalidated=%d checks=%u cpuBytes=%llu",
                tests,e.width,e.height,e.samples,e.colour,e.z,e.source,e.changed,e.changedZ,e.bytes,
                e.different,e.Exact(),e.consumed,e.failure?e.failure:e.Exact()?"identical":"no coverage",e.hr,e.directSource,e.revalidated,e.comparisons,e.comparisons?UINT64(32):3*e.bytes);
            Report("proof");
        }
        if(telemetry && e.committed) {
            ++committed;reused+=e.reused;
            if(committed==1 || !(committed%300))
                Log("UI12 fullscreen submitted=%llu colour=%u depth=%u src=%u copies=%u "
                    "reused=%llu readback=%llu fallback=%llu known=%d directSource=%d",
                    committed,e.colour,e.z,e.source,(e.z?5u:3u)-unsigned(e.directSource),reused,e.bytes,refused,e.known,e.directSource);
        }
        if(telemetry && e.committed && (committed==1 || !(committed%300)))Report("published");
        if(!taken) {
            ++refused;
            if(telemetry && (refused<=3 || !(refused%600)))
                Log("UI12 fallback count=%llu reason=%s hr=%08lX",refused,e.failure?e.failure:"uncertified",e.hr);
            // A temporarily full queue, a rejected key or a fifth key
            // must leave all independently certified siblings available.
            if(!e.key && !e.saturated && e.hr!=DXGI_ERROR_WAS_STILL_DRAWING) {
                Report("error");stopped=true;retiring=!renderer.Reset();
            }
        }
        return taken;
    }
};
thread_local retire12::ThreadOwner<FullPass> pass{"ui-mask"};
#include "gpufx_ui12_ms_game.inc"
#include "gpufx_ui12_trails_game.inc"
#include "gpufx_ui12_hud_game.inc"

void Sweep(ID3D11DeviceContext* dc) noexcept {
    Collect(pass,dc);
    if(composite::active)Collect(composite::session,dc);
    if(trailgame::active)Collect(trailgame::session,dc);
    if(hudgame::active)Collect(hudgame::state,dc);
}

void STDMETHODCALLTYPE Draw(ID3D11DeviceContext* dc,UINT n,UINT first) {
    if(enabled.load(std::memory_order_acquire)) {
        if(selected==Mode::Survey) {
            survey::Observe(dc,n,false,_AddressOfReturnAddress());
            dc->Draw(n,first);
            coverage::Count(kDraw+3,coverage::Op::Draw,coverage::Path::Game11);
            return;
        }
        if(hudgame::active && hudgame::state && hudgame::state->Take(dc,n,first))return;
        if(selected!=Mode::Inspect && !offline.load(std::memory_order_acquire)) {
            dc->Draw(n,first);
            coverage::Count(kDraw+3,coverage::Op::Draw,coverage::Path::Game11);
            return;
        }
        auto& totals=counter;
        if(telemetry)++totals.draws;
        const bool full=pending && n==pending->count && !first && pending->stride==20 &&
                        At<ID3D11DeviceContext*>(pending->native,8)==dc;
        if(telemetry && full)++totals.full;
        const bool survey=selected==Mode::Inspect;
        if(telemetry && ((full && (totals.full<=3 || !(totals.full%600))) ||
           (survey && (totals.draws<=256 || !(totals.draws%127)))))Inspect(dc,n,first,full);
        if(full && !survey) {
            auto* slot=Acquire(pass,dc);
            if(slot && slot->Handle(dc,*pending))return;
        }
        if(composite::active && composite::current && !first && n==4) {
            auto* slot=Acquire(composite::session,dc);
            if(slot && slot->Handle(dc,*composite::current))return;
        }
        if(trailgame::active && !first && trailgame::Try(dc,n,false))return;
        if(telemetry && (totals.draws==1 || !(totals.draws%24000)))
            Log("UI12 coverage draws=%llu full=%llu requests=%llu observed=%llu kinds=%u",
                totals.draws,totals.full,totals.requests,totals.observed,totals.unique);
    }
    dc->Draw(n,first);
    coverage::Count(kDraw+3,coverage::Op::Draw,coverage::Path::Game11);
}
// At kDraw the verified producer loads rcx from [rbx+8]. Pass the
// wrapper as a fourth argument only for the explicit binding survey.
void STDMETHODCALLTYPE BindingDraw(ID3D11DeviceContext* dc,UINT n,UINT first,const Byte* state) {
    if(enabled.load(std::memory_order_acquire))
        survey::Observe(dc,n,false,_AddressOfReturnAddress(),state);
    dc->Draw(n,first);
    coverage::Count(kDraw+3,coverage::Op::Draw,coverage::Path::Game11);
}
void Quad(Byte* state,UINT count,const void* vertices,UINT stride) {
    using Stream=void(*)(Byte*,UINT,const void*,UINT);
    const auto original=reinterpret_cast<Stream>(image+kStream);
    const Dispatch current{state,vertices,count,stride,epoch.load(std::memory_order_acquire)};
    const auto* previous=pending;
    if(enabled.load(std::memory_order_acquire)) {
        if(telemetry)++counter.requests;
        pending=&current;
        if(telemetry && counter.requests==1)Log("UI12 fullscreen n=%u stride=%u",count,stride);
    }
    __try {original(state,count,vertices,stride);}
    __finally {pending=previous;}
}
} // namespace

void Tag(ID3D11DeviceChild* shader,const void* code,SIZE_T length) noexcept {
    if(!enabled.load(std::memory_order_acquire) || !shader || !code || !length || length>0x100000)return;
    if(litSurvey)lit12::Tag(shader,code,length);
    if(selected!=Mode::Inspect && selected!=Mode::Survey) {
        const bool vertex=length==kVertexBytes && !std::memcmp(code,image+kVertex,length);
        const bool pixel=length==kPixelBytes && !std::memcmp(code,image+kPixel,length);
        if(!vertex && !pixel && !composite::MatchShader(code,length) && !trailgame::MatchShader(code,length) &&
           !hudgame::MatchShader(code,length))return;
    }
    const Id id{Stamp(code,length),UINT(length)};
    shader->SetPrivateData(kCode,sizeof id,&id);
}
void Install(bool release,bool hud12,bool trails12) noexcept {
    official=release || hud12 || trails12;officialHud=hud12;
    telemetry=!official || Cfg().debug || coverage::Requested();
    const bool useInterface=!official || release;
    wchar_t mode[12]{};
    const auto size=official?0u:GetEnvironmentVariableW(L"EDF6_UI12",mode,12);
    if(official)selected=Mode::Native;
    else if(size==7 && !std::wcscmp(mode,L"inspect"))selected=Mode::Inspect;
    else if(size==6 && !std::wcscmp(mode,L"survey"))selected=Mode::Survey;
    else if(size==5 && !std::wcscmp(mode,L"proof"))selected=Mode::Proof;
    else if(size==6 && !std::wcscmp(mode,L"native"))selected=Mode::Native;
    else return;
    if((selected==Mode::Native || selected==Mode::Proof) && !retire12::Listen(&Sweep)) {
        Log("UI12 retirement registration unavailable");
        return;
    }
    const bool verified=image && Match(kStream,0x66,0x118BA94C) && Match(0x113EDFB,0x10,0x51CD9255) &&
        Match(0x113EB50,0x20,0xD2E76F19) && Match(0x11E2CAA,0x1B,0x90484274) &&
        (!useInterface || (Match(0x1176B90,0x2D3,0x273A9906) && Match(0x1175521,0x72,0x2A572B05) &&
            Match(0x1FE5260,0x270,0x64957DBA) && Match(0x1FE54D0,0x304,0x57B4C9AA)));
    bool changed=false;
    constexpr Byte draw[]={0x48,0x8B,0x01,0xFF,0x50,0x68};
    Byte thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto dest=reinterpret_cast<std::uintptr_t>(&Draw);
    std::memcpy(thunk+2,&dest,sizeof dest);
    const bool origin=verified && (selected==Mode::Survey ?
        (Match(0x113D470,0x56,0x6BE7F834) && Match(0x113EB50,0x2C0,0x032E0A52) && survey::InstallIndexed()) :
        (!useInterface || (RedirectCall(image+kFull,image+kStream,reinterpret_cast<void*>(&Quad),changed) && changed)));
    const bool untouched=origin && (!official || hud12 || trails12) && selected!=Mode::Survey && Match(0x113EB50,0x2C0,0x032E0A52);
    if(origin)bindings::Install();
    Byte traced[]={0x4C,0x8B,0xCB,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto inspect=reinterpret_cast<std::uintptr_t>(&BindingDraw);
    std::memcpy(traced+5,&inspect,sizeof inspect);
    const bool hooks=origin && edf::RedirectToCode(image+kDraw,draw,sizeof draw,
        bindings::active?traced:thunk,bindings::active?sizeof traced:sizeof thunk);
    if(hooks) {
        coverage::Owner(kDraw+3);
        if(useInterface)composite::Install();
        if(untouched) {
            if(!official || trails12)trailgame::Install(trails12);
            if(!official || hud12)hudgame::Install();
        }
        wchar_t trails[3]{};
        const bool inspectLit=!official && selected==Mode::Survey &&
            GetEnvironmentVariableW(L"EDF6_UI12_TRAILS",trails,3)==1 && trails[0]==L'1';
        if(trailgame::active || inspectLit)litSurvey=lit12::Install(selected==Mode::Native);
    }
    enabled.store(hooks,std::memory_order_release);
    if(!useInterface)Log("UI12 terminal=%d verified=%d hud=%d trails=%d",hooks,verified,hud12,trails12);
    else Log("UI12 installed=%d verified=%d mode=%s",hooks,verified,
        selected==Mode::Proof?"proof":selected==Mode::Native?"native":selected==Mode::Survey?"survey":"inspect");
}
bool NeedsHudSource() noexcept {return enabled.load(std::memory_order_acquire) && hudgame::active;}
void BeginHud(const void* native) noexcept {
    if(!NeedsHudSource())return;
    const auto* owner=static_cast<const Byte*>(native);
    if(hudgame::state && hudgame::state->layer){hudgame::state->Begin(owner);return;}
    if(!owner || !offline.load(std::memory_order_acquire) || !Readable(owner,16))return;
    auto* slot=Acquire(hudgame::state,At<ID3D11DeviceContext*>(owner,8));
    if(slot)slot->Begin(owner);
}
void EndHud() noexcept {
    if(NeedsHudSource() && hudgame::state)hudgame::state->End();
}
unsigned OfflineEpoch() noexcept {return epoch.load(std::memory_order_acquire);}
bool Allowed(unsigned generation) noexcept {return Current(generation);}
void SetOffline(bool active) noexcept {
    const bool was=offline.exchange(active,std::memory_order_acq_rel);
    if(was && !active)epoch.fetch_add(1,std::memory_order_release);
}
void RequestReset() noexcept {
    offline.store(false,std::memory_order_release);
    epoch.fetch_add(1,std::memory_order_release);
}
} // namespace crew::ui12
