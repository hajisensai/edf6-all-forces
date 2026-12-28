// CPU-authored test inputs. Only the Windows WARP adapter is eligible.
// Every result comparison is byte-exact, never an image tolerance.
#include "gpufx/gpufx_compute.h"
#include "gpufx/dx12_device.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <memory>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using namespace crew::gpufx;
using namespace crew::gpufx::compute12;
unsigned failures=0,checks=0;
#define CHECK(expr) do {++checks;if(!(expr)){++failures;std::printf("FAIL line %d %s\n",__LINE__,#expr);}}while(0)

bool validation=false;
template<class Message,class Queue>
void Messages(Queue* queue,const char* label) {
    if(!queue)return;
    CHECK(queue->GetNumMessagesDiscardedByMessageCountLimit()==0);
    const auto count=queue->GetNumStoredMessages();
    for(UINT64 i=0;i<count;++i) {
        SIZE_T size=0;
        if(FAILED(queue->GetMessage(i,nullptr,&size))||size<sizeof(Message)){CHECK(false);return;}
        std::vector<unsigned char> buffer(size);
        auto* m=reinterpret_cast<Message*>(buffer.data());
        if(FAILED(queue->GetMessage(i,m,&size))){CHECK(false);return;}
        if(unsigned(m->Severity)>unsigned(D3D12_MESSAGE_SEVERITY_WARNING))continue;
        std::printf("%s diagnostic %u %s\n",label,unsigned(m->ID),m->pDescription);
        CHECK(false);
    }
    queue->ClearStoredMessages();
}
HMODULE Runtime() {
    static HMODULE m=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    return m;
}
bool ValidationLayer() {
    ComPtr<ID3D12Debug> layer;
    const auto debug=crew::dx12::Entry<decltype(&D3D12GetDebugInterface)>(Runtime(),"D3D12GetDebugInterface");
    if(!debug||FAILED(debug(IID_PPV_ARGS(&layer))))return false;
    layer->EnableDebugLayer();return true;
}
struct Software {
    ComPtr<ID3D11InfoQueue> log11;
    ComPtr<ID3D12InfoQueue> log12;
    void Inspect() {
        if(!validation)return;
        if(context)context->Flush();
        Messages<D3D11_MESSAGE>(log11.Get(),"DX11");
        Messages<D3D12_MESSAGE>(log12.Get(),"DX12");
    }
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    bool Open() {
        constexpr D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_0};
        if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,validation?D3D11_CREATE_DEVICE_DEBUG:0,
                                    levels,1,D3D11_SDK_VERSION,&device,nullptr,&context)))return false;
        if(!validation)return true;
        ComPtr<IDXGIDevice> dx;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<ID3D12Device> dev;
        const auto create=crew::dx12::Entry<decltype(&D3D12CreateDevice)>(Runtime(),"D3D12CreateDevice");
        return create && SUCCEEDED(device.As(&log11)) && SUCCEEDED(device.As(&dx)) &&
               SUCCEEDED(dx->GetAdapter(&adapter)) &&
               SUCCEEDED(create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&dev))) &&
               SUCCEEDED(dev.As(&log12));
    }
};
GpuDesc Smoke() {
    Desc d{};d.size.Add(0,1);d.size.Add(1,2);d.alpha.Add(0,.8f);d.alpha.Add(1,0);
    d.colorMix.Add(0,0);d.colorMix.Add(1,1);
    d.color0[0]=.4f;d.color0[1]=.7f;d.color0[2]=.2f;
    d.color1[0]=.1f;d.color1[1]=.2f;d.color1[2]=.5f;
    d.windFollow=.8f;d.drag=.75f;d.stir=.4f;d.buoyancy=.05f;d.recover=.2f;
    d.soft=1;d.emissive=.1f;d.frameRate=2.f;
    return PackDesc(d);
}
SpawnRecord Emit(unsigned i) {
    SpawnRecord r{};r.slot=i;
    r.p=EmptyParticle();r.p.desc=0;r.p.serial=i*3+1;r.p.life=30.f;r.p.size0=1.05f;
    r.p.pos[0]=.07f*(int(i%13)-6);r.p.pos[1]=.05f*(int(i%11)-5);
    r.p.pos[2]=-8.f-.2f*(i%200);r.p.spin=.35f;r.p.vel[0]=.2f;
    std::memcpy(r.p.home,r.p.pos,sizeof(r.p.home));return r;
}
void Diagnostics(const ComputeSim& sim) {
    const auto& x=sim.Status12();
    std::printf("ready=%d error=%s hr=%08lX epochs=%u blocked=%d failures=%u mismatches=%u offset=%llu bytes=%llu reads=%u\n",
        x.ready,x.error?x.error:"none",x.hr,x.epochs,x.blocked,x.refusals,x.mismatches,x.firstDifference,x.verifiedBytes,x.shadowReads);
    std::printf("proof=");
    for(auto v:x.proof)std::printf(" %llu",v);
    std::printf("\nnative=");
    for(auto v:x.native)std::printf(" %llu",v);
    std::puts("");
}
template<class T> bool Equal(const std::vector<T>& a,const std::vector<T>& b) {
    return a.size()==b.size() && (a.empty()||!std::memcmp(a.data(),b.data(),a.size()*sizeof(T)));
}
struct Pair {
    ComputeSim stock,port;
    float view[16]{},proj[16]{};
    ID3D11DeviceContext* dc=nullptr;
    bool Init(Software& host,Mode mode) {
        dc=host.context.Get();
        view[0]=view[5]=view[10]=view[15]=1.f;
        proj[0]=proj[5]=1.f;proj[10]=-1;proj[11]=-1;proj[14]=-.1f;
        if(!stock.Init(host.device.Get(),D3DCompile)||!port.Init(host.device.Get(),D3DCompile,mode)) {
            std::printf("D3D11 initialization failed\n");return false;
        }
        if(!port.Status12().ready){Diagnostics(port);return false;}
        return true;
    }
    void CompareParticles() {
        std::vector<GpuParticle> expected,actual;
        CHECK(stock.ReadParticles(dc,expected)&&port.ReadParticles(dc,actual));
        CHECK(expected.size()==kGpuParticles&&Equal(expected,actual));
    }
    void CompareAir(unsigned domains) {
        for(unsigned i=0;i<4;++i) {
            std::vector<unsigned char> a,b;
            CHECK(stock.ReadFlowForTest(dc,i,domains,a)&&port.ReadFlowForTest(dc,i,domains,b));
            CHECK(a.size()==kCells*domains*(i<2?16u:8u)&&Equal(a,b));
        }
    }
    void Step(const SimFrame& f) {
        CHECK(stock.Simulate(dc,f));CHECK(port.Simulate(dc,f));
        CHECK(stock.HighWater()==port.HighWater()&&stock.Clock()==port.Clock());
        CHECK(stock.GridUploads()==port.GridUploads());
        CompareParticles();
    }
    std::size_t Draw(float budget,bool negative=true) {
        CHECK(stock.Prepare(dc,view,proj,negative,budget));
        CHECK(port.Prepare(dc,view,proj,negative,budget));
        std::vector<Instance> expected,actual;
        CHECK(stock.ReadDrawn(dc,expected)&&port.ReadDrawn(dc,actual));
        CHECK(Equal(expected,actual));return actual.size();
    }
};
void Basic(Software& host) {
    Pair pair;
    if(!pair.Init(host,Mode::Native)){CHECK(false);return;}
    auto desc=Smoke();
    SimFrame f{};f.descs=&desc;f.descCount=1;f.descVersion=1;
    std::vector<SpawnRecord> born;
    for(unsigned i=0;i<3400;++i)born.push_back(Emit(i));
    f.highWater=f.recordCount=static_cast<int>(born.size());f.records=born.data();
    f.clear=true;f.wind[0]=2.f;f.now=.05f;
    pair.Step(f);
    CHECK(pair.Draw(0)>0);
    Diagnostics(pair.port);
    f.clear=false;
    for(unsigned i=1;i<=3;++i) {
        f.now+=.06f;
        f.highWater=static_cast<int>(born.size());
        f.recordCount=1;
        f.records=&born[i];
        pair.Step(f);
        CHECK(pair.Draw(0)>0);
    }
    Diagnostics(pair.port);
    const auto& x=pair.port.Status12();CHECK(!x.blocked&&!x.mismatches);
    CHECK(x.published[0]&&x.published[2]&&x.published[3]);
}

