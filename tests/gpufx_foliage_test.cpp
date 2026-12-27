// Production grass deformation on a real D3D11 WARP pipeline. The four
// input vertices and their UVs are synthetic; no game assets are needed.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "gpufx/foliage_render.h"
#include "gpufx/gpufx_layers.h"
#include "gpufx/gpufx_windsock.h"
#include "terrain_grass.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>
using namespace crew::gpufx;
namespace {
int failures=0;
#define CHECK(expr) do { if(!(expr)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#expr);} }while(false)
using foliage::ComPtr;
using foliage::Frame;
using foliage::Renderer;
using foliage::Shaders;
constexpr UINT W=160,H=96;

unsigned mapReads=0,windowReads=0;
crew::windflow::Sample AtPlant(const float* p,crew::wind::Vec,bool windows) noexcept {
    ++mapReads;
    if(windows)++windowReads;
    if(p[1]>4.f)return {{-4.f,0,3.f,0.f},0.f};
    if(p[0]>50.f)return {{-6.f,-22.f,0.f,70.f},0.f};
    return windows ? crew::windflow::Sample{{8,0,0,0},.8f} : crew::windflow::Sample{{2,0,0,0},0};
}
void LocalWeather() {
    const float first[]{0,0,0},second[]{100,0,0},wind[]{1,0,0};
    foliage::Air samples{};samples.sample=AtPlant;
    foliage::Field field;
    CHECK(field.Advance(0,.05f,wind,first,second,nullptr,0,samples));
    const int mid=8*16+8;
    const auto& f=field.Data();
    CHECK(f.local[0][mid].grassX==8 && f.local[0][mid].crownX== -4 && f.local[0][mid].crownZ==3);
    CHECK(f.local[1][mid].grassX< -4.f && f.local[1][mid].grassX> -5.f);
    CHECK(f.bend[1][mid].down>.1f && f.leaf[1][mid].down==0);
    const unsigned firstReads=mapReads;
    samples.probe.count=1;samples.probe.when=.05f;
    samples.probe.rows[0].sample[0]= -5.f;
    CHECK(field.Advance(.05f,.05f,wind,first,second,nullptr,0,samples));
    // Probe contains opening velocity. Its base is +2, not +8.
    CHECK(f.local[0][mid].grassX== -3.f && f.local[1][mid].grassX< -4.f);
    CHECK(mapReads-firstReads<firstReads/2);
    CHECK(field.Advance(.40f,.05f,wind,first,nullptr,nullptr,0,samples));
    CHECK(f.local[0][mid].grassX==8 && f.focus[1].valid==0);
    const float backward[]{-4,0,-2};
    CHECK(field.Advance(.5f,.1f,wind,backward,nullptr,nullptr,0,samples));
    CHECK(f.local[0][mid+18].grassX==8 && f.local[0][mid+18].crownX== -4.f);
    crew::windflow::Environment nearby{};
    auto& vents=nearby.windows[0];vents.jets.resize(1);
    auto& jet=vents.jets[0];
    jet.speed=-8;jet.normal[0]=1;jet.center[0]=2;
    jet.halfWidth=jet.halfHeight=1;jet.reach=8;
    samples.ambient=&nearby;
    samples.probe={};
    field.Clear();windowReads=0;
    CHECK(field.Advance(1.f,.05f,wind,first,second,nullptr,0,samples));
    CHECK(f.local[0][mid].grassX==8 && f.local[0][mid-3].grassX==8 && f.local[0][mid+3].grassX==2);
    CHECK(windowReads>0 && windowReads<24);
    const auto few=windowReads;
    jet.center[1]=6.25f;
    jet.normal[0]=jet.normal[2]=.70710678f;
    foliage::Apertures projected;
    projected.Mark(jet,-16,.23f,-16);
    CHECK(!projected.Covers(mid,0) && projected.Covers(mid,1) && projected.Covers(mid-34,1));
    for(int i=1;i<=3;++i) {
        const float advancing[]{2.f*i,0,0};
        CHECK(field.Advance(1.f+i*.05f,.05f,wind,advancing,nullptr,nullptr,0,samples));
    }
    CHECK(f.local[0][mid-3].grassX==2);
    std::printf("map sites: %u opening queries for one inlet over two views\n",few);
    std::printf("map sites: %u initial reads, two views, window +8 / residual -3 / crown -4 m/s\n",firstReads);
}

void Wind() {
    const float eye[]{0.f,0.f,0.f},other[]{100.f,0.f,0.f},still[]{0.f,0.f,0.f};
    const float speed[]{17.f,0.f,0.f},hub[]{0.f,6.f,0.f},down[]{0.f,-1.f,0.f};
    const auto wave=MakeBlast(eye,16.f,0.f);
    const auto hull=MakeCapsule(eye,eye,2.2f,speed);
    const auto rotor=MakeRotor(hub,down,7,12.f,6,still);
    foliage::Field f;
    CHECK(f.Advance(.05f,.05f,still,eye,other,&wave,1));
    const int nearCell=8*16+11;
    const auto first=f.Data().bend[0][nearCell];
    CHECK(first.down>.15f && first.x>.2f);
    CHECK(f.Data().bend[1][nearCell].down==0.f && f.Data().bend[1][nearCell].x==0.f);
    CHECK(!f.Advance(.05f,0,still,eye,other,nullptr,0) && f.Data().bend[0][nearCell].down==first.down);
    CHECK(f.Advance(.1f,.05f,still,eye,nullptr,nullptr,0));
    CHECK(f.Data().bend[0][nearCell].down<first.down && f.Data().bend[0][nearCell].down>0.f);
    const float at2[]{2.f,0.f,0.f};
    CHECK(f.Advance(.15f,.05f,still,at2,nullptr,nullptr,0));
    CHECK(f.Data().bend[0][nearCell-1].down>.1f && !f.Data().focus[1].valid);
    f.Clear();
    CHECK(f.Advance(.04f,.04f,still,eye,nullptr,&hull,1));
    CHECK(f.Data().bend[0][8*16+9].x>.25f);
    f.Clear();CHECK(f.Advance(.04f,.04f,still,eye,nullptr,&rotor,1));
    CHECK(f.Data().bend[0][8*16+8].down>.1f);
    const float offset[]{100.f,3.f,-33.f};
    f.MoveOrigin(offset);
    CHECK(f.Data().focus[0].x==84.f && f.Data().phaseX==100.f);
    for(int i=1;i<90;++i)f.Advance(i*.05f,.05f,still,offset,nullptr,nullptr,0);
    CHECK(f.Data().bend[0][8*16+8].down<.001f);
    CHECK(foliage::AirBend({NAN,0,1.f}).x==0.f);
    boundary::Mask barrier{};
    barrier.base[0]=barrier.base[2]=-16;barrier.base[1]=-6;
    barrier.Mark(15,7,16);
    CHECK(foliage::Shield(&barrier,{0,.23f,0},5.f,0)>.8f);
    CHECK(foliage::Shield(&barrier,{0,.23f,0},-5.f,0)==0);
    foliage::Air nearby{};nearby.mask[0]=&barrier;
    nearby.probe.count=1;nearby.probe.when=2.f;
    nearby.probe.rows[0].sample[0]=-5;
    f.Clear();
    const float breeze[]{5,0,0};
    CHECK(f.Advance(2.f,.1f,breeze,eye,other,nullptr,0,nearby));
    const int mid=8*16+8;
    CHECK(f.Data().bend[0][mid].shelter>.95f && f.Data().bend[0][mid].x==0);
    CHECK(f.Data().bend[1][mid].shelter==0);
    nearby.probe.rows[0].sample[0]=-8;
    CHECK(f.Advance(2.05f,.05f,breeze,eye,other,nullptr,0,nearby));
    CHECK(f.Data().bend[0][mid].x<-.07f);
    for(int i=0;i<20;++i)f.Advance(3.f+.1f*i,.1f,breeze,eye,other,nullptr,0,nearby);
    CHECK(f.Data().bend[0][mid].shelter>.80f && f.Data().bend[0][mid].shelter<.90f);
    CHECK(std::fabs(f.Data().bend[0][mid].x)<.001f);
    terraindig::grass::Index index(64);
    for(unsigned i=0;i<18;++i)index.Add({{0.f,0.f,0.f},i});
    CHECK(index.Density(eye)==1 && index.Density(other)==0);
    const float roof[]{0.f,7.f,0.f};
    CHECK(index.Density(roof)==0);
    auto cursor=index.Begin(-3,-3,3,3);
    terraindig::grass::Contacts contacts{};
    CHECK(index.Update(contacts,cursor,30,[](const float*,auto){return terraindig::grass::Contact::hidden;}));
    CHECK(index.Density(eye)==0);
    index.Clear(contacts);
    CHECK(index.Density(eye)==1);
    terraindig::grass::Crowns crowns;
    const float root[]{15.99f,0,0},arrive[]{16.01f,12.f,0},fallen[]{16.02f,0,0};
    crowns.Grow(root);
    CHECK(crowns.Density(eye)<.001f && crowns.Density(arrive)>.3f && crowns.Density(other)==0.f);
    crowns.Fell(fallen);
    CHECK(crowns.Density(arrive)==0.f);
    const float bad[]{NAN,0,0};crowns.Grow(bad);
    CHECK(crowns.Density(bad)==0.f);
    for(int j=0;j<10;++j)crowns.Grow(root);
    CHECK(crowns.Density(arrive)==1.f);
    crowns.Clear();
    CHECK(crowns.Density(arrive)==0.f);
    Pool<256> particles;
    const auto layers=RegisterLayers(particles);
    const auto* debris=particles.DescAt(layers.debris);
    const auto* chips=particles.DescAt(layers.chips);
    CHECK(debris && chips && debris->windFollow>chips->windFollow && chips->windFollow>0 &&
          debris->buoyancy< -9.f && chips->buoyancy< -9.f);
}

void Windsock() {
    sock::Socket s{};
    s.planted=true;
    const auto length=[](const sock::Socket& sample) {
        auto p=sample.Mouth();
        for(int i=0;i<sock::kLinks;++i) {
            const auto link=sample.Link(i,1.f);
            CHECK(std::fabs(disturb::Len(link)-1.f)<.00002f);
            p=p+link*(sock::kLength/sock::kLinks);
        }
        return p;
    };
    const auto calm=length(s);
    CHECK(calm.y>2.6f && calm.y<3.5f);
    for(int i=0;i<180;++i)s.Advance(1.f/60.f,{0,0,-11});
    const auto wind=length(s);
    CHECK(wind.z< -3.7f && wind.y>5.2f);
    s.Advance(1.f/60.f,{0,0,11});
    CHECK(length(s).z< -3.f);  // the free end trails the mouth
    for(int i=0;i<180;++i)s.Advance(1.f/60.f,{0,0,11});
    CHECK(length(s).z>3.7f);
    std::vector<ShapePrim> fabric;
    s.Draw(1,1,true,fabric);
    CHECK(fabric.size()==118);
    for(const auto& q:fabric)CHECK(q.type==static_cast<unsigned>(ShapeType::fabric) &&
        std::isfinite(q.pos[0]+q.pos[1]+q.pos[2]) && q.pos[1]>0);
    sock::Bank b;
    const float field[]{320,16,-3300},front[]{95,1,-395};
    unsigned rays=0,samples=0;
    auto ground=[&](disturb::F3 p,float& y){++rays;y=p.y;return true;};
    auto flow=[&](disturb::F3 p) {
        ++samples;CHECK(p.y>=sock::kHeight);
        crew::wind::Field air{};
        air.air={2,0,0};air.wake={.8f,0,0};air.blast={.2f,0,0};air.excess=70;
        return air;
    };
    for(int i=0;i<60;++i)b.Tick(false,i/60.f,1.f/60.f,field,front,ground,flow);
    CHECK(b.sockets[0].planted && b.sockets[1].planted && b.sockets[2].planted && !b.sockets[4].planted);
    auto normal=b.sockets[0];
    normal.density=crew::atmo::kRho0;
    CHECK(std::fabs(b.sockets[0].velocity.x-3.f)<.0001f && b.sockets[0].density<normal.density);
    CHECK(length(normal).y>length(b.sockets[0]).y);
    CHECK(crew::wind::AirDensity(8000,0)<normal.density && crew::wind::AirDensity(0,NAN)==0.f);
    CHECK(rays<12 && samples<60);
    b.Tick(false,3.f,.016f,field,front,[](disturb::F3,float&){return false;},flow);
    CHECK(!b.sockets[0].planted && !b.sockets[1].planted);
    const float rear[]{320,16,-9300};
    b.Tick(true,4.f,.016f,rear,field,ground,flow);
    CHECK(b.sockets[1].planted && b.sockets[4].planted && b.sockets[1].foot.z< -9000.f);
    const float delta[]{35,0,-310};
    const float was=b.sockets[1].foot.z;
    b.MoveOrigin(delta);
    CHECK(std::fabs(b.sockets[1].foot.z-was+310)<.001f);
}

constexpr char testShader[]=R"shader(
struct Vertex {
    float4 clip:SV_POSITION;
    float3 view:VIEW_POSITION;
#ifdef CANOPY_PASS
    float4 color:COLOR;
    float2 tex:TEX;
    float3 normal:NORM;
#else
#ifdef FORWARD_PASS
    float3 fog:FOG_FADE;
#endif
    float3 normal:NORMAL;
    float2 tex:TEX;
    float alpha:ALPHA;
    float4 color:COLOR;
    nointerpolation uint textureId:TEXID;
#endif
};
Vertex TestVs(uint id:SV_VertexID) {
    Vertex o=(Vertex)0;
    float2 uv=float2((id>>1)&1,id&1);
    o.tex=uv;
    o.clip=float4((uv.x-.5)*.58,(.5-uv.y)*1.5,.5,1);
#ifdef TIMING_GRID
    uint quad=id>>2;
    float2 centre=(float2(quad%32,quad/32)+.5)/16.0-1;
    o.clip.xy=centre+o.clip.xy*.028;
#endif
    o.view=o.clip.xyz;o.normal=float3(0,0,1);o.color=float4(1,.5,.25,1);
#ifndef CANOPY_PASS
    o.alpha=1;o.textureId=7;
#endif
#ifdef FORWARD_PASS
    o.fog=float3(1,1,1);
#endif
    return o;
}
float4 TestPs(Vertex i):SV_Target {
#ifdef CANOPY_PASS
    float4 c=i.color*i.normal.z;
#else
    float4 c=i.color*i.alpha*(i.textureId==7 ? i.normal.z : 0);
#endif
#ifdef FORWARD_PASS
    c.xyz*=i.fog;
#endif
    return c;
}
)shader";
ComPtr<ID3DBlob> Compile(const char* entry,const char* profile,int variant,bool timing) {
    ComPtr<ID3DBlob> code,error;
    D3D_SHADER_MACRO macros[3]{};
    int count=0;
    if(variant)macros[count++]={variant==2 ? "CANOPY_PASS" : "FORWARD_PASS","1"};
    if(timing)macros[count]={"TIMING_GRID","1"};
    const auto hr=D3DCompile(testShader,sizeof(testShader)-1,"foliage_test",macros,nullptr,
        entry,profile,D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&code,&error);
    if(FAILED(hr)) {
        if(error)std::printf("%s\n",static_cast<const char*>(error->GetBufferPointer()));
        std::exit(2);
    }
    return code;
}
struct Rig {
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> c;
    ComPtr<ID3D11Texture2D> color,read;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11Buffer> system,indices;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11VertexShader> vs[3];
    ComPtr<ID3D11PixelShader> ps[3];
    Shaders shaders;
    Renderer renderer;
    UINT indexCount=4;
    bool Open(bool timing=false) {
        const D3D_FEATURE_LEVEL want=D3D_FEATURE_LEVEL_11_0;
        return SUCCEEDED(D3D11CreateDevice(nullptr,timing ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP,
            nullptr,0,&want,1,D3D11_SDK_VERSION,&d,nullptr,&c));
    }
    bool Init(bool timing=false) {
        D3D11_TEXTURE2D_DESC t{};
        t.Width=timing ? 3840 : W;t.Height=timing ? 2160 : H;t.MipLevels=t.ArraySize=1;
        t.Format=timing ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
        t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(FAILED(d->CreateTexture2D(&t,nullptr,&color)) || FAILED(d->CreateRenderTargetView(color.Get(),nullptr,&target)))return false;
        t.BindFlags=0;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(!timing && FAILED(d->CreateTexture2D(&t,nullptr,&read)))return false;
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        if(FAILED(d->CreateRasterizerState(&rd,&raster)))return false;
        c->RSSetState(raster.Get());
        const D3D11_VIEWPORT viewport{0.f,0.f,float(t.Width),float(t.Height),0,1};
        c->RSSetViewports(1,&viewport);
        c->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
        float rows[32][4]{};
        for(int block:{0,4,8})for(int j=0;j<4;++j)rows[block+j][j]=1.f;
        D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(rows);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{rows,0,0};
        if(FAILED(d->CreateBuffer(&b,&data,&system)))return false;
        c->VSSetConstantBuffers(0,1,system.GetAddressOf());
        std::vector<std::uint16_t> order;
        for(unsigned i=0;i<(timing ? 1024u : 1u);++i) {
            if(i)order.push_back(0xffffu);
            for(int j=0;j<4;++j)order.push_back(static_cast<std::uint16_t>(4*i+j));
        }
        indexCount=static_cast<UINT>(order.size());
        b.ByteWidth=indexCount*2;b.BindFlags=D3D11_BIND_INDEX_BUFFER;data.pSysMem=order.data();
        if(FAILED(d->CreateBuffer(&b,&data,&indices)))return false;
        c->IASetIndexBuffer(indices.Get(),DXGI_FORMAT_R16_UINT,0);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        for(int i=0;i<3;++i) {
            const auto v=Compile("TestVs","vs_5_0",i,timing),p=Compile("TestPs","ps_5_0",i,timing);
            if(FAILED(d->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs[i])) ||
               FAILED(d->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps[i])))return false;
        }
        return shaders.Build();
    }
    std::vector<unsigned char> Picture(unsigned pass,const Frame& f,unsigned serial,bool tree=false) {
        const float clear[4]{};
        c->ClearRenderTargetView(target.Get(),clear);
        const unsigned sample=tree ? 2 : pass==1 ? 1 : 0;
        c->VSSetShader(vs[sample].Get(),nullptr,0);c->PSSetShader(ps[sample].Get(),nullptr,0);
        CHECK(renderer.Draw(c.Get(),4,0,0,pass,shaders,f,serial,tree));
        ComPtr<ID3D11GeometryShader> after;
        c->GSGetShader(&after,nullptr,nullptr);
        CHECK(!after);
        for(UINT i=12;i<14;++i){ComPtr<ID3D11Buffer> old;c->GSGetConstantBuffers(i,1,&old);CHECK(!old);}
        c->CopyResource(read.Get(),color.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        std::vector<unsigned char> result(W*H);
        if(FAILED(c->Map(read.Get(),0,D3D11_MAP_READ,0,&m))){CHECK(false);return result;}
        for(UINT y=0;y<H;++y)for(UINT x=0;x<W;++x)
            result[y*W+x]=static_cast<unsigned char*>(m.pData)[y*m.RowPitch+4*x];
        c->Unmap(read.Get(),0);
        return result;
    }
};
float Centre(const std::vector<unsigned char>& image,UINT y) {
    float sum=0;unsigned count=0;
    for(UINT x=0;x<W;++x)if(image[y*W+x]){sum+=float(x);++count;}
    return count ? sum/count : -1;
}

