// The RuneBlade's projectiles at run time (runeblade_proj.h; the flight and the looks runeblade_proj_logic.h).
// Every shape has a finite life (a follower whose Step stops still ends), so none outlives its moment by more than its
// own envelope.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "runeblade_proj.h"
#include "runeblade_proj_logic.h"
#include "runeblade_fx.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "heli.h"
#include "memory.h"
#include "objref.h"
#include "plugin_log.h"
#include "scene.h"
#include "origin_shift.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace crew::runeblade::proj {
namespace {
constexpr std::size_t kLook=0x1240;   // the soldier's smoothed look (runeblade_melee.cpp)

struct Flying {
    Bolt b;
    WeakRef owner{},target{};
    float damage=0.0f;
    std::int32_t team=0;
    sh::Handle head=0,trail=0;
};
struct ArraySet { WeakRef owner{}; sh::Handle rune[kArraysMost]{},star[kArraysMost]{}; int count=0; };
struct Ring { WeakRef owner{}; sh::Handle disc=0,glow=0,trail=0; int left=0; };
struct MarkOn { WeakRef enemy{}; V3 offset{}; sh::Handle h=0; int left=0; };
// An R3 bolt's mark: its burst kBoltMarkDelay frames on, where its enemy is then (the thrower's damage; 0: a peer's look).
struct BoltMarkOn { WeakRef owner{},enemy{}; V3 offset{}; sh::Handle h=0; int left=0; float damage=0.0f; };

std::vector<Flying> bolts;
// The room's origin moved: the positions kept here over a frame move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Flying& f:bolts)if(f.b.live)f.b.pos=Add(f.b.pos,{off[0],off[1],off[2]});
});
std::vector<ArraySet> arrays;
std::vector<Ring> rings;
std::vector<MarkOn> marks;
std::vector<BoltMarkOn> boltMarks;
ULONGLONG lastFrame=0;
bool spawnFailedLogged=false,blastFailedLogged=false;

// The enemies of one side this frame (their lock points), gathered once a frame per side asked.
struct Point { const void* obj; V3 at; };
struct Side { std::int32_t team; std::vector<Point> points; };
std::vector<Side> sides;
void Gather(void* ctx,const void* object,const float* aim) noexcept {
    if(!object || !aim)return;
    static_cast<std::vector<Point>*>(ctx)->push_back({object,{aim[0],aim[1],aim[2]}});
}
const std::vector<Point>& EnemiesOf(std::int32_t team) noexcept {
    for(const Side& s:sides)if(s.team==team)return s.points;
    sides.push_back({team,{}});
    VisitEnemiesOf(team,&Gather,&sides.back().points);
    return sides.back().points;
}

template<class D> sh::Handle Spawn(const D& d) noexcept {
    const sh::Handle h=sh::Spawn(d);
    if(!h && !spawnFailedLogged){spawnFailedLogged=true;Log("RUNEBLADE projectiles: gpufx refused a shape (GpuFx off?): R3 / M3 are not drawn");}
    return h;
}
void Move(sh::Handle h,V3 p) noexcept { if(h){const float a[3]={p.x,p.y,p.z};sh::Move(h,a);} }
void Drop(sh::Handle& h) noexcept { if(h){sh::Release(h);h=0;} }
void Face(sh::Handle h,V3 n) noexcept { if(h){const float a[3]={n.x,n.y,n.z};sh::SetNormal(h,a);} }
V3 PosOf(const void* o) noexcept {
    const float* p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(o)+kPosition);
    return {p[0],p[1],p[2]};
}
float YawOf(const void* o) noexcept {
    const float y=At<float>(o,kLook+4);
    return std::isfinite(y) ? y : 0.0f;
}
bool Present(const WeakRef& r) noexcept { return r && objref::Exists(r); }

