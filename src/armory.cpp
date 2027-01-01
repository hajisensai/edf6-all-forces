// 整备: armory.h. EDF.dll TimeDateStamp 0x678CCB46 RVAs; the RE is docs/re/armory-re.md.
//  - ui::HUiHQMain's vtable 0x1804DD8 and ui::HUiRoom's 0x180AC40: slot 2 (Draw) at +0x10 of each, both the stock
//    HUiBase::Draw 0x7FA970 (read and chained, never assumed: another plugin may be there first); the draw context's
//    ID3D11DeviceContext* at +8 and its viewport {x, y, w, h} at +0x398 (docs/re/worldmap-select-re.md §2, the same
//    contract worldmap.cpp checks, kViewportSig / kDeviceSig).
//  - The UI thread builds the frame's View (armory_logic.h Build) and publishes it under viewLock; the render thread
//    paints the published copy in place of the screen's own layout draw (only its first step, the +0x15C -> +0x15D flag
//    copy at 0x7FA9A0, kept), when the screen object drawing is the one it was opened on: the hub leaves a hole for the
//    3D preview, and the stock HQ / room menu drawn under it showed through (2026-11-29). A frame it paints nothing in
//    (no view, no device) draws stock.
#include "armory.h"
#include "feedback.h"
#include "armory_draw.h"
#include "armory_edit.h"
#include "armory_look.h"
#include "disc_ui.h"
#include "armory_keys.h"
#include "armory_logic.h"
#include "armory_nav.h"
#include "base_view_logic.h"
#include "armory_presets.h"
#include "armory_tabs.h"
#include "host_settings.h"
#include "hud.h"
#include "ini_text.h"
#include "loadout_file.h"
#include "loadout_store.h"
#include "menu_pad.h"
#include "online_authority.h"
#include "outfit41.h"
#include "player_slots.h"
#include "preset_share_room.h"
#include "room_dialog_logic.h"
#include "room_native.h"
#include "room_preview.h"
#include "room_pvp.h"
#include "room_share.h"
#include "room_sync.h"
#include "room_ui_logic.h"
#include "room_view_logic.h"
#include "room_workspace_logic.h"
#include "mod_room.h"
#include "support_call.h"
#include "support_config.h"
#include "support_edit_logic.h"
#include "support_points_logic.h"
#include "weapon_equip.h"
#include "vehicle_request_selection.h"
#include "weapon_page_logic.h"
#include "squad_view_logic.h"
#include "hardpoint_view_logic.h"
#include "look_view_logic.h"
#include "weapon_view_logic.h"
#include "worldmap.h"
#include "worldmap_logic.h"
#include "mission_list_logic.h"
#include "edf/input_source.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "infantryscope.h"
#include "hudtext.h"
#include "map.h"
#include "memory.h"
#include "ui_fit.h"
#include "ime_window.h"
#include "ui_gpu.h"
#include "stores.h"
#include "ui_text.h"
#include "ui_chrome.h"
#include <Windows.h>
#include <Xinput.h>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <string>
#include <vector>
#include "i18n.h"

namespace crew::armoryui {
namespace {
namespace ar=crew::armory;
namespace rm=crew::roommenu;
namespace sp=crew::supportpages;
using hudtext::Tx;

// --- The draw contract (docs/re/armory-re.md §1) ---
constexpr unsigned kHqDrawSlot=0x1804DE8,kRoomDrawSlot=0x180AC50,kLobbyDrawSlot=0x1809B98,kStockDraw=0x7FA970;
constexpr unsigned kStatusDrawSlot=0x1801178;   // HUiHQCurrentStatus (vtable 0x1801168): the stock soldier panel
constexpr std::size_t kDrawDevice=0x8,kDrawViewport=0x398;
const unsigned char kDrawSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x56,0x48,0x8D};
const unsigned char kViewportSig[]={0x0F,0x11,0x81,0x98,0x03,0x00,0x00};   // 0x113E90B: movups [rcx+398h],xmm0
const unsigned char kDeviceSig[]={0x48,0x8B,0x49,0x08};                     // 0x113E928: mov rcx,[rcx+8]
struct Sig { unsigned rva; const unsigned char* bytes; std::size_t size; };
// 0x7FA9A0: movzx eax,byte [rcx+15Ch]; mov rbx,rdx; mov [rcx+15Dh],al: the stock draw's first step copies the shown flag
// to the drawn one (its update reads it, 0x7FB13D); the one step of it kept when 整备 leaves the screen's own draw out
// (DrawOver; the same contract as ui_chrome.cpp's frame, docs/re/worldmap-select-re.md §11.3).
const unsigned char kDrawnSig[]={0x0F,0xB6,0x81,0x5C,0x01,0x00,0x00,0x48,0x8B,0xDA,0x88,0x81,0x5D,0x01,0x00,0x00};
constexpr std::size_t kShown=0x15C,kShownDrawn=0x15D;
const Sig kSigs[]={{kStockDraw,kDrawSig,sizeof(kDrawSig)},{0x113E90B,kViewportSig,sizeof(kViewportSig)},
                   {0x113E928,kDeviceSig,sizeof(kDeviceSig)},{0x7FA9A0,kDrawnSig,sizeof(kDrawnSig)}};

using DrawFn=std::uint64_t(__fastcall*)(unsigned char*,unsigned char*);
DrawFn nextHqDraw=nullptr,nextRoomDraw=nullptr,nextLobbyDraw=nullptr;
bool installed=false;

// --- What the render thread paints (published by the UI thread) ---
std::mutex viewLock;
std::unique_ptr<ar::View> published;         // under viewLock; heap from first Publish (plugin_image_size_guard)
std::atomic<unsigned char*> drawOn{nullptr}; // the screen object it is open on (nullptr: closed)
// 整备 closed for the world map, still drawn (armory_logic.h Handoff): `holding` for the render thread; `mapDrawn`:
// the select drew since the UI thread last looked, `mapShown`: it is in place (worldmap.cpp's Draw, MapDrawn / MapShown).
std::atomic<bool> holding{false},mapDrawn{false},mapShown{false};
// Opened from the world map's title bar, waiting for its screen's input under the closing select (armory_logic.h
// Arrival): the select's draw paints it over itself (PaintOverSelect).
std::atomic<bool> overSelect{false};
// 整备 is the HQ's / the room's own picture (armory.h SetHome): that stock layout is not drawn at all, open or not.
std::atomic<bool> homeOn[2]{};   // [0] the HQ, [1] the room
std::atomic<unsigned char*> gone{nullptr};   // a destructor ran on this object since the UI thread last looked

// The render thread's: the renderer, its labels, the viewport last drawn into (for the pointer).
std::mutex gpuLock;
uigpu::Renderer* renderer=nullptr;
uitext::Labels* labels=nullptr;
std::atomic<int> gpuBroken{0};
unsigned drawFrame=0;
struct Geometry { float vp[4]{}; float targetW=0.f,targetH=0.f; };
SRWLOCK geometryLock=SRWLOCK_INIT;
Geometry geometry;

// --- Input (the UI thread; the wheel and the typed characters from the window procedure) ---
std::atomic<bool> wantText{false};   // open: the wheel and WM_CHAR are ours
std::atomic<int> wheel{0};
int wheelRemainder=0;   // UI thread: high-resolution wheels send fractions of WHEEL_DELTA
menupad::Stick moveStick;
ime::TextInput textInput;   // the open text box: its characters, the input method
HWND subclassed=nullptr;
WNDPROC prevProc=nullptr;
bool unicodeProc=true;
LRESULT CALLBACK WindowProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    LRESULT answer=0;
    if(textInput.Message(w,msg,wp,lp,&answer))return answer;
    if(wantText.load(std::memory_order_relaxed) && !edf::InputHeld()) {
        if(msg==WM_MOUSEWHEEL){wheel.fetch_add(GET_WHEEL_DELTA_WPARAM(wp),std::memory_order_relaxed);return 0;}
        if(msg==WM_CHAR && wp>=0x20 && wp!=0x7F) {
            textInput.Put(static_cast<wchar_t>(wp));
            return 0;
        }
    }
    return unicodeProc ? CallWindowProcW(prevProc,w,msg,wp,lp) : CallWindowProcA(prevProc,w,msg,wp,lp);
}
void Subclass() noexcept {
    if(subclassed)return;
    const HWND w=edf::ForegroundWindow();
    DWORD pid=0;
    if(!w || !GetWindowThreadProcessId(w,&pid) || pid!=GetCurrentProcessId())return;
    unicodeProc=IsWindowUnicode(w)!=FALSE;
    prevProc=reinterpret_cast<WNDPROC>(unicodeProc ? GetWindowLongPtrW(w,GWLP_WNDPROC) : GetWindowLongPtrA(w,GWLP_WNDPROC));
    if(!prevProc)return;
    const LONG_PTR was=unicodeProc ? SetWindowLongPtrW(w,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&WindowProc))
                                   : SetWindowLongPtrA(w,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&WindowProc));
    if(!was){Log("ARMORY the window's procedure could not be subclassed (%lu): no wheel, no typed names (the pad's suggestions only)",GetLastError());return;}
    prevProc=reinterpret_cast<WNDPROC>(was);
    subclassed=w;
    Log("ARMORY window %p subclassed for the wheel and typed names",static_cast<void*>(w));
}

bool InFront() noexcept {
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId();
}
bool Down(int vk) noexcept { return (edf::AsyncKey(vk)&0x8000)!=0; }

using XInputGetStateFn=DWORD(WINAPI*)(DWORD,XINPUT_STATE*);
XInputGetStateFn xinputGet=nullptr;
bool xinputTried=false;
DWORD padIndex=0;
ULONGLONG padSearchAt=0;
bool PadState(XINPUT_STATE* s) noexcept {
    if(!xinputTried) {
        xinputTried=true;
        HMODULE m=LoadLibraryW(L"xinput1_4.dll");
        if(!m)m=LoadLibraryW(L"xinput9_1_0.dll");
        if(m)xinputGet=reinterpret_cast<XInputGetStateFn>(GetProcAddress(m,"XInputGetState"));
    }
    const auto get=edf::PadSource() ? reinterpret_cast<XInputGetStateFn>(edf::PadSource()) : xinputGet;
    if(!get)return false;
    if(get(padIndex,s)==ERROR_SUCCESS)return true;
    const ULONGLONG now=GetTickCount64();
    if(now-padSearchAt<2000)return false;
    padSearchAt=now;
    for(DWORD i=0;i<XUSER_MAX_COUNT;++i)if(get(i,s)==ERROR_SUCCESS){padIndex=i;return true;}
    return false;
}

void ReadPointer(ar::Input& in) noexcept {
    const HWND w=edf::ForegroundWindow();
    POINT p{};
    RECT client{};
    if(!w || !GetCursorPos(&p) || !ScreenToClient(w,&p) || !GetClientRect(w,&client))return;
    AcquireSRWLockShared(&geometryLock);
    const Geometry g=geometry;
    ReleaseSRWLockShared(&geometryLock);
    const ::worldmap::Screen screen{ar::skin::kWidth,ar::skin::kHeight};
    const ::worldmap::Pixel at=::worldmap::ClientToDesign(static_cast<float>(p.x),static_cast<float>(p.y),
        static_cast<float>(client.right),static_cast<float>(client.bottom),g.targetW,g.targetH,g.vp,screen);
    in.pointer=at.x>=0.f && at.y>=0.f && at.x<screen.w && at.y<screen.h;
    // the page keeps 16:9 in the viewport (ui_fit.h Fit)
    const uifit::Pt page=uifit::FromStretched(at.x,at.y,g.vp[3]>0.f ? g.vp[2]/g.vp[3] : 0.f);
    in.x=page.x;in.y=page.y;
}

