// V9 VZ-9 Avrocar's 360-degree gun ring (zw_ringgun.h; the pure part and the wire zw_ringgun_logic.h).
#include "zw_ringgun.h"
#include "zw_ringgun_logic.h"
#include "zw_vehicle_catalog.h"
#include "zw_vehicle_dispatch.h"
#include "command_identity.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "edf/seat.h"
#include "heli.h"
#include "jet.h"
#include "memory.h"
#include "net_object_resolve.h"
#include "netprobe.h"
#include "objref.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "ride_native.h"
#include <cmath>
#include <cstdint>

namespace crew {
namespace {
constexpr int kHullsMost=16;
// Vehicle weapon holders (zw_vehicle_gear.cpp, support_firepower.cpp): +0x638 the array, +0x648 its count, 0x48 apart, the
// weapon at +0x10. The weapon (emc.cpp, vehmix.h): +0xBE8 rounds left, +0xE0C cooldown frames, +0x89C AmmoDamage (the
// SGO's), +0x788 the damage factor the vehicle's update writes each frame (veh +0x398 x holder +0x40), +0x8B0 AmmoExplosion.
constexpr std::size_t kHolders=0x638,kHolderCount=0x648,kHolderStride=0x48,kHolderWeapon=0x10;
constexpr std::size_t kWeaponRounds=0xBE8,kWeaponCooldown=0xE0C,kWeaponDamage=0x89C,kWeaponFactor=0x788,kWeaponBurst=0x8B0;
// The seat's primary trigger (payload.h, emc.cpp: seat +0x2E4 >= 0.8).
constexpr std::size_t kSeatTrigger=0x2E4;
constexpr int kRingGuns=2;   // holders 0 / 1: VZ9_RING_L / _R

// LaserBullet02 needs its custom parameter ([mode] 0, edf41classes.cpp DevShoot; runeblade_melee.cpp FireBolt).
alignas(4) const std::int32_t kPlainLaser[6]={0,1,12,1,0,0};

bool IsSaucer(const unsigned char* v) noexcept {
    const ZwVehicleSpec* s=ZwVehicleInfo(ZwVehicleKind(v));
    return s && s->behavior==ZwBehavior::saucer && Readable(v,8) && At<const void*>(v,0)==image+s->vtable;
}
unsigned char* GunWeapon(unsigned char* v,int k) noexcept {
    auto* const holders=At<unsigned char*>(v,kHolders);
    const auto count=At<std::size_t>(v,kHolderCount);
    if(!holders || count<kRingGuns || count>8 || !Readable(holders,count*kHolderStride))return nullptr;
    unsigned char* const w=At<unsigned char*>(holders+static_cast<std::size_t>(k)*kHolderStride,kHolderWeapon);
    return w && Readable(w+kWeaponFactor,0x700,true) ? w : nullptr;
}

void FireRound(void* owner,const float* from,const float* to,float damage,float burst) noexcept {
    const float d[3]{to[0]-from[0],to[1]-from[1],to[2]-from[2]};
    float dir[3];
    if(!zwring::Unit(d,dir))return;
    alignas(16) float m[16];
    edf41c::AimMatrix(from,dir,m);
    edf41c::Bullet b;
    b.factory=L"LaserBullet02";b.speed=zwring::kSpeed;b.life=zwring::kLife;b.damage=damage;b.size=zwring::kSize;
    b.color[0]=1.0f;b.color[1]=0.8f;b.color[2]=0.4f;
    b.explosion=burst;
    b.custom=reinterpret_cast<const edf41c::SgoNode*>(kPlainLaser);
    edf41c::Fire(owner,m,b);
}

// ---- the fire sound (every machine; zw_ringgun_logic.h kFireCue) ----
struct Voices { WeakRef hull{}; edf41c::SoundHandle h[kRingGuns]{}; zwring::Voice v[kRingGuns]{}; };
Voices voices[kHullsMost]{};
bool shutdownSet=false,soundLogged=false;

void Silence(Voices& r,int fade) noexcept {
    for(int k=0;k<kRingGuns;++k){if(r.h[k].instance)edf41c::StopSound(r.h[k],fade);r.h[k]={};r.v[k]=zwring::Voice{};}
    r.hull=WeakRef{};
}
void ShutdownVoices() noexcept { for(auto& r:voices)Silence(r,0); }   // while the sound system still exists

// Gun `k` of `hull` (the V9 here, or a peer's player when its V9 is not found) fired: its cue started / kept.
void Sound(unsigned char* hull,int k,int keep) noexcept {
    if(edf41c::ShuttingDown())return;
    Voices* r=nullptr;
    for(auto& x:voices)if(x.hull && x.hull.Is(hull)){r=&x;break;}
    if(!r)for(auto& x:voices)if(!x.hull || !objref::Exists(x.hull)){Silence(x,zwring::kVoiceFade);x.hull=ObjRef::Of(hull);r=&x;break;}
    if(!r)return;
    if(!shutdownSet){shutdownSet=true;edf41c::AtGameShutdown(&ShutdownVoices);}
    const bool start=zwring::VoiceShot(r->v[k],keep);
    if(!start && r->h[k].instance)return;
    edf41c::SeParams p;
    p.volume=zwring::kFireVolume;p.pitch=zwring::kFirePitch[k];p.inner=zwring::kFireInner;p.reference=zwring::kFireReference;
    r->h[k]={};
    const bool played=edf41c::PlayCue(zwring::kFireCue,reinterpret_cast<const float*>(hull+kPosition),&r->h[k],p);
    if(!soundLogged){soundLogged=true;Log("ZW ring gun: fire sound %ls %s",zwring::kFireCue,played ? "playing" : "not played (no such cue loaded)");}
}
// Every frame: each voice follows its hull, faded out when it runs out or its hull is gone.
void VoicesStep() noexcept {
    for(auto& r:voices) {
        if(!r.hull)continue;
        if(!objref::Exists(r.hull)){Silence(r,zwring::kVoiceFade);continue;}
        const auto* const at=reinterpret_cast<const float*>(r.hull.Obj()+kPosition);
        bool any=false;
        for(int k=0;k<kRingGuns;++k) {
            if(zwring::VoiceTick(r.v[k])){if(r.h[k].instance)edf41c::StopSound(r.h[k],zwring::kVoiceFade);r.h[k]={};}
            else if(r.h[k].instance)edf41c::MoveSound(r.h[k],at);
            any=any || r.v[k].left>0;
        }
        if(!any)r.hull=WeakRef{};
    }
}

// ---- the driver's machine ----
struct Gunner { WeakRef hull{}; zwring::Clock clock{}; };
Gunner gunners[2]{};
bool emptyLogged=false,firstLogged=false;

Gunner* GunnerFor(unsigned char* v) noexcept {
    for(auto& g:gunners)if(g.hull && g.hull.Is(v))return &g;
    for(auto& g:gunners)if(!g.hull || !objref::Exists(g.hull)){g=Gunner{};g.hull=ObjRef::Of(v);return &g;}
    return nullptr;
}

// Where the camera looks: its ray's first hit on the map, else kRange out.
bool AimPoint(float* target) noexcept {
    float eye[3],fwd[3];
    if(!edf41c::CameraNow(eye,fwd))return false;
    const float reach[3]{eye[0]+fwd[0]*zwring::kRange,eye[1]+fwd[1]*zwring::kRange,eye[2]+fwd[2]*zwring::kRange};
    float hit[3];
    if(MapRayReady() && MapRay(eye,reach,hit)>=0.0f){target[0]=hit[0];target[1]=hit[1];target[2]=hit[2];}
    else{target[0]=reach[0];target[1]=reach[1];target[2]=reach[2];}
    return true;
}

void Drive(unsigned char* v,unsigned char* seat) noexcept {
    Gunner* g=GunnerFor(v);
    if(!g)return;
    const bool held=At<float>(seat,kSeatTrigger)>=zwring::kTrigger;
    if(!zwring::Fire(g->clock,held))return;
    unsigned char* weapons[kRingGuns]{};
    bool any=false;
    for(int k=0;k<kRingGuns;++k) {
        weapons[k]=GunWeapon(v,k);
        if(weapons[k] && At<std::int32_t>(weapons[k],kWeaponRounds)<=0)weapons[k]=nullptr;
        any=any || weapons[k];
    }
    if(!any) {
        if(!emptyLogged){emptyLogged=true;Log("ZW ring gun: VZ-9 %p: the ring's magazines are empty",static_cast<void*>(v));}
        return;
    }
    float target[3];
    if(!AimPoint(target))return;
    const float* const mx=reinterpret_cast<const float*>(v+kMatrix);
    float muzzle[2][3];
    zwring::Muzzles(mx+12,mx,mx+4,mx+8,target,muzzle);
    unsigned char* const human=At<unsigned char*>(seat,edf::kSeatRider);
    // The attacker: online the player of this machine at the trigger (online_authority.h ShooterIsAttacker), only with the
    // bullets' collector hook in that keeps such a round off the vehicle they ride (jet::PassThrough); else the vehicle.
    const unsigned char* const owner=jet::PassThrough() ? OnlineAttacker(v,online::Shooter::localPlayer) : v;
    const bool counts=OnlineShotCounts(v,online::Shooter::localPlayer);
    float burst=0.0f;
    for(int k=0;k<kRingGuns;++k) {
        if(!weapons[k])continue;
        const float damage=counts ? At<float>(weapons[k],kWeaponDamage)*At<float>(weapons[k],kWeaponFactor) : 0.0f;
        const float b=At<float>(weapons[k],kWeaponBurst);
        burst=std::isfinite(b) && b>0.0f && b<=zwring::kMostBurst ? b : 0.0f;
        FireRound(const_cast<unsigned char*>(owner),muzzle[k],target,std::isfinite(damage) && damage>0.0f ? damage : 0.0f,burst);
        Put<std::int32_t>(weapons[k],kWeaponRounds,At<std::int32_t>(weapons[k],kWeaponRounds)-1);
        Sound(v,k,zwring::kVoiceKeep);
    }
    if(!firstLogged) {
        firstLogged=true;
        Log("ZW ring gun: VZ-9 %p fires its ring (aim %.0f m off, burst %.1f m, %s)",static_cast<void*>(v),
            std::sqrt((target[0]-mx[12])*(target[0]-mx[12])+(target[2]-mx[14])*(target[2]-mx[14])),burst,
            owner==v ? "the vehicle the attacker" : "the player the attacker");
    }
    if(!InSession() || !human)return;
    zwring::Shot s;
    if(!EncodeNetRef(human,s.player) || !netref::IsPlayer(s.player))return;
    for(int i=0;i<3;++i){s.a[i]=muzzle[0][i];s.b[i]=muzzle[1][i];s.to[i]=target[i];}
    s.burst=burst;
    unsigned char bytes[zwring::kWire];
    if(zwring::Encode(s,bytes,sizeof(bytes)))plugin_net::Broadcast(bytes,sizeof(bytes));
}

// The stock nose pair held (every machine, while a player of any machine drives: the copies replay the driver's trigger).
void HoldNose(unsigned char* v) noexcept {
    for(int k=0;k<kRingGuns;++k) {
        unsigned char* const w=GunWeapon(v,k);
        if(w && At<float>(w,kWeaponCooldown)<zwring::kHoldCooldown)Put<float>(w,kWeaponCooldown,zwring::kHoldCooldown);
    }
}

// ---- the channel ----
bool Receive(std::uint32_t,const char* puid,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    zwring::Shot s;
    if(!zwring::Decode(bytes,size,s))return true;
    MarkIdentities who{};
    if(!SenderIsPlayer(s.player,puid,&who) || who.slot<0 || !who.player)return true;
    __try {
        auto* const human=static_cast<unsigned char*>(const_cast<void*>(who.player.obj));
        unsigned char* const ride=Readable(human+ride_native::kHumanRiding,8) ? At<unsigned char*>(human,ride_native::kHumanRiding) : nullptr;
        // The sender's V9 copy fires them (its own hull spared by pointer); damage 0 here: the sender's machine dealt it.
        void* const owner=ride && IsSaucer(ride) ? static_cast<void*>(ride) : static_cast<void*>(human);
        FireRound(owner,s.a,s.to,0.0f,s.burst);
        FireRound(owner,s.b,s.to,0.0f,s.burst);
        for(int k=0;k<kRingGuns;++k)Sound(static_cast<unsigned char*>(owner),k,zwring::kVoiceKeepRemote);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return true;
}
}  // namespace

void ZwRingGunTick() noexcept {
    unsigned char* hulls[kHullsMost]{};int kinds[kHullsMost]{};
    const int n=ZwMadeHulls(hulls,kinds,kHullsMost);
    for(int i=0;i<n;++i) {
        const ZwVehicleSpec* s=ZwVehicleInfo(kinds[i]);
        if(!s || s->behavior!=ZwBehavior::saucer)continue;
        __try {
            unsigned char* const v=hulls[i];
            if(!IsSaucer(v) || v[kDead] || !edf::SeatCount(v))continue;
            unsigned char* const seat=edf::SeatAt(v,0);
            if(!edf::AnyPlayerIn(image,seat))continue;   // an NPC driver keeps the stock nose guns
            HoldNose(v);
            if(edf::SeatRider(image,seat)==edf::Rider::player)Drive(v,seat);
        } __except(EXCEPTION_EXECUTE_HANDLER){}
    }
    __try { VoicesStep(); } __except(EXCEPTION_EXECUTE_HANDLER){}
}

bool ZwRingGunWeapon(const unsigned char* v,const unsigned char* w) noexcept {
    if(!v || !w)return false;
    __try {
        auto* const hull=const_cast<unsigned char*>(v);
        if(!IsSaucer(hull))return false;
        for(int k=0;k<kRingGuns;++k)if(GunWeapon(hull,k)==w)return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return false;
}

void ResetZwRingGun() noexcept {
    if(!edf41c::ShuttingDown())for(auto& r:voices)Silence(r,zwring::kVoiceFade);
    for(auto& g:gunners)g=Gunner{};
    emptyLogged=firstLogged=false;
}

plugin_net::Channel ZwRingGunNetChannel() noexcept {
    plugin_net::Channel c;
    c.name="zw ring gun";c.magic=zwring::kMagic;c.version=zwring::kVersion;
    c.minSize=zwring::kWire;c.maxSize=zwring::kWire;
    c.receive=&Receive;
    return c;
}
}  // namespace crew
