// Drive the production contact code, with no game or audio device. A
// sampled puddle, native sea and a collision deck are independent inputs.
#define EDF6_TEST_AIRCRAFT_CLASS
#include "../src/gpufx/gpufx_air.cpp"
#include "aircraft_dispatch_fixture.h"
#include "../src/gpufx/gpufx_blastmodel.h"
#include "../src/gpufx/gpufx_contacts.h"
#include <cstdio>
#include <memory>
#include <vector>

namespace edf {
bool Readable(const void*,std::size_t,bool) noexcept {return false;}
bool Matches(const unsigned char*,std::size_t,const unsigned char*,std::size_t) noexcept {return false;}
}
namespace stepobj {
const void* listed=nullptr;
bool Trusted(const void* obj) noexcept {return listed && listed==obj;}
}
namespace crew {
unsigned char* image=nullptr;
void Log(const char*,...) noexcept {}   // LazyRows says when a table cannot be made
unsigned char* PlayerHuman() noexcept {return nullptr;}
PluginBody BodyOf(const void*) noexcept {return PluginBody::none;}
bool hasSea=false,foot=true;
float sea=0,floorAt=0;
int calls=0;
float MapGroundRay(const float* a,const float* b,float* point) noexcept {
    ++calls;
    if(floorAt>a[1] || floorAt<b[1])return -1;
    point[0]=a[0];point[1]=floorAt;point[2]=a[2];
    return a[1]-floorAt;
}
bool IsHelicopter(const void*) noexcept {return false;}
bool HumanOnFoot(const unsigned char*) noexcept {return foot;}
Sea SeaAt(float,float,float* y) noexcept {*y=sea;return hasSea ? Sea::water : Sea::land;}
int TerrainSurfaceAt(float,float,float) noexcept {return gpufx::kSurfDirt;}
}
namespace crew::gravity {
bool IsA(const void*,std::uint32_t id) noexcept {return id==0x2016A98;}
}
namespace crew::gpufx::water {
Surface sample{};
unsigned waves=0;
Surface SurfaceAt(float,float,float) noexcept {return sample;}
void Touch(const float*,float) noexcept {++waves;}
}