// A bolt's burst at `at`: the thrower's area hit (a quiet blast: no stock explosion; none on a peer's machine, its damage 0),
// the hit's rune on every machine.
void Burst(const WeakRef& owner,float damage,V3 at) noexcept {
    const Hit h{at,kBoltBurst,damage,Arm::septenary,Effect::bolt,0};
    if(damage>0.0f && Present(owner)) {
        const float p[3]={at.x,at.y,at.z};
        if(!edf41c::QuietBlast(owner.Obj(),p,kBoltBurst,damage) && !blastFailedLogged) {
            blastFailedLogged=true;
            Log("RUNEBLADE R3's burst (GrenadeBullet01) was not made: the bolts do nothing");
        }
    }
    fx::OnHit(h);
}
// The bolt ends on `enemy` (marked: its burst later, where it is then) or on the map (null: its burst now).
void EndBolt(Flying& f,V3 at,const void* enemy) noexcept {
    f.b.live=false;
    if(!enemy){Burst(f.owner,f.damage,at);return;}
    BoltMarkOn m;m.owner=f.owner;m.enemy=ObjRef::Of(enemy);m.offset=Add(at,Mul(PosOf(enemy),-1.0f));
    m.left=kBoltMarkDelay;m.damage=f.damage;
    m.h=Spawn(BoltMark(at,static_cast<int>(boltMarks.size())));
    boltMarks.push_back(std::move(m));
}
void StepBoltMark(BoltMarkOn& m) noexcept {
    if(!Present(m.enemy)){Drop(m.h);m.left=0;return;}   // gone (dead, deleted) before its burst: none, as M5's marks
    const V3 at=Add(PosOf(m.enemy.ObjPtr()),m.offset);
    Move(m.h,at);
    if(--m.left>0)return;
    Drop(m.h);
    Burst(m.owner,m.damage,at);
}

void FlyBolt(Flying& f) noexcept {
    const std::vector<Point>& enemies=EnemiesOf(f.team);
    // Its target's lock point now; gone (dead, deleted): the enemy nearest the bolt, kept from here on.
    const V3* aim=nullptr;
    if(f.target)for(const Point& p:enemies)if(f.target.Is(p.obj)){aim=&p.at;break;}
    if(!aim) {
        float best=kSeekReach;const Point* nearest=nullptr;
        for(const Point& p:enemies){const float d=Len(Add(p.at,Mul(f.b.pos,-1.0f)));if(d<best){best=d;nearest=&p;}}
        f.target=nearest ? WeakRef(ObjRef::Of(nearest->obj)) : WeakRef{};
        aim=nearest ? &nearest->at : nullptr;
    }
    const V3 prev=proj::StepBolt(f.b,aim);
    // The first enemy along the frame's path, else the map.
    float first=-1.0f;V3 at{};const void* struck=nullptr;
    const V3 d=Add(f.b.pos,Mul(prev,-1.0f));
    const float len=Len(d);
    for(const Point& p:enemies) {
        if(!Touches(prev,f.b.pos,p.at,kBoltReach))continue;
        const float t=Dot(Add(p.at,Mul(prev,-1.0f)),Unit(d));
        if(first<0.0f || t<first){first=t<0.0f ? 0.0f : t;at=p.at;struck=p.obj;}
    }
    if(len>1e-4f && MapRayReady()) {
        const float a[3]={prev.x,prev.y,prev.z},b[3]={f.b.pos.x,f.b.pos.y,f.b.pos.z};
        float hit[3];
        const float m=MapFixedRay(a,b,hit);
        if(m>=0.0f && (first<0.0f || m<first)){first=m;at={hit[0],hit[1],hit[2]};struck=nullptr;}
    }
    if(first>=0.0f){Move(f.head,at);Move(f.trail,at);EndBolt(f,at,struck);}
    else {Move(f.head,f.b.pos);Move(f.trail,f.b.pos);}
    if(!f.b.live){Drop(f.head);Drop(f.trail);}
}

void StepArrays(ArraySet& a) noexcept {
    if(!Present(a.owner)){for(int i=0;i<kArraysMost;++i){Drop(a.rune[i]);Drop(a.star[i]);}a.count=0;return;}
    const void* o=a.owner.ObjPtr();
    const V3 pos=PosOf(o);const float yaw=YawOf(o);
    // The circles stand round the owner and face where it looks: each disc's normal turned with its yaw (ArrayRune's).
    const V3 facing=Flat(yaw);
    for(int i=0;i<a.count;++i){const V3 at=Add(pos,ArrayOffset(i,yaw));Move(a.rune[i],at);Face(a.rune[i],facing);Move(a.star[i],at);}
}
ArraySet* FindArrays(const void* o) noexcept { for(ArraySet& a:arrays)if(a.owner.Is(o))return &a; return nullptr; }
Ring* FindRing(const void* o) noexcept { for(Ring& r:rings)if(r.owner.Is(o) && r.left>0)return &r; return nullptr; }
void EndRing(Ring& r) noexcept { Drop(r.disc);Drop(r.glow);Drop(r.trail);r.left=0; }
template<class T,class F> void Prune(std::vector<T>& v,F gone) { v.erase(std::remove_if(v.begin(),v.end(),gone),v.end()); }
}  // namespace

