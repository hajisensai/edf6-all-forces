// Only the stock lit particle producer emits this exact strip. It owns
// the storage until its synchronous upload and terminal DrawIndexed return.
#include "gpufx_lit12_game.h"
#include "gpufx_lit12.h"
#include "gpufx_ui12_game.h"
#include "../edf_layout.h"
#include "../frame_pacing.h"
#include "../memory.h"
#include "../plugin_log.h"
#include <atomic>
#include <cstring>
#include <initializer_list>

namespace crew::lit12 {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr UINT upload=0x113D470;
struct Source {
    Byte* state;
    Strip strip;
    unsigned epoch;
};
thread_local const Source* pending=nullptr;
std::atomic<bool> installed{};
std::atomic<Receiver> receiver{};
std::atomic<EarlyReceiver> early{};
bool Match(UINT rva,UINT size,UINT expected) noexcept {
    if(!Readable(image+rva,size))return false;
    UINT hash=2166136261u;
    for(UINT i=0;i<size;++i)hash=(hash^image[rva+i])*16777619u;
    return hash==expected;
}
bool Verified() noexcept {
    if(!image || !Readable(image+layout,152) || !Layout(image+layout,reinterpret_cast<std::uintptr_t>(image)) ||
       !Match(upload,0x56,0x6BE7F834) || !Match(0x1151330,0x7D,0x30D1530E))return false;
    const bool origin=Match(0x1154F70,0x5EE,0x99EEF014) ||
        (FrameMaterialRedirect(0x115521E) && Match(0x1154F70,0x2AE,0xC28CF427) &&
         Match(0x1155223,0x302,0x70D935AA) && Match(0x115552A,0x34,0x78B536EB));
    if(!origin)return false;
    for(const auto& p:profiles)for(const auto& s:{p.vs,p.ps})
        if(!Match(s.rva,s.size,s.hash))return false;
    return true;
}
void Indexed(Byte* state,UINT count,const void* data,UINT stride,UINT format,UINT n,const UINT16* indices) {
    using Original=void(*)(Byte*,UINT,const void*,UINT,UINT,UINT,const UINT16*);
    const auto draw=reinterpret_cast<Original>(image+upload);
    const Source source{state,{static_cast<const Vertex*>(data),indices,count,n},ui12::OfflineEpoch()};
    const auto* saved=pending;
    pending=!format && state && stride==sizeof(Vertex) && ui12::Allowed(source.epoch) && source.strip.Valid()?&source:nullptr;
    __try {
        const auto before=early.load(std::memory_order_acquire);
        if(!pending || !before || !before(state,source.strip,source.epoch))
            draw(state,count,data,stride,format,n,indices);
    }
    __finally {pending=saved;}
}
struct Texture {
    UINT format=0,resource=0,kind=0,width=0,height=0,count=0,mips=0,shared=0;
    void Read(ID3D11View* view,DXGI_FORMAT fmt) noexcept {
        if(!view)return;
        ComPtr<ID3D11Resource> raw;view->GetResource(&raw);
        ComPtr<ID3D11Texture2D> texture;
        format=fmt;
        if(raw && SUCCEEDED(raw.As(&texture))) {
            D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
            width=d.Width;height=d.Height;count=d.ArraySize;mips=d.MipLevels;resource=d.Format;
            ComPtr<ID3D12Resource> alias;UINT size=sizeof(ID3D12Resource*);
            shared=SUCCEEDED(texture->GetPrivateData(post12::kSharedTexture,&size,alias.GetAddressOf())) && alias;
        }
    }
};
UINT Buffer(ID3D11Buffer* b) noexcept {
    if(!b)return 0;
    D3D11_BUFFER_DESC d{};b->GetDesc(&d);return d.ByteWidth;
}
struct Session {
    UINT epoch=0;
    UINT64 calls=0,profile[2]{},unknown=0;
    const Material* Inspect(ID3D11DeviceContext* c,const Source& source) noexcept {
        ++calls;
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);
        const UINT vertex=Shader(vs.Get()),pixel=Shader(ps.Get());
        const auto* m=Pair(vertex,pixel);
        if(!m){++unknown;return nullptr;}
        const UINT stage=UINT(m->vertexLights);
        if(++profile[stage]!=1 && profile[stage]%1800)return m;
        Texture target,depth;
        ComPtr<ID3D11RenderTargetView> output;ComPtr<ID3D11DepthStencilView> z;
        c->OMGetRenderTargets(1,&output,&z);
        if(output){D3D11_RENDER_TARGET_VIEW_DESC d{};output->GetDesc(&d);target.Read(output.Get(),d.Format);}
        if(z){D3D11_DEPTH_STENCIL_VIEW_DESC d{};z->GetDesc(&d);depth.Read(z.Get(),d.Format);}
        UINT vc[4]{},pc[4]{};
        for(UINT i=0;i<4;++i) {
            ComPtr<ID3D11Buffer> a,b;c->VSGetConstantBuffers(i,1,&a);c->PSGetConstantBuffers(i,1,&b);
            vc[i]=Buffer(a.Get());pc[i]=Buffer(b.Get());
        }
        ComPtr<ID3D11DepthStencilState> test;UINT ref=0;c->OMGetDepthStencilState(&test,&ref);
        D3D11_DEPTH_STENCIL_DESC ds=CD3D11_DEPTH_STENCIL_DESC(D3D11_DEFAULT);if(test)test->GetDesc(&ds);
        ComPtr<ID3D11RasterizerState> raster;c->RSGetState(&raster);
        D3D11_RASTERIZER_DESC rs=CD3D11_RASTERIZER_DESC(D3D11_DEFAULT);if(raster)raster->GetDesc(&rs);
        ComPtr<ID3D11BlendState> mix;FLOAT factor[4]{};UINT mask=0;c->OMGetBlendState(&mix,factor,&mask);
        D3D11_BLEND_DESC bs=CD3D11_BLEND_DESC(D3D11_DEFAULT);if(mix)mix->GetDesc(&bs);
        const auto& blend=bs.RenderTarget[0];
        Log("LIT12 survey=%u epoch=%u calls=%llu pixel=%llu vertex=%llu unknown=%llu programs=%08X/%08X "
            "vertices=%u indices=%u target=%u/%u/%ux%u/shared%u depth=%u/%u/%ux%u "
            "z=%d/%u/%u/%d raster=%u/%d/%d blend=%d/%u/%u/%u/%X mask=%08X vs=%u/%u/%u/%u ps=%u/%u/%u/%u",
            stage,epoch,calls,profile[0],profile[1],unknown,vertex,pixel,source.strip.count,source.strip.elements,
            target.format,target.resource,target.width,target.height,target.shared,depth.format,depth.resource,
            depth.width,depth.height,ds.DepthEnable,ds.DepthWriteMask,ds.DepthFunc,ds.StencilEnable,
            rs.CullMode,rs.DepthClipEnable,rs.ScissorEnable,blend.BlendEnable,blend.SrcBlend,blend.DestBlend,
            blend.BlendOp,blend.RenderTargetWriteMask,mask,vc[0],vc[1],vc[2],vc[3],pc[0],pc[1],pc[2],pc[3]);
        for(UINT i=0;i<6;++i) {
            ComPtr<ID3D11ShaderResourceView> view;
            if(i && stage)c->VSGetShaderResources(i-1,1,&view);
            else c->PSGetShaderResources(i,1,&view);
            if(!view){Log("LIT12 input=%u slot=%u absent=1",stage,i);continue;}
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};view->GetDesc(&v);
            if(i<2) {
                Texture t;t.Read(view.Get(),v.Format);
                Log("LIT12 input=%u slot=%u kind=%u fmt=%u/%u size=%ux%u array=%u mips=%u shared=%u",
                    stage,i,v.ViewDimension,t.format,t.resource,t.width,t.height,t.count,t.mips,t.shared);
            } else {
                ComPtr<ID3D11Resource> raw;view->GetResource(&raw);
                ComPtr<ID3D11Buffer> b;D3D11_BUFFER_DESC d{};
                if(raw && SUCCEEDED(raw.As(&b)))b->GetDesc(&d);
                Log("LIT12 input=%u slot=%u kind=%u fmt=%u width=%u stride=%u first=%u elements=%u",
                    stage,i,v.ViewDimension,v.Format,d.ByteWidth,d.StructureByteStride,v.Buffer.FirstElement,v.Buffer.NumElements);
            }
        }
        return m;
    }
};
thread_local Session trace;
}
void SetReceiver(Receiver callback,EarlyReceiver before) noexcept {
    receiver.store(callback,std::memory_order_release);
    early.store(before,std::memory_order_release);
}
bool Install(bool publish) noexcept {
    if(installed.load(std::memory_order_acquire))return true;
    const bool checked=Verified();
    bool changed=false;
    const bool active=checked && RedirectCall(image+producer,image+upload,reinterpret_cast<void*>(&Indexed),changed) && changed;
    installed.store(active,std::memory_order_release);
    Log("LIT12 installed=%d verified=%d requested=%d survey=%d offlineOnly=1",active,checked,publish,
        !receiver.load(std::memory_order_acquire));
    return active;
}
void Tag(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept {
    if(installed.load(std::memory_order_acquire))Remember(shader,bytes,length);
}
bool Try(ID3D11DeviceContext* dc,UINT indices) noexcept {
    const auto* source=pending;
    if(!source || !dc || indices!=source->strip.elements || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
       !ui12::Allowed(source->epoch) || !Readable(source->state+8,sizeof(void*)) ||
       At<ID3D11DeviceContext*>(source->state,8)!=dc)return false;
    if(trace.epoch!=source->epoch){trace={};trace.epoch=source->epoch;}
    const auto* m=trace.Inspect(dc,*source);
    const auto fn=receiver.load(std::memory_order_acquire);
    return m && fn && fn(dc,source->state,source->strip,*m,source->epoch);
}
}
