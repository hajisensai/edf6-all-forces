// WARP only. --native <path to installed EDF.dll> adds the exact shipped
// material without redistributing the image or executing its entry point.
#include "gpufx/gpufx_ui12_ms.h"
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
#define CHECK(expr) do {if(!(expr)){std::printf("UI12 MS failed line %d: %s\n",__LINE__,#expr);return false;}} while(0)
#define HR(expr) do {const auto hr_=(expr);if(FAILED(hr_)){std::printf("UI12 MS %08lx line %d: %s\n",hr_,__LINE__,#expr);return false;}}while(0)
constexpr char shader[]=R"(
cbuffer Camera:register(b0){float4 camera[36];}
cbuffer Object:register(b1){float4 object[3];}
cbuffer Color:register(b2){float4 tint;}
Texture2D<float4> src:register(t0);SamplerState filter0:register(s0);
struct P{float4 p:SV_Position;float2 uv:TEXCOORD;};
P vertex(float3 p:POSITION,float2 uv:TEXCOORD){
 P v;v.p=float4(p.x*camera[0].x+object[0].w,p.y,p.z,1);
 v.uv=float2(uv.x+camera[35].w,uv.y*object[2].z);return v;
}
float4 pixel(P v):SV_Target {return src.Sample(filter0,v.uv)*tint;}
float4 missing(P v,out uint mask:SV_Coverage):SV_Target {
 mask=127;return pixel(v);
})";
constexpr char readShader[]=R"(
Texture2DMS<float4,8> target:register(t0);
Texture2D<float4> resolved:register(t1);
RWTexture2D<uint> bits:register(u0);
uint pack(float4 c){uint4 p=uint4(round(c*255));return p.x|(p.y<<8)|(p.z<<16)|(p.w<<24);}
[numthreads(8,8,1)] void main(uint2 p:SV_DispatchThreadID){
 uint w,h,n;target.GetDimensions(w,h,n);
 if(any(p>=uint2(w,h)))return;
 uint2 q=uint2(9*p.x,p.y);
 [unroll]for(uint i=0;i<8;++i)bits[q+uint2(i,0)]=pack(target.Load(p,i));
 bits[q+uint2(8,0)]=pack(resolved.Load(int3(p,0)));
})";
using Blob=ComPtr<ID3DBlob>;
using Texture=ComPtr<ID3D11Texture2D>;
using Buffer=ComPtr<ID3D11Buffer>;
using View=ComPtr<ID3D11ShaderResourceView>;
bool Compile(const char* source,const char* entry,const char* profile,Blob& b) {
    HR(D3DCompile(source,std::strlen(source),"ui12 ms fixture",nullptr,nullptr,entry,profile,
                  D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&b,nullptr));
    return true;
}
Code Data(ID3DBlob* b) {return {b->GetBufferPointer(),UINT(b->GetBufferSize())};}
UINT Stamp(const BYTE* p,UINT n) {
    UINT h=2166136261u;for(UINT i=0;i<n;++i)h=(h^p[i])*16777619u;return h;
}
struct Material {
    HMODULE image=nullptr;
    Blob v,p,wrong;
    Pair code{};
    ~Material(){if(image)FreeLibrary(image);}
    bool Load(const wchar_t* path) {
        if(!path) {
            CHECK(Compile(shader,"vertex","vs_5_0",v) && Compile(shader,"pixel","ps_5_0",p) &&
                  Compile(shader,"missing","ps_5_0",wrong));
            code={Data(v.Get()),Data(p.Get())};return true;
        }
        image=LoadLibraryExW(path,nullptr,DONT_RESOLVE_DLL_REFERENCES);
        CHECK(image);
        const auto* bytes=reinterpret_cast<const BYTE*>(image);
        const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes);
        const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes+dos->e_lfanew);
        CHECK(nt->FileHeader.TimeDateStamp==0x678CCB46 && nt->OptionalHeader.SizeOfImage>0x1A7AC78);
        CHECK(Stamp(bytes+0x1A79D40,3896)==0x839C0D55 && Stamp(bytes+0x1A78940,1120)==0xA98615E9);
        code={{bytes+0x1A79D40,3896},{bytes+0x1A78940,1120}};
        return true;
    }
};
struct Fixture {
    UINT w=73,h=519;
    bool exported=false;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> ia;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> rs;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11ComputeShader> read;
    ComPtr<ID3D11UnorderedAccessView> output;
    ComPtr<ID3D11RenderTargetView> view;
    Buffer vb,cb[3];
    Texture dest,target,resolved,staging,values,source;
    View pixels,final,sampled;
    D3D11_RECT clip{};
    SampleCompositor renderer;
    SampleGeometry geometry{};
    bool Init(ID3D11Device* base,ID3D11DeviceContext* context,const Pair& pair,UINT height,bool asSrv,bool share) {
        exported=share;
        device=base;dc=context;h=height;
        const auto& v=pair.vs;const auto& p=pair.ps;
        HR(device->CreateVertexShader(v.data,v.bytes,nullptr,&vs));
        HR(device->CreatePixelShader(p.data,p.bytes,nullptr,&ps));
        const D3D11_INPUT_ELEMENT_DESC elements[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
        HR(device->CreateInputLayout(elements,2,v.data,v.bytes,&ia));
        Blob cs;CHECK(Compile(readShader,"main","cs_5_0",cs));
        HR(device->CreateComputeShader(cs->GetBufferPointer(),cs->GetBufferSize(),nullptr,&read));
        D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        b.Usage=D3D11_USAGE_DYNAMIC;b.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;b.ByteWidth=160;
        HR(device->CreateBuffer(&b,nullptr,&vb));
        b={};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        UINT sizes[]={608,64,16};
        for(UINT i=0;i<3;++i) {
            b.ByteWidth=sizes[i];HR(device->CreateBuffer(&b,nullptr,&cb[i]));
        }
        D3D11_SAMPLER_DESC s{};s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        s.ComparisonFunc=D3D11_COMPARISON_NEVER;s.MaxAnisotropy=1;s.MaxLOD=FLT_MAX;s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        HR(device->CreateSamplerState(&s,&sampler));
        D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;
        r.DepthClipEnable=r.MultisampleEnable=TRUE;r.ScissorEnable=asSrv;
        HR(device->CreateRasterizerState(&r,&rs));
        D3D11_BLEND_DESC mix{};auto& m=mix.RenderTarget[0];
        m.BlendEnable=TRUE;m.SrcBlend=D3D11_BLEND_SRC_ALPHA;m.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
        m.SrcBlendAlpha=D3D11_BLEND_ONE;m.DestBlendAlpha=D3D11_BLEND_ZERO;
        m.BlendOp=m.BlendOpAlpha=D3D11_BLEND_OP_ADD;m.RenderTargetWriteMask=15;
        HR(device->CreateBlendState(&mix,&blend));
        D3D11_TEXTURE2D_DESC t{};
        t.Width=w;t.Height=h;t.ArraySize=t.MipLevels=1;t.Format=DXGI_FORMAT_R8G8B8A8_UNORM;t.SampleDesc={8,UINT_MAX};
        t.BindFlags=D3D11_BIND_RENDER_TARGET|(asSrv?D3D11_BIND_SHADER_RESOURCE:0);
        HR(device->CreateTexture2D(&t,nullptr,&dest));
        HR(device->CreateRenderTargetView(dest.Get(),nullptr,&view));
        t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        HR(device->CreateTexture2D(&t,nullptr,&target));HR(device->CreateShaderResourceView(target.Get(),nullptr,&pixels));
        t.SampleDesc={1,0};
        HR(device->CreateTexture2D(&t,nullptr,&resolved));HR(device->CreateShaderResourceView(resolved.Get(),nullptr,&final));
        t.Width=9*w;t.BindFlags=D3D11_BIND_UNORDERED_ACCESS;t.Format=DXGI_FORMAT_R32_UINT;
        HR(device->CreateTexture2D(&t,nullptr,&values));
        HR(device->CreateUnorderedAccessView(values.Get(),nullptr,&output));
        t.Usage=D3D11_USAGE_STAGING;t.BindFlags=0;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        HR(device->CreateTexture2D(&t,nullptr,&staging));
        t.Width=w;t.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;t.Usage=D3D11_USAGE_DEFAULT;t.CPUAccessFlags=0;
        t.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;t.MiscFlags=exported?crew::post12::kSharedFlags:0;
        HR(device->CreateTexture2D(&t,nullptr,&source));
        if(exported)CHECK(crew::post12::AttachShared(source.Get()));
        HR(device->CreateShaderResourceView(source.Get(),nullptr,&sampled));
        clip=asSrv?D3D11_RECT{0,0,LONG(w),LONG(h)}:D3D11_RECT{1,3,LONG(w-2),LONG(h-5)};
        return true;
    }
    bool Begin(UINT phase) {
        dc->ClearState();
        std::vector<UINT16> tex(std::size_t(w)*h*4);
        for(UINT i=0;i<w*h;++i) {
            tex[i*4]=UINT16(0x2C00u+(i*31+phase)%4096);
            tex[i*4+1]=UINT16(0x3000u+(i*5+phase*13)%3072);
            tex[i*4+2]=UINT16(0x3100u+(i*3+phase*19)%2000);tex[i*4+3]=0x3C00;
        }
        dc->UpdateSubresource(source.Get(),0,nullptr,tex.data(),w*8,0);
        FLOAT camera[152]{},model[16]{},tint[]={.95f,1,.85f+float(phase%5)*.02f,1};
        camera[0]=camera[5]=camera[10]=camera[32]=camera[37]=camera[42]=camera[47]=1;
        model[0]=model[5]=model[10]=1;model[3]=phase>=2?.002f:0;
        geometry.world[0]=geometry.world[5]=geometry.world[10]=geometry.world[15]=1;
        geometry.world[12]=model[3];
        dc->UpdateSubresource(cb[0].Get(),0,nullptr,camera,0,0);
        dc->UpdateSubresource(cb[1].Get(),0,nullptr,model,0,0);
        dc->UpdateSubresource(cb[2].Get(),0,nullptr,tint,0,0);
        const float d=phase>=2?.98f:1;
        const FullVertex points[]={{-d,d,.5f,0,0},{d,d,.5f,1,0},{-d,-d,.5f,0,1},{d,-d,.5f,1,1}};
        std::memcpy(geometry.points,points,sizeof(points));
        const UINT stride=20,offset=phase%2?80:0;
        D3D11_MAPPED_SUBRESOURCE map{};
        HR(dc->Map(vb.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map));
        std::memcpy(static_cast<BYTE*>(map.pData)+offset,points,sizeof(points));dc->Unmap(vb.Get(),0);
        dc->IASetInputLayout(ia.Get());dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        dc->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        dc->VSSetConstantBuffers(0,1,cb[0].GetAddressOf());dc->VSSetConstantBuffers(1,1,cb[1].GetAddressOf());
        dc->PSSetConstantBuffers(2,1,cb[2].GetAddressOf());
        dc->PSSetShaderResources(0,1,sampled.GetAddressOf());dc->PSSetSamplers(0,1,sampler.GetAddressOf());
        D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};
        dc->RSSetViewports(1,&vp);dc->RSSetState(rs.Get());dc->RSSetScissorRects(1,&clip);
        dc->OMSetRenderTargets(1,view.GetAddressOf(),nullptr);
        dc->CSSetShader(read.Get(),nullptr,0);dc->CSSetConstantBuffers(0,1,cb[2].GetAddressOf());
        const FLOAT clear[]={.9f,.02f,.3f,.6f};dc->ClearRenderTargetView(view.Get(),clear);
        return true;
    }
    bool State() {
        ComPtr<ID3D11RasterizerState> orig;dc->RSGetState(&orig);
        UINT n=1;D3D11_RECT box{};dc->RSGetScissorRects(&n,&box);
        CHECK(n==1 && orig.Get()==rs.Get() && !std::memcmp(&box,&clip,sizeof(box)));
        ComPtr<ID3D11PixelShader> pixel;dc->PSGetShader(&pixel,nullptr,nullptr);
        ComPtr<ID3D11ComputeShader> compute;dc->CSGetShader(&compute,nullptr,nullptr);
        View texture;dc->PSGetShaderResources(0,1,&texture);
        Buffer b;dc->CSGetConstantBuffers(0,1,&b);
        ComPtr<ID3D11RenderTargetView> render;dc->OMGetRenderTargets(1,&render,nullptr);
        CHECK(pixel.Get()==ps.Get() && texture.Get()==sampled.Get() && render.Get()==view.Get() &&
              compute.Get()==read.Get() && b.Get()==cb[2].Get());
        return true;
    }
    bool Read(std::vector<UINT>& out) {
        dc->ClearState();
        dc->CopyResource(target.Get(),dest.Get());
        dc->ResolveSubresource(resolved.Get(),0,target.Get(),0,DXGI_FORMAT_R8G8B8A8_UNORM);
        dc->CSSetShader(read.Get(),nullptr,0);
        ID3D11ShaderResourceView* srv[]={pixels.Get(),final.Get()};
        dc->CSSetShaderResources(0,2,srv);dc->CSSetUnorderedAccessViews(0,1,output.GetAddressOf(),nullptr);
        dc->Dispatch((w+7)/8,(h+7)/8,1);dc->ClearState();
        dc->CopyResource(staging.Get(),values.Get());
        D3D11_MAPPED_SUBRESOURCE map{};HR(dc->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
        out.resize(std::size_t(9)*w*h);
        for(UINT y=0;y<h;++y)std::memcpy(out.data()+9*w*y,static_cast<const BYTE*>(map.pData)+y*map.RowPitch,w*36);
        dc->Unmap(staging.Get(),0);
        return true;
    }
    bool Exercise(Material& material,bool batch) {
        const Pair code=material.code;
        SampleEvidence e{};
        CHECK(Begin(0));
        dc->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);
        CHECK(!renderer.Take(dc.Get(),code,geometry,true,e,{},batch) && !e.consumed && !e.issued && e.failure);
        dc->OMSetBlendState(nullptr,nullptr,127);
        CHECK(!renderer.Take(dc.Get(),code,geometry,true,e,{},batch) && !e.consumed && !e.issued && e.failure);
        dc->OMSetBlendState(nullptr,nullptr,UINT_MAX);
        auto slanted=geometry;slanted.points[0].x+=.02f;
        CHECK(!renderer.Take(dc.Get(),code,slanted,true,e,{},batch) && !e.issued && !e.consumed);
        slanted=geometry;slanted.world[1]=.0001f;
        CHECK(!renderer.Take(dc.Get(),code,slanted,true,e,{},batch) && !e.issued && !e.consumed);
        if(material.wrong) {
            const Pair bad{code.vs,Data(material.wrong.Get())};
            const bool ran=renderer.Take(dc.Get(),bad,geometry,true,e,{},batch);
            std::printf("lost sample negative proof=%u changed=%u mismatched=%u reason=%s hr=%08lx\n",
                        e.proof,e.changed,e.different,e.failure?e.failure:"none",e.hr);
            CHECK(ran && e.proof && e.consumed && !e.known && !e.committed && e.different && !e.Exact() && State());
            CHECK(renderer.Reset());
        }
        UINT64 compared=0;UINT published=0;
        for(UINT phase=0;phase<6;++phase) {
            CHECK(Begin(phase));
            if(phase==4) {
                sampled.Reset();HR(device->CreateShaderResourceView(source.Get(),nullptr,&sampled));
                dc->PSSetShaderResources(0,1,sampled.GetAddressOf());
            }
            const bool ran=renderer.Take(dc.Get(),code,geometry,true,e,{},batch);
            std::printf("8x %ux%u phase=%u proof=%u native=%u changed=%u samples=%u pixels=%u diff=%u/%u "
                        "tiles=%u returned=%u reason=%s hr=%08lx\n",w,h,phase,e.proof,e.committed,e.changed,e.samples,
                        e.pixels,e.different,e.resolvedDifferent,e.issued,e.returned,e.failure?e.failure:"ok",e.hr);
            CHECK(ran && e.consumed && e.known && e.tiles==(h+255)/256 && e.issued==e.tiles &&
                  e.returned==e.tiles && e.packed==1 && State());
            CHECK(e.directSource==exported && e.sourceWidth==w && e.sourceHeight==h &&
                  e.sourceBytes==(exported?0:UINT64(w)*h*8));
            CHECK(e.batch==batch && e.lists==(batch?1u:e.tiles) && e.imports==e.lists && !e.overflow);
            if(batch && e.proof) {
                CHECK(e.maximum && e.exceptions<=e.maximum);
                if(phase==2)CHECK(e.exceptions>0);
                std::printf("one list exceptions=%u capacity=%u logicalBytes=%llu\n",e.exceptions,e.maximum,e.transferBytes);
            }
            if(phase==0 || phase==2) {
                CHECK(e.Exact() && !e.committed);
                CHECK(e.comparisons==(h==127?3u:2u));
                CHECK(e.proofStorage==(h!=127?0u:phase==0?1u:2u));
                CHECK(e.proofBytes==UINT64(w)*h*(e.proofStorage==2?72u:40u));
                CHECK(e.validated==(h==127?e.samples:0u));
                CHECK((e.mixed!=0)==(h==127 && phase==2));
                std::printf("storage=%u bytes=%llu comparisons=%u\n",e.proofStorage,e.proofBytes,e.comparisons);
            }
            if(e.proof)CHECK(e.Exact() && (phase==0 || phase==2 || phase==4));
            else {CHECK(e.committed && !e.comparisons && !e.samples);++published;}
            std::vector<UINT> ours,stock;
            CHECK(Read(ours));CHECK(Begin(phase));dc->Draw(4,0);CHECK(Read(stock));
            if(ours!=stock) {
                UINT different=0,resolves=0;
                for(UINT j=0;j<ours.size();++j)if(ours[j]!=stock[j]){if(j%9==8) {
                    if(resolves<16)std::printf("mismatch %u,%u %08x/%08x\n",j/9%w,j/(9*w),ours[j],stock[j]);
                    ++resolves;
                } else ++different;}
                std::printf("published sample mismatch=%u resolve=%u\n",different,resolves);return false;
            }
            compared+=UINT64(w)*h*8;
        }
        CHECK(published>=3 && Begin(5));
        const Permit expired{[](UINT64) noexcept {return false;},1};
        CHECK(!renderer.Take(dc.Get(),code,geometry,true,e,expired,batch));
        CHECK(e.hr==E_ABORT && !e.issued && !e.consumed && State());
        // Invalidate the session after a partial opaque copy, or after
        // submission of the single batch. The caller must have exactly
        // one unmodified original draw left and all its states restored.
        static UINT checks=0;checks=0;
        const bool partial=!batch && h>256;
        const Permit revoke{[](UINT64 stamp) noexcept {return ++checks<stamp;},partial?6u:4u};
        CHECK(!renderer.Take(dc.Get(),code,geometry,true,e,revoke,batch));
        CHECK(e.hr==E_ABORT && e.issued && !e.consumed && !e.committed && State());
        CHECK(e.imports==(partial?1u:0u));
        dc->Draw(4,0);
        std::vector<UINT> recovered,original;
        CHECK(Read(recovered) && Begin(5));dc->Draw(4,0);
        CHECK(Read(original) && recovered==original);
        ComPtr<ID3D11DeviceContext> deferred;
        HR(device->CreateDeferredContext(0,&deferred));
        CHECK(!renderer.CanRetire(deferred.Get()) && !renderer.CanRetire(nullptr));
        CHECK(!renderer.TryRetire(deferred.Get()));
        if(!renderer.TryRetire(dc.Get())) {
            CHECK(Read(original) && renderer.TryRetire(dc.Get()));
        }
        CHECK(renderer.CanRetire(dc.Get()) && renderer.Reset());
        std::printf("published=%u compared=%llu and resolved=%llu all exact\n",published,compared,compared/8);
        return true;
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
bool Run(const wchar_t* path,bool debug) {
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
    for(unsigned i=0;i<4;++i) {
        Fixture f;
        CHECK(f.Init(device.Get(),dc.Get(),material.code,(i&1)?127:519,!(i&1),i<2));
        CHECK(f.Exercise(material,false));
        CHECK(f.Exercise(material,true));
    }
    dc->ClearState();dc->Flush();
    if(debug) {
        const bool a=Validate<D3D11_MESSAGE>(old.Get()),b=Validate<D3D12_MESSAGE>(native.Get());
        CHECK(a && b);
    }
    return true;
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