int main() {
    using namespace crew;
    using namespace crew::gpufx;
    using namespace crew::gpufx::air;
    // Gather makes the two pose sets before it hands out its first track; this drives what comes after it, so makes them too.
    if(!storage.Allocate("particle airflow history")){std::puts("FAIL airflow history not made");return 1;}
    last=storage[0].previous;next=storage[0].current;
    auto pool=std::make_unique<SlotPool<kGpuParticles>>();
    const auto desc=RegisterJetWash(*pool);
    unsigned char actor[32]{};
    Rng rng{107u};
    int failures=0;
    {
        unsigned char wing[0x100]{};
        Put<const void*>(wing,0,aircraft::fixtureTable);
        stepobj::listed=wing;
        BodyPose p{};
        Track track{};
        if(!PoseOf(wing,track,p) || p.body!=Body::jet || p.rotorWash!=0.f)++failures;
        stepobj::listed=nullptr;
    }
    enum class Expected { quiet,dust,film,ripples };
    auto run=[&](const char* name,Body body,float height,float speed,float landing,Expected expected){
        air::Reset();
        water::waves=0;
        BodyPose p{};
        p.body=body;p.pos[1]=height;p.vel[2]=speed;
        p.radius=body==Body::giant ? 5.f : body==Body::soldier ? .4f : 2.5f;
        Candidate c{actor,9,0};
        int spray=0,dust=0;
        bool left=false,right=false;
        for(int step=0;step<60;++step) {
            p.pos[2]=float(step)*speed/60.f;
            if(body==Body::heli) {
                p.ground=height+3.5f-floorAt;p.rotorRadius=7.f;p.rotorWash=15.f;
            }
            ContactBudget budget{};
            next[0].landing=step==0 ? landing : 0.f;
            ContactOf(c,p,float(step)/60.f,budget);
            if(budget.probes<0)++failures;
            const int made=SpawnContacts(*pool,desc,rng,1.f/60.f,1.f);
            if(made>48)++failures;
            bool cleared=false;std::vector<SpawnRecord> puffs;
            pool->TakeRecords(puffs,cleared);
            for(const auto& entry:puffs)if(entry.op==kRecordWrite) {
                if(entry.p.desc==static_cast<std::uint32_t>(desc.spray))++spray;
                else ++dust;
                left=left || entry.p.pos[0]<0;
                right=right || entry.p.pos[0]>0;
            }
            pool->Advance(1.f/60.f);
        }
        std::printf("%s particles=%d spray=%d pulses=%u\n",name,spray+dust,spray,water::waves);
        const bool liquid=expected==Expected::film || expected==Expected::ripples;
        if((expected==Expected::dust)!=(dust>0) || liquid!=(spray>0) ||
           (expected==Expected::ripples)!=(water::waves>0))++failures;
        if((body==Body::vehicle || body==Body::soldier) && spray>1 && !(left && right))++failures;
        if(body==Body::heli && expected==Expected::ripples && water::waves<2)++failures;
        if(body==Body::giant && landing>0 && water::waves!=1)++failures;
    };
    run("dry tank",Body::vehicle,0,12,0,Expected::dust);
    run("dry soldier",Body::soldier,0,5,0,Expected::quiet);
    water::sample.film=1;
    run("wet road",Body::vehicle,0,12,0,Expected::film);
    water::sample.water=.08f;water::sample.floor=0;
    run("pond tank",Body::vehicle,0,12,0,Expected::ripples);
    run("pond soldier",Body::soldier,0,5,0,Expected::ripples);
    foot=false;run("pond passenger",Body::soldier,0,5,0,Expected::quiet);foot=true;
    run("stationary soldier",Body::soldier,0,0,0,Expected::quiet);
    run("pond giant landing",Body::giant,0,0,18,Expected::ripples);
    run("pond heli",Body::heli,6,0,0,Expected::ripples);
    run("heli above reach",Body::heli,80,0,0,Expected::quiet);
    water::sample={};
    hasSea=true;sea=0;floorAt=-8;
    run("sea pass",Body::jet,4,120,0,Expected::ripples);
    run("high pass",Body::jet,60,120,0,Expected::quiet);
    floorAt=4;run("bridge",Body::vehicle,4,12,0,Expected::dust);
    floorAt=-3;run("submerged",Body::vehicle,-3,12,0,Expected::quiet);

    // Even with every eligible surface occupied, ray budget is per
    // gather, not per body. Contacts cannot be consumed twice.
    air::Reset();calls=0;
    ContactBudget budget{};
    for(int i=0;i<32;++i) {
        BodyPose p{};p.body=Body::vehicle;p.vel[2]=24.f;p.radius=2.f;
        ContactOf(Candidate{actor+i,9,i},p,5.f,budget);
    }
    const auto made=SpawnContacts(*pool,desc,rng,.1f,1.f);
    if(calls>kProbeBudget || made<=0 || made>48 || SpawnContacts(*pool,desc,rng,.1f,1.f)!=0)++failures;
    // Deliberately keep secondary effects and real shots in the same
    // pool with the same generator. A dropped decoration must not change
    // one byte of any remaining particle, even after a subsequent blast.
    const float nearEye[3]{0,0,0},farEye[3]{-490,10,0};
    auto effects=[&](bool thin,bool second,std::vector<SpawnRecord>& output) {
        auto local=std::make_unique<SlotPool<4096>>();
        const auto layers=RegisterLayers(*local);
        const auto wash=RegisterJetWash(*local);
        Rng seed(7182);
        decor::Stats counts{};
        decor::Views cameras{};
        cameras.stats=&counts;
        if(thin)cameras.cameras.Add(farEye);
        if(second)cameras.cameras.Add(nearEye);
        const auto filter=[&](decor::Tally decor::Stats::* field){return cameras.At(nearEye,10.f,field);};
        BlastEvent blast{{0,2,0},16.f};
        contact::Blast(*local,layers,wash,seed,blast,1.f,kSurfDirt,0.f,0.f,filter(&decor::Stats::grit));
        CollapseEvent fall{};fall.mass=1.e5f;fall.kind=CollapseKind::impact;fall.speed=18.f;
        SpawnCollapse(*local,layers,seed,fall,1.f,filter(&decor::Stats::chips));
        ModelPuffEvent mist{};mist.kind=ModelPuff::fleck;mist.count=23;mist.spread=.5f;
        const auto glints=filter(&decor::Stats::scales);
        if(SpawnModelPuff(*local,layers,seed,mist,1.f,nullptr,glints)!=23)++failures; // untagged attack
        mist.ornament=true;
        SpawnModelPuff(*local,layers,seed,mist,1.f,nullptr,glints);
        {
            ModelPuffEvent glint{};
            glint.kind=ModelPuff::mist;glint.ornament=true;glint.count=2;
            const float farLod=LayerLod(490.f,0,0);
            if(SpawnModelPuff(*local,layers,seed,glint,farLod,nullptr,glints)!=1)++failures;
            glint.secondary=true;
            if(SpawnModelPuff(*local,layers,seed,glint,farLod,nullptr,glints)!=(thin && !second ? 0 : 1))++failures;
            glint.ornament=false;
            if(SpawnModelPuff(*local,layers,seed,glint,farLod,nullptr,glints)!=1)++failures;
        }
        mist.kind=ModelPuff::fireball;
        if(SpawnModelPuff(*local,layers,seed,mist,1.f,nullptr,glints)!=23)++failures; // never thin fire
        JetWashEvent jet{};jet.normal[1]=1.f;jet.flow[1]=-25.f;
        jet.surface=kSurfWater;jet.radius=5.f;jet.strength=2.f;jet.tempK=1260.f;
        JetWashDebt debt{};
        for(int i=0;i<60;++i)SpawnJetWash(*local,wash,seed,jet,1.f/60.f,1.f,debt,0.f,&cameras);
        ShotEvent gun{{0.f,2.f,0.f},{0.f,0.f,1.f},10.f,0.f,true};
        SpawnShot(*local,layers,seed,gun,1.f);
        bool cleared=false;local->TakeRecords(output,cleared);
        for(auto& group:{counts.grit,counts.chips,counts.scales,counts.spray}) {
            if(group.candidates==0 || group.skipped>=group.candidates || (group.skipped>0)!=(thin && !second))++failures;
        }
        return seed.s;
    };
    std::vector<SpawnRecord> dense,distant,split;
    const auto a=effects(false,false,dense),b=effects(true,false,distant),c=effects(true,true,split);
    if(a!=b || b!=c || distant.size()>=dense.size() || split.size()!=dense.size())++failures;
    for(auto* list:{&distant,&split})for(const auto& record:*list) {
        const auto id=record.p.serial;
        if(!id || id>dense.size() || std::memcmp(&record.p,&dense[id-1].p,sizeof(GpuParticle)))++failures;
    }
    std::printf("decoration baseline=%zu far=%zu split-near=%zu\n",dense.size(),distant.size(),split.size());
    // The actual water-contact producer must retain side alternation,
    // ripple strength & timing, the landing cue, and dry dust. New
    // births return immediately on approaching a previously distant wake.
    for(int mode=0;mode<3;++mode) {
        auto local=std::make_unique<SlotPool<kGpuParticles>>();const auto wash=RegisterJetWash(*local);
        Rng seed(93);
        decor::Views views{};views.cameras.Add(farEye);
        air::Reset();water::waves=0;
        unsigned sides[2]{},dry=0,wakes=0;
        for(int i=0;i<120;++i) {
            Contact& emitter=contacts[0];emitter.live=true;emitter.drive=20.f;emitter.radius=2.f;
            emitter.dir[1]=1.f;emitter.surface=mode==2 ? kSurfDirt : kSurfWater;
            emitter.burst=mode==1 ? 8.f : 0.f;
            const int n=SpawnContacts(*local,wash,seed,1.f/60.f,1.f,views);
            if(n<0 || n>48)++failures;
            bool cleared=false;std::vector<SpawnRecord> puffs;local->TakeRecords(puffs,cleared);
            for(const auto& p:puffs) {
                if(p.p.desc==static_cast<unsigned>(wash.spray))++sides[p.p.pos[0]<0];
                else ++dry;
            }
            if(i==59) {
                if(mode==0 && (!sides[0] || !sides[1] || sides[0]+sides[1]>=54))++failures;
                if(mode==1 && sides[0]+sides[1]<480)++failures;
                if(mode==2 && dry<53)++failures;
                wakes=water::waves;views.cameras.Add(nearEye);
                sides[0]=sides[1]=dry=0;
            }
        }
        if(mode==0 && (!wakes || water::waves<=wakes || sides[0]+sides[1]<53))++failures;
        if(mode==2 && dry<53)++failures;
    }
    std::printf("contact checks: %d failures\n",failures);
    return failures ? 1 : 0;
}
