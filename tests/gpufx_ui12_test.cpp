// No game material is required by the default tests. --native reads
// only the verified shader blocks of the installed executable, in memory.
#include "gpufx/gpufx_ui12.h"
#include <d3dcompiler.h>
#include <array>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using namespace crew::ui12;
#define CHECK(test) do{if(!(test)){std::printf("UI12 failed line %d\n",__LINE__);return false;}}while(0)
#define CALL(call) do{const HRESULT h_=(call);if(FAILED(h_)){std::printf("UI12 api %08lX line %d\n",h_,__LINE__);return false;}}while(0)
constexpr char shader[]=R"(
Texture2D<float4> src:register(t0);
SamplerState tex:register(s0);
struct P {float4 p:SV_POSITION;float2 uv:TEXCOORD;};
P vertex(float3 pos:POSITION,float2 uv:TEXCOORD) {
    P o;
    o.p=float4(pos,1);
    o.uv=uv;
    return o;
}
float4 mask(P i):SV_Target {
    if(src.Sample(tex,i.uv).a<1.)discard;
    return float4(1,0,0,0);
}
float4 wrong(P i):SV_Target {
    return float4(0,1,1,1);
}
float4 further(P i):SV_Target {
    return float4(.375,.25,.625,1);
}
)";
bool Compile(const char* entry,bool vs,ComPtr<ID3DBlob>& out) {
    CALL(D3DCompile(shader,sizeof(shader)-1,"synthetic mask",nullptr,nullptr,entry,vs ? "vs_5_0":"ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&out,nullptr));
    return true;
}
Code Data(ID3DBlob* b) {
    return {b->GetBufferPointer(),UINT(b->GetBufferSize())};
}
unsigned Hash(const unsigned char* start,std::size_t n) {
    unsigned h=2166136261u;
    for(std::size_t i=0;i<n;++i)h=(h^start[i])*16777619u;
    return h;
}
struct Material {
    HMODULE module=nullptr;
    ComPtr<ID3DBlob> vertex,pixel,wrong,further;
    Pair code{};
    ~Material(){if(module)FreeLibrary(module);}
    bool Init(const wchar_t* path) {
        CHECK(Compile("wrong",false,wrong) && Compile("further",false,further));
        if(!path) {
            CHECK(Compile("vertex",true,vertex) && Compile("mask",false,pixel));
            code={Data(vertex.Get()),Data(pixel.Get())};
            return true;
        }
        module=LoadLibraryExW(path,nullptr,DONT_RESOLVE_DLL_REFERENCES);
        CHECK(module);
        const auto* image=reinterpret_cast<const unsigned char*>(module);
        const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
        const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
        CHECK(nt->FileHeader.TimeDateStamp==0x678CCB46 && nt->OptionalHeader.SizeOfImage>0x1FE57D4);
        CHECK(Hash(image+0x1FE5260,0x270)==0x64957DBA && Hash(image+0x1FE54D0,0x304)==0x57B4C9AA);
        code={{image+0x1FE5260,0x270},{image+0x1FE54D0,0x304}};
        return true;
    }
};
struct Surface {
    ComPtr<ID3D11Texture2D> rgb,z,readRgb,readZ;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11DepthStencilView> dsv;
    bool stencil=false;
    bool Make(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT colour,DXGI_FORMAT depth,UINT samples=1) {
        D3D11_TEXTURE2D_DESC t{};
        t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=1;t.SampleDesc.Count=samples;
        t.BindFlags=D3D11_BIND_RENDER_TARGET;t.Format=colour;
        CALL(d->CreateTexture2D(&t,nullptr,&rgb));
        CALL(d->CreateRenderTargetView(rgb.Get(),nullptr,&rtv));
        if(samples>1)return true;
        t.BindFlags=0;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        CALL(d->CreateTexture2D(&t,nullptr,&readRgb));
        if(depth==DXGI_FORMAT_UNKNOWN)return true;
        stencil=depth==DXGI_FORMAT_D24_UNORM_S8_UINT;
        t.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        t.Usage=D3D11_USAGE_DEFAULT;t.CPUAccessFlags=0;
        t.Format=depth==DXGI_FORMAT_D32_FLOAT ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_R24G8_TYPELESS;
        CALL(d->CreateTexture2D(&t,nullptr,&z));
        D3D11_DEPTH_STENCIL_VIEW_DESC zv{};
        zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;zv.Format=depth;
        CALL(d->CreateDepthStencilView(z.Get(),&zv,&dsv));
        t.BindFlags=0;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        CALL(d->CreateTexture2D(&t,nullptr,&readZ));
        return true;
    }
    void Start(ID3D11DeviceContext* dc,unsigned phase) {
        dc->OMSetRenderTargets(1,rtv.GetAddressOf(),dsv.Get());
        const FLOAT c[]={phase%2 ? .65f : .1f,.15f,.25f,.35f};
        dc->ClearRenderTargetView(rtv.Get(),c);
        if(dsv)dc->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH|(stencil?D3D11_CLEAR_STENCIL:0),1.f,39);
    }
    void Read(ID3D11DeviceContext* dc) {
        dc->CopyResource(readRgb.Get(),rgb.Get());
        if(z)dc->CopyResource(readZ.Get(),z.Get());
    }
};
bool Compare(ID3D11DeviceContext* dc,ID3D11Texture2D* a,ID3D11Texture2D* b,UINT pitch,UINT h,UINT64* diff=nullptr) {
    if(!a && !b)return true;
    CHECK(a && b);
    D3D11_MAPPED_SUBRESOURCE x{},y{};
    CALL(dc->Map(a,0,D3D11_MAP_READ,0,&x));
    CALL(dc->Map(b,0,D3D11_MAP_READ,0,&y));
    bool equal=true;
    for(UINT i=0;i<h;++i) {
        const auto* p=static_cast<const BYTE*>(x.pData)+x.RowPitch*i;
        const auto* q=static_cast<const BYTE*>(y.pData)+y.RowPitch*i;
        if(!std::memcmp(p,q,pitch))continue;
        if(!diff){std::printf("first different row %u\n",i);equal=false;break;}
        for(UINT j=0;j<pitch;++j)*diff+=p[j]!=q[j];
    }
    dc->Unmap(b,0);dc->Unmap(a,0);
    return equal;
}
struct Scene {
    Material& material;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps,farther;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> vb,other;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RenderTargetView> hdr;
    ComPtr<ID3D11DeviceContext1> update;
    ComPtr<ID3D11BlendState> mix;
    ComPtr<ID3D11DepthStencilState> always,less;
    ComPtr<ID3D11RasterizerState> raster;
    FullQuad quad={{-1,-1,0,0,1},{-1,1,0,0,0},{1,1,0,1,0},
                   {1,1,0,1,0},{1,-1,0,1,1},{-1,-1,0,0,1}};
    UINT width=96,height=64;
    UINT references=0,draws=0,reuses=0;
    explicit Scene(Material& mat):material(mat) {}
    bool Init(bool hardware,bool large,bool compact=false) {
        if(large && !compact){width=3840;height=2160;}
        const D3D_FEATURE_LEVEL ask=D3D_FEATURE_LEVEL_11_0;
        CALL(D3D11CreateDevice(nullptr,hardware ? D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,0,
                               &ask,1,D3D11_SDK_VERSION,&dev,nullptr,&dc));
        const auto& v=material.code.vs;const auto& p=material.code.ps;
        CALL(dev->CreateVertexShader(v.data,v.bytes,nullptr,&vs));
        CALL(dev->CreatePixelShader(p.data,p.bytes,nullptr,&ps));
        CALL(dev->CreatePixelShader(material.further->GetBufferPointer(),material.further->GetBufferSize(),nullptr,&farther));
        const D3D11_INPUT_ELEMENT_DESC elements[]={{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
                                                   {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
        CALL(dev->CreateInputLayout(elements,2,v.data,v.bytes,&layout));
        D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(quad);b.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{quad,0,0};
        CALL(dev->CreateBuffer(&b,&init,&vb));
        FullQuad farQuad;
        std::memcpy(farQuad,quad,sizeof(quad));
        for(auto& vertex:farQuad)vertex.z=.5f;
        init.pSysMem=farQuad;
        CALL(dev->CreateBuffer(&b,&init,&other));
        D3D11_TEXTURE2D_DESC t{};
        t.Width=64;t.Height=32;t.SampleDesc.Count=t.MipLevels=t.ArraySize=1;
        t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(large){
            t.Width=width;t.Height=height;t.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
            t.MiscFlags=crew::post12::kSharedFlags;t.BindFlags|=D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS;
        }
        CALL(dev->CreateTexture2D(&t,nullptr,&texture));
        if(large) {
            CHECK(crew::post12::AttachShared(texture.Get()));
            CALL(dev->CreateRenderTargetView(texture.Get(),nullptr,&hdr));
            CALL(dc.As(&update));
            D3D11_BLEND_DESC bd{};
            auto& target=bd.RenderTarget[0];
            target.BlendEnable=TRUE;target.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
            target.SrcBlend=D3D11_BLEND_SRC_ALPHA;target.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
            target.SrcBlendAlpha=D3D11_BLEND_ONE;target.DestBlendAlpha=D3D11_BLEND_ZERO;
            target.BlendOp=target.BlendOpAlpha=D3D11_BLEND_OP_ADD;
            CALL(dev->CreateBlendState(&bd,&mix));
        }
        CALL(dev->CreateShaderResourceView(texture.Get(),nullptr,&srv));
        D3D11_SAMPLER_DESC filter{};
        filter.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;filter.AddressU=filter.AddressV=filter.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        filter.ComparisonFunc=D3D11_COMPARISON_NEVER;filter.MaxAnisotropy=1;filter.MaxLOD=D3D11_FLOAT32_MAX;
        if(large){filter.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;filter.AddressU=filter.AddressV=filter.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;}
        CALL(dev->CreateSamplerState(&filter,&sampler));
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D11_COMPARISON_ALWAYS;
        CALL(dev->CreateDepthStencilState(&ds,&always));
        ds.DepthFunc=D3D11_COMPARISON_LESS;
        CALL(dev->CreateDepthStencilState(&ds,&less));
        D3D11_RASTERIZER_DESC r{};
        r.DepthClipEnable=TRUE;r.CullMode=D3D11_CULL_NONE;r.FillMode=D3D11_FILL_SOLID;r.ScissorEnable=TRUE;
        CALL(dev->CreateRasterizerState(&r,&raster));
        return true;
    }
    void Source(unsigned phase) {
        if(hdr) {
            ID3D11ShaderResourceView* empty=nullptr;dc->PSSetShaderResources(0,1,&empty);
            const float black[]={.25f,.5f,1,0},white[]={.25f,.5f,1,1};
            dc->ClearRenderTargetView(hdr.Get(),black);
            const D3D11_RECT area{1,LONG(phase),LONG(width-3),LONG(height-2)};
            if(phase)update->ClearView(hdr.Get(),white,&area,1);
            return;
        }
        std::array<unsigned,64*32> data{};
        for(unsigned i=0;i<data.size();++i)
            data[i]=(phase && (((i%64)/7u+i/192u+phase)%3u) ? 0xFF000000 : 0u)|0x004080C0u;
        dc->UpdateSubresource(texture.Get(),0,nullptr,data.data(),64*4,0);
    }
    void DrawState(bool late=false) {
        const UINT stride=20,base=0;
        dc->IASetInputLayout(layout.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->IASetVertexBuffers(0,1,late?other.GetAddressOf():vb.GetAddressOf(),&stride,&base);
        dc->VSSetShader(vs.Get(),nullptr,0);
        dc->PSSetShader(late?farther.Get():ps.Get(),nullptr,0);
        dc->PSSetShaderResources(0,1,srv.GetAddressOf());
        dc->PSSetSamplers(0,1,sampler.GetAddressOf());
        dc->OMSetDepthStencilState(late?less.Get():always.Get(),0);
        dc->OMSetBlendState(mix.Get(),nullptr,UINT_MAX);
        const D3D11_VIEWPORT view{0,0,float(width),float(height),0,1};
        dc->RSSetViewports(1,&view);
        const D3D11_RECT rect{2,4,LONG(width)-2,LONG(height)-3};
        dc->RSSetScissorRects(1,&rect);
        dc->RSSetState(raster.Get());
    }
    bool Run(DXGI_FORMAT colour,DXGI_FORMAT depth,bool large) {
        Surface expected,actual;
        CHECK(expected.Make(dev.Get(),width,height,colour,depth));
        CHECK(actual.Make(dev.Get(),width,height,colour,depth));
        Compositor renderer;
        const UINT pitch=width*(colour==DXGI_FORMAT_R16G16B16A16_FLOAT?8u:4u);
        const auto same=[&]() {
            return Compare(dc.Get(),actual.readRgb.Get(),expected.readRgb.Get(),pitch,height) &&
                Compare(dc.Get(),actual.readZ.Get(),expected.readZ.Get(),width*4,height);
        };
        for(unsigned pass=0;pass<(large ? 3u : 7u);++pass) {
            const unsigned seed=large ? pass+1 : pass;
            Source(seed);
            expected.Start(dc.Get(),pass);
            DrawState();
            dc->Draw(6,0);
            const bool consumer=pass>1 && depth!=DXGI_FORMAT_UNKNOWN;
            if(consumer){DrawState(true);dc->Draw(6,0);}
            expected.Read(dc.Get());
            actual.Start(dc.Get(),pass);
            UINT64 changed=0,changedZ=0;
            if(seed==1) {
                // Independent reference for the compact proof's byte totals.
                actual.Read(dc.Get());
                CHECK(Compare(dc.Get(),actual.readRgb.Get(),expected.readRgb.Get(),pitch,height,&changed));
                CHECK(Compare(dc.Get(),actual.readZ.Get(),expected.readZ.Get(),width*4,height,&changedZ));
            }
            DrawState();
            Evidence e{};
            if(!renderer.Take(dc.Get(),material.code,quad,true,e)) {
                std::printf("refusal %s 0x%08lX %d/%d\n",e.failure?e.failure:"unknown",e.hr,int(colour),int(depth));
                return false;
            }
            CHECK(e.consumed && !e.failure && !e.different && e.directSource==large);
            if(!seed)CHECK(e.proof && !e.Exact() && !e.known && !e.committed && !e.changed && !e.changedZ);
            else if(seed==1){
                CHECK(e.proof && e.Exact() && e.known && !e.committed && e.changed);
                CHECK(!expected.z || e.changedZ);
                CHECK(e.bytes==UINT64(pitch+(expected.z?width*4u:0u))*height);
                CHECK(e.comparisons==(colour==DXGI_FORMAT_R16G16B16A16_FLOAT && depth==DXGI_FORMAT_D32_FLOAT?2u:0u));
                CHECK(e.changed==changed && e.changedZ==changedZ);
                std::printf("proof bytes=%llu checks=%u changed=%llu/%llu\n",e.bytes,e.comparisons,e.changed,e.changedZ);
                ++references;
            } else {
                CHECK(!e.proof && !e.bytes && e.known && e.committed);
                ++draws;
                reuses+=e.reused;
            }
            if(consumer){DrawState(true);dc->Draw(6,0);}
            actual.Read(dc.Get());
            CHECK(same());
        }
        if(large) {
            D3D11_TEXTURE2D_DESC t{};texture->GetDesc(&t);
            ComPtr<ID3D11Texture2D> replacement;
            ComPtr<ID3D11ShaderResourceView> otherView;
            CALL(dev->CreateTexture2D(&t,nullptr,&replacement));
            CHECK(crew::post12::AttachShared(replacement.Get()));
            CALL(dev->CreateShaderResourceView(replacement.Get(),nullptr,&otherView));
            actual.Start(dc.Get(),0);DrawState();
            dc->PSSetShaderResources(0,1,otherView.GetAddressOf());
            dc->CopyResource(replacement.Get(),texture.Get());
            Evidence fresh{};
            CHECK(renderer.Take(dc.Get(),material.code,quad,true,fresh) && fresh.Exact() && fresh.revalidated);
            CHECK(!fresh.committed && !fresh.directSource);
            DrawState();actual.Start(dc.Get(),1);
            CHECK(renderer.Take(dc.Get(),material.code,quad,true,fresh) && fresh.committed && !fresh.directSource);
            actual.Read(dc.Get());
            expected.Start(dc.Get(),1);DrawState();dc->Draw(6,0);expected.Read(dc.Get());
            CHECK(same());
            renderer.Reset();
            DrawState();actual.Start(dc.Get(),2);
            CHECK(renderer.Take(dc.Get(),material.code,quad,true,fresh) && fresh.Exact() && fresh.directSource);
            // A physically distinct view of the very same texture is
            // also a different producer, without any release/recreate gap.
            ComPtr<ID3D11ShaderResourceView> alias;
            CALL(dev->CreateShaderResourceView(texture.Get(),nullptr,&alias));
            if(alias.Get()!=srv.Get()) {
                DrawState();actual.Start(dc.Get(),3);
                dc->PSSetShaderResources(0,1,alias.GetAddressOf());
                CHECK(renderer.Take(dc.Get(),material.code,quad,true,fresh) && fresh.Exact() && fresh.revalidated);
                CHECK(!fresh.committed && !fresh.directSource);
            }
            return true;
        }
        // A fresh view cannot inherit approval. A deliberately different
        // pixel program is never published. The original is consumed once.
        Source(1);
        expected.Start(dc.Get(),0);DrawState();dc->Draw(6,0);expected.Read(dc.Get());
        actual.Start(dc.Get(),0);DrawState();
        renderer.Reset();
        const Pair mismatch{material.code.vs,Data(material.wrong.Get())};
        Evidence wrong{};
        CHECK(renderer.Take(dc.Get(),mismatch,quad,true,wrong));
        CHECK(wrong.proof && wrong.different && wrong.failure && wrong.consumed && !wrong.committed && !wrong.known);
        actual.Read(dc.Get());CHECK(same());
        CHECK(!renderer.Take(dc.Get(),mismatch,quad,true,wrong));
        CHECK(!wrong.committed && !wrong.consumed);
        renderer.Reset();
        Evidence view{};
        actual.Start(dc.Get(),0);DrawState();
        CHECK(renderer.Take(dc.Get(),material.code,quad,false,view) && view.Exact());
        CHECK(!renderer.Take(dc.Get(),material.code,quad,false,view) && !view.consumed);
        actual.Start(dc.Get(),0);DrawState();
        const D3D11_VIEWPORT half{0,0,float(width/2),float(height),0,1};
        dc->RSSetViewports(1,&half);
        CHECK(renderer.Take(dc.Get(),material.code,quad,true,view) && view.Exact() && !view.committed);
        ID3D11ShaderResourceView* none=nullptr;
        dc->PSSetShaderResources(0,1,&none);
        CHECK(!renderer.Take(dc.Get(),material.code,quad,true,view) && !view.consumed);
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        return true;
    }
    bool Alternating() {
        static_assert(Compositor::capacity==4);
        Surface expected,actual;
        CHECK(expected.Make(dev.Get(),width,height,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_D32_FLOAT));
        CHECK(actual.Make(dev.Get(),width,height,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_D32_FLOAT));
        Compositor renderer;
        FullQuad raised{};std::memcpy(raised,quad,sizeof(raised));
        for(auto& pt:raised)pt.z=.5f;
        const auto bind=[&](Surface& surface,UINT variant,UINT phase) {
            surface.Start(dc.Get(),phase);DrawState();
            if(variant==1)dc->OMSetBlendState(nullptr,nullptr,UINT_MAX);
            if(variant==2) {
                const D3D11_RECT clip{5,4,LONG(width)-11,LONG(height)-7};
                dc->RSSetScissorRects(1,&clip);
            }
            if(variant==3) {
                const UINT stride=20,base=0;
                dc->IASetVertexBuffers(0,1,other.GetAddressOf(),&stride,&base);
            }
            if(variant==4) {
                const D3D11_VIEWPORT view{0,0,float(width/2),float(height),0,1};
                dc->RSSetViewports(1,&view);
            }
        };
        const auto consume=[&](Surface& surface) {
            DrawState(true);dc->Draw(6,0);surface.Read(dc.Get());
        };
        constexpr UINT order[]={0,1,0,1,0,1,2,0,3,2,1,3,4,1,0,3,2,0,1,2,3,4,3,2,1,0};
        UINT first[4]{},last[4]{},calls[4]{},proofs=0,completed=0,overflow=0;
        for(UINT n=0;n<std::size(order);++n) {
            const UINT k=order[n];
            Source(1+n%5);
            bind(expected,k,n);dc->Draw(6,0);consume(expected);
            bind(actual,k,n);
            Evidence e{};
            const auto& points=k==3?raised:quad;
            const bool taken=renderer.Take(dc.Get(),material.code,points,true,e);
            if(k==4) {
                CHECK(!taken && e.saturated && !e.key && !e.issued && !e.consumed);
                CHECK(renderer.Keys()==4 && renderer.Changes()==0);
                dc->Draw(6,0);++overflow;
            } else {
                CHECK(taken && e.key==k+1 && e.consumed && e.directSource && !e.failure && !e.saturated);
                if(!calls[k]) {
                    CHECK(!e.cached && e.Exact() && !e.committed);
                    first[k]=n+1;++proofs;
                } else {
                    CHECK(e.cached && e.committed && !e.proof && !e.bytes);
                    ++completed;
                }
                last[k]=n+1;++calls[k];
            }
            consume(actual);
            CHECK(Compare(dc.Get(),actual.readRgb.Get(),expected.readRgb.Get(),width*8,height));
            CHECK(Compare(dc.Get(),actual.readZ.Get(),expected.readZ.Get(),width*4,height));
        }
        CHECK(proofs==4 && overflow==2 && completed==20);
        for(UINT i=0;i<4;++i) {
            const auto* h=renderer.History(i+1);
            CHECK(h && h->calls==calls[i] && h->first==first[i] && h->last==last[i]);
            CHECK(h->proofs==1 && h->approved && h->submitted==calls[i]-1 && h->refused==0);
            CHECK(h->blend==UINT(i!=1) && h->reused==h->submitted);
            std::printf("UI12 key=%u blend=%u first=%llu last=%llu calls=%llu proofs=%llu published=%llu\n",
                        i+1,h->blend,h->first,h->last,h->calls,h->proofs,h->submitted);
        }
        CHECK(!renderer.History(0) && !renderer.History(5));
        // Reject a stale call before recording. Also revoke between queue
        // submission and the D3D11 copy, leaving one original for the caller.
        bind(actual,0,1);
        Evidence stale{};
        const Permit invalid{[](UINT64) noexcept {return false;},9};
        CHECK(!renderer.Take(dc.Get(),material.code,quad,true,stale,invalid));
        CHECK(stale.hr==E_ABORT && !stale.issued && !stale.consumed);
        bind(expected,0,1);dc->Draw(6,0);consume(expected);
        bind(actual,0,1);
        static unsigned checks=0;
        const Permit revoke{[](UINT64 n) noexcept {return ++checks<n;},3};
        CHECK(!renderer.Take(dc.Get(),material.code,quad,true,stale,revoke));
        CHECK(stale.hr==E_ABORT && stale.issued && !stale.consumed && !stale.committed);
        dc->Draw(6,0);consume(actual);
        CHECK(Compare(dc.Get(),actual.readRgb.Get(),expected.readRgb.Get(),width*8,height));
        CHECK(Compare(dc.Get(),actual.readZ.Get(),expected.readZ.Get(),width*4,height));
        // Replacing the producer invalidates every slot that held the old
        // shared import, even if that slot is not currently selected.
        D3D11_TEXTURE2D_DESC t{};texture->GetDesc(&t);
        ComPtr<ID3D11Texture2D> next;
        ComPtr<ID3D11ShaderResourceView> view;
        CALL(dev->CreateTexture2D(&t,nullptr,&next));CHECK(crew::post12::AttachShared(next.Get()));
        CALL(dev->CreateShaderResourceView(next.Get(),nullptr,&view));
        dc->CopyResource(next.Get(),texture.Get());
        for(UINT k=0;k<2;++k) {
            bind(actual,k,1);dc->PSSetShaderResources(0,1,view.GetAddressOf());
            Evidence e{};
            CHECK(renderer.Take(dc.Get(),material.code,quad,true,e) && e.Exact() && !e.directSource);
            CHECK(!e.cached && renderer.Changes()==1 && renderer.Keys()==k+1);
            CHECK(renderer.History(k+1)->first==std::size(order)+k+2);
        }
        ComPtr<ID3D11DeviceContext> deferred;
        CALL(dev->CreateDeferredContext(0,&deferred));
        CHECK(!renderer.CanRetire(deferred.Get()) && !renderer.CanRetire(nullptr));
        CHECK(!renderer.TryRetire(deferred.Get()));
        if(!renderer.TryRetire(dc.Get())) {
            actual.Read(dc.Get());
            D3D11_MAPPED_SUBRESOURCE drain{};
            CALL(dc->Map(actual.readRgb.Get(),0,D3D11_MAP_READ,0,&drain));dc->Unmap(actual.readRgb.Get(),0);
            CHECK(renderer.TryRetire(dc.Get()));
        }
        CHECK(renderer.CanRetire(dc.Get()) && renderer.Reset() && renderer.Keys()==0 &&
              renderer.Changes()==0 && !renderer.History(1));
        return true;
    }
    bool Refusals() {
        Compositor test;
        DrawState();
        Evidence e{};
        CHECK(!test.Take(dc.Get(),material.code,quad,true,e) && !e.consumed);
        Surface packed;
        CHECK(packed.Make(dev.Get(),width,height,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_D24_UNORM_S8_UINT));
        packed.Start(dc.Get(),3);
        CHECK(!test.Take(dc.Get(),material.code,quad,true,e) && !e.consumed);
        UINT levels=0;
        if(SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM,4,&levels)) && levels) {
            Surface ms;
            CHECK(ms.Make(dev.Get(),width,height,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_UNKNOWN,4));
            ms.Start(dc.Get(),0);
            CHECK(!test.Take(dc.Get(),material.code,quad,true,e) && !e.consumed);
        }
        return true;
    }
};
bool Ledger() {
    MaskHistory h{};
    Evidence first{};first.proof=first.consumed=true;first.bytes=24;first.changed=12;
    h.Record(17,true,first);
    Evidence hit{};hit.committed=hit.reused=hit.consumed=true;
    h.Record(82,true,hit);
    h.Record(91,false,{});
    CHECK(h.first==17 && h.last==91 && h.calls==3 && h.proofs==1 && h.submitted==1 &&
          h.reused==1 && h.refused==1 && h.approved && !h.empty);
    MaskHistory next{};
    first.changed=0;next.Record(12,true,first);
    CHECK(!next.approved && next.empty==1 && !next.submitted && next.proofs==1);
    CHECK(h.approved && h.last==91);
    return true;
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    const wchar_t* path=nullptr;
    bool hardware=false,large=false;
    for(int i=1;i<argc;++i){
        if(!std::wcscmp(argv[i],L"--hardware"))hardware=true;
        else if(!std::wcscmp(argv[i],L"--4k"))large=true;
        else if(!std::wcscmp(argv[i],L"--native") && i+1<argc)path=argv[++i];
        else return 2;
    }
    if(!Ledger())return 10;
    Material m;
    if(!m.Init(path))return 3;
    Scene s(m);
    if(!s.Init(hardware,large))return 4;
    if(large){
        if(!s.Run(DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_D32_FLOAT,true))return 5;
    } else {
        for(auto colour:{DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R16G16B16A16_FLOAT})
            for(auto depth:{DXGI_FORMAT_D32_FLOAT,DXGI_FORMAT_UNKNOWN})
                if(!s.Run(colour,depth,false))return 6;
        if(!s.Refusals())return 7;
        // The regular WARP run also checks a newly imported source, a
        // replacement allocation, a changed view and a scene reset.
        Scene direct(m);
        if(!direct.Init(hardware,true,true) ||
           !direct.Run(DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_D32_FLOAT,true))return 9;
        std::printf("UI12 source proof=%u committed=%u private transition and reset checked\n",
                    direct.references,direct.draws);
        if(!direct.Alternating())return 11;
        direct.dc->ClearState();
    }
    s.dc->ClearState();
    std::printf("UI12 %ux%u %s %s exact=%u committed=%u reused=%u\n",s.width,s.height,
               hardware?"hardware":"WARP",path?"local":"synthetic",s.references,s.draws,s.reuses);
    return s.references && s.draws && s.reuses?0:8;
}
