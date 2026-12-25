// The NPC vehicles' tactical target (the user, 2026-11-29, docs/feedback/feedback-1129-tactical-target.md: 「原版在敌人靠近的时候
// 会一直转圈。特别靠近的时候应该是别的npc去帮忙，要有战术目标，不然一直转火没有意义，同时让爆炸会炸到队友的情况下，不使用
// 对应的那个爆炸武器，用别的打」). Pure logic, no game memory: tests/tactical_target_test.cpp runs it offline; the runtime
// (src/tactical.h, src/vehicle_target.cpp, src/npcai.cpp) feeds it what it reads off the game.
//
// Why the stock turns forever (docs/re/ground-ai-re.md, 「CarBase 的 AI 目标：战术目标」): CarBase's target search 0x630890
// takes the nearest enemy and keeps it when 0x62DE60 passes (reach, the round's arc, the map ray), which never looks at
// the gun's stops. The seat aim 0x65F6F0 then clamps the wanted angles (0x65FF90) to the axes' stops and vetoes the
// trigger whenever it had to clamp. An enemy under the depression stop, or one through the hull inside the barrel's
// length (where the line from the muzzle points back over the turret), holds the target while no round can leave: the
// turret slews after it and never fires. Here such an enemy is not a target for that gun (GunReach), the vehicle fights
// the best one it can hit (Score, with the threat its kind and its bites show: Ledger), holds it a while (KeepHeld),
// and asks the others for help with the close one it cannot hit (HelpBoard).
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace tactic {

// --- Whether a gun can be laid on a point ---
// A gun's mount, in its seat aim's own terms (0x65FF90 lays the axes in the vehicle's frame and clamps them to their
// stops, 0x65F6F0 then holds the trigger): its pitch stops as elevations (rad, up; the axis is negative up,
// common/edf/layout.h: lowest = -max, highest = -min), its yaw stops (rad, the axis' own sign), whether each is known
// (both finite, highest > lowest; a yaw axis of a full turn, max - min >= 2 pi as 0x5FC6E0 judges it, has none), and
// how far its muzzle stands out from the pitch axis' pivot across the ground (the barrel; 0 not known). The pivot is
// the root-most bone the pitch axis turns (weapon_mount.h AxisPivot): weapon+0x150 is the bone the weapon is attached
// to, whose origin the muzzle offset is measured from, not the trunnion (docs/re/ground-ai-re.md).
struct Mount { float lowest,highest;bool pitchKnown;float barrel;float yawLo=0.0f,yawHi=0.0f;bool yawKnown=false; };
enum class Reach : std::uint8_t { ok,belowStop,aboveStop,insideBarrel,sideStop };
// Slack past a stop (rad, about 2 degrees: the aim's own tolerance, EDF6AutoTurret's kPitchMargin) and inside the
// barrel's length (m: a point just past the muzzle still has the muzzle on its far side).
constexpr float kStopSlack=0.035f,kBarrelSlack=0.5f;
constexpr float kPi=3.14159265f,kTwoPi=6.2831853f,kFullTurnEps=0.01f;
// Whether an axis' stops [lo, hi] leave it a full turn (0x5FC6E0: the clamp skipped).
inline bool FullTurn(float lo,float hi) noexcept { return !(hi-lo<kTwoPi-kFullTurnEps); }
inline float WrapPi(float a) noexcept {
    if(!std::isfinite(a))return a;
    while(a>kPi)a-=kTwoPi;
    while(a<-kPi)a+=kTwoPi;
    return a;
}
// The angle an axis would have to take for its gun to point at `want` (rad, in the vehicle's frame), the gun pointing
// at `now` with the axis at `axis`: read off the gun as it stands, so the axis' zero (the muzzle's own frame on its
// bone) needs no knowing.
inline float AxisFor(float axis,float now,float want) noexcept { return axis+WrapPi(want-now); }
// `elevation`: the elevation the round needs, in the pitch stops' terms; `across`: how far the point is from the pitch
// pivot across the vehicle's ground plane; `azimuth`: the yaw axis' angle for it (AxisFor). Inside the barrel first:
// there the elevation from the muzzle means nothing (the point is behind it).
inline Reach HorizontalReach(const Mount& m,float across,float azimuth) noexcept {
    if(m.barrel>0.0f && std::isfinite(across) && across<m.barrel+kBarrelSlack)return Reach::insideBarrel;
    if(m.yawKnown && !FullTurn(m.yawLo,m.yawHi) && std::isfinite(azimuth) && (azimuth<m.yawLo-kStopSlack || azimuth>m.yawHi+kStopSlack))return Reach::sideStop;
    return Reach::ok;
}
inline Reach PitchReach(const Mount& m,float elevation) noexcept {
    if(!m.pitchKnown || !std::isfinite(elevation))return Reach::ok;
    if(elevation<m.lowest-kStopSlack)return Reach::belowStop;
    if(elevation>m.highest+kStopSlack)return Reach::aboveStop;
    return Reach::ok;
}
inline Reach GunReach(const Mount& m,float elevation,float across,float azimuth=0.0f) noexcept {
    const auto horizontal=HorizontalReach(m,across,azimuth);
    return horizontal==Reach::ok ? PitchReach(m,elevation) : horizontal;
}
// A gun whose magazine is empty and reloading (weapon+0xBE8 rounds <= 0) is passed over while another gun of the seat
// has rounds; all of them empty: judged as ever (the rounds come back where they stand).
inline bool GunLoaded(int rounds) noexcept { return rounds>0; }
// The straight line's elevation to a point `up` m over the muzzle and `flat` m away from it across the ground.
inline float LineElevation(float up,float flat) noexcept { return std::atan2(up,flat); }

// --- What an enemy's hits say: the attacker ledger ---
// Fed by every hit an enemy lands on this side (damagestats.cpp DamageHook: the attacker, its kind, the HP it took).
// A kind's threat: its mean damage a hit over the mean of every kind's, so a kind whose bites are heavy (the gold ants,
// the silver spiders) ranks over one of the same distance whose bites are light; known only once kKindHits of its hits
// were seen. An attacker's bites: its damage of the last seconds (halved every kHalfLifeMs), against a few mean hits.
constexpr int kKinds=64,kAttackers=512,kProbe=8,kKindHits=4;
constexpr float kKindMin=0.5f,kKindMax=4.0f,kKindAlpha=0.15f,kMeanAlpha=0.03f,kHurtHits=4.0f,kHurtMax=1.0f;
constexpr std::uint64_t kHalfLifeMs=4000;
struct KindStat { const void* kind;float perHit;std::uint32_t hits; };
struct AttackerStat { const void* object;float recent;std::uint64_t at; };
struct Ledger {
    KindStat kind[kKinds];int kinds;
    AttackerStat att[kAttackers];
    float mean;std::uint32_t hits;
};
inline void Clear(Ledger& l) noexcept {
    for(KindStat& k:l.kind)k=KindStat{nullptr,0.0f,0};
    for(AttackerStat& a:l.att)a=AttackerStat{nullptr,0.0f,0};
    l.kinds=0;l.mean=0.0f;l.hits=0;
}
inline float Decayed(float value,std::uint64_t at,std::uint64_t now) noexcept {
    if(now<=at)return value;
    return value*static_cast<float>(std::exp2(-static_cast<double>(now-at)/static_cast<double>(kHalfLifeMs)));
}
inline std::size_t Slot(const void* p) noexcept {
    auto h=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(p));
    h^=h>>33;h*=0xFF51AFD7ED558CCDull;h^=h>>33;
    return static_cast<std::size_t>(h)&(kAttackers-1);
}
inline const AttackerStat* FindAttacker(const Ledger& l,const void* object) noexcept {
    const std::size_t s=Slot(object);
    for(int i=0;i<kProbe;++i) {
        const AttackerStat& a=l.att[(s+static_cast<std::size_t>(i))&(kAttackers-1)];
        if(a.object==object)return &a;
    }
    return nullptr;
}
inline void Note(Ledger& l,const void* attacker,const void* kind,float damage,std::uint64_t now) noexcept {
    if(!attacker || !std::isfinite(damage) || !(damage>0.0f))return;
    l.mean=l.hits ? l.mean+kMeanAlpha*(damage-l.mean) : damage;
    ++l.hits;
    if(kind) {
        KindStat* k=nullptr;
        for(int i=0;i<l.kinds && !k;++i)if(l.kind[i].kind==kind)k=&l.kind[i];
        if(!k && l.kinds<kKinds){k=&l.kind[l.kinds++];*k=KindStat{kind,damage,0};}
        if(k){k->perHit=k->hits ? k->perHit+kKindAlpha*(damage-k->perHit) : damage;++k->hits;}
    }
    // The attacker's slot: its own, else an empty one, else the one bitten longest ago, within kProbe of its hash.
    const std::size_t s=Slot(attacker);
    AttackerStat* pick=nullptr;
    for(int i=0;i<kProbe;++i) {
        AttackerStat& a=l.att[(s+static_cast<std::size_t>(i))&(kAttackers-1)];
        if(a.object==attacker){pick=&a;break;}
        if(!pick || (pick->object && (!a.object || a.at<pick->at)))pick=&a;
    }
    if(pick->object!=attacker)*pick=AttackerStat{attacker,0.0f,now};
    pick->recent=Decayed(pick->recent,pick->at,now)+damage;pick->at=now;
}
// The kind's threat factor (1: not known yet).
inline float KindThreat(const Ledger& l,const void* kind) noexcept {
    if(!kind || !(l.mean>0.0f))return 1.0f;
    for(int i=0;i<l.kinds;++i) {
        const KindStat& k=l.kind[i];
        if(k.kind!=kind)continue;
        if(k.hits<kKindHits)return 1.0f;
        const float f=k.perHit/l.mean;
        return f<kKindMin ? kKindMin : f>kKindMax ? kKindMax : f;
    }
    return 1.0f;
}
// 1 + up to kHurtMax: how hard it has been biting this side these seconds (kHurtHits mean hits: the most).
inline float Hurting(const Ledger& l,const void* attacker,std::uint64_t now) noexcept {
    const AttackerStat* a=attacker ? FindAttacker(l,attacker) : nullptr;
    if(!a || !(l.mean>0.0f))return 1.0f;
    const float f=Decayed(a->recent,a->at,now)/(kHurtHits*l.mean);
    return 1.0f+(f>kHurtMax ? kHurtMax : f>0.0f ? f : 0.0f);
}

