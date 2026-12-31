// CPU-authored test inputs. Standard tests run only on WARP.
// --synthetic-hardware explicitly selects
// the local hardware adapter for a separate byte comparison. No timing
// queries or counters are created on either backend.
// The WARP peer remains byte-exact on the same inputs. Exercise bounded
// physical differences and exact decision fields independently.
#include "gpufx/gpufx_compute.h"
#include "gpufx/dx12_device.h"
#include "gpufx/gpufx_compute12_bridge.h"
#include "render_coverage.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <memory>
#include <vector>

#if defined(EDF_RENDER_COVERAGE) && EDF_RENDER_COVERAGE
namespace crew::coverage::detail {
unsigned calls[static_cast<unsigned>(Path::Count)]{},invalid=0;
unsigned transfers[static_cast<unsigned>(HostOp::Count)]{};
void HostTransfer(const void* receiver,HostStage stage,HostOp op,bool failed) noexcept {
    if(!receiver || stage!=HostStage::compute || op>=HostOp::Count || failed){++invalid;return;}
    ++transfers[static_cast<unsigned>(op)];
}
void Record(unsigned source,Op op,Path path,unsigned n) noexcept {
    if((source!=Tag(Channel::particles) && source!=Tag(Channel::weather)) || op!=Op::Dispatch || !n ||
       (path!=Path::Extra11 && path!=Path::Proof12 && path!=Path::Extra12)){++invalid;return;}
    calls[static_cast<unsigned>(path)]+=n;
}
} // namespace crew::coverage::detail
#endif

