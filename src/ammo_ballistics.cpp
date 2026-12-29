// Runtime ammunition & ballistics system (ammo_ballistics.h; pure logic ammo_logic.h; online fuze sync ammo_net.h;
// 2026-12-17 ammo redesign phases 1-3).
//  - Tags every spawned round (from damagestats.cpp SpawnHook) with its resolved Profile, active Fuze, spawn position
//    and remaining RHA penetration budget.
//  - On direct hit (blastsound.cpp HitSeen + boarding.cpp HitDamageHook): resolves kinetic penetration, distance decay,
//    conservative angle ricochet (heavy hulls only), finite piercing (clears core+0xAF4 kPierce when spent and skips
//    remaining same-frame hits), over-penetration on soft targets, 15% non-pen floor, grey dmgnum hint, and ricochet
//    sound override.
//  - On shaped-charge / hit-to-kill rounds (HEAT-MP / tandem HEAT / PAC-3): records the primary hit target & normal for
//    blast_wave.cpp's jet/splash split. For tandem HEAT, lets the precursor bypass and chip the first soft blocker
//    before restoring kAreaOnHit so the main warhead detonates on the real target behind it.
//  - On penetrating hits against armoured / kaiju targets: queues a rear-cone spalling strike (settled on tick via
//    0x542670 wrapped in BlastWaveNotBlastBegin/End so stock online authority settles once).
//  - On AIR / VT proximity-fuzed rounds: tracks up to kMostProx active rounds and triggers expiry detonation (flags |=
//    0x20, age = life) when passing within proxRadius of a hostile past proxArmDist.
//  - On AmmoFuzeKey press (vehicle seat or on foot): cycles the weapon's fuze / ammo mode (GND/AIR on M830A1 HEAT-MP,
//    PD/FRAG/VT/DLY on explosive weapons), syncs blast_fragments::SetWeaponAmmo, displays a brief HUD banner, and
//    broadcasts 'AMFZ' over object_net (room protocol 58) for vehicles. Infantry send a player-owned IFFZ snapshot on the input lane.
#include "ammo_ballistics.h"
#include "ammo_net.h"
#include "edf41classes.h"
#include "foot_fuze_net.h"
#include "command_identity.h"
#include "edf/seat.h"
#include "blast_wave.h"
#include "config.h"
#include "damagestats.h"
#include "edf_layout.h"
#include "edf/host.h"
#include "edf/input_source.h"
#include "edf/enemy_points.h"
#include "edf/world_tables.h"
#include "fuze.h"
#include "gpufx/gpufx.h"
#include "gravity.h"
#include "heli.h"
#include "host_settings.h"
#include "i18n.h"
#include "layout.h"
#include "lazy_rows.h"
#include "map.h"
#include "seat_switch_logic.h"
#include "memory.h"
#include "mod_room.h"
#include "netprobe.h"
#include "object_net_transport.h"
#include "origin_shift.h"
#include "objref.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "plugin_net.h"
#include "rounds.h"
#include "scene.h"
#include "seat_net.h"
#include "seats.h"
#include "soldier_identity.h"
#include "stores.h"
#include "vhud.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <vector>