bool Volume(Rig& rig,ComPtr<ID3D11ShaderResourceView>& view,ComPtr<ID3D11SamplerState>& sampler) {
    constexpr unsigned depth=crew::windflow::kLevels+1;
    crew::windflow::Value voxels[depth*4]{};
    for(unsigned i=4;i<depth*4;++i)voxels[i].x=i<8 ? -5.f : 5.f;
    D3D11_TEXTURE3D_DESC d{};d.Width=d.Height=2;d.Depth=depth;d.MipLevels=1;
    d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{voxels,32,64};
    ComPtr<ID3D11Texture3D> t;
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxAnisotropy=1;sd.ComparisonFunc=D3D11_COMPARISON_NEVER;
    return SUCCEEDED(rig.d->CreateTexture3D(&d,&data,&t)) &&
           SUCCEEDED(rig.d->CreateShaderResourceView(t.Get(),nullptr,&view)) &&
           SUCCEEDED(rig.d->CreateSamplerState(&sd,&sampler));
}
void MapTexture(Rig& rig) {
    // Same GS draw at the first two heights of an otherwise uniform map.
    // Change the coordinate origin instead of moving the plant on screen.
    constexpr unsigned depth=crew::windflow::kLevels+1;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11SamplerState> sampler,sentinel;
    if(!Volume(rig,view,sampler)){CHECK(false);return;}
    D3D11_SAMPLER_DESC sd{};sampler->GetDesc(&sd);
    sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    CHECK(SUCCEEDED(rig.d->CreateSamplerState(&sd,&sentinel)));
    if(!view || !sampler || !sentinel)return;
    rig.c->GSSetSamplers(7,1,sentinel.GetAddressOf());
    std::shared_ptr<windtexture::Binding> owner;
    float corner[4]{-1,0,-1,0};const float extent[]{.5f,.5f,1.f/depth,float(depth-2)};
    Frame frame{};frame.active=1;frame.time=2;
    const auto publish=[&](unsigned serial) {
        windtexture::Publish(owner,windtexture::Epoch(),rig.c.Get(),view.Get(),sampler.Get(),corner,extent,serial,2.f);
    };
    const auto still=rig.Picture(2,frame,101);
    publish(1);
    const auto low=rig.Picture(2,frame,101);
    CHECK(Centre(low,17)<Centre(still,17)-8 && std::fabs(Centre(low,83)-Centre(still,83))<=1.f);
    CHECK(!windtexture::Read(nullptr,2.f) && !windtexture::Read(rig.c.Get(),2.6f));
    windtexture::Invalidate();
    CHECK(!windtexture::Read(rig.c.Get(),2.f));
    CHECK(rig.Picture(2,frame,101)==still);
    corner[1]=-8.f;publish(1);
    const auto high=rig.Picture(2,frame,101);
    CHECK(Centre(high,17)>Centre(still,17)+8);
    frame.focus[0]={-16,0,-16,2};
    for(auto& v:frame.local[0])v={-5,0,5,0};
    const auto local=rig.Picture(2,frame,102);
    CHECK(Centre(local,17)<Centre(still,17)-8);
    frame.focus[0]={84,-6,-16,2};frame.focus[1]={-16,-6,-16,2};
    for(auto& v:frame.local[1])v={5,0,-5,0};
    const auto crown=rig.Picture(2,frame,103,true);
    CHECK(Centre(crown,17)<Centre(still,17)-3 && std::fabs(Centre(crown,83)-Centre(still,83))<=1.f);
    ComPtr<ID3D11ShaderResourceView> after;ComPtr<ID3D11SamplerState> actual;
    rig.c->GSGetShaderResources(7,1,&after);rig.c->GSGetSamplers(7,1,&actual);
    CHECK(!after && actual.Get()==sentinel.Get());
    owner.reset();
    CHECK(!windtexture::Read(rig.c.Get(),2.f));
    std::printf("map GS: %.1f px at 2 m, %.1f px at 8 m, %.1f px in the local jet\n",
        double(Centre(low,17)-Centre(still,17)),double(Centre(high,17)-Centre(still,17)),
        double(Centre(local,17)-Centre(still,17)));
}

