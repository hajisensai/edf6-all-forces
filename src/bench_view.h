// Development view for the render bench (tools/combined_bench.py, Steel Tide): the battle seen from one fixed place high
// over it, and a player who neither dies nor moves, so every step of a run draws the same kind of picture.
//
// Off unless EDF6VehicleCrew_BenchViewV1 is called; only the test plugin EDF6Autopilot does ("probe benchview ..."), so
// an installed game never runs any of it. No ini key; the mission's own files are the players'.
//  - "on eye=x,y,z look=x,y,z stand=x,z": the player put on the ground at `stand`, his armour kept full every step, put
//    back when something throws him off; the camera held from eye to look (camcorder.h CamcorderScript).
//  - "off": both let go.
// He is not made invincible: the friends' and enemies' choice of targets leaves such objects out (wastedfire.cpp).
// A line a second, "BENCHVIEW t= alive= hp= drift= pulls= off= shown= eyeoff= turn= running= enemies=": what the picture's
// camera and the mission really were. The bench throws a step away whose lines are missing or wrong.
#pragma once

namespace crew {
bool BenchView(const char* args) noexcept;   // the game thread
void BenchViewTick() noexcept;               // once a game frame
void ResetBenchView() noexcept;              // the mission over
}  // namespace crew
