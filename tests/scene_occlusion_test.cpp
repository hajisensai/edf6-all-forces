#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "scene_draw/occlusion_shader.cpp"
#include "scene_draw/occlusion.cpp"
#include "frame_rate.cpp"
#include "gpufx/lights_install.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>

namespace crew {
unsigned char* image=nullptr;
// Link the actual frame_rate.cpp; the sync path must never enter other frame modules.
unsigned unexpectedCalls=0;
namespace picture {
void Latch() noexcept {++unexpectedCalls;}
void NoteSteps(std::uint32_t) noexcept {++unexpectedCalls;}
}
namespace framerateview {
bool Install() noexcept {++unexpectedCalls;return {};}
void BeginFrame(std::uint32_t,float) noexcept {++unexpectedCalls;}
void TakeCounts(unsigned&,unsigned&,unsigned&,unsigned&,unsigned&) noexcept {++unexpectedCalls;}
}
void frameobjects::TakeCounts(Counts&) noexcept {++unexpectedCalls;}
void tickpose::TakeCounts(unsigned&,unsigned&,unsigned&,unsigned&) noexcept {++unexpectedCalls;}
bool InstallSwapFlip(bool) noexcept {++unexpectedCalls;return {};}
void SwapFlipUseWaitable(unsigned) noexcept {++unexpectedCalls;}
void SwapFlipWait() noexcept {++unexpectedCalls;}
PresentStats SwapFlipPresentStats() noexcept {++unexpectedCalls;return {};}
bool FramePacingTickWaitInstalled() noexcept {++unexpectedCalls;return {};}
void SetFramePacingGate(GateWaitFn) noexcept {++unexpectedCalls;}
namespace scenedraw {
ID3D11Device* rendererDevice=nullptr;
ID3D11Device* ViewDevice() noexcept {return rendererDevice;}
bool viewsReady=true;
bool ViewsInstalled() noexcept {return viewsReady;}
}
Config settings;
unsigned logs=0,msaaLogs=0,inactiveLogs=0;
unsigned sourceLogs=0,sourceSamples=0,sourceFormat=0;
const Config& Cfg() noexcept {return settings;}
void Log(const char* format,...) noexcept {
    ++logs;
    if(!std::strcmp(format,"OCCL source samples=%u format=%u")) {
        va_list args;
        va_start(args,format);
        ++sourceLogs;
        sourceSamples=va_arg(args,unsigned);
        sourceFormat=va_arg(args,unsigned);
        va_end(args);
    }
    if(!std::strcmp(format,"OCCL inactive: needs GpuFx=1 and FrameRateCap>60"))++inactiveLogs;
    if(std::strstr(format,"skipped %s")) {
        va_list args;
        va_start(args,format);
        if(!std::strcmp(va_arg(args,const char*),"multisampled depth"))++msaaLogs;
        va_end(args);
    }
}
}

namespace {
using namespace crew;
using namespace crew::scenedraw;
using namespace crew::scenedraw::occlusion;
using Microsoft::WRL::ComPtr;
unsigned checks=0;
#define CHECK(expr) do { ++checks; if(!(expr)) { \
    std::fprintf(stderr,"line %d check %u failed: %s\n",__LINE__,checks,#expr);std::exit(1); \
} } while(false)

Camera MakeCamera(float sign=1,bool reversed=false) {
    Camera c{};
    c.view[0]=c.view[5]=c.view[10]=c.view[15]=1;
    c.proj[0]=c.proj[5]=1;
    c.proj[10]=sign*(reversed ? -1.f : 4096.f)/4095;
    c.proj[11]=sign;
    c.proj[14]=(reversed ? 4096.f : -4096.f)/4095;
    return c;
}

float Depth(const Camera& c,float distance) {
    return (c.proj[10]*c.proj[11]*distance+c.proj[14])/distance;
}

Pyramid MakeGrid(const Camera& c,unsigned width,unsigned height) {
    Pyramid p;
    p.camera=c;p.wide=width;p.high=height;
    p.tileX=width*0.5f;p.tileY=height*0.5f;
    return p;
}

