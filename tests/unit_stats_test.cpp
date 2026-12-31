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
void Attribution() {
    using dmgstat::Side;
    constexpr int teams=8;
    const auto classify=[](int team){return team==2 ? Side::ally : Side::enemy;};
    unsigned reads=0;
    const auto released=[&](){++reads;return -1;};
    const Origin round{Side::squad,2};
    const auto tagged=ResolveOrigin(&round,1,teams,released,classify);
    const auto untagged=ResolveOrigin(nullptr,1,teams,released,classify);
    CHECK(tagged.side==Side::squad && tagged.team==2 && !reads);
    CHECK(untagged.side==Side::enemy && !reads);
    CHECK(ResolveOrigin(nullptr,-1,teams,[]{return 2;},classify).side==Side::ally);
    CHECK(ResolveOrigin(nullptr,teams,teams,[]{return 2;},classify).side==Side::ally);
    CHECK(ResolveOrigin(nullptr,-1,teams,released,classify).side==Side::world);
    Totals friendly{},enemy{};
    AddDamage(friendly,enemy,tagged.side,40);
    AddDamage(friendly,enemy,untagged.side,12);
    CHECK(friendly.hits==1 && friendly.damage==40 && enemy.hits==1 && enemy.damage==12);
    int row[enemypoints::kMaxTeam]{};
    row[1]=2;row[2]=2;row[7]=1;
    const auto kill=[&](Kind kind,int team,Origin origin,const void* attacker) {
        Track victim{};
        victim.object=objects[0];victim.kind=kind;
        Deaths deaths{};
        const auto attack=AttackOf(origin,attacker,team,row,teams);
        deaths.Record(victim,attack);
        return deaths;
    };
    CHECK(kill(Kind::enemy,1,tagged,nullptr).friendly==1);
    CHECK(kill(Kind::ground,2,untagged,nullptr).enemy==1);
    CHECK(kill(Kind::enemy,1,{Side::enemy,7},objects[1]).other==1);
    CHECK(kill(Kind::enemy,7,{Side::enemy,7},objects[1]).teamkill==1);
    row[1]=1;
    CHECK(kill(Kind::enemy,1,{Side::squad,2},objects[1]).teamkill==1);
    CHECK(kill(Kind::ground,2,{Side::world,5},objects[1]).other==1);
    static HitCache cache{};
    float p[3]{};
    table.Register(objects[0],objects[0],{Kind::ground,2},1,p,100,false);
    const auto abandoned=cache.Lookup(table,objects[0],objects[0],5,2,[&](bool known) {
        return TargetKind(5,row,teams,known,[]{return Kind::ground;},[]{return false;});
    });
    CHECK(abandoned==Kind::other && kill(abandoned,5,{Side::enemy,1},objects[1]).other==1);
    auto* vehicle=table.Register(objects[0],objects[0],{abandoned,5},2,p,0,true);
    CHECK(vehicle && vehicle->kind==Kind::other && vehicle->team==5 && vehicle->born==2);
    CHECK(TargetKind(3,row,teams,false,[]{return Kind::soldier;},[]{return false;})==Kind::other);
    CHECK(TargetKind(3,row,teams,false,[]{return Kind::count;},[]{return false;})==Kind::count);
    row[1]=row[7]=2;
    unsigned walks=0;
    const auto lookup=[&](unsigned ctrl,int team,unsigned now) {
        return cache.Lookup(table,objects[2],objects[ctrl],team,now,[&](bool known) {
            return TargetKind(team,row,teams,known,[]{return Kind::count;},[&](){++walks;return now==3;});
        });
    };
    lookup(3,1,2);lookup(3,1,2);
    CHECK(walks==1 && !table.Get(objects[2],objects[3],2,false));
    lookup(4,1,2);lookup(4,7,2);CHECK(lookup(4,7,3)==Kind::enemy);
    CHECK(lookup(4,7,3)==Kind::enemy);
    CHECK(walks==4);
    std::memset(&table,0,sizeof table);
}
void Damage() {
    using dmgstat::Side;
    float p[3]{};
    Deaths deaths{};
    unsigned steps=99;
    const auto kill=[&](unsigned i,Kind kind,Side side,const void* attacker,bool ff=false) {
        auto* r=table.Register(objects[i],objects[i],{kind,kind==Kind::enemy ? 1 : 2},315,p,0,true);
        CHECK(r && r->firstHitSet && r->firstHit==315 && r->hp==0);
        CHECK(ObserveHealth(*r,315,0,true,deaths,steps,{side,attacker,ff}) && steps==0);
        CHECK(!ObserveHealth(*r,316,0,true,deaths,steps));
    };
    kill(0,Kind::enemy,Side::squad,objects[8]);
    kill(1,Kind::soldier,Side::enemy,objects[8]);
    CHECK(deaths.friendly==1 && deaths.enemy==1 && !deaths.teamkill && !deaths.other);
    kill(2,Kind::ground,Side::myVehicle,objects[8],true);
    kill(3,Kind::enemy,Side::enemy,objects[8],true);
    CHECK(deaths.friendly==1 && deaths.enemy==1 && deaths.teamkill==2);
    kill(4,Kind::enemy,Side::enemy,objects[4],true);
    kill(5,Kind::air,Side::world,nullptr);
    CHECK(deaths.teamkill==2 && deaths.other==2);
    auto* r=table.Register(objects[6],objects[6],{Kind::soldier,2},315,p,100,false);
    CHECK(r && !ObserveHealth(*r,316,0,true,deaths,steps) && deaths.other==3);
    r=table.Register(objects[7],objects[7],{Kind::enemy,1},315,p,90,true);
    CHECK(r && !ObserveHealth(*r,315,90,false,deaths,steps,{Side::me,objects[8]}));
    for(unsigned now:{315u,330u}) {
        CHECK(table.Register(objects[7],objects[7],{Kind::enemy,1},now,p,90,false)==r);
        CHECK(r->firstHitSet && r->firstHit==315);
    }
    CHECK(ObserveHealth(*r,334,0,true,deaths,steps) && steps==19 && deaths.other==4);
    CHECK(deaths.friendly==1 && deaths.enemy==1);
    CHECK(!table.Register(objects[8],objects[8],{Kind::count,-1},335,p,0,true));
    std::memset(&table,0,sizeof table);
}
void EnemyScope() {
    using namespace enemypoints;
    alignas(16) unsigned char head[16]{},node[32]{},target[48]{},enemy[0x320]{},building[0x320]{};
    std::int32_t relation[kMaxTeam]{};
    relation[1]=kEnemyRelation;
    edf::Put(head,0,node);edf::Put(node,0,head);edf::Put(node,kNodeTarget,target);
    edf::Put(target,kTargetObject,enemy);
    edf::Put(enemy,edf::kTeam,1);edf::Put(building,edf::kTeam,1);
    target[kTargetValid]=target[kTargetLockable]=1;
    CHECK(ListedEnemy(enemy,head,relation,1));
    CHECK(!ListedEnemy(building,head,relation,1));
    target[kTargetLockable]=0;
    CHECK(!ListedEnemy(enemy,head,relation,1));
    target[kTargetLockable]=1;
    relation[1]=1;
    CHECK(!ListedEnemy(enemy,head,relation,1));
}
void Pause() {
    Clock time{};
    float p[3]{};
    CHECK(time.Advance(0));
    auto* r=table.Register(objects[0],objects[0],{Kind::ground,2},time.elapsed,p,100,false);
    CHECK(r && r->movedAt==1);
    for(unsigned i=1;i<=250;++i) {
        CHECK(time.Advance(i));
        if(i%30==0)CHECK(table.Register(objects[0],objects[0],{Kind::ground,2},time.elapsed,p,100,false)==r);
        CHECK(!Stuck(*r,time.elapsed,p,true));
    }
    CHECK(table.Register(objects[0],objects[0],{Kind::ground,2},time.elapsed,p,70,true)==r);
    CHECK(!time.Advance(250) && time.Advance(311) && time.elapsed==252);
    CHECK(!Stuck(*r,time.elapsed,p,true));
    unsigned steps=99;
    CHECK(Health(*r,time.elapsed,0,true,steps) && steps==1);
    CHECK(table.Get(objects[0],objects[0],time.elapsed+118,false)==r);
    CHECK(!table.Get(objects[0],objects[0],time.elapsed+119,false));
    std::memset(&table,0,sizeof table);
}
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
unsigned discarded[3]{};
void DiscardFirst(unsigned i) noexcept { ++discarded[i]; }
void DiscardLast(unsigned i) noexcept { ++discarded[2+i]; }
void RejectBatch() {
    const Batch batches[]={{"a",nullptr,nullptr,DiscardFirst},{"b",nullptr,nullptr,DiscardLast}};
    const AuditCounts before{1,2};
    for(AuditCounts after:{AuditCounts{1,2},AuditCounts{2,2},AuditCounts{1,3}}) {
        Work work{batches,2,Span{{0,2,3}}};
        bool disabled=false;
        CHECK(!work.Finish(disabled,after.Changed(before)));
        const bool corrupt=after.torn>1 || after.overrun>2;
        CHECK(disabled==corrupt);
        for(auto& n:discarded){CHECK(n==unsigned(corrupt));n=0;}
    }
}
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
    Attribution();Damage();EnemyScope();Pause();Identity();Movement();CheckAudit();RejectBatch();
    std::printf("unit_stats %u checks\n",checks);
}
