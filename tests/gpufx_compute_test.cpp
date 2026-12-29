// Real Direct3D 11 (WARP) run of the GPU particle simulation (src/gpufx/gpufx_compute.cpp) against its CPU reference
// (gpufx_gpusim.h StepParticle / BuildInstance, gpufx_sim.h Coverage, CapFromHistogram): the same particles after 90
// frames of spawning, killing, slot reuse and moving air; a view's instances all there, back to front; past the fill
// budget a stable subset with its opacity raised; the Renderer drawing them (DrawInstancedIndirect) where they are, the
// records kept by a refused Draw applied by the next.
#include "gpufx/gpufx_gpu.h"
#include "gpufx/gpufx_compute.h"
#include "gpufx/gpufx_world.h"
#include "gpufx/gpufx_layers.h"
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace crew::gpufx;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

namespace {
constexpr int kSlots=4096;

void Identity(float m[16]) { std::memset(m,0,sizeof(float)*16);m[0]=m[5]=m[10]=m[15]=1.0f; }
void Perspective(float p[16],float zn,float zf) {
    std::memset(p,0,sizeof(float)*16);
    p[0]=p[5]=1.0f;p[11]=-1.0f;p[10]=zf/(zn-zf);p[14]=zn*zf/(zn-zf);
}

// The CPU's copy of the slots, run as CsClear / CsSpawn / CsSimulate do.
struct Reference {
    std::vector<GpuParticle> slots=std::vector<GpuParticle>(kGpuParticles,EmptyParticle());
    float now=0.0f;
    void Frame(const SimFrame& f) {
        if(f.clear){std::fill(slots.begin(),slots.end(),EmptyParticle());now=0.0f;}
        ApplyRecords(slots,f.records,static_cast<std::size_t>(f.recordCount));
        if(f.now>now)
            for(int i=0;i<f.highWater;++i) {
                GpuParticle& p=slots[static_cast<std::size_t>(i)];
                if(p.desc==kNoDesc)continue;
                StepParticle(p,f.descs[p.desc],f.wind,f.disturbers,f.disturberCount,now,f.now,f.sky);
            }
        now=(std::max)(now,f.now);
    }
};

Desc Smoke(float drag,float buoyancy,float stir,float home,float recover,float fadeIn) {
    Desc d{};
    d.lifeMin=2.0f;d.lifeMax=6.0f;d.sizeMin=0.8f;d.sizeMax=2.5f;
    d.size=Curve{};d.size.Add(0.0f,0.6f);d.size.Add(0.4f,1.2f);d.size.Add(1.0f,2.0f);
    d.alpha=Curve{};d.alpha.Add(0.0f,0.0f);d.alpha.Add(0.1f,0.9f);d.alpha.Add(1.0f,0.0f);
    d.colorMix=Curve{};d.colorMix.Add(0.0f,0.0f);d.colorMix.Add(1.0f,1.0f);
    d.color0[0]=0.3f;d.color0[1]=0.28f;d.color0[2]=0.25f;d.color1[0]=d.color1[1]=d.color1[2]=0.6f;
    d.drag=drag;d.buoyancy=buoyancy;d.windFollow=0.6f;d.spin=0.8f;d.frameRate=5.0f;d.soft=2.0f;
    d.stir=stir;d.home=home;d.recover=recover;d.fadeIn=fadeIn;
    return d;
}

void WorldWind(ID3D11Device* device,ID3D11DeviceContext* context,pD3DCompile compile) {
    using namespace crew::windflow;
    ComputeSim sim;CHECK(sim.Init(device,compile));
    if(!sim.Ready())return;
    auto grid=std::make_shared<Grid>();
    grid->serial=11;grid->nx=3;grid->nz=4;grid->dx=20.f;grid->dz=12.f;
    grid->minX=1200.f;grid->minZ=-2300.f;
    grid->values.resize((kLevels+1)*12);
    for(unsigned z=0;z<4;++z)for(unsigned x=0;x<3;++x) {
        const unsigned i=z*3+x;
        grid->values[i].x=20.f+4.f*x+6.f*z;
        for(unsigned y=0;y<kLevels;++y)grid->values[i+(y+1)*12]=
            {1.f+2.f*x+3.f*z+.5f*y,.125f*y,-5.f+float(x),4.f};
    }
    auto store=std::make_unique<SlotPool<64>>();
    Desc parcel=Smoke(1.f,0.f,0.f,0.f,0.f,0.f);
    parcel.windFollow=1.f;
    const int passive=store->Register(parcel);
    parcel.emissive=-1.f;
    const int cloud=store->Register(parcel);
    parcel.windFollow=0.f;
    const int fixed=store->Register(parcel);
    const auto layers=RegisterLayers(*store);
    // .75 and 1.25 in horizontal cell coordinates. Bilinear ground 30.5.
    const float point[]={1225.f,30.5f+6.f*std::exp2(2.5f)-4.f,-2279.f},zero[3]{};
    const float corner[]={-8000.f,-60.f,-8000.f},high[]={9000.f,12000.f,4000.f};
    const float skyPoint[]={point[0]-120.f,point[1],point[2]-200.f};
    Rng rngLocal{811};
    store->Spawn(passive,point,zero,rngLocal);store->Spawn(passive,corner,zero,rngLocal);
    store->Spawn(passive,high,zero,rngLocal);store->Spawn(cloud,skyPoint,zero,rngLocal);
    store->Spawn(fixed,point,zero,rngLocal);
    store->Spawn(layers.debris,point,zero,rngLocal);
    store->Spawn(layers.debris,corner,zero,rngLocal);
    store->Spawn(layers.chips,point,zero,rngLocal);
    std::vector<SpawnRecord> records;
    SimFrame f{};f.wind[0]=2.f;f.sky={120.f,200.f};
    store->TakeRecords(records,f.clear);f.clear=true;
    f.highWater=f.recordCount=8;f.records=records.data();f.now=.05f;
    f.descs=store->GpuDescs();f.descCount=store->DescCount();f.descVersion=store->DescVersion();
    f.ambient.grid=grid;
    CHECK(sim.Simulate(context,f));
    std::vector<GpuParticle> got;
    CHECK(sim.ReadParticles(context,got));
    CHECK(got.size()>=8);
    if(got.size()<8)return;
    CHECK(std::abs(got[0].vel[0]-7.5f)<.012f && std::abs(got[0].vel[1]-.3125f)<.005f);
    CHECK(std::abs(got[0].vel[2]+4.25f)<.01f && got[0].stir==0.f);
    CHECK(std::abs(got[1].vel[0]-1.f)<.001f && std::abs(got[2].vel[0]-18.5f)<.001f);
    CHECK(std::abs(got[3].vel[0]-5.5f)<.012f && got[4].vel[0]==0.f);
    // Visual debris follows each particle's map wind. A separate birth
    // impulse here would double the drift, especially beside windows.
    const float drift=(1.f-std::pow(.81f,.05f))*.48f;
    CHECK(std::abs(got[5].vel[0]-7.5f*drift)<.0003f && std::abs(got[6].vel[0]-drift)<.0001f);
    CHECK(got[7].vel[0]>0 && got[7].vel[0]<got[5].vel[0] && got[5].vel[1]< -.48f && got[7].vel[1]< -.48f);
    std::printf("map debris: %.5f / %.5f m/s, concrete %.5f m/s\n",
                double(got[5].vel[0]),double(got[6].vel[0]),double(got[7].vel[0]));
    {
        const auto b=windtexture::Read(context,f.now);
        CHECK(b && b->serial==grid->serial && b->parameters.corner[0]==grid->minX);
    }
    std::printf("map wind: trilinear %.4f, outside %.4f / %.4f, cloud relative %.4f\n",
        double(got[0].vel[0]),double(got[1].vel[0]),double(got[2].vel[0]),double(got[3].vel[0]));
    CHECK(sim.GridUploads()==1);
    // Move the whole mission, including Y, without uploading a new volume.
    const float shift[]={-1024.f,300.f,4096.f};
    f.ambient.MoveOrigin(shift);
    windtexture::Invalidate();
    CHECK(!windtexture::Read(context,f.now));
    for(int i=0;i<3;++i)f.moved[i]=shift[i];
    f.clear=false;f.recordCount=0;f.now+=.001f;
    CHECK(sim.Simulate(context,f) && sim.GridUploads()==1);
    {
        const auto b=windtexture::Read(context,f.now);
        CHECK(b && b->parameters.corner[0]==grid->minX+shift[0] && b->parameters.corner[1]==shift[1]);
    }
    CHECK(sim.ReadParticles(context,got));
    CHECK(std::abs(got[0].vel[0]-7.5f)<.05f && got[0].pos[0]>200 && got[0].pos[0]<202);
    auto changed=std::make_shared<Grid>(*grid);changed->serial=12;
    for(unsigned i=12;i<changed->values.size();++i)changed->values[i]={-3,0,0,5};
    f.ambient.grid=changed;f.now+=.05f;
    CHECK(sim.Simulate(context,f) && sim.GridUploads()==2 && sim.ReadParticles(context,got));
    CHECK(std::abs(got[0].vel[0]+3.f)<.001f);
    f.ambient.grid.reset();f.now+=.05f;
    CHECK(sim.Simulate(context,f) && sim.GridUploads()==2 && sim.ReadParticles(context,got));
    CHECK(std::abs(got[0].vel[0]-2.f)<.001f);
    CHECK(!windtexture::Read(context,f.now));
    ComPtr<ID3D11ShaderResourceView> view;ComPtr<ID3D11SamplerState> sampler;
    context->CSGetShaderResources(3,1,&view);context->CSGetSamplers(0,1,&sampler);
    CHECK(!view && !sampler);

    // A hot but uniform background has already undergone buoyancy on the
    // map. A local solver step must report zero residual, including heat.
    SimFrame ducts{};
    ducts.fields=2;ducts.clear=true;ducts.now=.05f;
    ducts.ambient.grid=changed;
    ducts.sources.Add(high,1.f,1.f,1.f); // keeps both solver domains active
    for(int i=0;i<2;++i) {
        auto& walls=ducts.walls[i];
        walls.base[0]=float(i*100-16);walls.base[1]=-7;walls.base[2]=-16;
    }
    auto sample=[&]() {
        CHECK(sim.Simulate(context,ducts));ducts.clear=false;ducts.recordCount=0;
        CHECK(sim.ReadParticles(context,got)); // stand-in GPU completion in test only
        CHECK(sim.Simulate(context,ducts));
        return sim.Reading();
    };
    const auto steady=sample();
    CHECK(steady.count==2 && sim.GridUploads()==2);
    for(const auto& row:steady.rows)for(float v:row.sample)CHECK(std::abs(v)<.001f);
    // A local +5 K pulse on a +5 K background accelerates the residual by
    // b(+10 K)-b(+5 K), not b(+10 K) again. No radius gradient at the probe.
    ducts.clear=true;ducts.sources={};
    ducts.sources.Add(zero,4000.f,1.f,1.f);
    const auto warmer=sample();
    const auto baseAir=crew::atmo::LayerAt(0.f);
    const float extra=.05f*(baseAir.Buoyancy(10.f)-baseAir.Buoyancy(5.f));
    CHECK(std::abs(warmer.rows[0].sample[3]-5.f)<.0001f && std::abs(warmer.rows[0].sample[1]-extra)<.00005f);
    // A new map can place the entire local field high above sea level.
    // An asynchronous frame must use its own immutable map, not a global.
    auto alpine=std::make_shared<Grid>(*changed);alpine->datum=8053.f;
    ducts.clear=true;ducts.ambient.grid=alpine;
    const auto mountain=sample();
    const auto highAir=crew::atmo::LayerAt(8053.f);
    const float rise=.05f*(highAir.Buoyancy(10.f)-highAir.Buoyancy(5.f));
    CHECK(std::abs(mountain.rows[0].sample[1]-rise)<.00005f && rise>extra*1.1f);
    std::printf("snapshot buoyancy sea %.6f, mountain %.6f m/s\n",double(extra),double(mountain.rows[0].sample[1]));
    // The same source and wall in two independent fields. Only the
    // second field has a verified hole along the source-to-cell ray.
    ducts.clear=true;ducts.ambient.grid.reset();ducts.sources={};
    for(int i=0;i<2;++i) {
        const float hot[]={float(i*100-8),0,0};
        ducts.sources.Add(hot,10.f,1.f,1.f);
        for(int y=0;y<16;++y)for(int z=0;z<32;++z)
            if(!i || y!=7 || z!=16)ducts.walls[i].Mark(14,y,z);
    }
    const auto behind=sample();
    // A 6 m backtrace also crosses x=-2. Neither its endpoint nor its
    // midpoint need land in that thin obstacle, so trace the entire path.
    ducts.clear=true;ducts.sources={};
    for(int i=0;i<2;++i) {
        const float hot[]={float(i*100-6),0,0};
        ducts.sources.Add(hot,1.5f,1.f,1.f);
    }
    sample();
    ducts.now=.15f;ducts.sources={};ducts.wind[0]=60.f;
    const auto carried=sample();
    std::printf("wall versus doorway, direct %.4f/%.4f K, advected %.4f/%.4f K\n",
                double(behind.rows[0].sample[3]),double(behind.rows[1].sample[3]),
                double(carried.rows[0].sample[3]),double(carried.rows[1].sample[3]));
    CHECK(behind.rows[0].sample[3]==0.f && behind.rows[1].sample[3]>1.f);
    CHECK(carried.rows[0].sample[3]==0.f && carried.rows[1].sample[3]>3.f);
    ducts.wind[0]=0.f;
    for(auto& wall:ducts.walls){wall.count=0;std::fill_n(wall.bits,512,0u);}
    // A crowded workgroup must consume every real jet, not only the
    // first chunk. Each pair cancels exactly except the last hot jet.
    // With all 4097 active, the expected residual is 3 / 4097 K.
    ducts.ambient.grid.reset();ducts.sources={};ducts.clear=true;
    auto& crowd=ducts.ambient.windows[1].jets;
    Jet stream{};
    stream.center[0]=100.f;stream.normal[0]=1.f;stream.speed=6.f;
    stream.halfWidth=stream.halfHeight=1.5f;stream.heat=5.f;stream.reach=8.f;
    crowd.assign(4097,stream);
    for(std::size_t n=1;n<crowd.size();n+=2){crowd[n].speed=-6.f;crowd[n].heat=-5.f;}
    crowd.back().heat=10.f;
    const auto mixed=sample();
    CHECK(mixed.count==2 && mixed.rows[0].sample[3]==0.f &&
          std::abs(mixed.rows[1].sample[3]-3.f/4097.f)<.000001f);
    std::printf("4097 active jets, residual %.8f K (expected %.8f)\n",
                double(mixed.rows[1].sample[3]),3./4097.);
    // Gaps in the source list must also end an upload run. Only the
    // last opening in this domain reaches the listening cell.
    for(auto& j:crowd)j.center[2]=8.f;
    for(std::size_t n=0;n<193;n+=3)crowd[n].speed=0.f;
    for(int i=0;i<2;++i) {
        auto& vents=ducts.ambient.windows[i];
        vents.jets.resize(i ? 193 : 1);
        auto& j=vents.jets.back();
        j.center[0]=float(i*100);j.center[2]=0.f;j.normal[0]=1.f;
        j.halfWidth=j.halfHeight=1.5f;j.reach=8.f;
        j.speed=i ? -6.f : 6.f;j.heat=i ? -5.f : 12.f;
        for(int y=0;y<16;++y)for(int z=0;z<32;++z)
            if(std::abs(y-7)>1 || std::abs(z-16)>1)ducts.walls[i].Mark(16,y,z);
    }
    ducts.clear=true;ducts.now=.1f;
    const auto open=sample();
    CHECK(open.count==2 && open.rows[0].sample[0]>.1f && open.rows[1].sample[0]<-.1f);
    CHECK(open.rows[0].sample[3]>1.f && open.rows[1].sample[3]<-1.f);
    std::printf("two windows: exhaust %.4f m/s %.4f K, inlet %.4f m/s %.4f K\n",
        double(open.rows[0].sample[0]),double(open.rows[0].sample[3]),
        double(open.rows[1].sample[0]),double(open.rows[1].sample[3]));
    // Close both apertures even while the old room publication is in flight.
    // A solid cell remains impermeable regardless of its last vent record.
    for(auto& walls:ducts.walls)for(int y=6;y<=8;++y)for(int z=15;z<=17;++z)walls.Mark(16,y,z);
    ducts.now=.16f;
    const auto closed=sample();
    CHECK(closed.count==2);
    for(const auto& row:closed.rows)for(float v:row.sample)CHECK(v==0.f);

    // Verify that actual GPU smoke, not only the readback probe, follows
    // the signed flux. Compare identical incoming parcels at an aperture
    // and its adjacent jamb. Move the room in all three axes in mid-flight.
    store->Clear();parcel.emissive=0;parcel.windFollow=1;parcel.drag=.9f;
    const int tracer=store->Register(parcel);
    for(int i=0;i<2;++i) {
        auto& wall=ducts.walls[i];
        wall={};wall.base[0]=float(i*100-16);wall.base[1]=-7;wall.base[2]=-16;
        for(int y=0;y<16;++y)for(int z=0;z<32;++z)
            if(std::abs(y-7)>1 || std::abs(z-16)>1)wall.Mark(16,y,z);
        const float sign=i ? -1.f:1.f;
        const float center[]={float(i*100),0,0},toward[]={sign*6.f,0,0};
        const float front[]={center[0]-sign*.8f,0,0},beside[]={front[0],0,4};
        store->Spawn(passive,center,zero,rngLocal);
        store->Spawn(tracer,front,toward,rngLocal);
        store->Spawn(tracer,beside,toward,rngLocal);
    }
    records.clear();store->TakeRecords(records,ducts.clear);
    CHECK(ducts.clear && records.size()==6);
    if(records.size()!=6)return;
    ducts.clear=true;ducts.now=.05f;
    ducts.descs=store->GpuDescs();ducts.descVersion=store->DescVersion();ducts.descCount=store->DescCount();
    ducts.highWater=ducts.recordCount=6;ducts.records=records.data();
    const auto pressure=sample();
    if(got.size()<6)return;
    CHECK(got[0].pos[0]>.05f && got[3].pos[0]<99.95f);
    CHECK(std::abs(got[0].vel[0]-pressure.rows[0].sample[0])<.001f &&
          std::abs(got[3].vel[0]-pressure.rows[1].sample[0])<.001f);
    for(int i=0;i<3;++i)ducts.moved[i]=shift[i];
    ducts.ambient.MoveOrigin(shift);
    for(auto& m:ducts.walls)m.MoveOrigin(shift);
    for(int i=2;i<=6;++i) {
        ducts.now=float(i)*.05f;
        CHECK(sim.Simulate(context,ducts));
    }
    CHECK(sim.ReadParticles(context,got));
    for(int i=0;i<2;++i) {
        const float sign=i ? -1.f:1.f;
        const float hole=(got[i*3+1].pos[0]-shift[0]-100.f*i)*sign;
        const float jamb=(got[i*3+2].pos[0]-shift[0]-100.f*i)*sign;
        CHECK(hole>.15f && jamb<=-.49f);
        std::printf("window tracer %d: through plane %.4f m, adjacent solid %.4f m after rebase\n",i,double(hole),double(jamb));
    }
    // The same ducts with an external -3 m/s wind and +5 K air. The CPU
    // reader adds this background to the local sample exactly once.
    ducts.clear=true;ducts.now=.05f;ducts.ambient.grid=changed;
    for(auto& r:records)for(int j=0;j<3;++j)r.p.pos[j]+=shift[j];
    ducts.recordCount=6;
    const auto shifted=sample();
    CHECK(sim.GridUploads()==2 && shifted.count==2);
    for(int i=0;i<2;++i) {
        CHECK(std::abs(got[i*3].vel[0]-(shifted.rows[i].sample[0]-3.f))<.001f);
        const float anomaly=(i ? -5.f:12.f)-5.f;
        CHECK(std::abs(shifted.rows[i].sample[3]-anomaly*.3f)<.0001f);
    }
    CHECK(windtexture::Read(context,ducts.now));
    sim.Reset();
    CHECK(!windtexture::Read(context,ducts.now));
}

// Three disjoint geographic volumes, one background. The two camera
// slots deliberately oppose each other and the last patch is remote.
void SplitWind(ID3D11Device* device,ID3D11DeviceContext* context,pD3DCompile compile) {
    using namespace crew::windflow;
    ComputeSim sim;CHECK(sim.Init(device,compile));
    if(!sim.Ready())return;
    const auto field=[](float centre,float speed,std::uint64_t serial) {
        auto g=std::make_shared<Grid>();
        g->serial=serial;g->nx=g->nz=8;g->dx=g->dz=8.f;
        g->minX=centre-32;g->minZ=-32;
        g->values.resize(64*(kLevels+1));
        std::fill(g->values.begin()+64,g->values.end(),Value{speed,0,0,0});
        return g;
    };
    auto pool=std::make_unique<SlotPool<64>>();
    auto smoke=Smoke(1,0,0,0,0,0);smoke.windFollow=1;
    const auto desc=pool->Register(smoke);
    Rng random{541};
    for(float x:{-100.f,100.f,1000.f,0.f,-124.f,-132.f,1500.f}) {
        const float p[]={x,4,0},v[3]{};
        pool->Spawn(desc,p,v,random);
    }
    std::vector<SpawnRecord> records;
    SimFrame f{};
    pool->TakeRecords(records,f.clear);
    f.descs=pool->GpuDescs();f.descCount=pool->DescCount();f.descVersion=pool->DescVersion();
    f.records=records.data();f.highWater=f.recordCount=7;
    f.now=.01f;f.clear=true;f.fields=2;
    f.ambient.grid=field(0,2,31);
    f.ambient.detail[0]=field(100,10,31);
    f.ambient.detail[1]=field(-100,-6,31);
    f.ambient.detail[2]=field(1500,20,30); // stale
    f.ambient.detail[kWindRegions-1]=field(1000,30,31);
    std::vector<GpuParticle> got;
    CHECK(sim.Simulate(context,f) && sim.ReadParticles(context,got) && sim.GridUploads()==4);
    if(got.size()<7){CHECK(false);return;}
    const float expected[7]={-6,10,30,2,-2,2,2};
    for(int i=0;i<7;++i)CHECK(std::abs(got[i].vel[0]-expected[i])<.001f);
    std::printf("split field %.3f / %.3f, remote %.3f, shared %.3f, seam %.3f m/s\n",
                double(got[0].vel[0]),double(got[1].vel[0]),double(got[2].vel[0]),
                double(got[3].vel[0]),double(got[4].vel[0]));
    {
        const auto common=windtexture::Read(context,f.now);
        CHECK(common && common->parameters.corner[0]==-32.f);
    }
    const float offset[]={-4096,3,2048};
    f.ambient.MoveOrigin(offset);std::copy_n(offset,3,f.moved);
    f.now+=.01f;f.recordCount=0;f.clear=false;
    CHECK(sim.Simulate(context,f) && sim.ReadParticles(context,got) && sim.GridUploads()==4);
    for(int i=0;i<4;++i)CHECK(std::abs(got[i].vel[0]-expected[i])<.001f);
    f.ambient.detail[1].reset();f.fields=1;f.now+=.01f;
    CHECK(sim.Simulate(context,f) && sim.ReadParticles(context,got) && sim.GridUploads()==4);
    CHECK(std::abs(got[0].vel[0]-2.f)<.001f && std::abs(got[1].vel[0]-10.f)<.001f);
    {
        const auto one=windtexture::Read(context,f.now);
        CHECK(one && one->parameters.corner[0]==68.f+offset[0] && std::abs(one->parameters.scale[2]-1.f/11.f)<.0001f);
    }
    for(unsigned i=3;i<4+kWindRegions;++i) {
        ComPtr<ID3D11ShaderResourceView> view;context->CSGetShaderResources(i,1,&view);
        CHECK(!view);
    }
}

// Optional hardware-only comparison: same two local pressure solves and
// 4096 live parcels each time. Timestamp reads stay out of production.
int WindTiming(ID3D11Device* device,ID3D11DeviceContext* context,pD3DCompile compile) {
    using namespace crew::windflow;
    ComputeSim sim;
    if(!sim.Init(device,compile))return 1;
    auto grid=std::make_shared<Grid>();
    grid->serial=1;grid->nx=kMaxX;grid->nz=kMaxZ;grid->dx=grid->dz=24;
    grid->minX=grid->minZ=-1152.f;
    grid->values.resize((kLevels+1)*kMaxX*kMaxZ);
    for(unsigned i=kMaxX*kMaxZ;i<grid->values.size();++i)
        grid->values[i]={2.f+float(i%32)*.04f,0.f,.25f,1.f};
    auto pool=std::make_unique<SlotPool<kSlots>>();
    Desc d=Smoke(.88f,.1f,1.f,0.f,0.f,0.f);d.lifeMin=d.lifeMax=1000.f;
    const int id=pool->Register(d);
    Rng random{719};
    for(int i=0;i<kSlots;++i) {
        const float p[]={random.Range(-900,900),random.Range(0,1200),random.Range(-900,900)},zero[3]{};
        pool->Spawn(id,p,zero,random);
    }
    SimFrame f{};
    std::vector<SpawnRecord> records;
    pool->TakeRecords(records,f.clear);
    f.records=records.data();f.recordCount=f.highWater=kSlots;f.now=.05f;f.fields=2;f.wind[0]=2.f;
    f.descs=pool->GpuDescs();f.descCount=pool->DescCount();f.descVersion=pool->DescVersion();
    for(int i=0;i<2;++i) {
        auto& m=f.walls[i];m.base[0]=600.f*i-16;m.base[1]=-6;m.base[2]=-16;
        for(int x=0;x<32;++x)for(int z=0;z<32;++z)m.Mark(x,1,z);
        f.ambient.windows[i].jets.resize(40);
        for(unsigned j=0;j<40;++j) {
            auto& jet=f.ambient.windows[i].jets[j];
            jet.center[0]=float(i*600);jet.center[1]=3.f*float(j/8)-3.f;jet.center[2]=4.f*float(j%8)-14.f;
            jet.normal[0]=1.f;jet.speed=(j&1) ? 5.f:-5.f;jet.heat=4.f;jet.reach=8.f;
            jet.halfHeight=jet.halfWidth=.85f;
        }
    }
    if(!sim.Simulate(context,f))return 1;
    f.clear=false;f.recordCount=0;
    ComPtr<ID3D11Query> first,last,epoch;
    D3D11_QUERY_DESC spec{D3D11_QUERY_TIMESTAMP,0};
    if(FAILED(device->CreateQuery(&spec,&first)) || FAILED(device->CreateQuery(&spec,&last)))return 1;
    spec.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;
    if(FAILED(device->CreateQuery(&spec,&epoch)))return 1;
    const auto read=[&](ID3D11Query* q,auto& value) {
        const auto end=GetTickCount64()+3000;
        HRESULT status=S_FALSE;
        do { status=context->GetData(q,&value,sizeof(value),0); }
        while(status==S_FALSE && GetTickCount64()<end);
        return status==S_OK;
    };
    LARGE_INTEGER hz{};QueryPerformanceFrequency(&hz);
    const auto populated=f.ambient;
    for(int mode=0;mode<4;++mode) {
        std::vector<double> gpu,cpu;
        if(mode==1)f.ambient.grid=grid;
        for(int i=0;i<2;++i) {
            if(mode>=2)f.ambient.windows[i]=populated.windows[i];
            else f.ambient.windows[i].jets.clear();
        }
        const auto uploads=sim.GridUploads();
        constexpr int burst=6,warm=4,rounds=24;
        for(int step=-warm;step<rounds;++step) {
            if(mode==3)++grid->serial;
            context->Begin(epoch.Get());context->End(first.Get());
            LARGE_INTEGER t0{},t1{};QueryPerformanceCounter(&t0);
            for(int tick=0;tick<burst;++tick) {
                f.now+=.0501f;
                if(!sim.Simulate(context,f))return 1;
            }
            QueryPerformanceCounter(&t1);
            context->End(last.Get());context->End(epoch.Get());
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT time{};UINT64 a=0,b=0;
            if(!read(epoch.Get(),time) || !read(first.Get(),a) || !read(last.Get(),b))return 1;
            if(step<0 || time.Disjoint || !time.Frequency || b<a)continue;
            gpu.push_back(double(b-a)*1000./double(time.Frequency)/burst);
            cpu.push_back(double(t1.QuadPart-t0.QuadPart)*1000./double(hz.QuadPart)/burst);
        }
        if(gpu.size()<20)return 1;
        std::sort(gpu.begin(),gpu.end());std::sort(cpu.begin(),cpu.end());
        const char* names[]={"constant","map","map+80 windows","map+80 windows, upload every six steps"};
        std::printf("wind %s: %zu samples GPU p50/p95 %.4f/%.4f ms, CPU p50/p95 %.4f/%.4f ms, uploads=%llu\n",
            names[mode],cpu.size(),gpu[gpu.size()/2],gpu[gpu.size()*19/20],cpu[cpu.size()/2],cpu[cpu.size()*19/20],
            sim.GridUploads()-uploads);
    }
    return sim.GridUploads()==29 ? 0:1;
}
}  // namespace

