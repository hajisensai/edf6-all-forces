// Isolated 20x16 WARP fixture. No window, hook or game process.
// Only --replay accepts verified local shader pairs via an anonymous pipe.
// Compare every channel of each sample before resolve and the final pixels.
#define NOMINMAX
#include "picture_ui_logic.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <fcntl.h>
#include <io.h>

namespace {
using namespace crew::picture::ui;
using Microsoft::WRL::ComPtr;
unsigned checks=0;
void Check(bool value,const char* reason) {
    if(!value) {std::printf("failed: %s\n",reason);std::exit(1);}
    ++checks;
}
void Result(HRESULT hr,const char* op) {
    if(FAILED(hr)){std::printf("failed: %s hr=%08lX\n",op,hr);std::exit(1);}
}
#define REQUIRE(expr) Result((expr),#expr)

void Decisions() {
    constexpr Evidence normal{true,true};
    for(auto path:{Path::Single,Path::Dual,Path::Replay}) {
        auto source=normal;
        source.mirrorsAlpha=path==Path::Dual;
        source.frozenDraws=source.deterministic=source.sameCoverage=path==Path::Replay;
        Plan plan(path);
        Check(plan.Selected()==Path::Reject,"empty candidate");
        Check(plan.Append(straight,source) && plan.Append(glow,source),"source over then additive");
        Check(!plan.Append(straight,source) && !plan.Append(glow,source),"saturation before attenuation");
        Check(!Plan(path).Append(Blend{},source),"unresolved dynamic blend");
        for(auto bad:{&Evidence::readsScene,&Evidence::writesObject,&Evidence::depthOrStencil,
                      &Evidence::otherOutputs,&Evidence::coverageDependsOnAlpha}) {
            auto unsafe=source;
            unsafe.*bad=true;
            Check(!Plan(path).Append(straight,unsafe),"reject side effects");
        }
        for(auto needed:{&Evidence::known,&Evidence::isolated}) {
            auto unsafe=source;
            unsafe.*needed=false;
            Check(!Plan(path).Append(straight,unsafe),"unknown or mutable inputs");
        }
        auto blend=straight;
        blend.writeMask=7;
        Check(!Plan(path).Append(blend,source),"no proof for partial writes");
        blend=straight;blend.add=false;
        Check(!Plan(path).Append(blend,source),"subtract op");
        blend=straight;blend.src=static_cast<Factor>(D3D11_BLEND_DEST_COLOR);
        Check(!Plan(path).Append(blend,source),"destination dependence");
        Check(!Plan(path).Append(premultiplied,source),"unknown premultiplication");
    }
    Check(!Plan(Path::Single).Append(opaque,normal),"fractional replacement alpha");
    for(auto b:{panel,glyph,nativeGlow}) {
        Check(!Plan(Path::Single).Append(b,normal),"stock alpha is not layer coverage");
        Check(!Plan(Path::Dual).Append(b,normal),"stock shader has no proven second output");
    }
    auto replay=normal;
    replay.frozenDraws=replay.deterministic=replay.sameCoverage=true;
    for(auto required:{&Evidence::frozenDraws,&Evidence::deterministic,&Evidence::sameCoverage}) {
        auto unsafe=replay;
        unsafe.*required=false;
        Check(!Plan(Path::Replay).Append(glyph,unsafe),"no replay without frozen deterministic input and coverage");
    }
    Plan list(Path::Replay);
    Check(list.Append(panel,replay) && list.Append(glyph,replay),"single-output programs admit two passes");
    replay.depthOrStencil=true;
    Check(!list.Append(panel,replay) && list.Selected()==Path::Reject,"late depth or stencil use rejects entire list");
    Restrictions denied;
    constexpr unsigned radar=0x17FCF10;
    Check(denied.Observe(radar,0,true) && !denied.Observe(radar,0,true),"report the class once, including at tick zero");
    Check(denied.Blocked(59) && !denied.Blocked(60),"do not advance on picture frames");
    Check(!denied.Observe(radar,75,false) && denied.Blocked(134),"known class seen while on stock");
    const auto all=crew::picture::Modes::From(511);
    const auto limited=denied.Filter(all,130);
    Check(!limited.thread && !limited.app && !limited.ui && limited.camera && limited.record,"suppress all UI consumers");
    Check(denied.Filter(all,135).Bits()==511 && denied.Blocked(10),"resume only after 60 clean ticks");
    for(unsigned i=1;i<32;++i)Check(denied.Observe(i,160,true),"fixed storage");
    Check(!denied.Observe(32,160,true) && denied.Blocked(300),"overflow refuses the session");
}

void Lifetimes() {
    constexpr Window w{true,true,true};
    constexpr Target t{2,3,4,1280,720,28,8,0xffffffffu,5,6};
    constexpr Comparison samples{1280*720*8,19},resolved{1280*720,4};
    Cache c;
    Check(!c.CanCompose(t,40) && c.Begin(w,t,40,12,false,Path::Single)==Action::Stock,"no layer before first step");
    Check(c.Begin(w,t,41,13,true,Path::Single)==Action::Record,"new step");
    Check(c.Begin(w,t,42,14,true,Path::Single)==Action::Wait,"do not recycle a borrowed camera");
    Check(!c.Finish({12,true,true,true,samples,resolved}) && !c.Finish({13,true,false,true,samples,resolved}) &&
          !c.Finish({13,false,true,true,samples,resolved}) && !c.Finish({13,true,true,false,samples,resolved}) &&
          !c.CanReleaseObjects() && !c.CanCompose(t,41),"both consumers and output restoration required");
    Check(c.Finish({13,true,true,true,samples,resolved}) && c.CanReleaseObjects(),"release CPU objects after consumption");
    for(unsigned i=0;i<3;++i)
        Check(c.Begin(w,t,41,14+i,false,Path::Single)==Action::Reuse && c.CanCompose(t,41),"reuse after n=0");
    Check(c.CanCompose(t,42) && !c.CanCompose(t,43) && !c.CanCompose(t,40),"at most one step old");
    auto other=t;
    other.samples=1;other.quality=0;
    Check(!c.CanCompose(other,41),"single sample swap chain is not the HUD surface");
    other=t;++other.scene;
    Check(!c.CanCompose(other,41),"reused address in a later scene");
    other=t;++other.device;
    Check(!c.CanCompose(other,41),"new device");
    other=t;++other.view;
    Check(!c.CanCompose(other,41),"another split-screen player");
    other=t;++other.depth;
    Check(!c.CanCompose(other,41),"different depth owner");
    other=t;++other.colour;
    Check(!c.CanCompose(other,41),"new colour target");
    other=t;other.width=1920;other.height=1080;
    Check(!c.CanCompose(other,41) && c.Begin(w,other,41,17,false,Path::Single)==Action::Stock &&
          !c.CanCompose(t,41),"resize revokes the previous layer");
    Check(c.Begin(w,other,42,18,true,Path::Single)==Action::Record &&
          !c.Finish({18,true,true,true,samples,resolved}) && c.CanReleaseObjects() && !c.CanCompose(other,42),
          "failed private proof must not publish");
    for(auto altered:{&Comparison::alpha,&Comparison::outside,&Comparison::missing}) {
        auto wrong=samples;
        wrong.*altered=1;
        Check(!wrong.Matches(samples.tested),"identity and coverage remain exact");
    }
    for(const auto& bad:{ReplayCoverage{},ReplayCoverage{samples.tested,22,21,0},
                         ReplayCoverage{samples.tested,22,22,1},ReplayCoverage{samples.tested-1,22,22,0}}) {
        Check(c.Begin(w,t,42,23,true,Path::Replay)==Action::Record &&
              !c.Finish({23,true,true,true,samples,resolved,bad}),"unproved replay coverage");
    }
    Check(c.Begin(w,t,42,24,true,Path::Replay)==Action::Record &&
          c.Finish({24,true,true,true,samples,resolved,{samples.tested,22,22,0}}),"verified replay");
    Check(c.Begin(w,t,42,25,false,Path::Single)==Action::Stock,"cannot reinterpret a different layer encoding");
    Check(!Comparison{resolved.tested,0}.Matches(resolved.tested),"empty comparison");
    Check(!Comparison{samples.tested,1,2}.Matches(samples.tested),"excessive RGB error");
    for(auto blocked:{Window{},Window{true,false,true},Window{true,true,false},Window{true,true,true,true},
                      Window{true,true,true,false,true}}) {
        Check(c.Begin(blocked,t,43,19,true,Path::Single)==Action::Stock,"unowned live state");
    }
    Check(c.Begin(w,t,43,20,true,Path::Reject)==Action::Stock,"unsupported shader");
    other=t;other.format=29;
    Check(c.Begin(w,other,43,21,true,Path::Single)==Action::Stock,"unmeasured sRGB blend");
}

constexpr UINT width=20,height=16;
using Texture=ComPtr<ID3D11Texture2D>;
using PixelShader=ComPtr<ID3D11PixelShader>;
using Pixels=std::vector<unsigned char>;
struct Image {
    Texture texture;
    ComPtr<ID3D11RenderTargetView> output;
    ComPtr<ID3D11ShaderResourceView> input;
};
struct Paint {
    Blend blend;
    float rgba[4];
    D3D11_RECT rect;
    UINT mask=~0u;
};
constexpr char source[]=R"(
cbuffer Ink : register(b0) {float4 paint;}
struct Pair {float4 colour:SV_Target0;float4 residual:SV_Target1;};
float4 screen(uint id:SV_VertexID):SV_Position {
    return float4(id==1?3:-1,id==2?3:-1,0,1);
}
float4 solid():SV_Target {return paint;}
Pair capture() {
    Pair p;
    p.colour=paint;
    p.residual=paint;
    return p;
}
#if MULTI
Texture2DMS<float4,8> layer:register(t0);
Texture2DMS<float4,8> weight:register(t1);
#define READ(tex,xy,s) tex.Load(xy,s)
#else
Texture2D<float4> layer:register(t0);
Texture2D<float4> weight:register(t1);
#define READ(tex,xy,s) tex.Load(int3(xy,0))
#endif
float4 single(float4 pos:SV_Position,uint s:SV_SampleIndex):SV_Target {return READ(layer,int2(pos.xy),s);}
Pair dual(float4 pos:SV_Position,uint s:SV_SampleIndex) {
    Pair p;
    p.colour=READ(layer,int2(pos.xy),s);
    p.residual=READ(weight,int2(pos.xy),s);
    return p;
}
float4 unpack(float4 pos:SV_Position):SV_Target {
    uint2 at=uint2(pos.xy);
    return READ(layer,int2(at.x>>3,at.y),at.x&7);
}
)";
ComPtr<ID3DBlob> Compile(bool ms,const char* name,const char* profile="ps_5_0") {
    const D3D_SHADER_MACRO defs[]={{"MULTI",ms?"1":"0"},{nullptr,nullptr}};
    ComPtr<ID3DBlob> code,errors;
    const auto hr=D3DCompile(source,sizeof(source)-1,"UI comparison",defs,nullptr,name,profile,
                             D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&code,&errors);
    if(errors)std::fputs(static_cast<const char*>(errors->GetBufferPointer()),stderr);
    Result(hr,name);
    return code;
}

