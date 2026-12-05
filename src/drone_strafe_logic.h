#pragma once
// An Arsenal Bird's M101 strafing its mother's marked line while the mother circles (the decision board pr451-0315c863,
// 2026-11-30: 「M101 沿标记线直线扫射；母机绕圈时子机直飞扫射；进场距离不够先拉开再折返」). Pure geometry, in the line's
// frame as src/strike_path.h (`along` m along it from the mark, `cross` m beside it toward +side); jet_sortie.cpp
// DroneStrafe flies it, tests/drone_strafe_test.cpp flies it offline.
//   open    too little room to come in straight (launched near or past the line's start, or just off a run): away the
//           reverse way on a lane kOpenLanes turn radii beside the line until its run-in is long enough again
//   in      onto the line from there (strike::CaptureCourse), level at its run-in height
//   strafe  its nose on the point its lead on along the line, guns on the band (strike::NextLeg, strike::OnBand)
//   over    past the line's end: one run done; while its mother still circles it opens again for the next
// So a drone never turns its nose down onto the line from a turn: the strafe always starts straight on it.
#include "strike_path.h"
#include <cstdint>

namespace crew {
namespace dronestrafe {
enum class Leg : unsigned char { open, in, strafe, over };

// Debug readback for one pass. The native trigger observed on this update was set on the previous one.
struct PassObservation {
    bool barrelLogged=false;
    std::uint64_t start=0,previous=0,streak=0,longest=0;
    int ammo=0,spent=0;
    bool active=false;

    void Begin(std::uint64_t now,int remaining) noexcept {
        *this=PassObservation{};
        start=previous=now;ammo=remaining;active=true;
    }
    void Sample(std::uint64_t now,int remaining,bool held) noexcept {
        if(!active)return;
        if(remaining<ammo)spent+=ammo-remaining;
        ammo=remaining;
        streak=held && now>=previous ? streak+now-previous : 0;
        if(streak>longest)longest=streak;
        previous=now;
    }
};

constexpr float kOpenLanes=2.0f;   // turn radii beside the line it opens on: a U turn of one radius brings it onto it
constexpr float kRunInTurns=2.0f;  // turn radii of straight run-in before its settle: the capture's S onto the line
constexpr float kDefaultHalf=150.0f;   // m: the line's half when the mother's pass has none (a gunship lap's mark)

// m of room (strike::RoomIn) it wants ahead of it when it turns in: the S onto the line, then on it straight.
inline float RunInNeed(float radius) noexcept { return kRunInTurns*(radius>1.0f ? radius : 1.0f); }
// Its first leg: in when there is room, else open.
inline Leg Begin(float along,float half,float settle,float lead,float radius) noexcept {
    return strike::RoomIn(along,half,settle,lead)>=RunInNeed(radius) ? Leg::in : Leg::open;
}
// The leg after this frame's.
inline Leg Next(Leg leg,float along,float half,float settle,float lead,float closeOut,float radius) noexcept {
    switch(leg) {
    case Leg::open:
        return strike::RoomIn(along,half,settle,lead)>=RunInNeed(radius) ? Leg::in : Leg::open;
    case Leg::in:
    case Leg::strafe: {
        const strike::Leg s=strike::NextLeg(leg==Leg::in ? strike::Leg::in : strike::Leg::strafe,along,half,settle,lead,
                                            closeOut);
        // Past the line's end before its window opened: nothing left this run; it opens for the next.
        return s==strike::Leg::in ? Leg::in : s==strike::Leg::strafe ? Leg::strafe : Leg::over;
    }
    case Leg::over:
    default:
        return Leg::open;
    }
}
// The side it opens on: the side of the line it is on (+side when on it).
inline float OpenCross(float cross,float radius) noexcept {
    const float r=(radius>1.0f ? radius : 1.0f)*kOpenLanes;
    return cross<0.0f ? -r : r;
}
// rad off the reverse direction (-dir, toward -side) the open leg flies `cross` m beside the line: the capture field
// onto its open lane, the frame turned round.
inline float OpenCourse(float cross,float radius) noexcept {
    const float laneCross=OpenCross(cross,radius);
    return strike::CaptureCourse(-(cross-laneCross),radius);
}
}  // namespace dronestrafe
}  // namespace crew
