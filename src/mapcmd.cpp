// Commanding the plugin's NPC units from the map view (docs/manual 地图 → 指挥 NPC; the user, 2026-10-06: "在地图上可以指挥
// npc", "操作 需要一个框选吧"). While the map (map.cpp) is open:
//  - the units: the helis the plugin flies (heli.cpp), its jets, rotor carriers and drones with no carrier (jet.cpp), the
//    Depth Crawlers it drives (ground.cpp) -- each module lists the ones that take an order now (mapcmd.h);
//  - the controls are Broken Arrow's (the user, 2026-11-27: 「把指挥改成断箭的操作方式吧，全照抄」; the keys map_keys.h,
//    each rebindable in the ini as Map*Key). The mouse moves a pointer the HUD draws (the game's own mouse delta: the
//    game has no cursor of its own there): a left click selects the unit under it (Shift adds / takes it out; twice:
//    every unit of its kind on the screen) or, on empty ground, clears the selection; a left drag boxes (mapcmd_logic.h
//    Box, Click, SelectKind); Ctrl+A every unit. WASD and the middle drag move the camera, the wheel zooms;
//  - the RTS groups (mapcmd_logic.h GroupKey): Ctrl+1-9 keeps the selection as a group, 1-9 selects it again (twice: the
//    map centres on it), held by every member's identity (mapcmd_logic.h UnitRef) and found again through any member
//    alive after its leader's death, on a guest too (npcai.cpp NpcSquadTopOf; NpcSquadSuccessor on the host);
//    the pad's D-pad groups 1-4;
//  - Tab steps the selection's kinds (mapcmd_logic.h SubKinds / NextSub: the orders reach that kind alone), then all
//    again; the pad's X steps one unit at a time (mapcmd_logic.h Cycle);
//  - the right button let go, by what is under it (mapcmd_logic.h RightClickOrder): an enemy: focus fire on it; the
//    player's own mark: FOLLOW; a friendly vehicle: BOARD; the ground: a move there. A right drag lays a line across its
//    length, the units spread on it facing away from the eye (mapcmd_logic.h LineOf / LineSlot; v11's line param).
//    Shift with any point order queues it after the ones before it (mapcmd_logic.h Waypoints), kept by the unit's
//    authority (MapCommandAuthority: this machine's for its own units, the host's for the others through the queued
//    flag) and advanced by the scene's tick (MapCommandQueueTick: every frame, any map shut, the player dead or
//    watching);
//  - Q attack-move, F fast move, R reverse, U unload at (U twice: everyone off now), T fire mission (the support picked
//    with [ ]) arm the next left click on the map as their point (the pad: A at the screen's centre; the right button or
//    the pad's B leaves it); E stops (the queue too); H hold fire, V altitude switch for the active units; Z sprint,
//    X smoke, C decoys, B back to base at once; F1-F4 pings seen by everyone in the room. The card's buttons: guard,
//    hold, formation, sweep, health, pace. The pad: Y tapped an attack-move at the screen's centre, held HOLD; RB
//    follow; LB stop;
// The pointer's point: the map ray under it (mapcmd_logic.h ScreenRay on the view the HUD last drew), else that ray's
// meeting with the level ground through the focus (RayLevel).
// Online, owned units execute through their real AI authority. Replica squads are selected by native identity and
// requested through command_net; accepted transport is displayed separately from the correlated authority result.
// Remote vehicle commands are not fabricated by writing a local copy. Every order goes one way (Dispatch: this machine's
// units through MapCommandAuthority, the others' in one request), the formation (its card button and menu) too.
#include "edf/input_source.h"
#include "step_fresh.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "debug_spawn_api.h"
#include "heli.h"
#include "jet.h"
#include "netprobe.h"
#include "payload.h"
#include "damagestats.h"
#include "mapcmd.h"
#include "campaign_field.h"
#include "formation.h"
#include "map_buttons.h"
#include "hudtext.h"
#include "map_card_text.h"
#include "npcai.h"
#include "npc_command.h"
#include "command_net.h"
#include "online_authority.h"
#include "layout.h"
#include "memory.h"
#include "map_cam.h"
#include "npc_mark.h"
#include "support_call.h"
#include "support_aircraft.h"
#include "jetaudio.h"
#include "sound.h"
#include "support_points.h"
#include "support_warning.h"
#include "barrage_plan.h"
#include "transport.h"
#include "loadout_store.h"
#include "map_loadout.h"
#include "mod_file.h"
#include "support_net.h"
#include "support_variants.h"
#include "support_config.h"
#include <Xinput.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include "map_pvp_input.h"
#include "map_enemy_ui.h"
#include "focus_nav.h"
#include "march_pace.h"
#include "origin_shift.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace crew {
bool SupportWithdrawVehicle(const void* vehicle) noexcept;   // support_dispatch.cpp: a support vehicle sent off the field
bool RequestPayloadSelection(std::uint64_t token,int seat,int entry) noexcept;
namespace {
// Freshness by the scene step (step_fresh.h). The map closed is an explicit state: SuspendMapCommands (map.cpp Close,
// the pause menu included) zeroes frameAt / readoutAt / view.at; the step count covers a frame no longer called.
constexpr ULONGLONG kNoteMs=3000;        // the last command's word shown this long
constexpr float kPointFar=8000.0f;       // m: the map ray under the pointer reaches this far
constexpr float kPointerGain=1.0f;       // px (at 1080 lines) a mouse unit
constexpr float kClickMove=6.0f;         // mouse units: a left press that moved less is a click, not a pan
constexpr float kClickBox=6.0f;          // px: a Ctrl box smaller than this both ways is a click
constexpr float kClickRadius=22.0f;      // px (at 1080 lines) round a unit's icon a click takes it
constexpr float kPadPickRadius=90.0f;    // px (at 1080 lines) round the screen centre L3 takes an enemy

enum class Owner : std::uint8_t { heli, jet, ground, squad, tank };
struct Entry { CommandUnit u; Owner owner; ObjRef id{}; };   // id: its identity when listed (the module had it live)
struct DispatchFlags { bool queue=false,paced=false; };      // Dispatch: Shift (a point after the ones before it); the paced march (P)

// The orders' keys are Broken Arrow's (map_keys.h, ini Map<name>Key; the user, 2026-11-27: 「把指挥改成断箭的操作方式吧，全照
// 抄」): `order[mapkeys::Key]`. The rest of the old letters (J H B N K U T Y O P Z V X C) went to the card's buttons.
struct Keys { bool shift,ctrl,alt,left,right,middle,padNext,padGuard,padFollow,padRelease,
             order[mapkeys::count],all,digit[9],supportPrev,supportNext,
             // The test range's 「摆放」 panel (range_place.h): , . / Enter Backspace; the pad's D-pad, A, B.
             placePrev,placeNext,placeCategory,placeEnter,placeClose,padUp,padDown,padLeft,padRight,padA,padB,padPvp,padEnemy,
             entryTurn; };   // G: the armed flown call's way in turned (Shift: back)

// --- The game thread's own ---
struct Game {
    mapcmd::Selection sel;
    ObjRef selected[kCmdUnits]; // identity when selected; an address recycled since then is another unit
    mapcmd::UnitRef selRef[kCmdUnits]; // ...and its members' (a squad found again through any of them)
    Keys was;
    stepfresh::Step frameAt;    // the step of the last frame (0 / a gap: the map was closed, no edges the first frame)
    int count;
    Entry list[kCmdUnits];
    mapcmd::PointerPosition pointer; // placed once the first rendered viewport arrives
    bool boxing,pressing;       // a Ctrl + left drag / a plain left press (a click unless it moves kClickMove)
    float bx,by,moved;
    wchar_t note[80];
    ULONGLONG noteAt;
    // The last ALTITUDE given (the user, 2026-11-27: 「按v上下高度一点反馈没有」): the aircraft it switched (their tags blink
    // mapcue::kSwitchMs), when.
    mapcmd::UnitKey altSwitched[kCmdUnits];int altSwitchedN;ULONGLONG altSwitchedAt;
    int button;                 // the button a click let go on this frame (mapbtn::Id), -1 none
    // What the next left click on the ground is (one at a time: arming one disarms the other): a point order's point
    // (its button), a support call's point (its bar's row or chip); `armedClick` that click this frame.
    bool armedOrder=false;Order armed=Order::none;
    int armedSupport=-1;
    // An armed ground run's (SupportGroundRun) left press on the map (the user, 2026-11-27: the way first, then the
    // length; Broken Arrow's order drag): its line's start (`runStarted`: the press had a ground point); the drag from it
    // its way and length (sortie_plan.h RunFromDrag), let go: called.
    bool runStarted=false;
    float runStart[3]{};
    // The armed flown call's way in (the user, 2026-11-26: 「叫支援的时候应该可以调整入场方向」): from the player toward its
    // point turned by G this many eighths (0: not turned); a gun run's or a carpet's line is its own way in.
    int entryTurn=0;
    // The armed support's composed load (map_buttons.h ComposePanel), while it has seats; -1 none.
    int composeEntry=-1;SupportLoadout compose{};
    // The armed support's loadout panel (map_loadout.h, LoadoutRows): built for this entry (-1: none), when (its rows'
    // states change as the mission preloads and a peer's hello comes: built again every kLoadoutRowsMs), the rows.
    MapLoadoutReadout loadout{};int loadoutBuilt=-1;ULONGLONG loadoutAt=0;
    bool armedClick=false;
    int supportPick;
    int supportTab=0;          // the bar's tab shown (a click on a tab; [ ] picking into another tab: that tab)
    int supportTop=0;          // the first of its rows shown (the wheel over the bar; a click on a tab: its top)
    bool supportReveal=false;  // [ ] picked since the wheel last moved it: the bar shows the pick
    int marchPace=-1;           // the paced march (the card's PACE): 1 the slowest unit's pace, 0 each at full speed, -1 MapMarchPace's
    unsigned rosterOpen=mapcmd::kRosterAllOpen;   // the roster's groups unfolded (their headers' arrows; kept all mission)
    // The selection's cards (hud.cpp MapSelectionCards): the last card clicked and when (a second click: centred on its
    // units, `cardCentre` taken by MapCommandFrame).
    std::uint64_t cardClickOf=0;ULONGLONG cardClickAt=0;bool cardCentre=false;float cardCentreAt[3]{};
    bool formationMenu=false;   // the formation button's menu open (map_buttons.h MenuEntry)
    bool dismountMenu=false;    // the DISMOUNT button's menu open (map_buttons.h kDismountMenu): one menu at a time
    ObjRef boardInto{};         // this frame's BOARD into this vehicle (the right button on its mark), else BoardFocus's
    bool rpressing=false,rOnUi=false;float rmoved=0.0f; // a right press (a click unless it moves kClickMove), begun on UI
    bool rightClick=false,rightOnUi=false;               // ...let go without a drag this frame
    ObjRef hover;               // original identity under the pointer; never recaptured from a cached address
    float hoverAt[3];
    // A right press's ground point (`rStartOk`), and a right drag let go this frame on the map far enough to lay a line
    // (mapcmd_logic.h LineOf) from `lineFrom` to `lineTo`.
    bool rStartOk=false;float rStart[3]{};
    bool rightLine=false;float lineFrom[3]{},lineTo[3]{};
    // Tab's sub-selection (mapcmd_logic.h NextSub): the kind the orders go to, "" every selected unit (Active).
    char subKind[24]{};
    enum class UiKind : std::uint8_t { none,command,squad,payload,support,panel,roster,formation,compose,loadout,stats,place,pvp,enemy,legend,card };
    struct UiHit { UiKind kind=UiKind::none;int id=-1;ObjRef identity{};std::uint64_t token=0;int seat=-1,entry=-1; PvpStatus pvp{}; enemy_control::Snapshot enemy{}; };
    UiHit uiPress{};
    bool uiLeft=false,uiRight=false,rowPicked=false,suppressLeft=false,suppressRight=false;
    ObjRef requester{},focus{};
    // The RTS groups (mapcmd_logic.h GroupKey): each one's units by every member's identity (mapcmd_logic.h UnitRef: a
    // squad found again through any member alive), kept while the map is shut and dropped with the mission
    // (ResetMapCommands); the number keys' double tap; the pad's held buttons.
    mapcmd::UnitRef group[mapcmd::kGroups][mapcmd::kMaxSel]{};int groupN[mapcmd::kGroups]{};
    mapcmd::Tap tap{};
    mapcmd::Held padY{},padDir[4]{};
    // The pad's focus among the buttons (X held: in and out; the D-pad walks them, A clicks): the pointer stands on it.
    mapcmd::Held padX{};
    rangeplace::Repeat uiDir[4]{};
    bool padUi=false,uiPressed=false;
    mapbtn::Rect padUiAt{};
    const void* clickUnit=nullptr;ULONGLONG clickAt=0;   // the last click's unit and when (a second one: its kind)
    NpcCommandReason failure=NpcCommandReason::none;
    unsigned affected=0;
    // The last command's units that did not take it, by why (the log: "0 of 32 units took it" said nothing of why).
    int skipScript=0,skipRiding=0,skipCannot=0,skipRemote=0,skipFailed=0;
    std::uint32_t networkRequest=0;unsigned networkQueued=0;
    Order networkOrder=Order::none;
    wchar_t networkMessage[128]{};
    // The test range's 「摆放」 panel (range_place.h): its state, this frame's presses on it (the clicks UiClick takes, the
    // keys), whether it is there this mission (debug_spawn.cpp RangePlaceOn).
    rangeplace::Panel place{};
    rangeplace::Press placePress{};
    rangeplace::Repeat placeUp{},placeDown{};   // , . and the D-pad held: the rows walked (range_place.h Repeats)
    bool placeOn=false;
    pvpmenu::Pad pvpPad{};
    // The enemy-control target: chosen only by the user (a left click on its map mark, L3 at
    // the screen centre, or the card's arrows), never by where the pointer happens to pass.
    ObjRef enemyCandidate{};
    float enemyAimOffset[3]{};  // its picked lock point less its position, to keep the map mark on it
    bool enemyOpen=false;       // the card unfolded: changed only by its title click, a pick or L3
    enemyui::State enemyMenu{};
    MapEnemyControlReadout enemy{};
    bool enemyPadFire=false;int enemyPadEntry=-1;enemy_control::Snapshot enemyPadFireSnapshot{};
};
Game game{};
std::atomic<bool> pvpHoldsPad{false};
std::atomic<bool> enemyHoldsPad{false};
std::atomic<int> pvpPadSelection{-1};
std::atomic<bool> placeHoldsPad{false};   // MapPlaceHoldsPad
std::atomic<bool> armedHoldsPad{false};   // MapPlaceHoldsPad too: a point armed (Q F R U T), the pad's A its click, B off
std::atomic<bool> uiHoldsPad{false};      // MapPlaceHoldsPad too: the pad's focus among the buttons, until its A / B is let go
std::atomic<bool> pvpOpen{false};         // MapPvpOpen: the PVP panel unfolded by a click on its title
std::atomic<bool> showEnemyMarks{false};
std::atomic<bool> legendOpen{false};      // MapLegendOpen: the legend unfolded by a click on its title
std::atomic<bool> boxingNow{false};
std::atomic<bool> pointerCaptured{false};

// --- The view the HUD last drew the map with (under `viewLock`) ---
constexpr int kUiItems=16;
struct View {
    // at: the step the draw saw (stepfresh::kFromDraw)
    float vp[16],w,h; stepfresh::Step at; int buttons; mapbtn::Rect button[mapbtn::kCount]; int id[mapbtn::kCount];
    int squads=0,payloads=0,panels=0,supports=0;
    mapbtn::Rect squad[kUiItems]{},payload[kUiItems]{},panel[kMapUiPanels]{},support[kMapSupportHits]{};
    int supportEntry[kMapSupportHits]{};
    int supportTop=0,supportRows=0,supportFit=0;   // the window of the tab's rows the bar showed (map_buttons.h ColumnWindow)
    int composes=0;mapbtn::Rect compose[mapbtn::kComposeItems]{};int composeCode[mapbtn::kComposeItems]{};
    int loadouts=0;mapbtn::Rect loadout[maploadout::kRowsMost]{};int loadoutCode[maploadout::kRowsMost]{};
    bool pvpVisible=false;
    int pvps=0;mapbtn::Rect pvp[kMapPvpItems]{};int pvpCode[kMapPvpItems]{};PvpStatus pvpStatus{};
    bool enemyVisible=false;int enemies=0;mapbtn::Rect enemy[kMapEnemyItems]{};int enemyCode[kMapEnemyItems]{};enemy_control::Snapshot enemyStatus{};
    int places=0;mapbtn::Rect place[kMapPlaceItems]{};int placeCode[kMapPlaceItems]{};   // the 「摆放」 panel
    int placeWindow=0;                                     // ...its list's rows drawn (0: shut / not drawn)
    bool legend=false;mapbtn::Rect legendRow{};float legendSplit{};            // the legend's title row
    ObjRef squadIdentity[kUiItems]{};
    int rosters=0;mapbtn::Rect roster[2*mapcmd::kRosterGroups]{};int rosterCode[2*mapcmd::kRosterGroups]{};   // the roster's headers
    int cards=0;mapbtn::Rect card[kMapCards]{};std::uint64_t cardOf[kMapCards]{};   // the selection's cards
    int menus=0;mapbtn::Rect menu[kMapFormationEntries]{};int menuEntry[kMapFormationEntries]{};   // the formation menu's rows
    std::uint64_t payloadToken=0;int payloadSeat=-1,payloadEntry[kUiItems]{};
};
View view{};
SRWLOCK viewLock=SRWLOCK_INIT;

// --- Published for the draw (under `lock`) ---
MapCommandReadout readout{};
MapEnemyControlReadout enemyReadout{};
stepfresh::Step readoutAt=0;
SRWLOCK lock=SRWLOCK_INIT;

bool Down(int vk) noexcept { return (edf::AsyncKey(vk)&0x8000)!=0; }

// Every unit that takes an order now, in a stable order (the vehicles' addresses), into `list`; how many.
int ListUnits(Entry* list) noexcept {
    CommandUnit buf[kCmdUnits];
    int count=0;
    auto add=[&](int n,Owner o){ for(int i=0;i<n && count<kCmdUnits;++i)list[count++]=Entry{buf[i],o,ObjRef::Of(buf[i].v)}; };
    add(HeliCommandUnits(buf,kCmdUnits),Owner::heli);
    add(JetCommandUnits(buf,kCmdUnits-count),Owner::jet);
    add(GroundCommandUnits(buf,kCmdUnits-count),Owner::ground);
    add(TankCommandUnits(buf,kCmdUnits-count),Owner::tank);
    add(SquadCommandUnits(buf,kCmdUnits-count),Owner::squad);
    // A vehicle unit carrying a squad that takes orders: DISMOUNT / DISMOUNT ALL given to it are that squad's (the user,
    // 2026-10-09: the crew's squad is not boxed with its vehicle any more, so the vehicle is where its crew is told off).
    for(int i=0;i<count;++i) {
        const Entry& q=list[i];
        if(q.owner!=Owner::squad || q.u.locked || !q.u.riding || !q.u.vehicle)continue;
        for(int k=0;k<count;++k)if(list[k].owner!=Owner::squad && list[k].u.v==q.u.vehicle)list[k].u.carries=true;
    }
    for(int i=0;i<count;++i) {
        list[i].u.holdFire=UnitHoldFire(list[i].u.v);
        // BOARD's vehicles (Carrier): a unit squads get into at all; a jet never (its pilot's alone).
        list[i].u.boards=list[i].owner!=Owner::squad && list[i].owner!=Owner::jet && NpcBoardable(list[i].u.v);
    }
    std::sort(list,list+count,[](const Entry& a,const Entry& b){ return std::less<const void*>()(a.u.v,b.u.v); });
    return count;
}
void List(Game& g) noexcept { g.count=ListUnits(g.list); }

// --- A unit's identity that outlives its top (mapcmd_logic.h UnitRef) ---
mapcmd::UnitKey Key(const ObjRef& r) noexcept { return mapcmd::UnitKey{r.obj,r.ctrl}; }
ObjRef RefOf(const mapcmd::UnitKey& k) noexcept { return ObjRef{k.obj,k.ctrl}; }
// The unit `e` as a UnitRef: its top (the vehicle, the squad's top) and, a squad, its members now (npcai.cpp).
mapcmd::UnitRef Capture(const Entry& e) noexcept {
    mapcmd::UnitRef r{};r.top=Key(e.id);
    if(e.owner!=Owner::squad)return r;
    ObjRef members[mapcmd::kUnitMembers];
    const int n=NpcSquadMembers(e.u.v,members,mapcmd::kUnitMembers);
    mapcmd::UnitKey keys[mapcmd::kUnitMembers];
    for(int i=0;i<n;++i)keys[i]=Key(members[i]);
    mapcmd::Remember(r,r.top,keys,n);
    return r;
}
// The top of what `k` names now: a living soldier's squad top (the native follow tree), a live vehicle itself; false
// for one dead or gone (another object at its address).
bool TopNow(const mapcmd::UnitKey& k,mapcmd::UnitKey* top) noexcept {
    if(!k.obj)return false;
    ObjRef t;
    if(NpcSquadTopOf(RefOf(k),&t)){*top=Key(t);return true;}
    __try {
        const auto* o=static_cast<const unsigned char*>(k.obj);
        if(!Readable(o,kSelfCtrl+sizeof(void*)) || !Readable(o,kDead+1) || !RefOf(k).Is(o) || o[kDead])return false;   // a live soldier: NpcSquadTopOf above
        *top=k;return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// Where `r`'s unit is in `list` now (mapcmd_logic.h ResolveUnit; the host's own record of a hand-over first), -1 none;
// `alive`: whether any of it lives still.
int Resolve(mapcmd::UnitRef& r,const Entry* list,int count,bool* alive) noexcept {
    mapcmd::UnitKey keys[kCmdUnits];
    for(int i=0;i<count;++i)keys[i]=Key(list[i].id);
    ObjRef next;
    if(NpcSquadSuccessor(RefOf(r.top),&next))
        for(int i=0;i<count;++i)if(mapcmd::SameKey(keys[i],Key(next))){r.top=keys[i];if(alive)*alive=true;return i;}
    return mapcmd::ResolveUnit(r,keys,count,&TopNow,alive);
}
// `r` refreshed from its unit listed now (`e`): its members as they are, the ones it had and still may come back kept.
void Refresh(mapcmd::UnitRef& r,const Entry& e) noexcept {
    const mapcmd::UnitRef now=Capture(e);
    mapcmd::Remember(r,now.top,now.member,now.n);
}

void KeepSelection(Game& g,const void* const* ids) noexcept {
    // A selected squad whose top died is the same squad under its new top, found through any member still alive
    // (mapcmd_logic.h UnitRef), not lost from the selection.
    for(int i=0;i<g.sel.n;++i) {
        if(mapcmd::IndexOf(ids,g.count,g.sel.id[i])>=0 || g.selected[i].obj!=g.sel.id[i])continue;
        const int k=Resolve(g.selRef[i],g.list,g.count,nullptr);
        if(k<0 || g.sel.Has(g.list[k].u.v))continue;
        g.sel.id[i]=g.list[k].u.v;g.selected[i]=g.list[k].id;
    }
    mapcmd::Keep(g.sel,ids,g.count);
    for(int i=g.sel.n-1;i>=0;--i) {
        const void* id=g.sel.id[i];
        bool same=false;
        if(Readable(id,kSelfCtrl+sizeof(void*)))
            for(const auto& old:g.selected)if(old.Is(id)){same=true;break;}
        if(!same)g.sel.Remove(id);
    }
    for(int i=0;i<g.count;++i)if(g.list[i].u.locked)g.sel.Remove(g.list[i].u.v);   // a script took it over (Picked)
}

void RememberSelection(Game& g) noexcept {
    static mapcmd::UnitRef was[kCmdUnits];   // game thread only; too big for its stack
    std::memcpy(static_cast<void*>(was),g.selRef,sizeof(was));
    for(int i=0;i<kCmdUnits;++i) {
        g.selected[i]=i<g.sel.n ? ObjRef::Of(g.sel.id[i]) : ObjRef{};
        g.selRef[i]=mapcmd::UnitRef{};
        if(i>=g.sel.n)continue;
        g.selRef[i].top=Key(g.selected[i]);
        for(const auto& old:was)if(mapcmd::Names(old,g.selRef[i].top)){g.selRef[i]=old;g.selRef[i].top=Key(g.selected[i]);break;}
        for(int k=0;k<g.count;++k)if(g.list[k].u.v==g.sel.id[i]){Refresh(g.selRef[i],g.list[k]);break;}
    }
}

// An order to unit `e` (this machine its authority) from `requester`: what its module did with it. `list` the units
// listed with it (a vehicle's riding squads); `sel` the selection it came with (a squad selected too gives its own), may
// be null (a queued point, a network request).
NpcCommandResult GiveUnit(const Entry& e,const Command& order,const ObjRef& requester,const ObjRef& focus,
                          const Entry* list,int count,const mapcmd::Selection* sel) noexcept {
    const auto picked=[&](const void* v){return sel && sel->Has(v);};
    // DISMOUNT / DISMOUNT ALL to a vehicle: its riding squads' (each once: not those selected themselves, their own row
    // gives it).
    if(e.owner!=Owner::squad && mapcmd::DismountOrder(order.order)) {
        NpcCommandResult all{NpcCommandReason::failed,0};bool any=false;
        for(int i=0;i<count;++i) {
            const Entry& q=list[i];
            if(q.owner!=Owner::squad || q.u.locked || q.u.vehicle!=e.u.v || picked(q.u.v))continue;
            const auto result=NpcSquadCommandForRequester(ObjRef::Of(q.u.v),order,requester,focus);
            if(!result.Accepted()){if(!any)all.reason=result.reason;}
            else{all.affected+=result.affected;any=true;all.reason=NpcCommandReason::none;}
        }
        return all;
    }
    // A transport carrying its squad (transport.cpp; the user, 2026-10-09: "卡车之类的运输载具改成断剑那种操作方式"): a point
    // order to the vehicle is the squad's (they ride there and get off short of the point), unless the squad is selected
    // too (its own row gives it, once).
    if(e.owner!=Owner::squad && mapcmd::PointOrder(order.order))
        if(const void* rider=TransportRiderOf(e.u.v); rider && !picked(rider))
            return NpcSquadCommandForRequester(ObjRef::Of(rider),order,requester,focus);
    // A vehicle's module keeps one point (its post / anchor): a move or an attack-move reaches it as a guard of it.
    // REVERSE MOVE reaches a tank as itself (npcpost.cpp TankCommand backs onto the point); the param (a line's, a
    // switch's) goes with it.
    const Command c=e.owner==Owner::squad ? order :
        Command{mapcmd::VehicleCommandOf(order.order,e.owner==Owner::tank),{order.at[0],order.at[1],order.at[2]},order.param};
    const auto done=[](bool ok){return ok ? NpcCommandResult{NpcCommandReason::none,1} : NpcCommandResult{NpcCommandReason::failed,0};};
    // HOLD FIRE is the table's (every module asks UnitHoldsFire before a shot); a squad's and a tank's go through npcai.cpp
    // (the network's executor too), the aircraft's and the crawlers' are set here.
    if(c.order==Order::holdFire && e.owner!=Owner::squad && e.owner!=Owner::tank){SetUnitHoldFire(e.u.v,c.param!=0);return done(true);}
    if(order.order==Order::withdraw && campaign::CanRally(e.u.v))return done(campaign::Rally(e.u.v,requester.obj));
    // WITHDRAW to an aircraft a call brought: off the field as transport.cpp's (StartLeave / JetWithdrawNow; Retire deletes it).
    if(c.order==Order::withdraw && (e.owner==Owner::heli || e.owner==Owner::jet))return done(SupportWithdrawVehicle(e.u.v));
    switch(e.owner) {
    case Owner::heli: return done(HeliCommand(e.u.v,c,focus));
    case Owner::jet: return done(JetCommand(e.u.v,c,focus,requester));
    case Owner::ground: return done(GroundCommand(e.u.v,c));
    case Owner::squad: return NpcSquadCommandForRequester(ObjRef::Of(e.u.v),c,requester,focus);
    case Owner::tank: return NpcMapCommandForRequester(ObjRef::Of(e.u.v),c,requester,focus);
    }
    return NpcCommandResult{NpcCommandReason::failed,0};
}
bool Give(Game& g,const Entry& e,const Command& order) noexcept {
    const auto result=GiveUnit(e,order,g.requester,g.focus,g.list,g.count,&g.sel);
    if(!result.Accepted())g.failure=result.reason;
    else g.affected+=result.affected;
    return result.Accepted();
}

// The ground point along the ray from `eye` along unit `dir`: the first floor the map ray meets (a cave's roof seen from
// above passed through: map_floor.h), else the level plane at `level`.
bool GroundAlong(const float* eye,const float* dir,float level,float* point) noexcept {
    const float end[3]={eye[0]+dir[0]*kPointFar,eye[1]+dir[1]*kPointFar,eye[2]+dir[2]*kPointFar};
    float hit[3];
    if(MapFloorRay(eye,end,hit)>=0.0f && std::isfinite(hit[0]+hit[1]+hit[2])){std::memcpy(point,hit,12);return true;}
    return mapcmd::RayLevel(eye,dir,level,point);
}
// `placeKeys`: the 「摆放」 panel can be used this frame (the test range, offline): only then are its keys read, so on any other map
// , . / Enter Backspace stay the game's and never count as the keyboard taking over from the pad.
Keys ReadKeys(const MapCmdInput& in,bool placeKeys) noexcept {
    Keys k{};
    if(in.front) {
        k.shift=Down(VK_SHIFT);k.ctrl=Down(VK_CONTROL);k.alt=Down(VK_MENU);
        k.left=Down(VK_LBUTTON);k.right=Down(VK_RBUTTON);k.middle=Down(VK_MBUTTON);
        // The orders (map_keys.h): WASD stay the camera's pan (map.cpp Steer), Ctrl+A every unit (the map does not pan
        // with Ctrl held).
        const mapkeys::Keys keys=mapkeys::Of(Cfg());
        for(int i=0;i<mapkeys::count;++i)k.order[i]=keys.vk[i]>0 && Down(keys.vk[i]);
        k.all=k.ctrl && Down('A');
        for(int d=0;d<9;++d)k.digit[d]=Down('1'+d);
        k.supportPrev=Down(VK_OEM_4);k.supportNext=Down(VK_OEM_6);k.entryTurn=Down('G');
        if(placeKeys) {
            k.placePrev=Down(VK_OEM_COMMA);k.placeNext=Down(VK_OEM_PERIOD);k.placeCategory=Down(VK_OEM_2);
            k.placeEnter=Down(VK_RETURN);k.placeClose=Down(VK_BACK);
        }
    }
    if(in.pad) {
        const WORD b=in.buttons;
        k.padNext=(b&XINPUT_GAMEPAD_X)!=0;k.padGuard=(b&XINPUT_GAMEPAD_Y)!=0;
        k.padFollow=(b&XINPUT_GAMEPAD_RIGHT_SHOULDER)!=0;k.padRelease=(b&XINPUT_GAMEPAD_LEFT_SHOULDER)!=0;
        k.padUp=(b&XINPUT_GAMEPAD_DPAD_UP)!=0;k.padDown=(b&XINPUT_GAMEPAD_DPAD_DOWN)!=0;
        k.padLeft=(b&XINPUT_GAMEPAD_DPAD_LEFT)!=0;k.padRight=(b&XINPUT_GAMEPAD_DPAD_RIGHT)!=0;
        k.padA=(b&XINPUT_GAMEPAD_A)!=0;k.padB=(b&XINPUT_GAMEPAD_B)!=0;
        k.padPvp=(b&XINPUT_GAMEPAD_RIGHT_THUMB)!=0;
        k.padEnemy=(b&XINPUT_GAMEPAD_LEFT_THUMB)!=0;
    }
    return k;
}

const char* OrderName(Order o) noexcept {
    switch(o) {
    case Order::guard: return "GUARD";
    case Order::follow: return "FOLLOW";
    case Order::engage: return "ENGAGE";
    case Order::focus: return "FOCUS FIRE";
    case Order::board: return "BOARD";
    case Order::dismount: return "DISMOUNT";
    case Order::dismountAll: return "DISMOUNT ALL";
    case Order::dismiss: return "DISMISS";
    case Order::recruit: return "RECRUIT";
    case Order::move: return "MOVE";
    case Order::attackMove: return "ATTACK-MOVE";
    case Order::withdraw: return "WITHDRAW";
    case Order::hold: return "HOLD";
    case Order::formation: return "FORMATION";
    case Order::fastMove: return "FAST MOVE (retired)";
    case Order::reverseMove: return "REVERSE MOVE";
    case Order::unloadAt: return "UNLOAD AT";
    case Order::holdFire: return "HOLD FIRE";
    case Order::altitude: return "ALTITUDE";
    case Order::sprint: return "SPRINT";
    case Order::smoke: return "SMOKE (retired)";
    case Order::decoy: return "DECOY";
    default: return "RELEASE";
    }
}
const wchar_t* OrderText(Order o) noexcept {
    using hudtext::Tx;
    switch(o) {
    case Order::guard: return hudtext::Tr(Tx::orderGuard);
    case Order::follow: return hudtext::Tr(Tx::orderFollow);
    case Order::engage: return hudtext::Tr(Tx::orderEngage);
    case Order::focus: return hudtext::Tr(Tx::orderFocus);
    case Order::board: return hudtext::Tr(Tx::orderBoard);
    case Order::dismount: return hudtext::Tr(Tx::orderDismount);
    case Order::dismountAll: return hudtext::Tr(Tx::orderDismountAll);
    case Order::dismiss: return hudtext::Tr(Tx::orderDismiss);
    case Order::recruit: return hudtext::Tr(Tx::orderRecruit);
    case Order::move: return hudtext::Tr(Tx::orderMove);
    case Order::attackMove: return hudtext::Tr(Tx::orderAttackMove);
    case Order::withdraw: return hudtext::Tr(Tx::orderWithdraw);
    case Order::hold: return hudtext::Tr(Tx::orderHold);
    case Order::formation: return hudtext::Tr(Tx::btnFormationShort);
    case Order::reverseMove: return hudtext::Tr(Tx::orderReverseMove);
    case Order::unloadAt: return hudtext::Tr(Tx::orderUnloadAt);
    case Order::holdFire: return hudtext::Tr(Tx::orderHoldFire);
    case Order::altitude: return hudtext::Tr(Tx::orderAltitude);
    case Order::sprint: return hudtext::Tr(Tx::orderSprint);
    case Order::decoy: return hudtext::Tr(Tx::orderDecoy);
    default: return hudtext::Tr(Tx::orderRelease);
    }
}
// Whether `e` takes order `o` at all: a locked squad (a script's) none, a vehicle only the point orders / follow /
// release, a tank can follow or guard; a squad riding a vehicle has no recruitment and no point order (its vehicle
// takes those), a squad recruitment is not offered for no RECRUIT (mapcmd::OffersRecruit, npcai.cpp). The card shows
// no order that would only be refused (the user, 2026-10-09: "解散解除交战集火是不是重叠了"): DISMISS for the player's
// own squads alone (recruit and dismiss never both), BOARD on foot, DISMOUNT riding.
// The Broken Arrow orders (2026-11-27) by what the unit really has: UNLOAD AT a squad's transport / a vehicle carrying
// one, SPRINT a dash or an afterburner (CommandUnit::sprints), DECOY flares left, ALTITUDE the aircraft, BACK TO BASE
// (WITHDRAW) a support's aircraft, a squad's transport or a recruited squad (dismissed: npcai.cpp), SMOKE none (no unit
// carries smoke of its own), HOLD FIRE every unit.
bool Takes(const Entry& e,Order o) noexcept {
    if(e.u.locked)return false;
    if(o==Order::withdraw && campaign::CanRally(e.u.v))return true;
    if(o==Order::formation)return e.owner==Owner::squad && !e.u.joinOnly && !e.u.riding;   // a squad on foot's (the card)
    if(mapcmd::Retired(o))return false;   // FAST MOVE, SMOKE: no unit takes them (mapcmd_logic.h)
    if(e.owner==Owner::squad && e.u.joinOnly)return (o==Order::recruit || o==Order::follow) && e.u.recruitable;   // the script keeps the rest
    if(o==Order::holdFire)return true;
    if(o==Order::sprint)return e.u.sprints;
    if(o==Order::decoy)return e.owner==Owner::jet && e.u.decoys;
    if(o==Order::altitude)return e.owner==Owner::heli || e.owner==Owner::jet;
    if(o==Order::unloadAt)return e.owner==Owner::squad ? e.u.transport : e.u.carries;
    if(o==Order::reverseMove && e.owner==Owner::squad)return !e.u.riding || e.u.transport;   // on foot: a move walked backing off
    if(e.owner==Owner::squad) {
        if(o==Order::recruit)return e.u.recruitable;
        if(o==Order::dismiss)return e.u.recruited;
        if(o==Order::board)return !e.u.riding;
        if(mapcmd::DismountOrder(o))return e.u.riding;
        // Its transport (transport.cpp): WITHDRAW sends it off when it is one that leaves (`withdraws`: a support vehicle),
        // else it dismisses a recruited squad; aboard it the point orders take it there (it gets off short of the point
        // and carries them out on foot).
        if(o==Order::withdraw)return e.u.withdraws || e.u.recruited;
        if(e.u.riding)return o!=Order::follow && o!=Order::engage && o!=Order::focus && o!=Order::hold &&
                             (e.u.transport || !mapcmd::PointOrder(o));
        return true;
    }
    if(mapcmd::DismountOrder(o))return e.u.carries;   // its riding squad's (Give)
    if(e.owner==Owner::tank)return mapcmd::VehicleOrder(o) || o==Order::focus;
    if(o==Order::withdraw && (e.owner==Owner::heli || e.owner==Owner::jet))return e.u.withdraws;
    if(e.owner==Owner::heli || e.owner==Owner::jet)return mapcmd::AirOrder(o);
    return mapcmd::VehicleOrder(o);
}
// Whether the orders reach `e` (Tab's sub-selection, mapcmd_logic.h NextSub): selected and of the active kind.
bool Active(const Game& g,const Entry& e) noexcept {
    return g.sel.Has(e.u.v) && (!g.subKind[0] || mapcmd::SameKind(e.u.name,g.subKind));
}
int ActiveCount(const Game& g) noexcept {
    int n=0;
    for(int i=0;i<g.count;++i)n+=Active(g,g.list[i]) ? 1 : 0;
    return n;
}
// The active selection's aircraft by altitude: this machine's by their `high` (heli.cpp / jet.cpp set it as ALTITUDE is
// given), another machine's unknown (its authority keeps it; ALTITUDE skips them: notAuthority).
mapcue::Altitudes ActiveAltitudes(const Game& g) noexcept {
    mapcue::Altitudes a;
    for(int i=0;i<g.count;++i) {
        const Entry& e=g.list[i];
        if(!Active(g,e) || !Takes(e,Order::altitude))continue;
        if(!IsOnlineAuthority(e.u.v))++a.unknown;
        else if(e.u.high)++a.high;
        else ++a.low;
    }
    return a;
}
// An order's cue (mapcmd_cue.h), heard from nowhere like the Q mark's (qmark.cpp PlayCues), at MapCueVolume.
void PlayCue(mapcue::Cue cue) noexcept {
    const float v=Cfg().mapCueVolume;
    if(cue==mapcue::Cue::none || !(v>0.0f) || !Cfg().enabled)return;
    const int clip=cue==mapcue::Cue::up ? audio::kClipCmdUp : cue==mapcue::Cue::down ? audio::kClipCmdDown :
                   cue==mapcue::Cue::refuse ? audio::kClipCmdRefuse : audio::kClipCmdAck;
    __try {
        if(!audio::ClipsReady())return;   // made on their own thread from the first call: the first cue may be missed
        audio::Beat(GameEffectVolume());
        const audio::Heard h{1.41421356f*v,0.0f,1.0f,0.0f,1.0f,audio::AirCutoff(0.0f),false};
        audio::PlayOnce(clip,h);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
// Whether any active unit takes `o` (a key for an order none of them has does nothing: its note says so).
bool AnyTakes(const Game& g,Order o) noexcept {
    for(int i=0;i<g.count;++i)if(Active(g,g.list[i]) && Takes(g.list[i],o))return true;
    return false;
}
// A unit squads get into (ListUnits: `boards`, npcai.h NpcBoardable): BOARD names, counts and right-clicks only these.
// A fighter, a thing with no seat a soldier fits, is no vehicle to BOARD (it would take the order from the vehicles
// that are: squads boxed with a jet were refused, the jet named).
bool Carrier(const Entry& e) noexcept { return e.owner!=Owner::squad && e.u.boards; }
// The seats squad `e` (on foot) could take now in vehicle `v` (npcai.cpp NpcBoardRoom; null: the one BOARD would pick).
// None in a unit that is no carrier. Another machine's squad: its authority knows its members and refuses a full vehicle
// itself (command_net Execute), so a carrier counts as having room here.
int SquadBoardRoom(const Entry& e,const Entry* v) noexcept {
    if(e.owner!=Owner::squad || e.u.locked || e.u.riding || (v && !Carrier(*v)))return 0;
    if(!IsOnlineAuthority(e.u.v))return 1;
    return NpcBoardRoom(e.u.v,v ? v->u.v : nullptr);
}
// The vehicle BOARD sends squad `e` into (command protocol v12: the request's focus; npcai.cpp BoardTarget's `named`):
// the one the right button was let go on; else the first selected carrier with room for it (BOARD with carriers
// selected goes into those: the first of them when none has room, which its authority refuses as full); else none
// (no carrier selected -- only a jet with them, say: the nearest with room, as BoardTarget picks).
ObjRef BoardFocus(const Game& g,const Entry& e) noexcept {
    if(g.boardInto.obj)return g.boardInto;
    ObjRef first{};
    for(int i=0;i<g.count;++i) {
        const Entry& v=g.list[i];
        if(!Active(g,v) || !Carrier(v))continue;
        if(!first.obj)first=v.id;
        if(SquadBoardRoom(e,&v)>0)return v.id;
    }
    return first;
}
// The card's summary of the active selection (map_buttons.h CardSelection; StateOf greys a button by it). Game thread
// (NpcBoardRoom reads the vehicles' seats).
mapbtn::CardSelection CardOf(const Game& g) noexcept {
    mapbtn::CardSelection c;
    if(!Cfg().enabled)return c;
    for(int i=0;i<g.count;++i) {
        const Entry& e=g.list[i];
        if(!Active(g,e))continue;
        ++c.units;
        const bool squad=e.owner==Owner::squad;
        if(e.u.locked || (squad && e.u.joinOnly))++c.scripted;
        if(squad){++c.squads;++(e.u.riding ? c.riding : c.onFoot);}
        else ++c.vehicles;
        if(Carrier(e))++c.carriers;
        if(e.owner==Owner::heli || e.owner==Owner::jet)++c.aircraft;
        if(e.owner==Owner::jet)++c.jets;
        for(unsigned o=0;o<=static_cast<unsigned>(mapcmd::kLastOrder);++o)
            if(Takes(e,static_cast<Order>(o)))c.takes|=std::uint32_t{1}<<o;
    }
    // FOCUS FIRE with an enemy marked (Q, or the right button on one: that gives the order itself).
    if(!NpcMarked())c.takes&=~(std::uint32_t{1}<<static_cast<unsigned>(Order::focus));
    // BOARD's seats: with carriers selected those in them (BoardFocus names one), else in the vehicle each squad would
    // pick; the most any squad on foot has (StateOf only asks whether there are any). A selected jet or other unit no
    // squad gets into is not counted (BOARD goes to the nearest then). This machine's squads with boarding off: why.
    if(c.squads>0 && c.onFoot>0)for(int i=0;i<g.count;++i) {
        const Entry& e=g.list[i];
        if(!Active(g,e) || e.owner!=Owner::squad || e.u.riding || e.u.locked)continue;
        if(IsOnlineAuthority(e.u.v) && !NpcBoardingOn())c.boardOff=true;
        int room=0;
        if(c.carriers>0) {
            for(int k=0;k<g.count;++k)if(Active(g,g.list[k]) && Carrier(g.list[k]))room+=SquadBoardRoom(e,&g.list[k]);
        } else room=SquadBoardRoom(e,nullptr);
        if(room>c.boardRoom)c.boardRoom=room;
    }
    return c;
}
// A button's or key's refusal (map_buttons.h StateOf / OrderState): nothing given, the note says why, map_refuse.
void Note(Game& g,const wchar_t* fmt,...) noexcept;
void Refuse(Game& g,const wchar_t* what,mapbtn::Why why) noexcept {
    Note(g,hudtext::Tr(hudtext::Tx::cmdRefused),what,CardWhyText(why));
    PlayCue(mapcue::Cue::refuse);
}
// Whether the map's box, click and Tab take `e` (mapcmd_logic.h Mark::pick): not a squad a script drives, not a squad
// riding a vehicle (its vehicle is the unit on the map; its row in the panel picks it).
//
// A script's squad (locked: SCRIPT / ESCORT / HOLD; the user, 2026-11-27: 「干脆让脚本控制的不能选中得了」) is not
// selectable at all: its mark takes no click (Marks: off), no box, double-click, Ctrl+A, Tab, number key or roster row
// picks it, and one that turns scripted while selected leaves the selection (KeepSelection). The stock walk-up squads a
// script made (joinOnly: 「跟我来」, the lead-me ones) stay selectable: they take FOLLOW / RECRUIT, as the stock walk-up does.
bool Picked(const Entry& e) noexcept { return !e.u.locked && !(e.owner==Owner::squad && e.u.riding); }
// The units the box, click and Tab take (their identities, in the list's order); how many.
int PickedIds(const Game& g,const void** out) noexcept {
    int n=0;
    for(int i=0;i<g.count;++i)if(Picked(g.list[i]))out[n++]=g.list[i].u.v;
    return n;
}
const Entry* EntryOf(const Game& g,const void* id) noexcept {
    for(int i=0;i<g.count;++i)if(g.list[i].u.v==id)return &g.list[i];
    return nullptr;
}

// The log's word for the last refusal (npc_command.h NpcCommandReason).
const char* ReasonName(NpcCommandReason why) noexcept {
    static const char* const kNames[]={"none","invalid requester","not found","not a leader","not its authority","not its owner",
        "scripted","not friendly","cooling down","no target","no seat","unsupported","failed","disabled","stale",
        "boarding unavailable","no vehicle","riding","no transport","no passengers"};
    static_assert(sizeof(kNames)/sizeof(kNames[0])==static_cast<std::size_t>(NpcCommandReason::count),"a name a reason");
    const auto i=static_cast<std::size_t>(why);
    return i<sizeof(kNames)/sizeof(kNames[0]) ? kNames[i] : "?";
}
const wchar_t* CommandFailureText(NpcCommandReason why) noexcept {
    using hudtext::Tx;using hudtext::Tr;using Reason=NpcCommandReason;
    switch(why) {
    case Reason::disabled:return Tr(Tx::cmdNpcDisabled);
    case Reason::invalidRequester:return Tr(Tx::cmdNpcRequester);
    case Reason::notFound:case Reason::notLeader:case Reason::stale:return Tr(Tx::cmdNpcStale);
    case Reason::notAuthority:return Tr(Tx::cmdNpcAuthority);
    case Reason::notOwner:return Tr(Tx::cmdNpcOwner);
    case Reason::scripted:return Tr(Tx::cmdNpcScript);
    case Reason::notFriendly:return Tr(Tx::cmdNpcFriendly);
    case Reason::cooldown:return Tr(Tx::cmdNpcCooldown);
    case Reason::noTarget:return Tr(Tx::cmdNpcTarget);
    case Reason::noVehicle:return Tr(Tx::cmdNpcNoVehicle);
    case Reason::noSeat:return Tr(Tx::cmdNpcNoSeat);
    case Reason::boardingUnavailable:return Tr(Tx::cmdNpcBoardOff);
    case Reason::unsupported:return Tr(Tx::cmdNpcUnsupported);
    case Reason::riding:return Tr(Tx::cmdNpcRiding);
    case Reason::noTransport:return Tr(Tx::cmdNpcNoTransport);
    case Reason::noPassengers:return Tr(Tx::cmdNpcNoPassengers);
    default:return Tr(Tx::cmdNpcFailed);
    }
}


void Note(Game& g,const wchar_t* format,...) noexcept {
    va_list a;va_start(a,format);
    _vsnwprintf_s(g.note,_countof(g.note),_TRUNCATE,format,a);
    va_end(a);
    g.noteAt=GetTickCount64();
}

// How tall a large enemy's pin stands in the camera of `in` (hud.cpp MapPin).
float PinOf(const MapCmdInput& in) noexcept {
    const float d[3]={in.look[0]-in.eye[0],in.look[1]-in.eye[1],in.look[2]-in.eye[2]};
    const float dist=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    const float pitch=dist>1e-3f ? std::asin(mapcam::Clamp(-d[1]/dist,-1.0f,1.0f)) : mapcam::kStartPitch;
    return mapcam::PinHeight(dist,pitch);
}

// The units' marks on the screen of view `v`: on their bodies (mapcmd_logic.h BodyPoint), as hud.cpp MapCommands draws
// them.
int Marks(const Game& g,const View& v,mapcmd::Mark* out) noexcept {
    for(int i=0;i<g.count;++i) {
        const Entry& e=g.list[i];
        float p[3];mapcmd::BodyPoint(e.u.pos,e.u.air,p);
        out[i]=mapcmd::Mark{e.u.v,0.0f,0.0f,false,Picked(e)};
        // A script's squad: no mark to click (a click there is a click on the ground; Picked).
        out[i].on=!e.u.locked && mapcmd::Project(v.vp,p,v.w,v.h,&out[i].x,&out[i].y);
    }
    return g.count;
}

Game::UiHit UiAt(const View& v,float x,float y) noexcept {
    Game::UiHit hit;
    // The damage statistics' page (over everything while shown) or the map's STATS tab: its click code.
    if(const int code=DamageStatsUiAt(x,y)){hit.kind=Game::UiKind::stats;hit.entry=code;return hit;}
    int i=mapbtn::Hit(v.menu,v.menus,x,y);   // drawn over the rest
    if(i>=0){hit.kind=Game::UiKind::formation;hit.entry=v.menuEntry[i];return hit;}
    i=mapbtn::Hit(v.button,v.buttons,x,y);
    if(i>=0){hit.kind=Game::UiKind::command;hit.id=v.id[i];return hit;}
    i=mapbtn::Hit(v.squad,v.squads,x,y);
    if(i>=0){hit.kind=Game::UiKind::squad;hit.identity=v.squadIdentity[i];return hit;}
    i=mapbtn::Hit(v.roster,v.rosters,x,y);
    if(i>=0){hit.kind=Game::UiKind::roster;hit.entry=v.rosterCode[i];return hit;}
    i=mapbtn::Hit(v.card,v.cards,x,y);
    if(i>=0){hit.kind=Game::UiKind::card;hit.token=v.cardOf[i];return hit;}
    i=mapbtn::Hit(v.payload,v.payloads,x,y);
    if(i>=0){hit.kind=Game::UiKind::payload;hit.token=v.payloadToken;hit.seat=v.payloadSeat;hit.entry=v.payloadEntry[i];return hit;}
    i=mapbtn::Hit(v.compose,v.composes,x,y);
    if(i>=0){hit.kind=Game::UiKind::compose;hit.entry=v.composeCode[i];return hit;}
    i=mapbtn::Hit(v.loadout,v.loadouts,x,y);
    if(i>=0){hit.kind=Game::UiKind::loadout;hit.entry=v.loadoutCode[i];return hit;}
    i=mapbtn::Hit(v.enemy,v.enemies,x,y);
    if(i>=0){hit.kind=Game::UiKind::enemy;hit.entry=v.enemyCode[i];hit.enemy=v.enemyStatus;return hit;}
    i=mapbtn::Hit(v.pvp,v.pvps,x,y);
    if(i>=0){hit.kind=Game::UiKind::pvp;hit.entry=v.pvpCode[i];hit.pvp=v.pvpStatus;return hit;}
    i=mapbtn::Hit(v.place,v.places,x,y);
    if(i>=0){hit.kind=Game::UiKind::place;hit.entry=v.placeCode[i];return hit;}
    if(v.legend && mapbtn::Hit(&v.legendRow,1,x,y)>=0) {
        hit.kind=Game::UiKind::legend;
        hit.entry=v.legendSplit>v.legendRow.x0 && x>=v.legendSplit ? 1 : 0;
        return hit;
    }
    i=mapbtn::Hit(v.support,v.supports,x,y);
    if(i>=0){hit.kind=Game::UiKind::support;hit.entry=v.supportEntry[i];return hit;}
    if(mapbtn::Hit(v.panel,v.panels,x,y)>=0)hit.kind=Game::UiKind::panel;
    return hit;
}
// What the pad's focus can stand on: an open menu's rows alone, else every button that does something now (a greyed one,
// a kind with no seat left: not). The PVP, enemy and 「摆放」 panels have the pad's keys of their own.
constexpr int kPadTargets=mapbtn::kCount+2*kUiItems+2*mapcmd::kRosterGroups+kMapCards+mapbtn::kComposeItems+
    maploadout::kRowsMost+3+kMapSupportHits+kMapFormationEntries;
int PadTargets(const Game& g,const View& v,mapbtn::Rect* at) noexcept {
    int n=0;
    const auto add=[&](const mapbtn::Rect* r,int count){for(int i=0;i<count;++i)at[n++]=r[i];};
    if(v.menus && (g.formationMenu || g.dismountMenu)){add(v.menu,v.menus);return n;}
    const mapbtn::CardSelection card=CardOf(g);
    for(int i=0;i<v.buttons;++i)
        if(mapbtn::StateOf(static_cast<mapbtn::Id>(v.id[i]),card)==mapbtn::Why::none)at[n++]=v.button[i];
    add(v.squad,v.squads);add(v.roster,v.rosters);add(v.card,v.cards);add(v.payload,v.payloads);
    const bool room=g.composeEntry>=0 && mapbtn::ComposeRoom(g.compose,SupportCallSeats(g.composeEntry));
    for(int i=0;i<v.composes;++i)if(v.composeCode[i]<0 || room)at[n++]=v.compose[i];
    add(v.loadout,v.loadouts);
    if(v.legend) {
        mapbtn::Rect fold=v.legendRow,marks=v.legendRow;
        if(v.legendSplit>fold.x0 && v.legendSplit<fold.x1){fold.x1=marks.x0=v.legendSplit;at[n++]=marks;}
        at[n++]=fold;
    }
    float tab[4];
    if(DamageStatsTab(tab))at[n++]={tab[0],tab[1],tab[2],tab[3]};
    add(v.support,v.supports);
    return n;
}
bool SameEnemy(const enemy_control::Snapshot& a,const enemy_control::Snapshot& b) noexcept {
    return a.revision==b.revision && a.lease==b.lease && a.request==b.request && a.ownerHumanKey==b.ownerHumanKey &&
        a.profileHash==b.profileHash && a.phase==b.phase && a.selectedAbility==b.selectedAbility &&
        std::memcmp(a.owner,b.owner,sizeof(a.owner))==0 && std::memcmp(a.target,b.target,sizeof(a.target))==0;
}
bool SameUi(const Game::UiHit& a,const Game::UiHit& b) noexcept {
    return a.kind==b.kind && a.id==b.id && a.identity.obj==b.identity.obj && a.identity.ctrl==b.identity.ctrl &&
        a.token==b.token && a.seat==b.seat && a.entry==b.entry && pvpmenu::Same(a.pvp,b.pvp) && SameEnemy(a.enemy,b.enemy);
}
// One thing armed at a time: a point order or a support call (`order` false: the support `support`, -1 nothing).
void Arm(Game& g,bool order,Order o,int support) noexcept {
    if(order || support!=g.armedSupport){g.runStarted=false;g.entryTurn=0;}
    g.armedOrder=order;g.armed=order ? o : Order::none;g.armedSupport=order ? -1 : support;
    if(order || support>=0){g.formationMenu=false;g.dismountMenu=false;g.place.armed=-1;}   // one thing armed at a time (the 「摆放」 row too)
    // A support with seats opens its composition from the load it brings uncomposed (SupportCallPreset); armed again it
    // keeps what was put together; anything else closes it.
    if(g.armedSupport!=g.composeEntry) {
        g.composeEntry=-1;g.compose=SupportLoadout{};
        if(g.armedSupport>=0 && SupportCallPreset(g.armedSupport,&g.compose))g.composeEntry=g.armedSupport;
    }
}
// The armed support's loadout panel (the user, 2026-11-27: 「包括m里面装配东西」; map_loadout.h): a call whose hull takes a
// SupportVehicle_<KEY> (a tank's, a jet's, a mech's: support_dispatch.cpp HullOf) lists stock and the variants the
// installer generated for its body (mod_file: Mods/OBJECT as installed; one written while the game runs is no choice
// here), the key's value now lit. Built again when armed, after a pick and every kLoadoutRowsMs. A support with seats
// keeps its composition panel beside the row too (hud_map.cpp: the loadout panel right of it).
constexpr ULONGLONG kLoadoutRowsMs=1000;
maploadout::State LoadoutState(const wchar_t* file) noexcept {
    if(!SupportVariantReady(file))return maploadout::State::next;   // not preloaded this mission: the call flies stock
    // Host: a peer without it flies stock too (support_dispatch.cpp DecideVariant); a client is told nothing (true).
    return SupportPeersHaveVariantFile(VariantHash(file)) ? maploadout::State::ready : maploadout::State::peerMissing;
}
void LoadoutRows(Game& g) noexcept {
    const int entry=g.armedSupport;
    const ULONGLONG now=GetTickCount64();
    if(entry==g.loadoutBuilt && (entry<0 || now-g.loadoutAt<kLoadoutRowsMs))return;
    g.loadoutBuilt=entry;g.loadoutAt=now;g.loadout=MapLoadoutReadout{};
    const int hull=entry>=0 ? SupportHullCatalog(entry) : -1;
    const wchar_t* key=hull>=0 ? SupportCallKey(hull) : nullptr;
    const VehicleBody body=key ? VehicleBodyOfKey(key) : VehicleBody::none;
    if(body==VehicleBody::none || hull>=kSupportConfigUnits)return;
    const VehicleLoadout& current=SupportCfg().vehicle[hull];
    const auto& files=mod_file::dirs[0].files;   // Mods/OBJECT
    const int n=static_cast<int>((std::min)(files.size(),static_cast<std::size_t>(0x7FFFFFFF)));
    g.loadout.rows=maploadout::BuildRows(body,current.On() && current.body==body ? current : VehicleLoadout{},n,
                                         [&](int i) noexcept {return files[static_cast<std::size_t>(i)].c_str();},&LoadoutState,
                                         g.loadout.row,maploadout::kRowsMost);
    if(g.loadout.rows<=0)return;
    g.loadout.entry=entry;
    if(hull!=entry)_snwprintf_s(g.loadout.shared,_countof(g.loadout.shared),_TRUNCATE,L"%ls",SupportCallName(hull));
}
// A loadout row clicked: the hull's SupportVehicle_<KEY> set to it (loadout_store.h: the ini written, the config
// reloaded; online, room_sync.cpp sends the new config on its next tick, the host plans this machine's calls by it).
void PickLoadout(Game& g,int row) noexcept {
    if(g.loadout.entry<0 || row<0 || row>=g.loadout.rows)return;
    const maploadout::Row& r=g.loadout.row[row];
    if(r.current)return;
    const wchar_t* key=SupportCallKey(SupportHullCatalog(g.loadout.entry));
    wchar_t why[160]{};
    const wchar_t* shown=r.value[0] ? r.value : hudtext::Tr(hudtext::Tx::loadoutStock);
    if(key && SaveSupportLoadout(LoadoutField::vehicle,key,r.value,why,_countof(why))) {
        const hudtext::Tx word=r.state==maploadout::State::ready ? hudtext::Tx::loadoutReady : r.state==maploadout::State::next ?
                               hudtext::Tx::loadoutNext : r.state==maploadout::State::peerMissing ? hudtext::Tx::loadoutPeerMissing :
                               hudtext::Tx::loadoutStock;
        Note(g,hudtext::Tr(hudtext::Tx::cmdLoadoutSaved),shown,hudtext::Tr(word));
        PlayCue(mapcue::Cue::ack);
    } else {
        Note(g,hudtext::Tr(hudtext::Tx::cmdLoadoutFailed),why[0] ? why : L"?");
        PlayCue(mapcue::Cue::refuse);
    }
    g.loadoutBuilt=-2;   // built again now, from the config as saved
    LoadoutRows(g);
}
// The formation menu's pick (map_buttons.h MenuEntry): a defence for the selected squads on a guard point, or the march
// of the player's squads; the menu closed.
int Dispatch(Game& g,const Command& cmd,int* skipped,DispatchFlags flags) noexcept;
void FormationNote(Game& g,int given,int shape,bool defence) noexcept;
void Health(Game& g) noexcept;
void PickFormation(Game& g,int entry) noexcept {
    using hudtext::Tr;using hudtext::Tx;
    // Its switches' rows (the card trimmed, 2026-11-27): turned, the menu kept open (it lights the state).
    if(entry==mapbtn::kMenuHealth){Health(g);return;}
    if(entry==mapbtn::kMenuPace) {
        if(g.marchPace<0)g.marchPace=Cfg().mapMarchPace ? 1 : 0;
        g.marchPace=g.marchPace ? 0 : 1;
        Note(g,L"%ls",Tr(g.marchPace ? Tx::cmdPaceSlowest : Tx::cmdPaceFull));
        Log("MAPCMD the march's pace: %s",g.marchPace ? "the slowest unit's" : "each at full speed");
        return;
    }
    g.formationMenu=false;
    const int shape=mapbtn::MenuShape(entry);
    if(!Cfg().enabled){Note(g,L"%ls",Tr(Tx::cmdDisabled));return;}
    // The order goes to every selected squad (online their authority's: command protocol v7); a guarding one takes the
    // defence, one following the player the march.
    const Command c{Order::formation,{0.0f,0.0f,0.0f},mapbtn::MenuGuard(entry) ? mapcmd::FormationParam(shape,-1) : mapcmd::FormationParam(-1,shape)};
    int skipped=0;
    const int given=Dispatch(g,c,&skipped,{});
    // Sent to another machine's squads: this machine's own march follows the shape asked (the next T steps from it).
    if(g.networkQueued && !mapbtn::MenuGuard(entry))SetMarchFormation(shape);
    FormationNote(g,given,shape,mapbtn::MenuGuard(entry));
    Log("MAPCMD formation menu: %s %s, %d given, %d not",mapbtn::MenuGuard(entry) ? "defence" : "march",
        npc::formation::Name(npc::formation::FromInt(shape)),given,skipped);
}
// The DISMOUNT menu's pick (map_buttons.h kDismountMenu): the squads' DISMOUNT, DISMOUNT ALL with its choice (a
// vehicle's: its riding squads'), or UNLOAD AT armed (its point the next left click); online their authority's (command
// protocol v10); the menu closed. A row whose order none of the selection takes now: refused (StateOf's reasons).
void PickDismount(Game& g,int entry) noexcept {
    using hudtext::Tr;using hudtext::Tx;
    g.dismountMenu=false;
    if(!Cfg().enabled){Note(g,L"%ls",Tr(Tx::cmdDisabled));return;}
    const Order order=mapbtn::MenuDismountOrder(entry);
    const mapbtn::Why why=mapbtn::OrderState(order,CardOf(g));
    if(why!=mapbtn::Why::none){Refuse(g,OrderText(order),why);return;}
    if(order==Order::unloadAt){Arm(g,true,Order::unloadAt,-1);Note(g,Tr(Tx::cmdOrderArmed),OrderText(order));return;}
    const Command c{order,{0.0f,0.0f,0.0f},order==Order::dismountAll ? mapbtn::MenuDismountParam(entry) : 0u};
    if(order==Order::dismountAll && !mapcmd::DismountParamValid(c.order,c.param))return;
    int skipped=0;
    const int given=Dispatch(g,c,&skipped,{});
    wchar_t tail[40]{};
    if(skipped)_snwprintf_s(tail,_countof(tail),_TRUNCATE,Tr(Tx::cmdCannot),skipped);
    if(g.networkQueued)Note(g,Tr(Tx::cmdNpcNetworkQueued),OrderText(c.order),g.networkQueued,given);
    else if(!given && g.networkMessage[0])Note(g,L"%ls",g.networkMessage);
    else if(!given && g.failure!=NpcCommandReason::none)Note(g,L"%ls",CommandFailureText(g.failure));
    else Note(g,Tr(Tx::cmdOrderResult),OrderText(c.order),given,tail);
    Log("MAPCMD DISMOUNT menu: %s choice 0x%X, %d given, %d not (%s)",OrderName(order),c.param,given,skipped,ReasonName(g.failure));
}
void CycleEnemy(Game& g,int direction) noexcept;
// A roster header (hud.cpp MapSquadPanel): its arrow folds / unfolds its group; the rest of it selects every squad of
// its class that may be selected (Picked; Shift: added to the selection).
void RosterClick(Game& g,int code,bool shift) noexcept {
    const int group=code&~mapcmd::kRosterFoldBit;
    if(group<0 || group>=mapcmd::kRosterGroups)return;
    if(code&mapcmd::kRosterFoldBit){g.rosterOpen^=1u<<group;return;}
    if(!shift)g.sel.Clear();
    for(int i=0;i<g.count;++i) {
        const Entry& e=g.list[i];
        if(e.owner==Owner::squad && Picked(e) && mapcmd::SquadClass(e.u.name)==group)g.sel.Add(e.u.v);
    }
    g.subKind[0]=0;
}
// The card owner a unit's is drawn under (Publish: CmdMark::owner).
std::uint8_t CardOwner(Owner o) noexcept { return o==Owner::heli ? kCmdOwnerHeli : o==Owner::jet ? kCmdOwnerJet : kCmdOwnerGround; }
// A selection card (Broken Arrow's; the user, 2026-11-27: 「这个兵牌没办法点怎么，没意义了」): `of` its first unit. A click keeps
// its kind of the selection only, Shift+click drops its kind, a second click within kDoubleTapMs also centres the map
// on them. Its kind: the selected units of its owner alike by name (map_buttons.h GroupCards, as the card was drawn).
void CardClick(Game& g,std::uint64_t of,bool shift) noexcept {
    const Entry* card=nullptr;
    for(int i=0;i<g.count && !card;++i)if(reinterpret_cast<std::uintptr_t>(g.list[i].id.obj)==of && g.sel.Has(g.list[i].u.v))card=&g.list[i];
    if(!card)return;   // gone or no longer selected since it was drawn
    const std::uint8_t owner=CardOwner(card->owner);
    char kind[24];std::snprintf(kind,sizeof(kind),"%s",card->u.name ? card->u.name : "?");
    const auto same=[&](const Entry& e){
        if(card->u.squadNumber)return e.id.obj==card->id.obj;
        return !e.u.squadNumber && CardOwner(e.owner)==owner && mapcmd::SameKind(e.u.name ? e.u.name : "?",kind);
    };
    const ULONGLONG at=GetTickCount64();
    const bool twice=!shift && g.cardClickOf==of && at-g.cardClickAt<=mapcmd::kDoubleTapMs;
    g.cardClickOf=twice || shift ? 0 : of;g.cardClickAt=at;
    float sum[3]{};int n=0;
    for(int i=0;i<g.count;++i) {
        const Entry& e=g.list[i];
        if(!g.sel.Has(e.u.v))continue;
        if(same(e)==shift){g.sel.Remove(e.u.v);continue;}
        if(!shift){for(int k=0;k<3;++k)sum[k]+=e.u.pos[k];++n;}
    }
    g.subKind[0]=0;
    if(twice && n>0) {
        for(int k=0;k<3;++k)g.cardCentreAt[k]=sum[k]/static_cast<float>(n);
        g.cardCentre=true;
    }
}
void UiClick(Game& g,const Game::UiHit& hit,bool shift) noexcept {
    if(hit.kind==Game::UiKind::enemy) {
        if(hit.entry==enemyui::kFold){g.enemyOpen=!g.enemyOpen;return;}
        if(hit.entry==enemyui::kTargetPrev || hit.entry==enemyui::kTargetNext){CycleEnemy(g,hit.entry==enemyui::kTargetPrev ? -1 : 1);return;}
        const auto& snapshot=hit.enemy;
        bool accepted=true;
        if(snapshot.ownerHumanKey!=reinterpret_cast<std::uintptr_t>(g.requester.obj))accepted=false;
        else if(hit.entry==enemyui::kBegin)accepted=EnemyControlRequest(snapshot);
        else if(hit.entry==enemyui::kExit)accepted=EnemyControlExit(snapshot);
        else if(hit.entry==enemyui::kPrev || hit.entry==enemyui::kNext) {
            const enemyui::Model model{{},true,snapshot.phase==enemy_control::Phase::active,static_cast<int>(snapshot.abilityCount)};
            enemyui::Page(g.enemyMenu,model,hit.entry==enemyui::kPrev ? -1 : 1);
        }   // an attack row acts while it is held (MapCommandFrame: EnemyControlHoldAbility), not on release
        if(!accepted)Note(g,L"%ls",hudtext::Tr(hudtext::Tx::enemyControlStale));
        return;
    }
    if(hit.kind==Game::UiKind::stats){DamageStatsClick(hit.entry);return;}
    if(hit.kind==Game::UiKind::legend) {
        if(hit.entry==1)showEnemyMarks.store(!showEnemyMarks.load());
        else legendOpen.store(!legendOpen.load());
        return;
    }
    if(hit.kind==Game::UiKind::pvp && hit.entry==kPvpFold){pvpOpen.store(!pvpOpen.load());return;}
    if(hit.kind==Game::UiKind::pvp) {
        const auto& snapshot=hit.pvp;
        bool accepted=false;
        if(pvpmenu::Allowed(snapshot,hit.entry)) {
            if(hit.entry==kPvpModeToggle)accepted=SetPvpEnabledAt(!snapshot.enabled,snapshot.epoch,snapshot.revision,snapshot.localPuid);
            else if(hit.entry==kPvpPreset)
                accepted=SetPvpPresetAt(pvp_match::NextPreset(snapshot.preset),snapshot.epoch,snapshot.revision,snapshot.localPuid);
            else accepted=SetPvpLocalPickAt(PvpPickForFaction(pvpmenu::CodeFaction(hit.entry),snapshot.local),
                                            snapshot.epoch,snapshot.revision,snapshot.localPuid);
        }
        Note(g,L"%ls",hudtext::Tr(accepted ? hudtext::Tx::pvpPending : hudtext::Tx::pvpChanged));
        return;
    }
    if(hit.kind==Game::UiKind::place) {   // the 「摆放」 panel: taken by MapCommandFrame's one Step this frame
        auto& k=g.placePress;
        if(hit.entry==kPlaceToggle)k.toggle=true;
        else if(hit.entry==kPlacePageUp)k.page=-1;
        else if(hit.entry==kPlacePageDown)k.page=1;
        else if(hit.entry>=kPlaceTab && hit.entry<kPlaceTab+debugspawn::kCategoryCount)k.tab=hit.entry-kPlaceTab;
        else if(hit.entry>=0 && hit.entry<debugspawn::kEntryCount)k.row=hit.entry;
        return;
    }
    if(hit.kind==Game::UiKind::command){g.button=hit.id;return;}
    if(hit.kind==Game::UiKind::roster){RosterClick(g,hit.entry,shift);return;}
    if(hit.kind==Game::UiKind::card){CardClick(g,hit.token,shift);return;}
    if(hit.kind==Game::UiKind::formation){if(mapbtn::MenuDismount(hit.entry))PickDismount(g,hit.entry);else PickFormation(g,hit.entry);return;}
    if(hit.kind==Game::UiKind::loadout){PickLoadout(g,hit.entry);return;}
    if(hit.kind==Game::UiKind::compose) {   // a kind: one more aboard; a taken seat: emptied
        if(g.composeEntry>=0 && !mapbtn::ComposeApply(g.compose,SupportCallSeats(g.composeEntry),hit.entry) && hit.entry>=0)
            Note(g,L"%ls",hudtext::Tr(hudtext::Tx::supportLoadoutTooMany));
        return;
    }
    if(hit.kind==Game::UiKind::support) {   // its row or chip: armed (again: disarmed); one the mission forbids: why
        if(const int tab=mapbtn::SupportTabOfHit(hit.entry);tab>=0 && tab<kSupportTabs){g.supportTab=tab;g.supportTop=0;g.supportReveal=false;return;}   // a tab
        const bool again=g.armedSupport==hit.entry;
        if(const wchar_t* why=again ? nullptr : SupportCallForbidden(hit.entry)){Note(g,L"%ls",why);return;}
        Arm(g,false,Order::none,again ? -1 : hit.entry);
        if(!again) {
            g.supportPick=hit.entry;
            if(SupportGroundRun(hit.entry))
                Note(g,hudtext::Tr(hudtext::Tx::cmdRunStart),SupportCallName(hit.entry),SupportRunLeast(hit.entry));
            else Note(g,hudtext::Tr(SupportCatalogFlown(hit.entry) ? hudtext::Tx::cmdSupportArmedFlown : hudtext::Tx::cmdSupportArmed),
                      SupportCallName(hit.entry));
        }
        return;
    }
    if(hit.kind==Game::UiKind::payload) {
        const bool queued=RequestPayloadSelection(hit.token,hit.seat,hit.entry);
        Note(g,L"%ls",hudtext::Tr(queued ? hudtext::Tx::cmdPayloadQueued : hudtext::Tx::cmdPayloadStale));return;
    }
    if(hit.kind!=Game::UiKind::squad)return;
    // Resolve the original rendered identity in this frame's validated list. Never recapture from
    // its raw address or reinterpret a row number after sort/recruitment changes the next snapshot.
    for(int i=0;i<g.count;++i)if(g.list[i].owner==Owner::squad && g.list[i].u.v==hit.identity.obj) {
        if(!Readable(hit.identity.obj,kSelfCtrl+sizeof(void*)) || !hit.identity.Is(hit.identity.obj))return;
        if(g.list[i].u.locked)return;   // turned scripted since the row was drawn: not selectable (Picked)
        if(!shift)g.sel.Clear();
        if(shift && g.sel.Has(hit.identity.obj))g.sel.Remove(hit.identity.obj);else g.sel.Add(hit.identity.obj);
        g.rowPicked=g.sel.n==1;return;
    }
}

// UI owns presses that began on a rendered panel, including its inert background. Capture remains
// until release outside the panel; a changed identity/token between press and release cancels action.
bool EnemyControlling(const Game& g) noexcept;
bool PickEnemyAt(Game& g,const MapCmdInput& in,const View& v,float x,float y,float radius) noexcept;
bool TargetPoint(const Game& g,const MapCmdInput& in,const View* v,float* point) noexcept;
void Pointer(Game& g,const MapCmdInput& in,const Keys& k,const View* v) noexcept {
    if(!in.front) {
        g.boxing=g.pressing=g.uiLeft=g.uiRight=g.rpressing=false;g.uiPress={};
        g.suppressLeft=g.suppressRight=true;pointerCaptured.store(false);return;
    }
    if(!k.left)g.suppressLeft=false;
    if(!k.right)g.suppressRight=false;
    if(!v) {
        g.boxing=g.pressing=g.uiLeft=g.uiRight=g.rpressing=false;g.uiPress={};
        g.suppressLeft=g.suppressLeft || k.left;g.suppressRight=g.suppressRight || k.right;
        pointerCaptured.store((g.suppressLeft && k.left) || (g.suppressRight && k.right));return;
    }
    if(mapcmd::FitPointer(g.pointer,v->w,v->h)) {
        g.boxing=g.pressing=false;
        if(g.uiLeft)g.uiPress=Game::UiHit{Game::UiKind::panel};
    }
    const float s=v->h/1080.0f;
    // The pointer goes with the mouse but for the middle drag (the camera's turn: map.cpp Steer).
    if(in.mouse && !k.middle) {
        g.pointer.x=mapcam::Clamp(g.pointer.x+in.dx*kPointerGain*s,0.0f,v->w-1.0f);
        g.pointer.y=mapcam::Clamp(g.pointer.y+in.dy*kPointerGain*s,0.0f,v->h-1.0f);
    }
    if(in.mouse && (g.pressing || g.uiLeft))g.moved+=std::fabs(in.dx)+std::fabs(in.dy);
    if(in.mouse && g.rpressing)g.rmoved+=std::fabs(in.dx)+std::fabs(in.dy);
    if(k.right && !g.was.right && !g.suppressRight) {
        g.uiRight=UiAt(*v,g.pointer.x,g.pointer.y).kind!=Game::UiKind::none;
        g.rpressing=true;g.rOnUi=g.uiRight;g.rmoved=0.0f;   // a click unless it moves (a drag: a line)
        g.rStartOk=!g.rOnUi && TargetPoint(g,in,v,g.rStart);
    }
    if(!k.right && g.was.right && g.rpressing) {
        g.rightClick=g.rmoved<kClickMove;g.rightOnUi=g.rOnUi;g.rpressing=false;
        // A right drag on the map lays a line (Broken Arrow's): from the press's ground point to the release's.
        float end[3];
        if(!g.rightClick && !g.rOnUi && g.rStartOk && TargetPoint(g,in,v,end) &&
           std::hypot(end[0]-g.rStart[0],end[2]-g.rStart[2])>=mapcmd::kLineDragLeast) {
            g.rightLine=true;std::memcpy(g.lineFrom,g.rStart,12);std::memcpy(g.lineTo,end,12);
        }
        g.rStartOk=false;
    }
    if(!k.right)g.uiRight=false;
    // Broken Arrow's (2026-11-27): a left drag on the map is the selection box always (the map never pans with it);
    // with a point armed a left press is that point's click (Ctrl: the box still).
    const bool armed=g.armedOrder || g.armedSupport>=0 || g.place.armed>=0;
    if(k.left && !g.was.left && !g.suppressLeft) {
        g.uiPress=UiAt(*v,g.pointer.x,g.pointer.y);g.uiLeft=g.uiPress.kind!=Game::UiKind::none;g.moved=0;
        if(g.uiLeft)g.boxing=g.pressing=false;
        else if(k.ctrl || !armed){g.boxing=true;g.bx=g.pointer.x;g.by=g.pointer.y;}
        else {
            g.pressing=true;
            if(!g.armedOrder && g.armedSupport>=0 && SupportGroundRun(g.armedSupport))g.runStarted=TargetPoint(g,in,v,g.runStart);
        }
    }
    pointerCaptured.store(g.uiLeft || g.uiRight || (g.suppressLeft && k.left) || (g.suppressRight && k.right));
    if(k.left || !g.was.left)return;
    if(g.uiLeft) {
        if(SameUi(g.uiPress,UiAt(*v,g.pointer.x,g.pointer.y)))UiClick(g,g.uiPress,k.shift);
        g.uiLeft=false;g.uiPress={};g.boxing=g.pressing=false;pointerCaptured.store(g.uiRight || (g.suppressRight && k.right));return;
    }
    mapcmd::Mark marks[kCmdUnits];const int n=Marks(g,*v,marks);
    const bool box=g.boxing && (std::fabs(g.pointer.x-g.bx)>=kClickBox*s || std::fabs(g.pointer.y-g.by)>=kClickBox*s);
    // An armed ground run's press is its click however far it was dragged (the drag its line).
    const bool runDrag=g.pressing && g.runStarted && !g.armedOrder && g.armedSupport>=0 && SupportGroundRun(g.armedSupport);
    const bool click=(g.boxing && !box) || (g.pressing && (g.moved<kClickMove || runDrag));
    if(!click || g.boxing || UiAt(*v,g.pointer.x,g.pointer.y).kind!=Game::UiKind::none)g.runStarted=false;   // no line called
    if(click && UiAt(*v,g.pointer.x,g.pointer.y).kind!=Game::UiKind::none){} // release over UI never selects what is underneath
    else if(click && armed && !g.boxing)g.armedClick=true;
    else if(box)mapcmd::Box(g.sel,marks,n,g.bx,g.by,g.pointer.x,g.pointer.y,k.shift);
    else if(click && Cfg().enemyControl && !EnemyControlling(g) && mapcmd::Nearest(marks,n,g.pointer.x,g.pointer.y,kClickRadius*s)<0 &&
            PickEnemyAt(g,in,*v,g.pointer.x,g.pointer.y,kClickRadius*s)) {
        // A left click on an enemy (no unit of ours under it) picks it as the enemy-control
        // target; the NPC selection stays as it was.
        Note(g,L"%ls",hudtext::Tr(hudtext::Tx::enemyControlPicked));
    }
    else if(click) {
        const void* id=mapcmd::Click(g.sel,marks,n,g.pointer.x,g.pointer.y,kClickRadius*s,k.shift);
        const Entry* hit=EntryOf(g,id);
        if(hit && !Picked(*hit))Note(g,L"%ls",CommandFailureText(NpcCommandReason::riding));   // a script's has no mark
        else if(hit) {
            // A second click on the same unit within the double-click time, or Ctrl+click: every unit of its kind on the
            // screen (RTS; Shift adds them).
            const ULONGLONG at=GetTickCount64();
            const bool twice=g.clickUnit==id && at-g.clickAt<=mapcmd::kDoubleTapMs;
            if(twice || k.ctrl) {
                const char* kind[kCmdUnits];int owner[kCmdUnits];
                for(int i=0;i<n;++i){kind[i]=g.list[i].u.name;owner[i]=static_cast<int>(g.list[i].owner);}
                mapcmd::SelectKind(g.sel,marks,kind,owner,n,static_cast<int>(hit-g.list),k.shift);
            }
            g.clickUnit=twice ? nullptr : id;g.clickAt=at;
        }
    }
    g.boxing=g.pressing=false;
}

// The point G sends the selection to: under the pointer (mouse), at the screen's centre (pad, or no view yet).
bool TargetPoint(const Game& g,const MapCmdInput& in,const View* v,float* point) noexcept {
    std::memcpy(point,in.look,12);
    float eye[3],dir[3];
    if(!in.usingPad && v && mapcmd::ScreenRay(v->vp,v->w,v->h,g.pointer.x,g.pointer.y,eye,dir))return GroundAlong(eye,dir,in.look[1],point);
    float c[3]={in.look[0]-in.eye[0],in.look[1]-in.eye[1],in.look[2]-in.eye[2]};
    const float len=std::sqrt(c[0]*c[0]+c[1]*c[1]+c[2]*c[2]);
    if(!(len>1e-3f) || !std::isfinite(len))return false;
    for(float& x:c)x/=len;
    return GroundAlong(in.eye,c,in.look[1],point);
}

// The enemies the NPCs can be set on (the lockable lock points, as npcai.cpp's frame list) on the screen of view `v`: each
// lock point at its point and up its pin (a large enemy's icon stands at its pin's top, a small one's dot on it).
constexpr int kEnemyMarks=4096;   // two a lock point
struct EnemyMarks { const View* v; float pin; int n; mapcmd::Mark m[kEnemyMarks]; float at[kEnemyMarks][3]; };
EnemyMarks enemyMarks{};   // the game thread's (too big for its stack)
void SeeEnemyMark(void* ctx,const void* object,const float* aim) {
    auto& e=*static_cast<EnemyMarks*>(ctx);
    const float up[3]={aim[0],aim[1]+e.pin,aim[2]};
    for(const float* p:{aim,up}) {
        if(e.n>=kEnemyMarks)return;
        mapcmd::Mark& m=e.m[e.n];
        m=mapcmd::Mark{object,0.0f,0.0f,false};
        m.on=mapcmd::Project(e.v->vp,p,e.v->w,e.v->h,&m.x,&m.y);
        std::memcpy(e.at[e.n++],aim,12);
    }
}
// The enemy under the pointer (with a pad: the screen's centre), within the click's radius of one of its marks.
void Hover(Game& g,const MapCmdInput& in,const View* v) noexcept {
    npcmark::Assign(g.hover,{});
    if(!v || !npcmark::MarkOn())return;
    if(!in.usingPad && UiAt(*v,g.pointer.x,g.pointer.y).kind!=Game::UiKind::none)return;
    EnemyMarks& e=enemyMarks;
    e.v=v;e.pin=PinOf(in);e.n=0;
    VisitEnemiesOf(player.team,&SeeEnemyMark,&e);
    const float x=in.usingPad ? v->w*0.5f : g.pointer.x,y=in.usingPad ? v->h*0.5f : g.pointer.y;
    const int i=mapcmd::Nearest(e.m,e.n,x,y,kClickRadius*v->h/1080.0f);
    if(i<0)return;
    npcmark::Assign(g.hover,npcmark::Capture(e.m[i].id));
    std::memcpy(g.hoverAt,e.at[i],12);
}

// --- Picking the enemy-control target (the map owner's hostile registry, independent of the NPC mark feature) ---
bool RequesterTeam(const Game& g,std::int32_t* team) noexcept {
    __try {
        if(!Readable(g.requester.obj,kTeam+sizeof(std::int32_t)) || !g.requester.Is(g.requester.obj))return false;
        *team=At<std::int32_t>(g.requester.obj,kTeam);return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool ReadPosition(const void* object,float* out) noexcept {
    __try {
        if(!Readable(object,kPosition+12))return false;
        std::memcpy(out,static_cast<const unsigned char*>(object)+kPosition,12);
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool EnemyControlling(const Game& g) noexcept {
    using Phase=enemy_control::Phase;const auto phase=g.enemy.snapshot.phase;
    return phase==Phase::active || phase==Phase::pending || phase==Phase::restoring;
}
void SetEnemyCandidate(Game& g,const void* object,const float* aim) noexcept {
    npcmark::Assign(g.enemyCandidate,npcmark::Capture(object));
    float position[3];
    if(g.enemyCandidate && ReadPosition(object,position))for(int i=0;i<3;++i)g.enemyAimOffset[i]=aim[i]-position[i];
    else for(float& x:g.enemyAimOffset)x=0.0f;
    // Picked, not unfolded (the user, 2026-10-19: 「这个展开和收起会自动变，我不好点」): the card is folded and unfolded by
    // its title alone (and L3 into it); a pick only marks the enemy and starts its card's list from the top.
    if(g.enemyCandidate)g.enemyMenu.first=g.enemyMenu.row=0;
}
// The enemy whose map mark is nearest (x, y) within `radius` px: one enemy control admits
// before any other (a nest, a part, a fortress), so a mark overlapping its spawner still
// takes the monster; an inadmissible one alone is still taken, for its card to say why.
bool PickEnemyAt(Game& g,const MapCmdInput& in,const View& v,float x,float y,float radius) noexcept {
    std::int32_t team=0;
    if(!RequesterTeam(g,&team))return false;
    EnemyMarks& marks=enemyMarks;marks.v=&v;marks.pin=PinOf(in);marks.n=0;
    VisitEnemiesOf(team,&SeeEnemyMark,&marks);
    int best=-1,any=-1;float bestD2=radius*radius,anyD2=radius*radius;
    for(int i=0;i<marks.n;++i) {
        const mapcmd::Mark& m=marks.m[i];
        if(!m.on)continue;
        const float dx=m.x-x,dy=m.y-y,d2=dx*dx+dy*dy;
        if(d2<=anyD2){anyD2=d2;any=i;}
        if(d2<=bestD2 && EnemyControlPickable(m.id)){bestD2=d2;best=i;}
    }
    const int pick=best>=0 ? best : any;
    if(pick<0)return false;
    SetEnemyCandidate(g,marks.m[pick].id,marks.at[pick]);
    return static_cast<bool>(g.enemyCandidate);
}
// Every controllable enemy once (an object has several lock points), nearest the requester first.
constexpr int kEnemyPicks=1024;
struct EnemyPicks { float from[3];int n;enemyui::TargetSlot slot[kEnemyPicks]; };
EnemyPicks enemyPicks{};   // the game thread's (too big for its stack)
void SeeEnemyPick(void* ctx,const void* object,const float* aim) {
    auto& e=*static_cast<EnemyPicks*>(ctx);
    if(e.n>=kEnemyPicks)return;   // the family probe runs after the walk, outside the team manager's lock
    for(int i=0;i<e.n;++i)if(e.slot[i].id==object)return;
    const float dx=aim[0]-e.from[0],dy=aim[1]-e.from[1],dz=aim[2]-e.from[2];
    auto& slot=e.slot[e.n++];slot.id=object;slot.d2=dx*dx+dy*dy+dz*dz;std::memcpy(slot.at,aim,12);
}
void CycleEnemy(Game& g,int direction) noexcept {
    using hudtext::Tr;using hudtext::Tx;
    std::int32_t team=0;EnemyPicks& e=enemyPicks;e.n=0;
    if(EnemyControlling(g) || !RequesterTeam(g,&team) || !ReadPosition(g.requester.obj,e.from))return;
    VisitEnemiesOf(team,&SeeEnemyPick,&e);
    int kept=0;
    for(int i=0;i<e.n;++i)if(EnemyControlPickable(e.slot[i].id))e.slot[kept++]=e.slot[i];
    e.n=kept;
    const int i=enemyui::CycleTarget(e.slot,e.n,g.enemyCandidate.obj,direction);
    if(i<0){Note(g,L"%ls",Tr(Tx::enemyControlNoTarget));return;}
    SetEnemyCandidate(g,e.slot[i].id,e.slot[i].at);
}
void EnemyControlCard(Game& g) noexcept {
    using Phase=enemy_control::Phase;
    enemy_control::Snapshot snapshot{};
    const bool controlling=EnemyControlReadSnapshot(g.requester,&snapshot) &&
        (snapshot.phase==Phase::active || snapshot.phase==Phase::pending || snapshot.phase==Phase::restoring);
    g.enemy.marked=false;
    if(!controlling) {
        // A target that died or left is let go: the card says how to pick another, no stale reason.
        if(g.enemyCandidate && !npcmark::Alive(g.enemyCandidate))npcmark::Assign(g.enemyCandidate,{});
        float position[3];
        if(g.enemyCandidate && ReadPosition(g.enemyCandidate.obj,position)) {
            for(int i=0;i<3;++i)g.enemy.markAt[i]=position[i]+g.enemyAimOffset[i];
            g.enemy.marked=true;g.enemy.markOf=reinterpret_cast<std::uintptr_t>(g.enemyCandidate.obj);
        }
        EnemyControlDescribe(g.requester,g.enemyCandidate,&snapshot);
    }
    g.enemy.visible=Cfg().enemyControl;
    g.enemy.expanded=g.enemyOpen;
    g.enemy.snapshot=snapshot;
    const int total=static_cast<int>((std::min)(snapshot.abilityCount,static_cast<std::uint32_t>(0x7FFFFFFF)));
    if(g.enemyMenu.first<0 || g.enemyMenu.first>=total)g.enemyMenu.first=0;
    g.enemy.first=g.enemyMenu.first;
    g.enemy.count=static_cast<int>(EnemyControlAbilities(snapshot,static_cast<unsigned>(g.enemy.first),g.enemy.ability,enemyui::kPageRows));
    g.enemy.focused=g.enemyMenu.focused;g.enemy.padRow=g.enemyMenu.focused ? g.enemyMenu.row : -1;
}
enemyui::Model EnemyModel(const enemy_control::Snapshot& s,bool visible) noexcept {
    // Menu identity is the same immutable lease/revision checked again by the core.
    std::uint32_t target=2166136261u;
    for(unsigned char byte:s.target)target=(target^byte)*16777619u;
    return {{s.revision,static_cast<std::uint64_t>(s.ownerHumanKey),s.lease,target,s.profileHash,s.request},
        visible,s.phase==enemy_control::Phase::active,static_cast<int>((std::min)(s.abilityCount,std::uint32_t{0x7FFFFFFF})),
        s.phase==enemy_control::Phase::pending || s.phase==enemy_control::Phase::restoring};
}

// The units that take an order now (`ids`: their identities), the selection kept to those of them selected before.
void Refresh(Game& g,const void** ids) noexcept {
    List(g);
    for(int i=0;i<g.count;++i)ids[i]=g.list[i].u.v;
    KeepSelection(g,ids);
}
void CommandNetworkReply(Game& g) noexcept {
    if(!g.networkRequest)return;
    CommandNetworkResult result;
    if(!ReadMapCommandNetworkResult(&result) || result.request!=g.networkRequest || result.state==CommandNetworkState::pending)return;
    using hudtext::Tx;using hudtext::Tr;
    if(result.state==CommandNetworkState::completed) {
        unsigned accepted=0,affected=0;NpcCommandReason failure=NpcCommandReason::none;
        for(unsigned i=0;i<result.count && i<kCommandNetUnits;++i) {
            if(result.units[i].Accepted()){++accepted;affected+=result.units[i].affected;}
            else if(failure==NpcCommandReason::none)failure=result.units[i].reason;
        }
        if(!accepted)Note(g,L"%ls",CommandFailureText(failure));
        else Note(g,Tr(Tx::cmdNpcNetworkDone),OrderText(g.networkOrder),accepted,result.count,affected,
            failure==NpcCommandReason::none ? L"" : CommandFailureText(failure));
    } else Note(g,L"%ls",Tr(result.state==CommandNetworkState::timedOut ? Tx::cmdNpcNetworkTimeout :
        result.state==CommandNetworkState::interrupted || result.state==CommandNetworkState::stale ? Tx::cmdNpcNetworkInterrupted : Tx::cmdNpcNetworkUnavailable));
    g.networkRequest=0;
}

// How near (m, level) a unit is to its point to be there for its queue (mapcmd_logic.h Advance): a squad within its
// guard's radius of it (npcai.cpp turns its move into a guard nearer than that), a heli on its orbit, a jet circling it.
float Reach(const Entry& e) noexcept {
    switch(e.owner) {
    case Owner::heli: return std::fmax(40.0f,Cfg().heliGuardRadius+40.0f);
    case Owner::jet: return 600.0f;
    case Owner::squad: return Cfg().npcGuardRadius+10.0f;
    default: return 30.0f;
    }
}

// --- The paced march (march_pace.h), the authority's ---
// The units this machine is the authority for that took one move / attack-move with the pace on, by march (`group`):
// each one's way and its share of its own full speed now (MapPaceScale, read by the modules that drive them). By the
// unit's UnitRef (a squad goes on under its next top, as its Shift queue does). A unit leaves its march at its point
// (Reach), on another order (its order now not this point, nor a trip of its transport taking it there), and when it is
// not listed here any more (dead, gone, no driver, another machine's: what it does then is not this machine's to read,
// and its progress frozen where it was last seen would hold the rest of the march as its slowest); a jet does not march
// (it cannot fly slower than it does). A unit carried there by its transport (transport.cpp: a squad aboard, its vehicle
// driven by its own driver) gives that vehicle its share too. Game thread.
struct PacedUnit { mapcmd::UnitRef unit; std::uint32_t group; float at[3]; pace::Member m; ObjRef carrier; };
PacedUnit paced[kCmdUnits]{};
std::uint32_t paceGroups=0;
constexpr float kPaceOnPoint=2.0f;   // m: an order's point still the march's (a squad's move turned into a guard of it there)

float Across(const float* a,const float* b) noexcept { return std::hypot(b[0]-a[0],b[2]-a[2]); }
static_assert(pace::kShares==2*kCmdUnits,"a share for every unit that can march and for its transport");
// The shares the driving modules read (march_pace.h MapPaceScale): the marching units' and their transports', no one else's.
void PublishShares() noexcept {
    for(int i=0;i<kCmdUnits;++i) {
        const PacedUnit& p=paced[i];
        pace::shares[2*i]=p.m.active ? pace::Share{p.unit.top.obj,p.unit.top.ctrl,p.m.scale} : pace::Share{};
        pace::shares[2*i+1]=p.m.active && p.carrier ? pace::Share{p.carrier.obj,p.carrier.ctrl,p.m.scale} : pace::Share{};
    }
}
void Unpace(const ObjRef& id) noexcept {
    for(auto& p:paced)if(p.m.active && mapcmd::SameKey(p.unit.top,Key(id)))p=PacedUnit{};
    PublishShares();
}
// Unit `e` given `c` (accepted, given now): in march `group` (0 none) from here, out of any it was in.
void Pace(const Entry& e,const Command& c,std::uint32_t group) noexcept {
    Unpace(e.id);
    if(!group || e.owner==Owner::jet || (c.order!=Order::move && c.order!=Order::attackMove))return;
    for(auto& p:paced)if(!p.m.active) {
        p=PacedUnit{Capture(e),group,{c.at[0],c.at[1],c.at[2]},{},ObjRef{}};
        pace::Begin(p.m,Across(e.u.pos,c.at),GameMs());
        PublishShares();
        return;
    }
    Log("MAPCMD the paced march's table full (%d): %p goes at its own speed",kCmdUnits,e.u.v);
}
// Every march on: each unit's way left from where it is now, and its share of full speed.
void PaceTick(const Entry* list,int count) noexcept {
    const ULONGLONG now=GameMs();
    for(auto& p:paced) {
        if(!p.m.active)continue;
        const int k=Resolve(p.unit,list,count,nullptr);
        if(k<0 || !IsOnlineAuthority(list[k].u.v)){p=PacedUnit{};continue;}   // not listed here now: out of its march
        const Entry& e=list[k];
        Refresh(p.unit,e);
        const float left=Across(e.u.pos,p.at);
        // Its order now: still this point, or its transport's trip there (the squad's own order is held till it is off)?
        const void* carrier=TransportTripTo(e.u.v,p.at,kPaceOnPoint);
        const bool onIt=carrier || (mapcmd::PointOrder(e.u.now.order) && Across(e.u.now.at,p.at)<=kPaceOnPoint);
        if(!onIt || left<=Reach(e)){p=PacedUnit{};continue;}
        p.carrier=carrier && carrier!=e.u.v ? ObjRef::Of(carrier) : ObjRef{};
        pace::Update(p.m,left,now);
    }
    for(auto& p:paced)if(p.m.active && p.group) {
        bool first=true;   // each march once: at its first unit in the table
        for(const auto& o:paced){if(&o==&p)break;if(o.m.active && o.group==p.group){first=false;break;}}
        if(!first)continue;
        pace::Member m[kCmdUnits];int idx[kCmdUnits];int n=0;
        for(int i=0;i<kCmdUnits;++i)if(paced[i].m.active && paced[i].group==p.group){m[n]=paced[i].m;idx[n++]=i;}
        float scale[kCmdUnits];
        pace::Scales(m,n,scale);
        for(int i=0;i<n;++i)paced[idx[i]].m=m[i];
    }
    PublishShares();
}
}  // namespace

std::uint32_t MapPaceGroup() noexcept { if(!++paceGroups)++paceGroups;return paceGroups; }

// --- The Shift queues: the authority's (mapcmd_logic.h Waypoints) ---
// Kept where the unit's AI runs, whoever gave the points: this machine's map for its own units, a client's through the
// network (command protocol v7's queued flag, command_net.cpp Execute). By the unit's UnitRef (a squad goes on under its
// next top), the player who gave them. Advanced by the scene's tick (MapCommandQueueTick), dropped with the mission.
namespace {
struct UnitQueue { mapcmd::UnitRef unit; ObjRef requester; mapcmd::Waypoints w; };
UnitQueue unitQueues[kCmdUnits]{};
Entry authorityList[kCmdUnits];   // the authority's own listing (a network request, the tick): never the map's Game
// The room's origin moved: the points the map holds over a frame, the paced marches' and the Shift queues' with it
// (origin_shift.h).
OriginShiftHook originShift([](const float* off) noexcept {
    if(game.runStarted)AddOffset(game.runStart,off);
    if(game.rStartOk)AddOffset(game.rStart,off);
    if(game.cardCentre)AddOffset(game.cardCentreAt,off);
    if(game.hover)AddOffset(game.hoverAt,off);
    if(game.rightLine){AddOffset(game.lineFrom,off);AddOffset(game.lineTo,off);}
    for(auto& p:paced)if(p.m.active)AddOffset(p.at,off);
    for(auto& q:unitQueues) {
        if(!q.w.active)continue;
        AddOffset(q.w.issued.at,off);
        for(int i=0;i<q.w.n;++i)AddOffset(q.w.next[i].at,off);
    }
});

UnitQueue* QueueFor(const mapcmd::UnitKey& top,bool make) noexcept {
    if(!top.obj)return nullptr;
    UnitQueue* free=nullptr;
    for(auto& q:unitQueues) {
        if(q.w.active && mapcmd::SameKey(q.unit.top,top))return &q;
        if(!free && !q.w.active)free=&q;
    }
    if(!make || !free)return nullptr;
    *free=UnitQueue{};
    return free;
}
const UnitQueue* QueueOfListed(const ObjRef& id) noexcept {
    for(const auto& q:unitQueues)if(q.w.active && mapcmd::SameKey(q.unit.top,Key(id)))return &q;
    return nullptr;
}

// The order `c` to unit `e` (this machine its authority), from `requester`, through `give` (the module's own way:
// GiveUnit). `queue` (Shift, a point order): after the points it is on its way to (mapcmd_logic.h Enqueue: stored,
// `*stored` true, nothing given now), else given; without it the unit's queue is gone (Replace: nothing registered).
// A refused order drops its queue. The one way the map's Issue, the queue's tick and a network request reach a unit.
template<class GiveFn> NpcCommandResult Authority(const Entry& e,const Command& c,const ObjRef& requester,bool queue,
                                                  bool* stored,GiveFn give) noexcept {
    *stored=false;
    if(c.order==Order::formation)return give();  // changing a shape preserves the active order and its queue
    const mapcmd::UnitKey top=Key(e.id);
    UnitQueue* q=QueueFor(top,queue && mapcmd::PointOrder(c.order));
    if(queue && mapcmd::PointOrder(c.order) && !q) {   // no slot left (one a listed unit: not expected): refused, not given at once
        Log("MAPCMD queue table full: a queued point for %p refused",e.u.v);
        return NpcCommandResult{NpcCommandReason::failed,0};
    }
    if(queue && mapcmd::PointOrder(c.order)) {
        if(!q->w.active)q->unit=Capture(e);
        q->requester=requester;
        if(!mapcmd::Enqueue(q->w,e.u.now,e.u.pos,Reach(e),c)){*stored=true;return NpcCommandResult{NpcCommandReason::none,1};}
    } else if(q)mapcmd::Replace(q->w,c);
    const NpcCommandResult result=give();
    if(!result.Accepted())if(UnitQueue* drop=QueueFor(top,false))drop->w=mapcmd::Waypoints{};
    return result;
}

// The command to every selected unit (Dispatch); a point order's formation round the point (helis sharing one orbit stay
// on it). `queue` (Shift): a move / attack-move goes after the points a unit is on its way to (Authority); without it
// every unit's queue is gone. This machine's units are given it here (Authority), the others' authority asked for it in
// one request (command_net SubmitMapCommand, the same flag).
int Dispatch(Game& g,const Command& cmd,int* skipped,DispatchFlags flags) noexcept {
    const bool queue=flags.queue && mapcmd::PointOrder(cmd.order);
    const bool marching=flags.paced && !queue && (cmd.order==Order::move || cmd.order==Order::attackMove);
    const std::uint32_t group=marching ? MapPaceGroup() : 0;
    int k=0;
    g.failure=NpcCommandReason::none;g.affected=0;
    g.skipScript=g.skipRiding=g.skipCannot=g.skipRemote=g.skipFailed=0;
    g.networkQueued=0;g.networkMessage[0]=0;
    *skipped=0;
    for(int i=0;i<g.count;++i)k+=Active(g,g.list[i]) && Takes(g.list[i],cmd.order) ? 1 : 0;
    ObjRef remote[kCommandNetUnits];std::uint32_t remoteSlots[kCommandNetUnits]{};unsigned remotes=0;
    const bool share=HeliSharesPost();
    std::uint32_t slots[kCmdUnits]{};std::uint32_t slot=0;
    for(int i=0;i<g.count;++i)if(Active(g,g.list[i]) && Takes(g.list[i],cmd.order)) {
        slots[i]=slot;
        if(!(g.list[i].owner==Owner::heli && share))++slot;
    }
    if(InSession())for(int i=0;i<g.count;++i) {
        const auto& e=g.list[i];
        if(Active(g,e) && (e.owner==Owner::squad || e.owner==Owner::tank) && Takes(e,cmd.order) && !IsOnlineAuthority(e.u.v)) {
            if(remotes<kCommandNetUnits){remote[remotes]=ObjRef::Of(e.u.v);remoteSlots[remotes]=slots[i];}++remotes;
        }
    }
    if(remotes>kCommandNetUnits) {
        *skipped=k;g.failure=NpcCommandReason::unsupported;
        _snwprintf_s(g.networkMessage,_countof(g.networkMessage),_TRUNCATE,L"%ls",hudtext::Tr(hudtext::Tx::cmdNpcNetworkLimit));return 0;
    }
    if(remotes) {
        // BOARD names its vehicle (command protocol v12): the one for the first of them (one request for them all).
        ObjRef focus=g.focus;
        if(cmd.order==Order::board) {
            focus={};
            for(int i=0;i<g.count && !focus.obj;++i)if(g.list[i].u.v==remote[0].obj)focus=BoardFocus(g,g.list[i]);
        }
        const auto request=SubmitMapCommand(g.requester,remote,remotes,cmd,focus,g.networkMessage,_countof(g.networkMessage),
            mapcmd::PointOrder(cmd.order) ? remoteSlots : nullptr,mapcmd::PointOrder(cmd.order) ? static_cast<std::uint32_t>(k) : 0,queue);
        if(request){g.networkRequest=request;g.networkQueued=remotes;g.networkOrder=cmd.order;}
    }
    int given=0;
    for(int i=0;i<g.count;++i) {
        Entry& e=g.list[i];
        if(!Active(g,e))continue;
        if(!Takes(e,cmd.order)) {
            const bool script=e.u.locked || (e.owner==Owner::squad && e.u.joinOnly);
            g.failure=script ? NpcCommandReason::scripted : e.u.riding ? NpcCommandReason::riding : NpcCommandReason::unsupported;
            ++(script ? g.skipScript : e.u.riding ? g.skipRiding : g.skipCannot);
            ++*skipped;continue;
        }
        if(!IsOnlineAuthority(e.u.v)) {
            if((e.owner==Owner::squad || e.owner==Owner::tank) && g.networkQueued)continue;
            g.failure=NpcCommandReason::notAuthority;++g.skipRemote;++*skipped;continue;
        }
        Command c=cmd;
        if(mapcmd::PointOrder(cmd.order) && !(e.owner==Owner::heli && share)) {
            // A right drag's line (mapcmd_logic.h LineSlot): spread along it; else the rings round the point.
            if(mapcmd::IsLine(cmd.param))mapcmd::LineSlot(static_cast<int>(slots[i]),k,cmd.at,cmd.param,c.at);
            else mapcmd::Formation(static_cast<int>(slots[i]),k,cmd.at,mapcmd::kFormationSpacing,c.at);
            float ground;
            if(!MapGroundNear(c.at[0],c.at[2],cmd.at[1],&ground,true) || !std::isfinite(ground)) {
                g.failure=NpcCommandReason::noTarget;++g.skipFailed;++*skipped;continue;
            }
            c.at[1]=ground;
        }
        if(cmd.order==Order::hold) {   // its own spot (on the ground under it): the module's guard post / the squad's point
            float ground;
            if(!MapGroundNear(e.u.pos[0],e.u.pos[2],e.u.pos[1],&ground,true) || !std::isfinite(ground)) {
                g.failure=NpcCommandReason::noTarget;++g.skipFailed;++*skipped;continue;
            }
            c.at[0]=e.u.pos[0];c.at[1]=ground;c.at[2]=e.u.pos[2];
        }
        bool stored=false;
        const ObjRef focus=cmd.order==Order::board ? BoardFocus(g,e) : g.focus;   // BOARD: its vehicle (npcai.cpp BoardTarget)
        const auto result=Authority(e,c,g.requester,queue,&stored,[&]{
            return GiveUnit(e,c,g.requester,focus,g.list,g.count,&g.sel);
        });
        if(stored){++given;continue;}
        if(!result.Accepted()) {
            g.failure=result.reason==NpcCommandReason::none ? NpcCommandReason::failed : result.reason;
            ++g.skipFailed;++*skipped;continue;
        }
        g.affected+=result.affected;
        if(c.order!=Order::formation){e.u.now=c;Pace(e,c,group);}
        ++given;
    }
    return given;
}


// The formation order's word (T, the menu): the shape this machine's squads have now (a guard's defence, else the
// march), the request's when another machine's are waiting for their authority.
void FormationNote(Game& g,int given,int shape,bool defence) noexcept {
    using hudtext::Tr;using hudtext::Tx;
    if(g.networkQueued){Note(g,Tr(Tx::cmdNpcNetworkQueued),OrderText(Order::formation),g.networkQueued,given);return;}
    if(!given){Note(g,L"%ls",g.networkMessage[0] ? g.networkMessage : g.failure!=NpcCommandReason::none ?
                              CommandFailureText(g.failure) : Tr(Tx::cmdNoUnit));return;}
    Note(g,Tr(Tx::cmdFormationResult),FormationText(shape,defence),given);
}
// T (the map open): the selected squads' formation. A squad guarding a point cycles its own defence; the others
// (the player's recruited squads following them) the march, to the one after this machine's march now however many are
// selected (set, not cycled: each squad given it sets the same one). Online their authority's (Order::formation, v7).
// Tab (Broken Arrow's sub-selection, mapcmd_logic.h NextSub): the orders to the next kind of the selection, after the
// last back to all of it.
void StepSub(Game& g) noexcept {
    const char* names[kCmdUnits];const char* kinds[kCmdUnits];int n=0;
    for(int i=0;i<g.count;++i)if(g.sel.Has(g.list[i].u.v) && g.list[i].u.name)names[n++]=g.list[i].u.name;
    const int kindCount=mapcmd::SubKinds(names,n,kinds,kCmdUnits);
    int active=-1;
    for(int i=0;i<kindCount && g.subKind[0] && active<0;++i)if(mapcmd::SameKind(kinds[i],g.subKind))active=i;
    const int next=mapcmd::NextSub(active,kindCount);
    if(next<0){g.subKind[0]=0;Note(g,L"%ls",hudtext::Tr(hudtext::Tx::cmdSubAll));}
    else {
        std::snprintf(g.subKind,sizeof(g.subKind),"%s",kinds[next]);
        Note(g,hudtext::Tr(hudtext::Tx::cmdSubKind),g.subKind,ActiveCount(g));
    }
    Log("MAPCMD Tab: the orders to %s (%d kinds selected)",g.subKind[0] ? g.subKind : "every selected unit",kindCount);
}

// A group's members now (mapcmd_logic.h GroupKey): each unit by its UnitRef, a squad whose top died found again under
// the top of any member alive (Resolve: on a guest too); a unit with nothing of it alive is dropped; one only out of the
// list a while (its soldiers out of this machine's update, a vehicle between drivers) is kept, it comes back.
void KeepGroup(Game& g,int n,const void* const*) noexcept {
    int kept=0;
    for(int i=0;i<g.groupN[n];++i) {
        mapcmd::UnitRef ref=g.group[n][i];
        bool alive=false;
        const int k=Resolve(ref,g.list,g.count,&alive);
        if(k>=0)Refresh(ref,g.list[k]);
        else if(!alive)continue;
        bool twice=false;
        for(int j=0;j<kept && !twice;++j)twice=mapcmd::SameKey(g.group[n][j].top,ref.top);
        if(!twice)g.group[n][kept++]=ref;
    }
    g.groupN[n]=kept;
}
// Group `n`'s act (a number key's, the pad's D-pad's); true when the map is to centre on `centre` (the group's middle).
bool GroupAct(Game& g,int n,mapcmd::GroupAct act,const void* const* ids,float* centre) noexcept {
    using hudtext::Tr;using hudtext::Tx;using mapcmd::GroupAct;
    if(n<0 || n>=mapcmd::kGroups || act==GroupAct::none)return false;
    if(act==GroupAct::assign || act==GroupAct::append) {
        if(act==GroupAct::assign)g.groupN[n]=0;
        else KeepGroup(g,n,ids);
        for(int i=0;i<g.sel.n && g.groupN[n]<mapcmd::kMaxSel;++i) {
            const int k=mapcmd::IndexOf(ids,g.count,g.sel.id[i]);
            bool in=false;
            for(int j=0;j<g.groupN[n] && !in && k>=0;++j)in=mapcmd::SameKey(g.group[n][j].top,Key(g.list[k].id));
            if(!in && k>=0)g.group[n][g.groupN[n]++]=Capture(g.list[k]);
        }
        Note(g,Tr(g.groupN[n] ? Tx::cmdGroupSet : Tx::cmdGroupCleared),n+1,g.groupN[n]);
        Log("MAPCMD group %d %s: %d unit(s)",n+1,act==GroupAct::assign ? "set" : "added to",g.groupN[n]);
        return false;
    }
    KeepGroup(g,n,ids);
    if(!g.groupN[n]){Note(g,Tr(Tx::cmdGroupEmpty),n+1,n+1);return false;}
    if(act!=GroupAct::add)g.sel.Clear();
    float sum[3]{};int at=0;
    for(int i=0;i<g.groupN[n];++i) {
        const int k=mapcmd::IndexOf(ids,g.count,g.group[n][i].top.obj);
        if(k<0 || g.list[k].u.locked)continue;   // out of the list now, or a script's: kept in the group, not selected
        g.sel.Add(g.list[k].u.v);
        for(int c=0;c<3;++c)sum[c]+=g.list[k].u.pos[c];
        ++at;
    }
    Note(g,Tr(Tx::cmdGroupPicked),n+1,at);
    if(act!=GroupAct::centre || !at)return false;
    for(int c=0;c<3;++c)centre[c]=sum[c]/static_cast<float>(at);
    return true;
}

// Whether the pointer (right button let go) is on the player's own mark (the map's owner): FOLLOW for the selection.
bool OnRequester(const Game& g,const View* v) noexcept {
    if(!v)return false;
    __try {
        if(!Readable(g.requester.obj,kPosition+12) || !g.requester.Is(g.requester.obj))return false;
        float body[3],x,y;
        mapcmd::BodyPoint(static_cast<const float*>(static_cast<const void*>(static_cast<const unsigned char*>(g.requester.obj)+kPosition)),false,body);
        if(!mapcmd::Project(v->vp,body,v->w,v->h,&x,&y))return false;
        const float dx=x-g.pointer.x,dy=y-g.pointer.y,r=kClickRadius*v->h/1080.0f;
        return dx*dx+dy*dy<=r*r;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// The vehicle mark of ours (not a squad's, not selected) the pointer is on (the right button let go), -1 none: BOARD for
// the active squads on foot into that vehicle (Broken Arrow's right click on a transport).
int VehicleUnder(const Game& g,const View& v) noexcept {
    mapcmd::Mark marks[kCmdUnits];
    const int n=Marks(g,v,marks);
    const int i=mapcmd::Nearest(marks,n,g.pointer.x,g.pointer.y,kClickRadius*v.h/1080.0f);
    return i>=0 && Carrier(g.list[i]) && !Active(g,g.list[i]) ? i : -1;   // a jet's mark: the right button moves there
}

// Y / the sweep button: the selected squads (none: the player's recruited squads) out for the boxes, or called back.
void Sweep(Game& g) noexcept {
    using hudtext::Tr;
    using hudtext::Tx;
    const void* tops[16];
    int n=0;
    for(int i=0;i<g.count && n<16;++i)if(g.sel.Has(g.list[i].u.v) && g.list[i].owner==Owner::squad)tops[n++]=g.list[i].u.v;
    const bool was=NpcSweepOn();
    const bool on=NpcSweepToggle(tops,n);
    if(on)Note(g,Tr(Tx::cmdSweepOn),n);
    else Note(g,L"%ls",Tr(was ? Tx::cmdSweepOff : Tx::cmdSweepUnavailable));
    Log("MAPCMD box sweep: %s (%d selected squads)",on ? "out" : "called back",n);
}

// O / the health-box button: health boxes for the hurt soldiers, or left for the player.
void Health(Game& g) noexcept {
    using hudtext::Tr;
    using hudtext::Tx;
    const bool on=NpcPickupHealthToggle();
    Note(g,L"%ls%ls",Tr(on ? Tx::btnHealthOn : Tx::btnHealthOff),on && InSession() ? Tr(Tx::cmdHealthOnline) : L"");
}

// The 「摆放」 panel's row `row` made at the map's `point` (debug_spawn.cpp PlaceRow: the debug spawn tool's making), its
// result in the note: an object row that cannot be made now says why first (not installed, not preloaded, faulted).
void Place(Game& g,int row,bool pointOk,const float* point) noexcept {
    using hudtext::Tr;using hudtext::Tx;using debugspawn::RowState;
    if(row<0 || row>=debugspawn::kEntryCount)return;
    const debugspawn::Entry& e=debugspawn::kEntries[row];
    if(!pointOk){Note(g,L"%ls",Tr(Tx::placeNoGround));return;}
    const RowState state=SpawnRowState(row);
    if(state==RowState::online){Note(g,L"%ls",Tr(Tx::placeOnline));return;}
    // A row not loaded yet (or still loading) goes on: its spawn queues the load and is made here once it is complete.
    if(e.sgo && state!=RowState::ready && state!=RowState::notPreloaded && state!=RowState::loading) {
        Note(g,L"%ls%ls",i18n::Tr(e.name),Tr(state==RowState::missing ? Tx::placeMissing : state==RowState::broken ? Tx::placeBroken :
                                    Tx::debugSpawnUnavailable));
        return;
    }
    wchar_t answer[96]{};
    const int status=PlaceRow(row,point,answer,_countof(answer));
    switch(status) {
    case kDebugSpawnDone: Note(g,Tr(Tx::placeDone),e.name);break;
    case kDebugSpawnRequested: Note(g,Tr(Tx::debugSpawnRequested),e.name,answer);break;
    case kDebugSpawnLoading: Note(g,Tr(Tx::placeLoadingNote),e.name);break;
    case kDebugSpawnRefused: Note(g,Tr(Tx::debugSpawnRefused),e.name,answer);break;
    case kDebugSpawnOnline: Note(g,L"%ls",Tr(Tx::placeOnline));break;
    case kDebugSpawnNoPlace: Note(g,L"%ls",Tr(Tx::placeNoGround));break;
    default: Note(g,Tr(Tx::placeFailed),e.name);break;
    }
}

void Publish(const Game& g,bool allowed,bool pointOk,const float* point,bool pointer) noexcept {
    // The game's memory is read before the lock is taken: a fault in a read (a unit gone between its listing and here)
    // must not leave the lock held, which would block the draw thread for good.
    // An on-foot commandable squad can set its defence ahead of the next order. A recruited
    // squad can also set its player's march, even while operating away from the player.
    struct { bool open,guard,march;int guardShape; } menu{false,false,false,-1};
    for(int i=0;i<g.count && g.formationMenu;++i) {
        const Entry& e=g.list[i];
        if(!Active(g,e) || !Takes(e,Order::formation))continue;
        menu.open=menu.guard=true;
        menu.march=menu.march || e.u.recruited;
        if(menu.guardShape<0 && IsOnlineAuthority(e.u.v))menu.guardShape=NpcGuardShape(e.u.v);
    }
    SquadRow rows[kMapSquadRows]{};
    SquadTally tally{};
    const int squads=SquadRows(rows,kMapSquadRows,&tally);
    // The 「摆放」 rows' states, read before the lock as the rest (support readiness, files, sessions).
    static debugspawn::RowState placeState[debugspawn::kEntryCount];
    const bool placeOnline=g.placeOn && InSession();
    if(g.placeOn)for(int i=0;i<debugspawn::kEntryCount;++i)placeState[i]=SpawnRowState(i);
    const void* pickable[kCmdUnits];
    const int pickCount=PickedIds(g,pickable);
    TransportLink links[kMapTransportLinks];
    const int linkCount=TransportLinks(links,kMapTransportLinks);
    int subKinds=0;
    {
        const char* names[kCmdUnits];const char* kinds[kCmdUnits];int n=0;
        for(int i=0;i<g.count;++i)if(g.sel.Has(g.list[i].u.v) && g.list[i].u.name)names[n++]=g.list[i].u.name;
        subKinds=mapcmd::SubKinds(names,n,kinds,kCmdUnits);
    }
    const bool marked=NpcMarked();
    // Each unit's RTS groups and Shift-queued points (by identity: no game memory read under the lock).
    std::uint16_t groups[kCmdUnits]{};const UnitQueue* queues[kCmdUnits]{};
    for(int i=0;i<g.count;++i) {
        const ObjRef& id=g.list[i].id;
        for(int n=0;n<mapcmd::kGroups;++n)for(int j=0;j<g.groupN[n];++j)
            if(mapcmd::SameKey(g.group[n][j].top,Key(id)))groups[i]|=static_cast<std::uint16_t>(1u<<n);
        queues[i]=QueueOfListed(id);   // this machine's units' (another machine's are kept by their authority)
    }
    // Another machine's units: the points their authority keeps, as it published them (command protocol v7 Kind::ways).
    static float hostWays[kCmdUnits][mapcmd::kWaypointsMost][3];unsigned hostWayCount[kCmdUnits]{};
    static Command hostNow[kCmdUnits];
    // ...and their own goals (command protocol v13 Kind::goal): this machine lists another's unit with none.
    static float hostGoalAt[kCmdUnits][3];std::uint8_t hostGoal[kCmdUnits]{};bool hostGoalDrives[kCmdUnits]{};
    if(InSession())for(int i=0;i<g.count;++i)if(!IsOnlineAuthority(g.list[i].u.v)) {
        if(!queues[i])hostWayCount[i]=ReadMapCommandWays(g.list[i].id,&hostNow[i],hostWays[i],mapcmd::kWaypointsMost);
        if(!ReadMapCommandGoal(g.list[i].id,&hostGoal[i],&hostGoalDrives[i],hostGoalAt[i]))hostGoal[i]=0;
    }
    // The aircraft's altitude (the map's tags): this machine's high / low and their height over the ground below.
    const mapcue::Altitudes altitudes=ActiveAltitudes(g);
    const mapbtn::CardSelection card=CardOf(g);   // reads the vehicles' seats (BOARD's room): before the lock
    std::int8_t high[kCmdUnits];float agl[kCmdUnits];std::uint32_t altSince[kCmdUnits];
    const ULONGLONG nowMs=GetTickCount64();
    for(int i=0;i<g.count;++i) {
        const Entry& e=g.list[i];
        high[i]=-1;agl[i]=-1.0f;altSince[i]=0xFFFFFFFFu;
        if(e.owner!=Owner::heli && e.owner!=Owner::jet)continue;
        if(IsOnlineAuthority(e.u.v))high[i]=e.u.high ? 1 : 0;
        float ground=0.0f;
        if(MapGroundNear(e.u.pos[0],e.u.pos[2],e.u.pos[1],&ground) && std::isfinite(ground))agl[i]=(std::max)(0.0f,e.u.pos[1]-ground);
        if(g.altSwitchedAt && nowMs-g.altSwitchedAt<mapcue::kSwitchMs)
            for(int k=0;k<g.altSwitchedN;++k)if(mapcmd::SameKey(g.altSwitched[k],Key(e.id)))altSince[i]=static_cast<std::uint32_t>(nowMs-g.altSwitchedAt);
    }
    AcquireSRWLockExclusive(&lock);
    MapCommandReadout& r=readout;
    r.altitudes=altitudes;
    r.allowed=allowed;r.all=mapcmd::IsAll(g.sel,pickCount);r.pickable=pickCount;r.selected=g.sel.n;r.pointOk=pointOk;
    r.allowedOrders=0;r.selectedSquads=0;
    r.holdFireOn=r.highOn=false;
    for(int i=0;i<g.count;++i)if(Active(g,g.list[i])) {
        const auto& entry=g.list[i];
        r.holdFireOn=r.holdFireOn || entry.u.holdFire;r.highOn=r.highOn || entry.u.high;
        if(entry.owner==Owner::squad && !entry.u.locked)++r.selectedSquads;
        if(allowed)for(unsigned order=0;order<=static_cast<unsigned>(mapcmd::kLastOrder);++order)
            if(Takes(entry,static_cast<Order>(order)))r.allowedOrders|=std::uint32_t{1}<<order;
    }
    // FOCUS FIRE's button with an enemy marked (Q, or the right button on one: that gives the order itself).
    if(!marked)r.allowedOrders&=~(std::uint32_t{1}<<static_cast<unsigned>(Order::focus));
    // The card's states (map_buttons.h StateOf, the HUD greys by it); the DISMOUNT menu while its button works.
    r.card=card;
    r.dismountMenu=g.dismountMenu && mapbtn::Available(mapbtn::Id::dismount,card);
    std::memcpy(r.point,point,12);
    r.pointer=pointer;r.pressed=g.uiPressed;r.padUi=g.padUi;r.focus[0]=g.padUiAt.x0;r.focus[1]=g.padUiAt.y0;r.focus[2]=g.padUiAt.x1;r.focus[3]=g.padUiAt.y1;r.px=g.pointer.x;r.py=g.pointer.y;r.boxing=pointer && g.boxing;r.bx=g.bx;r.by=g.by;
    r.count=g.count;
    for(int i=0;i<g.count;++i) {
        const Entry& e=g.list[i];
        CmdMark& m=r.unit[i];
        std::memcpy(m.pos,e.u.pos,12);
        m.now=e.u.now;m.air=e.u.air;m.selected=g.sel.Has(e.u.v);m.locked=e.u.locked;m.riding=e.owner==Owner::squad && e.u.riding;
        m.owner=e.owner==Owner::heli ? kCmdOwnerHeli : e.owner==Owner::jet ? kCmdOwnerJet : kCmdOwnerGround;
        std::snprintf(m.name,sizeof(m.name),"%s",e.u.name ? e.u.name : "?");
        m.of=reinterpret_cast<std::uintptr_t>(e.id.obj);
        if(m.selected && e.owner!=Owner::squad)NpcSeatRoster(e.u.v,m.npcSeats);
        else std::memset(m.npcSeats,0,sizeof(m.npcSeats));
        m.groups=groups[i];m.ways=0;
        m.high=high[i];m.agl=agl[i];m.altSince=altSince[i];m.holdFire=e.u.holdFire;m.squadNumber=e.u.squadNumber;
        m.goal=e.u.goal;m.goalDrives=e.u.goalDrives;std::memcpy(m.goalAt,e.u.goalAt,12);
        if(hostGoal[i]){m.goal=hostGoal[i];m.goalDrives=hostGoalDrives[i] && e.u.now.order==Order::none;std::memcpy(m.goalAt,hostGoalAt[i],12);}
        if(const UnitQueue* q=queues[i])
            for(int w=0;w<q->w.n;++w)std::memcpy(m.way[m.ways++],q->w.next[w].at,12);
        else if(hostWayCount[i]) {   // another machine's: its current order from its host (this machine lists it with none)
            m.now=hostNow[i];
            for(unsigned w=0;w<hostWayCount[i] && w<mapcmd::kWaypointsMost;++w)std::memcpy(m.way[m.ways++],hostWays[i][w],12);
        }
    }
    r.squads=squads;r.squadTally=tally;r.rosterOpen=g.rosterOpen;
    r.links=linkCount;std::memcpy(r.link,links,sizeof(TransportLink)*static_cast<std::size_t>(linkCount));
    r.formationMenu=menu.open;r.formationGuard=menu.guard;r.formationGuardShape=menu.guardShape;r.formationMarch=menu.march;
    std::memcpy(r.squad,rows,sizeof(rows));
    for(int i=0;i<r.squads;++i) {
        r.squadSelected[i]=g.sel.Has(r.squad[i].leader);
        r.squadGroups[i]=0;
        for(int k=0;k<g.count;++k)if(g.list[k].u.v==r.squad[i].leader)r.squadGroups[i]=groups[k];
    }
    r.hover=static_cast<bool>(g.hover);
    std::memcpy(r.hoverAt,g.hoverAt,12);
    r.hoverOf=reinterpret_cast<std::uintptr_t>(g.hover.obj);
    std::memcpy(r.note,g.note,sizeof(r.note));
    r.sweepOn=NpcSweepOn();r.healthOn=NpcPickupHealthOn();r.march=NpcMarchShape();
    r.armedOrder=g.armedOrder;r.armed=g.armed;r.supportArmed=g.armedSupport;r.supportPick=g.supportPick;
    r.composeEntry=g.composeEntry;r.composeSeats=g.composeEntry>=0 ? SupportCallSeats(g.composeEntry) : 0;r.compose=g.compose;
    r.loadout=g.loadout;
    r.supports=(std::min)(SupportMenuCount(),kMapSupports);   // the sea rescue is no map call
    for(int i=0;i<r.supports;++i) {
        _snwprintf_s(r.support[i].name,_countof(r.support[i].name),_TRUNCATE,L"%ls",SupportCallName(i));
        r.support[i].icon=SupportCallIcon(i);r.support[i].variant=SupportCallVariant(i);r.support[i].allowed=!SupportCallForbidden(i);
        r.support[i].price=SupportCallPrice(i);r.support[i].afford=SupportPoints()>=r.support[i].price;r.support[i].tab=SupportCallTab(i);
    }
    r.supportReady=SupportCallReadiness();
    r.points=SupportPoints();r.pointsMost=SupportPointsMost();r.supportTab=g.supportTab;r.supportTop=g.supportTop;r.supportReveal=g.supportReveal;
    SupportCallStatus(r.supportStatus,_countof(r.supportStatus));
    r.noteFresh=g.noteAt && GetTickCount64()-g.noteAt<=kNoteMs;
    r.placeOn=g.placeOn;r.placeOnline=placeOnline;r.placeOpen=g.placeOn && g.place.open;r.placeCategory=g.place.category;
    r.placePick=g.place.category>=0 && g.place.category<debugspawn::kCategoryCount ? g.place.pick[g.place.category] : 0;
    r.placeArmed=g.place.armed;
    r.placeTop=g.place.category>=0 && g.place.category<debugspawn::kCategoryCount ? g.place.top[g.place.category] : 0;
    if(g.placeOn)std::memcpy(r.placeState,placeState,sizeof(placeState));
    std::memcpy(r.subKind,g.subKind,sizeof(r.subKind));r.subKinds=subKinds;
    r.dragLine=pointer && pointOk && g.rpressing && g.rStartOk && g.rmoved>=kClickMove;
    std::memcpy(r.lineFrom,g.rStart,12);std::memcpy(r.lineTo,point,12);
    r.paced=g.marchPace==1;
    r.pings=MapSignalViews(r.ping,MapCommandReadout::kPings);   // this machine's and the room's (map_signal.h)
    enemyReadout=g.enemy;
    readoutAt=stepfresh::Now();
    ReleaseSRWLockExclusive(&lock);
}
}  // namespace

bool MapCommandFrame(MapCmdInput& in,float* centre) noexcept {
    Game& g=game;
    g.requester=in.requester.obj ? in.requester : ObjRef::Of(PlayerHuman());
    CommandNetworkReply(g);
    const ULONGLONG now=GetTickCount64();
    // Online enemy rows use the reliable host transaction; unsupported row kinds retain their own RowState::online.
    const bool placeKeys=RangePlaceOn();
    Keys k=ReadKeys(in,placeKeys);
    // The damage statistics' page shown: only the pointer's buttons (its clicks); no order key reaches the units under it.
    if(DamageStatsShown()){const Keys all=k;k=Keys{};k.left=all.left;k.right=all.right;k.shift=all.shift;}
    const Keys rawKeys=k;
    View v{};
    AcquireSRWLockShared(&viewLock);
    v=view;
    ReleaseSRWLockShared(&viewLock);
    const bool haveView=stepfresh::Fresh(v.at,stepfresh::kFromDraw) && v.w>0.0f && v.h>0.0f;
    // The first frame after a gap (the map just opened): what is held now is no press (the key that opened it, a key
    // held from before), the pointer at the centre.
    if(!stepfresh::Fresh(g.frameAt)) {
        g.was=k;g.boxing=g.pressing=g.uiLeft=g.uiRight=g.rpressing=false;g.uiPress={};pointerCaptured.store(false);Arm(g,false,Order::none,-1);
        g.pvpPad={};pvpHoldsPad.store(false);pvpPadSelection.store(-1);
        g.enemyMenu={};g.enemyPadFire=false;enemyHoldsPad.store(false);
        g.place.armed=-1;   // the 「摆放」 panel stays as it was, nothing armed
        npcmark::Assign(g.hover,{});
        g.pointer=mapcmd::PointerPosition{};
        g.padUi=false;uiHoldsPad.store(false);g.padX.down=g.padX.fired=true;
    }
    g.frameAt=stepfresh::Now();
    const bool mouseOrKey=(in.mouse && (in.dx!=0.0f || in.dy!=0.0f)) || (k.left && !g.was.left) || (k.right && !g.was.right) ||
        [&]{for(int i=0;i<mapkeys::count;++i)if(k.order[i] && !g.was.order[i])return true;return false;}() ||
        (k.supportPrev && !g.was.supportPrev) || (k.supportNext && !g.was.supportNext) ||
        (k.placePrev && !g.was.placePrev) || (k.placeNext && !g.was.placeNext) || (k.placeCategory && !g.was.placeCategory) ||
        (k.placeEnter && !g.was.placeEnter);
    const bool padPress=(k.padEnemy && !g.was.padEnemy) || (k.padPvp && !g.was.padPvp) || (k.padNext && !g.was.padNext) || (k.padGuard && !g.was.padGuard) ||
        (k.padFollow && !g.was.padFollow) || (k.padRelease && !g.was.padRelease) ||
        (!placeKeys && ((k.padUp && !g.was.padUp) || (k.padDown && !g.was.padDown) || (k.padLeft && !g.was.padLeft) ||
                        (k.padRight && !g.was.padRight))) ||
        (placeKeys && ((k.padUp && !g.was.padUp) || (k.padDown && !g.was.padDown) || (k.padLeft && !g.was.padLeft) ||
                       (k.padRight && !g.was.padRight) || (g.place.open && k.padA && !g.was.padA))) ||
        ((armedHoldsPad.load() || uiHoldsPad.load()) && ((k.padA && !g.was.padA) || (k.padB && !g.was.padB)));
    in.usingPad=mapcmd::UsingPad(in.usingPad,mouseOrKey,padPress);
    // A point armed with the pad (no pointer to click with): A is its click at the screen's centre (TargetPoint), B
    // leaves it as the right button does. Read before the PVP / enemy cards take A / B (armedHoldsPad: theirs wait).
    const bool padArmedClick=armedHoldsPad.load() && !g.padUi && in.usingPad && k.padA && !g.was.padA;
    const bool padArmedCancel=armedHoldsPad.load() && !g.padUi && in.usingPad && k.padB && !g.was.padB;
    EnemyControlCard(g);
    const bool enemyToggle=k.padEnemy && !g.was.padEnemy;
    const bool pvpToggle=k.padPvp && !g.was.padPvp;
    // L3 into the card takes the enemy under the screen centre (the pad's pointer), else
    // keeps the target there is, else the nearest controllable one; the card unfolds.
    if(enemyToggle && in.front && haveView && v.enemyVisible && !g.enemyMenu.focused && !EnemyControlling(g)) {
        if(!PickEnemyAt(g,in,v,v.w*0.5f,v.h*0.5f,kPadPickRadius*v.h/1080.0f) && !g.enemyCandidate)CycleEnemy(g,1);
        g.enemyOpen=true;EnemyControlCard(g);
    }
    const auto enemyInput=enemyui::Step(g.enemyMenu,EnemyModel(g.enemy.snapshot,in.front && haveView && v.enemyVisible),
        {enemyToggle,k.padUp && !g.was.padUp,k.padDown && !g.was.padDown,
         k.padLeft && !g.was.padLeft,k.padRight && !g.was.padRight,k.padA && !g.was.padA,
         k.padB && !g.was.padB,k.padA,k.padB,mouseOrKey || pvpToggle});
    enemyHoldsPad.store(g.enemyMenu.held);
    if(enemyInput.consumed) {
        g.pvpPad.focused=false;g.place.open=false;g.place.armed=-1;Arm(g,false,Order::none,-1);
        k.padPvp=pvpToggle; // R3 transfers focus to PVP on this edge; A/B remain consumed.
        k.padNext=k.padGuard=k.padFollow=k.padRelease=k.padUp=k.padDown=k.padLeft=k.padRight=k.padA=k.padB=false;
    }
    if(enemyInput.cycle) {
        // The user's own step keeps the card focused on the new target.
        CycleEnemy(g,enemyInput.cycle);EnemyControlCard(g);
        g.enemyMenu.identity=EnemyModel(g.enemy.snapshot,true).identity;g.enemyMenu.row=0;
    }
    if(enemyInput.action!=enemyui::kNone) {
        Game::UiHit hit;hit.kind=Game::UiKind::enemy;hit.entry=enemyInput.action;hit.enemy=g.enemy.snapshot;UiClick(g,hit,false);
        if(enemyInput.action>=0){g.enemyPadFireSnapshot=g.enemy.snapshot;g.enemyPadEntry=enemyInput.action;}
    }
    const auto pvpInput=pvpmenu::Step(g.pvpPad,v.pvpStatus,haveView && v.pvpVisible,
        {k.padPvp && !g.was.padPvp,k.padUp && !g.was.padUp,k.padDown && !g.was.padDown,
         k.padA && !g.was.padA,k.padB && !g.was.padB,k.padA,k.padB,mouseOrKey});
    pvpHoldsPad.store(g.pvpPad.held);pvpPadSelection.store(g.pvpPad.focused ? g.pvpPad.selected : -1);
    if(pvpInput.consumed) {
        // The side panel owns this whole pad gesture, including B/R3 leaving it. Held keys cannot become an NPC order.
        g.place.open=false;g.place.armed=-1;Arm(g,false,Order::none,-1);
        k.padNext=k.padGuard=k.padFollow=k.padRelease=k.padUp=k.padDown=k.padLeft=k.padRight=k.padA=k.padB=false;
    }
    if(pvpInput.action>=0) {
        Game::UiHit hit;hit.kind=Game::UiKind::pvp;hit.entry=pvpInput.action;hit.pvp=v.pvpStatus;UiClick(g,hit,false);
    }
    // A pad button a side panel took is not let go as a tap of Y / the D-pad's groups either (its release is swallowed).
    if(enemyInput.consumed || pvpInput.consumed) {
        for(mapcmd::Held* h:{&g.padX,&g.padY,&g.padDir[0],&g.padDir[1],&g.padDir[2],&g.padDir[3]}){h->down=true;h->fired=true;}
    }
    const void* ids[kCmdUnits];
    Refresh(g,ids);
    g.button=-1;g.armedClick=g.rightClick=g.rightOnUi=g.rightLine=false;g.rowPicked=false;g.placePress={};g.boardInto={};
    Pointer(g,in,k,haveView ? &v : nullptr);
    // The pad's X: tapped the next unit, held the focus among the buttons in or out.
    const mapcmd::TapHold padX=mapcmd::StepHeld(g.padX,k.padNext,now,mapcmd::kPadHoldMs);
    const bool nextUnit=padX==mapcmd::TapHold::tap && !g.padUi;
    if(mouseOrKey || enemyInput.consumed || pvpInput.consumed || !haveView || DamageStatsShown())g.padUi=false;
    else if(padX==mapcmd::TapHold::hold)g.padUi=!g.padUi;
    const bool wasOrder=g.armedOrder;const Order wasArmed=g.armed;const int wasSupport=g.armedSupport;
    if(g.padUi) {
        mapbtn::Rect at[kPadTargets];
        const int n=PadTargets(g,v,at);
        int cur=focusnav::Nearest(at,n,g.padUiAt);
        const bool dir[4]={k.padUp,k.padDown,k.padLeft,k.padRight},was[4]={g.was.padUp,g.was.padDown,g.was.padLeft,g.was.padRight};
        for(int d=0;d<4 && cur>=0;++d) {
            if(!rangeplace::Repeats(g.uiDir[d],dir[d],was[d],now))continue;
            const auto way=static_cast<focusnav::Dir>(d);
            const int to=focusnav::Next(at,n,cur,way);
            const auto row=[&](int i){const auto h=UiAt(v,(at[i].x0+at[i].x1)*0.5f,(at[i].y0+at[i].y1)*0.5f);
                return h.kind==Game::UiKind::support && mapbtn::SupportTabOfHit(h.entry)<0;};
            const int step=way==focusnav::Dir::up || way==focusnav::Dir::down ?
                mapbtn::ScrollStep(row(cur),to!=cur && row(to),way==focusnav::Dir::down,v.supportTop,v.supportRows,v.supportFit) : 0;
            if(step){g.supportTop=mapbtn::ColumnWindow(v.supportRows,v.supportFit,v.supportTop+step,-1);g.supportReveal=false;}
            else cur=to;
        }
        if(cur<0)g.padUi=false;
        else {
            g.padUiAt=at[cur];
            g.pointer.x=(at[cur].x0+at[cur].x1)*0.5f;g.pointer.y=(at[cur].y0+at[cur].y1)*0.5f;
            if(k.padA && !g.was.padA)UiClick(g,UiAt(v,g.pointer.x,g.pointer.y),false);
            else if(k.padB && !g.was.padB) {
                if(g.formationMenu || g.dismountMenu)g.formationMenu=g.dismountMenu=false;
                else g.padUi=false;
            }
        }
        // The whole pad but its sticks is the focus's: none of these buttons orders anything, nor its release.
        k.padNext=k.padGuard=k.padFollow=k.padRelease=k.padUp=k.padDown=k.padLeft=k.padRight=k.padA=k.padB=false;
        for(mapcmd::Held* h:{&g.padY,&g.padDir[0],&g.padDir[1],&g.padDir[2],&g.padDir[3]}){h->down=true;h->fired=true;}
    }
    uiHoldsPad.store(g.padUi || (uiHoldsPad.load() && in.pad && (in.buttons&(XINPUT_GAMEPAD_A|XINPUT_GAMEPAD_B))));
    if(padArmedClick && (g.armedOrder || g.armedSupport>=0))g.armedClick=true;
    using mapbtn::Id;
    // Each button's state for the selection (map_buttons.h StateOf): a click on one greyed does nothing but say why.
    const mapbtn::CardSelection card=CardOf(g);
    if(g.button>=0 && g.button<mapbtn::kCount) {
        const Id b=static_cast<Id>(g.button);
        const mapbtn::Why why=mapbtn::StateOf(b,card);
        if(why!=mapbtn::Why::none) {
            Refuse(g,CardWordText(b),why);
            Log("MAPCMD button %d refused: why %d",g.button,static_cast<int>(why));
            g.button=-1;
        }
    }
    const auto clicked=[&](Id b){return g.button==static_cast<int>(b);};
    // A point order's button: armed for the next click on the ground; clicked again (or the right button): not.
    if(g.button>=0 && mapbtn::Arms(static_cast<Id>(g.button))) {
        const Order o=mapbtn::OrderOf(static_cast<Id>(g.button));
        const bool again=g.armedOrder && g.armed==o;
        Arm(g,!again,o,-1);
        if(!again)Note(g,hudtext::Tr(hudtext::Tx::cmdOrderArmed),OrderText(o));
    }
    const bool cancel=(g.rightClick || g.rightLine || padArmedCancel) && (g.armedOrder || g.armedSupport>=0 || g.place.armed>=0);   // RTS: the right button leaves the targeting
    if(cancel && g.place.armed>=0){g.place.armed=-1;g.rightClick=g.rightLine=false;Note(g,L"%ls",hudtext::Tr(hudtext::Tx::placeStopped));}
    else if(cancel){Arm(g,false,Order::none,-1);g.rightClick=g.rightLine=false;Note(g,L"%ls",hudtext::Tr(hudtext::Tx::cmdArmCancelled));}
    if(g.rightClick && (g.formationMenu || g.dismountMenu)){g.formationMenu=g.dismountMenu=false;g.rightClick=false;}   // ...and closes the formation menu
    const int supportCount=SupportMenuCount();
    if(supportCount>0) {
        const bool previous=mapcmd::PlainPress(k.supportPrev,g.was.supportPrev,k.ctrl,k.alt),following=mapcmd::PlainPress(k.supportNext,g.was.supportNext,k.ctrl,k.alt);
        if(previous || following) {
            g.supportPick=(g.supportPick+(previous ? -1 : 1)+supportCount)%supportCount;
            Note(g,hudtext::Tr(hudtext::Tx::cmdSupportPicked),SupportCallName(g.supportPick));
            g.supportTab=static_cast<int>(SupportCallTab(g.supportPick));   // its tab shown, scrolled to it
            g.supportReveal=true;
        }
    }
    Hover(g,in,haveView ? &v : nullptr);
    EnemyControlCard(g);
    // An attack row of the card is that attack while it is held (mouse button or A on it):
    // every attack, including those past the last key, without selecting one first.
    const bool mouseSkill=rawKeys.left && g.uiLeft && g.uiPress.kind==Game::UiKind::enemy &&
        g.uiPress.entry>=0 && SameEnemy(g.uiPress.enemy,g.enemy.snapshot);
    const int padRow=enemyui::Action(EnemyModel(g.enemy.snapshot,true),g.enemyMenu.first,g.enemyMenu.row);
    const bool padSkill=enemyui::HoldFire(g.enemyPadFire,enemyInput.action>=0,rawKeys.padA,g.enemyMenu.focused,
        padRow>=0 && padRow==g.enemyPadEntry,SameEnemy(g.enemyPadFireSnapshot,g.enemy.snapshot));
    std::uint32_t heldAbility=0;
    if(mouseSkill || padSkill) {
        enemy_control::Ability ability{};
        if(EnemyControlAbilities(g.enemy.snapshot,static_cast<unsigned>(mouseSkill ? g.uiPress.entry : g.enemyPadEntry),&ability,1)==1)heldAbility=ability.id;
    }
    EnemyControlHoldAbility(g.enemy.snapshot,heldAbility);
    boxingNow.store(g.boxing);
    const auto edge=[&](mapkeys::Key key){return mapcmd::PlainPress(k.order[key],g.was.order[key],k.ctrl,k.alt);};
    // The pad's X steps through the units one at a time; Tab is the keyboard's sub-selection (StepSub).
    const bool next=nextUnit,prev=false;
    bool picked=g.rowPicked;
    if(next || prev) {
        const void* pickable[kCmdUnits];
        mapcmd::Cycle(g.sel,pickable,PickedIds(g,pickable),next ? 1 : -1);
        picked=g.sel.n==1;
    }
    // RTS groups (mapcmd_logic.h GroupKey): Ctrl+N keeps the selection as group N, Ctrl+Shift+N adds it to group N, N
    // selects group N (Shift: added), N twice centres the map on it; Ctrl+A every unit. The pad's D-pad: groups 1-4
    // (a tap selects, twice centres, held it keeps the selection), not on the test range (its 「摆放」 panel has it).
    bool centred=false;float centreAt[3]{};
    if(k.all && !g.was.all && !k.alt) {
        const void* pickable[kCmdUnits];const int n=PickedIds(g,pickable);
        g.sel.Clear();for(int i=0;i<n;++i)g.sel.Add(pickable[i]);
        Note(g,hudtext::Tr(hudtext::Tx::cmdSelectedAll),g.sel.n);
    }
    for(int d=0;d<mapcmd::kGroups;++d) {
        if(!mapcmd::PlainPress(k.digit[d],g.was.digit[d],false,k.alt))continue;
        const bool again=mapcmd::DoubleTap(g.tap,d,now);
        centred=GroupAct(g,d,mapcmd::GroupKey(k.ctrl,k.shift,again),ids,centreAt) || centred;
    }
    if(!placeKeys) {
        const bool dir[4]={k.padUp,k.padRight,k.padDown,k.padLeft};
        for(int d=0;d<4;++d) {
            const mapcmd::TapHold t=mapcmd::StepHeld(g.padDir[d],dir[d],now,mapcmd::kPadHoldMs);
            const int group=mapcmd::PadGroup(d);
            if(t==mapcmd::TapHold::hold)GroupAct(g,group,mapcmd::GroupAct::assign,ids,centreAt);
            else if(t==mapcmd::TapHold::tap) {
                const bool again=mapcmd::DoubleTap(g.tap,100+d,now);
                centred=GroupAct(g,group,again ? mapcmd::GroupAct::centre : mapcmd::GroupAct::recall,ids,centreAt) || centred;
            }
        }
    }
    // Tab's sub-selection: kept while a selected unit is of its kind.
    if(g.subKind[0] && !ActiveCount(g))g.subKind[0]=0;
    if(edge(mapkeys::subgroup))StepSub(g);
    // The pad's Y: tapped an attack-move at the screen's centre, held HOLD (each unit where it stands).
    const mapcmd::TapHold padY=mapcmd::StepHeld(g.padY,k.padGuard,now,mapcmd::kPadHoldMs);
    mapcmd::Press p{};
    p.next=next;p.prev=prev;p.guard=padY==mapcmd::TapHold::tap;p.hold=padY==mapcmd::TapHold::hold;
    p.follow=k.padFollow && !g.was.padFollow;
    // E (STOP): every order off, the Shift queue too, and nothing armed.
    p.release=(k.padRelease && !g.was.padRelease) || edge(mapkeys::stop);
    if(edge(mapkeys::stop))Arm(g,false,Order::none,-1);
    // Broken Arrow's keys (map_keys.h). Q F R U arm a point order (the next left click its point; again: not), U twice
    // unloads where they are; H V switch (the param from the active units' state); Z X C B at once. A key for an order
    // none of the active units has does nothing but say so.
    const auto unavailable=[&](Order o){Refuse(g,OrderText(o),mapbtn::OrderState(o,card));};
    const auto armKey=[&](mapkeys::Key key,Order o) {
        if(!edge(key))return;
        if(g.armedOrder && g.armed==o){Arm(g,false,Order::none,-1);Note(g,L"%ls",hudtext::Tr(hudtext::Tx::cmdArmCancelled));}
        else if(mapbtn::OrderState(o,card)!=mapbtn::Why::none)unavailable(o);
        else{Arm(g,true,o,-1);Note(g,hudtext::Tr(hudtext::Tx::cmdOrderArmed),OrderText(o));}
    };
    armKey(mapkeys::attackMove,Order::attackMove);armKey(mapkeys::reverse,Order::reverseMove);
    if(edge(mapkeys::unload)) {
        if(g.armedOrder && g.armed==Order::unloadAt){Arm(g,false,Order::none,-1);p.unloadNow=true;}
        else armKey(mapkeys::unload,Order::unloadAt);
    }
    const auto now1=[&](mapkeys::Key key,Order o)->bool {
        if(!edge(key))return false;
        if(mapbtn::OrderState(o,card)!=mapbtn::Why::none){unavailable(o);return false;}
        return true;
    };
    std::uint32_t holdParam=0,altitudeParam=0;
    if(now1(mapkeys::holdFire,Order::holdFire)) {
        p.holdFire=true;
        for(int i=0;i<g.count;++i)if(Active(g,g.list[i]) && !g.list[i].u.holdFire)holdParam=1;   // any not holding: all hold
    }
    if(now1(mapkeys::altitude,Order::altitude)) {
        // Up unless every one this machine flies is high already (another machine's are not given it: notAuthority).
        p.altitude=true;altitudeParam=mapcue::VGoesHigh(ActiveAltitudes(g)) ? mapcmd::kAltitudeHigh : mapcmd::kAltitudeLow;
    }
    p.sprint=now1(mapkeys::sprint,Order::sprint);
    p.decoy=now1(mapkeys::decoy,Order::decoy);
    p.back=now1(mapkeys::back,Order::withdraw);
    // T (FIRE MISSION): the support picked ([ ]) armed, its point the next left click; again: not.
    if(edge(mapkeys::fireMission) && supportCount>0) {
        if(g.armedSupport==g.supportPick){Arm(g,false,Order::none,-1);Note(g,L"%ls",hudtext::Tr(hudtext::Tx::cmdArmCancelled));}
        else {
            Arm(g,false,Order::none,g.supportPick);
            Note(g,hudtext::Tr(hudtext::Tx::cmdOrderArmed),SupportCallName(g.supportPick));
        }
    }
    bool pingKey[4]{};
    for(int i=0;i<4;++i)pingKey[i]=edge(static_cast<mapkeys::Key>(mapkeys::ping1+i));
    // Shift with any point order: after the points before it (mapcmd_logic.h Waypoints).
    const bool queue=k.shift;
    // G turns the armed flown call's way in by 45 deg (Shift+G back), kept for its click (which disarms it); a ground-fired
    // barrage's the same (the user, 2026-11-30: 「地面轰炸也应该支持调整来袭方向」: its launchers and its rounds' way in).
    if(mapcmd::PlainPress(k.entryTurn,g.was.entryTurn,k.ctrl,k.alt) && g.armedSupport>=0 &&
       (SupportCatalogFlown(g.armedSupport) || SupportStrikeBarrage(SupportCatalogStrike(g.armedSupport))>=0)) {
        g.entryTurn=(g.entryTurn+(k.shift ? 7 : 1))%8;
        Note(g,hudtext::Tr(hudtext::Tx::cmdEntryTurn),g.entryTurn*45);
        Log("MAPCMD the armed call's way in turned %d deg from the player's toward its point",g.entryTurn*45);
    }
    const int turnedEntry=g.armedSupport,entryTurn=g.entryTurn;
    // The armed point order's click on the ground: that order there (disarmed).
    int supportAt=-1,runClick=-1;
    SupportLoadout load{};   // the armed support's composed load, taken before disarming closes it
    if(g.armedClick && g.armedOrder) {
        p.move=p.move || g.armed==Order::move;p.attackMove=p.attackMove || g.armed==Order::attackMove;
        p.guardAt=p.guardAt || g.armed==Order::guard;
        p.reverseMove=p.reverseMove || g.armed==Order::reverseMove;p.unloadAt=p.unloadAt || g.armed==Order::unloadAt;
        Arm(g,false,Order::none,-1);
    } else if(g.armedClick && g.armedSupport>=0) {
        if(SupportGroundRun(g.armedSupport))runClick=g.armedSupport;
        else {
            supportAt=g.armedSupport;
            if(g.composeEntry==supportAt)load=g.compose;
            Arm(g,false,Order::none,-1);
        }
    }
    // The test range's 「摆放」 panel (range_place.h): its keys and pad this frame (its clicks UiClick took), one step; the
    // armed row's click on the map places it there and keeps it armed (one after another).
    int placeAt=-1;
    g.placeOn=RangePlaceOn();
    if(g.placeOn) {
        if(haveView && v.placeWindow>0)g.place.window=v.placeWindow;   // a page is what the HUD has room for
        rangeplace::Press& pk=g.placePress;   // the clicks (UiClick) as they are; the keys and the pad only when it works
        const bool pad=placeKeys,mod=k.ctrl || k.alt;
        pk.prev=rangeplace::Repeats(g.placeUp,(k.placePrev && !mod) || (pad && k.padUp),g.was.placePrev || (pad && g.was.padUp),now);
        pk.next=rangeplace::Repeats(g.placeDown,(k.placeNext && !mod) || (pad && k.padDown),g.was.placeNext || (pad && g.was.padDown),now);
        pk.catPrev=pad && k.padLeft && !g.was.padLeft;
        pk.catNext=mapcmd::PlainPress(k.placeCategory,g.was.placeCategory,k.ctrl,k.alt) || (pad && k.padRight && !g.was.padRight);
        pk.close=mapcmd::PlainPress(k.placeClose,g.was.placeClose,k.ctrl,k.alt) || (pad && k.padB && !g.was.padB);
        pk.place=mapcmd::PlainPress(k.placeEnter,g.was.placeEnter,k.ctrl,k.alt) || (pad && k.padA && !g.was.padA);
        const rangeplace::Result r=rangeplace::Step(g.place,pk);
        using hudtext::Tx;
        if(r.act==rangeplace::Act::armed) {
            Arm(g,false,Order::none,-1);   // no order or support armed with it
            Note(g,hudtext::Tr(Tx::placeArmed),i18n::Tr(debugspawn::kEntries[r.row].name));
        } else if(r.act==rangeplace::Act::disarmed)Note(g,L"%ls",hudtext::Tr(Tx::placeStopped));
        else if(r.act==rangeplace::Act::place)placeAt=r.row;
        else if(r.act==rangeplace::Act::opened)Log("MAPCMD place panel open (category %d)",g.place.category);
        if(g.armedClick && g.place.armed>=0 && !g.armedOrder && g.armedSupport<0)placeAt=g.place.armed;
    } else g.place=rangeplace::Panel{};
    placeHoldsPad.store(placeKeys && g.placeOn && (g.place.open || (placeHoldsPad.load() && (k.padA || k.padB))));
    // A point armed from the focus: the pad's A is its click on the map (a load still to compose: the focus stays for it).
    if(g.padUi && (g.armedOrder || g.armedSupport>=0) && g.composeEntry<0 &&
       (g.armedOrder!=wasOrder || g.armed!=wasArmed || g.armedSupport!=wasSupport))g.padUi=false;
    // Held from the arming until A / B is let go after it (the map's A centring, B shutting wait the while).
    armedHoldsPad.store(g.armedOrder || g.armedSupport>=0 || (armedHoldsPad.load() && (k.padA || k.padB)));
    // The right button let go on the map (RTS, by what is under it): focus fire on an enemy, FOLLOW on the player's own
    // mark, BOARD on our vehicle's (the active squads on foot), else a move to the ground there. A right drag: a move
    // laid along its line (after Decide).
    const bool rightMap=g.rightClick && !g.rightOnUi;
    const int rightVehicle=rightMap && haveView && AnyTakes(g,Order::board) ? VehicleUnder(g,v) : -1;
    const mapcmd::RightClick right=mapcmd::RightClickOrder(rightMap ? ActiveCount(g) : 0,npcmark::Alive(g.hover),true,
                                                           rightMap && OnRequester(g,haveView ? &v : nullptr),rightVehicle>=0);
    p.move=p.move || (right.issue && right.order==Order::move) || (g.rightLine && ActiveCount(g)>0);
    p.follow=p.follow || (right.issue && right.order==Order::follow);
    if(right.issue && right.order==Order::board) {
        // Into that vehicle (BoardFocus); full for every squad on foot selected: refused here (「车上都是满人怎么上车」).
        int room=0;
        for(int i=0;i<g.count;++i)if(Active(g,g.list[i]))room+=SquadBoardRoom(g.list[i],&g.list[rightVehicle]);
        if(room>0){p.board=true;g.boardInto=g.list[rightVehicle].id;}
        else Refuse(g,OrderText(Order::board),mapbtn::Why::noRoomThat);
    }
    const bool rightFocus=right.issue && right.order==Order::focus;
    p.focus=p.focus || rightFocus;
    p.follow=p.follow || clicked(Id::follow);p.release=p.release || clicked(Id::release);p.engage=p.engage || clicked(Id::engage);
    p.focus=p.focus || clicked(Id::focus);p.board=p.board || clicked(Id::board);
    // The DISMOUNT button opens its menu (the squads off, who gets out of a vehicle, UNLOAD AT: kDismountMenu).
    if(clicked(Id::dismount)){g.dismountMenu=!g.dismountMenu;if(g.dismountMenu){Arm(g,false,Order::none,-1);g.formationMenu=false;}}
    p.withdraw=clicked(Id::withdraw);p.hold=p.hold || clicked(Id::hold);
    // The Broken Arrow orders' buttons: the switches as their keys (the param from the active units), the rest at once.
    if(clicked(Id::holdFire)){p.holdFire=true;for(int i=0;i<g.count;++i)if(Active(g,g.list[i]) && !g.list[i].u.holdFire)holdParam=1;}
    if(clicked(Id::altitude)) {
        p.altitude=true;altitudeParam=mapcue::VGoesHigh(ActiveAltitudes(g)) ? mapcmd::kAltitudeHigh : mapcmd::kAltitudeLow;
    }
    p.sprint=p.sprint || clicked(Id::sprint);p.decoy=p.decoy || clicked(Id::decoy);
    // The formation menu and an armed order or support (its composition panel) are one at a time, as Arm keeps them.
    if(clicked(Id::formation)){g.formationMenu=!g.formationMenu;if(g.formationMenu){Arm(g,false,Order::none,-1);g.dismountMenu=false;}}
    if(g.formationMenu) {   // no squad that takes orders selected any more: nothing to arrange
        bool squads=false;
        for(int i=0;i<g.count && !squads;++i)squads=Active(g,g.list[i]) && Takes(g.list[i],Order::formation);
        g.formationMenu=squads;
    }
    const bool sweep=clicked(Id::sweep);
    if(g.marchPace<0)g.marchPace=Cfg().mapMarchPace ? 1 : 0;
    g.was=rawKeys;
    float point[3]{};
    const bool pointOk=TargetPoint(g,in,haveView ? &v : nullptr,point);
    // F1-F4: a ping at the pointer's ground point, on this map and the view (map_signal.h) and (online) every member's;
    // theirs come in as they are received (command_net.cpp ReceiveCommandNetwork), the map open or not.
    for(unsigned i=0;i<4;++i)if(pingKey[i] && pointOk) {
        AddMapSignal(point,i,true);
        const bool sent=SendMapPing(g.requester,point,i);
        Log("MAPCMD ping %u at (%.0f,%.0f,%.0f)%s",i+1,point[0],point[1],point[2],sent ? ", sent to the room" : "");
    }
    const bool allowed=Cfg().enabled;
    // A ground run's line (sortie_plan.h RunFromDrag): from its press's point (the pad's A, or a press with no ground
    // point: the pointer's) toward where the pointer is, at least as long as its jets need (SupportRunLeast); a plain
    // click: from the player toward its start, turned by G, that least long.
    const auto groundLine=[&](int catalog,bool held,sortie::RunSpec* line,float* centre,float* end,float* least) noexcept {
        if(catalog<0 || !SupportGroundRun(catalog) || (!pointOk && !(held && g.runStarted)))return false;
        const float* const start=held && g.runStarted ? g.runStart : point;
        float way[3];SupportStrikeHeading(start,way);
        const float a=static_cast<float>(catalog==turnedEntry ? entryTurn : 0)*0.785398163f,c=std::cos(a),s=std::sin(a);
        *least=SupportRunLeast(catalog);
        return sortie::RunFromDrag(start,pointOk ? point : start,*least,way[0]*c-way[2]*s,way[0]*s+way[2]*c,line,centre,end);
    };
    sortie::RunSpec run;
    float runCentre[3]{};
    if(runClick>=0) {
        using hudtext::Tx;
        float end[3],least=0.0f;
        if(!pointOk && !g.runStarted)Note(g,L"%ls",hudtext::Tr(Tx::cmdSupportNoPoint));
        else if(!groundLine(runClick,true,&run,runCentre,end,&least)) {
            g.runStarted=false;
            Note(g,L"%ls",hudtext::Tr(Tx::cmdRunLength));
        } else {
            Log("MAPCMD ground run %d: its line %.0f m (at least %.0f m) heading (%.2f,%.2f)",runClick,2.0f*run.half,least,run.x,run.z);
            supportAt=runClick;
            if(g.composeEntry==supportAt)load=g.compose;
            Arm(g,false,Order::none,-1);
        }
    }
    // The map's Q/E turn (and the pad's map turn) aims the long axis of the rectangular barrages.
    float heading[3]={in.look[0]-in.eye[0],0.0f,in.look[2]-in.eye[2]};
    const float headingLength=std::hypot(heading[0],heading[2]);
    if(headingLength>1e-4f){heading[0]/=headingLength;heading[2]/=headingLength;}
    // G turns it (the armed one's) from there: the oriented ones' from the view, every other barrage's from the player
    // toward the point (airstrike.cpp SupportStrikeHeading). The heading goes with the call and each peer plays the
    // barrage along it (barrage.cpp Tell, BRGS).
    float turnedHeading[3]{};
    const auto aimedHeading=[&](int catalog)->const float* {
        const int kind=SupportStrikeBarrage(SupportCatalogStrike(catalog));
        if(kind<0)return nullptr;
        const bool oriented=headingLength>1e-4f && barrage::HasOrientedFootprint(kind);
        const int turn=catalog==turnedEntry ? entryTurn : 0;
        if(!turn)return oriented ? heading : nullptr;
        float base[3]={heading[0],0.0f,heading[2]};
        if(!oriented) {
            if(!pointOk)return nullptr;
            SupportStrikeHeading(point,base);
        }
        const float a=static_cast<float>(turn)*0.785398163f,c=std::cos(a),s=std::sin(a);
        turnedHeading[0]=base[0]*c-base[2]*s;turnedHeading[1]=0.0f;turnedHeading[2]=base[0]*s+base[2]*c;
        return turnedHeading;
    };
    // A flown call's way in (not a line's): from this player toward the point, turned by G (the armed one's); sent with
    // the request (sortie_plan.h RunSpec), so the host plans it the requester's way, not from its own player.
    const auto entryHeading=[&](int catalog,float* out) noexcept {
        if(catalog<0 || !pointOk || !SupportCatalogFlown(catalog) || SupportGroundRun(catalog))return false;
        float from[3];SupportStrikeHeading(point,from);
        const float a=static_cast<float>(catalog==turnedEntry ? entryTurn : 0)*0.785398163f,c=std::cos(a),s=std::sin(a);
        out[0]=from[0]*c-from[2]*s;out[1]=0.0f;out[2]=from[0]*s+from[2]*c;
        return true;
    };
    float previewEntry[3];
    const float* const previewHeading=entryHeading(g.armedSupport,previewEntry) ? previewEntry : aimedHeading(g.armedSupport);
    // The armed support's preview under the pointer (support_warning.h): its strike's area, its flight's route; a ground
    // run's line as it would be called now (held: the drag's; else a click's here), its length said while dragged.
    sortie::RunSpec previewLine;float previewCentre[3],previewEnd[3],previewLeast=0.0f;
    const bool held=g.pressing && k.left;
    if(groundLine(g.armedSupport,held,&previewLine,previewCentre,previewEnd,&previewLeast)) {
        WarnPreview(g.armedSupport,previewEnd,nullptr,held && g.runStarted ? g.runStart : point);
        if(held && g.runStarted)Note(g,hudtext::Tr(hudtext::Tx::cmdRunDrag),2.0f*previewLine.half,previewLeast);
    } else WarnPreview(g.armedSupport>=0 && pointOk && !SupportGroundRun(g.armedSupport) ? g.armedSupport : -1,point,previewHeading);
    if(supportAt>=0) {
        if(pointOk) {
            if(float way[3];run.half<=0.0f && entryHeading(supportAt,way))run=sortie::HeadingRun(way[0],way[2]);
            SupportCallComposedAt(supportAt,run.half>0.0f ? runCentre : point,load.count>0 ? &load : nullptr,
                                  g.note,_countof(g.note),aimedHeading(supportAt),run);
            g.noteAt=GetTickCount64();
        }
        else Note(g,L"%ls",hudtext::Tr(hudtext::Tx::cmdSupportNoPoint));
    }
    if(placeAt>=0)Place(g,placeAt,pointOk,point);
    using hudtext::Tr;
    using hudtext::Tx;
    // The enemy under the pointer: the focus order marks it first.
    if(p.focus && npcmark::Alive(g.hover) && allowed && g.sel.n)NpcMarkEnemy(g.hover.obj,g.hoverAt,false);
    else if(rightFocus)p.focus=false;   // the enemy left between the press and here: no focus on an older mark
    g.focus=NpcMarkedIdentity();
    const int active=ActiveCount(g);
    mapcmd::Step s=mapcmd::Decide(active,p,allowed,point,pointOk,NpcMarked());
    // The order's param (command protocol v11): a right drag's line (its middle the point), a switch's state.
    if(s.issue && g.rightLine && s.cmd.order==Order::move) {
        const float lookX=in.look[0]-in.eye[0],lookZ=in.look[2]-in.eye[2],lookLength=std::hypot(lookX,lookZ);
        const float look[2]={lookLength>1e-4f ? lookX/lookLength : 0.0f,lookLength>1e-4f ? lookZ/lookLength : 1.0f};
        s.cmd.param=mapcmd::LineOf(g.lineFrom,g.lineTo,look,s.cmd.at);
    }
    if(s.issue && s.cmd.order==Order::holdFire)s.cmd.param=holdParam;
    if(s.issue && s.cmd.order==Order::altitude)s.cmd.param=altitudeParam;
    if(s.why==mapcmd::Refusal::disabled)Note(g,L"%ls",Tr(Tx::cmdDisabled));
    else if(s.why==mapcmd::Refusal::noUnit && g.count)Note(g,Tr(Tx::cmdSelectFirst),in.usingPad ? L"X" : Tr(Tx::cmdSelectHowMouse));
    else if(s.why==mapcmd::Refusal::noUnit)Note(g,L"%ls",Tr(Tx::cmdNoUnit));
    else if(s.why==mapcmd::Refusal::noPoint)Note(g,L"%ls",Tr(Tx::cmdNoGround));
    else if(s.why==mapcmd::Refusal::noMark)Note(g,L"%ls",Tr(Tx::cmdNoMark));
    if(s.why!=mapcmd::Refusal::none)PlayCue(mapcue::Cue::refuse);
    // An order none of the active selection can carry out now (map_buttons.h OrderState: the card greys its button): not
    // given, the note says why (the buttons' and keys' own refusals above came first; this is the rest's: N, Y...).
    if(s.issue && !g.boardInto.obj) {
        const mapbtn::Why why=mapbtn::OrderState(s.cmd.order,CardOf(g));
        if(why!=mapbtn::Why::none){Refuse(g,OrderText(s.cmd.order),why);s.issue=false;}
    }
    if(s.issue) {
        int skipped=0;
        const bool queued=queue && mapcmd::PointOrder(s.cmd.order);
        const bool altitude=s.cmd.order==Order::altitude,altitudeHigh=altitude && s.cmd.param==mapcmd::kAltitudeHigh;
        mapcmd::UnitKey switching[kCmdUnits];int switchingN=0;   // the ones ALTITUDE reaches (this machine's aircraft)
        if(altitude)for(int i=0;i<g.count;++i) {
            const Entry& e=g.list[i];
            if(Active(g,e) && Takes(e,Order::altitude) && IsOnlineAuthority(e.u.v))switching[switchingN++]=Key(e.id);
        }
        const int given=Dispatch(g,s.cmd,&skipped,{queued,g.marchPace==1});
        wchar_t tail[40]{};
        if(skipped)_snwprintf_s(tail,_countof(tail),_TRUNCATE,Tr(Tx::cmdCannot),skipped);
        if(g.networkQueued)Note(g,Tr(Tx::cmdNpcNetworkQueued),OrderText(s.cmd.order),g.networkQueued,given);
        else if(!given && g.networkMessage[0])Note(g,L"%ls",g.networkMessage);
        else if(!given && g.failure!=NpcCommandReason::none)Note(g,L"%ls",CommandFailureText(g.failure));
        else if(s.cmd.order==Order::board)Note(g,Tr(Tx::cmdBoardAssigned),g.affected,tail);
        else if(queued)Note(g,Tr(Tx::cmdQueued),OrderText(s.cmd.order),s.cmd.at[0],s.cmd.at[2],given,tail);
        else if(mapcmd::PointOrder(s.cmd.order))Note(g,Tr(Tx::cmdGuardResult),OrderText(s.cmd.order),s.cmd.at[0],s.cmd.at[2],given,tail);
        else if(altitude && given)Note(g,Tr(Tx::cmdAltitudeResult),Tr(altitudeHigh ? Tx::altHigh : Tx::altLow),given,tail);
        else Note(g,Tr(Tx::cmdOrderResult),OrderText(s.cmd.order),given,tail);
        if(altitude && given) {
            std::memcpy(g.altSwitched,switching,sizeof(switching[0])*static_cast<std::size_t>(switchingN));
            g.altSwitchedN=switchingN;g.altSwitchedAt=GetTickCount64();
        }
        PlayCue(mapcue::ForOrder(altitude,altitudeHigh,given));
        Log("MAPCMD %s%s (%.0f,%.0f,%.0f) to %d selected: %d of %d units took it; not: %d script, %d riding, %d cannot take it, "
            "%d another machine's, %d refused (%s)",OrderName(s.cmd.order),queued ? " (queued)" : "",s.cmd.at[0],s.cmd.at[1],s.cmd.at[2],active,given,g.count,
            g.skipScript,g.skipRiding,g.skipCannot,g.skipRemote,g.skipFailed,ReasonName(g.failure));
    }
    if(sweep)Sweep(g);
    RememberSelection(g);
    LoadoutRows(g);
    g.uiPressed=haveView && ((g.uiLeft && SameUi(g.uiPress,UiAt(v,g.pointer.x,g.pointer.y))) ||
                             (g.padUi && in.pad && (in.buttons&XINPUT_GAMEPAD_A)));
    Publish(g,allowed,pointOk,point,haveView && (!in.usingPad || g.padUi));
    if(g.cardCentre){g.cardCentre=false;centred=true;std::memcpy(centreAt,g.cardCentreAt,12);}   // a card double-clicked
    if(centred){std::memcpy(centre,centreAt,12);return std::isfinite(centre[0]+centre[1]+centre[2]);}
    if(!picked)return false;
    const int selected=mapcmd::IndexOf(ids,g.count,g.sel.id[0]);
    if(selected<0)return false;
    std::memcpy(centre,g.list[selected].u.pos,12);
    return std::isfinite(centre[0]+centre[1]+centre[2]);
}

void ResetMapCommands() noexcept {
    showEnemyMarks.store(false);
    // A new mission (map.cpp ResetMap from MissionStart): no group, selection or queue outlives the world its
    // identities were taken in (an address of the last mission may be another object of this one).
    for(auto& q:unitQueues)q=UnitQueue{};
    for(auto& p:paced)p=PacedUnit{};
    PublishShares();
    npcmark::Assign(game.hover,{});
    ClearUnitHoldFire();
    EnemyControlHoldAbility(game.enemy.snapshot,0);
    npcmark::Assign(game.enemyCandidate,{});
    static const Game kFresh{};   // the state is large (its UnitRefs): copied from here, no temporary on the stack
    game=kFresh;
    ResetMapSignals();
    boxingNow.store(false);pointerCaptured.store(false);placeHoldsPad.store(false);armedHoldsPad.store(false);uiHoldsPad.store(false);pvpHoldsPad.store(false);pvpPadSelection.store(-1);enemyHoldsPad.store(false);
    AcquireSRWLockExclusive(&lock);
    readoutAt=0;
    ReleaseSRWLockExclusive(&lock);
}

void MapCommandView(const float* viewProj,float width,float height) noexcept {
    AcquireSRWLockExclusive(&viewLock);
    if(view.w!=width || view.h!=height){view.buttons=view.squads=view.payloads=view.panels=view.supports=view.menus=view.composes=view.loadouts=view.places=view.placeWindow=view.pvps=view.enemies=0;view.rosters=view.cards=0;view.legend=false;view.pvpVisible=view.enemyVisible=false;}
    std::memcpy(view.vp,viewProj,sizeof(view.vp));view.w=width;view.h=height;view.at=stepfresh::Now();
    ReleaseSRWLockExclusive(&viewLock);
}

void MapCommandButtons(const float* rects,const int* ids,int n) noexcept {
    if(n<0)n=0;
    if(n>mapbtn::kCount)n=mapbtn::kCount;
    AcquireSRWLockExclusive(&viewLock);
    view.buttons=n;
    for(int i=0;i<n;++i){view.button[i]=mapbtn::Rect{rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.id[i]=ids[i];}
    ReleaseSRWLockExclusive(&viewLock);
}

void MapCommandSupportButtons(const float* rects,const int* entries,int n,int top,int rows,int fit) noexcept {
    n=rects && entries ? (std::max)(0,(std::min)(n,kMapSupportHits)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.supports=n;
    view.supportTop=n ? top : 0;view.supportRows=n ? rows : 0;view.supportFit=n ? fit : 0;
    if(!n)view.composes=view.loadouts=0;   // no bar drawn: no composition or loadout panel beside it either
    for(int i=0;i<n;++i){view.support[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.supportEntry[i]=entries[i];}
    ReleaseSRWLockExclusive(&viewLock);
}

void MapCommandPlaceButtons(const float* rects,const int* codes,int n,int window) noexcept {
    n=rects && codes ? (std::max)(0,(std::min)(n,kMapPlaceItems)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.places=n;view.placeWindow=(std::max)(0,(std::min)(window,rangeplace::kWindow));
    for(int i=0;i<n;++i){view.place[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.placeCode[i]=codes[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
bool MapPlaceHoldsPad() noexcept { return placeHoldsPad.load() || armedHoldsPad.load() || pvpHoldsPad.load() || enemyHoldsPad.load() || uiHoldsPad.load(); }
bool MapCommandEscape() noexcept {
    Game& g=game;
    if(g.formationMenu || g.dismountMenu){g.formationMenu=g.dismountMenu=false;return true;}
    if(g.armedOrder || g.armedSupport>=0 || g.place.armed>=0) {
        Arm(g,false,Order::none,-1);g.place.armed=-1;
        Note(g,L"%ls",hudtext::Tr(hudtext::Tx::cmdArmCancelled));
        return true;
    }
    return std::exchange(g.padUi,false);
}
bool MapPadOnButtons() noexcept { return uiHoldsPad.load(); }
bool MapPadArmed() noexcept { return armedHoldsPad.load(); }
bool MapPvpOpen() noexcept { return pvpOpen.load(); }
bool MapLegendOpen() noexcept { return legendOpen.load(); }
bool MapEnemyMarks() noexcept { return showEnemyMarks.load(); }
void MapCommandLegendButton(const float* rect,float splitX) noexcept {
    AcquireSRWLockExclusive(&viewLock);
    view.legend=rect!=nullptr;view.legendSplit=splitX;
    if(rect)view.legendRow={rect[0],rect[1],rect[2],rect[3]};
    ReleaseSRWLockExclusive(&viewLock);
}
// The wheel over the support bar (its click targets' bounds): its tab's rows a row a notch, inside the ones it holds.
static bool SupportWheel(Game& g,int delta) noexcept {
    static int part=0;
    if(!delta || !g.pointer.placed){part=0;return false;}
    AcquireSRWLockShared(&viewLock);
    const int n=view.supports,top=view.supportTop,rows=view.supportRows,fit=view.supportFit;
    float x0=1e30f,y0=1e30f,x1=-1e30f,y1=-1e30f;
    for(int i=0;i<n;++i) {
        const mapbtn::Rect& q=view.support[i];
        x0=(std::min)(x0,q.x0);y0=(std::min)(y0,q.y0);x1=(std::max)(x1,q.x1);y1=(std::max)(y1,q.y1);
    }
    ReleaseSRWLockShared(&viewLock);
    const float x=g.pointer.x,y=g.pointer.y;
    if(!n || x<x0 || x>=x1 || y<y0 || y>=y1){part=0;return false;}
    part+=delta;
    const int notches=part/WHEEL_DELTA;
    part-=notches*WHEEL_DELTA;
    if(notches){g.supportTop=mapbtn::ColumnWindow(rows,fit,top-notches,-1);g.supportReveal=false;}   // away from the user: up
    return true;
}
static bool PlaceWheel(Game& g,int delta) noexcept {
    static int part=0;   // a fine wheel's part-notches, kept until they make one
    if(!delta || !g.placeOn || !g.place.open || !g.pointer.placed){part=0;return false;}
    // Over the list the HUD drew (its click targets' bounds: the title, the tabs, the rows and the arrows).
    AcquireSRWLockShared(&viewLock);
    const int n=view.places;
    float x0=1e30f,y0=1e30f,x1=-1e30f,y1=-1e30f;
    for(int i=0;i<n;++i) {
        const mapbtn::Rect& q=view.place[i];
        x0=(std::min)(x0,q.x0);y0=(std::min)(y0,q.y0);x1=(std::max)(x1,q.x1);y1=(std::max)(y1,q.y1);
    }
    ReleaseSRWLockShared(&viewLock);
    const float x=g.pointer.x,y=g.pointer.y;
    if(!n || x<x0 || x>=x1 || y<y0 || y>=y1){part=0;return false;}
    part+=delta;
    const int notches=part/WHEEL_DELTA;
    part-=notches*WHEEL_DELTA;
    if(notches) {
        rangeplace::Press k{};k.scroll=-notches*rangeplace::kWheelRows;   // away from the user: up the list
        rangeplace::Step(g.place,k);
    }
    return true;
}
bool MapCommandWheel(int delta) noexcept {
    Game& g=game;
    if(SupportWheel(g,delta) || PlaceWheel(g,delta))return true;
    if(!delta || !g.pointer.placed)return false;
    AcquireSRWLockShared(&viewLock);
    const bool onUi=UiAt(view,g.pointer.x,g.pointer.y).kind!=Game::UiKind::none;   // a panel under it: the map stays as it is
    ReleaseSRWLockShared(&viewLock);
    return onUi;
}
void MapCommandPvpButtons(const float* rects,const int* codes,int n,const PvpStatus* snapshot) noexcept {
    n=rects && codes && snapshot ? (std::max)(0,(std::min)(n,kMapPvpItems)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.pvps=n;view.pvpVisible=snapshot!=nullptr;view.pvpStatus=snapshot ? *snapshot : PvpStatus{};
    for(int i=0;i<n;++i){view.pvp[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.pvpCode[i]=codes[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
int MapPvpPadSelection() noexcept { return pvpPadSelection.load(); }

bool ReadMapEnemyControl(MapEnemyControlReadout* out) noexcept {
    if(!out)return false;
    AcquireSRWLockShared(&lock);
    const bool fresh=stepfresh::Fresh(readoutAt);
    if(fresh)*out=enemyReadout;
    ReleaseSRWLockShared(&lock);return fresh;
}
void MapCommandEnemyButtons(const float* rects,const int* codes,int n,const enemy_control::Snapshot* snapshot) noexcept {
    n=rects && codes && snapshot ? (std::max)(0,(std::min)(n,kMapEnemyItems)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.enemies=n;view.enemyVisible=snapshot!=nullptr;
    view.enemyStatus=snapshot ? *snapshot : enemy_control::Snapshot{};
    for(int i=0;i<n;++i){view.enemy[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.enemyCode[i]=codes[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
void MapCommandLoadoutButtons(const float* rects,const int* codes,int n) noexcept {
    n=rects && codes ? (std::max)(0,(std::min)(n,maploadout::kRowsMost)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.loadouts=n;
    for(int i=0;i<n;++i){view.loadout[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.loadoutCode[i]=codes[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
void MapCommandComposeButtons(const float* rects,const int* codes,int n) noexcept {
    n=rects && codes ? (std::max)(0,(std::min)(n,mapbtn::kComposeItems)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.composes=n;
    for(int i=0;i<n;++i){view.compose[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.composeCode[i]=codes[i];}
    ReleaseSRWLockExclusive(&viewLock);
}

bool MapCommandBoxing() noexcept { return boxingNow.load(); }
bool MapCommandPointerCaptured() noexcept { return pointerCaptured.load(); }

void MapCommandSquadButtons(const float* rects,const ObjRef* identities,int n) noexcept {
    n=rects && identities ? (std::max)(0,(std::min)(n,kUiItems)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.squads=n;
    for(int i=0;i<n;++i){view.squad[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.squadIdentity[i]=identities[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
void MapCommandFormationButtons(const float* rects,const int* entries,int n) noexcept {
    n=rects && entries ? (std::max)(0,(std::min)(n,kMapFormationEntries)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.menus=n;
    for(int i=0;i<n;++i){view.menu[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.menuEntry[i]=entries[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
void MapCommandRosterButtons(const float* rects,const int* codes,int n) noexcept {
    n=rects && codes ? (std::max)(0,(std::min)(n,2*mapcmd::kRosterGroups)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.rosters=n;
    for(int i=0;i<n;++i){view.roster[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.rosterCode[i]=codes[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
void MapCommandCardButtons(const float* rects,const std::uint64_t* of,int n) noexcept {
    n=rects && of ? (std::max)(0,(std::min)(n,kMapCards)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.cards=n;
    for(int i=0;i<n;++i){view.card[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.cardOf[i]=of[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
void MapCommandPayloadButtons(const float* rects,std::uint64_t token,int seat,const int* entries,int n) noexcept {
    n=rects && entries && token && seat>=0 ? (std::max)(0,(std::min)(n,kUiItems)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.payloads=n;view.payloadToken=token;view.payloadSeat=seat;
    for(int i=0;i<n;++i){view.payload[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};view.payloadEntry[i]=entries[i];}
    ReleaseSRWLockExclusive(&viewLock);
}
void MapCommandUiPanels(const float* rects,int n) noexcept {
    n=rects ? (std::max)(0,(std::min)(n,kMapUiPanels)) : 0;
    AcquireSRWLockExclusive(&viewLock);view.panels=n;
    for(int i=0;i<n;++i)view.panel[i]={rects[i*4],rects[i*4+1],rects[i*4+2],rects[i*4+3]};
    ReleaseSRWLockExclusive(&viewLock);
}

void SuspendMapCommands() noexcept {
    // Closing the map ends a hover/press even if reopened at once (frameAt=0: the next frame is a first). Keep the user's selection.
    Game& g=game;
    EnemyControlHoldAbility(g.enemy.snapshot,0);
    npcmark::Assign(g.enemyCandidate,{});g.enemyMenu={};g.enemyPadFire=false;g.enemy={};enemyHoldsPad.store(false);
    npcmark::Assign(g.hover,{});
    g.frameAt=0;g.boxing=g.pressing=g.rpressing=g.rStartOk=false;Arm(g,false,Order::none,-1);g.armedClick=g.rightClick=g.rightLine=false;
    g.button=-1;g.uiLeft=g.uiRight=false;g.uiPress={};g.formationMenu=false;g.dismountMenu=false;
    boxingNow.store(false);pointerCaptured.store(false);
    AcquireSRWLockExclusive(&viewLock);view.at=0;view.buttons=view.squads=view.payloads=view.panels=view.supports=view.menus=view.composes=view.loadouts=view.places=view.placeWindow=view.pvps=view.enemies=0;view.rosters=view.cards=0;view.legend=false;view.pvpVisible=view.enemyVisible=false;ReleaseSRWLockExclusive(&viewLock);
    g.padUi=false;g.place.armed=-1;g.pvpPad={};placeHoldsPad.store(false);armedHoldsPad.store(false);uiHoldsPad.store(false);pvpHoldsPad.store(false);pvpPadSelection.store(-1);
    AcquireSRWLockExclusive(&lock);readoutAt=0;ReleaseSRWLockExclusive(&lock);
}

int MapCommandGuardAt(const float* at) noexcept {
    Game& g=game;
    g.requester=ObjRef::Of(PlayerHuman());g.focus={};
    const void* ids[kCmdUnits];
    Refresh(g,ids);
    if(!g.sel.n)return -1;
    int skipped=0;
    const int given=Dispatch(g,Command{Order::guard,{at[0],at[1],at[2]}},&skipped,{});
    RememberSelection(g);
    Log("MAPCMD GUARD (%.0f,%.0f,%.0f) by the mark key on foot to %d selected: %d of %d units took it",at[0],at[1],at[2],
        g.sel.n,given,g.count);
    return given;
}

NpcCommandResult MapCommandAuthority(const ObjRef& unit,const Command& c,const ObjRef& requester,const ObjRef& focus,
                                     bool queued,MapCommandGive executor,std::uint32_t paceGroup) noexcept {
    const int count=ListUnits(authorityList);
    const Entry* e=nullptr;
    for(int i=0;i<count && !e;++i)if(authorityList[i].id.obj==unit.obj && authorityList[i].id.ctrl==unit.ctrl)e=&authorityList[i];
    const auto give=[&]{return executor ? executor(unit,c,requester,focus) : NpcCommandResult{NpcCommandReason::disabled,0};};
    if(!e) {
        // Not one of this machine's commandable units now: a queued point has no order now to go after (refused, never
        // given at once instead); any other order is the executor's to judge.
        if(queued && mapcmd::PointOrder(c.order))return NpcCommandResult{NpcCommandReason::stale,0};
        if(c.order!=Order::formation)
            for(auto& q:unitQueues)if(q.w.active && mapcmd::SameKey(q.unit.top,Key(unit)))q.w=mapcmd::Waypoints{};
        return give();
    }
    bool stored=false;
    const auto result=Authority(*e,c,requester,queued,&stored,give);
    if(!stored && result.Accepted() && c.order!=Order::formation)Pace(*e,c,queued ? 0 : paceGroup);
    if(stored)Log("MAPCMD queued for %p by a network request: %s (%.0f,%.0f,%.0f)",unit.obj,OrderName(c.order),c.at[0],c.at[1],c.at[2]);
    return result;
}

// Host: this machine's queues out to the clients' maps (command_net.cpp SyncMapCommandWays: what changed, what went).
void ShareQueues() noexcept {
    static MapCommandWays out[kCmdUnits];
    unsigned n=0;
    for(const auto& q:unitQueues)if(q.w.active && q.w.n) {
        if(!mapcmd::PointOrder(q.w.issued.order))continue;   // a HOLD it is on: no point a client draws from
        MapCommandWays& w=out[n++];w.obj=q.unit.top.obj;w.ctrl=q.unit.top.ctrl;w.n=static_cast<unsigned>(q.w.n);
        w.current=q.w.issued;   // the one it is on its way to: the client's line runs unit -> it -> the rest
        for(int i=0;i<q.w.n && i<mapcmd::kWaypointsMost;++i)std::memcpy(w.at[i],q.w.next[i].at,12);
    }
    SyncMapCommandWays(out,n);
}
// Host: this machine's units' own goals and squad numbers out to the clients' maps (command_net.cpp SyncMapCommandGoals), every kGoalShareMs.
constexpr ULONGLONG kGoalShareMs=500;
void ShareGoals() noexcept {
    static ULONGLONG at=0;
    if(!InSession()){at=0;return;}
    const ULONGLONG ms=GetTickCount64();
    if(at && ms-at<kGoalShareMs)return;
    at=ms;
    static MapCommandGoal out[kCmdUnits];
    const int count=ListUnits(authorityList);
    unsigned n=0;
    for(int i=0;i<count;++i) {
        const Entry& e=authorityList[i];
        if((!e.u.goal && !e.u.squadNumber) || !IsOnlineAuthority(e.u.v))continue;
        MapCommandGoal& o=out[n++];o.obj=e.id.obj;o.ctrl=e.id.ctrl;o.kind=e.u.goal;o.drives=e.u.goalDrives;std::memcpy(o.at,e.u.goalAt,12);
        o.number=e.u.squadNumber;
    }
    SyncMapCommandGoals(out,n);
}
void MapCommandQueueTick() noexcept {
    static ULONGLONG frame=~0ull;   // once a game frame (every soldier's pre-update and every vehicle's input call it)
    const ULONGLONG f=GameFrame();
    if(f==frame)return;
    frame=f;
    ShareGoals();
    bool any=false,marching=false;
    for(const auto& q:unitQueues)any=any || q.w.active;
    for(const auto& p:paced)marching=marching || p.m.active;
    if(!any && !marching){ShareQueues();return;}   // none left: any still on the clients' maps cleared
    const int count=ListUnits(authorityList);
    PaceTick(authorityList,count);
    for(auto& q:unitQueues) {
        if(!q.w.active)continue;
        bool alive=false;
        const int k=Resolve(q.unit,authorityList,count,&alive);
        if(k<0) {   // out of the list a while (between drivers, its soldiers out of the update): kept while any of it lives
            if(!alive){Log("MAPCMD queue of %p dropped: nothing of the unit lives",q.unit.top.obj);q.w=mapcmd::Waypoints{};}
            continue;
        }
        Entry& e=authorityList[k];
        if(!IsOnlineAuthority(e.u.v)){Log("MAPCMD queue of %p dropped: another machine's unit now",q.unit.top.obj);q.w=mapcmd::Waypoints{};continue;}
        Refresh(q.unit,e);
        Command next{};
        const mapcmd::QueueStep step=mapcmd::Advance(q.w,e.u.now,e.u.pos,Reach(e),&next);
        if(step==mapcmd::QueueStep::dropped)Log("MAPCMD queue of %p dropped: its order changed",q.unit.top.obj);
        if(step!=mapcmd::QueueStep::give)continue;
        const auto result=GiveUnit(e,next,q.requester,ObjRef{},authorityList,count,nullptr);
        Unpace(e.id);   // the next point of its queue: no march's
        if(result.Accepted())e.u.now=next;
        else q.w=mapcmd::Waypoints{};
        Log("MAPCMD queue of %p: %s (%.0f,%.0f,%.0f)%s, %d more",q.unit.top.obj,OrderName(next.order),next.at[0],next.at[1],next.at[2],
            result.Accepted() ? "" : " refused, queue dropped",q.w.n);
    }
    ShareQueues();
}

bool PlayerMapCommands(MapCommandReadout* out) noexcept {
    AcquireSRWLockShared(&lock);
    const bool fresh=stepfresh::Fresh(readoutAt);
    if(fresh)*out=readout;
    ReleaseSRWLockShared(&lock);
    return fresh;
}
}  // namespace crew
static_assert(crew::kPvpModeToggle==crew::pvpmenu::kMode && crew::kPvpPreset==crew::pvpmenu::kPreset &&
              crew::kPvpFaction0==crew::pvpmenu::kFaction0 && crew::kPvpFold==crew::pvpmenu::kItems,
              "the M map's PvP rows are map_pvp_input.h's");