// Opt-in only. Interleave the same grid with and without the added
// geometry stage. No readback, query polling or scene setup in the window.
int HardwareTiming() {
    Rig rig;
    if(!rig.Open(true))return 77;
    if(!rig.Init(true))return 2;
    ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> card;DXGI_ADAPTER_DESC info{};
    if(SUCCEEDED(rig.d.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&card)) && SUCCEEDED(card->GetDesc(&info)))
        std::printf("%ls 3840x2160 HDR, 1024 cards per draw\n",info.Description);
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    ComPtr<ID3D11Query> times,begin,end;
    if(FAILED(rig.d->CreateQuery(&q,&times)))return 3;
    q.Query=D3D11_QUERY_TIMESTAMP;
    if(FAILED(rig.d->CreateQuery(&q,&begin)) || FAILED(rig.d->CreateQuery(&q,&end)))return 3;
    const auto read=[&](ID3D11Query* query,void* data,UINT bytes) {
        for(int i=0;i<3000;++i) {
            const auto hr=rig.c->GetData(query,data,bytes,0);
            if(hr!=S_FALSE)return hr==S_OK;
            Sleep(1);
        }
        return false;
    };
    constexpr int repeats=16;
    LARGE_INTEGER frequency{};QueryPerformanceFrequency(&frequency);
    Frame f{};f.active=1;f.windX=5;f.focus[0]={-16,0,-16,2};
    for(auto& cell:f.bend[0])cell={.16f,.02f,.21f,0};
    for(auto& cell:f.leaf[0])cell={.16f,.02f,.21f,0};
    for(auto& site:f.local[0])site={3,0,-4,0};
    ComPtr<ID3D11ShaderResourceView> view;ComPtr<ID3D11SamplerState> sampler;
    if(!Volume(rig,view,sampler))return 7;
    constexpr unsigned depth=crew::windflow::kLevels+1;
    const float corner[]{-1,0,-1,0},extent[]{.5f,.5f,1.f/depth,float(depth-2)};
    std::shared_ptr<windtexture::Binding> owner;
    windtexture::Publish(owner,windtexture::Epoch(),rig.c.Get(),view.Get(),sampler.Get(),corner,extent,1,0.f);
    if(!owner)return 7;
    for(unsigned variant:{0u,2u}) {
        rig.c->VSSetShader(rig.vs[variant].Get(),nullptr,0);
        rig.c->PSSetShader(rig.ps[variant].Get(),nullptr,0);
        std::vector<double> gpu[2],cpu[2];
        for(int sample=0;sample<36;++sample) {
            const bool active=(sample%4==1 || sample%4==2);
            const float clear[4]{};rig.c->ClearRenderTargetView(rig.target.Get(),clear);
            rig.c->Begin(times.Get());rig.c->End(begin.Get());
            LARGE_INTEGER start{},stop{};QueryPerformanceCounter(&start);
            for(int i=0;i<repeats;++i) {
                if(active) {
                    const auto serial=1u+variant*36u*repeats+unsigned(sample*repeats+i);
                    f.phaseX=float(serial)/60.f;
                    if(!rig.renderer.Draw(rig.c.Get(),rig.indexCount,0,0,2,rig.shaders,f,serial,variant==2))return 4;
                } else rig.c->DrawIndexed(rig.indexCount,0,0);
            }
            QueryPerformanceCounter(&stop);
            rig.c->End(end.Get());rig.c->End(times.Get());rig.c->Flush();
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
            UINT64 first=0,last=0;
            if(!read(times.Get(),&clock,sizeof(clock)) || !read(begin.Get(),&first,sizeof(first)) ||
               !read(end.Get(),&last,sizeof(last)))return 5;
            if(sample<4 || clock.Disjoint || !clock.Frequency || last<first)continue;
            gpu[active].push_back(1000.*double(last-first)/(double(clock.Frequency)*repeats));
            cpu[active].push_back(1000.*double(stop.QuadPart-start.QuadPart)/(double(frequency.QuadPart)*repeats));
        }
        auto median=[](std::vector<double>& v){std::sort(v.begin(),v.end());return v[v.size()/2];};
        if(gpu[0].empty() || gpu[1].empty())return 6;
        const double a=median(gpu[0]),b=median(gpu[1]),c=median(cpu[0]),d=median(cpu[1]);
        std::printf("%s samples %zu/%zu median GPU %.5f -> %.5f ms (%+.5f), CPU %.5f -> %.5f ms (%+.5f)\n",
            variant ? "canopy" : "grass",gpu[0].size(),gpu[1].size(),a,b,b-a,c,d,d-c);
    }
    return 0;
}
} // namespace
int main(int argc,char** argv) {
    if(argc==2 && !std::strcmp(argv[1],"--hardware-timing"))return HardwareTiming();
    Wind();LocalWeather();Windsock();
    if(failures)return 1;
    Rig rig;if(!rig.Open())return 77;
    if(!rig.Init())return 2;
    Frame f{};f.active=1;
    for(unsigned pass=0;pass<3;++pass) {
        f.windX=0;auto still=rig.Picture(pass,f,pass*3+1);
        f.windX=5;auto wind=rig.Picture(pass,f,pass*3+2);
        const float tip=Centre(wind,17)-Centre(still,17),root=Centre(wind,83)-Centre(still,83);
        std::printf("pass %u: wind tip %.2f px, root %.2f px\n",pass,double(tip),double(root));
        CHECK(Centre(still,17)>0.f && tip>6.f && std::fabs(root)<=1.f);
        Frame blast{};blast.active=1;blast.focus[0]={-16,0,-16,1};
        for(auto& cell:blast.bend[0])cell={.18f,0,.66f,0};
        auto pushed=rig.Picture(pass,blast,pass*3+3);
        CHECK(Centre(pushed,17)<0.f && Centre(pushed,72)>0.f && std::fabs(Centre(pushed,83)-Centre(still,83))<=1);
    }
    for(unsigned pass:{0u,2u}) {
        f.windX=0;auto still=rig.Picture(pass,f,11+pass,true);
        f.windX=-5;auto wind=rig.Picture(pass,f,12+pass,true);
        const float tip=Centre(wind,17)-Centre(still,17),root=Centre(wind,83)-Centre(still,83);
        std::printf("tree pass %u: wind tip %.2f px, root %.2f px\n",pass,double(tip),double(root));
        CHECK(Centre(still,17)>0.f && tip< -3.f && std::fabs(root)<=1.f);
    }
    CHECK(!rig.renderer.Draw(rig.c.Get(),4,0,0,1,rig.shaders,f,15,true));
    MapTexture(rig);
    rig.c->GSSetConstantBuffers(12,1,rig.system.GetAddressOf());
    CHECK(!rig.renderer.Draw(rig.c.Get(),4,0,0,1,rig.shaders,f,10));
    ComPtr<ID3D11Buffer> kept;rig.c->GSGetConstantBuffers(12,1,&kept);
    CHECK(kept.Get()==rig.system.Get());
    std::printf("gpufx_foliage: %d failures\n",failures);
    return failures ? 1 : 0;
}
