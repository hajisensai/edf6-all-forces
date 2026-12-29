// The Primers' creatures (docs/plans/primer-plan.md): enemies made of the plugin's 506 bodies, in models of their own
// (pylib/centipede_model.py, pylib/dragonfly_model.py), placed by a mission like any jet (CreateFriend) and turned
// to the enemy's team on their first frame and every frame after (PrimerTeam: a vehicle's team is its riders',
// and RideAi seats a friend: docs/re/swarm-team-re.md). Their moving parts are posed every frame (src/primer_pose.h).
//  - The centipede (EDF6VC_CENTIPEDE, mark 7012). Each one fights alone: on the ground it crawls at the player
//    in a weave, circles them close and spits plasma when its head is on them. Linked, centipedes are one long
//    creature: a lone one (or a short one's front) makes for the tail of a longer one near it and joins it there;
//    a joined one follows the trail the one ahead of it leaves, kLinkSpacing behind it (its head and the one
//    ahead's tail hidden, so the whole shows one head and one tail). The long form stays on the ground,
//    winds round the player, every link spitting when it faces them; more can
//    join it (at most CentipedeLinkMax). One shot out of the middle splits it there: the part behind has no head
//    for a while: its new front writhes and slows, out of the fight (no fire, no joining), while its head grows
//    back over kRegrowSec (src/primer_pose.h GrowScale), then it is a front again (one left alone continues to
//    crawl); the part ahead grows its tail back in half that, fighting on. Until its head is back the headless one
//    is a wound: every hit on it does CentipedeWoundDamage times the damage (PrimerMessage).
// PrimerTrace=1 writes a line every kTraceMs per creature into Mods/Plugins/EDF6VehicleCrew.primer.csv (Trace):
// its flight and fight as the game ran them, for tools/primer_trace_view.py to draw.
//  - A dragonfly selects airborne prey first, opens its forelegs and commits
//    to one intercept. Only a close pass without a wall in the way can land a bite.
//  - Hawk and emperor moths disperse airborne scales (insect_effects.cpp).
// Both die as any 506 (the stock crash). Only the local player is aimed at. Game thread, under the input hook's
// guard. All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "jet_internal.h"
#include "origin_shift.h"
#include "ground_snap.h"
#include "primer_pose.h"
#include "havok_primer_watch.h"
#include <cstdio>
#include <cwchar>
#include "config.h"
#include "plugin_log.h"
#include "seats.h"
#include "edf41classes.h"
#include "insect_effects.h"
#include "jet.h"
#include "online_authority.h"
#if defined(EDF6VehicleCrew_EXPORTS)
#include "layout.h"
#include "netprobe.h"
#include "combined_arms.h"
#include "collision_group_native.h"
#include "primer_joint_filter.h"
#endif

