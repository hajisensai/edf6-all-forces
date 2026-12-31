// The plugin's missiles guided as modern missiles: every missile store (pylib/vcobjects.py STORES, src/stores.h) the
// jets and the submarine carrier carry. The stock MissileBullet01 (vtable 0x17A1C10, update slot 5 0x26A880) is
// pure pursuit: it turns its velocity straight at the lock point, at most Ammo_CustomParameter[5] rad a frame whatever
// its speed, so a target inside its turning circle is circled for ever (the user's screenshot, 2026-10-04). Our rounds
// keep the stock motion, motor sound, life and blast, with the stock steering off (CP[8], the homing delay,
// kNoStockHoming) and CP[9] kPluginMark telling them apart; before each stock update (Guide) the plugin:
//  - keeps the launcher's velocity vector: the stock round splits its velocity into its own part (+0x13D0, which the
//    stock code speeds up by CP[4] a frame along itself and clamps to CP[6]) and what it inherited from the
//    launcher (AmmoOwnerMove 1: +0x13E0, which the stock code fades by 0.9 a frame); each frame the inherited part
//    is folded into its own, so nothing fades;
//  - burns its motor for its burn time, then coasts: rounds::CoastSpeed at its altitude (the stock thrust taken back);
//  - steers by proportional navigation: an acceleration across its path of its navigation constant times the line
//    of sight's turn rate crossed with its velocity, at most its g limit: it flies to where the target will be;
// The burn, the g limit and the navigation constant are the missile's own (Ammo_CustomParameter[3], which the stock
// round stores at +0x1390 and never reads; vcobjects.py Missile.motion): an air-to-air
// missile burns long, a ship's missile is another; acceleration and top speed are CP[4] / CP[6] as stock.
//  - fuses by proximity: closer than kFuseShare of its blast radius (AmmoExplosion) to the target within the coming
//    frame, it goes off now (core +0xAF4 |= 0x20, its age set to its life: the stock expiry blasts it there);
//  - arms its warhead only while its burst cannot reach its launcher (fuze.h: the blast's own box query against the
//    launcher's bodies, Launcher): unarmed, the proximity fuse holds and a hit is a dud: single-target damage, no burst,
//    no blast sound, no fireball (fuze.h HitFlags / HitFireball).
// Docs: docs/re/missile-re.md. All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "edf_layout.h"
#include "origin_shift.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "jet.h"
#include "missile.h"
#include "strikes.h"
#include "rounds.h"
#include "patches.h"
#include "seats.h"
#include "fuze.h"
#include "heli.h"
#include "aircraft_class.h"
#include "memory.h"
#include "pn.h"
#include "tvguide.h"
#include "vecmath.h"
#include <cmath>
#include <cstring>

