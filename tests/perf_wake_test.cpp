#include "perf_wake_logic.h"
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {
using namespace crew::perfwake;
unsigned checks=0;
#define CHECK(x) do {++checks;if(!(x)){std::fprintf(stderr,"FAIL %s:%d %s\n",__func__,__LINE__,#x);std::exit(1);}}while(false)

void History() {
    Track t{};
    for(unsigned n:{1u,2u,3u,0u,1u,2u})Add(t,{true,true,std::uint8_t(n),-1,0,.002f*n});
    CHECK(t.seen==6 && t.highest==3 && !t.lowest && t.resets==1 && !t.asleep && !t.never);
    CHECK(t.fastest==.002f*3);
    t={};
    for(int i=0;i<10;++i)Add(t,{true,i!=5,255,1,unsigned(i>5),0.f});
    CHECK(t.never==10 && !t.resets && t.asleep==1 && t.islandMates==4 && t.lowest==255);
    Add(t,{true,true,0,1,0,0.f});
    CHECK(!t.resets && !t.lowest && t.highest==255);
    Add(t,{});
    Add(t,{true,true,5,1,1,.5f});
    CHECK(t.gone && t.seen==11 && !t.fastest && t.islandMates==4);
    t={};
    for(unsigned i=0;i<kSteps+3;++i)Add(t,{true,true,4,-1,0,1.f});
    CHECK(t.seen==120 && Judge(t,0)==Fate::sleepable);
}
void Decisions() {
    Track t{};
    CHECK(Judge(t,0)==Fate::unknown);
    t.seen=120;t.owned=true;
    CHECK(Judge(t,12)==Fate::alive);
    t.dead=true;
    CHECK(Judge(t,12)==Fate::written);
    CHECK(Judge(t,11)==Fate::unknown);
    t.owned=false;t.dead=false;t.never=59;t.resets=1;
    CHECK(Judge(t,0)==Fate::unknown);
    t.never=60;
    CHECK(Judge(t,0)==Fate::sleepable);
    CHECK(Judge(t,12)==Fate::written);
    t.never=0;t.resets=12;t.islandMates=59;
    CHECK(Judge(t,0)==Fate::unknown);
    t.islandMates=60;
    CHECK(Judge(t,0)==Fate::islandHeld);
    t.resets=11;
    CHECK(Judge(t,0)==Fate::unknown);
    t.resets=0;t.highest=1;
    CHECK(Judge(t,0)==Fate::sleepable);
    t.highest=0;
    CHECK(Judge(t,0)==Fate::unknown);
    t.seen=61;t.never=30;
    CHECK(Judge(t,6)==Fate::unknown && Judge(t,7)==Fate::written);
    t.never=31;
    CHECK(Judge(t,6)==Fate::sleepable);
}
void Sampling() {
    Candidate sample[160]{};
    CHECK(!ChooseSlots(nullptr,0).count);
    for(unsigned i=0;i<20;++i)sample[i]={7,30-i,i<10};
    sample[20]={9,32,true};sample[21]={4,105,true};sample[22]={9,34,true};
    sample[23]={3,130,true};
    const auto picked=ChooseSlots(sample,24);
    CHECK(picked.count==12 && picked.items[0].crowd==10 && picked.items[0].index==21);
    CHECK(picked.items[1].index==24 && picked.items[2].index==27 && picked.items[3].index==30);
    CHECK(picked.items[4].index==32 && picked.items[4].crowd==2 && picked.items[5].index==34);
    CHECK(picked.items[6].index==130 && picked.items[7].index==105);
    CHECK(picked.items[8].index==11 && picked.items[8].crowd==10 && picked.items[11].index==20);
    // 80 live singleton classes cannot take the lone spent class's slot.
    for(unsigned i=0;i<80;++i)sample[i]={80-i,i,false};
    sample[80]={0,333,true};
    const auto many=ChooseSlots(sample,81);
    CHECK(many.count==64 && many.items[0].index==333 && many.items[1].index==79 && many.items[63].index==17);
}
void Observers() {
    WriteCounts writes;
    writes.Begin();
    const unsigned a=writes.Register(0u),b=writes.Register(0xFF000000u);
    CHECK(a!=~0u && b!=~0u && a!=b && writes.Register(0u)==~0u);
    writes.Record(3,0,0,0x101);
    CHECK(writes.Read(a).Total()==0);
    writes.Publish(3);
    writes.Record(4,0,1,0x100);
    writes.Record(3,0x01000000u,1,0x200);
    writes.Record(3,0,kOps,0x300);
    CHECK(writes.Read(a).Total()==0 && writes.Read(b).Total()==0);
    std::thread workers[4];
    for(unsigned i=0;i<4;++i)workers[i]=std::thread([&writes,i] {
        for(unsigned k=0;k<1000;++k)writes.Record(3,0,i,i+1);
    });
    for(auto& thread:workers)thread.join();
    writes.Record(3,0,5,99);
    writes.Record(3,0,4,0);
    auto counts=writes.Read(a);
    CHECK(counts.Total()==4002 && counts.writes[4]==1 && counts.writes[5]==1);
    std::sort(counts.writers,counts.writers+4);
    for(unsigned i=0;i<4;++i)CHECK(counts.writes[i]==1000 && counts.writers[i]==i+1);
    writes.Stop();writes.Record(3,0,1,5);
    CHECK(writes.Read(a).Total()==4002);
    writes.Begin();
    const auto c=writes.Register(0u);
    writes.Publish(4);
    writes.Record(3,0,1,155);
    writes.Record(4,0,2,156);
    CHECK(writes.Read(c).Total()==1 && writes.Read(c).writers[0]==156 && !writes.Read(c).writers[1]);
}
}
int main() {
    History();
    Decisions();
    Sampling();
    Observers();
    std::printf("perf_wake: %u checks passed\n",checks);
}