// --- The score: lower is the better target ---
// Its distance (the stock's own score: metres, times the enemy's +0x47C weight when the vehicle weighs them) over what
// it threatens (kind x bites x a help asked for it x the side's weight: tactical_team.h TeamWeight), plus the turn the guns need to it. An enemy no gun can hit is not
// scored (the caller leaves it out). A help target is worth kHelp times its distance: another vehicle's call.
constexpr float kHelp=2.5f,kTurnPerRad=10.0f;
struct Threat { float kind,hurting;bool help;float team=1.0f; };
inline float Score(float dist,const Threat& t,float turn) noexcept {
    float f=t.kind*t.hurting*(t.help ? kHelp : 1.0f)*t.team;
    if(!(f>0.0f) || !std::isfinite(f))f=1.0f;
    const float s=dist/f+(std::isfinite(turn) && turn>0.0f ? turn*kTurnPerRad : 0.0f);
    return std::isfinite(s) ? s : 1e30f;
}

// --- Holding a target ---
// The held one stays while it is still a target (alive, a gun reaches it, the stock's reach check passes) for at least
// kHoldMs, and after that until another's score is under kSwitch of its own: the stock searched again every few frames,
// so without it the turret flipped between two enemies of about the same distance and fired at neither.
constexpr std::uint64_t kHoldMs=1500;
constexpr float kSwitch=0.7f;
struct Held { const void* object;std::uint64_t since; };
// Whether to keep `held` (its score `heldScore`) over the best other (`bestScore`; no other: a huge one).
inline bool KeepHeld(const Held& held,bool heldValid,float heldScore,float bestScore,std::uint64_t now) noexcept {
    if(!held.object || !heldValid)return false;
    if(now-held.since<kHoldMs)return true;
    return !(bestScore<heldScore*kSwitch);
}

