// Development view for the render bench (tools/combined_bench.py, Steel Tide): the battle seen from one fixed place high
// over it, and a player who neither dies nor moves, so every step of a run draws the same kind of picture.
//
// Off unless EDF6VehicleCrew_BenchViewV1 is called; only the test plugin EDF6Autopilot does ("probe benchview ..."), so
// an installed game never runs any of it. No ini key; the mission's own files are the players'.
//  - "on eye=x,y,z look=x,y,z stand=x,z": the player put on the ground at `stand`, his armour kept full every step, put
//    back when something throws him off; the camera held from eye to look (camcorder.h CamcorderScript).
//  - "off": both let go.
// No hit reaches him while it is on, so nothing hurts him or throws him off (BenchViewHolds), no ant seizes him, and the
// mechanical worm does not swallow him (mech_worm.cpp Carry: seven seconds and 95 m through it, whatever put him back). He is not made invincible:
// the friends' and enemies' choice of targets leaves such objects out (wastedfire.cpp).
// A line a second, "BENCHVIEW t= alive= hp= drift= pulls= off= shown= eyeoff= turn= running= enemies=": what the picture's
// camera and the mission really were. The bench throws a step away whose lines are missing or wrong.
#pragma once
#include <atomic>

namespace crew {
inline std::atomic<const void*> benchHeld{nullptr};   // the player the view holds in his place; null in an installed game
// Whether damage (damagestats.cpp: 0x547C30, which ends in the class's own knock-back) and the blast model's push
// (blast_wave.cpp) leave `human` alone.
inline bool BenchViewHolds(const void* human) noexcept {
    return human && human==benchHeld.load(std::memory_order_relaxed);
}
bool BenchView(const char* args) noexcept;   // the game thread
void BenchViewTick() noexcept;               // once a game frame
void ResetBenchView() noexcept;              // the mission over
}  // namespace crew
