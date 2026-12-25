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
    // The farthest of it from `at` along either axis.
    double Reach(double x,double z) const noexcept {
        return any ? std::max(std::max(std::fabs(lo[0]-x),std::fabs(hi[0]-x)),std::max(std::fabs(lo[1]-z),std::fabs(hi[1]-z))) : 0.0;
    }
};

struct OriginEpoch {
    std::uint32_t epoch=0;      // 0: the mission's own origin (0, 0)
    double x=0,z=0;
};
inline bool operator==(const OriginEpoch& a,const OriginEpoch& b) noexcept { return a.epoch==b.epoch && a.x==b.x && a.z==b.z; }
inline bool ValidOrigin(const OriginEpoch& o) noexcept {
    const auto whole=[](double v) noexcept { return std::isfinite(v) && std::fabs(v)<1e9 && std::floor(v/kShiftStep)*kShiftStep==v; };
    return whole(o.x) && whole(o.z) && (o.epoch || (o.x==0.0 && o.z==0.0));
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
// What is added to a local position: old origin - new.
inline void ShiftOffset(const OriginEpoch& from,const OriginEpoch& to,float out[4]) noexcept {
    out[0]=static_cast<float>(from.x-to.x);out[1]=0.0f;out[2]=static_cast<float>(from.z-to.z);out[3]=0.0f;
}
}  // namespace crew::streamworld