// --- Help: the close enemy one vehicle cannot hit ---
// A vehicle raises it for an enemy within kHelpNear m that none of its guns can hit (under its stops, inside its
// barrel); kept kHelpMs after the last raise (its search raises it again while it holds). The others take it first:
// the NPC soldiers within their reach plus their leash, the gunner seats in reach, the other vehicles at kHelp.
constexpr float kHelpNear=15.0f;
constexpr std::uint64_t kHelpMs=3000;
constexpr int kHelps=32;
struct Help { const void* enemy;const void* by;float at[3];std::uint64_t raised; };
struct HelpBoard { Help h[kHelps];int n; };
inline void Clear(HelpBoard& b) noexcept { b.n=0; }
inline bool Live(const Help& h,std::uint64_t now) noexcept { return h.enemy && now-h.raised<=kHelpMs; }
inline void Expire(HelpBoard& b,std::uint64_t now) noexcept {
    int k=0;
    for(int i=0;i<b.n;++i)if(Live(b.h[i],now))b.h[k++]=b.h[i];
    b.n=k;
}
// Raise (or refresh) the call for `enemy` at `at` by `by`. A full board drops the oldest.
inline void Raise(HelpBoard& b,const void* enemy,const void* by,const float* at,std::uint64_t now) noexcept {
    if(!enemy)return;
    Expire(b,now);
    Help* slot=nullptr;
    for(int i=0;i<b.n && !slot;++i)if(b.h[i].enemy==enemy)slot=&b.h[i];
    if(!slot && b.n<kHelps)slot=&b.h[b.n++];
    if(!slot) {
        slot=&b.h[0];
        for(int i=1;i<b.n;++i)if(b.h[i].raised<slot->raised)slot=&b.h[i];
    }
    slot->enemy=enemy;slot->by=by;slot->at[0]=at[0];slot->at[1]=at[1];slot->at[2]=at[2];slot->raised=now;
}
// Whether `enemy` is called for by anyone but `self` (the one that cannot hit it does not boost it for itself).
inline bool Wanted(const HelpBoard& b,const void* enemy,const void* self,std::uint64_t now) noexcept {
    for(int i=0;i<b.n;++i)if(b.h[i].enemy==enemy && b.h[i].by!=self && Live(b.h[i],now))return true;
    return false;
}

// --- A blast among friends ---
// A round whose blast hurts friends (the weapon's friendly-damage flag +0x8B6 set: an NPC vehicle's weapons have it
// cleared, real_driver_native.cpp PrepareNpcVehicle, so their blasts hurt the enemy side alone, payload.cpp) is held
// when a friend stands within kBlastShare of its blast radius of where it lands; that weapon is passed over for another.
constexpr float kBlastShare=1.25f;
inline bool BlastAmongFriends(float blast,bool hurtsFriends,bool friendNear) noexcept {
    return hurtsFriends && std::isfinite(blast) && blast>0.0f && friendNear;
}
inline float BlastCheckRadius(float blast) noexcept { return blast*kBlastShare; }

}  // namespace tactic