ar::skin::Rect textBox{};   // UI thread: the box typed into (the focus is on it), from Frame
// It in the window's client area: where the input method's own window goes.
POINT TextBoxAt() noexcept {
    const ar::skin::Rect r=textBox;
    RECT client{};
    AcquireSRWLockShared(&geometryLock);
    const Geometry g=geometry;
    ReleaseSRWLockShared(&geometryLock);
    if(!subclassed || !GetClientRect(subclassed,&client) || !(g.targetW>0.f) || !(g.targetH>0.f))return POINT{};
    const uifit::Map m=uifit::Fit(g.vp[2],g.vp[3]);
    return POINT{static_cast<LONG>((g.vp[0]+m.ox+r.x0*m.sx)*static_cast<float>(client.right)/g.targetW),
                 static_cast<LONG>((g.vp[1]+m.oy+r.y1*m.sy)*static_cast<float>(client.bottom)/g.targetH)};
}

// A stick axis past the pad's right dead zone, -1..1 (0 inside it).
float StickAxis(SHORT v) noexcept {
    constexpr float kStickDead=XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE,kFull=32767.f;
    const float a=static_cast<float>(v);
    if(a>kStickDead)return a>=kFull ? 1.f : (a-kStickDead)/(kFull-kStickDead);
    if(a<-kStickDead)return a<=-kFull ? -1.f : (a+kStickDead)/(kFull-kStickDead);
    return 0.f;
}
// Seconds since the last call (the frame's dt), 0 the first time; at most 0.1.
float FrameSeconds() noexcept {
    static LARGE_INTEGER last{},freq{};
    LARGE_INTEGER now{};
    if(!freq.QuadPart && !QueryPerformanceFrequency(&freq))return 0.f;
    QueryPerformanceCounter(&now);
    const float s=last.QuadPart ? static_cast<float>(now.QuadPart-last.QuadPart)/static_cast<float>(freq.QuadPart) : 0.f;
    last=now;
    return s<0.f ? 0.f : s>0.1f ? 0.1f : s;
}

// The frame's input: nothing while the game is not in front or the mission's map holds the keys.
bool padLast=false;   // the device used last: the key bar names its buttons
ar::Input ReadInput(bool toggleDown,bool typing) noexcept {
    ar::Input in;
    in.pad=padLast;
    in.held[ar::kToggle]=toggleDown;
    in.ntyped=textInput.Take(in.typed,typing);
    const int delta=wheel.exchange(0,std::memory_order_relaxed);
    if(!InFront() || MapHoldsKeys()){
        wheelRemainder=0;moveStick={};textInput.Open(subclassed,false);textInput.Drop();in.ntyped=0;
        return in;
    }
    // KeepArmory (room_ui.cpp) can run while the window is in the background. Bind when it first has focus.
    if(!subclassed)Subclass();
    textInput.Open(subclassed,typing && wantText.load(),TextBoxAt());
    wheelRemainder+=delta;
    in.wheel=wheelRemainder/WHEEL_DELTA;
    wheelRemainder%=WHEEL_DELTA;
    bool* h=in.held;
    ar::keys::Keyboard(Down,typing,&in);
    if(textInput.Holds(typing,ar::keys::KeyboardDown(in)))ar::keys::Masked(&in);
    for(int k=0;k<ar::kKeyCount;++k)if(h[k] && k!=ar::kToggle)padLast=false;
    XINPUT_STATE pad{};
    if(PadState(&pad)) {
        const WORD b=pad.Gamepad.wButtons;
        const unsigned dpad=menupad::Direction(b);
        const unsigned move=moveStick.Read(pad.Gamepad.sThumbLX,pad.Gamepad.sThumbLY);
        const unsigned dir=dpad ? dpad : move;
        using PadDir=ar::keys::PadDir;
        const bool lt=pad.Gamepad.bLeftTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD,rt=pad.Gamepad.bRightTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD;
        ar::keys::Pad(b,dir==menupad::kUp ? PadDir::up : dir==menupad::kDown ? PadDir::down : dir==menupad::kLeft ? PadDir::left :
                        dir==menupad::kRight ? PadDir::right : PadDir::none,lt,rt,&in);
        in.lookX=StickAxis(pad.Gamepad.sThumbRX);in.lookY=StickAxis(pad.Gamepad.sThumbRY);
        if(b || move || in.lookX!=0.f || in.lookY!=0.f || lt || rt)padLast=true;
    }else moveStick={};
    ReadPointer(in);
    static float lastX=0,lastY=0;
    if(in.pointer && (std::fabs(in.x-lastX)>1.f || std::fabs(in.y-lastY)>1.f)){lastX=in.x;lastY=in.y;padLast=false;}
    in.pad=padLast;
    return in;
}
bool AnyHeld(const ar::Input& in) noexcept {
    for(int k=0;k<ar::kKeyCount;++k)if(k!=ar::kMouseLeft && k!=ar::kMouseRight && in.held[k])return true;
    return false;
}

// --- The pages (placeholders: read-only views of what each tab will edit) ---
void Utf16(const std::string& s,wchar_t* out,std::size_t cap) noexcept {
    out[0]=0;
    if(s.empty())return;
    const int n=MultiByteToWideChar(CP_UTF8,0,s.data(),static_cast<int>(s.size()),out,static_cast<int>(cap)-1);
    out[n>0 ? n : 0]=0;
}
// Something was written this frame (a weapon equipped, the class, a support batch): the frame's end captures what is in
// force for the undo stack (src/armory_edit.h; Frame's Observe).
bool written=false;

// The shared armory edits one local player at a time. The online room always publishes player 0.
int editingPlayer=0;
class WeaponsGame final : public ar::wpage::Game {
public:
    bool built=false;   // the catalog built from the table loaded now (Open)
    bool Ready() const noexcept override { return built && wequip::Ready() && wequip::RowCount()>=0; }
    int CurrentClass() const noexcept override { return wequip::CurrentClass(editingPlayer); }
    int Classes() const noexcept override { return wequip::ClassCount(); }
    bool Read(int cls,wlist::Loadout* out) noexcept override {
        try { return wequip::ReadLoadout(editingPlayer,cls,out); } catch(...) { return false; }
    }
    wlist::Verdict Equip(int cls,int slot,int row) noexcept override {
        const wequip::EquipResult r=wequip::Equip(editingPlayer,cls,slot,row);
        if(r.written)written=true;
        if(r.written && wequip::CurrentClass(editingPlayer)==cls)roompreview::ShowPlayerWeapon(cls,slot,row);
        return r.verdict;
    }
    void Preview(int cls,int slot,int row) noexcept override { roompreview::ShowPlayerWeapon(cls,slot,row); }
    // The stock class select entry is gone (room_ui.cpp HideStockEntries): the player's class is chosen here.
    bool UseClass(int cls) noexcept override {
        const int was=wequip::CurrentClass(editingPlayer);
        const bool ok=wequip::SetClass(editingPlayer,cls);
        Log("ARMORY the player's class %d -> %d from the weapons page: %s",was,cls,ok ? "written" : "not written");
        if(ok) {   // the 4.1 outfit follows the class (outfit41 recolours / publishes); the HQ model is rebuilt
            written=true;
            Outfit41Changed(editingPlayer);
            roompreview::RefreshPlayer();
        }
        return ok;
    }
    void SaveFavourites(const std::set<std::wstring>& ids) noexcept override {
        try {
            if(!SaveIniFlag("WeaponFavourites",wlist::SerializeFavourites(ids).c_str()))
                Log("ARMORY the weapon favourites could not be written to the ini");
        } catch(...) {}
    }
    bool ReadSpec(int row,wlist::WeaponSpec* out) noexcept override {
        try { return wequip::ReadSpec(row,out); } catch(...) { return false; }
    }
};

// The look: the player's outfit and its two colours, written where the stock outfit popup / colour screen write them
// (armory_look.cpp); the 4.1 outfit through outfit41. The room learns them as the stock screens' changes are learnt
// (MissionSync); the HQ model is rebuilt from GameStatus.
class LookGame final : public ar::look::Game {
public:
    static_assert(static_cast<int>(disc::Item::None)==0 && static_cast<int>(disc::Item::CD)==1 &&
                  static_cast<int>(disc::Item::Badge)==2);
    int Accessory() const noexcept override { return editingPlayer==0 ? static_cast<int>(disc::Equipped()) : -1; }
    bool Listening() const noexcept override { return disc::Listening(); }
    void Equip(int item) noexcept override {
        if(editingPlayer==0 && item>=0 && item<=2)disc::Equip(static_cast<disc::Item>(item));
    }
    void Listen(bool on) noexcept override { if(editingPlayer==0)disc::Listen(on); }
    ar::look::Sources* DiscSources() noexcept override { return editingPlayer==0 ? &discSources : nullptr; }
    disc::LookSources discSources;
    bool Ready() const noexcept override { return armorylook::Ready() && wequip::Ready(); }
    int CurrentClass() const noexcept override { return wequip::CurrentClass(editingPlayer); }
    int Classes() const noexcept override { return wequip::ClassCount(); }
    int Outfit() const noexcept override { return armorylook::Outfit(editingPlayer); }
    int WornOutfit() const noexcept override { return armorylook::WornOutfit(editingPlayer); }
    bool Unlocked() const noexcept override { return armorylook::Unlocked()==1; }
    bool Edf41Offered(int cls) const noexcept override { return Outfit41Offered(editingPlayer,cls); }
    bool Edf41Chosen() const noexcept override { return Outfit41Chosen(editingPlayer); }
    bool PickOutfit(const ar::look::Option& o) noexcept override {
        bool ok=false;
        if(o.edf41)ok=Outfit41Choose(editingPlayer);
        else {
            Outfit41Leave(editingPlayer);
            ok=armorylook::WriteOutfit(editingPlayer,o.outfit);
            if(ok)Outfit41Changed(editingPlayer);
        }
        if(ok){written=true;roompreview::RefreshPlayer();}
        Log("ARMORY the player's outfit -> %s%d from the look page: %s",o.edf41 ? "EDF4.1 / " : "",o.outfit,
            ok ? "written" : "not written");
        return ok;
    }
    bool ReadColours(int cls,int outfit,ar::look::Palette* out) noexcept override {
        return armorylook::ReadColours(editingPlayer,cls,outfit,out);
    }
    bool PickColour(int cls,int outfit,int ch,int idx) noexcept override {
        const bool ok=armorylook::WriteColour(editingPlayer,cls,outfit,ch,idx);
        if(ok) {
            written=true;
            Outfit41Changed(editingPlayer);
            roompreview::RefreshPlayer();
        }
        Log("ARMORY the player's colour (class %d outfit %d ch %d) -> %d from the look page: %s",cls,outfit,ch,idx,
            ok ? "written" : "not written");
        return ok;
    }
    bool ReadArmor(int cls,ar::look::Armor* out) const noexcept override { return armorylook::ReadArmor(editingPlayer,cls,out); }
    bool PickArmor(int cls,int points,bool fixed) noexcept override {
        const bool ok=armorylook::WriteArmor(editingPlayer,cls,points,fixed);
        if(ok)written=true;
        Log("ARMORY the player's armor (class %d) -> %d pickups%s from the look page: %s",cls,points,fixed ? "" : " (all, follows)",
            ok ? "written" : "not written");
        return ok;
    }
};

