// The tactical target's state on this machine (src/tactical_target.h is its pure logic): the attacker ledger
// (damagestats.cpp DamageHook feeds it every hit an enemy lands on this side), the help board (vehicle_target.cpp
// raises a call for a close enemy its guns cannot hit; npcai.cpp's soldiers and gunner seats and the other vehicles take
// it first) and the friend query the blast rule asks (npcai.cpp's frame lists of friends, set by InstallNpcAi).
//
// Header-only: npcai.cpp, payload.cpp and damagestats.cpp are built into several offline fixtures (tools/
// npc_core_check.cpp, tests/payload_*_test.cpp), which then carry the state with them instead of a stand-in each.
// Every user runs on the game thread (the object update's slot 14, the damage hook, the soldiers' Drive, the seats'
// input); the lock still guards it, as the soldiers' Decide may move off it later.
//
// Online: the machine that runs an AI decides for it (the host for its NPC vehicles and soldiers, online_authority.h
// IsOnlineAuthority), and the stock's own replication carries what it aims and fires at. The board and the ledger are
// that machine's: a call a client's own soldier raised is not seen on the host (docs/ground-ai-re.md).
#pragma once
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include "edf/memory.h"
#include "tactical_target.h"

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

// A new mission (module_table.h kTactical): the last one's attackers and calls forgotten.
inline void ResetTactical() noexcept {
    Lock l(true);
    tactic::Clear(state.ledger);tactic::Clear(state.help);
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
