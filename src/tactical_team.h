// The side's tactical layer over the single shooter's pick (src/tactical_target.h): who fires on what, whom the side
// guards, what the mission needs dead, where a shooter that cannot fight from where it stands goes. The user,
// 2026-11-29 (docs/feedback/feedback-1129-tactical-target.md): 「NPC 索敌和战术目标 我只是举例，你自己想一下」. Pure logic, no
// game memory: tests/tactical_team_test.cpp runs it offline (a big battle among them); src/tactical.h holds this
// machine's state, src/npcai.cpp (the soldiers' pick, Gather), src/vehicle_target.cpp (the vehicles' pick) and
// src/npcpost.cpp (the vehicles' back-off) feed it and read it.
//
// - The fire board: every shooter stakes the target it fires on with its rate (HP/s, measured off its own hits:
//   OutputRate); the stakes are summed by target every kRebuildMs (not a scan of the board for each candidate), and a
//   target the others' fire already covers (its HP gone within kKillHorizon) weighs down for a newcomer (CrowdFactor):
//   the side spreads over the swarm instead of all on the nearest. A help call (a vehicle's close enemy its guns cannot
//   be laid on) is covered only at twice that: it takes its share first.
// - Guarding the player: an enemy biting the player, or behind them, weighs up (GuardFactor).
// - The mission's key targets (the spawners: the stock's own list, 0x5E1960, docs/re/ground-ai-re.md): a share of the side
//   (kKeyShare of the shooters) is kept on them while they stand (KeyFactor).
// - TeamWeight joins them; the soldiers' pick takes it as metres off the distance (PullMetres), the vehicles' as a
//   factor of their score (tactical_target.h Score).
// - Moving: a vehicle that a close enemy keeps under its stops backs off to where its gun lays on it (BackOff); a
//   soldier the swarm closes round on three sides goes to its friends (Surrounded, HuddlePoint).
#pragma once
#include "tactical_target.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tactic {

// --- A shooter's output: its damage of the last seconds (the attacker ledger's decay) as a rate ---
// The decayed sum S of a steady rate r is r x kHalfLifeMs / ln 2 (ms): r = S ln 2 / kHalfLifeMs, HP/s.
constexpr float kLn2=0.69314718f;
inline float OutputRate(const Ledger& l,const void* shooter,std::uint64_t now) noexcept {
    const AttackerStat* a=shooter ? FindAttacker(l,shooter) : nullptr;
    if(!a)return 0.0f;
    const float r=Decayed(a->recent,a->at,now)*kLn2*1000.0f/static_cast<float>(kHalfLifeMs);
    return std::isfinite(r) && r>0.0f ? r : 0.0f;
}

