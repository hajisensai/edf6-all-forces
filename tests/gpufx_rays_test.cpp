// A real inline-ray integration test. The occluder behind the camera cannot
// appear in scene depth. Only the hardware traversal can find it.
#include "gpufx/gpufx_rays.h"
#include "gpufx/gpufx_ray_srv.h"
#include "gpufx/gpufx_world_actors.h"
#include "gpufx_detail_fixture.h"
#include "gpufx/gpufx_world_detail_worker.h"
#include <Windows.h>
#include <d3d11.h>
#ifdef EDF6_RAYS_TEST
#include <d3d12.h>
#endif
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
using namespace crew::gpufx::rays;
using Microsoft::WRL::ComPtr;
namespace {
// D3D11 may intern identical views, so count calls, not just distinct pointers.
struct CountingDevice {
    ID3D11Device* device;
    unsigned creates=0;
    HRESULT CreateShaderResourceView(ID3D11Resource* texture,const D3D11_SHADER_RESOURCE_VIEW_DESC* desc,
                                     ID3D11ShaderResourceView** out) noexcept {
        ++creates;
        return device->CreateShaderResourceView(texture,desc,out);
    }
};

struct Lifetime final : IUnknown {
    inline static std::atomic<unsigned> destroyed{0};
    std::atomic<ULONG> refs{1};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid!=__uuidof(IUnknown))return E_NOINTERFACE;
        *out=static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left=--refs;
        if(!left)delete this;
        return left;
    }
    ~Lifetime() {++destroyed;}
};

bool RaySrvCache() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                                &device,nullptr,&context)))return false;
    CountingDevice counted{device.Get()};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=64;desc.Height=32;desc.ArraySize=1;desc.MipLevels=2;
    desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R16G16B16A16_TYPELESS;
    desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    D3D11_RENDER_TARGET_VIEW_DESC rtv{};
    rtv.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;rtv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
    auto texture=[&] {
        ComPtr<ID3D11Texture2D> t;
        if(FAILED(device->CreateTexture2D(&desc,nullptr,&t)))return t;
        static constexpr GUID tag={0x4fa25cd6,0xae23,0x4fae,{0xac,0x81,0xe2,0x0a,0x29,0xb6,0x2c,0x59}};
        ComPtr<IUnknown> observer;
        observer.Attach(new Lifetime);
        if(FAILED(t->SetPrivateDataInterface(tag,observer.Get())))t.Reset();
        return t;
    };
    Lifetime::destroyed=0;
    HdrRaySrvCache cache;
    cache.ObserveSize(desc.Width,desc.Height);
    for(unsigned i=0;i<100;++i) {
        auto t=texture();
        if(!t || !cache.Get(&counted,t.Get(),rtv))return false;
        cache.ObserveSize(desc.Width,desc.Height);
        if(!cache.Get(&counted,t.Get(),rtv) || counted.creates!=i+1)return false;
    }
    context->Flush();
    const unsigned evicted=Lifetime::destroyed.load();
    cache.Clear();
    context->Flush();
    std::printf("WARP HDR: creates=%u for 200 requests, destroyed before clear=%u after clear=%u/100\n",
                counted.creates,evicted,Lifetime::destroyed.load());
    if(evicted!=96 || Lifetime::destroyed!=100)return false;

    // Two views alternating between two buffers each, then two other views of the same texture.
    ComPtr<ID3D11Texture2D> targets[4];
    for(auto& t:targets)if(!(t=texture()))return false;
    for(int pass=0;pass<2;++pass)for(auto& t:targets) {
        cache.ObserveSize(desc.Width,desc.Height);
        if(!cache.Get(&counted,t.Get(),rtv))return false;
    }
    if(counted.creates!=104)return false;
    for(int i=0;i<2;++i) {
        if(!i)rtv.Texture2D.MipSlice=1;
        else rtv.Format=DXGI_FORMAT_R16G16B16A16_UNORM;
        auto view=cache.Get(&counted,targets[3].Get(),rtv);
        if(!view)return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC actual{};
        view->GetDesc(&actual);
        if(actual.Format!=rtv.Format || actual.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D ||
           actual.Texture2D.MipLevels!=1 || actual.Texture2D.MostDetailedMip!=1)return false;
    }
    for(auto& t:targets)t.Reset();
    cache.ObserveSize(desc.Width,desc.Height+1);
    context->Flush();
    return counted.creates==106 && Lifetime::destroyed==104;
}