namespace crew {
namespace {
using ammo::Fuze;
using ammo::Outcome;
using ammo::Profile;

// EDF.dll TimeDateStamp 0x678CCB46 offsets (verified in blastsound.cpp / missile.cpp / bullet-pass-re.md / blast_effects.cpp).
constexpr unsigned kBodyObject=0x108260,kAreaDamage=0x542670;
constexpr unsigned char kAreaDamageSig[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57};
constexpr std::size_t kRoundCore=0x140,kRoundGdi=0x870;
constexpr std::size_t kCoreGdi=0x730,kCoreGdiDmg=0x780,kCoreBlast=0x788,kCoreOwner=0x9A8,kCoreOwnerCtrl=0x9B0,
                      kCoreTeam=0xA00,kCoreLife=0xA08,kCoreFireball=0xA20,kCoreFlags=0xAF4,kCoreAge=0xAF8,
                      kCorePos=0xB80,kCoreVel=0xB90;
constexpr std::uint32_t kFlagDead=1u,kFlagBlastOnExpiry=0x20u,kFlagPierce=0x100u;
constexpr std::size_t kCollectorCore=0x88;
constexpr std::size_t kWeaponBlast=0x8B0,kWeaponSpeed=0x894,kWeaponPierce=0x8B4;
constexpr std::size_t kWeaponFactory=0x7F8;
constexpr std::size_t kHumanVehicle=0x1548,kHumanSets=0x1970,kHumanSetCount=0x1980,kHumanSetStride=0x150,kHumanSetWeapon=0x40;
constexpr std::size_t kGdiSize=0x90,kGdiAttacker=0x10,kGdiAttackerCtrl=0x18,kGdiTeam=0x24,kGdiCentre=0x30,
                      kGdiImpulse=0x40,kGdiDamage=0x50,kGdiRadius=0x58,kGdiFlags=0x60;
constexpr std::size_t kHolders=0x638,kHolderCount=0x648,kHolderStride=0x48,kHolderWeapon=0x10;
constexpr std::size_t kTeamLock=0x8,kTeamCount=0x28,kSetLeft=0x0,kSetParent=0x8,kSetRight=0x10,kSetIsNil=0x19,kSetObject=0x20;
constexpr unsigned kMostSetNodes=1u<<16;
constexpr std::size_t kColHierarchy=0x10,kHierBases=0x8,kHierArray=0xC,kTypeName=0x10;
constexpr std::uint32_t kTdBullet=0x2022E80;   // .?AVBulletBase@@
constexpr std::size_t kObjSelf=0x28,kObjCtrl=0x30;

// Factory vtables (rounds.cpp kClasses) for fallback WeaponTraits classification.
constexpr unsigned kFacRail=0x17A3ED0,kFacRocket=0x17A3878,kFacSolidExp=0x17A4440,kFacGren1=0x17A1688,kFacGren2=0x17A16C8,
                   kFacMsl1=0x17A1BD0,kFacMsl2=0x17A1DA8,kFacEfs=0x179E2D0,kFacEfsExp=0x179ECA8;

using BodyObjectFn=const unsigned char*(__fastcall*)(std::uint32_t);
using AreaFn=void*(__fastcall*)(unsigned char* gdi,bool* any,void* hitSet,void* ignore);

bool KeyDown(int vk) noexcept {
    if(vk<=0 || MapHoldsKeys())return false;
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId() && (edf::AsyncKey(vk)&0x8000)!=0;
}

void CopyWide(wchar_t* dst,std::size_t cap,const wchar_t* src) noexcept {
    if(!dst || cap==0)return;
    std::size_t i=0;
    if(src)while(i+1<cap && src[i]){dst[i]=src[i];++i;}
    dst[i]=0;
}

const void* VtableOf(const void* o) noexcept {
    return o && Readable(o,sizeof(void*)) ? At<const void*>(o,0) : nullptr;
}

bool DerivesNamed(const void* o,const char* targetName) noexcept {
    const auto vt=static_cast<const unsigned char*>(VtableOf(o));
    if(vt<image+8 || vt>=image+edf::kImageSize || !Readable(vt-8,8))return false;
    const auto col=*reinterpret_cast<const unsigned char* const*>(vt-8);
    if(!Readable(col,kColHierarchy+4))return false;
    const std::uint32_t hd=At<std::uint32_t>(col,kColHierarchy);
    if(!hd || hd+kHierArray+4>=edf::kImageSize)return false;
    const std::uint32_t bases=At<std::uint32_t>(image+hd,kHierBases),array=At<std::uint32_t>(image+hd,kHierArray);
    if(bases>64 || array+bases*4>=edf::kImageSize)return false;
    for(std::uint32_t i=0;i<bases;++i) {
        const std::uint32_t bcd=At<std::uint32_t>(image+array,4*i);
        if(!bcd || bcd+4>=edf::kImageSize)continue;
        const std::uint32_t td=At<std::uint32_t>(image+bcd,0);
        if(!td || td+kTypeName+48>=edf::kImageSize)continue;
        if(std::strcmp(reinterpret_cast<const char*>(image+td+kTypeName),targetName)==0)return true;
    }
    return false;
}
bool IsBlacker505(const void* v) noexcept {
    if(!v)return false;
    __try { return DerivesNamed(v,".?AVVehicle505_Tank@@"); } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool IsBombClass(const unsigned char* round) noexcept {
    const auto vt=static_cast<const unsigned char*>(VtableOf(round));
    return vt==image+0x17A47D0 || vt==image+0x17A4890 || vt==image+0x17A4AE0;
}
bool IsFlameAcidFactory(const unsigned char* facVt) noexcept {
    return facVt==image+0x17A12F0 || facVt==image+0x17A20A0 || facVt==image+0x17A14A0;
}
bool IsEnergyFactory(const unsigned char* facVt) noexcept {
    return facVt==image+0x179FC60 || facVt==image+0x179F9D8 || facVt==image+kFacEfs || facVt==image+kFacEfsExp;
}

Profile ReadWeaponProfileRaw(const unsigned char* w) noexcept {
    if(!w || !Readable(w,kWeaponPierce+4))return Profile{};
    ammo::WeaponTraits t{};
    const float sp=At<float>(w,kWeaponSpeed);
    t.speedMps=std::isfinite(sp) ? sp*60.0f : 0.0f;
    const float br=At<float>(w,kWeaponBlast);
    t.blastRadius=std::isfinite(br) && br>0.0f ? br : 0.0f;
    t.piercing=At<std::uint8_t>(w,kWeaponPierce)!=0;
    t.fireCount=1.0f;
    const auto fac=At<const unsigned char*>(w,kWeaponFactory);
    const auto fvt=static_cast<const unsigned char*>(VtableOf(fac));
    t.isSolidRail=fvt==image+kFacRail;
    t.isRocket=fvt==image+kFacRocket;
    t.isSolidExp=fvt==image+kFacSolidExp;
    t.isGrenade=fvt==image+kFacGren1 || fvt==image+kFacGren2;
    t.isMissile=fvt==image+kFacMsl1 || fvt==image+kFacMsl2;
    t.isEnergy=IsEnergyFactory(fvt);
    t.isFlameAcid=IsFlameAcidFactory(fvt);
    const float grav=Readable(w,kWeaponGravity+4) ? At<float>(w,kWeaponGravity) : 0.0f;
    t.isEffectShell=(fvt==image+kFacEfs || fvt==image+kFacEfsExp) && std::isfinite(grav) && grav>0.0f;
    std::size_t len=0;
    const wchar_t* file=WeaponFile(w,&len);
    return ammo::ProfileOfWeapon(file,len,t);
}

// ---- Per-weapon fuze settings (heap vector, game thread) ----
struct WeaponSetting { const void* weapon; const void* vtable; Fuze fuze; };
std::vector<WeaponSetting> weaponSettings;
SRWLOCK settingsLock=SRWLOCK_INIT;

Fuze GetWeaponFuze(const void* w,const Profile* prof=nullptr) noexcept {
    const Fuze fallback=prof ? ammo::DefaultFuze(*prof) : Fuze::impact;
    if(!w)return fallback;
    const void* vt=VtableOf(w);
    AcquireSRWLockShared(&settingsLock);
    Fuze out=fallback;
    for(const auto& s:weaponSettings)if(s.weapon==w && s.vtable==vt){out=s.fuze;break;}
    ReleaseSRWLockShared(&settingsLock);
    return out;
}
void PutWeaponFuze(const void* w,Fuze f,const Profile& p) noexcept {
    const void* vt=VtableOf(w);
    if(!vt)return;
    AcquireSRWLockExclusive(&settingsLock);
    bool found=false;
    for(auto& s:weaponSettings)if(s.weapon==w){s.vtable=vt;s.fuze=f;found=true;break;}
    if(!found) {
        if(weaponSettings.size()>=256)weaponSettings.erase(weaponSettings.begin());
        try { weaponSettings.push_back(WeaponSetting{w,vt,f}); } catch(...) {}
    }
    ReleaseSRWLockExclusive(&settingsLock);
    blastfrag::SetWeaponAmmo(w,ammo::FragKindFor(p,f));
}

// ---- Per-round ballistic state (LazyRows on heap, 2-way hashed by core*) ----
struct RoundEntry {
    const unsigned char* core=nullptr;
    const void* vtable=nullptr;
    const void* owner=nullptr;
    std::uint64_t seq=0;
    Profile profile{};
    Fuze fuze=Fuze::impact;
    float spawnPos[3]{};
    double penLeft=0.0;
    int priorHits=0;
    bool stopped=false;
    bool precursorUsed=false;
    bool restoreFlags=false;
    std::uint32_t savedFlags=0;
    const void* skippedObj=nullptr;
    // Last resolved hit (consumed by HitDamageHook and blastsound within the same call).
    const void* pendingTarget=nullptr;
    float pendingScale=1.0f;
    int pendingSoundHint=-1;
    // Primary hit for shaped-charge / hit-to-kill rounds (consumed by blast_wave).
    const void* primaryTarget=nullptr;
    float primaryNormal[3]{0.0f,1.0f,0.0f};
    float primaryVel[3]{};
};
constexpr int kRoundsCap=2048;
LazyRows<RoundEntry,kRoundsCap> roundRows;
std::uint64_t roundSeq=0;
SRWLOCK roundLock=SRWLOCK_INIT;
std::atomic<int> tandemSkipActive{0};

int RoundHome(const void* core) noexcept {
    const std::uint64_t h=(reinterpret_cast<std::uintptr_t>(core)>>4)*0x9E3779B97F4A7C15ull;
    return static_cast<int>(h>>53)&(kRoundsCap-2);
}
bool RoundMatches(const RoundEntry& e,const unsigned char* core) noexcept {
    if(e.core!=core || !core)return false;
    const unsigned char* round=core-kRoundCore;
    if(!Readable(round,kRoundCore+kCoreOwnerCtrl+8))return false;
    return At<const void*>(round,0)==e.vtable && At<const void*>(core,kCoreOwner)==e.owner;
}
const RoundEntry* FindRoundRead(const unsigned char* core) noexcept {
    if(!roundRows.Allocated() || !core)return nullptr;
    const int home=RoundHome(core);
    for(int i=home;i<home+2;++i)
        if(roundRows[i].core==core && RoundMatches(roundRows[i],core))return &roundRows[i];
    return nullptr;
}
RoundEntry* FindRoundWrite(const unsigned char* core) noexcept {
    if(!roundRows.Allocated() || !core)return nullptr;
    const int home=RoundHome(core);
    for(int i=home;i<home+2;++i) {
        if(roundRows[i].core==core) {
            if(RoundMatches(roundRows[i],core))return &roundRows[i];
            if(roundRows[i].skippedObj)tandemSkipActive.fetch_sub(1,std::memory_order_relaxed);
            roundRows[i]=RoundEntry{};
        }
    }
    return nullptr;
}

// ---- Tracked proximity-fuzed rounds (AIR / VT) ----
struct TrackedProx {
    unsigned char* round=nullptr;
    const void* vtable=nullptr;
    const void* owner=nullptr;
    float spawnPos[3]{};
    float prevPos[3]{};
    float radius=6.0f,armDist=15.0f;
    std::int32_t team=0,lastAge=-1;
    ULONGLONG bornMs=0;
};
constexpr std::size_t kMostProx=512;
std::vector<TrackedProx> proxRounds;
SRWLOCK proxLock=SRWLOCK_INIT;

// ---- Pending rear-cone spall & tandem precursor chip hits (settled on game thread) ----
struct SpallEvent {
    float point[3]{},dir[3]{};
    float damage=0.0f,radius=0.0f,cosHalf=0.8f;
    std::int32_t team=0;
    WeakRef attacker;
    const void* excludeObj=nullptr;
};
struct ChipHit {
    float at[3]{};
    float damage=0.0f;
    std::int32_t team=0;
    WeakRef attacker;
};
constexpr std::size_t kMostSpalls=64;
std::vector<SpallEvent> pendingSpalls;
std::vector<ChipHit> pendingChips;
SRWLOCK spallLock=SRWLOCK_INIT;

// Spawn only on the simulation tick, outside both the stock hit recorder and the spawn hook.
enum class SecondaryKind { sabot, bounce, fins };
struct Secondary {
    WeakRef owner;
    std::int32_t team;
    SecondaryKind kind;
    float origin[3],axis[3],damage,speed;
};
std::vector<Secondary> pendingSecondary;

void FireSecondary(const Secondary& s) noexcept {
    if(!edf41c::Ready() || objref::Identity(s.owner.Ref())!=objref::Life::present ||
       !IsOnlineAuthority(s.owner.Obj()))return;
    const bool bounce=s.kind==SecondaryKind::bounce;
    const bool fins=s.kind==SecondaryKind::fins;
    alignas(16) float frame[16];
    edf41c::AimMatrix(s.origin,s.axis,frame);
    edf41c::Bullet b;
    b.factory=L"SolidBullet01";
    b.team=s.team;
    b.speed=s.speed;
    b.damage=s.damage;
    b.size=bounce ? .42f : .15f;
    b.life=bounce ? 26 : fins ? 6 : 10;
    b.gravity=bounce ? 1.f : 3.f;
    b.color[0]=bounce ? 4.f : 1.6f;
    b.color[1]=bounce ? 2.2f : .95f;
    b.color[2]=bounce ? .65f : .42f;
    const int count=bounce ? 1 : 3;
    int made=0;
    for(int j=0;j<count;++j) {
        const float phase=2.0943951f*static_cast<float>(j);
        const float spread=bounce ? 0.f : fins ? 1.35f : .24f;
        float dir[3];
        for(int k=0;k<3;++k)
            dir[k]=frame[8+k]+spread*(frame[k]*std::cos(phase)+frame[4+k]*std::sin(phase));
        alignas(16) float matrix[16];
        edf41c::AimMatrix(s.origin,dir,matrix);
        void* object=nullptr;
        if(!edf41c::FireMade(s.owner.Obj(),matrix,b,&object) || !object)continue;
        ++made;
        // The pool may return the parent's address, with the very same owner and vtable.
        // This untagged native bullet must never inherit stopped, penetration or a new bounce.
        const auto* core=static_cast<const unsigned char*>(object)+kRoundCore;
        AcquireSRWLockExclusive(&roundLock);
        if(auto* old=FindRoundWrite(core)) {
            if(old->skippedObj)tandemSkipActive.fetch_sub(1,std::memory_order_relaxed);
            *old=RoundEntry{};
        }
        ReleaseSRWLockExclusive(&roundLock);
    }
    if(Cfg().debug)Log("AMMO secondary %s made=%d/%d damage=%.2f speed=%.2f",
                       bounce ? "bounce" : fins ? "fins" : "sabot",made,count,s.damage,s.speed);
}

// The room's origin moved (origin_shift.h): where each round left from and was last, and the hits still to settle.
OriginShiftHook originShift([](const float* off) noexcept {
    AcquireSRWLockExclusive(&roundLock);
    for(RoundEntry& e:roundRows)if(e.core)AddOffset(e.spawnPos,off);
    ReleaseSRWLockExclusive(&roundLock);
    AcquireSRWLockExclusive(&proxLock);
    for(TrackedProx& p:proxRounds){AddOffset(p.spawnPos,off);AddOffset(p.prevPos,off);}
    ReleaseSRWLockExclusive(&proxLock);
    AcquireSRWLockExclusive(&spallLock);
    for(SpallEvent& s:pendingSpalls)AddOffset(s.point,off);
    for(auto& s:pendingSecondary)AddOffset(s.origin,off);
    for(ChipHit& c:pendingChips)AddOffset(c.at,off);
    ReleaseSRWLockExclusive(&spallLock);
});

// ---- No-pen damage number ring (game thread, 1-frame window) ----
struct NoPenMark { const void* victim=nullptr; ULONGLONG frame=0; };
constexpr std::size_t kNoPenMarks=32;
NoPenMark noPenMarks[kNoPenMarks]{};
std::size_t noPenCursor=0;
SRWLOCK noPenLock=SRWLOCK_INIT;

// ---- Brief HUD fuze banner (game thread writes, draw thread reads) ----
SRWLOCK bannerLock=SRWLOCK_INIT;
wchar_t bannerText[64]{};
ULONGLONG bannerUntil=0;

void PostBanner(const wchar_t* tag) noexcept {
    if(!tag || !tag[0])return;
    AcquireSRWLockExclusive(&bannerLock);
    std::swprintf(bannerText,_countof(bannerText),EDF_TR(L"引信: %ls"),tag);
    bannerUntil=GetTickCount64()+2000;
    ReleaseSRWLockExclusive(&bannerLock);
}

// ---- Online 'AMFZ' vehicle fuze sync (mirrors andryusha.cpp) ----
bool netReady=false;
bool areaOk=false,areaChecked=false;
bool footFuzeHeld=false;
struct SentFuze { WeakRef ref; std::uint8_t seat=0; std::int32_t holder=-1; std::uint8_t fuze=0; bool hasSent=false; ULONGLONG at=0; };
std::vector<SentFuze> sentFuzes;
std::unique_ptr<object_net::StreamGates<64,64>> fuzeGates;
std::uint32_t fuzeGatesRoom=0;

void FuzeReceived(unsigned char* v,const void* block,std::size_t size) noexcept {
    ammo_net::State s;
    if(!netReady || !AmmoBallisticsActive() || !InSession() || !ammo_net::Decode(block,size,s))return;
    __try {
        if(!Readable(v,kHolders+0x18) || v[kDead] || s.seat>=SeatCount(v))return;
        const unsigned char* const seat=SeatAt(v,s.seat);
        const bool here=SeatRider(seat)==Rider::player || AiGunner(v,seat);
        const std::uint32_t room=plugin_net::RoomGeneration();
        if(!fuzeGates) {
            fuzeGates.reset(new(std::nothrow) object_net::StreamGates<64,64>());
            if(!fuzeGates)return;
        }
        if(room!=fuzeGatesRoom){fuzeGates->Reset();fuzeGatesRoom=room;}
        const ObjRef ref=ObjRef::Of(v);
        auto* const gate=fuzeGates->For({ref.obj,ref.ctrl,static_cast<std::uint32_t>(s.holder)},
            [](const void* obj,const void* ctrl) noexcept { return Readable(obj,kObjCtrl+8) && ObjRef{obj,ctrl}.Is(obj); });
        if(!gate || !gate->Admit(s.head,InSession(),here,object_net::SeatController(v,s.seat)))return;
        const auto holders=At<unsigned char*>(v,kHolders);
        const auto count=At<std::uint64_t>(v,kHolderCount);
        if(!holders || static_cast<std::uint64_t>(s.holder)>=count || count>seat_net::kMostHolders)return;
        const unsigned char* w=At<const unsigned char*>(holders+static_cast<std::size_t>(s.holder)*kHolderStride,kHolderWeapon);
        if(!w)return;
        const Profile prof=ReadWeaponProfileRaw(w);
        const bool allowGndAir=IsBlacker505(v);
        const auto next=static_cast<Fuze>(s.fuze);
        if(!ammo::SupportsFuze(prof,allowGndAir) || !ammo::FuzeAllowed(prof,next,allowGndAir))return;
        PutWeaponFuze(w,next,prof);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

int HolderIndexOf(const unsigned char* v,const unsigned char* w) noexcept {
    if(!v || !w || !Readable(v,kHolders+0x18))return -1;
    const auto holders=At<const unsigned char*>(v,kHolders);
    const auto count=At<std::uint64_t>(v,kHolderCount);
    if(!holders || count>seat_net::kMostHolders || !Readable(holders,count*kHolderStride))return -1;
    for(std::uint64_t i=0;i<count;++i)
        if(At<const unsigned char*>(holders+i*kHolderStride,kHolderWeapon)==w)return static_cast<int>(i);
    return -1;
}

void SendVehicleFuze(unsigned char* v,unsigned seat,int holder,Fuze fuze,bool force) noexcept {
    if(!netReady || !v || holder<0 || !object_net::Replicated(InSession(),At<std::uint16_t>(v,0x128)))return;
    object_net::ChainVehicle(v);
    const ULONGLONG now=GameMs();
    SentFuze* slot=nullptr;
    for(auto& x:sentFuzes) {
        if(x.ref.Is(v) && x.holder==holder){slot=&x;break;}
        if(!slot && (!x.ref || !x.ref.Is(x.ref.obj) || now-x.at>ammo_net::kRefreshMs*5))slot=&x;
    }
    if(!slot) {
        if(sentFuzes.size()>=64)sentFuzes.erase(sentFuzes.begin());
        try { sentFuzes.push_back(SentFuze{}); slot=&sentFuzes.back(); } catch(...) { return; }
    }
    if(!slot->ref.Is(v) || slot->holder!=holder)*slot=SentFuze{ObjRef::Of(v),static_cast<std::uint8_t>(seat),holder,0,false,0};
    const auto f=static_cast<std::uint8_t>(fuze);
    if(!force && !ammo_net::Due(f,slot->hasSent,slot->fuze,now,slot->at))return;
    ammo_net::State m;
    m.holder=holder;m.fuze=f;m.seat=static_cast<std::uint8_t>(seat);
    m.head.controller=object_net::SeatController(v,seat);
    if(!object_net::Stamp(&m,sizeof(m)) || !ammo_net::Valid(m))return;
    if(object_net::Send(v,&m,sizeof(m))){slot->fuze=f;slot->hasSent=true;slot->at=now;}
}

// ---- Hostile scan using EDF team manager (mirrors blast_effects.cpp Near) ----
template<class F> void VisitHostiles(std::int32_t myTeam,F&& fn) noexcept {
    unsigned char* manager=nullptr;
    __try {
        manager=At<unsigned char*>(image,edf::kTeamManager);
        if(!manager || !Readable(manager,edf::kTeamRows+8))return;
    } __except(EXCEPTION_EXECUTE_HANDLER){return;}
    const std::int32_t* rel=edf::Relations(image,myTeam);
    auto* const lock=reinterpret_cast<CRITICAL_SECTION*>(manager+kTeamLock);
    EnterCriticalSection(lock);
    __try {
        const auto rows=At<const unsigned char*>(manager,edf::kTeamRows);
        const std::uint64_t teams=rows ? At<std::uint64_t>(rows,kTeamCount) : 0;
        bool stop=false;
        for(std::uint64_t t=0;!stop && t<teams && t<static_cast<std::uint64_t>(::enemypoints::kMaxTeam);++t) {
            if(static_cast<std::int64_t>(t)==myTeam)continue;
            if(rel && rel[t]!=::enemypoints::kEnemyRelation)continue;
            const auto head=At<const unsigned char*>(rows+static_cast<std::size_t>(t)*edf::kTeamStride,0);
            if(!head)continue;
            const unsigned char* n=At<const unsigned char*>(head,kSetLeft);
            for(unsigned k=0;n && n!=head && k<kMostSetNodes;++k) {
                const auto o=At<const unsigned char*>(n,kSetObject);
                if(o && Readable(o,kPosition+12) && !o[kDead]) {
                    if(!fn(o,reinterpret_cast<const float*>(o+kPosition))){stop=true;break;}
                }
                const auto right=At<const unsigned char*>(n,kSetRight);
                if(!At<std::uint8_t>(right,kSetIsNil)) {
                    n=right;
                    for(auto l=At<const unsigned char*>(n,kSetLeft);!At<std::uint8_t>(l,kSetIsNil);l=At<const unsigned char*>(n,kSetLeft))n=l;
                } else {
                    auto p=At<const unsigned char*>(n,kSetParent);
                    while(!At<std::uint8_t>(p,kSetIsNil) && n==At<const unsigned char*>(p,kSetRight)){n=p;p=At<const unsigned char*>(p,kSetParent);}
                    n=p;
                }
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    LeaveCriticalSection(lock);
}

void DealMicroAreaHit(const float at[3],float radius,float damage,std::int32_t team,const WeakRef& attacker) noexcept {
    if(!areaOk || !(damage>0.0f) || !objref::ExistsHeld(attacker))return;
    alignas(16) unsigned char gdi[kGdiSize]={};
    const ObjRef who=attacker.Ref();
    std::memcpy(gdi+kGdiAttacker,&who.obj,8);
    std::memcpy(gdi+kGdiAttackerCtrl,&who.ctrl,8);
    std::memcpy(gdi+kGdiTeam,&team,4);
    const float c[4]={at[0],at[1],at[2],1.0f},imp[4]={0.0f,0.0f,0.0f,1.0f};
    std::memcpy(gdi+kGdiCentre,c,16);
    std::memcpy(gdi+kGdiImpulse,imp,16);
    std::memcpy(gdi+kGdiDamage,&damage,4);
    std::memcpy(gdi+kGdiRadius,&radius,4);
    const std::uint16_t flags=0;
    std::memcpy(gdi+kGdiFlags,&flags,2);
    const float half=0.5f,one=1.0f;
    std::memcpy(gdi+0x64,&half,4);std::memcpy(gdi+0x68,&one,4);
    bool any=false;
    BlastWaveNotBlastBegin();
    __try { reinterpret_cast<AreaFn>(image+kAreaDamage)(gdi,&any,nullptr,nullptr); } __except(EXCEPTION_EXECUTE_HANDLER){}
    BlastWaveNotBlastEnd();
}

void StepSpallsAndChips() noexcept {
    std::vector<SpallEvent> spalls;
    std::vector<ChipHit> chips;
    AcquireSRWLockExclusive(&spallLock);
    spalls.swap(pendingSpalls);
    chips.swap(pendingChips);
    std::vector<Secondary> secondary;
    secondary.swap(pendingSecondary);
    ReleaseSRWLockExclusive(&spallLock);
    for(const auto& s:secondary)FireSecondary(s);
    for(const auto& ch:chips)DealMicroAreaHit(ch.at,0.40f,ch.damage,ch.team,ch.attacker);
    for(const auto& sp:spalls) {
        const float exitPos[3]={sp.point[0]+sp.dir[0]*0.35f,sp.point[1]+sp.dir[1]*0.35f,sp.point[2]+sp.dir[2]*0.35f};
        const float vel[3]={sp.dir[0]*200.0f,sp.dir[1]*200.0f,sp.dir[2]*200.0f};
        if(gpufx::StrikeLayersEnabled())gpufx::QueueStrike(exitPos,sp.dir,vel,true,true);
        struct HitPt { float pos[3]; float dmg; };
        HitPt hits[8]{};
        int nh=0;
        VisitHostiles(sp.team,[&](const unsigned char* o,const float* p) noexcept {
            if(o==sp.excludeObj || nh>=8)return nh<8;
            const double f=ammo::SpallFactor(p[0]-sp.point[0],p[1]-sp.point[1],p[2]-sp.point[2],
                                             sp.dir[0],sp.dir[1],sp.dir[2],sp.radius,sp.cosHalf);
            if(f>0.0) {
                std::memcpy(hits[nh].pos,p,12);
                hits[nh].dmg=static_cast<float>(sp.damage*f);
                ++nh;
            }
            return nh<8;
        });
        for(int i=0;i<nh;++i)DealMicroAreaHit(hits[i].pos,0.40f,hits[i].dmg,sp.team,sp.attacker);
    }
}

bool ReadProxState(const TrackedProx& tr,float pos[3],std::int32_t* outAge,std::int32_t* outLife) noexcept {
    __try {
        unsigned char* c=tr.round+kRoundCore;
        if(Readable(tr.round,kRoundCore+kCoreVel+12) && At<const void*>(tr.round,0)==tr.vtable &&
           At<const void*>(c,kCoreOwner)==tr.owner) {
            const std::uint32_t flags=At<std::uint32_t>(c,kCoreFlags);
            const std::int32_t age=At<std::int32_t>(c,kCoreAge);
            const std::int32_t life=At<std::int32_t>(c,kCoreLife);
            if(!(flags&kFlagDead) && age>=tr.lastAge && age<life) {
                std::memcpy(pos,c+kCorePos,12);
                if(std::isfinite(pos[0]+pos[1]+pos[2])){*outAge=age;*outLife=life;return true;}
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
void TriggerProxDetonate(unsigned char* round,std::int32_t life,const float* burstPos) noexcept {
    __try {
        unsigned char* c=round+kRoundCore;
        if(burstPos && std::isfinite(burstPos[0]+burstPos[1]+burstPos[2]))std::memcpy(c+kCorePos,burstPos,12);
        Put<std::uint32_t>(c,kCoreFlags,At<std::uint32_t>(c,kCoreFlags)|kFlagBlastOnExpiry);
        Put<std::int32_t>(c,kCoreAge,life);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

float SegmentPointDistSq(const float a[3],const float b[3],const float p[3],float q[3]) noexcept {
    const float ab[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    const float ab2=ab[0]*ab[0]+ab[1]*ab[1]+ab[2]*ab[2];
    float t=1.0f;
    if(ab2>1e-6f) {
        const float ap[3]={p[0]-a[0],p[1]-a[1],p[2]-a[2]};
        t=(ap[0]*ab[0]+ap[1]*ab[1]+ap[2]*ab[2])/ab2;
        if(t<0.0f)t=0.0f;
        else if(t>1.0f)t=1.0f;
    }
    q[0]=a[0]+ab[0]*t;q[1]=a[1]+ab[1]*t;q[2]=a[2]+ab[2]*t;
    const float dx=p[0]-q[0],dy=p[1]-q[1],dz=p[2]-q[2];
    return dx*dx+dy*dy+dz*dz;
}

void CollectLockPointsGuarded(std::vector<enemypoints::Point>& out) noexcept {
    out.clear();
    if(!image)return;
    __try {
        const unsigned char* head=nullptr;
        std::uint64_t nodes=0;
        if(edf::LockList(image,head,nodes))enemypoints::Collect(head,nullptr,out,nodes);
    } __except(EXCEPTION_EXECUTE_HANDLER) { out.clear(); }
}

void StepProxRounds() noexcept {
    AcquireSRWLockExclusive(&proxLock);
    if(proxRounds.empty()){ReleaseSRWLockExclusive(&proxLock);return;}
    std::vector<TrackedProx> list;
    list.swap(proxRounds);
    ReleaseSRWLockExclusive(&proxLock);
    static std::vector<enemypoints::Point> lockPts;
    CollectLockPointsGuarded(lockPts);
    const ULONGLONG now=GameMs();
    std::vector<TrackedProx> keep;
    keep.reserve(list.size());
    for(auto& tr:list) {
        if(now-tr.bornMs>15000)continue;
        float pos[3]{};
        std::int32_t age=0,life=0;
        if(!ReadProxState(tr,pos,&age,&life))continue;
        tr.lastAge=age;
        const float dx=pos[0]-tr.spawnPos[0],dy=pos[1]-tr.spawnPos[1],dz=pos[2]-tr.spawnPos[2];
        bool trigger=false;
        float bestD2=tr.radius*tr.radius;
        float bestQ[3]={pos[0],pos[1],pos[2]};
        if(dx*dx+dy*dy+dz*dz>=tr.armDist*tr.armDist) {
            const auto* rel=image ? edf::Relations(image,tr.team) : nullptr;
            if(rel) {
                for(const auto& pt:lockPts) {
                    if(pt.team<0 || pt.team>=enemypoints::kMaxTeam || rel[pt.team]!=enemypoints::kEnemyRelation)continue;
                    float q[3];
                    const float d2=SegmentPointDistSq(tr.prevPos,pos,pt.aim,q);
                    if(d2<=bestD2){bestD2=d2;std::memcpy(bestQ,q,12);trigger=true;}
                }
            }
            if(!trigger) {
                VisitHostiles(tr.team,[&](const unsigned char*,const float* p) noexcept {
                    float q[3];
                    const float d2=SegmentPointDistSq(tr.prevPos,pos,p,q);
                    if(d2<=bestD2){bestD2=d2;std::memcpy(bestQ,q,12);trigger=true;}
                    return true;
                });
            }
        }
        if(trigger) {
            if(Cfg().debug)Log("AMMO prox trigger round=%p r=%.1f d=%.1f",tr.round,tr.radius,std::sqrt(bestD2));
            TriggerProxDetonate(tr.round,life,bestQ);
            continue;
        }
        std::memcpy(tr.prevPos,pos,12);
        keep.push_back(tr);
    }
    if(!keep.empty()) {
        AcquireSRWLockExclusive(&proxLock);
        for(auto& tr:keep)if(proxRounds.size()<kMostProx)proxRounds.push_back(tr);
        ReleaseSRWLockExclusive(&proxLock);
    }
}

void QueueChip(const float point[3],float dmg,std::int32_t team,const void* aObj,const void* aCtrl) noexcept {
    if(!(dmg>0.0f) || !aCtrl)return;
    ChipHit ch{{point[0],point[1],point[2]},dmg,team,WeakRef(ObjRef{aObj,aCtrl})};
    if(!ch.attacker)return;
    AcquireSRWLockExclusive(&spallLock);
    if(pendingChips.size()<kMostSpalls) { try { pendingChips.push_back(std::move(ch)); } catch(...) {} }
    ReleaseSRWLockExclusive(&spallLock);
}
bool PrepareTandemSkip(unsigned char* core,std::uint32_t* outFlags,float* outDmg,std::int32_t* outTeam,
                       const void** outObj,const void** outCtrl) noexcept {
    __try {
        const std::uint32_t flags=At<std::uint32_t>(core,kCoreFlags);
        *outFlags=flags;
        *outDmg=At<float>(core,kCoreGdiDmg);
        *outTeam=At<std::int32_t>(core,kCoreTeam);
        *outObj=At<const void*>(core,kCoreOwner);
        *outCtrl=At<const void*>(core,kCoreOwnerCtrl);
        Put<std::uint32_t>(core,kCoreFlags,(flags&~fuze::kAreaOnHit)|kFlagPierce);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void ClearCorePierce(unsigned char* core) noexcept {
    __try { Put<std::uint32_t>(core,kCoreFlags,At<std::uint32_t>(core,kCoreFlags)&~kFlagPierce); }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
}
void ReadCoreStrikeInfo(const unsigned char* core,float* outDmg,std::int32_t* outTeam,const void** outObj,const void** outCtrl) noexcept {
    *outDmg=0.0f;*outTeam=0;*outObj=nullptr;*outCtrl=nullptr;
    __try {
        *outDmg=At<float>(core,kCoreGdiDmg);
        *outTeam=At<std::int32_t>(core,kCoreTeam);
        *outObj=At<const void*>(core,kCoreOwner);
        *outCtrl=At<const void*>(core,kCoreOwnerCtrl);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
void QueueSecondary(const unsigned char* core,const float* point,const float* velocity,
                    const float* face,SecondaryKind kind,float scale) noexcept {
    Secondary s{};
    const void *obj=nullptr,*ctrl=nullptr;
    ReadCoreStrikeInfo(core,&s.damage,&s.team,&obj,&ctrl);
    s.damage*=scale;
    if(!obj || !ctrl || !(s.damage>0.f) || !std::isfinite(s.damage) ||
       !std::isfinite(point[0]+point[1]+point[2]))return;
    s.owner=ObjRef{obj,ctrl};
    if(!s.owner)return;
    s.kind=kind;
    if(kind==SecondaryKind::sabot) {
        const float len=std::sqrt(velocity[0]*velocity[0]+velocity[1]*velocity[1]+velocity[2]*velocity[2]);
        if(!(len>1e-3f && std::isfinite(len)))return;
        for(int i=0;i<3;++i) {
            s.axis[i]=velocity[i]/len;
            s.origin[i]=point[i];
        }
        s.speed=(std::min)(len*.32f,3.f);
    } else {
        ammo::Deflection d{};
        if(!face || !ammo::ReflectStrike(velocity,face,d))return;
        const bool bounce=kind==SecondaryKind::bounce;
        for(int i=0;i<3;++i) {
            s.axis[i]=bounce ? d.dir[i] : d.normal[i];
            s.origin[i]=point[i]+d.normal[i]*(bounce ? .26f : .10f);
        }
        s.speed=bounce ? d.speed*.62f : (std::min)(d.speed*.18f,1.6f);
    }
    AcquireSRWLockExclusive(&spallLock);
    if(pendingSecondary.size()<kMostSpalls) {
        try { pendingSecondary.push_back(std::move(s)); } catch(...) {}
    }
    ReleaseSRWLockExclusive(&spallLock);
}
const unsigned char* BodyObjGuarded(std::uint32_t bodyId) noexcept {
    __try { return reinterpret_cast<BodyObjectFn>(image+kBodyObject)(bodyId); } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}
bool ReadSpawnInfo(unsigned char* round,const unsigned char* weapon,const void** outVt,const void** outOwner,
                   std::int32_t* outTeam,float pos[3],Profile* outProf,bool* outBomb) noexcept {
    __try {
        unsigned char* core=round+kRoundCore;
        if(!Readable(round,kRoundCore+kCoreVel+12))return false;
        *outVt=At<const void*>(round,0);
        *outOwner=At<const void*>(core,kCoreOwner);
        *outTeam=At<std::int32_t>(core,kCoreTeam);
        std::memcpy(pos,core+kCorePos,12);
        *outBomb=IsBombClass(round);
        *outProf=ReadWeaponProfileRaw(weapon);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void WidenAirburstBlast(unsigned char* round,float r) noexcept {
    __try {
        unsigned char* core=round+kRoundCore;
        if(r>At<float>(core,kCoreBlast)){Put<float>(core,kCoreBlast,r);Put<float>(core,kCoreFireball,r);}
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
void RestoreCoreFlags(unsigned char* core,std::uint32_t saved) noexcept {
    __try { Put<std::uint32_t>(core,kCoreFlags,saved); } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
bool IsBulletGuarded(const unsigned char* round) noexcept {
    __try { return Readable(round,kRoundCore+kCoreVel+12) && gravity::IsA(round,kTdBullet); }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void ReadRoundAxisGuarded(const unsigned char* core,blastfrag::Motion* out) noexcept {
    __try {
        const float* v=reinterpret_cast<const float*>(core+kCoreVel);
        const double sp=std::sqrt(static_cast<double>(v[0])*v[0]+v[1]*v[1]+v[2]*v[2]);
        if(std::isfinite(sp) && sp>=1.0) {
            out->axis=blast::Vec3{static_cast<float>(v[0]/sp),static_cast<float>(v[1]/sp),static_cast<float>(v[2]/sp)};
            out->speed=sp;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
int ReadFootWeapons(const unsigned char* h,unsigned char* out[4]) noexcept {
    int nw=0;
    __try {
        const auto sets=At<const unsigned char*>(h,kHumanSets);
        const auto count=At<std::uint64_t>(h,kHumanSetCount);
        if(count && count<=4 && Readable(sets,count*kHumanSetStride)) {
            nw=static_cast<int>(count);
            for(std::uint64_t k=0;k<count;++k) {
                const auto entry=At<unsigned char* const*>(sets+k*kHumanSetStride,kHumanSetWeapon);
                if(Readable(entry,8) && *entry && Readable(*entry,kWeaponPierce+4))out[k]=*entry;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){nw=0;}
    return nw;
}

object_net::BasicGate<4> footReceived[netref::kPlayerSlots]{};
std::uint32_t footOrigin=0,footSequence=0;
ULONGLONG footAt=0;
void ResetFootNetwork() noexcept {
    for(auto& gate:footReceived)gate={};
    footOrigin=footSequence=0;footAt=0;
}
std::uint32_t FootWeaponKey(const unsigned char* w) noexcept {
    std::size_t length=0;
    const auto* file=WeaponFile(w,&length);
    return ammo_net::WeaponKey(file,length);
}
bool ReceiveFoot(std::uint32_t,const char* puid,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    ammo_net::Foot m;
    if(!InSession() || !AmmoBallisticsActive() || !ammo_net::DecodeFoot(bytes,size,m))return false;
    __try {
        MarkIdentities ids{};
        if(!SenderIsPlayer(m.player,puid,&ids))return false;
        const auto* h=static_cast<const unsigned char*>(ids.player.obj);
        if(!Readable(h,kHumanSetCount+8) || edf::IsPlayer(h) || At<void*>(h,kHumanVehicle))return false;
        if(ids.slot<0 || ids.slot>=netref::kPlayerSlots || !footReceived[ids.slot].AdmitSequence(m.origin,m.sequence))return false;
        unsigned char* weapons[4]{};
        const int count=ReadFootWeapons(h,weapons);
        for(int i=0;i<count;++i) {
            if(!weapons[i] || !m.weapon[i] || m.weapon[i]!=FootWeaponKey(weapons[i]))continue;
            const auto p=AmmoProfileOfWeapon(weapons[i]);
            const auto mode=static_cast<Fuze>(m.mode[i]);
            if(ammo::SupportsFuze(p,false) && ammo::FuzeAllowed(p,mode,false))PutWeaponFuze(weapons[i],mode,p);
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void StepFootFuzeKey() noexcept {
    unsigned char* const h=PlayerHuman();
    if(!h || !Readable(h,kHumanSetCount+8) || At<void*>(h,kHumanVehicle)!=nullptr){footFuzeHeld=false;return;}
    std::uint16_t buttons=0;
    const auto mask=static_cast<unsigned>(Cfg().ammoFuzeButton);
    const bool down=KeyDown(Cfg().ammoFuzeKey) ||
        (mask && MapPadButtons(&buttons) && seatsw::ChordHeld(buttons,mask));
    const bool press=down && !footFuzeHeld;
    footFuzeHeld=down;
    const auto now=GameMs();
    const bool send=InSession() && plugin_net::Ready() && (press || !footAt || now-footAt>=ammo_net::kRefreshMs);
    if(!press && !send)return;
    if(send)footAt=now;
    ammo_net::Foot m;
    bool changed=false,any=false;
    unsigned char* weapons[4]{};
    const int nw=ReadFootWeapons(h,weapons);
    for(int i=0;i<nw;++i) {
        if(!weapons[i])continue;
        const Profile p=AmmoProfileOfWeapon(weapons[i]);
        if(!ammo::SupportsFuze(p,false))continue;
        Fuze mode=GetWeaponFuze(weapons[i],&p);
        if(press && !changed) {
            mode=ammo::NextFuze(p,mode,false);
            PutWeaponFuze(weapons[i],mode,p);
            const wchar_t* tag=ammo::FuzeTag(p,mode,false);
            PostBanner(tag);
            if(Cfg().debug)Log("AMMO foot weapon=%p fuze -> %ls",weapons[i],tag);
            changed=true;
        }
        if(send && (m.weapon[i]=FootWeaponKey(weapons[i]))!=0) {
            m.mode[i]=static_cast<std::uint8_t>(mode);
            any=true;
        }
    }
    if(!any || !EncodeNetRef(h,m.player) || !netref::IsPlayer(m.player))return;
    if(!footOrigin)footOrigin=plugin_net::NewOrigin();
    if(!++footSequence)++footSequence;
    m.origin=footOrigin;m.sequence=footSequence;
    plugin_net::Broadcast(&m,sizeof(m));
}
}  // namespace

plugin_net::Channel FootFuzeNetChannel() noexcept {
    plugin_net::Channel c;
    c.local=true;c.name="infantry fuze";c.magic=ammo_net::kFootMagic;c.version=1;
    c.minSize=c.maxSize=sizeof(ammo_net::Foot);
    c.receive=&ReceiveFoot;c.reset=&ResetFootNetwork;
    return c;
}

bool InstallAmmoBallistics() noexcept {
    netReady=object_net::Install() && object_net::Register(ammo_net::kMagic,&FuzeReceived);
    Log("AMMO ballistics installed (net=%d, room protocol %lld)",netReady ? 1 : 0,static_cast<long long>(kAllForcesRoomProtocol));
    return true;
}

bool AmmoBallisticsActive() noexcept { return Cfg().enabled && ExplosionModelInEffect(); }

void AmmoBallisticsTick() noexcept {
    if(!areaChecked) {
        areaChecked=true;
        areaOk=image && Matches(kAreaDamage,kAreaDamageSig,sizeof(kAreaDamageSig));
    }
    if(!AmmoBallisticsActive())return;
    StepSpallsAndChips();
    StepProxRounds();
    StepFootFuzeKey();
}

void ResetAmmoBallistics() noexcept {
    AcquireSRWLockExclusive(&settingsLock);
    weaponSettings.clear();
    ReleaseSRWLockExclusive(&settingsLock);
    AcquireSRWLockExclusive(&roundLock);
    if(roundRows.Allocated())for(int i=0;i<kRoundsCap;++i)roundRows[i]=RoundEntry{};
    roundSeq=0;
    tandemSkipActive.store(0,std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&roundLock);
    AcquireSRWLockExclusive(&proxLock);
    proxRounds.clear();
    ReleaseSRWLockExclusive(&proxLock);
    AcquireSRWLockExclusive(&spallLock);
    pendingSpalls.clear();
    pendingChips.clear();
    pendingSecondary.clear();
    ReleaseSRWLockExclusive(&spallLock);
    AcquireSRWLockExclusive(&noPenLock);
    for(auto& m:noPenMarks)m=NoPenMark{};
    ReleaseSRWLockExclusive(&noPenLock);
    AcquireSRWLockExclusive(&bannerLock);
    bannerText[0]=0;bannerUntil=0;
    ReleaseSRWLockExclusive(&bannerLock);
    sentFuzes.clear();
    if(fuzeGates)fuzeGates->Reset();
    footFuzeHeld=false;
}

void AmmoOnSpawn(unsigned char* round,const unsigned char* weapon) noexcept {
    if(!AmmoBallisticsActive() || !round || !weapon)return;
    Profile prof{};
    const void* vt=nullptr,*owner=nullptr;
    float pos[3]{};
    std::int32_t team=0;
    bool bomb=false;
    if(!ReadSpawnInfo(round,weapon,&vt,&owner,&team,pos,&prof,&bomb))return;
    if(bomb && prof.warhead!=ammo::Warhead::stock){prof.casing=blastfrag::Casing::bomb;prof.hasFuzeDelay=true;}
    if(prof.warhead==ammo::Warhead::stock)return;
    const Fuze fuze=GetWeaponFuze(weapon,&prof);
    if(prof.isShapedCharge && fuze==Fuze::airburst && prof.proxRadius>0.0)
        WidenAirburstBlast(round,static_cast<float>(prof.proxRadius));

    if(!roundRows.Allocate("AMMO round state"))return;
    unsigned char* core=round+kRoundCore;
    RoundEntry e{};
    e.core=core;e.vtable=vt;e.owner=owner;e.profile=prof;e.fuze=fuze;
    std::memcpy(e.spawnPos,pos,12);
    e.penLeft=prof.penMm;
    AcquireSRWLockExclusive(&roundLock);
    e.seq=++roundSeq;
    const int home=RoundHome(core);
    RoundEntry* slot=&roundRows[home];
    if(roundRows[home+1].core==core || (roundRows[home].core!=core && (!roundRows[home+1].core ||
       (roundRows[home].core && roundRows[home+1].seq<roundRows[home].seq))))slot=&roundRows[home+1];
    if(slot->skippedObj)tandemSkipActive.fetch_sub(1,std::memory_order_relaxed);
    *slot=e;
    ReleaseSRWLockExclusive(&roundLock);

    if(prof.warhead==ammo::Warhead::apfsds || prof.warhead==ammo::Warhead::apds)
        QueueSecondary(core,pos,reinterpret_cast<const float*>(core+kCoreVel),nullptr,SecondaryKind::sabot,.025f);

    if(fuze==Fuze::airburst && prof.proxRadius>0.0) {
        TrackedProx tr{round,vt,owner,{pos[0],pos[1],pos[2]},{pos[0],pos[1],pos[2]},
                       static_cast<float>(prof.proxRadius),static_cast<float>(prof.proxArmDist),team,-1,GameMs()};
        AcquireSRWLockExclusive(&proxLock);
        if(proxRounds.size()<kMostProx) {
            try { proxRounds.push_back(tr); } catch(...) {}
        }
        ReleaseSRWLockExclusive(&proxLock);
    }
}

void AmmoAfterSettle(unsigned char* core) noexcept {
    if(!core || !roundRows.Allocated())return;
    AcquireSRWLockExclusive(&roundLock);
    RoundEntry* e=FindRoundWrite(core);
    if(e && e->restoreFlags) {
        const std::uint32_t saved=e->savedFlags;
        e->restoreFlags=false;
        ReleaseSRWLockExclusive(&roundLock);
        RestoreCoreFlags(core,saved);
        return;
    }
    ReleaseSRWLockExclusive(&roundLock);
}

AmmoHitAction AmmoBeforeHit(void* corePtr,const float* vel,std::uint32_t bodyId,const float* point,const float* normal) noexcept {
    if(!AmmoBallisticsActive() || !corePtr || !vel || !point || !normal || !roundRows.Allocated())return AmmoHitAction::proceed;
    auto* const core=static_cast<unsigned char*>(corePtr);
    const unsigned char* target=BodyObjGuarded(bodyId);
    if(!target) {
        AcquireSRWLockExclusive(&roundLock);
        RoundEntry* e=FindRoundWrite(core);
        if(e && e->restoreFlags) {
            const std::uint32_t saved=e->savedFlags;
            e->restoreFlags=false;
            ReleaseSRWLockExclusive(&roundLock);
            RestoreCoreFlags(core,saved);
            return AmmoHitAction::proceed;
        }
        ReleaseSRWLockExclusive(&roundLock);
        return AmmoHitAction::proceed;   // terrain / map hit
    }

    const blastfrag::Armour armour=blastfrag::ClassifyTarget(target);
    const float vLen=std::sqrt(vel[0]*vel[0]+vel[1]*vel[1]+vel[2]*vel[2]);
    const float nLen=std::sqrt(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
    const double cosA=(vLen>1e-3f && nLen>1e-3f) ? std::fabs(vel[0]*normal[0]+vel[1]*normal[1]+vel[2]*normal[2])/(vLen*nLen) : 1.0;

    AcquireSRWLockExclusive(&roundLock);
    RoundEntry* e=FindRoundWrite(core);
    if(!e){ReleaseSRWLockExclusive(&roundLock);return AmmoHitAction::proceed;}
    if(e->stopped){ReleaseSRWLockExclusive(&roundLock);return AmmoHitAction::skip;}
    if(e->skippedObj && e->skippedObj==target){ReleaseSRWLockExclusive(&roundLock);return AmmoHitAction::skip;}
    if(e->restoreFlags) {
        const std::uint32_t saved=e->savedFlags;
        e->restoreFlags=false;
        RestoreCoreFlags(core,saved);
    }

    if(e->profile.isShapedCharge && e->fuze!=Fuze::airburst) {
        if(e->profile.isTandem && !e->precursorUsed && blastfrag::IsSoftArmour(armour)) {
            std::uint32_t flags=0;float dmg=0.0f;std::int32_t team=0;const void* aObj=nullptr,*aCtrl=nullptr;
            if(PrepareTandemSkip(core,&flags,&dmg,&team,&aObj,&aCtrl)) {
                e->precursorUsed=true;
                e->skippedObj=target;
                e->savedFlags=flags;
                e->restoreFlags=true;
                tandemSkipActive.fetch_add(1,std::memory_order_relaxed);
                ReleaseSRWLockExclusive(&roundLock);
                if(Cfg().debug)Log("AMMO tandem skip round=%p target=%p chip=%.1f",core,target,dmg*0.20f);
                QueueChip(point,dmg*0.20f,team,aObj,aCtrl);
                return AmmoHitAction::skip;
            }
        }
        if(!e->primaryTarget) {
            e->primaryTarget=target;
            std::memcpy(e->primaryNormal,normal,12);
            std::memcpy(e->primaryVel,vel,12);
        }
        ReleaseSRWLockExclusive(&roundLock);
        return AmmoHitAction::proceed;
    }

    if(!e->profile.isKinetic){ReleaseSRWLockExclusive(&roundLock);return AmmoHitAction::proceed;}
    if(e->priorHits>0 && e->pendingTarget==target){ReleaseSRWLockExclusive(&roundLock);return AmmoHitAction::proceed;}

    const float dx=point[0]-e->spawnPos[0],dy=point[1]-e->spawnPos[1],dz=point[2]-e->spawnPos[2];
    const double dist=std::sqrt(dx*dx+dy*dy+dz*dz);
    const double penNow=(e->priorHits==0) ? ammo::EffectivePen(e->profile,dist) : (std::min)(e->penLeft,ammo::EffectivePen(e->profile,dist));
    const ammo::StrikeResult res=ammo::ResolveKineticStrike(e->profile,penNow,armour,cosA,e->priorHits,dist);
    e->penLeft=res.penLeft;
    ++e->priorHits;
    e->pendingTarget=target;
    e->pendingScale=static_cast<float>(res.damageScale);
    e->pendingSoundHint=(res.outcome==Outcome::noPen || res.outcome==Outcome::ricochet) ? 0 :
                        (res.outcome==Outcome::penetrated || res.outcome==Outcome::weak) ? 1 : -1;
    const int hitNum=e->priorHits;
    const bool stop=res.stopRound;
    const bool spall=res.spawnSpall;
    const Profile profCopy=e->profile;
    if(stop)e->stopped=true;
    ReleaseSRWLockExclusive(&roundLock);

    if(Cfg().debug)Log("AMMO hit wh=%u arm=%u dist=%.0f cos=%.2f out=%u scale=%.2f pen=%.0f/%.0f hit=%d stop=%d spall=%d",
                       static_cast<unsigned>(profCopy.warhead),static_cast<unsigned>(armour),dist,cosA,
                       static_cast<unsigned>(res.outcome),res.damageScale,penNow,res.penLeft,hitNum,stop?1:0,spall?1:0);

    if(stop)ClearCorePierce(core);
    const bool bounced=res.outcome==Outcome::ricochet;
    if(bounced)gpufx::QueueStrike(point,normal,vel,true,true,true);
    if(bounced || (res.outcome==Outcome::noPen && blastfrag::CanRicochetArmour(armour))) {
        const float residual=static_cast<float>(ammo::RangeDamageScale(profCopy,dist)*
            std::pow(profCopy.pierceDamageDecay,hitNum-1));
        if(bounced)QueueSecondary(core,point,vel,normal,SecondaryKind::bounce,.38f*residual);
        if(profCopy.warhead==ammo::Warhead::apfsds)
            QueueSecondary(core,point,vel,normal,SecondaryKind::fins,.02f*residual);
    }
    if(res.outcome==Outcome::noPen || res.outcome==Outcome::ricochet)AmmoNoteNoPenHit(target);
    if(spall && vLen>1e-3f) {
        float baseDmg=0.0f;std::int32_t team=0;const void* aObj=nullptr,*aCtrl=nullptr;
        ReadCoreStrikeInfo(core,&baseDmg,&team,&aObj,&aCtrl);
        const float dir[3]={vel[0]/vLen,vel[1]/vLen,vel[2]/vLen};
        const float dealt=static_cast<float>(baseDmg*res.damageScale*profCopy.spallShare);
        if(dealt>0.0f)AmmoQueueSpall(point,dir,dealt,static_cast<float>(profCopy.spallRadius),
                                     static_cast<float>(profCopy.spallCos),team,aObj,aCtrl,target);
    }
    return AmmoHitAction::proceed;
}

int AmmoHitSoundHint(const void* corePtr) noexcept {
    if(!corePtr || !roundRows.Allocated())return -1;
    AcquireSRWLockShared(&roundLock);
    const RoundEntry* e=FindRoundRead(static_cast<const unsigned char*>(corePtr));
    const int hint=e ? e->pendingSoundHint : -1;
    ReleaseSRWLockShared(&roundLock);
    return hint;
}

float AmmoDirectDamageScale(const unsigned char* core,const void* target) noexcept {
    if(!AmmoBallisticsActive() || !core || !target || !roundRows.Allocated())return 1.0f;
    AcquireSRWLockShared(&roundLock);
    const RoundEntry* e=FindRoundRead(core);
    const float scale=(e && e->pendingTarget==target) ? e->pendingScale : 1.0f;
    ReleaseSRWLockShared(&roundLock);
    return scale;
}

void AmmoNoteNoPenHit(const void* victim) noexcept {
    if(!victim)return;
    const ULONGLONG f=GameFrame();
    AcquireSRWLockExclusive(&noPenLock);
    noPenMarks[noPenCursor%kNoPenMarks]=NoPenMark{victim,f};
    ++noPenCursor;
    ReleaseSRWLockExclusive(&noPenLock);
}
bool AmmoWasNoPenHit(const void* victim) noexcept {
    if(!victim)return false;
    const ULONGLONG f=GameFrame();
    AcquireSRWLockShared(&noPenLock);
    bool hit=false;
    for(const auto& m:noPenMarks)if(m.victim==victim && f-m.frame<=1){hit=true;break;}
    ReleaseSRWLockShared(&noPenLock);
    return hit;
}

bool AmmoHasTandemSkips() noexcept { return tandemSkipActive.load(std::memory_order_relaxed)>0; }
bool AmmoShouldSkipBody(const void* collector,std::uint32_t bodyId) noexcept {
    if(!collector || !roundRows.Allocated())return false;
    const unsigned char* core=At<const unsigned char*>(collector,kCollectorCore);
    if(!core)return false;
    const unsigned char* target=reinterpret_cast<BodyObjectFn>(image+kBodyObject)(bodyId);
    if(!target)return false;
    AcquireSRWLockShared(&roundLock);
    const RoundEntry* e=FindRoundRead(core);
    const bool skip=e && e->skippedObj==target;
    ReleaseSRWLockShared(&roundLock);
    return skip;
}

bool AmmoFillBurst(const unsigned char* sourceGdi,float,blastfrag::Burst* out) noexcept {
    if(!AmmoBallisticsActive() || !sourceGdi || !out)return false;
    const unsigned char* round=sourceGdi-kRoundGdi;
    const unsigned char* core=sourceGdi-kCoreGdi;
    if(!IsBulletGuarded(round))return false;

    Profile prof{};
    Fuze fuze=Fuze::impact;
    bool haveEntry=false;
    const void* primary=nullptr;
    float pNorm[3]{0.0f,1.0f,0.0f};
    if(roundRows.Allocated()) {
        AcquireSRWLockShared(&roundLock);
        if(const RoundEntry* e=FindRoundRead(core)) {
            prof=e->profile;fuze=e->fuze;primary=e->primaryTarget;
            std::memcpy(pNorm,e->primaryNormal,12);haveEntry=true;
        }
        ReleaseSRWLockShared(&roundLock);
    }
    if(!haveEntry) {
        if(const void* w=RoundWeapon(sourceGdi)) {
            prof=AmmoProfileOfWeapon(static_cast<const unsigned char*>(w));
            fuze=GetWeaponFuze(w,&prof);
        }
    }
    if(prof.warhead==ammo::Warhead::stock)return false;

    if(prof.casing!=blastfrag::Casing::none || prof.warhead==ammo::Warhead::thermobaric)out->casing=prof.casing;
    out->kind=ammo::FragKindFor(prof,fuze);
    out->charge=prof.charge;
    out->warhead=static_cast<std::uint8_t>(prof.warhead);
    out->fuze=static_cast<std::uint8_t>(fuze);
    out->isShapedCharge=prof.isShapedCharge;
    out->isDelay=(fuze==Fuze::delay && prof.hasFuzeDelay);
    out->primaryTarget=primary;
    std::memcpy(out->primaryNormal,pNorm,12);
    out->penMm=prof.penMm;
    out->jetShare=prof.heatJetShare;
    out->splashShare=prof.isShapedCharge ? prof.heatSplashShare : 1.0;
    out->spallShare=prof.spallShare;
    out->spallRadius=prof.spallRadius;
    out->spallCos=prof.spallCos;
    out->weakMultiplier=prof.weakMultiplier;
    out->noPenFloor=prof.noPenFloor;
    out->delayBurialRatio=prof.delayBurialRatio;
    out->delaySeconds=prof.delaySeconds;
    out->delayBuildingScale=prof.delayBuildingScale;
    if(!(out->motion.speed>=1.0))ReadRoundAxisGuarded(core,&out->motion);
    return true;
}

blastfx::Charge AmmoChargeOfGdi(const unsigned char* sourceGdi,float,bool* isDelay,double* burialRatio,
                                double* buildingScale) noexcept {
    if(isDelay)*isDelay=false;
    if(burialRatio)*burialRatio=0.7;
    if(buildingScale)*buildingScale=1.6;
    if(!AmmoBallisticsActive() || !sourceGdi)return blastfx::Charge::tnt;
    const unsigned char* round=sourceGdi-kRoundGdi;
    const unsigned char* core=sourceGdi-kCoreGdi;
    if(!IsBulletGuarded(round))return blastfx::Charge::tnt;
    if(roundRows.Allocated()) {
        AcquireSRWLockShared(&roundLock);
        if(const RoundEntry* e=FindRoundRead(core)) {
            const blastfx::Charge ch=e->profile.charge;
            if(isDelay)*isDelay=(e->fuze==Fuze::delay && e->profile.hasFuzeDelay);
            if(burialRatio)*burialRatio=e->profile.delayBurialRatio;
            if(buildingScale)*buildingScale=e->profile.delayBuildingScale;
            ReleaseSRWLockShared(&roundLock);
            return ch;
        }
        ReleaseSRWLockShared(&roundLock);
    }
    if(const void* w=RoundWeapon(sourceGdi)) {
        const Profile p=AmmoProfileOfWeapon(static_cast<const unsigned char*>(w));
        const Fuze f=GetWeaponFuze(w,&p);
        if(isDelay)*isDelay=(f==Fuze::delay && p.hasFuzeDelay);
        if(burialRatio)*burialRatio=p.delayBurialRatio;
        if(buildingScale)*buildingScale=p.delayBuildingScale;
        return p.charge;
    }
    return blastfx::Charge::tnt;
}

void AmmoQueueSpall(const float point[3],const float dir[3],float damage,float radius,float cosHalf,
                    std::int32_t team,const void* attackerObj,const void* attackerCtrl,const void* excludeObj) noexcept {
    if(!point || !dir || !(damage>0.0f) || !(radius>0.0f) || !attackerCtrl)return;
    SpallEvent sp{};
    std::memcpy(sp.point,point,12);
    std::memcpy(sp.dir,dir,12);
    sp.damage=damage;sp.radius=radius;sp.cosHalf=cosHalf;sp.team=team;
    sp.attacker=WeakRef(ObjRef{attackerObj,attackerCtrl});
    sp.excludeObj=excludeObj;
    if(!sp.attacker)return;
    AcquireSRWLockExclusive(&spallLock);
    if(pendingSpalls.size()<kMostSpalls) { try { pendingSpalls.push_back(std::move(sp)); } catch(...) {} }
    ReleaseSRWLockExclusive(&spallLock);
}

Profile AmmoProfileOfWeapon(const unsigned char* weapon) noexcept {
    if(!weapon)return Profile{};
    __try { return ReadWeaponProfileRaw(weapon); } __except(EXCEPTION_EXECUTE_HANDLER){return Profile{};}
}
Fuze AmmoWeaponFuze(const void* weapon) noexcept {
    if(!weapon)return Fuze::impact;
    const Profile p=AmmoProfileOfWeapon(static_cast<const unsigned char*>(weapon));
    return GetWeaponFuze(weapon,&p);
}
bool AmmoWeaponFuzeTag(const void* weapon,bool isBlacker505,wchar_t* outTag,std::size_t cap) noexcept {
    if(!weapon || !AmmoBallisticsActive())return false;
    const Profile p=AmmoProfileOfWeapon(static_cast<const unsigned char*>(weapon));
    if(!ammo::SupportsFuze(p,isBlacker505))return false;
    if(outTag && cap>0)CopyWide(outTag,cap,ammo::FuzeTag(p,GetWeaponFuze(weapon,&p),isBlacker505));
    return true;
}

bool AmmoCycleWeaponFuze(unsigned char* vehicle,unsigned seat,unsigned char* weapon) noexcept {
    return AmmoCycleWeaponGroupFuze(vehicle,seat,&weapon,weapon ? 1 : 0);
}

bool AmmoCycleWeaponGroupFuze(unsigned char* vehicle,unsigned seat,unsigned char* const* weapons,int count) noexcept {
    if(!weapons || count<=0 || !AmmoBallisticsActive())return false;
    const bool allowGndAir=IsBlacker505(vehicle);
    unsigned char* lead=nullptr;
    Profile leadProf{};
    for(int i=0;i<count;++i) {
        if(!weapons[i])continue;
        const Profile p=AmmoProfileOfWeapon(weapons[i]);
        if(ammo::SupportsFuze(p,allowGndAir)){lead=weapons[i];leadProf=p;break;}
    }
    if(!lead)return false;
    const Fuze next=ammo::NextFuze(leadProf,GetWeaponFuze(lead,&leadProf),allowGndAir);
    for(int i=0;i<count;++i) {
        unsigned char* const w=weapons[i];
        if(!w)continue;
        const Profile p=AmmoProfileOfWeapon(w);
        if(!ammo::SupportsFuze(p,allowGndAir) || !ammo::FuzeAllowed(p,next,allowGndAir))continue;
        PutWeaponFuze(w,next,p);
        if(vehicle) {
            const int holder=HolderIndexOf(vehicle,w);
            if(holder>=0)SendVehicleFuze(vehicle,seat,holder,next,true);
        }
    }
    const wchar_t* tag=ammo::FuzeTag(leadProf,next,allowGndAir);
    PostBanner(tag);
    if(Cfg().debug)Log("AMMO v=%p seat=%u group=%d weapon=%p fuze -> %ls",vehicle,seat,count,lead,tag);
    return true;
}

void AmmoVehicleNetTick(unsigned char* vehicle,unsigned seat,bool localRider,unsigned char* const* weapons,int count) noexcept {
    if(!vehicle || !netReady || !AmmoBallisticsActive() || !InSession())return;
    if(object_net::Replicated(true,At<std::uint16_t>(vehicle,0x128)))object_net::ChainVehicle(vehicle);
    if(!localRider || !weapons || count<=0)return;
    for(int i=0;i<count;++i) {
        if(!weapons[i])continue;
        const int holder=HolderIndexOf(vehicle,weapons[i]);
        if(holder<0)continue;
        const Profile p=AmmoProfileOfWeapon(weapons[i]);
        const Fuze f=GetWeaponFuze(weapons[i],&p);
        if(f==ammo::DefaultFuze(p)) {
            bool tracked=false;
            for(const auto& x:sentFuzes)if(x.hasSent && x.ref.Is(vehicle) && x.holder==holder){tracked=true;break;}
            if(!tracked)continue;
        }
        SendVehicleFuze(vehicle,seat,holder,f,false);
    }
}

bool AmmoFuzeBanner(wchar_t* out,std::size_t cap) noexcept {
    if(!out || cap==0)return false;
    const ULONGLONG now=GetTickCount64();
    AcquireSRWLockShared(&bannerLock);
    const bool active=bannerText[0]!=0 && now<bannerUntil;
    if(active)CopyWide(out,cap,bannerText);
    ReleaseSRWLockShared(&bannerLock);
    return active;
}

int AmmoCountNearbyEnemies(const float at[3],std::int32_t myTeam,float radius) noexcept {
    if(!at || !(radius>0.0f))return 0;
    const float r2=radius*radius;
    int n=0;
    VisitHostiles(myTeam,[&](const unsigned char*,const float* p) noexcept {
        const float dx=p[0]-at[0],dy=p[1]-at[1],dz=p[2]-at[2];
        if(dx*dx+dy*dy+dz*dz<=r2)++n;
        return n<16;
    });
    return n;
}

}  // namespace crew
