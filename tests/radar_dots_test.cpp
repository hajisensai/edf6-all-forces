// The radar's instanced dots against the stock way of drawing them, on WARP,
// sample by sample. radar_dots_test [EDF.dll] [--hardware]
//   no EDF.dll  the stock shaders are the two pairs below, rewritten from what the game's do
//   EDF.dll     the game's own shader bytes, and its dot function run on the same dots: every matrix, rectangle and line
//   --hardware  the same pictures on the default adapter, and the CPU time of both ways (the time printed, not judged)
#include "radar_dots_draw.h"
#include "radar_dots_shader.h"
#include <d3dcompiler.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
using Microsoft::WRL::ComPtr;
using namespace crew;
static int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)
#define HR(x) do{const HRESULT h_=(x);if(FAILED(h_)){std::printf("FAIL %d: %s %08lx\n",__LINE__,#x,h_);std::exit(1);}}while(0)

namespace {
const char kStock[]=R"(
cbuffer S:register(b0){float4 cam[38];}
cbuffer W:register(b1){float4 world[4];}
cbuffer U:register(b2){float4 colour;}
Texture2D<float4> icon:register(t0);SamplerState icons:register(s0);
struct P{float4 at:SV_Position;float2 uv:TEXCOORD0;float fade:FADE;};
P Base(float3 p){
 P o;precise float4 l=float4(p,1);
 precise float4 w=float4(dot(l,world[0]),dot(l,world[1]),dot(l,world[2]),1);
 precise float4 v=float4(dot(w,cam[0]),dot(w,cam[1]),dot(w,cam[2]),1);
 o.at=float4(dot(v,cam[8]),dot(v,cam[9]),dot(v,cam[10]),dot(v,cam[11]));
 float3 e=w.xyz-float3(cam[4].w,cam[5].w,cam[6].w);
 o.fade=1-(sqrt(dot(e,e))*cam[35].z+cam[35].w);o.uv=0;return o;}
P quadVs(float3 p:POSITION,float2 uv:TEXCOORD0){P o=Base(p);o.uv=uv;return o;}
P lineVs(float3 p:POSITION){return Base(p);}
float4 quadPs(P i):SV_Target{float4 c=icon.Sample(icons,i.uv)*colour;return float4(c.rgb,saturate(i.fade)*saturate(c.a));}
float4 linePs(P i):SV_Target{return float4(colour.rgb,saturate(i.fade)*saturate(colour.a));}
float4 fullVs(uint i:SV_VertexID):SV_Position{return float4(i&1?3:-1,i&2?-3:1,0,1);}
Texture2DMS<float4> samples:register(t0);cbuffer K:register(b0){uint which;}
float4 oneSample(float4 p:SV_Position):SV_Target{return samples.Load(int2(p.xy),which);}
)";
struct Blob { const void* data; std::size_t size; };
unsigned char* dll=nullptr;