void Logic(float sign,bool reversed) {
    const Camera c=MakeCamera(sign,reversed);
    CHECK(Perspective(c));
    for(float d:{1.f,10.f,100.f,1000.f})CHECK(std::abs(Distance(Depth(c,d),c)/d-1)<0.001f);
    CHECK(Distance(c.proj[10]*sign,c)==kSky);
    CHECK(Distance(NAN,c)==kSky);
    const float clear=reversed ? 0.f : 1.f,wall=Depth(c,50);
    auto p=MakeGrid(c,64,64);
    float gridDepth[64][67];
    auto fill=[&](float z) {for(auto& row:gridDepth)std::fill_n(row,67,z);};
    auto build=[&]() {Build(p,gridDepth[0],sizeof(gridDepth[0]));CHECK(p.valid);};
    auto hidden=[&](float x,float d,float r=3.f) {
        const float centre[]{x,0,sign*d};
        return Hidden(p,centre,r);
    };
    fill(wall);
    build();
    CHECK(hidden(0,100));
    CHECK(!hidden(0,50));
    CHECK(!hidden(0,51));
    CHECK(!hidden(0,20));
    CHECK(!hidden(98,100));
    CHECK(!hidden(0,-100));
    CHECK(!hidden(0,2));
    CHECK(!hidden(0,100,0));
    CHECK(!hidden(0,100,NAN));
    CHECK(!hidden(0,100,5000));
    CHECK(!hidden(NAN,100));
    CHECK(!hidden(0,INFINITY));
    for(auto& row:gridDepth)std::fill_n(row+32,32,clear);
    build();
    CHECK(hidden(-25,100));
    CHECK(!hidden(25,100));
    CHECK(!hidden(0,100));
    fill(wall);
    gridDepth[32][32]=clear;
    build();
    CHECK(!hidden(0,100));
    fill(clear);
    build();
    for(int x=-60;x<=60;x+=10)CHECK(!hidden(static_cast<float>(x),5000));
    Translation motion;
    CHECK(Usable(p,c,3,motion));
    CHECK(!motion.moved);
    CHECK(!Usable(p,c,4,motion));
    auto now=c;
    now.view[12]=4.9f;CHECK(Usable(p,now,1,motion));
    now.view[12]=5.1f;CHECK(!Usable(p,now,1,motion));
    now=c;now.view[0]=now.view[10]=0;now.view[2]=1;now.view[8]=-1;
    CHECK(Usable(p,now,1,motion));
    CHECK(!motion.moved);
    fill(wall);
    build();
    const float centred[]{0,0,sign*100};
    CHECK(Hidden(p,centred,3,motion));  // rotation alone leaves the old projection intact
    now.view[12]=sign*4;  // rotated camera, eye four metres forward
    CHECK(Usable(p,now,1,motion) && motion.moved);
    const float close[]{0,0,sign*56};
    CHECK(Hidden(p,close,2) && !Hidden(p,close,2,motion));  // only the translated front reaches the wall
    const float border[]{92,0,sign*100};
    CHECK(Hidden(p,border,2) && !Hidden(p,border,2,motion));
    now.proj[0]*=1.03f;CHECK(!Usable(p,now,1,motion));
    now=c;now.proj[5]*=0.97f;CHECK(!Usable(p,now,1,motion));
    now=c;now.view[0]=NAN;CHECK(!Usable(p,now,1,motion));
    now=c;now.proj[15]=1;CHECK(!Perspective(now));
    now=c;now.proj[11]=0;CHECK(!Perspective(now));
    p.valid=false;CHECK(!Usable(p,c,1,motion));
}

void NearPlane(float sign,bool reversed) {
    for(float zMin:{0.125f,8.f}) {
        auto c=MakeCamera(sign,reversed);
        constexpr float zMax=4096.f;
        c.proj[0]=c.proj[5]=0.25f;
        c.proj[10]=sign*(reversed ? -zMin : zMax)/(zMax-zMin);
        c.proj[14]=(reversed ? zMax : -zMax)*zMin/(zMax-zMin);
        auto p=MakeGrid(c,1,1);
        const float z=Depth(c,12);
        Build(p,&z,sizeof(z));
        const float limit=std::max(1.f,zMin);
        CHECK(p.valid && std::abs(p.nearLimit-limit)<0.0001f);
        // A real wall beyond the near plane would mask a broken clipping guard.
        // Force the one tile's comparison to pass on both sides of the boundary.
        p.level[0][0]=0.125f;
        auto hidden=[&](float front) {
            const float centre[]{0,0,sign*(front+3.2f)};
            return Hidden(p,centre,2);
        };
        CHECK(!hidden(limit-0.1f));
        CHECK(hidden(limit+0.1f));
        const float centre[]{0,0,sign*(limit+3.3f)};
        CHECK(!Hidden(p,centre,2,Translation{{0,0,-sign*0.2f},true}));
    }
}

bool Brute(const Pyramid& p,const float* centre,float radius) {
    const auto& c=p.camera;
    const float r=radius*1.10f+1,w=centre[2]*c.proj[11];
    if(w-r<=1)return false;
    unsigned left=p.wide,top=p.high,right=0,bottom=0;
    for(float dz:{-r,r})for(float dx:{-r,r})for(float dy:{-r,r}) {
        const float d=w+dz;
        const float x=((centre[0]+dx)*c.proj[0]+d*c.proj[11]*c.proj[8])/d;
        const float y=((centre[1]+dy)*c.proj[5]+d*c.proj[11]*c.proj[9])/d;
        if(std::abs(x)>1 || std::abs(y)>1)return false;
        const auto col=std::min(p.wide-1,static_cast<unsigned>(std::floor((1+x)*p.tileX)));
        const auto row=std::min(p.high-1,static_cast<unsigned>(std::floor((1-y)*p.tileY)));
        left=std::min(left,col);right=std::max(right,col);
        top=std::min(top,row);bottom=std::max(bottom,row);
    }
    for(unsigned y=top;y<=bottom;++y)for(unsigned x=left;x<=right;++x)
        if(!(p.level[0][y*p.wide+x]*1.002f+0.5f<w-r))return false;
    return true;
}