static_assert(unsigned(Factor::Zero)==D3D11_BLEND_ZERO && unsigned(Factor::One)==D3D11_BLEND_ONE &&
              unsigned(Factor::Alpha)==D3D11_BLEND_SRC_ALPHA && unsigned(Factor::Inverse)==D3D11_BLEND_INV_SRC_ALPHA);
constexpr DXGI_FORMAT format=DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr D3D11_RECT full{0,0,width,height};
struct Rig {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11DeviceContext1> dc1;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11DepthStencilView> originalStencil;
    ComPtr<ID3D11VertexShader> vertex;
    PixelShader solid,capture,single,dual,unpack;
    ComPtr<ID3D11Buffer> ink;
    ComPtr<ID3D11RasterizerState> raster;
    UINT samples=0;
    Image background,bias,weight;

    void Create(Image& image,UINT w,UINT count) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=w;d.Height=height;d.Format=format;d.ArraySize=d.MipLevels=1;
        d.SampleDesc={count,count==1?0u:~0u};
        d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        REQUIRE(device->CreateTexture2D(&d,nullptr,&image.texture));
        REQUIRE(device->CreateRenderTargetView(image.texture.Get(),nullptr,&image.output));
        REQUIRE(device->CreateShaderResourceView(image.texture.Get(),nullptr,&image.input));
    }
    PixelShader Shader(const char* name) {
        auto code=Compile(samples>1,name);
        PixelShader shader;
        REQUIRE(device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
        return shader;
    }
    void Open(UINT count) {
        samples=count;
        ComPtr<ID3D11Device1> d1;
        REQUIRE(device.As(&d1));REQUIRE(dc.As(&dc1));
        const auto level=device->GetFeatureLevel();
        REQUIRE(d1->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&isolated));
        Create(background,width,count);Create(bias,width,count);Create(weight,width,count);
        D3D11_TEXTURE2D_DESC depth{};
        background.texture->GetDesc(&depth);
        depth.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
        depth.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        Texture zs;
        REQUIRE(device->CreateTexture2D(&depth,nullptr,&zs));
        REQUIRE(device->CreateDepthStencilView(zs.Get(),nullptr,&originalStencil));
        auto v=Compile(samples>1,"screen","vs_5_0");
        REQUIRE(device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vertex));
        solid=Shader("solid");capture=Shader("capture");single=Shader("single");dual=Shader("dual");
        if(count>1)unpack=Shader("unpack");
        D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        REQUIRE(device->CreateBuffer(&b,nullptr,&ink));
        D3D11_RASTERIZER_DESC r{};
        r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;
        r.DepthClipEnable=r.MultisampleEnable=r.ScissorEnable=TRUE;
        REQUIRE(device->CreateRasterizerState(&r,&raster));
        Configure();
    }
    void Configure() {
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->VSSetShader(vertex.Get(),nullptr,0);dc->RSSetState(raster.Get());
        dc->PSSetConstantBuffers(0,1,ink.GetAddressOf());
    }
    void Output(Image& dst,bool extra=false,UINT wide=width) {
        ID3D11RenderTargetView* out[]={dst.output.Get(),weight.output.Get()};
        dc->OMSetRenderTargets(extra?2:1,out,nullptr);
        const D3D11_VIEWPORT vp{0,0,float(wide),float(height),0,1};
        dc->RSSetViewports(1,&vp);
        const D3D11_RECT clip{0,0,LONG(wide),height};
        dc->RSSetScissorRects(1,&clip);
    }
    void BlendState(Blend blend,UINT mask,bool coefficients=false,bool twoSources=false) {
        D3D11_BLEND_DESC d{};
        d.IndependentBlendEnable=coefficients;
        auto& rt=d.RenderTarget[0];
        rt.BlendEnable=TRUE;rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        rt.SrcBlend=D3D11_BLEND(blend.src);rt.SrcBlendAlpha=D3D11_BLEND(blend.srcAlpha);
        rt.DestBlend=twoSources?D3D11_BLEND_SRC1_COLOR:D3D11_BLEND(blend.dst);
        rt.DestBlendAlpha=twoSources?D3D11_BLEND_SRC1_ALPHA:D3D11_BLEND(blend.dstAlpha);
        rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        if(coefficients) {
            // The second image starts at one. Each operation multiplies
            // it by precisely the original destination weight for RGBA.
            auto& gain=d.RenderTarget[1];
            gain=rt;gain.SrcBlend=gain.SrcBlendAlpha=D3D11_BLEND_ZERO;
        }
        ComPtr<ID3D11BlendState> state;
        REQUIRE(device->CreateBlendState(&d,&state));
        dc->OMSetBlendState(state.Get(),nullptr,mask);
    }
    void Stroke(const Paint& p,bool coefficients=false) {
        dc->RSSetScissorRects(1,&p.rect);
        dc->PSSetShader(coefficients?capture.Get():solid.Get(),nullptr,0);
        dc->UpdateSubresource(ink.Get(),0,nullptr,p.rgba,0,0);
        BlendState(p.blend,p.mask,coefficients);
        dc->Draw(3,0);
    }
    void Ground() {
        Output(background);
        const float ground[4]={.19f,.32f,.53f,.87f};
        dc->ClearRenderTargetView(background.output.Get(),ground);
        Stroke({opaque,{.72f,.21f,.14f,.36f},{0,0,11,12},0x0fu});
    }
    void Read(Image& from,Pixels& out,bool resolve=false) {
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        Texture sample;
        if(samples==1)sample=from.texture;
        else {
            Image flat;
            Create(flat,resolve?width:width*samples,1);
            if(resolve)dc->ResolveSubresource(flat.texture.Get(),0,from.texture.Get(),0,format);
            else {
                Output(flat,false,width*samples);
                dc->PSSetShaderResources(0,1,from.input.GetAddressOf());
                dc->PSSetShader(unpack.Get(),nullptr,0);
                dc->OMSetBlendState(nullptr,nullptr,~0u);
                dc->Draw(3,0);
                ID3D11ShaderResourceView* empty=nullptr;
                dc->PSSetShaderResources(0,1,&empty);
                dc->OMSetRenderTargets(0,nullptr,nullptr);
            }
            sample=flat.texture;
        }
        D3D11_TEXTURE2D_DESC d{};
        sample->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Texture cpu;
        REQUIRE(device->CreateTexture2D(&d,nullptr,&cpu));
        dc->CopyResource(cpu.Get(),sample.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        REQUIRE(dc->Map(cpu.Get(),0,D3D11_MAP_READ,0,&map));
        out.resize(d.Width*d.Height*4);
        for(UINT row=0;row<d.Height;++row)
            std::memcpy(out.data()+row*d.Width*4,static_cast<const BYTE*>(map.pData)+row*map.RowPitch,d.Width*4);
        dc->Unmap(cpu.Get(),0);
    }
    void Record(const std::vector<Paint>& paints,bool pair) {
        // The original DSV is not a private scratch plane. The admitted
        // fixtures neither read nor write depth or stencil. Isolate *all*
        // state, and restore it after an intermediate off-screen bind.
        ComPtr<ID3DDeviceContextState> saved;
        dc1->SwapDeviceContextState(isolated.Get(),&saved);
        Configure();
        const float zero[4]{},one[]={1.f,1.f,1.f,1.f};
        dc->ClearRenderTargetView(bias.output.Get(),zero);
        if(pair)dc->ClearRenderTargetView(weight.output.Get(),one);
        Output(bias,pair);
        Image temporary;
        Create(temporary,width,samples);
        for(std::size_t i=0;i<paints.size();++i) {
            if(i==1) {
                Output(temporary);
                Stroke({opaque,{1,0,1,1},full});
                Output(bias,pair);
            }
            Stroke(paints[i],pair);
        }
        dc->ClearState();
        dc1->SwapDeviceContextState(saved.Get(),nullptr);
    }
    void Composite(bool pair) {
        ComPtr<ID3DDeviceContextState> saved;
        dc1->SwapDeviceContextState(isolated.Get(),&saved);
        Configure();
        Output(background);
        ID3D11ShaderResourceView* images[]={bias.input.Get(),pair?weight.input.Get():nullptr};
        dc->PSSetShaderResources(0,2,images);
        dc->PSSetShader(pair?dual.Get():single.Get(),nullptr,0);
        BlendState(premultiplied,~0u,false,pair);
        dc->Draw(3,0);
        dc->ClearState();
        dc1->SwapDeviceContextState(saved.Get(),nullptr);
    }
};
Comparison Compare(const Pixels& direct,const Pixels& layered,const Pixels& initial) {
    Check(!direct.empty() && direct.size()==layered.size() && initial.size()==direct.size(),"sample extents");
    Comparison d{direct.size()/4};
    for(std::size_t i=0;i<direct.size();i+=4) {
        const bool original=std::memcmp(&initial[i],&direct[i],4)!=0;
        const bool trial=std::memcmp(&initial[i],&layered[i],4)!=0;
        d.visible+=original;
        d.missing+=original && !trial;
        d.outside+=trial && !original;
        for(unsigned c=0;c<4;++c) {
            const auto diff=unsigned(std::abs(int(direct[i+c])-int(layered[i+c])));
            auto& high=c==3?d.alpha:d.rgb;
            high=(std::max)(high,diff);
        }
    }
    Check(d.visible>0 && d.visible<d.tested,"visible and untouched samples");
    return d;
}