int main(int argc,char** argv) {
    const bool hardware=argc==2 && !std::strcmp(argv[1],"--wind-timing");
    if(argc!=1 && !hardware)return 2;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,hardware ? D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&context)) ||
       level<D3D_FEATURE_LEVEL_11_0){std::printf("gpufx_compute: no %s device; skipped\n",hardware ? "hardware":"WARP");return 77;}
    HMODULE compiler=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!compiler){std::printf("gpufx_compute: no d3dcompiler_47; skipped\n");return 77;}
    const auto compile=reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(compiler,"D3DCompile")));
    if(hardware) {
        const int result=WindTiming(device.Get(),context.Get(),compile);
        FreeLibrary(compiler);return result;
    }
    ComputeSim sim;
    CHECK(sim.Init(device.Get(),compile));
    if(!sim.Ready()){std::printf("gpufx_compute: %s\n",sim.Failure() ? sim.Failure() : "not ready");return 1;}

    // 1. 90 frames of spawns, kills and slot reuse (a small pool: full by frame 30) under the air of a tank, a jet's
    // wing, a blast and a rotor; the GPU's slots equal the reference's.
    auto pool=std::make_unique<SlotPool<kSlots>>();
    const int plain=pool->Register(Smoke(0.6f,0.8f,1.0f,0.0f,0.0f,0.0f));
    const int cloud=pool->Register(Smoke(0.9f,0.0f,1.0f,0.4f,0.3f,0.5f));
    const int heavy=pool->Register(Smoke(0.2f,-3.0f,0.3f,0.0f,0.0f,0.0f));
    pool->SetWind(1.5f,0.0f,0.5f);
    Rng rng{0x5EED1234u};
    Reference ref;
    RecordBacklog backlog;
    std::vector<SpawnRecord> records;
    std::vector<int> spawned;
    const float dt=1.0f/30.0f;
    int kills=0;
    for(int frame=0;frame<90;++frame) {
        for(int i=0;i<150;++i) {
            const float p[3]{rng.Range(-30.0f,30.0f),rng.Range(0.0f,20.0f),rng.Range(-80.0f,-10.0f)};
            const float v[3]{rng.Range(-2.0f,2.0f),rng.Range(0.0f,4.0f),rng.Range(-2.0f,2.0f)};
            const int desc=i%3==0 ? plain : i%3==1 ? cloud : heavy;
            const int slot=pool->Spawn(desc,p,v,rng);
            if(slot>=0)spawned.push_back(slot);
        }
        if(frame%7==3)
            for(int k=0;k<40 && !spawned.empty();++k) {
                const int slot=spawned[static_cast<std::size_t>(rng.Range(0.0f,static_cast<float>(spawned.size()-1)))];
                if(pool->Kill(slot,pool->SerialAt(slot),0.5f))++kills;
            }
        pool->Advance(dt);
        records.clear();
        bool cleared=false;
        pool->TakeRecords(records,cleared);
        backlog.Add(records.data(),records.size(),cleared);
        const float now=pool->Now();
        const float tankA[3]{-6.0f,1.5f,-40.0f},tankB[3]{-2.0f,1.5f,-40.0f},tankV[3]{6.0f,0.0f,0.0f};
        const float wingA[3]{-6.0f,12.0f,-30.0f},wingB[3]{6.0f,12.0f,-30.0f},jetV[3]{0.0f,0.0f,-150.0f};
        const float blastAt[3]{10.0f,2.0f,-50.0f};
        const float hub[3]{-15.0f,25.0f,-60.0f},down[3]{0.0f,-1.0f,0.0f},still[3]{};
        const Disturber air[4]{MakeCapsule(tankA,tankB,2.0f,tankV),MakeCapsule(wingA,wingB,0.5f,jetV),
                               MakeBlast(blastAt,12.0f,1.0f),MakeRotor(hub,down,7.0f,10.0f,25.0f,still)};
        SimFrame f{};
        f.descs=pool->GpuDescs();f.descCount=pool->DescCount();f.descVersion=pool->DescVersion();
        f.records=backlog.Records().data();f.recordCount=static_cast<int>(backlog.Records().size());f.clear=backlog.Clear();
        f.disturbers=air;f.disturberCount=4;f.now=now;std::memcpy(f.wind,pool->Wind(),12);f.highWater=pool->HighWater();
        // Every fifth frame "refused": the records wait in the backlog, merged with the next frame's.
        if(frame%5==4)continue;
        CHECK(sim.Simulate(context.Get(),f));
        ref.Frame(f);
        backlog.Drop();
    }
    std::vector<GpuParticle> got;
    CHECK(sim.ReadParticles(context.Get(),got));
    int compared=0,off=0,alive=0;
    float worst=0.0f;
    for(int i=0;i<kSlots && !got.empty();++i) {
        const GpuParticle& a=got[static_cast<std::size_t>(i)];
        const GpuParticle& b=ref.slots[static_cast<std::size_t>(i)];
        if(a.desc!=b.desc || a.serial!=b.serial){++off;continue;}
        if(b.desc==kNoDesc)continue;
        ++compared;
        if(Alive(b,ref.now))++alive;
        float e=std::fabs(a.stir-b.stir);
        for(int k=0;k<3;++k)e=(std::max)(e,(std::max)(std::fabs(a.pos[k]-b.pos[k]),std::fabs(a.vel[k]-b.vel[k])*0.1f));
        worst=(std::max)(worst,e);
        if(e>0.02f)++off;
    }
    std::printf("parity: %d slots compared (%d alive, %d kills, %u replaced), %d off, worst %.5f\n",compared,alive,kills,
                pool->Dropped(),off,static_cast<double>(worst));
    CHECK(compared>3000 && alive>1000 && pool->Dropped()>0 && kills>0);
    CHECK(off==0);

    // 2. The view: every visible one drawn once, back to front.
    float view[16],proj[16];
    Identity(view);Perspective(proj,0.5f,2000.0f);
    std::vector<Instance> drawn;
    CHECK(sim.Prepare(context.Get(),view,proj,true,0.0f));
    CHECK(sim.ReadDrawn(context.Get(),drawn));
    int visible=0;
    for(int i=0;i<kSlots;++i) {
        const GpuParticle& p=ref.slots[static_cast<std::size_t>(i)];
        if(p.desc==kNoDesc)continue;
        Instance o{};
        if(!BuildInstance(p,pool->GpuDescs()[p.desc],ref.now,kFlipFrames,o))continue;
        if(Coverage(o,view,proj,true)>0.0f)++visible;
    }
    bool ordered=true;
    for(std::size_t i=1;i<drawn.size();++i)if(-drawn[i].pos[2]>-drawn[i-1].pos[2]+1e-4f)ordered=false;
    std::printf("view: %zu drawn, %d visible by the reference, ordered %d\n",drawn.size(),visible,ordered ? 1 : 0);
    CHECK(static_cast<int>(drawn.size())==visible && visible>500);
    CHECK(ordered);

    // 3. A fill budget of a quarter screen: fewer drawn, the kept ones' alpha raised, the same set twice (stable).
    std::vector<Instance> thin,again;
    CHECK(sim.Prepare(context.Get(),view,proj,true,0.25f) && sim.ReadDrawn(context.Get(),thin));
    CHECK(sim.Prepare(context.Get(),view,proj,true,0.25f) && sim.ReadDrawn(context.Get(),again));
    float cover=0.0f;
    for(const Instance& o:thin)cover+=Coverage(o,view,proj,true);
    std::printf("budget 0.25: %zu drawn, cover %.3f screens\n",thin.size(),static_cast<double>(cover));
    CHECK(!thin.empty() && thin.size()<drawn.size());
    CHECK(thin.size()==again.size() && (thin.empty() || std::memcmp(thin.data(),again.data(),thin.size()*sizeof(Instance))==0));

    // 4. Through the Renderer: one GPU batch draws the slots (the Draw runs the frame first), a refused Draw keeps the
    // frame for the next.
    {
        std::vector<std::uint8_t> flip(static_cast<std::size_t>(kFlipSide)*kFlipSide*4);
        GenerateSmokeFlipbook(flip.data());
        Renderer renderer;
        renderer.SetFlipbook(flip.data());
        // Upload only once. Each device must draw the same puff from a fresh simulation and texture.
        auto checkRenderer=[&](ID3D11Device* dev,ID3D11DeviceContext* dc) {
            constexpr UINT kSize=96;
            ComPtr<ID3D11Texture2D> color,depth,read;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
            D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=kSize;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
            d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET;
            CHECK(SUCCEEDED(dev->CreateTexture2D(&d,nullptr,&color)) && SUCCEEDED(dev->CreateRenderTargetView(color.Get(),nullptr,&rtv)));
            D3D11_TEXTURE2D_DESC r=d;r.Usage=D3D11_USAGE_STAGING;r.BindFlags=0;r.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            CHECK(SUCCEEDED(dev->CreateTexture2D(&r,nullptr,&read)));
            D3D11_TEXTURE2D_DESC z=d;z.Format=DXGI_FORMAT_R24G8_TYPELESS;z.BindFlags=D3D11_BIND_DEPTH_STENCIL;
            CHECK(SUCCEEDED(dev->CreateTexture2D(&z,nullptr,&depth)));
            D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
            CHECK(SUCCEEDED(dev->CreateDepthStencilView(depth.Get(),&v,&dsv)));
            // A fresh pool: one big puff 20 m ahead.
            SlotPool<1024> one;
            const int puff=one.Register(Smoke(0.5f,0.0f,1.0f,0.0f,0.0f,0.0f));
            const float at[3]{0.0f,0.0f,-20.0f},zero[3]{};
            Rng r2{7u};
            const int slot=one.Spawn(puff,at,zero,r2,4.0f);
            CHECK(slot==0);
            one.Advance(0.5f);
            std::vector<SpawnRecord> recs;bool cleared=false;
            one.TakeRecords(recs,cleared);
            CHECK(cleared && recs.size()==1);
            SimFrame f{};
            f.descs=one.GpuDescs();f.descCount=one.DescCount();f.descVersion=one.DescVersion();
            f.records=recs.data();f.recordCount=static_cast<int>(recs.size());f.clear=cleared;f.now=one.Now();f.highWater=one.HighWater();
            ViewParams vp{};
            Identity(vp.view);Perspective(vp.proj,0.5f,1000.0f);
            vp.sim=&f;
            Batch b{};b.gpu=true;b.fillBudget=8.0f;
            const float clear[4]{0.0f,0.0f,0.0f,0.25f};
            auto drawOnce=[&](ID3D11Texture2D* depthIn,Stats& st) {
                dc->ClearRenderTargetView(rtv.Get(),clear);
                dc->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
                ID3D11RenderTargetView* t=rtv.Get();
                dc->OMSetRenderTargets(1,&t,dsv.Get());
                const D3D11_VIEWPORT vpt{0.0f,0.0f,static_cast<float>(kSize),static_cast<float>(kSize),0.0f,1.0f};
                dc->RSSetViewports(1,&vpt);
                return renderer.Draw(dc,depthIn,DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&b,1,&st);
            };
            // Refused (a depth of another size): nothing simulated.
            D3D11_TEXTURE2D_DESC tiny=z;tiny.Width=tiny.Height=32;
            ComPtr<ID3D11Texture2D> other;dev->CreateTexture2D(&tiny,nullptr,&other);
            Stats st{};
            CHECK(!drawOnce(other.Get(),st) && !st.simulated);
            CHECK(drawOnce(depth.Get(),st));
            if(st.refused)std::printf("refused: %s\n",st.refused);
            CHECK(st.simulated && st.gpuSlots==1 && !st.simRefused);
            dc->CopyResource(read.Get(),color.Get());
            D3D11_MAPPED_SUBRESOURCE m{};
            float centre=0.0f,corner=0.0f;
            if(SUCCEEDED(dc->Map(read.Get(),0,D3D11_MAP_READ,0,&m))) {
                auto half=[](std::uint16_t h){const int e=(h>>10)&31;const int fr=h&1023;
                    return e==0 ? std::ldexp(static_cast<float>(fr),-24) : std::ldexp(static_cast<float>(fr|1024),e-25);};
                const auto* row=reinterpret_cast<const std::uint16_t*>(static_cast<const unsigned char*>(m.pData)+(kSize/2)*m.RowPitch);
                centre=half(row[(kSize/2)*4]);
                corner=half(reinterpret_cast<const std::uint16_t*>(m.pData)[0]);
                dc->Unmap(read.Get(),0);
            }
            std::printf("renderer: centre %.3f corner %.3f\n",static_cast<double>(centre),static_cast<double>(corner));
            CHECK(centre>0.02f && corner==0.0f);
        };
        checkRenderer(device.Get(),context.Get());
        ComPtr<ID3D11Device> replacement;
        ComPtr<ID3D11DeviceContext> replacementContext;
        CHECK(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                                          &replacement,nullptr,&replacementContext)));
        if(replacement && replacementContext)checkRenderer(replacement.Get(),replacementContext.Get());
        renderer.Reset();
        checkRenderer(device.Get(),context.Get());
    }
    // 5. The aerial perspective and the heat haze through the Renderer (no batch): over a striped scene, the haze
    // brightens the far scene and barely the near; the heat bends the stripes round its capsule, nowhere else, and not
    // where the scene stands in front of it.
    {
        constexpr UINT kSize=384;
        ComPtr<ID3D11Texture2D> color,depth,read;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=kSize;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
        d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET;
        CHECK(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&color)) && SUCCEEDED(device->CreateRenderTargetView(color.Get(),nullptr,&rtv)));
        D3D11_TEXTURE2D_DESC r=d;r.Usage=D3D11_USAGE_STAGING;r.BindFlags=0;r.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        CHECK(SUCCEEDED(device->CreateTexture2D(&r,nullptr,&read)));
        D3D11_TEXTURE2D_DESC z=d;z.Format=DXGI_FORMAT_R24G8_TYPELESS;z.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        CHECK(SUCCEEDED(device->CreateTexture2D(&z,nullptr,&depth)));
        D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        CHECK(SUCCEEDED(device->CreateDepthStencilView(depth.Get(),&v,&dsv)));
        // vertical stripes 2 px wide: red 0 / 1
        std::vector<float> stripes(static_cast<std::size_t>(kSize)*kSize*4,0.0f);
        for(UINT y=0;y<kSize;++y)for(UINT x=0;x<kSize;++x){float* p=&stripes[(static_cast<std::size_t>(y)*kSize+x)*4];p[0]=(x/2)%2 ? 1.0f : 0.0f;p[3]=1.0f;}
        Renderer renderer;
        constexpr float kNear=0.5f,kFar=1000.0f;
        ViewParams vp{};
        Identity(vp.view);Perspective(vp.proj,kNear,kFar);
        // the hardware depth of a scene `at` m ahead (z = -at under this projection)
        auto depthOf=[&](float at){const float zv=-at;return (zv*vp.proj[10]+vp.proj[14])/(zv*vp.proj[11]+vp.proj[15]);};
        std::vector<float> pixels(stripes.size());
        D3D11_VIEWPORT vpt{0.0f,0.0f,static_cast<float>(kSize),static_cast<float>(kSize),0.0f,1.0f};
        auto drawOnce=[&](float sceneAt,Stats& st) {
            context->UpdateSubresource(color.Get(),0,nullptr,stripes.data(),kSize*16,0);
            context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,sceneAt>0.0f ? depthOf(sceneAt) : 1.0f,0);
            ID3D11RenderTargetView* t=rtv.Get();
            context->OMSetRenderTargets(1,&t,dsv.Get());
            context->RSSetViewports(1,&vpt);
            const bool ok=renderer.Draw(context.Get(),depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,nullptr,0,&st);
            context->CopyResource(read.Get(),color.Get());
            D3D11_MAPPED_SUBRESOURCE m{};
            if(SUCCEEDED(context->Map(read.Get(),0,D3D11_MAP_READ,0,&m))) {
                for(UINT y=0;y<kSize;++y)std::memcpy(&pixels[static_cast<std::size_t>(y)*kSize*4],static_cast<const unsigned char*>(m.pData)+y*m.RowPitch,kSize*16);
                context->Unmap(read.Get(),0);
            }
            return ok;
        };
        auto px=[&](UINT x,UINT y,int c){return pixels[(static_cast<std::size_t>(y)*kSize+x)*4+static_cast<std::size_t>(c)];};
        // haze: a dark stripe's pixel at the centre, the scene far (the sky) and near
        vp.haze[0]=0.004f;vp.haze[1]=1.0f/700.0f;vp.haze[2]=-10.0f;vp.haze[3]=8000.0f;
        vp.hazeColor[0]=vp.hazeColor[1]=vp.hazeColor[2]=1.0f;
        Stats st{};
        CHECK(drawOnce(0.0f,st));
        const float farGreen=px(192,192,1);
        CHECK(drawOnce(5.0f,st));
        const float nearGreen=px(192,192,1);
        std::printf("haze: green far %.3f near %.4f\n",static_cast<double>(farGreen),static_cast<double>(nearGreen));
        CHECK(farGreen>0.2f && nearGreen<farGreen*0.1f && nearGreen>0.0f);
        // split screen: a viewport on the right half sees at its own centre what the whole target saw at its centre
        // (the haze's NDC is the viewport's; the whole target's would put that pixel half way to the right edge)
        vpt.TopLeftX=static_cast<float>(kSize/2);vpt.Width=static_cast<float>(kSize/2);
        CHECK(drawOnce(0.0f,st));
        const float splitGreen=px(kSize/2+kSize/4,192,1);
        std::printf("haze split: centre %.4f (whole %.4f)\n",static_cast<double>(splitGreen),static_cast<double>(farGreen));
        CHECK(std::fabs(splitGreen-farGreen)<farGreen*0.01f && px(8,192,1)==0.0f);
        vpt.TopLeftX=0.0f;vpt.Width=static_cast<float>(kSize);
        vp.haze[3]=0.0f;
        // heat: a 4 m tall, 1.5 m wide column 15 m ahead
        heat::Prim h{};
        h.a[0]=0.0f;h.a[1]=-2.0f;h.a[2]=-15.0f;h.a[3]=1.5f;
        h.b[0]=0.0f;h.b[1]=2.0f;h.b[2]=-15.0f;h.b[3]=1.4f;
        vp.heat=&h;vp.heatCount=1;vp.clock=1.3f;
        auto changed=[&](UINT x0,UINT x1,UINT y0,UINT y1){int n=0;
            for(UINT y=y0;y<y1;++y)for(UINT x=x0;x<x1;++x)n+=px(x,y,0)!=stripes[(static_cast<std::size_t>(y)*kSize+x)*4] ? 1 : 0;return n;};
        CHECK(drawOnce(0.0f,st));
        const int inside=changed(176,208,120,264),outside=changed(0,80,0,kSize)+changed(304,kSize,0,kSize);
        std::printf("heat: %d pixels bent at the column, %d elsewhere (drawn %d)\n",inside,outside,st.heatDrawn);
        CHECK(st.heatDrawn==1 && inside>50 && outside==0);
        CHECK(drawOnce(5.0f,st));   // a wall 5 m ahead: the column behind it
        const int hidden=changed(0,kSize,0,kSize);
        std::printf("heat behind a wall: %d pixels bent\n",hidden);
        CHECK(hidden==0);
        // behind the camera: culled, not a full screen; round the camera: the full screen
        h.a[2]=h.b[2]=15.0f;
        CHECK(drawOnce(0.0f,st));
        const int behind=changed(0,kSize,0,kSize);
        std::printf("heat behind the camera: drawn %d, %d pixels bent\n",st.heatDrawn,behind);
        CHECK(st.heatDrawn==0 && behind==0);
        h.a[2]=h.b[2]=-0.5f;
        CHECK(drawOnce(0.0f,st));
        const int round=changed(0,kSize,0,kSize);
        std::printf("heat round the camera: drawn %d, %d pixels bent\n",st.heatDrawn,round);
        CHECK(st.heatDrawn==1 && round>1000);
        // split screen: the column ahead in a left-half viewport bends only the left half
        h.a[2]=h.b[2]=-15.0f;
        vpt.Width=static_cast<float>(kSize/2);
        CHECK(drawOnce(0.0f,st));
        const int left=changed(0,kSize/2,0,kSize),right=changed(kSize/2,kSize,0,kSize);
        std::printf("heat split: %d bent in the view, %d past it\n",left,right);
        CHECK(left>20 && right==0);
        vpt.Width=static_cast<float>(kSize);
    }
    // 5b. The guns' blast rings and hot puffs (gpufx_shot.h) at 1080p, 60 degrees tall, 25 m ahead, over a scene whose
    // colour is its own pixel's place: what a pixel shows minus where it is, is the bend in pixels.
    {
        constexpr UINT kW=1920,kH=1080;
        ComPtr<ID3D11Texture2D> color,depth,read;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
        D3D11_TEXTURE2D_DESC d{};d.Width=kW;d.Height=kH;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
        d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET;
        CHECK(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&color)) && SUCCEEDED(device->CreateRenderTargetView(color.Get(),nullptr,&rtv)));
        D3D11_TEXTURE2D_DESC r=d;r.Usage=D3D11_USAGE_STAGING;r.BindFlags=0;r.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        CHECK(SUCCEEDED(device->CreateTexture2D(&r,nullptr,&read)));
        D3D11_TEXTURE2D_DESC z=d;z.Format=DXGI_FORMAT_R24G8_TYPELESS;z.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        CHECK(SUCCEEDED(device->CreateTexture2D(&z,nullptr,&depth)));
        D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        CHECK(SUCCEEDED(device->CreateDepthStencilView(depth.Get(),&v,&dsv)));
        std::vector<float> place(static_cast<std::size_t>(kW)*kH*4,1.0f);
        for(UINT y=0;y<kH;++y)for(UINT x=0;x<kW;++x){float* p=&place[(static_cast<std::size_t>(y)*kW+x)*4];p[0]=static_cast<float>(x);p[1]=static_cast<float>(y);}
        Renderer renderer;
        ViewParams vp{};
        Identity(vp.view);Perspective(vp.proj,0.5f,1000.0f);
        vp.proj[5]=1.7320508f;vp.proj[0]=vp.proj[5]*9.0f/16.0f;
        D3D11_VIEWPORT vpt{0.0f,0.0f,static_cast<float>(kW),static_cast<float>(kH),0.0f,1.0f};
        struct Bent { float most=0.0f;int pixels=0,outside=0,drawn=0;float leftmost=1e9f; };
        // The largest bend, how many pixels over half a pixel, and those of them right of `edge`.
        auto draw=[&](const shot::Prim* prims,int count,float wall,UINT edge) {
            Bent b{};Stats st{};
            vp.shock=prims;vp.shockCount=count;vp.clock=1.3f;
            context->UpdateSubresource(color.Get(),0,nullptr,place.data(),kW*16,0);
            const float zv=-wall;
            context->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,wall>0.0f ? (zv*vp.proj[10]+vp.proj[14])/(zv*vp.proj[11]) : 1.0f,0);
            ID3D11RenderTargetView* t=rtv.Get();
            context->OMSetRenderTargets(1,&t,dsv.Get());
            context->RSSetViewports(1,&vpt);
            CHECK(renderer.Draw(context.Get(),depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,nullptr,0,&st));
            context->CopyResource(read.Get(),color.Get());
            D3D11_MAPPED_SUBRESOURCE m{};
            if(SUCCEEDED(context->Map(read.Get(),0,D3D11_MAP_READ,0,&m))) {
                for(UINT y=0;y<kH;++y) {
                    const float* row=reinterpret_cast<const float*>(static_cast<const unsigned char*>(m.pData)+static_cast<std::size_t>(y)*m.RowPitch);
                    for(UINT x=0;x<kW;++x) {
                        const float dx=row[x*4]-static_cast<float>(x),dy=row[x*4+1]-static_cast<float>(y),l=std::sqrt(dx*dx+dy*dy);
                        b.most=(std::max)(b.most,l);
                        if(l>0.0f)b.leftmost=(std::min)(b.leftmost,row[x*4]);
                        if(l>0.5f){++b.pixels;b.outside+=x>=edge ? 1 : 0;}
                    }
                }
                context->Unmap(read.Get(),0);
            }
            b.drawn=st.shockDrawn;
            return b;
        };
        const float eye[3]{},dir[3]{1.0f,0.0f,0.0f},muzzle[3]{0.0f,0.0f,-25.0f};
        shot::Prim prims[shot::kMostPrims];
        const float calibres[4]{31.4f,35.2f,115.0f,120.0f};
        float peak[4]{},before=0.0f;
        for(int c=0;c<4;++c) {
            shot::Table table;
            CHECK(table.Fire(muzzle,dir,calibres[c],1.0f,1000));
            for(std::uint64_t ms=0;ms<=160;ms+=20)peak[c]=(std::max)(peak[c],draw(prims,table.Build(eye,1000+ms,prims,shot::kMostPrims),0.0f,kW).most);
            const float left=draw(prims,table.Build(eye,1250,prims,shot::kMostPrims),0.0f,kW).most;
            shot::Table burst;
            for(int k=0;k<20;++k)burst.Fire(muzzle,dir,calibres[c],1.0f,1000+static_cast<std::uint64_t>(k)*100);
            const float hot=draw(prims,burst.Build(eye,2900+200,prims,shot::kMostPrims),0.0f,kW).most;
            std::printf("shot %.1f mm at 25 m, 1080p: ring %.1f px at most, %.1f px 0.25 s on, %.1f px after 20 shots\n",static_cast<double>(calibres[c]),
                        static_cast<double>(peak[c]),static_cast<double>(left),static_cast<double>(hot));
            CHECK(peak[c]>before && left<peak[c]*0.4f && left>0.5f && hot>left && hot<peak[c]);
            before=peak[c];
        }
        CHECK(peak[1]>=6.0f && peak[1]<=10.0f && peak[3]>=15.0f && peak[3]<=25.0f);
        shot::Table table;
        table.Fire(muzzle,dir,115.0f,1.0f,1000);
        int n=table.Build(eye,1040,prims,shot::kMostPrims);
        CHECK(n==2);
        const Bent open=draw(prims,n,0.0f,kW),wall=draw(prims,n,10.0f,kW),behindWall=draw(prims,n,60.0f,kW);
        std::printf("shot 115 mm at 40 ms: %d pixels bent, %d behind a wall at 10 m, %d before one at 60 m\n",open.pixels,wall.pixels,behindWall.pixels);
        CHECK(open.drawn==2 && open.pixels>5000 && wall.pixels==0 && behindWall.pixels==open.pixels);
        // split screen: the right half's viewport bends only its own pixels and reads only them
        vpt.TopLeftX=static_cast<float>(kW/2);vpt.Width=static_cast<float>(kW/2);
        const Bent half=draw(prims,n,0.0f,kW/2);
        CHECK(half.pixels>1000 && half.outside==half.pixels && half.leftmost>=static_cast<float>(kW/2));
        vpt.TopLeftX=0.0f;vpt.Width=static_cast<float>(kW);
        // behind the camera: culled; the muzzle in the gunner's face: the whole screen, no more than 4.5% of its height
        const float back[3]{0.0f,0.0f,25.0f},face[3]{0.3f,-0.2f,-1.5f};
        table.Clear();table.Fire(back,dir,115.0f,1.0f,1000);
        CHECK(draw(prims,table.Build(eye,1040,prims,shot::kMostPrims),0.0f,kW).drawn==0);
        table.Clear();table.Fire(face,dir,115.0f,1.0f,1000);
        const Bent close=draw(prims,table.Build(eye,1040,prims,shot::kMostPrims),0.0f,kW);
        std::printf("shot 115 mm in the face: %.1f px at most, %d pixels\n",static_cast<double>(close.most),close.pixels);
        CHECK(close.drawn==2 && close.most<=1080.0f*0.045f+0.6f && close.pixels>100000);
        // more than a view draws: the nearest kMostSeen
        table.Clear();
        for(int k=0;k<shot::kMostRings;++k){const float at[3]{static_cast<float>(k%8)*4.0f-14.0f,static_cast<float>(k/8)*4.0f-6.0f,-40.0f};table.Fire(at,dir,35.0f,1.0f,1000);}
        n=table.Build(eye,1040,prims,shot::kMostPrims);
        CHECK(n>shot::kMostSeen && draw(prims,n,0.0f,kW).drawn==shot::kMostSeen);
    }
    // 6. NaN on the GPU: sources not finite past the gatherers (a NaN bound, a NaN end, an infinite blast) move no
    // particle to NaN, and NaN puffs (written straight into slots) cover nothing: the fill budget's cap holds.
    {
        ComputeSim nsim;
        CHECK(nsim.Init(device.Get(),compile));
        auto npool=std::make_unique<SlotPool<kSlots>>();
        const int puff=npool->Register(Smoke(0.6f,0.0f,1.0f,0.0f,0.0f,0.0f));
        Rng r3{0xA11CEu};
        for(int i=0;i<1500;++i) {
            const float p[3]{r3.Range(-20.0f,20.0f),r3.Range(-5.0f,10.0f),r3.Range(-60.0f,-10.0f)},zero[3]{};
            npool->Spawn(puff,p,zero,r3);
        }
        const float a[3]{0.0f,0.0f,-30.0f},b[3]{6.0f,0.0f,-30.0f},v[3]{40.0f,0.0f,0.0f};
        // (the blast born just before the puffs: it acts on them)
        Disturber raw[6]{MakeCapsule(a,b,4.0f,v),MakeCapsule(a,b,4.0f,v),MakeCapsule(a,b,4.0f,v),MakeBlast(a,20.0f,-0.01f),
                         MakeCapsule(a,b,4.0f,v),MakeCapsule(a,b,4.0f,v)};
        const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
        raw[0].center[0]=nan;raw[1].reach=nan;raw[2].a[1]=nan;raw[3].strength=inf;raw[4].vel[0]=nan;raw[5].vel[0]=inf;
        std::vector<SpawnRecord> recs;
        auto frame=[&](const std::vector<SpawnRecord>& extra,int highWater) {
            npool->Advance(1.0f/30.0f);
            recs.clear();bool cleared=false;
            npool->TakeRecords(recs,cleared);
            recs.insert(recs.end(),extra.begin(),extra.end());
            SimFrame f{};
            f.descs=npool->GpuDescs();f.descCount=npool->DescCount();f.descVersion=npool->DescVersion();
            f.records=recs.data();f.recordCount=static_cast<int>(recs.size());f.clear=cleared;
            f.disturbers=raw;f.disturberCount=6;f.now=npool->Now();f.highWater=(std::max)(highWater,npool->HighWater());
            return nsim.Simulate(context.Get(),f);
        };
        for(int k=0;k<20;++k)CHECK(frame({},0));
        std::vector<GpuParticle> slots;
        CHECK(nsim.ReadParticles(context.Get(),slots));
        int live=0,bad=0;
        for(int i=0;i<npool->HighWater() && !slots.empty();++i) {
            const GpuParticle& q=slots[static_cast<std::size_t>(i)];
            if(q.desc==kNoDesc)continue;
            ++live;
            for(int c=0;c<3;++c)if(!std::isfinite(q.pos[c]) || !std::isfinite(q.vel[c]))++bad;
            if(!std::isfinite(q.stir))++bad;
        }
        std::printf("NaN sources: %d live, %d values not finite\n",live,bad);
        CHECK(live==1500 && bad==0);
        std::vector<Instance> before,after;
        CHECK(nsim.Prepare(context.Get(),view,proj,true,2.0f) && nsim.ReadDrawn(context.Get(),before));
        // 400 NaN puffs past the pool's slots (as a NaN that reached a slot would be)
        std::vector<SpawnRecord> poison;
        const int hw=npool->HighWater();
        for(int i=0;i<400;++i) {
            SpawnRecord r{};
            r.p=slots[0];r.p.pos[0]=nan;r.p.serial=0x40000000u+static_cast<std::uint32_t>(i);
            r.slot=static_cast<std::uint32_t>(hw+i);r.op=kRecordWrite;
            poison.push_back(r);
        }
        CHECK(frame(poison,hw+400));
        CHECK(nsim.Prepare(context.Get(),view,proj,true,2.0f) && nsim.ReadDrawn(context.Get(),after));
        int drawnBad=0;
        for(const Instance& o:after)for(int c=0;c<3;++c)if(!std::isfinite(o.pos[c]))++drawnBad;
        std::printf("NaN puffs: %zu drawn before, %zu after (%d not finite)\n",before.size(),after.size(),drawnBad);
        CHECK(!before.empty() && after.size()*10>=before.size()*8 && drawnBad==0);
        // Another device: built again on it (its first frame empties the slots), not the first device's answer.
        ComPtr<ID3D11Device> device2;ComPtr<ID3D11DeviceContext> context2;
        if(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device2,nullptr,&context2))) {
            CHECK(nsim.Init(device2.Get(),compile) && nsim.Ready() && nsim.HighWater()==0);
            recs.clear();
            SimFrame f{};
            f.descs=npool->GpuDescs();f.descCount=npool->DescCount();f.descVersion=npool->DescVersion();
            f.now=npool->Now()+0.1f;f.highWater=npool->HighWater();
            CHECK(nsim.Simulate(context2.Get(),f) && nsim.HighWater()==npool->HighWater());
            CHECK(nsim.Init(device2.Get(),compile));   // the same device: answered, not rebuilt
            CHECK(nsim.HighWater()==npool->HighWater());
        }
    }
    // Equal depth is broken by slot, even across a 1024-key boundary. Reuse the buffers
    // from dense to sparse to check the padded keys never reintroduce an old instance.
    {
        auto bank=std::make_unique<SlotPool<kGpuParticles>>();
        const int kind=bank->Register(Desc{});
        Rng random{142u};
        float eye[16],projection[16];
        Identity(eye);Perspective(projection,0.5f,2000.0f);
        for(int n:{kGpuParticles,1025,1024,640,1}) {
            bank->Clear();
            for(int i=0;i<n;++i) {
                const float pos[]{static_cast<float>(i)/65536.0f,0.0f,-20.0f-static_cast<float>((i*733)%59)},still[3]{};
                CHECK(bank->Spawn(kind,pos,still,random)==i);
            }
            bank->Advance(0.05f);
            SimFrame input{};
            records.clear();bank->TakeRecords(records,input.clear);
            input.descs=bank->GpuDescs();input.descCount=bank->DescCount();input.descVersion=bank->DescVersion();
            input.records=records.data();input.recordCount=static_cast<int>(records.size());
            input.now=bank->Now();input.highWater=bank->HighWater();
            CHECK(sim.Simulate(context.Get(),input));
            CHECK(sim.Prepare(context.Get(),eye,projection,true,0.0f) && sim.ReadDrawn(context.Get(),drawn));
            CHECK(static_cast<int>(drawn.size())==n);
            bool stable=true;
            for(std::size_t i=1;i<drawn.size();++i) {
                const auto& a=drawn[i-1];const auto& b=drawn[i];
                if(a.pos[2]>b.pos[2] || (a.pos[2]==b.pos[2] && a.pos[0]>=b.pos[0]))stable=false;
            }
            CHECK(stable);
        }
    }
    {
        // Same mass, radius, age and turbulent spread as the CPU reference.
        // Treat depth discontinuities as sorting concerns, not opacity.
        auto bank=std::make_unique<SlotPool<1024>>();
        const LayerDescs layers=RegisterLayers(*bank);
        CHECK(layers.Ready());
        const int kinds[]={layers.gas,layers.muzzleSmoke,layers.gunDust};
        Rng r{41};
        const float zero[3]{};
        for(int k=0;k<3;++k) {
            const float pos[3]={0.f,0.f,-50.f+float(k)*10.f};
            bank->Spawn(kinds[k],pos,zero,r);
        }
        std::vector<SpawnRecord> mass;
        SimFrame f{};bank->TakeRecords(mass,f.clear);
        CHECK(mass.size()==3);
        f.clear=true;f.highWater=3;f.recordCount=3;f.records=mass.data();
        f.descs=bank->GpuDescs();f.descCount=bank->DescCount();f.descVersion=bank->DescVersion()+205;
        for(auto& rec:mass)rec.p.born=-.08f;
        Identity(view);Perspective(proj,.5f,2000.f);
        for(int i=0;i<3;++i) {
            for(auto& rec:mass)rec.p.stir=.5f*float(i);
            CHECK(sim.Simulate(context.Get(),f) && sim.Prepare(context.Get(),view,proj,true,0));
            std::vector<Instance> output;
            CHECK(sim.ReadDrawn(context.Get(),output) && output.size()==3);
            if(output.size()==3 && mass.size()==3)for(int k=0;k<3;++k) {
                Instance expected{};
                CHECK(BuildInstance(mass[k].p,f.descs[kinds[k]],f.now,kFlipFrames,expected));
                CHECK(std::fabs(output[k].color[3]-expected.color[3])<.0001f);
                CHECK(std::fabs(output[k].size-expected.size)<.0001f);
            }
        }
    }
    {
        // One cloud in material coordinates. A new view must see exactly
        // the current drift (not one step per viewport) after a rebase.
        auto bank=std::make_unique<SlotPool<1024>>();
        const int id=bank->Register(world::CloudDesc());
        const float point[3]{2,0,-600},zero[3]{};
        Rng r{73};
        bank->Spawn(id,point,zero,r,1.f);
        std::vector<SpawnRecord> recs;
        SimFrame f{};bank->TakeRecords(recs,f.clear);
        f.records=recs.data();f.recordCount=static_cast<int>(recs.size());f.clear=true;f.highWater=1;
        f.descs=bank->GpuDescs();f.descCount=bank->DescCount();f.descVersion=bank->DescVersion()+100;
        f.wind[0]=4;f.now=7;f.sky={100,22};
        Identity(view);Perspective(proj,.5f,2000.f);
        for(int tick=0;tick<3;++tick) {
            CHECK(sim.Simulate(context.Get(),f) && sim.Prepare(context.Get(),view,proj,true,0));
            std::vector<Instance> cloudDraw;
            CHECK(sim.ReadDrawn(context.Get(),cloudDraw) && cloudDraw.size()==1);
            if(cloudDraw.size()==1) {
                const auto* at=cloudDraw[0].pos;
                CHECK(std::fabs(at[0]-(2+f.moved[0]+f.sky.x))<.001f);
                CHECK(std::fabs(at[2]-(-600+f.moved[2]+f.sky.z))<.001f);
            }
            CHECK(sim.ReadParticles(context.Get(),got));
            if(!got.empty())CHECK(std::fabs(got[0].home[0]-(2+f.moved[0]))<.001f);
            f.clear=false;f.recordCount=0;
            if(tick==0){f.sky={158,-30};f.moved[0]=-192;f.moved[2]=120;f.now+=1;}
        }
    }
    {
        // A cold passive puff rises only with the air; an out-of-grid control stays put.
        ComputeSim flow;
        CHECK(flow.Init(device.Get(),compile));
        auto local=std::make_unique<SlotPool<1024>>();
        const int id=local->Register(Smoke(.95f,0.f,0.f,0.f,0.f,0.f));
        Rng seed{23u};
        const float zero[3]{},outside[3]{40,0,0};
        local->Spawn(id,zero,zero,seed,1.f);local->Spawn(id,outside,zero,seed,1.f);
        SimFrame f{};std::vector<SpawnRecord> recs;
        local->TakeRecords(recs,f.clear);f.records=recs.data();f.recordCount=2;f.highWater=2;
        f.descs=local->GpuDescs();f.descCount=local->DescCount();f.descVersion=local->DescVersion();
        f.sources.Add(zero,3.f,1.f,1.f);
        for(int i=1;i<=20;++i) {
            f.now=.05f*i;CHECK(flow.Simulate(context.Get(),f));
            f.clear=false;f.recordCount=0;f.sources.Advance(.05f);
        }
        CHECK(flow.ReadParticles(context.Get(),got));
        if(got.size()>=2) {
            std::printf("thermal flow: passive puff rise %.5f m, control %.5f m\n",double(got[0].pos[1]),double(got[1].pos[1]));
            CHECK(got[0].pos[1]>.005f && got[1].pos[1]==0.f);
        }
    }
    {
        using namespace boundary;
        // An occupied closed room. Every direction is covered in a
        // deterministic cycle with no more than 16 static rays in a tick.
        Survey room;Mask mask{};std::vector<rays::Triangle> mesh;
        const float eye[]{0.f,0.f,0.f},wind[]{-3.f,0.f,0.f};
        unsigned count=0;
        auto cast=[&](const float* a,const float* b,float* hit,float* normal) noexcept {
            ++count;
            for(int k=0;k<3;++k){hit[k]=a[k];normal[k]=0;}
            if(b[0]>a[0]){hit[0]=3;normal[0]=-1;return true;}
            if(b[1]>a[1]){hit[1]=4;normal[1]=-1;return true;}
            return false;
        };
        for(int i=0;i<64;++i)room.SampleRays(eye,i/60.f,16,cast);
        auto weather=room.Build(eye,1.1f,wind,mask,&mesh);
        CHECK(count==1024 && weather.roof>.99f && weather.windBreak>.5f);
        CHECK(mask.count>400 && mesh.size()>500);
        const float wall[]={3,0,0};CHECK(mask.Contains(wall) && !mask.Contains(eye));
        const float shifted[]{256,0,-256};
        room.MoveOrigin(shifted);
        room.Build(shifted,1.2f,wind,mask,&mesh);
        const float movedWall[]={259,0,-256};
        CHECK(mask.Contains(movedWall) && !mask.Contains(wall));
        room.Invalidate(shifted,48.f);room.Build(shifted,1.3f,wind,mask,&mesh);
        CHECK(!mask.count && mesh.empty());
        // Two listeners, identical particle trajectories. A wall only
        // in viewport 0 must not block the other player's trajectory.
        ComputeSim flow;CHECK(flow.Init(device.Get(),compile));
        auto local=std::make_unique<SlotPool<1024>>();
        const int id=local->Register(Smoke(0.f,0.f,0.f,0.f,0.f,0.f));
        Rng rng2{84u};const float outside[]{100,0,0},push[]{12,0,0};
        local->Spawn(id,eye,push,rng2,1.f);local->Spawn(id,outside,push,rng2,1.f);
        SimFrame f{};std::vector<SpawnRecord> recs;
        local->TakeRecords(recs,f.clear);f.records=recs.data();f.recordCount=2;f.highWater=2;
        f.descs=local->GpuDescs();f.descCount=local->DescCount();f.descVersion=local->DescVersion();
        f.sources.Add(outside,3.f,1.f,2.f);
        f.fields=2;
        for(int i=0;i<2;++i){f.walls[i].base[0]=float(i*100-16);f.walls[i].base[1]=-6;f.walls[i].base[2]=-16;}
        for(int z=0;z<32;++z)for(int y=0;y<16;++y)f.walls[0].Mark(18,y,z);
        for(int i=1;i<=8;++i) {
            f.now=.05f*i;CHECK(flow.Simulate(context.Get(),f));f.clear=false;f.recordCount=0;
        }
        CHECK(flow.ReadParticles(context.Get(),got));
        CHECK(flow.Simulate(context.Get(),f));
        CHECK(got.size()>=2 && got[0].pos[0]<1.51f && got[1].pos[0]>104.f);
        const auto& probe=flow.Reading();
        std::printf("two listeners: %.3f / %.3f m, heat %.2f / %.2f K\n",
            double(got[0].pos[0]),double(got[1].pos[0]-100),double(probe.rows[0].sample[3]),double(probe.rows[1].sample[3]));
        CHECK(probe.count==2 && probe.rows[0].sample[3]==0 && probe.rows[1].sample[3]>.1f);

        // Two isolated, near-uniform air parcels, so the pressure projection
        // does not mask their initial acceleration. The same perturbation
        // at 11 km and at sea level must produce different buoyancy.
        for(const float sign:{1.f,-1.f}) {
            SimFrame column{};
            column.fields=2;column.now=.05f;column.clear=true;
            for(unsigned i=0;i<2;++i) {
                const float y=i ? 11000.f : 0.f;
                const float point[]{0,y,0};
                auto& grid=column.walls[i];
                grid.base[0]=grid.base[2]=-16.f;grid.base[1]=y-7.f;
                column.sources.Add(point,4000.f,1.f,1.f);
                // Inject a signed thermal anomaly directly for the cooling
                // case. The normal muzzle and fire collectors only add heat.
                column.sources.spots[i].power=sign;
            }
            CHECK(flow.Simulate(context.Get(),column));
            CHECK(flow.ReadParticles(context.Get(),got)); // finish the queued wind copy
            column.clear=false;
            CHECK(flow.Simulate(context.Get(),column));
            const auto& readings=flow.Reading();
            CHECK(readings.count==2);
            for(unsigned i=0;i<2;++i) {
                const auto& row=readings.rows[i];
                const auto layer=crew::atmo::LayerAt(i ? 11000.f : 0.f);
                const float target=.05f*layer.Buoyancy(5.f*sign);
                CHECK(std::fabs(row.sample[3]-5.f*sign)<.0001f);
                CHECK(std::fabs(row.sample[1]-target)<.00002f);
            }
            std::printf("flow dT=%+.0f K sea=%.6f 11km=%.6f m/s\n",
                double(5*sign),double(readings.rows[0].sample[1]),double(readings.rows[1].sample[1]));
            CHECK(sign*readings.rows[1].sample[1]>sign*readings.rows[0].sample[1]);
        }
    }
    WorldWind(device.Get(),context.Get(),compile);
    SplitWind(device.Get(),context.Get(),compile);
    // Drop the caller's compiler before the simulation. A retained
    // compiler-owned blob would call a released vtable on Reset.
    FreeLibrary(compiler);
    sim.Reset();
    CHECK(!sim.Ready());
    if(failures){std::printf("gpufx_compute: %d failure(s)\n",failures);return 1;}
    std::printf("gpufx_compute: ok\n");
    return 0;
}