void Random(float sign,bool reversed) {
    auto p=MakeGrid(MakeCamera(sign,reversed),117,83);
    p.tileX=58.125f;p.tileY=41.4375f;
    p.camera.proj[0]=0.83f;p.camera.proj[5]=1.13f;
    p.camera.proj[8]=0.076f;p.camera.proj[9]=-0.042f;
    std::mt19937 generator(123102);
    auto sample=[&](float lo,float hi) {return std::uniform_real_distribution<float>(lo,hi)(generator);};
    unsigned hits=0,violations=0;
    for(unsigned round=0;round<200;++round) {
        std::vector<float> depths(p.wide*p.high,reversed ? 0.f : 1.f);
        for(unsigned rect=0;rect<24;++rect) {
            unsigned x0=generator()%p.wide,x1=generator()%p.wide;
            unsigned y0=generator()%p.high,y1=generator()%p.high;
            if(x0>x1)std::swap(x0,x1);
            if(y0>y1)std::swap(y0,y1);
            const float z=Depth(p.camera,sample(2,350));
            for(unsigned y=y0;y<=y1;++y)std::fill_n(depths.data()+y*p.wide+x0,x1-x0+1,z);
        }
        Build(p,depths.data(),p.wide*sizeof(float));
        CHECK(p.valid);
        for(unsigned i=0;i<1000;++i) {
            const float d=sample(1,500),r=sample(0.1f,24);
            const float centre[]{sample(-d,d),sample(-d,d),sign*d};
            if(Hidden(p,centre,r)) {
                ++hits;
                if(!Brute(p,centre,r))++violations;
            }
        }
    }
    std::printf("sign=%g reversed=%d spheres=200000 hidden=%u violations=%u\n",sign,reversed,hits,violations);
    CHECK(hits>0);
    CHECK(violations==0);
}

struct Commander {
    std::array<unsigned char,0x200> bytes{};
    unsigned char* data() {return bytes.data();}
    unsigned char* view() {return data()+kView;}
    explicit Commander(Camera c=MakeCamera()) {edf::Put(view(),0x20,c);}
    void begin(void* key) {NoteViewEdge(key,data(),true);}
    void end(void* key) {NoteViewEdge(key,data(),false);}
};

unsigned submits=0;
SyncSubmitFn installedSync=nullptr;
void Submit(void* renderer,unsigned vsync) {
    CHECK(renderer==&submits && vsync==1);
    ++submits;
}

void EndFrame() {
    const auto before=sceneFrame.load();
    const auto sent=submits;
    installedSync(&submits,1);
    CHECK(sceneFrame.load()==before+1 && submits==sent+1);
}

void Install() {
    CHECK(!sceneFrame.load() && InstallSync() && sceneFrame.load()==1);
    auto* call=crew::image+kSyncCall;
    std::int32_t relative;
    std::memcpy(&relative,call+1,sizeof(relative));
    installedSync=reinterpret_cast<SyncSubmitFn>(call+5+relative);
    // Only the final game submission is replaced in the private image.
    auto* submit=crew::image+kSyncSubmit;
    auto* thunk=edf::AllocateNearThunk(submit,reinterpret_cast<void*>(&Submit));
    CHECK(thunk && edf::RedirectToThunk(submit,submit,5,thunk,edf::Branch::kJump));
    EndFrame();
    onCollected.store([](void*,unsigned char*) noexcept {});
    InstallOcclusion();
    CHECK(logs==1 && !viewEdges[0].load() && !onOpaque.load());
    onCollected.store(nullptr);
    onOpaque.store([](ID3D11DeviceContext*,const unsigned char*) noexcept {});
    InstallOcclusion();
    CHECK(logs==2 && !viewEdges[0].load() && !onCollected.load());
    onOpaque.store(nullptr);
    for(auto& edge:viewEdges)edge.store([](void*,unsigned char*,bool) noexcept {});
    InstallOcclusion();
    CHECK(logs==3 && !onCollected.load() && !onOpaque.load());
    for(auto& edge:viewEdges)edge.store(nullptr);
    settings.sceneOcclusion=3;
    settings.gpuFx=false;
    InstallOcclusion();
    CHECK(onCollected.load() && onOpaque.load() && viewEdges[0].load());
    CHECK(inactiveLogs==1);
    settings.gpuFx=true;
    RefreshOcclusion();
    CHECK(!Ready(settings) && inactiveLogs==1);  // no opaque producer installed at load
    CHECK(!opaqueInstalled.load());
    CHECK(gpufx::InstallLights([](void*,void*,const void*) {}));
    CHECK(opaqueInstalled.load());
    RefreshOcclusion();
    CHECK(Ready(settings));
    settings.frameRateCap=0;
    RefreshOcclusion();
    RefreshOcclusion();
    CHECK(!Ready(settings) && inactiveLogs==2);
    settings.frameRateCap=170;
    RefreshOcclusion();
    settings.gpuFx=false;
    RefreshOcclusion();
    CHECK(!Ready(settings) && inactiveLogs==3);
    settings.gpuFx=true;
    RefreshOcclusion();
    viewsReady=false;
    RefreshOcclusion();
    CHECK(!Ready(settings) && inactiveLogs==4);
    settings.sceneOcclusion=0;
    RefreshOcclusion();
    CHECK(inactiveLogs==4);
    viewsReady=true;
    settings.sceneOcclusion=3;
    RefreshOcclusion();
    CHECK(Ready(settings));
    settings.debug=false;
}

void Seed(History& h) {
    auto& p=h.pyramid;
    p=MakeGrid(MakeCamera(),240,135);
    std::vector<float> wall(p.wide*p.high,Depth(p.camera,50));
    Build(p,wall.data(),p.wide*sizeof(float));
    h.built=h.frame-1;
    CHECK(p.valid);
}