void CompareRun(Rig& g,const char* name,std::vector<Paint> paint,Path path,bool negative=false) {
    const bool pair=path==Path::Dual;
    Plan plan(path);
    for(auto& item:paint) {
        Evidence e{true,true};
        e.alwaysOpaque=item.rgba[3]==1;
        e.boundedPremultiplied=item.rgba[0]<=item.rgba[3] && item.rgba[1]<=item.rgba[3] && item.rgba[2]<=item.rgba[3];
        e.mirrorsAlpha=pair;
        plan.Append(item.blend,e);
    }
    Check((plan.Selected()==Path::Reject)==negative,"blend admission");
    Pixels initial,initialResolved,direct,resolved,control;
    g.Ground();g.Read(g.background,initial);g.Read(g.background,initialResolved,true);
    g.Ground();
    for(const auto& p:paint)g.Stroke(p);
    g.Read(g.background,direct);g.Read(g.background,resolved,true);
    g.Ground();
    if(negative)for(auto& item:paint) // deliberately wrong alpha derivative
        item.blend=item.blend.dst==Factor::One ? glow : straight;
    g.dc->OMSetRenderTargets(1,g.background.output.GetAddressOf(),g.originalStencil.Get());
    g.Record(paint,pair);
    std::vector<Paint>().swap(paint);
    ComPtr<ID3D11RenderTargetView> restored;
    ComPtr<ID3D11DepthStencilView> stencil;
    g.dc->OMGetRenderTargets(1,&restored,&stencil);
    Check(restored.Get()==g.background.output.Get() && stencil.Get()==g.originalStencil.Get(),
          "restore colour and original depth/stencil on layer completion");
    g.Read(g.background,control);
    Check(initial==control,"layer capture did not write to original");
    const Target target{1,1,1,width,height,UINT(format),g.samples,g.samples==1?0u:~0u,1,1};
    Cache cache;
    const auto action=cache.Begin({true,true,true},target,1,7,true,plan.Selected());
    Check(action==(negative?Action::Stock:Action::Record),"control exerciser remains independent of acceptance");
    Pixels first;
    for(unsigned frame=0;frame<3;++frame) {
        g.Ground();
        g.dc->OMSetRenderTargets(1,g.background.output.GetAddressOf(),g.originalStencil.Get());
        g.Composite(pair);
        ComPtr<ID3D11RenderTargetView> colourAfter;
        ComPtr<ID3D11DepthStencilView> depthAfter;
        g.dc->OMGetRenderTargets(1,&colourAfter,&depthAfter);
        Check(colourAfter.Get()==restored.Get() && depthAfter.Get()==stencil.Get(),"restore after composition");
        Pixels image,flat;
        g.Read(g.background,image);g.Read(g.background,flat,true);
        if(!frame)first=image;
        else Check(first==image,"no UI object reads on a repeated frame");
        const auto a=Compare(direct,image,initial),b=Compare(resolved,flat,initialResolved);
        const bool matches=a.Matches(width*height*g.samples) && b.Matches(width*height);
        if(!frame && !negative)
            Check(cache.Finish({7,true,true,true,a,b})==matches,"receipt follows actual WARP differences");
        Check(cache.CanReleaseObjects() && cache.CanCompose(target,1)==(!negative && matches),"reuse only after approval");
        if(!frame)
            std::printf("%ux %s: sample RGB/A %u/%u, resolve %u/%u, outside %u/%u, missing %u/%u, exactAlpha=%d\n",
                        g.samples,name,a.rgb,a.alpha,b.rgb,b.alpha,a.outside,b.outside,a.missing,b.missing,matches);
        if(negative)Check(!matches && a.alpha>2 && b.alpha>2,"alpha counterexample must remain observable");
        else {
            Check(!a.outside && !b.outside && !a.missing && !b.missing && a.rgb<=1 && a.alpha<=1 &&
                  b.rgb<=1 && b.alpha<=1,"one UNORM step");
            Check(matches==(!a.alpha && !b.alpha),"a single alpha difference vetoes reuse");
        }
    }
}

