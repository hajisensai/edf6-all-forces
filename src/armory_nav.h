#pragma once
// The 整备 shell (docs/plans/design-2026-12-22-armory-ui.md), pure: no game, no Windows, no D3D. One workspace is always open
// under it; the shell owns everything round that workspace:
//   - the top bar: the workspace tabs (房间 / 武器与外观 / 支援 / 地图), the preset, undo (when there is something to), the
//     next mission, the one primary button (出击; in a room 准备), the system menu's button;
//   - the sub-bar: the two pages the tab holds (武器 | 护甲与外观, 载具 | 小队) and, for the player's own pages, his classes;
//   - the menus over a page (armory_popup.h), the status line over the key bar, the note, the key bar (the keys of the
//     device used last, what they do to the focus).
// A workspace (DrawerView: weapon_view_logic.h, look_view_logic.h, hardpoint_view_logic.h, squad_view_logic.h,
// room_workspace_logic.h) lays its page out between the two with armory_ui.h's controls and says what can be pressed on
// it (Spots). The shell alone reads the mouse's buttons, the arrows, the confirm and the cancel key: one focus for all
// devices (armory_focus.h), Use(id) whichever of them fired.
//
//   arrows, W A S D, the d-pad, the left stick   the focus, by place (a page may step a value with left / right: Arrow)
//   Enter / A, the left button let go where it was pressed   the control in focus
//   Esc / B, the right button   one level back; at the page's first level the keys alone: the system menu (home) or closed
//   Q / E, LB / RB   the previous / next page, all of them in one row: 房间, 武器, 外观, 载具, 小队, 地图
//   LT / RT, Z / C   what the page says (the weapons' slot, the camera), the class on the look page (StepsClass)
//   Y / F            the preset menu; X / R 更新方案 unless the page uses it; 1..8 switch; Ctrl+Z undo
//   Space / START    the primary button
//   / or Tab         the page's text box. Characters go nowhere but into an open box, and while it is open no letter,
//                    digit or space is a shortcut.
// Every change takes effect at once (src/armory_edit.h): a page that keeps edits writes them (Commit) before anything
// here leaves it.
#include "armory_popup.h"
#include "ui_chrome_logic.h"
#include <cwchar>
#include "i18n.h"