void Lists(unsigned size) {
    Commander owner;
    using Node=std::array<unsigned char,0x68>;
    std::vector<Node> nodes(4*size);
    std::vector<unsigned char*> lists(4*size);
    constexpr unsigned offsets[]{0x20,0x40,0x60,0xA0};
    for(unsigned i=0;i<4*size;++i) {
        auto* node=nodes[i].data();
        edf::Put(node,0x50,static_cast<float>(i%25)-12);
        edf::Put(node,0x54,static_cast<float>(i%13)-6);
        edf::Put(node,0x58,i%2 ? 20.f : 100.f);
        edf::Put(node,0x64,3.f);
        lists[i]=size==1000 && i%size==17 ? nullptr : node;
    }
    for(unsigned i=0;i<4;++i) {
        edf::Put(owner.data(),offsets[i],lists.data()+i*size);
        edf::Put(owner.data(),offsets[i]+0x10,static_cast<std::uint64_t>(size));
    }
    const auto original=lists;
    owner.begin(&owner);
    auto* h=Current(owner.view());
    CHECK(h);
    Seed(*h);
    if(size==1000) {
        for(int type:{1,2}) {
            edf::Put(owner.view(),4,type);
            const auto copy=owner.bytes;
            NoteCollected(&owner,owner.data());
            CHECK(owner.bytes==copy && lists==original);
        }
        edf::Put(owner.view(),4,0);
        for(int mode:{0,1,2}) {
            settings.sceneOcclusion=mode;
            const auto copy=owner.bytes;
            NoteCollected(&owner,owner.data());
            CHECK(owner.bytes==copy && lists==original);
        }
        settings.sceneOcclusion=3;
        Commander nested;
        nested.begin(&nested);
        CHECK(Current(nested.view()) && Current(nested.view())!=h);
        CHECK(!Current(owner.view()));
        NoteCollected(&owner,owner.data());
        CHECK(lists==original);
        nested.end(&nested);
        CHECK(Current(owner.view())==h);
    }
    const auto start=Clock::now();
    NoteCollected(&owner,owner.data());
    const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    if(size==2000)std::printf("4K onCollected 8000 nodes: %.6f ms\n",elapsed);
    for(unsigned i=0;i<4;++i) {
        CHECK(At<std::uint64_t>(owner.data(),offsets[i]+0x10)==size/2);
        CHECK(At<unsigned char**>(owner.data(),offsets[i])==lists.data()+i*size);
        for(unsigned j=0;j<size/2;++j)CHECK(lists[i*size+j]==original[i*size+j*2+1]);
    }
    owner.end(&owner);
    settings.sceneOcclusion=2;
    owner.begin(&owner);
    CHECK(!h->pyramid.valid);
    owner.end(&owner);
    settings.sceneOcclusion=3;
}

void Eviction() {
    Commander views[5];
    for(unsigned i:{0,1,2,3,0,4}) {
        auto& view=views[i];
        view.begin(&view);
        view.end(&view);
    }
    for(auto& h:histories)CHECK(h.key!=&views[1]);
}

void SlotOrder(const Slot& completed) {
    // Reuse known-ready WARP data so the frame tags alone decide which copy may be consumed.
    History history;
    history.frame=9;
    for(auto& slot:history.slots)slot=completed;
    history.slots[0].pending=7;
    history.slots[1].pending=9;
    history.slots[2].pending=8;
    Poll(history);
    CHECK(history.built==8 && history.pyramid.valid);
    CHECK(!history.slots[0].pending && !history.slots[2].pending);
    CHECK(history.slots[1].pending==9);
    ++history.frame;
    Poll(history);
    CHECK(history.built==9 && !history.slots[1].pending);
}

ULONG Refs(IUnknown* object) {
    object->AddRef();
    return object->Release();
}

