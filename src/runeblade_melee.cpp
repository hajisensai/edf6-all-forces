// The RuneBlade's melee and special arms at run time (runeblade_melee.h; what each arm does: runeblade_melee_logic.h; the
// design, the facts it stands on and what is still to make: docs/re/newclass/runeblade-melee-plan.md).
//  - The frame: AssultSoldier's live vtable slot 5 chained (edf::ChainVtableSlot, after vehicler_foot.cpp's if that came
//    first). The clones copy every slot they do not own from the live table before each object is made (soldier_factory.cpp),
//    so the hook is the RuneBlade's too. Only the local player's RuneBlade (its vptr the RuneBlade clone's, and
//    PlayerHuman) is stepped, after the stock frame: every other soldier passes through untouched.
//  - The facts read (docs/re/fp-soldier-re.md §3-4, docs/re/gravity-re.md §6.3, docs/re/npc-mobility-re.md §2): the position +0x90,
//    the smoothed look +0x1240 (pitch) / +0x1244 (yaw), the trigger +0xD70, frames off the ground +0x1264 (> 0: in the
//    air), the weapons +0x1950 (count +0x1960; the one in hand has +0x13E set), a weapon's held secondary trigger +0x13C and
//    its AmmoDamage +0x89C; the arms of the slots from the game status (wequip::ReadEquipped, player 0, class 5).
//  - What it does: the strikes become area hits (edf41c::QuietBlast: a still GrenadeBullet01 of the strike's radius, owned
//    by the player, so the kill and its credit are theirs; its stock explosion not drawn, only our rune: runeblade_fx.h), the velocity is written to +0x6B0, the ether paid (runeblade_ether.h),
//    the bolts and Firefly's rounds fired as LaserBullet02 (edf41c::Fire).
//  - Online: the player's machine deals the damage (online_authority.h ShotCounts: a round of a player of this machine counts
//    here); every strike, ring and bolt goes to every peer (ZWRM), who draws its rune (no bullet there: no damage).
//  - The effects (runeblade_fx.h): each strike, hit and bolt drawn where it is made or shown, the moments no strike carries
//    (M2's charge, M4's fall, M5's stance and marks, M1's cuts, R1's rounds) told to the peers as ZWRM cues.
//  - M3's ring and R3's bolts (runeblade_proj.h): the ring's path is the logic's, its cuts here (each enemy its path passes,
//    once a throw: a strike at it, a mark following it, told as strikes and ringMark cues); back in the hand, the marks
//    burst one after another where their enemies are then (one gone: where it was cut). The bolts are flown by the plugin
//    (runeblade_proj.cpp: arcing out, homing in flight), each told as a ZWRM `seek` so every peer flies the same one.
//  - M5's marks follow their enemies: each marked enemy kept (a weak reference) with its aim point's offset, and its burst
//    made kIaidoDelay later where the enemy is then (one that left the scene: none); the peers get the mark (the enemy's
//    net reference) for its dial and the burst as a strike.
//  - The unlocks (GrantRuneBladeArms): the arms' rows are acquire 1 (a new save owns them) but M5's, which the EDF6 story's
//    last mission unlocks; a save older than the rows gets them at its RuneBlade's first frame.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "runeblade_melee.h"
#include "runeblade_melee_logic.h"
#include "runeblade_melee_net.h"
#include "close_combat.h"
#include "stores.h"
#include "runeblade_ether.h"
#include "runeblade_ether_logic.h"
#include "runeblade_fx.h"
#include "runeblade_fx_logic.h"
#include "runeblade_proj.h"
#include "runeblade_proj_logic.h"
#include "campaign.h"
#include "mission_packs.h"
#include "objref.h"
#include "unlock_ported.h"
#include "weapon_records.h"
#include "zw_unlock_logic.h"
#include "command_identity.h"
#include "config.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "heli.h"
#include "memory.h"
#include "net_object_resolve.h"
#include "netprobe.h"
#include "plugin_log.h"
#include "scene.h"
#include "soldier_classes_logic.h"
#include "soldier_factory.h"
#include "weapon_equip.h"
#include "edf/patch.h"
#include "origin_shift.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew {
namespace {
namespace rb=runeblade;
using FrameFn=void(__fastcall*)(void*,void*,void*,void*);

// AssultSoldier (vehicler_foot_logic.h kSoldierVtable / kFrameSlot / kStockFrame, the same slot).
constexpr std::size_t kSoldierVtable=0x17CDF28,kFrameSlot=5,kStockFrame=0x550C30;
const unsigned char kFrameHead[]={0x40,0x53,0x48,0x81,0xEC,0xE0,0x00,0x00,0x00,0x48,0x8B,0xD9};
// The soldier and its weapons (the head comment).
constexpr std::size_t kLook=0x1240,kTrigger=0xD70,kAirFrames=0x1264,kVel=0x6B0,kWeapons=0x1950,kWeaponCount=0x1960;
constexpr std::size_t kInHand=0x13E,kSecondHeld=0x13C,kAmmoDamage=0x89C,kRoundsLeft=0xBE8;   // rounds: layout.h kWeaponAmmo
constexpr std::uint64_t kWeaponsMost=8;
constexpr int kEquipEvery=30;            // frames between the game status' slot reads
constexpr float kFireflySpeed=6.0f,kFireflySize=0.6f;
constexpr int kFireflyLife=40;
constexpr int kRemoteRings=8;
constexpr unsigned kGameStatus=0x20B2890;
constexpr std::size_t kRecordSize=12;
const wchar_t kCarbine[]=L"ZW_RuneCarbine01";

void* nextFrame=nullptr;
bool installed=false;

// ---- the local RuneBlade ----
struct Local {
    const void* soldier=nullptr;
    const void* soldierControl=nullptr;
    rb::Machine m;
    rb::Queue<32> q;
    rb::Marks marks;
    rb::V3 markAt[rb::kMarksMost]{};
    const void* markObj[rb::kMarksMost]{};
    rb::Arm slot[3]{};
    bool carbine[3]{};            // the slot's weapon is R1 (a stock-firing row: its rounds going down are its shots)
    const unsigned char* roundsOf=nullptr; int rounds=-1;
    // M5's marks: who, the aim point above its origin; their burst `markIn` frames from now.
    struct Follow { WeakRef obj{}; rb::V3 offset{}; };
    Follow follow[rb::kMarksMost]{};
    int follows=0,markIn=-1;
    float markBase=0.0f;
    // M3's ring: who it cut this throw (each once), each followed to its burst; where it was cut.
    rb::Marks ringMarks;
    Follow ringFollow[rb::kMarksMost]{};
    rb::V3 ringCutAt[rb::kMarksMost]{};
    int arraysShown=0;            // R3's arrays last shown / told
    int hold=0;                   // M5's draw: frames the RuneBlade is held (runeblade_fx_logic.h kCleaveHold)
    int charge=0; bool fall=false; int stance=0;   // the cues last told
    bool granted=false;
    int equipIn=0;
    bool blastFailed=false,announced=false;
    closecombat::Aim focus{};
    int seekFrames=0,impactFrames=0,armedFrames=0;
    bool buffered=false;
    rb::Arm focusArm=rb::Arm::none;
};
Local me;

// ---- the peers' (shown) ----
struct RemoteRing { bool used=false; int slot=-1; rb::RingFlight flight; };
rb::Queue<64> remoteQ;
RemoteRing rings[kRemoteRings];
// The room's origin moved: the positions kept here over a frame move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    const auto move=[off](rb::V3& p) noexcept { p=rb::Add(p,{off[0],off[1],off[2]}); };
    const auto flight=[&move](rb::RingFlight& r) noexcept {
        if(!r.Flying())return;
        move(r.from);
        if(r.stopped>=0)move(r.stop);
    };
    if(me.focus.enemy)me.focus.at=me.focus.at+closecombat::Read(off);
    for(rb::V3& at:me.markAt)move(at);
    for(rb::V3& at:me.ringCutAt)move(at);
    me.m.startY+=off[1];
    flight(me.m.ring);
    for(auto& e:me.q.e)if(e.used)move(e.s.from);
    for(auto& e:remoteQ.e)if(e.used)move(e.s.from);
    for(RemoteRing& r:rings)if(r.used)flight(r.flight);
});