namespace crew {
namespace {
using vec::Clamp;using vec::Dot;using vec::Len;using vec::Normalize;
constexpr std::size_t kVtable=0x17A1C10,kUpdate=0x26A880,kSlotUpdate=5;
const unsigned char kUpdateSig[]={0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57};
// What an unarmed round's dud rests on (fuze.h), checked before the hook: the class's update draws its hit's fireball
// from the recorded hits (cmp [B+0x818],0 = core+0x6D8) at size core+0xA20 (movss xmm3,[B+0xB60]); the hit plays
// AmmoHitSe only with flag 0x400 (bt eax,0xA) and takes the area damage only with 0x10 (test al,0x10); the burst radius
// is core+0x788, copied from core+0xA20 once (movss [rbx+0x788],xmm0). tests/missile_dud_native_audit.py reads the same.
struct Site { std::size_t at; const unsigned char* code; std::size_t size; };
const unsigned char kHitsSig[]={0x48,0x83,0xB9,0x18,0x08,0x00,0x00,0x00},kFireballSig[]={0xF3,0x0F,0x10,0x99,0x60,0x0B,0x00,0x00};
const unsigned char kSoundSig[]={0x0F,0xBA,0xE0,0x0A,0x73},kAreaSig[]={0xA8,0x10,0x0F,0x84};
const unsigned char kRadiusSig[]={0xF3,0x0F,0x11,0x83,0x88,0x07,0x00,0x00};
const Site kDudSites[]={{0x26A8AC,kHitsSig,sizeof(kHitsSig)},{0x26A8C1,kFireballSig,sizeof(kFireballSig)},
                        {0x2325CD,kSoundSig,sizeof(kSoundSig)},{0x232616,kAreaSig,sizeof(kAreaSig)},
                        {0x2320BD,kRadiusSig,sizeof(kRadiusSig)}};
// The round (B): its lock entry (+0x10 the aim point, +0x29 valid), velocities (m a frame), CP[4] / CP[6] / CP[8] /
// CP[9]; its core (B + 0x140): position, flags (bit 0 dead, 0x20 blast on expiry), age and life (frames), blast radius
// (the burst's, GDI+0x58: copied from AmmoExplosion core+0xA20 by the init, 0x2320BD), the size its hit's fireball is drawn
// from (core+0xA20, 0x26A8C1; fuze.h), and the hits it recorded (the count of the list at core+0x6C0, 0x230CA0): one
// there and the class's update draws the fireball and ends it this frame (0x26A8AC).
constexpr std::size_t kLock=0xB10,kLockCtrl=0xB18,kLockAim=0x10,kLockValid=0x29;   // B+0xB18: the entry's control block
constexpr std::size_t kGuidance=0x1390;   // CP[3]: burn frames, g limit, navigation constant
constexpr std::size_t kIgnition=0x13AC,kFlown=0x1400;   // CP[7][0] (frames before ignition), frames since launch
constexpr std::size_t kOwn=0x13D0,kInherited=0x13E0,kAccel=0x13A0,kHomingDelay=0x13B8,kHomingFrames=0x13BC;
constexpr std::size_t kCore=0x140,kPos=kCore+0xB80,kFlags=kCore+0xAF4,kAge=kCore+0xAF8,kLife=kCore+0xA08,kBlast=kCore+0x788;
constexpr std::size_t kFireball=kCore+0xA20,kHits=kCore+0x6D8;
// The friendly-fire flag (byte, from weapon+0x8B6; docs/re/swarm-team-re.md 友伤标志 A26): its burst has no team filter.
constexpr std::size_t kFriendlyFire=kCore+0xA26;
// Its owner (core+0x9A8 / +0x9B0, a weak reference: object, control block; docs/re/bullet-pass-re.md): the vehicle offline,
// online the player riding it (online_authority.h ShooterIsAttacker), whose ride is the human's +0x1548 (boarding.cpp).
constexpr std::size_t kOwner=kCore+0x9A8,kOwnerCtrl=kCore+0x9B0,kHumanVehicle=0x1548;
// A vehicle's bodies: its parts (veh+0x1398, count +0x13A8, 0xC0 each, the body wrapper at +0x50: vehicleram.cpp,
// jet_hooks.cpp OwnBodies) and a helicopter's rigid body (+0x1650: shield.cpp).
constexpr std::size_t kParts=0x1398,kPartCount=0x13A8,kPartStride=0xC0,kPartBody=0x50,kHeliBody=0x1650;
constexpr std::size_t kMostParts=4096;   // bounds the read of a part list (not a body count kept)
constexpr std::int32_t kNoStockHoming=1000000,kPluginMark=4242;   // vcobjects.py MISSILE_NO_STOCK_HOMING / MISSILE_MARK
constexpr std::uint32_t kDead=1,kBlastOnExpiry=0x20;
constexpr float kFrame=1.0f/60.0f;
// The guidance's bounds (CP[3] outside them is clamped): burn frames, g, navigation constant.
constexpr float kBurnMost=3600.0f,kGLeast=1.0f,kGMost=80.0f,kNavLeast=2.0f,kNavMost=6.0f;
constexpr float kFuseShare=0.6f,kFuseLeast=4.0f;   // m
constexpr float kG=9.8f;
constexpr float kDrop=5.0f*kG;   // m/s^2 off the rail before ignition: rounds.h kRailDrop (the predictor's; its test asserts they agree)
constexpr float kJumpM=20.0f;          // a lock point moving more in a frame went to another target

// Each round guided: the target where it was last frame (its velocity, m a frame), and the game frame it was last
// guided in: an entry not guided for kStaleFrames is a round gone (dead rounds are never told of), free again.
// `decoy`: 1 + the flare it chases instead of its lock (FlaresStep), 0 none; `rolled`: the last flare drop it was
// judged against (each drop once); `pos`, `dir`: where it is and where it flies (the judgement's range and aspect).
struct Round { const unsigned char* b; std::int32_t age; ULONGLONG frame; float last[3]; bool seen; int decoy;
               unsigned rolled; float pos[3],dir[3]; bool armed; };
// Flares (the user, 2026-10-05: "add flares", then all of: they work while they burn, they break locks, the chance
// goes by the moment, the NPC jets drop them too). A flare dropped by a jet (playerjet.cpp, jet.cpp) falls under
// kFlareGravity with kFlareDrag of its speed lost a second and burns kFlareLifeMs. While a drop burns, every round
// homing on its jet (its lock point within kDecoyRadius of the jet: fired before the drop or during its burn) is
// judged against it once (FlaresStep): it takes a flare for its target with kDecoyBase times a range factor (1 up to
// kDecoyNear m from the jet, down to kDecoyFarFactor at kDecoyFar) times an aspect factor (1 coming from behind the
// jet, kDecoyHeadOn head on), and flies at the flare from then on, then on past where it burned out.
struct Flare { const void* owner; float pos[3],vel[3],nose[3]; ULONGLONG until; unsigned drop; };
constexpr int kFlares=16;
constexpr float kFlareGravity=6.0f,kFlareDrag=0.6f,kDecoyRadius=40.0f,kDecoyBase=0.85f;
constexpr float kDecoyNear=600.0f,kDecoyFar=2000.0f,kDecoyFarFactor=0.3f,kDecoyHeadOn=0.5f;
unsigned drops=0;
constexpr ULONGLONG kFlareLifeMs=4000;
Flare flares[kFlares]{};
ULONGLONG flaresFrame=0;
unsigned decoySeed=0x2545F491u;
float Chance() noexcept { decoySeed=decoySeed*1664525u+1013904223u; return static_cast<float>(decoySeed>>8)/16777216.0f; }
constexpr int kRounds=128;
constexpr ULONGLONG kStaleFrames=2;
Round trackedRounds[kRounds]{};
OriginShiftHook originShift([](const float* off) noexcept {
    for(Round& r:trackedRounds){AddOffset(r.last,off);AddOffset(r.pos,off);}
    for(Flare& f:flares)AddOffset(f.pos,off);
});

using UpdateFn=void(__fastcall*)(void*,void*,void*,void*);
UpdateFn nextUpdate=nullptr;
bool guideOk=false;

// The entry of round `b` (`age` frames old): its own while it was guided last frame at a younger age; a new round at
// that address (younger than the entry, or the entry stale) starts afresh in that entry, so no address has two. A
// new address takes a free or stale entry, else the least recently guided.
}  // namespace

// A round guided this frame or the last whose lock point (Round::last) is within `radius` of `at`: a missile coming
// for whatever is there (the player's missile warning, playerjet.cpp).
void FlareDrop(const void* owner,const float* at,const float* vel,const float* nose,bool pairStart) noexcept {
    const ULONGLONG ms=GameMs();
    if(pairStart)++drops;
    int slot=0;
    for(int i=0;i<kFlares;++i){if(flares[i].until<=ms){slot=i;break;}if(flares[i].until<flares[slot].until)slot=i;}
    Flare& f=flares[slot];
    f.owner=owner;std::memcpy(f.pos,at,12);std::memcpy(f.vel,vel,12);std::memcpy(f.nose,nose,12);
    f.until=ms+kFlareLifeMs;f.drop=drops;
}

namespace {
// The chance round `r` takes flare `f` (dropped by a jet now at `jet`): see kDecoyBase.
float DecoyChance(const Round& r,const Flare& f,const float* jet) noexcept {
    const float d[3]={r.pos[0]-jet[0],r.pos[1]-jet[1],r.pos[2]-jet[2]};
    const float range=Len(d);
    const float byRange=range<=kDecoyNear ? 1.0f : range>=kDecoyFar ? kDecoyFarFactor :
                    1.0f-(1.0f-kDecoyFarFactor)*(range-kDecoyNear)/(kDecoyFar-kDecoyNear);
    const float along=Clamp(Dot(r.dir,f.nose),-1.0f,1.0f);   // 1: flying the way the jet flies, from behind it
    const float aspect=kDecoyHeadOn+(1.0f-kDecoyHeadOn)*(along+1.0f)*0.5f;
    return kDecoyBase*byRange*aspect;
}
}  // namespace

void FlaresStep() noexcept {
    const ULONGLONG frame=GameFrame();
    if(frame==flaresFrame)return;
    flaresFrame=frame;
    const ULONGLONG ms=GameMs();
    constexpr float dt=1.0f/60.0f;
    for(int i=0;i<kFlares;++i) {
        Flare& f=flares[i];
        if(f.until<=ms)continue;
        f.vel[1]-=kFlareGravity*dt;
        for(auto& x:f.vel)x*=1.0f-kFlareDrag*dt;
        for(int k=0;k<3;++k)f.pos[k]+=f.vel[k]*dt;
        // The rounds coming for its jet, each judged once against this drop.
        const auto jetObj=static_cast<const unsigned char*>(f.owner);
        float jet[3];
        __try { if(!Readable(jetObj,kPosition+12))continue; std::memcpy(jet,jetObj+kPosition,12); }
        __except(EXCEPTION_EXECUTE_HANDLER){continue;}
        int fooled=0,judged=0;
        for(auto& r:trackedRounds) {
            if(!r.b || !r.seen || frame-r.frame>1 || r.decoy || r.rolled>=f.drop)continue;
            const float d[3]={r.last[0]-jet[0],r.last[1]-jet[1],r.last[2]-jet[2]};
            if(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>=kDecoyRadius*kDecoyRadius)continue;
            r.rolled=f.drop;++judged;
            if(Chance()<DecoyChance(r,f,jet)){r.decoy=i+1;++fooled;}
        }
        if(judged)Log("FLARE %p: %d of %d missiles coming for it took the flare",f.owner,fooled,judged);
    }
}

int FlaresOf(const void* owner,float (*at)[3],float (*vel)[3],int most) noexcept {
    const ULONGLONG ms=GameMs();
    int n=0;
    for(const auto& f:flares)if(n<most && f.owner==owner && f.until>ms){std::memcpy(at[n],f.pos,12);std::memcpy(vel[n],f.vel,12);++n;}
    return n;
}

bool MissileHoming(const float* at,float radius) noexcept {
    const ULONGLONG frame=GameFrame();
    for(const auto& r:trackedRounds) {
        if(!r.b || !r.seen || frame-r.frame>1)continue;
        const float d[3]={r.last[0]-at[0],r.last[1]-at[1],r.last[2]-at[2]};
        if(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]<radius*radius)return true;
    }
    return false;
}