// --- The fire board ---
constexpr int kClaims=4096,kSums=4096,kClaimProbe=16,kSumProbe=16;
constexpr std::uint64_t kClaimMs=1500,kRebuildMs=250;
// The others' fire covering a target's HP within kKillHorizon s; without rates, kShootersPerTarget shooters cover it.
// Covered past 1: the newcomer's factor 1 / (1 + kCrowd (covered - 1)), at least kCrowdMin; a help call's cover halved.
constexpr float kKillHorizon=3.0f,kShootersPerTarget=4.0f,kCrowd=1.5f,kCrowdMin=0.25f,kHelpCover=2.0f;
struct Claim { const void* shooter;const void* target;float rate;std::uint64_t at; };
struct Sum { const void* target;float rate;int count,unknown; };
struct FireBoard {
    Claim claim[kClaims];
    Sum sum[kSums];
    std::uint64_t builtAt;
    float meanRate;   // the mean of the known rates at the last rebuild (0: none known)
    int shooters;     // the live claims then
};
inline void Clear(FireBoard& b) noexcept {
    std::memset(static_cast<void*>(&b),0,sizeof(b));
}
// A pointer's slot (splitmix64's finalizer: the objects are heap blocks a few dozen bytes apart, their low bits alike).
inline std::uint64_t Mix(std::uint64_t z) noexcept {
    z=(z^(z>>30))*0xBF58476D1CE4E5B9ull;z=(z^(z>>27))*0x94D049BB133111EBull;
    return z^(z>>31);
}
inline std::size_t Hash(const void* p,std::size_t mask) noexcept {
    return static_cast<std::size_t>(Mix(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(p))))&mask;
}
// The sum of `target`'s claims (`make`: a slot taken for it; a full probe window: none, the target left uncovered).
inline Sum* SumAt(FireBoard& b,const void* target,bool make) noexcept {
    if(!target)return nullptr;
    const std::size_t s=Hash(target,kSums-1);
    for(int i=0;i<kSumProbe;++i) {
        Sum& u=b.sum[(s+static_cast<std::size_t>(i))&(kSums-1)];
        if(u.target==target)return &u;
        if(!u.target){if(!make)return nullptr;u.target=target;return &u;}
    }
    return nullptr;
}
// A claim into (`sign` 1) or out of (-1) its target's sum. A target's slot stays when its count falls to 0 (an open
// address chain is not broken; Rebuild clears it).
inline void Account(FireBoard& b,const Claim& c,int sign) noexcept {
    Sum* u=SumAt(b,c.target,sign>0);
    if(!u)return;
    u->rate+=static_cast<float>(sign)*c.rate;u->count+=sign;if(!(c.rate>0.0f))u->unknown+=sign;
    if(u->count<=0 || u->rate<0.0f){u->count=u->count<0 ? 0 : u->count;u->rate=u->rate<0.0f ? 0.0f : u->rate;}
    if(u->unknown<0)u->unknown=0;
}
// `shooter` fires on `target` (null: on nothing: its claim dropped) at `rate` HP/s (0: not known). Its own claim, else
// an empty or lapsed slot, else the stalest within kClaimProbe. The sums follow at once: the next shooter's pick, the
// same frame, sees this one's (all picking off one snapshot, the whole side would leave a crowded target together and
// come back together: a herd, not a spread).
inline void Stake(FireBoard& b,const void* shooter,const void* target,float rate,std::uint64_t now) noexcept {
    if(!shooter)return;
    const std::size_t s=Hash(shooter,kClaims-1);
    Claim* own=nullptr;Claim* vacant=nullptr;Claim* stale=nullptr;
    for(int i=0;i<kClaimProbe && !own;++i) {
        Claim& c=b.claim[(s+static_cast<std::size_t>(i))&(kClaims-1)];
        if(c.shooter==shooter)own=&c;
        else if(!c.shooter || now-c.at>kClaimMs){if(!vacant)vacant=&c;}
        else if(!stale || c.at<stale->at)stale=&c;
    }
    Claim* pick=own ? own : vacant ? vacant : stale;
    if(pick->shooter)Account(b,*pick,-1);   // its old claim, a lapsed one (counted till Rebuild clears it), the stalest
    if(!target){if(own)*own=Claim{};return;}
    *pick=Claim{shooter,target,std::isfinite(rate) && rate>0.0f ? rate : 0.0f,now};
    Account(b,*pick,1);
}
inline const Claim* ClaimOf(const FireBoard& b,const void* shooter,std::uint64_t now) noexcept {
    if(!shooter)return nullptr;
    const std::size_t s=Hash(shooter,kClaims-1);
    for(int i=0;i<kClaimProbe;++i) {
        const Claim& c=b.claim[(s+static_cast<std::size_t>(i))&(kClaims-1)];
        if(c.shooter==shooter)return now-c.at<=kClaimMs ? &c : nullptr;
    }
    return nullptr;
}
inline const Sum* SumOf(const FireBoard& b,const void* target) noexcept {
    if(!target)return nullptr;
    const std::size_t s=Hash(target,kSums-1);
    for(int i=0;i<kSumProbe;++i) {
        const Sum& u=b.sum[(s+static_cast<std::size_t>(i))&(kSums-1)];
        if(u.target==target)return &u;
        if(!u.target)return nullptr;
    }
    return nullptr;
}
// The sums made again from the live claims (kClaims + kSums steps, every kRebuildMs): the lapsed claims (a shooter dead,
// or gone quiet) out of them, the mean rate and the side's shooters counted.
inline void Rebuild(FireBoard& b,std::uint64_t now) noexcept {
    std::memset(static_cast<void*>(b.sum),0,sizeof(b.sum));
    double known=0.0;int knownN=0,live=0;
    for(Claim& c:b.claim) {
        if(!c.shooter)continue;
        if(now-c.at>kClaimMs){c=Claim{};continue;}
        ++live;
        if(c.rate>0.0f){known+=c.rate;++knownN;}
        Account(b,c,1);
    }
    b.meanRate=knownN ? static_cast<float>(known/knownN) : 0.0f;
    b.shooters=live;b.builtAt=now;
}
inline bool Due(const FireBoard& b,std::uint64_t now) noexcept { return !b.builtAt || now-b.builtAt>=kRebuildMs; }
// How far the others already cover `hp` (1: just killed within the horizon). `minusRate` / `minusCount`: the asker's
// own share in the sum (its claim on this target), taken off.
inline float Covered(float hp,const Sum* u,float meanRate,float minusRate,int minusCount) noexcept {
    if(!u)return 0.0f;
    const int count=u->count-minusCount;
    if(count<=0)return 0.0f;
    float rate=u->rate-minusRate+(meanRate>0.0f ? static_cast<float>(u->unknown)*meanRate : 0.0f);
    if(minusCount>0 && !(minusRate>0.0f) && meanRate>0.0f)rate-=meanRate;   // its unknown share counted at the mean
    if(std::isfinite(hp) && hp>0.0f && rate>0.0f)return rate*kKillHorizon/hp;
    return static_cast<float>(count)/kShootersPerTarget;
}
// For a shooter that picks off one snapshot of the sums with the others at once (the soldiers' Decide, every row in
// parallel): which of those on an overcovered target stay. Each holds a fixed lot on it (its pointer and the target's,
// hashed into 0..1); the share 1 / covered with the lowest lots stay (see it covered as far as 1), the rest see the
// others' cover and go: about as many stay as kill it in the horizon, the same ones every frame, no herd.
inline float Lot(const void* shooter,const void* target) noexcept {
    const auto a=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(shooter));
    const auto t=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target));
    return static_cast<float>(Mix(Mix(a)^t)>>40)/16777216.0f;
}
inline float HolderCovered(float withSelf,float others,float lot) noexcept {
    if(!(withSelf>1.0f) || lot*withSelf<1.0f)return others<1.0f ? others : 1.0f;
    return others;
}
inline float CrowdFactor(float covered,bool help) noexcept {
    if(help)covered/=kHelpCover;
    if(!(covered>1.0f))return 1.0f;
    const float f=1.0f/(1.0f+kCrowd*(covered-1.0f));
    return f<kCrowdMin ? kCrowdMin : f;
}