namespace crew {
namespace jet {
namespace {
constexpr std::size_t kOwnTeam=0x318;
constexpr ULONGLONG kLogMs=2000,kTraceMs=100;
constexpr float kChest=1.2f;         // m: what is aimed at over the player's feet
constexpr float kMaxPitch=0.8f;      // rad: the most a body pitches its nose at a target
constexpr float kAimGain=4.0f;
// The centipede (see the file's head).
// Doubled shell length, with overlapping skirts even around a turn.
constexpr float kLinkSpacing=5.45f;
constexpr float kTrailStep=1.0f;     // m of travel between the trail's samples (kPrimerTrail of them)
constexpr float kCrawlClear=3.0f;    // m its origin rides over the ground crawling (the feet reach 3 m down)
constexpr float kCrawlSpeed=16.0f,kCrawlNear=45.0f,kWeave=7.0f,kWeaveHz=0.12f;
constexpr float kFollowGain=3.0f,kFollowCatch=40.0f,kFollowTop=80.0f;
// m from its link point it links; m/s at least on its way there; m from it on it rides along with the tail.
constexpr float kJoinAt=0.65f,kJoinSpeed=28.0f,kJoinRide=40.0f;
constexpr ULONGLONG kLookMs=1000;
constexpr float kSpitReach=400.0f,kSpitCone=0.12f;
// Its other weapons (pylib/vcobjects.py PRIMER_GUN_FILES): the barbs on its back (a middle one's), aimed at the target
// from its side; the stinger (the chain's last one's), lobbed onto it on a high arc (the round falls at kGravityLob).
constexpr float kBarbReach=300.0f;
constexpr float kStingSpeed=90.0f,kStingReach=520.0f,kStingMost=1.25f,kGravityLob=14.7f;
// A writhing one's nose swings kWritheYaw rad each way at kWritheYawHz.
// The blood (爆浆): the stock insects' splash, the global EffectGenUtil's (its pointer at kEffectGen, made at the
// game's start, its textures app:/Effect/basic.rab, there in every mission), called as the giant ant calls it
// (docs/plans/primer-plan.md 爆浆): kBloodHit at a hit's point (scale min(4, damage x 0.1): the ant's, its BloodScale 1),
// kBloodBurst along the body and kBloodPool under it on death. It makes objects in the object manager and draws on
// a global random number: called only from a creature's frame (the game's update), never from the physics step
// or the damage message, which only note the hit.
constexpr std::size_t kEffectGen=0x20B2980,kObjectMgr=0x20B2958;
constexpr unsigned kBloodHit=0x2E5680,kBloodBurst=0x2E1090,kBloodPool=0x2E5BB0,kBloodTexLea=0x2E57E9,kBloodTex=0x17A82B8;
const unsigned char kBloodHitSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
const unsigned char kBloodBurstSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x48,0x89,0x70,0x10,0x48,0x89,0x78,0x18,0x55};
const unsigned char kBloodPoolSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x48,0x89,0x78,0x10,0x55,0x48,0x8D,0x68,0xC8};
struct BloodHitParams { float sizeMul; std::uint8_t spray,useAttackDir,pad[2]; float sprayCap; };
using BloodHitFn=void(__fastcall*)(void*,const float*,const float*,const float*,const float*,const float*,float,const BloodHitParams*);
using BloodBurstFn=void(__fastcall*)(void*,const float*,const float*,const float*,float);
using BloodPoolFn=void(__fastcall*)(void*,const float*,const float*,float);
// The giant ant's acid (0x17BC080; its alpha the splash's x8), a dragonfly's greener.
alignas(16) constexpr float kCentipedeBlood[4]={0.675f,0.525f,0.10f,0.125f},kDragonflyBlood[4]={0.35f,0.70f,0.15f,0.125f};
constexpr float kBloodHitMax=4.0f,kBloodHitPerDamage=0.1f,kBloodHitMin=0.01f,kBloodBurstScale=5.0f,kBloodPoolScale=2.0f;
constexpr float kWritheYaw=0.45f,kWritheYawHz=1.7f;
constexpr float kWritheDrag=1.2f;   // headless front: horizontal drag per second
// The dragonfly.
constexpr float kHuntSpeed=64.f,kDartSpeed=47.f;
constexpr ULONGLONG kDartMs=1350;
constexpr float kPreyRange=1500.0f,kAirborne=6.0f;  // m: prey taken from this far; the player flies this far up

bool IsCentipede(const Jet& j) noexcept { return j.role==Role::centipede; }

// The native insects' own voices, from the bank each creature's game_sound already loads (pylib/vcobjects.py
// CREATURE_SOUNDS). Only what nothing else plays: the wings and legs, the shed scales and the bite are jetsound.cpp's
// (InsectCue, PrismCry), and the death cry is the body's own (heli_se_table's 8th row).
enum class Call { arrive, warn, spit, hurt, link, emerge, count };
void Voice(const Jet& j,const float* pos,Call event,ULONGLONG ms) noexcept {
    if(!Cfg().jetSound || !(Cfg().jetSoundVolume>0.0f) || !edf41c::Ready())return;
    const bool crawler=IsCentipede(j),hawk=j.role==Role::hawkmoth;
    const bool queen=j.role==Role::emperor || j.role==Role::butterfly;
    const wchar_t* cue=nullptr;
    float volume=.60f;
    ULONGLONG gap=185;
    switch(event) {
    case Call::arrive:
        cue=crawler ? L"en_AntQueen_v_call" : queen ? L"en_BeeQueen_flapStart" : L"en_Bee_flap_start";
        break;
    case Call::warn:
        cue=crawler ? L"en_Ant_v_ikaku" : queen ? L"en_BeeQueen_flapL" : hawk ? L"en_Bee_flap_L" : L"en_Bee_body_move_C";
        volume=.82f;
        break;
    case Call::spit:cue=L"en_AntQueen_acidHassha";volume=.64f;gap=470;break;
    case Call::hurt:
        cue=crawler ? L"en_Ant_v_damage" : queen ? L"en_BeeQueen_v_damage" : L"en_Bee_v_damage";
        volume=.43f;gap=340;
        break;
    case Call::link:cue=L"en_AntQueen_body_A";break;
    case Call::emerge:cue=L"en_AntQueen_v_ikaku";break;
    default:return;
    }
    // One of a species' calls at a time: a swarm hit or born together is not a wall of the same cue.
    static ULONGLONG last[4][static_cast<int>(Call::count)]{};
    auto& at=last[crawler ? 0 : queen ? 1 : hawk ? 2 : 3][static_cast<int>(event)];
    if(at && ms>=at && ms-at<gap)return;
    at=ms;
    const float pitch=crawler ? .72f : queen ? .63f : hawk ? .76f : .84f;
    const edf41c::SeParams params{volume*Cfg().jetSoundVolume,
                                  pitch+.032f*std::sin(j.primer.seed+static_cast<float>(ms%2000)*.004f),4.0f,queen ? 145.0f : 95.0f,5.0f};
    const bool played=edf41c::PlayCue(cue,pos,nullptr,params);
    if(Cfg().primerTrace)Log("PRIMER voice %s cue=%ls played=%d",KindOf(j).name,cue,played);
}

bool OnSide(const unsigned char* o,int team) noexcept {
    return At<std::int32_t>(o,kTeam)==team && At<std::int32_t>(o,kOwnTeam)==team;
}

// The player's chest, if they were seen lately; false with no player.
bool PlayerAim(float* at,ULONGLONG ms) noexcept {
    if(!player.at || ms-player.at>2000)return false;
    at[0]=player.pos[0];at[1]=player.pos[1]+kChest;at[2]=player.pos[2];
    return true;
}

// The player's velocity, from where they were seen over the last frames (shared by every creature).
void PlayerVelocity(float* vel) noexcept {
    static float prev[3]{},v[3]{};
    static ULONGLONG prevAt=0;
    static OriginShiftHook originShift([](const float* off) noexcept { AddOffset(prev,off); });
    if(player.at && player.at!=prevAt) {
        const float s=prevAt && player.at>prevAt ? static_cast<float>(player.at-prevAt)*0.001f : 0.0f;
        if(s>0.0f && s<0.5f)for(int i=0;i<3;++i)v[i]+=((player.pos[i]-prev[i])/s-v[i])*0.3f;
        std::memcpy(prev,player.pos,12);prevAt=player.at;
    }
    std::memcpy(vel,v,12);
}

// `p` raised to `clear` over the ground under it (OverGround), or put `clear` over it, up or down (OnGround):
// ground_snap.h Over.
void OverGround(float* p,float clear) noexcept { groundsnap::Over(p,clear,groundsnap::Lay::raise,groundsnap::kReachUp,groundsnap::kReachDown,&MapFixedRay); }
void OnGround(float* p,float clear) noexcept { groundsnap::Over(p,clear,groundsnap::Lay::put,groundsnap::kReachUp,groundsnap::kReachDown,&MapFixedRay); }

// The nose along `dir` (pitch at most kMaxPitch), up as level as that allows.
void Face(Jet& j,const unsigned char* v,const float* dir) noexcept {
    float nose[3]={dir[0],0.0f,dir[2]};
    const float flat=std::sqrt(dir[0]*dir[0]+dir[2]*dir[2]);
    if(flat>1e-3f) {
        const float pitch=Clamp(std::atan2(dir[1],flat),-kMaxPitch,kMaxPitch);
        nose[0]=dir[0]/flat*std::cos(pitch);nose[1]=std::sin(pitch);nose[2]=dir[2]/flat*std::cos(pitch);
    } else {
        const float* m=reinterpret_cast<const float*>(v+kMatrix);
        nose[0]=m[8];nose[2]=m[10];
    }
    if(!Normalize(nose)){nose[0]=0;nose[1]=0;nose[2]=1;}
    float up[3]={0.0f,1.0f,0.0f};
    const float along=Dot(up,nose);
    for(int i=0;i<3;++i)up[i]-=nose[i]*along;
    if(!Normalize(up)){up[0]=0;up[1]=1;up[2]=0;}
    BodyAttitude(v,nose,up,kAimGain,KindOf(j).roll,j.m.omega);
}

// Whether v's nose is within `cone` of `aim` and `reach` of it.
bool OnTarget(const unsigned char* v,const float* pos,const float* aim,float reach,float cone) noexcept {
    float to[3]={aim[0]-pos[0],aim[1]-pos[1],aim[2]-pos[2]};
    if(Len(to)>reach || !Normalize(to))return false;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    float fwd[3]={m[8],m[9],m[10]};
    return Normalize(fwd) && std::acos(Clamp(Dot(to,fwd),-1.0f,1.0f))<cone;
}

// The centipede's aimed mounts (pylib/centipede_model.py): the barbs' on its back, the stinger's on its tail. Their
// records follow its moving parts' in PrimerState (kAimGun, kAimSting).
inline constexpr const wchar_t* kCentipedeAims[]={L"gun",L"sting"};
constexpr int kAimCount=2,kAimGun=primer::kCentipedeBoneCount,kAimSting=kAimGun+1;
static_assert(primer::kButterflyCount<=kPrimerParts && primer::kCentipedeBoneCount+kAimCount<=kPrimerParts && primer::kDragonflyBoneCount<=kPrimerParts,"PrimerState holds the parts");

// Its moving parts: the bone records of `bones` then of `aims` (looked up again when the model's bone array changes;
// every one found or none posed: logged once), each of `bones` written R(axis2, angle2) x R(axis, angle) x bind,
// scaled (angle2 / scale nullptr: 0 / 1). The aimed ones are AimPart's.
void Pose(Jet& j,unsigned char* v,const primer::PoseBone* bones,int n,const float* angle,const float* angle2,
          const float* scale,const wchar_t* const* aims=nullptr,int na=0) noexcept {
    PrimerState& s=j.primer;
    const unsigned char* const inst=v+kModelInst506;
    const auto array=At<const unsigned char*>(inst,kInstBones506);
    if(!array)return;
    if(array!=s.poseModel) {
        s.poseModel=array;s.posed=true;
        for(int i=0;i<n+na;++i) {
            s.poseRec[i]=BoneRecord506(inst,i<n ? bones[i].name : aims[i-n]);
            if(!s.poseRec[i]){s.posed=false;continue;}
            std::memcpy(s.poseBind[i],s.poseRec[i]+kBoneLocal506,64);
        }
        if(!s.posed)Log("PRIMER v=%p %s: its model has not its moving parts: not posed",v,KindOf(j).name);
    }
    if(!s.posed)return;
    for(int i=0;i<n;++i) {
        alignas(16) float local[16];
        primer::TurnLocal2(s.poseBind[i],bones[i].axis,angle[i],bones[i].axis2,angle2 ? angle2[i] : 0.0f,local,
                           scale ? scale[i] : 1.0f);
        std::memcpy(s.poseRec[i]+kBoneLocal506,local,64);
        Put<std::int32_t>(s.poseRec[i],8,1);
    }
}

// Aimed mount `k` (Pose's record index) pointed along world `dir` (its parent, the body, level-bound: the body's
// frame), or put back as bound (dir nullptr).
void AimPart(Jet& j,const unsigned char* v,int k,const float* dir) noexcept {
    PrimerState& s=j.primer;
    if(!s.posed || !s.poseRec[k])return;
    if(!dir){std::memcpy(s.poseRec[k]+kBoneLocal506,s.poseBind[k],64);Put<std::int32_t>(s.poseRec[k],8,1);return;}
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float local[3]={dir[0]*m[0]+dir[1]*m[1]+dir[2]*m[2],dir[0]*m[4]+dir[1]*m[5]+dir[2]*m[6],
                          dir[0]*m[8]+dir[1]*m[9]+dir[2]*m[10]};
    alignas(16) float out[16];
    primer::AimLocal(s.poseBind[k],local,out);
    std::memcpy(s.poseRec[k]+kBoneLocal506,out,64);
    Put<std::int32_t>(s.poseRec[k],8,1);
}

// The splash functions, checked once (their heads, and the hit's texture name where its lea r8 reads it);
// nullptr: not this game build, no blood (logged once).
void* BloodFx() noexcept {
    static int ok=-1;
    if(ok<0) {
        std::int32_t rel=0;
        const bool lea=Readable(image+kBloodTexLea,7) && (image[kBloodTexLea]&0xFB)==0x48 && image[kBloodTexLea+1]==0x8D &&
                       (std::memcpy(&rel,image+kBloodTexLea+3,4),kBloodTexLea+7+rel==kBloodTex);
        ok=Matches(kBloodHit,kBloodHitSig,sizeof(kBloodHitSig)) && Matches(kBloodBurst,kBloodBurstSig,sizeof(kBloodBurstSig)) &&
           Matches(kBloodPool,kBloodPoolSig,sizeof(kBloodPoolSig)) && lea ? 1 : 0;
        Log(ok ? "PRIMER blood: the insects' splash found" : "PRIMER blood: the insects' splash not as expected: no blood");
    }
    if(!ok || !Cfg().primerBlood)return nullptr;
    void* const fx=At<void*>(image,kEffectGen);
    return fx && At<void*>(image,kObjectMgr) ? fx : nullptr;
}

const float* BloodColour(const Jet& j) noexcept { return IsCentipede(j) ? kCentipedeBlood : kDragonflyBlood; }

// The hits it took since its last frame (PrimerMessage noted them): one splash at the last one's point, as big as
// their damage, out from its body.
void BleedHits(Jet& j,unsigned char* v,const float* pos) noexcept {
    PrimerState& s=j.primer;
    const float damage=s.bloodDamage;
    s.bloodDamage=0.0f;
    void* const fx=damage>0.0f ? BloodFx() : nullptr;
    if(!fx)return;
    float scale=std::fmin(kBloodHitMax,damage*kBloodHitPerDamage)*Cfg().primerBlood;
    if(scale<kBloodHitMin)return;
    alignas(16) float at[4]={s.bloodAt[0],s.bloodAt[1],s.bloodAt[2],1.0f},out[4]={};
    // its own reach: a point past it is not on it (primer::Splash)
    const float span=j.role==Role::emperor ? 36.0f : j.role==Role::butterfly ? 30.0f : IsCentipede(j) ? 12.0f : 19.0f;
    const float eye[3]={player.pos[0],player.pos[1]+kChest,player.pos[2]};
    scale*=primer::Splash(pos,span,player.at ? eye : nullptr,at,out);
    if(scale<kBloodHitMin)return;
    const BloodHitParams p{1.0f,1,0,{0,0},500.0f};
    reinterpret_cast<BloodHitFn>(image+kBloodHit)(fx,at,out,out,reinterpret_cast<const float*>(v+kMatrix),BloodColour(j),scale,&p);
}

// Its death: bursts out of it (up, to each side, back) and a pool under it, as the ant's (bursts at its bones,
// DeathBloodScale x5; the pool x2).
void BleedOut(const Jet& j,const unsigned char* v) noexcept {
    void* const fx=BloodFx();
    if(!fx)return;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float* p=reinterpret_cast<const float*>(v+kPosition);
    const float k=Cfg().primerBlood*(IsCentipede(j) ? 1.0f : 1.5f);
    const float dirs[4][3]={{m[4],m[5],m[6]},{m[0],m[1],m[2]},{-m[0],-m[1],-m[2]},{-m[8],-m[9],-m[10]}};
    for(const auto& d:dirs) {
        alignas(16) const float at[4]={p[0]+d[0]*0.8f,p[1]+d[1]*0.8f,p[2]+d[2]*0.8f,1.0f},dir[4]={d[0],d[1],d[2],0.0f};
        reinterpret_cast<BloodBurstFn>(image+kBloodBurst)(fx,at,dir,BloodColour(j),kBloodBurstScale*k);
    }
    alignas(16) const float at[4]={p[0],p[1],p[2],1.0f};
    reinterpret_cast<BloodPoolFn>(image+kBloodPool)(fx,at,BloodColour(j),kBloodPoolScale*k);
}

// The lab creates these with no pilot. The 506 seat does not consume the
// attack bytes for an empty seat. Spawn through the same native projectile
// factory as the custom EDF classes, with the creature as owner.
enum class Cast { spit, barb, sting };
struct CastStyle {
    int interval,life,count;
    float speed,size,damage,burst,gravity,spread,colour[4];
};
constexpr CastStyle kCast[]={
    {750,120,2,3.5f,1.2f,30,4,0,.028f,{.9f,2.4f,.5f,1}},
    {333,40,1,8.0f,.55f,6,0,0,0,{2.4f,1.6f,.4f,1}},
    {2000,720,1,1.5f,1,60,6,1,0,{2.6f,.8f,.3f,1}},
};

bool Emit(Jet& j,unsigned char* v,const float* pos,const float* direction,Cast cast,ULONGLONG ms) noexcept {
    const auto& style=kCast[static_cast<int>(cast)];
    auto& next=j.primer.nextCast[cast==Cast::sting ? 1 : 0];
    if(ms<next || !edf41c::Ready() || !IsOnlineAuthority(v))return false;
    float axis[3]={direction[0],direction[1],direction[2]};
    if(!Normalize(axis))return false;
    next=ms+style.interval;
    const auto* m=reinterpret_cast<const float*>(v+kMatrix);
    const float distance=cast==Cast::spit ? 6.2f : 3.1f;
    edf41c::Bullet b;
    b.factory=L"SolidBullet01";b.life=style.life;b.speed=style.speed;
    b.damage=style.damage;b.size=style.size;b.explosion=style.burst;b.gravity=style.gravity;
    std::memcpy(b.color,style.colour,sizeof(b.color));
    int made=0;
    for(int n=0;n<style.count;++n) {
        const float side=(n%2 ? 1.0f : -1.0f);
        const float phase=static_cast<float>(n)*2.4f+j.primer.phase;
        constexpr float width=.42f;
        float origin[3],dir[3];
        for(int i=0;i<3;++i) {
            origin[i]=pos[i]+axis[i]*distance+(style.count>1 ? m[i]*side*width : 0.0f);
            dir[i]=axis[i]+style.spread*(m[i]*std::sin(phase)+m[4+i]*std::cos(phase));
        }
        if(!Normalize(dir))continue;
        alignas(16) float matrix[16];
        edf41c::AimMatrix(origin,dir,matrix);
        void* object=nullptr;
        if(edf41c::FireMade(v,matrix,b,&object) && object)++made;
        if(n==0)edf41c::Particle(origin,9,1.6f,b.color,L"Particle3_k.dds");
    }
    if(Cfg().primerTrace)Log("PRIMER cast %s kind=%d spawned=%d/%d",KindOf(j).name,static_cast<int>(cast),made,style.count);
    return made>0;
}

unsigned PrimerFlight() noexcept {
    static unsigned flight=0;   // one flight for every creature: their rounds pass through each other
    if(!flight)flight=NewFlight();
    return flight;
}

// HP times PrimerHpScale, the enemy's team, the flight: once, on its first frame.
void Init(Jet& j,unsigned char* v,const float* pos,ULONGLONG ms) noexcept {
    PrimerState& s=j.primer;
    s.init=true;
    const float max=At<float>(v,kHpMax)*Cfg().primerHpScale;
    if(j.role==Role::butterfly && At<float>(v,kHp)<At<float>(v,kHpMax)) {
        s.provoked=true;
        s.angerAt=ms;
    }
    if(max>2.f) {
        const float hp=At<float>(v,kHp)*Cfg().primerHpScale;
        Put<float>(v,kHpMax,max);Put<float>(v,kHp,hp);
    }
    j.mode=Mode::patrol;
    JoinFlight(j,PrimerFlight());
    std::memcpy(s.last,pos,12);
    s.trailCount=0;s.trailHead=0;
    s.seed=static_cast<float>((reinterpret_cast<std::uintptr_t>(v)>>4)%1000)*0.01f;
    s.phase=s.seed;
    float at[3];
    s.orbit=PlayerAim(at,ms) ? std::atan2(pos[2]-at[2],pos[0]-at[0]) : s.seed;
    s.huntAt=ms;
    Log("PRIMER v=%p %s: initial team %d, hp %.0f, flight %u",v,KindOf(j).name,At<std::int32_t>(v,kTeam),At<float>(v,kHp),j.flight);
    Publish(true);
}

void Debug(Jet& j,const unsigned char* v,const char* what,bool fire,ULONGLONG ms) noexcept {
    if(!Cfg().debug || ms-j.primer.logAt<kLogMs)return;
    j.primer.logAt=ms;
    Log("PRIMER v=%p %s %s hp=%.0f/%.0f fire=%d vel=(%.0f,%.0f,%.0f)",v,KindOf(j).name,what,At<float>(v,kHp),At<float>(v,kHpMax),fire,
        j.m.vel[0],j.m.vel[1],j.m.vel[2]);
}

// --- The centipede ---

// The centipede entry whose control block is `ctrl` (alive, flown), or nullptr.
Jet* Centipede(const void* ctrl) noexcept {
    if(!ctrl)return nullptr;
    for(auto& c:jets)
        if(c.ref && c.ref.ctrl==ctrl && IsCentipede(c) && !c.reap && Alive(c.ref) && !c.Vehicle()[kDead])return &c;
    return nullptr;
}
Jet* FrontOf(Jet* j) noexcept {
    for(int n=0;n<kMaxJets && j;++n){Jet* a=Centipede(j->primer.ahead);if(!a)return j;j=a;}
    return j;
}
int LengthFrom(const Jet* j) noexcept {   // it and every one behind it
    int n=0;
    for(;j && n<kMaxJets;++n)j=Centipede(j->primer.behind);
    return n;
}

void Trail(Jet& j,const float* pos) noexcept {
    PrimerState& s=j.primer;
    const float d[3]={pos[0]-s.last[0],pos[1]-s.last[1],pos[2]-s.last[2]};
    if(s.trailCount && Len(d)<kTrailStep)return;
    std::memcpy(s.trail[s.trailHead],pos,12);
    s.trailHead=(s.trailHead+1)%kPrimerTrail;
    if(s.trailCount<kPrimerTrail)++s.trailCount;
    std::memcpy(s.last,pos,12);
}

// A previous segment may already have integrated its velocity this frame.
// Follow adds that velocity itself, so measure spacing before either body moves.
const float* SegmentStart(const Jet& lead) noexcept {
    const auto& s=lead.primer;
    return s.trailCount && s.trailFrame==GameFrame() ? s.frameStart :
        reinterpret_cast<const float*>(lead.Vehicle()+kPosition);
}

// The point `back` m behind `lead` along the trail it left (from where it is now, newest sample first); past the
// trail's end, on along its last stretch.
void TrailPoint(const Jet& lead,float back,float* out) noexcept {
    const PrimerState& s=lead.primer;
    float prev[3];
    std::memcpy(prev,SegmentStart(lead),12);
    float dir[3]={0.0f,0.0f,0.0f};
    for(int k=0;k<s.trailCount;++k) {
        const float* p=s.trail[(s.trailHead-1-k+kPrimerTrail*2)%kPrimerTrail];
        float seg[3]={p[0]-prev[0],p[1]-prev[1],p[2]-prev[2]};
        const float l=Len(seg);
        if(l<1e-3f)continue;
        if(back<=l){for(int i=0;i<3;++i)out[i]=prev[i]+seg[i]*(back/l);return;}
        back-=l;
        for(int i=0;i<3;++i)dir[i]=seg[i]/l;
        std::memcpy(prev,p,12);
    }
    if(Len(dir)<0.5f) {   // no trail yet: straight behind it
        const float* m=reinterpret_cast<const float*>(lead.Vehicle()+kMatrix);
        dir[0]=-m[8];dir[1]=-m[9];dir[2]=-m[10];
        Normalize(dir);
    }
    for(int i=0;i<3;++i)out[i]=prev[i]+dir[i]*back;
}

// Whether the front `j` (its chain `len` long) may join tail `t`: a tail of another chain, that chain longer than
// its own (or as long, its front earlier in the table), the two together at most CentipedeLinkMax. Never its own
// chain's, and the order is strict, so no ring can form. Asked again of the tail it already makes for each frame:
// its own chain may have grown on the way.
bool MayJoin(const Jet& j,const Jet& t,int len) noexcept {
    if(&t==&j || !t.ref || !IsCentipede(t) || !t.primer.init || t.reap || !Alive(t.ref) || t.Vehicle()[kDead])return false;
    if(Centipede(t.primer.behind))return false;                       // not a tail
    Jet* const front=FrontOf(const_cast<Jet*>(&t));
    if(front==&j)return false;                                        // its own chain
    const int other=LengthFrom(front);
    return !(other<len || (other==len && IndexOf(*front)>IndexOf(j)) || other+len>Cfg().centipedeLinkMax);
}

// A front (alone or of a chain) looks for a tail to join (MayJoin), the nearest within CentipedeLinkRange, kLookMs
// apart; the one it makes for it keeps while that may still be joined and within twice that.
Jet* TailToJoin(Jet& j,const float* pos,int len,ULONGLONG ms) noexcept {
    PrimerState& s=j.primer;
    if(Jet* t=Centipede(s.joining)) {
        const float* tp=reinterpret_cast<const float*>(t->Vehicle()+kPosition);
        const float d[3]={tp[0]-pos[0],tp[1]-pos[1],tp[2]-pos[2]};
        if(MayJoin(j,*t,len) && Len(d)<Cfg().centipedeLinkRange*2.0f)return t;
        s.joining=nullptr;
    }
    if(ms-s.lookAt<kLookMs)return nullptr;
    s.lookAt=ms;
    Jet* best=nullptr;
    float bestD=Cfg().centipedeLinkRange;
    for(auto& t:jets) {
        if(!MayJoin(j,t,len))continue;
        const float* tp=reinterpret_cast<const float*>(t.Vehicle()+kPosition);
        const float d[3]={tp[0]-pos[0],tp[1]-pos[1],tp[2]-pos[2]};
        if(Len(d)<bestD){bestD=Len(d);best=&t;}
    }
    if(best && best->ref.ctrl!=s.joining)Log("PRIMER v=%p centipede (%d long) makes for the tail %p (%.0f m)",j.Vehicle(),len,best->Vehicle(),bestD);
    s.joining=best ? best->ref.ctrl : nullptr;
    return best;
}

// Velocity onto `goal` riding along `with` (a follower's: the one ahead's velocity plus the pull onto its point).
void Follow(Jet& j,const float* pos,const float* goal,const float* with,
            const float* joint=nullptr,float dt=0.0f) noexcept {
    float pull[3]={(goal[0]-pos[0])*kFollowGain,(goal[1]-pos[1])*kFollowGain,(goal[2]-pos[2])*kFollowGain};
    if(joint && dt>0.0f) {
        // Once linked, turn on a sphere around the preceding joint. Straight
        // pursuit cuts through its centre on sharp turns. Relax distance faster
        // than direction, without teleporting a newly attached segment.
        constexpr float radialGain=9.0f;
        float link[3],next[3];
        for(int i=0;i<3;++i) {
            link[i]=pos[i]-joint[i];
            next[i]=link[i]+(pull[i]-with[i])*dt;
        }
        const float length=Len(link);
        const float radius=length+(kLinkSpacing-length)*Clamp(radialGain*dt,0.0f,1.0f);
        if(Normalize(next))
            for(int i=0;i<3;++i)pull[i]=(next[i]*radius-link[i])/dt;
    }
    // A free segment closes under leg power and brakes before it latches.
    // A linked segment instead follows the preceding joint constraint.
    if(!joint && dt>0.f) {
        float change[3];
        const float closeSpeed=std::sqrt(2.f*24.f*Len(pull)/kFollowGain);
        const float factor=Clamp(closeSpeed/std::fmax(.001f,Len(pull)),0.f,1.f);
        for(int i=0;i<3;++i)change[i]=with[i]+factor*pull[i]-j.m.vel[i];
        const float ease=Clamp(24.f*dt/std::fmax(.001f,Len(change)),0.f,1.f);
        for(int i=0;i<3;++i)j.m.vel[i]+=change[i]*ease;
        return;
    }
    const float p=Len(pull);
    if(p>kFollowCatch)for(int i=0;i<3;++i)pull[i]*=kFollowCatch/p;
    for(int i=0;i<3;++i)j.m.vel[i]=with[i]+pull[i];
    const float s=Len(j.m.vel);
    if(s>kFollowTop)for(int i=0;i<3;++i)j.m.vel[i]*=kFollowTop/s;
}

// A split's headless new front (while its head grows back): its way off (kWritheDrag a second of its speed lost),
// keeps its last heading while the legs wriggle.
void Writhe(Jet& j,float dt,ULONGLONG ms,float* face) noexcept {
    const float keep=std::exp(-kWritheDrag*dt);
    j.m.vel[0]*=keep;j.m.vel[2]*=keep;
    j.m.vel[1]=0.0f;
    const float* m=reinterpret_cast<const float*>(j.Vehicle()+kMatrix);
    // the way it pointed when the link broke, swung kWritheYaw each way (about it, not a turn that adds up)
    if(!j.primer.writheFace[0] && !j.primer.writheFace[2]){j.primer.writheFace[0]=m[8];j.primer.writheFace[2]=m[10];}
    const float a=kWritheYaw*std::sin(2.0f*kPi*kWritheYawHz*static_cast<float>(ms)*0.001f+j.primer.seed);
    const float c=std::cos(a),sn=std::sin(a),*w=j.primer.writheFace;
    face[0]=w[0]*c+w[2]*sn;face[1]=0.0f;face[2]=w[2]*c-w[0]*sn;
}

// A lone one on the ground: at the player in a weave, round them close; its nose on them once near.
void Crawl(Jet& j,unsigned char* v,const float* pos,bool hasAim,float dt,ULONGLONG ms,float* face) noexcept {
    PrimerState& s=j.primer;
    const float* centre=hasAim ? player.pos : j.anchor;
    float to[3]={centre[0]-pos[0],0.0f,centre[2]-pos[2]};
    const float d=Len(to);
    float goal[3];
    if(d>kCrawlNear*1.5f && Normalize(to)) {
        const float side=kWeave*std::sin(2.0f*kPi*kWeaveHz*static_cast<float>(ms)*0.001f+s.seed);
        for(int i=0;i<3;++i)goal[i]=pos[i]+to[i]*30.0f;
        goal[0]+=to[2]*side;goal[2]-=to[0]*side;
        s.orbit=std::atan2(pos[2]-centre[2],pos[0]-centre[0]);
    } else {
        s.orbit+=kCrawlSpeed/kCrawlNear*dt;
        goal[0]=centre[0]+std::cos(s.orbit)*kCrawlNear;goal[2]=centre[2]+std::sin(s.orbit)*kCrawlNear;goal[1]=pos[1];
    }
    // Walk along the path. Hover brakes at its lookahead and strafes
    // around the player, leaving the head perpendicular to its legs.
    float heading[3]={goal[0]-pos[0],0.f,goal[2]-pos[2]};
    if(Normalize(heading)) {
        const float* nose=reinterpret_cast<const float*>(v+kMatrix)+8;
        const float pace=kCrawlSpeed*Clamp(Dot(heading,nose),.15f,1.f);
        const float blend=1.f-std::exp(-4.f*dt);
        for(int i=0;i<3;i+=2)j.m.vel[i]+=(heading[i]*pace-j.m.vel[i])*blend;
        std::memcpy(face,heading,12);
    }

}

// Its weapons by its place in the chain: a head (shown: a front, alone or of a chain) spits forward at the target
// in front of it; a tail (shown) lobs its stinger onto it; one with neither (a middle one) turns the barbs on its
// back to it and fires them. Bits report created projectiles (1 spit, 2 stinger, 4 barbs).
int CentipedeFire(Jet& j,unsigned char* v,const float* pos,const float* aim,bool arm,bool head,bool tail,ULONGLONG ms) noexcept {
    if(!arm) {   // With no target, aim has no value. Reset every mount and trigger before reading it.
        AimPart(j,v,kAimGun,nullptr);AimPart(j,v,kAimSting,nullptr);
        v[kFireGun]=0;v[kFireMissile]=0;
        return 0;
    }
    int fired=0;
    const float to[3]={aim[0]-pos[0],aim[1]-pos[1],aim[2]-pos[2]};
    const float across=std::sqrt(to[0]*to[0]+to[2]*to[2]),dist=Len(to);
    // the barbs (a middle one's): their mount on the target
    const bool middle=!head && !tail;
    AimPart(j,v,kAimGun,middle && arm ? to : nullptr);
    const bool barbs=middle && arm && dist<kBarbReach && Emit(j,v,pos,to,Cast::barb,ms);
    // the stinger (a tail's): up its lob's arc
    float elevation=0.0f;
    const bool lob=tail && arm && dist<kStingReach && across>1.0f &&
                   primer::LobElevation(across,to[1],kStingSpeed,kGravityLob,kStingMost,&elevation);
    float up[3]={0.0f,1.0f,0.0f};
    if(lob){up[0]=to[0]/across*std::cos(elevation);up[1]=std::sin(elevation);up[2]=to[2]/across*std::cos(elevation);}
    AimPart(j,v,kAimSting,lob ? up : nullptr);
    const bool sting=lob && Emit(j,v,pos,up,Cast::sting,ms);
    // the spit (a head's): forward, its nose on the target
    const bool spit=head && arm && OnTarget(v,pos,aim,kSpitReach,kSpitCone) && Emit(j,v,pos,to,Cast::spit,ms);
    v[kFireGun]=v[kFireMissile]=0;
    fired|=spit ? 1 : 0;fired|=sting ? 2 : 0;fired|=barbs ? 4 : 0;
    return fired;
}

void CentipedeFrame(Jet& j,unsigned char* v,const float* pos,float dt,ULONGLONG ms) noexcept {
    PrimerState& s=j.primer;
    const Kind& k=KindOf(j);
    s.trailFrame=GameFrame();
    std::memcpy(s.frameStart,pos,12);
    Trail(j,pos);
    float aim[3];
    const bool hasAim=PlayerAim(aim,ms);
    Jet* ahead=Centipede(s.ahead);
    if(s.ahead && !ahead)PrimerUnlinked(j,true,ms);
    if(s.behind && !Centipede(s.behind))PrimerUnlinked(j,false,ms);
    // How much of its head and tail shows (src/primer_pose.h): hidden while linked, growing back after a split.
    const float regrowMs=primer::kRegrowSec*1000.0f;
    float headShows=s.ahead ? 0.0f : 1.0f,tailShows=s.behind ? 0.0f : 1.0f;
    if(s.regrowAt) {
        headShows=static_cast<float>(ms-s.regrowAt)/regrowMs;
        if(headShows>=1.0f){headShows=1.0f;s.regrowAt=0;Log("PRIMER v=%p centipede: its head has grown back: a front",v);}
    }
    if(s.tailAt) {
        tailShows=static_cast<float>(ms-s.tailAt)/(regrowMs*primer::kTailRegrowShare);
        if(tailShows>=1.0f){tailShows=1.0f;s.tailAt=0;}
    }
    const bool regrowing=s.regrowAt!=0;
    if(!regrowing)s.writheFace[0]=s.writheFace[2]=0.0f;
    float face[3]={0.0f,0.0f,1.0f};
    const char* what;
    if(regrowing) {                              // headless: writhing, slowing; out of the fight
        Writhe(j,dt,ms,face);
        what="regrowing";
    } else if(ahead) {                                  // linked: on the trail of the one ahead
        float goal[3];
        TrailPoint(*ahead,kLinkSpacing,goal);
        const float* ap=SegmentStart(*ahead);
        Follow(j,pos,goal,ahead->m.vel,ap,dt);
        for(int i=0;i<3;++i)face[i]=ap[i]-pos[i];
        what="linked";
    } else {                                     // a front
        const int len=LengthFrom(&j);
        Jet* tail=len<Cfg().centipedeLinkMax ? TailToJoin(j,pos,len,ms) : nullptr;
        if(tail) {                               // making for a tail to join
            float goal[3];
            TrailPoint(*tail,kLinkSpacing,goal);
            const float to[3]={goal[0]-pos[0],goal[1]-pos[1],goal[2]-pos[2]};
            if(Len(to)<kJoinAt) {
                s.ahead=tail->ref.ctrl;tail->primer.behind=j.ref.ctrl;s.joining=nullptr;
                Log("PRIMER v=%p centipede linked behind %p: %d long",v,tail->Vehicle(),LengthFrom(FrontOf(&j)));
            }
            // Near it, it rides along with the tail (its velocity plus the pull onto the point, as a follower):
            // Hover only flies at a point, so it would hang back v^2 / 2 brake behind a moving one and never link.
            if(Len(to)<kJoinRide)Follow(j,pos,goal,tail->m.vel,nullptr,dt);
            else {
                const float speed=Len(tail->m.vel)*1.3f>kJoinSpeed ? Len(tail->m.vel)*1.3f : kJoinSpeed;
                Hover(j,k,v,pos,goal,goal,speed,kHoverClimb*2.0f,dt);
            }
            // Align to the tail before contact, instead of facing a vanishing
            // position error that reverses sign whenever we overshoot.
            const float align=Clamp(1.0f-Len(to)/12.0f,0.0f,1.0f);
            const float* end=SegmentStart(*tail);
            for(int i=0;i<3;++i)face[i]=to[i]*(1.0f-align)+(end[i]-goal[i])*align;
            what="joining";
        } else {
            Crawl(j,v,pos,hasAim,dt,ms,face);
            what=len>1 ? "front (ground)" : "crawling";
        }
    }
    // Every segment follows its own patch of terrain, including the joining
    // and head-regrowth phases. Do not run the aircraft obstacle climb here.
    float foot[3]={pos[0]+j.m.vel[0]*dt,pos[1],pos[2]+j.m.vel[2]*dt};
    if(groundsnap::Over(foot,kCrawlClear,groundsnap::Lay::put,1.0f,groundsnap::kReachDown,&MapFixedRay))
        j.m.vel[1]=Clamp((foot[1]-pos[1])*12.0f,-24.0f,10.0f);
    else
        j.m.vel[1]=Clamp(j.m.vel[1]-18.0f*dt,-24.0f,0.0f);
    j.m.acc[1]=0.0f;
    Face(j,v,face);
    // Its parts: its legs a step behind the one ahead's (the wave down the chain; a front's at its own speed), its
    // head hidden behind another, its tail before one.
    primer::CentipedeInput in{static_cast<float>(ms%600000)*0.001f,Len(j.m.vel),false,headShows,tailShows,
                              regrowing ? 1.0f-headShows : 0.0f,-1.0f};
    s.phase=ahead && !regrowing ? ahead->primer.phase-2.0f*kPi*primer::kChainLag : primer::CentipedeStep(s.phase,in,dt);
    s.headShown=headShows;s.tailShown=tailShows;
    float angle[primer::kCentipedeBoneCount],angle2[primer::kCentipedeBoneCount],scale[primer::kCentipedeBoneCount];
    primer::CentipedeAngles(in,s.phase,angle,angle2,scale);
    Pose(j,v,primer::kCentipedeBones,primer::kCentipedeBoneCount,angle,angle2,scale,kCentipedeAims,kAimCount);
    s.what=what;
    s.fired=CentipedeFire(j,v,pos,aim,hasAim && !regrowing && Cfg().primerFire,headShows>=1.0f,tailShows>=1.0f,ms);
    Debug(j,v,what,s.fired!=0,ms);
}

// A wing stroke supplies lift and horizontal effort from one budget. Bank
// toward a new course before spending power on it. During the recovery
// stroke inertia, drag and gravity continue to act.
void WingDrive(Jet& j,unsigned char* v,const float* pos,const float* goal,float speed,
               float dt,ULONGLONG ms,bool pounce=false) noexcept {
    auto& m=j.m;
    const bool dragon=j.role==Role::dragonfly,royal=j.role==Role::emperor;
    const float limit=dragon ? 58.f : royal ? 14.f : 36.f;
    const float response=dragon ? .24f : royal ? .86f : .46f;
    const float flat=std::hypot(goal[0]-pos[0],goal[2]-pos[2]);
    const float target=std::fmin(speed,std::sqrt(1.45f*limit*flat));
    const float drive=target/std::fmax(flat,.01f);
    const float y=Clamp((goal[1]-pos[1])*(pounce ? 1.85f : 1.10f),-40.f,35.f);
    float want[3]={(goal[0]-pos[0])*drive,y,(goal[2]-pos[2])*drive};
    const float drag=Len(m.vel)*(royal ? .0013f : .00055f);
    const float stroke=.5f-.5f*std::cos(j.primer.phase);
    const float effort=1.f+(stroke-.5f)*(dragon ? .32f : royal ? 1.35f : .86f);
    const float blend=1.f-std::exp(-dt*(dragon ? 10.f : royal ? 3.5f : 6.f));
    for(int i=0;i<3;++i) {
        const float request=(want[i]-m.vel[i])/response+drag*m.vel[i]+(i==1 ? kG : 0.f);
        m.acc[i]+=blend*(Clamp(request,-limit,limit)-m.acc[i]);
    }
    // Prioritise staying aloft. A loaded wing has less authority to turn.
    const float horizontal=std::hypot(m.acc[0],m.acc[2]);
    const float room=std::sqrt(std::fmax(0.f,limit*limit-m.acc[1]*m.acc[1]));
    const float fraction=std::fmin(1.f,room/std::fmax(horizontal,.001f));
    for(int i=0;i<3;++i) {
        const float push=m.acc[i]*(i==1 ? 1.f : fraction)*effort;
        m.vel[i]+=dt*(push-drag*m.vel[i]-(i==1 ? kG : 0.f));
    }
    m.power=Clamp(Len(m.acc)/limit,0.f,1.f);
    HoldOffGround(j,pos,GroundClearance(pos),dt,ms,royal ? 56.f : dragon ? (pounce ? 3.2f : 8.f) : j.role==Role::butterfly ? 14.f : 29.f);
    const float* basis=reinterpret_cast<const float*>(v+kMatrix);
    float forward[3]={m.vel[0],m.vel[1]*.64f,m.vel[2]};
    // Insects can backpedal and sidestep without turning their back on prey.
    if(IsMoth(j.role) && j.primer.hunt) {
        for(int i=0;i<3;++i)forward[i]=j.primer.diveTo[i]-pos[i];
        const float horizontalLook=std::hypot(forward[0],forward[2]);
        forward[1]=Clamp(forward[1],-.48f*horizontalLook,.48f*horizontalLook);
    }
    if(Len(forward)<4.f)for(int i=0;i<3;++i)forward[i]=basis[i+8];
    if(!Normalize(forward))return;
    float right[3]={forward[2],0,-forward[0]};
    if(!Normalize(right))return;
    const float roll=Clamp(Dot(right,m.acc)/(limit*2.2f),-.32f,.32f);
    const float trim=.06f*std::sin(j.primer.phase-.55f);
    float up[3]={right[0]*roll,1.f,right[2]*roll};
    const float d=Dot(up,forward);
    for(int i=0;i<3;++i)up[i]-=(d+trim)*forward[i];
    if(!Normalize(up))return;
    BodyAttitude(v,forward,up,dragon ? 5.f : 2.7f,KindOf(j).roll,m.omega);
}

// Hover about the prey at its actual height. Each wingbeat sends a
// fan toward a fixed point; the cloud never corrects for a later dodge.
void MothFrame(Jet& j,unsigned char* v,const float* pos,float dt,ULONGLONG ms) noexcept {
    auto& s=j.primer;
    const bool heavy=j.role==Role::emperor;
    const bool butterfly=j.role==Role::butterfly;
    const float change=s.provoked ? Clamp(static_cast<float>(ms-s.angerAt)/1250.f,0.f,1.f) : 0.f;
    float speed=heavy ? 39.f : butterfly ? (change<1.f ? 12.f : 76.f) : 68.f;
    const float clear=heavy ? 91.f : butterfly ? 52.f : 48.f;

    float aim[3]{},goal[3];
    const bool active=(!butterfly || change>=1.f) && PlayerAim(aim,ms);
    if(!active) {
        s.hunt=0;
        std::memcpy(goal,j.anchor,12);
        if(butterfly) {
            const float t=s.seed+static_cast<float>(ms%600000)*.00032f;
            goal[0]+=33.f*std::cos(t);
            goal[2]+=24.f*std::sin(t);
            OnGround(goal,27.f+6.f*std::sin(2.f*t)+change*25.f);
        } else goal[1]+=clear+20.f;
    } else {
        const float dist=HorizDist(pos,aim);
        const float t=static_cast<float>(ms%600000)*.001f;
        const float pulse=.5f+.5f*std::sin(t*(butterfly ? 2.6f : 1.3f)+s.seed);
        const float surge=pulse*pulse*pulse;
        const float radius=butterfly ? 49.f-32.f*surge : heavy ? 36.f : 43.f-21.f*surge;
        if(!s.hunt)s.orbit=std::atan2(pos[2]-aim[2],pos[0]-aim[0]);
        s.hunt=1;
        s.orbit+=dt*(s.seed<5.f ? 1.f : -1.f)*(butterfly ? .92f+surge : heavy ? .26f : .67f);
        goal[0]=aim[0]+radius*std::cos(s.orbit);
        goal[2]=aim[2]+radius*std::sin(s.orbit);
        const float floor=GroundClearance(player.pos);
        const bool airborne=floor!=kNoGround && floor>kAirborne;
        goal[1]=aim[1]+(airborne ? 7.f+10.f*std::sin(t*1.8f+s.seed) :
                       butterfly ? 36.f-17.f*surge : clear+9.f*pulse);
        OverGround(goal,butterfly ? 16.f : heavy ? 56.f : 29.f);
        if(dist<85.f)speed*=.58f+.42f*surge;
        float velocity[3];
        PlayerVelocity(velocity);
        for(int i=0;i<3;++i)s.diveTo[i]=aim[i]+Clamp(.32f*velocity[i],-9.f,9.f);
    }
    WingDrive(j,v,pos,goal,speed,dt,ms);
    s.curl=Clamp(s.curl+(s.hunt==1 ? 1.8f : -1.3f)*dt,0.0f,1.0f);
    s.phase=std::fmod(s.phase+2.0f*kPi*(butterfly ? .82f+1.43f*change : primer::MothRate(heavy))*(1.f-.11f*s.curl)*dt,2.0f*kPi);
    float a[kPrimerParts]{},b[kPrimerParts]{};
    primer::MothAngles(heavy,s.phase,s.curl,a,b);
    if(butterfly) {
        if(change>=.59f && !s.unfurled) {
            s.unfurled=true;
            insects::Unfurl(pos,reinterpret_cast<const float*>(v+kMatrix));
        }
        float scale[kPrimerParts];
        for(float& size:scale)size=1.f;
        primer::ButterflyPose(s.phase,change,a,b,scale);
        if(ms>=s.nextCast[1] && (!s.provoked || change>=1.f)) {
            s.nextCast[1]=ms+(s.provoked ? 60 : 95);
            insects::Glimmer(pos,reinterpret_cast<const float*>(v+kMatrix),a[s.provoked ? primer::kMothCount+1 : 1],s.phase/(2.f*kPi),s.provoked);
        }
        Pose(j,v,primer::kMothBones,primer::kButterflyCount,a,b,scale);
    } else Pose(j,v,primer::kMothBones,primer::kMothCount,a,b,nullptr);
    const float offset[3]={aim[0]-pos[0],aim[1]-pos[1],aim[2]-pos[2]};
    const bool shed=Cfg().primerFire && active && s.posed && Len(offset)<210.f;
    v[kFireGun]=v[kFireMissile]=0;
    s.fired=0;
    if(shed && ms>=s.nextCast[0]) {
        s.nextCast[0]=ms+(heavy ? 420 : butterfly ? 112 : 255);
        s.fired=insects::Shed(v,pos,reinterpret_cast<const float*>(v+kMatrix),s.diveTo,heavy,butterfly,s.phase) ? 1 : 0;
        if(Cfg().primerTrace)Log("PRIMER pollen %s shed=%d",KindOf(j).name,s.fired);
    }
    s.what=!active ? "patrol" : shed ? "scales" : "stalk";
    Debug(j,v,s.what,s.fired!=0,ms);
}

// --- The dragonfly ---

// What it hunts: a flying target first (the plugin's friendly jets, the player off the ground) within kPreyRange,
// the nearest; else the player. Its position (a jet's origin, the player's chest) and velocity.
struct Prey { const void* obj; float pos[3],vel[3]; bool air; };
bool PickPrey(const Jet& j,const float* pos,ULONGLONG ms,Prey* out) noexcept {
    float best=kPreyRange;
    bool found=false;
    for(const auto& o:jets) {
        if(!o.ref || IsPrimer(o) || o.reap || !Flown(o,ms) || !Alive(o.ref) || o.Vehicle()[kDead])continue;
        if(At<std::int32_t>(o.Vehicle(),kTeam)==kTeamEnemy)continue;
        const float* p=reinterpret_cast<const float*>(o.Vehicle()+kPosition);
        const float d[3]={p[0]-pos[0],p[1]-pos[1],p[2]-pos[2]};
        if(Len(d)>=best)continue;
        best=Len(d);found=true;
        out->obj=o.ref.obj;std::memcpy(out->pos,p,12);std::memcpy(out->vel,o.m.vel,12);out->air=true;
    }
    float aim[3];
    if(!PlayerAim(aim,ms))return found;
    const float clear=GroundClearance(player.pos);
    const bool flying=clear!=kNoGround && clear>kAirborne;
    const float d[3]={aim[0]-pos[0],aim[1]-pos[1],aim[2]-pos[2]};
    if(found && !(flying && Len(d)<best))return true;
    out->obj=nullptr;std::memcpy(out->pos,aim,12);PlayerVelocity(out->vel);out->air=flying;
    (void)j;
    return true;
}

void DragonflyFrame(Jet& j,unsigned char* v,const float* pos,float dt,ULONGLONG ms) noexcept {
    auto& s=j.primer;
    Prey prey{};
    const bool has=PickPrey(j,pos,ms,&prey);
    const float* basis=reinterpret_cast<const float*>(v+kMatrix);
    float goal[3];
    float speed=kHuntSpeed;
    s.fired=0;
    if(!has) {
        s.hunt=0;
        std::memcpy(goal,j.anchor,12);
        goal[1]+=38.f;
        s.what="patrol";
    } else {
        const float to[3]={prey.pos[0]-pos[0],prey.pos[1]-pos[1],prey.pos[2]-pos[2]};
        const float dist=Len(to);
        const float side=s.seed<5.f ? 1.f : -1.f;
        const auto age=ms-s.huntAt;
        if(s.hunt==2 && age>=kDartMs){s.hunt=0;s.huntAt=ms;}
        if(s.hunt==0 && (prey.air ? dist<155.f : HorizDist(pos,prey.pos)<125.f && HorizDist(pos,prey.pos)>48.f) && Dot(to,j.m.vel)>=-1.f) {
            s.hunt=1;s.huntAt=ms;
        }
        if(s.hunt==1 && ms-s.huntAt>520) {
            // Commit to a pass. A dodge after the forelegs spread can evade it.
            const float lead=Clamp(dist/(prey.air ? 90.f : 55.f),0.f,1.6f);
            for(int i=0;i<3;++i)s.diveTo[i]=prey.pos[i]+prey.vel[i]*lead;
            s.diveTo[1]+=prey.air ? 2.8f : 3.3f;
            float axis[3]={s.diveTo[0]-pos[0],0,s.diveTo[2]-pos[2]};
            if(!Normalize(axis)){axis[0]=basis[8];axis[2]=basis[10];}
            std::memcpy(s.dartTo,axis,12);
            s.hunt=3;s.huntAt=ms;
        }
        if(s.hunt==3) {
            const float mouth[3]={pos[0]+basis[8]*7.f,pos[1]+basis[9]*7.f-3.2f,pos[2]+basis[10]*7.f};
            const float gap[3]={prey.pos[0]-mouth[0],prey.pos[1]-mouth[1],prey.pos[2]-mouth[2]};
            const float miss=Len(gap);
            const float ahead=(s.diveTo[0]-pos[0])*s.dartTo[0]+(s.diveTo[2]-pos[2])*s.dartTo[2];
            float hit[3];
            const bool catchable=miss<6.f && MapFixedRay(pos,prey.pos,hit)<0.f;
            if(catchable || ahead< -4.f || ms-s.huntAt>3800) {
                if(Cfg().primerFire && catchable && IsOnlineAuthority(v)) {
                    InsectCue(mouth,true);
                    s.fired=edf41c::QuietBlast(v,mouth,6.3f,38.f) ? 1 : 0;
                }
                if(Cfg().primerTrace)Log("PRIMER grip gap=%.1f contact=%d damage=%d",miss,catchable,s.fired);
                const float x=s.dartTo[0],z=s.dartTo[2];
                s.dartTo[0]=pos[0]+14.f*x-36.f*side*z;
                s.dartTo[2]=pos[2]+14.f*z+36.f*side*x;
                s.dartTo[1]=pos[1]+22.f;
                s.hunt=2;s.huntAt=ms;
            }
        }
        if(s.hunt==3) {
            for(int i=0;i<3;++i)goal[i]=s.diveTo[i]+s.dartTo[i]*8.f;
            if(!prey.air) {
                const float remaining=HorizDist(pos,s.diveTo);
                goal[1]+=Clamp((remaining-13.f)*.19f,0.f,20.f);
            }
            speed=prey.air ? 98.f : 55.f;s.what="pounce";
        } else if(s.hunt==2) {
            std::memcpy(goal,s.dartTo,12);
            speed=kDartSpeed;s.what="dart";
        } else {
            const float lead=Clamp(dist/kHuntSpeed,0.f,1.7f);
            for(int i=0;i<3;++i)goal[i]=prey.pos[i]+lead*prey.vel[i];
            goal[1]+=prey.air ? 10.f : Clamp(dist*.12f,8.f,35.f);
            if(!prey.air && !s.hunt && HorizDist(pos,prey.pos)<=48.f) {
                // Back away diagonally and climb before the next lunge.
                s.dartTo[0]=pos[0]-53.f*basis[8]+22.f*side*basis[0];
                s.dartTo[1]=pos[1]+18.f;
                s.dartTo[2]=pos[2]-53.f*basis[10]+22.f*side*basis[2];
                s.hunt=2;s.huntAt=ms;
            }
            if(s.hunt==1)speed=prey.air ? 21.f : 8.f;
            s.what=s.hunt==1 ? "flare" : "hunt";
        }
    }
    const bool grab=s.hunt==1 || s.hunt==3;
    const primer::DragonflyInput in{static_cast<float>(ms%600000)*.001f,grab};
    s.curl=primer::CurlStep(s.curl,in,dt);
    s.phase=primer::BeatStep(s.phase,s.curl,dt);
    WingDrive(j,v,pos,goal,speed,dt,ms,s.hunt==3);
    float angle[primer::kDragonflyBoneCount];
    primer::DragonflyAngles(in,s.curl,s.phase,angle);
    const float grip=s.hunt==2 ? Clamp(1.f-static_cast<float>(ms-s.huntAt)/280.f,0.f,1.f) : 0.f;
    angle[primer::kGripL]+=1.0f*grip;
    angle[primer::kGripR]-=1.0f*grip;
    Pose(j,v,primer::kDragonflyBones,primer::kDragonflyBoneCount,angle,nullptr,nullptr);
    v[kFireGun]=v[kFireMissile]=0;
    Debug(j,v,s.what,s.fired!=0,ms);
}

// --- The trace (PrimerTrace) ---
// One CSV line per creature every kTraceMs: game ms, its table index, kind, what it did, position, velocity, HP,
// what it fired (1 spit / needles, 2 stinger, 4 barbs), the table indexes of the centipedes ahead of and behind it (-1: none), the player's position.
// Opened on the first line (appended to; a header first when the file is new), flushed once a second.
std::FILE* traceFile=nullptr;
bool traceFailed=false;
ULONGLONG traceFlushAt=0;

std::FILE* TraceFile() noexcept {
    if(traceFile || traceFailed)return traceFile;
    wchar_t path[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
    wchar_t* slash=n && n<MAX_PATH ? wcsrchr(path,L'\\') : nullptr;
    if(!slash || (*slash=0,wcscat_s(path,L"\\Mods\\Plugins\\EDF6VehicleCrew.primer.csv"))!=0){traceFailed=true;return nullptr;}
    const bool fresh=GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES;
    if(_wfopen_s(&traceFile,path,L"ab")!=0 || !traceFile){traceFile=nullptr;traceFailed=true;Log("PRIMER trace: cannot open %ls",path);return nullptr;}
    if(fresh)std::fprintf(traceFile,"ms,id,kind,what,x,y,z,vx,vy,vz,hp,fire,ahead,behind,px,py,pz\n");
    Log("PRIMER trace: writing %ls",path);
    return traceFile;
}

int IndexOfCtrl(const void* ctrl) noexcept {
    for(int i=0;i<kMaxJets;++i)if(ctrl && jets[i].ref && jets[i].ref.ctrl==ctrl)return i;
    return -1;
}

void Trace(Jet& j,const float* pos,const unsigned char* v,ULONGLONG ms) noexcept {
    if(!Cfg().primerTrace || ms-j.primer.traceAt<kTraceMs)return;
    j.primer.traceAt=ms;
    std::FILE* const f=TraceFile();
    if(!f)return;
    std::fprintf(f,"%llu,%d,%s,%s,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.0f,%d,%d,%d,%.2f,%.2f,%.2f\n",ms,IndexOf(j),KindOf(j).name,
                 j.primer.what ? j.primer.what : "-",pos[0],pos[1],pos[2],j.m.vel[0],j.m.vel[1],j.m.vel[2],At<float>(v,kHp),
                 j.primer.fired,IndexOfCtrl(j.primer.ahead),IndexOfCtrl(j.primer.behind),player.pos[0],player.pos[1],player.pos[2]);
    if(ms-traceFlushAt>1000){traceFlushAt=ms;std::fflush(f);}
}
}  // namespace


void PrimerUnlinked(Jet& j,bool front,ULONGLONG ms) noexcept {
    PrimerState& s=j.primer;
    // Release may notify entries whose weak references outlived their bodies. They need only lose the link;
    // a dead or deleted body must not supply the new front's position or begin a regrowth animation.
    if(!Alive(j.ref) || j.Vehicle()[kDead]) {
        if(front)s.ahead=nullptr;
        else s.behind=nullptr;
        return;
    }
    if(front) {
        if(!s.ahead)return;
        // A front again, headless at first (its head grows back: CentipedeFrame); its winding then starts from
        // where it is (what it held from its first frame is stale).
        s.ahead=nullptr;s.regrowAt=ms ? ms : 1;s.joining=nullptr;
        float at[3];
        const float* pos=reinterpret_cast<const float*>(j.Vehicle()+kPosition);
        if(PlayerAim(at,ms))s.orbit=std::atan2(pos[2]-at[2],pos[0]-at[0]);
        Log("PRIMER v=%p centipede: the one ahead of it is gone: headless, its head grows back",j.Vehicle());
    } else {
        if(!s.behind)return;
        s.behind=nullptr;s.tailAt=ms ? ms : 1;
    }
}

void PrimerTeam(unsigned char* v,int team) noexcept {
    for(unsigned i=0;i<SeatCount(v);++i) {
        unsigned char* const seat=SeatAt(v,i);
        if(SeatRider(seat)!=Rider::dummy)continue;
        const auto rider=At<unsigned char*>(seat,kSeatRider);
        if(rider && !OnSide(rider,team))reinterpret_cast<SetTeamFn>(image+kSetTeam)(rider,team,false);
    }
    if(!OnSide(v,team))SetObjectTeam(v,team);
}

}  // namespace jet