struct Warp {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11DepthStencilView> dsv;
    Warp() {
        CHECK(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,
              D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,nullptr,0,
              D3D11_SDK_VERSION,&device,nullptr,&context)));
        CHECK(CreateShader(device.Get(),&shader));
        D3D11_TEXTURE2D_DESC desc{16,16,1,1,DXGI_FORMAT_R32_FLOAT,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
        ComPtr<ID3D11Texture2D> input,output;
        CHECK(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&input)));
        CHECK(SUCCEEDED(device->CreateShaderResourceView(input.Get(),nullptr,&srv)));
        desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        CHECK(SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&output)));
        CHECK(SUCCEEDED(device->CreateUnorderedAccessView(output.Get(),nullptr,&uav)));
        D3D11_BUFFER_DESC buffer{32,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
        CHECK(SUCCEEDED(device->CreateBuffer(&buffer,nullptr,&cb)));
        context->CSSetShader(shader.Get(),nullptr,0);
        context->CSSetShaderResources(0,1,srv.GetAddressOf());
        context->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
        context->CSSetConstantBuffers(0,1,cb.GetAddressOf());
    }
    void Target(unsigned w,unsigned h,unsigned samples,const void* data,DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC desc{w,h,1,1,format,{samples,0},D3D11_USAGE_DEFAULT,D3D11_BIND_DEPTH_STENCIL,0,0};
        D3D11_SUBRESOURCE_DATA initial{data,w*4,0};
        ComPtr<ID3D11Texture2D> tex;
        CHECK(SUCCEEDED(device->CreateTexture2D(&desc,data ? &initial : nullptr,&tex)));
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format=format==DXGI_FORMAT_R32_TYPELESS ? DXGI_FORMAT_D32_FLOAT :
            format==DXGI_FORMAT_R24G8_TYPELESS ? DXGI_FORMAT_D24_UNORM_S8_UINT : format;
        dv.ViewDimension=samples==1 ? D3D11_DSV_DIMENSION_TEXTURE2D : D3D11_DSV_DIMENSION_TEXTURE2DMS;
        CHECK(SUCCEEDED(device->CreateDepthStencilView(tex.Get(),&dv,dsv.ReleaseAndGetAddressOf())));
        context->OMSetRenderTargets(0,nullptr,dsv.Get());
    }
    std::array<ULONG,5> Counts() {
        return {Refs(shader.Get()),Refs(srv.Get()),Refs(uav.Get()),Refs(cb.Get()),Refs(dsv.Get())};
    }
    void CheckState() {
        ComPtr<ID3D11ComputeShader> cs;
        ComPtr<ID3D11ShaderResourceView> read;
        ComPtr<ID3D11UnorderedAccessView> write;
        ComPtr<ID3D11Buffer> buffer;
        ComPtr<ID3D11DepthStencilView> target;
        context->CSGetShader(&cs,nullptr,nullptr);
        context->CSGetShaderResources(0,1,&read);
        context->CSGetUnorderedAccessViews(0,1,&write);
        context->CSGetConstantBuffers(0,1,&buffer);
        context->OMGetRenderTargets(0,nullptr,&target);
        CHECK(cs.Get()==shader.Get());
        CHECK(read.Get()==srv.Get());
        CHECK(write.Get()==uav.Get());
        CHECK(buffer.Get()==cb.Get());
        CHECK(target.Get()==dsv.Get());
    }
};

void Verify(Warp& w,unsigned width,unsigned height,unsigned left,unsigned top,unsigned dx,unsigned dy,
            DXGI_FORMAT format,bool reversed) {
    rendererDevice=w.device.Get();
    Commander owner(MakeCamera(1,reversed));
    const bool packed=format==DXGI_FORMAT_D24_UNORM_S8_UINT || format==DXGI_FORMAT_R24G8_TYPELESS;
    std::vector<float> pixels(width*height);
    std::vector<unsigned> raw(width*height);
    std::mt19937 rng(width+dy);
    for(unsigned i=0;i<width*height;++i) {
        if(packed) {
            raw[i]=(rng()%113==0) ? 0xFFFFFFFFu : 0xFF000000u;
            pixels[i]=raw[i]&1 ? 1.f : 0.f;
        } else pixels[i]=static_cast<float>(rng()&0xFFFFFF)/16777216.f;
    }
    const void* data=packed ? static_cast<void*>(raw.data()) : static_cast<void*>(pixels.data());
    w.Target(width,height,1,data,format);
    D3D11_VIEWPORT vp{static_cast<float>(left),static_cast<float>(top),static_cast<float>(dx),static_cast<float>(dy),0,1};
    w.context->RSSetViewports(1,&vp);
    owner.begin(&owner);
    auto* h=Current(owner.view());
    CHECK(h);
    const auto refs=w.Counts();
    Commander other;
    NoteOpaque(w.context.Get(),other.view());
    for(const auto& s:h->slots)CHECK(!s.pending);
    NoteOpaque(w.context.Get(),owner.view());
    w.CheckState();
    CHECK(refs==w.Counts());
    Slot* pending=nullptr;
    for(auto& s:h->slots)if(s.pending==h->frame)pending=&s;
    CHECK(pending);
    CHECK(h->built!=h->frame || !h->pyramid.valid);
    owner.end(&owner);
    const unsigned tile=8*((std::max(dx,dy)+2047)/2048);
    const unsigned cols=(dx+tile-1)/tile,rows=(dy+tile-1)/tile;
    CHECK(pending->grid.wide==cols && pending->grid.high==rows && pending->grid.tile==tile);
    std::vector<float> expected(cols*rows,reversed ? 1.f : 0.f);
    for(unsigned y=0;y<dy;++y)for(unsigned x=0;x<dx;++x) {
        auto& value=expected[y/tile*cols+x/tile];
        const float z=pixels[(top+y)*width+left+x];
        value=reversed ? std::min(z,value) : std::max(z,value);
    }
    // Only the software reference fixture reads raw tiles. End the simulated frame first,
    // then validate the independent CPU result before handing the completed copy to Poll.
    D3D11_MAPPED_SUBRESOURCE map{};
    CHECK(w.context->Map(pending->texture.Get(),0,D3D11_MAP_READ,0,&map)==S_OK);
    for(unsigned y=0;y<rows;++y) {
        const auto* row=reinterpret_cast<const float*>(static_cast<const unsigned char*>(map.pData)+y*map.RowPitch);
        for(unsigned x=0;x<cols;++x)CHECK(row[x]==expected[y*cols+x]);
    }
    w.context->Unmap(pending->texture.Get(),0);
    EndFrame();
    owner.begin(&owner);
    CHECK(h->pyramid.valid && h->built==h->frame-1 && !pending->pending);
    CHECK(h->pyramid.tileX==static_cast<float>(dx)/(2*tile) && h->pyramid.tileY==static_cast<float>(dy)/(2*tile));
    for(unsigned i=0;i<cols*rows;++i) {
        const float z=expected[i];
        CHECK(h->pyramid.level[0][i]==(z==(reversed ? 0.f : 1.f) ? kSky : Distance(z,h->pyramid.camera)));
    }
    SlotOrder(*pending);
    NoteOpaque(w.context.Get(),owner.view());
    CHECK(pending->pending==h->frame);
    owner.end(&owner);
    settings.sceneOcclusion=2;
    owner.begin(&owner);
    CHECK(!pending->pending && pending->texture && !h->pyramid.valid);
    owner.end(&owner);
    settings.sceneOcclusion=3;
    std::printf("WARP %ux%u (%u,%u) %ux%u fmt=%u reversed=%d tiles=%u\n",
                width,height,left,top,dx,dy,format,reversed,cols*rows);
}

