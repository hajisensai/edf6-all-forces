// WARP-only proof of 8x solid strips and ordered radar icons with native lines.
// Supplying --native <EDF.dll> reads the local verified material in place.
#include "gpufx/gpufx_ui12_hud.h"
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using namespace crew::ui12;
using namespace crew::ui12::hud;
using Texture=ComPtr<ID3D11Texture2D>;
using Buffer=ComPtr<ID3D11Buffer>;
using View=ComPtr<ID3D11ShaderResourceView>;
using Blob=ComPtr<ID3DBlob>;
#define CHECK(expr) do{if(!(expr)){std::printf("HUD line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do{const auto hr_=(expr);if(FAILED(hr_)){std::printf("HUD line %d: %s hr=%08lx\n",__LINE__,#expr,hr_);return false;}}while(0)
constexpr char shader[]=R"(
cbuffer Camera:register(b0){float4 camera[36];}
cbuffer Object:register(b1){float4 world[3];}
cbuffer Color:register(b2){float4 tint;}
float4 vertex(float3 p:POSITION):SV_Position {
 return float4(p.x*camera[0].x+world[0].w,p.y+world[1].w,p.z,1);
}
float4 pixel():SV_Target{return tint;}
float4 wrong():SV_Target{return float4(1,0,0,1);}
Texture2D<float4> source:register(t0);SamplerState sampler0:register(s0);
struct Output{float4 pos:SV_Position;float2 uv:TEXCOORD;};
Output image(float3 p:POSITION,float2 uv:TEXCOORD){
 Output o;o.pos=vertex(p);o.uv=uv;return o;
}
float4 shade(Output p):SV_Target{return source.Sample(sampler0,p.uv)*tint;}
)";
constexpr char fontShader[]=R"(
cbuffer Camera:register(b0){float4 camera[36];}
cbuffer Object:register(b1){float4 world[3];}
cbuffer Appearance:register(b2){float4 tint,edge,spread;}
Texture2D<float4> atlas:register(t0);SamplerState sampler0:register(s0);
struct Output{float4 p:SV_Position;float2 uv:TEXCOORD0;float4 region:TEXCOORD1;float extra:TEXCOORD2;};
Output vertex(float3 p:POSITION,float2 uv:TEXCOORD,int4 box:UV_MIN_MAX){
 Output o;
 o.p=float4(p.x+world[0].w+camera[0].w,p.y+world[1].w,p.z,1);
 o.uv=uv;o.region=float4(box)+float4(-.5,-.5,.5,.5);o.extra=spread.x;return o;
}
float4 pixel(Output o):SV_Target {
 uint width,height;atlas.GetDimensions(width,height);
 float2 uv=clamp(o.uv,o.region.xy,o.region.zw);
 float ink=atlas.Sample(sampler0,uv/float2(width,height)).r;
 float shadow=atlas.Sample(sampler0,clamp(uv+o.extra,o.region.xy,o.region.zw)/float2(width,height)).r;
 return float4(lerp(edge.rgb,tint.rgb,ink),max(ink,shadow)*tint.a);
}
)";
constexpr char inspect[]=R"(
Texture2DMS<float4,8> source:register(t0);
Texture2D<float4> resolved:register(t1);
Texture2DMS<float,8> depth:register(t2);
Texture2DMS<uint2,8> stencil:register(t3);
RWTexture2D<uint> bits:register(u0);
uint pack(float4 c){uint4 p=uint4(round(saturate(c)*255));return p.x|(p.y<<8)|(p.z<<16)|(p.w<<24);}
[numthreads(8,8,1)] void main(uint2 p:SV_DispatchThreadID) {
 uint w,h,n;source.GetDimensions(w,h,n);
 if(any(p>=uint2(w,h)))return;
 uint2 q=uint2(p.x*17,p.y);
 [unroll]for(uint i=0;i<8;++i) {
   bits[q+uint2(i,0)]=pack(source.Load(p,i));
   bits[q+uint2(i+8,0)]=uint(round(depth.Load(p,i)*16777215))|(stencil.Load(p,i).y<<24);
 }
 bits[q+uint2(16,0)]=pack(resolved.Load(int3(p,0)));
})";
bool Compile(const char* source,const char* entry,const char* profile,Blob& b) {
    HR(D3DCompile(source,std::strlen(source),"hud test",nullptr,nullptr,entry,profile,
                  D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&b,nullptr));
    return true;
}
Code Data(ID3DBlob* b){return {b->GetBufferPointer(),UINT(b->GetBufferSize())};}
UINT Hash(const BYTE* p,UINT n) {
    UINT h=2166136261u;for(UINT i=0;i<n;++i)h=(h^p[i])*16777619u;return h;
}
struct Material {
    HMODULE module=nullptr;
    Blob v,p,wrong,iv,ip,tv,tp;
    Pair code{},icon{},font[2]{};
    ~Material(){if(module)FreeLibrary(module);}
    bool Load(const wchar_t* path) {
        CHECK(Compile(shader,"wrong","ps_5_0",wrong));
        if(!path) {
            CHECK(Compile(shader,"vertex","vs_5_0",v) && Compile(shader,"pixel","ps_5_0",p));
            CHECK(Compile(shader,"image","vs_5_0",iv) && Compile(shader,"shade","ps_5_0",ip));
            CHECK(Compile(fontShader,"vertex","vs_5_0",tv) && Compile(fontShader,"pixel","ps_5_0",tp));
            code={Data(v.Get()),Data(p.Get())};icon={Data(iv.Get()),Data(ip.Get())};
            font[0]=font[1]=Pair{Data(tv.Get()),Data(tp.Get())};return true;
        }
        module=LoadLibraryExW(path,nullptr,DONT_RESOLVE_DLL_REFERENCES);
        CHECK(module);
        const auto* base=reinterpret_cast<const BYTE*>(module);
        const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
        CHECK(pe->FileHeader.TimeDateStamp==0x678CCB46 && pe->OptionalHeader.SizeOfImage>0x1FDEAD0+4144);
        CHECK(Hash(base+0x1A3EBF0,3788)==0x86E32222 && Hash(base+0x1A3D970,840)==0x9F4A7028);
        CHECK(Hash(base+0x1A79D40,3896)==0x839C0D55 && Hash(base+0x1A78940,1120)==0xA98615E9);
        CHECK(Hash(base+0x1FDDAA0,4144)==0x383B40A2 && Hash(base+0x1FDCE80,2636)==0x0F63D7C4);
        CHECK(Hash(base+0x1FD8DE0,3756)==0x328D7597 && Hash(base+0x1FD8750,1208)==0x53FD40C2);
        CHECK(Hash(base+0x11740B0,0x4B)==0xA39E7B67 && Hash(base+0x1121C20,0x2F)==0xDC7D5F8C);
        CHECK(Hash(base+0x113C082,0x36A)==0xB3D01D27 && Hash(base+0x113C3F1,0x5D)==0x1CD47326);
        font[0]={{base+0x1FDDAA0,4144},{base+0x1FDCE80,2636}};
        font[1]={{base+0x1FD8DE0,3756},{base+0x1FD8750,1208}};
        icon={{base+0x1A79D40,3896},{base+0x1A78940,1120}};
        code={{base+0x1A3EBF0,3788},{base+0x1A3D970,840}};
        return true;
    }
};
struct Scene {
    static constexpr UINT w=97,h=519;
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11DepthStencilState> none,mark,read;
    ComPtr<ID3D11RasterizerState> rs,stock;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11DepthStencilView> z;
    ComPtr<ID3D11ComputeShader> probe;
    ComPtr<ID3D11UnorderedAccessView> uav;
    Texture surface,resolved,depth,output,readback;
    View inputs[4];
    Buffer vb,cb[3];
    Collector batch;
    ComPtr<ID3D11VertexShader> iconVS;
    ComPtr<ID3D11PixelShader> iconPS;
    ComPtr<ID3D11InputLayout> iconIA;
    static constexpr UINT side=256;
    Texture paper;
    View textView;
    Buffer textBuffer,appearance;
    ComPtr<ID3D11BlendState> textBlend;
    ComPtr<ID3D11InputLayout> textLayout[2];
    ComPtr<ID3D11VertexShader> textVS[2];
    ComPtr<ID3D11PixelShader> textPS[2];
    Texture iconTexture;
    ComPtr<ID3D11SamplerState> filter;
    View iconView;
    bool Init(ID3D11Device* device,ID3D11DeviceContext* context,const Material& m) {
        d=device;dc=context;
        auto v=m.code.vs,p=m.code.ps;
        HR(d->CreateVertexShader(v.data,v.bytes,nullptr,&vs));HR(d->CreatePixelShader(p.data,p.bytes,nullptr,&ps));
        const D3D11_INPUT_ELEMENT_DESC elem{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
        HR(d->CreateInputLayout(&elem,1,v.data,v.bytes,&layout));
        HR(d->CreateVertexShader(m.icon.vs.data,m.icon.vs.bytes,nullptr,&iconVS));
        HR(d->CreatePixelShader(m.icon.ps.data,m.icon.ps.bytes,nullptr,&iconPS));
        const D3D11_INPUT_ELEMENT_DESC image[]={elem,{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
        HR(d->CreateInputLayout(image,2,m.icon.vs.data,m.icon.vs.bytes,&iconIA));
        const D3D11_INPUT_ELEMENT_DESC text[]={elem,image[1],{"UV_MIN_MAX",0,
            DXGI_FORMAT_R16G16B16A16_SINT,0,20,D3D11_INPUT_PER_VERTEX_DATA,0}};
        for(UINT i=0;i<2;++i) {
            const auto& g=m.font[i];
            HR(d->CreateInputLayout(text,3,g.vs.data,g.vs.bytes,&textLayout[i]));
            HR(d->CreateVertexShader(g.vs.data,g.vs.bytes,nullptr,&textVS[i]));
            HR(d->CreatePixelShader(g.ps.data,g.ps.bytes,nullptr,&textPS[i]));
        }
        D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=128;td.ArraySize=td.MipLevels=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_B8G8R8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&td,nullptr,&iconTexture));HR(d->CreateShaderResourceView(iconTexture.Get(),nullptr,&iconView));
        td.Width=td.Height=side;td.Format=DXGI_FORMAT_R8_UNORM;
        HR(d->CreateTexture2D(&td,nullptr,&paper));HR(d->CreateShaderResourceView(paper.Get(),nullptr,&textView));
        D3D11_SAMPLER_DESC smp{};smp.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        smp.AddressU=smp.AddressV=smp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        smp.MaxAnisotropy=1;smp.MaxLOD=FLT_MAX;smp.ComparisonFunc=D3D11_COMPARISON_NEVER;
        HR(d->CreateSamplerState(&smp,&filter));
        D3D11_BUFFER_DESC b{};b.ByteWidth=96;b.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        b.Usage=D3D11_USAGE_DYNAMIC;b.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        HR(d->CreateBuffer(&b,nullptr,&vb));
        b.ByteWidth=28*6*32;HR(d->CreateBuffer(&b,nullptr,&textBuffer));
        b={};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        const UINT sizes[]={608,64,16};
        for(UINT i=0;i<3;++i) {b.ByteWidth=sizes[i];HR(d->CreateBuffer(&b,nullptr,&cb[i]));}
        b.ByteWidth=48;HR(d->CreateBuffer(&b,nullptr,&appearance));
        Blob readCode;CHECK(Compile(inspect,"main","cs_5_0",readCode));
        HR(d->CreateComputeShader(readCode->GetBufferPointer(),readCode->GetBufferSize(),nullptr,&probe));
        D3D11_BLEND_DESC mix{};auto& rt=mix.RenderTarget[0];
        rt.BlendEnable=TRUE;rt.RenderTargetWriteMask=15;rt.SrcBlend=D3D11_BLEND_SRC_ALPHA;
        rt.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha=D3D11_BLEND_ONE;rt.DestBlendAlpha=D3D11_BLEND_ZERO;
        HR(d->CreateBlendState(&mix,&blend));
        rt.SrcBlendAlpha=D3D11_BLEND_SRC_ALPHA;rt.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
        HR(d->CreateBlendState(&mix,&textBlend));
        D3D11_DEPTH_STENCIL_DESC test{};
        // Disabled depth with a nonzero stored write mask, as recorded in
        // the 8x HUD. Neither enabled write test is eligible for batching.
        test.DepthFunc=D3D11_COMPARISON_LESS;test.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        test.FrontFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_COMPARISON_ALWAYS};
        test.BackFace=test.FrontFace;HR(d->CreateDepthStencilState(&test,&none));
        test.DepthFunc=D3D11_COMPARISON_ALWAYS;
        test.StencilEnable=test.DepthEnable=TRUE;test.StencilReadMask=test.StencilWriteMask=255;
        test.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        test.FrontFace.StencilPassOp=D3D11_STENCIL_OP_REPLACE;test.BackFace=test.FrontFace;
        HR(d->CreateDepthStencilState(&test,&mark));
        test.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
        test.FrontFace.StencilPassOp=D3D11_STENCIL_OP_KEEP;test.FrontFace.StencilFunc=D3D11_COMPARISON_EQUAL;
        test.BackFace=test.FrontFace;HR(d->CreateDepthStencilState(&test,&read));
        D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;
        r.DepthClipEnable=r.ScissorEnable=r.MultisampleEnable=TRUE;
        HR(d->CreateRasterizerState(&r,&rs));
        r.ScissorEnable=r.MultisampleEnable=FALSE;HR(d->CreateRasterizerState(&r,&stock));
        D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.ArraySize=t.MipLevels=1;
        t.SampleDesc={8,UINT_MAX};t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&t,nullptr,&surface));
        HR(d->CreateRenderTargetView(surface.Get(),nullptr,&rtv));HR(d->CreateShaderResourceView(surface.Get(),nullptr,&inputs[0]));
        t.SampleDesc={1,0};HR(d->CreateTexture2D(&t,nullptr,&resolved));
        HR(d->CreateShaderResourceView(resolved.Get(),nullptr,&inputs[1]));
        t.SampleDesc={8,UINT_MAX};t.Format=DXGI_FORMAT_R24G8_TYPELESS;
        t.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;HR(d->CreateTexture2D(&t,nullptr,&depth));
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DMS;
        dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;HR(d->CreateDepthStencilView(depth.Get(),&dv,&z));
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DMS;
        sv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;HR(d->CreateShaderResourceView(depth.Get(),&sv,&inputs[2]));
        sv.Format=DXGI_FORMAT_X24_TYPELESS_G8_UINT;HR(d->CreateShaderResourceView(depth.Get(),&sv,&inputs[3]));
        t.SampleDesc={1,0};t.Width=w*17;t.Format=DXGI_FORMAT_R32_UINT;t.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        HR(d->CreateTexture2D(&t,nullptr,&output));HR(d->CreateUnorderedAccessView(output.Get(),nullptr,&uav));
        t.BindFlags=0;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        HR(d->CreateTexture2D(&t,nullptr,&readback));
        return true;
    }
    bool Item(UINT i,UINT variant,bool base=false) {
        const float delta=float((i+variant)%7)*.021f;
        FLOAT camera[152]{},world[16]{},tint[]={.075f+delta,.82f-.075f*float(i%8),.19f+.16f*float(i%5),.22f+.14f*float(i%4)};
        camera[0]=camera[5]=camera[10]=camera[32]=camera[37]=camera[42]=camera[47]=1;
        camera[3]=base?0.f:float(i%4)*.012f;
        world[0]=world[5]=world[10]=1;
        world[3]=base?0.f:-.65f+float((i*13+variant)%19)*.07f;
        world[7]=base?0.f:-.64f+float((i*5+variant)%21)*.06f;
        if(!base && variant==3) {
            world[3]=-.23f+float(i%7)*.07f;
            world[7]=-.48f+float(i%8)*.025f;
        }
        const void* src[]={camera,world,tint};
        for(UINT j=0;j<3;++j)dc->UpdateSubresource(cb[j].Get(),0,nullptr,src[j],0,0);
        const bool compact=!base && variant==3;
        const float x=base?.64f:compact?.045f:.41f-delta,y=base?.79f:compact?.009f:.35f+delta,zvalue=base?.32f:.5f;
        const float points[]={-x,y,zvalue,x,y-(compact?0.f:.1f),zvalue,-x,-y+(compact?0.f:.2f),zvalue,x,-y,zvalue};
        D3D11_MAPPED_SUBRESOURCE map{};HR(dc->Map(vb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map));
        const UINT offset=i%2?48:0,stride=12;
        std::memcpy(static_cast<BYTE*>(map.pData)+offset,points,sizeof(points));dc->Unmap(vb.Get(),0);
        dc->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);
        return true;
    }
    bool Begin(bool stencil) {
        dc->ClearState();const float back[]={.06f,.02f,.33f,.7f};
        dc->ClearRenderTargetView(rtv.Get(),back);
        dc->ClearDepthStencilView(z.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,.875f,3);
        dc->OMSetRenderTargets(1,rtv.GetAddressOf(),z.Get());dc->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);dc->IASetInputLayout(layout.Get());
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        for(UINT i=0;i<2;++i)dc->VSSetConstantBuffers(i,1,cb[i].GetAddressOf());
        dc->PSSetConstantBuffers(2,1,cb[2].GetAddressOf());
        dc->CSSetShader(probe.Get(),nullptr,0);
        D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};D3D11_RECT sc{3,7,LONG(w-2),LONG(h-3)};
        dc->RSSetViewports(1,&vp);dc->RSSetScissorRects(1,&sc);dc->RSSetState(stencil?rs.Get():stock.Get());
        dc->OMSetDepthStencilState(mark.Get(),7);CHECK(Item(0,0,true));dc->Draw(4,0);
        dc->OMSetDepthStencilState(stencil?read.Get():none.Get(),7);return true;
    }
    bool Snapshot(std::vector<UINT>& out) {
        dc->ClearState();dc->ResolveSubresource(resolved.Get(),0,surface.Get(),0,DXGI_FORMAT_R8G8B8A8_UNORM);
        dc->CSSetShader(probe.Get(),nullptr,0);
        for(UINT i=0;i<4;++i)dc->CSSetShaderResources(i,1,inputs[i].GetAddressOf());
        dc->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);dc->Dispatch((w+7)/8,(h+7)/8,1);
        dc->ClearState();dc->CopyResource(readback.Get(),output.Get());
        D3D11_MAPPED_SUBRESOURCE data{};HR(dc->Map(readback.Get(),0,D3D11_MAP_READ,0,&data));
        out.resize(w*h*17);
        for(UINT y=0;y<h;++y)std::memcpy(out.data()+y*w*17,static_cast<const BYTE*>(data.pData)+data.RowPitch*y,w*17*4);
        dc->Unmap(readback.Get(),0);return true;
    }
    bool Preserved(bool stencil,ID3D11PixelShader* expected=nullptr) {
        ComPtr<ID3D11ComputeShader> cs;ComPtr<ID3D11PixelShader> pixel;Buffer b;
        ComPtr<ID3D11RenderTargetView> target;ComPtr<ID3D11DepthStencilView> depthView;
        ComPtr<ID3D11DepthStencilState> test;UINT ref=0;
        dc->CSGetShader(&cs,nullptr,nullptr);dc->PSGetShader(&pixel,nullptr,nullptr);
        dc->VSGetConstantBuffers(1,1,&b);dc->OMGetRenderTargets(1,&target,&depthView);dc->OMGetDepthStencilState(&test,&ref);
        CHECK(cs.Get()==probe.Get() && pixel.Get()==(expected?expected:ps.Get()) && b.Get()==cb[1].Get());
        CHECK(target.Get()==rtv.Get() && depthView.Get()==z.Get() && ref==7 && test.Get()==(stencil?read.Get():none.Get()));
        return true;
    }
    bool Same(const std::vector<UINT>& a,const std::vector<UINT>& b,const std::vector<UINT>* baseline=nullptr) {
        UINT colourError=0,depthError=0,resolveError=0,mixed=0,cnt3=0,cnt7=0,maxRgb=0,alpha=0;
        UINT samples=0,pixels=0,unproven=0;
        const auto maximum=[](UINT x,UINT y) {
            UINT result=0;
            for(UINT shift=0;shift<24;shift+=8) {
                const UINT l=(x>>shift)&255,r=(y>>shift)&255;
                const UINT difference=l>r?l-r:r-l;
                if(difference>result)result=difference;
            }
            return result;
        };
        for(UINT i=0;i<a.size();++i) {
            const UINT j=i%17;
            if(j>=8 && j<16){depthError+=a[i]!=b[i];cnt3+=(b[i]>>24)==3;cnt7+=(b[i]>>24)==7;continue;}
            if(j && j<8)mixed+=b[i]!=b[i-1];
            const bool changed=baseline && (maximum((*baseline)[i],b[i])>1 || ((*baseline)[i]>>24)!=(b[i]>>24));
            if(changed){if(j==16)++pixels;else ++samples;}
            if(a[i]==b[i])continue;
            if(j==16)++resolveError;else ++colourError;
            alpha+=(a[i]>>24)!=(b[i]>>24);
            if(!changed || (baseline && (*baseline)[i]==a[i]))++unproven;
            const UINT delta=maximum(a[i],b[i]);
            if(delta>maxRgb)maxRgb=delta;
        }
        std::printf("sample differences=%u/%u D24S8=%u resolve=%u/%u maxRGB=%u alpha=%u missing/extra=%u stencil=%u/%u mixed=%u\n",
                    colourError,samples,depthError,resolveError,pixels,maxRgb,alpha,unproven,cnt3,cnt7,mixed);
        return !unproven && !depthError && !alpha && maxRgb<=1 && colourError<=samples/16 &&
               resolveError<=pixels/16 && cnt3 && cnt7 && mixed;
    }
    bool Marker(UINT i,UINT variant,bool line) {
        CHECK(Item(i,variant));
        if(line) {
            dc->IASetInputLayout(layout.Get());dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
            return true;
        }
        std::vector<UINT> texture(128*128);
        for(UINT j=0;j<texture.size();++j)texture[j]=0xC0000000u|((j*13+i*51+variant*3)&0xFFFFFFu);
        dc->UpdateSubresource(iconTexture.Get(),0,nullptr,texture.data(),128*4,0);
        dc->PSSetShaderResources(0,1,iconView.GetAddressOf());dc->PSSetSamplers(0,1,filter.GetAddressOf());
        dc->VSSetShader(iconVS.Get(),nullptr,0);dc->PSSetShader(iconPS.Get(),nullptr,0);dc->IASetInputLayout(iconIA.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        const float shift=.017f*float(i%7);
        const float pts[]={-.15f,.18f,.4f,0,0, .16f,.19f,.4f,1,0, -.15f,-.12f,.4f,0,1, .16f+shift,-.12f,.4f,1,1};
        D3D11_MAPPED_SUBRESOURCE map{};HR(dc->Map(vb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map));
        std::memcpy(map.pData,pts,sizeof(pts));dc->Unmap(vb.Get(),0);
        const UINT stride=20,offset=0;dc->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);return true;
    }
    bool Transport(const BatchEvidence& e) {
        // This is a proof of GPU work submissions, not an assumption that
        // all dispatches have a nonzero thread-group count.
        if(!e.plans)return !e.lists && !e.indirect && !e.bridge11 && !e.bridge12 && !e.returned;
        const UINT bytes=e.letters?64*1536+e.letters*28:e.captured*1536;
        CHECK(e.plans==1 && e.streamTiles==(bytes+65535)/65536);
        CHECK(e.lists<=e.tiles && e.bridge11==e.lists && e.bridge12==2*e.lists);
        CHECK(e.indirect==(e.radar?e.captured:1u)*e.lists);
        if(e.published)CHECK(e.returned==e.lists && e.lists==e.tiles);
        return true;
    }
    bool Radar(Material& m,bool stencil) {
        BatchEvidence e{};
        static UINT guard=0,revoke=0;
        const Permit grant{[](UINT64) noexcept {return !revoke || ++guard<revoke;},9};
        for(UINT test=0;test<6;++test) {
            const bool marker=test!=1 && test!=3;
            const UINT count=test==4?130u:30u;
            guard=revoke=0;CHECK(Begin(stencil));
            std::vector<UINT> baseline;CHECK(Snapshot(baseline) && Begin(stencil));
            if(!test) {
                CHECK(Marker(0,0,true));
                CHECK(!batch.Capture(dc.Get(),m.code,grant,e,Part::Line) && !batch.Pending());
                CHECK(Begin(stencil));
            }
            for(UINT i=0;i<count;++i) {
                const auto kind=!marker?Part::Panel:i%2?Part::Line:Part::Icon;
                if(marker)CHECK(Marker(i/2,test,bool(i%2)));else CHECK(Item(i,test));
                const auto& p=kind==Part::Icon?m.icon:m.code;
                if(!batch.Capture(dc.Get(),p,grant,e,kind)) {
                    std::printf("capture radar error %s hresult %08lx\n",e.error?e.error:"unknown",e.hr);return false;
                }
            }
            if(test==5)revoke=5;
            batch.Flush(true,e,true);
            CHECK(Transport(e));
            std::printf("radar=%u test=%u captured=%u proof=%u approved=%u published=%u indirect=%u stock=%u "
                        "sampleErrors=%u pixelErrors=%u result=%s\n",marker,test,e.captured,e.proof,e.approved,
                        e.published,e.indirect,e.reference,e.sampleErrors,e.pixelErrors,e.error?e.error:"ok");
            CHECK(Preserved(stencil));
            std::vector<UINT> result,original;CHECK(Snapshot(result));CHECK(Begin(stencil));
            for(UINT i=0;i<count;++i) {
                if(marker)CHECK(Marker(i/2,test,bool(i%2)));else CHECK(Item(i,test));
                dc->Draw(marker && i%2?2:4,0);
            }
            CHECK(Snapshot(original) && Same(result,original,marker?&baseline:nullptr));
            CHECK(e.Matches());
            CHECK(e.radar==marker && e.captured==count && !batch.Pending());
            if(test<=1)CHECK(e.proof && e.approved && e.reference==count && e.proofDraws>=count &&
                             e.proofDraws<3*count && e.proofCells>0 && e.proofCells<=e.proofFull);
            else if(test<5)CHECK(!e.proof && e.published && !e.reference && e.indirect==(marker?count:1)*3);
            else CHECK(e.returned==1 && e.replayed && e.reference==count && !e.published);
            if(test==5) {
                CHECK(e.countedInputs==130 && e.countedDraws>=130 && e.countedDraws<390 && !e.uncertain);
                std::printf("radar ordered inputs=%u active draws=%u grid=%u/%u\n",e.countedInputs,e.countedDraws,e.dirty,e.full);
            }
        }
        CHECK(batch.Reset());return true;
    }
    void Upload(UINT page) {
        std::vector<BYTE> bitmap(side*side);
        for(UINT y=0;y<side;++y)for(UINT x=0;x<side;++x) {
            const UINT ink=(x+5*page)%29,stroke=y%31;
            bitmap[y*side+x]=(ink>5 && ink<19 && stroke>3 && stroke<26)?241:
                              (stroke==7 || ink==24)?113:18;
        }
        dc->UpdateSubresource(paper.Get(),0,nullptr,bitmap.data(),side,0);
    }
    bool Label(UINT i,UINT mode,UINT& n) {
        CHECK(Item(i,4));
        struct Character {float x,y,z,u,v;short box[4];};
        static_assert(sizeof(Character)==28);
        const UINT count=1+(i*5+3)%14;n=6*count;
        std::vector<Character> values(n);
        for(UINT j=0;j<count;++j) {
            const short u=short(8+32*(j%7)),v=short(8+(i%6)*32);
            const float x=-.6f+.087f*float(j);
            constexpr unsigned corners[]={0,1,2,1,3,2};
            for(UINT k=0;k<6;++k) {
                const auto id=corners[k];
                values[j*6+k]={x+((id&1)?.083f:0.f),(id&2)?-.083f:.078f,.5f,
                    float(u)+((id&1)?22.f:0.f),float(v)+((id&2)?24.f:0.f),
                    {u,v,short(u+22),short(v+24)}};
            }
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};HR(dc->Map(textBuffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
        const UINT offset=i%2?28:0,stride=28;
        std::memcpy(static_cast<BYTE*>(mapped.pData)+offset,values.data(),n*stride);dc->Unmap(textBuffer.Get(),0);
        const float constants[]={.7f,.15f+.1f*float(i%8),.3f,.92f, .08f,.01f,.12f,.6f,1.25f,0,0,0};
        dc->UpdateSubresource(appearance.Get(),0,nullptr,constants,0,0);
        dc->VSSetConstantBuffers(2,1,appearance.GetAddressOf());dc->PSSetConstantBuffers(2,1,appearance.GetAddressOf());
        dc->PSSetShaderResources(0,1,textView.GetAddressOf());dc->PSSetSamplers(0,1,filter.GetAddressOf());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->IASetInputLayout(textLayout[mode].Get());dc->VSSetShader(textVS[mode].Get(),nullptr,0);
        dc->PSSetShader(textPS[mode].Get(),nullptr,0);dc->IASetVertexBuffers(0,1,textBuffer.GetAddressOf(),&stride,&offset);
        dc->OMSetBlendState(textBlend.Get(),nullptr,UINT_MAX);
        return true;
    }
    bool Letters(Material& m,bool stencil) {
        BatchEvidence e{};
        static UINT guard=0,revoke=0;
        const Permit grant{[](UINT64) noexcept {return !revoke || ++guard<revoke;},9};
        for(UINT test=0;test<7;++test) {
            const bool text=test!=1 && test!=4;
            const UINT mode=test==2 || test==5?1u:0u;
            const UINT count=text?12u:31u;
            const auto part=!text?Part::Panel:mode?Part::Text:Part::Outline;
            const auto& code=text?m.font[mode]:m.code;
            UINT n=0,submitted=0;
            guard=revoke=0;CHECK(Begin(stencil));
            std::vector<UINT> baseline;CHECK(Snapshot(baseline) && Begin(stencil));
            if(!test) {
                Upload(0);
                CHECK(Label(0,0,n));
                CHECK(!batch.Capture(dc.Get(),code,grant,e,part,n,1) && !batch.Pending());
                CHECK(!batch.Capture(dc.Get(),code,grant,e,part,n-1,2) && !batch.Pending());
                CHECK(!batch.Capture(dc.Get(),code,grant,e,part,500000,2) && !batch.Pending());
                dc->VSSetConstantBuffers(2,1,cb[2].GetAddressOf());
                CHECK(!batch.Capture(dc.Get(),code,grant,e,part,n,2) && !batch.Pending());
            }
            const UINT64 epoch=test<5?2:4;
            for(UINT i=0;i<count;++i) {
                if(text){CHECK(Label(i,mode,n));submitted+=n;}else {CHECK(Item(i,test));n=0;}
                if(!batch.Capture(dc.Get(),code,grant,e,part,n,text?epoch:0)) {
                    std::printf("glyph capture failed %s hr=%08lx at %u\n",e.error?e.error:"unknown",e.hr,i);
                    return false;
                }
            }
            if(test==3) {
                Upload(1);CHECK(Label(0,mode,n));
                CHECK(!batch.Capture(dc.Get(),code,grant,e,part,n,4) && e.hr==S_FALSE && batch.Pending()==count);
            }
            if(test==6)revoke=5;
            batch.Flush(true,e,true);
            CHECK(Transport(e));
            std::printf("glyph=%u test=%u count=%u vertices=%u pageCopies=%u proof=%u approved=%u published=%u "
                        "errors=%u/%u outside=%u alpha=%u result=%s\n",e.family,test,e.captured,e.letters,
                        e.copies,e.proof,e.approved,e.published,e.sampleErrors,e.pixelErrors,e.outside,e.alpha,e.error?e.error:"ok");
            CHECK(Preserved(stencil,text?textPS[mode].Get():nullptr));
            std::vector<UINT> result,original;CHECK(Snapshot(result));CHECK(Begin(stencil));
            if(text)Upload(test<5?0:1);
            for(UINT i=0;i<count;++i) {
                if(text){CHECK(Label(i,mode,n));dc->Draw(n,0);}
                else {CHECK(Item(i,test));dc->Draw(4,0);}
            }
            CHECK(Snapshot(original) && Same(result,original,text?&baseline:nullptr));
            CHECK(e.letters==submitted && e.copies==UINT(test==0 || test==5));
            CHECK(e.Matches() && e.family==Family(part) && e.captured==count && !batch.Pending());
            if(test<=2)CHECK(e.proof && e.approved && e.reference==count && e.proofDraws>=count);
            else if(test<6)CHECK(!e.proof && e.published && !e.reference && e.indirect==3);
            else CHECK(e.returned==1 && e.replayed && e.reference==count && !e.published);
            if(test==3)Upload(1);
        }
        CHECK(batch.Reset());return true;
    }
    bool Test(Material& m,bool stencil) {
        BatchEvidence e{};
        CHECK(Begin(stencil) && Item(0,0));dc->OMSetDepthStencilState(mark.Get(),7);
        CHECK(!batch.Capture(dc.Get(),m.code,{},e) && !batch.Pending());
        D3D11_DEPTH_STENCIL_DESC stable{};mark->GetDesc(&stable);
        stable.DepthEnable=FALSE;stable.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
        ComPtr<ID3D11DepthStencilState> stencilWrites;
        HR(d->CreateDepthStencilState(&stable,&stencilWrites));
        dc->OMSetDepthStencilState(stencilWrites.Get(),7);
        CHECK(!batch.Capture(dc.Get(),m.code,{},e) && !batch.Pending());
        dc->OMSetDepthStencilState(stencil?read.Get():none.Get(),7);
        for(UINT trial=0;trial<6;++trial) {
            static UINT checks=0,expire=0;
            checks=expire=0;
            const Permit permit{[](UINT64) noexcept {return !expire || ++checks<expire;},5};
            const Pair code=trial==0?Pair{m.code.vs,Data(m.wrong.Get())}:m.code;
            CHECK(Begin(stencil));const UINT count=trial==3?303u:23u;
            for(UINT i=0;i<count;++i) {
                CHECK(Item(i,trial));
                if(!batch.Capture(dc.Get(),code,permit,e)) {
                    std::printf("capture failed %s hr=%08lx at %u\n",e.error?e.error:"unknown",e.hr,i);
                    return false;
                }
            }
            CHECK(!batch.CanRetire(dc.Get()) && !batch.TryRetire(dc.Get()) && !batch.Reset());
            if(trial==4)expire=5; // one returned band, a second issued
            if(trial==5)expire=1; // no list submitted
            batch.Flush(true,e,true);
            CHECK(Transport(e));
            std::printf("HUD trial=%u strips=%u proof=%u approved=%u published=%u ref=%u execute=%u bands=%u "
                        "changed=%u error=%u/%u reason=%s hr=%08lx\n",
                        trial,e.captured,e.proof,e.approved,e.published,e.reference,e.indirect,e.returned,e.changed,
                        e.sampleErrors,e.pixelErrors,e.error?e.error:"ok",e.hr);
            std::printf("plan proof=%u cells=%u/%u measured=%u/%u region=%u/%u broad=%u\n",e.proofDraws,e.proofCells,
                        e.proofFull,e.countedDraws,e.countedInputs,e.dirty,e.full,e.uncertain);
            if(e.proof)CHECK(e.proofDraws>=count && e.proofDraws<3*count && e.proofCells<=e.proofFull);
            if(e.countedInputs)CHECK(e.countedDraws>=e.countedInputs && e.countedDraws<3*e.countedInputs);
            CHECK(Preserved(stencil));std::vector<UINT> result,original;
            CHECK(Snapshot(result) && Begin(stencil));
            for(UINT i=0;i<count;++i){CHECK(Item(i,trial));dc->Draw(4,0);}
            CHECK(Snapshot(original) && Same(result,original));
            CHECK(!batch.Pending() && e.captured==count && e.readOnlyStencil==stencil);
            CHECK(batch.CanRetire(dc.Get()) && !batch.CanRetire(nullptr));
            if(trial==0)CHECK(e.proof && e.sampleErrors && !e.published && e.reference==count && batch.Reset());
            if(trial==1)CHECK(e.proof && e.approved && e.reference==count && !e.published);
            if(trial==2 || trial==3)CHECK(e.published && !e.reference && e.returned==3 && e.indirect==3);
            if(trial==4)CHECK(e.countedInputs==303 && e.countedDraws==303 &&
                                e.dirty && e.dirty<e.full/2 && !e.uncertain);
            if(trial==4)CHECK(e.replayed && !e.published && e.reference==count && e.lists==2 && e.returned==1);
            if(trial==5)CHECK(!e.replayed && !e.published && e.reference==count && !e.lists);
        }
        ComPtr<ID3D11DeviceContext> deferred;
        HR(d->CreateDeferredContext(0,&deferred));
        CHECK(!batch.CanRetire(deferred.Get()) && batch.CanRetire(dc.Get()));
        CHECK(!batch.TryRetire(deferred.Get()));
        if(!batch.TryRetire(dc.Get())) {
            std::vector<UINT> drain;CHECK(Snapshot(drain));
            CHECK(batch.TryRetire(dc.Get()));
        }
        CHECK(batch.Reset());return true;
    }
};
template<class M,class I> bool Validate(I* queue) {
    CHECK(queue && !queue->GetNumMessagesDiscardedByMessageCountLimit());
    unsigned issues=0;
    for(UINT64 i=0;i<queue->GetNumStoredMessages();++i) {
        SIZE_T size=0;HR(queue->GetMessage(i,nullptr,&size));
        std::vector<BYTE> data(size);auto* m=reinterpret_cast<M*>(data.data());
        HR(queue->GetMessage(i,m,&size));
        if(unsigned(m->Severity)>unsigned(D3D12_MESSAGE_SEVERITY_WARNING))continue;
        if(++issues<=8)std::printf("validation %u %s\n",unsigned(m->ID),m->pDescription);
    }
    std::printf("validation warnings/errors=%u\n",issues);
    return !issues;
}
bool Verdict() {
    BatchEvidence ok{};
    ok.changed=1600;ok.affected=160;ok.roundedSamples=100;ok.roundedPixels=10;ok.peakRGB=1;
    CHECK(ok.Matches());
    auto bad=ok;bad.peakRGB=2;CHECK(!bad.Matches());
    bad=ok;++bad.roundedSamples;CHECK(!bad.Matches());
    bad=ok;++bad.roundedPixels;CHECK(!bad.Matches());
    bad=ok;bad.alpha=1;CHECK(!bad.Matches());
    bad=ok;bad.outside=1;CHECK(!bad.Matches());
    bad=ok;bad.sampleErrors=1;CHECK(!bad.Matches());
    bad=ok;bad.pixelErrors=1;CHECK(!bad.Matches());
    return true;
}
bool Run(const wchar_t* path,bool debug) {
    CHECK(Verdict());
    if(debug) {
        const auto get=crew::dx12::Entry<decltype(&D3D12GetDebugInterface)>(crew::post12::Runtime12(),"D3D12GetDebugInterface");
        ComPtr<ID3D12Debug> d;CHECK(get);HR(get(IID_PPV_ARGS(&d)));d->EnableDebugLayer();
    }
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
    HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,debug?D3D11_CREATE_DEVICE_DEBUG:0,levels,2,
                         D3D11_SDK_VERSION,&device,nullptr,&dc));
    ComPtr<ID3D11InfoQueue> old;ComPtr<ID3D12InfoQueue> native;
    if(debug) {
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;ComPtr<ID3D12Device> d;
        HR(device.As(&old));HR(device.As(&dxgi));HR(dxgi->GetAdapter(&adapter));
        const auto create=crew::dx12::Entry<decltype(&D3D12CreateDevice)>(crew::post12::Runtime12(),"D3D12CreateDevice");
        CHECK(create);HR(create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&d)));HR(d.As(&native));
    }
    Material material;CHECK(material.Load(path));
    Scene scene;
    CHECK(scene.Init(device.Get(),dc.Get(),material));
    const bool ok=scene.Test(material,false) && scene.Test(material,true) &&
                  scene.Radar(material,false) && scene.Radar(material,true) &&
                  scene.Letters(material,false) && scene.Letters(material,true);
    dc->ClearState();dc->Flush();
    if(debug) {
        const bool a=Validate<D3D11_MESSAGE>(old.Get()),b=Validate<D3D12_MESSAGE>(native.Get());
        CHECK(a && b);
    }
    return ok;
}
} // namespace
int wmain(int argc,wchar_t** argv) {
    bool debug=false;const wchar_t* path=nullptr;
    for(int i=1;i<argc;++i) {
        if(!std::wcscmp(argv[i],L"--debug"))debug=true;
        else if(!std::wcscmp(argv[i],L"--native") && i+1<argc)path=argv[++i];
        else return 2;
    }
    return Run(path,debug)?0:1;
}
