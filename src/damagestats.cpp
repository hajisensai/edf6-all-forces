// The damage statistics (damagestats.h; docs/manual 伤害统计). Every HP change the damage pipeline makes ends in one function,
// 0x547C30(obj, GameDamageInfo*) (docs/re/damage-stats-re.md §5; the only call 0x54A586): hooked at its head, it reads the
// object's HP and death byte before and after and books the difference against its source and target (damage_stats.h).
//  - The target: the object; an enemy by its SGO name (obj+0x08's resource key; the RTTI class when it has none), the
//    player's side by group (me, my vehicle, the other players, allied soldiers, allied vehicles).
//  - The source: the GDI's attacker (+0x10/+0x18 weak, its team +0x24). A weapon's round carries no weapon (§2.1), so each
//    round a weapon fires is tagged where the fire creates it (0x69799F, the one round spawn of 0x696FD0: its InitParam
//    is the weapon's +0x800 or +0x9E0) with the weapon's own display name (weapon+0x1B0, the game's language) and who fired
//    it (for a vehicle's gun: the seat holding it, so the player's seat counts as theirs). The settling of a round's hits
//    is synchronous (§1.4): its direct hits (0x543920 from 0x232702 / 0x23426F, the queue at core+0x6E0, its GDI at
//    core+0x730) and its blasts (0x542860 from 0x23250E / 0x5425D6 / 0x5427BF, the GDI in rcx) push that GDI on a
//    thread's source stack for their length; 0x547C30 under it finds the round (GDI - 0x870) and its tag, the tag
//    checked against the round's class and owner. No tag (melee, a ram, a derived round, a script's blast, an enemy's
//    attack): the attacker itself names the source (an enemy's kind is its weapon).
// 0x54A586 itself is left alone: subcarrier.cpp checks that its call still reaches 0x547C30 (DamageCallReaches).
#include "campaign_field.h"
#include "edf_layout.h"
#include "bench_view.h"
#include "close_combat.h"
#include "config.h"
#include "plugin_log.h"
#include "plugin_work_probe.h"
#include "scene.h"
#include "seats.h"
#include "playarea.h"
#include "damagestats.h"
#include "sim_lod.h"
#include "unit_stats_logic.h"
#include "objref.h"
#include "mech_worm.h"
#include "ammo_ballistics.h"
#include "jet.h"
#include "dmgnum.h"
#include "edf/host.h"
#include "edf/patch.h"
#include "edf/world_tables.h"
#include "edf/step_objects.h"
#include "hudtext.h"
#include "layout.h"
#include "memory.h"
#include "lazy_rows.h"
#include "stores.h"
#include "vehicler_logistics.h"
#include "tactical.h"
#include <cwchar>

