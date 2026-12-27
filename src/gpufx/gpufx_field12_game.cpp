#include "gpufx_field12_game.h"
#include "gpufx_field12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <cstring>

namespace crew {
namespace {
using Byte=unsigned char;
using Microsoft::WRL::ComPtr;
constexpr unsigned kField=0x10EE90,kIndexed=0x10F8CC,kEndCall=0x11E403C,kEnd=0x11E1590;
constexpr unsigned kSubmitCall=0x11E4029,kSubmit=0x11E1630;
constexpr GUID kProgram={0x570d7f67,0xbc07,0x4173,{0xb3,0xe4,0xfd,0x73,0x37,0x09,0x99,0xa8}};
bool enabled=false,observe=false;
struct Counts {
    unsigned calls[4]{},triangles[4]{};
    unsigned vbMismatch=0,ibMismatch=0,owners=0;
    Byte* previous=nullptr;
};
thread_local Counts draws{};
thread_local unsigned frames=0;
thread_local bool reported[4]{};
thread_local bool usedView=false;

// Tag only the two immutable, byte-checked ZPass shaders. The shader
// object owns the copy, so its lifetime is identical to the native cache.
HRESULT STDMETHODCALLTYPE Vertex(ID3D11Device* device,const void* bytes,SIZE_T length,ID3D11ClassLinkage* classes,
                                 ID3D11VertexShader** out) noexcept {
    const auto hr=device->CreateVertexShader(bytes,length,classes,out);
    if(SUCCEEDED(hr) && out && *out && !classes && field12::MatchesShader(bytes,length,true))
        (*out)->SetPrivateData(kProgram,UINT(length),bytes);
    return hr;
}
HRESULT STDMETHODCALLTYPE Pixel(ID3D11Device* device,const void* bytes,SIZE_T length,ID3D11ClassLinkage* classes,
                                ID3D11PixelShader** out) noexcept {
    const auto hr=device->CreatePixelShader(bytes,length,classes,out);
    if(SUCCEEDED(hr) && out && *out && !classes && field12::MatchesShader(bytes,length,false))
        (*out)->SetPrivateData(kProgram,UINT(length),bytes);
    return hr;
}
bool Bytecode(ID3D11DeviceChild* shader,void* code,UINT bytes) noexcept {
    UINT size=bytes;
    return shader && SUCCEEDED(shader->GetPrivateData(kProgram,&size,code)) && size==bytes;
}
using SubmitFn=void(*)(Byte*,Byte*,int);
bool IsField(const Byte* object) noexcept {
    const auto* vtable=object ? At<Byte*>(object,0) : nullptr;
    return vtable && At<Byte*>(vtable,8)==image+kField && !At<void*>(object,0x18);
}
struct Capture {
    field12::Renderer renderer;
    field12::Programs code;
    field12::Frame frame;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ID3D11DeviceContext* context=nullptr;
    Byte* system=nullptr;
    Byte* owner=nullptr;
    Byte** list=nullptr;
    std::size_t first=0,end=0,next=0;
    const char* rejected=nullptr;
    unsigned attempts=0,submitted=0,failed=0;
    std::uint64_t totalDraws=0,totalIndices=0;
    bool replay=false,held=false;