// --- Guarding the player ---
// Biting the player (its recent damage on them against kHurtHits mean hits, as Hurting): 1 + up to kGuardMax. Behind
// them (within kBehindRange m, against their look past kBehindCos): kBehind more.
constexpr float kGuardMax=1.0f,kBehind=1.4f,kBehindRange=35.0f,kBehindCos=-0.25f;
inline bool Behind(const float* player,const float* look,const float* enemy) noexcept {
    if(!player || !look)return false;
    const float d[2]={enemy[0]-player[0],enemy[2]-player[2]};
    const float l=std::sqrt(d[0]*d[0]+d[1]*d[1]),k=std::sqrt(look[0]*look[0]+look[2]*look[2]);
    if(!(l<=kBehindRange) || !(l>0.5f) || !(k>1e-3f))return false;
    return (d[0]*look[0]+d[1]*look[2])/(l*k)<kBehindCos;
}
inline float GuardFactor(float bitingPlayer,bool behind) noexcept {
    float f=std::isfinite(bitingPlayer) && bitingPlayer>1.0f ? bitingPlayer : 1.0f;
    if(f>1.0f+kGuardMax)f=1.0f+kGuardMax;
    return behind ? f*kBehind : f;
}

// --- The mission's key targets ---
// A spawner (the stock's 0x5E1960 classes) pulls kKey while fewer than KeyQuota of the side fire on it.
constexpr float kKey=3.0f,kKeyShare=0.25f;
inline int KeyQuota(int shooters) noexcept {
    const int q=static_cast<int>(std::ceil(static_cast<float>(shooters)*kKeyShare));
    return q<1 ? 1 : q;
}
inline float KeyFactor(bool key,int onIt,int quota) noexcept { return key && onIt<quota ? kKey : 1.0f; }

