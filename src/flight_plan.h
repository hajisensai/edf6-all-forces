// A flight's plan made before it comes in (the user, 2026-11-30: 「应该在入场前就决定怎么入场，并且分配高度速度」;
// 「一批次的飞机同时投弹竟然会互相躲避」;「没机炮的轰炸其实可以不用俯冲投弹」;「俯冲投弹的距离不够啊，如果拉长一点投弹长度
// 的话，投弹没完成就往天上避让了」). Pure (no game): support_dispatch.cpp Plan / airstrike.cpp AirRouteFor place a run's
// aircraft with it, jet_sortie.cpp MarkedRun flies its numbers, jet.cpp FlightSeparation keeps other traffic off with its
// radii; tests/flight_plan_test.cpp checks it. Any caller that flies a formation down lanes (the Arsenal Bird's escorts
// as well) takes the same pieces:
//   EntrySlot    each aircraft made where its lane starts: across by its lane (flight_spread.h LaneUnits x LaneGap: the
//                order abreast it keeps all the way, so none crosses another to reach its own), up by its layer
//   Layer        neighbouring lanes kLayerGap apart in height as well (every other lane up): two of one formation are
//                never level and 90 m apart only -- the room they keep is planned, not dodged for
//   Run kind     a dive (guns or rockets on board: their nose has to be on the line) or level (bombs only: they fall where
//                they fall from any height, so the run is flown level over the line at LevelOver)
//   DiveFloor    the lowest a dive comes to over the mark: over the lane's own ground and buildings (its profile, sampled
//                once) by kClearOverTop and the height its pull-out at the end loses at its speed and g (PullDrop), over
//                its bombs' blast (kBombLeastAlt) while it has bombs -- nothing on the line lifts it before the line's end
//   Radius       an aircraft's room by its size: a flight's others kept off by the sum of the two (spread::Mate::want)
#pragma once
#include "flight_spread.h"
#include "support_entry.h"
#include <cmath>