int MissilesHomingAt(const float* at,float radius,float (*pos)[3],int most) noexcept {
    const ULONGLONG frame=GameFrame();
    int n=0;
    for(const auto& r:trackedRounds) {
        if(!r.b || !r.seen || frame-r.frame>1)continue;
        const float d[3]={r.last[0]-at[0],r.last[1]-at[1],r.last[2]-at[2]};
        if(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>=radius*radius)continue;
        if(n<most)std::memcpy(pos[n],r.pos,12);
        ++n;
    }
    return n;
}

namespace {
Round& RoundOf(const unsigned char* b,std::int32_t age,ULONGLONG frame) noexcept {
    Round* free=nullptr;
    for(auto& r:trackedRounds) {
        if(r.b==b) {
            if(age<r.age || frame-r.frame>kStaleFrames)r=Round{b,age,frame,{},false,0,0,{},{}};
            return r;
        }
        const bool stale=!r.b || frame-r.frame>kStaleFrames;
        if(!free || (stale && free->b && frame-free->frame<=kStaleFrames) || (!stale && free->b && r.frame<free->frame))free=&r;
    }
    *free=Round{b,age,frame,{},false};
    return *free;
}

// Whether a burst of `blast` at either of `at` reaches a body of round `b`'s launcher (its owner's vehicle, see kOwner),
// every body looked at; `bodies`: how many it has. None with the owner gone (nothing left to keep its burst off).
bool LauncherInReach(const unsigned char* b,const float* const (&at)[2],float blast,int* bodies) noexcept {
    *bodies=0;
    const auto owner=At<const unsigned char*>(b,kOwner);
    const auto ctrl=At<const unsigned char*>(b,kOwnerCtrl);
    if(!owner || !ctrl || !Readable(ctrl,0x10) || At<std::int32_t>(ctrl,8)<=0)return false;
    const unsigned char* v=owner;
    if(VehicleClassOf(owner)<0)v=Readable(owner,kHumanVehicle+8) ? At<const unsigned char*>(owner,kHumanVehicle) : nullptr;
    if(!v || VehicleClassOf(v)<0)return false;
    bool reached=false;
    const auto Body=[&](const void* body) noexcept {
        float box[6];
        if(!BodyWorldBox(body,box))return;
        ++*bodies;
        for(const float* p:at)if(fuze::Reaches(p,blast,box))reached=true;
    };
    const auto parts=At<const unsigned char*>(v,kParts);
    const auto count=At<std::size_t>(v,kPartCount);
    if(parts && count<=kMostParts && Readable(parts,count*kPartStride))
        for(std::size_t i=0;i<count;++i)Body(At<const void*>(parts+i*kPartStride,kPartBody));
    if(IsHelicopter(v) || aircraft::Dedicated(v))Body(At<const void*>(v,kHeliBody));
    return reached;
}

// Arms or disarms round `b` for the step it is about to take (fuze.h; a hit or a burst lands between where it is and
// where its velocity takes it) and says which; its first arming logged (Cfg().debug).
bool Arm(unsigned char* b,Round& round) noexcept {
    const float blast=At<float>(b,kBlast);
    const bool explosive=std::isfinite(blast) && blast>0.0f;
    // Only a burst without the team filter takes its own launcher: without the flag (an NPC's weapon: RideAi clears it)
    // the stock burst spares it, and the round is armed from the pod.
    const bool selfHarm=explosive && At<std::uint8_t>(b,kFriendlyFire)!=0;
    const float* pos=reinterpret_cast<const float*>(b+kPos);
    const float* own=reinterpret_cast<const float*>(b+kOwn);
    const float* inherited=reinterpret_cast<const float*>(b+kInherited);
    const float next[3]={pos[0]+own[0]+inherited[0],pos[1]+own[1]+inherited[1],pos[2]+own[2]+inherited[2]};
    int n=0;
    const bool armed=!selfHarm || !LauncherInReach(b,{pos,next},blast,&n);
    Put<std::uint32_t>(b,kFlags,fuze::HitFlags(At<std::uint32_t>(b,kFlags),explosive,armed));
    Put<float>(b,kFireball,fuze::HitFireball(blast,explosive,armed));
    if(armed && !round.armed && explosive && Cfg().debug) {
        if(selfHarm)Log("MISSILE %p armed at age %d: its %.0f m blast clear of the %d bodies of its launcher",b,
                        At<std::int32_t>(b,kAge),blast,n);
        else Log("MISSILE %p armed at age %d: its %.0f m blast spares its own side",b,At<std::int32_t>(b,kAge),blast);
    }
    round.armed=armed;
    return armed;
}

void Detonate(unsigned char* b,const float* r) noexcept {
    Put<std::uint32_t>(b,kFlags,At<std::uint32_t>(b,kFlags)|kBlastOnExpiry);
    Put<std::int32_t>(b,kAge,At<std::int32_t>(b,kLife));
    if(Cfg().debug)Log("MISSILE %p proximity fuse: %.1f m off, age %d",b,Len(r),At<std::int32_t>(b,kAge));
}

}  // namespace