// --- The weight ---
constexpr float kWeightMin=0.2f,kWeightMax=8.0f;
inline float TeamWeight(float guard,float key,float crowd) noexcept {
    float w=guard*key*crowd;
    if(!std::isfinite(w) || !(w>0.0f))w=1.0f;
    return w<kWeightMin ? kWeightMin : w>kWeightMax ? kWeightMax : w;
}
// The soldiers' pick ranks by metres (npc_logic.h TargetScore: the distance, less kKeepTarget for the held one): a
// weight is kPullPerDoubling m a doubling off it, an uncovered help call kHelpPull more, at most kPullMax either way
// (the grid's walk bounds its search by it: npc_grid.h PickTarget).
constexpr float kPullPerDoubling=15.0f,kHelpPull=25.0f,kPullMax=60.0f;
inline float PullMetres(float weight,bool helpUncovered) noexcept {
    float p=std::isfinite(weight) && weight>0.0f ? kPullPerDoubling*std::log2(weight) : 0.0f;
    if(helpUncovered)p+=kHelpPull;
    return p<-kPullMax ? -kPullMax : p>kPullMax ? kPullMax : p;
}

// --- The weights, by target, for this kRebuildMs ---
// Built where the side's state is (Gather, under the tactical lock) and read lock-free by every shooter's pick in the
// frames after: an epoch tags the live entries, so a rebuild clears nothing. `weight`: guard x key (the crowding is the
// asker's: it takes its own claim off); `help`: a help call stands on it.
constexpr int kWeights=8192,kWeightProbe=16;
struct WeightEntry { const void* target;std::uint32_t epoch;float weight;bool help; };
struct WeightMap { WeightEntry e[kWeights];std::uint32_t epoch; };
inline void Begin(WeightMap& m) noexcept {
    if(!++m.epoch){std::memset(static_cast<void*>(m.e),0,sizeof(m.e));m.epoch=1;}
}
inline bool Put(WeightMap& m,const void* target,float weight,bool help) noexcept {
    if(!target)return false;
    const std::size_t s=Hash(target,kWeights-1);
    for(int i=0;i<kWeightProbe;++i) {
        WeightEntry& w=m.e[(s+static_cast<std::size_t>(i))&(kWeights-1)];
        if(w.epoch==m.epoch && w.target!=target)continue;
        w=WeightEntry{target,m.epoch,weight,help};
        return true;
    }
    return false;   // a crowded window: that one weighs 1 (the side's old pick)
}
inline const WeightEntry* Get(const WeightMap& m,const void* target) noexcept {
    if(!target || !m.epoch)return nullptr;
    const std::size_t s=Hash(target,kWeights-1);
    for(int i=0;i<kWeightProbe;++i) {
        const WeightEntry& w=m.e[(s+static_cast<std::size_t>(i))&(kWeights-1)];
        if(w.epoch!=m.epoch)return nullptr;
        if(w.target==target)return &w;
    }
    return nullptr;
}