struct Scene {
    const char* name;
    UINT width,height,samples;
    bool lineQuads;     // MultisampleEnable
    unsigned dots;
    bool pattern;       // a texture with colours of its own
    bool tilted;        // a perspective HUD
    float fade;
    unsigned seed;
    // The rest of what the game may have bound.
    D3D11_CULL_MODE cull=D3D11_CULL_NONE;
    bool counter=false;             // FrontCounterClockwise
    float left=0,top=0;             // the viewport's corner; it reaches the target's far one
    bool scissor=false,depth=false; // a rectangle across the picture; a depth plane through it, tested and not written
    // The state the batch leaves to the game: none of the dots after the first is its.
    bool Refused() const {
        return lineQuads || (cull==D3D11_CULL_BACK && counter) || (cull==D3D11_CULL_FRONT && !counter) ||
               left!=std::floor(left) || top!=std::floor(top);
    }
};
constexpr Scene kScenes[]={
    {"plain",1280,720,8,false,350,false,false,0,1},{"crowd",1280,720,8,false,1641,true,false,0,2},
    {"fading",1920,1080,8,false,350,true,false,.0004f,3},{"line quads",1280,720,8,true,350,true,false,0,4},
    {"one sample",1280,720,1,false,350,true,false,0,5},{"tilted",1280,720,8,false,200,true,true,.0002f,6},
    {"tilted line quads",1280,720,8,true,200,true,true,0,7},{"one dot",640,360,8,false,1,true,false,0,8},
    {"two dots",640,360,8,false,2,true,false,0,9},
    {"back culled",1280,720,8,false,350,true,false,0,10,D3D11_CULL_BACK},
    {"back culled, tilted",1280,720,8,false,200,true,true,0,11,D3D11_CULL_BACK},
    {"back culled, counter-clockwise",1280,720,8,false,350,true,false,0,12,D3D11_CULL_BACK,true},
    {"front culled",1280,720,8,false,350,true,false,0,13,D3D11_CULL_FRONT},
    {"right half",1280,720,8,false,350,true,false,0,14,D3D11_CULL_NONE,false,640,0},
    {"far corner, cut",1920,1080,8,false,350,true,false,0,15,D3D11_CULL_BACK,false,1111,333,true},
    {"between pixels",1280,720,8,false,350,true,false,0,16,D3D11_CULL_NONE,false,.5f,.25f},
    {"odd size",1277,717,8,false,350,true,false,0,17,D3D11_CULL_NONE,false,0,0},
    {"depth",1280,720,8,false,200,true,true,0,18,D3D11_CULL_NONE,false,0,0,false,true},
};
struct Input { std::vector<float> positions; float pose[16],centre[4]; float scale=0.6f,size=1.2f; };
Input Make(const Scene& s) {
    std::mt19937 bits(s.seed);
    const auto u=[&]{return static_cast<float>(bits()%200001)/100000.0f-1.0f;};
    Input in;
    for(unsigned k=0;k<s.dots;++k) {
        const float reach=k%5 ? 180.0f : 400.0f;   // some beyond the range
        float p[4]={u()*reach+1000,u()*(k%3 ? 60.0f : 250.0f)+50,u()*reach-500,1};   // some above the scale's end
        if(k==7){p[0]=1000;p[2]=-500;}             // on the centre: no angle
        if(k%11==3)p[1]=50;                        // no height: a line of no length
        in.positions.insert(in.positions.end(),p,p+4);
    }
    const float a=0.7f+static_cast<float>(s.seed),c=std::cos(a),n=std::sin(a);
    const float pose[16]={c,n,0,0,-n,c,0,0,0,0,1,0,0,0,0,1},centre[4]={1000,50,-500,1};
    std::memcpy(in.pose,pose,64);std::memcpy(in.centre,centre,16);
    return in;
}
const radar::Trig kTrig{[](float a,float b){return std::atan2(a,b);},[](float a){return std::sin(a);},[](float a){return std::cos(a);}};
std::vector<radar::Instance> Instances(const Scene& s,const Input& in) {
    std::vector<radar::Instance> out(s.dots);
    radar::Build({in.pose,in.centre,in.scale,in.size,static_cast<float>(s.width),static_cast<float>(s.height)},kTrig,in.positions.data(),s.dots,out.data());
    return out;
}