void HistoryLifetime(Warp& w) {
    Commander a,b;
    std::array<unsigned char,0x68> node{};
    edf::Put(node.data(),0x58,100.f);
    edf::Put(node.data(),0x64,2.f);
    auto* item=node.data();
    edf::Put(a.data(),0x20,&item);
    auto culled=[&] {
        edf::Put(a.data(),0x30,std::uint64_t{1});
        NoteCollected(&a,a.data());
        return At<std::uint64_t>(a.data(),0x30)==0;
    };
    ResetOcclusion();
    w.Target(256,256,1,nullptr,DXGI_FORMAT_D32_FLOAT);
    w.context->ClearDepthStencilView(w.dsv.Get(),D3D11_CLEAR_DEPTH,Depth(MakeCamera(),50),0);
    D3D11_VIEWPORT vp{0,0,256,256,0,1};
    w.context->RSSetViewports(1,&vp);
    const auto first=sceneFrame.load();
    a.begin(&a);
    auto* h=Current(a.view());
    CHECK(h && h->frame==first);
    NoteOpaque(w.context.Get(),a.view());
    a.end(&a);
    Slot* copy=nullptr;
    for(auto& s:h->slots)if(s.pending==first)copy=&s;
    CHECK(copy);
    D3D11_MAPPED_SUBRESOURCE map{};
    CHECK(w.context->Map(copy->texture.Get(),0,D3D11_MAP_READ,0,&map)==S_OK);
    w.context->Unmap(copy->texture.Get(),0);
    a.begin(&a);
    CHECK(!culled() && copy->pending==first);
    a.end(&a);
    for(int i=0;i<3;++i) {
        EndFrame();
        b.begin(&b);
        b.end(&b);
    }
    a.begin(&a);
    CHECK(h->built==first && culled());
    NoteOpaque(w.context.Get(),a.view());
    CHECK(copy->pending==first+3);
    a.end(&a);
    // Hold the newer copy aside to isolate expiration of the built pyramid.
    const Slot pending=*copy;
    copy->pending=0;
    EndFrame();
    b.begin(&b);
    b.end(&b);
    a.begin(&a);
    CHECK(!culled() && !h->pyramid.valid);
    *copy=pending;
    a.end(&a);
    settings.frameRateCap=0;
    for(int i=0;i<3;++i)EndFrame();  // no view edges during this hot switch
    settings.frameRateCap=170;
    a.begin(&a);
    CHECK(!culled() && !copy->pending && !h->pyramid.valid);
    Seed(*h);
    CHECK(culled());
    ResetOcclusion();
    CHECK(!culled() && !h->pyramid.valid);
    a.end(&a);
    a.begin(&a);
    h=Current(a.view());
    CHECK(h);
    Seed(*h);
    CHECK(culled());
    Warp replacement;
    rendererDevice=replacement.device.Get();
    CHECK(!culled() && !h->pyramid.valid && !copy->texture);
    a.end(&a);
    rendererDevice=w.device.Get();
}

void TargetChanges(Warp& w) {
    ResetOcclusion();
    Commander a,b;
    auto bind=[&](unsigned width,unsigned samples) {
        w.Target(width,256,samples,nullptr,DXGI_FORMAT_D32_FLOAT);
        const D3D11_VIEWPORT vp{0,0,static_cast<float>(width),256,0,1};
        w.context->RSSetViewports(1,&vp);
        w.context->ClearDepthStencilView(w.dsv.Get(),D3D11_CLEAR_DEPTH,Depth(MakeCamera(),50),0);
    };
    auto prime=[&](Commander& owner) {
        owner.begin(&owner);
        auto* h=Current(owner.view());
        CHECK(h);
        NoteOpaque(w.context.Get(),owner.view());
        Seed(*h);
        CHECK(h->pyramid.valid && h->built && std::any_of(std::begin(h->slots),std::end(h->slots),
            [&](const Slot& slot){return slot.pending==h->frame;}));
        owner.end(&owner);
        return h;
    };
    auto cleared=[](const History& h) {
        CHECK(!h.pyramid.valid && !h.built);
        for(const auto& slot:h.slots)CHECK(!slot.pending);
    };
    EndFrame();
    bind(256,1);
    auto* first=prime(a);
    auto* second=prime(b);
    CHECK(first!=second);
    a.begin(&a);
    bind(320,1);
    NoteOpaque(w.context.Get(),a.view());  // same frame: even a duplicate capture must notice a resize
    CHECK(!first->pyramid.valid && !first->built);
    CHECK(first->slots[2].pending==first->frame && first->slots[2].grid.width==320);
    cleared(*second);
    a.end(&a);
    EndFrame();
    prime(a);
    prime(b);
    a.begin(&a);
    bind(320,4);
    NoteOpaque(w.context.Get(),a.view());
    cleared(*first);
    cleared(*second);
    a.end(&a);
    EndFrame();
    bind(320,1);
    a.begin(&a);
    cleared(*first);
    NoteOpaque(w.context.Get(),a.view());
    CHECK(first->slots[2].pending==first->frame);
    a.end(&a);
}

