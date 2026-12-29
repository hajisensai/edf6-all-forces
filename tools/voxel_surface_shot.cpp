// Pictures of a broken building without the game: the real plan and compute shaders (src/voxel_surface*.cpp) over the test's
// building (tests/voxel_surface_scene.h), drawn on WARP with a sun, its shadow and a sky, from a few places. Run through
// tools/voxel_surface_shot.py, which makes the textures and turns the raw pictures into PNG.
//   voxel_surface_shot <dir> [stock|soot|figures|day]   a mark on the block's first hole: the stock's (<dir>/mark_colour.rgba, mark_height.rgba) or ours;
//                                 figures: how far each pixel's surface stands out of that wall, and its tile, for tools that measure
//                                 day: under the game's own sun, no mark
//                                 reads <dir>/<name>.rgba (u32 width, u32 height, texels), writes <dir>/<view>.raw (the same)
#include "../tests/voxel_surface_scene.h"
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <wrl/client.h>
#include <array>
#include <cstdio>
#include <memory>
#include <string>

using Microsoft::WRL::ComPtr;
using namespace crew::voxel;
using namespace DirectX;

namespace {
constexpr UINT kWidth=1600,kHeight=1000,kShadow=4096,kSamples=4;
ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;

const char kShader[]=
#include "../src/gpufx/gpufx_soot.inc"
R"(
cbuffer View : register(b0) { row_major float4x4 g_view,g_sun;float4 g_eye;float4 g_way;float4 g_mark;float4 g_markWay; };   // mark: where, size; way, 1 the stock mark, 2 ours
Texture2D MarkColour : register(t4);Texture2D MarkHeight : register(t5);
Texture2D Albedo : register(t0);Texture2D Bumps : register(t1);Texture2D Rmo : register(t2);Texture2D Shadow : register(t3);
SamplerState Wrap : register(s0);SamplerComparisonState Compare : register(s1);
struct V { float3 b : BINORMAL;float3 t : TANGENT;float3 n : NORMAL;float3 p : POSITION;float2 uv : TEXCOORD; };
struct P { float4 at : SV_Position;float3 b : BINORMAL;float3 t : TANGENT;float3 n : NORMAL;float3 p : POSITION;float2 uv : TEXCOORD; };
P Vs(V v) { P o;o.at=mul(float4(v.p,1),g_view);o.b=v.b;o.t=v.t;o.n=v.n;o.p=v.p;o.uv=v.uv;return o; }
float4 VsSun(V v) : SV_Position { return mul(float4(v.p,1),g_sun); }
float4 Ps(P i) : SV_Target {
    float3 albedo=pow(Albedo.Sample(Wrap,i.uv).rgb,2.2),bump=Bumps.Sample(Wrap,i.uv).rgb*2-1,rmo=Rmo.Sample(Wrap,i.uv).rgb;
    float3 away=i.p-g_mark.xyz,up=g_markWay.xyz;float dim=1;
    float3 flat_=normalize(cross(ddx(i.p),ddy(i.p)));
    if(g_markWay.w==1) {
        // The stock's picture, laid along its way; its relief is not drawn, so this is it at its best.
        float3 u=normalize(cross(float3(0,1,0),up)),v=cross(up,u);
        float2 at=float2(dot(away,u),-dot(away,v))/(2*g_mark.w)+0.5;
        if(all(at>0) && all(at<1) && abs(dot(away,up))<g_mark.w && MarkHeight.SampleLevel(Wrap,at,1).r<0.95)albedo=pow(MarkColour.SampleLevel(Wrap,at,1).rgb,2.2);
    } else if(g_markWay.w==2)dim=1-SootDark(away,flat_,up,g_mark.w,0.75,1,length(i.p-g_eye.xyz)*0.00104);
    if(g_markWay.w==3) {        // no picture but figures: metres before the wall (128: on it, 1/500 m each), the atlas's tile + 1
        uint2 size;Albedo.GetDimensions(size.x,size.y);
        uint2 tile=uint2(i.uv*float2(4,2));
        return float4(saturate((dot(away,up)*500+128)/255),size.x==2048 && size.y==1024 ? (tile.x+tile.y*4+1)/255.0 : 0,0,1);
    }
    float3 n=normalize(i.t*bump.x+i.b*bump.y+i.n*bump.z),v=normalize(g_eye.xyz-i.p),l=g_way.xyz,h=normalize(v+l);
    float4 s=mul(float4(i.p+i.n*0.04,1),g_sun);
    float lit=0;
    [unroll] for(int y=-1;y<=1;++y)[unroll] for(int x=-1;x<=1;++x)
        lit+=Shadow.SampleCmpLevelZero(Compare,float2(s.x,-s.y)*0.5+0.5+float2(x,y)/4096.0,s.z-0.0006);
    lit*=saturate(dot(i.n,l)*20)/9;
    float a=rmo.x*rmo.x,nh=saturate(dot(n,h)),d=nh*nh*(a*a-1)+1;
    float spec=a*a/(3.14159*d*d)*0.04;
    float3 sky=lerp(float3(0.17,0.16,0.15),float3(0.42,0.5,0.62),n.y*0.5+0.5)*rmo.z;
    // Rooms get less sky: a stand-in for what the game's own ambient occlusion does.
    float3 colour=albedo*(sky*0.62+lit*saturate(dot(n,l))*float3(3.0,2.8,2.5))+lit*saturate(dot(n,l))*spec*2.0;
    // As much sun as the game's clear day has (a wall lit square on comes out nine times its albedo) and nothing to take it down after:
    // what is clipped here is plain white there.
    if(g_way.w==1)colour=(albedo*(sky*0.62+lit*saturate(dot(n,l))*float3(9.4,9,8.4))+lit*saturate(dot(n,l))*spec*28)*dim;
    else colour=colour/(colour+0.75)*1.35*dim;
    return float4(pow(saturate(colour),1/2.2),1);
}
)";

