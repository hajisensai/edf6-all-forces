// The blast's fragments in the game (blast_fragments.h; the physics blast_fragments_logic.h; docs/plans/plan-2026-12-16-
// explosion-model.md §4). All RVAs into EDF.dll 0x678CCB46.
//
// The round. A round's burst hands 0x542670 / 0x542490 its own GDI (rcx = core+0x730, the round + 0x870: 0x232616..
// 0x232689 lea rcx,[rdi+0x730], rdi the core = round+0x140; docs/re/damage-stats-re.md §7 reads the same); 0x542860 keeps
// that pointer at rsp+0x50 (0x5428B2) for its whole pass, so at 0x542FD4's enqueue it is in the caller's frame right
// above the return address. The round's class (its vtable: BulletBase 0x179E048's descendants, RTTI type descriptor
// 0x2022E80) gives its body; its velocity is core+0xB90 (m/s, docs/re/boarding-re.md: the step adds it times 1/60).
// Anything else (an enemy's death, a script's, a map object's) has no round there: no case.
//
// The target. Its armour by its class (gravity.h IsA on the RTTI type descriptors read from EDF.dll's complete object
// locators); its area by what gravity makes of it (blast_physics_logic.h: the insects' by their collision sphere, men by
// their mass, vehicles and the rest by their mass's envelope), kPartArea for a part the physics does not move (a Deroy's
// foot, a mothership's gun).
#include "blast_fragments.h"
#include "ammo_ballistics.h"
#include "damagestats.h"
#include "edf_layout.h"
#include "edf/host.h"
#include "memory.h"
#include "gravity.h"
#include "heli.h"
#include "scene.h"
#include <Windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crew::blastfrag {
namespace {
// The enqueue's return (0x542FD4 + 5) and the source GDI's slot above it: the hook's return slot + 8 is 0x542860's rsp.
constexpr unsigned kEnqueueReturn=0x542FD9;
constexpr std::size_t kSourceSlot=(8+0x50)/sizeof(void*);
// The round: its GDI, its velocity.
constexpr std::size_t kRoundGdi=0x870,kRoundVelocity=0x140+0xB90;
constexpr std::uint32_t kTdBullet=0x2022E80;   // .?AVBulletBase@@
// The rounds with a case, by their exact class (primary vtable). Below kSmallCalibreRadius a gun's explosive round is a
// small-calibre one (20-40 mm: up to about 0.6 kg TNT on blast_physics_logic.h's yield), above it a tank's / howitzer's.
struct RoundClass { unsigned vtable; Casing casing; };
constexpr RoundClass kRounds[]={
    {0x17A4498,Casing::shell},     // SolidExpBullet01: the guns' explosive shells
    {0x17A3F78,Casing::shell},     // SolidBullet01 (with a blast: a gun's HE)
    {0x17A4038,Casing::shell},     // SolidBullet01Rail
    {0x17A40F8,Casing::shell},     // SolidPelletBullet01
    {0x17A4298,Casing::shell},     // SolidBullet02
    {0x17A4358,Casing::shell},     // SolidBullet02D
    {0x17A17E0,Casing::grenade},   // GrenadeBullet01: hand and launcher grenades
    {0x17A16E8,Casing::grenade},   // GrenadeBullet01_MapNoDamage
    {0x17A1C10,Casing::rocket},    // MissileBullet01
    {0x17A1E28,Casing::rocket},    // MissileBullet02
    {0x17A38E8,Casing::rocket},    // RocketBullet01
    {0x17A39A8,Casing::rocket},    // RocketBullet01_LowLight
    {0x17A47D0,Casing::bomb},      // BombBullet01
    {0x17A4890,Casing::bomb},      // BombBullet02
    {0x17A4AE0,Casing::bomb},      // ClusterBullet01
};
constexpr float kSmallCalibreRadius=3.0f;
// A round slower than this has no axis worth the name (lying, rolling): the body taken upright, no forward throw.
constexpr double kLeastAxisSpeed=1.0;

// The targets' classes (RTTI type descriptors).
constexpr std::uint32_t kTdHuman=0x2016A98,kTdVehicle=0x2006480,kTdInsect=0x202A270,kTdSpider=0x203AED8,
                        kTdNephila=0x2040380,kTdHumanoid=0x203B5B0,kTdMonster=0x203E308,kTdMerman=0x2031750,
                        kTdSquid=0x2036370,kTdAnt=0x2039D60,kTdBee=0x203A7A0;
// The hard ones: the Deroy and its feet, the drones, the ships, the fortress and its parts, the time ship.
constexpr std::uint32_t kTdHard[]={0x2029A90,0x2029CD0,0x2044D00,0x2043428,0x2043648,0x2040A38,0x2041560,0x2041170,
                                   0x203EA08,0x203EA30,0x2016A70};
constexpr std::size_t kColHierarchy=0x10,kHierBases=0x8,kHierArray=0xC,kTypeName=0x10,kVehMass=0x1710;
constexpr const char* kLightHardNames[]={
    ".?AVSoldierDroneBase@@",".?AVUfoSmall507@@",".?AVUfoSmall515@@",".?AVEDF6_SpinnerUfo@@",
    ".?AVEDF6_BerserkerBase@@",".?AVDropBoat512@@"};
constexpr const char* kHeavyVehicleNames[]={
    ".?AVVehicle505_Tank@@",".?AVVehicle601_Tank@@",".?AVVehicle404_Tank@@",".?AVVehicle403_Tank@@"};
constexpr float kHeavyFlakMassKg=55000.0f;   // Apocalypse (60 t), Sturmtiger / PzH 2000 on V603 hull (Kepler 47.5 t stays light)
// The area (m^2) a part the physics does not move shows the burst: a Deroy's foot, a gun turret, a hull panel (the order
// of a car's side; the hit record is the one part's).
constexpr double kPartArea=4.0;
// The line-of-sight ray (as blast_propagation.cpp's straight line): lifted off the ground at both ends, short of the
// target. Cast here only when the propagation has not tested that line (SampleAt's `sight` -1), at most this many a
// frame; past them the line is taken as clear (the stock's way: no cover).
constexpr float kRayLift=0.5f,kRayShort=1.0f;
constexpr int kMostSightCastsPerFrame=8;
// A target nearer than this is taken at it (the pieces' fan does not resolve closer).
constexpr double kLeastRange=0.2;

bool Is(const void* o,std::uint32_t td) noexcept { return gravity::IsA(o,td); }   // under the caller's __try
bool IsGuarded(const void* o,std::uint32_t td) noexcept {
    __try { return Is(o,td); } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

enum class RttiHint : std::uint8_t { none, lightHard, heavyVehicle };
RttiHint InspectRtti(const unsigned char* vt) noexcept {
    if(vt<image+8 || vt>=image+edf::kImageSize || !Readable(vt-8,8))return RttiHint::none;
    const auto col=*reinterpret_cast<const unsigned char* const*>(vt-8);
    if(!Readable(col,kColHierarchy+4))return RttiHint::none;
    const std::uint32_t hd=At<std::uint32_t>(col,kColHierarchy);
    if(!hd || hd+kHierArray+4>=edf::kImageSize)return RttiHint::none;
    const std::uint32_t bases=At<std::uint32_t>(image+hd,kHierBases),array=At<std::uint32_t>(image+hd,kHierArray);
    if(bases>64 || array+bases*4>=edf::kImageSize)return RttiHint::none;
    for(std::uint32_t i=0;i<bases;++i) {
        const std::uint32_t bcd=At<std::uint32_t>(image+array,4*i);
        if(!bcd || bcd+4>=edf::kImageSize)continue;
        const std::uint32_t td=At<std::uint32_t>(image+bcd,0);
        if(!td || td+kTypeName+48>=edf::kImageSize)continue;
        const char* name=reinterpret_cast<const char*>(image+td+kTypeName);
        for(const char* n:kHeavyVehicleNames)if(std::strcmp(name,n)==0)return RttiHint::heavyVehicle;
        for(const char* n:kLightHardNames)if(std::strcmp(name,n)==0)return RttiHint::lightHard;
    }
    return RttiHint::none;
}
RttiHint HintOf(const void* o) noexcept {
    struct Slot { const unsigned char* vt; RttiHint hint; };
    static thread_local Slot cache[64]{};
    const auto vt=At<const unsigned char*>(o,0);
    if(!vt)return RttiHint::none;
    const std::size_t h=(reinterpret_cast<std::uintptr_t>(vt)>>4)&63u;
    for(std::size_t i=0;i<64;++i) {
        Slot& s=cache[(h+i)&63u];
        if(s.vt==vt)return s.hint;
        if(!s.vt){s=Slot{vt,InspectRtti(vt)};return s.hint;}
    }
    return InspectRtti(vt);
}

Armour ClassifyRaw(const void* o) noexcept {
    if(Is(o,kTdHuman))return Armour::human;
    if(Is(o,kTdVehicle)) {
        if(HintOf(o)==RttiHint::heavyVehicle)return Armour::vehicleHeavy;
        if(Readable(o,kVehMass+4) && At<float>(o,kVehMass)>=kHeavyFlakMassKg)return Armour::vehicleHeavy;
        return Armour::vehicle;
    }
    if(HintOf(o)==RttiHint::lightHard)return Armour::hardLight;
    if(Is(o,kTdSpider) || Is(o,kTdNephila))return Armour::medium;
    if(Is(o,kTdInsect) || Is(o,kTdMerman) || Is(o,kTdSquid))return Armour::soft;
    if(Is(o,kTdHumanoid))return Armour::medium;
    if(Is(o,kTdMonster))return Armour::kaiju;
    for(const std::uint32_t td:kTdHard)if(Is(o,td))return Armour::hard;
    return Armour::none;   // a building, a map object, a class not listed: the stock blast, no pieces
}
Armour Classify(const void* o) noexcept {
    Armour a=Armour::none;
    __try { a=ClassifyRaw(o); } __except(EXCEPTION_EXECUTE_HANDLER){return Armour::none;}
    // A weak part of a hull (dmgnum's weak-part classes: a joint, a hatch, a core) is open to the pieces.
    if((a==Armour::hard || a==Armour::hardLight || a==Armour::vehicle || a==Armour::vehicleHeavy || a==Armour::kaiju) &&
       WeakPartObject(static_cast<const unsigned char*>(o)))
        a=Armour::exposed;
    return a;
}

blast::Shape InsectShape(const void* o) noexcept {
    __try {
        if(Is(o,kTdAnt))return blast::Shape::ant;
        if(Is(o,kTdSpider) || Is(o,kTdNephila))return blast::Shape::spider;
        if(Is(o,kTdBee))return blast::Shape::flyer;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return blast::Shape::insect;
}
// The area the target shows the burst (m^2), as blast_wave.cpp sizes it for the push.
double AreaOf(const void* o,std::uint32_t body) noexcept {
    gravity::Target t;
    if(!gravity::DownedTarget(o,&t) && !gravity::TargetOf(o,body,&t))return kPartArea;
    blast::Body b;
    if(t.kind==gravity::Kind::cling)
        b=t.family==::gravmath::Family::berserker ? blast::HumanBody(t.kg) : blast::InsectBody(InsectShape(o),t.radius);
    else if(t.kind==gravity::Kind::walk)b=blast::HumanBody(t.kg);
    else {
        b=IsGuarded(o,kTdHuman) ? blast::HumanBody(t.kg) : blast::MassBody(t.kg,IsGuarded(o,kTdVehicle));
    }
    return b.area>0.0f ? b.area : kPartArea;
}

// Whether the straight line from the burst reaches the target past the fixed world (pieces do not bend round cover).
// `sight`: the propagation's test of the same line (1 clear, 0 blocked), -1 not made: cast here within the frame's share.
ULONGLONG sightFrame=0;
int sightCasts=0;
bool InSight(const float* centre,const float* point,float range,const blast::Vec3& dir,int sight) noexcept {
    if(sight>=0)return sight>0;
    if(!(range>kRayShort+0.5f) || !MapRayReady())return true;
    const ULONGLONG frame=GameFrame();
    if(frame!=sightFrame){sightFrame=frame;sightCasts=0;}
    if(sightCasts>=kMostSightCastsPerFrame)return true;
    ++sightCasts;
    const float a[3]={centre[0],centre[1]+kRayLift,centre[2]};
    const float b[3]={point[0]-dir.x*kRayShort,point[1]+kRayLift-dir.y*kRayShort,point[2]-dir.z*kRayShort};
    float hit[3];
    return MapFixedRay(a,b,hit)<0.0f;
}

// The weapons' set ammunition (game thread; heap: no image table).
struct Setting { const void* weapon; const void* vtable; AmmoKind kind; };
std::vector<Setting> settings;
const void* VtableOf(const void* weapon) noexcept {
    return weapon && Readable(weapon,sizeof(void*)) ? At<const void*>(weapon,0) : nullptr;
}

bool ReadRound(const unsigned char* round,float radius,Burst* out) noexcept {
    __try {
        if(!Readable(round,kRoundVelocity+12) || !Is(round,kTdBullet))return false;
        const auto vt=At<const unsigned char*>(round,0);
        Casing casing=Casing::none;
        for(const RoundClass& r:kRounds)if(vt==image+r.vtable){casing=r.casing;break;}
        if(casing==Casing::none)return false;
        if(casing==Casing::shell && radius<kSmallCalibreRadius)casing=Casing::smallCalibre;
        const float* v=reinterpret_cast<const float*>(round+kRoundVelocity);
        const double vx=v[0],vy=v[1],vz=v[2];
        const double speed=std::sqrt(vx*vx+vy*vy+vz*vz);
        out->casing=casing;
        if(std::isfinite(speed) && speed>=kLeastAxisSpeed) {
            out->motion.axis=blast::Vec3{static_cast<float>(vx/speed),static_cast<float>(vy/speed),static_cast<float>(vz/speed)};
            out->motion.speed=speed;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace

const unsigned char* SourceGdi(void* returnSlot) noexcept {
    if(!returnSlot)return nullptr;
    const auto* const s=static_cast<void* const*>(returnSlot);
    if(s[0]!=image+kEnqueueReturn)return nullptr;
    return static_cast<const unsigned char*>(s[kSourceSlot]);
}

Burst ReadBurst(const unsigned char* sourceGdi,float radius) noexcept {
    Burst b;
    if(!sourceGdi)return b;
    const bool roundOk=ReadRound(sourceGdi-kRoundGdi,radius,&b);
    if(AmmoFillBurst(sourceGdi,radius,&b)) {
        b.read=true;
    } else if(roundOk) {
        AmmoKind k=AmmoKind::he;
        if(const void* w=RoundWeapon(sourceGdi); w && WeaponAmmo(w,&k))b.kind=k;
        b.read=true;
    }
    return b;
}

Hit Sample(const Burst& b,const float* centre,float radius,const void* target,std::uint32_t body,const float* point,
           float range,double stockDamage,int sight) noexcept {
    Hit h;
    if(!target)return h;
    h.armour=Classify(target);
    if(!b.read || h.armour==Armour::none || !(stockDamage>0.0))return h;
    const AmmoSpec a=DefaultSpec(b.casing,b.kind,radius);
    if(!a)return h;
    Aim t;
    const float d[3]={point[0]-centre[0],point[1]-centre[1],point[2]-centre[2]};
    const float len=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    // A target at the burst itself (its hit point the centre): the pieces' side spray is taken to meet it.
    if(len>1e-3f)t.dir=blast::Vec3{d[0]/len,d[1]/len,d[2]/len};
    else t.dir=std::fabs(b.motion.axis.y)<0.9f ? blast::Vec3{0.0f,1.0f,0.0f} : blast::Vec3{1.0f,0.0f,0.0f};
    t.range=(std::max)(kLeastRange,static_cast<double>(range));
    t.area=AreaOf(target,body);
    t.armour=h.armour;
    if(!InSight(centre,point,len,t.dir,sight))return h;
    Rng r(Seed(centre,point,body));
    h.strike=Draw(a,b.motion,t,stockDamage,ReferenceEnergy(a,radius),r);
    h.due=static_cast<bool>(h.strike);
    return h;
}

void SetWeaponAmmo(const void* weapon,AmmoKind kind) noexcept {
    const void* vt=VtableOf(weapon);
    if(!vt)return;
    for(Setting& s:settings)if(s.weapon==weapon){s.vtable=vt;s.kind=kind;return;}
    try { settings.push_back(Setting{weapon,vt,kind}); } catch(...) {}
}
void ClearWeaponAmmo(const void* weapon) noexcept {
    for(auto it=settings.begin();it!=settings.end();++it)if(it->weapon==weapon){settings.erase(it);return;}
}
bool WeaponAmmo(const void* weapon,AmmoKind* out) noexcept {
    for(const Setting& s:settings) {
        if(s.weapon!=weapon)continue;
        if(VtableOf(weapon)!=s.vtable)return false;   // another object at the address since
        *out=s.kind;
        return true;
    }
    return false;
}
Armour ClassifyTarget(const void* target) noexcept {
    return target && Readable(target,8) ? Classify(target) : Armour::none;
}
void ResetFragments() noexcept { settings.clear(); }

}  // namespace crew::blastfrag