float Half(unsigned short bits) {
    const int exponent=(bits>>10)&31;
    const float fraction=static_cast<float>(bits&1023)/1024.f;
    return exponent ? std::ldexp(1.f+fraction,exponent-15) : std::ldexp(fraction,-14);
}
struct Runner {
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> c;
    Bridge gpu;
    ComPtr<ID3D11Texture2D> read;
    Camera camera{};
    bool starts(Bridge& bridge,ID3D11DeviceContext* context) {
        // The cold call cannot submit or expose stale history in either mode.
        return !bridge.Prepare(context) && !bridge.Failure() && bridge.Error()==S_FALSE &&
               !bridge.Trace(camera,nullptr,true) && !bridge.Trace(camera,nullptr,false) &&
               !bridge.Result() && !bridge.Input() && !bridge.History() && !bridge.PreparedTarget();
    }
    bool ready(Bridge& bridge) {
        const auto start=GetTickCount64();
        while(GetTickCount64()-start<15000) {
            if(bridge.Prepare(c.Get()))return !bridge.Failure() && bridge.Error()==S_OK && bridge.PreparedTarget();
            if(bridge.Failure() || bridge.Error()!=S_FALSE)return false;
            Sleep(2);
        }
        const auto info=bridge.Startup();
        std::printf("DXR background creation timed out stage=%s started=%u retired=%u cancelled=%u compiled=%u reused=%u\n",
                    info.stage,info.started,info.retired,info.cancelled,info.compiled,info.reused);
        return false;
    }
    bool init() {
        if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_SINGLETHREADED,
                nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&c)))return false;
        camera.projection[0]=.5625f;camera.projection[1]=1.f;
        camera.light[0]=.6f;camera.light[2]=.8f;camera.light[3]=1.f;
        camera.up[2]=1;camera.up[3]=-1;
        for(int i=0;i<16;i+=5)camera.view[i]=1;
        return starts(gpu,c.Get()) && ready(gpu);
    }
    bool render(const Triangle* extra,unsigned count,float depth=10.f,const Actor* actors=nullptr,
                unsigned instances=0,const Snapshot& snapshot={},const ActorSnapshot& batch={}) {
        auto* rt=gpu.Prepare(c.Get());
        if(!rt)return false;
        const float packed[4]={.36f,.36f,.36f,depth};
        c->ClearRenderTargetView(rt,packed);
        camera.additional=count;
        return gpu.Trace(camera,extra,false,actors,instances,snapshot,batch) && gpu.Result() && gpu.Input();
    }
    bool pixel(float* out,std::vector<unsigned short>* shadow=nullptr) {
        if(!gpu.Result())return false;
        ComPtr<ID3D11Resource> texture;
        gpu.Result()->GetResource(&texture);
        if(!read) {
            D3D11_TEXTURE2D_DESC desc{};desc.Width=kWidth;desc.Height=kHeight;
            desc.MipLevels=desc.ArraySize=1;desc.SampleDesc.Count=1;
            desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(d->CreateTexture2D(&desc,nullptr,&read)))return false;
        }
        c->CopyResource(read.Get(),texture.Get());
        D3D11_MAPPED_SUBRESOURCE data{};
        if(FAILED(c->Map(read.Get(),0,D3D11_MAP_READ,0,&data)))return false;
        const auto* center=reinterpret_cast<const unsigned short*>(static_cast<unsigned char*>(data.pData)+kHeight/2*data.RowPitch)+kWidth/2*4;
        for(int j=0;j<4;++j)out[j]=Half(center[j]);
        if(shadow) {
            shadow->resize(kWidth*kHeight);
            for(unsigned y=0;y<kHeight;++y) {
                const auto* row=reinterpret_cast<const unsigned short*>(static_cast<unsigned char*>(data.pData)+y*data.RowPitch);
                for(unsigned x=0;x<kWidth;++x)(*shadow)[y*kWidth+x]=row[x*4+3];
            }
        }
        c->Unmap(read.Get(),0);
        return true;
    }
    bool staticPages() {
        namespace geo=crew::gpufx::worldgeo;
        const auto draw=[&](const Snapshot& source,float* p,std::vector<unsigned short>* shade=nullptr) {
            return render(source->data(),static_cast<unsigned>(source->size()),10.f,nullptr,0,source) && pixel(p,shade);
        };
        const auto coarse=geo::fixture::City(false),complete=geo::fixture::City(true);
        if(!coarse || !complete || !complete->layer)return false;
        float p[4]{};
        std::vector<unsigned short> before,after,restored;
        if(!draw(coarse,p,&before) || !draw(complete,p,&after) || gpu.WorldRebuilt())return false;
        const auto info=gpu.Pages();
        unsigned changed=0;
        for(std::size_t i=0;i<before.size();++i)changed+=before[i]!=after[i];
        std::printf("DXR pages primary=%zu extra=%u unique=%u active=%u built=%u instances=%u changed=%u GPU_bytes=%llu\n",
            complete->size(),info.triangles,info.unique,info.active,info.built,info.instances,changed,
            static_cast<unsigned long long>(info.allocated));
        if(!changed || info.triangles!=13257 || info.instances!=280 || info.built!=info.planned || !info.allocated)return false;
        if(!draw(complete,p) || gpu.Pages().built || gpu.WorldRebuilt())return false;
        if(complete->confirmed.count.load()!=info.triangles)return false;
        std::printf("DXR fence confirmed %u supplementary triangles\n",complete->confirmed.count.load());
        if(!draw(coarse,p,&restored) || gpu.Pages().active || before!=restored)return false;
        if(!draw(complete,p) || gpu.Pages().built || gpu.WorldRebuilt())return false;
        // Force two uploads. Only the last page shadows this pixel.
        // No uninitialized page may be referenced on the first draw.
        auto staged=std::make_shared<Scene>();
        auto stagedLayer=std::make_shared<StaticLayer>();
        for(unsigned i=0;i<2*kPageWriteSlots;++i) {
            const float z=3.f+float(i)*.1f;
            auto page=std::make_shared<Page>();
            page->faces.push_back(geo::LocalTriangle({-18,-6,z},{18,-6,z},{18,6,z}));
            page->faces.push_back(geo::LocalTriangle({-18,-6,z},{18,6,z},{-18,6,z}));
            const float x=i+1==2*kPageWriteSlots ? 0.f : 200.f;
            page->poses.push_back(geo::ModelPose({{x,0,0},buildingmotion::Orientation({})},{}));
            stagedLayer->Add(page);
        }
        staged->layer=stagedLayer;
        if(!draw(staged,p) || gpu.Pages().active!=kPageWriteSlots || p[3]>.001f)return false;
        if(!draw(staged,p) || gpu.Pages().active!=2*kPageWriteSlots || p[3]<.25f)return false;
        if(staged->confirmed.count.load()!=2*kPageWriteSlots)return false;
        if(!draw(staged,p) || gpu.Pages().built || p[3]<.25f)return false;
        if(staged->confirmed.count.load()!=4*kPageWriteSlots)return false;
        // A tilted receiver reflects a wall wholly behind the camera.
        // Compare the same wall through the world and page paths including
        // direct visibility, surface normal, indirect light and specular.
        const auto panel=[](float dx,bool cached) {
            auto scene=std::make_shared<Scene>();
            auto layer=std::make_shared<StaticLayer>();
            auto page=std::make_shared<Page>();
            const geo::Vec3 a{-20,-6.75f,2},b{20,6.75f,2},c0{20,-6.75f,2},d0{-20,6.75f,2};
            if(cached) {
                page->faces={geo::LocalTriangle(a,b,c0),geo::LocalTriangle(a,d0,b)};
                page->poses.push_back(geo::ModelPose({{dx,0,0},buildingmotion::Orientation({})},{}));
                layer->Add(page);scene->layer=layer;
            } else {
                geo::Triangle(*scene,a,b,c0,{.29f,.286f,.27f});
                geo::Triangle(*scene,a,d0,b,{.29f,.286f,.27f});
            }
            return scene;
        };
        const auto original=camera;
        camera.environment[3]=1;
        camera.up[1]=.52f;camera.up[2]=std::sqrt(1.f-.52f*.52f);
        float direct[4]{},cached[4]{},away[4]{};
        if(!draw(panel(0,false),direct) || !draw(panel(0,true),cached) ||
           !draw(panel(200,true),away) || gpu.Pages().built)return false;
        camera=original;
        std::printf("DXR page wall direct %.5f/%.5f cached %.5f/%.5f moved %.5f/%.5f\n",
            direct[0],direct[3],cached[0],cached[3],away[0],away[3]);
        return direct[3]>.25f && cached[3]>away[3]+.2f && !std::memcmp(direct,cached,sizeof(direct));
    }
    bool sparseSamples() {
        // At z=2 the four old solar samples land outside this 10 cm
        // frame. On the same camera a normal-facing red panel falls
        // entirely inside the old four-direction indirect-light ring.
        const Triangle rail[]={
            {{8.95f,-.08f,2},{9.05f,.02f,2},{9.05f,-.08f,2},{1,0,0}},
            {{8.95f,-.08f,2},{8.95f,.02f,2},{9.05f,.02f,2},{1,0,0}}};
        const Triangle panel[]={
            {{-1,-1,2},{1,1,2},{1,-1,2},{1,0,0}},
            {{-1,-1,2},{-1,1,2},{1,1,2},{1,0,0}}};
        float a[4]{},b[4]{};
        if(!render(rail,2) || !pixel(a) || !render(panel,2) || !pixel(b))return false;
        std::printf("DXR angular gaps: rail shadow %.5f, panel red %.5f green %.5f\n",a[3],b[0],b[1]);
        return a[3]>.01f && b[0]>.001f && b[1]==0.f;
    }
    bool indexedShadow() {
        using namespace crew::gpufx::worldgeo;
        fixture::Facade wall;
        DetailPlan plan;
        auto coarse=std::make_shared<Mesh>();
        if(!wall.Build() || !wall.Place(*coarse,plan))return false;
        Details details;
        Refine(coarse,std::move(plan),details,DetailWork::Start);
        if(!details)return false;
        wall.owner.reset(); // no lifetime tied to the map or live object
        const auto start=GetTickCount64();
        while(!details->ready.load(std::memory_order_acquire)) {
            if(GetTickCount64()-start>5000)return false;
            Sleep(1);
        }
        Snapshot accurate=coarse;
        if(!details->Promote(accurate) || accurate->size()!=fixture::Facade::kTotal)return false;
        float plain[4]{},fine[4]{};
        std::vector<unsigned short> before,after;
        const auto draw=[&](const Snapshot& source,float* p,std::vector<unsigned short>& shade) {
            return render(source->data(),static_cast<unsigned>(source->size()),10.f,nullptr,0,source) && pixel(p,&shade);
        };
        if(!draw(coarse,plain,before) || !draw(accurate,fine,after))return false;
        unsigned gained=0,lost=0;
        for(std::size_t i=0;i<before.size();++i) {
            gained+=after[i]>before[i];
            lost+=after[i]<before[i];
        }
        std::printf("DXR indexed: %zu -> %zu triangles, gained %u, lost %u, opening %.5f -> %.5f\n",
            coarse->size(),accurate->size(),gained,lost,plain[3],fine[3]);
        return gained>3000 && !lost && plain[3]==0.f && fine[3]==0.f;
    }
    bool denseShadow() {
        using namespace crew::gpufx::worldgeo;
        PoseSelection selection{};
        Actors initial,complete;
        float matrix[]{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
        const float offset[3]{};
        // A machine with 32 x 32 independent plates behind the camera.
        // Removing even one to make room for the distant crowd can leak
        // sunlight through its silhouette.
        for(unsigned i=0;i<kRankedInstances;++i) {
            matrix[12]=9.f+(float(i%32)-15.5f)*.315f;
            matrix[13]=(float(i/32)-15.5f)*.315f;
            matrix[14]=2.f;
            const float plate[]{.195f,.195f,.16f};
            if(!selection.Bone({},{9,0,2},1,matrix,plate,offset))return false;
        }
        selection.FinishActor();
        selection.Publish(initial);
        for(unsigned i=0;i+1<kActorRoots;++i) {
            matrix[12]=120.f+((i%2) ? 1.f : -1.f)*(6.f+float(i/2%6)*1.55f);
            matrix[13]=(float(i/12)-3.5f)*2.f;
            matrix[14]=150.f;
            const float half[]{.65f,.95f,.65f};
            if(!selection.Bone({},{120,0,150},2,matrix,half,offset))return false;
            selection.FinishActor();
        }
        selection.Publish(complete);
        if(initial.size()!=kRankedInstances || complete.size()!=kRankedInstances+kActorRoots-1)return false;
        float at[4]{};
        std::vector<unsigned short> before,after;
        if(!render(nullptr,0,10.f,initial.data(),static_cast<unsigned>(initial.size())) || !pixel(at,&before) ||
           !render(nullptr,0,10.f,complete.data(),static_cast<unsigned>(complete.size())) || !pixel(at,&after))return false;
        unsigned dark=0,gained=0,lost=0;
        for(std::size_t i=0;i<before.size();++i) {
            dark+=before[i]>0;
            gained+=after[i]>before[i];
            lost+=after[i]<before[i];
        }
        std::printf("DXR crowd: %zu -> %zu instances, %u shaded pixels, gained %u, lost %u\n",
            initial.size(),complete.size(),dark,gained,lost);
        return dark && gained && !lost;
    }
    bool screenMaterial(bool foreignCentre,float* result) {
        auto* rt=gpu.Prepare(c.Get());
        if(!rt)return false;
        // White wall at depth 10 surrounded by a nearer red rim. Replace
        // every coarse cell centre on the rim with unrelated blue sky.
        // Its four geometry corners and actual depth-7 hits stay red.
        std::vector<unsigned short> image(kWidth*kHeight*4);
        for(unsigned y=0;y<kHeight;++y)for(unsigned x=0;x<kWidth;++x) {
            const bool wall=std::abs(int(x)-int(kWidth)/2)<24 && std::abs(int(y)-int(kHeight)/2)<24;
            const bool sky=!wall && foreignCentre && x%4==2 && y%4==2;
            auto* p=image.data()+(y*kWidth+x)*4;
            p[0]=sky ? 0 : 0x3c00;
            p[1]=wall ? 0x3c00 : 0;
            p[2]=wall || sky ? 0x3c00 : 0;
            p[3]=wall ? 0x4900 : sky ? 0 : 0x4700;
        }
        ComPtr<ID3D11Resource> input;
        rt->GetResource(&input);
        c->UpdateSubresource(input.Get(),0,nullptr,image.data(),kWidth*8,0);
        Camera trial=camera;
        trial.additional=0;
        trial.light[3]=0;
        return gpu.Trace(trial,nullptr) && pixel(result);
    }
    int packed() {
        if(!init())return 91;
        namespace geo=crew::gpufx::worldgeo;
        auto scene=std::make_shared<Scene>();
        auto layer=std::make_shared<StaticLayer>();
        auto extra=std::make_shared<ExtraLayer>();
        const auto page=[](unsigned count,float z,float dx) {
            auto p=std::make_shared<Page>();
            p->faces.push_back(geo::LocalTriangle({-20,-6.75f,z},{20,-6.75f,z},{20,6.75f,z}));
            p->faces.push_back(geo::LocalTriangle({-20,-6.75f,z},{20,6.75f,z},{-20,6.75f,z}));
            for(unsigned i=2;i<count;++i) {
                const auto x=50.f+i;
                p->faces.push_back(geo::LocalTriangle({x,0,z},{x,1,z},{x+1,0,z}));
            }
            p->poses.push_back(geo::ModelPose({{dx,0,0},buildingmotion::Orientation({})},{}));
            return p;
        };
        for(unsigned i=0;i<4;++i)layer->Add(page(3+i,5.f+i,200));
        for(unsigned i=0;i<12;++i)extra->Add(page(3+i,13.f-i,i==11 ? 0.f : 200.f));
        layer->extra=extra;scene->layer=layer;
        float sample[4]{};
        unsigned peak=0;
        for(unsigned i=0;i<80;++i) {
            if(!render(scene->data(),0,10.f,nullptr,0,scene) || !pixel(sample))return 92;
            peak=(std::max)(peak,gpu.Pages().addedBuilds);
            if(gpu.Pages().addedPages==12 || scene->extendedStatus.count.load()>=3)break;
            Sleep(3);
        }
        if(!render(scene->data(),0,10.f,nullptr,0,scene) || gpu.Pages().addedBuilds || !pixel(sample))return 93;
        std::printf("DXR packed: base=%u extra=%u builtTogether=%u confirmed=%u shadow=%.6f\n",
            gpu.Pages().active,gpu.Pages().addedPages,peak,scene->extendedConfirmed.count.load(),sample[3]);
        if(peak!=12 || gpu.Pages().active!=4 || scene->extendedConfirmed.count.load()!=102 || sample[3]<.25f)return 94;
        gpu.RetireScene(true);
        if(gpu.History() || gpu.Pages().extraBytes)return 95;
        std::puts("DXR variable-size page upload and retirement passed");
        return 0;
    }
    int wide() {
        if(!init())return 81;
        namespace geo=crew::gpufx::worldgeo;
        camera.environment[0]=camera.environment[1]=camera.environment[2]=.5f;
        const auto pose=[](float x){return geo::ModelPose({{x,0,0},buildingmotion::Orientation({})},{});};
        auto scene=std::make_shared<Scene>(kMaxExtra);
        auto layer=std::make_shared<StaticLayer>();
        auto extra=std::make_shared<ExtraLayer>();
        const auto wall=[&](unsigned count,bool visible) {
            auto page=std::make_shared<Page>();
            page->faces.push_back(geo::LocalTriangle({-20,-6.75f,2},{20,-6.75f,2},{20,6.75f,2}));
            page->faces.push_back(geo::LocalTriangle({-20,-6.75f,2},{20,6.75f,2},{-20,6.75f,2}));
            for(unsigned i=0;i<count;++i)page->poses.push_back(pose(200.f+4.f*i));
            if(visible)page->poses.back()=pose(0);
            return page;
        };
        layer->Add(wall(275,false));
        extra->Add(wall(6495,true));
        layer->extra=extra;scene->layer=layer;
        std::vector<Actor> actors;
        for(unsigned i=0;i<2890;++i)actors.push_back(pose(-200.f-4.f*i));
        float value[4]{};
        for(unsigned i=0;i<80;++i) {
            if(!render(scene->data(),kMaxExtra,10.f,actors.data(),2890,scene) || !pixel(value))return 82;
            if(gpu.Pages().addedInstances==6495 || scene->extendedStatus.count.load()>=3)break;
            Sleep(3);
        }
        const auto stats=gpu.Pages();
        if(!render(nullptr,0) || gpu.Coverage().lost)return 83;
        std::printf("DXR wide: top=%u bytes=%u active=%u confirmed=%u final shadow=%.5f\n",
            scene->treeEntries.count.load(),stats.extraBytes,stats.addedInstances,
            scene->extendedConfirmed.count.load(),value[3]);
        if(value[3]<.25f || stats.addedInstances!=6495 || scene->extendedConfirmed.count.load()!=12990)return 84;
        if(!pixel(value) || value[3]>.001f)return 85;
        gpu.RetireScene(true);
        if(gpu.Pages().extraBytes || gpu.Coverage().extraUploadBytes || gpu.History())return 86;
        std::puts("DXR wide combined actor and static placement retirement passed");
        return 0;
    }
    int adaptive() {
        if(!init())return 71;
        camera.environment[0]=camera.environment[1]=camera.environment[2]=.5f;
        // The centre pixel's four corners and axial sun ray all miss
        // this off-camera strip. Only its lower neighbour sees the
        // discontinuity with the old angular pattern.
        const Triangle rail[]{
            {{8.98f,-.09f,2},{9.01f,-.07f,2},{9.01f,-.09f,2},{0,0,0}},
            {{8.98f,-.09f,2},{8.98f,-.07f,2},{9.01f,-.07f,2},{0,0,0}}};
        float sun[4]{},removed[4]{},bounce[4]{},turned[4]{},back[4]{};
        if(!render(rail,2) || !pixel(sun) || !render(nullptr,0) || !pixel(removed))return 72;
        // A black depth edge beside the receiver asks for extra work.
        // Its colour cannot supply the observed red. The inner red
        // patch lies between the normal and the old hemisphere ring.
        const Triangle inner[]{
            {{.07f,-.05f,2},{.095f,0,2},{.095f,-.05f,2},{0,0,0}},
            {{.07f,-.05f,2},{.07f,0,2},{.095f,0,2},{0,0,0}},
            {{-4.55f,-.06f,2},{-4.43f,0,2},{-4.43f,-.06f,2},{1,0,0}},
            {{-4.55f,-.06f,2},{-4.55f,0,2},{-4.43f,0,2},{1,0,0}}};
        camera.light[3]=0;
        if(!render(inner,4) || !pixel(bounce))return 73;
        camera.view[0]=camera.view[10]=-1.f;
        if(!render(inner,4) || gpu.WorldRebuilt() || !pixel(turned))return 74;
        camera.view[0]=camera.view[10]=1.f;
        if(!render(inner,4) || gpu.WorldRebuilt() || !pixel(back))return 75;
        std::printf("DXR adaptive: sun %.6f removed %.6f inner red %.6f green %.6f turn %.6f return %.6f\n",
            sun[3],removed[3],bounce[0],bounce[1],turned[0],back[0]);
        if(!(sun[3]>.005f && removed[3]==0 && bounce[0]>.001f && bounce[1]==0 && turned[0]==0 &&
             !std::memcmp(bounce,back,sizeof(back))))return 76;
        std::puts("DXR adaptive solar gap, inner hemisphere, turn and invalidation passed");
        return 0;
    }
    int residency(bool growth) {
        if(!init())return 51;
        namespace geo=crew::gpufx::worldgeo;
        camera.environment[0]=camera.environment[1]=camera.environment[2]=.5f;
        const Triangle direct[]={
            {{-20,-6.75f,2},{20,6.75f,2},{20,-6.75f,2},{.29f,.286f,.27f}},
            {{-20,-6.75f,2},{-20,6.75f,2},{20,6.75f,2},{.29f,.286f,.27f}}};
        const auto pose=[](float x){return geo::ModelPose({{x,0,0},buildingmotion::Orientation({})},{});};
        const auto wall=[&](float z,float x) {
            auto page=std::make_shared<Page>();
            page->faces.push_back(geo::LocalTriangle({-20,-6.75f,z},{20,6.75f,z},{20,-6.75f,z}));
            page->faces.push_back(geo::LocalTriangle({-20,-6.75f,z},{-20,6.75f,z},{20,6.75f,z}));
            page->poses.push_back(pose(x));return page;
        };
        const auto sample=[&](float where) {
            auto scene=std::make_shared<Scene>();
            auto layer=std::make_shared<StaticLayer>();
            auto base=wall(4,200.f);
            for(unsigned i=1;i<kPageInstances;++i)base->poses.push_back(pose(200.f+50.f*i));
            layer->Add(base);
            auto extra=std::make_shared<ExtraLayer>();
            extra->references.push_back({0,pose(190.f)});
            extra->instances=1;extra->triangles=2;
            extra->Add(wall(3,210.f));extra->Add(wall(5,220.f));extra->Add(wall(2,where));
            layer->extra=extra;scene->layer=layer;return scene;
        };
        float reference[4]{},clear[4]{},observed[4]{};
        if(!render(direct,2) || !pixel(reference) || !render(nullptr,0) || !pixel(clear))return 52;
        const auto original=sample(0);
        for(unsigned attempt=0;attempt<80;++attempt) {
            if(!render(original->data(),0,10.f,nullptr,0,original) || !pixel(observed))return 53;
            if(gpu.Pages().addedPages==3)break;
            if(original->extendedStatus.count.load()>=3)break;
            Sleep(3);
        }
        const auto active=gpu.Pages();
        std::printf("DXR residency: status=%u slots=%u bytes=%u primary=%u extraPoses=%u extraTriangles=%u direct=%.5f page=%.5f\n",
            original->extendedStatus.count.load(),original->extendedSlots.count.load(),active.extraBytes,active.instances,
            active.addedInstances,active.addedTriangles,reference[3],observed[3]);
        if(active.instances!=kPageInstances || active.addedPages!=3 || active.addedInstances!=4 ||
           active.addedTriangles!=8 || !active.extraBytes || std::memcmp(reference,observed,sizeof(reference)))return 54;
        const auto moved=sample(200.f);
        if(!render(moved->data(),0,10.f,nullptr,0,moved) || !pixel(observed) ||
           gpu.Pages().addedBuilds || std::memcmp(clear,observed,sizeof(clear)))return 55;
        if(original->extendedConfirmed.count.load()!=8 || original->confirmed.count.load()!=1024 ||
           moved->extendedConfirmed.count.load())return 56;
        if(growth) {
            auto expanded=sample(200.f);
            auto next=std::make_shared<StaticLayer>(*expanded->layer);
            auto add=std::make_shared<ExtraLayer>(*next->extra);
            for(unsigned i=0;i<3;++i)add->Add(wall(6.f+i,230.f));
            add->Add(wall(2.f,0));
            next->extra=add;expanded->layer=next;
            Sleep(270); // allow the growth review without issuing work
            unsigned builds=0;
            for(unsigned i=0;i<80;++i) {
                if(!render(expanded->data(),0,10.f,nullptr,0,expanded) || !pixel(observed))return 58;
                builds+=gpu.Pages().addedBuilds;
                if(gpu.Pages().addedPages==7 || expanded->extendedStatus.count.load()>=3)break;
                Sleep(3);
            }
            std::printf("DXR growth: slots=%u built=%u bytes=%u expected=%.5f observed=%.5f\n",
                expanded->extendedSlots.count.load(),builds,gpu.Pages().extraBytes,reference[3],observed[3]);
            if(builds!=4 || gpu.Pages().addedPages!=7 || std::memcmp(reference,observed,sizeof(reference)))return 59;
            if(!render(moved->data(),0,10.f,nullptr,0,moved) || !pixel(observed) ||
               gpu.Pages().addedBuilds || std::memcmp(clear,observed,sizeof(clear)))return 60;
            if(expanded->extendedConfirmed.count.load()!=16)return 61;
            std::puts("DXR stable first bank, second-bank hit and eviction passed");
        }
        gpu.RetireScene(true);
        if(gpu.History() || gpu.Pages().extraBytes || gpu.Pages().addedPages ||
           !render(nullptr,0) || !pixel(observed) || std::memcmp(clear,observed,sizeof(clear)))return 57;
        std::puts("DXR three-page residency, exact radiance, placement reuse and retirement passed");
        return 0;
    }
#ifdef EDF6_RAYS_TEST
    bool retirement() {
        // Keep one blocked submission across another bridge's destruction.
        // Observe release of an actual DXR texture, not merely a list counter.
        static constexpr GUID tag={0xa2dd39e0,0x813b,0x44b2,{0x90,0x2e,0x8c,0xb3,0xa7,0xe9,0xad,0x6a}};
        static bool removed=false;
        const unsigned base=Lifetime::destroyed.load();
        ComPtr<ID3D12Fence> stalled,failed;
        auto submit=[&](Bridge& bridge,bool unsignalled,ID3D12Fence** control) {
            if(!starts(bridge,c.Get()) || !ready(bridge))return false;
            ComPtr<IUnknown> observer;observer.Attach(new Lifetime);
            auto* rt=bridge.Prepare(c.Get());
            if(!rt || FAILED(bridge.PreparedTarget()->SetPrivateDataInterface(tag,observer.Get())))return false;
            const float packed[]={.36f,.36f,.36f,10.f};
            c->ClearRenderTargetView(rt,packed);
            Camera sample=camera;sample.additional=0;
            return bridge.Trace(sample,nullptr,true) && bridge.InjectRetirement(control,unsignalled,&removed);
        };
        {
            Bridge eye;
            if(!submit(eye,false,&stalled))return false;
        }
        gpu.RetireScene(false);
        if(Lifetime::destroyed!=base)return false;
        Bridge replacement;
        if(!submit(replacement,true,&failed) || FAILED(failed->Signal(1)))return false;
        replacement.Reset();
        gpu.RetireScene(false);
        if(Lifetime::destroyed!=base || FAILED(stalled->Signal(1)))return false;
        gpu.Prepare(c.Get());
        if(Lifetime::destroyed!=base+1)return false;
        removed=true;
        gpu.RetireScene(false);
        return Lifetime::destroyed==base+2;
    }
#endif
    // One part of it a run (CMakeLists.txt): on the processor alone all of them together take longer than a test may.
    enum class Part { core,actors,geometry,startup };
    int run(Part part) {
        if(!init()) {
            const char* reason=gpu.Failure();
            const bool skip=!d || gpu.Error()==DXGI_ERROR_UNSUPPORTED || gpu.Error()==E_NOINTERFACE;
            std::printf("DXR %s: %s (0x%08lX)\n",skip ? "skip" : "failure",reason ? reason : "no adapter",gpu.Error());
            return skip ? 77 : 1;
        }
        const Triangle box[]={
            {{-20,-6.75f,2},{20,6.75f,2},{20,-6.75f,2},{1,.08f,.01f}},
            {{-20,-6.75f,2},{-20,6.75f,2},{20,6.75f,2},{1,.08f,.01f}}};
        float clear[4]{},blocked[4]{},wet[4]{},sky[4]{};
        camera.environment[0]=camera.environment[1]=camera.environment[2]=.5f;
        if(!render(nullptr,0) || !pixel(clear) || !render(box,2) || !pixel(blocked))return 2;
        float verify[4]{};
        if(part==Part::core) {
        float plain[4]{},edges[4]{};
        if(!screenMaterial(false,plain) || !screenMaterial(true,edges))return 23;
        std::printf("DXR materials: reference red %.5f, foreign-centre red %.5f blue %.5f\n",plain[0],edges[0],edges[2]);
        if(!(plain[0]>.01f && plain[0]==edges[0] && edges[2]==0.f))return 24;
        // Immutable snapshots with equal payloads reuse the static BLAS,
        // including after the caller releases its earlier publication.
        auto same=std::make_shared<const Scene>(box,box+2);
        if(!render(same->data(),2,10.f,nullptr,0,same) || gpu.WorldRebuilt() || !pixel(verify) || verify[3]!=blocked[3])return 18;
        if(render(box,2,10.f,nullptr,0,same) || gpu.Result())return 19;
        }
        if(part==Part::actors) {
        std::vector<Actor> crowd(kMaxInstances);
        for(unsigned i=0;i<crowd.size();++i) {
            auto& a=crowd[i];
            a.axis[0][0]=4.f;a.axis[1][1]=2.f;a.axis[2][2]=.3f;
            a.centre[0]=1000.f+float(i)*10.f;a.centre[2]=1.f;
        }
        // Same upload ring, full capacity. Only the very last entry
        // intersects the central pixel's sun ray behind the camera.
        if(render(nullptr,0,10.f,crowd.data(),kMaxInstances+1) || gpu.Result())return 20;
        crowd.back().centre[0]=8.f;
        if(!render(nullptr,0,10.f,crowd.data(),kMaxInstances) || !pixel(verify) || verify[3]<.25f)return 21;
        const float actorShadow=verify[3];
        crowd.back().centre[0]=600.f;
        if(!render(nullptr,0,10.f,crowd.data(),kMaxInstances) || !pixel(verify) || verify[3]!=clear[3])return 22;
        std::printf("DXR: last of %u instances shadow %.5f, moved %.5f\n",kMaxInstances,actorShadow,verify[3]);
        // Drive every retired slot through both the normal terrain tail
        // and the full-world overlap. Confirm exact generations and the
        // final bone even when all of the old prefix misses the receiver.
        auto dense=std::make_shared<Scene>(kMaxExtra);
        auto first=std::make_shared<ActorBatch>(crowd.begin(),crowd.begin()+2351);
        first->priority=1039;first->requested=2351;
        first->back().centre[0]=8.f;
        auto moved=std::make_shared<ActorBatch>(*first);
        moved->back().centre[0]=700.f;
        if(render(dense->data(),kMaxExtra,10.f,first->data(),2351,dense,moved) || gpu.Result())return 29;
        for(unsigned i=0;i<12;++i) {
            const auto& batch=(i&1u) ? moved : first;
            const auto size=(i/4==1) ? 0u : kMaxExtra;
            if(!render(size ? dense->data() : nullptr,size,10.f,batch->data(),2351,size ? dense : Snapshot{},batch) ||
               !pixel(verify) || (verify[3]>.25f)!=(i%2==0))return 30;
            if(i==1 && (first->confirmed.count.load()!=2351 || moved->confirmed.count.load()))return 31;
        }
        if(!render(nullptr,0) || !pixel(verify))return 32;
        const auto counters=gpu.Coverage();
        std::printf("DXR actor fences requested=%llu submitted=%llu completed=%llu extra=%llu verified=%llu lost=%llu peak=%u capacity=%u\n",
            counters.requested,counters.submitted,counters.completed,counters.extra,counters.extraCompleted,
            counters.lost,counters.peak,counters.capacity);
        if(counters.lost || counters.peak!=kMaxInstances || counters.completed!=counters.submitted ||
           counters.extraCompleted!=counters.extra || moved->confirmed.count.load()!=2351)return 33;
        // All prior draws have been read back. A new scene must
        // release the grown uploads and forget every old receipt.
        if(!counters.extraUploadBytes)return 34;
        gpu.RetireScene(true);
        if(gpu.History() || gpu.Result() || gpu.Input() || gpu.Coverage().submitted ||
           gpu.Coverage().extraUploadBytes || !gpu.Coverage().capacity)return 35;
        if(!render(nullptr,0) || !pixel(verify) || verify[3]!=clear[3] || gpu.Coverage().completed)return 36;
        // No readback or CPU wait between this old submission and the
        // next scene. Its late receipt must not reach the new counters.
        const auto abandonedPose=std::make_shared<ActorBatch>(*first);
        auto* oldInput=gpu.Prepare(c.Get());
        if(!oldInput)return 39;
        const float grey[]{.36f,.36f,.36f,10.f};
        c->ClearRenderTargetView(oldInput,grey);
        Camera previousScene=camera;previousScene.additional=kMaxExtra;previousScene.time=42.f;
        if(!gpu.Trace(previousScene,dense->data(),true,abandonedPose->data(),2351,dense,abandonedPose))return 40;
        gpu.RetireScene(true);
        auto* newInput=gpu.Prepare(c.Get());
        if(!newInput)return 41;
        c->ClearRenderTargetView(newInput,grey);
        Camera nextScene=camera;nextScene.time=1.f;nextScene.additional=0;
        if(!gpu.Trace(nextScene,nullptr,true) || (gpu.History() && gpu.History()->time!=1.f))return 42;
        if(!render(nullptr,0) || !pixel(verify) || verify[3]!=clear[3])return 43;
        gpu.RetireScene(false);
        if(gpu.Coverage().extraUploadBytes || gpu.Coverage().completed ||
           gpu.Coverage().submitted || abandonedPose->confirmed.count.load())return 44;
        std::puts("DXR scene retirement: no inherited history, uploads or actor receipts");
        return 0;
        }
        if(part==Part::geometry) {
        if(!denseShadow())return 25;
        if(!indexedShadow())return 26;
        if(!sparseSamples())return 27;
        if(!staticPages())return 28;
        gpu.RetireScene(true);
        if(gpu.Pages().active || gpu.Pages().planned || gpu.History() || gpu.Input() || gpu.Result())return 37;
        if(!render(box,2) || !gpu.WorldRebuilt() || !pixel(verify) || verify[3]!=blocked[3])return 38;
        std::puts("DXR dense, indexed, sparse and paged geometry passed");
        return 0;
        }
        camera.environment[3]=1.f;
        float covered[4]{};
        if(!render(box,2) || !pixel(covered) || covered[0]!=blocked[0])return 9;
        // Sloped wet surface: vertical rain misses the wall, reflection hits.
        camera.up[1]=.52f;camera.up[2]=std::sqrt(1.f-.52f*.52f);
        if(!render(box,2) || !pixel(wet) || !render(box,2,0.f) || !pixel(sky))return 3;
        std::printf("DXR: shadow %.5f -> %.5f, diffuse %.5f/%.5f, wet red %.5f, sky %.5f\n",
            clear[3],blocked[3],blocked[0],blocked[1],wet[0],sky[3]);
        if(!(clear[3]<.001f && blocked[3]>.25f && blocked[0]>blocked[1]+.005f && wet[0]>blocked[0]+.02f && sky[3]==0))return 4;
        // Invalid input is refused and cannot replay the last frame.
        if(!gpu.Prepare(c.Get()))return 5;
        camera.additional=kMaxExtra+1;
        if(gpu.Trace(camera,nullptr) || gpu.Result())return 6;
        for(int i=0;i<20;++i) {
            if(!render(box,(i%2)*2) || !pixel(wet) || (wet[3]>.25f)!=(i%2!=0))return 7;
        }
        if(part==Part::core){std::puts("DXR hit, occlusion, GI, reflection and clear depth passed");return 0;}
        // Reset before completion, abandon an eye on mode-off, and replace an
        // immediate context mid-build. No late result may populate a new eye.
        gpu.Reset();
        if(!starts(gpu,c.Get()))return 10;
        gpu.Reset();
        if(!starts(gpu,c.Get()))return 11;
        gpu.CancelStartup();
        {
            Bridge abandoned;
            if(!starts(abandoned,c.Get()))return 12;
        }
        {
            ComPtr<ID3D11Device> oldDevice;
            ComPtr<ID3D11DeviceContext> oldContext;
            if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                                        &oldDevice,nullptr,&oldContext)) ||
               !starts(gpu,oldContext.Get()) || !starts(gpu,c.Get()))return 13;
        }
        Bridge second;
        if(!starts(second,c.Get()) || !ready(gpu) || !ready(second))return 14;
        const auto info=gpu.Startup();
        std::printf("DXR startup started=%u retired=%u cancelled=%u compiled=%u reused=%u\n",
                    info.started,info.retired,info.cancelled,info.compiled,info.reused);
        if(!gpu.SharesPipelines(second) || gpu.PreparedTarget()==second.PreparedTarget())return 18;
        if(!render(box,2) || !pixel(wet) || wet[3]<.25f)return 8;
        auto* right=second.Prepare(c.Get());
        if(!right)return 15;
        const float packed[]={.36f,.36f,.36f,10.f};
        c->ClearRenderTargetView(right,packed);
        Camera other=camera;
        other.time=123.f;other.additional=0;
        if(!second.Trace(other,nullptr) || second.PreparedTarget() || !second.History() || second.History()->time!=other.time ||
           !gpu.History() || gpu.History()->time!=camera.time || gpu.Input()==second.Input())return 16;
        second.Reset();
        if(!render(box,2) || !pixel(wet) || wet[3]<.25f)return 17;
