// WARP exercises the complete upload / depth / HDR publication path.
// --native <installed EDF.dll> tests the two byte-verified game programs.
#include "gpufx/gpufx_ui12_trails.h"
#include "frame_material_redirect.h"
#include <d3dcompiler.h>
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <vector>
#include <algorithm>
#include <array>
#include <fstream>
namespace {
using Microsoft::WRL::ComPtr;
using namespace crew::ui12;
#define CHECK(expr) do{if(!(expr)){std::printf("UI12 trails failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do{const auto hr_=(expr);if(FAILED(hr_)){std::printf("UI12 trails %08lx line %d: %s\n",hr_,__LINE__,#expr);return false;}}while(0)
// Plain data only. Never map or execute a stub. Verify both rel32 signs,
// all owner bytes, a refused registration and an exact callback address.
bool MaterialRedirects() {
    using crew::pacing::IsMaterialRedirect;
    using crew::pacing::MaterialThunk;
    BYTE bytes[128]{};
    auto* call=bytes+48;
    constexpr std::uintptr_t target=0x1234567887654321ull;
    const auto readable=[&](const BYTE* p,unsigned n) noexcept {
        return p>=bytes && p<=bytes+sizeof(bytes)-n;
    };
    for(const int offset:{-48,16}) {
        auto* thunk=call+5+offset;
        call[0]=0xe8;std::memcpy(call+1,&offset,sizeof(offset));
        thunk[0]=0x48;thunk[1]=0xb8;
        std::memcpy(thunk+2,&target,sizeof(target));thunk[10]=0xff;thunk[11]=0xe0;
        CHECK(MaterialThunk(call)==thunk);
        const auto valid=[&](const BYTE* registered,int invalid,bool sealed,std::uintptr_t callback) {
            const auto owner=[&](const BYTE* p) noexcept {
                return p-call==invalid?"foreign.cpp":"frame_pacing.cpp";
            };
            return IsMaterialRedirect(call,registered,callback,owner,readable,
                                      [=](const void*) noexcept {return sealed;});
        };
        CHECK(valid(thunk,-1,true,target));
        CHECK(!valid(nullptr,-1,true,target) && !valid(thunk,-1,false,target));
        CHECK(!valid(thunk,-1,true,target+1) && !valid(thunk+1,-1,true,target));
        for(int i=0;i<5;++i) {
            CHECK(!valid(thunk,i,true,target));
            call[i]^=1;CHECK(!valid(thunk,-1,true,target));call[i]^=1;
        }
        for(int i=0;i<12;++i) {
            thunk[i]^=1;CHECK(!valid(thunk,-1,true,target));thunk[i]^=1;
        }
    }
    std::puts("material redirects: registered callback only, foreign ownership and changed bytes rejected");
    return true;
}
constexpr char shader[]=R"(
cbuffer Camera:register(b0){float4 camera[36];}
cbuffer Object:register(b1){float4 world[3];}
cbuffer Color:register(b2){float4 tint[2];}
Texture2D<float4> src:register(t0);SamplerState filter0:register(s0);
struct P{float4 p:SV_Position;float2 uv:TEXCOORD;float4 c:COLOR;};
P ribbon(float3 p:POSITION,float4 c:COLOR,float3 uv:UV_SIZE,float3 f:FRONT) {
 P v;v.p=float4(p.x*camera[0].x+world[0].w,p.y+f.y*uv.z,p.z,1);
 v.uv=uv.xy;v.c=c;return v;
}
P sprite(float3 p:POSITION,float3 param:PARTICLE_PARAM,float4 c:COLOR) {
 float2 offset=float2(sin(param.y),cos(param.y))*param.z;
 P v;v.p=float4(p.x*camera[0].x+world[0].w+offset.x,p.y+offset.y,p.z,1);
 v.uv=float2(frac(param.x),floor(param.x)*tint[1].x);v.c=c;return v;
}
float4 pixel(P v):SV_Target{return src.Sample(filter0,v.uv)*tint[0]*v.c;}
float4 wrong(P v):SV_Target{return pixel(v)+float4(1,0,0,0);}
)";
using Blob=ComPtr<ID3DBlob>;
using Texture=ComPtr<ID3D11Texture2D>;
using Buffer=ComPtr<ID3D11Buffer>;
bool Compile(const char* entry,const char* profile,Blob& b) {
    HR(D3DCompile(shader,sizeof(shader)-1,"strip test",nullptr,nullptr,entry,profile,
                  D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&b,nullptr));
    return true;
}
Code Data(ID3DBlob* b) {return {b->GetBufferPointer(),UINT(b->GetBufferSize())};}
UINT Stamp(const BYTE* p,UINT n) {
    UINT h=2166136261u;for(UINT i=0;i<n;++i)h=(h^p[i])*16777619u;return h;
}
// Independent DX11 reference. Do not derive this or the fixture bytes
// from the DX12 descriptor: a mirrored layout mistake used to pass both.
constexpr D3D11_INPUT_ELEMENT_DESC stockSprite[]={
    {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
    {"PARTICLE_PARAM",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,D3D11_INPUT_PER_VERTEX_DATA,0},
    {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
constexpr D3D11_INPUT_ELEMENT_DESC swappedSprite[]={
    {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
    {"PARTICLE_PARAM",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
    {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0}};

void MakeParticle(FLOAT* a,UINT i){
    // The host writes four vertices at one centre. Only the atlas
    // coordinates and corner angle change; the VS expands the radius.
    constexpr float angles[]={-.78539816f,.78539816f,3.92699082f,2.35619449f};
    a[0]=i<4?-.18f:.28f;a[1]=.02f;a[2]=i<4?.27f:.7f;
    a[3]=.75f;a[4]=.60f;a[5]=.79f;a[6]=.91f;
    a[7]=((i&1)?.999f:0.f)+((i&2)?1.f:0.f);
    a[8]=angles[i&3];a[9]=i<4?.72f:.35f;
}
bool UploadContracts() {
    using Ring=trails::StreamProfile::Ring;
    using Profile=trails::StreamProfile;
    const Ring v{1024,2048},indices{128,256},empty{};
    CHECK(Profile::Allows(v,indices,4,40,4));
    CHECK(Profile::Allows(v,empty,6,52,0) && !Profile::Allows(v,empty,6,40,0));
    CHECK(!Profile::Allows(v,empty,6,52,4) && !Profile::Allows({7,2048},indices,4,40,4));
    CHECK(!Profile::Allows({0,145},indices,4,40,4) && !Profile::Allows(v,{256,128},4,40,4));
    CHECK(!Profile::Allows({UINT_MAX-15,UINT_MAX},indices,4,40,4) &&
          !Profile::Allows(v,{0,6},4,40,3) && !Profile::Allows(v,indices,UINT_MAX,40,4));
    CHECK(Profile::Allows({128,160},{8,8},4,40,4));
    using Page=trails::UploadPage;
    Page a;UINT at=UINT_MAX;
    CHECK(!a.Reserve(0,0,0,at) && !a.Reserve(Page::capacity+1,0,0,at));
    CHECK(!a.Reserve(44,0,UINT64_MAX,at) && !a.draws);
    UINT fence=0,prior=0;
    for(UINT i=0;i<Page::limit;++i) {
        const UINT bytes=(i%2?52u:40u)*4+8;
        CHECK(a.Reserve(bytes,fence,0,at) && !(at&15) && at>=prior);
        prior=at+bytes;++fence;
    }
    CHECK(!a.Reserve(8,fence,fence-1,at) && a.draws==Page::limit);
    CHECK(a.Reserve(Page::capacity,fence,fence,at) && at==0 && a.draws==1);
    CHECK(!a.Reserve(8,fence+1,fence,at) && a.used==Page::capacity);
    CHECK(a.Reserve(6*52,fence+1,fence+1,at) && !at && a.draws==1);
    return true;
}
bool TrailContracts(){
    CHECK(UploadContracts());
    trails::Inputs layout;
    CHECK(layout.Constant(0,608,0,38,38) && layout.Constant(1,64,0,4,4));
    CHECK(!layout.Constant(0,608,0,38,38) && !layout.Constant(6,16,0,1,1));
    CHECK(!layout.Constant(2,608,0,38,38) && !layout.Constant(2,32,1,2,2));
    CHECK(!layout.Constant(2,32,0,1,2) && !layout.Constant(2,28,0,2,2));
    CHECK(layout.Constant(2,96,1,5,5) && layout.cb[2].src==16 && layout.cb[2].bytes==80);
    CHECK(layout.Tiles()==1 && !layout.Structured(0,260,0,1,260));
    CHECK(layout.Structured(0,2048*64,0,2048,64) && !layout.Structured(1,128*260,1,128,260));
    CHECK(!layout.Structured(1,129*260,0,129,260) && !layout.Structured(1,128*260,UINT_MAX,3,260));
    for(UINT i=1;i<4;++i)CHECK(layout.Structured(i,128*260,0,128,260));
    CHECK(layout.Tiles()==4 && layout.used<=trails::Inputs::tile*4);
    for(unsigned i=0;i<3;++i){
        const auto& old=stockSprite[i];const auto& next=billboardElements[i];
        CHECK(!std::strcmp(next.SemanticName,old.SemanticName) && next.SemanticIndex==old.SemanticIndex &&
              next.Format==old.Format && next.AlignedByteOffset==old.AlignedByteOffset && !next.InputSlot &&
              next.InputSlotClass==D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA && !next.InstanceDataStepRate);
    }
    FLOAT vertices[4][10]{};
    for(UINT i=0;i<4;++i)MakeParticle(vertices[i],i);
    for(UINT i=1;i<4;++i) {
        CHECK(!std::memcmp(vertices[0],vertices[i],7*sizeof(float)));
        CHECK(vertices[0][8]!=vertices[i][8] && vertices[0][9]==vertices[i][9]);
        // The former param offset turns all four angle/radius pairs into
        // the same G/B, collapsing the strip on its common centre.
        CHECK(!std::memcmp(vertices[0]+3,vertices[i]+3,3*sizeof(float)));
    }
    const auto area=[&](unsigned parameter){
        double x[3]{},y[3]{};
        for(UINT i=0;i<3;++i) {
            const auto* v=vertices[i];
            const auto angle=double(v[parameter+1]),radius=double(v[parameter+2]);
            x[i]=v[0]+std::sin(angle)*radius;
            y[i]=v[1]+std::cos(angle)*radius;
        }
        return std::abs((x[1]-x[0])*(y[2]-y[0])-(x[2]-x[0])*(y[1]-y[0]));
    };
    CHECK(area(stockSprite[1].AlignedByteOffset/sizeof(float))>1.);
    CHECK(area(swappedSprite[1].AlignedByteOffset/sizeof(float))==0.);
    std::array<BYTE,billboardTableBytes> table{};
    const std::uintptr_t base=0x180000000ull;
    const UINT names[]={0x1769638,0x178BB20,0x178BB28},offsets[]={0,12,28};
    for(UINT i=0;i<3;++i){
        const UINT64 name=base+names[i];
        const UINT format=i==1?1u:4u;
        std::memcpy(table.data()+40*i,&name,8);
        std::memcpy(table.data()+40*i+12,&format,4);
        std::memcpy(table.data()+40*i+16,&offsets[i],4);
    }
    CHECK(MatchBillboardLayout(table.data(),base));
    table[56]=24;table[96]=12;
    CHECK(!MatchBillboardLayout(table.data(),base));
    TrailEvidence e{};e.width=3840;e.height=2160;e.pixels=e.width*e.height;
    e.proof=e.submitted=e.consumed=true;e.checks=1;
    CHECK(!e.Accepted() && !e.Reject() && !std::strcmp(e.Verdict(),"empty"));
    e.changed=e.drawn=529;CHECK(e.Accepted() && e.Exact());
    e.different=1;e.peakAbs=.00012f;e.peakRel=.001f;e.peakDisplay=.04f;e.power=7;
    CHECK(e.Accepted() && !e.Exact() && !std::strcmp(e.Verdict(),"bounded"));
    auto bad=e;bad.missing=bad.extra=1;bad.different=2;CHECK(!bad.Accepted());
    for(const UINT missing:{529u,845u}) {
        bad=e;bad.drawn=0;bad.changed=bad.missing=bad.different=missing;CHECK(!bad.Accepted());
        bad=e;bad.changed=0;bad.drawn=bad.extra=bad.different=missing;CHECK(!bad.Accepted());
    }
    bad=e;bad.alpha=1;CHECK(!bad.Accepted());
    bad=e;bad.nonfinite=1;CHECK(!bad.Accepted());
    bad=e;bad.leaks=1;CHECK(!bad.Accepted());
    bad=e;--bad.pixels;CHECK(!bad.Accepted());
    bad=e;bad.peakDisplay=1;CHECK(!bad.Accepted());
    bad=e;bad.peakRel=.1f;CHECK(!bad.Accepted());
    bad=e;bad.overflow=1;CHECK(!bad.Accepted());
    bad=e;bad.power=10000;CHECK(!bad.Accepted());
    bad=e;bad.different=100;CHECK(!bad.Accepted());
    bad=e;bad.different=bad.cluster=bad.noticeable=5;CHECK(!bad.Accepted());
    Blob program,errors;
    auto hr=D3DCompile(trails::compare,sizeof(trails::compare)-1,"trail proof",nullptr,nullptr,"main","cs_5_0",
                      D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&program,&errors);
    if(FAILED(hr) && errors)std::printf("%s\n",static_cast<const char*>(errors->GetBufferPointer()));
    CHECK(SUCCEEDED(hr));
    std::puts("billboard stream 0/12/28, footprint and HDR contracts passed");
    return true;
}
// CPU-only receipt. Read the local PE as data, without creating a
// graphics device or executing any code from the installation.
bool NativeContracts(const wchar_t* path) {
    std::ifstream file(path,std::ios::binary);
    const auto fetch=[&](UINT64 offset,void* p,std::size_t n){
        return bool(file.seekg(std::streamoff(offset)).read(static_cast<char*>(p),std::streamsize(n)));
    };
    IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS64 nt{};
    CHECK(fetch(0,&dos,sizeof dos) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0);
    CHECK(fetch(dos.e_lfanew,&nt,sizeof nt) && nt.Signature==IMAGE_NT_SIGNATURE &&
          nt.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
          nt.FileHeader.SizeOfOptionalHeader==sizeof(IMAGE_OPTIONAL_HEADER64) &&
          nt.FileHeader.TimeDateStamp==0x678CCB46 && nt.FileHeader.NumberOfSections<=96);
    const auto at=[&](UINT location,void* data,UINT bytes){
        for(UINT i=0;i<nt.FileHeader.NumberOfSections;++i) {
            IMAGE_SECTION_HEADER section{};
            if(!fetch(UINT64(dos.e_lfanew)+sizeof(nt)+sizeof(section)*i,&section,sizeof section))return false;
            if(location>=section.VirtualAddress &&
               UINT64(location)+bytes<=UINT64(section.VirtualAddress)+section.SizeOfRawData)
                return fetch(UINT64(section.PointerToRawData)+location-section.VirtualAddress,data,bytes);
        }
        return false;
    };
    using Profile=trails::StreamProfile;
    for(const auto& item:{std::array<UINT,3>{Profile::strip,0x66,0x118BA94C},
                          std::array<UINT,3>{Profile::indexed,0x56,0x6BE7F834},
                          std::array<UINT,3>{Profile::upload,0x2C0,0x032E0A52},
                          std::array<UINT,3>{Profile::flush,Profile::flushSize,Profile::flushHash},
                          std::array<UINT,3>{Profile::formats,8,Profile::shortIndexHash}}) {
        std::vector<BYTE> bytes(item[1]);
        CHECK(at(item[0],bytes.data(),item[1]) && Stamp(bytes.data(),item[1])==item[2]);
        bytes[item[1]/2]^=1;
        CHECK(Stamp(bytes.data(),item[1])!=item[2]);
    }
    BYTE layout[120]{},producer[0x243]{};
    CHECK(at(0x1A9F118,layout,sizeof layout) && MatchBillboardLayout(layout,nt.OptionalHeader.ImageBase));
    CHECK(at(0x1155ACC,producer,sizeof producer) && Stamp(producer,sizeof producer)==0xE783F275);
    constexpr UINT nameRva[]={0x1769638,0x178BB20,0x178BB28};
    constexpr UINT order[]={0,2,1};
    for(UINT i=0;i<3;++i) {
        char semantic[16]{};
        const auto& input=stockSprite[order[i]];
        UINT offset=UINT_MAX;
        std::memcpy(&offset,layout+40*i+16,sizeof(offset));
        CHECK(at(nameRva[i],semantic,sizeof(semantic)) &&
              !std::memcmp(semantic,input.SemanticName,std::strlen(input.SemanticName)+1) &&
              offset==input.AlignedByteOffset);
    }
    std::puts("installed billboard declaration and 0x1155CDE producer verified");
    return true;
}
struct Material {
    HMODULE image=nullptr;
    Blob v[2],p,wrong;
    Pair code[2]{};
    ~Material(){if(image)FreeLibrary(image);}
    bool Load(const wchar_t* path) {
        if(!path) {
            CHECK(Compile("ribbon","vs_5_0",v[0]) && Compile("sprite","vs_5_0",v[1]) &&
                  Compile("pixel","ps_5_0",p) && Compile("wrong","ps_5_0",wrong));
            for(UINT i=0;i<2;++i)code[i]={Data(v[i].Get()),Data(p.Get())};
            return true;
        }
        image=LoadLibraryExW(path,nullptr,DONT_RESOLVE_DLL_REFERENCES);
        CHECK(image);
        const auto* bytes=reinterpret_cast<const BYTE*>(image);
        const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes);
        const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes+dos->e_lfanew);
        CHECK(nt->FileHeader.TimeDateStamp==0x678CCB46 && nt->OptionalHeader.SizeOfImage>0x1AC0D84);
        CHECK(MatchBillboardLayout(bytes+billboardTable,reinterpret_cast<std::uintptr_t>(image)) ||
              MatchBillboardLayout(bytes+billboardTable,nt->OptionalHeader.ImageBase));
        CHECK(Stamp(bytes+0x1ABFC90,4340)==0x9EE4C670 && Stamp(bytes+0x1ABE5F0,1220)==0x79A141F5);
        CHECK(Stamp(bytes+0x1A9CF60,4468)==0xD906B61D && Stamp(bytes+0x1A9B870,1308)==0x9B82BBD5);
        code[0]={{bytes+0x1ABFC90,4340},{bytes+0x1ABE5F0,1220}};
        code[1]={{bytes+0x1A9CF60,4468},{bytes+0x1A9B870,1308}};
        return true;
    }
};
struct Fixture {
    static constexpr UINT w=93,h=51;
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11VertexShader> vs[2];
    ComPtr<ID3D11PixelShader> ps[2];
    ComPtr<ID3D11InputLayout> ia[2];
    ComPtr<ID3D11SamplerState> sampler,deep;
    ComPtr<ID3D11RasterizerState> rs;
    ComPtr<ID3D11BlendState> mix[2];
    ComPtr<ID3D11DepthStencilState> states[2];
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11ShaderResourceView> srv[5];
    Texture hdr,z,staging[2],albedo[5];
    Buffer vb,ib,constant[4];
    FLOAT vertices[8*13]{};
    UINT16 indices[10]{};
    Trail t{};
    bool shared=false;
    Trails renderer;
    bool Init(ID3D11Device* device,ID3D11DeviceContext* context,const Material& m,bool live) {
        d=device;dc=context;shared=live;
        const D3D11_INPUT_ELEMENT_DESC ribbon[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"UV_SIZE",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"FRONT",0,DXGI_FORMAT_R32G32B32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0}};
        for(UINT i=0;i<2;++i) {
            const auto& code=m.code[i];
            HR(d->CreateVertexShader(code.vs.data,code.vs.bytes,nullptr,&vs[i]));
            HR(d->CreatePixelShader(code.ps.data,code.ps.bytes,nullptr,&ps[i]));
            HR(d->CreateInputLayout(i?stockSprite:ribbon,i?3:4,code.vs.data,code.vs.bytes,&ia[i]));
            D3D11_BLEND_DESC blend{};auto& b=blend.RenderTarget[0];b.BlendEnable=TRUE;
            b.SrcBlend=i?D3D11_BLEND_SRC_ALPHA:D3D11_BLEND_ONE;
            b.DestBlend=i?D3D11_BLEND_INV_SRC_ALPHA:D3D11_BLEND_ONE;
            b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_ZERO;
            b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=15;
            HR(d->CreateBlendState(&blend,&mix[i]));
            D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=TRUE;ds.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
            ds.DepthWriteMask=i?D3D11_DEPTH_WRITE_MASK_ALL:D3D11_DEPTH_WRITE_MASK_ZERO;
            HR(d->CreateDepthStencilState(&ds,&states[i]));
        }
        D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        constexpr UINT widths[]={608,64,16,32};
        for(UINT i=0;i<4;++i){b.ByteWidth=widths[i];HR(d->CreateBuffer(&b,nullptr,&constant[i]));}
        b.BindFlags=D3D11_BIND_VERTEX_BUFFER;b.ByteWidth=sizeof(vertices)+16;HR(d->CreateBuffer(&b,nullptr,&vb));
        b.BindFlags=D3D11_BIND_INDEX_BUFFER;b.ByteWidth=sizeof(indices)+8;HR(d->CreateBuffer(&b,nullptr,&ib));
        D3D11_SAMPLER_DESC s{};s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        s.ComparisonFunc=D3D11_COMPARISON_NEVER;s.MaxAnisotropy=1;s.MaxLOD=FLT_MAX;s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        HR(d->CreateSamplerState(&s,&sampler));
        s.MinLOD=9.25f;
        HR(d->CreateSamplerState(&s,&deep));
        D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;
        raster.DepthClipEnable=raster.ScissorEnable=TRUE;HR(d->CreateRasterizerState(&raster,&rs));
        D3D11_TEXTURE2D_DESC desc{};desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags=shared?crew::post12::kSharedFlags:0;
        HR(d->CreateTexture2D(&desc,nullptr,&hdr));
        if(shared)CHECK(crew::post12::AttachShared(hdr.Get()));
        HR(d->CreateRenderTargetView(hdr.Get(),nullptr,&target));
        desc.Format=DXGI_FORMAT_R32_TYPELESS;desc.MiscFlags=0;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&desc,nullptr,&z));
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;dv.Format=DXGI_FORMAT_D32_FLOAT;
        HR(d->CreateDepthStencilView(z.Get(),&dv,&depth));
        desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.BindFlags=0;
        HR(d->CreateTexture2D(&desc,nullptr,&staging[1]));desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        HR(d->CreateTexture2D(&desc,nullptr,&staging[0]));
        constexpr DXGI_FORMAT formats[]={DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_FORMAT_B8G8R8X8_UNORM,
                                          DXGI_FORMAT_BC1_UNORM,DXGI_FORMAT_BC3_UNORM,DXGI_FORMAT_BC7_UNORM};
        desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.CPUAccessFlags=0;
        desc.Width=desc.Height=64;desc.MipLevels=7;
        for(UINT i=0;i<5;++i) {
            desc.Format=formats[i];
            desc.Width=i==2?32:i==4?512:64;desc.Height=i==2?4096:i==4?512:64;desc.MipLevels=i==2?13:i==4?10:7;
            HR(d->CreateTexture2D(&desc,nullptr,&albedo[i]));HR(d->CreateShaderResourceView(albedo[i].Get(),nullptr,&srv[i]));
        }
        return true;
    }
    void Begin(UINT index,UINT phase,bool indexed,bool particle,bool alpha,bool clear) {
        dc->ClearState();
        constexpr float c[]={.25f,.5f,1.5f,.17f};
        dc->OMSetRenderTargets(1,target.GetAddressOf(),depth.Get());
        if(clear) {
            dc->ClearRenderTargetView(target.Get(),c);
            dc->ClearDepthStencilView(depth.Get(),D3D11_CLEAR_DEPTH,.55f,0);
        }
        dc->OMSetDepthStencilState(states[0].Get(),0);dc->OMSetBlendState(mix[alpha].Get(),nullptr,UINT_MAX);
        D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};D3D11_RECT rect{3,0,LONG(w)-2,LONG(h)};
        dc->RSSetViewports(1,&vp);dc->RSSetState(rs.Get());dc->RSSetScissorRects(1,&rect);
        dc->VSSetShader(vs[particle].Get(),nullptr,0);dc->PSSetShader(ps[particle].Get(),nullptr,0);
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);dc->IASetInputLayout(ia[particle].Get());
        D3D11_TEXTURE2D_DESC shape{};albedo[index]->GetDesc(&shape);
        for(UINT mip=0;mip<shape.MipLevels;++mip) {
            const UINT width=(std::max)(1u,shape.Width>>mip);
            const UINT height=(std::max)(1u,shape.Height>>mip);
            const UINT pitch=index>=2?((width+3)/4)*(index==2?8:16):width*4;
            std::vector<BYTE> image(std::size_t(pitch)*(index>=2?(height+3)/4:height));
            for(UINT j=0;j<image.size();++j)image[j]=BYTE(43+3*j+phase*5+mip*7);
            if(index==4)for(UINT j=0;j<image.size();j+=16)image[j]=0x40;
            dc->UpdateSubresource(albedo[index].Get(),mip,nullptr,image.data(),pitch,0);
        }
        dc->PSSetShaderResources(0,1,srv[index].GetAddressOf());dc->PSSetSamplers(0,1,index==2?deep.GetAddressOf():sampler.GetAddressOf());
        FLOAT camera[152]{},world[16]{},tint[8]{.91f,.72f,.96f,.7f,1};
        camera[0]=camera[5]=camera[10]=camera[32]=camera[37]=camera[42]=camera[47]=1;
        camera[48]=camera[53]=camera[58]=camera[63]=1;camera[27]=-1;
        world[0]=world[5]=world[10]=1;world[3]=float(phase)*.005f;tint[0]-=float(phase)*.05f;
        dc->UpdateSubresource(constant[0].Get(),0,nullptr,camera,0,0);
        dc->UpdateSubresource(constant[1].Get(),0,nullptr,world,0,0);
        dc->UpdateSubresource(constant[2].Get(),0,nullptr,tint,0,0);
        dc->UpdateSubresource(constant[3].Get(),0,nullptr,tint,0,0);
        for(UINT i=0;i<3;++i)dc->VSSetConstantBuffers(i,1,constant[i==2?3:i].GetAddressOf());
        dc->PSSetConstantBuffers(2,1,constant[particle?3:2].GetAddressOf());
        constexpr UINT16 pairs[]={0,1,2,3,3,4,4,5,6,7},cut[]={0,1,2,3,0xffff,4,5,6,7,0};
        std::memcpy(indices,particle?pairs:cut,sizeof(indices));
        t={vertices,indexed?indices:nullptr,indexed?8u:4u,particle?40u:52u,particle?10u:indexed?9u:0u};
        for(UINT i=0;i<t.count;++i) {
            FLOAT* a=vertices+i*(t.stride/4);const bool right=(i&1)!=0,below=(i&2)!=0;
            if(particle){MakeParticle(a,i);continue;}
            a[0]=right?.78f:-.85f;a[1]=below?-.85f:.74f;a[2]=right?.7f:.27f;
            if(i>=4){a[0]*=.5f;a[1]*=.5f;}
            a[3]=.75f;a[4]=.6f;a[5]=.79f;a[6]=.91f;
            a[7]=right?1.f:0;a[8]=below?1.f:0;
            a[9]=float(phase)*.001f;a[10]=0;a[11]=1;a[12]=0;
        }
        constexpr UINT offset=16;
        const D3D11_BOX v{offset,0,0,offset+t.count*t.stride,1,1},i{8,0,0,8+sizeof(indices),1,1};
        dc->UpdateSubresource(vb.Get(),0,&v,vertices,0,0);dc->UpdateSubresource(ib.Get(),0,&i,indices,0,0);
        dc->IASetVertexBuffers(0,1,vb.GetAddressOf(),&t.stride,&offset);
        dc->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,8);
    }
    bool Read(std::vector<BYTE>& out) {
        dc->ClearState();out.clear();
        dc->CopyResource(staging[0].Get(),hdr.Get());dc->CopyResource(staging[1].Get(),z.Get());
        for(UINT i=0;i<2;++i) {
            D3D11_MAPPED_SUBRESOURCE map{};HR(dc->Map(staging[i].Get(),0,D3D11_MAP_READ,0,&map));
            for(UINT row=0;row<h;++row) {
                auto* p=static_cast<const BYTE*>(map.pData)+row*map.RowPitch;
                out.insert(out.end(),p,p+w*(i?4:8));
            }
            dc->Unmap(staging[i].Get(),0);
        }
        return true;
    }
    bool CoverageFaults(const Material& m) {
        // Simulate the observed 40-byte bug after the original dynamic
        // upload. The stock buffer must survive a collapsed candidate.
        TrailEvidence e{};
        Begin(1,0,true,true,false,true);
        for(UINT i=0;i<t.count;++i)vertices[i*10+8]=0;
        CHECK(renderer.Take(dc.Get(),m.code[1],t,true,e));
        CHECK(e.proof && !e.Accepted() && e.changed && !e.drawn &&
              e.missing==e.changed && e.different==e.changed && !e.extra && !e.published);
        CHECK(renderer.Reset());
        // Reverse the fault: DX11 reads a collapsed strip while DX12
        // would draw. No output may be published for this direction either.
        Begin(4,0,true,true,true,true);
        ComPtr<ID3D11InputLayout> wrongLayout;
        const auto& vsCode=m.code[1].vs;
        HR(d->CreateInputLayout(swappedSprite,3,vsCode.data,vsCode.bytes,&wrongLayout));
        dc->IASetInputLayout(wrongLayout.Get());
        const bool spriteTaken=renderer.Take(dc.Get(),m.code[1],t,true,e);
        if(!spriteTaken)std::printf("BC7 coverage takeover failed at %s hr=%08lX\n",e.failure?e.failure:"idle",e.hr);
        CHECK(spriteTaken);
        CHECK(e.proof && !e.Accepted() && !e.changed && e.drawn &&
              e.extra==e.drawn && e.different==e.drawn && !e.missing && !e.published);
        CHECK(renderer.Reset());
        return true;
    }
    bool Bypass(const Material& m) {
        TrailEvidence e{};
        const Permit active{[](UINT64 s) noexcept {return s==1;},1};
        Begin(0,0,false,false,false,true);
        CHECK(!renderer.BeforeUpload(dc.Get(),m.code[0],t,e,active));
        CHECK(!e.bypassed && !e.submitted && !e.consumed && !e.proof);
        CHECK(renderer.Take(dc.Get(),m.code[0],t,true,e,active) && e.Accepted());
        std::vector<BYTE> native,reference;
        for(UINT phase=1;phase<=12;++phase) {
            Begin(0,phase%3,false,false,false,false);
            // Deliberately bind neither ring. A direct candidate must use
            // the verified CPU geometry and must not update the host's IA.
            ID3D11Buffer* none=nullptr;const UINT zero=0;
            dc->IASetVertexBuffers(0,1,&none,&zero,&zero);
            dc->IASetIndexBuffer(nullptr,DXGI_FORMAT_R16_UINT,0);
            if(phase==1) {
                CHECK(!renderer.BeforeUpload(dc.Get(),m.code[0],t,e,{active.allowed,2}));
                CHECK(!e.consumed && !e.submitted && !e.bypassed);
                dc->OMSetDepthStencilState(states[1].Get(),0);
                CHECK(!renderer.BeforeUpload(dc.Get(),m.code[0],t,e,active));
                CHECK(!e.consumed && !e.submitted && !e.bypassed);
                dc->OMSetDepthStencilState(states[0].Get(),0);
            }
            CHECK(renderer.BeforeUpload(dc.Get(),m.code[0],t,e,active));
            CHECK(e.published && e.bypassed && e.consumed && e.direct && !e.proof);
            ComPtr<ID3D11Buffer> retained;UINT stride=0,offset=0;
            dc->IAGetVertexBuffers(0,1,&retained,&stride,&offset);CHECK(!retained);
        }
        CHECK(Read(native));
        for(UINT phase=0;phase<=12;++phase) {
            Begin(0,phase%3,false,false,false,!phase);dc->Draw(t.count,0);
        }
        CHECK(Read(reference));CHECK(native==reference && renderer.Reset());
        std::puts("trails direct CPU geometry, unchanged IA, revocation and read-only depth passed");
        return true;
    }
    bool Immutable(const Pair& code) {
        D3D11_TEXTURE2D_DESC shape{};albedo[3]->GetDesc(&shape);
        CHECK(shape.MipLevels==7 && shape.Format==DXGI_FORMAT_BC3_UNORM);
        shape.Usage=D3D11_USAGE_IMMUTABLE;
        ComPtr<ID3D11ShaderResourceView> view[2];
        for(UINT id=0;id<2;++id) {
            D3D11_SUBRESOURCE_DATA image[7]{};
            std::vector<BYTE> data[7];
            for(UINT level=0;level<7;++level) {
                const auto side=(std::max)(1u,(shape.Width>>level)/4);
                data[level].resize(side*side*16);
                for(UINT at=0;at<data[level].size();at+=16) {
                    auto* v=data[level].data()+at;
                    v[0]=BYTE(235-id*41);v[8]=BYTE(47+level);v[9]=BYTE(81+id*142);
                }
                image[level]={data[level].data(),side*16,0};
            }
            Texture tx;
            HR(d->CreateTexture2D(&shape,image,&tx));
            HR(d->CreateShaderResourceView(tx.Get(),nullptr,&view[id]));
        }
        std::vector<BYTE> a,b;
        for(UINT original=0;original<2;++original) {
            for(UINT phase=0;phase<5;++phase) {
                Begin(3,phase,true,false,true,!phase);
                if(phase!=3)dc->PSSetShaderResources(0,1,view[phase>=2].GetAddressOf());
                if(original)dc->DrawIndexed(t.elements,0,0);
                else {
                    TrailEvidence e;
                    CHECK(renderer.Take(dc.Get(),code,t,true,e) && e.published && !e.proof);
                    CHECK(e.cached==(phase==1) && e.decodeDispatches==(phase==1?0u:1u));
                }
            }
            CHECK(Read(original?b:a));
        }
        CHECK(a==b);
        std::puts("trails BC immutable reuse, same-shape replacement and mutable refresh passed");
        return true;
    }
    bool Exercise(const Material& m) {
        TrailEvidence e{};
        Begin(0,0,true,false,false,true);
        dc->OMSetDepthStencilState(states[1].Get(),0);
        CHECK(!renderer.Take(dc.Get(),m.code[0],t,true,e) && !e.submitted && !e.consumed);
        dc->OMSetDepthStencilState(states[0].Get(),0);
        indices[0]=111;CHECK(!renderer.Take(dc.Get(),m.code[0],t,true,e) && !e.submitted);indices[0]=0;
        if(m.wrong) {
            const Pair bad{m.code[0].vs,Data(m.wrong.Get())};
            const bool ran=renderer.Take(dc.Get(),bad,t,true,e);
            std::printf("negative direct=%d changed=%u diff=%u hr=%08lx reason=%s\n",e.direct,e.changed,e.different,
                        e.hr,e.failure?e.failure:"ok");
            CHECK(ran && e.proof && e.consumed && e.different && !e.published && renderer.Reset());
        }
        CHECK(CoverageFaults(m));
        if(shared)CHECK(Bypass(m));
        for(UINT step=0;step<6;++step) {
            const UINT k=step==5?1u:step;
            const bool indexed=k!=0,particle=k==2 || k==4 || step==5,alpha=k>=2;
            const Pair& code=m.code[particle];
            std::vector<BYTE> native,reference;
            for(UINT phase=0;phase<4;++phase) {
                Begin(k,phase,indexed,particle,alpha,!phase);
                const bool taken=renderer.Take(dc.Get(),code,t,true,e);
                if(!taken || !phase || e.failure)
                    std::printf("shared=%u mode=%u proof=%u changed=%u diff=%u direct=%u submitted=%u "
                                "result=%s hr=%08lx\n",shared,k,e.proof,e.changed,e.different,e.direct,e.submitted,
                                e.failure?e.failure:"ok",e.hr);
                CHECK(taken && e.consumed && e.direct==shared && e.submitted && e.packed);
                CHECK(e.unpacked==(k==2?13u:k==4?10u:k>=2?7u:0u));
                CHECK(e.decodeDispatches==(k==2 || k==4?2u:k>=2?1u:0u));
                if(!phase)CHECK(e.Accepted() && e.checks==1 && e.changed==e.drawn && !e.missing && !e.extra && !e.alpha && !e.published);
                else CHECK(e.published && !e.checks && !e.proof);
                ComPtr<ID3D11RenderTargetView> r;ComPtr<ID3D11DepthStencilView> dsv;
                dc->OMGetRenderTargets(1,&r,&dsv);CHECK(r.Get()==target.Get() && dsv.Get()==depth.Get());
            }
            CHECK(Read(native));
            for(UINT phase=0;phase<4;++phase) {
                Begin(k,phase,indexed,particle,alpha,!phase);
                if(indexed)dc->DrawIndexed(t.elements,0,0);else dc->Draw(t.count,0);
            }
            CHECK(Read(reference));CHECK(native==reference);
        }
        CHECK(Immutable(m.code[0]));
        Begin(0,1,false,false,false,true);
        const Permit expired{[](UINT64) noexcept {return false;},0};
        CHECK(!renderer.Take(dc.Get(),m.code[0],t,true,e,expired));
        CHECK(e.hr==E_ABORT && !e.submitted && !e.consumed);
        static UINT checks=0;checks=0;
        const Permit revoke{[](UINT64 stamp) noexcept {return ++checks<stamp;},shared?2u:3u};
        CHECK(!renderer.Take(dc.Get(),m.code[0],t,true,e,revoke));
        CHECK(e.hr==E_ABORT && e.submitted==!shared && !e.published && !e.consumed);
        dc->Draw(4,0);
        std::vector<BYTE> recovered,original;
        CHECK(Read(recovered));Begin(0,1,false,false,false,true);dc->Draw(4,0);
        CHECK(Read(original) && recovered==original && renderer.Reset());
        std::printf("native HDR, D32 and blending equivalent, bytes=%u\n",w*h*12*6);
        return true;
    }
};
#include "gpufx_ui12_trails_lit.inc"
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
    for(unsigned i=0;i<2;++i) {
        Fixture f;
        CHECK(f.Init(device.Get(),dc.Get(),material,i!=0));
        CHECK(f.Exercise(material));
        if(material.image)for(unsigned profile=0;profile<2;++profile) {
            LitFixture lit;
            CHECK(lit.Init(f,material,profile) && lit.CheckDraws(f));
        }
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
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(!MaterialRedirects() || !TrailContracts())return 1;
    if(argc>=2 && !std::wcscmp(argv[1],L"--contracts")) {
        if(argc==2)return 0;
        if(argc==4 && !std::wcscmp(argv[2],L"--native"))return NativeContracts(argv[3])?0:1;
        return 2;
    }
    bool debug=false;const wchar_t* path=nullptr;
    for(int i=1;i<argc;++i) {
        if(!std::wcscmp(argv[i],L"--debug"))debug=true;
        else if(!std::wcscmp(argv[i],L"--native") && i+1<argc)path=argv[++i];
        else return 2;
    }
    return Run(path,debug)?0:1;
}