    void Clear() noexcept {
        frame.draws.clear();frame.depth.Reset();frame.system.Reset();
        context=nullptr;owner=nullptr;vertex.Reset();pixel.Reset();
        rejected=nullptr;held=false;
    }
    void Begin(Byte* commander) noexcept {
        system=commander;first=end=next=0;
        list=At<Byte**>(system,0x60);
        const auto count=At<std::size_t>(system,0x70);
        if(!list || count>65536 || !Readable(list,count*sizeof(Byte*)))return;
        // Only contiguous, direct submissions. No reordering across
        // other geometry, occlusion queries or the native batch flush.
        for(std::size_t i=0,run=0;i<count;++i) {
            if(!IsField(list[i])){run=0;continue;}
            if(++run>end-first){first=i+1-run;end=i+1;}
        }
    }
    const char* Add(ID3D11DeviceContext* c,UINT n,Byte* self) noexcept {
        if(owner!=self || (context && context!=c))return "field submission changed";
        const bool initial=frame.draws.empty();
        context=c;
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);
        if(initial) {
            if(!Bytecode(vs.Get(),code.vertex,sizeof(code.vertex)))return "field vertex shader";
            if(!Bytecode(ps.Get(),code.pixel,sizeof(code.pixel)))return "field pixel shader";
            vertex=vs;pixel=ps;
        } else if(vertex.Get()!=vs.Get() || pixel.Get()!=ps.Get())return "field shaders changed";
        ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        if(gs || hs || ds)return "field extra shader";
        ComPtr<ID3D11DepthStencilView> depth;
        ID3D11RenderTargetView* colours[8]{};
        c->OMGetRenderTargets(8,colours,&depth);
        bool writes=false;
        for(auto* target:colours)if(target){writes=true;target->Release();}
        if(writes || !depth)return "field colour pass";
        UINT mask=0;c->OMGetBlendState(nullptr,nullptr,&mask);
        if(!(mask&1))return "field sample mask";
        ComPtr<ID3D11DepthStencilState> test;
        c->OMGetDepthStencilState(&test,nullptr);
        D3D11_DEPTH_STENCIL_DESC z{};
        z.DepthEnable=TRUE;z.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;z.DepthFunc=D3D11_COMPARISON_LESS;
        if(test)test->GetDesc(&z);
        ComPtr<ID3D11RasterizerState> state;
        c->RSGetState(&state);
        D3D11_RASTERIZER_DESC rs{};
        rs.CullMode=D3D11_CULL_BACK;rs.FillMode=D3D11_FILL_SOLID;rs.DepthClipEnable=TRUE;
        if(state)state->GetDesc(&rs);
        D3D11_VIEWPORT vp{};UINT viewCount=1;c->RSGetViewports(&viewCount,&vp);
        if(viewCount!=1)return "field viewport count";
        ComPtr<ID3D11Buffer> camera,world;
        c->VSGetConstantBuffers(0,1,&camera);c->VSGetConstantBuffers(1,1,&world);
        if(!camera || !world)return "field transforms";
        if(initial) {
            D3D11_BUFFER_DESC b{};camera->GetDesc(&b);
            if(b.ByteWidth!=608)return "field b0 layout";
            world->GetDesc(&b);
            if(b.ByteWidth!=64)return "field b1 layout";
            frame.depth=depth;frame.system=camera;frame.viewport=vp;frame.raster=rs;frame.test=z;
        } else if(frame.depth.Get()!=depth.Get() || frame.system.Get()!=camera.Get() ||
                  std::memcmp(&frame.viewport,&vp,sizeof(vp)) || std::memcmp(&frame.raster,&rs,sizeof(rs)) ||
                  std::memcmp(&frame.test,&z,sizeof(z)))return "field state changed";
        field12::Draw draw{};
        UINT stride=0,vo=0,io=0;
        c->IAGetVertexBuffers(0,1,&draw.vb,&stride,&vo);
        c->IAGetIndexBuffer(&draw.ib,&draw.format,&io);
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || !draw.vb || !draw.ib || stride!=field12::kStride ||
           vo || io || !n || n%3)return "field IA layout";
        float matrix[16];
        std::memcpy(matrix,self+0xD0,sizeof(matrix));
        draw.Transform(matrix);draw.count=n;
        try {frame.draws.push_back(std::move(draw));}catch(...){return "field capture memory";}
        return nullptr;
    }
    void Finish(std::size_t exclusive) {
        field12::Stats stats{};
        const bool ok=!rejected && held && renderer.Run(context,code,frame,stats);
        if(ok) {
            ++submitted;totalDraws+=stats.issued;totalIndices+=stats.indices;
        } else {
            ++failed;
            if(held) {
                // Nothing was published. The commander's direct objects
                // are still alive and their draw call is no longer held.
                replay=true;
                for(auto i=first;i<exclusive;++i)reinterpret_cast<SubmitFn>(image+kSubmit)(system,list[i],0);
                replay=false;
            }
        }
        if(++attempts%300==0 || (ok ? submitted==1 : failed==1)) {
            const auto* why=rejected ? rejected : stats.failure ? stats.failure : "empty run";
            Log("FIELD12 native attempts=%u submitted=%u fallback=%u totalDraws=%llu totalIndices=%llu "
                "objects=%zu draws=%u indices=%u bytes=%u status=%s hr=%08lX",
                attempts,submitted,failed,static_cast<unsigned long long>(totalDraws),static_cast<unsigned long long>(totalIndices),
                exclusive-first,stats.issued,stats.indices,stats.bytes,ok ? "active" : why,stats.error);
        }
        Clear();usedView=true;
    }
};
Capture capture; // only the commander's immediate render thread
void Submit(Byte* commander,Byte* obj,int pass) {
    const auto original=reinterpret_cast<SubmitFn>(image+kSubmit);
    if(!enabled || usedView || pass || !commander){original(commander,obj,pass);return;}
    auto& q=capture;
    if(!q.next)q.Begin(commander);
    const auto index=q.next++;
    if(index<q.first || index>=q.end){original(commander,obj,pass);return;}
    if(q.system!=commander || q.list[index]!=obj || !IsField(obj)) {
        if(index>q.first)q.Finish(index);
        usedView=true;original(commander,obj,pass);return;
    }
    q.owner=obj;
    original(commander,obj,pass);
    q.owner=nullptr;
    if(index+1==q.end)q.Finish(q.end);
}

