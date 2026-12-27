#include "gpufx_field12_game.h"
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
struct Counts {
    unsigned calls[4]{},triangles[4]{};
    unsigned vbMismatch=0,ibMismatch=0,owners=0;
    Byte* previous=nullptr;
};
thread_local Counts draws{};
thread_local unsigned frames=0;
thread_local bool reported[4]{};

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
    if(pass<4 && self) {
        if(!reported[pass]){reported[pass]=true;Inspect(c,pass,self);}
        ++draws.calls[pass];draws.triangles[pass]+=n/3;
        if(!pass) {
            if(self!=draws.previous){++draws.owners;draws.previous=self;}
            if(frames<2 || frames%300==0)CheckBuffers(c,self,n);
        }
    }
    // The original call sets StartIndex and BaseVertex to zero.
    c->DrawIndexed(n,0,0);
}
void End(Byte* commander,int pass) {
    const bool sample=frames<3 || frames%300==0;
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
        Log("FIELD12 Z frame=%u objects=%llu fields=%u direct=%u runs=%u longest=%u draws=%u vertices=%u "
            "owners=%u batchDraws=%u mismatch=%u/%u deferred=%u shadow=%u",
            frames,static_cast<unsigned long long>(objects),fields,direct,runs,longest,draws.calls[0],
            draws.triangles[0]*3,draws.owners,draws.calls[0]-before,draws.vbMismatch,draws.ibMismatch,
            draws.calls[1],draws.calls[3]);
    }
    draws=Counts{};++frames;
}
}

bool InstallNativeField12(bool enabled) noexcept {
    if(!enabled || !image)return false;
    constexpr Byte passSave[]={0x44,0x89,0x44,0x24,0x28};
    constexpr Byte ownerSave[]={0x48,0x89,0x4c,0x24,0x38};
    constexpr Byte args[]={0x49,0x8b,0x4d,0x08,0x48,0x8b,0x01,0x45,0x33,0xc9,0x45,0x33,0xc0};
    constexpr Byte call[]={0x8B,0xD3,0xFF,0x50,0x60};
    constexpr Byte list[]={0x49,0x8B,0x5D,0x60,0x49,0x8B,0x45,0x70};
    constexpr Byte end[]={0x33,0xD2,0x49,0x8B,0xCD,0xE8,0x4F,0xD5,0xFF,0xFF};
    if(!Matches(0x10EEC3,passSave,sizeof(passSave)) || !Matches(0x10EECE,ownerSave,sizeof(ownerSave)) ||
       !Matches(0x10F8BF,args,sizeof(args)) || !Matches(kIndexed,call,sizeof(call)) ||
       !Matches(0x11E400B,list,sizeof(list)) || !Matches(0x11E4037,end,sizeof(end)))return false;
    // At this call only, carry the saved pass and render object in the
    // two zero argument slots. The return address adds eight to both offsets.
    Byte entry[]={0x8b,0xd3,0x44,0x8b,0x44,0x24,0x30,0x4c,0x8b,0x4c,0x24,0x40,
                  0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    const auto address=reinterpret_cast<std::uintptr_t>(&Indexed);
    std::memcpy(entry+14,&address,sizeof(address));
    bool changed=false;
    const bool ok=RedirectCall(image+kEndCall,image+kEnd,reinterpret_cast<void*>(&End),changed) && changed &&
        edf::RedirectToCode(image+kIndexed,call,sizeof(call),entry,sizeof(entry));
    Log("FIELD12 geometry probe installed=%d",ok);
    return ok;
}
}
