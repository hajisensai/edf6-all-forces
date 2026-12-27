// The streamed world's origin, moved with the players (docs/re/streamworld-re.md §14; the pure part: tests/streamworld_origin_test.cpp).
// Everything in the game is local, in float: local = world - origin. The physics world of a streamed map is +-65636 m wide,
// so a whole flight fits without a shift; past kShiftFrom from the origin floats step by 4 mm, and past the box there is no
// ground, so the host then moves the origin, for the whole room at once:
//  - PlanShift: when, and where to. Whole blocks (kShiftStep), so an offset is exact in float and everything that ends nearer
//    the origin than it was keeps its world position bit for bit. Nothing alive or parked may be left outside the new box
//    (Extent all): so nothing is ever put to sleep or rebuilt past it, and no handle dies;
//  - ShiftWanted: when it may. At kShiftFrom only with the field quiet (nothing alive but the players, no round in flight, no
//    blast wave still on its way, no call under way); kShiftUrgent times as far, before the edge of the box, with whatever is alive (it is moved too);
//  - OriginEpoch: a shift's number in its run. Every message whose positions are local says which it was read in
//    (plugin_net_logic.h OriginTag).
// No game, no Windows, no far / near names.
#pragma once
#include "streamworld_logic.h"
#include "bigworld_logic.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::streamworld {
constexpr double kShiftStep=kBlock;            // m: the origin moves by whole blocks
constexpr double kShiftFrom=32768.0;           // m from the origin (either axis) a player may be before it is moved
constexpr double kShiftRoom=2048.0;            // m: everything stays this far inside the new box
constexpr double kShiftGain=4096.0;            // m the farthest player must come nearer by: no shift back and forth

struct Extent {
    double lo[2]{},hi[2]{};
    bool any=false;
    void Add(double x,double z) noexcept {
        if(!std::isfinite(x) || !std::isfinite(z))return;
        const double p[2]={x,z};
        for(int a=0;a<2;++a){lo[a]=any ? std::min(lo[a],p[a]) : p[a];hi[a]=any ? std::max(hi[a],p[a]) : p[a];}
        any=true;
    }
    void Include(const Extent& other) noexcept {
        if(other.any){Add(other.lo[0],other.lo[1]);Add(other.hi[0],other.hi[1]);}
    }
    double Side(int axis,double centre) const noexcept {
        return any ? (std::max)(std::abs(lo[axis]-centre),std::abs(hi[axis]-centre)) : 0.;
    }
    // The farthest of it from `at` along either axis.
    double Reach(double x,double z) const noexcept {
        return any ? std::max(std::max(std::fabs(lo[0]-x),std::fabs(hi[0]-x)),std::max(std::fabs(lo[1]-z),std::fabs(hi[1]-z))) : 0.0;
    }
};

struct OriginEpoch {
    std::uint32_t epoch=0;      // 0: the mission's own origin (0, 0)
    double x=0,z=0;
    // Zero until a battle spans more than the map's initial envelope.
    std::uint32_t battleBlocks=0;
};
inline bool operator==(const OriginEpoch& a,const OriginEpoch& b) noexcept { return a.epoch==b.epoch && a.x==b.x && a.z==b.z && a.battleBlocks==b.battleBlocks; }
inline bool ValidOrigin(const OriginEpoch& o) noexcept {
    const auto whole=[](double v) noexcept { return std::isfinite(v) && std::fabs(v)<1e9 && std::floor(v/kShiftStep)*kShiftStep==v; };
    return whole(o.x) && whole(o.z) && (!o.battleBlocks || bigworld::BattleBlocks(o.battleBlocks)) &&
           (o.epoch || (o.x==0.0 && o.z==0.0 && !o.battleBlocks));
}