std::shared_ptr<crew::windflow::Grid> Grid(unsigned serial,unsigned size,float x,float z) {
    using namespace crew::windflow;
    auto g=std::make_shared<crew::windflow::Grid>();
    g->nx=size;g->nz=size+1;g->serial=serial;g->dx=4.f;g->dz=5.f;g->minX=x;g->minZ=z;g->datum=351.f;
    const auto plane=g->nx*g->nz;
    g->values.resize((kLevels+1)*plane);
    for(unsigned i=0;i<plane;++i) {
        g->values[i].x=-11.f+.025f*i;
        for(unsigned y=1;y<=kLevels;++y)g->values[i+y*plane]={.013f*i,.1f*y,-.7f,.04f*i};
    }
    return g;
}
void Populate(SimFrame& f,unsigned serial,unsigned size=9) {
    f.ambient.grid=Grid(serial,size,-20,-32);
    for(unsigned i=0;i<kTextures-1;++i)
        f.ambient.detail[i]=Grid(serial,4+i,-11.f+20.f*i,-18.f);
    f.fields=2;
    for(unsigned j=0;j<2;++j) {
        const float origin=100.f*j;
        auto& wall=f.walls[j];wall.base[0]=origin-16;wall.base[1]=-6;wall.base[2]=-24;
        wall.Mark(17,6,18);wall.Mark(18,7,16);
        const float center[]={origin,1.f,-8};
        const float force[]={1,.7f,.1f};
        f.sources.Add(center,5,.75f,2,force,7);
        auto& vents=f.ambient.windows[j].jets;
        vents.push_back({{origin,1,-8},2,{1,0,0},2,7,14,9,0});
        vents.push_back({{origin+1,1,-7},1,{.6f,0,.8f},1.5f,-4,5,8,0});
        vents.push_back({{origin+120,1,-7},1,{.6f,0,.8f},1.5f,-4,5,8,0});
    }
}
void AirCases(Software& host) {
    Pair pair;
    if(!pair.Init(host,Mode::Native)){CHECK(false);return;}
    SimFrame f{};Populate(f,31);
    const GpuDesc desc=Smoke();
    SpawnRecord birth[2]={Emit(0),Emit(1)};birth[1].p.pos[0]+=100;
    f.highWater=f.recordCount=2;f.records=birth;
    f.descs=&desc;f.descCount=1;f.descVersion=6;
    Disturber disturbance{};
    disturbance.radius=4;disturbance.strength=1;disturbance.vel[0]=18;
    disturbance.a[2]=disturbance.b[2]=disturbance.center[2]=-8;
    disturbance.b[1]=1;disturbance.reach=45;
    f.disturbers=&disturbance;f.disturberCount=1;
    f.now=.05f;f.clear=true;pair.Step(f);pair.CompareAir(2);
    Diagnostics(pair.port);
    f.clear=false;f.recordCount=0;
    const auto read=pair.port.Status12().shadowReads;
    for(unsigned i=0;i<4;++i) {
        f.now+=.06f;
        pair.Step(f);pair.CompareAir(2);
    }
    const auto& result=pair.port.Status12();
    CHECK(!result.blocked&&result.mismatches==0&&result.published[1]==4&&result.shadowReads==read);
    CHECK(result.native[static_cast<unsigned>(Kernel::Jacobi)]==40);
    const auto air=result.published[1];f.now+=.001f;
    pair.Step(f);CHECK(result.published[1]==air&&result.shadowReads==read);
    // Refresh the same-size coarse texture then switch the footprint.
    // Drop one stale fine volume entirely before replacing all slots.
    f.ambient.grid=Grid(32,9,-20,-32);
    f.now+=.06f;pair.Step(f);pair.CompareAir(2);
    f.ambient.grid=Grid(33,7,-20,-32);
    f.now+=.06f;pair.Step(f);pair.CompareAir(2);
    f.fields=1;
    auto main=std::make_shared<crew::windflow::WindowProbe>();
    main->serial=33;main->player=main->ready=true;main->walls=std::make_shared<boundary::Mask>(f.walls[0]);
    main->local=f.ambient.windows[0];main->target=main->local.jets[0];f.ambient.probe=main;
    for(int step=0;step<2;++step){f.now+=.06f;pair.Step(f);pair.CompareAir(1);}
    CHECK(result.native[static_cast<unsigned>(Kernel::Advect)]>result.native[static_cast<unsigned>(Kernel::Diverge)]);
    auto remote=std::make_shared<crew::windflow::WindowProbe>(*main);
    remote->player=false;remote->walls=std::make_shared<boundary::Mask>(f.walls[1]);
    remote->local=f.ambient.windows[1];remote->target=remote->local.jets[0];f.ambient.probe=remote;
    for(int step=0;step<4;++step){f.now+=.06f;pair.Step(f);pair.CompareAir(2);}
    Diagnostics(pair.port);
    CHECK(!result.blocked&&!result.mismatches);
    CHECK(pair.port.Reading().count==1);
}
void MaxSort(Software& host) {
    Pair pair;
    if(!pair.Init(host,Mode::Native)){CHECK(false);return;}
    GpuDesc desc=Smoke();
    SimFrame f{};f.descs=&desc;f.descCount=1;f.descVersion=5;
    std::vector<SpawnRecord> records(kGpuParticles);
    for(unsigned i=0;i<kGpuParticles;++i) {
        records[i]=Emit(i);
        if(i>200 && i%8192!=0 && i!=kGpuParticles-1)records[i].p=EmptyParticle();
    }
    f.records=records.data();f.recordCount=f.highWater=kGpuParticles;f.now=.25f;
    pair.Step(f);const auto live=pair.Draw(0);
    CHECK(live>200);
    const auto& x=pair.port.Status12();
    CHECK(x.proof[static_cast<unsigned>(Kernel::Spawn)]==8);
    CHECK(x.proof[static_cast<unsigned>(Kernel::SortGlobal)]==21);
    CHECK(x.proof[static_cast<unsigned>(Kernel::SortMerge)]==6);
    for(int i=0;i<2;++i){pair.Step(f);CHECK(pair.Draw(0)==live);}
    CHECK(x.native[static_cast<unsigned>(Kernel::Spawn)]==8);
    CHECK(x.native[static_cast<unsigned>(Kernel::SortGlobal)]==42);
    CHECK(x.native[static_cast<unsigned>(Kernel::SortMerge)]==12);
    const auto thinned=pair.Draw(.005f);
    CHECK(thinned<live&&pair.Draw(.005f)==thinned);
    // An empty view must also carry the unchanged argument packet
    // (four vertices, zero live instances) with no stale draw.
    CHECK(pair.Draw(.005f,false)==0);CHECK(pair.Draw(.005f,false)==0);
    f.recordCount=0;f.moved[0]=512;pair.Step(f);
    f.moved[0]=0;pair.Step(f);
    CHECK(x.native[static_cast<unsigned>(Kernel::Shift)]==1);
    SpawnRecord kill{};kill.op=kRecordKill;kill.slot=0;kill.p.kill=f.now;
    f.records=&kill;f.recordCount=1;
    pair.Step(f);CHECK(pair.Draw(0)+1==live);
    kill.slot=1;pair.Step(f);CHECK(pair.Draw(0)+2==live);
    CHECK(!x.blocked&&!x.mismatches);Diagnostics(pair.port);
}
void FailureCases(Software& host) {
    const auto d=Smoke();auto birth=Emit(0);
    SimFrame f{};f.descs=&d;f.descCount=1;f.descVersion=1;
    f.records=&birth;f.recordCount=f.highWater=1;f.now=.1f;
    Pair pair;
    if(!pair.Init(host,Mode::Native)){CHECK(false);return;}
    const auto& x=pair.port.Status12();
    pair.Step(f);CHECK(pair.Draw(0)==1);CHECK(pair.Draw(0)==1);
    CHECK(x.published[3]==1);
    const auto before=x.shadowReads;
    pair.port.CorruptNextComparisonForTest();
    f.recordCount=0;f.now+=.1f;pair.Step(f);
    CHECK(x.blocked&&x.mismatches==1&&x.shadowReads==before+1);
    f.now+=.1f;pair.Step(f);CHECK(pair.Draw(0)==1);
    CHECK(x.published[3]==1&&x.shadowReads==before+1);
    f.clear=true;pair.Step(f);
    CHECK(!x.blocked&&x.epochs==2);
    CHECK(pair.Draw(0)==0);
    CHECK(x.published[3]==1); // fresh scene has to pass its own proof
    f.clear=false;
    SpawnRecord duplicates[2]={birth,birth};f.recordCount=2;f.records=duplicates;
    pair.Step(f);
    CHECK(x.blocked&&x.refusals==2);
    pair.port.Reset();CHECK(!pair.port.Ready()&&!pair.port.Status12().ready);
    Software other;
    if(!other.Open()){CHECK(false);return;}
    CHECK(pair.Init(other,Mode::Proof));
    f.clear=true;f.recordCount=1;pair.Step(f);
    CHECK(pair.Draw(0)==1&&pair.Draw(0)==1);
    CHECK(!pair.port.Status12().blocked&&!pair.port.Status12().published[3]);
    CHECK(pair.port.Status12().compared[3]==2);
    pair.port.Reset();pair.stock.Reset();other.Inspect();
}


