// A jet's marked gun run as plain geometry (the user, 2026-11-29: 「那个入场轰炸又绕圈去了。根本性优化这些问题，可以重写
// 寻路/引导/移动系统」): src/jet_sortie.cpp MarkedRun flies it, tests/strike_path_test.cpp flies it offline. Everything is
// in its lane's frame (sortie_plan.h Line): `along` m along it from the mark (negative: short of it), `cross` m beside
// it toward its +side, `angle` rad off its direction toward +side.
//   in      from the entry onto the lane: a course field that turns it onto the line as soon as it is beside it (steep far
//           off, along it on it; at most kCaptureMost off the line's own direction, so it never turns back), level at its
//           run-in height. No reading of "missed": wherever it is, the field goes on bringing it onto the line ahead.
//   strafe  from where its lead reaches the line's start (and one settle before it: its nose down and steady as the
//           window opens) its nose on the point `lead` m on along the line (pure pursuit of the line: the cross closes
//           in about lead / speed s), its guns, rockets and bombs on the line while it is on the band.
//   over    past the line's end, or its lead past it and the last of the line inside its guns' close-out: done (it
//           breaks away on its lane's heading, flight_spread.h BreakAway, and withdraws).
// The old run (2026-11-26..28) called the line "missed" when it was not within 65 m and 20 deg at the window's start, or
// when the turn onto it looked too long, and flew a teardrop back to try again: a lap, and a second miss ended the pass.
// A formation slot 65 m off its lane (the outer pair), a short entry the square clamped (support_entry.h AirRoute) or
// an entry on another bearing than the line's all ended in that lap. Here no state leads back: the legs only go forward.
#pragma once
#include <cmath>

namespace crew {
namespace strike {
constexpr float kPi=3.14159265358979f;
constexpr float kCaptureMost=1.04719755f;   // rad: the steepest course onto the line (60 deg off it)
constexpr float kCaptureSoft=0.35f;         // the field's width, times the jet's turn radius: the course is half its
                                            // steepest that far beside the line (a gentle S its turn can fly)
enum class Leg : unsigned char { in, strafe, over };

// rad off the line's direction (toward +side) the in leg flies `cross` m beside it at `radius` m of turn.
inline float CaptureCourse(float cross,float radius) noexcept {
    const float k=(radius>1.0f ? radius : 1.0f)*kCaptureSoft;
    return -kCaptureMost*(2.0f/kPi)*std::atan(cross/k);
}
// rad off the line's direction the strafe's nose (horizontally) points: at the point `lead` m on along the line.
inline float PursuitCourse(float cross,float lead) noexcept { return std::atan2(-cross,lead>1.0f ? lead : 1.0f); }
// A course `course` rad off the line (dir, side its unit vectors in x, z) as a horizontal direction.
inline void CourseVector(const float* dir,const float* side,float course,float* out) noexcept {
    const float c=std::cos(course),s=std::sin(course);
    out[0]=dir[0]*c+side[0]*s;out[1]=0.0f;out[2]=dir[2]*c+side[2]*s;
}
// m on before the in leg's nose goes down onto the point: its lead and a settle short of the line's start.
inline float RoomIn(float along,float half,float settle,float lead) noexcept { return -half-settle-lead-along; }
// The leg after this frame's: `lead` the strafe's (fixed once it began), `closeOut` the guns' close-out (gunClose x 1.5).
inline Leg NextLeg(Leg leg,float along,float half,float settle,float lead,float closeOut) noexcept {
    if(leg==Leg::in && RoomIn(along,half,settle,lead)<=0.0f)leg=Leg::strafe;
    if(leg==Leg::strafe && (along>half || (along+lead>half && along>half-closeOut)))leg=Leg::over;
    if(leg==Leg::in && along>half)leg=Leg::over;   // past the line's end before its window: nothing left to strafe
    return leg;
}
// Whether its fire goes down the line this frame: the window open (its lead on the line; past the end the point is held
// at the end, the last guns closing on it) and the jet on the band, its nose able to hold the point (kBandCross beside
// the lane at most, kBandAngle off it).
constexpr float kBandCross=65.0f,kBandAngle=0.35f;
inline bool OnBand(float along,float lead,float half,float cross,float angle) noexcept {
    return along+lead>=-half && along<=half && std::fabs(cross)<=kBandCross && std::fabs(angle)<=kBandAngle;
}
}  // namespace strike
}  // namespace crew
