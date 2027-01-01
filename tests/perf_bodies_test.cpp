#include "perf_bodies.h"
#include "havok_post_sample.h"
#include "perf_body_player.h"
#include "aircraft_class.h"
#include "perf_wake.h"
#include "edf_layout.h"
#include "config.h"
#include "perf_census.h"
#include <cstdarg>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

// Link the production AfterStep and Report. No gameplay clock reader, page
// cache or step object table is linked into this test.
namespace crew {
unsigned char* image=nullptr;
Config config{};
const void* flightTable=nullptr;
#ifdef EDF6_TEST_AIRCRAFT_CLASS
bool aircraft::OwnTable(const void* table) noexcept {return flightTable && table==flightTable;}
#endif
const Config& Cfg() noexcept { return config; }
int Edf41RoboBody(const void*) noexcept { return -1; }
std::string logText;
void Log(const char* format,...) noexcept {
    char text[1000]{};
    va_list args;
    va_start(args,format);
    std::vsnprintf(text,sizeof text,format,args);
    va_end(args);
    logText+=text;
    logText+='\n';
}
void perfcensus::NameObject(const unsigned char* object,char* cls,std::size_t clsSize,char* sgo,std::size_t sgoSize) noexcept {
    strcpy_s(cls,clsSize,"Test");
    std::snprintf(sgo,sgoSize,"A%u",static_cast<unsigned>(*object));
}
namespace perfbodies {
CameraFix camera{};
gameclock::Clock shared{};
ULONGLONG wall=0;
bool paused=false;
std::uint32_t missionId=0;
std::uint32_t MissionForCensus() noexcept { return missionId; }
CameraFix CameraForCensus() noexcept { return camera; }
TimeFix TimeForCensus() noexcept { return {shared,wall,paused}; }
}
}  // namespace crew

