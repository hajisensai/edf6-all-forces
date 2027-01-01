// npcai.cpp: the plugin's own AI for the friendly NPC soldiers (docs/notes/npc-ai-design.md §3, §4).
#pragma once
#include <Windows.h>
#include <cstdint>
#include "mapcmd_logic.h"
#include "npc_goal_logic.h"

namespace crew {
struct ObjRef;
// The soldier classes' Think (vtable slot 7) wrapped, chained after any other plugin's: once, from EnsureInputs
// (every plugin loaded by then). False when the intent block's code is not as read (the AI stays stock).
bool InstallNpcAi() noexcept;
// Ask existing friendly soldiers to walk to free seats; true means an assignment is pending.
// No soldier or dummy is created. Driver seats precede armed seats, then passengers.
bool NpcRequestCrew(unsigned char* vehicle,bool spawned=false) noexcept;
// Explicit support crew assignment; the supplied real soldiers still walk to the entry and board.
int NpcBoardCrew(unsigned char* vehicle,unsigned char* const* humans,int count) noexcept;
// An NPC holds the seat: a legacy mission-script Dummy, or a live soldier no machine's player drives (a real crew
// member, whichever machine runs it). What a test of "an NPC is there" asks (crew.cpp AimLines hides its red lines);
// NpcCanYieldSeat is the stricter "and this machine may move it".
bool NpcInSeat(const unsigned char* seat) noexcept;
// A real NPC driver, or a legacy mission-script Dummy (never made by the plugin): NpcInSeat of seat 0.
bool NpcDriver(const unsigned char* vehicle) noexcept;
bool NpcCanYieldSeat(const unsigned char* seat) noexcept;
// Already aboard: native Human seat transition, or dismount for to=-1.
bool NpcMoveSeat(unsigned char* vehicle,unsigned from,int to) noexcept;
// Delivery complete: native dismount of commandable local real NPCs, no deletion or teleport.
bool NpcReleaseVehicleCrew(unsigned char* vehicle) noexcept;
// Repair a cleared snapshot seat only when the real human still references that exact current seat. Silent (no
// boarding sound): the soldier was already in that seat.
bool NpcRestoreMissionSeat(unsigned char* vehicle,unsigned char* human) noexcept;
// Whether `human` is a mission AI vehicle's own real crew in `vehicle` (mission_crew_support.cpp MissionCrewRiding;
// 测试站 #41, docs/re/mission-crew-quiet-re.md). Such a soldier is kept out of sight and hearing while aboard: its boarding
// there is not sounded (seat_events.h Quiet right after the stock ride: the plugin's own ride, an order walked to its
// seat, a seat change made for a player (NpcMoveSeat), and a peer's ride message 0x577661 on this machine) and no stock join mark (合流マーク) is drawn over it.
using NpcMissionCrewFn=bool(*)(const unsigned char* vehicle,const unsigned char* human) noexcept;
void SetNpcMissionCrew(NpcMissionCrewFn judge) noexcept;
// A new mission (mission.cpp MissionStart): the last mission's soldiers are gone.
void ResetNpcAi() noexcept;
// The soldiers' parallel Decide (NpcParallelThink, docs/notes/npc-ai-design.md「并行决策与串行提交」): its guesses and kept
// answers dropped with the mission (the soldiers' slots they are by go with ResetNpcAi), its counts zeroed.
void ResetNpcParallel() noexcept;
// PerfTick (Debug=1 PerfProbe>=1): the "PERF NPCMT" line over its `steps` (the Decide's threads and share, the Think's
// split: gather, decide, the stock Think, apply, the asks made at apply), the counts then zeroed.
void NpcParallelReport(unsigned steps) noexcept;
// Whether `human` is one of the four soldier classes (AssultSoldier, PaleWing, HeavyArmor, Engineer).
bool IsSoldierClass(const void* human) noexcept;
// The same of an object the caller knows is live and whole (one the game's own walk hands over, its Think's `this`):
// its vtable read without asking Readable first. Any other pointer (a leader, a rider, a table's) is asked by
// IsSoldierClass.
bool IsSoldierClassLive(const void* human) noexcept;
// Authority-only support ingress: an exact, short leader waypoint. Followers keep native follow;
// combat/evade/boarding stay ahead of the route. Updating it never clears target or combat state.
bool NpcPrepareSquadRoute(unsigned char* leader,const float* waypoint,float arrivalRadius) noexcept;
// End ingress with the usual guard behavior, including the configured defensive formation.
bool NpcFinishSquadRoute(unsigned char* leader,const float* destination) noexcept;
// An enemy is marked now (the Q mark, §6.3; the focus order needs one).
bool NpcMarked() noexcept;
ObjRef NpcMarkedIdentity() noexcept; // copied game-thread identity for an explicit per-squad focus command
// The mark for the HUD (draw thread): where it is; false with none (or none published lately).
bool NpcMarkReadout(float* at) noexcept;
// The mark for qmark.cpp (game thread): the marked enemy (alive, the same object) and its last lock point.
bool NpcMarkOwn(const void** object,float* at) noexcept;
// The squads' formations (formation.h): the map's T on a selected squad cycles a guarding squad's defence
// (CycleGuardFormation: the new shape, -1 when it is on no point, -2 when it takes no orders) or the march of the
// player's recruited squads (CycleMarchFormation: the new shape). The HUD's banner: the march's shape, shown a
// moment after it changes (wall clock), and the key that cycles it.
int CycleGuardFormation(const void* leader) noexcept;
// The map's formation menu (the user, 2026-10-09: "这个编队应该点击以后展开选择里面的东西"): a guarding squad's defence
// set to `shape` (formation.h kGuard; -1 it is on no point, -2 it takes no orders / no such defence), its defence now or
// for its next point order (NpcGuardShape: -1 it takes no orders); the march set to `shape` (formation.h kMarch; -2 no such march).
int SetGuardFormation(const void* leader,int shape) noexcept;
int NpcGuardShape(const void* leader) noexcept;
int SetMarchFormation(int shape) noexcept;
// The squad a squad's top `old` handed over to (its leader died: §5.3 Succeed): the new top, or the top of the squad the
// remnant joined; false when `old` handed over to none lately. The map's selection and its RTS groups follow a squad
// through its leader's death with it (they hold the top's identity). Game thread.
bool NpcSquadSuccessor(const ObjRef& old,ObjRef* now) noexcept;
// A squad's members by identity, its top among them (mapcmd_logic.h UnitRef: the map's groups, selection and queues
// find a squad again through any member alive), at most `most`; how many. The top of a living member's squad now (the
// native follow tree: on a guest too, where the host's hand-over is not recorded); false for a member dead or gone.
// Game thread.
int NpcSquadMembers(const void* top,ObjRef* out,int most) noexcept;
bool NpcSquadTopOf(const ObjRef& member,ObjRef* top) noexcept;
// How near its point a move order is done, m (without a defence formation): the soldier stands there from then on.
float NpcOrderReach() noexcept;
// The path a soldier walks now, from where it heads for on: at most `most` points (x, y, z) into `out`, how many; the
// stock navmesh's corners (`navmesh` true) or the grid route's. 0: it walks none. Game thread.
int NpcPathPoints(const void* human,float* out,int most,bool* navmesh) noexcept;
// Why it walks the router it does: the stock navmesh's answer to its goal, whether the ground ahead was changed, how often it
// was made to search again. False: no soldier the plugin moves.
struct NpcRoute { const char* path; bool changed; int searches; };
bool NpcRouteOf(const void* human,NpcRoute* out) noexcept;
int CycleMarchFormation() noexcept;
struct FormationCue { int shape; int key; };
bool PlayerFormationCue(FormationCue* out) noexcept;
// The box sweep (the player's NpcPickupKey): going (`on`: the boxes still to fetch `left`) or just over, the boxes
// brought in so far (`taken`), the key.
struct SweepCue { bool on; int left,taken,key; };
// The map's buttons (mapcmd.cpp): the sweep started for the squads whose tops are `tops` (`n` 0: the player's
// recruited squads) or called back (the new state); the health-box switch flipped (the new state: hurt soldiers may
// take them); the states and the march's formation for the buttons' labels.
bool NpcSweepToggle(const void* const* tops,int n) noexcept;
bool NpcSweepOn() noexcept;
// The map card's BOARD (mapcmd.cpp Publish): the seats squad `leader`'s members on foot could take now in `vehicle`
// (null: the one BOARD would pick, the player's ride or any near with room; npcai.cpp BoardTarget); 0 none. The same
// seats BoardTarget picks by (npcai.cpp OpenSeats), so a lit button is one this machine's BOARD takes.
int NpcBoardRoom(const void* leader,const void* vehicle) noexcept;
// Whether squads board vehicles at all here (NpcBoarding on, the native ride as read): off, the card says so (Why::boardOff).
bool NpcBoardingOn() noexcept;
// Whether `vehicle` is one a squad gets into at all (a vehicle the plugin knows with a seat a soldier fits, not a fighter):
// the map's BOARD names, counts and right-clicks only these (mapcmd.cpp Entry::u.boards). Not whether a seat is free.
// Live soldiers aboard, by the four dismount classes and other soldiers.
void NpcSeatRoster(const void* vehicle,std::uint8_t (&counts)[5]) noexcept;
bool NpcBoardable(const void* vehicle) noexcept;
// The auto ride's vehicles for squad `leader` (transport.cpp AutoTick, test site #45 4): `own` its transport (any distance;
// crewed or driven by a member), and the empty vehicles nobody owns (team 5, NpcDrivable) within kBoardFar a member of it
// can drive -- never one with anyone in it, a player's or another squad's. Each with seats for all its members on foot
// (`going`: how many; `room`: the seats OpenSeats offers them). How many written.
struct NpcCarrier { const void* vehicle=nullptr; int room=0,going=0; bool driven=false; };
int NpcAutoCarriers(const void* leader,const void* own,NpcCarrier* out,int most) noexcept;
bool NpcPickupHealthToggle() noexcept;
bool NpcPickupHealthOn() noexcept;
int NpcMarchShape() noexcept;
bool PlayerSweepCue(SweepCue* out) noexcept;
const wchar_t* FormationText(int shape,bool guard) noexcept;   // hud.cpp: a shape's name as the HUD says it (a guard's / the march's stock)
// The mark key on foot (marking the enemy at the screen's centre, or sending the map's selection to the ground there) and
// the mark kept while its enemy is in the game: every frame of the local player `human` (map.cpp MapHumanFrame, game
// thread), `mapOpen` while the map view is (the key is the map's then).
void NpcMarkFrame(unsigned char* human,bool mapOpen) noexcept;
// The map marks an enemy (mapcmd.cpp: the mark key or the focus order with the pointer on it; game thread): `object` an
// enemy's, `at` its lock point. `toggle`: the one marked already is let go. True when it is marked now.
bool NpcMarkEnemy(const void* object,const float* at,bool toggle) noexcept;
// The mark key on foot with no enemy near the screen's centre: the point the selected units were sent to and how many took
// it (MapCommandGuardAt's result: -1 none selected, -2 online; kPingNearEnemy: an enemy near the centre but outside the
// mark's cone, nothing sent; kPingCleared: the key held, this machine's marks cleared, `at` where one was), `wall` when
// (GetTickCount64).
constexpr int kPingNearEnemy=-3,kPingCleared=-4;
struct NpcPing { bool on; float at[3]; int given; ULONGLONG wall; };
// The last point for the HUD (draw thread): false when there is none shown now.
bool NpcPingReadout(NpcPing* out) noexcept;

// The squads' transports (transport.cpp; transport_logic.h): what a trip needs of a squad, by its top NPC (the map's
// unit). The caller runs where the squad's AI does (IsOnlineAuthority); none of these makes or deletes a soldier.
//  - its members alive, seated in `vehicle`, on foot (false: no such squad);
//  - its members walking to seats of `vehicle` (the driver's first; no distance limit, unlike the map's BOARD): how many;
//  - every riding member off (and walks to seats cancelled): how many;
//  - its order set as the map gives one (a point order's guard / move / attack-move, or none), for the trip's hold and
//    the order it carries out once off (`keepBoarding`: walks to seats go on);
//  - the top of `human`'s squad (nullptr: no NPC soldier).
struct SquadSeats { int alive=0,aboard=0,onFoot=0,crew=0; };
bool NpcSquadSeats(const void* top,const void* vehicle,SquadSeats* out) noexcept;
int NpcSquadBoardVehicle(const void* top,unsigned char* vehicle) noexcept;
int NpcSquadDisembark(const void* top,const unsigned char* vehicle) noexcept;
// src/ride_along.h (test site #45): the squads following a player get into that player's vehicle (passenger seats, then
// the gunners') and out of it with them. map.cpp, once a frame beside TransportTick.
void NpcRideAlongTick() noexcept;
// The first-time hint over a squad the map can command, near the player on foot (ride_along.h HintStep; once ever:
// CommandHintShown=1 written to the ini when it ends). map.cpp sets it each frame, hud.cpp draws it (game thread both).
// `of`: the squad it is over (the HUD's world label keeps its facing by it).
struct CommandHint { float at[3]; int key; std::uint64_t of=0; };
void NpcCommandHintFrame(const unsigned char* human,bool mapOpen) noexcept;
bool NpcCommandHint(CommandHint* out) noexcept;
bool NpcSquadSetOrder(const void* top,const mapcmd::Command& c,bool keepBoarding) noexcept;
// The squads' own goals (npc_goal_logic.h, docs/plans/feature-2026-12-14-npc-goal.md). The interface for the plugin's other
// modules (a reinforcement call, a mission of the plugin's, the commander): squad `top`'s base goal set (hold a point,
// advance along points, escort `escort`, hunt, follow, none), on the machine that runs it (IsOnlineAuthority) and not a
// script's; false: no such squad here now, or a base npcgoal::BaseValid refuses. A map order of the player's still goes
// first (the base is kept under it); the player's FOLLOW sets the follow base again. Game thread.
// `why` (may be null): the refusal's reason, for the caller's log (null when set).
bool NpcSquadSetGoal(const void* top,const npcgoal::Base& base,const ObjRef& escort,const char** why=nullptr) noexcept;
// Its current goal; `drives`: the goal drives it now (goals on, no player order, no support route).
bool NpcSquadGoalOf(const void* top,npcgoal::Goal* out,bool* drives) noexcept;
// For the vehicles' goals (npcpost.cpp): the friendly squads' pressure table (made at most every 0.5 s), and the enemy
// groups within npcgoal::kHuntRange of `at` (`engaged`: one within kEngageRange). This frame's friendly-side lists (made
// now when this frame has none yet; another side's this frame: none). Game thread.
int NpcGoalFriends(npcgoal::Friend* out,int most) noexcept;
int NpcGoalGroups(const float* at,npcgoal::Group* out,int most,bool* engaged) noexcept;
const void* NpcSquadTopOf(const void* human) noexcept;
// Its class in npcai.cpp kSoldiers' order (0 Ranger, 1 Wing Diver, 2 Fencer, 3 Air Raider; transport_logic.h DescentOf),
// -1 for no soldier of these.
int NpcSoldierClass(const void* human) noexcept;

// npc_backpack.cpp: an NPC soldier's backpack weapon (its sub weapon slots; docs/re/npc-backpack-re.md). Game thread.
//  - InstallNpcBackpack: the code it rests on as read (from InstallNpcAi); false: no NPC uses one;
//  - NpcPackSlots: its sub slots holding a Weapon_Sub of npc_pack_table.h's (slot 0 first; `index` into +0x1950);
//  - NpcPackIndex: whether weapon list entry `index` is a sub slot's (never one of its WeaponSets' to pick or fire);
//  - NpcPackBusy: WeaponSet 0 is using a sub weapon (the throw / swing in hand);
//  - NpcPackCanUse: read the same native gates as Use before the AI takes the main weapon's look / trigger;
//  - NpcPackUse: the use the game makes of a backpack tap (and every peer of its message 0x10), its gates first; true
//    when it began. Online the soldier's registered copy sends that message, as a player's does;
//  - NpcPackReload: the long press's reload (+0x13B) for a weapon reloaded by hand (+0x690 set).
struct PackWeapon;
struct NpcPackSlot { unsigned char* weapon; const PackWeapon* row; int slot; int index; };
bool InstallNpcBackpack() noexcept;
bool NpcBackpackReady() noexcept;
int NpcPackSlots(const unsigned char* h,NpcPackSlot* out,int most) noexcept;
bool NpcPackIndex(const unsigned char* h,int index) noexcept;
bool NpcPackBusy(const unsigned char* h) noexcept;
bool NpcPackCanUse(unsigned char* h,int slot) noexcept; // the same native gates as Use, before taking aim / the main trigger
bool NpcPackUse(unsigned char* h,int slot) noexcept;
bool NpcPackReload(unsigned char* weapon) noexcept;

// npcpost.cpp: NPC tanks back to their post (docs/notes/npc-ai-design.md §8). Each vehicle's input, before the stock input
// reads seat 0's stick (crew.cpp InputHook).
void NpcPostInput(unsigned char* vehicle) noexcept;
bool PrepareNpcVehicleAi(unsigned char* vehicle) noexcept;
// A tank's post moved to `at` (a map command); false when the vehicle keeps no post now.
bool NpcPostCommand(const void* vehicle,const float* at) noexcept;
// An accepted movement order on this hull (not a deployment waypoint,
// fire order or autonomous goal). SupportDispatchTick hands the wheel over.
bool NpcVehicleHasMapPost(const void* vehicle) noexcept;
// Store an arrival destination until the assigned real driver boards the support vehicle.
bool NpcPrepareVehiclePost(unsigned char* vehicle,const float* at) noexcept;
// Verified navigation waypoint: stop within this explicit radius, independent of TankPostHold.
// The caller must use a radius no larger than the planner's waypoint advancement radius.
// at=current position requests a controlled stop; ordinary guard commands clear route mode.
bool NpcPrepareVehicleRoutePost(unsigned char* vehicle,const float* at,float arrivalRadius) noexcept;
void ResetNpcPosts() noexcept;   // a new mission
// A ground vehicle an NPC in seat 0 drives (and a map command sends to a post): the stock CarBase AI (0x661440: the
// tanks, the Titan, the bikes, the Grape and the trucks of its class, the rescue vehicle), armed or not.
bool NpcDrivable(const unsigned char* vehicle) noexcept;
// The AI riders in a CarBase vehicle's gunner seats aim and fire (§7): each vehicle's input, before the stock input.
void NpcGunnersInput(unsigned char* vehicle) noexcept;
// NPC gun input belongs to the local NPC's machine, not necessarily the vehicle driver's. Registered-vehicle
// Dummies run on the host; unregistered copies use their recorded owner. All human seats are excluded.
bool AiGunner(const unsigned char* vehicle,const unsigned char* seat) noexcept;
// Whether `target` is in the air: more than 15 m over the map floor under it (an NPC crew's and an auto turret's choice
// of weapon: payload.cpp NpcWeaponCandidate).
bool GunnerAirTarget(const void* target) noexcept;
}  // namespace crew