void* PlayerOfSlot(int slot) noexcept {
    unsigned char ref[32];
    if(slot<0 || !netref::MakePlayer(slot,ref))return nullptr;
    NetResolved r{};
    return ResolveNetRef(ref,NetLife::live,&r) && r.found ? const_cast<void*>(r.obj.obj) : nullptr;
}
void BlastAt(void* owner,const rb::Hit& h,float damage) noexcept {
    const float at[3]={h.at.x,h.at.y,h.at.z};
    if(!edf41c::QuietBlast(owner,at,h.radius,damage) && !me.blastFailed) {
        me.blastFailed=true;
        Log("RUNEBLADE the area hit (GrenadeBullet01) was not made: the arms' hits do nothing");
    }
}
// LaserBullet02 needs its custom parameter ([mode] 0, edf41classes.cpp DevShoot).
alignas(4) const std::int32_t kPlainLaser[6]={0,1,12,1,0,0};
void FireBolt(void* owner,rb::V3 from,rb::V3 dir,float speed,float size,int life,float damage,bool firefly) noexcept {
    const float f[3]={from.x,from.y,from.z},d[3]={dir.x,dir.y,dir.z};
    alignas(16) float m[16];
    edf41c::AimMatrix(f,d,m);
    edf41c::Bullet b;
    b.factory=L"LaserBullet02";b.speed=speed;b.life=life;b.damage=damage;b.size=size;
    b.color[0]=firefly ? 1.0f : 0.6f;b.color[1]=firefly ? 0.85f : 0.4f;b.color[2]=firefly ? 0.4f : 1.0f;
    b.custom=reinterpret_cast<const edf41c::SgoNode*>(kPlainLaser);
    edf41c::Fire(owner,m,b);
}

// Whether M3's ring meets the fixed map (terrain, buildings: heli.h MapFixedRay) along its frame's path a -> b; `hit`: where.
bool RingWall(rb::V3 a,rb::V3 b,rb::V3* hit) noexcept {
    const rb::V3 d{b.x-a.x,b.y-a.y,b.z-a.z};
    if(rb::Len(d)<1e-4f || !MapRayReady())return false;
    const float pa[3]={a.x,a.y,a.z},pb[3]={b.x,b.y,b.z};
    float h[3];
    if(MapFixedRay(pa,pb,h)<0.0f)return false;
    *hit={h[0],h[1],h[2]};
    return true;
}
// One cut of M3's ring at the enemy's lock point.
rb::Strike RingCutStrike(rb::V3 at,float base) noexcept {
    rb::Strike c;c.arm=rb::Arm::stars;c.effect=rb::Effect::ring;c.from=at;c.radius=1.5f;c.damage=base*rb::proj::kRingCut;
    return c;
}

// ---- the channel's sends ----
bool MyRef(const void* soldier,unsigned char out[32]) noexcept {
    return EncodeNetRef(soldier,out) && netref::IsPlayer(out);
}
void Send(const zwrb::Msg& m) noexcept {
    unsigned char bytes[zwrb::kWire];
    if(zwrb::Encode(m,bytes,sizeof(bytes)))plugin_net::Broadcast(bytes,sizeof(bytes));
}
void SendStrike(const void* soldier,const rb::Strike& s) noexcept {
    if(!InSession())return;
    zwrb::Msg m;m.kind=zwrb::Kind::strike;m.s=s;
    if(MyRef(soldier,m.player))Send(m);
}
// A strike of the local RuneBlade: queued (dealt here), drawn and told.
void Strike(const void* soldier,const rb::Strike& s,float yaw) noexcept {
    if(!me.q.Push(s,0))return;
    rb::fx::OnStrike(s,soldier,yaw);
    SendStrike(soldier,s);
}
void SendCue(const void* soldier,zwrb::Cue cue,std::uint16_t value,rb::V3 from={},rb::V3 dir={0.0f,0.0f,1.0f},float length=0.0f,
             const unsigned char* target=nullptr) noexcept {
    if(!InSession())return;
    zwrb::Msg m;m.kind=zwrb::Kind::cue;m.cue=cue;m.value=value;m.s.arm=rb::Arm::daybreak;m.s.from=from;m.s.dir=dir;m.s.length=length;
    if(target)std::memcpy(m.target,target,sizeof(m.target));
    if(MyRef(soldier,m.player))Send(m);
}