// Its damage message (body506's hook, before the stock handler): a centipede growing its head back takes
// CentipedeWoundDamage times the damage (the hit's GameDamageInfo +0x50, docs/re/subcarrier-re.md §8.1, put back right
// after the stock handler: that copy is the queue's own). Every other message, and every other jet, as it came.
bool PrimerMessage(unsigned char* v,std::uint32_t msg,void* data,MessageRestore* restore) noexcept {
    constexpr std::size_t kDamage=0x50;
    if(msg!=kMsgDamage || !data || !Cfg().enabled || !Cfg().primer || v[kDead])return false;
    constexpr std::size_t kHitPoint=0x30;   // the round's point of impact or the blast's centre (docs/re/subcarrier-re.md §8.1)
    jet::Jet* const j=jet::FindJet(v);
    if(!j || !jet::IsPrimer(*j))return false;
    float* const damage=reinterpret_cast<float*>(static_cast<unsigned char*>(data)+kDamage);
    if(!(*damage>0.0f))return false;   // healing, or nothing
    // the hit, for its frame's splash (BleedHits: not from here, the message is no place to make objects)
    std::memcpy(j->primer.bloodAt,static_cast<unsigned char*>(data)+kHitPoint,12);
    j->primer.bloodDamage+=*damage;
    if(j->role!=jet::Role::centipede || !j->primer.regrowAt || Cfg().centipedeWoundDamage==1.0f)return false;
    restore->at=damage;restore->was=*damage;
    *damage*=Cfg().centipedeWoundDamage;
    return false;
}

