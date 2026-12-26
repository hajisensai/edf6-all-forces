// Drive the production contact code, with no game or audio device. A
// sampled puddle, native sea and a collision deck are independent inputs.
#define EDF6_TEST_AIRCRAFT_CLASS
#include "../src/gpufx/gpufx_air.cpp"
#include "aircraft_dispatch_fixture.h"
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
        Reset();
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
    Reset();calls=0;
    ContactBudget budget{};
    for(int i=0;i<32;++i) {
        BodyPose p{};p.body=Body::vehicle;p.vel[2]=24.f;p.radius=2.f;
        ContactOf(Candidate{actor+i,9,i},p,5.f,budget);
    }
    const auto made=SpawnContacts(*pool,desc,rng,.1f,1.f);
    if(calls>kProbeBudget || made<=0 || made>48 || SpawnContacts(*pool,desc,rng,.1f,1.f)!=0)++failures;
    std::printf("contact checks: %d failures\n",failures);
    return failures ? 1 : 0;
}