void Inspect(ID3D11DeviceContext* c,unsigned pass,Byte* self) noexcept {
    ID3D11RenderTargetView* targets[8]{};
    ComPtr<ID3D11DepthStencilView> dsv;
    c->OMGetRenderTargets(8,targets,&dsv);
    unsigned colours=0,first=0;
    for(auto* target:targets)if(target) {
        D3D11_RENDER_TARGET_VIEW_DESC desc{};target->GetDesc(&desc);
        if(!colours)first=unsigned(desc.Format);
        ++colours;target->Release();
    }
    D3D11_TEXTURE2D_DESC depth{};
    D3D11_DEPTH_STENCIL_VIEW_DESC view{};
    if(dsv) {
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        dsv->GetDesc(&view);dsv->GetResource(&resource);
        if(resource && SUCCEEDED(resource.As(&texture)))texture->GetDesc(&depth);
    }
    D3D11_DEPTH_STENCIL_DESC z{};
    z.DepthEnable=TRUE;z.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;z.DepthFunc=D3D11_COMPARISON_LESS;
    ComPtr<ID3D11DepthStencilState> state;
    c->OMGetDepthStencilState(&state,nullptr);
    if(state)state->GetDesc(&z);
    D3D11_RASTERIZER_DESC raster{};
    raster.CullMode=D3D11_CULL_BACK;raster.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> rs;
    c->RSGetState(&rs);if(rs)rs->GetDesc(&raster);
    D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);
    ComPtr<ID3D11Buffer> vb,ib,b0,b1;
    UINT stride=0,vertexOffset=0,indexOffset=0;DXGI_FORMAT format{};
    c->IAGetVertexBuffers(0,1,&vb,&stride,&vertexOffset);
    c->IAGetIndexBuffer(&ib,&format,&indexOffset);
    c->VSGetConstantBuffers(0,1,&b0);c->VSGetConstantBuffers(1,1,&b1);
    D3D11_BUFFER_DESC system{},world{};
    if(b0)b0->GetDesc(&system);
    if(b1)b1->GetDesc(&world);
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    c->IAGetPrimitiveTopology(&topology);
    const auto* vtable=At<Byte*>(self,0);
    const auto fn=At<std::uintptr_t>(vtable,8)-reinterpret_cast<std::uintptr_t>(image);
    Log("FIELD12 pass=%u objectFn=%llX batch=%d rtv=%u/%u dsv=%u/%u/%u %ux%u samples=%u "
        "z=%d/write%u/func%u stencil=%d cull=%u ccw=%d clip=%d bias=%d scissor=%d "
        "vp=%u/%.0f,%.0f,%.0f,%.0f topo=%u vb=%u+%u ib=%u+%u cb=%u/%u",
        pass,static_cast<unsigned long long>(fn),At<void*>(self,0x18)!=nullptr,colours,first,
        unsigned(view.Format),unsigned(view.ViewDimension),view.Flags,depth.Width,depth.Height,depth.SampleDesc.Count,
        z.DepthEnable,unsigned(z.DepthWriteMask),unsigned(z.DepthFunc),z.StencilEnable,unsigned(raster.CullMode),
        raster.FrontCounterClockwise,raster.DepthClipEnable,raster.DepthBias,raster.ScissorEnable,
        n,double(vp.TopLeftX),double(vp.TopLeftY),double(vp.Width),double(vp.Height),unsigned(topology),
        stride,vertexOffset,unsigned(format),indexOffset,system.ByteWidth,world.ByteWidth);
}
void CheckBuffers(ID3D11DeviceContext* c,Byte* self,UINT n) noexcept {
    const auto* donor=At<Byte*>(self,0xC8);
    if(!donor)return;
    const auto* vertex=At<Byte*>(donor,0x160);
    const auto* meshes=At<Byte*>(donor,0x170);
    const auto count=At<std::uint64_t>(donor,0x180);
    ComPtr<ID3D11Buffer> vb,ib;
    c->IAGetVertexBuffers(0,1,&vb,nullptr,nullptr);c->IAGetIndexBuffer(&ib,nullptr,nullptr);
    if(!vertex || At<ID3D11Buffer*>(vertex,0)!=vb.Get())++draws.vbMismatch;
    if(meshes && count<65536)for(std::uint64_t i=0;i<count;++i) {
        const auto* index=At<Byte*>(meshes,i*0xA0+0x28);
        if(index && At<ID3D11Buffer*>(index,0)==ib.Get() && At<UINT>(index,0x28)==n)return;
    }
    ++draws.ibMismatch;
}
void Indexed(ID3D11DeviceContext* c,UINT n,unsigned pass,Byte* self) noexcept {
    if(observe && !capture.replay && pass<4 && self) {
        if(!reported[pass]){reported[pass]=true;Inspect(c,pass,self);}
        ++draws.calls[pass];draws.triangles[pass]+=n/3;
        if(!pass) {
            if(self!=draws.previous){++draws.owners;draws.previous=self;}
            if(frames<2 || frames%300==0)CheckBuffers(c,self,n);
        }
    }
    if(enabled && !pass && capture.owner && !capture.replay) {
        if(!capture.rejected)capture.rejected=capture.Add(c,n,self);
        if(!capture.rejected)capture.held=true;
        if(capture.held)return;
    }
    // The original call sets StartIndex and BaseVertex to zero.
    c->DrawIndexed(n,0,0);
}
void End(Byte* commander,int pass) {
    const bool sample=observe && (frames<3 || frames%300==0);
    capture.next=0;
    std::uint64_t objects=0;
    unsigned fields=0,direct=0,runs=0,longest=0,run=0;
    if(sample && !pass && commander) {
        const auto* list=At<Byte**>(commander,0x60);
        objects=At<std::uint64_t>(commander,0x70);
        if(list && objects<1000000)for(std::uint64_t i=0;i<objects;++i) {
            const auto* obj=list[i];
            const auto* vt=obj ? At<Byte*>(obj,0) : nullptr;
            const bool field=vt && At<Byte*>(vt,8)==image+kField;
            fields+=field;
            if(field && !At<void*>(obj,0x18)) {
                ++direct;
                if(!run)++runs;
                if(++run>longest)longest=run;
            } else run=0;
        }
    }
    const auto before=draws.calls[0];
    reinterpret_cast<void(*)(Byte*,int)>(image+kEnd)(commander,pass);
    if(sample) {
        Log("FIELD12 Z group=%u objects=%llu fields=%u direct=%u runs=%u longest=%u draws=%u indices=%u "
            "owners=%u batchDraws=%u mismatch=%u/%u deferred=%u shadow=%u",
            frames,static_cast<unsigned long long>(objects),fields,direct,runs,longest,draws.calls[0],
            draws.triangles[0]*3,draws.owners,draws.calls[0]-before,draws.vbMismatch,draws.ibMismatch,
            draws.calls[1],draws.calls[3]);
    }
    draws=Counts{};++frames;
}
bool Fingerprint(unsigned start,unsigned bytes,unsigned expected) noexcept {
    if(!Readable(image+start,bytes))return false;
    unsigned hash=2166136261u;
    for(unsigned i=0;i<bytes;++i)hash=(hash^image[start+i])*16777619u;
    return hash==expected;
}
bool ShaderSite(unsigned site,Byte slot,std::uintptr_t target) noexcept {
    // These two creation sites pass bytecode in [rbp+6Fh] and the
    // native output pointer in the fifth argument. Preserve both.
    const Byte original[]={0x48,0x8b,0x55,0x6f,0xff,0x50,slot};
    Byte entry[]={0x48,0x8b,0x55,0x6f,0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    std::memcpy(entry+6,&target,sizeof(target));
    return edf::RedirectToCode(image+site,original,sizeof(original),entry,sizeof(entry))!=nullptr;
}
}

