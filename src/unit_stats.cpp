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
namespace {
using Byte=unsigned char;
Table table{};
unsigned live[kCapacity]{},liveCount=0;
struct Window {
    unsigned segment,phase,length,steps,units,enemyUnits,lines,lost;
    bool split;
    Totals friendly,enemy;
    long long ticks;
};
Window w{};
std::uint32_t step=0;
unsigned elapsed=0,alive[static_cast<unsigned>(Kind::count)]{},cursor[30]{};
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

void Observe(Track& r,const Byte* o,float hp,bool dead) noexcept {
    unsigned steps;
    if(!Health(r,step,hp,dead,steps))return;
    ++(r.kind==Kind::enemy ? w.friendly : w.enemy).killed;
    if(w.lines++<32)Log("PERF UNITKILL kind=%u team=%d steps=%u",static_cast<unsigned>(r.kind),At<int>(o,kTeam),steps);
    else ++w.lost;
}
void Register(const Byte* o,Kind kind) noexcept {
    if(!o || o[kDead])return;
    auto* r=table.Get(o,ObjRef::Of(o).ctrl,step,true);
    if(!r)return;
    if(r->born==step || r->dead || r->kind!=kind) {
        r->kind=kind;r->hp=At<float>(o,kHp);
        r->dead=r->firstHitSet=r->belowCounted=r->stuckCounted=false;
        r->below=r->stuck=0;
        Anchor(*r,step,Position(o));
    }
    r->seen=step;
}
void Enemy(void*,const void* object,const float*) noexcept { Register(static_cast<const Byte*>(object),Kind::enemy); }
void __fastcall Ignore(void*,unsigned) noexcept {}
void __fastcall Friend(void*,void* object) noexcept {
    const auto* o=static_cast<const Byte*>(object);
    if(!o || o[kDead])return;
    if(IsSoldierClassLive(o)) {
        if(!IsAnyPlayer(o))Register(o,Kind::soldier);
    } else if(KnownVehicleVtable(At<const void*>(o,0)) || aircraft::Dedicated(o)) {
        Register(o,IsHelicopter(o) || IsJet(o) || aircraft::Dedicated(o) ? Kind::air : Kind::ground);
    } else if(gravity::IsA(o,0x203B5B0))Register(o,Kind::humanoid);
}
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
        if(r.object && !r.dead && step-r.seen<kExpiry)live[liveCount++]=i;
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
    const unsigned lane=elapsed%30;
    unsigned rays=0;
    // Rotate the first row in an overloaded lane so its tail is not permanently starved.
    unsigned next=cursor[lane]<liveCount ? cursor[lane] : 0;
    for(unsigned n=0;n<liveCount;++n) {
        const unsigned i=live[next++];
        if(next==liveCount)next=0;
        auto& r=table.rows[i];
        if(!r.object || r.dead || step-r.seen>=kExpiry)continue;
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
        if((r.kind==Kind::ground || r.kind==Kind::soldier) && Stuck(r,step,p,Moving(o,r.kind)))++w.friendly.stuck;
        if(i%30==lane && rays<=38) {
            Sample(r,p,rays);
            cursor[lane]=next;
        }
    }
    if(batch)stepobj::EndBatch(snapshot);
}
void Print() noexcept {
    const auto& f=w.friendly;
    const auto& e=w.enemy;
    const char* tag=w.length && w.phase+1==kWarm ? "UNITWARM" : "UNITSTATS";
    Log("PERF %s t=%u side=%s hitsF=%u hitsE=%u dmgF=%.0f dmgE=%.0f unitsec=%.0f below=%u stuck=%u "
        "seg=%u phase=%u length=%u steps=%u unitsF=%u unitsE=%u killsF=%u killsE=%u lost=%u ms=%.4f",
        tag,elapsed/60,w.split ? "split" : "stock",f.hits,e.hits,f.damage,e.damage,w.units/60.0,f.below,f.stuck,
        w.segment,w.phase+1,w.length,w.steps,w.units,w.enemyUnits,f.killed,e.killed,w.lost+table.lost,
        w.ticks*tickMs/w.steps);
}
} // namespace

void Reset() noexcept {
    if(!active)return;
    active=false;elapsed=liveCount=0;w={};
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
    if(w.steps && step==now)return;
    const bool changed=w.steps && (segment!=w.segment || split!=w.split || length!=w.length || phase!=w.phase+1);
    if(w.steps && (elapsed%kReport==0 || changed || (w.length && w.phase+1==kWarm)))Print();
    if(w.steps && elapsed%kReport==0)
        Log("PERF UNITALIVE t=%u soldier=%u humanoid=%u ground=%u air=%u enemy=%u",
            elapsed/60,alive[0],alive[1],alive[2],alive[3],alive[4]);
    if(changed){w={};table.lost=0;}
    step=now;w.segment=segment;w.split=split;w.phase=phase;w.length=length;w.lines=0;
    if(elapsed%30==0)Gather();
    Measure();
    ++elapsed;++w.steps;
    w.ticks+=Tick()-start;
}
void Hit(const Byte* o,Byte* attacker,float damage,float hp,bool dead) noexcept {
    if(!active)return;
    const auto start=Tick();
    const auto side=AttackerSide(attacker);
    if(side==dmgstat::Side::enemy || dmgstat::Friendly(side)) {
        auto& totals=side==dmgstat::Side::enemy ? w.enemy : w.friendly;
        ++totals.hits;totals.damage+=damage;
    }
    if(auto* r=table.Get(o,ObjRef::Of(o).ctrl,step,false)) {
        if(!r->firstHitSet){r->firstHitSet=true;r->firstHit=step;}
        Observe(*r,o,hp,dead);
    }
    w.ticks+=Tick()-start;
}
} // namespace crew::unitstats
