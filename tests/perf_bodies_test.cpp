#include "perf_bodies.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace {
using namespace crew::perfbodies;
unsigned checks;
#define CHECK(expr) do { ++checks; if(!(expr)){std::fprintf(stderr,"FAIL %s:%d %s\n",__func__,__LINE__,#expr);std::exit(1);} } while(false)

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
    unsigned matrix[16][16]{},boxed=0,total=0,visits=0;
    for(const auto& a:input) {
        if(!a.boxed)continue;
        ++boxed;
        owners[a.owner].owner=a.owner;
        ++owners[a.owner].bodies;
        for(const auto& b:input) {
            if(!b.boxed || b.index<=a.index)continue;
            bool hit=true;
            for(unsigned axis=0;axis<3;++axis) {
                if(std::max(a.lo[axis],b.lo[axis])>std::min(a.hi[axis],b.hi[axis]))hit=false;
                if(!axis && hit)++visits;
            }
            if(!hit || !(a.active || b.active))continue;
            ++total;
            ++owners[a.owner].overlaps;
            if(a.owner==b.owner)++owners[a.owner].self;
            else {
                ++owners[b.owner].overlaps;
                ++matrix[std::min(a.owner,b.owner)][std::max(a.owner,b.owner)];
            }
        }
    }
    std::vector<Pair> pairs;
    for(unsigned i=0;i<16;++i)for(unsigned j=i+1;j<16;++j)
        if(matrix[i][j])pairs.push_back({i,j,matrix[i][j]});
    std::stable_sort(pairs.begin(),pairs.end(),[](Pair a,Pair b){return a.overlaps>b.overlaps;});
    std::stable_sort(owners,owners+16,[](Crowd a,Crowd b){return a.overlaps>b.overlaps;});
    pairs.resize(kBurstPairs);
    Overlaps got{};
    Sweep(input.data(),static_cast<unsigned>(input.size()),got);
    CHECK(!got.cut);
    CHECK(got.bodies==boxed);
    CHECK(got.visits==visits);
    CHECK(got.total==total);
    for(unsigned i=0;i<kBurstOwners;++i) {
        const Crowd expected=owners[i].overlaps ? owners[i] : Crowd{};
        CHECK(got.crowds[i].owner==expected.owner);
        CHECK(got.crowds[i].bodies==expected.bodies);
        CHECK(got.crowds[i].overlaps==expected.overlaps);
        CHECK(got.crowds[i].self==expected.self);
    }
    for(unsigned i=0;i<kBurstPairs;++i) {
        CHECK(got.pairs[i].a==pairs[i].a);
        CHECK(got.pairs[i].b==pairs[i].b);
        CHECK(got.pairs[i].overlaps==pairs[i].overlaps);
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

void CheckTrigger() {
    Trigger t{};
    CHECK(!t.Take(40,0));
    CHECK(!t.Take(41,1));
    CHECK(!t.Take(39.99,2));
    CHECK(!t.Take(40,3));
    CHECK(!t.Take(40,4));
    CHECK(t.Take(40,5));
    for(unsigned n=1;n<12;++n) {
        CHECK(!t.Take(100,n*5000.+4));
        CHECK(t.Take(100,n*5000.+5));
    }
    CHECK(!t.Take(100,60005));
    t.Reset();
    CHECK(!t.Take(40,0));
    CHECK(!t.Take(40,1));
    CHECK(t.Take(40,2));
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
    const auto empty=ReadWorld(world,nullptr,owners,boxes);
    CHECK(empty.total==6);
    CHECK(empty.broadphase==5);
    CHECK(empty.activeReach[3]==3);
    CHECK(owners.rows[0].counts.bodies==5);
    owners.Clear();
    Put(world,0xD8,slots);Put(world,0xE4,1u);
    Put(slots,8,prop);Put(prop,8,&bits);Put(prop,0x18,8u);Put(prop,0x20,objects);
    const float playerPos[3]{};
    const auto t=ReadWorld(world,playerPos,owners,boxes);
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
    static unsigned char keys[kOwners+1];
    for(unsigned i=0;i<kOwners;++i)CHECK(owners.Find(keys+i)==i+1);
    CHECK(owners.Find(keys+kOwners)==kOther);
    CHECK(owners.Find(keys)==1);
    owners.Clear();
}
}  // namespace

int main() {
    CheckTally();
    CheckSweep();
    CheckLimits();
    CheckTrigger();
    CheckRead();
    std::printf("perf_bodies: %u checks passed\n",checks);
}