// --- The UI thread's state ---
sp::Model support;            // the 支援编成 / 载具 pages' working copy (big: static)
sp::SquadEdit squadEdit;
sp::VehicleEdit vehicleEdit;
WeaponsGame weaponsGame;
wlist::Catalog weaponCatalog;
ar::wpage::Texts weaponTexts;
ar::wpage::WeaponsPage weaponsPage;
ar::wview::Words weaponViewWords;
ar::wview::WeaponView weaponView;   // the weapons drawer (Weapons.dc.html) over weaponsPage
sp::squadview::SquadView squadView;   // the squad drawer (Squad.dc.html) over squadEdit
sp::hardpointview::HardpointView hardpointView;   // the vehicle / mech drawer (Vehicle.dc.html) over vehicleEdit
LookGame lookGame;
ar::look::Texts lookTexts;
ar::look::LookEdit lookEdit;
ar::lookview::LookView lookView;     // the look drawer over lookEdit
ar::roomws::RoomWorkspaceView roomWsView;
ar::roomws::Data roomWsData;
const wchar_t* buttonAsked=nullptr;   // a button of the screen's own layout to press (TakeButtonRequest)
char memberAsked[ar::roomview::kIdMost]{};   // a member whose own menu of the game's to open (TakeMemberRequest)
bool readyWanted=false;   // Button_Mission asked: the state it is to reach (the button only toggles)
bool pressing=false;                  // ...taken: room_ui presses it this frame
// The workspaces (armory_nav.h Kind) in the order of armory_tabs.h's pages.
static_assert(ar::nav::kKinds==6 && ar::nav::kBase==ar::tabs::kBase && ar::nav::kWeapons==ar::tabs::kPlayer && ar::nav::kSquads==ar::tabs::kSquad &&
              ar::nav::kVehicles==ar::tabs::kVehicle && ar::nav::kLook==ar::tabs::kLook && ar::nav::kRoom==ar::tabs::kRoom,
              "a page's index is its drawer");

// The hub's class buttons: the weapons page's classes, written through weapon_equip at once (WeaponsGame::UseClass).
class HubClasses final : public ar::nav::Classes {
public:
    int Count() const noexcept override { return weaponsPage.Subs(); }
    int Current() const noexcept override { return wequip::CurrentClass(editingPlayer); }
    const wchar_t* Name(int cls) const noexcept override { return weaponsPage.SubName(cls); }
    bool Use(int cls) noexcept override { return weaponsGame.UseClass(cls); }
};
HubClasses hubClasses;

ar::nav::HubState hub;
ar::State& state=hub.screen;
ar::nav::Hub hubDef;
ar::baseview::BaseView baseView;
ar::nav::HubWords hubWords;
ar::roomview::Words roomWords;
ar::roomview::Panel roomPanel;   // the room's member column, start conditions and host's rules (FillRoom)
ar::Presets presets;
ar::Words words;
std::unique_ptr<ar::View> building;          // heap from first Publish (plugin_image_size_guard)
unsigned char* openOn=nullptr;
bool latched=false;           // closed with one of its keys still held: the screen's input stays taken until they are up
rm::IniRead iniRead=nullptr;  // room_ui's ini reader (a preset switch reloads the support pages through it)
void* iniContext=nullptr;
std::atomic<unsigned long long> screenSeen{0};   // ScreenSeen
bool openRoomNow=false;       // the screen it is open on is the room (the status strip's room lines)
// The status strip under the hint bar (ar::StatusLines; the old room menu's status lines, room_ui_logic.h
// ComposeStatus): the last save's result while open, the generator, the PvP start held, the host's settings and the
// room's sync. The generator's state is read from its status file: polled at most every kGenPollMs.
wchar_t saveNote[ar::kTextMost]{};
bool saveWarn=false;
constexpr ULONGLONG kGenPollMs=500;
ULONGLONG genPolled=0;
GenerateStatus genNow{};
// A drawer's kept edits the game took the screen away from (a dialog, a transition, the screen ending) and that could
// not be written then (CommitEdits): why, said at the next open. The edits stay on the page (never thrown away).
wchar_t editsUnwritten[ar::kTextMost]{};
wchar_t noteNext[ar::kTextMost]{};   // said at the next open (the mission select it closed for did not open)
// src/armory_edit.h: what is in force as last seen and the undo stack, across opens.
ar::edit::Session sessions[wequip::kPlayers];
ar::edit::Session& History() noexcept { return sessions[editingPlayer]; }

// The pages' saver: the lines written as one batch through the loadout store (all or none), the variants then generated
// (the same path as a preset switch, armory_presets.cpp Switch).
bool SaveSupport(void*,const crew::roomui::SaveItem* items,int n,wchar_t* why,std::size_t cap) noexcept {
    if(n<=0)return true;
    const std::unique_ptr<LoadoutSave[]> lines(new(std::nothrow) LoadoutSave[n]);
    if(!lines){if(why && cap)wcsncpy_s(why,cap,EDF_TR(L"内存不足"),_TRUNCATE);return false;}
    for(int i=0;i<n;++i)lines[i]=LoadoutSave{items[i].field,items[i].unit,items[i].value};
    int failed=-1;
    if(!SaveSupportLoadouts(lines.get(),n,&failed,why,cap)) {
        Log("ARMORY support save refused at %d (%ls): %ls (nothing written)",failed,
            failed>=0 && failed<n && items[failed].unit ? items[failed].unit : L"-",why ? why : L"");
        _snwprintf_s(saveNote,_TRUNCATE,hudtext::Tr(Tx::roomSaveFailed),why && *why ? why : L"-");
        saveWarn=true;
        return false;
    }
    wchar_t gen[160]{};
    if(!StartVariantGeneration(gen,std::size(gen))) {
        Log("ARMORY the variant generator not started: %ls",gen);
        _snwprintf_s(saveNote,_TRUNCATE,hudtext::Tr(Tx::roomGenStartFailed),gen);
        saveWarn=true;
    } else {
        _snwprintf_s(saveNote,_TRUNCATE,hudtext::Tr(Tx::roomSaved),n);
        saveWarn=false;
    }
    genPolled=0;   // the generator just started: its line now, not half a second late
    written=true;
    weaponsPage.Refresh(); // a vehicle template change also changed its active equipment row
    Log("ARMORY support saved: %d lines",n);
    return true;
}

// The vehicle page's fire keys (sp::Env::storeKey): each pylon store's own key (its StoreSpec, stores.inc, the files
// support_loadout.py writes for a pylon: EDF6VC_<NAME>_<rounds>.SGO) and this machine's bindings, named as the HUD names
// them (hud.cpp PayloadControls).
static_assert(sp::kOwnKeysLast==kFireLastKey && sp::kFirstOwnKey==kSecondTriggerKey+1,"stores.h's fire keys");
void FillFireKeys(sp::Env& e) noexcept {
    for(const LoadStore& s:kLoadStores) {
        wchar_t prefix[48];
        _snwprintf_s(prefix,_TRUNCATE,L"EDF6VC_%ls_",s.name);
        const StoreSpec* spec=StoreSpecOfPrefix(prefix);
        if(!spec){Log("ARMORY the pylon store %ls has no StoreSpec (stores.inc): its fire key shown as the cycle's",s.name);continue;}
        e.storeKey[s.code]=!spec->nativeControl && spec->fireKey>=sp::kFirstOwnKey && spec->fireKey<=sp::kOwnKeysLast ?
                           spec->fireKey : 0;
    }
    wchar_t k[sp::kKeyNameMost],b[sp::kKeyNameMost];
    ControlKeyName(Cfg().playerJetSwitchKey,k,sp::kKeyNameMost);
    _snwprintf_s(e.switchKey,_TRUNCATE,L"%ls / LB",k);
    for(int n=sp::kFirstOwnKey;n<=sp::kOwnKeysLast;++n) {
        ControlKeyName(FireKeyVk(static_cast<unsigned char>(n)),k,sp::kKeyNameMost);
        const int pad=FireKeyButton(static_cast<unsigned char>(n));
        if(pad>0){ControlPadName(pad,b,sp::kKeyNameMost);_snwprintf_s(e.ownKey[n],_TRUNCATE,L"%ls / %ls",k,b);}
        else wcsncpy_s(e.ownKey[n],k,_TRUNCATE);
    }
}

// Each menu unit's catalog entry (SupportCallKey matched by its key; -1: not in the catalog), found at Open.
std::vector<int> unitCatalog;
// Each unit's call rule (sp::Env::rule) as the room plays by it (host_settings.h SupportRulesInEffect): offline and as
// the host this machine's SupportDisabled / SupportPtScale, as a guest the host's (its room word v4; until it arrived the
// panel says it waits). Every frame: the host's word may arrive or change while the page is open.
void FillRules() noexcept {
    sp::Env& e=support.env;
    const hostcfg::SupportRules r=SupportRulesInEffect();
    e.host=OnlineHostOnly();
    e.rulesKnown=r.known;
    for(int i=0;i<support.menu.unitCount;++i) {
        const int c=unitCatalog[i];
        if(c<0){e.rule[i]=sp::HostRule{};continue;}
        const std::uint32_t pt=SupportCallPt(c);
        e.rule[i]=sp::HostRule{true,hostcfg::SupportCallable(r,c),pt,support_points::Price(pt,r.ptScale)};
    }
}
// The pages' environment: online or not, who hosts, the crew kinds and each unit's call rule (FillRules).
void FillEnv(bool room,bool previewOn) noexcept {
    sp::Env& e=support.env;
    e=sp::Env{};
    e.online=room;
    e.previewOn=previewOn;
    e.fileThere=roompreview::PreviewFileThere;
    e.placed=roompreview::PreviewPlacement;
    e.callouts=roompreview::PreviewCallouts;
    // The calls the player has, by the request items that make them (weapon_equip.h).
    e.hasRequest=[](VehicleBody body,int request) noexcept {
        const int row=wequip::FindRow(rm::RequestToken(body,request));
        return row>=0 && wequip::Owned(row);
    };
    e.kinds=crew::roomui::CrewKinds{SupportCfg().vehicleCrew,SupportCfg().aircraftCrew};
    unitCatalog.assign(support.menu.unit.size(),-1);
    e.rule.resize(support.menu.unit.size());
    for(int i=0;i<support.menu.unitCount;++i) {
        const wchar_t* key=support.menu.unit[i].key;
        if(!key || !*key)continue;
        for(int c=0;c<SupportCallCount();++c)
            if(const wchar_t* k=SupportCallKey(c);k && _wcsicmp(k,key)==0){unitCatalog[i]=c;break;}
    }
    FillRules();
    FillFireKeys(e);
}
void BindSupport() noexcept {
    squadEdit.Bind(&support);
    vehicleEdit.Bind(&support);
}

