#include "unit_step.h"
#include "unit_stats_logic.h"
#include "bullet_world_fixture.h"
#include "edf/origin_shift.h"

using namespace crew::unitstats;
using namespace crew::unitstep;
namespace {
unsigned checks=0;
#define CHECK(x) do {++checks;if(!(x)){std::fprintf(stderr,"failed line %d: %s\n",__LINE__,#x);std::exit(1);}} while(false)
Table table{};
alignas(16) unsigned char objects[kCapacity+1][16]{};
void Identity() {
    auto* r=table.Get(objects[0],objects[1],0,true);
    CHECK(r && !r->firstHitSet);
    r->hp=100;
    unsigned steps=999;
    CHECK(!Health(*r,10,80,false,steps));
    CHECK(!Health(*r,20,40,false,steps));
    CHECK(Health(*r,40,0,true,steps) && steps==30);
    CHECK(!Health(*r,41,0,true,steps));
    r=table.Get(objects[0],objects[2],42,true);
    CHECK(r && !r->firstHitSet && !r->dead && r->born==42);
    CHECK(!table.Get(objects[0],objects[1],42,false));
    r->hp=100;
    CHECK(!Health(*r,43,0,true,steps));
    for(unsigned i=1;i<kCapacity;++i)CHECK(table.Get(objects[i],objects[i],42,true));
    CHECK(!table.Get(objects[kCapacity],objects[0],161,true) && table.lost==1);
    CHECK(table.Get(objects[kCapacity],objects[0],162,true));
    CHECK(!table.Get(objects[1],objects[1],162,false));
}
void Movement() {
    Track r{};
    CHECK(!Below(r,1.49f,false));
    CHECK(!Below(r,1.5f,false));
    CHECK(Below(r,2,false));
    CHECK(!Below(r,2,false));
    CHECK(!Below(r,3,true) && !r.below);
    CHECK(!Below(r,3,false));
    CHECK(!Below(r,0,false));
    CHECK(!Below(r,2,false));
    CHECK(Below(r,2,false));
    float p[3]{};
    for(unsigned i=1;i<300;++i)CHECK(!Stuck(r,i,p,true));
    CHECK(r.stuck==255 && Stuck(r,300,p,true));
    CHECK(!Stuck(r,301,p,true));
    p[0]=1;
    CHECK(!Stuck(r,302,p,true) && r.movedAt==302);
    const float off[]={100,-2,400};
    edf::AddOffset(p,off);edf::AddOffset(r.from,off);
    CHECK(!Stuck(r,601,p,true) && r.movedAt==302);
    CHECK(Stuck(r,602,p,true));
    CHECK(!Stuck(r,603,p,false) && !r.stuckCounted);
}
unsigned char input=0;
Output<unsigned char> reply;
bool marked=false;
void Inputs(AddInput add) noexcept { add(&input,sizeof input); }
bool Guard(unsigned,bool arm) noexcept { return reply.Guard(arm); }
void Item(unsigned i) noexcept {
    marked=onItem;
    if(i==0){++input;reply.after[0]^=1;}
    if(i==2)RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO,0,0,nullptr);
}
void CheckAudit() {
    const Batch batch{"fixture",nullptr,Item,nullptr,Inputs,Guard};
    AuditCounts counts{};
    Audit audit;
    CHECK(!audit.Inspect(batch,0,1,true,counts));
    Work work{&batch,1,Span{{0,1}}};
    Work::AuditRow(&work,0);
    CHECK(marked && !onItem);
    CHECK(audit.Inspect(batch,0,1,false,counts));
    CHECK(counts.torn==1 && counts.overrun==1);
    CHECK(!audit.Inspect(batch,0,1,true,counts));
    work.RunItem(0,1);
    CHECK(!marked && !onItem);
    CHECK(!audit.Inspect(batch,0,1,false,counts));
    CHECK(counts.torn==1 && counts.overrun==1);
    reply.before[63]^=1;
    CHECK(!Guard(0,false));
    work.RunItem<true>(0,2);
    CHECK(marked && !onItem && work.errors==1);
    CHECK(work.faults[0].code==EXCEPTION_INT_DIVIDE_BY_ZERO);
}
}
int main(int argc,char** argv) {
    if(argc<2 || !std::filesystem::is_regular_file(argv[1]))return 77;
    const bulletfixture::Mapping dll(argv[1]);
    const unsigned char walk[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57};
    CHECK(!std::memcmp(dll.Base()+0x5E11D0,walk,sizeof walk));
    Identity();Movement();CheckAudit();
    std::printf("unit_stats %u checks\n",checks);
}
