// The world's clouds (src/gpufx/gpufx_world.h), offline: the map presets, the deterministic cloud field behind
// GpuFxCloudCover, and the streaming of the cells around a moving eye into a SlotPool (budgets, nearest first, the
// far band sparser, cells out of reach faded, the valley fog in the hollows only, the same puffs streamed back in).

#include "gpufx/gpufx_gpusim.h"
#include "gpufx/gpufx_heat.h"
#include "gpufx/gpufx_world.h"
#include "support_arrival_logic.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

using namespace crew::gpufx;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

namespace {

using Pool=SlotPool<kGpuParticles>;
using Stream=world::Streamer<Pool>;

// A plain with a 40 m deep bowl 300 m across centred at (1000, 0).
bool Ground(float x,float z,float& y) noexcept {
    const float dx=x-1000.0f,r=std::sqrt(dx*dx+z*z);
    y=r<300.0f ? -40.0f*(1.0f-r/300.0f) : 0.0f;
    return true;
}

// The puffs written to the GPU by the records since the last call (the kill records count as fades).
int Writes(Pool& pool,int& kills,std::vector<SpawnRecord>& scratch) {
    scratch.clear();
    bool cleared=false;
    pool.TakeRecords(scratch,cleared);
    int w=0;kills=0;
    for(const SpawnRecord& r:scratch) {
        if(r.op==kRecordWrite)++w;
        else if(r.op==kRecordKill)++kills;
    }
    return w;
}

void Presets() {
    const auto still=world::Breeze(world::PresetFor("IG_CAVE503"),2.f);
    CHECK(still.x==0 && still.z==0);
    const auto early=world::Breeze(world::kGeneric,1.f),late=world::Breeze(world::kGeneric,10.f);
    CHECK(early.x!=late.x && early.z!=late.z);
    CHECK(&world::PresetFor("IG_HEIGEN601")==&world::PresetFor("IG_HEIGEN507"));
    CHECK(world::PresetFor("IG_HEIGEN601").map!=nullptr);
    CHECK(world::PresetFor("IG_CAVE503").cloudCover==0.0f && world::PresetFor("IG_CAVE503").haze==0.0f);
    CHECK(&world::PresetFor("SOMETHING_NEW")==&world::kGeneric);
    CHECK(&world::PresetFor("")==&world::kGeneric && &world::PresetFor(nullptr)==&world::kGeneric);
    CHECK(world::PresetFor("NW_HENDEN_WINTER").cloudBase<world::PresetFor("NW_HENDEN").cloudBase);   // its own row
}

void CloudField() {
    const world::Preset& p=world::kGeneric;
    world::Scales s{};
    // the field is deterministic and covers about the preset's fraction of the sky
    int in=0,total=0;
    for(int i=0;i<200;++i)
        for(int j=0;j<200;++j) {
            const float pos[3]{static_cast<float>(i)*37.0f,p.cloudBase+30.0f,static_cast<float>(j)*37.0f};
            const bool c=world::CloudCover(p,s,pos);
            CHECK(c==world::CloudCover(p,s,pos));
            in+=c ? 1 : 0;++total;
        }
    const float frac=static_cast<float>(in)/static_cast<float>(total);
    std::printf("cloud cover at the base: %.3f (preset %.2f)\n",frac,p.cloudCover);
    CHECK(frac>p.cloudCover*0.4f && frac<p.cloudCover*1.6f);
    // nothing below the base or far above the layer; none with the cloud scale 0
    s.cloud=0.0f;
    int none=0;
    for(int i=0;i<100;++i) {
        const float pos[3]{static_cast<float>(i)*91.0f,p.cloudBase+30.0f,0.0f};
        none+=world::CloudCover(p,s,pos) ? 1 : 0;
    }
    CHECK(none==0);
    s.cloud=1.0f;
    for(int i=0;i<100;++i) {
        const float low[3]{static_cast<float>(i)*91.0f,p.cloudBase-5.0f,0.0f},high[3]{low[0],p.cloudBase+p.cloudThick+5.0f,0.0f};
        CHECK(!world::CloudCover(p,s,low) && !world::CloudCover(p,s,high));
    }
}

void CloudMotion() {
    const auto& p=world::PresetFor("AF_STEELTIDE");
    const auto v=world::MeanWind(p);
    const auto a=world::Drift(p,62.),b=world::Drift(p,68.);
    CHECK((b.x-a.x)*v.x+(b.z-a.z)*v.z>0);
    CHECK(world::Drift(world::PresetFor("IG_CAVE"),300.).x==0.f);
    CHECK(world::Drift(p,0.).x==0.f && world::Drift(p,0.).z==0.f);
    world::SkyFrame frame{};frame.travel=world::Drift(p,1200.);
    const float delta[3]{-4096.f,90.f,8192.f};
    frame.MoveOrigin(delta);
    const world::CloudQuery query{&p,frame,1.f},disabled{&p,frame,0.f},dense{&p,frame,3.f};
    int moved=0,visualOnly=0,highDrops=0,baseDrops=0;
    for(int i=-32;i<=32;++i)for(int j=-32;j<=32;++j) {
        const float at[3]{float(i*128),p.cloudBase+22.f,float(j*128)};
        const float advected[3]{at[0]+frame.travel.x+delta[0],at[1]+delta[1],at[2]+frame.travel.z+delta[2]};
        const bool cover=world::CloudCover(p,{},at);
        CHECK(world::CloudCover(p,{},advected,frame)==cover);
        world::SkyFrame fixed=frame;fixed.travel={};
        const float shifted[3]{at[0]+delta[0],at[1]+delta[1],at[2]+delta[2]};
        CHECK(world::CloudCover(p,{},shifted,fixed)==cover);
        CHECK(query.Cover(shifted,world::Query::support)==cover);
        CHECK(query.Cover(advected,world::Query::visual)==cover);
        CHECK(disabled.Cover(shifted,world::Query::support)==cover);
        CHECK(dense.Cover(shifted,world::Query::support)==cover);
        CHECK(!disabled.Cover(advected,world::Query::visual));
        if(dense.Cover(advected,world::Query::visual)!=cover)++visualOnly;
        // Both planning paths scan the same 450..800 m band. Even a
        // spectator with dense graphics must agree with a cloudless host.
        auto height=[&](const world::CloudQuery& clouds) {
            return crew::arrival::DropAltitude(delta[1],[&](float y) noexcept {
                const float probe[]{shifted[0],y,shifted[2]};
                return clouds.Cover(probe,world::Query::support);
            });
        };
        const float drop=height(query);
        CHECK(height(disabled)==drop && height(dense)==drop);
        if(drop>crew::arrival::kDropHeight)++highDrops;else ++baseDrops;
        auto departs=[&](const world::CloudQuery& clouds) {
            return crew::arrival::GoneNow(1000.f,1000.f,5000.f,clouds.Cover(shifted,world::Query::support),false);
        };
        CHECK(departs(query)==cover && departs(disabled)==cover && departs(dense)==cover);
        if(world::CloudCover(p,{},shifted,frame)!=cover)++moved;
    }
    CHECK(moved>100 && visualOnly>100 && highDrops>0 && baseDrops>0);
    const world::CloudQuery cave{&world::PresetFor("IG_CAVE503"),frame,3.f},empty{};
    CHECK(!cave.Cover(delta,world::Query::support) && !empty.Cover(delta,world::Query::support));
    CHECK(!query.Cover(nullptr,world::Query::support));
    std::printf("cloud choices: %d higher drops, %d base drops, %d visual differences\n",highDrops,baseDrops,visualOnly);
    const auto cloud=PackDesc(world::CloudDesc()),fog=PackDesc(world::FogDesc());
    auto puff=EmptyParticle();puff.desc=0;puff.born=0;puff.life=100.f;puff.size0=1.f;
    const float wind[3]{1.f,0.f,2.f};
    StepParticle(puff,cloud,wind,nullptr,0,0,1,frame.travel);
    Instance unit{};
    CHECK(BuildInstance(puff,cloud,1,1,unit,frame.travel));
    CHECK(unit.pos[0]==frame.travel.x && unit.pos[2]==frame.travel.z);
    CHECK(puff.pos[0]==puff.home[0] && puff.pos[2]==puff.home[2]);
    CHECK(BuildInstance(puff,fog,1,1,unit,frame.travel) && !unit.pos[0] && !unit.pos[2]);
    std::printf("moving cover: %d changed points, same material coordinate after origin shift\n",moved);
}

void Streaming() {
    auto pool=std::make_unique<Pool>();
    auto stream=std::make_unique<Stream>();
    Stream::Descs d{};d.cloud=pool->Register(world::CloudDesc());d.fog=pool->Register(world::FogDesc());
    CHECK(d.cloud>=0 && d.fog>=0);
    // the most clouds: full cover and the highest scales
    world::Preset p=world::kGeneric;
    p.cloudCover=1.0f;p.fog=1.0f;p.mist=1.0f;
    world::Scales s{};s.cloud=3.0f;s.fog=3.0f;
    std::vector<SpawnRecord> scratch;
    float eye[3]{0.0f,2.0f,0.0f};
    int kills=0;
    const int first=Writes(*pool,kills,scratch);
    CHECK(first==0);
    stream->Tick(*pool,d,p,s,eye,&Ground);
    const int tick1=Writes(*pool,kills,scratch);
    CHECK(tick1>0);
    CHECK(tick1<=2*Stream::kSpawnCells*world::kMostPerCell);   // a tick's cells at most
    for(int t=0;t<200;++t)stream->Tick(*pool,d,p,s,eye,&Ground);
    std::printf("filled: clouds %d fog %d (most %d / %d)\n",stream->Clouds(),stream->Fog(),world::kMostClouds,world::kMostFog);
    CHECK(stream->Clouds()>0 && stream->Clouds()<=world::kMostClouds);
    CHECK(stream->Fog()>0 && stream->Fog()<=world::kMostFog);
    CHECK(pool->Live()==stream->Clouds()+stream->Fog());
    Writes(*pool,kills,scratch);
    // settled: another tick writes nothing
    stream->Tick(*pool,d,p,s,eye,&Ground);
    CHECK(Writes(*pool,kills,scratch)==0 && kills==0);

    // Neither an origin move nor a camera riding with a high cloud
    // refreshes its cell handles. The fog follows the ground instead.
    {
        world::SkyFrame sky{};
        const float off[3]{12000.f,50.f,-3000.f};
        sky.MoveOrigin(off);
        const float moved[3]{eye[0]+off[0],eye[1]+off[1],eye[2]+off[2]};
        stream->Tick(*pool,d,p,s,moved,&Ground,sky);
        CHECK(Writes(*pool,kills,scratch)==0 && kills==0);
        const int clouds=stream->Clouds();
        sky.travel={8500.f,0.f};
        const float riding[3]{moved[0]+sky.travel.x,moved[1],moved[2]};
        stream->Tick(*pool,d,p,s,riding,&Ground,sky);
        Writes(*pool,kills,scratch);
        CHECK(stream->Clouds()==clouds && kills>0);
        for(const auto& r:scratch)if(r.op==kRecordWrite)CHECK(r.p.desc==static_cast<unsigned>(d.fog));
        auto fogOnly=s;fogOnly.cloud=0.f;
        stream->Tick(*pool,d,p,fogOnly,riding,&Ground,sky);
        Writes(*pool,kills,scratch);
        CHECK(stream->Clouds()==0 && kills==clouds);
        stream->Tick(*pool,d,p,s,riding,&Ground,sky);
        Writes(*pool,kills,scratch);
        CHECK(stream->Clouds()>0);
        for(const auto& r:scratch)if(r.op==kRecordWrite && r.p.desc==static_cast<unsigned>(d.cloud)) {
            CHECK(r.p.pos[1]>=p.cloudBase+sky.shift[1]);
            CHECK(std::fabs(r.p.pos[0]+sky.travel.x-riding[0])<world::kCloudSpec.reach+world::kCloudSpec.cell);
        }
    }

    // the far band is sparser: count the cloud puffs by distance
    // (read back through the pool's records: start over and keep the writes)
    pool=std::make_unique<Pool>();stream=std::make_unique<Stream>();
    d.cloud=pool->Register(world::CloudDesc());d.fog=pool->Register(world::FogDesc());
    std::vector<SpawnRecord> all;
    for(int t=0;t<200;++t) {
        stream->Tick(*pool,d,p,s,eye,&Ground);
        Writes(*pool,kills,scratch);
        all.insert(all.end(),scratch.begin(),scratch.end());
    }
    int nearN=0,farN=0;float nearArea=0.0f,farArea=0.0f;
    float nearSize=0.0f,farSize=0.0f;
    for(const SpawnRecord& r:all) {
        if(r.op!=kRecordWrite || r.p.desc!=static_cast<std::uint32_t>(d.cloud))continue;
        const float dist=std::sqrt(r.p.pos[0]*r.p.pos[0]+r.p.pos[2]*r.p.pos[2]);
        if(dist<1500.0f){++nearN;nearSize+=r.p.size0;}
        else if(dist>2500.0f && dist<3800.0f){++farN;farSize+=r.p.size0;}
    }
    nearArea=3.14159f*1500.0f*1500.0f;farArea=3.14159f*(3800.0f*3800.0f-2500.0f*2500.0f);
    const float nearDensity=static_cast<float>(nearN)/nearArea,farDensity=static_cast<float>(farN)/farArea;
    std::printf("cloud puffs a km^2: near %.2f far %.2f; mean size near %.0f far %.0f\n",nearDensity*1e6f,farDensity*1e6f,
                nearN ? nearSize/static_cast<float>(nearN) : 0.0f,farN ? farSize/static_cast<float>(farN) : 0.0f);
    CHECK(nearN>0 && farN>0);
    CHECK(farDensity<nearDensity*0.7f);
    CHECK(farSize/static_cast<float>(farN)>nearSize/static_cast<float>(nearN)*1.2f);

    // fog: only valley fog with no mist, so the bowl's cells have it and the plain's do not
    pool=std::make_unique<Pool>();stream=std::make_unique<Stream>();
    d.cloud=pool->Register(world::CloudDesc());d.fog=pool->Register(world::FogDesc());
    world::Preset valley=world::kGeneric;valley.cloudCover=0.0f;valley.fog=1.0f;valley.mist=0.0f;
    world::Scales one{};
    const float bowl[3]{1000.0f,2.0f,0.0f};
    all.clear();
    for(int t=0;t<100;++t) {
        stream->Tick(*pool,d,valley,one,bowl,&Ground);
        Writes(*pool,kills,scratch);
        all.insert(all.end(),scratch.begin(),scratch.end());
    }
    int inBowl=0,outside=0;
    for(const SpawnRecord& r:all) {
        if(r.op!=kRecordWrite)continue;
        CHECK(r.p.desc==static_cast<std::uint32_t>(d.fog));
        const float dx=r.p.pos[0]-1000.0f,dist=std::sqrt(dx*dx+r.p.pos[2]*r.p.pos[2]);
        (dist<400.0f ? inBowl : outside)+=1;
    }
    std::printf("valley fog: %d puffs in the bowl, %d on the plain\n",inBowl,outside);
    CHECK(inBowl>20 && outside==0);
    CHECK(stream->Clouds()==0);

    // moving away: the old cells fade out (kill records), the count stays within the budget
    pool=std::make_unique<Pool>();stream=std::make_unique<Stream>();
    d.cloud=pool->Register(world::CloudDesc());d.fog=pool->Register(world::FogDesc());
    for(int t=0;t<200;++t){stream->Tick(*pool,d,p,s,eye,&Ground);Writes(*pool,kills,scratch);}
    const int before=stream->Clouds();
    const float away[3]{12000.0f,2.0f,0.0f};
    stream->Tick(*pool,d,p,s,away,&Ground);
    Writes(*pool,kills,scratch);
    std::printf("moved 12 km: %d kill records of %d clouds\n",kills,before);
    CHECK(kills>=before);
    for(int t=0;t<200;++t){stream->Tick(*pool,d,p,s,away,&Ground);Writes(*pool,kills,scratch);pool->Advance(0.05f);}
    CHECK(stream->Clouds()>0 && stream->Clouds()<=world::kMostClouds);
    CHECK(pool->Live()==stream->Clouds()+stream->Fog());

    // the same cell makes the same puffs
    world::Puff a[world::kMostPerCell],b[world::kMostPerCell];
    const int na=world::CloudPuffs(p,s,3,-7,0,a),nb=world::CloudPuffs(p,s,3,-7,0,b);
    CHECK(na==nb && std::memcmp(a,b,sizeof(world::Puff)*static_cast<std::size_t>(na))==0);
    const int sparse=world::CloudPuffs(p,s,3,-7,1,b);
    CHECK(sparse<=na);
    CHECK(world::CloudDesc().spin==0.0f && world::FogDesc().emissive==0.0f);
    for(int k=0;k<sparse;++k) {
        bool same=false;
        for(int l=0;l<na;++l)
            if(std::memcmp(a[l].pos,b[k].pos,sizeof(b[k].pos))==0)same=true;
        CHECK(same);
    }

    // Clear: every puff faded
    stream->Clear(*pool);
    Writes(*pool,kills,scratch);
    CHECK(stream->Clouds()==0 && stream->Fog()==0 && kills>0);
}

// The haze's ground: down fast to a low sample, up slowly to a high one; the probes ring the eye.
void GroundLevels() {
    world::GroundLevel g;
    CHECK(!g.set);
    g.Add(50.0f,0.016f);
    CHECK(g.set && g.y==50.0f);
    for(int i=0;i<60;++i)g.Add(10.0f,0.016f);   // a second of lower ground
    CHECK(std::fabs(g.y-10.0f)<1.0f);
    for(int i=0;i<60;++i)g.Add(80.0f,0.016f);   // a second on a roof: barely rises
    CHECK(g.y<12.5f);
    const float eye[3]{100.0f,5.0f,-40.0f};
    float x=0.0f,z=0.0f;
    g.Probe(eye,x,z);
    CHECK(x==100.0f && z==-40.0f);
    for(int k=1;k<9;++k) {
        g.Probe(eye,x,z);
        const float dx=x-eye[0],dz=z-eye[2];
        CHECK(std::fabs(std::sqrt(dx*dx+dz*dz)-600.0f)<0.5f);
    }
    g.Probe(eye,x,z);
    CHECK(x==100.0f && z==-40.0f);   // round again
    g.Reset();
    CHECK(!g.set);
}

// The heat haze's table: by temperature, merged by place, expired, nearest first.
void Heat() {
    CHECK(heat::Strength(300.0f)==0.0f && heat::Strength(450.0f)==0.0f);
    float last=0.0f;
    for(float t=460.0f;t<2500.0f;t+=40.0f){const float s=heat::Strength(t);CHECK(s>=last);last=s;}
    CHECK(heat::Strength(1050.0f)>0.45f && heat::Strength(1050.0f)<0.55f && heat::Strength(5000.0f)==1.4f);
    heat::Table t;
    const float up[3]{0.0f,1.0f,0.0f},at[3]{0.0f,0.0f,0.0f};
    CHECK(!t.Add(at,up,1.0f,3.0f,400.0f,0));        // too cold
    const float none[3]{0.0f,0.0f,0.0f};
    CHECK(!t.Add(at,none,1.0f,3.0f,1200.0f,0));     // no axis
    CHECK(t.Add(at,up,1.0f,3.0f,1200.0f,0));
    const float near_[3]{0.2f,0.0f,0.0f};
    CHECK(t.Add(near_,up,1.0f,3.0f,1300.0f,10) && t.Live()==1);   // the same engine
    const float apart[3]{5.0f,0.0f,0.0f};
    CHECK(t.Add(apart,up,1.0f,3.0f,900.0f,10) && t.Live()==2);
    heat::Prim out[heat::kMostHeat];
    const float eye[3]{6.0f,0.0f,0.0f};
    int n=t.Build(eye,100,out,heat::kMostHeat);
    CHECK(n==2 && out[0].a[0]==5.0f && out[1].a[0]==0.2f);         // the nearest first
    CHECK(std::fabs(out[1].b[1]-3.0f)<1e-5f && out[1].a[3]==1.0f && std::fabs(out[1].b[3]-heat::Strength(1300.0f))<1e-6f);
    CHECK(t.Build(eye,100,out,1)==1 && out[0].a[0]==5.0f);
    const float far_[3]{0.0f,0.0f,5000.0f};
    CHECK(t.Build(far_,100,out,heat::kMostHeat)==0);               // out of reach
    CHECK(t.Build(eye,10+heat::kLifeMs+1,out,heat::kMostHeat)==0 && t.Live()==0);   // unreported: gone
    // a full table takes the longest unreported
    for(int k=0;k<heat::kMostSources+10;++k) {
        const float p[3]{static_cast<float>(k)*10.0f,0.0f,0.0f};
        CHECK(t.Add(p,up,1.0f,1.0f,1500.0f,static_cast<std::uint64_t>(k)));
    }
    CHECK(t.Live()==heat::kMostSources);
    // Each view keeps the capsules its camera sees: identity view, looking down -z, 90 degrees.
    float view[16]{},proj[16]{};
    view[0]=view[5]=view[10]=view[15]=1.0f;
    proj[0]=proj[5]=1.0f;proj[11]=-1.0f;proj[10]=1000.0f/(0.5f-1000.0f);proj[14]=0.5f*1000.0f/(0.5f-1000.0f);
    auto prim=[](float ax,float ay,float az,float bx,float by,float bz,float r) {
        heat::Prim p{};p.a[0]=ax;p.a[1]=ay;p.a[2]=az;p.a[3]=r;p.b[0]=bx;p.b[1]=by;p.b[2]=bz;p.b[3]=1.0f;return p;
    };
    CHECK(heat::Visible(prim(0,-2,-15,0,2,-15,1.5f),view,proj));          // ahead
    CHECK(!heat::Visible(prim(0,-2,15,0,2,15,1.5f),view,proj));           // behind: no full screen
    CHECK(!heat::Visible(prim(0,-2,2.5f,0,2,2.5f,1.5f),view,proj));       // just behind, not round the camera
    CHECK(heat::Visible(prim(0,-2,1.0f,0,2,1.0f,1.0f),view,proj));        // the camera within 1.5 radii: seen
    CHECK(heat::Visible(prim(0,0,10,0,0,-10,0.5f),view,proj));            // from behind to ahead
    CHECK(!heat::Visible(prim(60,-2,-15,60,2,-15,1.5f),view,proj));       // off the right side
    CHECK(heat::Visible(prim(16,-2,-15,16,2,-15,1.5f),view,proj));        // its shimmer at the right edge
    const float nan=std::numeric_limits<float>::quiet_NaN();
    CHECK(!heat::Visible(prim(nan,-2,-15,0,2,-15,1.5f),view,proj));
}

}  // namespace

int main() {
    Presets();
    CloudField();
    CloudMotion();
    Streaming();
    GroundLevels();
    Heat();
    if(failures){std::printf("gpufx_world: %d failed\n",failures);return 1;}
    std::printf("gpufx_world: ok\n");
    return 0;
}