// --- A vehicle backing off a close enemy its gun cannot be laid on ---
// Where its gun lays on it again: the elevation down to a point `drop` m under the muzzle is -atan(drop / d) within the
// lowest stop (and past the barrel), so d >= drop / tan(-lowest); a gun that cannot depress backs the most.
constexpr float kBackMin=8.0f,kBackMax=35.0f,kBackSlack=3.0f,kBackStuckM=1.0f;
constexpr std::uint64_t kBackMs=6000,kBackCoolMs=5000,kBackStuckMs=1500;
inline float StandOff(float drop,float lowest,float barrel) noexcept {
    float d=kBackMax;
    if(std::isfinite(drop) && std::isfinite(lowest) && lowest<-0.02f)d=(drop>0.0f ? drop : 0.0f)/std::tan(-lowest);
    const float past=(std::isfinite(barrel) && barrel>0.0f ? barrel : 0.0f)+kBarrelSlack+1.0f;
    if(d<past)d=past;
    return d<kBackMin ? kBackMin : d>kBackMax ? kBackMax : d;
}
struct BackOff { bool active;std::uint64_t since,cool,movedAt;float last[3]; };
struct BackStep { bool drive;float goal[3]; };
inline float Horiz2(const float* a,const float* b) noexcept {
    const float x=a[0]-b[0],z=a[2]-b[2];
    return std::sqrt(x*x+z*z);
}
// One step: `want` a close enemy at `enemy` keeps its gun off (its own help call, fresh). It backs straight away from it
// to `standoff` m (+kBackSlack), for at most kBackMs; stopped (a wall behind it: under kBackStuckM in kBackStuckMs) or
// out of time it gives up for kBackCoolMs (the others' help, the stock's own moves meanwhile).
inline BackStep StepBackOff(BackOff& s,const float* pos,bool want,const float* enemy,float standoff,std::uint64_t now) noexcept {
    const BackStep none{false,{0.0f,0.0f,0.0f}};
    if(!want || !enemy || !std::isfinite(pos[0]+pos[2]+enemy[0]+enemy[2])){s.active=false;return none;}
    const float d=Horiz2(pos,enemy);
    if(!s.active) {
        if(now<s.cool || d>=standoff)return none;
        s.active=true;s.since=now;s.movedAt=now;std::memcpy(s.last,pos,12);
    }
    if(d>=standoff){s.active=false;return none;}
    if(now-s.since>kBackMs){s.active=false;s.cool=now+kBackCoolMs;return none;}
    if(Horiz2(pos,s.last)>kBackStuckM){std::memcpy(s.last,pos,12);s.movedAt=now;}
    else if(now-s.movedAt>kBackStuckMs){s.active=false;s.cool=now+kBackCoolMs;return none;}
    const float away[2]={pos[0]-enemy[0],pos[2]-enemy[2]};
    if(!(d>0.05f)){s.active=false;return none;}   // on top of it: no way away to tell
    const float go=standoff-d+kBackSlack;
    return BackStep{true,{pos[0]+away[0]/d*go,pos[1],pos[2]+away[1]/d*go}};
}

// --- A soldier the swarm closes round ---
// Surrounded: at least kSurroundMin enemies within kSurroundR m, on three of the four quarters round it. Its friends
// then: the centre of the nearest kHuddleFriends within kHuddleRange m, unless it stands within kHuddleNear of it.
constexpr float kSurroundR=15.0f,kHuddleRange=45.0f,kHuddleNear=6.0f;
constexpr int kSurroundMin=4,kHuddleFriends=3;
template<class At>
bool Surrounded(const float* pos,int n,At at) noexcept {
    int close=0;unsigned quarters=0;
    for(int i=0;i<n;++i) {
        const float* e=at(i);
        const float x=e[0]-pos[0],z=e[2]-pos[2];
        if(!(x*x+z*z<=kSurroundR*kSurroundR))continue;
        ++close;
        quarters|=1u<<((x>=0.0f ? 1 : 0)|(z>=0.0f ? 2 : 0));
    }
    int q=0;for(unsigned b=quarters;b;b&=b-1)++q;
    return close>=kSurroundMin && q>=3;
}
template<class At>
bool HuddlePoint(const float* pos,int n,At at,float* out) noexcept {
    float best[kHuddleFriends];int bi[kHuddleFriends];int k=0;
    for(int i=0;i<n;++i) {
        const float* f=at(i);
        if(!f)continue;
        const float d=Horiz2(pos,f);
        if(!(d>0.5f) || !(d<=kHuddleRange))continue;   // itself (or one on it) and the far ones out
        int j=k<kHuddleFriends ? k++ : kHuddleFriends;
        if(j==kHuddleFriends){if(!(d<best[kHuddleFriends-1]))continue;j=kHuddleFriends-1;}
        while(j>0 && best[j-1]>d){best[j]=best[j-1];bi[j]=bi[j-1];--j;}
        best[j]=d;bi[j]=i;
    }
    if(!k)return false;
    float c[3]={0.0f,0.0f,0.0f};
    for(int j=0;j<k;++j){const float* f=at(bi[j]);c[0]+=f[0];c[1]+=f[1];c[2]+=f[2];}
    c[0]/=static_cast<float>(k);c[1]/=static_cast<float>(k);c[2]/=static_cast<float>(k);
    if(Horiz2(pos,c)<kHuddleNear)return false;
    std::memcpy(out,c,12);
    return true;
}

}  // namespace tactic