void CompareViews(Rig& g) {
    const Paint a{straight,{.75f,.25f,.16f,.5f},{1,2,14,13},0x55u};
    const Paint b{straight,{.31f,.63f,.75f,.25f},{4,4,19,15},0xf3u};
    const Paint c{straight,{.85f,.12f,.33f,.75f},{7,6,15,10}};
    CompareRun(g,"straight",{a,b,c},Path::Single);
    CompareRun(g,"additive",{a,b,{glow,{.22f,.11f,.32f,.75f},b.rect}},Path::Single);
    CompareRun(g,"opaque",{a,b,{opaque,{.7f,.8f,.23f,1},c.rect}},Path::Single);
    CompareRun(g,"premultiplied",{a,{premultiplied,{.25f,.1f,.02f,.33f},b.rect}},Path::Single);
    auto p=a,q=b;
    p.blend=panel;q.blend=glyph;
    CompareRun(g,"panel single rejected",{p},Path::Single,true);
    CompareRun(g,"glyph single rejected",{q},Path::Single,true);
    const Paint plus{nativeGlow,{.22f,.11f,.32f,.75f},b.rect};
    CompareRun(g,"native additive single rejected",{plus},Path::Single,true);
    CompareRun(g,"panel + glyph (test MRT shader)",{p,q,c},Path::Dual);
    CompareRun(g,"native additive (test MRT shader)",{p,plus},Path::Dual);
    CompareRun(g,"fractional overwrite (test MRT shader)",{p,{opaque,{.8f,.3f,.1f,.4f},b.rect}},Path::Dual);
}
#include "picture_ui_replay.inc"
} // namespace