// ---- reading the soldier ----
const unsigned char* WeaponAt(const unsigned char* s,std::uint64_t i) noexcept;
void ReadSlots() noexcept {
    std::array<int,wlist::kSlotsMost> rows{};
    const bool haveRows=wequip::ReadEquipped(0,zwclass::kRuneBlade,&rows);
    for(int i=0;i<3;++i) {
        // A temporary loadout is restored in GS immediately after creation.
        // Prefer the arm actually carried, even when it is not a Rune weapon.
        const auto* w=WeaponAt(static_cast<const unsigned char*>(me.soldier),i);
        std::size_t length=0;
        const auto* file=w ? WeaponFile(w,&length) : nullptr;
        if(file && length>4 && length<100 && _wcsnicmp(file+length-4,L".SGO",4)==0) {
            length-=4;me.slot[i]=rb::Arm::none;
            for(const auto& item:rb::kArmRows)
                if(std::wcslen(item.id)==length && !_wcsnicmp(file,item.id,length)){me.slot[i]=item.arm;break;}
            me.carbine[i]=length==std::wcslen(kCarbine) && !_wcsnicmp(file,kCarbine,length);
            continue;
        }
        const int row=haveRows ? rows[static_cast<std::size_t>(i)] : -1;
        wequip::RowFacts facts;
        const bool read=row>=0 && wequip::ReadRow(row,&facts);
        me.slot[i]=read ? rb::ArmOf(facts.id) : rb::Arm::none;
        me.carbine[i]=read && !std::wcscmp(facts.id,kCarbine);
    }
}
// The weapon of slot `i` (the soldier's list in its slots' order), null when none.
const unsigned char* WeaponAt(const unsigned char* s,std::uint64_t i) noexcept {
    const auto count=At<std::uint64_t>(s,kWeaponCount);
    const auto list=At<const unsigned char* const*>(s,kWeapons);
    if(i>=count || count>kWeaponsMost || !list || !Readable(list,count*sizeof(void*)))return nullptr;
    const unsigned char* w=list[i];
    return w && Readable(w,kAmmoDamage+4) ? w : nullptr;
}
int SlotInHand(const unsigned char* s) noexcept {
    for(std::uint64_t i=0;i<3;++i){const unsigned char* w=WeaponAt(s,i);if(w && At<unsigned char>(w,kInHand))return static_cast<int>(i);}
    return -1;
}
float DamageOf(const unsigned char* w) noexcept {
    const float d=w ? At<float>(w,kAmmoDamage) : 0.0f;
    return std::isfinite(d) && d>0.0f ? d : 0.0f;
}

// ---- marks: the enemies of the player's side near a point / a line ----
struct MarkScan { rb::V3 a{},dir{}; float length=0.0f,radius=0.0f; };
void Mark(void* ctx,const void* object,const float* aim) noexcept {
    const auto* k=static_cast<const MarkScan*>(ctx);
    if(!object || !aim)return;
    const rb::V3 p{aim[0],aim[1],aim[2]};
    if(rb::SegmentDistance(p,k->a,k->dir,k->length)>k->radius)return;
    const int before=me.marks.count;
    if(me.marks.Add(reinterpret_cast<std::uintptr_t>(object)) && me.marks.count>before){me.markAt[before]=p;me.markObj[before]=object;}
}
// M3's ring: the enemies its frame's path passes (runeblade_proj_logic.h Touches), each once a throw.
struct RingScan { rb::V3 prev{},at{}; const void* cut[rb::kMarksMost]{}; rb::V3 where[rb::kMarksMost]{}; int n=0; };
void RingCut(void* ctx,const void* object,const float* aim) noexcept {
    auto* k=static_cast<RingScan*>(ctx);
    if(!object || !aim || k->n>=rb::kMarksMost)return;
    const rb::V3 p{aim[0],aim[1],aim[2]};
    if(!rb::proj::Touches(k->prev,k->at,p,rb::kRingRadius))return;
    if(!me.ringMarks.Add(reinterpret_cast<std::uintptr_t>(object)))return;
    k->cut[k->n]=object;k->where[k->n]=p;++k->n;
}
struct Seek { rb::V3 from{}; const void* best[rb::kArraysMost]{}; rb::V3 at[rb::kArraysMost]{}; float d[rb::kArraysMost]{}; int n=0; };
void SeekNear(void* ctx,const void* object,const float* aim) noexcept {
    auto* k=static_cast<Seek*>(ctx);
    if(!object || !aim)return;
    const rb::V3 p{aim[0],aim[1],aim[2]};
    const float d=rb::Len(rb::Add(p,rb::Mul(k->from,-1.0f)));
    if(!(d<=rb::proj::kSeekReach))return;
    int i=k->n<rb::kArraysMost ? k->n++ : rb::kArraysMost-1;
    if(i==rb::kArraysMost-1 && k->n==rb::kArraysMost && d>=k->d[i])return;
    for(;i>0 && k->d[i-1]>d;--i){k->best[i]=k->best[i-1];k->at[i]=k->at[i-1];k->d[i]=k->d[i-1];}
    k->best[i]=object;k->at[i]=p;k->d[i]=d;
}

// The distance to the first enemy (aim point) within kShotReach of [from, from + dir*range] (range: none).
struct Along { rb::V3 from{},dir{}; float range=0.0f,best=0.0f; };
void FirstAlong(void* ctx,const void* object,const float* aim) noexcept {
    auto* k=static_cast<Along*>(ctx);
    if(!object || !aim)return;
    const float t=rb::fx::AlongHit(k->from,k->dir,k->range,{aim[0],aim[1],aim[2]},rb::fx::kShotReach);
    if(t<k->best)k->best=t;
}
float HitAlong(std::int32_t team,rb::V3 from,rb::V3 dir,float range) noexcept {
    Along k{from,dir,range,range};
    VisitEnemiesOf(team,&FirstAlong,&k);
    return k.best;
}

// ---- the unlocks ----
bool OwnRow(unsigned char* gs,const wchar_t* id) noexcept {
    const int row=wequip::FindRow(id);
    if(row<0 || static_cast<std::uint32_t>(row)>=WeaponRecordCapacity())return false;
    unsigned char* const record=WeaponRecord(gs,static_cast<std::uint32_t>(row));
    return record && Readable(record,kRecordSize,true) && ported::Own(record);
}
const wchar_t* const kFollowCarbine[]={L"ZW_RuneSaber01",L"ZW_RuneLance01",L"ZW_RuneRing01",L"ZW_RuneHammer01",L"ZW_RuneStars01"};
}  // namespace

