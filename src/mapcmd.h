// mapcmd.cpp: commanding the plugin's NPC units from the map view (docs/manual 地图 → 指挥 NPC; the user, 2026-10-06:
// "在地图上可以指挥npc", "操作 需要一个框选吧"). The map (map.cpp) calls MapCommandFrame each frame it is open; hud.cpp
// hands it the map's view (MapCommandView) and draws its readout.
// The orders themselves are the AI modules' state (heli.cpp, jet.cpp, ground.cpp): each takes a command at the one
// place it picks what it works round (its anchor / post / leader), reusing its own flight, targeting and fight.
#pragma once
#include "pvp_match.h"
#include "objref.h"
#include "march_pace.h"
#include <Windows.h>
#include "mapcmd_logic.h"
#include "map_signal.h"
#include "mapcmd_cue.h"
#include "npc_command.h"
#include "range_place.h"
#include "support_call.h"
#include "transport.h"
#include "map_loadout_row.h"
#include "map_buttons.h"

namespace crew {
using mapcmd::Command;
using mapcmd::Order;
// A new air order first reaches its patrol/hover area before it acquires another target.
// Once there, ordinary fighting continues until it leaves the wider engagement area.
// The two radii avoid alternating between a run and return at the patrol-ring boundary.
inline bool AirCommandTransit(const Command& cmd,bool& moving,const float* pos,const float* anchor,
                              float arrive,float leash) noexcept {
    if(cmd.order==Order::none){moving=false;return false;}
    const float x=pos[0]-anchor[0],z=pos[2]-anchor[2],d=x*x+z*z;
    if(d>leash*leash)moving=true;
    if(d<=arrive*arrive)moving=false;
    return moving;
}
// A unit an AI module takes map commands for: the vehicle, a short name for the map, the command it stands under,
// whether it flies (its icon is on it; a ground unit's is up its pin).
// `v` is an identity only outside the owning module; positions are copied while the object is verified live.
// `riding`: a squad whose soldiers are seated in a vehicle (its vehicle is the unit that takes the point orders; it is
// offered no recruitment: mapcmd::OffersRecruit). `recruitable`: the map offers RECRUIT for it now.
// `recruited`: a squad the player recruited (the only kind DISMISS lets go: npcai.cpp answers others "not its owner").
struct CommandUnit { const void* v; const char* name; Command now; bool air; float pos[3]{}; bool locked=false; const char* status=nullptr;
    bool riding=false; bool recruitable=false; bool recruited=false;
    bool transport=false; // a squad paired with a transport (transport.cpp): it takes point orders aboard
    const void* vehicle=nullptr; // a riding squad's vehicle (its top's): a DISMOUNT / DISMOUNT ALL given to that vehicle is its
    bool carries=false;          // a vehicle unit with a riding squad that takes orders aboard (mapcmd.cpp List): it takes them
    bool joinOnly=false;         // a script's squad the stock walk-up would have let in (VanillaRecruit=0, npcai.cpp
                                 // NativeJoinable): not locked, but it takes FOLLOW / RECRUIT alone
    // The Broken Arrow orders' state and means (2026-11-27): `holdFire` HOLD FIRE switched on (mapcmd.cpp ListUnits, the
    // table below), `high` an aircraft flying high (ALTITUDE), `sprints` it takes SPRINT (every squad: a Wing Diver's /
    // Fencer's dashes unrested, a Ranger's / Air Raider's walk rolled, npcai.cpp Mobility; a jet's afterburner),
    // `decoys` it has decoys left (DECOY: a jet's flares). SMOKE retired (no unit has smoke of its own).
    bool holdFire=false,high=false,sprints=false,decoys=false;
    bool boards=false;      // a vehicle squads get into at all (npcai.h NpcBoardable; never a jet): BOARD's (mapcmd.cpp Carrier)
    // Its own goal (npc_goal_logic.h, docs/plans/feature-2026-12-14-npc-goal.md): `goal` its npcgoal::Kind (0 none), `goalDrives`
    // the goal drives it now (no order of the player's on it: the map draws it and names it AUTO), `goalAt` its point.
    std::uint8_t goal=0; bool goalDrives=false; float goalAt[3]{};
    bool withdraws=false;   // an aircraft a support call brought (heli.cpp / jet.cpp): WITHDRAW sends it off the field; a
                            // squad paired with a support vehicle (transport.cpp TransportWithdrawable): WITHDRAW sends that
    // Its squad's number on the map and the roster (npcai.cpp Squad::number: kept through its leader's death); online the
    // host's, the same on every machine (command protocol v14). 0: a vehicle, or a client the host's has not reached yet.
    std::uint32_t squadNumber=0;
};
bool CommandVehicleLive(const ObjRef& ref) noexcept;
bool ReadCommandUnit(const ObjRef& ref,const char* name,const Command& cmd,bool air,CommandUnit* out) noexcept;
// Each module's units that take a command now (live, flown or driven by the plugin's NPC, not withdrawing), at most
// `most`; how many. Game thread.
int HeliCommandUnits(CommandUnit* out,int most) noexcept;
int JetCommandUnits(CommandUnit* out,int most) noexcept;
int GroundCommandUnits(CommandUnit* out,int most) noexcept;
// ...and a command given to one of them: false when `v` is not one of its units now. Order::none releases it (back to
// what it did before any command). Game thread.
// `focus`: a focus order's target (the enemy the player marked, as a squad's); the aircraft take it (mapcmd::AirOrder).
bool HeliCommand(const void* v,const Command& c,const ObjRef& focus={}) noexcept;
bool JetCommand(const void* v,const Command& c,const ObjRef& focus={},const ObjRef& requester={}) noexcept;
bool GroundCommand(const void* v,const Command& c) noexcept;
// npcai.cpp: the NPC soldiers' squads (one unit a squad, its leader's address; docs/notes/npc-ai-design.md §5, §6), every one
// the frame saw (a script's too, locked), and an order to one.
int SquadCommandUnits(CommandUnit* out,int most) noexcept;
bool SquadCommand(const void* leader,const Command& c) noexcept;
// npcpost.cpp: the NPC tanks keeping a post (guard moves it; release puts it back on the spawn point).
int TankCommandUnits(CommandUnit* out,int most) noexcept;
bool TankCommand(const void* v,const Command& c,const ObjRef& focus={},const ObjRef& requester={}) noexcept;
// The panel's row of a squad (hud.cpp MapCommands): its members alive, the seconds left of its dismissal's cooldown.
struct SquadRow { const void* leader; char name[24]; char status[16]; int alive; int cooldown; Command now; bool locked;
    ObjRef identity{}; // game-thread snapshot; the draw passes this unchanged, never recaptures from leader
    bool riding=false; // its soldiers seated in a vehicle (status RIDING, no recruitment offered)
    int rank=1;        // mapcmd::SquadRank: the panel's order (the rows come sorted by it)
    float hp=0.0f,hpMax=0.0f;   // its members' health summed (the roster's bars; hpMax 0: unknown)
    std::uint8_t goal=0; bool goalDrives=false;   // its own goal (CommandUnit::goal): the row's order word when it drives
    std::uint32_t number=0;   // CommandUnit::squadNumber
};
constexpr int kMapSquadRows=48;   // the squads' rows published (MapCommandReadout::squad; the roster groups them)
// Every squad listed, the ones riding and the ones a script drives (the folded panel's summary row).
struct SquadTally { int total=0,riding=0,scripted=0; };
// The squads' rows in mapcmd::SquadRank order (stable), at most `most`; how many. `tally` (may be null): all of them.
int SquadRows(SquadRow* out,int most,SquadTally* tally=nullptr) noexcept;
bool HeliSharesPost() noexcept;   // heli.cpp: guard helis on one post share its orbit (HeliGuardRadius > 0)

// The map's input a frame (map.cpp Frame, the map open): the game window in front, a pad read (its buttons), the last
// input a pad's (the pointer hidden, commands at the screen's centre), the game's mouse delta this frame (mouse units),
// the camera (its eye looking at the focus).
struct MapCmdInput {
    bool front,pad,usingPad,mouse;
    WORD buttons;
    float dx,dy;
    float eye[3],look[3];
    ObjRef requester{}; // the player owning this map viewport, supplied by map.cpp
};
// True when the map should centre on `centre` (a unit just selected by Tab / pad X). Updates in.usingPad to the
// source of this frame's command or pointer input so the map keeps the same mode next frame. Game thread.
bool MapCommandFrame(MapCmdInput& in,float* centre) noexcept;
void ResetMapCommands() noexcept;   // map.cpp ResetMap: a new mission (the selection dropped)
// The map's view as the HUD draws it (hud.cpp MapScreen, draw thread): the selection's box and clicks and the pointer's
// ground point are found on it.
void MapCommandView(const float* viewProj,float width,float height) noexcept;
// hud.cpp: the command buttons as drawn this frame (map_buttons.h; `id` each one's mapbtn::Id), for the clicks.
void MapCommandButtons(const float* rects,const int* ids,int n) noexcept;
// hud.cpp: the support bar's rows and chips as drawn (`entries` each one's catalog index), for the clicks. Up to
// kMapSupportHits (a row and a chip an entry).
// ...and the window of its tab's rows it showed (map_buttons.h ColumnWindow): the first, of how many, how many fit.
void MapCommandSupportButtons(const float* rects,const int* entries,int n,int top=0,int rows=0,int fit=0) noexcept;
// hud.cpp: the support composition panel's seats and kinds as drawn (`codes`: map_buttons.h ComposeApply's), for the clicks.
void MapCommandComposeButtons(const float* rects,const int* codes,int n) noexcept;
// hud.cpp: the loadout panel's rows as drawn (`codes`: each one's row, MapLoadoutReadout::row), for the clicks.
void MapCommandLoadoutButtons(const float* rects,const int* codes,int n) noexcept;
// Draw-thread hitboxes: four floats per rectangle (x0,y0,x1,y1), published every draw.
// Pass n=0 when a panel is absent. These calls copy snapshots and never read game objects.
void MapCommandSquadButtons(const float* rects,const ObjRef* identities,int n) noexcept; // up to 16 rows
// The roster's group headers as drawn (hud.cpp MapSquadPanel): `codes` each one's mapcmd::RosterCode (its class, and
// whether the hit is its fold arrow), up to 2 * mapcmd::kRosterGroups.
void MapCommandRosterButtons(const float* rects,const int* codes,int n) noexcept;
// The selection's cards as drawn (hud.cpp MapSelectionCards): `of` each card's first unit (CmdMark::of), up to
// kMapCards (a click keeps that kind, Shift drops it, a double click centres on it).
constexpr int kMapCards=32;
void MapCommandCardButtons(const float* rects,const std::uint64_t* of,int n) noexcept;
// The formation menu's rows as drawn (`entries`: map_buttons.h MenuEntry), up to kMapFormationEntries.
constexpr int kMapFormationEntries=24;
void MapCommandFormationButtons(const float* rects,const int* entries,int n) noexcept;
void MapCommandPayloadButtons(const float* rects,std::uint64_t token,int seat,const int* entries,int n) noexcept; // up to 16
constexpr int kMapUiPanels=32;
void MapCommandUiPanels(const float* rects,int n) noexcept; // up to kMapUiPanels complete background rectangles
// Game thread, after MapCommandFrame and before map camera steering. A press begun on UI stays
// captured until its own release, even outside that panel (left, Ctrl-left, and right mouse).
bool MapCommandPointerCaptured() noexcept;
// The left drag is the box's, not the map's pan (Ctrl held when it began): map.cpp Steer leaves the ground alone.
bool MapCommandBoxing() noexcept;
// map.cpp Close: discard hover, pending presses and the rendered view immediately, preserving selected units.
void SuspendMapCommands() noexcept;
// HOLD FIRE (H on the map; mapcmd_logic.h HoldsFire): the units switched to it by their identity (a vehicle, a squad's
// top), kept on the machine that is their authority and dropped with the mission (ResetMapCommands). UnitHoldsFire:
// switched on and not hurt within kReturnFireMs (the unit's own health sampled each ask, UnitStruck for a squad's
// member hurt) -- every module that fires for a unit asks it before a shot (npcai.cpp Drive, the drivers' and gunners'
// payloads, heli.cpp, jet.cpp). Game thread. The table is its own unit (unit_hold_fire.cpp); ClearUnitHoldFire drops it.
void SetUnitHoldFire(const void* unit,bool on) noexcept;
bool UnitHoldFire(const void* unit) noexcept;
void UnitStruck(const void* unit) noexcept;
bool UnitHoldsFire(const void* unit) noexcept;
void ClearUnitHoldFire() noexcept;
// npcai.cpp, the mark key on foot with no enemy near the screen's centre: the units selected on the map guard `at` (as G
// on the map, in a formation round it). How many accepted it; -1 none selected. Authority is checked per unit.
int MapCommandGuardAt(const float* at) noexcept;
// The scene's tick (crew.cpp SharedFrameTick and every soldier's pre-update, map.cpp MapHumanFrame; once a game frame
// whoever's map is open, the player dead or watching too): the Shift-queued points of the units this machine is the
// authority for advanced (a unit at its point is given the next one; mapcmd_logic.h Advance). Game thread.
void MapCommandQueueTick() noexcept;
// The one entry of an order to a unit this machine is the authority for, from `requester`: the map's own Dispatch for
// its units, the queue's tick, and a client's network request (command_net.cpp Execute). `queued` (Shift, a point
// order): kept after the points the unit is on its way to (accepted, nothing given yet), else given now; a plain order
// drops the unit's queue. A queued point for a unit not listed here is refused (stale), never given at once instead.
// `give`: how the order is given when it is (the network's executor, npcai.cpp NpcMapCommandForRequester).
using MapCommandGive=NpcCommandResult(*)(const ObjRef&,const mapcmd::Command&,const ObjRef&,const ObjRef&) noexcept;
NpcCommandResult MapCommandAuthority(const ObjRef& unit,const mapcmd::Command& c,const ObjRef& requester,const ObjRef& focus,
                                     bool queued,MapCommandGive give,std::uint32_t paceGroup=0) noexcept;
// The paced march (march_pace.h; P on the map, ini MapMarchPace): `paceGroup` (MapPaceGroup, 0 none) the march a
// move / attack-move given now puts the unit in. MapPaceScale: the share of its own full speed unit `unit` (a vehicle,
// a squad's top, a transport carrying a marching squad) goes at now, 1 in no march; the modules driving it scale their
// throttle by it (npcai.cpp Pursue, heli.cpp Arrive, ground.cpp Drive, npcpost.cpp NpcPostInput). A transport carrying
// squads of a march goes at the least of their shares. Game thread.
std::uint32_t MapPaceGroup() noexcept;
inline float MapPaceScale(const void* unit) noexcept {
    float least=1.0f;
    if(!unit)return least;
    for(const auto& s:pace::shares)if(s.obj==unit && ObjRef{s.obj,s.ctrl}.Is(unit) && s.scale<least)least=s.scale;
    return least;
}

// What the draw shows (hud.cpp MapScreen): the commandable units, the selection, the pointer and its box, the point,
// the last word.
constexpr int kCmdUnits=static_cast<int>(mapcmd::kMaxFormationUnits);
// A unit's mark: `name` its kind as the plugin names it (a jet's role, a heli's type, CRAWLER: hud.cpp shows it in the
// HUD's language, hudtext.h Word), `owner` whose unit it is (the HUD names a heli's and a jet's so).
constexpr std::uint8_t kCmdOwnerHeli=0,kCmdOwnerJet=1,kCmdOwnerGround=2;
// `riding`: a squad seated in a vehicle (drawn only when picked from its panel row: its vehicle's mark stands for it).
// `groups`: the RTS groups it is in (bit N-1: group N, mapcmd_logic.h GroupKey); `ways`: its Shift-queued points after
// the one it is on its way to (`way`, mapcmd_logic.h Waypoints).
struct CmdMark { float pos[3]; Command now; bool selected,air,locked; std::uint8_t owner; char name[24]; bool riding=false;
    std::uint16_t groups=0; std::uint8_t ways=0; float way[mapcmd::kWaypointsMost][3]{};
    std::uint64_t of=0;      // `of`: the unit (its top's identity; the list is sorted by address, so not its index)
    // An aircraft's altitude (ALTITUDE, V): `high` 1 high / 0 low / -1 unknown (another machine's: its authority alone
    // knows); `agl` its height over the ground below, m (-1 none found); `altSince` ms since V switched it (mapcue::kSwitchMs
    // and over: not lately).
    std::int8_t high=-1; float agl=-1.0f; std::uint32_t altSince=0xFFFFFFFFu;
    bool holdFire=false;      // HOLD FIRE on (the selection's cards)
    std::uint8_t goal=0; bool goalDrives=false; float goalAt[3]{};   // its own goal (CommandUnit::goal; another machine's: its host's)
    std::uint8_t npcSeats[5]{};   // selected vehicles only, copied while live on the game thread
    std::uint32_t squadNumber=0;   // CommandUnit::squadNumber
};
// The support catalog as the map's bar shows it (copied on the game thread: the draw reads no support state).
constexpr int kMapSupports=64;
constexpr int kMapSupportHits=kMapSupports*2;   // its rows and chips as hit (MapCommandSupportButtons)
constexpr int kMapTransportLinks=16;   // the transports' lines the map draws (MapCommandReadout::link)
// `allowed`: SupportCallForbidden none; `price`: its pt now (SupportCallPrice), `afford` the pool holds them.
struct MapSupportEntry { wchar_t name[40]; SupportIcon icon; SupportVariant variant; bool allowed; std::int32_t price; bool afford;
                         SupportTab tab; };   // `tab`: the bar's tab it is on
// The armed support's loadout panel (map_loadout.h): its entry (-1: closed), the call whose hull's loadout it is when
// another (its name; empty: its own), the rows.
struct MapLoadoutReadout { int entry=-1; int rows=0; wchar_t shared[40]{}; maploadout::Row row[maploadout::kRowsMost]{}; };
struct MapCommandReadout {
    bool allowed;              // command framework enabled; each target still validates authority and execution
    bool all;                  // every unit selected (more than one)
    int selected;              // how many are
    std::uint32_t allowedOrders=0; // union of this selection's supported Order bits (keyboard still explains refusals)
    mapbtn::CardSelection card{};  // the card's summary of the selection (map_buttons.h StateOf: what shows, what is greyed and why)
    int selectedSquads=0;      // selected, unlocked NPC squads for formation/team controls
    bool pointOk;
    float point[3];            // where G sends them (the pointer's ground point; the screen centre's with a pad)
    bool pointer;              // the mouse pointer shown at (px, py)
    float px,py;
    bool pressed=false,padUi=false;float focus[4]{};   // the button under the pointer held down; the pointer is the pad's focus among the buttons (its button: `focus`)
    bool boxing;               // a box being dragged from (bx, by) to the pointer
    float bx,by;
    int count;
    int pickable=0;            // of them, the ones the box / click / Tab take (no script's squad, no riding squad)
    CmdMark unit[kCmdUnits];
    wchar_t note[80];          // the last command's result or refusal
    bool noteFresh;
    int squads;                // the squad panel's rows (sorted: mapcmd::SquadRank; a click picks one)
    SquadTally squadTally{};   // every squad, for the roster's footer (riding, a script's: not listed, not selectable)
    unsigned rosterOpen=0x1F;  // the roster's groups unfolded (bit mapcmd::SquadClass; their headers' arrows)
    // The formation button's menu (map_buttons.h MenuEntry): open; its defences (a selected squad guards a point; the
    // first one's shape lit) and its march (a selected squad follows the player; `march` lit).
    bool formationMenu=false,formationGuard=false,formationMarch=false;int formationGuardShape=-1;
    bool dismountMenu=false;   // the DISMOUNT button's menu open (map_buttons.h kDismountMenu)
    SquadRow squad[kMapSquadRows];
    bool squadSelected[kMapSquadRows];
    std::uint16_t squadGroups[kMapSquadRows]{}; // each row's RTS groups (CmdMark::groups)
    bool sweepOn,healthOn;     // the box sweep going; health boxes for hurt soldiers (npcai.cpp)
    Order armed;               // a point order's button (or Z) clicked: the next left click on the ground is its point
    bool armedOrder;           // ...armed (Order::none with it false)
    int march;                 // the march's formation (formation.h Shape)
    bool hover;                // an enemy under the pointer (the screen centre with a pad): Q marks it, H focuses on it
    float hoverAt[3];          // its lock point
    std::uint64_t hoverOf;     // ...the enemy it is (the HUD's world label keeps its facing by it)
    int supportArmed;          // the support call armed by its bar (or C): the next left click is its point; -1 none
    int supportPick;           // the call [ / ] picked (C arms it)
    // The armed support's composition panel (map_buttons.h ComposePanel): its entry (-1: closed), its seats, the load.
    int composeEntry;
    int composeSeats;
    SupportLoadout compose;
    MapLoadoutReadout loadout;
    int supports;              // the catalog, in its order
    MapSupportEntry support[kMapSupports];
    SupportReadiness supportReady;
    std::int32_t points=0,pointsMost=0;   // the map's support pt (support_points.h): the pool, its most
    int supportTab=0;          // the bar's tab shown (support_call.h SupportTab)
    int supportTop=0;          // the first of its rows the wheel scrolled to (map_buttons.h ColumnWindow)
    bool supportReveal=false;  // [ ] picked since: the window moves to show the pick
    wchar_t supportStatus[128];
    // The transports' pairs (transport.cpp TransportLinks): a squad on foot and its vehicle, a thin line between them.
    int links=0;
    TransportLink link[kMapTransportLinks]{};
    // The test range's 「摆放」 panel (range_place.h; debug_spawn.cpp RangePlaceOn): there at all, a session on (it only
    // says why it refuses), shut or open, the category shown, the row picked in it (its place), the row armed (kEntries
    // index, -1 none), each row's state now (debugspawn::RowState).
    bool placeOn=false,placeOnline=false,placeOpen=false;
    int placeCategory=0,placePick=0,placeArmed=-1;
    int placeTop=0;            // the first row the shown category's list scrolled to (range_place.h Panel::top)
    debugspawn::RowState placeState[debugspawn::kEntryCount]{};
    // Tab's sub-selection (mapcmd_logic.h NextSub): the kind the orders go to ("" every selected unit), of how many kinds.
    char subKind[24]{};
    int subKinds=0;
    // A right drag laying a line (mapcmd_logic.h LineOf) from `lineFrom` to the pointer's ground point `lineTo`.
    bool dragLine=false;
    float lineFrom[3]{},lineTo[3]{};
    // The selection's switches as the card lights them: HOLD FIRE on, flying high (any of the active units), the paced march.
    bool holdFireOn=false,highOn=false,paced=false;
    mapcue::Altitudes altitudes{};   // the active selection's aircraft by altitude (the ALTITUDE button's word and tip)
    // The pings (F1-F4; command protocol v11 Kind::ping): this machine's and the room's, each shown kPingMs
    // (map_signal.h: the one list the view shows too).
    using Ping=mapsignal::Signal;
    static constexpr int kPings=mapsignal::kKept;
    static constexpr std::uint64_t kPingMs=mapsignal::kShowMs;
    int pings=0;
    Ping ping[kPings]{};
};
bool PlayerMapCommands(MapCommandReadout* out) noexcept;
// hud.cpp: the 「摆放」 panel's click targets as drawn (`codes`: map_buttons.h-style codes, kPlace* below), for the clicks.
constexpr int kPlaceTab=0x1000,kPlaceToggle=0x2000,kPlacePageUp=0x2001,kPlacePageDown=0x2002;   // a row's code: its kEntries index
constexpr int kMapPlaceItems=rangeplace::kWindow+debugspawn::kCategoryCount+3;
// `window`: the list's rows drawn (with a pad too, where no click target is published): what a page is (range_place.h).
void MapCommandPlaceButtons(const float* rects,const int* codes,int n,int window) noexcept;
// map.cpp Steer, before the wheel zooms: a wheel over the support bar or the 「摆放」 list scrolls it instead (`delta` WHEEL_DELTA units, +
// away from the user). True when taken. Game thread.
bool MapCommandWheel(int delta) noexcept;
// The legend's title row as drawn (hud.cpp MapLegend; null: none, a pad), and whether it is open (a click on it turns
// it). Any thread.
// Right of splitX toggles the enemy overlay independently of the legend.
void MapCommandLegendButton(const float* rect,float splitX=0.f) noexcept;
bool MapEnemyMarks() noexcept;
bool MapLegendOpen() noexcept;
struct PvpStatus;
// The panel's rows (map_pvp_input.h): the host's mode and relation preset, one row per faction; kPvpFold: the panel's
// title row (a click opens / folds it: MapPvpOpen).
constexpr int kPvpModeToggle=0,kPvpPreset=1,kPvpFaction0=2,kPvpFold=kPvpFaction0+pvp_match::kFactionCount,kMapPvpItems=kPvpFold+1;
bool MapPvpOpen() noexcept;
// The exact rendered state accompanies every action; stale world/revision/member identity is rejected on use.
void MapCommandPvpButtons(const float* rects,const int* codes,int n,const PvpStatus* snapshot) noexcept;
int MapPvpPadSelection() noexcept; // selected code, -1 when R3 has not focused the panel
// map.cpp ReadToggles: the 「摆放」 panel takes the pad's A and B (placing, shutting it) while it is open, and until both
// are let go after it shut: the map's own A (centre on the player) and B (close the map) wait. Any thread.
bool MapCommandEscape() noexcept;   // Esc: one layer shut (an open menu, a point armed, the pad's button focus); false: none was
bool MapPadOnButtons() noexcept;     // the pad's focus is among the map's buttons (its key line)
bool MapPadArmed() noexcept;         // the pad's A gives the armed point, its B leaves it
bool MapPlaceHoldsPad() noexcept;
}  // namespace crew