void MovingOccluder(unsigned hz,unsigned lag,float distance) {
    // A wall at 10 m covers everything to the right of its moving left edge.
    // The stationary sphere projects to a circle centred on the optical axis.
    constexpr float radius=2,wallZ=10,speed=60;
    const auto camera=MakeCamera();
    const float circle=radius/std::sqrt(distance*distance-radius*radius);
    auto edge=[&](int frame) {return (frame-0.5f)*speed/(hz*wallZ);};
    Commander owner(camera);
    std::array<unsigned char,0x68> node{};
    edf::Put(node.data(),0x58,distance);
    edf::Put(node.data(),0x64,radius);
    auto* target=node.data();
    edf::Put(owner.data(),0x20,&target);
    ResetOcclusion();
    unsigned run=0,peak=0,hidden=0,visible=0;
    for(int f=-10;f<=10;++f) {
        EndFrame();
        owner.begin(&owner);
        auto* h=Current(owner.view());
        CHECK(h);
        auto& p=h->pyramid;
        p=MakeGrid(camera,240,135);
        const float oldEdge=edge(f-static_cast<int>(lag));
        std::vector<float> depth(p.wide*p.high,1.f);
        for(unsigned x=0;x<p.wide;++x) {
            if(x/p.tileX-1<oldEdge)continue;  // only fully covered tiles occlude
            for(unsigned y=0;y<p.high;++y)depth[y*p.wide+x]=Depth(camera,wallZ);
        }
        Build(p,depth.data(),p.wide*sizeof(float));
        h->built=sceneFrame.load()-lag;
        edf::Put(owner.data(),0x30,std::uint64_t{1});
        NoteCollected(&owner,owner.data());
        const bool removed=At<std::uint64_t>(owner.data(),0x30)==0;
        owner.end(&owner);
        // Circular segment to the left of the current edge, independent of the old depth grid.
        const float u=std::clamp(edge(f)/circle,-1.f,1.f);
        const float fraction=(std::acos(-u)+u*std::sqrt(1-u*u))/std::acos(-1.f);
        if(removed)++hidden;
        if(fraction>0.5f)++visible;
        run=removed && fraction>0.5f ? run+1 : 0;
        peak=std::max(peak,run);
        CHECK(run<=3);
    }
    CHECK(hidden && visible);
    std::printf("moving wall hz=%u lag=%u target=%g m peak=%u\n",hz,lag,distance,peak);
}

enum class Motion { together,forward,backward,half,stationary };