int GrantRuneBladeArms(unsigned char* gs) noexcept {
    if(!gs)gs=image && Readable(image+kGameStatus,8) ? At<unsigned char*>(image,kGameStatus) : nullptr;
    if(!gs || !wequip::Ready())return -1;
    __try {
        int owned=0;
        // Acquire 1 rows (tools/zw_weapons.py): a new save owns them; a save older than them is given them here.
        for(const wchar_t* id:kFollowCarbine)
            if(OwnRow(gs,id)){++owned;Log("RUNEBLADE %ls owned now",id);}
        // M5: the EDF6 story's last mission cleared (any class, any difficulty: zw_unlock_logic.h's progress).
        if(GameContentId()==zwunlock::kStoryContent) {
            const unsigned char* const save=gs+packs::kModeSave;
            if(Readable(save,packs::kModeSaveSize)) {
                const auto* clear=save+packs::kClear;
                const std::size_t last=static_cast<std::size_t>(zwunlock::kStoryMissions-1);
                bool done=false;
                for(std::size_t c=0;c<packs::kClearClasses && !done;++c)done=clear[c*packs::kMaxRows+last]!=0;
                if(done && OwnRow(gs,L"ZW_RuneIai01")){++owned;Log("RUNEBLADE ZW_RuneIai01 unlocked (the EDF6 story's last mission cleared)");}
            }
        }
        return owned;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("RUNEBLADE the arms' grant faulted");return -1;}
}