void FillWeaponTexts() noexcept {
    ar::wpage::Texts& t=weaponTexts;
    t.name=ar::tabs::Name(ar::tabs::kPlayer);
    static constexpr Tx kClassNames[]={Tx::classRanger,Tx::classWingDiver,Tx::armoryClassAirRaider,Tx::classFencer};
    static_assert(std::size(kClassNames)==ar::wpage::kStockClasses && ar::wpage::kClasses==playerslots::kClasses);
    for(int c=0;c<ar::wpage::kStockClasses;++c)t.cls[c]=hudtext::Tr(kClassNames[c]);
    // The plugin's classes: the game's own text of their name keys (SoldierInit[c][1], SoldierType_ZwVehicler /
    // SoldierType_ZwRuneBlade), copied (the text table may be reloaded). Not in the game (soldier_classes off): no page.
    static wchar_t newNames[ar::wpage::kClasses-ar::wpage::kStockClasses][64];
    for(int c=ar::wpage::kStockClasses;c<ar::wpage::kClasses;++c){
        wchar_t* to=newNames[c-ar::wpage::kStockClasses];
        const wchar_t* name=wequip::ClassName(c);
        to[0]=0;
        if(name)wcsncpy_s(to,std::size(newNames[0]),name,_TRUNCATE);
        t.cls[c]=to;
    }
    t.slotFormat=hudtext::Tr(Tx::armorySlot);
    t.empty=hudtext::Tr(Tx::armoryEmpty);
    t.notReady=hudtext::Tr(Tx::armoryNoPlayer);
    t.noWeapons=hudtext::Tr(Tx::armoryWpNone);
    t.all=hudtext::Tr(Tx::armoryWpAll);
    t.search=hudtext::Tr(Tx::armoryWpSearch);
    t.owned=hudtext::Tr(Tx::armoryWpOwned);
    t.expand=hudtext::Tr(Tx::armoryWpExpand);
    t.collapse=hudtext::Tr(Tx::armoryWpCollapse);
    t.badgeNew=hudtext::Tr(Tx::armoryWpNew);
    t.badgeUp=hudtext::Tr(Tx::armoryWpUp);
    t.previewOther=hudtext::Tr(Tx::armoryWpPreviewOther);
    t.verdict[static_cast<int>(wlist::Verdict::notOwned)]=hudtext::Tr(Tx::armoryWpNotOwned);
    t.verdict[static_cast<int>(wlist::Verdict::capped)]=hudtext::Tr(Tx::armoryWpCapped);
    t.verdict[static_cast<int>(wlist::Verdict::wrongSlot)]=hudtext::Tr(Tx::armoryWpWrongSlot);
    t.verdict[static_cast<int>(wlist::Verdict::duplicate)]=hudtext::Tr(Tx::armoryWpDuplicate);
    t.verdict[static_cast<int>(wlist::Verdict::absent)]=hudtext::Tr(Tx::armoryWpAbsent);
    t.lang=static_cast<int>(hudtext::InUse());
}

void FillLookTexts() noexcept {
    ar::look::Texts& t=lookTexts;
    static_assert(ar::look::kClasses==ar::wpage::kClasses);
    t.name=ar::tabs::Name(ar::tabs::kLook);
    for(int c=0;c<ar::look::kClasses;++c)t.cls[c]=weaponTexts.cls[c];   // FillWeaponTexts: the same class names
    t.outfit=hudtext::Tr(Tx::armoryLookOutfit);
    t.primary=hudtext::Tr(Tx::armoryLookPrimary);
    t.secondary=hudtext::Tr(Tx::armoryLookSecondary);
    t.armor=hudtext::Tr(Tx::armoryLookArmor);
    t.armorMost=hudtext::Tr(Tx::armoryLookArmorMost);
    t.accessory=hudtext::Tr(Tx::armoryLookAccessory);
    t.accessories[0]=hudtext::Tr(Tx::armoryLookEmpty);
    t.accessories[1]=hudtext::Tr(Tx::armoryLookDisc);
    t.accessories[2]=hudtext::Tr(Tx::armoryLookBadge);
    t.shareRange=hudtext::Tr(Tx::armoryLookShareRange);
    t.receive=hudtext::Tr(Tx::armoryLookReceive);
    t.reception[0]=hudtext::Tr(Tx::armoryLookMute);
    t.reception[1]=hudtext::Tr(Tx::armoryLookListen);
    t.mission=hudtext::Tr(Tx::armoryLookMission);
    t.numbered=hudtext::Tr(Tx::armoryLookNumbered);
    t.colour=hudtext::Tr(Tx::armoryLookColour);
    t.edf41=hudtext::Tr(Tx::outfit41Item);
    t.locked=hudtext::Tr(Tx::armoryLookLocked);
    t.failed=hudtext::Tr(Tx::armoryLookFailed);
    t.notReady=hudtext::Tr(Tx::armoryLookNotReady);
    t.previewOff=hudtext::Tr(Tx::spPreviewOff);
    t.previewOther=hudtext::Tr(Tx::armoryWpPreviewOther);
}

// The favourites ([VehicleCrew] WeaponFavourites, ids comma-separated) as the ini has them now.
std::set<std::wstring> ReadWeaponFavourites() noexcept {
    std::set<std::wstring> ids;
    try {
        std::string ini,value;
        const wchar_t* path=ConfigPath();
        if(path && ReadFileBytes(path,&ini) && initext::Get(ini,"VehicleCrew","WeaponFavourites",&value) &&
           !wlist::ParseFavourites(value,&ids))
            Log("ARMORY WeaponFavourites in the ini is malformed: ignored");
    } catch(...) {}
    return ids;
}

// The weapons page's 3D view each frame: the weapon under the cursor in the player's hands (Tick). Where the view goes
// (the page's hole) is PreviewWanted's: room_ui.cpp DrivePreview is the one caller of SetViewPlacement /
// ClearViewPlacement, so the pages never undo each other's placement.
void WeaponsView(bool active) noexcept {
    weaponsPage.Tick(weaponView.At(),true,active && hub.drawer==ar::nav::kWeapons && state.popup==ar::Popup::none);
}
bool openRoom=false;   // opened over the room (else the HQ)
bool mapAsked=false;   // the mission select asked: room_ui opens it
int openTab=-1;        // the world map asked 出击准备 open at this page (armory_tabs.h; the next frame the screen has its input)

void FillWords() noexcept {
    words.actions[ar::kActNew]=hudtext::Tr(Tx::armoryActNew);
    words.actions[ar::kActCopy]=hudtext::Tr(Tx::armoryActCopy);
    words.actions[ar::kActRename]=hudtext::Tr(Tx::armoryActRename);
    words.actions[ar::kActDelete]=hudtext::Tr(Tx::armoryActDelete);
    words.actions[ar::kActStore]=hudtext::Tr(Tx::armoryActStore);
    words.actions[ar::kActUndo]=hudtext::Tr(Tx::armoryActUndo);
    words.actions[ar::kActShare]=hudtext::Tr(Tx::armoryActShare);
    words.actions[ar::kActImport]=hudtext::Tr(Tx::armoryActImport);
    words.actions[ar::kActTakeRoom]=hudtext::Tr(Tx::armoryActTakeRoom);
    words.renameTitle=hudtext::Tr(Tx::armoryRenameTitle);
    hubWords.sortie=hudtext::Tr(Tx::armoryHubSortie);
    hubWords.ready=hudtext::Tr(Tx::armoryRoomReady);
    hubWords.unready=hudtext::Tr(Tx::armoryRoomUnready);
    hubWords.next=hudtext::Tr(Tx::armoryHubNext);
    hubWords.hostPick=hudtext::Tr(Tx::armoryHubHostPick);
    hubWords.classFailed=hudtext::Tr(Tx::armoryWpUseClassFailed);
    roomWords.membersHead=hudtext::Tr(Tx::armoryRoomMembers);
    roomWords.member=hudtext::Tr(Tx::armoryRoomMember);
    roomWords.you=hudtext::Tr(Tx::armoryRoomYou);
    roomWords.hostMark=hudtext::Tr(Tx::armoryRoomHostMark);
    roomWords.armed=hudtext::Tr(Tx::armoryRoomArmed);
    roomWords.notArmed=hudtext::Tr(Tx::armoryRoomNotArmed);
    roomWords.hostPicks=hudtext::Tr(Tx::armoryRoomHostPicks);
    roomWords.checking=hudtext::Tr(Tx::armoryRoomChecking);
    roomWords.generating=hudtext::Tr(Tx::armoryRoomGenerating);
    roomWords.failed=hudtext::Tr(Tx::armoryRoomFailed);
    roomWords.old=hudtext::Tr(Tx::armoryRoomOld);
    roomWords.startHead=hudtext::Tr(Tx::armoryRoomStart);
    roomWords.startGo=hudtext::Tr(Tx::armoryRoomStartGo);
    roomWords.rulesHead=hudtext::Tr(Tx::armoryRoomRules);
    roomWords.rulesPrice=hudtext::Tr(Tx::armoryRoomRulesPrice);
    roomWords.rulesOff=hudtext::Tr(Tx::armoryRoomRulesOff);
    roomWords.rulesNone=hudtext::Tr(Tx::armoryRoomRulesNone);
    roomWords.rulesWaiting=hudtext::Tr(Tx::armoryRoomRulesWaiting);
    static constexpr Tx kSuggest[]={Tx::armorySuggest1,Tx::armorySuggest2,Tx::armorySuggest3,Tx::armorySuggest4};
    words.nsuggest=static_cast<int>(std::size(kSuggest));
    for(int i=0;i<words.nsuggest;++i)words.suggest[i]=hudtext::Tr(kSuggest[i]);
    FillWeaponTexts();
    FillLookTexts();
    ar::wview::Words& v=weaponViewWords;
    v.ownedOnly=hudtext::Tr(Tx::armoryWvOwnedOnly);
    v.favourites=hudtext::Tr(Tx::armoryWvFavourites);
    v.versus=hudtext::Tr(Tx::armoryWvVersus);
    v.equipTo=hudtext::Tr(Tx::armoryWvEquipTo);
    v.equipped=hudtext::Tr(Tx::armoryWvEquipped);
    v.noSpec=hudtext::Tr(Tx::armoryWvNoSpec);
    static constexpr Tx kWvHints[]={Tx::armoryWvHintFav,Tx::armoryWvHintCat,Tx::armoryWvHintSlot,Tx::armoryWvHintSearch};
    for(std::size_t i=0;i<std::size(kWvHints);++i)v.hints[i]=hudtext::Tr(kWvHints[i]);
}

// The status strip, in order: the start held (the room's PvP lock), the generator while it runs (first of the plain
// lines: the hub's notice line shows it), the last save, the generator's result, the room's sync, the host's settings
// (as many as ar::kStatusMost). Running, it says the sortie waits for it: the world map's launch (worldmap.cpp Launch)
// and the room's start gate (room_sync_logic.h Ready::generating) hold the start until it is done.
void FillStatus(ar::StatusLines* out) noexcept {
    *out=ar::StatusLines{};
    wchar_t line[ar::kTextMost];
    if(openRoomNow && roomsync::RoomSyncStartHeldLine(line,std::size(line)))out->Add(line,true);
    if(openRoomNow && RoomPvpWaitingLine(line,std::size(line)))out->Add(line,true);
    const ULONGLONG now=GetTickCount64();
    if(!genPolled || now-genPolled>=kGenPollMs){genNow=VariantGenerationStatus();genPolled=now;}
    const bool running=genNow.state==GenerateState::running;
    if(running)out->Add(hudtext::Tr(Tx::armoryGenWaiting),false);
    out->Add(saveNote,saveWarn);
    if(!running && crew::roomui::GenerateLine(genNow,line,std::size(line)))
        out->Add(line,genNow.state==GenerateState::failed || genNow.state==GenerateState::missing);
    if(!openRoomNow)return;
    // the room's sync lines are the start panel's (FillRoom), not the strip's
    roomsync::SyncLine sync[ar::kStatusMost]{};
    const int nhost=HostSettingsLines(sync,ar::kStatusMost);
    for(int i=0;i<nhost;++i)out->Add(sync[i].text,sync[i].warn);
}
ar::StatusLines statusLines;
wchar_t hubMission[ar::kTextMost]{};
wchar_t hubMissionDifficulty[ar::kTextMost]{};

