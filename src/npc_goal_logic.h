// The friendly squads' own goals (the user, 2026-12-14: 「我打算给ai做一个"固定ai"」「在ai自己有目标任务（动态的）」
// 「这个目标会在你操作npc的时候优先执行你的操作」; docs/plans/feature-2026-12-14-npc-goal.md, whose rule table this file is):
// a squad has a goal of its own that changes with the battle, and the player's order goes over it while there is one.
// Pure: no game, no Windows, no clock of its own (the caller's ms). src/npcai.cpp drives it for the infantry squads,
// src/npcpost.cpp for the ground vehicles; tests/npc_goal_logic_test.cpp checks it offline; sim/ follows the same table.
//
// Two layers:
//  - the base: what the mission, a reinforcement call or the commander gave the squad (follow its player, hold a point,
//    advance along points, escort a unit, hunt), or none (a free squad of its own);
//  - the current goal: picked from the base and the battle every kThinkMs (Step), with hysteresis (Pick's rules below).
// Effective: the player's order when there is one (any order but Order::none), else the current goal's command. While
// the player commands, Step still runs (the base's progress, the battle's picks) but drives nothing; on release the squad
// takes the newest goal, never one already gone by (Progress skips points left behind).
#pragma once
#include "mapcmd_logic.h"
#include <cmath>
#include <cstdint>