[[noreturn]] void Stop(const char* why) { std::printf("voxel_surface_shot: %s\n",why);std::exit(1); }
void Must(HRESULT r,const char* what) { if(FAILED(r))Stop(what); }

ComPtr<ID3D11ShaderResourceView> Texture(const std::string& path) {
    std::FILE* f=nullptr;
    if(fopen_s(&f,path.c_str(),"rb") || !f)Stop(path.c_str());
    std::uint32_t size[2]{};
    if(std::fread(size,4,2,f)!=2)Stop("a texture's size");
    std::vector<unsigned char> px(std::size_t{size[0]}*size[1]*4);
    if(std::fread(px.data(),1,px.size(),f)!=px.size())Stop("a texture's texels");
    std::fclose(f);
    D3D11_TEXTURE2D_DESC d{};
    d.Width=size[0];d.Height=size[1];d.MipLevels=0;d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
    d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ComPtr<ID3D11Texture2D> t;ComPtr<ID3D11ShaderResourceView> v;
    Must(g_device->CreateTexture2D(&d,nullptr,&t),"a texture");
    g_context->UpdateSubresource(t.Get(),0,nullptr,px.data(),size[0]*4,0);
    Must(g_device->CreateShaderResourceView(t.Get(),nullptr,&v),"a texture's view");
    g_context->GenerateMips(v.Get());
    return v;
}
ComPtr<ID3DBlob> Compile(const char* entry,const char* target) {
    ComPtr<ID3DBlob> code,errors;
    const HRESULT r=D3DCompile(kShader,sizeof(kShader)-1,"shot",nullptr,nullptr,entry,target,D3DCOMPILE_ENABLE_STRICTNESS,0,&code,&errors);
    if(FAILED(r) && errors)std::printf("%s\n",static_cast<const char*>(errors->GetBufferPointer()));
    Must(r,"a shader");
    return code;
}
ComPtr<ID3D11Buffer> Fixed(const void* data,std::size_t bytes,UINT bind) {
    D3D11_BUFFER_DESC d{};d.ByteWidth=static_cast<UINT>(bytes);d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=bind;
    D3D11_SUBRESOURCE_DATA s{};s.pSysMem=data;
    ComPtr<ID3D11Buffer> b;
    Must(g_device->CreateBuffer(&d,&s,&b),"a buffer");
    return b;
}
struct Constants { XMFLOAT4X4 view,sun;XMFLOAT4 eye,way,mark,markWay; };
struct Shot { const char* name;float eye[3],at[3],angle; };
// A building after its hits, and where it is looked at from.
struct Stage {
    scene::Building b;
    std::shared_ptr<const Shell> shell;
    std::unique_ptr<Surface> surface=std::make_unique<Surface>();
    SurfaceMemory memory;
    std::vector<Shot> shots;
    float mark[4]{};                                    // a blast's: where, its stock mark's size
    float reach=28;                                     // m: half the width the sun's map covers
    // A version of it, as the runtime makes them one after another.
    void Show(const std::vector<ChunkId>& faces) {
        const auto plan=std::make_shared<SurfacePlan>();
        PlanSurface(b.grid,shell.get(),faces,&memory,plan.get());
        if(!surface->Build(g_context.Get(),{std::make_shared<const Grid>(b.grid),shell,std::make_shared<const std::vector<StockMesh>>(b.meshes),scene::Generated(),plan}))
            Stop(Surface::Failure() ? Surface::Failure() : "the surface");
        surface->Flip();
    }
    void Hit(float x,float y,float z,float radius) {
        Dirty dirty;
        scene::Hole(b.grid,{x,y,z},radius,&dirty);
        Show(dirty.faces);
    }
};
Stage Begin(scene::Building b) {
    Stage s;
    s.b=std::move(b);
    const auto shell=std::make_shared<Shell>();
    if(!CutShell(s.b.grid,s.b.meshes,shell.get()))Stop("the shell");
    s.shell=shell;
    const Int3 chunks=s.b.grid.Chunks();
    std::vector<ChunkId> all;
    for(ChunkId c=0;c<static_cast<ChunkId>(chunks.x*chunks.y*chunks.z);++c)all.push_back(c);
    s.Show(all);
    return s;
}
// Hit by a rocket in the front, a tank's shells below, something big at the corner; a heap at the foot of the wall.
Stage Block() {
    Stage s=Begin(scene::Make(48,32,5,0.3f,scene::Generated()));
    const float* const h=s.b.high;const float z=h[2];
    s.Hit(h[0]-0.5f,11.5f,z-0.5f,5.2f);s.Hit(-4.5f,7.3f,z,2.6f);
    s.mark[0]=-4.5f;s.mark[1]=7.3f;s.mark[2]=z;s.mark[3]=5.2f;
    s.Hit(1.5f,1.7f,z,1.5f);s.Hit(-6,h[1],-2,2.8f);
    Grid& grid=s.b.grid;
    for(int y=0;y<5;++y)for(int k=grid.size.z-kMargin-6;k<grid.size.z;++k)for(int x=30;x<47;++x) {
        const std::size_t i=grid.Index(x,y,k);
        const int away=std::abs(x-38)+(std::max)(0,k-(grid.size.z-3))*2;
        if(!IsSolid(grid.cells[i]) && y*2+away<9+static_cast<int>(LatticeHash({x,0,k},9)%3u)){grid.cells[i]=Solid(Material::rubble,y==0);grid.health[i]=kWhole;}
    }
    ++grid.version;
    Dirty dirty;
    scene::Touch(grid,{30,0,grid.size.z-kMargin-6},{47,5,grid.size.z},&dirty);
    s.Show(dirty.faces);
    s.shots={{"overview",{17,14,z+17},{1,6.5f,0},50},{"corner",{h[0]+5.5f,12.5f,z+6.5f},{h[0]-2.5f,10.0f,z-2.5f},55},
        {"front",{-2.5f,7.5f,z+6.5f},{-4.5f,7.2f,z-1},55},{"wide",{-3.5f,6.5f,z+11},{-4.0f,6.2f,z-1},55},{"closeup",{-6.2f,8.2f,z+2.4f},{-4.0f,6.4f,z-1.2f},55},
        {"street",{4,1.7f,z+5},{1,2.2f,z-2},60},{"heap",{9.5f,3.2f,z+5},{6,1.0f,z-0.5f},55},{"roof",{-1,h[1]+5,5.5f},{-6,h[1]-1,-2},55}};
    return s;
}
// An L of 30 degrees across the lattice: every wall of it a flight of steps in the cells.
Stage Slanted() {
    Stage s=Begin(scene::MakeOutline(scene::Turned({{-10,7},{10,7},{10,-7},{1,-7},{1,0},{-10,0}},30,0,0),4,0,scene::Generated()));
    // A point of the front wall: `along` it from its middle, `out` before it.
    const auto at=[](float along,float y,float out) { const float c=0.8660254f,d=0.5f;return std::array<float,3>{along*c-(7+out)*d,y,along*d+(7+out)*c}; };
    const auto one=at(-3,6.5f,0),two=at(9.8f,9.5f,0);
    s.Hit(one[0],one[1],one[2],2.6f);s.Hit(two[0],two[1],two[2],3.4f);
    const auto shot=[&](const char* name,std::array<float,3> eye,std::array<float,3> to,float angle) { s.shots.push_back({name,{eye[0],eye[1],eye[2]},{to[0],to[1],to[2]},angle}); };
    shot("slanted",at(2,9,17),at(2,5.5f,0),55);shot("slanted_hole",at(-1.2f,7,5),at(-3,6.3f,-1),55);shot("slanted_corner",at(14,11,6),at(9,8.8f,-1.5f),55);
    return s;
}
// 46 m wide, 16 storeys, twelve rockets of 4 m.
Stage Tower() {
    Stage s=Begin(scene::Make(92,92,16,0.3f,scene::Generated()));
    const float z=s.b.high[2],x=s.b.high[0],top=s.b.high[1];
    const float hits[12][4]={{0,12,z,4},{-14,30,z,4},{9,24,z,4},{x,34,8,4},{x,18,-3,4},{4,38,z,4},{-4,19,z,4},{x-1,44,z-1,4},{15,9,z,4},{-9,40,z,4},{0,top,0,4},{3,27,z,4}};
    for(const auto& h:hits)s.Hit(h[0],h[1],h[2],h[3]);
    s.shots={{"tower",{34,26,z+44},{2,24,0},55},{"tower_hole",{6,27,z+11},{5,25,z-3},60}};
    s.reach=52;
    return s;
}
}  // namespace