// The room's panel (room_view_logic.h) and the hub's room flags, every frame in the room: the members as the start gate
// reads them (room_sync.h RoomMembers: this machine included, by ordinal), the gate's own lines (who is not ready, whose
// files are on their way), the host's rules in force (SupportRulesInEffect). This machine's class goes out with its 准备.
// The host is whoever the members say; without Coop's members (none listed) this machine starts as the host would.
void FillRoom() noexcept {
    namespace rv=ar::roomview;
    roomWsData=ar::roomws::Data{};
    roomWsData.online=openRoomNow;
    if(!openRoomNow){
        hubDef.room=hubDef.ready=false;
        roomWsView.SetData(&roomWsData);
        return;
    }
    roomsync::SetRoomClass(wequip::CurrentClass(0));
    static_assert(static_cast<int>(rv::Files::old)==static_cast<int>(roomsync::MemberFiles::old)
                  && static_cast<int>(rv::Files::generating)==static_cast<int>(roomsync::MemberFiles::generating),
                  "roomview::Files mirrors roomsync::MemberFiles");
    static roomnative::NativeRoomState nat{};
    nat=roomnative::NativeRoomState{};
    if(openOn)roomnative::ReadNativeRoom(openOn,&nat);
    roomsync::RoomMember got[rv::kRowsMost]{};
    bool go=false;
    const int n=roomsync::RoomMembers(got,rv::kRowsMost,&go);
    rv::Member m[rv::kRowsMost]{};
    bool host=true;
    for(int i=0;i<n;++i){
        m[i].ordinal=got[i].ordinal;m[i].host=got[i].host;m[i].self=got[i].self;m[i].armed=got[i].armed;
        m[i].cls=got[i].cls;m[i].files=static_cast<rv::Files>(got[i].files);m[i].missing=got[i].missing;
        static_assert(sizeof(m[i].id)==sizeof(got[i].id));
        std::memcpy(m[i].id,got[i].id,sizeof(m[i].id));
        for(int k=0;nat.valid && k<nat.memberCount;++k)
            if(m[i].id[0] && !std::strcmp(nat.member[k].id,m[i].id))ar::CopyText(m[i].displayName,std::size(m[i].displayName),nat.member[k].name);
        if(got[i].self)host=got[i].host;
    }
    const wchar_t* names[ar::nav::kClassMost]{};
    int classes=hubClasses.Count();
    if(classes>ar::nav::kClassMost)classes=ar::nav::kClassMost;
    for(int i=0;i<classes;++i)names[i]=hubClasses.Name(i);
    roomsync::SyncLine sync[rv::kNeedsMost]{};
    const int nl=roomsync::RoomSyncLines(sync,rv::kNeedsMost);
    const wchar_t* lines[rv::kNeedsMost]{};
    bool warn[rv::kNeedsMost]{};
    for(int i=0;i<nl;++i){lines[i]=sync[i].text;warn[i]=sync[i].warn;}
    rv::Compose(m,n,names,classes,lines,warn,nl,go,roomWords,&roomPanel);
    const hostcfg::SupportRules r=SupportRulesInEffect();
    wchar_t disabled[rv::kRulesCap]{};
    for(int i=0;i<support.menu.unitCount;++i){
        const int c=unitCatalog[i];
        const wchar_t* label=i18n::Tr(support.menu.unit[i].label);
        if(c<0 || hostcfg::SupportCallable(r,c) || !label || !*label)continue;
        if(disabled[0])wcsncat_s(disabled,EDF_TR(L"、"),_TRUNCATE);
        wcsncat_s(disabled,label,_TRUNCATE);
    }
    rv::ComposeRules(r.known,r.ptScale,disabled,roomWords,&roomPanel);
    hubDef.room=true;
    hubDef.ready=nat.valid && nat.ready;
    roomWsData.host=host;
    if(nat.valid && nat.roomName[0])ar::CopyText(roomWsData.roomName,std::size(roomWsData.roomName),nat.roomName);
    ar::CopyText(roomWsData.missionTitle,std::size(roomWsData.missionTitle),hubMission);
    ar::CopyText(roomWsData.missionDifficulty,std::size(roomWsData.missionDifficulty),hubMissionDifficulty);
    roomWsData.armorLimit=nat.valid && nat.armorLimit;
    roomWsData.weaponLimit=nat.valid && nat.weaponLimit;
    roomWsData.hasPassword=nat.valid && nat.hasPassword;
    roomWsData.panel=&roomPanel;
    roomWsData.pvp=RoomPvpView();
    roomWsData.canShare=presets.current>=0;
    roomWsData.hasRoomOffer=presets.roomOffer;
    roomWsData.chatCount=0;
    if(nat.valid){
        for(int i=0;i<nat.chatCount && i<ar::roomws::kChatRows;++i){
            ar::CopyText(roomWsData.chat[i].sender,std::size(roomWsData.chat[i].sender),nat.chat[i].sender);
            ar::CopyText(roomWsData.chat[i].text,std::size(roomWsData.chat[i].text),nat.chat[i].text);
            ++roomWsData.chatCount;
        }
    }
    roomWsData.chatReady=roomnative::NativeChatReady();
    roomWsData.kickReady=roomnative::NativeKickReady();
    roomWsData.menuReady=roomnative::NativeMemberReady();
    roomWsView.SetData(&roomWsData);
}

// The system menu (armory_nav.h Hub::system): what the screen's own menu has beside 出击 and the loadout, each a stock
// button pressed (room_ui.cpp PressNamedButton): the sub-screen or dialog it opens is the game's.
// No button: this plugin's own 反馈问题 (feedback.h).
struct SystemRow { const wchar_t* text; const wchar_t* button; };
const SystemRow kHqSystem[]={{N_(L"确认战历"),L"ButtonGotoShowHistory"},{N_(L"游戏设置、操作说明书"),L"ButtonGotoGameSetting"},
                             {N_(L"系统设置"),L"ButtonGotoSystemSetting"},{N_(L"反馈问题"),nullptr},{N_(L"返回标题"),L"ButtonGotoTitle"}};
const SystemRow kRoomSystem[]={{N_(L"确认战历"),L"Button_History"},{N_(L"选项"),L"Button_Option"},
                               {N_(L"房间设置"),L"Button_Setting"},{N_(L"反馈问题"),nullptr},{N_(L"离开房间"),L"Button_Exit"}};
static_assert(std::size(kHqSystem)<=ar::nav::kSystemMost && std::size(kRoomSystem)<=ar::nav::kSystemMost);
const SystemRow* systemRow[ar::nav::kSystemMost]{};
void FillSystem() noexcept {
    hubDef.systems=0;
    if(hubDef.lobby)return;
    const auto add=[](const SystemRow& r) noexcept {
        if(!r.button && !feedback::Available())return;
        systemRow[hubDef.systems]=&r;
        hubDef.system[hubDef.systems++]=i18n::Tr(r.text);
    };
    if(!openRoomNow){for(const SystemRow& r:kHqSystem)add(r);return;}
    for(const SystemRow& r:kRoomSystem)if(roomWsData.host || !r.button || std::wcscmp(r.button,L"Button_Setting")!=0)add(r);
}

// The top bar's mission block (armory_nav.h Hub::mission): what 出击 / the room starts, as the mission select opens on
// it (worldmapui::NextMission). In the room that is the host's pick as this machine's GameStatus has it.
void FillMission() noexcept {
    wchar_t title[ar::kTextMost]{}, place[ar::kTextMost]{};
    int difficulty=-1;
    hubMission[0]=0;hubMissionDifficulty[0]=0;
    if(worldmapui::NextMission(title,std::size(title),place,std::size(place),&difficulty)){
        if(place[0])_snwprintf_s(hubMission,_TRUNCATE,L"%ls \x00B7 %ls",title,place);
        else wcsncpy_s(hubMission,title,_TRUNCATE);
        if(difficulty>=0 && difficulty<::worldmap::list::kDifficulties)
            _snwprintf_s(hubMissionDifficulty,_TRUNCATE,hudtext::Tr(Tx::armoryHubDifficulty),
                         ::worldmap::list::DifficultyName(difficulty));
    }
    hubDef.mission=hubMission;
    hubDef.missionDifficulty=hubMissionDifficulty;
}

// The mission's look (docs/re/armory-re.md §7): the colours / pieces of its column 7 for this screen, and the stock
// HUiBG layer and BGM switched to it once per row (the HQ menu switches them as it opens; a room's pick moves it).
int lookRow=-2;
void FillLook() noexcept {
    const int row=worldmapui::CurrentMission();
    building->theme=worldmapui::MissionTheme(row);
    uiskin::Current()=building->theme;
    if(row!=lookRow){lookRow=row;worldmapui::ShowMissionLook(row);}
}

void Publish(bool open) noexcept {
    if(!building) {
        building.reset(new(std::nothrow) ar::View());
        if(!building)return;
    }
    if(open) {
        FillLook();
        FillRoom();FillMission();FillSystem();FillStatus(&statusLines);
        ar::nav::Build(hub,hubDef,presets,words,hubWords,&statusLines,building.get());
    }
    else building->Clear();
    building->open=open;
    {
        std::lock_guard<std::mutex> hold(viewLock);
        if(!published)published.reset(new(std::nothrow) ar::View());
        if(published)std::memcpy(static_cast<void*>(published.get()),building.get(),sizeof(ar::View));
    }
    drawOn.store(open ? openOn : nullptr);
}

// What is in force now, seen by the undo stack (src/armory_edit.h Session::Observe: a change puts the state before it
// on the stack).
void Observe(bool changedTarget=false) noexcept {
    try {
        ar::edit::Snapshot now;
        wchar_t why[160]{};
        if(armorypresets::Capture(&now,why,std::size(why),editingPlayer)){
            // A shared support/preset change by the other player must not enter this player's undo stack.
            const auto* last=History().Last();
            if(changedTarget && last && (last->support!=now.support || last->current!=now.current))
                History()=ar::edit::Session{};
            History().Observe(std::move(now));
        }
        else Log("ARMORY what is in force could not be read for the undo: %ls",why);
    } catch(...) {}
}
// The chips, the current preset's 已修改 and whether there is something to undo.
void FillPresets() noexcept {
    armorypresets::Fill(&presets,editingPlayer);
    presets.canUndo=History().CanUndo();
    const ar::edit::Snapshot* last=History().Last();
    presets.modified=last && armorypresets::Modified(*last);
}

// The game took the screen away under an open 整备 (no input: a dialog / transition over it; the screen changed or
// ended; Forget). Every change takes effect at once (src/armory_edit.h), so a drawer's kept edits (the support pages
// write as the drawer closes) are written now, as if it had closed. A write refused (a value the plugin's parsers
// refuse, the ini locked) keeps them on the page: logged, said at the next open, written when the drawer next closes.
void CommitEdits(const char* why) noexcept {
    if(!state.open)return;
    for(int k=0;k<ar::nav::kKinds;++k) {
        ar::nav::DrawerView* v=hubDef.views[k];
        wchar_t said[ar::kTextMost]{};
        if(!v || v->Commit(said,std::size(said)))continue;
        Log("ARMORY drawer %d's edits not written as %s: %ls (kept in the drawer)",k,why,said);
        ar::CopyText(editsUnwritten,ar::kTextMost,said[0] ? said : L"-");
    }
    if(written){written=false;Observe();}
}

// A button of the screen's own layout asked (TakeButtonRequest). 整备 stays under what it opens when it is the screen's
// picture; else it closes for it.
void AskButton(const wchar_t* name,const char* why) noexcept {
    CommitEdits(why);
    buttonAsked=name;
    if(!hubDef.home)ar::Close(state);
}