constexpr double kShiftUrgent=1.5;
// reach: the players' (Extent::Reach); others: alive, not players; waves: blasts travelling (blast_wave.h; the round is gone by then)
struct Field { double reach=0;int others=0,rounds=0;bool calls=false;int waves=0; };
inline bool ShiftWanted(const Field& f,double begin) noexcept {
    if(!(f.reach>begin) || f.calls)return false;
    return (!f.others && !f.rounds && !f.waves) || f.reach>begin*kShiftUrgent;
}
// Whether every one of `of` stands inside the box of the origin (x, z), with the room to spare a shift leaves.
inline bool KeepsIn(const Extent& of,double x,double z,double half) noexcept { return !of.any || of.Reach(x,z)<=half-kShiftRoom; }
enum class Shift { kStay,kMove,kNoRoom };   // kNoRoom: it would gain, but only by leaving something outside the box
// `players`: every member's (world); `all`: everything of the game that is not the ground's, the players too (world). `half`:
// the physics world's. `begin`: kShiftFrom, or a probe's smaller one.
inline Shift PlanShift(const Extent& players,const Extent& all,const OriginEpoch& now,double half,double begin,OriginEpoch* next) noexcept {
    if(!players.any || !(half>kShiftRoom))return Shift::kStay;
    const double was=players.Reach(now.x,now.z);
    if(was<=begin)return Shift::kStay;
    const double room=half-kShiftRoom;
    double to[2],open[2];   // open: with nothing but the players to keep inside
    const double cur[2]={now.x,now.z};
    for(int a=0;a<2;++a) {
        const double want=std::round(0.5*(players.lo[a]+players.hi[a])/kShiftStep)*kShiftStep;
        const double least=std::ceil((all.hi[a]-room)/kShiftStep)*kShiftStep,most=std::floor((all.lo[a]+room)/kShiftStep)*kShiftStep;
        if(all.any && least>most)return Shift::kNoRoom;
        to[a]=all.any ? std::min(std::max(want,least),most) : want;
        open[a]=want;
        // an axis already well inside is left alone: only what gains anything moves
        const double before=std::max(std::fabs(players.lo[a]-cur[a]),std::fabs(players.hi[a]-cur[a]));
        if(before<=begin)open[a]=cur[a];
        if(before<=begin && std::max(std::fabs(all.lo[a]-cur[a]),std::fabs(all.hi[a]-cur[a]))<=room)to[a]=cur[a];
    }
    // Too little gained: not yet (the player goes on, or players far apart that no origin brings nearer), unless it is the box
    // that keeps it from gaining.
    const double enough=was-std::min(kShiftGain,0.5*begin);
    if(players.Reach(to[0],to[1])>enough)return players.Reach(open[0],open[1])>enough ? Shift::kStay : Shift::kNoRoom;
    next->epoch=now.epoch+1;next->x=to[0];next->z=to[1];
    return Shift::kMove;
}
// The host's decision from one tick's reading of the players. `complete`: read whole. `put`: a player was put somewhere else
// after the shift of this same tick (one that stood outside the new box): the character's own place is written by the next
// step, so this tick's reading still has it where it no longer is, and an origin planned from it would leave the player
// outside again: put again, planned again, for ever (2026-12-22, 97 shifts in 11 s). The next tick's reading is the first true one.
struct Reading { Extent players;bool complete=false,put=false; };
inline Shift Decide(const Reading& r,const Field& f,const Extent& all,const OriginEpoch& now,double half,double begin,OriginEpoch* next) noexcept {
    if(!r.complete || r.put || !r.players.any || !ShiftWanted(f,begin))return Shift::kStay;
    return PlanShift(r.players,all,now,half,begin,next);
}
// Some script points, static city meshes and stock navigation remain in
// mission coordinates. Bring the origin home before returning to their
// neighbourhood. Away from home, leave that local rectangle outside the
// player bubble. Distinct enter and leave distances prevent ping-pong at
// the edge. These are room decisions; clients consume the normal epoch.
constexpr double kMissionNear=8*kBlock,kMissionClear=13*kBlock;
inline bool MissionNear(const Extent& players,const Extent& core,double x,double z,double margin) noexcept {
    if(!players.any || !core.any)return false;
    return players.lo[0]-x<=core.hi[0]+margin && players.hi[0]-x>=core.lo[0]-margin &&
           players.lo[1]-z<=core.hi[1]+margin && players.hi[1]-z>=core.lo[1]-margin;
}
inline void MissionSpawnOffset(const Extent& core,double& x,double& z) noexcept {
    x=z=0;
    if(!core.any)return;
    double best=1.e10;
    for(int axis=0;axis<2;++axis)for(int side:{-1,1}) {
        const double edge=side<0 ? -core.lo[axis] : core.hi[axis];
        const double offset=(std::max)(0.,std::ceil((edge+kMissionClear)/kShiftStep))*kShiftStep;
        if(offset>=best)continue;
        best=offset;x=axis ? 0. : side*offset;z=axis ? side*offset : 0.;
    }
}
inline bool MissionShiftWanted(const Extent& players,const Field& f,const OriginEpoch& now,
                               const Extent& core,double begin) noexcept {
    if(!players.any || f.calls)return false;
    const bool home=MissionNear(players,core,0,0,kMissionClear);
    // A pilot can keep flying while an ally holds the original city. The
    // stock instance transforms there still need the mission's true origin.
    // At the ordinary 32 km threshold, 60 km leaves 3 km before the least
    // permitted wall clearance. Allow another 4 km before asking to return.
    if(now.x==0. && now.z==0.)
        return (!home || f.reach>begin*1.875) && ShiftWanted(f,begin);
    return ShiftWanted(f,begin) || MissionNear(players,core,now.x,now.z,kMissionNear) ||
           (home && players.Reach(0,0)<=begin*1.75);
}
inline Shift DecideMission(const Reading& r,const Field& f,const Extent& all,const OriginEpoch& now,
                           const Extent& core,double half,double begin,OriginEpoch* next) noexcept {
    if(!core.any)return Decide(r,f,all,now,half,begin,next);
    const auto& players=r.players;
    if(!r.complete || r.put || !(half>kShiftRoom) || !MissionShiftWanted(players,f,now,core,begin))return Shift::kStay;
    const bool away=now.x!=0. || now.z!=0.;
    const bool home=MissionNear(players,core,0,0,kMissionClear);
    const bool overlap=away && MissionNear(players,core,now.x,now.z,kMissionNear);
    const bool fitsHome=KeepsIn(all,0,0,half) && KeepsIn(players,0,0,half);
    if((home || overlap) && fitsHome && players.Reach(0,0)<=begin*(home ? 1.75 : 1.)) {
        if(!away)return Shift::kStay;
        *next={now.epoch+1,0,0};
        return Shift::kMove;
    }
    // Choose an origin closest to the players subject to both the physics
    // bounds and the exclusion rectangle. On each axis only the nearest
    // lattice point and the two sides of the forbidden interval are needed.
    const double room=half-kShiftRoom;
    double choices[2][3]{};
    for(int a=0;a<2;++a) {
        const double low=all.any ? (std::min)(all.lo[a],players.lo[a]) : players.lo[a];
        const double high=all.any ? (std::max)(all.hi[a],players.hi[a]) : players.hi[a];
        const double least=std::ceil((high-room)/kShiftStep)*kShiftStep;
        const double most=std::floor((low+room)/kShiftStep)*kShiftStep;
        if(least>most)return Shift::kNoRoom;
        const double mid=.5*(players.lo[a]+players.hi[a]);
        choices[a][0]=std::clamp(std::round(mid/kShiftStep)*kShiftStep,least,most);
        choices[a][1]=std::clamp(std::floor((players.lo[a]-core.hi[a]-kMissionClear)/kShiftStep)*kShiftStep,least,most);
        choices[a][2]=std::clamp(std::ceil((players.hi[a]-core.lo[a]+kMissionClear)/kShiftStep)*kShiftStep,least,most);
    }
    OriginEpoch pick{};
    double best=1.e10,travel=1.e10;
    const double enough=players.Reach(now.x,now.z)-(std::min)(kShiftGain,begin*.5);
    for(double x:choices[0])for(double z:choices[1]) {
        const OriginEpoch candidate{now.epoch+1,x,z};
        if((x==now.x && z==now.z) || !ValidOrigin(candidate))continue;
        if(MissionNear(players,core,x,z,kMissionClear-kShiftStep*.5))continue;
        const double reach=players.Reach(x,z);
        if(!overlap && reach>enough)continue;
        const double delta=std::fabs(x-now.x)+std::fabs(z-now.z);
        if(reach>best || (reach==best && delta>=travel))continue;
        best=reach;travel=delta;pick=candidate;
    }
    if(!pick.epoch)return Shift::kNoRoom;
    *next=pick;
    return Shift::kMove;
}
constexpr double kContactMargin=kShiftRoom+2*kBlock;
constexpr double kPlayerEdge=8*kBlock;
constexpr double kMaxSafeReach=bigworld::BattleHalf(bigworld::kBattleMax)-kContactMargin;
// At most one pitch can be lost when a continuous solution is snapped
// to a valid origin. Limits are per horizontal axis, never path length.
constexpr double kGuaranteedSpan=2*kMaxSafeReach-kShiftStep;
static_assert(kGuaranteedSpan==513224.);
inline bool ContactPressure(const Extent& actors,const OriginEpoch& now,double half) noexcept {
    return actors.any && actors.Reach(now.x,now.z)>half-kContactMargin;
}