namespace {
// Preserve the native CAS swings and the existing supplemental strikes.
// Steer during startup only and consume one actual HP loss from the chosen
// enemy. The native frame, network, projectiles and independent timers run on.
void DropRuneFocus() noexcept {
    closecombat::runes.Arm(nullptr,nullptr);
    me.focus={};me.focusArm=rb::Arm::none;
    me.seekFrames=me.impactFrames=me.armedFrames=0;me.buffered=false;
}
bool RuneContact(unsigned char* soldier,rb::Frame& f) noexcept {
    namespace cc=closecombat;
    if(!Cfg().runeMeleeAssist || !rb::IsMelee(f.inHand) || soldier[kDead]){DropRuneFocus();return false;}
    if(f.inHand!=me.focusArm)DropRuneFocus();
    const cc::V pos{f.pos.x,f.pos.y+1.1f,f.pos.z};
    const bool heavy=f.inHand==rb::Arm::fallstar || f.inHand==rb::Arm::afterglow;
    const bool charge=f.inHand==rb::Arm::firmament || f.inHand==rb::Arm::afterglow;
    if(me.armedFrames>0 && cc::runes.Take() && me.focus.enemy) {
        me.impactFrames=heavy ? 7 : me.m.comboStep==3 ? 6 : 4;
        me.armedFrames=me.seekFrames=0;cc::runes.Arm(nullptr,nullptr);
        cc::Impact(me.focus.at,cc::Forward(f.yaw),heavy);
        if(Cfg().debug)Log("BRAWL Rune confirmed arm=%d pause=%d",static_cast<int>(f.inHand),me.impactFrames);
    }
    if(me.impactFrames>0) {
        if(f.held && !me.m.held)me.buffered=true;
        if(!f.held)me.m.held=false;
        --me.impactFrames;
        auto* vel=reinterpret_cast<float*>(soldier+kVel);vel[0]=vel[2]=0;
        return true;
    }
    if(me.buffered){f.held=true;me.buffered=false;me.m.held=false;}
    const bool start=charge ? (!f.held && me.m.held &&
        (f.inHand==rb::Arm::firmament ? me.m.frames>=rb::kLanceMin : me.m.frames>=rb::kDialTicks*rb::kStanceTick)) :
        (f.held && !me.m.held && !f.air);
    const bool landing=!f.air && (me.m.phase==rb::Phase::dive || me.m.phase==rb::Phase::smashFall);
    if(start || landing) {
        DropRuneFocus();me.focusArm=f.inHand;
        const float range=f.inHand==rb::Arm::afterglow ? rb::kIaidoLength : f.inHand==rb::Arm::firmament ? 18.0f : 8.0f;
        me.focus=cc::Pick(soldier,pos,f.yaw,range,charge ? 7.0f : 4.0f,charge ? 0.46f : 0.9f);
        if(me.focus.enemy) {
            me.armedFrames=charge ? 22 : 28;me.seekFrames=charge || landing ? 1 : 8;
            cc::runes.Arm(soldier,me.focus.enemy.obj);
        }
        if(Cfg().debug)Log("BRAWL Rune attack arm=%d target=%d",static_cast<int>(f.inHand),!!me.focus.enemy);
    }
    if(me.armedFrames>0 && --me.armedFrames==0)DropRuneFocus();
    if(me.seekFrames>0 && objref::Alive(me.focus.enemy)) {
        --me.seekFrames;
        const auto now=cc::Pick(soldier,pos,f.yaw,45,8,1.0f,me.focus.enemy.obj);
        if(!now.enemy){me.seekFrames=0;return false;}
        me.focus.at=now.at;
        const auto delta=now.at-pos;
        const float d=std::hypot(delta.x,delta.z);
        const float correction=cc::Bound(cc::Wrap(std::atan2(delta.x,delta.z)-f.yaw),-0.16f,0.16f);
        f.yaw+=correction;
        if(!charge && !landing && !f.air && d>2.2f) {
            auto* vel=reinterpret_cast<float*>(soldier+kVel);
            const float speed=cc::Approach(d,2.2f,(me.seekFrames+1)/60.0f,20);
            vel[0]=delta.x*speed/d;vel[2]=delta.z*speed/d;
        }
    }
    return false;
}
// A lance or iaido line ends at the first piece of fixed scenery. Preserve
// point spacing instead of concentrating the whole line's damage at a wall.
void ClipStrike(rb::Strike& cut) noexcept {
    if(cut.effect!=rb::Effect::thrust && cut.effect!=rb::Effect::iaido)return;
    const auto to=rb::Add(cut.from,rb::Mul(cut.dir,cut.length));
    const float start[3]={cut.from.x,cut.from.y,cut.from.z},end[3]={to.x,to.y,to.z};
    float hit[3];const float wall=MapFixedRay(start,end,hit);
    if(wall<0 || wall>=cut.length || cut.length<=0)return;
    const int keep=1+static_cast<int>((cut.points-1)*wall/cut.length);
    cut.length=std::fmax(0.0f,wall-0.05f);
    cut.points=static_cast<std::uint16_t>(keep);
}

// ---- one frame of the local RuneBlade ----
void Drive(unsigned char* s) noexcept {
    if(s!=me.soldier || me.soldierControl!=At<const void*>(s,kSelfCtrl)){
        closecombat::runes.Arm(nullptr,nullptr);
        me=Local{};me.soldier=s;me.soldierControl=At<const void*>(s,kSelfCtrl);rb::Reset(me.m);
    }
    if(!me.granted){me.granted=true;GrantRuneBladeArms(nullptr);
        if(Cfg().debug)Log("BRAWL Rune local frame active");}
    rb::fx::Tick();
    rb::proj::Step();
    if(--me.equipIn<=0){ReadSlots();me.equipIn=kEquipEvery;}
    const int hand=SlotInHand(s);
    const unsigned char* const w=hand>=0 ? WeaponAt(s,static_cast<std::uint64_t>(hand)) : nullptr;
    rb::Frame f;
    f.inHand=hand>=0 && hand<3 ? me.slot[hand] : rb::Arm::none;
    f.ranged=me.slot[1];
    f.held=At<unsigned char>(s,kTrigger)!=0;
    f.second=w && At<unsigned char>(w,kSecondHeld)!=0;
    f.air=s[rb::kSupport]!=rb::kOnGround && At<std::int32_t>(s,kAirFrames)>0;
    if(Cfg().debug && f.inHand==rb::Arm::fallstar && f.held!=me.m.held)
        Log("BRAWL hammer held=%d air=%d support=%u frames=%d charge=%d",f.held,f.air,s[rb::kSupport],
            At<std::int32_t>(s,kAirFrames),me.m.frames);
    const float* p=reinterpret_cast<const float*>(s+kPosition);
    f.pos={p[0],p[1],p[2]};
    f.pitch=At<float>(s,kLook);f.yaw=At<float>(s,kLook+4);
    if(!std::isfinite(f.pitch) || !std::isfinite(f.yaw) || !std::isfinite(f.pos.x))return;
    f.base=DamageOf(w);
    f.rangedBase=DamageOf(WeaponAt(s,1));
    f.gauge=rb::ether::Snapshot(s);
    if(!me.announced && Cfg().debug && me.equipIn==kEquipEvery)
        Log("BRAWL Rune slots %d/%d/%d hand=%d base=%.1f",static_cast<int>(me.slot[0]),static_cast<int>(me.slot[1]),static_cast<int>(me.slot[2]),hand,f.base);
    if(!me.announced && f.inHand!=rb::Arm::none){
        me.announced=true;if(Cfg().debug)Log("BRAWL Rune ready arm=%d base=%.1f",static_cast<int>(f.inHand),f.base);
    }
    const bool frozen=RuneContact(s,f);
    rb::Out o;
    if(!frozen)o=rb::Step(me.m,f);
    else {
        o.lance=me.charge;o.fall=me.fall;o.stance=me.stance>0;o.dial=me.stance-1;o.arrays=me.arraysShown;
        // Ring travel uses the same clock on the firing machine and its peers.
        if(me.m.ring.Flying()) {
            o.ringBase=me.m.ring.base;
            const auto ring=rb::Advance(me.m.ring,f.pos);
            o.ringOut=ring.out;o.ringAt=ring.at;o.ringPrev=ring.prev;o.ringBack=ring.back;
        }
    }
    for(int i=0;i<o.strikes;++i)ClipStrike(o.strike[i]);
    if(Cfg().debug && (o.strikes || o.ringThrown || o.ringBack || o.slash || o.twin || o.drain))
        Log("BRAWL Rune arm=%d slash=%d twin=%d strikes=%d ring=%d back=%d dash=%d drain=%d",
            static_cast<int>(f.inHand),o.slash,o.twin,o.strikes,o.ringThrown,o.ringBack,o.dash,o.drain);

    for(int i=0;i<o.strikes;++i)Strike(s,o.strike[i],f.yaw);
    if(o.velocity){float* v=reinterpret_cast<float*>(s+kVel);v[0]=o.vel.x;v[1]=o.vel.y;v[2]=o.vel.z;}
    else if(me.hold>0){float* v=reinterpret_cast<float*>(s+kVel);v[0]=0.0f;v[2]=0.0f;}
    if(me.hold>0)--me.hold;
    // The moments the strikes do not carry: drawn here, told when they change.
    if(o.slash){rb::fx::Slash(s,o.slash,f.pos,f.yaw);SendCue(s,zwrb::Cue::slash,static_cast<std::uint16_t>(o.slash),f.pos,{0.0f,0.0f,1.0f},f.yaw);}
    if(o.lance!=me.charge){me.charge=o.lance;rb::fx::Charge(s,o.lance);SendCue(s,zwrb::Cue::charge,static_cast<std::uint16_t>(o.lance));}
    if(o.fall!=me.fall){me.fall=o.fall;rb::fx::Fall(s,o.fall);SendCue(s,zwrb::Cue::fall,o.fall ? 1 : 0);}
    const int stance=o.stance ? o.dial+1 : 0;
    if((stance>0)!=(me.stance>0))rb::fx::Stance(s,stance>0);
    if(stance!=me.stance){me.stance=stance;SendCue(s,zwrb::Cue::stance,static_cast<std::uint16_t>(stance));}
    if(o.spend>0.0f)crew::runeblade::EtherSpend(s,o.spend);
    if(o.drain)crew::runeblade::EtherDrain(static_cast<void*>(s));
    const std::int32_t team=At<std::int32_t>(s,kTeam);
    // M3: the twin cuts, the ring formed, thrown, flying (its cuts), back (the marks' bursts).
    if(o.twin){rb::proj::Twin(f.pos,f.yaw,o.twin);SendCue(s,zwrb::Cue::twin,static_cast<std::uint16_t>(o.twin),f.pos,{0.0f,0.0f,1.0f},f.yaw);}
    if(o.ringReady){rb::proj::RingReady(f.pos,f.yaw);SendCue(s,zwrb::Cue::ringReady,0,f.pos,{0.0f,0.0f,1.0f},f.yaw);}
    if(o.ringThrown) {
        // Throwing is a second attack after the held twin cut. Its first
        // metres can still catch the enemy in reach. A remote mark returning
        // later must never stop the player.
        if(Cfg().runeMeleeAssist) {
            DropRuneFocus();me.focusArm=f.inHand;
            me.focus=closecombat::Pick(s,{f.pos.x,f.pos.y+1.1f,f.pos.z},f.yaw,8,4,1.0f);
            if(me.focus.enemy) {
                me.armedFrames=14;
                closecombat::runes.Arm(s,me.focus.enemy.obj);
            }
        }
        for(Local::Follow& m:me.ringFollow)m.obj=WeakRef{};
        me.ringMarks.Clear();
        rb::proj::RingStart(s,rb::RingAt(o.ringFrom,f.pos,o.ringYaw,0));
        if(InSession()){zwrb::Msg m;m.kind=zwrb::Kind::ring;m.s.arm=rb::Arm::stars;m.s.from=o.ringFrom;m.yaw=o.ringYaw;if(MyRef(s,m.player))Send(m);}
    }
    if(o.ringOut) {
        // The fixed map stops it (it comes back from there, or ends there on its way back): cut only up to the wall.
        rb::V3 at=o.ringAt;
        if(RingWall(o.ringPrev,o.ringAt,&at))rb::RingStopped(me.m.ring,at);
        rb::proj::RingMove(s,at);
        RingScan k;k.prev=o.ringPrev;k.at=at;
        const int start=me.ringMarks.count;
        VisitEnemiesOf(team,&RingCut,&k);
        const int left=rb::FlightLeft(me.m.ring);
        for(int j=0;j<k.n;++j) {
            const int i=start+j;
            if(i>=rb::kMarksMost)break;
            Strike(s,RingCutStrike(k.where[j],o.ringBase),f.yaw);
            const void* enemy=k.cut[j];
            const float* ep=reinterpret_cast<const float*>(static_cast<const unsigned char*>(enemy)+kPosition);
            me.ringFollow[i].obj=ObjRef::Of(enemy);
            me.ringFollow[i].offset={k.where[j].x-ep[0],k.where[j].y-ep[1],k.where[j].z-ep[2]};
            me.ringCutAt[i]=k.where[j];
            const int frames=left+i*rb::kMarkStagger+6;
            rb::proj::RingMark(enemy,k.where[j],frames,i);
            unsigned char ref[32];
            if(InSession() && EncodeNetRef(enemy,ref) && !netref::IsPlayer(ref))
                SendCue(s,zwrb::Cue::ringMark,static_cast<std::uint16_t>(frames),{},{0.0f,0.0f,1.0f},0.0f,ref);
        }
    }
    if(o.ringBack) {
        rb::proj::RingEnd(s);
        for(int i=0;i<me.ringMarks.count;++i) {
            Local::Follow& m=me.ringFollow[i];
            rb::V3 at=me.ringCutAt[i];
            if(m.obj && objref::Exists(m.obj)) {
                const float* ep=reinterpret_cast<const float*>(m.obj.Obj()+kPosition);
                at={ep[0]+m.offset.x,ep[1]+m.offset.y,ep[2]+m.offset.z};
            }
            Strike(s,rb::MarkBurst(rb::Arm::stars,i,at,o.ringBase),f.yaw);
            m.obj=WeakRef{};
        }
        me.ringMarks.Clear();
    }
    // R3: the arrays raised (shown, told when their count changes).
    if(o.arrays!=me.arraysShown) {
        me.arraysShown=o.arrays;
        rb::proj::Arrays(s,o.arrays);
        SendCue(s,zwrb::Cue::arrays,static_cast<std::uint16_t>(o.arrays));
    }
    const rb::V3 look=rb::LookDir(f.pitch,f.yaw);
    if(o.markLine && o.strikes) {
        me.marks.Clear();
        const rb::Strike& cut=o.strike[0];
        rb::fx::Cleave(rb::Add(f.pos,{0.0f,1.5f,0.0f}),look,f.yaw,cut);
        me.hold=rb::fx::kCleaveHold;
        MarkScan k{cut.from,cut.dir,cut.length,cut.radius};
        VisitEnemiesOf(team,&Mark,&k);
        me.follows=0;
        for(int i=0;i<me.marks.count;++i) {
            const void* enemy=me.markObj[i];
            const float* ep=reinterpret_cast<const float*>(static_cast<const unsigned char*>(enemy)+kPosition);
            Local::Follow& m=me.follow[me.follows++];
            m.obj=ObjRef::Of(enemy);m.offset={me.markAt[i].x-ep[0],me.markAt[i].y-ep[1],me.markAt[i].z-ep[2]};
            rb::fx::Mark(enemy,me.markAt[i],i);
            unsigned char ref[32];
            if(InSession() && EncodeNetRef(enemy,ref) && !netref::IsPlayer(ref))
                SendCue(s,zwrb::Cue::mark,static_cast<std::uint16_t>(i),{},{0.0f,0.0f,1.0f},0.0f,ref);
        }
        me.marks.Clear();
        me.markIn=me.follows ? rb::kIaidoDelay : -1;me.markBase=f.base;
    }
    // The marks burst together where their enemies are now (one gone: none).
    if(me.markIn>0 && --me.markIn==0) {
        for(int i=0;i<me.follows;++i) {
            Local::Follow& m=me.follow[i];
            if(!m.obj || !objref::Exists(m.obj)){m.obj=WeakRef{};continue;}
            const float* ep=reinterpret_cast<const float*>(m.obj.Obj()+kPosition);
            rb::Strike b=rb::MarkBurst(rb::Arm::afterglow,i,{ep[0]+m.offset.x,ep[1]+m.offset.y,ep[2]+m.offset.z},me.markBase);
            b.delay=0;
            Strike(s,b,f.yaw);
            m.obj=WeakRef{};
        }
        me.follows=0;me.markIn=-1;
    }
    // R1's rounds: the carbine in hand, its rounds gone down.
    if(hand>=0 && hand<3 && me.carbine[hand] && w && Readable(w,kRoundsLeft+4)) {
        const int rounds=At<std::int32_t>(w,kRoundsLeft);
        if(w==me.roundsOf && rounds<me.rounds) {
            const rb::V3 from=rb::fx::Muzzle(f.pos,look);
            const float length=HitAlong(team,from,look,rb::fx::kShotRange);
            rb::fx::Shot(from,look,length);
            SendCue(s,zwrb::Cue::shot,0,from,look,length);
        }
        me.roundsOf=w;me.rounds=rounds;
    } else {me.roundsOf=nullptr;me.rounds=-1;}
    auto bolt=[&](rb::Arm arm,rb::Effect fx,rb::V3 from,rb::V3 dir,float speed,float size,int life,float damage) {
        FireBolt(s,from,dir,speed,size,life,damage,fx==rb::Effect::firefly);
        if(fx==rb::Effect::firefly)rb::fx::Firefly(from,dir,speed,life,HitAlong(team,from,dir,speed*static_cast<float>(life)));
        if(!InSession())return;
        zwrb::Msg m;m.kind=zwrb::Kind::bolt;m.s.arm=arm;m.s.effect=fx;m.s.from=from;m.s.dir=dir;m.s.length=speed;m.s.radius=size;
        m.s.damage=damage;
        if(MyRef(s,m.player))Send(m);
    };
    if(o.firefly)bolt(rb::Arm::firefly,rb::Effect::firefly,rb::Add(rb::Add(f.pos,{0.0f,1.4f,0.0f}),look),look,kFireflySpeed,kFireflySize,
                      kFireflyLife,f.rangedBase);
    if(o.salvo>0) {   // one bolt from each array, each at another of the nearest enemies (fewer: round again)
        Seek k;k.from=f.pos;
        VisitEnemiesOf(team,&SeekNear,&k);
        for(int i=0;i<o.salvo && i<rb::kArraysMost;++i) {
            const rb::V3 from=rb::Add(f.pos,rb::ArrayOffset(i,f.yaw));
            const void* target=k.n ? k.best[i%k.n] : nullptr;
            rb::proj::Fire(s,i,from,f.yaw,f.pitch,target,f.base*rb::proj::kBoltDamage);
            if(!InSession())continue;
            zwrb::Msg m;m.kind=zwrb::Kind::seek;m.s.arm=rb::Arm::septenary;m.index=static_cast<std::uint8_t>(i);
            m.s.from=from;m.yaw=f.yaw;m.pitch=f.pitch;
            unsigned char ref[32]{};
            if(target && EncodeNetRef(target,ref) && !netref::IsPlayer(ref))std::memcpy(m.target,ref,sizeof(m.target));
            if(MyRef(s,m.player))Send(m);
        }
    }
    me.q.Step([&](const rb::Hit& h){BlastAt(s,h,h.damage);rb::fx::OnHit(h);});
}
bool DriveGuarded(unsigned char* s) noexcept {
    __try { Drive(s); return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// M2, M5 and R3 emit their attacks through the plugin. Prevent the base spear,
// blade and HomingShoot templates from also firing. The stock frame 0x550C30 runs the weapon
// sets' loop 0x59ABB0 (call at 0x550C3C), which pulls a set's trigger (weapon +0x139 = 1, 0x59ADFB) only while the
// soldier's fire key +0xD70+set is down (0x59ADE9); the player's input map 0x570757 (Think, before this slot) writes the
// key afresh each frame (docs/re/npc-mobility-re.md §1). So for the local RuneBlade with a scripted arm in hand the key is hidden from
// the stock frame and put back after it: the weapon never fires (nothing to replay on a peer either), Drive still reads it.
void EnsureLocal(unsigned char* s) noexcept {
    if(s!=me.soldier || me.soldierControl!=At<const void*>(s,kSelfCtrl)){
        closecombat::runes.Arm(nullptr,nullptr);
        me=Local{};me.soldier=s;me.soldierControl=At<const void*>(s,kSelfCtrl);rb::Reset(me.m);
    }
}

unsigned char* HideScriptedTrigger(void* self,unsigned char& was) noexcept {
    const void* vt=soldier::zwVtables[1];
    if(!vt || !self || *static_cast<const void* const*>(self)!=vt)return nullptr;
    auto* s=static_cast<unsigned char*>(self);
    if(s!=PlayerHuman() || !Cfg().enabled || s[kDead] ||
       (At<std::uint32_t>(s,rb::kHumanFlags)&rb::kRiding) || At<std::int32_t>(s,rb::kAttach)!=0)return nullptr;
    const bool fresh=s!=me.soldier || me.soldierControl!=At<const void*>(s,kSelfCtrl);
    if(fresh)EnsureLocal(s);
    __try {
        if(fresh){ReadSlots();me.equipIn=kEquipEvery;}
        const int hand=SlotInHand(s);
        if(hand<0 || hand>=3)return nullptr;
        if(me.slot[hand]==rb::Arm::none && me.equipIn<kEquipEvery)ReadSlots();
        const auto arm=me.slot[hand];
        const bool airHammer=arm==rb::Arm::fallstar && (s[rb::kSupport]!=rb::kOnGround || me.m.phase==rb::Phase::smashCharge);
        if(arm!=rb::Arm::septenary && arm!=rb::Arm::firmament && arm!=rb::Arm::afterglow && !airHammer)return nullptr;
        was=s[kTrigger];
        s[kTrigger]=0;
        return s+kTrigger;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

void __fastcall FrameHook(void* self,void* a,void* b,void* c) noexcept {
    unsigned char held=0;
    unsigned char* const hidden=HideScriptedTrigger(self,held);
    reinterpret_cast<FrameFn>(nextFrame)(self,a,b,c);
    if(hidden)*hidden=held;
    const void* vt=soldier::zwVtables[1];
    if(!vt || !self || *static_cast<const void* const*>(self)!=vt)return;
    auto* s=static_cast<unsigned char*>(self);
    if(s!=PlayerHuman())return;
    if(!Cfg().enabled || s[kDead] || (At<std::uint32_t>(s,rb::kHumanFlags)&rb::kRiding) ||
       At<std::int32_t>(s,rb::kAttach)!=0) {
        if(me.soldier==s){DropRuneFocus();me=Local{};}
        return;
    }
    static bool faulted=false;
    if(!DriveGuarded(s) && !faulted){faulted=true;Log("RUNEBLADE the arms' frame faulted (the soldier's layout is not what this reads)");}
}

// ---- the channel ----
void ShowGuarded(const rb::Hit& h) noexcept { rb::fx::OnHit(h); }
// A peer's cue (runeblade_melee_net.h Cue): drawn round its player's copy.
void ShowCue(const zwrb::Msg& m,const void* soldier) noexcept {
    switch(m.cue) {
    case zwrb::Cue::charge: rb::fx::Charge(soldier,m.value);break;
    case zwrb::Cue::fall: rb::fx::Fall(soldier,m.value!=0);break;
    case zwrb::Cue::stance: rb::fx::Stance(soldier,m.value!=0);break;
    case zwrb::Cue::slash: rb::fx::Slash(soldier,m.value,m.s.from,m.s.length);break;
    case zwrb::Cue::shot: rb::fx::Shot(m.s.from,m.s.dir,m.s.length);break;
    case zwrb::Cue::twin: rb::proj::Twin(m.s.from,m.s.length,m.value);break;
    case zwrb::Cue::ringReady: rb::proj::RingReady(m.s.from,m.s.length);break;
    case zwrb::Cue::arrays: rb::proj::Arrays(soldier,m.value);break;
    case zwrb::Cue::ringMark: {
        NetResolved r{};
        if(!ResolveNetRef(m.target,NetLife::live,&r) || !r.found || !r.obj.obj)break;
        const float* p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(r.obj.obj)+kPosition);
        rb::proj::RingMark(r.obj.obj,{p[0],p[1]+1.5f,p[2]},m.value,m.value);
        break;
    }
    case zwrb::Cue::mark: {
        NetResolved r{};
        if(!ResolveNetRef(m.target,NetLife::live,&r) || !r.found || !r.obj.obj)break;
        const float* p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(r.obj.obj)+kPosition);
        rb::fx::Mark(r.obj.obj,{p[0],p[1]+1.5f,p[2]},m.value);
        break;
    }
    }
}
// A peer's ring flown round its player's copy (shown only: its cuts and bursts come as that machine's strikes).
void FlyRemoteRings() noexcept {
    for(RemoteRing& r:rings) {
        if(!r.used)continue;
        void* owner=PlayerOfSlot(r.slot);
        if(!owner){r.used=false;continue;}
        const float* p=reinterpret_cast<const float*>(static_cast<unsigned char*>(owner)+kPosition);
        const rb::RingStep k=rb::Advance(r.flight,{p[0],p[1],p[2]});
        if(k.back){rb::proj::RingEnd(owner);r.used=false;continue;}
        rb::V3 at=k.at;
        if(RingWall(k.prev,k.at,&at))rb::RingStopped(r.flight,at);
        rb::proj::RingMove(owner,at);
    }
}
void FlyRemoteRingsGuarded() noexcept {
    __try { FlyRemoteRings(); }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
}
void Update(const CommandNetworkContext&,std::uint64_t) noexcept {
    rb::fx::Tick();
    rb::proj::Step();
    FlyRemoteRingsGuarded();
    remoteQ.Step([](const rb::Hit& h){ShowGuarded(h);});
}
bool Receive(std::uint32_t,const char* puid,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    zwrb::Msg m;
    if(!zwrb::Decode(bytes,size,m))return true;
    MarkIdentities who{};
    if(!SenderIsPlayer(m.player,puid,&who) || who.slot<0 || !who.player)return true;
    switch(m.kind) {
    case zwrb::Kind::strike:
        m.s.damage=0.0f;
        if(remoteQ.Push(m.s,static_cast<std::uint32_t>(who.slot)))rb::fx::OnStrike(m.s,who.player.obj,std::atan2(-m.s.dir.z,m.s.dir.x));
        break;
    case zwrb::Kind::ring: {
        for(RemoteRing& r:rings)if(!r.used){r.used=true;r.slot=who.slot;rb::Throw(r.flight,m.s.from,m.yaw,0.0f);break;}
        const float* p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(who.player.obj)+kPosition);
        rb::proj::RingStart(who.player.obj,rb::RingAt(m.s.from,{p[0],p[1],p[2]},m.yaw,0));
        break;
    }
    case zwrb::Kind::seek: {
        const void* target=nullptr;
        NetResolved r{};
        if(!netref::IsNone(m.target) && ResolveNetRef(m.target,NetLife::live,&r) && r.found)target=r.obj.obj;
        rb::proj::Fire(const_cast<void*>(who.player.obj),m.index,m.s.from,m.yaw,m.pitch,target,0.0f);
        break;
    }
    case zwrb::Kind::bolt:
        if(m.s.effect!=rb::Effect::firefly)break;   // R3's bolts are `seek` (version 3)
        FireBolt(const_cast<void*>(who.player.obj),m.s.from,m.s.dir,m.s.length,m.s.radius,kFireflyLife,0.0f,true);
        if(m.s.effect==rb::Effect::firefly) {
            const std::int32_t team=At<std::int32_t>(who.player.obj,kTeam);
            rb::fx::Firefly(m.s.from,m.s.dir,m.s.length,kFireflyLife,HitAlong(team,m.s.from,m.s.dir,m.s.length*static_cast<float>(kFireflyLife)));
        }
        break;
    case zwrb::Kind::cue: ShowCue(m,who.player.obj);break;
    }
    return true;
}
void ResetNet() noexcept {
    DropRuneFocus();me=Local{};
    remoteQ.Clear();
    for(RemoteRing& r:rings)r.used=false;
    rb::fx::Reset();
    rb::proj::Reset();
}
}  // namespace

plugin_net::Channel RuneBladeMeleeNetChannel() noexcept {
    plugin_net::Channel c;
    c.local=true;c.name="runeblade melee";c.magic=zwrb::kMagic;c.version=zwrb::kVersion;
    c.minSize=zwrb::kWire;c.maxSize=zwrb::kWire;
    c.receive=&Receive;c.update=&Update;c.reset=&ResetNet;
    return c;
}

bool InstallRuneBladeMelee() noexcept {
    if(installed)return true;
    if(!Readable(image+kStockFrame,sizeof(kFrameHead)) || !Matches(kStockFrame,kFrameHead,sizeof(kFrameHead))) {
        Log("RUNEBLADE AssultSoldier's frame (EDF.dll+0x%zX) is not what this was written for: no RuneBlade arms",kStockFrame);
        return false;
    }
    auto** slot=reinterpret_cast<void**>(image+kSoldierVtable)+kFrameSlot;
    if(!edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&FrameHook),&nextFrame))return false;
    installed=true;
    rb::fx::Install();
    if(!edf41c::InstallQuietBlasts())Log("RUNEBLADE the quiet area hit is not in: the arms' hits do nothing");
    Log("RUNEBLADE arms in: AssultSoldier frame chained (M1-M5, R2, R3)");
    return true;
}
}  // namespace crew