void OfflineLifecycle(Software& host) {
    SetOffline(false);
    Pair pair;
    if(!pair.Init(host,Mode::Native)){CHECK(false);return;}
    const auto& x=pair.port.Status12();
    SimFrame f{};Populate(f,91);
    GpuDesc desc=Smoke();SpawnRecord spawn=Emit(0);
    f.descs=&desc;f.descCount=1;f.descVersion=2;f.highWater=1;f.recordCount=1;f.records=&spawn;f.now=.1f;
    pair.Step(f);pair.CompareAir(2);CHECK(pair.Draw(0)==1);
    CHECK(!x.epochs&&!x.blocked&&!x.refusals&&!x.shadowReads);
    SetOffline(true);
    f.recordCount=0;f.now+=.001f;
    // No synthetic clear. The pre-existing particle and the two-domain
    // residual still affect this first smaller step.
    pair.Step(f);pair.CompareAir(2);CHECK(pair.Draw(0)==1);
    CHECK(x.recovered==1 && x.epochs==1 && !x.blocked);
    f.now+=.06f;pair.Step(f);pair.CompareAir(2);
    f.now+=.06f;pair.Step(f);pair.CompareAir(2);
    CHECK(x.published[1]&&x.published[2]);
    const auto ready=x.shadowReads;
    SetOffline(false);
    f.now+=.06f;pair.Step(f);pair.CompareAir(2);
    CHECK(pair.Draw(0)==1 && x.shadowReads==ready&&!x.blocked);
    SetOffline(true);
    // Authorize an additional view before the next simulation.
    CHECK(pair.Draw(0)==1 && x.recovered==2);
    SetOffline(false);SetOffline(true);
    f.now+=.06f;pair.Step(f);pair.CompareAir(2);
    CHECK(x.recovered==3&&!x.mismatches);
    SetOffline(false);
    f.clear=true;f.now=.05f;f.recordCount=1;
    pair.Step(f);CHECK(pair.Draw(0)==1);
    SetOffline(true);
    pair.Step(f);pair.CompareAir(2);
    CHECK(x.epochs==4 && x.recovered==3 && !x.blocked && !x.mismatches);
    Diagnostics(pair.port);
}

} // namespace
int main(int argc,char** argv) {
    validation=argc>1&&!std::strcmp(argv[1],"--debug");
    if(validation&&!ValidationLayer()){std::puts("SKIP: D3D12 debug layer unavailable");return 77;}
    Software host;
    if(!host.Open()){std::puts("SKIP: Windows WARP unavailable");return 77;}
    SetOffline(true);
    Basic(host);host.Inspect();AirCases(host);host.Inspect();MaxSort(host);host.Inspect();FailureCases(host);host.Inspect();
    OfflineLifecycle(host);host.Inspect();SetOffline(false);
    std::printf("gpufx_compute12: %u checks, %u failures\n",checks,failures);
    return failures?1:0;
}