// A wide formation can dominate the maximum distance on X while every
// player is advancing on Z. A gain on Z is still real. Change only the
// pressured axes, preserve the others, and derive legal shifts from every
// actor. First choose the minimax player position, then constrain to the
// complete contact interval. If only a remote actor moved and the camera
// is already close, translate by the minimum number of whole blocks.
inline Shift AxisShift(const Extent& players,const Extent& all,const OriginEpoch& now,const Extent& mission,
                       const Field& field,double half,double begin,OriginEpoch* next) noexcept {
    const double room=half-kContactMargin;
    if(!players.any || !all.any || !(room>0.))return Shift::kStay;
    const double from[2]={now.x,now.z};
    double at[2]={now.x,now.z};
    for(int i=0;i<2;++i) {
        const double lo=(std::min)(players.lo[i],all.lo[i]),hi=(std::max)(players.hi[i],all.hi[i]);
        const double least=std::ceil((hi-room)/kShiftStep)*kShiftStep;
        const double most=std::floor((lo+room)/kShiftStep)*kShiftStep;
        if(least>most)return Shift::kNoRoom;
        const double before=players.Side(i,from[i]);
        // The other axis being wide is not a reason to move this one
        // during a fight. Apply the normal quiet/busy threshold to each.
        Field lane=field;lane.reach=before;
        if(before>=half-kPlayerEdge || (!mission.any && ShiftWanted(lane,begin))) {
            const double mid=std::round(.5*(players.lo[i]+players.hi[i])/kShiftStep)*kShiftStep;
            const double target=std::clamp(mid,least,most);
            if(players.Side(i,target)+(std::min)(kShiftGain,.5*begin)<=before)at[i]=target;
        }
        if(at[i]<least || at[i]>most)at[i]=std::clamp(from[i],least,most);
    }
    if(at[0]==now.x && at[1]==now.z)return Shift::kStay;
    const OriginEpoch candidate{now.epoch+1,at[0],at[1],now.battleBlocks};
    if(!ValidOrigin(candidate) ||
       (mission.any && (at[0]!=0. || at[1]!=0.) && MissionNear(players,mission,at[0],at[1],kMissionClear-kShiftStep*.5)))
        return Shift::kNoRoom;
    *next=candidate;
    return Shift::kMove;
}

