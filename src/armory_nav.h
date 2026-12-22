#pragma once
// The 整备 shell (docs/design-2026-12-22-armory-ui.md), pure: no game, no Windows, no D3D. One workspace is always open
// under it; the shell owns everything round that workspace:
//   - the top bar: the workspace tabs (房间 / 装备 / 装配 / 地图), the preset, undo, the next mission, the one primary button
//     (出击; in a room 准备), the system menu's button;
//   - the sub-bar: the pair the tab holds (武器 | 外观, 载具 | 小队) and, for the player's own pages, his classes;
//   - the preset menu and the system menu, the status line over the key bar, the note, the key bar (the keys of the
//     device used last).
// A workspace (DrawerView: weapon_view_logic.h, look_view_logic.h, hardpoint_view_logic.h, squad_view_logic.h,
// room_workspace_logic.h) lays its page out between the two with armory_ui.h's controls.
//
// Keys, edge-triggered as armory_logic.h's:
//   Q / E, LB / RB   the previous / next page, all of them in one row: 房间, 武器, 外观, 载具, 小队, 地图
//   LT / RT, Z / C   what the page says (the weapons' slot, the camera), the class on the look page (StepsClass)
//   Y / F            the preset menu; X / R 更新方案 unless the page uses it; 1..8 switch; Ctrl+Z undo
//   Space / START    the primary button
//   Esc / B          back inside the page; at its first level the system menu (home) or closed (not home)
//   a character no key uses: the page's search
// Every change takes effect at once (src/armory_edit.h): a page that keeps edits writes them (Commit) before anything
// here leaves it.
#include "armory_ui.h"
#include "ui_chrome_logic.h"
#include <cwchar>
#include "i18n.h"