void BeginNativeField12View() noexcept {
    // Umbra may return many independent chunks of 64 objects in one
    // view. A depth transfer per chunk would overwhelm the draw cost.
    usedView=false;
}
bool InstallNativeField12(bool probe,bool enable) noexcept {
    if((!probe && !enable) || !image)return false;
    constexpr Byte passSave[]={0x44,0x89,0x44,0x24,0x28};
    constexpr Byte ownerSave[]={0x48,0x89,0x4c,0x24,0x38};
    constexpr Byte args[]={0x49,0x8b,0x4d,0x08,0x48,0x8b,0x01,0x45,0x33,0xc9,0x45,0x33,0xc0};
    constexpr Byte call[]={0x8B,0xD3,0xFF,0x50,0x60};
    constexpr Byte list[]={0x49,0x8B,0x5D,0x60,0x49,0x8B,0x45,0x70};
    constexpr Byte end[]={0x33,0xD2,0x49,0x8B,0xCD,0xE8,0x4F,0xD5,0xFF,0xFF};
    if(!Matches(0x10EEC3,passSave,sizeof(passSave)) || !Matches(0x10EECE,ownerSave,sizeof(ownerSave)) ||
       !Matches(0x10F8BF,args,sizeof(args)) || !Matches(kIndexed,call,sizeof(call)) ||
       !Matches(0x11E400B,list,sizeof(list)) || !Matches(0x11E4037,end,sizeof(end)))return false;
    const bool canDraw=enable && Fingerprint(kField,0xAD0,0x739F1133) &&
        Fingerprint(0x11E400B,0x31,0x1F9D628B) && Fingerprint(0x11E1776,0x1C,0x31A627BC) &&
        Fingerprint(0x1161DE9,0x23,0xB90B9FF0) && Fingerprint(0x1162129,0x23,0x44513818);
    // At this call only, carry the saved pass and render object in the
    // two zero argument slots. The return address adds eight to both offsets.
    Byte entry[]={0x8b,0xd3,0x44,0x8b,0x44,0x24,0x30,0x4c,0x8b,0x4c,0x24,0x40,
                  0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    const auto address=reinterpret_cast<std::uintptr_t>(&Indexed);
    std::memcpy(entry+14,&address,sizeof(address));
    bool changed=false;
    const bool ok=RedirectCall(image+kEndCall,image+kEnd,reinterpret_cast<void*>(&End),changed) && changed &&
        edf::RedirectToCode(image+kIndexed,call,sizeof(call),entry,sizeof(entry));
    observe=ok && probe;
    bool submit=false;
    enabled=ok && canDraw &&
        ShaderSite(0x1161E03,0x78,reinterpret_cast<std::uintptr_t>(&Pixel)) &&
        ShaderSite(0x1162143,0x60,reinterpret_cast<std::uintptr_t>(&Vertex)) &&
        RedirectCall(image+kSubmitCall,image+kSubmit,reinterpret_cast<void*>(&Submit),submit) && submit;
    Log("FIELD12 geometry probe installed=%d native=%d verified=%d",observe,enabled,canDraw);
    return ok && (!enable || enabled);
}
}