namespace npcgoal {
// none: no goal (a script's squad, one this machine does not run). follow: its player's (the recruited default: the
// squad does exactly what it did before goals). hold: guard `at` (enemies inside `radius` met, back to the point once
// clear). advance: to `at` fighting what it meets (an attack-move), the base's next point once there. escort: guard
// round the escorted unit's position. hunt: attack-move on the nearest enemy group. support: attack-move to a friendly
// squad under pressure. regroup: move (pushing on) to calm friends or the base's anchor, after losses.
enum class Kind : std::uint8_t { none, follow, hold, advance, escort, hunt, support, regroup };
inline constexpr Kind kLastKind=Kind::regroup;
inline constexpr bool Valid(Kind k) noexcept { return static_cast<std::uint8_t>(k)<=static_cast<std::uint8_t>(kLastKind); }
inline const char* Name(Kind k) noexcept {
    switch(k) {
    case Kind::follow: return "follow";
    case Kind::hold: return "hold";
    case Kind::advance: return "advance";
    case Kind::escort: return "escort";
    case Kind::hunt: return "hunt";
    case Kind::support: return "support";
    case Kind::regroup: return "regroup";
    case Kind::none: break;
    }
    return "none";
}

// The rule table's numbers (docs/plans/feature-2026-12-14-npc-goal.md §2; sim/ uses the same).
inline constexpr std::uint64_t kThinkMs=1000;   // a Step at most this often
inline constexpr std::uint64_t kDwellMs=5000;   // a dynamic pick (hunt / support) held at least this long
inline constexpr float kHoldRadius=30.0f;       // m: a hold's / an advance point's default radius
inline constexpr float kHuntRange=200.0f;       // m: the enemy groups a squad looks at (from its top)
inline constexpr float kEngageRange=60.0f;      // m: an enemy this near: the squad is engaged
inline constexpr float kGroupRadius=40.0f;      // m: threats this near a group's centre join it
inline constexpr float kHuntKeep=1.3f;          // the hunted group kept while within this share of the nearest's distance
inline constexpr float kPressureRange=60.0f;    // m: the enemies weighed on a friendly squad (Pressure)
inline constexpr float kSupportEnter=1.0f;      // a friend's pressure that calls for support
inline constexpr float kSupportLeave=0.4f;      // ...and below which the support ends
inline constexpr float kSupportRange=200.0f;    // m: friends this near are helped
inline constexpr float kSupportKeepRange=250.0f;// m: a friend being helped stays one this near
inline constexpr float kSupportStrength=0.6f;   // its own strength needed to go and help
inline constexpr float kRegroupEnter=0.35f;     // strength under which it regroups
inline constexpr float kRegroupLeave=0.6f;      // strength from which it stops regrouping
inline constexpr float kRegroupRange=400.0f;    // m: calm friends this near are regrouped on
inline constexpr float kRegroupArrive=20.0f;    // m: at its regroup point
inline constexpr std::uint64_t kRegroupRestMs=15000;   // calm at the point this long: regrouped (strength rebased)
inline constexpr float kLeashExtra=120.0f;      // m: an anchored base's reach past its radius (ini NpcGoalLeash, Context::leash)
inline constexpr float kRetargetM=20.0f;        // m: a goal point moved less than this is the same goal (not re-issued)
inline constexpr unsigned kRouteMost=8;         // an advance's points at most
inline constexpr unsigned kGroupsMost=8;        // enemy groups summarised at most
// A hold's param: kHome, the spot a free squad stands on with nothing else to do (not a point it was given).
inline constexpr std::uint32_t kHome=1u;

inline float Horiz(const float* a,const float* b) noexcept {
    const float x=a[0]-b[0],z=a[2]-b[2];return std::sqrt(x*x+z*z);
}
inline void Copy(float* to,const float* from) noexcept { to[0]=from[0];to[1]=from[1];to[2]=from[2]; }

struct Goal { Kind kind=Kind::none; float at[3]{}; float radius=0.0f; std::uint32_t param=0; };
// The base. hold: at[0]; advance: at[0..n-1] in order, `next` the one it is on (n: all reached, it holds the last);
// escort: the unit is the caller's (Context::escort*); hunt: none.
struct Base { Kind kind=Kind::none; unsigned n=0,next=0; float at[kRouteMost][3]{}; float radius=kHoldRadius; std::uint32_t param=0; };

inline Base FollowBase() noexcept { Base b;b.kind=Kind::follow;return b; }
inline Base HoldBase(const float* at,float radius=kHoldRadius) noexcept {
    Base b;b.kind=Kind::hold;b.n=1;Copy(b.at[0],at);b.radius=radius>0.0f ? radius : kHoldRadius;return b;
}
// An advance along `n` points (at most kRouteMost; none: an empty base).
inline Base AdvanceBase(const float (*at)[3],unsigned n,float radius=kHoldRadius) noexcept {
    Base b;if(!n)return b;
    b.kind=Kind::advance;b.n=n>kRouteMost ? kRouteMost : n;b.radius=radius>0.0f ? radius : kHoldRadius;
    for(unsigned i=0;i<b.n;++i)Copy(b.at[i],at[i]);
    return b;
}
inline Base EscortBase(float radius=kHoldRadius) noexcept { Base b;b.kind=Kind::escort;b.radius=radius>0.0f ? radius : kHoldRadius;return b; }
inline Base HuntBase() noexcept { Base b;b.kind=Kind::hunt;return b; }
// Whether `b` is one a caller may set (finite points, a kind a base takes, its count in range).
inline bool BaseValid(const Base& b) noexcept {
    if(b.kind==Kind::support || b.kind==Kind::regroup || !Valid(b.kind) || b.n>kRouteMost || b.next>b.n ||
       !(b.radius>0.0f) || !std::isfinite(b.radius))return false;
    if((b.kind==Kind::hold || b.kind==Kind::advance) && !b.n)return false;
    for(unsigned i=0;i<b.n;++i)for(float f:b.at[i])if(!std::isfinite(f) || std::fabs(f)>1.0e6f)return false;
    return true;
}

// Another friendly squad as the caller sees it: its key (any nonzero id of the caller's), where it is, its pressure;
// `follows`: it follows a player (a recruited squad: that player looks after it, so only an anchored squad whose leash
// reaches it helps it, Pick rule 3).
struct Friend { std::uint32_t key=0; float at[3]{}; float pressure=0.0f; bool follows=false; };
// An enemy group near the squad: its centre (weighted), its weight (Threat weights summed), its nearest member's
// distance from the squad.
struct Group { float at[3]{}; float weight=0.0f; float nearest=0.0f; };
// A friend's pressure: the enemy weight within kPressureRange of it over its members alive (a large enemy weighs 3,
// npcai.cpp ThreatsNear), +0.5 when one of them was hurt within the last 5 s.
inline float Pressure(float enemyWeight,int alive,bool hurtLately) noexcept {
    return enemyWeight/static_cast<float>(alive>0 ? alive : 1)+(hurtLately ? 0.5f : 0.0f);
}
// The threats round the squad (positions, weights) summarised into groups, in the threats' order: each joins the
// first group whose centre is within kGroupRadius, else starts one (kGroupsMost full: it joins the nearest). `self`
// for each group's nearest member. How many groups.
inline int Groups(const float (*pos)[3],const float* weight,int n,const float* self,Group* out,int most) noexcept {
    int g=0;
    if(most>static_cast<int>(kGroupsMost))most=static_cast<int>(kGroupsMost);
    for(int i=0;i<n;++i) {
        const float w=weight[i]>0.0f ? weight[i] : 1.0f;
        int k=-1;float best=0.0f;
        for(int j=0;j<g;++j) {
            const float d=Horiz(out[j].at,pos[i]);
            if(d<=kGroupRadius){k=j;break;}
            if(g>=most && (k<0 || d<best)){k=j;best=d;}
        }
        const float d=Horiz(self,pos[i]);
        if(k<0) {
            if(g>=most)continue;
            k=g++;out[k]=Group{};Copy(out[k].at,pos[i]);out[k].weight=w;out[k].nearest=d;continue;
        }
        Group& e=out[k];
        const float t=e.weight+w;
        for(int c=0;c<3;++c)e.at[c]=(e.at[c]*e.weight+pos[i][c]*w)/t;
        e.weight=t;
        if(d<e.nearest)e.nearest=d;
    }
    return g;
}
inline bool Engaged(const Group* g,int n) noexcept {
    for(int i=0;i<n;++i)if(g[i].nearest<=kEngageRange)return true;
    return false;
}
// Any group whose centre is within `r` of `at`.
inline bool EnemyNear(const Group* g,int n,const float* at,float r) noexcept {
    for(int i=0;i<n;++i)if(Horiz(g[i].at,at)<=r)return true;
    return false;
}

// What Step reads. power: its members' health summed now (the living ones). engaged: Engaged(groups). escortAlive /
// escortAt: the escorted unit (an escort base's). leash: an anchored base's reach past its radius (Anchor).
struct Context {
    float leash=kLeashExtra;
    std::uint64_t ms=0;
    float at[3]{};
    float power=0.0f;
    bool engaged=false;
    const Friend* friends=nullptr; int friendCount=0;
    const Group* groups=nullptr; int groupCount=0;
    bool escortAlive=false; float escortAt[3]{};
};
// A squad's goal state (the caller keeps one a squad). ref: the power its strength is measured against (the most it
// had since the last regroup); home: where a free squad stands with nothing to do (set when it falls idle).
struct State {
    Base base{};
    Goal current{};
    std::uint64_t since=0,thought=0,restSince=0;
    float ref=0.0f;
    bool regrouping=false,homeSet=false;
    float home[3]{};
    std::uint32_t supportKey=0;
};
inline void SetBase(State& s,const Base& b) noexcept {
    s.base=b;s.current=Goal{};s.since=0;s.thought=0;s.regrouping=false;s.restSince=0;s.supportKey=0;s.homeSet=false;
}
// The room's origin moved by `off` (origin_shift.h; told by the state's holder): its points with it. A follow has none (at
// stays 0: Changed compares it).
inline void MoveOrigin(State& s,const float* off) noexcept {
    const auto move=[off](float* p) noexcept { for(int i=0;i<3;++i)p[i]+=off[i]; };
    for(unsigned i=0;i<s.base.n && i<kRouteMost;++i)move(s.base.at[i]);
    if(s.current.kind!=Kind::none && s.current.kind!=Kind::follow)move(s.current.at);
    if(s.homeSet)move(s.home);
}
inline float Strength(const State& s,float power) noexcept { return s.ref>0.0f ? power/s.ref : 1.0f; }
inline bool Due(const State& s,std::uint64_t ms) noexcept { return !s.thought || ms-s.thought>=kThinkMs; }
inline bool Dynamic(Kind k) noexcept { return k==Kind::hunt || k==Kind::support; }
// Whether the base lets the battle pick (support / regroup): not a follow (the player's own squads keep with the
// player, as before goals) and not an escort (it stays with its unit).
inline bool Free(Kind base) noexcept { return base!=Kind::follow && base!=Kind::escort; }

// An anchored base's anchor and its leash (the reach its dynamic goals stay inside, and past which it goes back): a hold's
// point, an advance's point it is on (its last once all are done); radius the base's plus c.leash. None (false) for
// follow, escort (they keep with their unit), hunt and none (free: no point of their own).
inline bool Anchor(const Base& b,const Context& c,float* at,float* reach) noexcept {
    if(b.kind==Kind::hold && b.n)Copy(at,b.at[0]);
    else if(b.kind==Kind::advance && b.n)Copy(at,b.at[b.next<b.n ? b.next : b.n-1]);
    else return false;
    *reach=b.radius+(c.leash>0.0f && std::isfinite(c.leash) ? c.leash : 0.0f);
    return true;
}
// The base's progress (an advance's points): the point it is on is done once the squad is within the base's radius of
// it with no enemy group within that radius of it, or gone by (the squad already nearer the following point than this
// one is: never walked back to). An escort whose unit is gone becomes a hold where the unit was last.
inline void Progress(State& s,const Context& c) noexcept {
    Base& b=s.base;
    if(b.kind==Kind::advance) {
        while(b.next<b.n) {
            const float* p=b.at[b.next];
            const bool reached=Horiz(c.at,p)<=b.radius && !EnemyNear(c.groups,c.groupCount,p,b.radius);
            const bool passed=b.next+1<b.n && Horiz(c.at,b.at[b.next+1])<Horiz(p,b.at[b.next+1]);
            if(!reached && !passed)break;
            ++b.next;
        }
    } else if(b.kind==Kind::escort && !c.escortAlive) {
        const float* last=s.current.kind==Kind::escort ? s.current.at : c.at;
        float at[3];Copy(at,last);
        const float r=b.radius;
        b=HoldBase(at,r);
    }
}
// Where a regrouping squad goes: the nearest calm friend (pressure under kSupportLeave) within kRegroupRange, else the
// base's anchor (a hold's point, an advance's last reached point or its first, the escorted unit), else its home, else
// where it stands.
inline void RegroupPoint(const State& s,const Context& c,float* out) noexcept {
    int best=-1;float bestD=kRegroupRange;
    for(int i=0;i<c.friendCount;++i) {
        const Friend& f=c.friends[i];
        if(f.pressure>=kSupportLeave)continue;
        const float d=Horiz(c.at,f.at);
        if(d<=bestD){best=i;bestD=d;}
    }
    if(best>=0){Copy(out,c.friends[best].at);return;}
    const Base& b=s.base;
    if(b.kind==Kind::hold){Copy(out,b.at[0]);return;}
    if(b.kind==Kind::advance){Copy(out,b.at[b.next>0 ? b.next-1 : 0]);return;}
    if(b.kind==Kind::escort && c.escortAlive){Copy(out,c.escortAt);return;}
    Copy(out,s.homeSet ? s.home : c.at);
}

// The goal the rules want now (pure; the state read only for its hysteresis), in their order:
//  1. follow base: follow.
//  2. regrouping (Step's flag): regroup at RegroupPoint.
//  3. a Free base, strength >= kSupportStrength, not out of its leash (an anchored base: the squad within Anchor's reach
//     of the anchor): the friend it supports still under kSupportLeave-or-more pressure within kSupportKeepRange; else,
//     not engaged, the friend under the most pressure >= kSupportEnter within kSupportRange (a tie: the nearer): support
//     at that friend. Either one, for an anchored base, within the reach of the anchor; a friend that follows a player
//     only for an anchored base (whose reach it is in), never for a free one.
//  4. hold base: hold its point. advance: advance to its next point, hold the last once all are done. escort: escort
//     the unit's position (gone: Progress made it a hold).
//  5. hunt base or none: the nearest enemy group (by its nearest member) within kHuntRange, the one hunted kept while
//     within kHuntKeep of that distance: hunt its centre. None: hold home (kHome). (No anchor reaches here: a hold and
//     an advance never hunt, rule 4.)
inline Goal Pick(const State& s,const Context& c) noexcept {
    const Base& b=s.base;
    Goal g;
    if(b.kind==Kind::follow){g.kind=Kind::follow;return g;}
    if(s.regrouping){g.kind=Kind::regroup;RegroupPoint(s,c,g.at);g.radius=kRegroupArrive;return g;}
    float anchor[3],reach=0.0f;
    const bool anchored=Anchor(b,c,anchor,&reach);
    const auto may=[&](const Friend& f) noexcept { return anchored ? Horiz(anchor,f.at)<=reach : !f.follows; };
    if(Free(b.kind) && Strength(s,c.power)>=kSupportStrength && !(anchored && Horiz(c.at,anchor)>reach)) {
        int pick=-1;
        if(s.current.kind==Kind::support)
            for(int i=0;i<c.friendCount;++i) {
                const Friend& f=c.friends[i];
                if(f.key==s.supportKey && f.pressure>=kSupportLeave && Horiz(c.at,f.at)<=kSupportKeepRange && may(f)){pick=i;break;}
            }
        if(pick<0 && !c.engaged) {
            float bestP=0.0f,bestD=0.0f;
            for(int i=0;i<c.friendCount;++i) {
                const Friend& f=c.friends[i];
                const float d=Horiz(c.at,f.at);
                if(f.pressure<kSupportEnter || d>kSupportRange || !may(f))continue;
                if(pick<0 || f.pressure>bestP || (f.pressure==bestP && d<bestD)){pick=i;bestP=f.pressure;bestD=d;}
            }
        }
        if(pick>=0){g.kind=Kind::support;Copy(g.at,c.friends[pick].at);g.radius=kHoldRadius;g.param=c.friends[pick].key;return g;}
    }
    switch(b.kind) {
    case Kind::hold:g.kind=Kind::hold;Copy(g.at,b.at[0]);g.radius=b.radius;return g;
    case Kind::advance:
        if(b.next<b.n){g.kind=Kind::advance;Copy(g.at,b.at[b.next]);}
        else{g.kind=Kind::hold;Copy(g.at,b.at[b.n-1]);}
        g.radius=b.radius;return g;
    case Kind::escort:
        if(c.escortAlive){g.kind=Kind::escort;Copy(g.at,c.escortAt);g.radius=b.radius;return g;}
        break;
    default:break;
    }
    int pick=-1;float best=kHuntRange;
    for(int i=0;i<c.groupCount;++i)if(c.groups[i].nearest<=best){pick=i;best=c.groups[i].nearest;}
    if(pick>=0 && s.current.kind==Kind::hunt)
        for(int i=0;i<c.groupCount;++i)
            if(Horiz(c.groups[i].at,s.current.at)<=kGroupRadius && c.groups[i].nearest<=best*kHuntKeep && c.groups[i].nearest<=kHuntRange){pick=i;break;}
    if(pick>=0){g.kind=Kind::hunt;Copy(g.at,c.groups[pick].at);g.radius=kGroupRadius;return g;}
    g.kind=Kind::hold;g.param=kHome;g.radius=kHoldRadius;
    Copy(g.at,s.homeSet ? s.home : c.at);
    return g;
}

// Whether `b` differs from `a` enough to be re-issued: another kind or param, or its point moved kRetargetM or more.
inline bool Changed(const Goal& a,const Goal& b) noexcept {
    return a.kind!=b.kind || a.param!=b.param || Horiz(a.at,b.at)>=kRetargetM;
}

// One think (call when Due; the caller may call it every frame, it does nothing between): the strength's reference,
// regrouping in and out, the base's progress, the pick, the dwell. True when the current goal changed (the caller
// re-issues its command).
//  - ref: the power the first time, then the most power seen (a merge raises it).
//  - regroup: in when a Free base's strength falls under kRegroupEnter; out when it is back to kRegroupLeave, or once
//    the squad has stood calm (not engaged) within kRegroupArrive of its regroup point for kRegroupRestMs: regrouped,
//    the reference rebased on the power it has now (a smaller squad, whole again). A follow / escort base never regroups.
//  - dwell: a switch into or out of hunt / support (but into regroup, or a base change) waits until the current goal
//    has been held kDwellMs; meanwhile the current goal stays as it was. Not for an anchored base out of its leash
//    (the squad farther than Anchor's reach from the anchor): it goes back at once.
//  - the same kind and param with its point moved under kRetargetM: kept as it was (no re-issue).
inline bool Step(State& s,const Context& c) noexcept {
    if(!Due(s,c.ms))return false;
    s.thought=c.ms;
    if(s.ref<=0.0f || c.power>s.ref)s.ref=c.power;
    if(!Free(s.base.kind))s.regrouping=false;
    else if(!s.regrouping && Strength(s,c.power)<kRegroupEnter){s.regrouping=true;s.restSince=0;}
    Progress(s,c);
    Goal want=Pick(s,c);
    if(s.regrouping) {
        if(Strength(s,c.power)>=kRegroupLeave)s.regrouping=false;
        else if(!c.engaged && Horiz(c.at,want.at)<=kRegroupArrive) {
            if(!s.restSince)s.restSince=c.ms;
            else if(c.ms-s.restSince>=kRegroupRestMs){s.regrouping=false;s.ref=c.power;}
        } else s.restSince=0;
        if(!s.regrouping){s.restSince=0;want=Pick(s,c);}
    }
    const Goal was=s.current;
    float anchor[3],reach=0.0f;
    const bool leashed=Anchor(s.base,c,anchor,&reach) && Horiz(c.at,anchor)>reach;
    if(was.kind!=Kind::none && want.kind!=was.kind && want.kind!=Kind::regroup && was.kind!=Kind::regroup && !leashed &&
       (Dynamic(want.kind) || Dynamic(was.kind)) && c.ms-s.since<kDwellMs)return false;
    // Fallen idle (a hold at home): its home is where it stands now, unless it was already idle there.
    if(want.kind==Kind::hold && want.param==kHome && !(was.kind==Kind::hold && was.param==kHome && s.homeSet)) {
        Copy(s.home,c.at);s.homeSet=true;Copy(want.at,c.at);
    }
    if(want.kind!=was.kind)s.since=c.ms;
    if(want.kind==Kind::support)s.supportKey=want.param;
    if(was.kind!=Kind::none && !Changed(was,want))return false;
    s.current=want;
    return true;
}

// The command a goal is carried out as (the squads' / vehicles' existing order paths): follow and none the unit's
// default (Order::none: a recruited squad follows its player); hold and escort a guard of the point; advance, hunt and
// support an attack-move; regroup a move (pushes on: mapcmd_logic.h MoveRushes).
inline mapcmd::Command CommandOf(const Goal& g) noexcept {
    mapcmd::Command c{mapcmd::Order::none,{0.0f,0.0f,0.0f}};
    switch(g.kind) {
    case Kind::hold: case Kind::escort:c.order=mapcmd::Order::guard;break;
    case Kind::advance: case Kind::hunt: case Kind::support:c.order=mapcmd::Order::attackMove;break;
    case Kind::regroup:c.order=mapcmd::Order::move;break;
    default:return c;
    }
    Copy(c.at,g.at);
    return c;
}
// The priority: the player's order whenever there is one (anything but Order::none), else the goal's.
inline bool PlayerDrives(const mapcmd::Command& player) noexcept { return player.order!=mapcmd::Order::none; }
inline mapcmd::Command Effective(const mapcmd::Command& player,const Goal& goal) noexcept {
    return PlayerDrives(player) ? player : CommandOf(goal);
}
}  // namespace npcgoal