namespace {
using Microsoft::WRL::ComPtr;
using namespace crew::gpufx;
using namespace crew::gpufx::compute12;
unsigned failures=0,checks=0;
#define CHECK(expr) do {++checks;if(!(expr)){++failures;std::printf("FAIL line %d %s\n",__LINE__,#expr);}}while(0)

void StartCount() {
#if defined(EDF_RENDER_COVERAGE) && EDF_RENDER_COVERAGE
    using namespace crew::coverage;
    std::memset(crew::coverage::detail::calls,0,sizeof(crew::coverage::detail::calls));
    std::memset(crew::coverage::detail::transfers,0,sizeof(crew::coverage::detail::transfers));
    crew::coverage::detail::invalid=0;
    crew::coverage::detail::listening.store(true);
#endif
}
void CheckCount(unsigned reference,unsigned proof,unsigned native) {
#if defined(EDF_RENDER_COVERAGE) && EDF_RENDER_COVERAGE
    using namespace crew::coverage;
    crew::coverage::detail::listening.store(false);
    CHECK(!crew::coverage::detail::invalid);
    if(proof || native) {
        const auto& transfers=crew::coverage::detail::transfers;
        CHECK(transfers[static_cast<unsigned>(HostOp::Signal)]>0);
        CHECK(transfers[static_cast<unsigned>(HostOp::Wait)]==transfers[static_cast<unsigned>(HostOp::Signal)]);
    }
    CHECK(crew::coverage::detail::calls[static_cast<unsigned>(Path::Extra11)]==reference);
    CHECK(crew::coverage::detail::calls[static_cast<unsigned>(Path::Proof12)]==proof);
    CHECK(crew::coverage::detail::calls[static_cast<unsigned>(Path::Extra12)]==native);
#else
    (void)reference;(void)proof;(void)native;
#endif
}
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
    ComPtr<ID3D12Device> inspected;
    bool Healthy() {
        const HRESULT host=device->GetDeviceRemovedReason();
        const HRESULT native=inspected?inspected->GetDeviceRemovedReason():E_FAIL;
        if(FAILED(host)||FAILED(native)) {
            std::printf("device error host=%08lX native=%08lX\n",host,native);return false;
        }
        Inspect();
        return !failures;
    }
    void Inspect() {
        if(!validation)return;
        if(context)context->Flush();
        Messages<D3D11_MESSAGE>(log11.Get(),"DX11");
        Messages<D3D12_MESSAGE>(log12.Get(),"DX12");
    }
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    bool Open(ID3D11Device* parentDevice=nullptr,bool hardware=false) {
        constexpr D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_0};
        if(parentDevice) {
            ComPtr<IDXGIDevice> parent;
            ComPtr<IDXGIAdapter> same;
            if(FAILED(parentDevice->QueryInterface(IID_PPV_ARGS(&parent))) ||
               FAILED(parent->GetAdapter(&same)) || !same ||
               FAILED(crew::dx12::Device(same.Get(),validation?D3D11_CREATE_DEVICE_DEBUG:0,levels,1,
                                          &device,nullptr,&context)))return false;
        } else if(FAILED(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,
                                    nullptr,validation?D3D11_CREATE_DEVICE_DEBUG:0,
                                    levels,1,D3D11_SDK_VERSION,&device,nullptr,&context)))return false;
        if(!validation)return true;
        ComPtr<IDXGIDevice> dx;
        ComPtr<IDXGIAdapter> adapter;
        auto& dev=inspected;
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
    for(unsigned i=0;i<x.differences;++i) {
        const auto& d=x.difference[i];
        std::printf("diff stage=%u key=%u kernel=%s region=%s bytes=%u first=%u offset=%u "
                    "value11=%08X value12=%08X changedBytes=%u changedWords=%u nonfinite=%u "
                    "maxAbs=%.9g maxAt=%u maxUnits=%u max11=%08X max12=%08X\n",
                    d.stage,d.key,d.kernel,d.region,d.bytes,d.first,d.offset,d.value11,d.value12,
                    d.changedBytes,d.changedWords,d.nonfinite,d.maxAbs,d.maxAt,d.maxUnits,d.max11,d.max12);
    }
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
        const auto buffers=port.Status12().published[1]?1u:4u;
        for(unsigned i=0;i<buffers;++i) {
            std::vector<unsigned char> a,b;
            CHECK(stock.ReadFlowForTest(dc,i,domains,a)&&port.ReadFlowForTest(dc,i,domains,b));
            CHECK(a.size()==kCells*domains*(i<2?16u:8u)&&Equal(a,b));
        }
    }
    void CompareProbe(const crew::windflow::WindowProbe& probe) {
        const auto domains=probe.player?1u:2u;
        const auto* q=probe.cell;
        const auto offset=16u*((domains-1)*kCells+unsigned(q[0]+32*(q[1]+16*q[2])));
        std::vector<unsigned char> a,b;
        CHECK(stock.ReadFlowForTest(dc,1,domains,a)&&port.ReadFlowForTest(dc,1,domains,b));
        CHECK(offset+16<=a.size() && a.size()==b.size() && !std::memcmp(a.data()+offset,b.data()+offset,16));
        if(probe.player) {
            CHECK(stock.ReadControlForTest(dc,a)&&port.ReadControlForTest(dc,b));
            CHECK(a.size()==16 && Equal(a,b));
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
        return CompareView();
    }
    std::size_t CompareView() {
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

    // Queue far enough ahead to reuse every command allocator several
    // times. No test-side readback or explicit flush inside the burst.
    const auto before=x;
    constexpr unsigned rounds=19;
    for(unsigned i=0;i<rounds;++i) {
        f.now+=.016f;
        f.records=&born[i+10];
        pair.view[12]=.005f*i;
        CHECK(pair.stock.Simulate(pair.dc,f));
        CHECK(pair.port.Simulate(pair.dc,f));
        CHECK(pair.stock.Prepare(pair.dc,pair.view,pair.proj,true,0));
        CHECK(pair.port.Prepare(pair.dc,pair.view,pair.proj,true,0));
    }
    CHECK(x.shadowReads==before.shadowReads&&!x.blocked&&!x.mismatches);
    CHECK(x.joinedSlots==before.joinedSlots+rounds && x.handoffs==before.handoffs+2*rounds);
    for(const auto stage:{Stage::Slots,Stage::Advance,Stage::View}) {
        const auto index=static_cast<unsigned>(stage);
        CHECK(x.published[index]==before.published[index]+rounds);
    }
    pair.CompareParticles();CHECK(pair.CompareView()>0);
    const auto accepted=x.bounded[2];
    const auto words=x.changedWords[2];
    pair.port.CorruptNextComparisonForTest(0); // a single ULP in X, not a descriptor
    f.recordCount=0;f.now+=.016f;
    StartCount();pair.Step(f);CheckCount(2,1,0);
    CHECK(x.bounded[2]==accepted+1 && x.changedWords[2]==words+1);
    CHECK(x.differences==1 && x.firstDifference==0 && x.physics.position>0);
    CHECK(x.physics.ratio<1 && !x.mismatches && !x.blocked);
    // Drain a final unobserved result at destruction. The DX11 tile
    // reader can still be live after the private list has retired.
    CHECK(pair.port.Prepare(pair.dc,pair.view,pair.proj,true,0));
    SetOffline(false);
    pair.port.Reset();CHECK(!pair.port.Ready()&&!pair.port.Status12().ready);
    SetOffline(true);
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
void DivergenceOrder(Pair& pair,const SimFrame& f) {
    // Use the reference transport and first-principles face differences,
    // irrespective of the shader implementation chosen by DX12. Skip
    // exterior samples, whose missing face is supplied by the wind map.
    std::vector<unsigned char> velocity,pressure;
    if(!pair.stock.ReadFlowForTest(pair.dc,1,2,velocity)||!pair.stock.ReadFlowForTest(pair.dc,2,2,pressure)) {
        CHECK(false);return;
    }
    const auto load=[](const unsigned char* p) {float x=0;std::memcpy(&x,p,4);return x;};
    unsigned checked=0,bad=0,reordered=0;
    for(unsigned d=0;d<2;++d)for(int z=1;z<32;++z)for(int y=1;y<16;++y)for(int x=1;x<32;++x) {
        if(f.walls[d].Solid(x,y,z))continue;
        const auto cell=kCells*d+unsigned(x+32*(y+16*z));
        const auto* v=velocity.data()+cell*16;
        const float a=load(v),b=load(v-16),c=load(v+4),e=load(v+4-32*16),g=load(v+8),h=load(v+8-512*16);
        const float expected=a-b+c-e+g-h;
        const float grouped=(a-b)+(c-e)+(g-h);
        const float actual=load(pressure.data()+cell*8+4);
        ++checked;
        if(std::memcmp(&actual,&expected,4))++bad;
        if(std::memcmp(&actual,&grouped,4))++reordered;
    }
    CHECK(checked>0&&bad==0);
    CHECK(reordered>0); // the edge case must actually reject reassociation
}

void WindLease(Pair& pair) {
    SimFrame input{};input.clear=true;input.now=.05f;
    input.ambient.grid=Grid(1001,9,-20,-32);
    auto& sim=pair.stock;
    CHECK(sim.Simulate(pair.dc,input));
    const auto first=windtexture::Read(pair.dc,input.now);
    CHECK(first && first->volume==input.ambient.grid);
    input.clear=false;
    const auto uploads=sim.GridUploads();
    for(unsigned size:{9u,7u}) {
        input.ambient.grid=Grid(1001,size,-20,-32);
        input.now+=.05f;
        CHECK(sim.Simulate(pair.dc,input));
        const auto copy=windtexture::Read(pair.dc,input.now);
        CHECK(copy && !copy->volume && sim.GridUploads()==uploads);
    }
    CHECK(first && first->volume && first->volume->serial==1001);
    input.ambient.grid=Grid(1002,7,-20,-32);
    input.ambient.detail[0]=Grid(1002,4,-4,-6);
    input.now+=.05f;CHECK(sim.Simulate(pair.dc,input));
    const auto fine=windtexture::Read(pair.dc,input.now);
    CHECK(fine && fine->volume==input.ambient.detail[0] && fine->parameters.corner[0]==-4.f);
    input.ambient.detail[1]=Grid(1002,5,-2,-3);
    input.now+=.05f;CHECK(sim.Simulate(pair.dc,input));
    const auto split=windtexture::Read(pair.dc,input.now);
    CHECK(split && split->volume==input.ambient.grid && split->parameters.corner[0]==-20.f);
    windtexture::Invalidate();CHECK(!windtexture::Read(pair.dc,input.now));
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
    f.now=.05f;f.clear=true;StartCount();pair.Step(f);CheckCount(32,16,0);pair.CompareAir(2);
    ComPtr<ID3D11On12Device> translated;
    const bool wrapped=SUCCEEDED(host.device.As(&translated));
    CHECK(pair.port.OrderedDivergenceForTest()!=wrapped);
    if(!wrapped)DivergenceOrder(pair,f);
    Diagnostics(pair.port);
    f.clear=false;f.recordCount=0;
    const auto read=pair.port.Status12().shadowReads;
    for(unsigned i=0;i<4;++i) {
        f.now+=.06f;
        StartCount();pair.Step(f);CheckCount(14,0,14);pair.CompareAir(2);
    }
    const auto& result=pair.port.Status12();
    CHECK(!result.blocked&&result.mismatches==0&&result.published[1]==4&&result.shadowReads==read);
    CHECK(result.native[static_cast<unsigned>(Kernel::Jacobi)]==40);
    CHECK(result.joinedAir==4 && result.handoffs==4);
    CHECK(result.publishedBytes==4ull*(kCells*2u*16u+2u*sizeof(GpuParticle)));
    const auto priorAir=result.published[1];f.now+=.001f;
    pair.Step(f);CHECK(result.published[1]==priorAir&&result.shadowReads==read);
    // Small steps still sample the previous Air field and both
    // boundary masks. Joined spawns must use exactly the same residual.
    f.recordCount=1;f.records=&birth[1];
    f.now+=.001f;pair.Step(f);
    const auto last=result;
    for(unsigned i=0;i<3;++i) {
        f.now+=.001f;f.records=&birth[i%2];
        StartCount();pair.Step(f);CheckCount(2,0,2);
    }
    CHECK(result.joinedSlots==last.joinedSlots+3&&result.handoffs==last.handoffs+3);
    CHECK(result.shadowReads==last.shadowReads&&!result.blocked);
    f.recordCount=0;
    // Refresh all seven sampled volumes while the previous command
    // lists may still be reading them. Verify only after the burst.
    const auto snapshot=result;
    constexpr unsigned updates=9;
    for(unsigned i=0;i<updates;++i) {
        auto coarse=Grid(100+i,9,-20,-32);
        for(auto& v:coarse->values)v.z+=.27f*i;
        f.ambient.grid=coarse;
        for(unsigned j=0;j<kTextures-1;++j) {
            auto region=Grid(100+i,4+j,-11.f+20.f*j,-18.f);
            for(auto& v:region->values)v.x-=.08f*i;
            f.ambient.detail[j]=region;
        }
        f.now+=.06f;
        CHECK(pair.stock.Simulate(pair.dc,f));CHECK(pair.port.Simulate(pair.dc,f));
    }
    CHECK(result.shadowReads==snapshot.shadowReads&&!result.blocked&&!result.mismatches);
    CHECK(result.published[1]==snapshot.published[1]+updates);
    CHECK(result.published[2]==snapshot.published[2]+updates);
    CHECK(result.joinedAir==snapshot.joinedAir+updates && result.handoffs==snapshot.handoffs+updates);
    CHECK(pair.stock.GridUploads()==pair.port.GridUploads());
    pair.CompareAir(2);pair.CompareParticles();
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
    for(int step=0;step<2;++step){f.now+=.06f;pair.Step(f);pair.CompareAir(1);pair.CompareProbe(*main);}
    CHECK(result.native[static_cast<unsigned>(Kernel::Advect)]>result.native[static_cast<unsigned>(Kernel::Diverge)]);
    auto remote=std::make_shared<crew::windflow::WindowProbe>(*main);
    remote->player=false;remote->walls=std::make_shared<boundary::Mask>(f.walls[1]);
    remote->local=f.ambient.windows[1];remote->target=remote->local.jets[0];f.ambient.probe=remote;
    for(int step=0;step<4;++step){f.now+=.06f;pair.Step(f);pair.CompareAir(2);pair.CompareProbe(*remote);}
    Diagnostics(pair.port);
    CHECK(!result.blocked&&!result.mismatches);
    CHECK(pair.port.Reading().count==1);
    // Revocation after a compact publication must leave the reference
    // solver a complete incoming residual and no stale pressure input.
    SetOffline(false);
    f.now+=.06f;StartCount();pair.Step(f);CheckCount(28,0,0);
    pair.CompareAir(2);pair.CompareProbe(*remote);
    SetOffline(true);
    CHECK(pair.port.Init(host.device.Get(),nullptr,Mode::Proof));
    for(int step=0;step<2;++step) {
        f.now+=.06f;StartCount();pair.Step(f);CheckCount(28,14,0);
        pair.CompareAir(2);pair.CompareProbe(*remote);
    }
    CHECK(!pair.port.Status12().mismatches && !pair.port.Status12().blocked);

    // Two independently evolving solver states, 120 consecutive pairs
    // of source-driven updates, reversing jets and a pressure projection
    // at every step. Never reseed or replace either state in the loop.
    f.ambient.probe.reset();f.clear=true;f.recordCount=2;f.records=birth;
    f.fields=1;f.now=.05f;
    const auto before=pair.port.Status12();
    constexpr unsigned interval=120;
    for(unsigned step=0;step<interval;++step) {
        f.ambient.windows[0].jets[0].speed=(step/20)%2? -7.f:7.f;
        f.sources.spots[0].power=(step/30)%2?-.0625f:.125f;
        if(!pair.port.Simulate(pair.dc,f)){CHECK(false);return;}
        f.now+=.06f;f.clear=false;f.recordCount=0;
    }
    const auto& after=pair.port.Status12();
    Diagnostics(pair.port);   // a run that was never compared says why
    CHECK(!after.blocked&&!after.mismatches&&after.epochs==before.epochs+1);
    CHECK(after.compared[1]==before.compared[1]+interval);
    CHECK(after.compared[2]==before.compared[2]+interval);
    const unsigned jacobi=static_cast<unsigned>(Kernel::Jacobi);
    CHECK(after.proof[jacobi]==before.proof[jacobi]+10*interval);
    const auto& air=after.worst[1];
    CHECK(air.ratio<=1&&air.massRatio<=1&&air.heatRatio<=1&&air.kineticRatio<=1);
    CHECK(air.drift<=quality::position&&after.worst[2].position<=quality::position);
    std::printf("physical steps=%u velocity=%.9g temperature=%.9g position=%.9g drift=%.9g "
                "mass=%.9g heat=%.9g kinetic=%.9g\n",
                interval,air.velocity,air.temperature,after.worst[2].position,air.drift,air.massKg,air.heatJ,air.kineticJ);
    WindLease(pair);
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
    const auto bytes=x.publishedBytes;
    CHECK(pair.Draw(0)==live);
    CHECK(x.publishedBytes-bytes==16ull+kGpuParticles*sizeof(Instance));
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
    Software other;
    if(!other.Open()){CHECK(false);return;}
    ComPtr<ID3D11DeviceContext> deferred;
    CHECK(SUCCEEDED(host.device->CreateDeferredContext(0,&deferred)));
    std::vector<GpuParticle> particles;
    std::vector<Instance> instances;
    for(auto* foreign:{other.context.Get(),deferred.Get()}) {
        CHECK(!pair.port.Simulate(foreign,f));
        CHECK(!pair.port.Prepare(foreign,pair.view,pair.proj,true,0));
        CHECK(!pair.port.ReadParticles(foreign,particles));
        CHECK(!pair.port.ReadDrawn(foreign,instances));
    }
    CHECK(x.shadowReads==before&&x.published[3]==1&&!x.blocked);
    pair.port.CorruptNextComparisonForTest();
    f.recordCount=0;f.now+=.1f;
    StartCount();pair.Step(f);CheckCount(2,1,0);
    CHECK(x.blocked&&x.mismatches==1&&x.shadowReads==before+1);
    CHECK(x.firstDifference==73&&x.differences==1);
    if(x.differences) {
        const auto& diff=x.difference[0];
        CHECK(diff.stage==2 && !std::strcmp(diff.region,"particles") && !std::strcmp(diff.kernel,"CsSimulate"));
        CHECK(diff.changedBytes==1 && diff.changedWords==1 && !diff.nonfinite && diff.bytes==sizeof(GpuParticle));
        CHECK(diff.first==73 && diff.offset==73 && diff.maxAt==72 && diff.maxAbs==256 && diff.maxUnits==256);
        CHECK((diff.value11^diff.value12)==256 && diff.value11==diff.max11 && diff.value12==diff.max12);
    }
    f.now+=.1f;StartCount();pair.Step(f);CHECK(pair.Draw(0)==1);CheckCount(10,0,0);
    CHECK(x.published[3]==1&&x.shadowReads==before+1);
    f.clear=true;pair.Step(f);
    CHECK(!x.blocked&&x.epochs==2);
    CHECK(pair.Draw(0)==0);
    CHECK(x.published[3]==1); // fresh scene has to pass its own proof
    f.clear=false;
    SpawnRecord duplicates[2]={birth,birth};f.recordCount=2;f.records=duplicates;
    pair.Step(f);
    CHECK(x.blocked&&x.refusals==2);
    // A new device must rebuild from an old blocked instance without
    // requiring its caller to pre-emptively destroy or clear anything.
    CHECK(pair.Init(other,Mode::Proof));
    CHECK(!pair.port.Status12().blocked&&!pair.port.Status12().epochs&&!pair.port.Status12().mismatches);
    CHECK(!pair.port.Simulate(host.context.Get(),f));
    f.clear=true;f.recordCount=1;StartCount();pair.Step(f);
    CHECK(pair.Draw(0)==1&&pair.Draw(0)==1);CheckCount(22,11,0);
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
    // Simulate hot-reload with the same host device. Never force an
    // artificial clear, a descriptor change or a fresh air step.
    f.clear=false;f.recordCount=0;f.descs=nullptr;
    const auto clock=pair.port.Clock();
    CHECK(pair.port.Init(host.device.Get(),nullptr,Mode::Off));
    CHECK(pair.port.Clock()==clock && pair.port.HighWater()==1 && !pair.port.Status12().ready);
    f.now+=.06f;StartCount();pair.Step(f);CHECK(pair.Draw(0)==1);CheckCount(36,0,0);
    CHECK(pair.port.Init(host.device.Get(),nullptr,Mode::Proof));
    f.now+=.001f;StartCount();pair.Step(f);CHECK(pair.Draw(0)==1);CheckCount(10,5,0);
    CHECK(pair.port.Status12().recovered==1);
    f.now+=.001f;StartCount();pair.Step(f);CHECK(pair.Draw(0)==1);CheckCount(10,5,0);
    CHECK(!pair.port.Status12().blocked&&!pair.port.Status12().published[3]);
    CHECK(pair.port.Init(host.device.Get(),nullptr,Mode::Native));
    f.now+=.06f;StartCount();pair.Step(f);CHECK(pair.Draw(0)==1);CheckCount(36,18,0);
    const auto reads=pair.port.Status12().shadowReads;
    CHECK(pair.port.Init(host.device.Get(),nullptr,Mode::Native));
    f.now+=.06f;StartCount();pair.Step(f);CHECK(pair.Draw(0)==1);CheckCount(18,0,18);
    pair.CompareAir(2);
    CHECK(!pair.port.Status12().blocked&&pair.port.Status12().recovered==1);
    CHECK(reads==pair.port.Status12().shadowReads);
}

bool Synthetic(Software& host) {
    if(!host.Healthy())return false;
    ComputeSim sim;
    if(!sim.Init(host.device.Get(),D3DCompile,Mode::Proof)||!host.Healthy()||!sim.Status12().ready) {
        Diagnostics(sim);return false;
    }
    float view[16]{},proj[16]{};
    view[0]=view[5]=view[10]=view[15]=1.f;
    proj[0]=proj[5]=1.f;proj[10]=-1;proj[11]=-1;proj[14]=-.1f;
    const auto desc=Smoke();
    SpawnRecord records[4]={Emit(0),Emit(1),Emit(2),Emit(3)};
    unsigned mismatched=0;
    static constexpr const char* cases[]={"bare","constant","pressure","grid","detail","jets","split","single","two-steps"};
    for(unsigned scenario=0;scenario<std::size(cases);++scenario) {
        SimFrame f{};
        f.clear=true;f.now=.05f;f.descs=&desc;f.descCount=1;f.descVersion=1;
        f.records=records;f.recordCount=f.highWater=4;
        if(scenario) {
            Populate(f,100+scenario);
            if(scenario==1 || scenario==2 || scenario==5)f.ambient.grid.reset();
            if(scenario<=4) {
                f.ambient.windows[0].jets.clear();f.ambient.windows[1].jets.clear();
                if(scenario!=2)f.sources={};
                if(scenario==3)for(auto& v:f.ambient.detail)v.reset();
            }
            if(scenario==7)f.fields=1;
        }
        std::printf("compute12 synthetic scene=%s\n",cases[scenario]);
        const auto before=sim.Status12().mismatches;
        for(unsigned i=0;i<(scenario==8?2u:1u);++i) {
            if(!sim.Simulate(host.context.Get(),f)||!host.Healthy())return false;
            if(sim.Status12().blocked)break;
            if(!sim.Prepare(host.context.Get(),view,proj,true,0)||!host.Healthy())return false;
            if(sim.Status12().blocked)break;
            f.clear=false;f.now+=.06f;f.recordCount=0;
        }
        Diagnostics(sim);
        if(sim.Status12().blocked) {
            if(sim.Status12().mismatches==before || !sim.Status12().differences)return false;
            ++mismatched;
        }
    }
    sim.Reset();
    if(!host.Healthy())return false;
    std::printf("compute12 synthetic mismatched=%u total=%zu\n",mismatched,std::size(cases));
    return !mismatched;
}


void PhysicalLimits() {
    namespace q=compute12::quality;
    using Cell=std::array<float,4>;
    std::vector<Cell> base(kCells),candidate(kCells);
    BoundaryConstants walls{};
    for(auto& row:walls.layers[0])row=crew::atmo::LayerAt(0);
    SimConstants sim{};sim.domains=1;sim.flowDt=.1f;sim.now=.5f;
    Plan p{Stage::Air};p.sim=&sim;p.walls=&walls;
    q::Drift drift{};
    const auto desc=Smoke();
    q::Input in{&p,&desc,1,&drift};
    const auto inspect=[&](unsigned index,const void* a,const void* b,unsigned bytes) {
        Physics x{};
        q::Check(x,in,p.stage,0,index,static_cast<const q::Byte*>(a),static_cast<const q::Byte*>(b),bytes);
        return x;
    };
    const auto field=[&]() {
        return inspect(0,base.data(),candidate.data(),kCells*sizeof(Cell));
    };
    base[22]={.5f,.15f,-.1f,1.5f};candidate=base;
    candidate[22][1]=std::nextafter(base[22][1],1.f);
    auto v=field();CHECK(v.Accepted()&&v.velocity>0&&v.ratio<1);
    candidate[22][1]+=.001f;CHECK(!field().Accepted());
    candidate=base;candidate[22][3]+=1.f;CHECK(!field().Accepted());
    base[22][3]=1.e-6f;candidate=base;candidate[22][3]*=-1;
    v=field();CHECK(!v.Accepted()&&v.temperature<q::temperature);
    base[22][3]=candidate[22][3]=std::numeric_limits<float>::quiet_NaN();
    v=field();CHECK(!v.Accepted()&&v.invalid);
    base[22][3]=candidate[22][3]=61;CHECK(!field().Accepted());
    base.assign(kCells,{});candidate=base;candidate[0][0]=1.e-8f;
    walls.grids[0].Mark(0,0,0);
    CHECK(!field().Accepted());
    walls.grids[0]={};
    // Every single cell obeys the pointwise envelope. Domain-wide
    // bias, heat, mass and energy must still be detected independently.
    candidate.assign(kCells,Cell{0,0,0,2.e-5f});
    v=field();CHECK(!v.Accepted()&&v.temperature<q::temperature&&v.heatRatio>1);
    candidate.assign(kCells,Cell{5.e-6f,0,0,0});
    v=field();CHECK(!v.Accepted()&&v.velocity<q::wind&&v.kineticRatio>1);
    for(auto& row:walls.layers[0])row=crew::atmo::LayerAt(11000);
    base.assign(kCells,Cell{0,0,0,-120.f});
    candidate.assign(kCells,Cell{0,0,0,-120.f+5.4e-5f});
    v=field();CHECK(!v.Accepted()&&v.temperature<q::temperature&&v.massRatio>1);
    // A coherent error allowed for one step accumulates into visible
    // displacement if the same bias persists. No sensor or GPU timing.
    drift={};base.assign(kCells,Cell{11,0,0,0});candidate.assign(kCells,Cell{11.f+1e-5f,0,0,0});
    unsigned count=0;
    for(;count<600;++count){v=field();if(!v.Accepted())break;}
    CHECK(count>120&&count<600&&v.drift>q::position);
    std::printf("drift negative rejected step=%u bias=%.9g drift=%.9g\n",count+1,v.bias,v.drift);
    p.stage=Stage::Advance;sim.origin[2]=-12.f;
    auto a=Emit(0).p;
    a.pos[0]=.49999f;a.pos[1]=1.f;
    auto b=a;
    const auto particles=[&]() {return inspect(0,&a,&b,sizeof(a));};
    b.pos[0]=std::nextafter(a.pos[0],1.f);CHECK(particles().Accepted());
    b.pos[0]=.50001f;v=particles();CHECK(!v.Accepted()&&v.position<q::position&&v.discrete);
    b=a;b.vel[0]+=.1f;CHECK(!particles().Accepted());
    b=a;b.kill=sim.now;CHECK(!particles().Accepted());
    b=a;b.serial^=1;CHECK(!particles().Accepted());
    b=a;b.desc=kNoDesc;CHECK(!particles().Accepted());
    b=a;b.stir=std::numeric_limits<float>::infinity();CHECK(!particles().Accepted());
    p.stage=Stage::View;ViewConstants view{};view.n=1024;view.live=4;p.view=&view;
    std::array<unsigned,4> args{4,4,0,0},fresh=args;
    fresh[1]=3;CHECK(!inspect(0,&args,&fresh,sizeof(args)).Accepted());
    fresh[1]=args[1]=5;CHECK(!inspect(0,&args,&fresh,sizeof(args)).Accepted());
    std::array<unsigned,2048> keys{};auto shifted=keys;
    shifted[10]=1;CHECK(!inspect(2,&keys,&shifted,sizeof(keys)).Accepted());
    shifted=keys;shifted[7]=1;CHECK(!inspect(2,&keys,&shifted,sizeof(keys)).Accepted());
    Instance old{};old.size=1;auto next=old;
    next.frame=1;CHECK(!inspect(1,&old,&next,sizeof(old)).Accepted());
}

void ComparisonEdges() {
    // A one-ULP change at byte 4, signed zero, infinities and NaN payloads
    // must remain distinguishable. No epsilon or float-only equality.
    constexpr unsigned a[]{0,0x3f800000,0x80000000,0x7f800000,0x7fc00000,0x7f7fffff};
    constexpr unsigned b[]{0,0x3f800001,0,0xff800000,0x7fc00001,0xff7fffff};
    const auto d=compute12::detail::Inspect({},1,128,0,reinterpret_cast<const unsigned char*>(a),
                                           reinterpret_cast<const unsigned char*>(b),sizeof(a));
    CHECK(d.first==4 && d.offset==4 && d.value11==a[1] && d.value12==b[1]);
    CHECK(d.changedWords==5 && d.changedBytes==5 && d.nonfinite==2);
    CHECK(d.maxAt==20 && d.max11==a[5] && d.max12==b[5] && d.maxAbs>6.8e38);
    CHECK(!std::strcmp(d.region,"air")&&!std::strcmp(d.kernel,"CsProject"));
}

void Configuration() {
    // Tests run in a private process. A normal run covers the native
    // developer override, --debug covers strict proof winning over INI.
    CHECK(SetEnvironmentVariableW(L"EDF6_GPUFX_COMPUTE12",validation?L"proof":L"native"));
    CHECK(!Requested(false,false)&&RequestedMode(false,false)==Mode::Off);
    CHECK(Requested(false,true)&&RequestedMode(false,true)==Mode::Native);
    CHECK(Requested(true,false)&&Requested(true,true));
    CHECK(RequestedMode(true,false)==(validation?Mode::Proof:Mode::Native));
    CHECK(RequestedMode(true,true)==(validation?Mode::Proof:Mode::Native));
}

} // namespace
int main(int argc,char** argv) {
    const bool hardware=argc==2&&!std::strcmp(argv[1],"--synthetic-hardware");
    const bool synthetic=hardware || (argc==2&&!std::strcmp(argv[1],"--synthetic-warp"));
    validation=synthetic || (argc>1&&!std::strcmp(argv[1],"--debug"));
    const bool on12=argc>1&&!std::strcmp(argv[argc-1],"--on12");
    if(argc==2&&!std::strcmp(argv[1],"--cpu")) {
        ComparisonEdges();PhysicalLimits();
        std::printf("compute12 CPU checks=%u failures=%u\n",checks,failures);
        return failures?1:0;
    }
    if(argc>3 || (argc==3&&(!validation||!on12)) || (argc==2&&!validation&&!on12&&!hardware))return 2;
    Configuration();ComparisonEdges();PhysicalLimits();
    if(validation&&!ValidationLayer()){std::puts("SKIP: D3D12 debug layer unavailable");return 77;}
    Software host;
    if(!host.Open(nullptr,hardware)) {
        std::puts(hardware?"Requested hardware unavailable":"SKIP: Windows WARP unavailable");return hardware?1:77;
    }
    SetOffline(true);
    if(synthetic) {
        std::puts(hardware?"compute12 synthetic hardware, strict proof only":"compute12 synthetic WARP, strict proof only");
        if(!Synthetic(host))return 1;
    } else if(on12) {
        Software wrapped;
        if(!wrapped.Open(host.device.Get())){std::puts("WARP On12 failed");return 1;}
        Basic(wrapped);wrapped.Inspect();AirCases(wrapped);wrapped.Inspect();OfflineLifecycle(wrapped);wrapped.Inspect();
    } else {
        Basic(host);host.Inspect();AirCases(host);host.Inspect();MaxSort(host);host.Inspect();FailureCases(host);host.Inspect();
        OfflineLifecycle(host);host.Inspect();
    }
    SetOffline(false);
    std::printf("gpufx_compute12: %u checks, %u failures\n",checks,failures);
    return failures?1:0;
}