bool TrackRound(const unsigned char* b,std::int32_t age,const float* pos,const float* dir,const unsigned char* lockAt,
                float* aimOut,float* tv) noexcept {
    Round& round=RoundOf(b,age,GameFrame());
    round.age=age;round.frame=GameFrame();
    std::memcpy(round.pos,pos,12);std::memcpy(round.dir,dir,12);
    // As the stock steering takes it (0x269C0A): the entry is the target's (its lock point, rewritten every frame by
    // its own update, 0x6C7700); the round's reference is weak: with the target gone the point stops, so a dead
    // entry (use count 0) is no lock, it flies on.
    const auto lock=At<const unsigned char*>(lockAt,0);
    const auto ctrl=At<const unsigned char*>(lockAt,8);
    if(!lock || !ctrl || !Readable(ctrl,0x10) || At<std::int32_t>(ctrl,8)<=0 || !Readable(lock,kLockValid+1) || !lock[kLockValid]) {
        round.seen=false;   // no lock: the next one starts its target's motion afresh
        return false;
    }
    const float* aim=reinterpret_cast<const float*>(lock+kLockAim);
    float decoyAt[3];
    if(round.decoy) {   // fooled by a flare: at it while it burns, then on at where it was last
        const Flare& f=flares[round.decoy-1];
        std::memcpy(decoyAt,GameMs()<f.until ? f.pos : round.last,12);
        aim=decoyAt;
    }
    tv[0]=tv[1]=tv[2]=0.0f;
    if(round.seen)for(int i=0;i<3;++i)tv[i]=aim[i]-round.last[i];
    if(Len(tv)>kJumpM)tv[0]=tv[1]=tv[2]=0.0f;   // the lock moved to another target: no velocity from that
    std::memcpy(round.last,aim,12);round.seen=true;
    std::memcpy(aimOut,aim,12);
    return true;
}

