// The RuneBlade's projectiles at run time (the pure part runeblade_proj_logic.h; who calls: runeblade_melee.cpp):
//  - R3's bolts, flown here each game frame: turned toward their enemy (its lock point this frame; one gone: the nearest
//    enemy to the bolt), moved, tested against every enemy's lock point along the frame's path and against the map
//    (heli.h MapFixedRay); the map: a burst there; an enemy: a mark following it, its burst kBoltMarkDelay frames later
//    where the enemy is then (gone: none). A burst is edf41c::QuietBlast (no stock explosion) + the hit's rune. The
//    thrower's machine deals its damage; every peer flies the same bolt from the ZWRM `seek` message (the launch's
//    numbers, its own copy of the target) and draws its mark and rune only (damage 0: no bullet; runeblade_melee_net.h).
//  - The looks of R3's arrays (following their soldier, each in its place of the Dipper), of M3's ring in flight (a
//    turning disc, its glow, its circular trail), the ring's marks (following their enemy), M3's twin cuts and the ring
//    forming: for the local RuneBlade and for every peer's (the cues), the same on each machine.
// Game thread. Purely visual for peers; no state of the arms (runeblade_melee_logic.h keeps it).
#pragma once
#include "runeblade_melee_logic.h"
#include <cstdint>

namespace crew::runeblade::proj {
// One bolt of array `index` from `from`, launched by `owner` (its team's enemies aimed at); `target` the enemy it homes on
// (null: none, the nearest found in flight); `damage` 0: shown only (a peer's).
void Fire(void* owner,int index,V3 from,float yaw,float pitch,const void* target,float damage) noexcept;
// Once a game frame (however often it is called): the bolts flown, the followers moved.
void Step() noexcept;
void Reset() noexcept;      // a new mission / the room gone: every bolt and look dropped

void Arrays(const void* owner,int count) noexcept;           // R3's raised arrays shown round `owner` (0: none)
void RingStart(const void* owner,V3 at) noexcept;            // M3's ring thrown
void RingMove(const void* owner,V3 at) noexcept;             // its place this frame
void RingEnd(const void* owner) noexcept;                    // back in the hand
void RingMark(const void* enemy,V3 at,int frames,int order) noexcept;   // a mark on `enemy` for `frames` (to its burst)
void Twin(V3 pos,float yaw,int k) noexcept;                  // M3's twin cut (1, 2)
void RingReady(V3 pos,float yaw) noexcept;                   // M3's ring formed in the hands
}  // namespace crew::runeblade::proj