// The game's function 0x82A890 on the same dots, its draws caught.
struct Caught { float world[16],rect[4],uv[4],line[6]; };
std::vector<Caught> caught;
void* __fastcall Nothing() { return nullptr; }
void __fastcall CatchQuad(void*,void*,const float* world,const float*,const float* rect,const float* uv) {
    Caught c{};std::memcpy(c.world,world,64);std::memcpy(c.rect,rect,16);std::memcpy(c.uv,uv,16);caught.push_back(c);
}
void __fastcall CatchLine(void*,void*,const float*,const float*,int,const float* points,int,void*) { std::memcpy(caught.back().line,points,24); }
void Write(void* at,const void* bytes,std::size_t n) {
    DWORD old=0;
    if(VirtualProtect(at,n,PAGE_EXECUTE_READWRITE,&old)){std::memcpy(at,bytes,n);VirtualProtect(at,n,old,&old);}
}
void Jump(unsigned rva,void* to) {
    unsigned char b[12]={0x48,0xB8};std::memcpy(b+2,&to,8);b[10]=0xFF;b[11]=0xE0;Write(dll+rva,b,sizeof(b));
}
void Import(unsigned thunk,void* to) {   // jmp [rip+n]
    int n=0;std::memcpy(&n,dll+thunk+2,4);Write(dll+thunk+6+n,&to,8);
}
void Golden(const Scene& s,const Input& in,const std::vector<radar::Instance>& made) {
    static unsigned char hud[0x1000];
    std::memcpy(hud+0x8B0,&in.scale,4);std::memcpy(hud+0x8B4,&in.size,4);
    const struct { void* own; const float* data; std::uint64_t capacity,count; } list{nullptr,in.positions.data(),s.dots,s.dots};
    alignas(16) float pose[16],centre[4],colour[4]{1,1,1,1};
    std::memcpy(pose,in.pose,64);std::memcpy(centre,in.centre,16);
    caught.clear();
    reinterpret_cast<void(__fastcall*)(void*,void*,const void*,const float*,const float*,const float*)>(dll+0x82A890)(hud,hud,&list,pose,colour,centre);
    unsigned wrong=caught.size()!=made.size();
    for(std::size_t k=0;!wrong && k<caught.size();++k) {
        const Caught& c=caught[k];const radar::Instance& i=made[k];
        bool same=c.world[3]==0 && c.world[7]==0 && c.world[11]==0 && c.world[15]==1;
        for(int r=0;r<3;++r)for(int x=0;x<4;++x)same=same && !std::memcmp(&i.row[r][x],&c.world[x*4+r],4);
        const float h=std::fabs(i.half);
        same=same && c.rect[0]==-h && c.rect[1]==-h && c.rect[0]+c.rect[2]==h && c.rect[1]+c.rect[3]==h;
        const float in4[4]={0,0,.25f,.25f},out4[4]={.25f,.25f,.25f,-.25f};
        same=same && !std::memcmp(c.uv,i.half<0 ? out4 : in4,16);
        const float line[6]={i.row[0][3],i.row[1][3],0,i.row[0][3],i.foot,0};
        same=same && !std::memcmp(c.line,line,24);
        if(!same){++wrong;std::printf("%s: dot %zu is not the game's\n",s.name,k);}
    }
    CHECK(!wrong);
}
bool Prepare(const wchar_t* path) {
    dll=reinterpret_cast<unsigned char*>(LoadLibraryExW(path,nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!dll)return false;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(dll+reinterpret_cast<const IMAGE_DOS_HEADER*>(dll)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46)return false;
    Jump(0x115DA20,reinterpret_cast<void*>(&Nothing));Jump(0x115DB10,reinterpret_cast<void*>(&Nothing));
    Jump(0x1154E50,reinterpret_cast<void*>(&CatchQuad));Jump(0xC2FB0,reinterpret_cast<void*>(&CatchLine));
    Import(0x12DA90C,reinterpret_cast<void*>(kTrig.atan2));Import(0x12DA8B8,reinterpret_cast<void*>(kTrig.sin));Import(0x12DA8B2,reinterpret_cast<void*>(kTrig.cos));
    static unsigned char drawer[0x1000],inner[0x600];
    unsigned char* self=drawer;unsigned char* held=inner;
    std::memcpy(drawer+8,&held,8);Write(dll+0x2139A78,&self,8);
    return true;
}

struct Rig {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11VertexShader> quadVs,lineVs,fullVs;ComPtr<ID3D11PixelShader> quadPs,linePs,onePs;
    ComPtr<ID3D11InputLayout> quadLayout,lineLayout;
    ComPtr<ID3D11Buffer> ring,camera,world,user,which;
    ComPtr<ID3D11ShaderResourceView> icon[2];ComPtr<ID3D11SamplerState> filter;
    UINT cursor=0;
    radar::Batch batch;

    bool Open(bool warp,bool native) {
        const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        if(FAILED(D3D11CreateDevice(nullptr,warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE,nullptr,0,&level,1,D3D11_SDK_VERSION,&device,nullptr,&dc)))return false;
        std::vector<ComPtr<ID3DBlob>> keep;
        const auto code=[&](const char* entry,const char* profile,unsigned rva,std::size_t size) {
            if(native && rva)return Blob{dll+rva,size};
            ComPtr<ID3DBlob> b,e;
            if(FAILED(D3DCompile(kStock,sizeof(kStock)-1,"stock",nullptr,nullptr,entry,profile,dxbc::kFlags,0,&b,&e))) {
                std::printf("%s\n",e ? static_cast<const char*>(e->GetBufferPointer()) : entry);std::exit(1);
            }
            keep.push_back(b);
            return Blob{b->GetBufferPointer(),b->GetBufferSize()};
        };
        const Blob qv=code("quadVs","vs_5_0",0x1A79D40,3896),lv=code("lineVs","vs_5_0",0x1A3EBF0,3788),fv=code("fullVs","vs_5_0",0,0);
        const Blob qp=code("quadPs","ps_5_0",0x1A78940,1120),lp=code("linePs","ps_5_0",0x1A3D970,840),op=code("oneSample","ps_5_0",0,0);
        HR(device->CreateVertexShader(qv.data,qv.size,nullptr,&quadVs));HR(device->CreateVertexShader(lv.data,lv.size,nullptr,&lineVs));
        HR(device->CreateVertexShader(fv.data,fv.size,nullptr,&fullVs));HR(device->CreatePixelShader(qp.data,qp.size,nullptr,&quadPs));
        HR(device->CreatePixelShader(lp.data,lp.size,nullptr,&linePs));HR(device->CreatePixelShader(op.data,op.size,nullptr,&onePs));
        const D3D11_INPUT_ELEMENT_DESC e[]={{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0},{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12}};
        HR(device->CreateInputLayout(e,2,qv.data,qv.size,&quadLayout));HR(device->CreateInputLayout(e,1,lv.data,lv.size,&lineLayout));
        const auto buffer=[&](UINT size,UINT bind,bool dynamic,ComPtr<ID3D11Buffer>& out) {
            const D3D11_BUFFER_DESC d{size,dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT,bind,dynamic ? UINT(D3D11_CPU_ACCESS_WRITE) : 0u};
            HR(device->CreateBuffer(&d,nullptr,&out));
        };
        buffer(kRing,D3D11_BIND_VERTEX_BUFFER,true,ring);buffer(608,D3D11_BIND_CONSTANT_BUFFER,false,camera);
        buffer(64,D3D11_BIND_CONSTANT_BUFFER,false,world);buffer(16,D3D11_BIND_CONSTANT_BUFFER,false,user);buffer(16,D3D11_BIND_CONSTANT_BUFFER,false,which);
        for(unsigned k=0;k<2;++k) {
            std::vector<UINT> px(128*128);
            for(UINT y=0;y<128;++y)for(UINT x=0;x<128;++x) {
                const float r=std::hypot(static_cast<float>(x%32)-15.5f,static_cast<float>(y%32)-15.5f)/15;
                const UINT a=r<1 ? static_cast<UINT>(255*(1-r*r)) : 0;
                px[y*128+x]=(a<<24)|(k ? (x*7&255)|((y*5&255)<<8)|(((x^y)&255)<<16) : 0xFFFFFFu);
            }
            const D3D11_TEXTURE2D_DESC t{128,128,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_IMMUTABLE,D3D11_BIND_SHADER_RESOURCE};
            const D3D11_SUBRESOURCE_DATA init{px.data(),512,0};
            ComPtr<ID3D11Texture2D> q;HR(device->CreateTexture2D(&t,&init,&q));HR(device->CreateShaderResourceView(q.Get(),nullptr,&icon[k]));
        }
        const D3D11_SAMPLER_DESC s{D3D11_FILTER_MIN_MAG_MIP_LINEAR,D3D11_TEXTURE_ADDRESS_CLAMP,D3D11_TEXTURE_ADDRESS_CLAMP,D3D11_TEXTURE_ADDRESS_CLAMP,0,1,D3D11_COMPARISON_NEVER,{},0,1000};
        HR(device->CreateSamplerState(&s,&filter));
        CHECK(batch.Ready(dc.Get()));
        ComPtr<ID3D11DeviceContext> deferred;HR(device->CreateDeferredContext(0,&deferred));
        CHECK(!batch.Ready(deferred.Get()) && !batch.Ready(nullptr) && batch.Ready(dc.Get()));
        return true;
    }
    static constexpr UINT kRing=1u<<20;
    void Submit(const void* vertices,UINT count,UINT stride,bool quad,const float* matrix,const float* colour) {
        dc->UpdateSubresource(world.Get(),0,nullptr,matrix,0,0);dc->UpdateSubresource(user.Get(),0,nullptr,colour,0,0);
        dc->IASetInputLayout(quad ? quadLayout.Get() : lineLayout.Get());
        dc->IASetPrimitiveTopology(quad ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        dc->VSSetShader(quad ? quadVs.Get() : lineVs.Get(),nullptr,0);dc->PSSetShader(quad ? quadPs.Get() : linePs.Get(),nullptr,0);
        const UINT bytes=(count*stride+15)&~15u;
        const bool wrap=cursor+bytes>kRing || !cursor;
        if(wrap)cursor=0;
        D3D11_MAPPED_SUBRESOURCE m{};
        HR(dc->Map(ring.Get(),0,wrap ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE,0,&m));
        std::memcpy(static_cast<char*>(m.pData)+cursor,vertices,count*stride);dc->Unmap(ring.Get(),0);
        dc->IASetVertexBuffers(0,1,ring.GetAddressOf(),&stride,&cursor);cursor+=bytes;
        dc->Draw(count,0);
    }
    // One dot as the game submits it: the quad with its matrix, then the line in place.
    void Stock(const radar::Instance& i,const float* colour) {
        const float h=std::fabs(i.half),u=i.half<0 ? .25f : 0.0f,v=u,to=i.half<0 ? 0.0f : .25f;
        const float quad[]={h,-h,0,u+.25f,v,-h,-h,0,u,v,h,h,0,u+.25f,to,-h,h,0,u,to};
        float m[16];std::memcpy(m,i.row,48);const float last[4]={0,0,0,1};std::memcpy(m+12,last,16);
        Submit(quad,4,20,true,m,colour);
        const float same[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1},line[]={i.row[0][3],i.row[1][3],0,i.row[0][3],i.foot,0};
        Submit(line,2,12,false,same,colour);
    }
    // stock: every dot the game's way. Else the first that way, the rest by the batch.
    std::vector<UINT> Picture(const Scene& s,const Input& in,const std::vector<radar::Instance>& dots,bool stock,float nudge=0) {
        const DXGI_SAMPLE_DESC many{s.samples,s.samples>1 ? UINT(D3D11_STANDARD_MULTISAMPLE_PATTERN) : 0u};
        D3D11_TEXTURE2D_DESC t{s.width,s.height,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,many,D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE};
        ComPtr<ID3D11Texture2D> drawn,flat,copy;ComPtr<ID3D11RenderTargetView> target,out;ComPtr<ID3D11ShaderResourceView> source;
        HR(device->CreateTexture2D(&t,nullptr,&drawn));HR(device->CreateRenderTargetView(drawn.Get(),nullptr,&target));HR(device->CreateShaderResourceView(drawn.Get(),nullptr,&source));
        t.SampleDesc={1,0};HR(device->CreateTexture2D(&t,nullptr,&flat));HR(device->CreateRenderTargetView(flat.Get(),nullptr,&out));
        t.Usage=D3D11_USAGE_STAGING;t.BindFlags=0;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HR(device->CreateTexture2D(&t,nullptr,&copy));
        const float ground[]={.2f,.3f,.4f,.5f};dc->ClearRenderTargetView(target.Get(),ground);
        const D3D11_VIEWPORT view{s.left,s.top,static_cast<float>(s.width)-s.left,static_cast<float>(s.height)-s.top,0,1};dc->RSSetViewports(1,&view);
        const LONG w=static_cast<LONG>(s.width),h=static_cast<LONG>(s.height);
        const D3D11_RECT cut{w*5/8,h*2/5,w*7/8,h*4/5};dc->RSSetScissorRects(1,&cut);
        D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID,s.cull,s.counter};rd.DepthClipEnable=TRUE;rd.ScissorEnable=s.scissor;rd.MultisampleEnable=s.lineQuads;
        ComPtr<ID3D11RasterizerState> raster;HR(device->CreateRasterizerState(&rd,&raster));dc->RSSetState(raster.Get());
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0]={TRUE,D3D11_BLEND_SRC_ALPHA,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD,D3D11_BLEND_SRC_ALPHA,D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_OP_ADD,15};
        ComPtr<ID3D11BlendState> blend;HR(device->CreateBlendState(&bd,&blend));dc->OMSetBlendState(blend.Get(),nullptr,~0u);
        float cam[38][4]{};
        const auto row=[&](int i,float x,float y,float z,float w){cam[i][0]=x;cam[i][1]=y;cam[i][2]=z;cam[i][3]=w;};
        const float c=s.tilted ? std::cos(.35f) : 1.0f,n=s.tilted ? std::sin(.35f) : 0.0f;
        row(0,c,0,n,-150*c+3.37f+nudge);row(1,n*.3f,1,0,-150);row(2,-n,0,c,s.tilted ? 600.0f : 1.0f);
        row(4,1,0,0,0);row(5,0,1,0,0);row(6,0,0,1,0);
        if(s.tilted){row(8,1.7f,0,0,0);row(9,0,-3,0,0);row(10,0,0,1.001f,-1);row(11,0,0,1,0);}
        else{row(8,2/480.0f,0,0,.0123f);row(9,0,-2/270.0f,0,-.0071f);row(10,0,0,.001f,0);row(11,0,0,0,1);}
        row(35,0,0,s.fade,0);
        dc->UpdateSubresource(camera.Get(),0,nullptr,cam,0,0);
        ID3D11Buffer* constants[]={camera.Get(),world.Get()};
        dc->VSSetConstantBuffers(0,2,constants);dc->PSSetConstantBuffers(2,1,user.GetAddressOf());
        dc->PSSetShaderResources(0,1,icon[s.pattern].GetAddressOf());dc->PSSetSamplers(0,1,filter.GetAddressOf());
        ComPtr<ID3D11Texture2D> deep;ComPtr<ID3D11DepthStencilView> plane;ComPtr<ID3D11DepthStencilState> behind;
        if(s.depth) {
            const D3D11_TEXTURE2D_DESC z{s.width,s.height,1,1,DXGI_FORMAT_D32_FLOAT,many,D3D11_USAGE_DEFAULT,D3D11_BIND_DEPTH_STENCIL};
            HR(device->CreateTexture2D(&z,nullptr,&deep));HR(device->CreateDepthStencilView(deep.Get(),nullptr,&plane));
            dc->ClearDepthStencilView(plane.Get(),D3D11_CLEAR_DEPTH,.99933f,0);
            const D3D11_DEPTH_STENCIL_DESC test{TRUE,D3D11_DEPTH_WRITE_MASK_ZERO,D3D11_COMPARISON_LESS_EQUAL};
            HR(device->CreateDepthStencilState(&test,&behind));dc->OMSetDepthStencilState(behind.Get(),0);
        }
        dc->OMSetRenderTargets(1,target.GetAddressOf(),plane.Get());
        const float colour[]={1,.25f,.6f,s.pattern ? .6f : 1.0f};
        if(stock)for(const auto& i:dots)Stock(i,colour);
        else {
            Stock(dots[0],colour);
            for(std::size_t k=1+batch.Draw({in.pose,in.centre,in.scale,in.size,0,0},kTrig,in.positions.data()+4,s.dots-1);k<dots.size();++k)Stock(dots[k],colour);
        }
        dc->RSSetState(nullptr);dc->OMSetBlendState(nullptr,nullptr,~0u);
        const D3D11_VIEWPORT whole{0,0,static_cast<float>(s.width),static_cast<float>(s.height),0,1};dc->RSSetViewports(1,&whole);
        dc->OMSetDepthStencilState(nullptr,0);
        std::vector<UINT> all;
        for(UINT k=0;k<s.samples;++k) {
            if(s.samples==1)dc->CopyResource(copy.Get(),drawn.Get());
            else {
                dc->OMSetRenderTargets(1,out.GetAddressOf(),nullptr);dc->PSSetShaderResources(0,1,source.GetAddressOf());
                const UINT q[4]={k};dc->UpdateSubresource(which.Get(),0,nullptr,q,0,0);dc->PSSetConstantBuffers(0,1,which.GetAddressOf());
                dc->VSSetShader(fullVs.Get(),nullptr,0);dc->PSSetShader(onePs.Get(),nullptr,0);dc->IASetInputLayout(nullptr);
                dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);dc->Draw(3,0);dc->CopyResource(copy.Get(),flat.Get());
            }
            D3D11_MAPPED_SUBRESOURCE m{};HR(dc->Map(copy.Get(),0,D3D11_MAP_READ,0,&m));
            for(UINT y=0;y<s.height;++y){const auto* p=reinterpret_cast<const UINT*>(static_cast<const char*>(m.pData)+y*m.RowPitch);all.insert(all.end(),p,p+s.width);}
            dc->Unmap(copy.Get(),0);
        }
        dc->ClearState();
        return all;
    }
};
struct Difference { std::size_t lit=0,samples=0; int peak=0; };
Difference Compare(const std::vector<UINT>& a,const std::vector<UINT>& b) {
    Difference d;
    if(a.size()!=b.size()){d.samples=~std::size_t{};return d;}
    for(std::size_t i=0;i<a.size();++i) {
        d.lit+=a[i]!=a[0];
        if(a[i]==b[i])continue;
        ++d.samples;
        for(int k=0;k<32;k+=8)d.peak=(std::max)(d.peak,std::abs(static_cast<int>(a[i]>>k&255)-static_cast<int>(b[i]>>k&255)));
    }
    return d;
}
void Pictures(bool warp,bool native) {
    Rig rig;
    if(!rig.Open(warp,native)){std::printf("no %s device\n",warp ? "WARP" : "hardware");CHECK(!warp);return;}
    for(const Scene& s:kScenes) {
        const Input in=Make(s);const auto dots=Instances(s,in);
        const auto stock=rig.Picture(s,in,dots,true);
        const auto before=rig.batch.Drawn();
        const Difference d=Compare(stock,rig.Picture(s,in,dots,false));
        std::printf("%s %s %s: lit=%zu different=%zu peak=%d draws=%llu\n",warp ? "WARP" : "hardware",native ? "game shaders" : "rewritten shaders",
                    s.name,d.lit,d.samples,d.peak,rig.batch.Drawn()-before);
        CHECK(d.lit>100 && rig.batch.Drawn()-before==(s.dots>1 && !s.Refused() ? 1u : 0u));
        if(warp || (s.Refused() && !s.lineQuads))CHECK(d.samples==0);
        // A GPU does not light the same samples twice for the same wide lines (RTX 5090: two stock pictures differ in
        // hundreds), so there the count above is the check: every dot was the game's.
        else if(!s.lineQuads)CHECK(d.samples*1000<=d.lit && d.peak<=1);   // another maker's rounding of the fade
    }
    // The comparison sees a dot moved by a quarter of a pixel.
    const Scene& s=kScenes[0];const Input in=Make(s);const auto dots=Instances(s,in);
    CHECK(Compare(rig.Picture(s,in,dots,true),rig.Picture(s,in,dots,true,.1f)).samples>1000);
}
void Time(bool native) {
    Rig rig;
    if(!rig.Open(false,native))return;
    LARGE_INTEGER f;QueryPerformanceFrequency(&f);
    const auto now=[&]{LARGE_INTEGER t;QueryPerformanceCounter(&t);return static_cast<double>(t.QuadPart)*1e6/static_cast<double>(f.QuadPart);};
    for(unsigned which:{0u,1u}) {
        const Scene& s=kScenes[which];const Input in=Make(s);const auto dots=Instances(s,in);
        const D3D11_TEXTURE2D_DESC t{1920,1080,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{8,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET};
        ComPtr<ID3D11Texture2D> image;ComPtr<ID3D11RenderTargetView> target;
        HR(rig.device->CreateTexture2D(&t,nullptr,&image));HR(rig.device->CreateRenderTargetView(image.Get(),nullptr,&target));
        D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID,D3D11_CULL_NONE};rd.DepthClipEnable=TRUE;
        ComPtr<ID3D11RasterizerState> raster;HR(rig.device->CreateRasterizerState(&rd,&raster));rig.dc->RSSetState(raster.Get());
        const D3D11_VIEWPORT view{0,0,1920,1080,0,1};rig.dc->RSSetViewports(1,&view);rig.dc->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
        const float colour[4]={1,1,1,1};
        std::vector<double> stock,batched;
        for(int frame=0;frame<400;++frame) {
            const double a=now();
            for(const auto& i:dots)rig.Stock(i,colour);
            const double b=now();
            for(unsigned group=0;group<6;++group) {   // the lists the radar has: six colours
                const unsigned n=s.dots/6,at=group*n;
                rig.Stock(dots[at],colour);
                CHECK(rig.batch.Draw({in.pose,in.centre,in.scale,in.size,0,0},kTrig,in.positions.data()+4*(at+1),n-1)==n-1);
            }
            const double c=now();
            stock.push_back(b-a);batched.push_back(c-b);
            rig.dc->Flush();
            if(frame%4==3) {
                const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};ComPtr<ID3D11Query> done;HR(rig.device->CreateQuery(&q,&done));
                rig.dc->End(done.Get());BOOL yes=FALSE;while(rig.dc->GetData(done.Get(),&yes,sizeof(yes),0)==S_FALSE)SwitchToThread();
            }
        }
        const auto middle=[](std::vector<double>& v){std::sort(v.begin(),v.end());return v[v.size()/2];};
        std::printf("CPU, %u dots: %.1f us the game's API calls alone, %.1f us batched with its arithmetic\n",s.dots,middle(stock),middle(batched));
    }
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    bool hardware=false,native=false;
    for(int i=1;i<argc;++i) {
        if(!std::wcscmp(argv[i],L"--hardware"))hardware=true;
        else if(argv[i][0]) {
            if(!Prepare(argv[i])){std::printf("not the supported EDF.dll\n");return 1;}
            native=true;
        }
    }
    if(native)for(const Scene& s:kScenes){const Input in=Make(s);Golden(s,in,Instances(s,in));}
    Pictures(true,false);
    if(native)Pictures(true,true);
    if(hardware){Pictures(false,native);Time(native);}
    std::printf("checks=%d failures=%d\n",checks,failures);
    return failures!=0;
}
