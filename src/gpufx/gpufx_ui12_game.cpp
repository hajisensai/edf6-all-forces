// Optional render-thread observation at the game's immediate quad and
// text draw site. Preserve the engine's mapping, cursor, state cache and
// IA setup. No other calls to ID3D11DeviceContext::Draw are intercepted.
#include "gpufx_ui12_game.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include <wrl/client.h>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace crew::ui12 {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr unsigned kFull=0x1176DD7,kStream=0x113D4D0,kDraw=0x113EE05;
constexpr GUID kCode={0xb0db11ac,0xd2e0,0x4ccd,{0x88,0x59,0x2d,0x44,0xf7,0x58,0xe8,0x3e}};
struct Id {UINT stamp=0,bytes=0;};
std::atomic<bool> enabled{};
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
    UINT count,stride;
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

void STDMETHODCALLTYPE Draw(ID3D11DeviceContext* dc,UINT n,UINT first) {
    if(enabled.load(std::memory_order_acquire)) {
        auto& totals=counter;
        ++totals.draws;
        const bool full=pending && n==pending->count && !first && pending->stride==20 &&
                        At<ID3D11DeviceContext*>(pending->native,8)==dc;
        if(full)++totals.full;
        if(full || totals.draws<=256 || !(totals.draws%127))Inspect(dc,n,first,full);
        if(totals.draws==1 || !(totals.draws%24000))
            Log("UI12 coverage draws=%llu full=%llu requests=%llu observed=%llu kinds=%u",
                totals.draws,totals.full,totals.requests,totals.observed,totals.unique);
    }
    dc->Draw(n,first);
}
void Quad(Byte* state,UINT count,const void* vertices,UINT stride) {
    using Stream=void(*)(Byte*,UINT,const void*,UINT);
    const auto original=reinterpret_cast<Stream>(image+kStream);
    const Dispatch current{state,vertices,count,stride};
    const auto* previous=pending;
    if(enabled.load(std::memory_order_acquire)) {
        ++counter.requests;
        pending=&current;
        if(counter.requests==1)Log("UI12 fullscreen n=%u stride=%u",count,stride);
    }
    __try {original(state,count,vertices,stride);}
    __finally {pending=previous;}
}
} // namespace

void Tag(ID3D11DeviceChild* shader,const void* code,SIZE_T length) noexcept {
    if(!enabled.load(std::memory_order_acquire) || !shader || !code || !length || length>0x100000)return;
    const Id id{Stamp(code,length),UINT(length)};
    shader->SetPrivateData(kCode,sizeof id,&id);
}
void Install() noexcept {
    wchar_t mode[12]{};
    const auto size=GetEnvironmentVariableW(L"EDF6_UI12",mode,12);
    if(size!=7 || std::wcscmp(mode,L"inspect"))return;
    const bool verified=image && Match(0x1176B90,0x2D3,0x273A9906) && Match(0x1175521,0x72,0x2A572B05) &&
        Match(kStream,0x66,0x118BA94C) && Match(0x113EDFB,0x10,0x51CD9255) &&
        Match(0x113EB50,0x20,0xD2E76F19) && Match(0x11E2CAA,0x1B,0x90484274) &&
        Match(0x1FE5260,0x270,0x64957DBA) && Match(0x1FE54D0,0x304,0x57B4C9AA);
    bool changed=false;
    constexpr Byte draw[]={0x48,0x8B,0x01,0xFF,0x50,0x68};
    Byte thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto dest=reinterpret_cast<std::uintptr_t>(&Draw);
    std::memcpy(thunk+2,&dest,sizeof dest);
    const bool hooks=verified && RedirectCall(image+kFull,image+kStream,reinterpret_cast<void*>(&Quad),changed) &&
        changed && edf::RedirectToCode(image+kDraw,draw,sizeof draw,thunk,sizeof thunk);
    enabled.store(hooks,std::memory_order_release);
    Log("UI12 installed=%d verified=%d mode=inspect",hooks,verified);
}
} // namespace crew::ui12