ar::HandoffState handoff;
ar::Arrival arrival=ar::Arrival::none;   // the UI thread's; overSelect follows it for the render thread
// `hold` (the world map asked): the view as last published stays drawn on its screen until the select takes over.
void CloseNow(const char* why,bool hold=false) noexcept {
    if(!state.open && !openOn)return;
    arrival=ar::Arrival::none;
    overSelect.store(false);
    ar::Close(state);
    WeaponsView(false);
    wantText.store(false);textInput.Open(subclassed,false);
    if(hold && openOn && drawOn.load()==openOn) {
        ar::HandoffAsk(handoff);
        mapDrawn.store(false);mapShown.store(false);
        holding.store(true);
        Log("ARMORY closed (%s): still drawn until the select is in place",why);
        return;
    }
    handoff=ar::HandoffState{};
    holding.store(false);
    roompreview::SelectPlayer(0);
    Publish(false);
    Log("ARMORY closed (%s)",why);
    openOn=nullptr;
}
void EndHandoff(const char* why) noexcept {
    if(handoff.phase==ar::Handoff::none && !holding.load())return;
    handoff=ar::HandoffState{};
    holding.store(false);
    roompreview::SelectPlayer(0);
    Publish(false);
    openOn=nullptr;
    Log("ARMORY no longer drawn for the world map (%s)",why);
}

// --- The render thread ---
bool ReadDrawCtx(const unsigned char* ctx,ID3D11DeviceContext** device,int* vp) noexcept {
    __try {
        *device=*reinterpret_cast<ID3D11DeviceContext* const*>(ctx+kDrawDevice);
        std::memcpy(vp,ctx+kDrawViewport,4*sizeof(int));
        return *device!=nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}
std::unique_ptr<ar::View> painting;   // the render thread's copy (under gpuLock; plugin_image_size_guard)
// `opaque`: on a base covering the whole viewport first (painted over the select: armory_logic.h Arrival). False:
// nothing painted this frame (not open, no device, the GPU not ready).
bool Paint(unsigned char* ctx,bool opaque=false) noexcept {
    ID3D11DeviceContext* device=nullptr;
    int vp[4]{};
    if(!ReadDrawCtx(ctx,&device,vp) || vp[2]<=0 || vp[3]<=0)return false;
    std::lock_guard<std::mutex> hold(gpuLock);
    {
        std::lock_guard<std::mutex> view(viewLock);
        if(!published || !published->open)return false;
        if(!painting)painting.reset(new(std::nothrow) ar::View());
        if(!painting)return false;
        std::memcpy(static_cast<void*>(painting.get()),published.get(),sizeof(ar::View));
    }
    if(!renderer)renderer=new(std::nothrow) uigpu::Renderer();
    if(!labels)labels=new(std::nothrow) uitext::Labels();
    if(!renderer || !labels)return false;
    const uigpu::Viewport viewport{static_cast<float>(vp[0]),static_cast<float>(vp[1]),static_cast<float>(vp[2]),
                                   static_cast<float>(vp[3])};
    renderer->SetFit(true);
    const uigpu::Renderer::Begun begun=renderer->Begin(device,viewport);
    if(begun==uigpu::Renderer::Begun::broken) {
        if(gpuBroken.exchange(1)==0)Log("ARMORY the screen cannot be drawn on this device: %s",renderer->Why());
        renderer->Reset();
        labels->Reset();
        return false;
    }
    if(begun!=uigpu::Renderer::Begun::ok)return false;
    struct Ender { uigpu::Renderer* r; ~Ender() { r->End(); } } ender{renderer};
    if(opaque)renderer->Rect(-uifit::kBleed,-uifit::kBleed,ar::skin::kWidth+uifit::kBleed,ar::skin::kHeight+uifit::kBleed,
                             uiskin::ScreenBase(painting->theme.bg));
    {
        AcquireSRWLockExclusive(&geometryLock);
        for(int i=0;i<4;++i)geometry.vp[i]=static_cast<float>(vp[i]);
        geometry.targetW=static_cast<float>(renderer->TargetWidth());
        geometry.targetH=static_cast<float>(renderer->TargetHeight());
        ReleaseSRWLockExclusive(&geometryLock);
    }
    ar::Paint(*renderer,*labels,*painting,hudtext::InUse(),++drawFrame);
    uichrome::CoverStockFrame();   // the whole screen is ours: the stock frame not over it (ui_chrome.h)
    return true;
}
// 整备 on this screen: the screen's own layout is not drawn under it (the 2026-11-29 feedback: the stock HQ menu 「确认
// 战历 / 游戏设置、操作说明书 / 系统设置 / 返回标题」 and its info box showed through the 3D preview's hole, which
// leaves the 3D scene, drawn before every UI layer, uncovered). Of the stock draw only its first step (kDrawnSig): its
// update reads the same visibility as if it had drawn.
// `home`: the HQ / the room while 整备 is their picture (SetHome). Their stock layout is never drawn then, whatever 整备
// does this frame: closed for the mission select, waiting under a dialog, the GPU's first frame, a replaced object on
// its way out. (2026-12-22, the user: 「这个页面还是会出现。」 every such frame used to fall back to the stock menu.)
// A screen hidden by its own sub-screen (kShown 0: 战历, the settings) draws nothing, as stock.
// What the stock soldier panel reads: it is a window of its own (one per local player, made by HUiHQ3DModel 0x8782C0, drawn
// before the HQ / the room), so it showed through 整备's translucent ground (2027-01-01).
std::atomic<bool> stockPicture{false};
std::atomic<unsigned char*> wasShown{nullptr};   // the home screen drawn visible last (ScreenGone drops it)
std::uint64_t DrawOver(DrawFn next,unsigned char* self,unsigned char* ctx,const std::atomic<bool>* homeScreen) noexcept {
    if(!ctx || !self)return next(self,ctx);
    const bool home=homeScreen && homeScreen->load() && !gpuBroken.load();
    const bool ours=drawOn.load()==self && gone.load()!=self && !gpuBroken.load() && !(holding.load() && mapShown.load());
    if(!home && !ours) {
        if(homeScreen)stockPicture.store(true);
        return next(self,ctx);
    }
    self[kShownDrawn]=self[kShown];
    if(home && self[kShown]) {
        wasShown.store(self);
        uichrome::CoverStockFrame();   // also on a frame 整备 does not paint (the GPU's first, the select on its way)
    }
    const bool painted=ours && (!home || self[kShown]) && Paint(ctx);
    // a replaced object on its way out (not the one 整备 is on) says nothing
    if(homeScreen && (ours || self[kShown]))stockPicture.store(ar::StockPicture(home,self[kShown]!=0,wasShown.load()==self,painted));
    return painted || home ? 0 : next(self,ctx);   // HUiBase::Draw returns nothing (its rax is left over from its last call, unread)
}
std::uint64_t __fastcall HqDrawHook(unsigned char* self,unsigned char* ctx) { return DrawOver(nextHqDraw,self,ctx,&homeOn[0]); }
std::uint64_t __fastcall RoomDrawHook(unsigned char* self,unsigned char* ctx) { return DrawOver(nextRoomDraw,self,ctx,&homeOn[1]); }
// The stock soldier panel: drawn with the stock picture only (the plugin off, or 整备 not drawable: all stock again).
DrawFn nextStatusDraw=nullptr;
std::uint64_t __fastcall StatusDrawHook(unsigned char* self,unsigned char* ctx) {
    if(!self || !Cfg().enabled || gpuBroken.load() || stockPicture.load())return nextStatusDraw(self,ctx);
    self[kShownDrawn]=self[kShown];
    return 0;
}
std::uint64_t __fastcall LobbyDrawHook(unsigned char* self,unsigned char* ctx) { return DrawOver(nextLobbyDraw,self,ctx,nullptr); }

bool Chain(unsigned slotRva,void* hook,DrawFn& next,const char* what) noexcept {
    void** const slot=reinterpret_cast<void**>(image+slotRva);
    void* const current=Readable(slot,8) ? *slot : nullptr;
    if(!current){Log("HOOK armory REFUSED: the %s screen's Draw slot is not readable / empty",what);return false;}
    if(current!=image+kStockDraw)Log("HOOK armory: the %s screen's Draw chains onto %p (another plugin)",what,current);
    next=reinterpret_cast<DrawFn>(current);
    if(PatchVtableSlot(slot,current,hook))return true;
    Log("HOOK armory REFUSED: the %s screen's Draw slot could not be patched",what);
    return false;
}
}  // namespace

bool Install() noexcept {
    for(const Sig& s:kSigs)
        if(!Matches(s.rva,s.bytes,s.size)) {
            Log("HOOK armory REFUSED: the code at EDF+0x%X is not as expected: no 整备 screen",s.rva);
            return false;
        }
    const bool hq=Chain(kHqDrawSlot,reinterpret_cast<void*>(&HqDrawHook),nextHqDraw,"HQ");
    const bool room=Chain(kRoomDrawSlot,reinterpret_cast<void*>(&RoomDrawHook),nextRoomDraw,"room");
    const bool lobby=Chain(kLobbyDrawSlot,reinterpret_cast<void*>(&LobbyDrawHook),nextLobbyDraw,"lobby");
    const bool status=Chain(kStatusDrawSlot,reinterpret_cast<void*>(&StatusDrawHook),nextStatusDraw,"soldier panel");
    installed=hq && room && lobby && status;
    armorylook::Install();   // its own signatures: refused, the look page says it cannot read (the others stay)
    Log("HOOK armory Draw chained: HQ=%d room=%d lobby=%d soldier panel=%d (vtables 0x1804DD8 / 0x180AC40 / 0x1809B88 / 0x1801168 slot 2)",
        hq,room,lobby,status);
    return installed;
}
bool Installed() noexcept { return installed && !gpuBroken.load(); }
unsigned long long ScreenSeen(bool* room) noexcept {
    const unsigned long long v=screenSeen.load();
    *room=(v&1u)!=0;
    return v>>1;
}
void SetHome(bool hq,bool room) noexcept { homeOn[0].store(hq);homeOn[1].store(room); }
bool Home(bool room) noexcept { return homeOn[room].load(); }

namespace {
DrawFn nextSlots=nullptr;
int (*slotPage)() noexcept=nullptr;
std::uint64_t __fastcall DrawSlots(unsigned char* self,unsigned char* ctx) {
    const auto result=nextSlots(self,ctx);
    const int page=slotPage();
    ID3D11DeviceContext* device=nullptr;
    int vp[4]{};
    if(page<0 || !self || !self[kShown] || !ctx || !ReadDrawCtx(ctx,&device,vp) || vp[2]<=0 || vp[3]<=0)return result;
    std::lock_guard<std::mutex> hold(gpuLock);
    if(!renderer)renderer=new(std::nothrow) uigpu::Renderer();
    if(!labels)labels=new(std::nothrow) uitext::Labels();
    const uigpu::Viewport viewport{static_cast<float>(vp[0]),static_cast<float>(vp[1]),static_cast<float>(vp[2]),static_cast<float>(vp[3])};
    if(renderer)renderer->SetFit(false);   // over the stock list, which is stretched
    if(!renderer || !labels || renderer->Begin(device,viewport)!=uigpu::Renderer::Begun::ok)return result;
    const auto lang=hudtext::InUse();
    wchar_t text[96]{};
    const wchar_t* title=EDF_TR(L"存档");
    _snwprintf_s(text,_TRUNCATE,L"Q / LB     ‹     %ls   %02d  –  %02d    /    16     ›     E / RB",title,page*4+1,page*4+4);
    renderer->Rect(614,66,1306,122,0xEC0B1924u);
    const float start=614.f+173.f*static_cast<float>(page);
    renderer->Rect(start,119,start+173.f,122,0xFF52DBABu);
    labels->Draw(*renderer,text,960.f,77.f,25.f,0xFFE4F4FFu,uitext::Align::centre,true,lang,++drawFrame,678.f);
    renderer->End();
    return result;
}
}  // namespace

