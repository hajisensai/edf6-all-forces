// The tactical target's state on this machine (src/tactical_target.h is its pure logic): the attacker ledger
// (damagestats.cpp DamageHook feeds it every hit an enemy lands on this side), the help board (vehicle_target.cpp
// raises a call for a close enemy its guns cannot hit; npcai.cpp's soldiers and gunner seats and the other vehicles take
// it first) and the friend query the blast rule asks (npcai.cpp's frame lists of friends, set by InstallNpcAi).
//
// Header-only: npcai.cpp, payload.cpp and damagestats.cpp are built into several offline fixtures (tools/
// npc_core_check.cpp, tests/payload_*_test.cpp), which then carry the state with them instead of a stand-in each.
// Every user runs on the game thread (the object update's slot 14, the damage hook, the soldiers' Drive, the seats'
// input); the lock still guards it, as the soldiers' Decide may move off it later. No game object is read while it is
// held (a fault under it would unwind past the Lock without releasing it, and every later ask would wait forever): the
// callers read HP, classes and points first (npcai.cpp WeighWorld, vehicle_target.cpp HpOf) and hand the values in.
//
// Online: the machine that runs an AI decides for it (the host for its NPC vehicles and soldiers, online_authority.h
// IsOnlineAuthority), and the stock's own replication carries what it aims and fires at. The board and the ledger are
// that machine's: a call a client's own soldier raised is not seen on the host (docs/re/ground-ai-re.md).
#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include "edf/memory.h"
#include "lazy_rows.h"
#include "tactical_target.h"
#include "tactical_team.h"