namespace {
void Guide(unsigned char* b) noexcept {
    if(At<const void*>(b,0)!=image+kVtable)return;
    if(At<std::int32_t>(b,kHomingDelay)!=kNoStockHoming)return;
    if(At<std::int32_t>(b,kHomingFrames)!=kPluginMark) {
        // A barrage disables stock homing but does not use this guidance
        // law. A hit ends its flight before the next velocity callback.
        const auto hits=At<std::size_t>(b,kHits);
        const bool dead=(At<std::uint32_t>(b,kFlags)&kDead)!=0;
        if(hits || dead)BarrageMissileTerminal(b,hits,dead);
        return;
    }
    if(At<std::uint32_t>(b,kFlags)&kDead)return;
    // It struck last frame: the stock step now draws the hit's fireball and ends it (0x26A8AC), as armed or not as it
    // was when it struck (re-judged from where the hit left it, a dud could turn into a fireball here).
    if(At<std::size_t>(b,kHits)!=0)return;
    // Its warhead's safety every frame it lives, before anything else here can leave it to the stock step.
    const std::int32_t age=At<std::int32_t>(b,kAge);
    const bool armed=Arm(b,RoundOf(b,age,GameFrame()));
    // Before its motor lights (CP[7][0] frames: a jet's rail missile drops clear first, vcobjects.py Plume) the stock
    // code scales what it inherited by CP[7][1] (1: the launcher's velocity kept) and adds +0x13F0, the gravity of its
    // AmmoGravityFactor (ctor 0x268F5E from 0x231C10; read nowhere after ignition, 0x26A880 / 0x235D50). Every
    // consumer of AmmoGravityFactor takes it for a whole flight's (HoldFire, the sights), so ours stays 0 and the drop
    // off the rail is added here: kDrop down, a frame at a time, into the inherited part (nothing else moves it now).
    const std::int32_t ignition=At<std::int32_t>(b,kIgnition);
    if(At<std::int32_t>(b,kFlown)<ignition) {
        reinterpret_cast<float*>(b+kInherited)[1]-=kDrop*kFrame*kFrame;
        return;
    }
    float* own=reinterpret_cast<float*>(b+kOwn);
    float* inherited=reinterpret_cast<float*>(b+kInherited);
    float vel[3];
    for(int i=0;i<3;++i)vel[i]=own[i]+inherited[i];
    float speed=Len(vel);
    if(!std::isfinite(speed))return;
    float dir[3]={vel[0],vel[1],vel[2]};
    if(!Normalize(dir))return;
    const float* guidance=reinterpret_cast<const float*>(b+kGuidance);
    const float burn=std::isfinite(guidance[0]) ? Clamp(guidance[0],0.0f,kBurnMost) : 0.0f;
    const float maxG=std::isfinite(guidance[1]) ? Clamp(guidance[1],kGLeast,kGMost) : kGLeast;
    const float nav=std::isfinite(guidance[2]) ? Clamp(guidance[2],kNavLeast,kNavMost) : kNavLeast;
    const float* pos=reinterpret_cast<const float*>(b+kPos);
    float aim[3],tv[3];
    if(TrackRound(b,age,pos,dir,b+kLock,aim,tv)) {
        // Closest approach within the coming frame.
        const float r[3]={aim[0]-pos[0],aim[1]-pos[1],aim[2]-pos[2]};
        const float rv[3]={tv[0]-vel[0],tv[1]-vel[1],tv[2]-vel[2]};
        const float v2=Dot(rv,rv),t=v2>1e-6f ? Clamp(-Dot(r,rv)/v2,0.0f,1.0f) : 0.0f;
        const float miss[3]={r[0]+rv[0]*t,r[1]+rv[1]*t,r[2]+rv[2]*t};
        const float blast=At<float>(b,kBlast),fuse=std::isfinite(blast) && blast*kFuseShare>kFuseLeast ? blast*kFuseShare : kFuseLeast;
        if(armed && Len(miss)<fuse){Detonate(b,miss);return;}
        float a[3];
        pn::Lateral(pos,vel,aim,tv,nav,maxG*kG*kFrame*kFrame,a);
        for(int i=0;i<3;++i)dir[i]=vel[i]+a[i];
        if(!Normalize(dir))return;
    }
    // The motor: the stock code adds CP[4] along its velocity after this; past its burn that is taken back here.
    if(static_cast<float>(age-ignition)>burn) {   // its burn from ignition
        speed=rounds::CoastSpeed(speed,At<float>(b,kAccel),pos[1]);
    }
    for(int i=0;i<3;++i){own[i]=dir[i]*speed;inherited[i]=0.0f;}
}

void __fastcall UpdateHook(void* b,void* a2,void* a3,void* a4) noexcept {
    // TV releases its temporary guidance override in the live round's callback, even after disable.
    __try { if(!TvSteer(static_cast<unsigned char*>(b)) && Cfg().enabled)Guide(static_cast<unsigned char*>(b)); }
    __except(EXCEPTION_EXECUTE_HANDLER){}
    nextUpdate(b,a2,a3,a4);
    // The TV's view from where the stock step put the round (tvguide.cpp TvAfter; nothing when it is not the TV's).
    __try { TvAfter(static_cast<unsigned char*>(b)); }
    __except(EXCEPTION_EXECUTE_HANDLER){}
}
}  // namespace

bool InstallMissiles() noexcept {
    __try {
        if(!Matches(kUpdate,kUpdateSig,sizeof(kUpdateSig))){Log("HOOK missiles=0 (unexpected EDF.dll code: stock pursuit)");return false;}
        for(const auto& site:kDudSites)
            if(!Matches(site.at,site.code,site.size)){Log("HOOK missiles=0 (unexpected EDF.dll code at %#x: the hit's fuze)",static_cast<unsigned>(site.at));return false;}
        const auto slot=reinterpret_cast<void**>(image+kVtable)+kSlotUpdate;
        void* const current=*slot;
        if(current!=image+kUpdate)Log("MISSILE update: chaining onto %p (another plugin)",current);
        nextUpdate=reinterpret_cast<UpdateFn>(current);
        guideOk=PatchVtableSlot(slot,current,reinterpret_cast<void*>(&UpdateHook));
        Log("HOOK missiles=%d (proportional navigation, proximity fuse)",guideOk);
        return guideOk;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void ResetMissiles() noexcept {
    for(auto& r:trackedRounds)r=Round{};
    ResetTv();
}
}  // namespace crew
