// Development bench for the guns' punch (docs/plans/feature-gun-punch.md; tests/autopilot/gunpunch_run.py drives it): one shot
// of a vehicle's real gun seen from abeam of its muzzle, and the player's own view through a burst, in the test range.
//
// Off unless EDF6VehicleCrew_GunPunchBenchV1 is called; only the test plugin EDF6Autopilot does ("probe gunpunch ..."), so
// an installed game never runs any of it. No ini key. One command at a time; each ends in one log line, "GUNPUNCH done
// ..." or "GUNPUNCH FAILED ...". The mission must take placed rows (debug_spawn.h RangePlaceOn: the test range with
// RangePlace=1).
//  - "shot row=<spawn id> tag=<set>": the row made (once, then kept for its later sets), the player put in the seat of its
//    gun by the game's own ride, the camera held abeam (one place for all of a vehicle's sets), two pictures, then the
//    seat's trigger held before the vehicle's stock input reads it -- where the plugin's NPC gunners press it -- until a
//    round has left, and the pictures of punchbench::kAfter. The gun, its round, report, recoil and effects are the game's.
//  - "burst row= tag= frames=N": the player's own camera; "GUNPUNCH ready burst" asks the driver to hold the real pad's
//    trigger, then N game frames are logged.
//  - "foot tag=": the player's own hand weapon the same way with the shot's pictures ("GUNPUNCH ready foot").
//  - "clear": the camera and the player let go. "finish": the same, and once every picture is on disk "GUNPUNCH all
//    pictures written".
// Out: Captures\gunpunch_<date>_<time>\*.png and bench.jsonl (one object a line: "set", "f" a game frame, "p" a picture).
#pragma once

namespace crew {
bool GunPunchBench(const char* args) noexcept;
void GunPunchBenchInput(unsigned char* vehicle) noexcept;   // before the stock input of each vehicle
void GunPunchBenchTick() noexcept;                          // once a game frame, after the HUD's publish
void ResetGunPunchBench() noexcept;                         // the mission over
}  // namespace crew