// Keep the original fast path for a crowded fight in a single district.
// If it would strand a native object, grow the *same* worlds. Every actor
// then still executes native pre-update, physics, targeting and scripts.
// A sufficient gain is normally required. Two players flying in opposite
// directions may require more room without changing their midpoint at all.
inline Shift DecideBattle(const Reading& r,const Field& f,const Extent& all,const OriginEpoch& now,
                          const Extent& mission,double half,double begin,OriginEpoch* next) noexcept {
    static_assert(kBlock==bigworld::kBattleBlock);
    // KeepInside protects a fixed body by its own local origin, not
    // by the unit above it. A contact on the west/south side of zero
    // can thus be almost a full block closer to the edge than the actor.
    // Reserve the complete tile plus a neighbouring contact tile for a
    // moving body crossing an edge between snapshots.
    constexpr double support=2*kBlock;
    const auto plan=[&](double radius) noexcept {
        radius-=support;
        return mission.any ? DecideMission(r,f,all,now,mission,radius,begin,next)
                           : Decide(r,f,all,now,radius,begin,next);
    };
    const Shift normal=plan(half);
    if(normal==Shift::kMove){next->battleBlocks=now.battleBlocks;return normal;}
    if(!r.complete || r.put || !r.players.any || !all.any || f.calls || !ValidOrigin(now) ||
       !(half>=bigworld::kPlaceHalf && half<=bigworld::BattleHalf(bigworld::kBattleMax)))
        return normal;
    const bool edge=r.players.Reach(now.x,now.z)>=half-kPlayerEdge;
    const bool contact=ContactPressure(all,now,half);
    const unsigned was=static_cast<unsigned>(std::floor(half/kBlock));
    const bool outer=contact || r.players.Reach(now.x,now.z)>=bigworld::BattleHalf(bigworld::kBattleInner)-kPlayerEdge;
    const unsigned limit=outer ? bigworld::kBattleMax : bigworld::kBattleInner;
    // A second axis with a useful precision gain remains actionable
    // when the other axis dominates the radius or is pinned by a squad.
    if(edge || contact || (!mission.any && ShiftWanted(f,begin))) {
        // Expand in place first if it saves a close camera from having
        // to move solely because a remote squad approached the border.
        if(contact && !edge && was<bigworld::kBattleMax && f.reach<=begin) {
            const unsigned reserve=(std::min)(was+32u,bigworld::kBattleMax);
            const double reach=bigworld::BattleHalf(reserve)-kContactMargin;
            if(all.Reach(now.x,now.z)<=reach && r.players.Reach(now.x,now.z)<=reach) {
                *next={now.epoch+1,now.x,now.z,reserve};
                return Shift::kMove;
            }
        }
        // An advancing pilot blocked by the rear needs a larger box,
        // not a step back towards the rear followed by another rebase.
        if(was>=limit || normal!=Shift::kNoRoom) {
            const auto independent=AxisShift(r.players,all,now,mission,f,half,begin,next);
            if(independent==Shift::kMove)return independent;
            if(was>=bigworld::kBattleMax && independent==Shift::kNoRoom)return independent;
        }
    }
    if(normal!=Shift::kNoRoom && !edge && !contact)return normal;
    // A few more kilometres of origin gain do not justify coarser
    // game-side coordinates. Keep both ends in the inner tier while
    // the players have room. Once extended, target the same precision
    // for the local players before they reach the inner float edge.
    if(was>=limit)return normal;
    unsigned blocks=(std::min)(was+32u,limit);
    for(;;) {
        const double enlarged=bigworld::BattleHalf(blocks);
        if(plan(enlarged)==Shift::kMove && KeepsIn(all,next->x,next->z,enlarged-support) &&
           KeepsIn(r.players,next->x,next->z,enlarged-support)) {
            next->battleBlocks=blocks;
            return Shift::kMove;
        }
        if((edge || contact) && KeepsIn(all,now.x,now.z,enlarged-support) && KeepsIn(r.players,now.x,now.z,enlarged-support)) {
            *next={now.epoch+1,now.x,now.z,blocks};
            return Shift::kMove;
        }
        if(blocks==limit)return normal;
        blocks=limit;
    }
}
// Only needed on a proposed rebase. The registered projectile roster
// includes direct hits, fuses and guided rounds. Cover the current sweep
// plus one more step at this tick's cadence (at least two 60 Hz steps).
// Clip only at the old usable edge. A returning shot can start outside
// that square and enter it before the host publishes the next origin.
struct FlightBounds {
    Extent sweep;
    // At the final lattice pitches no part of a projectile may be
    // trimmed to the old window to manufacture a feasible origin.
    Extent completeSweep;
    unsigned seen=0,inside=0;
    double seconds=2./60.;
    void Cadence(double tick) noexcept {
        if(std::isfinite(tick))seconds=2.*std::clamp(tick,1./60.,.25);
    }
    bool Add(const OriginEpoch& now,double half,const float* p,const float* v,const float* a,float radius,
             const float* previous=nullptr) noexcept {
        ++seen;
        const double edge=half-bigworld::kStreamMargin;
        if(!(edge>0.) || !std::isfinite(radius))return false;
        double pad[2],end[2];
        for(int i=0;i<2;++i) {
            const int j=2*i;
            if(!std::isfinite(p[j]) || !std::isfinite(v[j]) || !std::isfinite(a[j]) ||
               (previous && !std::isfinite(previous[j])))return false;
            // 0x234AA7 first updates velocity and then advances from
            // +B80 with the new velocity (semi-implicit Euler).
            pad[i]=std::abs(double(radius))+std::abs(double(a[j]))*seconds*seconds;
            end[i]=double(p[j])+v[j]*seconds;
        }
        const double firstX=previous ? previous[0] : p[0],firstZ=previous ? previous[2] : p[2];
        completeSweep.Add(now.x+(std::min)(firstX,(std::min)(double(p[0]),end[0]))-pad[0],
                          now.z+(std::min)(firstZ,(std::min)(double(p[2]),end[1]))-pad[1]);
        completeSweep.Add(now.x+(std::max)(firstX,(std::max)(double(p[0]),end[0]))+pad[0],
                          now.z+(std::max)(firstZ,(std::max)(double(p[2]),end[1]))+pad[1]);
        // The same time interval must intersect both axes. In type 0
        // the pending sweep may span multiple simulation steps when
        // +BC4 suppressed the previous contact dispatch.
        const auto include=[&](const float* from,const double* to) noexcept {
            double past=0.,future=1.,delta[2];
            for(int i=0;i<2;++i) {
                const double start=from[2*i],bound=half+pad[i];
                delta[i]=to[i]-start;
                if(delta[i]==0.) {
                    if(std::abs(start)>bound)return false;
                } else {
                    const double enter=(-bound-start)/delta[i],leave=(bound-start)/delta[i];
                    past=(std::max)(past,(std::min)(enter,leave));
                    future=(std::min)(future,(std::max)(enter,leave));
                    if(past>future)return false;
                }
            }
            double lo[2],hi[2];
            for(int i=0;i<2;++i) {
                const double first=from[2*i]+delta[i]*past,last=from[2*i]+delta[i]*future;
                lo[i]=std::clamp((std::min)(first,last)-pad[i],-edge,edge);
                hi[i]=std::clamp((std::max)(first,last)+pad[i],-edge,edge);
            }
            sweep.Add(now.x+lo[0],now.z+lo[1]);
            sweep.Add(now.x+hi[0],now.z+hi[1]);
            return true;
        };
        bool covered=include(p,end);
        if(previous && (previous[0]!=p[0] || previous[2]!=p[2])) {
            const double at[2]={p[0],p[2]};
            covered=include(previous,at) || covered;
            covered=include(previous,end) || covered;
        }
        inside+=covered;
        return true;
    }
};

