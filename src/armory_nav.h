#pragma once
// 出击准备 hub (docs/plan-2026-11-28-armory-redesign.md §2 / §3, the design boards Main.dc.html / Flow.dc.html), pure:
// no game, no Windows, no D3D. One screen shows everything at once: the top bar (title, preset chips, the sortie
// button), the class buttons (one click changes the player's class: there is no "browse another class" any more), the
// player's own 3D preview, and card rows for the weapons of the current class, the support squads, the vehicles (with
// the look card, and in the room the 对战 card); a one-line notice and a bottom bar listing only the keys usable now.
// The top / bottom bars are the shared ones (src/ui_chrome.h, View::chrome): the top bar also says the mission 出击
// starts (Hub::mission; the room: the host's pick).
// A card opens its drawer (DrawerView: the weapons, squads, vehicles / mech, look drawers, each drawn its own way over a
// pure edit interface: weapon_page_logic.h, support_edit_logic.h, armory_look_logic.h) over the hub; B closes the
// drawer (its edits committed, no save prompt) back to the card it came from. The cards read their rows from Cards.
//
// Keys (Flow.dc.html), edge-triggered as armory_logic.h's:
//   cursor         arrows / pad D-pad / left stick (the runtime maps the stick onto the arrows), W / S; in the hub A / D
//                  (the keyboard's kAltPrev / kAltNext) too
//   confirm        Enter / A: a class button changes the class, a card opens its drawer
//   back           Esc / B, a right click on nothing: the drawer closes; on the hub the screen closes (the runtime
//                  decides where to: the HQ's mission map, the room's lobby)
//   presets        Y / F the preset popup (更新方案 / 另存为新方案 / 撤销 / ...), X / R 更新方案, 1..8 switch, a click on
//                  a chip (right click: its popup); the current preset's name says 已修改 when what is in force is not
//                  it (src/armory_edit.h: every change takes effect at once, a preset is a snapshot)
//   undo           Ctrl+Z (hub and drawers; a drawer's kept edits are written first, then undone with the rest)
//   sections       LB / RB: the hub's card rows; in a drawer what the drawer says (its bottom bar)
//   class          LT / RT: the previous / next class, written at once (the hub, the look drawer: StepsClass); the
//                  weapons drawer has them as its slot, the squad / vehicle drawers as their 3D view's camera
//   preview        the right stick / dragging the preview turns the player's model (Spin)
//   sortie         Space / START: the mission select (the 任务 tab is gone)
//   search         typing a character no key above uses (or Tab) opens the weapons drawer with its search box
// The weapons / look drawers show one class (DrawerKeys::cls, the player's, every frame): LT / RT in the look drawer
// writes the class (Classes::Use) and the drawer follows; refused, it stays and says why.
#include "armory_logic.h"
#include "room_view_logic.h"
#include <cwchar>