namespace crew::armory::nav {

enum Kind : int { kWeapons, kSquads, kVehicles, kLook, kRoom, kBase, kKinds };   // armory_tabs.h's first six

inline constexpr int kStay=-2,kNoBack=-3;

struct DrawerKeys {
    const Input* in=nullptr;
    bool press[kKeyCount]{};    // went down this frame
    int cls=-1;                 // the player's class now (-1 not known)
    bool free=true;             // nothing to press is under the pointer: a press there takes hold of the 3D view
};
class DrawerView {
public:
    virtual void DrawResources(Layer&) const noexcept {}
    virtual void Open(int row,int cls) noexcept=0;                  // the first time since 整备 opened
    // One frame: its data followed, its own keys (LT / RT, X, PgUp / PgDn), the 3D view turned.
    virtual void Frame(const DrawerKeys& k) noexcept=0;
    virtual void Spots(focus::Spots* out) const noexcept=0;         // what can be pressed; ids from 0, below kShell
    // Where the focus starts (zone -1), and where it enters a zone from another (kNone: by place).
    virtual int Home(int zone) const noexcept=0;
    virtual void Use(int id,float x,float y) noexcept=0;            // x < 0: by a key
    // An arrow on `id`: the spot to go to, kStay (used: a value stepped, the list's end), kNone: by place.
    virtual int Arrow(int /*id*/,int /*dx*/,int /*dy*/) noexcept { return focus::kNone; }
    virtual void Focused(int /*id*/,bool /*byKey*/) noexcept {}     // the focus of this frame
    virtual int Back(int /*id*/) noexcept { return kNoBack; }       // one level back: the spot to go to, kStay, kNoBack
    virtual const wchar_t* BackWord(int /*id*/) const noexcept { return nullptr; }   // Back has a level: what it does
    virtual int TakeFocus() noexcept { return focus::kNone; }       // the page itself moved it (an item opened, a class changed)
    // The question before `id` (a danger spot), its button's word.
    virtual void Ask(int /*id*/,wchar_t* /*text*/,std::size_t /*cap*/,const wchar_t** /*verb*/) const noexcept {}
    virtual bool AskStands(int /*id*/) const noexcept { return true; }           // what that question is about is still there
    virtual int DeleteKey(int /*id*/) const noexcept { return focus::kNone; }   // Del on `id`: the danger spot it stands for
    virtual void Wheel(float /*x*/,float /*y*/,int /*n*/) noexcept {}           // the list under the pointer, nothing else
    // Its text box.
    virtual int SearchBox() const noexcept { return focus::kNone; }             // what / and Tab open
    virtual bool Typing() const noexcept { return false; }
    virtual void Type(const wchar_t* /*chars*/,int /*n*/,bool /*erase*/) noexcept {}
    virtual void EndTyping(bool /*enter*/) noexcept {}
    virtual const wchar_t* Verb(int id) const noexcept=0;           // what Enter / A does to `id` (null: nothing, it is in force)
    virtual bool Steps(int /*id*/) const noexcept { return false; } // left / right change its value
    virtual int Hints(uichrome::Key* out,int most) const noexcept=0;// the page's own keys usable now, at most `most`
    virtual void Build(Layer* base,const focus::Focus& f) const noexcept=0;     // the page, armory_ui.h kY0..kY1
    virtual bool Commit(wchar_t* /*why*/,std::size_t /*cap*/) noexcept { return true; }
    virtual bool Takes(int /*key*/) const noexcept { return false; }// a shell key it uses itself (X)
    virtual bool TakeNote(wchar_t* /*out*/,std::size_t /*cap*/) noexcept { return false; }
    // The rect of the screen the 3D preview shows through (false: none now).
    virtual bool Hole(skin::Rect* /*out*/) const noexcept { return false; }
    // LT / RT step the player's class (the shell writes it; the page follows DrawerKeys::cls), not passed to Frame.
    virtual bool StepsClass() const noexcept { return false; }
    // Edits kept and not written yet (Ctrl+Z writes, then undoes them in one key).
    virtual bool HasPendingEdits() const noexcept { return false; }
protected:
    ~DrawerView()=default;
};

// The player's class, as the game has it.
class Classes {
public:
    virtual int Count() const noexcept=0;
    virtual int Current() const noexcept=0;                // -1: not known now
    virtual const wchar_t* Name(int cls) const noexcept=0;
    virtual bool Use(int cls) noexcept=0;                  // written: true
protected:
    ~Classes()=default;
};

inline constexpr int kClassMost=6,kSystemMost=6;

struct Hub {
    DrawerView* views[kKinds]{};
    Classes* classes=nullptr;
    // 整备 is the screen's own picture (armory.h SetHome): there is no stock menu under it to close to.
    bool home=false;
    bool room=false;      // over the online room: the primary button is 准备
    bool lobby=false;     // over the lobby (no room yet, no mission): the loadout pages alone
    bool ready=false;     // room: this member is ready (the stock handshake)
    const wchar_t* mission=L"";             // what 出击 / the room starts; empty: the block is left out
    const wchar_t* missionDifficulty=L"";
    int localPlayer=-1;                     // split-screen HQ: 0 or 1
    const wchar_t* system[kSystemMost]{};   // the system menu's rows (HubEffects::system)
    int systems=0;
};

struct HubState {
    State screen;                   // open / keys / popup / note
    int drawer=kWeapons;
    int lastEquip=kWeapons;         // the page [武器与外观] opens: kWeapons or kLook
    int lastAssembly=kVehicles;     // the page [支援] opens: kVehicles or kSquads
    ui::Pointer at;
    bool pad=false;                 // the key bar names the pad's buttons
    focus::Focus focus;             // on the page or the bars
    focus::Focus kept[kKinds];      // where each page left it
    bool opened[kKinds]{};
    focus::Focus menu;              // on the menu over it; the page's stays where it was
    int menuFrom=focus::kNone;      // the preset menu's row a question or the name box came from
    Popup menuOf=Popup::none;
    bool outside=false;             // the left button went down beside the menu
    bool eatSlash=false;            // the / that opened the box is not its first character
    bool wasTyping=false;
};

struct HubWords {
    const wchar_t* sortie=L"";
    const wchar_t* ready=L"";
    const wchar_t* unready=L"";
    const wchar_t* next=L"";         // over the mission: 下一个任务 / (the room) 开房者选择的任务
    const wchar_t* hostPick=L"";
    const wchar_t* classFailed=L"!";
};

struct HubEffects {
    Effects fx;
    bool sortie=false;          // the mission select asked (the screen closed)
    bool ready=false;           // 准备 / 取消准备 in the room (the screen stays)
    bool classChanged=false;    // Classes::Use wrote a class this frame
    bool nextPlayer=false;      // edit the other local player (this page's edits written)
    bool roomCopy=false,roomPaste=false;
    int system=-1;              // a row of the system menu
    Cue cue=Cue::none;          // what the frame did, to hear
};

// ---- layout ----------------------------------------------------------------------------------------------------------
namespace geo {
inline constexpr int kTabs=5;
inline constexpr skin::Rect kTopTab[kTabs]={{48,14,152,72},{156,14,362,72},{366,14,476,72},{480,14,574,72},{578,14,674,72}};
inline constexpr skin::Rect kPreset{688,20,928,64};
inline constexpr skin::Rect kUndo{936,20,1036,64};
inline constexpr skin::Rect kOffer{1044,20,1184,64};
inline constexpr skin::Rect kMission{1196,10,1588,72};
inline constexpr skin::Rect kPrimary{1612,14,1812,68};
inline constexpr skin::Rect kSystem{1824,14,1872,68};
constexpr skin::Rect PairTab(int i) noexcept { const float x=48.f+284.f*static_cast<float>(i); return skin::Rect{x,ui::kSubY0,x+276.f,ui::kSubY1}; }
inline constexpr float kClassX=632.f,kClassTabX=712.f;
constexpr skin::Rect ClassTab(int i,int n) noexcept {
    const float w=(ui::kX1-kClassTabX)/static_cast<float>(n>0 ? n : 1),x=kClassTabX+w*static_cast<float>(i);
    return skin::Rect{x,ui::kSubY0,x+w,ui::kSubY1};
}
}  // namespace geo
// The shell's own spots.
inline constexpr int kShell=10000;
enum ShellId : int { kTabId=kShell,kPresetId=kShell+10,kUndoId,kOfferId,kMissionId,kPrimaryId,kSystemId,kPairId=kShell+20,kClassId=kShell+30 };
inline constexpr unsigned char kZoneBar=100,kZoneSub=101;

// The pages in Q / E's order; kMap is the mission select, not a page of ours.
inline constexpr int kMap=kKinds;
inline constexpr int kOrder[]={kRoom,kWeapons,kLook,kVehicles,kSquads,kBase,kMap};
constexpr int WorkspaceOf(int kind) noexcept {
    return kind==kRoom ? 0 : kind==kVehicles || kind==kSquads ? 2 : kind==kBase ? 3 : kind==kMap ? 4 : 1;
}
constexpr bool PageThere(const Hub& hub,int kind) noexcept {
    if(kind==kMap)return !hub.lobby;
    return kind>=0 && kind<kKinds && hub.views[kind] && !(hub.lobby && (kind==kRoom || kind==kBase));
}
constexpr int FirstPage(const Hub& hub) noexcept {
    if(PageThere(hub,kWeapons))return kWeapons;
    for(int k=0;k<kKinds;++k)if(PageThere(hub,k))return k;
    return -1;
}
inline int CurrentClass(const Hub& h) noexcept { return h.classes ? h.classes->Current() : -1; }
inline int ClassCount(const Hub& h) noexcept {
    const int n=h.classes ? h.classes->Count() : 0;
    return n<0 ? 0 : n>kClassMost ? kClassMost : n;
}
constexpr bool OwnPage(int kind) noexcept { return kind==kWeapons || kind==kLook; }

namespace detail {
using armory::detail::Clamp;
using armory::detail::Pressed;
using armory::detail::Wrap;

inline void OpenPage(HubState& h,const Hub& hub,int kind,int row) noexcept {
    if(kind<0 || kind>=kKinds || !hub.views[kind])return;
    if(OwnPage(kind))h.lastEquip=kind;
    else if(kind==kVehicles || kind==kSquads)h.lastAssembly=kind;
    h.drawer=kind;
    h.focus=h.kept[kind];
    h.focus.Let();
    if(!h.opened[kind]){hub.views[kind]->Open(row,CurrentClass(hub));h.opened[kind]=true;h.focus=focus::Focus{};}
}
// The page's edits written (false: refused, the reason on the note).
inline bool CommitView(State& s,DrawerView& v) noexcept {
    wchar_t why[kTextMost]{};
    if(v.Commit(why,kTextMost))return true;
    Note(s,why[0] ? why : L"!");
    return false;
}
// To page `kind` (kMap: the mission select asked, the screen closed), this page's edits written first.
inline void GoTo(HubState& h,const Hub& hub,int kind,HubEffects* e) noexcept {
    if(!PageThere(hub,kind) || kind==h.drawer || !CommitView(h.screen,*hub.views[h.drawer]))return;
    if(kind==kMap){e->sortie=true;Close(h.screen);return;}
    OpenPage(h,hub,kind,0);
}
inline void StepPage(HubState& h,const Hub& hub,int d,HubEffects* e) noexcept {
    constexpr int n=static_cast<int>(sizeof(kOrder)/sizeof(kOrder[0]));
    int at=0;
    for(int i=0;i<n;++i)if(kOrder[i]==h.drawer)at=i;
    for(int i=0;i<n;++i){
        at=Wrap(at+d,n);
        if(PageThere(hub,kOrder[at])){GoTo(h,hub,kOrder[at],e);return;}
    }
}
inline void UseClass(HubState& h,const Hub& hub,const HubWords& w,int cls,HubEffects* e) noexcept {
    if(cls<0 || cls>=ClassCount(hub) || cls==CurrentClass(hub))return;
    if(hub.classes->Use(cls))e->classChanged=true;
    else Note(h.screen,w.classFailed);
}
// The primary button: the room's handshake, else the mission select.
inline void Primary(HubState& h,const Hub& hub,HubEffects* e) noexcept {
    if(hub.lobby || !CommitView(h.screen,*hub.views[h.drawer]))return;
    if(hub.room && h.drawer!=kBase){e->ready=true;return;}
    e->sortie=true;
    Close(h.screen);
}
inline void OpenPresets(HubState& h,const Hub& hub,const Presets& ps) noexcept {
    if(!CommitView(h.screen,*hub.views[h.drawer]))return;
    h.screen.popup=Popup::actions;
    h.screen.popupTarget=ps.current;
}
inline void OpenSystem(HubState& h,const Hub& hub) noexcept {
    if(hub.systems>0)h.screen.popup=Popup::system;
}
// What the two bars have to press.
inline void BarSpots(const HubState& h,const Hub& hub,const Presets& ps,focus::Spots* out) noexcept {
    for(int i=0;i<geo::kTabs;++i)
        if((i!=0 || PageThere(hub,kRoom)) && (i!=3 || PageThere(hub,kBase)) && (i!=4 || PageThere(hub,kMap)))out->Add(kTabId+i,geo::kTopTab[i],kZoneBar);
    if(h.drawer==kBase){out->Add(kPrimaryId,geo::kPrimary,kZoneBar);return;}
    out->Add(kPresetId,geo::kPreset,kZoneBar);
    if(ps.canUndo || hub.views[h.drawer]->HasPendingEdits())out->Add(kUndoId,geo::kUndo,kZoneBar);
    if(hub.localPlayer>=0 || ps.roomOffer)out->Add(kOfferId,geo::kOffer,kZoneBar);
    if(!hub.lobby){
        if(hub.mission && hub.mission[0])out->Add(kMissionId,geo::kMission,kZoneBar);
        out->Add(kPrimaryId,geo::kPrimary,kZoneBar);
    }
    if(hub.systems>0)out->Add(kSystemId,geo::kSystem,kZoneBar);
    if(h.drawer==kRoom || h.drawer==kBase)return;
    for(int i=0;i<2;++i)out->Add(kPairId+i,geo::PairTab(i),kZoneSub);
    if(OwnPage(h.drawer))for(int c=0,n=ClassCount(hub);c<n;++c)out->Add(kClassId+c,geo::ClassTab(c,n),kZoneSub);
}
inline void AllSpots(const HubState& h,const Hub& hub,const Presets& ps,focus::Spots* out) noexcept {
    out->n=out->dropped=0;
    BarSpots(h,hub,ps,out);
    hub.views[h.drawer]->Spots(out);
}
inline void UndoNow(HubState& h,const Hub& hub,const Presets& ps,HubEffects* e) noexcept {
    DrawerView& v=*hub.views[h.drawer];
    if((ps.canUndo || v.HasPendingEdits()) && CommitView(h.screen,v))e->fx.op=Op::undo;
}
// The page's own first place for the focus.
inline void ToPage(HubState& h,const DrawerView& v) noexcept { h.focus.id=v.Home(-1); }
inline void UseBars(HubState& h,const Hub& hub,const Presets& ps,const HubWords& w,int id,HubEffects* e) noexcept {
    State& s=h.screen;
    DrawerView& v=*hub.views[h.drawer];
    const auto to=[&](int kind) noexcept { if(kind==h.drawer)ToPage(h,v);else GoTo(h,hub,kind,e); };
    if(id>=kClassId){UseClass(h,hub,w,id-kClassId,e);return;}
    if(id>=kPairId){const bool own=OwnPage(h.drawer);to(id==kPairId ? (own ? kWeapons : kVehicles) : own ? kLook : kSquads);return;}
    if(id<kTabId+geo::kTabs){
        const int i=id-kTabId;
        if(i==WorkspaceOf(h.drawer))ToPage(h,v);
        else to(i==0 ? kRoom : i==1 ? h.lastEquip : i==2 ? h.lastAssembly : i==3 ? kBase : kMap);
        return;
    }
    switch(id){
    case kPresetId:OpenPresets(h,hub,ps);break;
    case kUndoId:UndoNow(h,hub,ps,e);break;
    case kOfferId:
        if(!CommitView(s,v))break;
        if(hub.localPlayer>=0)e->nextPlayer=true;
        else e->fx.op=Op::takeRoom;
        break;
    case kMissionId:to(kMap);break;
    case kPrimaryId:Primary(h,hub,e);break;
    case kSystemId:OpenSystem(h,hub);break;
    default:break;
    }
}
inline bool Fresh(const State& s,const Input& in,int k) noexcept { return in.held[k] && !s.prev[k]; }
// The mouse on `all`: the focus follows it while no button is down; the spot pressed and let go on: its id.
inline int Mouse(focus::Focus& f,const focus::Spots& all,const State& s,const ui::Pointer& at,const Input& in) noexcept {
    const focus::Spot* under=in.pointer ? all.At(in.x,in.y) : nullptr;
    if(Fresh(s,in,kMouseLeft)){
        f.pressed=under && f.To(under) ? under->id : focus::kNone;
        f.over=f.pressed!=focus::kNone;
        return focus::kNone;
    }
    if(in.held[kMouseLeft]){f.over=f.pressed!=focus::kNone && under && under->id==f.pressed;return focus::kNone;}
    const int was=f.pressed;
    f.pressed=focus::kNone;f.over=false;
    if(was!=focus::kNone)return under && under->usable && under->id==was ? was : focus::kNone;
    if(at.moved)f.To(under);
    return focus::kNone;
}
// Page control `id` fired: a danger one asks first.
inline void Fire(HubState& h,const Hub& hub,const Presets& ps,const HubWords& hw,const focus::Spots& all,int id,float x,float y,HubEffects* e) noexcept {
    const focus::Spot* spot=all.Find(id);
    if(!spot || !spot->usable)return;
    DrawerView& v=*hub.views[h.drawer];
    if(id>=kShell)UseBars(h,hub,ps,hw,id,e);
    else if(spot->danger){
        wchar_t text[kTextMost]{};
        const wchar_t* verb=L"";
        v.Ask(id,text,kTextMost,&verb);
        popup::Ask(h.screen,id,text,verb);
    }else v.Use(id,x,y);
    e->cue=Cue::confirm;
}
// A frame of the menu over the page; the page hears nothing.
inline void MenuFrame(HubState& h,const Hub& hub,const Presets& ps,const Words& w,const Input& in,HubEffects* e) noexcept {
    State& s=h.screen;
    DrawerView& v=*hub.views[h.drawer];
    popup::Check(s,ps);
    if(s.popup==Popup::ask && s.ask>=0 && !v.AskStands(s.ask))s.popup=Popup::none;   // what it was about is gone: so is the question
    if(s.popup==Popup::none){h.menuOf=Popup::none;return;}
    focus::Focus& f=h.menu;
    if(s.popup!=h.menuOf){
        f=focus::Focus{};
        f.id=s.popup==Popup::actions && h.menuFrom!=focus::kNone ? h.menuFrom : popup::Home(s,ps);
        if(s.popup==Popup::actions)h.menuFrom=focus::kNone;
        h.menuOf=s.popup;
        h.outside=false;
    }
    focus::Spots all;
    popup::Spots(s,ps,hub.systems,&all);
    focus::Settle(f,all,popup::Home(s,ps));
    if(s.popup==Popup::rename)popup::Type(s,in,Pressed(s,in,kBackspace));
    int fired=Mouse(f,all,s,h.at,in);
    const bool beside=in.pointer && !popup::Inside(s,hub.systems,in.x,in.y);
    bool back=Fresh(s,in,kCancel) || Fresh(s,in,kMouseRight);
    if(Fresh(s,in,kMouseLeft))h.outside=beside;
    else if(!in.held[kMouseLeft] && h.outside){h.outside=false;back=back || beside;}
    const int dx=(Pressed(s,in,kRight) ? 1 : 0)-(Pressed(s,in,kLeft) ? 1 : 0),dy=(Pressed(s,in,kDown) ? 1 : 0)-(Pressed(s,in,kUp) ? 1 : 0);
    if(dx && f.id==popup::kName){if(popup::Suggest(s,w,dx))e->cue=Cue::move;}
    else if((dx || dy) && f.To(focus::Beside(all,f.id,dy ? 0 : dx,dy)))e->cue=Cue::move;
    f.key=in.held[kConfirm];
    if(fired==focus::kNone && Fresh(s,in,kConfirm))fired=f.id;
    if(s.popup==Popup::actions)
        for(int d=0;d<kPresetMost;++d)if(Fresh(s,in,kDigit1+d) && d<ps.count && d!=ps.current)fired=popup::kBook+d;
    if(back){popup::Back(s);e->cue=Cue::cancel;}
    else if(all.Usable(fired)){
        if(s.popup==Popup::actions)h.menuFrom=fired;
        popup::Result r;
        popup::Use(s,fired,ps,w,&e->fx,&r);
        e->cue=Cue::confirm;
        if(r.system>=0 && r.system<hub.systems && CommitView(s,v))e->system=r.system;
        if(r.confirmed>=0)v.Use(r.confirmed,-1.f,-1.f);
    }
    if(s.popup==Popup::none){h.menuOf=Popup::none;h.menuFrom=focus::kNone;}
}
// The open text box: characters, Backspace, Enter / Esc / up / down out of it. True: the frame was its.
inline bool TypingFrame(HubState& h,DrawerView& v,const focus::Spots& all,const Input& in,HubEffects* e) noexcept {
    const State& s=h.screen;
    wchar_t chars[ime::kTypedMost]{};
    int n=0;
    for(int i=0;i<in.ntyped && i<ime::kTypedMost;++i){
        const wchar_t c=in.typed[i];
        const bool slash=c==L'/' || c==L'\x3001' || c==L'\xFF0F';
        const bool drop=h.eatSlash && slash;
        if(drop || c>=0x20)h.eatSlash=false;
        if(!drop)chars[n++]=c;
    }
    const bool erase=Pressed(s,in,kBackspace);
    if(n || erase)v.Type(chars,n,erase);
    if(Fresh(s,in,kConfirm)){v.EndTyping(true);e->cue=Cue::confirm;return true;}
    if(Fresh(s,in,kCancel)){v.EndTyping(false);e->cue=Cue::cancel;return true;}
    if(Pressed(s,in,kUp) || Pressed(s,in,kDown)){v.EndTyping(false);return false;}
    if(Fresh(s,in,kMouseLeft) || Fresh(s,in,kMouseRight)){
        const focus::Spot* under=in.pointer ? all.At(in.x,in.y) : nullptr;
        if(!under || under->id!=h.focus.id){v.EndTyping(false);return Fresh(s,in,kMouseRight);}
    }
    return true;
}
}  // namespace detail

// A text box is open: the keyboard's letters, digits and space are characters (armory_keys.h Keyboard).
inline bool Typing(const HubState& h,const Hub& hub) noexcept {
    return h.screen.open && (h.screen.popup==Popup::rename ||
        (h.screen.popup==Popup::none && h.drawer>=0 && h.drawer<kKinds && hub.views[h.drawer] && hub.views[h.drawer]->Typing()));
}
// Opened on page `kind` (-1: the first): the keys held now count as already down.
inline void Open(HubState& h,const Input& in,const Hub& hub,int kind=-1) noexcept {
    h=HubState{};
    armory::Open(h.screen,in);
    h.at.See(in);
    h.pad=in.pad;
    detail::OpenPage(h,hub,PageThere(hub,kind) && kind!=kMap ? kind : FirstPage(hub),0);
}
// Every page anew (the other local player's now), the one shown kept.
inline void Reopen(HubState& h,const Hub& hub) noexcept {
    for(int k=0;k<kKinds;++k){h.opened[k]=false;h.kept[k]=focus::Focus{};}
    detail::OpenPage(h,hub,h.drawer,0);
}

// One UI frame. Nothing happens while closed.
inline HubEffects Step(HubState& h,const Hub& hub,const Presets& ps,const Words& w,const HubWords& hw,const Input& in) noexcept {
    using namespace detail;
    HubEffects e;
    State& s=h.screen;
    if(!s.open)return e;
    if(!PageThere(hub,h.drawer) || h.drawer==kMap){
        const int first=FirstPage(hub);
        if(first<0)return e;
        OpenPage(h,hub,first,0);
    }
    if(s.noteFrames>0 && --s.noteFrames==0)s.note[0]=0;
    h.at.See(in);
    h.pad=in.pad;
    if(h.wasTyping)   // the box closed: a letter still down does not become a shortcut
        for(int k=0;k<kKeyCount;++k)s.prev[k]=s.prev[k] || (in.held[k] && !Typing(h,hub));
    h.wasTyping=Typing(h,hub);
    // Every way out: the keys latched (the key that opened a page does not fire in it), the page's note said, the focus
    // on something of what is shown now.
    struct Done {
        HubState& h;const Hub& hub;const Presets& ps;const Input& in;
        ~Done() {
            armory::Latch(h.screen,in);
            DrawerView& v=*hub.views[h.drawer];
            wchar_t note[kTextMost]{};
            if(v.TakeNote(note,kTextMost) && note[0])Note(h.screen,note);
            focus::Spots all;
            AllSpots(h,hub,ps,&all);
            const int to=v.TakeFocus();
            if(all.Usable(to))h.focus.id=to;
            focus::Settle(h.focus,all,v.Home(-1));
            if(h.screen.popup!=Popup::none)h.focus.Let();
            else h.focus.key=in.held[kConfirm];
            if(h.focus.id<kShell)h.kept[h.drawer]=h.focus;
        }
    } done{h,hub,ps,in};
    DrawerView& v=*hub.views[h.drawer];
    if(Fresh(s,in,kToggle) && !Typing(h,hub)){
        const bool menu=s.popup!=Popup::none;
        s.popup=h.menuOf=Popup::none;
        if(hub.home){if(!menu)OpenSystem(h,hub);}
        else if(CommitView(s,v)){e.fx.close=true;Close(s);}
        return e;
    }
    if(s.popup!=Popup::none){MenuFrame(h,hub,ps,w,in,&e);return e;}
    focus::Spots all;
    AllSpots(h,hub,ps,&all);
    focus::Settle(h.focus,all,v.Home(-1));
    if(v.Typing() && TypingFrame(h,v,all,in,&e))return e;
    DrawerKeys k;
    k.in=&in;
    for(int i=0;i<kKeyCount;++i)k.press[i]=Pressed(s,in,i);
    k.cls=CurrentClass(hub);
    k.free=!in.pointer || !all.At(in.x,in.y);
    // --- the shell's keys ---
    if(k.press[kNextPlayer] && hub.localPlayer>=0){if(CommitView(s,v))e.nextPlayer=true;return e;}
    if(k.press[kRoomCopy]){e.roomCopy=true;return e;}
    if(k.press[kRoomPaste]){e.roomPaste=true;return e;}
    if(const int d=(k.press[kTabNext] ? 1 : 0)-(k.press[kTabPrev] ? 1 : 0)){StepPage(h,hub,d,&e);e.cue=Cue::move;return e;}
    for(int d=0;d<kPresetMost;++d)
        if(k.press[kDigit1+d] && d<ps.count && CommitView(s,v)){e.fx.op=Op::switchTo;e.fx.index=d;}
    if(k.press[kStore] && !v.Takes(kStore) && ps.current>=0 && CommitView(s,v)){e.fx.op=Op::store;e.fx.index=ps.current;}
    if(k.press[kUndo])UndoNow(h,hub,ps,&e);
    if(k.press[kPresetMenu])OpenPresets(h,hub,ps);
    else if(k.press[kSortie] && e.fx.op==Op::none)Primary(h,hub,&e);
    if(e.fx.op!=Op::none || s.popup!=Popup::none || !s.open || e.ready || e.sortie){e.cue=Cue::confirm;return e;}
    if(k.press[kSearch] && v.SearchBox()!=focus::kNone){
        h.focus.To(all.Find(v.SearchBox()));
        v.Use(v.SearchBox(),-1.f,-1.f);
        h.eatSlash=true;
        TypingFrame(h,v,all,in,&e);
        e.cue=Cue::confirm;
        return e;
    }
    if(v.StepsClass()){
        const int d=(k.press[kSubNext] ? 1 : 0)-(k.press[kSubPrev] ? 1 : 0),n=ClassCount(hub),cur=CurrentClass(hub);
        k.press[kSubNext]=k.press[kSubPrev]=false;
        if(d && n>1 && cur>=0){UseClass(h,hub,hw,Wrap(cur+d,n),&e);e.cue=Cue::move;}
        k.cls=CurrentClass(hub);
    }
    // --- the page's upkeep and own keys; what it shows now ---
    v.Frame(k);
    AllSpots(h,hub,ps,&all);
    if(const int to=v.TakeFocus();all.Usable(to))h.focus.To(all.Find(to));
    focus::Settle(h.focus,all,v.Home(-1));
    // --- the wheel: the list under the pointer; the focus stays under the pointer ---
    if(in.wheel && in.pointer && !in.held[kMouseLeft]){
        v.Wheel(in.x,in.y,in.wheel);
        AllSpots(h,hub,ps,&all);
        const focus::Spot* under=all.At(in.x,in.y);
        if(under && under->zone==h.focus.zone)h.focus.To(under);
        focus::Settle(h.focus,all,v.Home(-1));
    }
    // --- the focus ---
    bool byKey=false;
    const int clicked=Mouse(h.focus,all,s,h.at,in);
    const int dx=(k.press[kRight] ? 1 : 0)-(k.press[kLeft] ? 1 : 0),dy=(k.press[kDown] ? 1 : 0)-(k.press[kUp] ? 1 : 0);
    if((dx || dy) && h.focus.id!=focus::kNone){
        const int ax=dy ? 0 : dx,to=h.focus.id<kShell ? v.Arrow(h.focus.id,ax,dy) : focus::kNone;
        byKey=true;
        if(to==kStay)e.cue=Cue::move;
        else if(to!=focus::kNone){
            v.Focused(to,true);
            AllSpots(h,hub,ps,&all);
            if(h.focus.To(all.Find(to)))e.cue=Cue::move;
        }else{
            const bool fresh=(ax && Fresh(s,in,ax>0 ? kRight : kLeft)) || (dy && Fresh(s,in,dy>0 ? kDown : kUp));
            const focus::Spot* next=focus::Beside(all,h.focus.id,ax,dy);
            if(next && next->zone!=h.focus.zone){
                if(!fresh)next=nullptr;   // held: to the end of the column, not on into the next
                else if(next->id<kShell){
                    const focus::Spot* home=all.Find(v.Home(next->zone));
                    const skin::Rect& a=h.focus.at;
                    if(home && home->usable && home->zone==next->zone &&
                       (ax>0 ? home->r.x0>=a.x1-1.f : ax<0 ? home->r.x1<=a.x0+1.f : dy>0 ? home->r.y0>=a.y1-1.f : home->r.y1<=a.y0+1.f))next=home;
                }
            }
            if(h.focus.To(next))e.cue=Cue::move;
        }
    }
    if(h.focus.id<kShell)v.Focused(h.focus.id,byKey);
    // --- what fired ---
    if(clicked!=focus::kNone)Fire(h,hub,ps,hw,all,clicked,in.x,in.y,&e);
    else if(k.press[kConfirm])Fire(h,hub,ps,hw,all,h.focus.id,-1.f,-1.f,&e);
    else if(k.press[kDelete]){
        const int del=v.DeleteKey(h.focus.id);
        if(del!=focus::kNone)v.Focused(h.focus.id,true);   // the one in focus is the one it is about, the pointer having put it there too
        Fire(h,hub,ps,hw,all,del,-1.f,-1.f,&e);
    }
    else if(k.press[kCancel] || (k.press[kMouseRight] && in.pointer)){
        const int to=v.Back(h.focus.id);
        if(to>=0){h.focus.id=to;h.focus.at=skin::Rect{};}
        if(to!=kNoBack){e.cue=Cue::cancel;return e;}
        if(!k.press[kCancel])return e;
        e.cue=Cue::cancel;
        if(hub.home)OpenSystem(h,hub);
        else if(CommitView(s,v)){e.fx.close=true;Close(s);}
    }
    return e;
}

// ---- the picture -----------------------------------------------------------------------------------------------------
namespace detail {
inline void DrawTopBar(Layer& b,const HubState& h,const Hub& hub,const Presets& ps,const HubWords& hw,const focus::Spots& all) noexcept {
    const focus::Focus& f=h.focus;
    b.quads.Box(skin::Rect{-2000.f,0,skin::kWidth+2000.f,ui::kBar.y1},0xB0080C10u);
    ui::Divider(b,-2000.f,skin::kWidth+2000.f,ui::kBar.y1);
    const wchar_t* const tab[geo::kTabs]={EDF_TR(L"房间"),EDF_TR(L"武器与外观"),EDF_TR(L"支援"),EDF_TR(L"基地"),EDF_TR(L"地图")};
    for(int i=0;i<geo::kTabs;++i)
        if(all.Find(kTabId+i))ui::Tab(b,geo::kTopTab[i],tab[i],i==WorkspaceOf(h.drawer),f.Of(kTabId+i),ui::kHead);
    if(h.drawer==kBase){
        ui::Button(b,geo::kPrimary,EDF_TR(L"前往世界地图"),ui::Kind::primary,f.Of(kPrimaryId),true,ui::kBody);
        return;
    }
    {
        wchar_t name[kTextMost]{};
        const bool have=ps.current>=0 && ps.current<ps.count;
        if(have)_snwprintf_s(name,kTextMost,_TRUNCATE,L"%d  %ls",ps.current+1,ps.names[ps.current]);
        else CopyText(name,kTextMost,EDF_TR(L"未存为方案"));
        const skin::Rect r=geo::kPreset;
        ui::Button(b,r,nullptr,ui::Kind::ghost,f.Of(kPresetId));
        const float right=r.x1-34.f;
        int tag=-1;
        if(have && ps.modified)tag=ui::Say(b,EDF_TR(L"已改"),right,ui::MidY(r),ui::kSmall,ui::kAmber,Align::right,80.f);
        b.GiveWay(ui::Say(b,name,r.x0+14.f,ui::MidY(r),ui::kLabel,skin::kText,Align::left,right-r.x0-14.f),tag,10.f);
        const float cx=r.x1-18.f,cy=ui::MidY(r);
        b.quads.Add(cx-6.f,cy-3.f,cx+6.f,cy-3.f,cx,cy+4.f,cx,cy+4.f,skin::kTextDim,skin::kTextDim,skin::kTextDim,skin::kTextDim);
    }
    if(all.Find(kUndoId))ui::Button(b,geo::kUndo,EDF_TR(L"撤回"),ui::Kind::ghost,f.Of(kUndoId));
    if(all.Find(kOfferId))
        ui::Button(b,geo::kOffer,hub.localPlayer==1 ? EDF_TR(L"2P · 换 1P") : hub.localPlayer==0 ? EDF_TR(L"1P · 换 2P") : EDF_TR(L"收下队友方案"),
                   ui::Kind::ghost,f.Of(kOfferId));
    if(all.Find(kMissionId)){
        const skin::Rect r=geo::kMission;
        ui::Button(b,r,nullptr,ui::Kind::ghost,f.Of(kMissionId));
        wchar_t over[kTextMost]{};
        if(hub.missionDifficulty && hub.missionDifficulty[0])
            _snwprintf_s(over,kTextMost,_TRUNCATE,L"%ls · %ls",hub.room ? hw.hostPick : hw.next,hub.missionDifficulty);
        else CopyText(over,kTextMost,hub.room ? hw.hostPick : hw.next);
        ui::Say(b,over,r.x0+14.f,r.y0+17.f,ui::kSmall,skin::kTextDim,Align::left,r.W()-28.f);
        ui::Say(b,hub.mission,r.x0+14.f,r.y0+42.f,ui::kBody,skin::kText,Align::left,r.W()-28.f);
    }
    if(all.Find(kPrimaryId))
        ui::Button(b,geo::kPrimary,!hub.room ? hw.sortie : hub.ready ? hw.unready : hw.ready,
                   hub.room && hub.ready ? ui::Kind::ghost : ui::Kind::primary,f.Of(kPrimaryId),true,ui::kHead);
    if(all.Find(kSystemId)){
        const skin::Rect r=geo::kSystem;
        ui::Button(b,r,nullptr,ui::Kind::ghost,f.Of(kSystemId));
        for(int i=-1;i<=1;++i){
            const float cy=ui::MidY(r)+8.f*static_cast<float>(i);
            b.quads.Box(skin::Rect{ui::MidX(r)-11.f,cy-1.5f,ui::MidX(r)+11.f,cy+1.5f},skin::kText);
        }
    }
}
// The tab's two pages filled, side by side; the classes words under a line, their name before them: three kinds of tab,
// three looks.
inline void DrawSubBar(Layer& b,const HubState& h,const Hub& hub) noexcept {
    if(h.drawer==kRoom || h.drawer==kBase)return;
    const bool own=OwnPage(h.drawer);
    const wchar_t* const pair[2]={own ? EDF_TR(L"武器") : EDF_TR(L"载具"),own ? EDF_TR(L"护甲与外观") : EDF_TR(L"小队")};
    const int second=own ? kLook : kSquads;
    for(int i=0;i<2;++i)ui::Chip(b,geo::PairTab(i),pair[i],(h.drawer==second)==(i==1),h.focus.Of(kPairId+i),ui::kBody);
    if(!own)return;
    ui::Say(b,EDF_TR(L"兵种"),geo::kClassX,(ui::kSubY0+ui::kSubY1)*0.5f,ui::kLabel,skin::kTextDim,Align::left,geo::kClassTabX-geo::kClassX-8.f);
    for(int c=0,n=ClassCount(hub);c<n;++c)
        ui::Tab(b,geo::ClassTab(c,n),hub.classes->Name(c),c==CurrentClass(hub),h.focus.Of(kClassId+c),ui::kLabel);
}
inline void DrawStatus(Layer& b,const StatusLines& st) noexcept {
    if(st.n<=0)return;
    const skin::Rect r=ui::kStatus;
    const float w=(r.W()-ui::kGap*static_cast<float>(st.n-1))/static_cast<float>(st.n);
    for(int i=0;i<st.n;++i)
        ui::Say(b,st.text[i],r.x0+(w+ui::kGap)*static_cast<float>(i),ui::MidY(r),ui::kLabel,st.warn[i] ? kStatusWarn : skin::kTextDim,Align::left,w);
}
// `k` as the device in use has it (no key of it: nothing).
inline void AddKey(Chrome& c,uichrome::Key k,bool pad) noexcept {
    for(int i=0;i<2;++i)(pad ? k.kbd[i] : k.pad[i])=nullptr;
    if(uichrome::Present(pad ? k.pad[0] : k.kbd[0]))c.Add(k);
}
}  // namespace detail

inline void Build(const HubState& h,const Hub& hub,const Presets& ps,const Words& w,const HubWords& hw,
                  const StatusLines* status,View* out) noexcept {
    using uichrome::Caps;
    out->Clear();
    const State& s=h.screen;
    if(!s.open || h.drawer<0 || h.drawer>=kKinds || !hub.views[h.drawer])return;
    out->open=true;
    Layer& b=out->layer[0];
    const DrawerView& v=*hub.views[h.drawer];
    focus::Spots all;
    detail::AllSpots(h,hub,ps,&all);
    ui::Backdrop(b);
    v.Build(&b,h.focus);
    detail::DrawTopBar(b,h,hub,ps,hw,all);
    v.DrawResources(b);
    detail::DrawSubBar(b,h,hub);
    if(status)detail::DrawStatus(b,*status);
    Chrome& c=out->chrome;
    c.bottom=true;
    c.at=b.quads.n;
    const auto key=[&](const uichrome::Key& k) noexcept { detail::AddKey(c,k,h.pad); };
    if(s.popup!=Popup::none){
        const bool name=s.popup==Popup::rename && h.menu.id==popup::kName;
        key(Caps(EDF_TR(L"确定"),L"A",nullptr,L"Enter",nullptr));
        if(name && w.nsuggest>0)key(Caps(EDF_TR(L"换候选名"),L"\x2190",L"\x2192",L"\x2190",L"\x2192"));
        if(s.popup==Popup::actions && ps.count>1)key(Caps(EDF_TR(L"换方案"),nullptr,nullptr,L"1\x2013\x38",nullptr));
        key(Caps(EDF_TR(L"返回"),L"B",nullptr,L"Esc",nullptr,true));
        popup::Build(s,h.menu,ps,w,hub.system,hub.systems,&out->layer[1]);
        return;
    }
    if(v.Typing()){
        key(Caps(v.Verb(h.focus.id),L"A",nullptr,L"Enter",nullptr));
        key(Caps(EDF_TR(L"取消输入"),L"B",nullptr,L"Esc",nullptr,true));
        if(s.note[0])DrawToast(out->layer[1],s.note,s.noteWarn);
        return;
    }
    const bool page=h.focus.id<kShell;
    if(all.Usable(h.focus.id)){
        const wchar_t* verb=page ? v.Verb(h.focus.id) : h.focus.id==kClassId+CurrentClass(hub) ? nullptr : EDF_TR(L"确定");
        if(verb && *verb)key(Caps(verb,L"A",nullptr,L"Enter",nullptr));
        if(page && v.Steps(h.focus.id))key(Caps(EDF_TR(L"调整"),L"\x2190",L"\x2192",L"\x2190",L"\x2192"));
        const int del=page ? v.DeleteKey(h.focus.id) : focus::kNone;
        if(all.Usable(del)){
            wchar_t text[kTextMost]{};
            const wchar_t* what=L"";
            v.Ask(del,text,kTextMost,&what);
            key(Caps(what,nullptr,nullptr,L"Del",nullptr));
        }
    }
    uichrome::Key keys[uichrome::kMostKeys];
    const int nh=v.Hints(keys,uichrome::kMostKeys-5);
    for(int i=0;i<nh;++i)key(keys[i]);
    key(Caps(EDF_TR(L"换页"),L"LB",L"RB",L"Q",L"E"));
    if(h.drawer!=kBase)key(Caps(EDF_TR(L"方案"),L"Y",nullptr,L"F",nullptr));
    const wchar_t* back=v.BackWord(h.focus.id);
    if(!back)back=hub.home ? EDF_TR(L"系统菜单") : EDF_TR(L"关闭");
    key(Caps(back,L"B",nullptr,L"Esc",nullptr,true));
    if(s.note[0])DrawToast(out->layer[1],s.note,s.noteWarn);
}

}  // namespace crew::armory::nav