bool InstallSlotDraw(int (*page)() noexcept) noexcept {
    for(const Sig& s:kSigs)if(!Matches(s.rva,s.bytes,s.size))return false;
    slotPage=page;
    return Chain(0x1807520,reinterpret_cast<void*>(&DrawSlots),nextSlots,"save slots");
}

void Open(unsigned char* self,Where where,const roommenu::Menu* units,roommenu::IniRead read,void* readContext,bool previewOn,
          int tab,bool waitInput,bool overMap) noexcept {
    const bool room=where==Where::room;
    if(!installed || !self)return;
    wheelRemainder=0;moveStick={};
    openRoomNow=room;
    screenSeen.store((GetTickCount64()<<1)|(room ? 1u : 0u));
    editingPlayer=0;
    hubDef.localPlayer=where==Where::hq && wequip::SplitScreen() ? 0 : -1;
    roompreview::SelectPlayer(0);
    FillWords();
    iniRead=read;iniContext=readContext;
    sp::Bind(support,units);
    support.saver=&SaveSupport;support.saverContext=nullptr;
    FillEnv(room,previewOn);
    BindSupport();
    try {
        weaponsGame.built=wequip::BuildCatalog(&weaponCatalog);
    } catch(...) { weaponsGame.built=false; }
    if(!weaponsGame.built)Log("ARMORY the weapons page: the weapon table is not loaded (or weapon_equip is off)");
    requestownership::RefreshConfiguredRequests();
    weaponsPage.Attach(&weaponsGame,&weaponCatalog,&weaponTexts);
    weaponsPage.SetFavourites(ReadWeaponFavourites());
    weaponView.Attach(&weaponsPage,&weaponViewWords,previewOn);
    squadView.Attach(&squadEdit,previewOn);
    hardpointView.Attach(&vehicleEdit,previewOn);
    lookEdit.Attach(&lookGame,&lookTexts);
    lookView.Attach(&lookEdit,previewOn);
    baseView.data=campaign::Read();
    hubDef.views[ar::nav::kBase]=&baseView;
    hubDef.views[ar::nav::kLook]=&lookView;
    hubDef.views[ar::nav::kWeapons]=&weaponView;
    hubDef.views[ar::nav::kSquads]=&squadView;
    hubDef.views[ar::nav::kVehicles]=&hardpointView;
    hubDef.views[ar::nav::kRoom]=&roomWsView;
    hubDef.classes=&hubClasses;
    hubDef.room=room;
    hubDef.lobby=where==Where::lobby;
    hubDef.home=Home(openRoomNow) && !hubDef.lobby;
    mapAsked=false;
    buttonAsked=nullptr;memberAsked[0]=0;
    openRoom=room;
    handoff=ar::HandoffState{};
    holding.store(false);
    saveNote[0]=0;saveWarn=false;genPolled=0;
    wchar_t why[160]{};
    const bool presetsOn=armorypresets::Load(why,std::size(why));
    written=false;
    Observe(hubDef.localPlayer>=0);   // shared settings may have changed while the other player edited
    FillPresets();
    openOn=self;
    gone.store(nullptr);
    latched=true;
    FillMission();
    FillRoom();
    FillSystem();
    // Online -> [房间], offline -> [装备], unless a page was asked.
    const int startDrawer=(tab>=0 && tab<ar::nav::kKinds) ? tab : (room ? ar::nav::kRoom : ar::nav::kWeapons);
    ar::nav::Open(hub,ReadInput(true,ar::nav::Typing(hub,hubDef)),hubDef,startDrawer);
    if(!presetsOn) {
        wchar_t note[ar::kTextMost];
        _snwprintf_s(note,_TRUNCATE,hudtext::Tr(Tx::armoryPresetsOff),why);
        ar::Note(state,note);
    }
    if(editsUnwritten[0]) {
        wchar_t note[ar::kTextMost];
        _snwprintf_s(note,_TRUNCATE,hudtext::Tr(Tx::armoryEditsUnwritten),editsUnwritten);
        ar::Note(state,note);
        editsUnwritten[0]=0;
    }
    if(noteNext[0]){ar::Note(state,noteNext);noteNext[0]=0;}
    // Waiting (the select still closing over the screen): the wheel and typed characters stay the game's until it arrives.
    arrival=waitInput ? ar::Arrival::waiting : ar::Arrival::none;
    overSelect.store(waitInput && overMap);
    wantText.store(!waitInput);
    Publish(true);
    Log("ARMORY opened on the %s screen %p (%d presets)%s",room ? "room" : hubDef.lobby ? "lobby" : "HQ",static_cast<void*>(self),presets.count,
        waitInput ? ": drawn, waiting for the screen's input" : "");
}
bool IsOpen() noexcept { return state.open; }

bool Frame(unsigned char* self,bool hasInput,bool toggleDown) noexcept {
    if(handoff.phase!=ar::Handoff::none) {
        if(self!=openOn || drawOn.load()!=openOn || gone.load()==openOn)EndHandoff("its screen changed or ended");
        else if(mapShown.load())EndHandoff("the select in place");
        else if(!ar::HandoffFrame(handoff,hasInput,mapDrawn.exchange(false)))
            EndHandoff(hasInput ? "the screen has its input again without the select" : "the screen lost its input before the press");
    }
    if(state.open && (self!=openOn || gone.load()==openOn)) {
        CommitEdits("its screen changed or ended");
        CloseNow("its screen changed or ended");
        latched=false;
    }
    if(state.open && gpuBroken.load()) {   // the screen draws its own layout again: it has its input back too
        CommitEdits("it cannot be drawn");
        CloseNow("it cannot be drawn");
        latched=false;
    }
    if(!state.open) {
        if(!latched)return false;
        latched=AnyHeld(ReadInput(toggleDown,ar::nav::Typing(hub,hubDef)));
        return latched;
    }
    screenSeen.store((GetTickCount64()<<1)|(openRoomNow ? 1u : 0u));   // every frame it is up, not only as it opened
    hubDef.home=Home(openRoomNow) && !hubDef.lobby;
    if(!hasInput && hubDef.home && arrival==ar::Arrival::none) {
        // Something of the game's over the screen (a dialog, a sub-screen, a transition): 整备 is the screen's picture, so
        // it stays, reads nothing, and goes on when the screen has its input again.
        CommitEdits("the screen lost its input");
        arrival=ar::Arrival::waiting;
        wantText.store(false);textInput.Open(subclassed,false);
        Log("ARMORY the screen %p lost its input: 整备 waits for it",static_cast<void*>(openOn));
    }
    bool arrived=false;
    switch(ar::ArrivalFrame(arrival,hasInput)) {
        case ar::ArrivalStep::waiting: Publish(true);return false;   // drawn; nothing read, nothing taken
        case ar::ArrivalStep::arrived:
            arrived=true;
            overSelect.store(false);
            wantText.store(true);
            if(!weaponsGame.built)try { weaponsGame.built=wequip::BuildCatalog(&weaponCatalog); } catch(...) {}
            weaponsPage.Refresh();   // read as the screen came up, or a sub-screen of the game's was over it since
            lookEdit.Refresh();
            FillPresets();
            Log("ARMORY on the %s screen %p: the screen has its input: 整备 takes it",openRoom ? "room" : "HQ",static_cast<void*>(openOn));
            break;
        case ar::ArrivalStep::open: break;
    }
    if(!hasInput) {   // something of the game's opened over the screen (a dialog, a sub-screen, a transition)
        CommitEdits("the screen lost its input");
        CloseNow("the screen lost its input");
        latched=false;
        return false;
    }
    FillWords();
    FillRules();
    FillRoom();
    {   // the room's preset shares (preset_share_room.h): 收下 lit while one waits, a new one's line on the screen
        wchar_t news[160]{};
        presets.roomOffer=presetshare::RoomTick(openRoomNow,news,std::size(news));
        if(news[0])ar::Note(state,news);
    }
    textBox=state.popup==ar::Popup::rename ? hub.menu.at : hub.focus.at;
    ar::Input in=ReadInput(toggleDown,ar::nav::Typing(hub,hubDef));
    float px=0,py=0;
    const int probe=campaign::Probe(false,px,py);
    if(probe>=3){in.pointer=true;in.x=px;in.y=py;in.held[ar::kMouseLeft]=probe==3;}
    in.dt=FrameSeconds();
    if(arrived)ar::Latch(state,in);
    baseView.data=campaign::Read();
    ar::nav::HubEffects he=ar::nav::Step(hub,hubDef,presets,words,hubWords,in);
    if(baseView.dirty){
        if(!campaign::Store(baseView.data)){
            baseView.data=campaign::Read();
            ar::Note(state,EDF_TR(L"战略存档写入失败"));
        }else if(baseView.go){he.sortie=true;ar::Close(state);}
        baseView.dirty=baseView.go=false;
    }
    if(probe==4)Log("CAMPAIGN base drawer=%d roster=%d index=%d available=%d",hub.drawer,baseView.roster,baseView.index,baseView.data.available);
    ar::Effects fx=he.fx;
    if(he.cue==ar::Cue::move)worldmapui::Sound(worldmapui::Se::move);
    else if(he.cue==ar::Cue::confirm)worldmapui::Sound(worldmapui::Se::confirm);
    else if(he.cue==ar::Cue::cancel)worldmapui::Sound(worldmapui::Se::cancel);
    // Global room invite copy/paste shortcuts anywhere inside the terminal
    if(he.roomCopy){
        wchar_t msg[ar::kTextMost]{};
        const bool ok=roomshare::CopyInviteDirect(openRoomNow,msg,std::size(msg));
        if(msg[0])ar::Note(state,msg,!ok);
    }
    if(he.roomPaste){
        wchar_t msg[ar::kTextMost]{};
        const bool ok=roomshare::PasteInviteDirect(msg,std::size(msg));
        if(msg[0])ar::Note(state,msg,!ok);
    }
    // Native actions emitted from the [房间] workspace
    ar::roomws::Action ra{};
    if(roomWsView.TakeAction(&ra)){
        switch(ra.kind){
        case ar::roomws::ActionKind::copyInvite:{
            wchar_t msg[ar::kTextMost]{};
            const bool ok=roomshare::CopyInviteDirect(openRoomNow,msg,std::size(msg));
            if(msg[0])ar::Note(state,msg,!ok);
            break;
        }
        case ar::roomws::ActionKind::pasteInvite:{
            wchar_t msg[ar::kTextMost]{};
            const bool ok=roomshare::PasteInviteDirect(msg,std::size(msg));
            if(msg[0])ar::Note(state,msg,!ok);
            break;
        }
        case ar::roomws::ActionKind::gotoMap:
            CommitEdits("room map");
            mapAsked=true;
            ar::Close(state);
            break;
        case ar::roomws::ActionKind::openSettings: AskButton(L"Button_Setting","room settings"); break;
        case ar::roomws::ActionKind::openPack: AskButton(L"Button_DLCSelect","room pack"); break;
        case ar::roomws::ActionKind::leaveRoom: AskButton(L"Button_Exit","leave room"); break;   // the game asks to confirm
        case ar::roomws::ActionKind::kickMember:
            if(roomnative::KickNativeMember(openOn,ra.memberId))
                ar::Note(state,EDF_TR(L"已发起踢出请求"),false);
            else ar::Note(state,EDF_TR(L"无法踢出该成员"),true);
            break;
        case ar::roomws::ActionKind::memberMenu:
            CommitEdits("member menu");
            std::memcpy(memberAsked,ra.memberId,sizeof(memberAsked));
            break;
        case ar::roomws::ActionKind::sendChat:
            if(!roomnative::SendNativeChat(ra.chatText))
                ar::Note(state,EDF_TR(L"聊天发送失败（请确认已在联机房间内）"),true);
            break;
        case ar::roomws::ActionKind::pvpChange:
            RoomPvpChange(ra.pvp);
            break;
        case ar::roomws::ActionKind::acceptPreset:
            if(fx.op==ar::Op::none)fx.op=ar::Op::takeRoom;
            break;
        case ar::roomws::ActionKind::sharePreset:
            if(fx.op==ar::Op::none && presets.current>=0){fx.op=ar::Op::share;fx.index=presets.current;}
            break;
        case ar::roomws::ActionKind::priceScale:{   // the ini's SupportPtScale; the members hear it with the host's next word
            char value[16];
            std::snprintf(value,sizeof(value),"%.2f",static_cast<double>(ra.scale));
            if(SaveIniFlag("SupportPtScale",value))ReloadConfigNow();
            else ar::Note(state,EDF_TR(L"没写进配置文件，价格没变"),true);
            break;
        }
        default: break;
        }
    }
    // the sortie (Space / START / its button): the mission select, on the HQ and in the room alike
    if(he.sortie)mapAsked=true;
    // 准备 / 取消准备: the room's own handshake (HUiRoom Request_ReadyWait), the host's start among them
    if(he.ready){readyWanted=!hubDef.ready;AskButton(L"Button_Mission","ready");}
    if(he.system>=0 && he.system<hubDef.systems) {
        if(systemRow[he.system]->button)AskButton(systemRow[he.system]->button,"system menu");
        else feedback::Ask();
    }
    if(he.classChanged)Log("ARMORY the player's class -> %d from the hub",wequip::CurrentClass(editingPlayer));
    bool unready=false;   // something to take was changed: not what the room was told is ready
    // what this frame wrote (an equip, the class, a drawer's batch committed before the operation below): one step
    if(written) {
        written=false;Observe();FillPresets();
        unready=true;
    }
    if(he.nextPlayer && !openRoom && wequip::SplitScreen()){
        WeaponsView(false);    // discard the old drawer's held preview, even for identical classes and slots
        editingPlayer=1-editingPlayer;
        hubDef.localPlayer=editingPlayer;
        roompreview::SelectPlayer(editingPlayer);
        weaponsPage.Refresh();
        lookEdit.Refresh();
        Observe(true);
        FillPresets();
        ar::nav::Reopen(hub,hubDef);
        Log("ARMORY editing local player %d",editingPlayer+1);
    }
    bool rewrote=false;   // a switch / an undo wrote the support keys and the player: the pages read them again
    if(fx.op==ar::Op::undo) {
        wchar_t why[160]{};
        const ar::edit::Snapshot* to=History().UndoTarget();
        if(!to) {
            // nothing to undo (canUndo was stale for a frame): nothing to do
        } else if(!armorypresets::Restore(*to,why,std::size(why),editingPlayer)) {
            Log("ARMORY undo refused: %ls (nothing written)",why);
            ar::Note(state,why);
        } else {
            ar::edit::Snapshot now;
            wchar_t read[160]{};
            if(armorypresets::Capture(&now,read,std::size(read),editingPlayer))History().Undone(std::move(now));
            else {Log("ARMORY after the undo what is in force could not be read: %ls",read);History().Undone(*to);}
            written=false;
            rewrote=true;
            ar::Note(state,hudtext::Tr(Tx::armoryUndone));
        }
    } else if(fx.op!=ar::Op::none) {
        wchar_t why[160]{};
        if(!armorypresets::Apply(fx,why,std::size(why),editingPlayer)) {
            Log("ARMORY preset op %d refused: %ls",static_cast<int>(fx.op),why);
            ar::Note(state,why);
        } else {
            if(why[0])ar::Note(state,why);   // a share's / an import's line
            if(fx.op==ar::Op::remove)for(auto& history:sessions)history.Removed(fx.index);
            rewrote=fx.op==ar::Op::switchTo;
            Observe();   // a switch is a change (undoable); the book's own edits are not
        }
    }
    if((unready || rewrote) && hubDef.home && hubDef.room && hubDef.ready && !buttonAsked) {
        readyWanted=false;
        AskButton(L"Button_Mission","edited while ready");
        ar::Note(state,EDF_TR(L"装备改了，已取消准备"));
    }
    if(fx.op!=ar::Op::none) {
        if(rewrote) {
            roomsync::RoomSyncNudge();   // the room's start gate reads the switched-in set's files at once
            weaponsPage.Refresh();
            lookEdit.Refresh();
            if(iniRead)sp::Reload(support,iniRead,iniContext);   // the support keys rewritten: shown as written
            BindSupport();
        }
        FillPresets();
    }
    WeaponsView(state.open);
    if(!state.open) {
        CloseNow(mapAsked ? "the world map asked" : buttonAsked ? "a button of the screen asked" : "its own keys",mapAsked);
        latched=AnyHeld(in);
        return true;   // this frame's keys were ours
    }
    Publish(true);
    pressing=(buttonAsked || memberAsked[0]) && !AnyHeld(in) && !in.held[ar::kMouseLeft];   // the key that asked is up: the sub-screen it opens does not read it too
    return true;
}

