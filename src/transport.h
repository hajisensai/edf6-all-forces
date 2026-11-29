// transport.cpp: the squads' transports, Broken Arrow's way (transport_logic.h has the rules and the user's words). A squad
// paired with a vehicle (a truck, an APC, a transport helicopter) and aboard it rides it to a point order and gets off
// short of it; on foot it walks. A support delivery's vehicle goes back once its passengers are off; another waits and
// leaves on WITHDRAW. A transport plane drops its soldiers over a point.
// The pairs and the trips are the game thread's, kept where the squad's AI runs (online: its authority, the host for the
// plugin's support soldiers); a new mission drops them (ResetTransports).
#pragma once
#include "mapcmd_logic.h"
#include "npc_command.h"

namespace crew {
struct ObjRef;
// A squad (its top NPC) paired with `vehicle`: a helicopter or a ground vehicle an NPC can drive (npcpost.cpp NpcDrivable),
// friendly. Its earlier pair (and that pair's place in a trip) is let go. False: not a transport.
bool TransportPair(const void* top,const void* vehicle) noexcept;
// The vehicle a squad is paired with (live), else nullptr.
const void* TransportOf(const void* top) noexcept;
// Whether `vehicle` carries a paired squad aboard now: the first such squad's top (the map's order to the vehicle goes to
// its trip), else nullptr.
const void* TransportRiderOf(const void* vehicle) noexcept;
// The paced march (mapcmd.cpp PaceTick): whether `unit` (a squad's top, or a vehicle) is on a trip taking a squad to a
// point order at `at` (level, within `within` m): the trip's vehicle (driven there by its own driver), else nullptr.
const void* TransportTripTo(const void* unit,const float* at,float within) noexcept;
// A point order for a paired squad (npcai.cpp NpcSquadCommandForRequester): true when its transport takes it (a trip begun
// or joined; the squad's own order is held until it gets off), false when it walks (not paired, on foot, its vehicle
// busy elsewhere or gone).
bool TransportOrder(const void* top,const mapcmd::Command& c) noexcept;
// The auto ride (test site #45 4: 「自动选用最快方式，并且自动选用最近载具…npc不会抢载具，会自动分配」): a move / attack-move
// the squad took on foot (npcai.cpp NpcSquadCommandForRequester, after it walks off). At the next TransportTick every
// squad so ordered this frame is weighed together (transport_logic.h RideEta / Allocate): one that rides clearly faster
// is given a vehicle (its own transport, or an empty one nobody owns that a member drives), each vehicle to one squad,
// and walks on to its order while the vehicle comes for it (it is never held waiting; near them it is weighed again from
// where they got to, and dropped if riding no longer pays); the rest walk. A vehicle so given is the squad's for that trip
// only (the pair goes with the trip; a TransportPair pairing stays). On the squad's
// authority only (the host runs a client player's squads): nothing goes over the network.
void TransportAutoRide(const void* top,const mapcmd::Command& c) noexcept;
// Any other order for the squad: its place in a trip is let go (it stays where it is, aboard or not).
void TransportCancel(const void* top) noexcept;
// WITHDRAW: the squad's transport leaves the field (support_dispatch.cpp SupportWithdrawVehicle: a support vehicle out of
// the field is removed with its own crew). With the squad aboard a vehicle at rest it gets off first. none, or why not.
NpcCommandReason TransportWithdraw(const void* top) noexcept;
// Whether the squad's transport is one WITHDRAW sends off (a support vehicle of this machine's, live: support_dispatch.cpp
// SupportWithdrawable). A squad paired with any other vehicle it boarded (a mission's truck, a player's helicopter) has
// no transport to withdraw: its WITHDRAW is a recruited squad's dismissal (npcai.cpp NpcSquadCommandForRequester).
bool TransportWithdrawable(const void* top) noexcept;
// npcai.cpp: a squad's top died and `lead` leads it now (nullptr: it joined another squad, its pair goes).
void TransportSucceed(const void* dead,const void* lead) noexcept;
// support_dispatch.cpp: a deployment's soldiers aboard their transport, the squads' tops `tops` (a crewed APC / truck
// arrived, a helicopter assault): on a trip to `target`, where they get off and guard it; then the vehicle goes back
// (SupportWithdrawVehicle) -- it is not left as their transport. `here`: they get off where the vehicle stands (a ground
// vehicle that found no route on: they walk the rest) and still guard `target`. A helicopter does not land for it: it
// hovers over the drop point and they go down from it by class (transport_logic.h Trip::hover, DescentOf).
bool TransportDeliver(const void* vehicle,const void* const* tops,int count,const float* target,bool here=false) noexcept;
// support_dispatch.cpp: a transport plane over `target`: its passengers jump there (transport_logic.h JumpNow), then it
// is sent off (jet.cpp JetWithdrawNow). Each squad guards `target` once down.
bool TransportParadrop(const void* plane,const float* target) noexcept;
// npcai.cpp, after the AI's Think wrote a soldier's intent (h+0xD50..): a jumper's own part of it (a Wing Diver's jets:
// the jump pressed / held, transport_logic.h JetBurn). Nothing for anyone else.
void TransportJumperIntent(unsigned char* human) noexcept;
// Once a frame (map.cpp, after SupportDispatchTick): the trips, the drops, the canopies and ropes.
void TransportTick() noexcept;
void ResetTransports() noexcept;   // mission.cpp: a new mission
// The map's lines (game thread, mapcmd.cpp Publish): a paired squad on foot and its transport.
struct TransportLink { float squad[3],vehicle[3]; bool trip,pickup; };   // pickup: the vehicle on its way to them
int TransportLinks(TransportLink* out,int most) noexcept;
}  // namespace crew