namespace {
using namespace crew::perfbodies;
unsigned checks;
#define CHECK(expr) do { ++checks; if(!(expr)){std::fprintf(stderr,"FAIL %s:%d %s\n",__func__,__LINE__,#expr);std::exit(1);} } while(false)

void CheckCommandPairs() {
    namespace ps=crew::perfprobe::postsample;
    using edf::Put;
    unsigned char blocks[2][0xF00]{},range[16]{};
    ps::PairCount bins[ps::kTallySlots]{};
    Put(range,0,blocks[0]);Put(range,8,std::uint16_t{16});
    Put(range,10,std::uint16_t{5});Put(range,12,13u);
    Put(blocks[0],8,blocks[1]);Put(blocks[1],0,std::uint16_t{10});
    const auto add=[](unsigned char* record,unsigned a,unsigned b,unsigned type=0) {
        Put(record,0,std::uint16_t{16});record[3]=4;
        Put(record,4,static_cast<std::uint16_t>(type));Put(record,8,a);Put(record,12,b);
    };
    for(unsigned i=0;i<5;++i)add(blocks[0]+0x30+16*i,i%2?8u:0u,i%2?0u:8u);
    for(unsigned i=0;i<8;++i)add(blocks[1]+0x20+16*i,i<3?0xFF000002u:2u,14u,i==7?12u:1u);
    blocks[1][0x20+6*16+3]=3;
    const auto result=ps::TallyPairs(range,bins);
    CHECK(result.walked==13 && !result.dropped);
    CHECK(result.top[0].n==5 && !result.top[0].a && result.top[0].b==8);
    CHECK(result.top[1].n==3 && result.top[1].a==2 && result.top[1].b==14);
    CHECK(result.top[2].n==3 && result.top[2].a==14 && result.top[2].b==0xFF000002u);
    CHECK(!result.top[3].n);
    Put(blocks[1],0x30,std::uint16_t{17});
    auto partial=ps::TallyPairs(range,bins);
    CHECK(partial.walked==6 && partial.top[0].n==5 && partial.top[1].n==1);
    Put(blocks[1],0x30,std::uint16_t{0xEE0});
    CHECK(ps::TallyPairs(range,bins).walked==6);
    Put(blocks[0],8,blocks[0]);
    CHECK(ps::TallyPairs(range,bins).walked==5);
    Put(range,8,std::uint16_t{3});
    CHECK(!ps::TallyPairs(range,bins).walked && !ps::TallyPairs(nullptr,bins).walked);

    std::fill_n(bins,ps::kTallySlots,ps::PairCount{});
    unsigned used=0;
    ps::Tally full{};
    for(unsigned i=0;i<ps::kTallySlots+3;++i)ps::CountPair(bins,used,full,12,40+i);
    ps::CountPair(bins,used,full,40,12);
    CHECK(used==ps::kTallySlots && full.dropped==3 && bins[0].n==2);
}

void CheckClock() {
    using edf::Put;
    static unsigned char module[0x20B2960]{};
    unsigned char scene[0x70]{},world[0x634]{},body[0xB0]{},motion[0x80]{};
    unsigned char human[crew::kHumanVehicleCtrl+8]{};
    crew::image=module;
    crew::config.debug=true;
    crew::config.perfProbe=1;
    Put(module,0x20B2958,scene);
    Put(scene,0x68,world);
    Put(world,0x20,module+0x18BC9C0);
    Put(world,0x38,body);Put(world,0x40,1u);
    Put(world,0x178,motion);Put(world,0x180,1u);
    Put(body,0x54,8u);body[0x88]=1;
    Put(body,0x30,1000.f);
    Put(human,edf::kSelfCtrl,scene);Put(human,edf::kHumanPad,body);
    human[edf::kHumanPlayer]=1;
    Put(human,edf::kPosition,999.f);
    shared={1000,gameclock::kStart};
    const auto before=shared;
    wall=1160;
    camera={crew::ObjRef::Of(human),shared.game};
    AfterStep({});
    Report();
    CHECK(crew::logText.find("reach=1/0/0/0")!=std::string::npos);
    CHECK(std::memcmp(&shared,&before,sizeof shared)==0);
    CHECK(crew::logText.find("player=1")!=std::string::npos);
    CHECK(gameclock::Read(shared,1270,false)==before.game+16);
    shared=before;
    float pos[3]{};
    camera.at=shared.game-1840;
    CHECK(PlayerPosition(pos) && pos[0]==999.f);
    --camera.at;
    CHECK(!PlayerPosition(pos));
    paused=true;
    CHECK(PlayerPosition(pos));
    paused=false;
    camera.at=shared.game;
    human[edf::kRiderNet+edf::kNetFlags]=1;
    CHECK(!PlayerPosition(pos));
    human[edf::kRiderNet+edf::kNetFlags]=0;
    human[edf::kHumanPlayer]=0;
    CHECK(!PlayerPosition(pos));
    human[edf::kHumanPlayer]=1;
    Put(human,edf::kHumanPad,std::uintptr_t{});
    CHECK(!PlayerPosition(pos));
    Put(human,edf::kHumanPad,body);
    Put(human,edf::kSelfCtrl,world);
    CHECK(!PlayerPosition(pos));
    camera.human.obj=reinterpret_cast<const void*>(1);
    CHECK(!PlayerPosition(pos));
    camera={};
    CHECK(!PlayerPosition(pos));
    CHECK(std::memcmp(&shared,&before,sizeof shared)==0);
    Put(scene,0x68,std::uintptr_t{});
    AfterStep({});
    Put(scene,0x68,world);
    AfterStep({});
    Report();
    CHECK(crew::logText.find("player=0")!=std::string::npos);
    const auto burst=[] {
        crew::logText.clear();
        for(unsigned i=0;i<3;++i)AfterStep({40.});
    };
    burst();
    CHECK(crew::logText.find("CACHES refused")!=std::string::npos);
    unsigned char manager[0x40]{};
    Put(world,0x510,manager);
    Put(manager,0x30,body); // valid empty stream
    crew::logText.clear();
    for(unsigned i=0;i<30;++i)AfterStep({3.});
    CHECK(crew::logText.find("phase=end")!=std::string::npos);
    CHECK(crew::logText.find("caches=-1")!=std::string::npos);
    CHECK(crew::logText.find("refused=1")!=std::string::npos);
    ++missionId;
    burst();
    CHECK(crew::logText.find("caches=0")!=std::string::npos);
    CHECK(crew::logText.find("refused=0")!=std::string::npos);
    unsigned char block[0xF00]{};
    const unsigned char* blocks[]={block};
    Put(block,0,std::uint16_t{1});
    block[0x29]=1;
    Put(manager,0x28,1);Put(manager,0x30,blocks);Put(manager,0x38,1);
    ++missionId;
    burst();
    CHECK(crew::logText.find("rest=0")!=std::string::npos);
    CHECK(crew::logText.find("CACHECLASS a=none/- b=none/- caches=1")!=std::string::npos);
    CHECK(crew::logText.find("CACHE a=none/-#00000000 b=none/-#00000000")!=std::string::npos);
    unsigned char shapes[2][0x54]{},compound[2][0xB0]{};
    for(unsigned i=0;i<2;++i) {
        shapes[i][0x18]=11;shapes[i][0x19]=3;
        Put(shapes[i],0x50,i?482:338);
        Put(compound[i],0x50,i);Put(compound[i],0x54,1u);compound[i][0x88]=1;
        Put(compound[i],0x78,shapes[i]);
        Put(compound[i],0x8C,(0xC012u<<15)|(i?6u:3u));
        for(unsigned k=0;k<3;++k)Put(compound[i],0x60+4*k,2.f);
    }
    Put(world,0x38,compound[0]);Put(world,0x40,2u);
    Put(block,0x20,1u);Put(block,0x24,0u);
    ++missionId;
    burst();
    CHECK(crew::logText.find(" compounds=1")!=std::string::npos);
    CHECK(crew::logText.find("children=338/482 product=162916 depth=2.00 layers=3/6")!=std::string::npos);
    CHECK(crew::logText.find("same_group=1 same_owner=0")!=std::string::npos);
    Put(compound[0],0x70,3.f);
    ++missionId;
    burst();
    CHECK(crew::logText.find(" compounds=0")!=std::string::npos);
    CHECK(crew::logText.find("BURST COMPOUND")==std::string::npos);
    Put(compound[0],0x70,0.f);
    Put(compound[0],0x8C,3u);
    Put(compound[1],0x8C,6u);
    Put(shapes[0],0x50,100000);
    Put(shapes[1],0x50,120000);
    ++missionId;
    burst();
    CHECK(crew::logText.find("product=12000000000")!=std::string::npos);
    CHECK(crew::logText.find("same_group=0")!=std::string::npos);
    Put(block,0x20,0x01000001u);  // the slot still exists but its generation changed
    ++missionId;
    burst();
    CHECK(crew::logText.find("BURST COMPOUND")==std::string::npos);
    Put(block,0x20,1u);
    Put(compound[0],0x78,std::uintptr_t{1});
    ++missionId;
    burst();
    CHECK(crew::logText.find(" compounds=-1")!=std::string::npos);
    CHECK(crew::logText.find("PERF BODIES FAULT")==std::string::npos);
    Put(module,0x20B2958,std::uintptr_t{});
    AfterStep({});
}

void Sweep(Body* bodies,unsigned count,Overlaps& out) {
    ProbeBudget budget;
    Sweep(bodies,count,out,budget);
}

void CheckTally() {
    Tally got{};
    for(unsigned i=0;i<200;++i) {
        Body b{};
        b.kind=i<40 ? Kind::fixed : i<80 ? Kind::keyframed : Kind::moving;
        b.active=i%5!=0;
        b.still=(i/4)%2==0;
        b.reach=static_cast<Reach>(i%4);
        b.quality=static_cast<std::uint8_t>(i%20);
        got.Add(b);
    }
    CHECK(got.total==200);
    CHECK(got.broadphase==200);
    for(unsigned i=0;i<3;++i) {
        CHECK(got.kinds[i]==(i<2 ? 40u : 120u));
        CHECK(got.active[i]==(i<2 ? 32u : 96u));
        CHECK(got.stillActive[i]==(i<2 ? 16u : 48u));
    }
    for(unsigned i=0;i<4;++i) {
        CHECK(got.activeReach[i]==24);
        CHECK(got.stillReach[i]==12);
    }
    for(unsigned i=0;i<16;++i)CHECK(got.quality[i]==(i==15 ? 24u : i%5 ? 6u : 0u));
}

void Compare(std::vector<Body> input) {
    Crowd owners[16]{};
    Pair matrix[16][16]{};
    unsigned boxed=0,total=0,visits=0,cluster=0;
    std::vector<unsigned> group(input.size());
    for(const auto& b:input)group[b.index]=b.index;
    for(const auto& a:input) {
        if(!a.boxed)continue;
        ++boxed;
        owners[a.owner].owner=a.owner;
        ++owners[a.owner].bodies;
        ++owners[a.owner].kinds[static_cast<unsigned>(a.kind)];
        owners[a.owner].layers|=1u<<a.layer;
        owners[a.owner].seen=std::min(owners[a.owner].seen,a.seen);
        for(const auto& b:input) {
            if(!b.boxed || b.index<=a.index)continue;
            bool hit=true;
            float depth=1.e9f;
            for(unsigned axis=0;axis<3;++axis) {
                depth=std::min(depth,std::min(a.hi[axis],b.hi[axis])-std::max(a.lo[axis],b.lo[axis]));
                if(std::max(a.lo[axis],b.lo[axis])>std::min(a.hi[axis],b.hi[axis]))hit=false;
                if(!axis && hit)++visits;
            }
            if(!hit || !(a.active || b.active))continue;
            ++total;
            if(a.kind==Kind::moving && b.kind==Kind::moving && a.active && b.active) {
                const unsigned old=group[b.index],merged=group[a.index];
                unsigned size=0;
                for(auto& label:group) {
                    if(label==old)label=merged;
                    if(label==merged)++size;
                }
                cluster=std::max(cluster,size);
            }
            ++owners[a.owner].overlaps;
            if(a.owner==b.owner)++owners[a.owner].self;
            else {
                ++owners[b.owner].overlaps;
                auto& p=matrix[std::min(a.owner,b.owner)][std::max(a.owner,b.owner)];
                ++p.overlaps;
                p.depth=std::max(p.depth,depth);
                (a.owner<b.owner ? p.layersA : p.layersB)|=1u<<a.layer;
                (a.owner<b.owner ? p.layersB : p.layersA)|=1u<<b.layer;
            }
        }
    }
    std::vector<Pair> pairs;
    for(unsigned i=0;i<16;++i)for(unsigned j=i+1;j<16;++j)
        if(matrix[i][j].overlaps) {
            matrix[i][j].a=i;
            matrix[i][j].b=j;
            pairs.push_back(matrix[i][j]);
        }
    std::stable_sort(pairs.begin(),pairs.end(),[](Pair a,Pair b){return a.overlaps>b.overlaps;});
    std::stable_sort(owners,owners+16,[](Crowd a,Crowd b){return a.overlaps>b.overlaps;});
    pairs.resize(kBurstPairs);
    Overlaps got{};
    Sweep(input.data(),static_cast<unsigned>(input.size()),got);
    CHECK(!got.cut);
    CHECK(got.bodies==boxed);
    CHECK(got.visits==visits);
    CHECK(got.total==total);
    CHECK(got.cluster==cluster);
    for(unsigned i=0;i<kBurstOwners;++i) {
        const Crowd expected=owners[i].overlaps ? owners[i] : Crowd{};
        CHECK(got.crowds[i].owner==expected.owner);
        CHECK(got.crowds[i].bodies==expected.bodies);
        CHECK(got.crowds[i].overlaps==expected.overlaps);
        CHECK(got.crowds[i].self==expected.self);
        CHECK(got.crowds[i].seen==expected.seen);
        CHECK(got.crowds[i].layers==expected.layers);
        for(unsigned k=0;k<3;++k)CHECK(got.crowds[i].kinds[k]==expected.kinds[k]);
    }
    for(unsigned i=0;i<kBurstPairs;++i) {
        CHECK(got.pairs[i].a==pairs[i].a);
        CHECK(got.pairs[i].b==pairs[i].b);
        CHECK(got.pairs[i].overlaps==pairs[i].overlaps);
        CHECK(got.pairs[i].depth==pairs[i].depth);
        CHECK(got.pairs[i].layersA==pairs[i].layersA);
        CHECK(got.pairs[i].layersB==pairs[i].layersB);
    }
    unsigned tail=0;
    for(unsigned i=kBurstOwners;i<16;++i)tail+=owners[i].self;
    CHECK(got.remaining.self==tail);
}

void CheckSweep() {
    Body a{},b{};
    a.boxed=b.boxed=a.active=true;
    a.hi[0]=b.lo[0]=b.hi[0]=1;
    b.index=1;
    Compare({a,b});
    b.owner=1;
    Compare({b,a});
    std::mt19937 rand32(1231);
    for(unsigned trial=0;trial<500;++trial) {
        std::vector<Body> sample(40+rand32()%361);
        unsigned index=0;
        for(auto& box:sample) {
            box.index=index++;
            box.owner=rand32()%16;
            box.active=rand32()%3==0;
            box.boxed=rand32()%8!=0;
            box.layer=static_cast<std::uint8_t>(rand32()%32);
            box.kind=static_cast<Kind>(rand32()%3);
            box.seen=rand32()%1000;
            for(unsigned d=0;d<3;++d) {
                box.lo[d]=static_cast<float>(rand32()%40);
                box.hi[d]=box.lo[d]+static_cast<float>(rand32()%13);
            }
        }
        Compare(sample);
    }
}

void CheckLimits() {
    std::vector<Body> boxes(kBurstBodies+1);
    for(unsigned i=0;i<boxes.size();++i) {
        boxes[i].index=i;
        boxes[i].active=boxes[i].boxed=true;
    }
    Overlaps out{};
    Sweep(boxes.data(),kBurstBodies+1,out);
    CHECK(out.cut);
    CHECK(out.bodies==kBurstBodies);
    CHECK(out.visits==kBurstVisits);
    CHECK(out.total==kBurstVisits);
    CHECK(out.crowds[0].self==out.total);
    CHECK(boxes.back().index==kBurstBodies);
    for(unsigned i=0;i<50;++i)boxes[i].owner=i;
    Sweep(boxes.data(),50,out);
    CHECK(out.cut);
    CHECK(out.total==1024);
    CHECK(out.visits<=kBurstVisits);
}

void CheckProbes() {
    // 1024 different pairs with the same home slot, then repeated hits at the
    // far end of the chain, well below the separate candidate limit.
    std::vector<Body> boxes;
    const auto add=[&](unsigned owner,unsigned group) {
        Body b{};
        b.index=static_cast<unsigned>(boxes.size());
        b.boxed=b.active=true;
        b.lo[0]=b.hi[0]=static_cast<float>(group);
        b.owner=owner;
        boxes.push_back(b);
    };
    unsigned groups=0;
    for(unsigned a=1;a<kOwners && groups<1024;++a)
        for(unsigned b=a+1;b<=kOwners && groups<1024;++b) {
            if(((a*0x9E3779B1u)^(b*0x85EBCA77u))>>22)continue;
            add(a,groups);add(b,groups);
            if(++groups==1024)
                for(unsigned n=0;n<2000;++n){add(a,groups+n);add(b,groups+n);}
        }
    CHECK(groups==1024);
    static Owners table{};
    CHECK(table.Find(reinterpret_cast<const unsigned char*>(&table))==1);
    CHECK(table.probes.left==1999999);
    Overlaps hits{};
    Sweep(boxes.data(),static_cast<unsigned>(boxes.size()),hits,table.probes);
    CHECK(hits.cut && !table.probes.left);
    CHECK(hits.visits==1024+(1999999-1024*1025/2)/1024+1);
    CHECK(hits.total+1==hits.visits);
    CHECK(hits.pairs[0].overlaps==1+(1999999-1024*1025/2)/1024);
    Caches caches{};
    int declared=0;
    CHECK(!WalkCaches(nullptr,table,declared,caches) && caches.cut && !caches.walked);
    table.Clear();
    CHECK(table.probes.left==2000000);
    table.probes.left=1;
    Sweep(boxes.data(),4,hits,table.probes);
    CHECK(hits.cut && !table.probes.left && hits.visits==1 && hits.total==1);
}

void CheckWatch() {
    Watch t{};
    double now=0.;
    const auto take=[&](double ms) {now+=ms;return t.Take(ms,now);};
    for(unsigned i=0;i<400;++i)CHECK(take(3)==Shot::none);
    CHECK(t.Baseline()==3);
    for(unsigned i=0;i<2;++i)CHECK(take(9.5)==Shot::none);
    for(unsigned i=0;i<5;++i)CHECK(take(8)==Shot::none);
    for(unsigned i=0;i<3;++i)CHECK(take(9)==Shot::none);
    CHECK(take(9.5)==Shot::none);
    CHECK(take(9.5)==Shot::none);
    CHECK(take(9.5)==Shot::begin);
    unsigned holds=0;
    for(unsigned i=1;i<=600;++i) {
        const auto shot=take(150);
        if(shot==Shot::hold)++holds;
        CHECK(shot==(i%34==0 && i<=136 ? Shot::hold : Shot::none));
        CHECK(t.Baseline()==3);
    }
    CHECK(holds==4);
    for(unsigned i=0;i<29;++i)CHECK(take(3)==Shot::none);
    CHECK(take(8.5)==Shot::none);
    for(unsigned i=0;i<29;++i)CHECK(take(3)==Shot::none);
    CHECK(take(3)==Shot::end);
    CHECK(t.Baseline()==-1);
    for(unsigned i=0;i<50;++i)CHECK(take(3)==Shot::none);
    for(unsigned i=0;i<5;++i)CHECK(take(39.99)==Shot::none);
    CHECK(t.Baseline()==-1);
    CHECK(take(40)==Shot::none);
    CHECK(take(41)==Shot::none);
    CHECK(take(39.99)==Shot::none);
    for(unsigned n=1;n<12;++n) {
        CHECK(take(40)==Shot::none);
        CHECK(take(40)==Shot::none);
        CHECK(take(40)==Shot::begin);
        for(unsigned i=0;i<29;++i)CHECK(take(8)==Shot::none);
        CHECK(take(8)==Shot::end);
    }
    for(unsigned i=0;i<10;++i)CHECK(take(100)==Shot::none);
    t.Reset();
    for(unsigned i=0;i<60;++i)CHECK(take(i%2 ? 3 : 1)==Shot::none);
    CHECK(t.Baseline()==2);
    for(unsigned i=0;i<4;++i)CHECK(take(8)==Shot::none);
    now+=5001;
    for(unsigned i=0;i<26;++i)CHECK(take(3)==Shot::none);
    CHECK(t.Baseline()==-1);
    CHECK(take(40)==Shot::none);
    CHECK(take(40)==Shot::none);
    CHECK(take(40)==Shot::begin);
}

void CheckWatchGaps() {
    Watch watch{};
    double now=0.;
    const auto step=[&](double ms,double elapsed=10.) { now+=elapsed;return watch.Take(ms,now); };
    for(unsigned i=0;i<400;++i)CHECK(step(3)==Shot::none);
    CHECK(step(9.5,5001)==Shot::none && watch.Baseline()==-1.);
    CHECK(step(9.5)==Shot::none && step(9.5)==Shot::none);
    for(unsigned i=3;i<59;++i)CHECK(step(3)==Shot::none);
    CHECK(watch.Baseline()==-1.);
    CHECK(step(3)==Shot::none && watch.Baseline()==3.);
    CHECK(step(9.5,5000)==Shot::none && watch.Baseline()==3.);
    CHECK(step(40,5001)==Shot::none && watch.Baseline()==-1.);
    CHECK(step(40)==Shot::none);
    CHECK(step(40,5001)==Shot::none); // no ring, two stale absolute highs
    CHECK(step(40)==Shot::none && step(40)==Shot::begin);
    for(unsigned n=1;n<=12;++n) {
        CHECK(step(40,5001)==Shot::hold);
        for(unsigned i=0;i<29;++i)CHECK(step(3)==Shot::none);
        CHECK(step(3)==Shot::end);
        for(unsigned i=0;i<60;++i)CHECK(step(3)==Shot::none);
        CHECK(step(40,5001)==Shot::none && step(40)==Shot::none);
        CHECK(step(40)==(n==12 ? Shot::none : Shot::begin));
    }
}

void CheckGroups() {
    Body boxes[65]{};
    for(unsigned i=0;i<65;++i) {
        auto& b=boxes[i];
        b.index=i;
        b.boxed=b.active=true;
        b.kind=i<45 ? Kind::keyframed : Kind::moving;
        b.layer=static_cast<std::uint8_t>(i<45 ? 17 : 6+i%3);
        b.owner=i<45 ? 2 : 1;
        b.hi[0]=b.hi[1]=b.hi[2]=2;
    }
    Overlaps out{};
    Sweep(boxes,65,out);
    CHECK(out.total==65*64/2);
    CHECK(out.cluster==20);
    CHECK(out.pairs[0].a==1 && out.pairs[0].b==2);
    CHECK(out.pairs[0].overlaps==45*20 && !out.pairs[1].overlaps);
    CHECK(out.pairs[0].layersA==0x1C0 && out.pairs[0].layersB==(1u<<17));
    CHECK(out.pairs[0].depth==2);
    CHECK(out.crowds[0].kinds[1]==45 && out.crowds[1].kinds[2]==20);
    boxes[44].hi[0]=12;
    for(unsigned i=57;i<65;++i){boxes[i].lo[0]=10;boxes[i].hi[0]=12;}
    Sweep(boxes+44,21,out);
    CHECK(out.cluster==12);
}

void CheckCaches() {
    using edf::Put;
    constexpr unsigned count=32769;
    static unsigned char bodies[count][0xB0]{};
    static unsigned bits[(count+31)/32]{};
    static const unsigned char* objects[count]{};
    static Owners owners{};
    static Seen seen{};
    static Body boxes[kBurstBodies]{};
    unsigned char world[0x634]{},manager[0x40]{},storage[3][0xF00]{},slots[32]{},prop[0x28]{};
    const unsigned char* blocks[]={storage[0],storage[1],storage[2]};
    Put(world,0x38,&bodies[0][0]);Put(world,0x40,count);
    Put(world,0xD8,slots);Put(world,0xE4,1u);
    Put(slots,8,prop);Put(prop,8,bits);Put(prop,0x18,count);Put(prop,0x20,objects);
    for(unsigned i=0;i<count;++i) {
        Put(bodies[i],0x50,0xA5000000u+i);
        Put(bodies[i],0x54,1u);
        bodies[i][0x88]=1;
        bits[i>>5]|=1u<<(i&31);
        objects[i]=i<3 ? world : manager;
    }
    for(unsigned i:{1u,2u,8192u,32768u})Put(bodies[i],0x8C,i<3 ? i+5 : 17u);
    seen.Begin(world,3);
    CHECK(ReadWorld(world,nullptr,owners,boxes,seen).broadphase==count);
    CHECK(owners.rows[2].members.kinds[0]==count-3);
    CHECK(owners.rows[2].members.layers==((1u<<17)|1u));
    Put(world,0x510,manager);
    Put(manager,0x28,10);Put(manager,0x30,blocks);Put(manager,0x38,3);
    for(unsigned i=0;i<3;++i) {
        const auto n=static_cast<std::uint16_t>(i==2 ? 4 : 3);
        Put(storage[i],0,n);
        auto* entry=storage[i]+0x20;
        for(unsigned j=0;j<n;++j) {
            const unsigned a=j==2 ? 2 : 1,b=j==3 ? 2 : j==1 ? 32768 : 8192;
            Put(entry,0,0xA5000000u+(i ? a : b));
            Put(entry,4,0xA5000000u+(i ? b : a));
            entry[9]=static_cast<unsigned char>(i+j+1);
            entry+=entry[9]*16;
        }
    }
    Caches out{};
    int declared=0;
    const auto walk=[&]() {
        const bool ok=WalkCaches(world,owners,declared,out);
        CHECK(ok==out.ok);
        return ok;
    };
    CHECK(walk() && out.total==10 && !out.cut && !out.strangers);
    unsigned char shape[0x54]{};
    shape[0x18]=11;shape[0x19]=3;Put(shape,0x50,77);
    for(unsigned i:{1u,2u,8192u,32768u})Put(bodies[i],0x78,shape);
    CHECK(walk() && out.compounds[0].product==5929);
    CHECK(out.compounds[0].a==1 && out.compounds[0].b==2);
    CHECK(out.compounds[1].a==1 && out.compounds[1].b==8192);
    CHECK(out.compounds[2].a==1 && out.compounds[2].b==32768);
    CHECK(out.compounds[3].a==2 && out.compounds[3].b==8192 && !out.compounds[4].product);
    shape[0x19]=4;
    CHECK(walk() && !out.compounds[0].product);
    for(unsigned i:{1u,2u,8192u,32768u})Put(bodies[i],0x78,std::uintptr_t{0});
    CHECK(out.pairs[0].a==1 && out.pairs[0].b==2 && out.pairs[0].caches==9);
    CHECK(out.pairs[0].layersA==0xC0 && out.pairs[0].layersB==(1u<<17));
    CHECK(out.pairs[1].a==1 && out.pairs[1].b==1 && out.pairs[1].caches==1);
    CHECK(out.pairs[1].layersA==64 && out.pairs[1].layersB==128);
    Put(manager,0x28,11);
    CHECK(!walk() && declared==11 && out.walked==10);
    Put(manager,0x28,-1);
    CHECK(!walk());
    Put(manager,0x28,10);
    storage[0][0x29]=0;
    CHECK(!walk() && !out.walked);
    storage[0][0x29]=239;
    CHECK(!walk() && !out.walked);
    storage[0][0x29]=238;
    CHECK(!walk() && out.walked==1);
    storage[0][0x29]=1;
    blocks[1]=nullptr;
    CHECK(!walk());
    blocks[1]=storage[1];
    Put(storage[0],0x20,0xA6002000u);
    CHECK(walk() && out.strangers==1 && out.pairs[0].caches==8);
    Put(storage[1],0x24,count);
    CHECK(!walk() && out.strangers==2);
    Put(manager,0x38,4097);
    CHECK(!walk() && !out.walked);
    Put(manager,0x38,-1);
    CHECK(!walk());
    Put(manager,0x38,3);
    Put(manager,0x30,std::uintptr_t{0});
    CHECK(!walk());
    Put(world,0x510,std::uintptr_t{0});
    CHECK(!walk() && declared==-1);
    owners.Clear();
}

void CheckCacheClasses() {
    using edf::Put;
    static Owners owners{};
    unsigned char keys[18+sizeof(void*)]{1,2,2,1};
    unsigned char world[0x634]{},manager[0x40]{},block[0xF00]{},bodies[18][0xB0]{};
    const unsigned char* blocks[]={block};
    Put(world,0x38,&bodies[0][0]);Put(world,0x40,18u);Put(world,0x510,manager);
    Put(manager,0x30,blocks);Put(manager,0x38,1);
    for(unsigned i=0;i<18;++i) {
        if(i>=4)keys[i]=static_cast<unsigned char>(i);
        Put(bodies[i],0x50,i);
        owners.byIndex[i]=owners.Find(keys+i);
    }
    unsigned n=0;
    const auto add=[&](unsigned a,unsigned b,unsigned count) {
        for(unsigned i=0;i<count;++i) {
            auto* entry=block+0x20+16*n++;
            Put(entry,0,a);Put(entry,4,b);entry[9]=1;
        }
    };
    add(0,1,6);add(2,3,5); // the second pair falls off the object list
    for(unsigned i=4;i<17;++i)add(i,17,i<11 ? 7 : 1);
    Put(block,0,static_cast<std::uint16_t>(n));
    Put(manager,0x28,static_cast<int>(n));
    Caches result{};
    int declared;
    CHECK(WalkCaches(world,owners,declared,result));
    CHECK(result.total==66 && result.rest==2);
    CHECK(result.pairs[7].caches==6);
    CHECK(result.classes[0].a==1 && result.classes[0].b==2 && result.classes[0].caches==11);
    static_assert(std::size(result.classes)==12 && std::size(result.pairs)==8);
    for(unsigned i=1;i<12;++i)CHECK(result.classes[i].caches==(i<=7 ? 7u : 1u));
    owners.Clear();
}

void CheckRead() {
    using edf::Put;
    unsigned char world[0x188]{},bodies[8][0xB0]{},motions[4][0x80]{},slots[32]{},prop[0x28]{};
    unsigned bits=0b110;
    const unsigned char* objects[8]{nullptr,world,world};
    Put(world,0x38,&bodies[0][0]);Put(world,0x40,8u);
    Put(world,0x178,&motions[0][0]);Put(world,0x180,4u);
    for(unsigned i=0;i<8;++i) {
        Put(bodies[i],0x50,i|0xA5000000u);
        Put(bodies[i],0x54,10u);
        bodies[i][0x88]=1;
        Put(bodies[i],0x80,1u);
        Put(bodies[i],0x30,100.f);
    }
    Put(bodies[0],0x54,9u);
    Put(bodies[1],0x54,12u);
    Put(bodies[2],0x30,900.f);
    Put(bodies[2],0x60,5.f);
    Put(bodies[2],0x6C,-3.f);
    Put(bodies[2],0x70,-4.f);
    Put(bodies[3],0x80,2u);
    Put(motions[2],0x60,0.08f);Put(motions[2],0x64,0.08f);
    Put(bodies[4],0x80,3u);
    Put(motions[3],0x70,0.1f);
    Put(bodies[4],0x70,1.f);
    bodies[5][0x88]=0;
    Put(bodies[6],0x50,7u);
    Put(bodies[7],0x80,4u);
    static Owners owners{};
    Body boxes[8]{};
    CHECK(CollisionOwner(world,2)==nullptr);
    static Seen seen{};
    CHECK(seen.Begin(world,100));
    const auto empty=ReadWorld(world,nullptr,owners,boxes,seen);
    CHECK(empty.total==6);
    CHECK(empty.broadphase==5);
    CHECK(empty.activeReach[3]==3);
    CHECK(owners.rows[0].counts.bodies==5);
    owners.Clear();
    Put(world,0xD8,slots);Put(world,0xE4,1u);
    Put(slots,8,prop);Put(prop,8,&bits);Put(prop,0x18,8u);Put(prop,0x20,objects);
    const float playerPos[3]{};
    Put(bodies[1],0x8C,0xA5000031u);
    Put(bodies[2],0x50,0xA6000002u);
    CHECK(!seen.Begin(world,126));
    const auto t=ReadWorld(world,playerPos,owners,boxes,seen);
    CHECK(boxes[1].layer==17 && boxes[1].seen==26);
    CHECK(boxes[2].seen==0);
    CHECK(owners.rows[1].members.seen==0 && owners.rows[1].members.layers==((1u<<17)|1u));
    CHECK(owners.rows[0].members.kinds[2]==2);
    CHECK(seen.Begin(slots,130) && seen.Age(0xA5000001u)==0);
    CHECK(!seen.Begin(slots,145) && seen.Age(0xA5000001u)==15);
    CHECK(seen.Begin(slots,144) && seen.Age(0xA5000001u)==0);
    CHECK(seen.Age(32768)==~0u);
    CHECK(t.active[0]==1 && t.stillActive[0]==1);
    CHECK(t.active[1]==1 && t.stillActive[1]==1);
    CHECK(t.active[2]==3 && t.stillActive[2]==1);
    CHECK(t.activeReach[0]==2 && t.stillReach[3]==1);
    CHECK(boxes[2].boxed && boxes[2].hi[0]==5 && boxes[2].lo[0]==-4 && boxes[2].lo[2]==-3);
    CHECK(!boxes[4].boxed);
    CHECK(owners.used==1 && owners.rows[1].object==world);
    CHECK(owners.rows[1].counts.bodies==2);
    CHECK(owners.rows[0].counts.bodies==3);
    owners.Clear();
    CHECK(!owners.used && !owners.rows[1].object);
    static unsigned char keys[kOwners+2];
    for(unsigned i=0;i<kOwners;++i)CHECK(owners.Find(keys+i)==i+1);
    CHECK(!owners.overflow);
    for(unsigned i=0;i<2;++i) {
        boxes[i]={};
        boxes[i].owner=owners.Find(keys+kOwners+i);
        CHECK(boxes[i].owner==kOther);
        boxes[i].boxed=boxes[i].active=true;
    }
    CHECK(owners.overflow && owners.Find(keys)==1);
    Overlaps hits{};
    Sweep(boxes,2,hits);
    CHECK(hits.cut && hits.total==1 && hits.unknownSelf==1);
    CHECK(!hits.crowds[0].self && !hits.remaining.self);
    owners.Clear();
    CHECK(!owners.overflow);
}
// Exercise the production write table chain and the same AfterStep entry
// as the game. None of the six stubs changes the simulated physics state.
struct Forwarded {
    void* receiver;
    std::uint32_t id;
    const float *first,*second;
    int mode;
    unsigned count;
};
Forwarded called{};
void __fastcall TestVector(void* object,std::uint32_t id,const float* value,int mode) {
    called={object,id,value,nullptr,mode,called.count+1};
}
void __fastcall TestPoint(void* object,std::uint32_t id,const float* value,const float* point,int mode) {
    called={object,id,value,point,mode,called.count+1};
}
bool __fastcall TestActivate(void* object,std::uint32_t id,int mode) {
    called={object,id,nullptr,nullptr,mode,called.count+1};
    return mode==0;
}
std::string WakeLine(const char* id) {
    const auto where=crew::logText.find(std::string(" id=")+id+" round=");
    if(where==std::string::npos)return {};
    const auto from=crew::logText.rfind("PERF BODIES WAKE ",where);
    return crew::logText.substr(from,crew::logText.find('\n',where)-from);
}
void CheckWake() {
    using edf::Put;
    using namespace crew;
    auto** slots=reinterpret_cast<void**>(image+0x18BC740);
    for(unsigned i:{21u,22u,24u,25u})slots[i]=reinterpret_cast<void*>(&TestVector);
    slots[26]=reinterpret_cast<void*>(&TestPoint);
    slots[41]=reinterpret_cast<void*>(&TestActivate);
    slots[31]=reinterpret_cast<void*>(&CheckClock);
    config.debug=true;config.perfProbe=1;config.perfCombat=false;
    CHECK(!perfwake::Install(0x20B2960));
    config.perfCombat=true;config.debug=false;
    CHECK(!perfwake::Install(0x20B2960));
    config.debug=true;config.perfProbe=0;
    CHECK(!perfwake::Install(0x20B2960));
    config.perfProbe=2;
    CHECK(!perfwake::Install(0x20B2960));
    config.perfProbe=1;
    slots[41]=image+0x300; // an unexpected address in the engine must refuse the whole plan
    CHECK(!perfwake::Install(0x20B2960) && slots[21]==reinterpret_cast<void*>(&TestVector));
    slots[41]=reinterpret_cast<void*>(&TestActivate);
    CHECK(perfwake::Install(0x20B2960) && slots[31]==reinterpret_cast<void*>(&CheckClock));
    auto vector=[&](unsigned i){return reinterpret_cast<decltype(&TestVector)>(slots[i]);};
    const auto point=reinterpret_cast<decltype(&TestPoint)>(slots[26]);
    const auto activate=reinterpret_cast<decltype(&TestActivate)>(slots[41]);

    constexpr unsigned bodies=8000;
    static unsigned char data[bodies][0xB0]{},moves[bodies][0x80]{},rests[bodies][0x20]{};
    unsigned char world[0x730]{},scene[0x70]{},manager[0x398]{};
    unsigned char map[32]{},props[0x28]{},object[2][kDead+1]{};
    static const unsigned char* owners[bodies]{};
    static unsigned bits[(bodies+31)/32]{};
    Put(image,0x20B2958,scene);Put(scene,0x68,world);Put(world,0x20,image+0x18BC9C0);
    // A loading-screen world has no arrays or owner map yet.
    ++missionId;logText.clear();
    AfterStep({});
    CHECK(logText.find("WAKE FAULT")==std::string::npos);
    Put(world,0x38,data[0]);Put(world,0x40,bodies);
    Put(world,0x178,moves[0]);Put(world,0x180,bodies);
    Put(world,0x728,manager);Put(manager,0x388,rests[0]);Put(manager,0x390,bodies);
    Put(world,0xD8,map);Put(world,0xE4,1u);Put(map,8,props);
    Put(props,8,bits);Put(props,0x18,bodies);Put(props,0x20,owners);
    for(auto& obj:object)Put(obj,0,slots);
    object[0][kDead]=1;
#ifdef EDF6_TEST_AIRCRAFT_CLASS
    Name observed{};
    NameOwner(object[0],observed.cls,observed.sgo);
    CHECK(std::string(observed.cls)=="Test");
    const std::string file=observed.sgo;
    flightTable=slots;
    NameOwner(object[0],observed.cls,observed.sgo);
    CHECK(std::string(observed.cls)=="EDF6VC_FixedWing" && file==observed.sgo);
#endif
    for(unsigned i=0;i<bodies;++i) {
        Put(data[i],0x50,0xB3000000u+i);data[i][0x88]=1;
        Put(data[i],0x54,8u);Put(data[i],0x80,i);
        Put(moves[i],0x4C,17); // packed solver index, not shared island 17
        Put(rests[i],0x10,-1);
        owners[i]=object[i&1];bits[i/32]|=1u<<(i%32);
    }
    const auto snapshot=std::vector<unsigned char>(&data[0][0],&data[0][0]+sizeof data);
    LARGE_INTEGER begin,end,hz;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&begin);
    perfwake::Choose(world);
    QueryPerformanceCounter(&end);
    const auto ms=1000.*double(end.QuadPart-begin.QuadPart)/double(hz.QuadPart);
    std::printf("perf_wake selection 8000 bodies: %.3f ms\n",ms);
    CHECK(logText.find("PERF BODIES WATCH round=1 count=8")!=std::string::npos);
    CHECK(!std::memcmp(data,snapshot.data(),sizeof data));
    // Mission reset revokes an incomplete round and starts a new one.
    ++missionId;
    logText.clear();
    Put(world,0x40,9u);
    bits[0]&=~(1u<<6);  // body 6 has no owner
    Put(data[3],0x80,1u); // share motion 1
    Put(data[5],0x54,12u); // keyframed body
    Put(data[7],0x54,9u); // fixed body
    Put(moves[8],0x70,0.1f); // not still
    Put(rests[0],0x10,0);Put(rests[1],0x10,0);
    auto* writer=world+0x18;
    AfterStep({});
    CHECK(logText.find("PERF BODIES WATCH round=1 count=6")!=std::string::npos);
    const float value[4]={1,2,3,0},at[4]={3,4,5,0};
    constexpr unsigned id=0xB3000002;
    for(unsigned i:{21u,22u,24u,25u}) {
        vector(i)(writer,id,value,7);
        CHECK(called.receiver==writer && called.id==id && called.first==value && called.mode==7);
    }
    point(writer,id,value,at,23);
    CHECK(called.receiver==writer && called.id==id && called.first==value && called.second==at && called.mode==23);
    CHECK(!activate(writer,id,1) && called.mode==1);
    CHECK(activate(writer,id,0) && called.id==id);
    for(int i=0;i<6;++i)vector(21)(writer,id,value,-1);
    vector(21)(world,id,value,5);
    vector(21)(writer,0xB4000002,value,9);
    CHECK(called.count==15);
    for(unsigned i=0;i<120;++i) {
        if(i==61)Put(data[4],0x50,0xB4000004u);
        if(i==31)Put(data[6],0x54,0u);
        rests[0][0xB]=static_cast<unsigned char>(i%5);
        rests[6][0xB]=0xFF;
        Put(world,0x630,100u+i);
        AfterStep({});
    }
#ifdef EDF6_TEST_AIRCRAFT_CLASS
    CHECK(WakeLine("B3000000").find("class=EDF6VC_FixedWing")!=std::string::npos);
#endif
    CHECK(WakeLine("B3000000").find("mates=120")!=std::string::npos);
    CHECK(WakeLine("B3000000").find("fate=island gone=0")!=std::string::npos);
    CHECK(WakeLine("B3000001").find("fate=alive")!=std::string::npos);
    CHECK(WakeLine("B3000002").find("writes=7,1,1,1,1,1")!=std::string::npos);
    CHECK(WakeLine("B3000002").find("mates=0")!=std::string::npos);
    CHECK(WakeLine("B3000002").find("fate=written")!=std::string::npos);
    CHECK(WakeLine("B3000004").find("steps=61")!=std::string::npos && WakeLine("B3000004").find("gone=1")!=std::string::npos);
    CHECK(WakeLine("B3000006").find("class=none sgo=-")!=std::string::npos);
    CHECK(WakeLine("B3000006").find("asleep=89 never=120")!=std::string::npos);
    CHECK(WakeLine("B3000006").find("fate=sleepable")!=std::string::npos);
    CHECK(WakeLine("B3000005").empty() && WakeLine("B3000007").empty() && WakeLine("B3000008").empty());
    ++missionId;
    logText.clear();AfterStep({});
    Put(manager,0x390,1u);
    AfterStep({});AfterStep({});Report();
    CHECK(logText.find("PERF BODIES WAKE FAULT")!=std::string::npos);
    CHECK(logText.find("PERF BODIES FAULT")==std::string::npos);
    CHECK(logText.find("PERF BODIES total=")!=std::string::npos);
    CHECK(activate(writer,id,0));
    Put(image,0x20B2958,std::uintptr_t{0});
    AfterStep({});
}
}  // namespace

int main() {
    CheckCommandPairs();
    CheckClock();
    CheckTally();
    CheckSweep();
    CheckLimits();
    CheckProbes();
    CheckWatch();
    CheckWatchGaps();
    CheckGroups();
    CheckCaches();
    CheckCacheClasses();
    CheckRead();
    CheckWake();
    std::printf("perf_bodies: %u checks passed\n",checks);
}