bool PreviewWanted(roompreview::PreviewSpec* spec,roompreview::ViewRect* rect,roompreview::ViewCamera* camera,
                   bool* own,roompreview::SquadSpec* squad) noexcept {
    if(own)*own=false;
    if(squad)squad->count=0;
    // held for the world map: the model stays in the drawn view's hole too
    if((!state.open && handoff.phase==ar::Handoff::none) || !support.env.previewOn || state.popup!=ar::Popup::none)return false;   // the popups are drawn over the model
    // a sub-screen of the game's hides the screen (and 整备 with it): the view is the game's
    if(arrival==ar::Arrival::waiting && !overSelect.load() && (gone.load()==openOn || !openOn[kShown]))return false;
    const auto place=[&](const ar::ui::Viewport& v) noexcept {
        if(rect)*rect=v.AreaRect();
        if(camera)*camera=v.Camera();
        return true;
    };
    if(hub.drawer==ar::nav::kWeapons || hub.drawer==ar::nav::kLook) {
        // the player's own model: holding the weapon under the cursor, or in the outfit and colours written
        const bool look=hub.drawer==ar::nav::kLook;
        if(look ? !lookView.Hole(nullptr) : !weaponView.Hole(nullptr))return false;
        if(own)*own=true;
        return place(look ? lookView.View() : weaponView.View());
    }
    if(hub.drawer==ar::nav::kSquads) {
        // the selected soldier's squad side by side (or he alone) in the drawer's 3D panel, the page's camera
        if(!squadView.Hole(nullptr))return false;
        const ar::Pos at=squadView.PreviewAt();
        if(!squadEdit.PreviewOf(at,spec))return false;
        if(squad) {
            squad->count=squadEdit.SquadOf(at,squad->soldier);
            if(squad->count<2)squad->count=0;
            else if(spec)*spec=squad->soldier[0];
        }
        return place(squadView.View());
    }
    if(hub.drawer!=ar::nav::kVehicles)return false;
    // the vehicle (or the crew item's soldier) in the drawer's 3D panel, the page's camera
    if(!hardpointView.Hole(nullptr))return false;
    const ar::Pos at=hardpointView.PreviewAt();
    if(!vehicleEdit.PreviewOf(at,spec))return false;
    if(squad)squad->count=0;
    return place(hardpointView.View());
}

bool TakeMapRequest() noexcept {
    const bool asked=mapAsked;
    mapAsked=false;
    return asked;
}
const wchar_t* TakeButtonRequest() noexcept {
    if(!buttonAsked || (state.open && !pressing))return nullptr;
    const wchar_t* const name=buttonAsked;
    buttonAsked=nullptr;pressing=false;
    // the game changed the ready state itself while the keys were still down (the host's new mission): a press would undo it
    if(name && !std::wcscmp(name,L"Button_Mission") && hubDef.ready==readyWanted)return nullptr;
    return name;
}
void ButtonRefused(const wchar_t* name) noexcept {
    const wchar_t* const said=std::wcscmp(name,L"Button_Mission")==0 ? EDF_TR(L"现在不能准备（还没选任务，或正在开始）") :
                              EDF_TR(L"现在打不开（可能只有开房者能操作）");
    if(state.open)ar::Note(state,said);
    else ar::CopyText(noteNext,ar::kTextMost,said);
}
const char* TakeMemberRequest() noexcept {
    static char id[ar::roomview::kIdMost];   // the UI thread's, until the next request
    if(!memberAsked[0] || (state.open && !pressing))return nullptr;
    std::memcpy(id,memberAsked,sizeof(id));
    memberAsked[0]=0;pressing=false;
    return id;
}
void MemberRefused() noexcept { ar::Note(state,EDF_TR(L"打不开这名成员的菜单（可能刚离开房间）"),true); }
int LastTab() noexcept { return hub.drawer>=0 && hub.drawer<ar::nav::kKinds ? hub.drawer : -1; }
bool Busy() noexcept { return state.open || handoff.phase!=ar::Handoff::none || mapAsked || buttonAsked || memberAsked[0]; }
void MapPressed(bool pressed) noexcept {
    if(handoff.phase!=ar::Handoff::asked)return;
    mapDrawn.store(false);
    ar::HandoffPressed(handoff,pressed);
    if(pressed)return;
    EndHandoff("the select button not pressed");
    ar::CopyText(noteNext,ar::kTextMost,openRoomNow ? EDF_TR(L"只有开房者可以选任务") : EDF_TR(L"现在打不开任务地图"));
}
void MapDrawn() noexcept { if(holding.load())mapDrawn.store(true); }
void MapShown() noexcept { if(holding.load())mapShown.store(true); }
bool WaitingOverSelect() noexcept { return overSelect.load(); }
bool PaintOverSelect(unsigned char* ctx) noexcept {
    unsigned char* const on=drawOn.load();
    if(!ctx || !overSelect.load() || !on || gone.load()==on || gpuBroken.load())return false;
    return Paint(ctx,true);
}
void AskOpen(int tab) noexcept { openTab=tab>=0 && tab<ar::tabs::kCount ? tab : -1; }
int TakeOpenAsk() noexcept {
    const int tab=openTab;
    openTab=-1;
    return tab;
}

void Forget() noexcept {
    CommitEdits("forgotten");
    CloseNow("forgotten: a mission starting, the screen left or the plugin off");
    latched=false;
    mapAsked=false;
    buttonAsked=nullptr;memberAsked[0]=0;
}

void ScreenGone(unsigned char* self) noexcept {
    gone.store(self);
    unsigned char* expected=self;
    if(wasShown.compare_exchange_strong(expected,nullptr))stockPicture.store(false);   // the next screen starts with none
    expected=self;
    if(drawOn.compare_exchange_strong(expected,nullptr)) {
        overSelect.store(false);
        // open on it: the window procedure stops taking the wheel / WM_CHAR now, not at the next HQ / room frame (none
        // runs in a mission: a screen ended under an open 整备 would otherwise eat them through the whole mission)
        wantText.store(false);textInput.Open(subclassed,false);
        std::lock_guard<std::mutex> hold(gpuLock);
        if(renderer)renderer->Reset();
        if(labels)labels->Reset();
    }
}

}  // namespace crew::armoryui