namespace crew {
namespace flightplan {

constexpr float kG=9.8f;
constexpr float kLayerGap=40.0f;          // m: every other lane this much higher
constexpr float kClearOverTop=25.0f;      // m over the highest ground / building its lowest keeps (jet_internal.h kMinAlt: the
                                          // ground guard never lifts it on its line)
constexpr float kFloorDip=sortie::kStrafeFloor*0.4f;   // m under its floor a dive dips before its nose is pushed up (jet_sortie.cpp
                                                       // StrafeNose; the stock 0.6 x kStrafeFloor over flat ground)
constexpr float kBombClear=14.0f;         // m over kBombLeastAlt a bomb-carrying dive's floor keeps
constexpr float kLevelLeast=150.0f;       // m over the mark: a level bomb run's least height
constexpr float kLevelOverTop=60.0f;      // m over the highest ground / building on its lane a level run keeps
constexpr float kDiveAngle=0.4636f;       // rad: the steepest a strafe's nose goes (jet_sortie.cpp kNoseDown, -0.5 / 1)
constexpr float kBombFall=14.7f;          // m/s^2: the world's gravity on a bomb (jet_sortie.cpp SortieFire, StoreLands)

// Its height layer: m over the formation's height.
inline float Layer(const spread::Place& p) noexcept {
    return (spread::Rank(p)%2) ? kLayerGap : 0.0f;
}
// Where aircraft `slot` of `count` flying lanes `gap` apart is made: the lead (slot 0) at route.from, each other across
// the heading by its lane's distance from the lead's (support_entry.h AirFormationSlot's side: +x of the heading's
// (z, -x)), up by its layer from the lead's.
inline void EntrySlot(const support::Route& route,int slot,int count,float gap,float* out) noexcept {
    const spread::Place lead{0,count,{0.0f,0.0f,0.0f}},mine{slot,count,{0.0f,0.0f,0.0f}};
    const float side=(spread::LaneUnits(mine)-spread::LaneUnits(lead))*gap;
    const float hx=route.heading[0],hz=route.heading[2];
    out[0]=route.from[0]+hz*side;
    out[1]=route.from[1]+Layer(mine)-Layer(lead);
    out[2]=route.from[2]-hx*side;
}

// A run's kind: a dive only with something aimed along the nose (guns, rockets).
inline bool LevelRun(bool hasGun,bool hasRocket) noexcept { return !hasGun && !hasRocket; }

// m a pull-out from `angle` rad down at `speed` m/s and `g` loses (a circle of radius v^2 / ((n - 1) g)).
inline float PullDrop(float speed,float g,float angle) noexcept {
    const float n=g>1.2f ? g-1.0f : 0.2f;
    return speed*speed/(n*kG)*(1.0f-std::cos(angle));
}
// The least floor a dive keeps over the mark before its pull-out is counted: the stock kStrafeFloor, kClearOverTop over
// its lane's top (`top`: its highest ground or building, m over the mark, below it negative), a bomber's blast clearance.
inline float DiveBase(float top,bool bombs) noexcept {
    float base=sortie::kStrafeFloor;
    if(top+kClearOverTop>base)base=top+kClearOverTop;
    if(bombs && sortie::kBombLeastAlt+kBombClear>base)base=sortie::kBombLeastAlt+kBombClear;
    return base;
}
// The lead (m) a dive of `run` m (half its line and settling) planned on DiveBase flies its descent with: in at
// StrafeHeight for its `preferred` lead (`over`: that height as flown, mapcmd JetOver), StrafeLead from there. The
// floor only ever rises from DiveBase, which lengthens the lead (a smaller over / floor ratio): this is its steepest.
inline float DiveLead(float base,float over,float run,float least) noexcept {
    return sortie::StrafeLead(run,over,least,sortie::kStrafeLeadMost,base);
}
// The lowest a dive comes to over the mark (StrafeHeight / StrafeLead's floor). `lead`: its descent's lead (DiveLead):
// the strafe's descent, exp(-x / lead), slopes its height over its lead, so at the floor its path is no steeper than
// base / lead, kDiveAngle at most. Its lowest (kFloorDip under the floor, where StrafeNose pushes its nose up) less its
// pull-out from that slope (PullDrop) still leaves it kClearOverTop over its lane's top (the ground guard's own kMinAlt: jet_flight.cpp Guard
// lifts nothing before the line's end), and a bomber over its bombs' blast.
inline float DiveFloor(float top,bool bombs,float speed,float g,float lead) noexcept {
    const float base=DiveBase(top,bombs);
    float angle=std::atan(base/(lead>1.0f ? lead : 1.0f));
    if(angle>kDiveAngle)angle=kDiveAngle;
    const float clear=top+kClearOverTop+kFloorDip+PullDrop(speed,g,angle);
    return clear>base ? clear : base;
}
// The height (m over the mark) a level bomb run flies at over a lane whose highest point is `top` over the mark.
inline float LevelOver(float top) noexcept {
    const float over=top+kLevelOverTop;
    return over>kLevelLeast ? over : kLevelLeast;
}
// m ahead of it a bomb let go level at `over` m and `speed` m/s lands (its fall's time at kBombFall), at most `most`.
inline float LevelThrow(float over,float speed,float most) noexcept {
    const float t=std::sqrt(2.0f*(over>0.0f ? over : 0.0f)/kBombFall),d=speed*t;
    return d<most ? d : most;
}

// An aircraft's room (m): its airframe's widest reach off its centre over the ground, measured off its collision mesh
// (pylib/aircraft_collision.py read_shape on the installed SHKTs, max hypot(x, z) over the boxes' corners), and kRoomMargin.
// Measured (m): the Arsenal Bird (SALVO_INTERCEPTOR) 101.5; the Helicarrier 40.5, the V508 carrier 38.7; the C-130
// (transport, gunship) 20.3; the bombers 19.0 (BOMBER, BOMBER501_2), 25.9 (BOMBER401: the gunship's twin), the Dreadnought
// bomber 15.2; the fighters 12.4-17.0 (INTERCEPTOR 12.4, MULTIROLE 13.0, DN_FIGHTER 14.5, DN_INTERCEPTOR 16.4, DN_DEFENDER
// 17.0); the M101 3.8, the drone 3.1. A light aircraft's room stays 15 m (most fighters under it; see kLightReach).
enum class Size { light, transport, gunship, carrier, arsenal };   // (not `small`: a Windows header macro)
constexpr float kRoomMargin=8.5f;
constexpr float kArsenalReach=101.5f,kCarrierReach=40.5f,kTransportReach=20.3f,kGunshipReach=25.9f,kLightReach=15.0f;
inline float Radius(Size s) noexcept {
    switch(s) {
    case Size::arsenal: return kArsenalReach+kRoomMargin;
    case Size::carrier: return kCarrierReach+kRoomMargin;
    case Size::gunship: return kGunshipReach+kRoomMargin;
    case Size::transport: return kTransportReach+kRoomMargin;
    default: return kLightReach;
    }
}
// m two aircraft of other flights keep at their closest approach: both rooms and a margin.
constexpr float kTrafficMargin=30.0f;
inline float TrafficWant(Size a,Size b) noexcept { return Radius(a)+Radius(b)+kTrafficMargin; }

}  // namespace flightplan
}  // namespace crew