int main(int argc,char** argv) {
    const std::string what=argc<3 ? "" : argv[2];
    const bool day=what=="day";
    const int mark=what.empty() || day ? 0 : what=="stock" ? 1 : what=="figures" ? 3 : 2;
    if(argc<2)Stop("voxel_surface_shot <dir>");
    const std::string dir=argv[1];
    D3D_FEATURE_LEVEL level{};
    Must(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&g_device,&level,&g_context),"no WARP device");
    if(!Surface::InitDevice(g_device.Get()))Stop(Surface::Failure());

    const VertexLayout layout=scene::Generated();
    // The ground, in the same layout.
    StockMesh ground;ground.layout=layout;
    const float g=160,p[4][3]={{-g,0.02f,g},{g,0.02f,g},{g,0.02f,-g},{-g,0.02f,-g}},n[3]={0,1,0},t[3]={1,0,0},uv[4][2]={{0,80},{80,80},{80,0},{0,0}};
    scene::Quad(ground,p,n,t,uv);
    const auto groundVertices=Fixed(ground.vertices.data(),ground.vertices.size(),D3D11_BIND_VERTEX_BUFFER);
    const auto groundIndices=Fixed(ground.indices.data(),ground.indices.size()*4,D3D11_BIND_INDEX_BUFFER);

    const ComPtr<ID3D11ShaderResourceView> wall=Texture(dir+"/wall.rgba"),roofing=Texture(dir+"/roof.rgba"),flat=Texture(dir+"/flat_n.rgba"),
        plain=Texture(dir+"/flat_rmo.rgba"),street=Texture(dir+"/ground.rgba"),albedo=Texture(dir+"/fracture.rgba"),
        bumps=Texture(dir+"/fracture_n.rgba"),rmo=Texture(dir+"/fracture_rmo.rgba");
    const auto vs=Compile("Vs","vs_5_0"),sunVs=Compile("VsSun","vs_5_0"),ps=Compile("Ps","ps_5_0");
    ComPtr<ID3D11VertexShader> draw,cast;ComPtr<ID3D11PixelShader> paint;
    Must(g_device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&draw),"vs");
    Must(g_device->CreateVertexShader(sunVs->GetBufferPointer(),sunVs->GetBufferSize(),nullptr,&cast),"vs");
    Must(g_device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&paint),"ps");
    const D3D11_INPUT_ELEMENT_DESC elements[]={{"BINORMAL",0,DXGI_FORMAT_R16G16B16A16_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TANGENT",0,DXGI_FORMAT_R16G16B16A16_FLOAT,0,8,D3D11_INPUT_PER_VERTEX_DATA,0},{"NORMAL",0,DXGI_FORMAT_R16G16B16A16_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,36,D3D11_INPUT_PER_VERTEX_DATA,0}};
    ComPtr<ID3D11InputLayout> input;
    Must(g_device->CreateInputLayout(elements,5,vs->GetBufferPointer(),vs->GetBufferSize(),&input),"layout");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_ANISOTROPIC;sd.MaxAnisotropy=8;sd.MaxLOD=D3D11_FLOAT32_MAX;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
    ComPtr<ID3D11SamplerState> samplers[2];
    Must(g_device->CreateSamplerState(&sd,&samplers[0]),"sampler");
    sd.Filter=D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;sd.ComparisonFunc=D3D11_COMPARISON_LESS_EQUAL;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    Must(g_device->CreateSamplerState(&sd,&samplers[1]),"sampler");
    // Back faces are not drawn, as in the game: a face the wrong way round shows as a hole.
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_BACK;rd.FrontCounterClockwise=TRUE;rd.DepthClipEnable=TRUE;rd.MultisampleEnable=TRUE;
    ComPtr<ID3D11RasterizerState> raster;
    Must(g_device->CreateRasterizerState(&rd,&raster),"raster");

    const auto target=[&](UINT w,UINT h,DXGI_FORMAT format,UINT bind,UINT samples) {
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=1;d.ArraySize=1;d.Format=format;d.SampleDesc.Count=samples;d.BindFlags=bind;
        ComPtr<ID3D11Texture2D> made;Must(g_device->CreateTexture2D(&d,nullptr,&made),"a target");return made;
    };
    const auto shadow=target(kShadow,kShadow,DXGI_FORMAT_R32_TYPELESS,D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE,1);
    const auto colour=target(kWidth,kHeight,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_RENDER_TARGET,kSamples),depth=target(kWidth,kHeight,DXGI_FORMAT_D32_FLOAT,D3D11_BIND_DEPTH_STENCIL,kSamples);
    const auto resolved=target(kWidth,kHeight,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_RENDER_TARGET,1);
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D32_FLOAT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=DXGI_FORMAT_R32_FLOAT;sv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
    ComPtr<ID3D11DepthStencilView> shadowDepth,sceneDepth;ComPtr<ID3D11ShaderResourceView> shadowView;ComPtr<ID3D11RenderTargetView> sceneColour;
    Must(g_device->CreateDepthStencilView(shadow.Get(),&dv,&shadowDepth),"dsv");
    Must(g_device->CreateShaderResourceView(shadow.Get(),&sv,&shadowView),"srv");
    Must(g_device->CreateDepthStencilView(depth.Get(),nullptr,&sceneDepth),"dsv");
    Must(g_device->CreateRenderTargetView(colour.Get(),nullptr,&sceneColour),"rtv");
    D3D11_BUFFER_DESC cd{};cd.ByteWidth=sizeof(Constants);cd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> constants;
    Must(g_device->CreateBuffer(&cd,nullptr,&constants),"constants");

    const auto everything=[&](const SurfaceDraws& shown,bool textured) {
        const auto one=[&](ID3D11Buffer* vertices,ID3D11Buffer* indices,UINT count,UINT first,INT base,ID3D11ShaderResourceView* a,ID3D11ShaderResourceView* bump,ID3D11ShaderResourceView* r) {
            const UINT stride=64,offset=0;
            g_context->IASetVertexBuffers(0,1,&vertices,&stride,&offset);
            g_context->IASetIndexBuffer(indices,DXGI_FORMAT_R32_UINT,0);
            if(textured){ID3D11ShaderResourceView* views[3]={a,bump,r};g_context->PSSetShaderResources(0,3,views);}
            g_context->DrawIndexed(count,first,base);
        };
        for(const DrawRange& r:shown.Ranges()) {
            const bool inside=r.mesh==kInsideMesh;
            one(r.vertices,r.indices,r.indexCount,r.firstIndex,r.baseVertex,inside ? albedo.Get() : r.mesh==0 ? wall.Get() : roofing.Get(),
                inside ? bumps.Get() : flat.Get(),inside ? rmo.Get() : plain.Get());
        }
        one(groundVertices.Get(),groundIndices.Get(),6,0,0,street.Get(),flat.Get(),plain.Get());
    };
    Constants c{};
    if(mark==1) {
        ID3D11ShaderResourceView* const v[2]={Texture(dir+"/mark_colour.rgba").Detach(),Texture(dir+"/mark_height.rgba").Detach()};      // for the run
        g_context->PSSetShaderResources(4,2,v);
    }
    const XMVECTOR way=XMVector3Normalize(XMVectorSet(0.55f,0.75f,0.62f,0));
    XMStoreFloat4(&c.way,way);
    c.way.w=day ? 1.0f : 0.0f;
    g_context->VSSetConstantBuffers(0,1,constants.GetAddressOf());g_context->PSSetConstantBuffers(0,1,constants.GetAddressOf());
    ID3D11SamplerState* ss[2]={samplers[0].Get(),samplers[1].Get()};
    g_context->PSSetSamplers(0,2,ss);g_context->RSSetState(raster.Get());
    const auto port=[&](UINT w,UINT h){const D3D11_VIEWPORT v{0,0,static_cast<float>(w),static_cast<float>(h),0,1};g_context->RSSetViewports(1,&v);};
    std::size_t pictures=0;
    for(const auto make:{&Block,&Slanted,&Tower}) {
        const Stage stage=make();
        c.mark={stage.mark[0],stage.mark[1],stage.mark[2],stage.mark[3]};
        c.markWay={0,0,1,stage.mark[3]>0 ? static_cast<float>(mark) : 0.0f};
        const auto shown=stage.surface->Shown();
        const float wide=stage.reach*2;
        XMStoreFloat4x4(&c.sun,XMMatrixLookAtRH(XMVectorScale(way,wide),XMVectorZero(),XMVectorSet(0,1,0,0))*XMMatrixOrthographicRH(wide,wide,1,wide*2));
        g_context->IASetInputLayout(input.Get());
        g_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11ShaderResourceView* none=nullptr;
        g_context->PSSetShaderResources(3,1,&none);
        port(kShadow,kShadow);
        g_context->UpdateSubresource(constants.Get(),0,nullptr,&c,0,0);
        g_context->ClearDepthStencilView(shadowDepth.Get(),D3D11_CLEAR_DEPTH,1,0);
        g_context->OMSetRenderTargets(0,nullptr,shadowDepth.Get());
        g_context->VSSetShader(cast.Get(),nullptr,0);
        everything(*shown,false);

        for(const Shot& s:stage.shots) {
            const XMVECTOR eye=XMVectorSet(s.eye[0],s.eye[1],s.eye[2],1);
            XMStoreFloat4x4(&c.view,XMMatrixLookAtRH(eye,XMVectorSet(s.at[0],s.at[1],s.at[2],1),XMVectorSet(0,1,0,0))*
                                    XMMatrixPerspectiveFovRH(XMConvertToRadians(s.angle),static_cast<float>(kWidth)/kHeight,0.1f,400));
            XMStoreFloat4(&c.eye,eye);
            g_context->UpdateSubresource(constants.Get(),0,nullptr,&c,0,0);
            const float air[4]={0.62f,0.71f,0.82f,1};
            g_context->OMSetRenderTargets(1,sceneColour.GetAddressOf(),sceneDepth.Get());
            g_context->ClearRenderTargetView(sceneColour.Get(),air);g_context->ClearDepthStencilView(sceneDepth.Get(),D3D11_CLEAR_DEPTH,1,0);
            port(kWidth,kHeight);
            g_context->PSSetShaderResources(3,1,shadowView.GetAddressOf());
            g_context->VSSetShader(draw.Get(),nullptr,0);g_context->PSSetShader(paint.Get(),nullptr,0);
            everything(*shown,true);
            g_context->ResolveSubresource(resolved.Get(),0,colour.Get(),0,DXGI_FORMAT_R8G8B8A8_UNORM);
            D3D11_TEXTURE2D_DESC d{};resolved->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> copy;
            Must(g_device->CreateTexture2D(&d,nullptr,&copy),"a copy");
            g_context->CopyResource(copy.Get(),resolved.Get());
            D3D11_MAPPED_SUBRESOURCE m{};
            Must(g_context->Map(copy.Get(),0,D3D11_MAP_READ,0,&m),"the picture");
            std::FILE* f=nullptr;
            if(fopen_s(&f,(dir+"/"+s.name+".raw").c_str(),"wb") || !f)Stop("the picture's file");
            const std::uint32_t size[2]={kWidth,kHeight};
            std::fwrite(size,4,2,f);
            for(UINT y=0;y<kHeight;++y)std::fwrite(static_cast<const unsigned char*>(m.pData)+std::size_t{y}*m.RowPitch,4,kWidth,f);
            std::fclose(f);
            g_context->Unmap(copy.Get(),0);
        }
        pictures+=stage.shots.size();
    }
    g_context->ClearState();
    std::printf("voxel_surface_shot: %zu pictures\n",pictures);
    return 0;
}