#ifdef EDF6_RAYS_TEST
        if(!retirement())return 25;
        std::puts("DXR retirement: stalled fence, normal completion and unsignalled device removal passed");
#endif
        std::puts("DXR cold start, cancellation, reset and split views passed");
        return 0;
    }
};
}
int main(int argc,char** argv) {
    if(argc==2 && !std::strcmp(argv[1],"detach")) {
        // No D3D device needed. A release after BeginDetach can wait for a
        // driver worker already gone when the CRT destroys the fade ring.
        struct Reference { int* releases=nullptr; ~Reference(){if(releases)++*releases;} };
        struct Ring { Reference slots[3]; };
        int releases=0;
        { RenderStorage<Ring> live;for(auto& slot:live.value.slots)slot.releases=&releases; }
        if(releases!=3)return 1;
        { RenderStorage<Ring> exiting;for(auto& slot:exiting.value.slots)slot.releases=&releases;
          BeginDetach(); }
        return releases==3 ? 0 : 2;
    }
    const bool srvOnly=argc==2 && !std::strcmp(argv[1],"--srv-cache");
    if(srvOnly || (argc==2 && !std::strcmp(argv[1],"core"))) {
        if(!RaySrvCache()){std::puts("WARP HDR SRV cache failed");return 1;}
        if(srvOnly)return 0;
    }
    const bool residency=argc==2 && !std::strcmp(argv[1],"--residency");
    const bool growth=argc==2 && !std::strcmp(argv[1],"--growth");
    const bool adaptive=argc==2 && !std::strcmp(argv[1],"--adaptive");
    const bool wide=argc==2 && !std::strcmp(argv[1],"--wide");
    const bool packed=argc==2 && !std::strcmp(argv[1],"--packed");
    const struct { const char* name;Runner::Part part; } parts[]={{"core",Runner::Part::core},{"actors",Runner::Part::actors},
        {"geometry",Runner::Part::geometry},{"startup",Runner::Part::startup}};
    const Runner::Part* part=nullptr;
    for(const auto& p:parts)if(argc==2 && !std::strcmp(argv[1],p.name))part=&p.part;
    if(!part && !residency && !growth && !adaptive && !wide && !packed)return 64;
    Runner r;const int result=packed ? r.packed() : wide ? r.wide() : adaptive ? r.adaptive() :
                              (residency || growth) ? r.residency(growth) : r.run(*part);
    if(result && result!=77)std::printf("failed at %d, %s (0x%08lX), DX11 removed=%08lX\n",result,
        r.gpu.Failure() ? r.gpu.Failure() : "unexpected sample",r.gpu.Error(),r.d ? r.d->GetDeviceRemovedReason() : 0L);
    return result;
}