void CameraMotion(Warp& w,Motion motion,const char* name) {
    constexpr unsigned width=1920,height=1080;
    constexpr float radius=2,distance=110;
    const bool axial=motion==Motion::forward || motion==Motion::backward;
    const bool blocked=motion==Motion::stationary;
    Commander owner;
    std::array<unsigned char,0x68> node{};
    auto* target=node.data();
    edf::Put(owner.data(),0x20,&target);
    edf::Put(target,0x64,radius);
    ResetOcclusion();
    D3D11_VIEWPORT vp{0,0,width,height,0,1};
    w.context->RSSetViewports(1,&vp);
    std::vector<float> pixels(width*height);
    Slot delayed;
    unsigned tested=0,baseline=0,hidden=0;
    for(int n=0;n<10;++n) {
        const float eyeX=axial ? 0.f : 2.f*n;
        const float eyeZ=axial ? (motion==Motion::forward ? 2.f : -2.f)*n : 0.f;
        const float wallZ=eyeZ+10;
        const float left=blocked ? -10.f : motion==Motion::half ? 1.f*n : axial ? -5.f : eyeX;
        const float edge=(left-eyeX)/(wallZ-eyeZ);
        const float centre[]{eyeX+(blocked ? 0.f : edge*distance)-0.5f,0,eyeZ+distance};
        std::memcpy(target+0x50,centre,sizeof(centre));
        auto camera=MakeCamera();
        camera.view[12]=-eyeX;
        camera.view[14]=-eyeZ;
        edf::Put(owner.view(),0x20,camera);
        EndFrame();
        owner.begin(&owner);
        auto* h=Current(owner.view());
        CHECK(h);
        if(n>=2) {
            CHECK(h->built+2==h->frame && h->pyramid.valid);
            CHECK(h->pyramid.wide==240 && h->pyramid.high==135);
            // Tangent rays bound the sphere's projected ellipse. Normalize its horizontal
            // chord to a unit circle to integrate the area left of today's wall.
            const double x=centre[0]-eyeX,z=centre[2]-eyeZ,d=z*z-radius*radius;
            const double u=std::clamp((edge*d-x*z)/(radius*std::sqrt(x*x+d)),-1.,1.);
            const double visible=(std::acos(-u)+u*std::sqrt(1-u*u))/std::acos(-1.);
            CHECK(blocked ? visible==0 : visible>0.5);
            ++tested;
            if(Hidden(h->pyramid,centre,radius))++baseline;
            edf::Put(owner.data(),0x30,std::uint64_t{1});
            NoteCollected(&owner,owner.data());
            if(!At<std::uint64_t>(owner.data(),0x30))++hidden;
        } else CHECK(!h->pyramid.valid);
        // Keep the newest real readback out of Poll for one frame, independent of WARP speed.
        h->slots[0]=std::move(delayed);
        std::fill(pixels.begin(),pixels.end(),1.f);
        const auto first=static_cast<unsigned>(std::clamp(std::ceil((1+edge)*width/2),0.f,float(width)));
        for(unsigned y=0;y<height;++y)
            std::fill_n(pixels.data()+y*width+first,width-first,Depth(camera,wallZ-eyeZ));
        w.Target(width,height,1,pixels.data(),DXGI_FORMAT_D32_FLOAT);
        NoteOpaque(w.context.Get(),owner.view());
        auto& copy=h->slots[2];
        CHECK(copy.pending==h->frame);
        D3D11_MAPPED_SUBRESOURCE map{};
        CHECK(w.context->Map(copy.texture.Get(),0,D3D11_MAP_READ,0,&map)==S_OK);
        w.context->Unmap(copy.texture.Get(),0);
        delayed=std::move(copy);
        copy=Slot{};
        owner.end(&owner);
    }
    std::printf("motion=%s tested=%u history-only=%u culled=%u\n",name,tested,baseline,hidden);
    CHECK(tested==8);
    if(motion==Motion::together || blocked)CHECK(baseline==tested);
    CHECK(hidden==(blocked ? tested : 0));
}

void Devices() {
    Warp w;
    rendererDevice=w.device.Get();
    Lists(1000);
    Lists(2000);
    Eviction();
    HistoryLifetime(w);
    CameraMotion(w,Motion::together,"together");
    CameraMotion(w,Motion::forward,"forward");
    CameraMotion(w,Motion::backward,"backward");
    CameraMotion(w,Motion::half,"half");
    CameraMotion(w,Motion::stationary,"stationary-wall");
    for(unsigned hz:{60u,170u})for(unsigned lag:{1u,2u,3u})
        for(float distance:{100.f,110.f})MovingOccluder(hz,lag,distance);
    CHECK(!sourceLogs);
    settings.debug=true;
    Verify(w,1920,1080,0,0,1920,1080,DXGI_FORMAT_D32_FLOAT,false);
    CHECK(sourceLogs==1 && sourceSamples==1 && sourceFormat==DXGI_FORMAT_D32_FLOAT);
    Verify(w,3840,2160,0,0,3840,2160,DXGI_FORMAT_R32_TYPELESS,false);
    CHECK(sourceLogs==1);
    settings.debug=false;
    Verify(w,3840,2160,1920,0,1920,2160,DXGI_FORMAT_D32_FLOAT,true);
    Verify(w,1920,1080,1,2,1917,1077,DXGI_FORMAT_R32_TYPELESS,true);
    Verify(w,321,247,0,0,321,247,DXGI_FORMAT_D24_UNORM_S8_UINT,false);
    Verify(w,321,247,2,5,319,242,DXGI_FORMAT_R24G8_TYPELESS,true);
    Commander owner;
    w.Target(256,256,4,nullptr,DXGI_FORMAT_D32_FLOAT);
    D3D11_VIEWPORT vp{0,0,256,256,0,1};
    w.context->RSSetViewports(1,&vp);
    const auto before=logs;
    for(int i=0;i<2;++i) {
        owner.begin(&owner);
        NoteOpaque(w.context.Get(),owner.view());
        for(const auto& s:Current(owner.view())->slots)CHECK(!s.pending);
        owner.end(&owner);
    }
    CHECK(msaaLogs==1 && logs==before+1);
    TargetChanges(w);
    Warp second;
    Verify(second,97,85,0,0,97,85,DXGI_FORMAT_D32_FLOAT,false);
    CHECK(gpu.device.Get()==second.device.Get());
}
}

int main(int argc,char** argv) {
    if(argc<2 || !*argv[1])return 77;
    auto module=LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    CHECK(module);
    const auto* base=reinterpret_cast<const unsigned char*>(module);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(base+reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    CHECK(nt->FileHeader.TimeDateStamp==0x678CCB46 && nt->FileHeader.Machine==IMAGE_FILE_MACHINE_AMD64);
    crew::image=reinterpret_cast<unsigned char*>(module);
    for(float sign:{1.f,-1.f})for(bool reverse:{false,true}) {
        Logic(sign,reverse);
        NearPlane(sign,reverse);
        Random(sign,reverse);
    }
    Install();
    Devices();
    CHECK(!unexpectedCalls);
    CHECK(FreeLibrary(module));
    std::printf("scene_occlusion: %u checks passed\n",checks);
    return 0;
}