namespace crew::armory::nav {

// The drawers / workspaces (the order of armory_tabs.h's first five tabs).
enum Kind : int { kWeapons, kSquads, kVehicles, kLook, kRoom, kKinds };
// A kind's cards on the hub: how many for the player's class `cls` (-1 not known), and card `row` as a line.
class Cards {
public:
    virtual int Count(int cls) const noexcept=0;
    virtual void CardLine(int cls,int row,Line* out) const noexcept=0;
    // The colour swatches the card shows (the look card: the worn outfit's colours), at most `most`.
    virtual int Swatches(int /*cls*/,std::uint32_t* /*out*/,int /*most*/) const noexcept { return 0; }
protected:
    ~Cards()=default;
};
inline constexpr int kHintsShown=6;

// A drawer (the design boards Weapons / Squad / Vehicle.dc.html, Main.dc.html's look card): it keeps its own cursor and
// picture over the edit interface it changes. The hub runs the shell round it (the popup, Ctrl+Z, 1..8, Y / F, the
// sortie, closing; LT / RT the class when StepsClass), the view the rest.
struct DrawerKeys {
    const Input* in=nullptr;
    bool press[kKeyCount]{};    // went down this frame
    int cls=-1;                 // the player's class now (-1 not known)
};
class DrawerView {
public:
    virtual void Open(int row,int cls) noexcept=0;                  // opened from card `row`, the player`s class `cls`
    // One frame. True: it took the frame's Cancel (its search cleared, a level inside it left).
    virtual bool Frame(const DrawerKeys& k) noexcept=0;
    virtual void Build(Layer* base) const noexcept=0;               // everything but the bottom bar and the popup
    // The bottom bar (src/ui_chrome.h): the keys usable now, at most `most`.
    virtual int Hints(uichrome::Key* out,int most) const noexcept=0;
    virtual bool Commit(wchar_t* /*why*/,std::size_t /*cap*/) noexcept { return true; }
    virtual bool Typing() const noexcept { return false; }          // its search box: the shell's keys are off
    virtual bool Takes(int /*key*/) const noexcept { return false; }// a shell key it uses itself (X: favourite / add)
    virtual void Search(const wchar_t* /*chars*/,int /*n*/) noexcept {}   // typed on the hub: its search with these
    virtual bool TakeNote(wchar_t* /*out*/,std::size_t /*cap*/) noexcept { return false; }
    // The rect of the screen the 3D preview shows through (false: none now).
    virtual bool Hole(skin::Rect* /*out*/) const noexcept { return false; }
    // LT / RT step the player's class (the hub writes it; the view follows DrawerKeys::cls), not passed to Frame.
    virtual bool StepsClass() const noexcept { return false; }
    // Optional sub-bar request to switch directly to another workspace/view (e.g. kWeapons <-> kLook, kVehicles <-> kSquads).
    virtual int TakeSwitch() noexcept { return -1; }
    // Optional sub-bar request to change the player's class directly (e.g. clicking a class chip in [装备]).
    virtual int TakeClass() noexcept { return -1; }
    // True when the view holds uncommitted edits (so Ctrl+Z commits then immediately undoes in one keystroke).
    virtual bool HasPendingEdits() const noexcept { return false; }
protected:
    ~DrawerView()=default;
};

// Every drawer's title (the one heading the design boards draw: Squad / Vehicle.dc.html `.bar`, Weapons.dc.html's
// panel head): the title, under it the path / subtitle, the right end a summary. `bar`: a full-screen drawer's beige bar
// across the top (dark ink); else a side drawer's head over its own dark panel (light ink) in `area`.
struct Heading {
    const wchar_t* title=nullptr;
    const wchar_t* path=nullptr;    // under the title (null: none)
    const wchar_t* right=nullptr;   // right-aligned at the end (null: none)
    float width=460;                // the title's and the path's room (a drawer's own controls sit past it)
};
// The path under a drawer's title: 出击准备 › <title>.
inline void HeadingPath(const wchar_t* hub,const wchar_t* title,wchar_t* out,std::size_t cap) noexcept {
    _snwprintf_s(out,cap,_TRUNCATE,L"%ls \x203A %ls",hub ? hub : L"",title ? title : L"");
}
inline constexpr skin::Rect kHeadingBar{0,0,skin::kWidth,80};
inline void DrawHeading(Layer& b,const skin::Rect& area,const Heading& h,bool bar) noexcept {
    const float x=area.x0+(bar ? 48.f : 40.f),x1=area.x1-(bar ? 48.f : 40.f),w=x1-x;
    const uiskin::Palette pal=uiskin::PaletteOf(uiskin::Current().set);
    const std::uint32_t ink=bar ? pal.barInk : skin::kText,dim=skin::kTextDim;
    if(bar)b.quads.Vertical(area,pal.barTop,pal.barBottom);
    const float titleSize=bar ? 30.f : 32.f,pathSize=bar ? 17.f : 20.f;
    const float titleY=area.y0+(bar ? 10.f : 22.f),pathY=area.y0+(bar ? 48.f : 70.f);
    const float room=h.width<w ? h.width : w;
    if(h.title)b.Say(h.title,x,titleY,titleSize,ink,Align::left,true,room);
    if(h.path)b.Say(h.path,x,pathY,pathSize,dim,Align::left,false,room);
    if(h.right)b.Say(h.right,x1,area.y0+(bar ? 26.f : 22.f),20,ink,Align::right,true,w-room-24);
}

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

struct Hub {
    const Cards* cards[kKinds]{};  // each kind's cards (null: none)
    DrawerView* views[kKinds]{};   // each kind's drawer (null: its cards open nothing)
    Classes* classes=nullptr;
    bool pvp=false;       // the room: a 对战 card, the room's layout (Room.dc.html: the member column on the right)
    bool flatShell=false; // unified 4-workspace command shell (房间 / 装备 / 装配 / 地图) across top bar y=0..80
    bool preview=false;   // the 3D preview is on (the hub leaves its hole)
    // The room's guest (阶段 5): ≡ / Space / the top bar's button say 准备 (HubEffects::arm) instead of the sortie, a
    // 「开房者选的关」 card opens the mission select (the host's pick, read-only there).
    bool guest=false;
    bool armed=false;                           // this guest's 准备 now (the button says 取消准备)
    const roomview::Panel* room=nullptr;        // the member column, the start conditions, the host's rules (room only)
    // The top bar's mission block: what 出击 / the room starts (worldmapui::NextMission: 「任务名 · 地名」, 「难度 X」;
    // the room: the host's pick). Empty: the block is left out.
    const wchar_t* mission=L"";
    const wchar_t* missionDifficulty=L"";
    int localPlayer=-1;    // split-screen HQ: 0 or 1. No switch in a room or at a solo HQ.
};

enum Section : int { kClassRow, kWeaponCards, kSquadCards, kVehicleCards, kSections };
inline constexpr int kClassMost=6;
inline constexpr int kVisible[kSections]={kClassMost,3,3,4};
inline constexpr int kVisibleRoom[kSections]={kClassMost,3,3,3};   // the cards narrower: the member column beside them
inline int VisibleOf(const Hub& h,int section) noexcept {
    return section<0 || section>=kSections ? 0 : h.pvp ? kVisibleRoom[section] : kVisible[section];
}

enum class Special : std::uint8_t { none,look,pvp,select };
struct Card { int kind=-1; int row=0; Special special=Special::none; };

// The hub preview's turn from the front camera, radians (pitch > 0: more from above).
struct Spin { float yaw=0,pitch=0; };
inline constexpr float kSpinPitchMin=-0.35f,kSpinPitchMax=1.2f;
inline constexpr float kSpinRadPerUnit=0.008f,kSpinStickRad=2.4f;   // preview_camera.h kLookRadPerUnit / kLookStickRad

struct HubState {
    State screen;                   // open / keys / popup / note; in a drawer its column / cursor (tab 0)
    int section=kWeaponCards;
    int index[kSections]{};
    int first[kSections]{};
    int drawer=-1;                  // the Kind open as the drawer / workspace, -1 the hub
    int lastEquip=kWeapons;         // last sub-mode under [装备]: kWeapons or kLook
    int lastAssembly=kVehicles;     // last sub-mode under [装配]: kVehicles or kSquads
    Spin spin;
    bool dragging=false;
    float dragX=0,dragY=0;
    bool pointerKnown=false;
    float pointerX=0,pointerY=0;
};

// Localized words (hudtext), given by the runtime.
enum Hint : int { kHintChange,kHintUseClass,kHintPreset,kHintStore,kHintSortie,kHintSection,kHintClass,kHintBack,
                  kHintCount };
struct HubWords {
    const wchar_t* title=L"";
    const wchar_t* presets=L"";
    const wchar_t* modified=L"";     // after the current preset's name: what is in force is not it
    const wchar_t* sortie=L"";
    const wchar_t* classes=L"";
    const wchar_t* weapons=L"";
    const wchar_t* squads=L"";
    const wchar_t* vehicles=L"";
    const wchar_t* look=L"";
    const wchar_t* pvp=L"";
    const wchar_t* ready=L"";        // the room guest's button: 完成出击准备 / 取消准备（EDF6 原版 Room_ReadyWaiting / _Cancel）
    const wchar_t* unready=L"";
    const wchar_t* hintArm=L"";      // the guest's kHintSortie
    const wchar_t* select=L"";       // the guest's 「开房者选的关」 card
    const wchar_t* next=L"";         // the top bar's mission block heading: 下一个任务 / (the room) 开房者选择的任务
    const wchar_t* hostPick=L"";
    const wchar_t* empty=L"";
    const wchar_t* classFailed=L"!";
    const wchar_t* hint[kHintCount]{};
};

// What the runtime does after Step: the screen's effects (close / backToTasks / a preset operation) and the hub's own.
struct HubEffects {
    Effects fx;
    bool sortie=false;          // the mission select asked (the screen closed)
    bool pvp=false;             // the 对战 pages asked (the screen closed)
    bool arm=false;             // the room guest toggled its 准备 (the screen stays)
    bool classChanged=false;    // Classes::Use wrote a class this frame
    bool nextPlayer=false;      // rebind the local loadout after committing this drawer
    bool roomCopy=false;        // Ctrl+Shift+C: copy room invite directly anywhere in terminal
    bool roomPaste=false;       // Ctrl+Shift+V: paste & join room code directly anywhere in terminal
};

// ---- layout (design units, 1920 x 1080: Main.dc.html) ------------------------------------------------------------------
namespace geo {
// the bars: src/ui_chrome_logic.h (the same on every plugin page)
inline constexpr skin::Rect kTop{0,0,uichrome::kWidth,uichrome::Top(uichrome::TopKind::hub).height};
inline constexpr skin::Rect kBottom{0,uichrome::kFootTop,uichrome::kWidth,uichrome::kHeight};
inline constexpr skin::Rect kSortie{1560,20,1872,76};
inline constexpr float kChipsX=880,kChipW=48,kChipPitch=52;
inline constexpr float kPresetNameMaxW=kChipsX-14-440;   // right of the title / subtitle
inline constexpr float kMissionX=kSortie.x0-20;           // the mission block, right-aligned before the sortie button
inline constexpr skin::Rect kClassArea{48,160,748,232};
inline constexpr skin::Rect kPreview{48,250,748,948};
inline constexpr skin::Rect kPreviewHole{56,292,740,906};
inline constexpr skin::Rect kNote{48,960,748,1006};
inline constexpr skin::Rect kStatus{792,960,1872,1006};
inline constexpr float kCardsX0=792,kCardsX1=1872,kCardGap=16;
inline constexpr float kCardsX1Room=1420;   // roomview::geo::kMembers on the right
inline constexpr float kHeadY[kSections]={128,128,352,576};
inline constexpr float kCardY0[kSections]={160,166,390,614};
inline constexpr float kCardY1[kSections]={232,316,520,744};

constexpr skin::Rect Chip(int i) noexcept {
    return skin::Rect{kChipsX+kChipPitch*static_cast<float>(i),26,kChipsX+kChipPitch*static_cast<float>(i)+kChipW,70};
}
// Class button `i` of `n` (n <= kClassMost), side by side over the class area.
constexpr skin::Rect ClassButton(int i,int n) noexcept {
    const float gap=8,w=n>0 ? (kClassArea.W()-gap*static_cast<float>(n-1))/static_cast<float>(n) : kClassArea.W();
    const float x=kClassArea.x0+(w+gap)*static_cast<float>(i);
    return skin::Rect{x,kClassArea.y0,x+w,kClassArea.y1};
}
constexpr float CardsX1(bool room) noexcept { return room ? kCardsX1Room : kCardsX1; }
// Visible card `v` of a card section (room: the room's layout).
constexpr skin::Rect Card(int section,int v,bool room=false) noexcept {
    const int k=room ? kVisibleRoom[section] : kVisible[section];
    const float w=(CardsX1(room)-kCardsX0-kCardGap*static_cast<float>(k-1))/static_cast<float>(k);
    const float x=kCardsX0+(w+kCardGap)*static_cast<float>(v);
    return skin::Rect{x,kCardY0[section],x+w,kCardY1[section]};
}
// The ‹ / › of a card section (more cards than shown): at the right end of its header line.
constexpr skin::Rect Arrow(int section,bool next,bool room=false) noexcept {
    const float x=next ? CardsX1(room)-40 : CardsX1(room)-84;
    return skin::Rect{x,kHeadY[section]-2,x+40,kHeadY[section]+32};
}

// Unified 4-Workspace Top Command Shell Bar (y = 0..80): [房间] [装备] [装配] [地图] | Preset | Undo | Offer | Mission | CTA
inline constexpr skin::Rect kShellBar{0,0,uichrome::kWidth,80};
inline constexpr int kShellTabs=4;
constexpr skin::Rect ShellTab(int i) noexcept {
    const float w=120.f, gap=8.f, x=48.f+static_cast<float>(i)*(w+gap);
    return skin::Rect{x,14,x+w,66};
}
inline constexpr skin::Rect kShellPreset{576,16,964,64};
inline constexpr skin::Rect kShellUndo{974,16,1064,64};
inline constexpr skin::Rect kShellOffer{1074,16,1218,64};
inline constexpr skin::Rect kShellMission{1234,8,1616,72};
inline constexpr skin::Rect kShellCta{1632,14,1872,66};
}  // namespace geo

// Workspace index (0..3) corresponding to a Drawer Kind (or 1 by default).
inline int WorkspaceOf(int kind) noexcept {
    switch(kind){
    case kRoom: return 0;
    case kWeapons: case kLook: return 1;
    case kVehicles: case kSquads: return 2;
    default: return 1;
    }
}

// ---- the cards -------------------------------------------------------------------------------------------------------
inline int CurrentClass(const Hub& h) noexcept { return h.classes ? h.classes->Current() : -1; }
inline int ClassCount(const Hub& h) noexcept {
    const int n=h.classes ? h.classes->Count() : 0;
    return n<0 ? 0 : n>kClassMost ? kClassMost : n;
}
// Kind `kind`'s cards for the player's class (no Cards: none).
inline int KindCards(const Hub& h,int kind) noexcept {
    const Cards* c=kind>=0 && kind<kKinds ? h.cards[kind] : nullptr;
    const int n=c ? c->Count(CurrentClass(h)) : 0;
    return n<0 ? 0 : n;
}
// The look card (one, when the look drawer has rows for the player's class).
inline int LookCards(const Hub& h) noexcept { return KindCards(h,kLook)>0 ? 1 : 0; }
inline int CardCount(const Hub& h,int section) noexcept {
    switch(section){
    case kClassRow: return ClassCount(h);
    case kWeaponCards: return CurrentClass(h)>=0 ? KindCards(h,kWeapons) : 0;
    case kSquadCards: return KindCards(h,kSquads);
    case kVehicleCards: return KindCards(h,kVehicles)+LookCards(h)+(h.pvp ? 1 : 0)+(h.pvp && h.guest ? 1 : 0);
    default: return 0;
    }
}
// Card `i` of a card section (kClassRow: none).
inline Card CardAt(const Hub& h,int section,int i) noexcept {
    switch(section){
    case kWeaponCards: return Card{kWeapons,i,Special::none};
    case kSquadCards: return Card{kSquads,i,Special::none};
    case kVehicleCards: {
        const int vehicles=KindCards(h,kVehicles);
        if(i<vehicles)return Card{kVehicles,i,Special::none};
        const int look=LookCards(h);
        if(i==vehicles && look)return Card{kLook,0,Special::look};
        if(i==vehicles+look+1 && h.guest)return Card{-1,0,Special::select};
        return Card{-1,0,Special::pvp};
    }
    default: return Card{};
    }
}

namespace detail {
using armory::detail::Clamp;
using armory::detail::Pressed;
using armory::detail::Wrap;

// Every section's cursor inside its cards, the window showing it; the focused section one that has cards.
inline void ClampHub(HubState& h,const Hub& hub) noexcept {
    for(int sec=0;sec<kSections;++sec){
        const int n=CardCount(hub,sec), vis=VisibleOf(hub,sec);
        h.index[sec]=n>0 ? Clamp(h.index[sec],0,n-1) : 0;
        if(h.index[sec]<h.first[sec])h.first[sec]=h.index[sec];
        if(h.index[sec]>=h.first[sec]+vis)h.first[sec]=h.index[sec]-vis+1;
        h.first[sec]=Clamp(h.first[sec],0,n>vis ? n-vis : 0);
    }
    h.section=Clamp(h.section,0,kSections-1);
    if(CardCount(hub,h.section)>0)return;
    for(int d=1;d<kSections;++d){
        if(h.section+d<kSections && CardCount(hub,h.section+d)>0){h.section+=d;return;}
        if(h.section-d>=0 && CardCount(hub,h.section-d)>0){h.section-=d;return;}
    }
}
// The next section with cards from `from` in direction `d` (none: `from`).
inline int NextSection(const Hub& hub,int from,int d) noexcept {
    for(int s=from+d;s>=0 && s<kSections;s+=d)
        if(CardCount(hub,s)>0)return s;
    return from;
}
inline void MoveIndex(HubState& h,const Hub& hub,int d) noexcept {
    const int n=CardCount(hub,h.section);
    if(n<=0)return;
    h.index[h.section]=Clamp(h.index[h.section]+d,0,n-1);
}

// A key the hub does not use as a character: those typed do not start the weapons search.
inline bool BoundChar(wchar_t c) noexcept {
    if(c>=L'A' && c<=L'Z')c=static_cast<wchar_t>(c-L'A'+L'a');
    if(c==L' ' || (c>=L'1' && c<=L'8'))return true;
    for(const wchar_t* k=L"qezcrfadws";*k;++k)if(*k==c)return true;
    return false;
}
// The typed characters from the first one no key uses (0: none).
inline int SearchChars(const Input& in,wchar_t* out) noexcept {
    int n=0,i=0;
    const int typed=in.ntyped<8 ? in.ntyped : 8;
    while(i<typed && BoundChar(in.typed[i]))++i;
    for(;i<typed;++i)out[n++]=in.typed[i];
    return n;
}

// The drawer of `kind` opened on card `row`, on the player's class.
inline void OpenDrawer(HubState& h,const Hub& hub,int kind,int row) noexcept {
    DrawerView* v=kind>=0 && kind<kKinds ? hub.views[kind] : nullptr;
    if(!v)return;
    v->Open(row,CurrentClass(hub));
    h.drawer=kind;
}
// The drawer's edits written (false: refused, the reason on the note).
inline bool CommitView(State& s,DrawerView& v) noexcept {
    wchar_t why[kTextMost]{};
    if(v.Commit(why,kTextMost))return true;
    Note(s,why[0] ? why : L"!");
    return false;
}
inline bool CloseDrawer(HubState& h,const Hub& hub) noexcept {
    DrawerView* v=h.drawer>=0 ? hub.views[h.drawer] : nullptr;
    if(v && !CommitView(h.screen,*v))return false;   // closed when its edits are written (refused: it stays, says why)
    h.drawer=-1;
    return true;
}
// The class `d` steps from the player's (wrapping), written.
inline void StepClass(HubState& h,const Hub& hub,const HubWords& w,int d,HubEffects* e) noexcept {
    const int n=ClassCount(hub), cur=CurrentClass(hub);
    if(n<=1 || cur<0)return;
    const int to=Wrap(cur+d,n);
    if(hub.classes->Use(to)){e->classChanged=true;h.index[kClassRow]=to;}
    else Note(h.screen,w.classFailed);
}
inline void UseClass(HubState& h,const Hub& hub,const HubWords& w,int cls,HubEffects* e) noexcept {
    if(cls<0 || cls>=ClassCount(hub) || cls==CurrentClass(hub))return;
    if(hub.classes->Use(cls)){e->classChanged=true;h.index[kClassRow]=cls;}
    else Note(h.screen,w.classFailed);
}

// The class button / card under (x, y): its section and index (false: none).
inline bool HitCard(const HubState& h,const Hub& hub,float x,float y,int* section,int* index) noexcept {
    const int classes=ClassCount(hub);
    for(int i=0;i<classes;++i)
        if(geo::ClassButton(i,classes).Contains(x,y)){*section=kClassRow;*index=i;return true;}
    for(int sec=kWeaponCards;sec<kSections;++sec){
        const int n=CardCount(hub,sec);
        for(int v=0;v<VisibleOf(hub,sec) && h.first[sec]+v<n;++v)
            if(geo::Card(sec,v,hub.pvp).Contains(x,y)){*section=sec;*index=h.first[sec]+v;return true;}
    }
    return false;
}
inline int ChipAt(const Presets& ps,float x,float y) noexcept {
    const int chips=ps.count+(ps.count<kPresetMost ? 1 : 0);
    for(int i=0;i<chips;++i)
        if(geo::Chip(i).Contains(x,y))return i;
    return -1;
}

// Confirm on the focused class button / card.
inline void Activate(HubState& h,const Hub& hub,const HubWords& w,HubEffects* e) noexcept {
    const int sec=h.section, i=h.index[sec];
    if(i>=CardCount(hub,sec))return;
    if(sec==kClassRow){UseClass(h,hub,w,i,e);return;}
    const Card c=CardAt(hub,sec,i);
    if(c.special==Special::pvp){e->pvp=true;Close(h.screen);return;}
    if(c.special==Special::select){e->sortie=true;Close(h.screen);return;}
    OpenDrawer(h,hub,c.kind,c.row);
}

inline void Turn(Spin& s,float dYaw,float dPitch) noexcept {
    constexpr float kPi=3.14159265f;
    s.yaw+=dYaw;
    while(s.yaw>kPi)s.yaw-=2*kPi;
    while(s.yaw<-kPi)s.yaw+=2*kPi;
    const float p=s.pitch+dPitch;
    s.pitch=p<kSpinPitchMin ? kSpinPitchMin : p>kSpinPitchMax ? kSpinPitchMax : p;
}

inline void HubFrame(HubState& h,const Hub& hub,const Presets& ps,const Words& w,const HubWords& hw,const Input& in,
                     HubEffects* e) noexcept {
    State& s=h.screen;
    if(Pressed(s,in,kToggle) && s.popup!=Popup::rename){s.popup=Popup::none;e->fx.close=true;Close(s);return;}
    if(s.popup!=Popup::none){
        armory::detail::PopupStep(s,in,ps,w,&e->fx);
        return;
    }
    // the preview: the right stick, a drag from inside it
    if(hub.preview){
        if(in.lookX!=0.f || in.lookY!=0.f){
            const float dt=in.dt>0.f && in.dt<0.1f ? in.dt : 1.f/60.f;
            Turn(h.spin,in.lookX*kSpinStickRad*dt,in.lookY*kSpinStickRad*dt);
        }
        const bool down=in.held[kMouseLeft];
        if(Pressed(s,in,kMouseLeft) && in.pointer && geo::kPreviewHole.Contains(in.x,in.y)){
            h.dragging=true;h.dragX=in.x;h.dragY=in.y;
        }
        if(!down || !in.pointer)h.dragging=false;
        if(h.dragging && (in.x!=h.dragX || in.y!=h.dragY)){
            Turn(h.spin,(in.x-h.dragX)*kSpinRadPerUnit,(in.y-h.dragY)*kSpinRadPerUnit);
            h.dragX=in.x;h.dragY=in.y;
        }
    }
    // typing: the weapons drawer's search
    wchar_t chars[8]{};
    const int nchars=SearchChars(in,chars);
    DrawerView* weapons=hub.views[kWeapons];
    if((nchars>0 || Pressed(s,in,kSearch)) && weapons && CardCount(hub,kWeaponCards)>0){
        OpenDrawer(h,hub,kWeapons,h.section==kWeaponCards ? h.index[kWeaponCards] : 0);
        weapons->Search(chars,nchars);
        return;
    }
    // global room invite copy/paste shortcuts
    if(Pressed(s,in,kRoomCopy)){e->roomCopy=true;return;}
    if(Pressed(s,in,kRoomPaste)){e->roomPaste=true;return;}
    // presets
    for(int d=0;d<kPresetMost;++d)
        if(Pressed(s,in,kDigit1+d) && d<ps.count){e->fx.op=Op::switchTo;e->fx.index=d;}
    if(Pressed(s,in,kStore) && ps.current>=0){e->fx.op=Op::store;e->fx.index=ps.current;}
    if(Pressed(s,in,kUndo) && ps.canUndo){e->fx.op=Op::undo;e->fx.index=-1;}
    if(Pressed(s,in,kPresetMenu)){
        s.popup=Popup::actions;
        s.popupCursor=ps.count>0 ? kActStore : kActNew;
        s.popupTarget=ps.current;
        return;
    }
    // the pointer: hover focuses, a click acts
    if(in.pointer){
        int sec=-1,idx=-1;
        const bool moved=!h.pointerKnown || in.x!=h.pointerX || in.y!=h.pointerY;
        h.pointerKnown=true;h.pointerX=in.x;h.pointerY=in.y;
        const bool on=HitCard(h,hub,in.x,in.y,&sec,&idx);
        if(on && moved && !h.dragging){h.section=sec;h.index[sec]=idx;}
        const bool left=Pressed(s,in,kMouseLeft), right=Pressed(s,in,kMouseRight);
        if(left || right){
            const int chip=ChipAt(ps,in.x,in.y);
            if(chip>=0){
                if(chip>=ps.count){if(left)armory::detail::StartRename(s,ps,kActNew,-1);}
                else if(left){e->fx.op=Op::switchTo;e->fx.index=chip;}
                else{s.popup=Popup::actions;s.popupCursor=kActStore;s.popupTarget=chip;}
                return;
            }
            if(left && geo::kSortie.Contains(in.x,in.y)){
                if(hub.guest)e->arm=true;
                else{e->sortie=true;Close(s);}
                return;
            }
            if(left)
                for(int a=kWeaponCards;a<kSections;++a)
                    for(int next=0;next<2;++next){
                        const int n=CardCount(hub,a);
                        const int vis=VisibleOf(hub,a);
                        if(n<=vis || !geo::Arrow(a,next!=0,hub.pvp).Contains(in.x,in.y))continue;
                        h.section=a;
                        h.first[a]=Clamp(h.first[a]+(next ? vis : -vis),0,n-vis);
                        h.index[a]=Clamp(h.index[a],h.first[a],h.first[a]+vis-1);
                        return;
                    }
            if(on){
                h.section=sec;h.index[sec]=idx;
                if(left){Activate(h,hub,hw,e);return;}
                s.popup=Popup::actions;s.popupCursor=ps.count>0 ? kActStore : kActNew;s.popupTarget=ps.current;
                return;
            }
            if(right && !(hub.preview && geo::kPreviewHole.Contains(in.x,in.y))){
                e->fx.close=true;e->fx.backToTasks=true;Close(s);return;
            }
        }
    }
    if(e->fx.op!=Op::none)return;
    if(Pressed(s,in,kSortie)){
        if(hub.guest)e->arm=true;
        else{e->sortie=true;Close(s);}
        return;
    }
    // sections, classes
    const int dsec=(Pressed(s,in,kTabNext) ? 1 : 0)-(Pressed(s,in,kTabPrev) ? 1 : 0);
    if(dsec)h.section=NextSection(hub,h.section,dsec);
    const int dcls=(Pressed(s,in,kSubNext) ? 1 : 0)-(Pressed(s,in,kSubPrev) ? 1 : 0);
    if(dcls)StepClass(h,hub,hw,dcls,e);
    // the cursor
    const bool keyA=Pressed(s,in,kAltPrev) && !(in.stickKeys&KeyBit(kAltPrev));
    const bool keyD=Pressed(s,in,kAltNext) && !(in.stickKeys&KeyBit(kAltNext));
    const int dy=(Pressed(s,in,kDown) || Pressed(s,in,kKeyS) ? 1 : 0)-(Pressed(s,in,kUp) || Pressed(s,in,kKeyW) ? 1 : 0);
    const int dx=(Pressed(s,in,kRight) || keyD ? 1 : 0)-(Pressed(s,in,kLeft) || keyA ? 1 : 0);
    if(dy)h.section=NextSection(hub,h.section,dy);
    if(dx)MoveIndex(h,hub,dx);
    if(in.wheel && !(hub.preview && in.pointer && geo::kPreviewHole.Contains(in.x,in.y)))MoveIndex(h,hub,-in.wheel);
    if(Pressed(s,in,kConfirm)){Activate(h,hub,hw,e);return;}
    if(Pressed(s,in,kCancel)){e->fx.close=true;e->fx.backToTasks=true;Close(s);}
}

// Switch cleanly between drawers in the unified 4-workspace shell (commits outgoing edits first).
inline bool SwitchDrawer(HubState& h,const Hub& hub,int toKind) noexcept {
    if(toKind<0 || toKind>=kKinds || !hub.views[toKind])return false;
    if(toKind==h.drawer)return true;
    DrawerView* cur=h.drawer>=0 && h.drawer<kKinds ? hub.views[h.drawer] : nullptr;
    if(cur && !CommitView(h.screen,*cur))return false;
    if(toKind==kWeapons || toKind==kLook)h.lastEquip=toKind;
    else if(toKind==kVehicles || toKind==kSquads)h.lastAssembly=toKind;
    OpenDrawer(h,hub,toKind,0);
    return true;
}

inline void SwitchWorkspace(HubState& h,const Hub& hub,int ws,HubEffects* e) noexcept {
    State& s=h.screen;
    if(ws==3){
        DrawerView* cur=h.drawer>=0 && h.drawer<kKinds ? hub.views[h.drawer] : nullptr;
        if(!cur || CommitView(s,*cur)){h.drawer=-1;e->sortie=true;Close(s);}
        return;
    }
    int target=kWeapons;
    if(ws==0)target=kRoom;
    else if(ws==1)target=h.lastEquip;
    else if(ws==2)target=h.lastAssembly;
    SwitchDrawer(h,hub,target);
}

// The open drawer: the shell round its view (the unified top bar, popup, presets, Ctrl+Z, sortie, class, closing).
inline void ViewFrame(HubState& h,const Hub& hub,const Presets& ps,const Words& w,const HubWords& hw,const Input& in,
                      HubEffects* e) noexcept {
    State& s=h.screen;
    DrawerView& v=*hub.views[h.drawer];
    if(s.noteFrames>0 && --s.noteFrames==0)s.note[0]=0;
    auto done=[&]{
        armory::Latch(s,in);
        wchar_t note[kTextMost]{};
        if(h.drawer>=0 && h.drawer<kKinds && hub.views[h.drawer] && hub.views[h.drawer]->TakeNote(note,kTextMost) && note[0])
            Note(s,note);
    };
    if(Pressed(s,in,kToggle) && s.popup!=Popup::rename){
        s.popup=Popup::none;
        if(CommitView(s,v)){h.drawer=-1;e->fx.close=true;Close(s);}
        done();
        return;
    }
    if(s.popup!=Popup::none){armory::detail::PopupStep(s,in,ps,w,&e->fx);done();return;}
    Input use=in;   // what the view sees: the characters that started its search not typed twice
    DrawerKeys k;
    k.in=&use;
    for(int i=0;i<kKeyCount;++i)k.press[i]=Pressed(s,in,i);
    k.cls=CurrentClass(hub);
    if(!v.Typing()){
        // The offline HQ uses the room offer's space for its local player switch.
        if(hub.flatShell && !hub.pvp && hub.localPlayer>=0 &&
           (k.press[kNextPlayer] || (k.press[kMouseLeft] && in.pointer && geo::kShellOffer.Contains(in.x,in.y)))){
            if(CommitView(s,v))e->nextPlayer=true;
            done();
            return;
        }
        if(k.press[kRoomCopy]){e->roomCopy=true;done();return;}
        if(k.press[kRoomPaste]){e->roomPaste=true;done();return;}
        // Unified top shell bar mouse interactions (y = 0..80)
        if(hub.flatShell && in.pointer && in.y<geo::kShellBar.y1 && (k.press[kMouseLeft] || k.press[kMouseRight])){
            const bool left=k.press[kMouseLeft];
            if(left){
                for(int ws=0;ws<geo::kShellTabs;++ws){
                    if(geo::ShellTab(ws).Contains(in.x,in.y)){
                        SwitchWorkspace(h,hub,ws,e);
                        done();
                        return;
                    }
                }
                if(geo::kShellUndo.Contains(in.x,in.y)){
                    if((ps.canUndo || v.HasPendingEdits()) && CommitView(s,v))e->fx.op=Op::undo;
                    done();
                    return;
                }
                if(ps.roomOffer && geo::kShellOffer.Contains(in.x,in.y)){
                    if(CommitView(s,v))e->fx.op=Op::takeRoom;
                    done();
                    return;
                }
                if(hub.mission && hub.mission[0] && geo::kShellMission.Contains(in.x,in.y)){
                    SwitchWorkspace(h,hub,3,e);
                    done();
                    return;
                }
                if(geo::kShellCta.Contains(in.x,in.y)){
                    if(hub.guest)e->arm=true;
                    else if(CommitView(s,v)){h.drawer=-1;e->sortie=true;Close(s);}
                    done();
                    return;
                }
            }
            if(geo::kShellPreset.Contains(in.x,in.y) && CommitView(s,v)){
                s.popup=Popup::actions;
                s.popupCursor=ps.count>0 ? kActStore : kActNew;
                s.popupTarget=ps.current;
                done();
                return;
            }
            done();
            return;
        }
        // Flat Q / E (LB / RB) workspace switching across [房间] <-> [装备] <-> [装配] <-> [地图]
        if(hub.flatShell && !v.Takes(kTabPrev) && !v.Takes(kTabNext)){
            const int dws=(k.press[kTabNext] ? 1 : 0)-(k.press[kTabPrev] ? 1 : 0);
            if(dws){
                const int curWs=WorkspaceOf(h.drawer);
                const int nextWs=Wrap(curWs+dws,geo::kShellTabs);
                SwitchWorkspace(h,hub,nextWs,e);
                done();
                return;
            }
        }
        for(int d=0;d<kPresetMost;++d)
            if(k.press[kDigit1+d] && d<ps.count && CommitView(s,v)){e->fx.op=Op::switchTo;e->fx.index=d;}
        if(k.press[kStore] && !v.Takes(kStore) && ps.current>=0 && CommitView(s,v)){e->fx.op=Op::store;e->fx.index=ps.current;}
        if(k.press[kUndo] && (ps.canUndo || v.HasPendingEdits()) && CommitView(s,v))e->fx.op=Op::undo;
        if(k.press[kPresetMenu] && !v.Takes(kPresetMenu) && CommitView(s,v)){
            s.popup=Popup::actions;
            s.popupCursor=ps.count>0 ? kActStore : kActNew;
            s.popupTarget=ps.current;
        }
        if(k.press[kSortie] && e->fx.op==Op::none && s.popup==Popup::none){
            if(hub.guest)e->arm=true;   // 准备 from the drawer: it stays open, its edits still its own
            else if(CommitView(s,v)){h.drawer=-1;e->sortie=true;Close(s);}
        }
        if(e->fx.op!=Op::none || s.popup!=Popup::none || !s.open){done();return;}
        wchar_t chars[8]{};
        const int nchars=SearchChars(in,chars);
        if(nchars>0){v.Search(chars,nchars);use.ntyped=0;}
        // LT / RT: the player's class (the look / weapon workspace), written at once; the view follows it in DrawerKeys::cls
        if(v.StepsClass()){
            const int d=(k.press[kSubNext] ? 1 : 0)-(k.press[kSubPrev] ? 1 : 0);
            k.press[kSubNext]=k.press[kSubPrev]=false;
            if(d)StepClass(h,hub,hw,d,e);
            k.cls=CurrentClass(hub);
        }
    }
    const bool took=v.Frame(k);
    const int reqCls=v.TakeClass();
    if(reqCls>=0)UseClass(h,hub,hw,reqCls,e);
    const int reqSw=v.TakeSwitch();
    if(reqSw>=0){
        if(reqSw==kKinds){SwitchWorkspace(h,hub,3,e);}
        else SwitchDrawer(h,hub,reqSw);
        done();
        return;
    }
    const bool back=k.press[kCancel] || (k.press[kMouseRight] && in.pointer);
    if(!took && back && !v.Typing()){
        if(hub.flatShell){
            if(CommitView(s,v)){h.drawer=-1;e->fx.close=true;e->fx.backToTasks=true;Close(s);}
        }else{
            CloseDrawer(h,hub);
        }
    }
    done();
}

}  // namespace detail

// Open on the hub (`drawer` >= 0: with that drawer open, as the world map's title bar asks): the keys held
// now count as already down.
inline void Open(HubState& h,const Input& in,const Hub& hub,int drawer=-1) noexcept {
    h=HubState{};
    armory::Open(h.screen,in);
    const int cur=CurrentClass(hub);
    h.index[kClassRow]=cur>0 ? cur : 0;
    detail::ClampHub(h,hub);
    if(drawer>=0 && drawer<kKinds){
        if(drawer==kWeapons || drawer==kLook)h.lastEquip=drawer;
        else if(drawer==kVehicles || drawer==kSquads)h.lastAssembly=drawer;
        detail::OpenDrawer(h,hub,drawer,0);
    }
}

// One UI frame. Nothing happens while closed.
inline HubEffects Step(HubState& h,const Hub& hub,const Presets& ps,const Words& w,const HubWords& hw,
                       const Input& in) noexcept {
    HubEffects e;
    State& s=h.screen;
    if(!s.open)return e;
    if(h.drawer>=0 && (h.drawer>=kKinds || !hub.views[h.drawer]))h.drawer=-1;
    if(h.drawer>=0){
        detail::ViewFrame(h,hub,ps,w,hw,in,&e);
        detail::ClampHub(h,hub);
        return e;
    }
    if(s.noteFrames>0 && --s.noteFrames==0)s.note[0]=0;
    detail::ClampHub(h,hub);
    detail::HubFrame(h,hub,ps,w,hw,in,&e);
    // a drawer's note (an equip refused, a class not written) shows on the hub's notice line
    for(DrawerView* v:hub.views){
        wchar_t note[kTextMost]{};
        if(v && v->TakeNote(note,kTextMost) && note[0])Note(s,note);
    }
    armory::Latch(s,in);   // a drawer opened this frame too: the key that opened it does not fire in it
    detail::ClampHub(h,hub);
    return e;
}

// The keys usable now (at most kHintsShown, Hint values), for the bottom bar; none while a popup is up (it says its own).
inline int HintsOf(const HubState& h,const Hub& hub,const Presets& ps,int* out) noexcept {
    int n=0;
    auto add=[&](int k){ if(n<kHintsShown)out[n++]=k; };
    if(h.drawer>=0 || h.screen.popup!=Popup::none)return 0;
    const bool cards=CardCount(hub,h.section)>0;
    if(h.section==kClassRow){
        if(cards)add(kHintUseClass);
        add(kHintSection);
    }else{
        if(cards)add(kHintChange);
        if(ClassCount(hub)>1)add(kHintClass);
    }
    add(kHintPreset);
    if(ps.current>=0 && h.section!=kClassRow)add(kHintStore);
    add(kHintSortie);
    if(n>=kHintsShown)n=kHintsShown-1;
    add(kHintBack);
    return n;
}

// Hint `k` as the bottom bar's key (its label hw.hint[k]; the guest's sortie: 准备).
inline uichrome::Key HintKey(int k,const Hub& hub,const HubWords& hw) noexcept {
    using uichrome::Caps;
    const wchar_t* label=k>=0 && k<kHintCount ? hw.hint[k] : L"";
    switch(k){
    case kHintChange: case kHintUseClass: return Caps(label,L"A",nullptr,L"Enter",nullptr);
    case kHintPreset: return Caps(label,L"Y",nullptr,L"F",nullptr);
    case kHintStore: return Caps(label,L"X",nullptr,L"R",nullptr);
    case kHintSortie: return Caps(hub.guest ? hw.hintArm : label,L"\x2261",nullptr,L"Space",nullptr);
    case kHintSection: return Caps(label,L"LB",L"RB",L"Q",L"E");
    case kHintClass: return Caps(label,L"LT",L"RT",L"Z",L"C");
    case kHintBack: return Caps(label,L"B",nullptr,L"Esc",nullptr,true);
    default: return uichrome::Key{};
    }
}

// The line on the notice panel: the screen's note, else the first warning of the status strip, else its first line.
inline int NoticeOf(const HubState& h,const StatusLines* st,const wchar_t** text,bool* warn) noexcept {
    if(h.screen.note[0]){*text=h.screen.note;*warn=true;return -1;}
    if(st){
        for(int i=0;i<st->n;++i)if(st->warn[i]){*text=st->text[i];*warn=true;return i;}
        if(st->n>0){*text=st->text[0];*warn=false;return 0;}
    }
    *text=L"";*warn=false;
    return -1;
}

namespace detail {
inline void Join(wchar_t* out,const wchar_t* a,const wchar_t* b) noexcept {
    CopyText(out,kTextMost,a);
    std::size_t n=std::wcslen(out);
    if(b && *b){
        const wchar_t* sep=L" · ";
        for(;*sep && n+1<kTextMost;++sep)out[n++]=*sep;
        for(;*b && n+1<kTextMost;++b)out[n++]=*b;
        out[n]=0;
    }
}
inline void DrawCard(Layer& b,const skin::Rect& r,const Line& line,bool focused,bool big) noexcept {
    skin::Cell(&b.quads,r);
    const std::uint32_t top=skin::kTextDim, main=line.dim ? skin::kTextDim : skin::kText;
    const float w=r.W()-36;
    if(line.value[0]){
        b.Say(line.label,r.x0+18,r.y0+14,20,top,Align::left,false,w);
        b.Say(line.value,r.x0+18,r.y0+(big ? 62.f : 54.f),big ? 30.f : 26.f,main,Align::left,true,w);
    }else{
        b.Say(line.label,r.x0+18,r.y0+(big ? 54.f : 44.f),26,main,Align::left,true,w);
    }
    if(line.chip)b.quads.Box(skin::Rect{r.x1-44,r.y0+12,r.x1-14,r.y0+42},line.chip);
    if(focused)skin::Cursor(&b.quads,r);
}
inline void DrawShellBar(Layer& b,const HubState& h,const Hub& hub,const Presets& ps,const HubWords& hw) noexcept {
    const uiskin::Palette pal=uiskin::PaletteOf(uiskin::Current().set);
    b.quads.Vertical(geo::kShellBar,pal.barTop,pal.barBottom);
    b.quads.Box(skin::Rect{0,78,uichrome::kWidth,80},skin::CellEdge());
    auto hovered=[&](const skin::Rect& r) noexcept { return h.pointerKnown && r.Contains(h.pointerX,h.pointerY); };
    const int activeWs=WorkspaceOf(h.drawer);
    const wchar_t* const labels[geo::kShellTabs]={hub.pvp ? L"\x623F\x95F4" : L"\x52A0\x5165\x623F\x95F4",
                                                  L"\x88C5\x5907",L"\x88C5\x914D",L"\x5730\x56FE"};
    for(int ws=0;ws<geo::kShellTabs;++ws){
        const skin::Rect r=geo::ShellTab(ws);
        const bool cur=ws==activeWs;
        skin::Pill(&b.quads,r,cur,cur,hovered(r));
        b.Say(labels[ws],(r.x0+r.x1)*0.5f,r.y0+13,20,skin::TextOn(cur),Align::centre,cur,r.W()-12);
    }
    // Compact Preset Capsule
    skin::Pill(&b.quads,geo::kShellPreset,uiskin::State::normal,false,hovered(geo::kShellPreset));
    {
        wchar_t cap[kTextMost]{};
        const bool have=ps.current>=0 && ps.current<ps.count;
        if(have){
            if(ps.modified)_snwprintf_s(cap,kTextMost,_TRUNCATE,L"\x65B9\x6848 %d \x00B7 %ls [\x5DF2\x6539] \x25BE",ps.current+1,ps.names[ps.current]);
            else _snwprintf_s(cap,kTextMost,_TRUNCATE,L"\x65B9\x6848 %d \x00B7 %ls \x25BE",ps.current+1,ps.names[ps.current]);
        }else{
            CopyText(cap,kTextMost,L"\x65B9\x6848 (\x65E0) \x25BE");
        }
        b.Say(cap,geo::kShellPreset.x0+14,geo::kShellPreset.y0+12,19,ps.modified ? 0xFFF5B742u : skin::kText,
              Align::left,true,geo::kShellPreset.W()-28);
    }
    // Undo button
    skin::Pill(&b.quads,geo::kShellUndo,ps.canUndo ? uiskin::State::normal : uiskin::State::disable,false,ps.canUndo && hovered(geo::kShellUndo));
    b.Say(L"\x64A4\x56DE",(geo::kShellUndo.x0+geo::kShellUndo.x1)*0.5f,geo::kShellUndo.y0+12,18,
          ps.canUndo ? skin::kText : skin::kTextDim,Align::centre,ps.canUndo,geo::kShellUndo.W()-10);
    // A local player switch, or in a room the incoming preset offer.
    if(!hub.pvp && hub.localPlayer>=0){
        const skin::Rect r=geo::kShellOffer;
        skin::Pill(&b.quads,r,uiskin::State::focus,true,hovered(r));
        b.Say(hub.localPlayer==1 ? L"2P  F1 / BACK" : L"1P  F1 / BACK",(r.x0+r.x1)*0.5f,r.y0+13,17,
              skin::kText,Align::centre,true,r.W()-10);
    }else if(ps.roomOffer){
        b.quads.Box(geo::kShellOffer,0xE8163A24u);
        b.quads.Box(skin::Rect{geo::kShellOffer.x0,geo::kShellOffer.y0,geo::kShellOffer.x1,geo::kShellOffer.y0+2},0xFF5CD070u);
        b.Say(L"\x6536\x5230\x65B9\x6848!",(geo::kShellOffer.x0+geo::kShellOffer.x1)*0.5f,geo::kShellOffer.y0+13,18,
              0xFF8EF0A4u,Align::centre,true,geo::kShellOffer.W()-10);
    }
    // Mission Mini-Card
    if(hub.mission && hub.mission[0]){
        wchar_t topLine[kTextMost]{};
        if(hub.missionDifficulty && hub.missionDifficulty[0])
            _snwprintf_s(topLine,kTextMost,_TRUNCATE,L"%ls \x00B7 %ls",hub.pvp ? hw.hostPick : hw.next,hub.missionDifficulty);
        else CopyText(topLine,kTextMost,hub.pvp ? hw.hostPick : hw.next);
        b.Say(topLine,geo::kShellMission.x1,geo::kShellMission.y0+4,15,skin::kTextDim,Align::right,false,geo::kShellMission.W());
        b.Say(hub.mission,geo::kShellMission.x1,geo::kShellMission.y0+26,22,pal.barInk,Align::right,true,geo::kShellMission.W());
    }
    // Primary Sortie / Ready CTA
    skin::Pill(&b.quads,geo::kShellCta,hub.guest && hub.armed ? uiskin::State::press : uiskin::State::focus,true,hovered(geo::kShellCta));
    b.Say(hub.guest ? (hub.armed ? hw.unready : hw.ready) : hw.sortie,
          (geo::kShellCta.x0+geo::kShellCta.x1)*0.5f,geo::kShellCta.y0+12,22,skin::kText,Align::centre,true,
          geo::kShellCta.W()-16);
}
}  // namespace detail

// The frame's picture: the hub, or the drawer's page as armory_logic.h draws it; the popup over either.
inline void Build(const HubState& h,const Hub& hub,const Presets& ps,const Words& w,const HubWords& hw,
                  const StatusLines* status,View* out) noexcept {
    using detail::Join;
    out->Clear();
    const State& s=h.screen;
    if(!s.open)return;
    if(h.drawer>=0 && h.drawer<kKinds && hub.views[h.drawer]){
        out->open=true;
        Layer& b=out->layer[0];
        hub.views[h.drawer]->Build(&b);
        if(hub.flatShell)detail::DrawShellBar(b,h,hub,ps,hw);
        if(s.popup==Popup::none){
            // the bottom bar over all the drawer drew; long notices float cleanly above it (never truncated in footer)
            Chrome& c=out->chrome;
            c.bottom=true;
            c.at=b.quads.n;
            uichrome::Key keys[uichrome::kMostKeys];
            const int nh=hub.views[h.drawer]->Hints(keys,uichrome::kMostKeys-c.keys);
            for(int i=0;i<nh;++i)c.Add(keys[i]);
            if(s.note[0])DrawToast(out->layer[1],s.note,s.noteWarn);
        }
        BuildPopup(s,ps,w,&out->layer[1]);
        return;
    }
    out->open=true;
    Layer& b=out->layer[0];
    const skin::Rect hole=geo::kPreviewHole;
    if(hub.preview){
        skin::PanelAround(&b.quads,geo::kPreview,hole);
        b.hole=hole;
        b.holeQuads=b.quads.n;
    }else{
        skin::Panel(&b.quads,geo::kPreview);
    }
    // top bar (src/ui_chrome.h: over the background, under the chips and the button): title, presets, the mission, the
    // sortie button
    out->chrome.Top(hw.title,nullptr,nullptr,uichrome::TopKind::hub);
    out->chrome.at=b.quads.n;
    const int chips=ps.count+(ps.count<kPresetMost ? 1 : 0);
    for(int i=0;i<chips;++i){
        const skin::Rect r=geo::Chip(i);
        const bool preset=i<ps.count, current=i==ps.current;
        skin::Chip(&b.quads,r,current,s.popup!=Popup::none && i==s.popupTarget);
        wchar_t label[4]{};
        label[0]=preset ? static_cast<wchar_t>(L'1'+i) : 0;
        b.Say(preset ? label : w.add,(r.x0+r.x1)/2,r.y0+8,24,skin::TextOn(current),Align::centre,current);
    }
    {
        wchar_t named[kTextMost]{};
        const bool have=ps.current>=0 && ps.current<ps.count;
        Join(named,hw.presets,have ? ps.names[ps.current] : L"");
        if(have && ps.modified){
            wchar_t marked[kTextMost]{};
            Join(marked,named,hw.modified);
            CopyText(named,kTextMost,marked);
        }
        b.Say(named,geo::kChipsX-14,34,24,skin::kText,Align::right,true,geo::kPresetNameMaxW);
    }
    if(hub.mission && hub.mission[0]){
        const float x=geo::kMissionX, room=x-(geo::Chip(chips>0 ? chips-1 : 0).x1+24);
        b.Say(hub.pvp ? hw.hostPick : hw.next,x,10,16,skin::kTextDim,Align::right,false,room);
        b.Say(hub.mission,x,30,24,skin::kText,Align::right,true,room);
        b.Say(hub.missionDifficulty,x,62,15,skin::kTextDim,Align::right,false,room);
    }
    skin::Button(&b.quads,geo::kSortie,hub.guest && hub.armed ? uiskin::State::press : uiskin::State::focus);
    b.Say(hub.guest ? (hub.armed ? hw.unready : hw.ready) : hw.sortie,(geo::kSortie.x0+geo::kSortie.x1)/2,geo::kSortie.y0+12,28,skin::kText,Align::centre,true,
          geo::kSortie.W()-24);
    // classes
    b.Say(hw.classes,48,geo::kHeadY[kClassRow],22,skin::kTextDim,Align::left,false,700);
    const int classes=ClassCount(hub), cur=CurrentClass(hub);
    for(int i=0;i<classes;++i){
        const skin::Rect r=geo::ClassButton(i,classes);
        const bool now=i==cur;
        skin::Button(&b.quads,r,now);
        b.Say(hub.classes->Name(i),(r.x0+r.x1)/2,r.y0+22,24,skin::TextOn(now),Align::centre,now,r.W()-16);
        if(h.section==kClassRow && h.index[kClassRow]==i && s.popup==Popup::none)skin::Cursor(&b.quads,r);
    }
    // card rows
    const wchar_t* heads[kSections]={L"",hw.weapons,hw.squads,hw.vehicles};
    for(int sec=kWeaponCards;sec<kSections;++sec){
        wchar_t head[kTextMost]{};
        if(sec==kWeaponCards)Join(head,hw.weapons,cur>=0 && cur<classes ? hub.classes->Name(cur) : L"");
        else CopyText(head,kTextMost,heads[sec]);
        b.Say(head,geo::kCardsX0,geo::kHeadY[sec],26,skin::kText,Align::left,true,600);
        const int n=CardCount(hub,sec), vis=VisibleOf(hub,sec);
        if(n>vis){
            const bool canPrev=h.first[sec]>0, canNext=h.first[sec]+vis<n;
            const skin::Rect l=geo::Arrow(sec,false,hub.pvp), r=geo::Arrow(sec,true,hub.pvp);
            b.Say(L"‹",(l.x0+l.x1)/2,l.y0+2,28,canPrev ? skin::kText : skin::kTextDim,Align::centre,true);
            b.Say(L"›",(r.x0+r.x1)/2,r.y0+2,28,canNext ? skin::kText : skin::kTextDim,Align::centre,true);
        }
        if(n<=0){
            const skin::Rect r=geo::Card(sec,0,hub.pvp);
            b.Say(hw.empty,r.x0+18,r.y0+44,24,skin::kTextDim,Align::left,false,geo::CardsX1(hub.pvp)-geo::kCardsX0-36);
            continue;
        }
        for(int v=0;v<vis && h.first[sec]+v<n;++v){
            const int i=h.first[sec]+v;
            const Card c=CardAt(hub,sec,i);
            Line line;
            if(c.special==Special::pvp)CopyText(line.label,kTextMost,hw.pvp);
            else if(c.special==Special::select)CopyText(line.label,kTextMost,hw.select);
            else if(c.special==Special::look){
                Line l;
                hub.cards[kLook]->CardLine(cur,0,&l);
                CopyText(line.label,kTextMost,hw.look);
                CopyText(line.value,kTextMost,l.value[0] ? l.value : l.label);
            }else{
                hub.cards[c.kind]->CardLine(cur,c.row,&line);
            }
            const skin::Rect r=geo::Card(sec,v,hub.pvp);
            detail::DrawCard(b,r,line,h.section==sec && h.index[sec]==i && s.popup==Popup::none,sec==kWeaponCards);
            if(c.special==Special::look){   // the worn outfit's colours (Main.dc.html's look card: three swatches)
                std::uint32_t sw[3]{};
                const int ns=hub.cards[kLook]->Swatches(cur,sw,3);
                for(int k=0;k<ns;++k){
                    const float x1=r.x1-14-static_cast<float>(ns-1-k)*46;
                    b.quads.Box(skin::Rect{x1-40,r.y0+12,x1,r.y0+52},sw[k]);
                }
            }
        }
    }
    if(hub.pvp && hub.room)roomview::Draw(b,*hub.room);
    // the notice, the rest of the status strip
    {
        const wchar_t* text=L"";
        bool warn=false;
        const int used=NoticeOf(h,status,&text,&warn);
        skin::Panel(&b.quads,geo::kNote);
        b.quads.Box(skin::Rect{geo::kNote.x0+14,geo::kNote.y0+18,geo::kNote.x0+24,geo::kNote.y0+28},
                    warn ? kStatusWarn : skin::CellEdge());
        b.Say(text,geo::kNote.x0+36,geo::kNote.y0+10,22,warn ? kStatusWarn : skin::kText,Align::left,warn,
              geo::kNote.W()-50);
        if(status){
            int rest=0;
            for(int i=0;i<status->n;++i)if(i!=used)++rest;
            const float width=rest>0 ? geo::kStatus.W()/static_cast<float>(rest) : 0;
            int k=0;
            for(int i=0;i<status->n;++i){
                if(i==used)continue;
                b.Say(status->text[i],geo::kStatus.x0+width*static_cast<float>(k++),geo::kStatus.y0+12,20,
                      status->warn[i] ? kStatusWarn : skin::kTextDim,Align::left,status->warn[i],width-20);
            }
        }
    }
    // bottom bar: the keys usable now (none under a popup: it says its own)
    out->chrome.bottom=true;
    int hints[kHintsShown];
    const int nh=HintsOf(h,hub,ps,hints);
    for(int i=0;i<nh;++i)out->chrome.Add(HintKey(hints[i],hub,hw));
    BuildPopup(s,ps,w,&out->layer[1]);
}

}  // namespace crew::armory::nav
