// 整备 (docs/plans/plan-2026-11-24-ui-rewrite.md, docs/re/armory-re.md): the full-screen loadout screen over the offline HQ
// (ui::HUiHQMain) and the online room (ui::HUiRoom). armory_logic.h is its state machine, armory_skin.h its look,
// armory_draw.cpp its painter, armory_presets.h its presets; this is the game side:
//  - both screens' Draw (vtable slot 2, stock HUiBase::Draw 0x7FA970) chained: after the screen's own draw, while the
//    screen is open on that screen object, the frame's View (built on the UI thread) painted over the whole viewport;
//  - room_ui.cpp's frame (the UI thread) drives it: it keeps it open on both screens, calls Frame each
//    frame before the screen's own update and takes the screen's input away (ctx+8 null) while Frame says so;
//  - its own input: the keyboard, the mouse (pointer in design units through the drawn viewport, buttons, the wheel and
//    typed characters by a window subclass) and the first XInput pad.
#pragma once
#include "room_menu.h"
#include "room_preview.h"

namespace crew::armoryui {

// At load (room_ui.cpp InstallRoomUi): checks the draw contract and chains both Draw slots. False
// (logged REFUSED): the screen cannot be drawn, room_ui never opens it.
bool Install() noexcept;
bool Installed() noexcept;   // and the device can draw it
bool InstallSlotDraw(int (*page)() noexcept) noexcept;

// --- The UI thread (room_ui.cpp Frame) ---
// Opened on screen object `self` over a copy of `units` (room_ui's menu, loaded from the ini just now through `read`;
// the 支援编成 / 载具 pages edit the copy and save their own lines, src/support_edit_logic.h). `read` reloads them after a
// preset switch; `previewOn`: the 3D preview's hooks are in (room_preview.h InstallPreviewHooks). The keys held now
// count as already down (the key that opened it does nothing inside). `tab` >= 0: opened at that page (armory.cpp
// kPages, armory_tabs.h), else at the last one. `waitInput` (asked by the world map's title bar while
// its select is still closing over the screen: armory_logic.h Arrival): drawn at once, interactive from the first frame
// the screen has its input.
// `overMap`: that select is still drawn over the screen (PaintOverSelect), else the screen itself is still coming up.
enum class Where : unsigned char { hq, room, lobby };   // lobby: the loadout pages alone (no room, no mission yet)
void Open(unsigned char* self,Where where,const roommenu::Menu* units,roommenu::IniRead read,void* readContext,bool previewOn,
          int tab=-1,bool waitInput=false,bool overMap=false) noexcept;
// 整备 is the picture of the HQ / of the room (room_ui.cpp, at load and each frame): that screen's stock layout is not
// drawn, 整备 stays open under the game's dialogs and sub-screens, Esc / B opens its system menu instead of closing it.
void SetHome(bool hq,bool room) noexcept;
bool Home(bool room) noexcept;
// When (GetTickCount64) the HQ's or the room's screen last ran, and which; 0: not yet. Any thread (feedback.cpp).
unsigned long long ScreenSeen(bool* room) noexcept;
bool IsOpen() noexcept;
// One frame. `hasInput`: the screen would read input this frame (nothing of the game's over it); `toggleDown`: the
// system menu's key or pad combination is held. Closed when the screen lost its input (a game
// dialog, a sub-screen; not while Home: it waits under it) or by its own keys. Returns true while the screen's input must be taken away: open, or one of
// its keys still held after it closed (the room / HQ would read the key that closed it).
bool Frame(unsigned char* self,bool hasInput,bool toggleDown) noexcept;
// What the 3D viewport of the page open now shows, where and from which camera (room_preview.h ShowPreview /
// SetViewPlacement); false: nothing (closed, another page, no model for the row, the preview's hooks not in, a popup
// over the weapons page). `*own` true: the player's own model (the weapons page; `*spec` unused, no override shown).
// `*squad`: the soldiers side by side (支援编成, the cursor's squad tab: room_preview.h ShowSquad), count 0 for one
// model; with a squad `*spec` is its first soldier (the game's index-0 view, the leftmost column).
bool PreviewWanted(roompreview::PreviewSpec* spec,roompreview::ViewRect* rect,roompreview::ViewCamera* camera,
                   bool* own,roompreview::SquadSpec* squad) noexcept;
// The world map asked (the HQ's 任务 tab chosen, or the 任务 page's world map row): true once per request; room_ui
// presses the screen's own mission select button (closed already).
bool TakeMapRequest() noexcept;
// A button of the screen's own layout to press (the system menu, 准备, the room's settings / pack / exit): once per
// request, when the key that asked is up. ButtonRefused: it could not be pressed (said on 整备).
const wchar_t* TakeButtonRequest() noexcept;
void ButtonRefused(const wchar_t* name) noexcept;
// The member (his id) whose own menu of the game's to open (room_native.h OpenNativeMember), as TakeButtonRequest;
// MemberRefused: it did not open.
const char* TakeMemberRequest() noexcept;
void MemberRefused() noexcept;
// The page open last (armory_tabs.h; -1 none yet), and whether 整备 is open, held for the select, or waits for a press.
int LastTab() noexcept;
bool Busy() noexcept;
// room_ui after it tried the press (true: pressed): 整备, still drawn since it closed for the map, keeps drawn while the
// select comes (no frame of the screen's own menu between them) or, not pressed, stops.
void MapPressed(bool pressed) noexcept;
// Render thread, the select's Draw (worldmap.cpp): it drew / is in place (its windows still). In place, 整备 held for
// the map is no longer drawn.
void MapDrawn() noexcept;
void MapShown() noexcept;
// Render thread, the select's Draw (worldmap.cpp): 整备 waits for its screen's input under that select (Open waitInput).
// WaitingOverSelect: so; PaintOverSelect: painted over what the select drew, on an opaque base (its 3D view's hole shows
// nothing of the select's windows), true when painted.
bool WaitingOverSelect() noexcept;
bool PaintOverSelect(unsigned char* ctx) noexcept;
// The world map (worldmap.cpp, B / Esc): 出击准备 asked back; the select is closed the stock way and
// the next frame its screen (the HQ / the room) has its input, room_ui opens 整备 at `tab` (armory_tabs.h: a drawer, or
// kMission: the page open last; TakeOpenAsk: once, -1 none).
void AskOpen(int tab) noexcept;
int TakeOpenAsk() noexcept;
// Closed at once, nothing committed (a mission starting, the screen forgotten, the plugin turned off).
void Forget() noexcept;

// --- Any thread: the screen object's destructor ran (room_ui.cpp's destructor hooks): never drawn on it again ---
void ScreenGone(unsigned char* self) noexcept;

}  // namespace crew::armoryui
