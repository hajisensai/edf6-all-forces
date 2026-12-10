// A jet's marked gun run as plain geometry (the user, 2026-11-29: 「那个入场轰炸又绕圈去了。根本性优化这些问题，可以重写
// 寻路/引导/移动系统」): src/jet_sortie.cpp MarkedRun flies it, tests/strike_path_test.cpp flies it offline. Everything is
// in its lane's frame (sortie_plan.h Line): `along` m along it from the mark (negative: short of it), `cross` m beside
// it toward its +side, `angle` rad off its direction toward +side.
//   in      from the entry onto the lane: a course field that turns it onto the line as soon as it is beside it (steep far
//           off, along it on it; at most kCaptureMost off the line's own direction, so it never turns back), level at its
//           run-in height. No reading of "missed": wherever it is, the field goes on bringing it onto the line ahead.
//   strafe  a settle short of where its lead reaches the line's start, its nose on the line's start (a straight dive at
//           it: its nose down and steady as the window opens); from there the point walks the line to its end while its
//           lead closes from `lead` to `closing` (StrafePoint: a closing gun run, the rounds walked down the line as it
//           dives in), its guns, rockets and bombs on the line while it is on the band.
//   over    past the line's end, or the point at the line's end (the jet `closing` short of it): done (it breaks away on
//           its lane's heading, flight_spread.h BreakAway, and withdraws).
// The point walked at the jet's own speed until 2026-12-10 (the lead held): a 260 m line was 1.1 s of fire at 235 m/s
// (the user, 2026-12-10: 「他完全不像一个正常的飞机支援」); closing on it the same line is under fire from its lead's
// opening to its closing, (2 half + lead - closing) / speed (sortie_plan.h ClosingSeconds), 2.5 s for that line.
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
// The share of its opening lead a marked gun run closes to (CloseLead): the window lasts 2 half + lead - closing m of its
// flight, and its dive steepens as it closes (sortie_plan.h ClosingShare: the height it needs).
constexpr float kCloseShare=0.5f;
// The lead (m) its strafe ends at: kCloseShare of its opening `lead`, no nearer than `closeOut` (its guns' close-out,
// gunClose x 1.5), never past `lead`.
inline float CloseLead(float lead,float closeOut) noexcept {
    float c=lead*kCloseShare;
    if(c<closeOut)c=closeOut;
    return c<lead ? c : lead;
}
// m along the line the strafe's point is on with the jet `along` m along it: the line's start until the window opens
// (its lead `lead` short of it), then walking to the line's end as the lead closes evenly to `closing` (2 half over
// 2 half + lead - closing of its flight); at the end once there. `closing` = `lead`: the point walks at the jet's speed.
inline float StrafePoint(float along,float half,float lead,float closing) noexcept {
    const float open=-half-lead;
    if(along<=open)return -half;
    float span=2.0f*half+lead-closing;
    if(span<2.0f*half)span=2.0f*half;
    const float p=-half+(along-open)*2.0f*half/(span>1.0f ? span : 1.0f);
    return p<half ? p : half;
}
// The leg after this frame's: `lead` the strafe's (fixed once it began), `closing` the lead it ends at (CloseLead; at
// most its guns' close-out: a strafe whose point is held at the line's end, as the drones' is, closes on it to that).
inline Leg NextLeg(Leg leg,float along,float half,float settle,float lead,float closing) noexcept {
    if(leg==Leg::in && RoomIn(along,half,settle,lead)<=0.0f)leg=Leg::strafe;
    if(leg==Leg::strafe && (along>half || (along+lead>half && along>half-closing)))leg=Leg::over;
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
// A sortie's way out after its pass (jet_flight.cpp Away; the user, 2026-12-10: the four climbed 300 m over the player,
// overshot it by 80 m and rolled inverted to push back down, bank 150-180 deg): a steady climb of kEgressClimb (the
// climb share jet_flight.cpp Level flies, ~15 deg) off the line and out, levelled only under `top` (the ceiling's).
// The height it is told to make: kEgressClimb x Level's 150 m gain over where it is, never over `top` (above it: `top`,
// Level's gentle push down to it).
constexpr float kEgressClimb=0.27f,kLevelGain=150.0f;
inline float EgressHeight(float y,float top) noexcept {
    const float h=y+kEgressClimb*kLevelGain;
    return h<top ? h : top;
}
}  // namespace strike
}  // namespace crew