void Fire(void* owner,int index,V3 from,float yaw,float pitch,const void* target,float damage) noexcept {
    if(!owner || index<0 || index>=kArraysMost)return;
    Flying f;
    Launch(f.b,from,LaunchDir(index,from,yaw,pitch));
    f.owner=ObjRef::Of(owner);
    if(target)f.target=ObjRef::Of(target);
    f.damage=damage;f.team=At<std::int32_t>(owner,kTeam);
    f.head=Spawn(BoltHead(from));
    f.trail=Spawn(BoltTrail());Move(f.trail,from);
    bolts.push_back(std::move(f));
}

void Step() noexcept {
    const ULONGLONG now=GameFrame();
    if(now==lastFrame)return;
    lastFrame=now;
    sides.clear();
    __try {
        for(Flying& f:bolts)if(f.b.live)FlyBolt(f);
        for(ArraySet& a:arrays)if(a.count>0)StepArrays(a);
        for(Ring& r:rings)if(r.left>0 && (!Present(r.owner) || --r.left<=0))EndRing(r);
        for(MarkOn& m:marks) {
            if(m.left<=0)continue;
            if(!Present(m.enemy) || --m.left<=0){Drop(m.h);m.left=0;continue;}
            Move(m.h,Add(PosOf(m.enemy.ObjPtr()),m.offset));
        }
        for(BoltMarkOn& m:boltMarks)if(m.left>0)StepBoltMark(m);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    Prune(bolts,[](const Flying& f){return !f.b.live;});
    Prune(arrays,[](const ArraySet& a){return a.count<=0;});
    Prune(rings,[](const Ring& r){return r.left<=0;});
    Prune(marks,[](const MarkOn& m){return m.left<=0;});
    Prune(boltMarks,[](const BoltMarkOn& m){return m.left<=0;});
}

void Reset() noexcept {
    for(Flying& f:bolts){Drop(f.head);Drop(f.trail);}
    for(ArraySet& a:arrays)for(int i=0;i<kArraysMost;++i){Drop(a.rune[i]);Drop(a.star[i]);}
    for(Ring& r:rings)EndRing(r);
    for(MarkOn& m:marks)Drop(m.h);
    for(BoltMarkOn& m:boltMarks)Drop(m.h);
    bolts.clear();arrays.clear();rings.clear();marks.clear();boltMarks.clear();sides.clear();
}

void Arrays(const void* owner,int count) noexcept {
    if(!owner)return;
    count=count<0 ? 0 : count>kArraysMost ? kArraysMost : count;
    ArraySet* a=FindArrays(owner);
    if(!a) {
        if(!count)return;
        arrays.push_back({});
        a=&arrays.back();a->owner=ObjRef::Of(owner);
    }
    const V3 pos=PosOf(owner);const float yaw=YawOf(owner);
    for(int i=a->count;i<count;++i) {
        const V3 at=Add(pos,ArrayOffset(i,yaw));
        a->rune[i]=Spawn(ArrayRune(at,yaw,i));a->star[i]=Spawn(ArrayStar(at));
    }
    for(int i=count;i<a->count;++i){Drop(a->rune[i]);Drop(a->star[i]);}
    a->count=count;
}

void RingStart(const void* owner,V3 at) noexcept {
    if(!owner)return;
    if(Ring* old=FindRing(owner))EndRing(*old);
    Ring r;r.owner=ObjRef::Of(owner);r.left=kRingFrames+30;
    r.disc=Spawn(RingDisc(at));r.glow=Spawn(RingGlow(at));r.trail=Spawn(RingTrail());Move(r.trail,at);
    rings.push_back(std::move(r));
}
void RingMove(const void* owner,V3 at) noexcept {
    Ring* r=owner ? FindRing(owner) : nullptr;
    if(!r)return;
    Move(r->disc,at);Move(r->glow,at);Move(r->trail,at);
}
void RingEnd(const void* owner) noexcept { if(Ring* r=owner ? FindRing(owner) : nullptr)EndRing(*r); }

void RingMark(const void* enemy,V3 at,int frames,int order) noexcept {
    if(!enemy || frames<=0)return;
    for(MarkOn& m:marks)if(m.left>0 && m.enemy.Is(enemy))return;
    MarkOn m;m.enemy=ObjRef::Of(enemy);m.offset=Add(at,Mul(PosOf(enemy),-1.0f));m.left=frames;
    m.h=Spawn(proj::RingMark(at,order));
    marks.push_back(std::move(m));
}

void Twin(V3 pos,float yaw,int k) noexcept {
    if(k!=1 && k!=2)return;
    Spawn(TwinArc(pos,yaw,k,0));Spawn(TwinArc(pos,yaw,k,1));
}
void RingReady(V3 pos,float yaw) noexcept { Spawn(RingForm(pos,yaw)); }
}  // namespace crew::runeblade::proj