namespace crew {
namespace {
using hudtext::Tr;
using hudtext::Tx;

// EDF.dll (TimeDateStamp 0x678CCB46, docs/re/damage-stats-re.md).
constexpr unsigned kDamage=0x547C30,kSpawn=0x1194280,kSpawnCall=0x69799F,kSettle=0x543920,kArea=0x542860;
constexpr unsigned kSettleCalls[]={0x232702,0x23426F},kAreaCalls[]={0x23250E,0x5425D6,0x5427BF};
// 0x547C30's first 14 bytes (mov rax,rsp; mov [rax+18h],rbx; push rbp/rsi/rdi/r12/r13): whole instructions, nothing
// rip-relative, so they run as they are from the trampoline.
const unsigned char kDamageHead[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55};
constexpr std::size_t kGdiAttacker=0x10,kGdiAttackerCtrl=0x18,kGdiTeam=0x24,kGdiFlags=0x60;
constexpr std::uint8_t kGdiFriendlyFire=0x20;   // GDI +0x60: the weapon hurts friends (a player's; RideAi clears it)
constexpr std::size_t kQueueGdi=0x50;                       // a round's hit queue (core+0x6E0) to its GDI (core+0x730)
constexpr std::size_t kRoundGdi=0x870;                      // a round to its GDI (core = round+0x140)
constexpr std::size_t kRoundOwner=0xAE8,kRoundOwnerCtrl=0xAF0;   // core+0x9A8 / +0x9B0
constexpr std::size_t kParamOfWeapon[]={0x800,0x9E0};       // the InitParam the fire hands the spawn, in the weapon
constexpr std::size_t kWeaponName=0x1B0;                    // const wchar_t*: the weapon's name in the game's language
// RTTI: the vtable's complete object locator at -8; its type descriptor (+0xC) and class hierarchy (+0x10) as image
// offsets; the hierarchy's base count (+8) and base array (+0xC), each base descriptor's type descriptor at +0.
constexpr std::size_t kColType=0xC,kColHierarchy=0x10,kHierBases=0x8,kHierArray=0xC,kTypeName=0x10;
constexpr std::int32_t kEnemyRelation=enemypoints::kEnemyRelation,kMostTeams=enemypoints::kMaxTeam;   // edf/world_tables.h

// --- Names ---
// The class name of `o` (".?AV<name>@@" from its vtable's locator), or nullptr.
const char* ClassOf(const void* o) noexcept {
    if(!Readable(o,8))return nullptr;
    const auto vt=At<const unsigned char*>(o,0);
    if(vt<image+8 || vt>=image+edf::kImageSize || !Readable(vt-8,8))return nullptr;
    const auto col=*reinterpret_cast<const unsigned char* const*>(vt-8);
    if(!Readable(col,kColHierarchy+4))return nullptr;
    const std::uint32_t td=At<std::uint32_t>(col,kColType);
    if(!td || td+kTypeName+4>=edf::kImageSize)return nullptr;
    return reinterpret_cast<const char*>(image+td+kTypeName);
}
// Whether `o`'s class is or derives from `rtti` (".?AV<name>@@"): its locator's hierarchy, every base.
bool DerivesFrom(const void* o,const char* rtti) noexcept {
    if(!ClassOf(o))return false;
    const auto col=*reinterpret_cast<const unsigned char* const*>(At<const unsigned char*>(o,0)-8);
    const std::uint32_t hd=At<std::uint32_t>(col,kColHierarchy);
    if(!hd || hd+kHierArray+4>=edf::kImageSize)return false;
    const std::uint32_t bases=At<std::uint32_t>(image+hd,kHierBases),array=At<std::uint32_t>(image+hd,kHierArray);
    if(bases>64 || array+bases*4>=edf::kImageSize)return false;
    for(std::uint32_t i=0;i<bases;++i) {
        const std::uint32_t bcd=At<std::uint32_t>(image+array,4*i);
        if(!bcd || bcd+4>=edf::kImageSize)continue;
        const std::uint32_t td=At<std::uint32_t>(image+bcd,0);
        if(td && td+kTypeName+64<edf::kImageSize && std::strcmp(reinterpret_cast<const char*>(image+td+kTypeName),rtti)==0)return true;
    }
    return false;
}
// `o`'s kind as the page names it: its SGO file without ".SGO" (E501_ANT_RED), else its class (GiantAnt), else "?".
void KindName(const unsigned char* o,wchar_t* out,std::size_t size) noexcept {
    std::size_t n=0;
    const wchar_t* file=WeaponFile(o,&n);   // any scene object's resource key at +0x08, not only a weapon's
    if(file && n>4 && _wcsnicmp(file+n-4,L".SGO",4)==0)n-=4;
    if(file && n) {
        const std::size_t take=n<size ? n : size-1;
        std::wmemcpy(out,file,take);out[take]=0;
        return;
    }
    const char* cls=ClassOf(o);
    if(cls && std::strncmp(cls,".?AV",4)==0)cls+=4;
    std::size_t i=0;
    for(;cls && cls[i] && !(cls[i]=='@' && cls[i+1]=='@') && i+1<size;++i)out[i]=static_cast<wchar_t>(static_cast<unsigned char>(cls[i]));
    out[i]=0;
    if(!i)swprintf_s(out,size,L"?");
}
// A weapon's name: its display name (weapon+0x1B0), else its SGO file.
void WeaponName(const unsigned char* w,wchar_t* out,std::size_t size) noexcept {
    const auto name=At<const wchar_t*>(w,kWeaponName);
    if(name && Readable(name,2*sizeof(wchar_t)) && name[0]) {
        std::size_t i=0;
        // Usually one readable span. A short name at the end of a page must still work.
        const bool full=Readable(name,(size-1)*sizeof(wchar_t));
        for(;i+1<size && (full || Readable(name+i,sizeof(wchar_t))) && name[i];++i)out[i]=name[i];
        out[i]=0;
        return;
    }
    KindName(w,out,size);
}

// --- Sides ---
// Whether team `t` is the player's enemy (the player's team as last seen; the friendly team before that). Unreadable
// relations: any team but the player's.
bool EnemyTeam(std::int32_t t) noexcept {
    const std::int32_t mine=player.at ? player.team : kTeamFriend;
    if(t==mine)return false;
    const std::int32_t* rel=edf::Relations(image,mine);
    return rel ? t>=0 && t<kMostTeams && rel[t]==kEnemyRelation : true;
}
// Whether a target of team `t` is neutral to the player (dmgstat::NeutralTeam over the player's team's relation row).
bool NeutralTeam(std::int32_t t) noexcept {
    const std::int32_t mine=player.at ? player.team : kTeamFriend;
    return t!=mine && dmgstat::NeutralTeam(t,edf::Relations(image,mine),kMostTeams);
}
bool Soldier(const unsigned char* o) noexcept { return DerivesFrom(o,".?AVSoldierBase@@"); }
// Who in vehicle `v` holds weapon `w` (the seat whose holders have it); for no weapon, anyone aboard: a player of this
// machine (the side "my vehicle"), another machine's (another player's), or nobody's (an NPC vehicle).
dmgstat::Side VehicleSide(unsigned char* v,const unsigned char* w) noexcept {
    const unsigned seats=edf::SeatCount(v);
    bool anyMine=false,anyPlayer=false;
    for(unsigned i=0;i<seats;++i) {
        const unsigned char* seat=edf::SeatAt(v,i);
        const bool mine=edf::SeatRider(image,seat)==edf::Rider::player,someone=mine || edf::AnyPlayerIn(image,seat);
        anyMine=anyMine || mine;anyPlayer=anyPlayer || someone;
        const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
        const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
        if(!w || count>16 || !Readable(holders,count*8))continue;
        for(std::uint64_t k=0;k<count;++k) {
            if(!Readable(holders[k],kHolderWeapon+8) || At<const unsigned char*>(holders[k],kHolderWeapon)!=w)continue;
            return mine ? dmgstat::Side::myVehicle : someone ? dmgstat::Side::teammate : dmgstat::Side::support;
        }
    }
    return anyMine ? dmgstat::Side::myVehicle : anyPlayer ? dmgstat::Side::teammate : dmgstat::Side::support;
}
// The friendly side `o` (an attacker or a round's owner, not an enemy) stands for, `w` the weapon it fired if known.
dmgstat::Side SideOf(unsigned char* o,const unsigned char* w) noexcept {
    if(o==PlayerHuman())return dmgstat::Side::me;
    if(VehicleClassOf(o)>=0)return VehicleSide(o,w);
    if(!Soldier(o))return dmgstat::Side::ally;
    if(edf::IsPlayer(o))return dmgstat::Side::me;      // a second local player's too: this machine's
    return edf::IsAnyPlayer(o) ? dmgstat::Side::teammate : dmgstat::Side::squad;
}
// The group the target `o` (of team `team`) is in; `name` what the page calls it.
dmgstat::Group GroupOf(unsigned char* o,std::int32_t team,wchar_t* name,std::size_t size) noexcept {
    using dmgstat::Group;
    Group g=Group::ally;
    if(EnemyTeam(team))g=Group::enemy;
    else if(o==PlayerHuman() || (Soldier(o) && edf::IsPlayer(o)))g=Group::me;
    else if(NeutralTeam(team))g=Group::neutral;   // neither the player's side nor its enemy: no friendly fire, no kill
    else if(VehicleClassOf(o)>=0)g=VehicleSide(o,nullptr)==dmgstat::Side::myVehicle ? Group::myVehicle : Group::vehicle;
    else if(Soldier(o) && edf::IsAnyPlayer(o))g=Group::teammate;
    static const Tx kName[]={Tx::statsGroupMe,Tx::statsGroupMyVehicle,Tx::statsGroupTeammate,Tx::statsGroupAlly,Tx::statsGroupVehicle,
                             Tx::statsGroupNeutral};
    if(g==Group::enemy || g==Group::vehicle)KindName(o,name,size);   // an enemy's kind, an allied vehicle's model
    else swprintf_s(name,size,L"%ls",Tr(kName[static_cast<int>(g)]));
    return g;
}

// --- The rounds' tags (the game thread's; under tagLock all the same, should a fire run elsewhere) ---
struct Tag { const unsigned char* round; const void* vtable; unsigned char* owner; const void* ownerCtrl;
             std::uint64_t seq; unitstats::Origin origin;
             wchar_t name[dmgstat::kNameLen]; const unsigned char* weapon;
             const void* drone; std::uint64_t dronePass; };
constexpr int kTags=4096;   // two ways per hash: a round lives a few seconds at most, a few hundred in flight
LazyRows<Tag,kTags> tags;   // heap from the first tagged round (plugin_image_size_guard: no image table)
std::uint64_t tagSeq=0;   // the fires so far: a pair's older tag is the one replaced
SRWLOCK tagLock=SRWLOCK_INIT;
int TagHome(const void* round) noexcept {
    const std::uint64_t h=(reinterpret_cast<std::uintptr_t>(round)>>4)*0x9E3779B97F4A7C15ull;
    return static_cast<int>(h>>52)&(kTags-2);   // an even slot: its pair is it and the next
}
const unsigned char* WeaponOfParam(const unsigned char* param) noexcept {
    for(const std::size_t at:kParamOfWeapon) {
        const unsigned char* w=param-at;
        const char* cls=ClassOf(w);
        if(cls && std::strncmp(cls,".?AVWeapon",10)==0)return w;
    }
    return nullptr;
}
dmgstat::Side SourceSide(int team,unsigned char* attacker,const unsigned char* weapon) noexcept {
    if(team==5 || NeutralTeam(team))return dmgstat::Side::world;
    if(EnemyTeam(team))return dmgstat::Side::enemy;
    return attacker ? SideOf(attacker,weapon) : dmgstat::Side::ally;
}
void TagRound(unsigned char* round,const unsigned char* w) noexcept {
    if(!w || !Readable(round,kRoundOwnerCtrl+8))return;
    Tag t{round,At<const void*>(round,0),At<unsigned char*>(round,kRoundOwner),At<const void*>(round,kRoundOwnerCtrl),
          0,{dmgstat::Side::world,-1},{},w,nullptr,0};
    if(Cfg().debug)t.dronePass=M101PassOfGun(w,&t.drone);
    if(objref::Exists({t.owner,t.ownerCtrl}) && stepobj::Reads(t.owner,kTeam+4)) {
        t.origin.team=At<int>(t.owner,kTeam);
        if(unitstats::ValidTeam(t.origin.team,unitstats::TeamCount()))t.origin.side=SourceSide(t.origin.team,t.owner,w);
    }
    if(Cfg().debug && (Cfg().perfCombat || (Cfg().perfProbe && Cfg().perfHud))) {
        auto& events=perfprobe::work::combat;
        switch(t.origin.side) {
        case dmgstat::Side::me:
        case dmgstat::Side::myVehicle:events.player.fetch_add(1,std::memory_order_relaxed);break;
        case dmgstat::Side::squad:events.squad.fetch_add(1,std::memory_order_relaxed);break;
        case dmgstat::Side::support:events.support.fetch_add(1,std::memory_order_relaxed);break;
        case dmgstat::Side::enemy:events.enemy.fetch_add(1,std::memory_order_relaxed);break;
        default:break;
        }
    }
    WeaponName(w,t.name,dmgstat::kNameLen);
    if(!tags.Allocate("DAMAGE round tags"))return;
    AcquireSRWLockExclusive(&tagLock);
    t.seq=++tagSeq;
    const int home=TagHome(round);
    Tag* slot=&tags[home];
    if(tags[home+1].round==round || (tags[home].round!=round && (!tags[home+1].round ||
       (tags[home].round && tags[home+1].seq<tags[home].seq))))slot=&tags[home+1];
    *slot=t;
    ReleaseSRWLockExclusive(&tagLock);
}
// The tag of the round whose GDI is `gdi`, checked against the round as it is now (its class and owner: the round is
// alive while its hits settle) and, with one, the hit's attacker (a dead shooter's round still names its weapon). A tag
// left by another round at the same address (one never tagged: a derived round) is cleared.
bool TagOf(const unsigned char* gdi,const void* attacker,Tag* out) noexcept {
    const unsigned char* round=gdi-kRoundGdi;
    if(!tags.Allocated() || !Readable(round,kRoundOwnerCtrl+8))return false;   // no round tagged yet
    const void* const vtable=At<const void*>(round,0);
    const void* const owner=At<const void*>(round,kRoundOwner);
    const void* const ownerCtrl=At<const void*>(round,kRoundOwnerCtrl);
    bool found=false;
    AcquireSRWLockExclusive(&tagLock);
    const int home=TagHome(round);
    for(int i=home;i<home+2 && !found;++i) {
        Tag& t=tags[i];
        if(t.round!=round)continue;
        found=t.vtable==vtable && t.owner==owner && t.ownerCtrl==ownerCtrl
              && (!attacker || t.owner==attacker);
        if(found)*out=t;
        else t=Tag{};
    }
    ReleaseSRWLockExclusive(&tagLock);
    return found;
}

// --- The settling's source stack (per thread; nested: a kill's blast settles inside the hit that made it) ---
thread_local const unsigned char* sourceStack[8];
thread_local int sourceDepth=0;
struct Settling {
    explicit Settling(const unsigned char* gdi) noexcept { if(sourceDepth<8)sourceStack[sourceDepth]=gdi;++sourceDepth; }
    ~Settling() { --sourceDepth; }
};
const unsigned char* Source() noexcept { return sourceDepth>0 && sourceDepth<=8 ? sourceStack[sourceDepth-1] : nullptr; }

// --- The book and the page (under lock: the game thread books and clicks, the draw thread reads and lays out) ---
SRWLOCK lock=SRWLOCK_INIT;
dmgstat::Book book;
dmgstat::View view;
ULONGLONG missionAt=0;
constexpr int kTargets=200;
float uiRect[kTargets*4];
int uiCode[kTargets],uiCount=0,uiRows=0,uiVisible=1;
// How the hits were named (under lock): by a round's tag, by a friendly attacker (no tag), by an enemy; the last summary.
std::uint32_t namedByTag=0,namedByAttacker=0,namedByEnemy=0,namedByWorld=0;
int friendlyFireSaid=0;   // a mission's friendly-fire lines (debug)
ULONGLONG summaryAt=0;

// One log line of the book (under lock): its tables, the totals, the three weapons that dealt the most, how hits were named.
void Summary(const char* why) noexcept {
    float dealt=0.0f,ff=0.0f,healed=0.0f,taken=0.0f;
    for(int s=0;s<dmgstat::kSides;++s){dealt+=book.dealt[s];ff+=book.friendlyFire[s];healed+=book.healGiven[s];}
    for(const float d:book.taken)taken+=d;
    int top[3]={-1,-1,-1};
    for(int s=0;s<book.sources;++s) {
        if(!dmgstat::Friendly(book.source[s].side))continue;
        for(int k=0;k<3;++k) {
            if(top[k]>=0 && book.source[top[k]].damage>=book.source[s].damage)continue;
            for(int m=2;m>k;--m)top[m]=top[m-1];
            top[k]=s;break;
        }
    }
    char names[3][3*dmgstat::kNameLen]{};
    for(int k=0;k<3;++k)
        if(top[k]>=0)WideCharToMultiByte(CP_UTF8,0,book.source[top[k]].name.text,-1,names[k],sizeof(names[k]),nullptr,nullptr);
    Log("DAMAGESTATS %s: %d sources, %d targets; dealt %.0f, friendly fire %.0f, taken %.0f, healed %.0f; top [%s] %.0f, [%s] %.0f, "
        "[%s] %.0f; named by tag %u, by attacker %u, enemy %u, world %u",why,book.sources,book.targets,dealt,ff,taken,healed,names[0],
        top[0]>=0 ? book.source[top[0]].damage : 0.0f,names[1],top[1]>=0 ? book.source[top[1]].damage : 0.0f,names[2],
        top[2]>=0 ? book.source[top[2]].damage : 0.0f,namedByTag,namedByAttacker,namedByEnemy,namedByWorld);
}

// Snapshot ownership before stock can release the shooter or change the victim's team.
// Nested damage has its own stack frame.
struct HealthSnapshot { float hp; bool dead; bool ok; };
struct HitInfo {
    float hp;
    bool dead;
    std::int32_t team,objTeam;
    unsigned char* attacker;
    const void* ctrl;
};
bool ReadSource(const unsigned char* obj,const unsigned char* gdi,HitInfo& a) noexcept {
    __try {
        // The damaged object is the game's own scene object (stepobj: no page query); the damage info is not one.
        if(!stepobj::Reads(obj,kTeam+4) || !Readable(gdi,kGdiTeam+4))return false;
        a.team=At<std::int32_t>(gdi,kGdiTeam);
        a.objTeam=At<std::int32_t>(obj,kTeam);
        a.ctrl=At<const void*>(gdi,kGdiAttackerCtrl);
        const auto attacker=At<unsigned char*>(gdi,kGdiAttacker);
        a.attacker=objref::Exists({attacker,a.ctrl}) ? attacker : nullptr;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
const Tag* HitTag(const HitInfo& a,Tag& tag) noexcept {
    __try {
        const unsigned char* settling=Source();
        return settling && TagOf(settling,a.attacker,&tag) ? &tag : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void Record(unsigned char* obj,const unsigned char* gdi,const HealthSnapshot& b,const HitInfo& a,float change,const Tag* tag,
            dmgstat::Side side) noexcept {
    __try {
        unsigned char* const attacker=a.attacker;
        const std::int32_t team=a.team,objTeam=a.objTeam;
        wchar_t source[dmgstat::kNameLen],target[dmgstat::kNameLen];
        int named=0;   // 0 tag, 1 a friendly attacker, 2 an enemy, 3 the world
        if(tag){
            wcscpy_s(source,tag->name);
            if(tag->dronePass && change>0 && !b.dead && EnemyTeam(objTeam))
                Log("JET v=%p M101 gun hit passStart=%llu target=%p before=%.1f after=%.1f attacker=%p",
                    tag->drone,static_cast<unsigned long long>(tag->dronePass),obj,b.hp,a.hp,attacker);
        }
        else if(side==dmgstat::Side::world) {
            named=3;
            swprintf_s(source,L"%ls",Tr(Tx::statsSideWorld));
        }
        else if(side==dmgstat::Side::enemy) {
            named=2;
            if(attacker)KindName(attacker,source,_countof(source));
            else swprintf_s(source,L"%ls",Tr(Tx::statsUnknownEnemy));
        } else {
            named=1;
            // No weapon to name: a vehicle by its model (a ram, a beam), anything else as unidentified.
            if(attacker && VehicleClassOf(attacker)>=0)KindName(attacker,source,_countof(source));
            else swprintf_s(source,L"%ls",Tr(Tx::statsUnknownWeapon));
        }
        const dmgstat::Group group=GroupOf(obj,objTeam,target,_countof(target));
        // Bites, webs and other non-weapon attacks need not have a tagged round.
        if(Cfg().debug && (Cfg().perfCombat || (Cfg().perfProbe && Cfg().perfHud)) && !b.dead && change>0.0f && side==dmgstat::Side::enemy &&
           group!=dmgstat::Group::enemy && group!=dmgstat::Group::neutral) {
            // A tagged projectile names its weapon, not the enemy. Only identify
            // the live owner verified by TagOf. The ordinary damage page keeps
            // the weapon name and anonymous blasts stay unattributed.
            wchar_t owner[dmgstat::kNameLen]{};
            const wchar_t* kind=nullptr;
            if(Cfg().perfCombat && attacker) {
                if(named==2)kind=source;
                else if(tag && tag->owner==attacker) {
                    __try { KindName(attacker,owner,_countof(owner));kind=owner; }
                    __except(EXCEPTION_EXECUTE_HANDLER) {}
                }
            }
            perfprobe::work::combat.Hit(kind);
        }
        const dmgstat::Hit h{side,source,group,target,change>0.0f ? change : -change,change<0.0f,!b.dead && a.dead,
                             static_cast<std::uint32_t>(GameMs()-missionAt)};
        AcquireSRWLockExclusive(&lock);
        const std::uint32_t span=book.time.spanMs;
        dmgstat::Add(book,h,Tr(Tx::statsOther));
        for(std::uint32_t s=span;s<book.time.spanMs;s*=2)dmgstat::FollowSpan(view,1);
        ++(named==0 ? namedByTag : named==1 ? namedByAttacker : named==2 ? namedByEnemy : namedByWorld);
        const ULONGLONG now=GetTickCount64();
        if(Cfg().debug && now-summaryAt>=10000){summaryAt=now;Summary("so far");}
        const bool sayFriendlyFire=Cfg().debug && change>0.0f && dmgstat::Friendly(side) && dmgstat::Friendly(group) &&
                                   friendlyFireSaid<16;
        if(sayFriendlyFire)++friendlyFireSaid;
        ReleaseSRWLockExclusive(&lock);
        // A friendly-fire hit, what the game made of it: its own friend test and the weapon's friendly-fire bit, so a
        // booked friendly fire is told from a mis-sorted target (a neutral team, none) by the log alone.
        if(sayFriendlyFire) {
            const std::int32_t* row=edf::Relations(image,team);
            char from[3*dmgstat::kNameLen]{},on[3*dmgstat::kNameLen]{};
            WideCharToMultiByte(CP_UTF8,0,source,-1,from,sizeof(from),nullptr,nullptr);
            WideCharToMultiByte(CP_UTF8,0,target,-1,on,sizeof(on),nullptr,nullptr);
            Log("DAMAGESTATS friendly fire %.0f: [%s] (side %d, team %d) on [%s] (group %d, team %d): the game's relation %d, "
                "friend %d, weapon hurts friends %d, target +0x380 0x100000 %d",change,from,static_cast<int>(side),team,on,
                static_cast<int>(group),objTeam,row && objTeam>=0 && objTeam<kMostTeams ? row[objTeam] : -1,
                dmgstat::GameFriendlyFire(team,objTeam,row,kMostTeams) ? 1 : 0,
                Readable(gdi,kGdiFlags+1) && (gdi[kGdiFlags]&kGdiFriendlyFire) ? 1 : 0,
                Readable(obj,0x384) && (At<std::uint32_t>(obj,0x380)&0x100000u) ? 1 : 0);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

bool On() noexcept { return Cfg().enabled && Cfg().damageStats; }

// A kill this machine settled (the hit took a live target to dead: only the victim's authority writes its HP, so one
// machine a kill), for the Vehicler's logistics points (vehicler_logistics.h VehiclerKill): the shooter the round's tag
// names (its owner, the weapon that fired it), else the hit's attacker. Nothing booked here: the points are its.
void NoteKill(unsigned char* obj,const HitInfo& a,const Tag* tag) noexcept {
    __try {
        unsigned char* shooter=a.attacker;
        if(!shooter && tag && objref::Exists({tag->owner,tag->ownerCtrl}))shooter=tag->owner;
        campaign::FieldHit(obj,shooter,EnemyTeam(a.objTeam) && !WeakPartObject(obj));
        if(VehiclerLogisticsWanted())VehiclerKill(obj,shooter,tag ? tag->weapon : nullptr,EnemyTeam(a.objTeam),WeakPartObject(obj));
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

// --- The hooks ---
using DamageFn=std::uintptr_t(__fastcall*)(unsigned char*,unsigned char*,std::uintptr_t,std::uintptr_t);
using SpawnFn=unsigned char*(__fastcall*)(void*,void*,void*,unsigned char*);
using SettleFn=std::uintptr_t(__fastcall*)(unsigned char*,void*,void*,std::uintptr_t);
using AreaFn=void*(__fastcall*)(unsigned char*,void*,void*,float,std::uint32_t,void*,void*);
DamageFn damageNext=nullptr;
SpawnFn spawnNext=nullptr;
SettleFn settleNext=nullptr;
AreaFn areaNext=nullptr;

HealthSnapshot Read(const unsigned char* obj) noexcept {
    __try {
        if(stepobj::Reads(obj,kHp+4))return HealthSnapshot{At<float>(obj,kHp),obj[kDead]!=0,true};
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return HealthSnapshot{0.0f,false,false};
}
// Only the stock attacker's relation row can identify a friendly miss.
// Enemy splash hitting other enemies is common in large battles.
void NoteWasted(const unsigned char* obj,const HitInfo& a,const HealthSnapshot& b) noexcept {
    if(b.dead || !a.attacker || !std::isfinite(a.hp))return;
    const bool hurt=a.hp<b.hp;
    std::uint32_t flags=0;
    __try {
        const auto* row=hurt ? nullptr : edf::Relations(image,a.team);
        if(dmgstat::StockSkipsFriend(a.team,a.objTeam,row,kMostTeams,hurt))return;
        if(!hurt && stepobj::Reads(obj,kObjectFlags+sizeof(flags)))flags=At<std::uint32_t>(obj,kObjectFlags);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        // The relation or flags were unreadable. Keep the original feedback.
    }
    WastedFireHit(a.attacker,obj,hurt,a.team,a.objTeam,flags);
}
// A hit with HP taken, for the tactical layer (the attacker alive):
//  - an enemy's on this side (the attacker of a team hostile to the player's, the target not): the attacker ledger
//    (tactical.h NoteHit; its kind its resource key, +0x08, KindName's), and on a player of any machine the guard's
//    ledger too (NotePlayerHit);
//  - this side's on an enemy: the shooter's output (NoteDealt; the attacker is the soldier for its own weapons, the
//    vehicle for a vehicle's, whichever seat fired: the fire board's rate, tactical_team.h OutputRate).
void NoteTactical(const unsigned char* obj,const HitInfo& a,const HealthSnapshot& b) noexcept {
    __try {
        const float hp=a.hp;
        if(b.dead || !std::isfinite(hp) || !(hp<b.hp))return;
        const auto attacker=a.attacker;
        if(!attacker || !Readable(attacker,0x10))return;
        const bool byEnemy=EnemyTeam(a.team),onEnemy=EnemyTeam(a.objTeam);
        if(byEnemy==onEnemy)return;
        const std::uint64_t now=GameMs();
        if(byEnemy) {
            tactical::NoteHit(attacker,At<const void*>(attacker,0x08),b.hp-hp,now);
            if(edf::IsAnyPlayer(obj))tactical::NotePlayerHit(attacker,b.hp-hp,now);
        } else {
            tactical::NoteDealt(attacker,b.hp-hp,now);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
}  // namespace
float TargetHp(const void* o) noexcept {
    const float hp=o ? At<float>(o,kHp) : 0.0f;
    return std::isfinite(hp) && hp>0.0f ? hp : 0.0f;
}
// The stock's spawner classes (0x5E1960's dynamic casts, docs/re/ground-ai-re.md): the motherships that drop the swarm,
// the nests and hills, the generators, the teleportation ships' anchors, the egg sacs. A cache by vtable (game thread:
// npcai.cpp Gather is its only asker), the class's hierarchy walked once.
bool KeyTarget(const void* o) noexcept {
    static constexpr const char* kKeyClasses[]={".?AVUfoCarrier@@",".?AVAntHill@@",".?AVBigNest@@",".?AVGeneratorPoll@@",
                                                ".?AVEDF6_TimeShip_Anchor@@",".?AVEDF6_SpiderEggSac@@"};
    struct Known { const void* vtable;bool key; };
    static Known known[128];
    static int knowns=0;
    __try {
        if(!o || !stepobj::Reads(o,8))return false;   // Gather's enemies: scene objects (stepobj)
        const void* vt=At<const void*>(o,0);
        for(int i=0;i<knowns;++i)if(known[i].vtable==vt)return known[i].key;
        bool key=false;
        for(const char* c:kKeyClasses)if(DerivesFrom(o,c)){key=true;break;}
        if(knowns<static_cast<int>(sizeof(known)/sizeof(known[0])))known[knowns++]=Known{vt,key};
        return key;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
namespace {
std::uintptr_t CampaignDamage(unsigned char* obj,unsigned char* gdi,std::uintptr_t r8,std::uintptr_t r9) noexcept {
    constexpr std::size_t amount=0x50; // GameDamageInfo damage, as in ammo_ballistics.cpp
    if(!campaign::FieldActive() || !Readable(gdi,amount+4,true))return damageNext(obj,gdi,r8,r9);
    const auto* owner=At<const void*>(gdi,kGdiAttacker);
    const auto* ctrl=At<const void*>(gdi,kGdiAttackerCtrl);
    const float prior=At<float>(gdi,amount);
    if(!owner || !ctrl || !(prior>0) || !objref::Exists({owner,ctrl}))return damageNext(obj,gdi,r8,r9);
    const float factor=campaign::Firepower(owner);
    if(factor==1.f)return damageNext(obj,gdi,r8,r9);
    std::uintptr_t result=0;
    __try {
        Put<float>(gdi,amount,prior*factor);
        result=damageNext(obj,gdi,r8,r9);
    } __finally {Put<float>(gdi,amount,prior);}
    return result;
}
std::uintptr_t __fastcall DamageHook(unsigned char* obj,unsigned char* gdi,std::uintptr_t r8,std::uintptr_t r9) noexcept {
    if(BenchViewHolds(obj))return 0;
    const auto& cfg=Cfg();
    const bool on=cfg.enabled && cfg.damageStats;
    const bool timed=cfg.debug && cfg.perfProbe && perfprobe::work::gameThread;
    const LONGLONG begin=timed ? perfprobe::work::Now() : 0;
    const HealthSnapshot b=Read(obj);
    // A lethal call can invalidate the enemy's lock points before it returns.
    HitInfo a{};
    const bool stats=unitstats::active && !b.dead;
    const bool observe=b.ok && (!b.dead || on) && (!stats || ReadSource(obj,gdi,a));
    const auto target=observe && stats ? unitstats::BeforeHit(obj) : unitstats::Target{};
    Tag tag;
    const Tag* source=nullptr;
    const auto resolve=[&]() noexcept {
        source=HitTag(a,tag);
        const int teams=unitstats::TeamCount();
        const auto origin=unitstats::ResolveOrigin(source ? &source->origin : nullptr,a.team,teams,
            [&]() noexcept {return a.attacker && stepobj::Reads(a.attacker,kTeam+4) ? At<int>(a.attacker,kTeam) : -1;},
            [&](int team) noexcept {return SourceSide(team,a.attacker,nullptr);});
        // A round owns its damage, but stock tests friendly fire with the GDI team.
        const int team=unitstats::ValidTeam(a.team,teams) ? a.team : origin.team;
        const void* identity=a.attacker;
        if(!identity && source && source->owner==obj && source->ownerCtrl==ObjRef::Of(obj).ctrl)identity=obj;
        return unitstats::AttackOf({origin.side,team},identity,a.objTeam,stats ? edf::Relations(image,team) : nullptr,teams);
    };
    // Without the experiment, keep the book's tag and name lookups off the blocked-hit path.
    auto attack=observe && stats ? resolve() : unitstats::Attack{};
    const LONGLONG pre=timed ? perfprobe::work::Now()-begin : 0;
    const std::uintptr_t r=CampaignDamage(obj,gdi,r8,r9);
    // Exclude the native handler, including any nested damage and the number hook.
    const LONGLONG post=timed ? perfprobe::work::Now() : 0;
    const HealthSnapshot after=observe ? Read(obj) : HealthSnapshot{};
    if(after.ok && (stats || ReadSource(obj,gdi,a))) {
        a.hp=after.hp;a.dead=after.dead;
        if(stats && a.attacker && !objref::Exists({a.attacker,a.ctrl}))a.attacker=nullptr;
        const float change=b.hp-a.hp;
        if(stats && std::isfinite(change) && change>0.0f)
            unitstats::Hit(obj,target,attack,change,a.hp,a.dead);
        const bool bookHit=on && std::isfinite(change) && change!=0.0f;
        const bool credit=!b.dead && a.dead && (VehiclerLogisticsWanted() || campaign::FieldActive());
        if(!stats && (bookHit || credit))attack=resolve();
        if(bookHit)Record(obj,gdi,b,a,change,source,attack.side);
        if(credit)NoteKill(obj,a,source);
        if(!b.dead && change>0 && a.attacker) {
            // Ram charges are area damage and must not freeze the opposite fist.
            if(a.attacker==closecombat::fists.source.load() && Readable(gdi,0x5C) && At<float>(gdi,0x58)<=0.0f)
                closecombat::fists.Hit(a.attacker,obj);
            closecombat::runes.Hit(a.attacker,obj);
        }
        if(!b.dead && change>0.0f)simlod::NoteDamage(a.attacker,obj);
        NoteWasted(obj,a,b);
        if(Cfg().enabled)NoteTactical(obj,a,b);
    }
    if(timed)perfprobe::work::damageObservers.Add(pre+(perfprobe::work::Now()-post));
    return r;
}
unsigned char* __fastcall SpawnHook(void* mgr,void* matrix,void* factory,unsigned char* param) noexcept {
    unsigned char* const round=spawnNext(mgr,matrix,factory,param);
    if(round && Cfg().perfProbe && Readable(round,kRoundOwnerCtrl+8))
        simlod::NoteRound(At<const void*>(round,kRoundOwner),At<const void*>(round,kRoundOwnerCtrl));
    if(round && worm::Active())worm::Shot(round);
    const bool ammoOn=AmmoBallisticsActive();
    if(round && param && (On() || Cfg().unitStats || VehiclerLogisticsWanted() || ammoOn)) {
        const unsigned char* weapon=nullptr;
        __try {
            const auto* source=WeaponOfParam(param);
            TagRound(round,source);
            if(ammoOn)weapon=source;
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        if(weapon)AmmoOnSpawn(round,weapon);
    }
    return round;
}
std::uintptr_t __fastcall SettleHook(unsigned char* queue,void* flag,void* hitSet,std::uintptr_t r9) noexcept {
    const Settling s(queue+kQueueGdi);
    const std::uintptr_t r=settleNext(queue,flag,hitSet,r9);
    if(queue && AmmoBallisticsActive())AmmoAfterSettle(queue-0x6E0);
    return r;
}
void* __fastcall AreaHook(unsigned char* gdi,void* flag,void* hitSet,float radius,std::uint32_t frame,void* ignore,void* list) noexcept {
    const Settling s(gdi);
    return areaNext(gdi,flag,hitSet,radius,frame,ignore,list);
}

// 0x547C30's head: a 14-byte absolute jump to the hook; its bytes and a jump back in the trampoline (heli.cpp's way).
bool HookDamage() noexcept {
    if(!Matches(kDamage,kDamageHead,sizeof(kDamageHead)))return false;
    unsigned char trampoline[sizeof(kDamageHead)+14];
    std::memcpy(trampoline,kDamageHead,sizeof(kDamageHead));
    const unsigned char jump[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(trampoline+sizeof(kDamageHead),jump,6);
    const auto back=reinterpret_cast<std::uintptr_t>(image+kDamage+sizeof(kDamageHead));
    std::memcpy(trampoline+sizeof(kDamageHead)+6,&back,8);
    void* const code=edf::AllocateNearCode(image+kDamage,trampoline,sizeof(trampoline));
    if(!code)return false;
    unsigned char patch[sizeof(kDamageHead)];
    std::memcpy(patch,jump,6);
    const auto hook=reinterpret_cast<std::uintptr_t>(&DamageHook);
    std::memcpy(patch+6,&hook,8);
    damageNext=reinterpret_cast<DamageFn>(code);
    if(edf::PatchCode(image+kDamage,kDamageHead,patch,sizeof(patch)))return true;
    damageNext=nullptr;VirtualFree(code,0,MEM_RELEASE);
    return false;
}
// The call at `site` (to `target`) through `hook`; `next` the stock target. Counts the sites done.
template<class Fn> int Redirect(unsigned site,unsigned target,void* hook,Fn* next) noexcept {
    bool changed=false;
    *next=reinterpret_cast<Fn>(image+target);
    return RedirectCall(image+site,image+target,hook,changed) ? 1 : 0;
}
}  // namespace

dmgstat::Side AttackerSide(unsigned char* attacker) noexcept {
    if(!attacker || !Readable(attacker,kTeam+4))return dmgstat::Side::world;
    if(EnemyTeam(At<std::int32_t>(attacker,kTeam)))return dmgstat::Side::enemy;
    return SideOf(attacker,nullptr);
}

const void* RoundWeapon(const unsigned char* roundGdi) noexcept {
    Tag t;
    return roundGdi && TagOf(roundGdi,nullptr,&t) ? t.weapon : nullptr;
}

bool WeakPartObject(const unsigned char* victim) noexcept {
    // Repeated hits on the same class need no further RTTI walk. Only ClassOf's
    // successful stock-image lookups qualify, never object addresses or clones.
    struct Last { const void* vtable; bool weak; };
    static thread_local Last last{};
    if(!Readable(victim,sizeof(void*)))return false;
    const auto vt=At<const void*>(victim,0);
    if(vt && vt==last.vtable)return last.weak;
    const char* cls=ClassOf(victim);
    if(!cls)return false;
    last=Last{vt,dmgnum::WeakPartClass(cls)};
    return last.weak;
}

bool InstallDamageStats() noexcept {
    __try {
        if(!HookDamage()){Log("HOOK damageStats: 0x547C30's head is not the stock one: the statistics are off");return false;}
        const int spawn=Redirect(kSpawnCall,kSpawn,reinterpret_cast<void*>(&SpawnHook),&spawnNext);
        int settle=0,area=0;
        for(const unsigned site:kSettleCalls)settle+=Redirect(site,kSettle,reinterpret_cast<void*>(&SettleHook),&settleNext);
        for(const unsigned site:kAreaCalls)area+=Redirect(site,kArea,reinterpret_cast<void*>(&AreaHook),&areaNext);
        Log("HOOK damageStats damage=1 roundTags=%d settle=%d/2 blast=%d/3 (no tag: a hit is named by its attacker)",spawn,settle,area);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void ResetDamageStats() noexcept {
    perfprobe::work::combat.Clear();
    LogDamageNumbers();
    AcquireSRWLockExclusive(&tagLock);
    for(auto& t:tags)t=Tag{};
    ReleaseSRWLockExclusive(&tagLock);
    AcquireSRWLockExclusive(&lock);
    if(book.sources || book.targets)Summary("the mission before");
    namedByTag=namedByAttacker=namedByEnemy=namedByWorld=0;
    friendlyFireSaid=0;
    const std::uint32_t serial=book.serial;
    dmgstat::Clear(book);
    book.serial=serial+1;   // never back to a number the draw's copy may hold: the new book is copied
    view.open=false;view.pick=-1;view.scroll=0;   // the tab and the scope stay as the player left them
    missionAt=GameMs();
    uiCount=0;
    ReleaseSRWLockExclusive(&lock);
}

bool DamageStatsRead(dmgstat::Book* out,bool* fresh,dmgstat::View* v,std::uint32_t* missionMs) noexcept {
    if(!On())return false;
    AcquireSRWLockShared(&lock);
    *fresh=view.open && out->serial!=book.serial;   // the map alone (its STATS tab) needs no book
    if(*fresh)std::memcpy(out,&book,sizeof(book));
    *v=view;
    *missionMs=static_cast<std::uint32_t>(GameMs()-missionAt);
    ReleaseSRWLockShared(&lock);
    return true;
}

void DamageStatsUi(const float* rects,const int* codes,int n,int rows,int visible) noexcept {
    n=rects && codes ? (n<0 ? 0 : n>kTargets ? kTargets : n) : 0;
    AcquireSRWLockExclusive(&lock);
    std::memcpy(uiRect,rects ? rects : uiRect,sizeof(float)*4*static_cast<std::size_t>(n));
    std::memcpy(uiCode,codes ? codes : uiCode,sizeof(int)*static_cast<std::size_t>(n));
    uiCount=n;uiRows=rows;uiVisible=visible>0 ? visible : 1;
    ReleaseSRWLockExclusive(&lock);
}

int DamageStatsUiAt(float x,float y) noexcept {
    if(!On())return 0;
    int code=0;
    AcquireSRWLockShared(&lock);
    for(int i=uiCount-1;i>=0 && !code;--i) {   // the last drawn on top
        const float* r=uiRect+4*i;
        if(x>=r[0] && x<r[2] && y>=r[1] && y<r[3])code=uiCode[i];
    }
    ReleaseSRWLockShared(&lock);
    return code;
}

bool DamageStatsTab(float* rect) noexcept {
    if(!On() || DamageStatsShown())return false;
    AcquireSRWLockShared(&lock);
    const bool drawn=uiCount>0;
    if(drawn)std::memcpy(rect,uiRect,sizeof(float)*4);
    ReleaseSRWLockShared(&lock);
    return drawn;
}

void DamageStatsClick(int code) noexcept {
    AcquireSRWLockExclusive(&lock);
    dmgstat::Click(view,code,uiRows,uiVisible);
    ReleaseSRWLockExclusive(&lock);
}

bool DamageStatsShown() noexcept {
    if(!On())return false;
    AcquireSRWLockShared(&lock);
    const bool shown=view.open;
    ReleaseSRWLockShared(&lock);
    return shown;
}

void DamageStatsWheel(int notches) noexcept {
    AcquireSRWLockExclusive(&lock);
    dmgstat::Scroll(view,notches,uiRows,uiVisible);
    ReleaseSRWLockExclusive(&lock);
}

void DamageStatsPad(int tabStep,bool flipScope) noexcept {
    AcquireSRWLockExclusive(&lock);
    if(tabStep)dmgstat::StepTab(view,tabStep);
    if(flipScope)dmgstat::FlipScope(view);
    ReleaseSRWLockExclusive(&lock);
}

void DamageStatsShow(bool shown) noexcept {
    AcquireSRWLockExclusive(&lock);
    if(shown && !view.open)Summary("page opened");
    view.open=shown;
    if(!shown)uiCount=0;
    ReleaseSRWLockExclusive(&lock);
}
}  // namespace crew
