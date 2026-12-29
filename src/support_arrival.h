// The support units' arrival and departure as they are seen (support_arrival.cpp; the pure part support_arrival_logic.h;
// docs/notes/support-deployment.md "入场 / 离场"). Game thread only. Every machine plays its own copy's from the plan and the
// hull's place (the canopies, the retro's flames, the drill transport's draw offset are local visuals); only the machine
// that runs the hull (OnlineRunsHere: the host, offline this one) writes its velocity.
#pragma once
#include <cstdint>
#include "plugin_net_logic.h"

namespace crew {
// EDF6VC_CHUTE_HEAVY.SGO (tools/make_chute.py, pylib/chute_model.py HEAVY) preloaded this mission (support_spawn.cpp, with
// the ground hulls / the Vehicler's vehicles): without it no ground vehicle is paradropped (the call is refused: a broken
// install, logged at the preload).
bool SupportHeavyChuteReady() noexcept;
// The host's "bore down" of a drill transport to its guests (support_net.cpp RegisterPluginChannels).
plugin_net::Channel ArrivalNetChannel() noexcept;
void PreloadHeavyChute(bool wanted) noexcept;   // support_spawn.cpp PreloadSupportVehicles: `wanted` the mission takes ground hulls
// A hull made high over `landing` (its ground point) for a paradrop: from now on it falls under its canopies (1..3 by
// its half width / half length) and is set down there; `height` its height (m: the canopies hang from its roof).
// False: refused (every arrival row holds a hull mid-arrival, logged) on the machine that runs the hull: the caller rolls
// the hull back (never let fall unheld). A remote copy (moved by the native sync) is never refused: only its canopies.
bool ArrivalDropBegin(unsigned char* hull,float halfWidth,float halfLength,float height,const float* landing) noexcept;
// The drill transport made at its entry: drawn boring up out of the ground there (support_arrival_logic.h EmergeOffset),
// held still and unhurt meanwhile, the ground broken open where it comes out. Refused (rows full, logged): drawn where
// it stands at once.
void ArrivalEmergeBegin(unsigned char* hull) noexcept;
// The drill transport leaving: drawn boring down into the ground where it stands, held still and unhurt. False: refused
// (rows full, logged): the caller deletes it where it stands.
bool ArrivalSinkBegin(unsigned char* hull) noexcept;
bool ArrivalSinking(const void* hull) noexcept;
// Whether its sinking is over (drawn under the ground: its crew and then it may be deleted). DeleteSupportVehicle calls
// ArrivalForget before its delete; a hull deleted otherwise (a guest's native delete) has its row ended by ArrivalTick and
// is never drawn moved from its delete on (render_offset.h: matched by identity).
bool ArrivalSunk(const void* hull) noexcept;
// Its row ended now, every undo of it done (protection flags given back, draw offset cleared, canopies freed).
void ArrivalForget(const void* hull) noexcept;
// Whether `hull` has arrived as it is seen: not falling (landed, or no drop of it), not boring out. Its AI starts after.
bool ArrivalSettled(const void* hull) noexcept;
// Whether this machine's player cannot see `at` (a hull's base, `height` m tall): past the near camera's draw distance,
// or every ray from their eye to it stopped by the map. No player: true.
bool ArrivalOutOfSight(const float* at,float height) noexcept;
// A departing support aircraft at `pos` (its viewer: the local player, or the one it left) may be deleted now: past the
// viewer's draw distance by a margin (support_arrival_logic.h GoneDistance, at most as far as the square lets it fly), in
// a cloud (ArrivalCloudAt) past kCloudGoneLeast, or `late` (its time cap: the caller logs it).
bool ArrivalAircraftGone(const float* pos,const float* viewer,bool late) noexcept;
// m from `viewer` it is deleted at going the way from `viewer` to `pos` (GoneDistance): where a departure is aimed past.
float ArrivalAircraftGoneAt(const float* pos,const float* viewer) noexcept;
// Whether nothing of the map is over `at` (a ray from 2 m over it to 3 km up: no roof, bridge, tree or cave roof).
bool ArrivalSkyClear(const float* at) noexcept;
// A ground point to leave by from `from`, away from this machine's player (out of their sight where one is found),
// 150..500 m off, on dry standable ground inside the play area. False: none found (the caller leaves from where it is).
bool ArrivalWithdrawPoint(const float* from,float* out) noexcept;
void ArrivalTick() noexcept;    // once a frame (support_dispatch.cpp SupportDispatchTick)
void ResetArrivals() noexcept;  // a mission's start / end: every row dropped, every canopy freed, every draw offset cleared
// The cloud cover the arrivals look for (gpufx: a point inside a cloud of the sky's). False when there is none.
bool ArrivalCloudAt(const float* pos) noexcept;
// The ground broken open where something comes up out of it / goes down (terrain_destruct: a melt of the ground there).
void ArrivalBreakGround(const float* centre,float radius,float depth) noexcept;
}  // namespace crew