namespace crew {
namespace seatpick { struct Guns; }
bool SeatGuns(const unsigned char*,unsigned,seatpick::Guns&) noexcept;
}
namespace crew::tactical {
struct State { SRWLOCK lock;tactic::Ledger ledger;tactic::HelpBoard help; };
inline State state{SRWLOCK_INIT,{},{}};
struct Lock {
    bool exclusive;
    explicit Lock(bool e) noexcept : exclusive(e) {
        if(exclusive)AcquireSRWLockExclusive(&state.lock);else AcquireSRWLockShared(&state.lock);
    }
    ~Lock() { if(exclusive)ReleaseSRWLockExclusive(&state.lock);else ReleaseSRWLockShared(&state.lock); }
    Lock(const Lock&)=delete;Lock& operator=(const Lock&)=delete;
};

// --- The side's layer (tactical_team.h) ---
// The fire board (who fires on what), the shooters' output (this side's hits on the enemy, by shooter: OutputRate), the
// enemies' bites on a player (by attacker: Hurting, as the ledger's), the weights by target (npcai.cpp Gather's, every
// tactic::kRebuildMs) and the vehicles' back-off. About 0.5 MB: on the heap from its first use (lazy_rows.h; the image
// guard, tests/plugin_image_size_guard.py). Not there (the heap refused it, logged once): every ask answers "no layer"
// (weight 1, nothing covered, no back-off), the single shooter's pick as before.
constexpr int kBacks=64;
struct BackSlot { const void* v;float enemy[3];float standoff;std::uint64_t at;tactic::BackOff s; };
struct Team {
    tactic::FireBoard board;
    tactic::Ledger dealt,player;
    tactic::WeightMap weights;
    std::uint64_t weightsAt;
    BackSlot back[kBacks];
};
inline LazyRows<Team,1> teamRows;
inline Team* TeamState() noexcept { return teamRows.Allocate("tactical team") ? &teamRows[0] : nullptr; }

// A new mission (module_table.h kTactical): the last one's attackers, calls, claims, weights and back-offs forgotten.
inline void ResetTactical() noexcept {
    Lock l(true);
    tactic::Clear(state.ledger);tactic::Clear(state.help);
    if(teamRows.Allocated())std::memset(static_cast<void*>(&teamRows[0]),0,sizeof(Team));
}
// The room's origin moved by `off` (npcai.cpp's origin_shift.h hook): the calls for help and the vehicles' back-off with it.
inline void MoveOrigin(const float* off) noexcept {
    const auto move=[off](float* p) noexcept { for(int i=0;i<3;++i)p[i]+=off[i]; };
    Lock l(true);
    for(int i=0;i<state.help.n;++i)move(state.help.h[i].at);
    if(!teamRows.Allocated())return;
    for(auto& b:teamRows[0].back) {
        if(!b.v)continue;
        if(b.at)move(b.enemy);
        if(b.s.active)move(b.s.last);
    }
}
// A hit this side's `shooter` landed on an enemy (damagestats.cpp NoteTactical): its output.
inline void NoteDealt(const void* shooter,float damage,std::uint64_t now) noexcept {
    Team* t=TeamState();
    if(!t)return;
    Lock l(true);
    tactic::Note(t->dealt,shooter,nullptr,damage,now);
}
// A hit `attacker` (an enemy) landed on a player of any machine.
inline void NotePlayerHit(const void* attacker,float damage,std::uint64_t now) noexcept {
    Team* t=TeamState();
    if(!t)return;
    Lock l(true);
    tactic::Note(t->player,attacker,nullptr,damage,now);
}
// `shooter` fires on `target` (null: on nothing), at the rate the hits booked under `rateOf` show (null: not known, the
// side's mean: a gunner seat's claim is its own, its hits are booked under the vehicle). The lapsed claims go every
// kRebuildMs.
inline void StakeFire(const void* shooter,const void* rateOf,const void* target,std::uint64_t now) noexcept {
    Team* t=TeamState();
    if(!t || !shooter)return;
    Lock l(true);
    if(tactic::Due(t->board,now))tactic::Rebuild(t->board,now);
    tactic::Stake(t->board,shooter,target,rateOf ? tactic::OutputRate(t->dealt,rateOf,now) : 0.0f,now);
}
// What the side's layer makes of `target` (its HP `hp`) for `shooter`: the guard x key weight Gather put, a help call
// standing on it, and how far the others' fire covers it (`shooter`'s own claim on it taken off). For shooters that
// pick on the game thread one after another (the vehicles): the sums are each claim's as it was staked.
struct Weigh { float weight,covered;bool help; };
inline Weigh WeighFor(const void* shooter,const void* target,float hp,std::uint64_t now) noexcept {
    Team* t=TeamState();
    if(!t)return Weigh{1.0f,0.0f,false};
    Lock l(false);
    const tactic::WeightEntry* w=tactic::Get(t->weights,target);
    const tactic::Claim* own=tactic::ClaimOf(t->board,shooter,now);
    const bool mine=own && own->target==target;
    const float covered=tactic::Covered(hp,tactic::SumOf(t->board,target),t->board.meanRate,mine ? own->rate : 0.0f,mine ? 1 : 0);
    return Weigh{w ? w->weight : 1.0f,covered,w && w->help};
}
// The same for each of a frame's `n` rows, for shooters that pick at once off one snapshot (the soldiers' Decide): the
// weight, the help call, the cover with one holder in it (`with`) and without one (`others`, its share at the mean): a
// holder of the row sees HolderCovered of the two, any other `with`. One shared lock for the frame.
struct RowWeigh { float weight,with,others;bool help; };
template<class Object,class Hp> void WeighRows(int n,Object object,Hp hp,RowWeigh* out) noexcept {
    Team* t=TeamState();
    Lock l(false);
    for(int k=0;k<n;++k) {
        if(!t){out[k]=RowWeigh{1.0f,0.0f,0.0f,false};continue;}
        const void* o=object(k);
        const float h=hp(k);
        const tactic::WeightEntry* w=tactic::Get(t->weights,o);
        const tactic::Sum* u=tactic::SumOf(t->board,o);
        out[k]=RowWeigh{w ? w->weight : 1.0f,tactic::Covered(h,u,t->board.meanRate,0.0f,0),
                        tactic::Covered(h,u,t->board.meanRate,0.0f,1),w && w->help};
    }
}
// The weights made again (npcai.cpp Gather, every tactic::kRebuildMs): `fill(map, board, playerLedger, helps)` puts
// each target's guard x key weight and help flag.
inline bool WeightsDue(std::uint64_t now) noexcept {
    Team* t=TeamState();
    if(!t)return false;
    Lock l(false);
    return !t->weightsAt || now<t->weightsAt || now-t->weightsAt>=tactic::kRebuildMs;
}
template<class Fill> void BuildWeights(std::uint64_t now,Fill fill) noexcept {
    Team* t=TeamState();
    if(!t)return;
    Lock l(true);
    if(tactic::Due(t->board,now))tactic::Rebuild(t->board,now);
    tactic::Begin(t->weights);
    fill(t->weights,static_cast<const tactic::FireBoard&>(t->board),static_cast<const tactic::Ledger&>(t->player),
         static_cast<const tactic::HelpBoard&>(state.help));
    t->weightsAt=now;
}

// --- A vehicle backing off a close enemy its guns cannot be laid on (tactical_team.h BackOff) ---
// vehicle_target.cpp's pick wants it (the nearest such enemy and the stand-off its guns need, every search that finds
// one); npcpost.cpp drives it while the want is fresh (kBackWantMs: the search runs every few frames).
constexpr std::uint64_t kBackWantMs=1000;
inline BackSlot* BackOf(Team& t,const void* v,bool make) noexcept {
    BackSlot* spare=nullptr;
    for(BackSlot& b:t.back) {
        if(b.v==v)return &b;
        if(!spare || (spare->v && (!b.v || b.at<spare->at)))spare=&b;
    }
    if(!make)return nullptr;
    *spare=BackSlot{};spare->v=v;
    return spare;
}
inline void WantBackOff(const void* v,const float* enemy,float standoff,std::uint64_t now) noexcept {
    Team* t=TeamState();
    if(!t || !v || !enemy)return;
    Lock l(true);
    BackSlot* b=BackOf(*t,v,true);
    std::memcpy(b->enemy,enemy,12);b->standoff=standoff;b->at=now;
}
// The point a back-off drives vehicle `v` (at `pos`) to this frame; false: none (no want, done, stuck, cooling down).
inline bool BackOffGoal(const void* v,const float* pos,std::uint64_t now,float* goal) noexcept {
    Team* t=teamRows.Allocated() ? &teamRows[0] : nullptr;
    if(!t || !v)return false;
    Lock l(true);
    BackSlot* b=BackOf(*t,v,false);
    if(!b)return false;
    const bool want=b->at && now>=b->at && now-b->at<=kBackWantMs;
    const tactic::BackStep st=tactic::StepBackOff(b->s,pos,want,b->enemy,b->standoff,now);
    if(st.drive)std::memcpy(goal,st.goal,12);
    return st.drive;
}
// A hit `attacker` (an enemy of this side; `kind` its resource key, the object's +0x08: one per SGO, damagestats.cpp
// KindName) landed, taking `damage` HP.
inline void NoteHit(const void* attacker,const void* kind,float damage,std::uint64_t now) noexcept {
    Lock l(true);
    tactic::Note(state.ledger,attacker,kind,damage,now);
}
// What `enemy` threatens for `self` (its kind, its bites, a call for help by another).
inline tactic::Threat ThreatOf(const void* enemy,const void* kind,const void* self,std::uint64_t now) noexcept {
    Lock l(false);
    return tactic::Threat{tactic::KindThreat(state.ledger,kind),tactic::Hurting(state.ledger,enemy,now),
                          tactic::Wanted(state.help,enemy,self,now)};
}
inline void RaiseHelp(const void* enemy,const void* by,const float* at,std::uint64_t now) noexcept {
    Lock l(true);
    tactic::Raise(state.help,enemy,by,at,now);
}
// The live calls of anyone but `self` (null: all), at most `most`: their enemies and where they were called at.
inline int Helps(const void* self,std::uint64_t now,const void** enemy,float (*at)[3],int most) noexcept {
    Lock l(false);
    int n=0;
    for(int i=0;i<state.help.n && n<most;++i) {
        const tactic::Help& h=state.help.h[i];
        if(!tactic::Live(h,now) || (self && h.by==self))continue;
        enemy[n]=h.enemy;std::memcpy(at[n],h.at,12);++n;
    }
    return n;
}
inline bool Wanted(const void* enemy,const void* self,std::uint64_t now) noexcept {
    Lock l(false);
    return tactic::Wanted(state.help,enemy,self,now);
}

// What a seat's guns make of a point (vehicle_target.cpp SeatLays): one can take it; all kept off by friends near where it
// lands (a blast that hurts them); all kept off by their mounts (the pitch stops, the barrel): a help call's case.
enum class GunLay { ok,friends,mounts };

// Whether a friend of `self` (team `team`) stands within `r` m of `at` (npcai.cpp NpcFriendNear: its frame lists of
// friends; unset before InstallNpcAi). The answer when it cannot tell is "yes": a round that hurts friends is held.
using FriendNearFn=bool(*)(const void* self,std::int32_t team,const float* at,float r) noexcept;
inline FriendNearFn friendNear=nullptr;
// Whether a friend of `self` stands on the line from `from` to `to` (npcai.cpp NpcFriendLine: its frame's friend grid,
// the lane the soldiers' own shots are held by). Unset: not judged (no).
using FriendLineFn=bool(*)(const void* self,const float* from,const float* to) noexcept;
inline FriendLineFn friendLine=nullptr;
// A weapon's blast radius (AmmoExplosion, weapon+0x8B0, heli.cpp kWeaponBlast) and whether its rounds hurt friends
// (weapon+0x8B6, heli.cpp kWeaponFriendlyDamage).
constexpr std::size_t kWeaponBlast=0x8B0,kWeaponFriendlyDamage=0x8B6;
// Whether `weapon`'s round landing at `at` would hurt a friend of `self` (tactic::BlastAmongFriends).
inline bool BlastAmongFriendsAt(const void* self,std::int32_t team,const unsigned char* weapon,const float* at) noexcept {
    if(!weapon || !at || !edf::Readable(weapon+kWeaponBlast,8))return false;
    float blast=0.0f;std::memcpy(&blast,weapon+kWeaponBlast,4);
    const bool hurts=weapon[kWeaponFriendlyDamage]!=0;
    if(!hurts || !std::isfinite(blast) || !(blast>0.0f))return false;
    const bool there=friendNear ? friendNear(self,team,at,tactic::BlastCheckRadius(blast)) : true;
    return tactic::BlastAmongFriends(blast,hurts,there);
}
}  // namespace crew::tactical