namespace crew::armory::nav {

enum Kind : int { kWeapons, kSquads, kVehicles, kLook, kRoom, kKinds };   // armory_tabs.h's first five

struct DrawerKeys {
    const Input* in=nullptr;
    bool press[kKeyCount]{};    // went down this frame
    int cls=-1;                 // the player's class now (-1 not known)
};
class DrawerView {
public:
    virtual void Open(int row,int cls) noexcept=0;
    // One frame. True: it took the frame's Cancel (its search cleared, a level inside it left).
    virtual bool Frame(const DrawerKeys& k) noexcept=0;
    virtual void Build(Layer* base) const noexcept=0;               // the page, armory_ui.h kY0..kY1
    virtual int Hints(uichrome::Key* out,int most) const noexcept=0;// the page's own keys usable now, at most `most`
    virtual bool Commit(wchar_t* /*why*/,std::size_t /*cap*/) noexcept { return true; }
    virtual bool Typing() const noexcept { return false; }          // its text box: the shell's keys are off
    virtual bool Takes(int /*key*/) const noexcept { return false; }// a shell key it uses itself (X)
    virtual void Search(const wchar_t* /*chars*/,int /*n*/) noexcept {}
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
    int lastEquip=kWeapons;         // the page [装备] opens: kWeapons or kLook
    int lastAssembly=kVehicles;     // the page [装配] opens: kVehicles or kSquads
    ui::Pointer at;
    bool pad=false;                 // the key bar names the pad's buttons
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
};

// ---- layout ----------------------------------------------------------------------------------------------------------
namespace geo {
inline constexpr int kTabs=4;
constexpr skin::Rect TopTab(int i) noexcept { const float x=48.f+128.f*static_cast<float>(i); return skin::Rect{x,14,x+120.f,72}; }
inline constexpr skin::Rect kPreset{588,20,888,60};
inline constexpr skin::Rect kUndo{896,20,976,60};
inline constexpr skin::Rect kOffer{984,20,1136,60};
inline constexpr skin::Rect kMission{1152,8,1588,72};
inline constexpr skin::Rect kPrimary{1612,14,1812,66};
inline constexpr skin::Rect kSystem{1824,14,1872,66};
constexpr skin::Rect PairTab(int i) noexcept { const float x=48.f+136.f*static_cast<float>(i); return skin::Rect{x,ui::kSubY0,x+128.f,ui::kSubY1}; }
constexpr skin::Rect ClassTab(int i,int n) noexcept {
    const float w=(ui::kX1-632.f)/static_cast<float>(n>0 ? n : 1),x=632.f+w*static_cast<float>(i);
    return skin::Rect{x,ui::kSubY0,x+w,ui::kSubY1};
}
}  // namespace geo

// The pages in Q / E's order; kMap is the mission select, not a page of ours.
inline constexpr int kMap=kKinds;
inline constexpr int kOrder[]={kRoom,kWeapons,kLook,kVehicles,kSquads,kMap};
constexpr int WorkspaceOf(int kind) noexcept {
    return kind==kRoom ? 0 : kind==kVehicles || kind==kSquads ? 2 : kind==kMap ? 3 : 1;
}
constexpr bool PageThere(const Hub& hub,int kind) noexcept {
    if(kind==kMap)return !hub.lobby;
    return kind>=0 && kind<kKinds && hub.views[kind] && !(hub.lobby && kind==kRoom);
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

// A key the shell or a page uses: typed, it does not start a search.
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

inline void OpenPage(HubState& h,const Hub& hub,int kind,int row) noexcept {
    if(kind<0 || kind>=kKinds || !hub.views[kind])return;
    if(OwnPage(kind))h.lastEquip=kind;
    else if(kind==kVehicles || kind==kSquads)h.lastAssembly=kind;
    h.drawer=kind;
    hub.views[kind]->Open(row,CurrentClass(hub));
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
    if(hub.room){e->ready=true;return;}
    e->sortie=true;
    Close(h.screen);
}
inline void OpenPresets(HubState& h,const Hub& hub,const Presets& ps) noexcept {
    if(!CommitView(h.screen,*hub.views[h.drawer]))return;
    h.screen.popup=Popup::actions;
    h.screen.popupCursor=ps.count>0 ? kActStore : kActNew;
    h.screen.popupTarget=ps.current;
}
inline void OpenSystem(HubState& h,const Hub& hub) noexcept {
    if(hub.systems<=0)return;
    h.screen.popup=Popup::system;
    h.screen.popupCursor=0;
}
// A left click on the two bars.
inline void ClickBars(HubState& h,const Hub& hub,const Presets& ps,const HubWords& w,const Input& in,HubEffects* e) noexcept {
    State& s=h.screen;
    DrawerView& v=*hub.views[h.drawer];
    const auto on=[&](const skin::Rect& r) noexcept { return r.Contains(in.x,in.y); };
    for(int i=0;i<geo::kTabs;++i)
        if(on(geo::TopTab(i))){GoTo(h,hub,i==0 ? kRoom : i==1 ? h.lastEquip : i==2 ? h.lastAssembly : kMap,e);return;}
    if(on(geo::kPreset)){OpenPresets(h,hub,ps);return;}
    if(on(geo::kUndo)){if((ps.canUndo || v.HasPendingEdits()) && CommitView(s,v))e->fx.op=Op::undo;return;}
    if(on(geo::kOffer)){
        if(hub.localPlayer>=0){if(CommitView(s,v))e->nextPlayer=true;}
        else if(ps.roomOffer && CommitView(s,v))e->fx.op=Op::takeRoom;
        return;
    }
    if(hub.mission && hub.mission[0] && on(geo::kMission)){GoTo(h,hub,kMap,e);return;}
    if(on(geo::kPrimary)){Primary(h,hub,e);return;}
    if(on(geo::kSystem)){OpenSystem(h,hub);return;}
    if(h.drawer==kRoom)return;
    const int first=OwnPage(h.drawer) ? kWeapons : kVehicles,second=OwnPage(h.drawer) ? kLook : kSquads;
    if(on(geo::PairTab(0)))GoTo(h,hub,first,e);
    else if(on(geo::PairTab(1)))GoTo(h,hub,second,e);
    else if(OwnPage(h.drawer))
        for(int c=0,n=ClassCount(hub);c<n;++c)if(on(geo::ClassTab(c,n))){UseClass(h,hub,w,c,e);return;}
}
}  // namespace detail

// Opened on page `kind` (-1: the first): the keys held now count as already down.
inline void Open(HubState& h,const Input& in,const Hub& hub,int kind=-1) noexcept {
    h=HubState{};
    armory::Open(h.screen,in);
    h.at.See(in);
    h.pad=in.pad;
    detail::OpenPage(h,hub,PageThere(hub,kind) && kind!=kMap ? kind : FirstPage(hub),0);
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
    DrawerView& v=*hub.views[h.drawer];
    // Every way out: the keys latched (the key that opened a page does not fire in it), the page's note said.
    struct Done {
        HubState& h;const Hub& hub;const Input& in;
        ~Done() {
            armory::Latch(h.screen,in);
            wchar_t note[kTextMost]{};
            if(hub.views[h.drawer]->TakeNote(note,kTextMost) && note[0])Note(h.screen,note);
        }
    } done{h,hub,in};
    if(Pressed(s,in,kToggle) && s.popup!=Popup::rename){
        const bool menu=s.popup!=Popup::none;
        s.popup=Popup::none;
        if(hub.home){if(!menu)OpenSystem(h,hub);}
        else if(CommitView(s,v)){e.fx.close=true;Close(s);}
        return e;
    }
    if(s.popup==Popup::system){
        const int pick=armory::detail::MenuStep(s,in,hub.systems);
        if(pick>=0 && pick<hub.systems && CommitView(s,v))e.system=pick;
        if(pick!=-1)s.popup=Popup::none;
        return e;
    }
    if(s.popup!=Popup::none){
        if(s.popup==Popup::actions)s.popupTarget=ps.current;   // the menu acts on the preset in force, switched in it or not
        armory::detail::PopupStep(s,in,ps,w,&e.fx);
        return e;
    }
    Input use=in;   // what the page sees: the characters that started its search not typed twice
    DrawerKeys k;
    k.in=&use;
    for(int i=0;i<kKeyCount;++i)k.press[i]=Pressed(s,in,i);
    k.cls=CurrentClass(hub);
    if(!v.Typing()){
        if(k.press[kNextPlayer] && hub.localPlayer>=0){if(CommitView(s,v))e.nextPlayer=true;return e;}
        if(k.press[kRoomCopy]){e.roomCopy=true;return e;}
        if(k.press[kRoomPaste]){e.roomPaste=true;return e;}
        if(in.pointer && in.y<ui::kSubY1 && (k.press[kMouseLeft] || k.press[kMouseRight])){
            if(k.press[kMouseLeft])ClickBars(h,hub,ps,hw,in,&e);
            else if(geo::kPreset.Contains(in.x,in.y))OpenPresets(h,hub,ps);
            return e;
        }
        if(const int d=(k.press[kTabNext] ? 1 : 0)-(k.press[kTabPrev] ? 1 : 0)){StepPage(h,hub,d,&e);return e;}
        for(int d=0;d<kPresetMost;++d)
            if(k.press[kDigit1+d] && d<ps.count && CommitView(s,v)){e.fx.op=Op::switchTo;e.fx.index=d;}
        if(k.press[kStore] && !v.Takes(kStore) && ps.current>=0 && CommitView(s,v)){e.fx.op=Op::store;e.fx.index=ps.current;}
        if(k.press[kUndo] && (ps.canUndo || v.HasPendingEdits()) && CommitView(s,v))e.fx.op=Op::undo;
        if(k.press[kPresetMenu])OpenPresets(h,hub,ps);
        else if(k.press[kSortie] && e.fx.op==Op::none)Primary(h,hub,&e);
        if(e.fx.op!=Op::none || s.popup!=Popup::none || !s.open || e.ready)return e;
        wchar_t chars[8]{};
        const int nchars=SearchChars(in,chars);
        if(nchars>0){v.Search(chars,nchars);use.ntyped=0;}
        if(v.StepsClass()){
            const int d=(k.press[kSubNext] ? 1 : 0)-(k.press[kSubPrev] ? 1 : 0),n=ClassCount(hub),cur=CurrentClass(hub);
            k.press[kSubNext]=k.press[kSubPrev]=false;
            if(d && n>1 && cur>=0)UseClass(h,hub,hw,Wrap(cur+d,n),&e);
            k.cls=CurrentClass(hub);
        }
    }
    if(!v.Frame(k) && k.press[kCancel] && !v.Typing()){
        if(hub.home)OpenSystem(h,hub);
        else if(CommitView(s,v)){e.fx.close=true;Close(s);}
    }
    return e;
}

// ---- the picture -----------------------------------------------------------------------------------------------------
namespace detail {
inline void DrawTopBar(Layer& b,const HubState& h,const Hub& hub,const Presets& ps,const HubWords& hw) noexcept {
    b.quads.Box(skin::Rect{-2000.f,0,skin::kWidth+2000.f,ui::kBar.y1},0xB0080C10u);
    ui::Divider(b,-2000.f,skin::kWidth+2000.f,ui::kBar.y1);
    const wchar_t* const tab[geo::kTabs]={hub.room ? EDF_TR(L"房间") : EDF_TR(L"加入房间"),EDF_TR(L"装备"),EDF_TR(L"装配"),EDF_TR(L"地图")};
    for(int i=0;i<geo::kTabs;++i){
        if((i==0 && !PageThere(hub,kRoom)) || (i==3 && !PageThere(hub,kMap)))continue;
        ui::Tab(b,geo::TopTab(i),tab[i],i==WorkspaceOf(h.drawer),h.at.Over(geo::TopTab(i)),ui::kHead);
    }
    {
        wchar_t name[kTextMost]{};
        const bool have=ps.current>=0 && ps.current<ps.count;
        if(have)_snwprintf_s(name,kTextMost,_TRUNCATE,L"%d  %ls",ps.current+1,ps.names[ps.current]);
        else CopyText(name,kTextMost,EDF_TR(L"未存为方案"));
        const skin::Rect r=geo::kPreset;
        const bool over=h.at.Over(r);
        b.quads.Box(r,over ? 0x26FFFFFFu : 0x12FFFFFFu);
        const float right=r.x1-34.f;
        int tag=-1;
        if(have && ps.modified)tag=ui::Say(b,EDF_TR(L"已改"),right,ui::MidY(r),ui::kSmall,ui::kAmber,Align::right,80.f);
        b.GiveWay(ui::Say(b,name,r.x0+14.f,ui::MidY(r),ui::kLabel,have ? skin::kText : skin::kTextDim,Align::left,right-r.x0-14.f),tag,10.f);
        const float cx=r.x1-18.f,cy=ui::MidY(r);
        b.quads.Add(cx-6.f,cy-3.f,cx+6.f,cy-3.f,cx,cy+4.f,cx,cy+4.f,skin::kTextDim,skin::kTextDim,skin::kTextDim,skin::kTextDim);
    }
    const bool undo=ps.canUndo || hub.views[h.drawer]->HasPendingEdits();
    ui::Button(b,geo::kUndo,EDF_TR(L"撤回"),ui::Kind::ghost,undo,undo && h.at.Over(geo::kUndo),false,ui::kLabel);
    if(hub.localPlayer>=0)
        ui::Button(b,geo::kOffer,hub.localPlayer==1 ? EDF_TR(L"2P · 换 1P") : EDF_TR(L"1P · 换 2P"),ui::Kind::ghost,true,h.at.Over(geo::kOffer),false,ui::kLabel);
    else if(ps.roomOffer)
        ui::Button(b,geo::kOffer,EDF_TR(L"收下队友方案"),ui::Kind::ghost,true,h.at.Over(geo::kOffer),true,ui::kLabel);
    if(!hub.lobby && hub.mission && hub.mission[0]){
        const skin::Rect r=geo::kMission;
        wchar_t over[kTextMost]{};
        if(hub.missionDifficulty && hub.missionDifficulty[0])
            _snwprintf_s(over,kTextMost,_TRUNCATE,L"%ls · %ls",hub.room ? hw.hostPick : hw.next,hub.missionDifficulty);
        else CopyText(over,kTextMost,hub.room ? hw.hostPick : hw.next);
        ui::Say(b,over,r.x1,r.y0+16.f,ui::kSmall,skin::kTextDim,Align::right,r.W());
        ui::Say(b,hub.mission,r.x1,r.y0+43.f,ui::kBody,skin::kText,Align::right,r.W());
    }
    if(!hub.lobby)
        ui::Button(b,geo::kPrimary,!hub.room ? hw.sortie : hub.ready ? hw.unready : hw.ready,
                   hub.room && hub.ready ? ui::Kind::ghost : ui::Kind::primary,true,h.at.Over(geo::kPrimary),false,ui::kHead);
    if(hub.systems>0){
        const skin::Rect r=geo::kSystem;
        const std::uint32_t ink=h.at.Over(r) ? skin::kText : skin::kTextDim;
        for(int i=-1;i<=1;++i){
            const float cy=ui::MidY(r)+8.f*static_cast<float>(i);
            b.quads.Box(skin::Rect{ui::MidX(r)-11.f,cy-1.5f,ui::MidX(r)+11.f,cy+1.5f},ink);
        }
    }
}
inline void DrawSubBar(Layer& b,const HubState& h,const Hub& hub) noexcept {
    if(h.drawer==kRoom)return;
    const bool own=OwnPage(h.drawer);
    const wchar_t* const pair[2]={own ? EDF_TR(L"武器") : EDF_TR(L"载具"),own ? EDF_TR(L"护甲与外观") : EDF_TR(L"小队")};
    const int second=own ? kLook : kSquads;
    for(int i=0;i<2;++i)ui::Tab(b,geo::PairTab(i),pair[i],(h.drawer==second)==(i==1),h.at.Over(geo::PairTab(i)));
    if(!own)return;
    for(int c=0,n=ClassCount(hub);c<n;++c)
        ui::Tab(b,geo::ClassTab(c,n),hub.classes->Name(c),c==CurrentClass(hub),h.at.Over(geo::ClassTab(c,n)));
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
    ui::Backdrop(b);
    v.Build(&b);
    detail::DrawTopBar(b,h,hub,ps,hw);
    detail::DrawSubBar(b,h,hub);
    if(status)detail::DrawStatus(b,*status);
    Chrome& c=out->chrome;
    c.bottom=true;
    c.at=b.quads.n;
    if(s.popup!=Popup::none){
        detail::AddKey(c,Caps(EDF_TR(L"确定"),L"A",nullptr,L"Enter",nullptr),h.pad);
        if(s.popup==Popup::actions && ps.count>1)detail::AddKey(c,Caps(EDF_TR(L"换方案"),L"←",L"→",L"←",L"→"),h.pad);
        detail::AddKey(c,Caps(EDF_TR(L"取消"),L"B",nullptr,L"Esc",nullptr,true),h.pad);
        if(s.popup==Popup::system){
            ui::MenuFrame(out->layer[1],EDF_TR(L"系统菜单"),hub.systems);
            for(int i=0;i<hub.systems;++i)ui::MenuRow(out->layer[1],hub.systems,i,hub.system[i],i==s.popupCursor,true);
        }else BuildPopup(s,ps,w,&out->layer[1]);
        return;
    }
    uichrome::Key keys[uichrome::kMostKeys];
    const int nh=v.Hints(keys,uichrome::kMostKeys-3);
    for(int i=0;i<nh;++i)detail::AddKey(c,keys[i],h.pad);
    if(!v.Typing()){
        detail::AddKey(c,Caps(EDF_TR(L"换页"),L"LB",L"RB",L"Q",L"E"),h.pad);
        detail::AddKey(c,Caps(EDF_TR(L"方案"),L"Y",nullptr,L"F",nullptr),h.pad);
        bool back=false;   // the page's own way back is the same key
        for(int i=0;i<nh;++i)back=back || (keys[i].kbd[0] && !std::wcscmp(keys[i].kbd[0],L"Esc"));
        if(!back)detail::AddKey(c,Caps(hub.home ? EDF_TR(L"系统菜单") : EDF_TR(L"关闭"),L"B",nullptr,L"Esc",nullptr,true),h.pad);
    }
    if(s.note[0])DrawToast(out->layer[1],s.note,s.noteWarn);
}

}  // namespace crew::armory::nav
