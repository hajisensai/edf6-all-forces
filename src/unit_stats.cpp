#include "unit_stats.h"
#include "unit_stats_logic.h"
#include "aircraft_class.h"
#include "damagestats.h"
#include "edf_layout.h"
#include "edf/step_objects.h"
#include "edf/world_tables.h"
#include "gravity.h"
#include "heli.h"
#include "jet.h"
#include "layout.h"
#include "npcai.h"
#include "objref.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene.h"
#include "vhud.h"
#include <cmath>

namespace crew::unitstats {
bool active=false;
Execution execution{};
namespace {
using Byte=unsigned char;
Table table{};
unsigned live[kCapacity]{},liveCount=0;
struct Window {
    unsigned segment,phase,length,steps,units,enemyUnits,lines,lost;
    bool split;
    Totals friendly,enemy;
    Deaths deaths;
    long long ticks;
};
Window w{};
Clock clock{};
unsigned alive[static_cast<unsigned>(Kind::count)]{},cursor[30]{};
double tickMs=0;
long long Tick() noexcept {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
void Moved(const float* off) noexcept {
    if(active)for(auto& r:table.rows)if(r.object)AddOffset(r.from,off);
}
OriginShiftHook shift(Moved);
const float* Position(const Byte* o) noexcept { return reinterpret_cast<const float*>(o+kPosition); }

void Observe(Track& r,const Byte* o,float hp,bool dead,dmgstat::Side side=dmgstat::Side::world,
             const Byte* attacker=nullptr) noexcept {
    unsigned steps;
    if(!ObserveHealth(r,clock.elapsed,hp,dead,w.deaths,steps,side,attacker))return;
    if(w.lines++<32)Log("PERF UNITKILL kind=%u team=%d steps=%u",static_cast<unsigned>(r.kind),At<int>(o,kTeam),steps);
    else ++w.lost;
}
Kind Classify(const Byte* o,bool listedEnemy) noexcept {
    if(listedEnemy)return Kind::enemy;
    if(IsSoldierClassLive(o)) {
        if(!IsAnyPlayer(o))return Kind::soldier;
    } else if(KnownVehicleVtable(At<const void*>(o,0)) || aircraft::Dedicated(o)) {
        return IsHelicopter(o) || IsJet(o) || aircraft::Dedicated(o) ? Kind::air : Kind::ground;
    } else if(gravity::IsA(o,0x203B5B0))return Kind::humanoid;
    return Kind::count;
}
void Scan(const void* object,bool enemy) noexcept {
    const auto* o=static_cast<const Byte*>(object);
    if(!o || o[kDead])return;
    table.Register(o,ObjRef::Of(o).ctrl,Classify(o,enemy),clock.elapsed,Position(o),At<float>(o,kHp),false);
}
void Enemy(void*,const void* object,const float*) noexcept { Scan(object,true); }
void __fastcall Ignore(void*,unsigned) noexcept {}
void __fastcall Friend(void*,void* object) noexcept { Scan(object,false); }
void Gather() noexcept {
    const auto team=player.at ? player.team : kTeamFriend;
    auto* manager=At<void*>(image,edf::kTeamManager);
    if(!manager || team<0 || team>=enemypoints::kMaxTeam)return;
    VisitEnemiesOf(team,Enemy,nullptr);
    static const void* const methods[]={reinterpret_cast<const void*>(&Ignore),reinterpret_cast<const void*>(&Friend)};
    struct Visitor { const void* const* vtable; } visitor{methods};
    using Walk=void(__fastcall*)(void*,std::int32_t,void*);
    reinterpret_cast<Walk>(image+0x5E11D0)(manager,team,&visitor);
    // Rebuild only at registration time; a step visits the compact set, not the registry.
    liveCount=0;
    for(unsigned i=0;i<kCapacity;++i) {
        const auto& r=table.rows[i];
        if(r.object && !r.dead && clock.elapsed-r.seen<kExpiry)live[liveCount++]=i;
    }
}
bool Moving(const Byte* o,Kind kind) noexcept {
    if(kind==Kind::soldier) {
        const auto* m=reinterpret_cast<const float*>(o+0xD50);
        return !At<const void*>(o,0x1548) && m[0]*m[0]+m[1]*m[1]+m[2]*m[2]>0.3f*0.3f;
    }
    const auto* vt=At<const Byte*>(o,0);
    if(vt==image+0x17D98C8)return std::fabs(At<float>(o,0x1618))>0.3f;
    if(vt==image+kVt502)return std::fabs(At<float>(o,0x15F8))>0.3f;
    return SeatCount(o) && std::fabs(At<float>(SeatAt(const_cast<Byte*>(o),0),0x2C4))>0.3f;
}
void Sample(Track& r,const float* p,unsigned& rays) noexcept {
    const float top[]={p[0],p[1]+60,p[2]},bottom[]={p[0],p[1]-60,p[2]};
    float hit[3];
    ++rays;
    const float height=MapFixedRay(top,bottom,hit)>=0 ? hit[1]-p[1] : 0;
    bool roof=false;
    if(height>=1.5f){++rays;roof=MapFixedRay(p,top,hit)>=0;}
    if(Below(r,height,roof))++w.friendly.below;
}
void Measure() noexcept {
    std::memset(alive,0,sizeof alive);
    stepobj::Batch snapshot;
    const bool batch=stepobj::BeginBatch(snapshot);
    const unsigned lane=(clock.elapsed-1)%30;
    unsigned rays=0;
    // Rotate the first row in an overloaded lane so its tail is not permanently starved.
    unsigned next=cursor[lane]<liveCount ? cursor[lane] : 0;
    for(unsigned n=0;n<liveCount;++n) {
        const unsigned i=live[next++];
        if(next==liveCount)next=0;
        auto& r=table.rows[i];
        if(!r.object || r.dead || clock.elapsed-r.seen>=kExpiry)continue;
        const auto* o=static_cast<const Byte*>(r.object);
        if(batch) {
            if(snapshot.ControlOf(o)!=r.ctrl || (o[objref::kObjectFlags]&objref::kRemoved))continue;
        } else if(!objref::Exists({o,r.ctrl}))continue;
        Observe(r,o,At<float>(o,kHp),o[kDead]!=0);
        if(r.dead)continue;
        ++alive[static_cast<unsigned>(r.kind)];
        if(r.kind==Kind::enemy){++w.enemyUnits;continue;}
        ++w.units;
        if(r.kind==Kind::air)continue;
        const float* p=Position(o);
        if((r.kind==Kind::ground || r.kind==Kind::soldier) && Stuck(r,clock.elapsed,p,Moving(o,r.kind)))++w.friendly.stuck;
        if(i%30==lane && rays<=38) {
            Sample(r,p,rays);
            cursor[lane]=next;
        }
    }
    if(batch)stepobj::EndBatch(snapshot);
}
void Print(unsigned elapsed) noexcept {
    const auto& f=w.friendly;
    const auto& e=w.enemy;
    const char* tag=w.length && w.phase+1==kWarm ? "UNITWARM" : "UNITSTATS";
    Log("PERF %s t=%u side=%s hitsF=%u hitsE=%u dmgF=%.0f dmgE=%.0f unitsec=%.0f below=%u stuck=%u "
        "seg=%u phase=%u length=%u steps=%u unitsF=%u unitsE=%u killsF=%u killsE=%u teamkill=%u other=%u "
        "lost=%u ms=%.4f dispatched=%u used=%u castused=%u faults=%u disabled=%u",
        tag,elapsed/60,w.split ? "split" : "stock",f.hits,e.hits,f.damage,e.damage,w.units/60.0,f.below,f.stuck,
        w.segment,w.phase+1,w.length,w.steps,w.units,w.enemyUnits,w.deaths.friendly,w.deaths.enemy,
        w.deaths.teamkill,w.deaths.other,w.lost+table.lost,w.ticks*tickMs/w.steps,
        execution.dispatched,execution.used,execution.castused,execution.faults,unsigned(execution.disabled));
}
} // namespace

void Reset() noexcept {
    if(!active)return;
    active=false;clock={};liveCount=0;w={};execution={};
    std::memset(&table,0,sizeof table);
    std::memset(cursor,0,sizeof cursor);
}
void Step(std::uint32_t now,unsigned segment,bool split,unsigned phase,unsigned length) noexcept {
    const auto start=Tick();
    if(!active) {
        LARGE_INTEGER hz;
        QueryPerformanceFrequency(&hz);
        tickMs=1000.0/static_cast<double>(hz.QuadPart);
        active=true;
    }
    const unsigned elapsed=clock.elapsed;
    if(!clock.Advance(now))return;
    const bool changed=w.steps && (segment!=w.segment || split!=w.split || length!=w.length || phase!=w.phase+1);
    if(w.steps && (elapsed%kReport==0 || changed || (w.length && w.phase+1==kWarm)))Print(elapsed);
    if(w.steps && elapsed%kReport==0)
        Log("PERF UNITALIVE t=%u soldier=%u humanoid=%u ground=%u air=%u enemy=%u",
            elapsed/60,alive[0],alive[1],alive[2],alive[3],alive[4]);
    if(changed){w={};execution={};table.lost=0;}
    w.segment=segment;w.split=split;w.phase=phase;w.length=length;w.lines=0;
    if(elapsed%30==0)Gather();
    Measure();
    ++w.steps;
    w.ticks+=Tick()-start;
}
Kind BeforeHit(const Byte* o) noexcept {
    const auto start=Tick();
    const auto classify=[&]() noexcept {
        if(const auto* r=table.Get(o,ObjRef::Of(o).ctrl,clock.elapsed,false))return r->kind;
        if(!stepobj::Reads(o,kTeam+4))return Kind::count;
        const auto* relation=edf::Relations(image,player.at ? player.team : kTeamFriend);
        const auto team=At<std::int32_t>(o,kTeam);
        if(!relation || team<0 || team>=enemypoints::kMaxTeam)return Kind::count;
        if(relation[team]==1)return Classify(o,false); // 0x5E11D0 walks friendly teams only.
        const Byte* head=nullptr;
        std::uint64_t nodes=0;
        if(relation[team]!=enemypoints::kEnemyRelation || !edf::LockList(image,head,nodes) ||
           !ListedEnemy(o,head,relation,nodes))return Kind::count;
        return Classify(o,true);
    };
    const Kind kind=classify();
    w.ticks+=Tick()-start;
    return kind;
}
void Hit(const Byte* o,Kind kind,Byte* attacker,float damage,float hp,bool dead) noexcept {
    if(!active)return;
    const auto start=Tick();
    const auto side=AttackerSide(attacker);
    if(side==dmgstat::Side::enemy || dmgstat::Friendly(side)) {
        auto& totals=side==dmgstat::Side::enemy ? w.enemy : w.friendly;
        ++totals.hits;totals.damage+=damage;
    }
    if(auto* r=table.Register(o,ObjRef::Of(o).ctrl,kind,clock.elapsed,Position(o),hp,true))
        Observe(*r,o,hp,dead,side,attacker);
    w.ticks+=Tick()-start;
}
} // namespace crew::unitstats