// Keep the preferred player origin if the broadphase can grow enough.
// At the precision ceiling find the nearest legal per-axis translation.
// Neither the previously covered flight segment nor the support under
// any current actor can be sacrificed for a shorter player coordinate.
inline bool ProtectFlight(const Extent& all,const Extent& players,const Extent& mission,
                          const FlightBounds& flight,const OriginEpoch& now,double half,OriginEpoch& to) noexcept {
    if(!flight.sweep.any || (now.x==to.x && now.z==to.z))return true;
    const double needed=flight.sweep.Reach(to.x,to.z);
    const double selected=to.battleBlocks ? bigworld::BattleHalf(to.battleBlocks) : half;
    if(needed<=selected-bigworld::kStreamMargin)return true;
    if(half<bigworld::kPlaceHalf || !all.any)return false;
    const double desired=std::ceil(needed/kBlock);
    if(desired<=bigworld::kBattleMax) {
        to.battleBlocks=(std::max)(bigworld::kBattleMin,static_cast<unsigned>(desired));
        return ValidOrigin(to);
    }
    constexpr double shellRoom=bigworld::kBattleMax*kBlock;
    double pos[2]={to.x,to.z};
    for(int i=0;i<2;++i) {
        const double least=(std::max)(all.hi[i]-kMaxSafeReach,flight.sweep.hi[i]-shellRoom);
        const double most=(std::min)(all.lo[i]+kMaxSafeReach,flight.sweep.lo[i]+shellRoom);
        const double lower=std::ceil(least/kBlock)*kBlock,upper=std::floor(most/kBlock)*kBlock;
        if(lower>upper)return false;
        pos[i]=std::clamp(pos[i],lower,upper);
    }
    const OriginEpoch candidate{to.epoch,pos[0],pos[1],bigworld::kBattleMax};
    if(!ValidOrigin(candidate) || !KeepsIn(players,pos[0],pos[1],bigworld::BattleHalf(bigworld::kBattleMax)-2*kBlock) ||
       (mission.any && (pos[0]!=0. || pos[1]!=0.) && MissionNear(players,mission,pos[0],pos[1],kMissionClear-kShiftStep*.5)) ||
       (now.x==pos[0] && now.z==pos[1] && now.battleBlocks==bigworld::kBattleMax))return false;
    to=candidate;
    return true;
}
// Explicit offline observation only. A natural crossing may have no
// projectile in flight at the exact instants of its normal rebases.
// While stationary choose the safest neighbouring origin. Never expand
// or relax the world, the contact margin or the protected shot sweep.
inline bool RoundObservation(const Extent& all,const FlightBounds& flight,const OriginEpoch& now,
                              double half,OriginEpoch& next) noexcept {
    if(!all.any || !flight.inside || !flight.sweep.any || !ValidOrigin(now) ||
       !now.battleBlocks || half!=bigworld::BattleHalf(now.battleBlocks))return false;
    double best=-1.;
    for(int axis=0;axis<2;++axis)for(int sign:{-1,1}) {
        const double step=sign*kShiftStep;
        const OriginEpoch to{now.epoch+1,now.x+(axis ? 0. : step),now.z+(axis ? step : 0.),now.battleBlocks};
        if(!ValidOrigin(to))continue;
        const double room=(std::min)(half-kContactMargin-all.Reach(to.x,to.z),
                                     half-bigworld::kStreamMargin-flight.sweep.Reach(to.x,to.z));
        if(room>=0. && room>best){best=room;next=to;}
    }
    return best>=0.;
}

// What is added to a local position: old origin - new.
inline void ShiftOffset(const OriginEpoch& from,const OriginEpoch& to,float out[4]) noexcept {
    out[0]=static_cast<float>(from.x-to.x);out[1]=0.0f;out[2]=static_cast<float>(from.z-to.z);out[3]=0.0f;
}
}  // namespace crew::streamworld