int main(int argc,char** argv) {
    Decisions();
    Lifetimes();
    if(argc==2 && !std::strcmp(argv[1],"--logic")) {
        std::printf("picture UI: %u CPU checks\n",checks);
        return 0;
    }
    const bool replay=argc>=2 && !std::strcmp(argv[1],"--replay");
    const int option=replay?2:1;
    const bool debug=argc==option+1 && !std::strcmp(argv[option],"--debug");
    if(argc>option && !debug)return 2;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    constexpr D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0};
    const auto hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,debug?D3D11_CREATE_DEVICE_DEBUG:0,
                                    levels,1,D3D11_SDK_VERSION,&device,nullptr,&dc);
    if(hr==DXGI_ERROR_UNSUPPORTED || hr==DXGI_ERROR_SDK_COMPONENT_MISSING) {
        std::puts("SKIP: required WARP feature level or debug layer unavailable");
        return 77;
    }
    Result(hr,"WARP device");
    replayui::Programs programs;
    if(replay)programs.Read(device.Get());
    for(UINT count:{1u,8u}) {
        Rig g;
        g.device=device;g.dc=dc;
        g.Open(count);
        if(replay)replayui::Run(g,programs);
        else CompareViews(g);
        dc->ClearState();dc->Flush();
        // No retained context state or resource view may keep this old layer alive.
        auto* old=g.bias.texture.Detach();
        g.bias={};
        Check(old->Release()==0,"old layer released");
    }
    if(debug) {
        ComPtr<ID3D11InfoQueue> messages;
        REQUIRE(device.As(&messages));
        UINT warnings=0;
        for(UINT64 id=0;id<messages->GetNumStoredMessages();++id) {
            SIZE_T n=0;REQUIRE(messages->GetMessage(id,nullptr,&n));
            std::vector<BYTE> bytes(n);
            auto* msg=reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
            REQUIRE(messages->GetMessage(id,msg,&n));
            if(msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++warnings;std::puts(msg->pDescription);}
        }
        Check(!warnings,"no WARP debug warnings or errors");
    }
    std::printf("picture UI: %u checks, WARP RGBA8 1x/8x\n",checks);
    return 0;
}