namespace jet {
void PrimerFrame(Jet& j,unsigned char* v,const float* pos,float dt,ULONGLONG ms) noexcept {
    if(!Cfg().primer) {
        if(!j.reap){j.reap=true;j.why="Primer off";}
        v[kFireGun]=0;v[kFireMissile]=0;
        return;
    }
    const bool born=!j.primer.init;
    if(born)Init(j,v,pos,ms);
    auto& state=j.primer;
    bool cried=false;
    if(born)Voice(j,pos,Call::arrive,ms);
    if(j.role==Role::butterfly && !state.provoked &&
       (state.bloodDamage>0.f || At<float>(v,kHp)<At<float>(v,kHpMax))) {
        state.provoked=true;
        state.angerAt=ms;
        state.hunt=0;
        PrismCry(pos);
        cried=true;
    }
    PrimerTeam(v,j.role==Role::butterfly && !state.provoked ? kTeamNeutral : kTeamEnemy);
    j.m.ready=true;
    if(state.bloodDamage>0.0f && !cried)Voice(j,pos,Call::hurt,ms);
    const int hunt=state.hunt;
    const bool linked=state.ahead!=nullptr,regrowing=state.regrowAt!=0;
    BleedHits(j,v,pos);
    if(IsCentipede(j))CentipedeFrame(j,v,pos,dt,ms);
    else if(IsMoth(j.role))MothFrame(j,v,pos,dt,ms);
    else DragonflyFrame(j,v,pos,dt,ms);
    if(IsCentipede(j)) {
        if(!linked && state.ahead)Voice(j,pos,Call::link,ms);
        if(regrowing && !state.regrowAt)Voice(j,pos,Call::emerge,ms);
        if(state.fired&1)Voice(j,pos,Call::spit,ms);
    } else if(j.role!=Role::butterfly && state.hunt==1 && hunt!=1)Voice(j,pos,Call::warn,ms);   // the butterfly's: PrismCry
    Trace(j,pos,v,ms);
}

// --- The dead ---
// A shot-down centipede's entry goes (Sweep: Finished), but its wreck falls on (the 506's crash): it keeps its bone
// records here, with a weak reference of its own on the object's control block, and each physics step of the dead
// body (jet_hooks.cpp JetBodyStep) poses it dead (primer_pose.h: legs folding in and kicking, head drooping, tail
// curling) until kCorpseMs or the object is gone.
namespace {
constexpr int kCorpses=96;
constexpr ULONGLONG kCorpseMs=10000;
struct Corpse {
    ObjRef ref;
    ULONGLONG diedAt;
    const unsigned char* model;   // the bone array its records are in (another: not posed on)
    Role role;
    int count;
    float change;
    float phase,curl;
    unsigned char* rec[kPrimerParts];
    float bind[kPrimerParts][16];
    float head,tail;
};
Corpse corpses[kCorpses];

#if defined(EDF6VehicleCrew_EXPORTS)
#include "primer_joint_filter.inc"
#endif
// Correlate a dead creature with its later continuous casts. The 506
// vtable alone cannot distinguish an insect from an aircraft.
unsigned FlightBodyId(const unsigned char* vehicle) noexcept {
    __try {
        const auto* wrapper=At<const unsigned char*>(vehicle,kBody);
        return wrapper ? At<unsigned>(wrapper,0xF0) : 0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
void ReportDeath(const Jet& j) noexcept {
    __try {
        const auto* v=j.Vehicle();
        const auto* parts=At<const unsigned char*>(v,0x1398);
        const auto n=At<std::size_t>(v,0x13A8);
        if(!parts || n>64)return;
        unsigned ids[8]{};
        for(std::size_t i=0;i<n && i<8;++i) {
            const auto* wrapper=At<const unsigned char*>(parts+i*0xC0,0x50);
            if(wrapper)ids[i]=At<unsigned>(wrapper,0xF0);
        }
        Log("PERF PRIMERDEATH owner=%08X mark=%.0f kind=%s parts=%zu bodies=%X,%X,%X,%X,%X,%X,%X,%X "
            "flight_body=%X command_speed=%.2f command_spin=%.2f",
            static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(v)),At<float>(v,0x162C),KindOf(j).name,n,
            ids[0],ids[1],ids[2],ids[3],ids[4],ids[5],ids[6],ids[7],
            FlightBodyId(v),Len(j.m.vel),Len(j.m.omega));
#if defined(EDF6VehicleCrew_EXPORTS)
        if(n==8)perfprobe::FollowPrimerDeath(static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(v)),
                                             At<float>(v,0x162C),ids);
#endif
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

void Bury(Corpse& c) noexcept {
    DropRef(c.ref);
    c=Corpse{};
}
}  // namespace

bool PrimerDied(const Jet& j) noexcept {
    const PrimerState& s=j.primer;
    if(!Alive(j.ref) || !j.Vehicle()[kDead])return false;
#if defined(EDF6VehicleCrew_EXPORTS)
    jointtrial::Run(j);
#endif
    if(Cfg().debug && Cfg().perfCombat)ReportDeath(j);
    BleedOut(j,j.Vehicle());   // Release runs from the update (Sweep): the game's thread

    Corpse* slot=nullptr;
    for(auto& c:corpses)if(!c.ref.obj || !Alive(c.ref) || GameMs()-c.diedAt>kCorpseMs){if(c.ref.obj)Bury(c);slot=&c;break;}
    if(!slot)return false;   // as many falling as that: this one falls stiff
    slot->ref=j.ref;HoldRef(j.ref);
    slot->diedAt=GameMs();
    slot->model=s.poseModel;
    slot->change=s.provoked ? Clamp(static_cast<float>(slot->diedAt-s.angerAt)/1250.f,0.f,1.f) : 0.f;
    slot->role=j.role;
    slot->phase=s.phase;slot->curl=s.curl;
    slot->count=!s.posed ? 0 : IsCentipede(j) ? primer::kCentipedeBoneCount :
        j.role==Role::dragonfly ? primer::kDragonflyBoneCount : j.role==Role::butterfly ? primer::kButterflyCount : primer::kMothCount;
    for(int i=0;i<slot->count;++i){slot->rec[i]=s.poseRec[i];std::memcpy(slot->bind[i],s.poseBind[i],64);}
    slot->head=s.headShown;slot->tail=s.tailShown;
    return true;
}

bool PrimerCorpseStep(unsigned char* v,float* lin,float* ang) noexcept {
    for(auto& c:corpses) {
        if(c.ref.obj!=v)continue;
        const ULONGLONG ms=GameMs();
        if(!Alive(c.ref) || ms-c.diedAt>kCorpseMs){Bury(c);return false;}
        // Retain contact impulses from the solver, discard the stock rotor
        // spin and lift. Fold the wings into a short, asymmetric flutter.
        const float t=static_cast<float>(ms-c.diedAt)*.001f;
        const bool crawler=c.role==Role::centipede;
        const float drag=crawler ? .84f : .976f;
        lin[0]*=drag;lin[2]*=drag;
        for(int i=0;i<3;++i)ang[i]*=.84f;
        if(!crawler && lin[1]<-1.f) {
            lin[1]=std::fmax(lin[1],-24.f);
            ang[2]+=.16f*std::sin(4.f*t+c.phase);
            ang[0]+=.12f*std::exp(-t);
        }
        if(!c.count || At<const unsigned char*>(v+kModelInst506,kInstBones506)!=c.model)return true;
        float a[kPrimerParts]{},b[kPrimerParts]{},scale[kPrimerParts];
        for(float& size:scale)size=1.f;
        const auto* bones=primer::kCentipedeBones;
        if(crawler) {
            primer::CentipedeInput in{static_cast<float>(ms%600000)*.001f,0.f,false,c.head,c.tail,0.f,t};
            primer::CentipedeAngles(in,0.f,a,b,scale);
        } else {
            const float fold=1.f-std::exp(-4.f*t);
            const float phase=c.phase+6.f*fold;
            if(c.role==Role::dragonfly) {
                bones=primer::kDragonflyBones;
                primer::DragonflyAngles({t,false},c.curl*(1.f-fold),phase,a);
                for(int i=6;i<10;++i)a[i]+=.26f*fold;
            } else {
                bones=primer::kMothBones;
                primer::MothAngles(c.role==Role::emperor,phase,c.curl,a,b);
            }
            if(c.role==Role::butterfly)primer::ButterflyPose(phase,c.change,a,b,scale);
            for(int i=0;i<c.count;++i) {
                if(i>=4 && (c.role!=Role::butterfly || i<primer::kMothCount || i==primer::kButterflyCount-1))continue;
                const int wing=i<4 ? i : i-primer::kMothCount;
                a[i]=a[i]*(1.f-fold)+(wing%2 ? -.88f : 1.22f)*fold;
                b[i]+=fold*(wing<2 ? .31f : -.42f);
            }
        }
        for(int i=0;i<c.count;++i) {
            alignas(16) float local[16];
            primer::TurnLocal2(c.bind[i],bones[i].axis,a[i],bones[i].axis2,b[i],local,scale[i]);
            std::memcpy(c.rec[i]+kBoneLocal506,local,64);
            // 0x1100010 requires rec+8 == 1 to rebuild bone world from local * parent.world in 0x62E7D0 -> 0x1100B90.
            Put<std::int32_t>(c.rec[i],8,1);
        }
        return true;
    }
    return false;
}

void ResetCorpses() noexcept {
    for(auto& c:corpses)if(c.ref.obj)Bury(c);
}
}  // namespace jet
}  // namespace crew
