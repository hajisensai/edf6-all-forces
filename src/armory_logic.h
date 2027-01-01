#pragma once
// 整备 screen's shared pieces (docs/plans/plan-2026-11-24-ui-rewrite.md stage 2, the hub of
// docs/plans/plan-2026-11-28-armory-redesign.md), pure: no game, no Windows, no D3D. The plugin (src/armory.cpp) turns
// keyboard / pad / mouse into an Input each UI frame; the hub (src/armory_nav.h) and its drawers (weapon_view_logic.h,
// squad_view_logic.h, hardpoint_view_logic.h, look_view_logic.h) step on it and draw into the View published to the
// render thread (src/armory_draw.cpp paints it). Here: the lines the edit interfaces hand out (Line / Pos), the View
// (layers of quads and texts, the shared bars: Chrome), the Input, the screen State (open, the popup, the note, the
// keys' edges) and the world map handoff. tests/armory_logic_test.cpp
// drives the handoff offline, tests/armory_nav_test.cpp the shell and its menus.
// Keys are edge-triggered: an action fires on the frame a key goes down, so the key that opened the screen (still
// held) does nothing until released and pressed again (Pressed / Latch).
// One save rule (src/armory_edit.h): every change takes effect at once. A drawer that keeps edits before writing them
// (the support drawers: one atomic write) writes them before any preset operation or undo and as it closes; a failed
// write keeps it open and shows why. Nothing asks "save or discard" and nothing is discarded.
// A drawer may name a rect of the screen left uncovered (its Hole): the game draws the 3D preview before any UI layer,
// so the background and the panels are cut round it (skin::DiamondsAround / PanelAround) and every quad before the
// lines (Layer::holeQuads) is painted clipped round it (src/armory_draw.cpp).
#include "armory_skin.h"
#include "ui_chrome_logic.h"
#include "ime_gate.h"
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <iterator>

namespace crew::armory {

inline constexpr std::size_t kTextMost=160;
inline constexpr int kPresetMost=8, kSuggestMost=8;

inline void CopyText(wchar_t* to,std::size_t cap,const wchar_t* from) noexcept {
    if(cap==0)return;
    std::size_t i=0;
    if(from)
        for(;i+1<cap && from[i];++i)to[i]=from[i];
    to[i]=0;
}

// How a name out of the game's tables is shown: its full-width letters, digits and the signs between them half as wide,
// the full-width space too ("ＰＡ－１１" is "PA-11"). The Chinese punctuation stays. Only for the screen: what is stored, sent
// and searched is the name as it is (the search folds both: weapon_list_logic.h).
constexpr wchar_t HalfWidth(wchar_t c) noexcept {
    if(c==0x3000)return L' ';
    if((c>=0xFF10 && c<=0xFF19) || (c>=0xFF21 && c<=0xFF3A) || (c>=0xFF41 && c<=0xFF5A))return static_cast<wchar_t>(c-0xFEE0);
    switch(c){
    case 0xFF03: case 0xFF05: case 0xFF06: case 0xFF0A: case 0xFF0B: case 0xFF0D: case 0xFF0E: case 0xFF0F: case 0xFF1D: case 0xFF3F:   // # % & * + - . / = _
        return static_cast<wchar_t>(c-0xFEE0);
    default:return c;
    }
}
inline void CopyShown(wchar_t* to,std::size_t cap,const wchar_t* from) noexcept {
    CopyText(to,cap,from);
    for(std::size_t i=0;i<cap && to[i];++i)to[i]=HalfWidth(to[i]);
}

// A line of a column: the label, optionally a value (details: drawn right, with arrows when the field steps).
struct Line {
    wchar_t label[kTextMost]{};
    wchar_t value[kTextMost]{};
    bool steps=false;   // left / right change it
    bool acts=false;    // confirm does something
    bool dim=false;     // shown greyed (unavailable)
    std::uint32_t chip=0;   // a colour swatch (0xAARRGGBB) beside the value; 0 none
};

// Where the cursor is on a page.
struct Pos { int sub=0,row=0,item=0,field=0; };

// ---- what the render thread draws ------------------------------------------------------------------------------------
enum class Align : std::uint8_t { left,centre,right };
// maxW > 0: at most that wide, fitted (smaller, then cut with an ellipsis: src/text_fit.h, ui_text.h Fit). A text that
// yields (yieldTo: an index of the same layer, drawn before it) gets only what that one leaves of maxW: its room ends
// `gap` before the other's drawn edge (a row's label before its value, the hint bar's keys before the note). size2 > 0:
// it may take two rows of that size, their tops at rowY.
struct Text {
    wchar_t s[kTextMost]{};
    float x=0,y=0,size=24,maxW=0;
    std::uint32_t argb=skin::kText;
    Align align=Align::left;
    bool bold=false;
    bool mid=false;            // y is the line's middle, not its top
    bool goesOn=false;         // the next row of the text before it (SayWrapped): one font for all of them
    std::int16_t yieldTo=-1;
    float gap=0,size2=0;
    float rowY[2]{};
};
struct Layer {
    static constexpr int kTextMost=320;
    skin::Quads quads;
    Text texts[kTextMost];
    int nt=0;
    int droppedTexts=0;
    // The rect left uncovered (W / H 0: none): quads [0, holeQuads) are painted around it, the rest over it.
    skin::Rect hole{};
    int holeQuads=0;
    // The text's index (-1: the layer is full).
    int Say(const wchar_t* s,float x,float y,float size,std::uint32_t argb,Align a=Align::left,bool bold=false,
            float maxW=0) noexcept {
        if(nt>=kTextMost){++droppedTexts;return -1;}
        Text& t=texts[nt++];
        t=Text{};   // the last picture's: no yielding, no second row left over
        CopyText(t.s,armory::kTextMost,s);
        t.x=x;t.y=y;t.size=size;t.argb=argb;t.align=a;t.bold=bold;t.maxW=maxW;
        return nt-1;
    }
    // Text `i` gives way to text `to` (both said; `to` first wins its width), `gap` between them.
    void GiveWay(int i,int to,float gap) noexcept {
        if(i<0 || i>=nt || to<0 || to>=nt || to==i)return;
        texts[i].yieldTo=static_cast<std::int16_t>(to);texts[i].gap=gap;
    }
    // Text `i` may take two rows `size2` tall, their tops at y0 / y1.
    void TwoRows(int i,float size2,float y0,float y1) noexcept {
        if(i<0 || i>=nt)return;
        texts[i].size2=size2;texts[i].rowY[0]=y0;texts[i].rowY[1]=y1;
    }
    // Multi-line wrapped text (never silently truncated into one narrow line): breaks by estimated CJK/Latin advance
    // so notices, host rules, chat lines, and weapon descriptions always display completely. Returns rows emitted.
    int SayWrapped(const wchar_t* s,float x,float y,float size,std::uint32_t argb,float maxW,float lineStep,
                   int maxLines,bool bold=false) noexcept {
        return Wrap(this,s,x,y,size,argb,maxW,lineStep,maxLines,bold);
    }
    // The rows SayWrapped would emit.
    static int WrappedRows(const wchar_t* s,float size,float maxW,int maxLines) noexcept {
        return Wrap(nullptr,s,0,0,size,0,maxW,0,maxLines,false);
    }
private:
    static bool Wide(wchar_t c) noexcept { return c>=0x2E80; }
    static bool Latin(wchar_t c) noexcept { return (c>=L'0' && c<=L'9') || (c>=L'A' && c<=L'Z') || (c>=L'a' && c<=L'z') || (c>=0xC0 && c<0x250); }
    static bool NoStart(wchar_t c) noexcept { return c && std::wcschr(L"\x3001\x3002\xFF0C\xFF0E\xFF1A\xFF1B\xFF01\xFF1F\xFF09\x300D\x300F\x3011\x300B\x3009\x201D\x2019\x2026\x00B7\x30FB\x30FC,.:;!?)]%",c)!=nullptr; }
    static bool NoEnd(wchar_t c) noexcept { return c && std::wcschr(L"\xFF08\x300C\x300E\x3010\x300A\x3008\x201C\x2018([",c)!=nullptr; }
    // May a row end before s[at]? 2: at a word or list mark (a space, 、 , \x00B7); 1: between two characters of CJK text;
    // 0: no. A Latin word is never parted from the CJK one after it ("IP 地址", "Steam 编号", "IPアドレス").
    static int BreakBefore(const wchar_t* from,const wchar_t* at) noexcept {
        if(at[-1]==L' ')return 0;      // a run of spaces is left at its first
        const wchar_t* a=at-1;
        const wchar_t* b=at;
        while(*b==L' ')++b;
        while(a>from && *a==L' ')--a;
        if(NoStart(*b) || NoEnd(*a) || (Latin(*a) && Wide(*b)))return 0;
        if(*at==L' ' || *a==L'\x3001' || *a==L',' || *a==L'\x00B7')return 2;
        return Wide(*a) && !(*b>=0xDC00 && *b<0xE000) ? 1 : 0;
    }
    static int Wrap(Layer* to,const wchar_t* s,float x,float y,float size,std::uint32_t argb,float maxW,float lineStep,
                    int maxLines,bool bold) noexcept {
        if(!s || !*s || !(maxW>0.f) || maxLines<=0)return 0;
        const float em=size>0.f ? size : 20.f;
        const auto advance=[em](wchar_t c) noexcept -> float {
            if(c==L'\n')return 0.f;
            return c>=0x2E80 ? em : em*0.56f;
        };
        int rows=0;
        const wchar_t* p=s;
        while(*p && rows<maxLines){
            while(*p==L' ' && rows>0)++p;
            if(!*p)break;
            if(*p==L'\n'){++p;++rows;continue;}
            float w=0.f;
            const wchar_t* end=p;
            const wchar_t* mark=nullptr;
            const wchar_t* any=nullptr;
            float markAt=0.f;
            while(*end && *end!=L'\n'){
                const int may=end>p ? BreakBefore(p,end) : 0;
                if(may==2){mark=end;markAt=w;}
                else if(may==1)any=end;
                const float cw=advance(*end);
                if(w+cw>maxW && end>p)break;
                w+=cw;
                ++end;
            }
            // at a mark, unless that leaves the row half empty and CJK text can be parted further on
            if(*end && *end!=L'\n' && rows+1<maxLines) {
                if(mark && (markAt*2.f>=maxW || !any || any<mark))end=mark;
                else if(any)end=any;
            }
            if(to){
                wchar_t line[armory::kTextMost]{};
                std::size_t len=static_cast<std::size_t>(end-p);
                if(len>=armory::kTextMost)len=armory::kTextMost-1;
                for(std::size_t i=0;i<len;++i)line[i]=p[i];
                line[len]=0;
                const int at=to->Say(line,x,y+lineStep*static_cast<float>(rows),size,argb,Align::left,bold,maxW);
                if(at>0 && p!=s)to->texts[at].goesOn=true;
            }
            ++rows;
            p=end;
            if(*p==L'\n')++p;
        }
        return rows;
    }
};
// A text's horizontal extent as drawn (none: nothing drawn).
struct Edge { bool on=false; float x0=0,x1=0; };
inline Edge EdgeOf(const Text& t,float w) noexcept {
    if(!(w>0.f))return Edge{};
    const float x0=t.align==Align::left ? t.x : t.align==Align::right ? t.x-w : t.x-w*0.5f;
    return Edge{true,x0,x0+w};
}
// The width text `t` may take beside `other` (drawn): its maxW, less what reaches into it from the other side.
inline float RoomBeside(const Text& t,const Edge& other) noexcept {
    float room=t.maxW;
    if(other.on) {
        float until=room;
        if(t.align==Align::left && other.x0>t.x)until=other.x0-t.gap-t.x;
        else if(t.align==Align::right && other.x1<t.x)until=t.x-(other.x1+t.gap);
        if(!(room>0.f) || until<room)room=until;
    }
    return room;
}
// The shared top / bottom bars of the plugin screens (src/ui_chrome.h: the same on every page), held by value (the View
// is copied to the render thread): painted over layer 0's quads [0, at) (the background), under the rest of layer 0
// (what sits on the bars: the chips, the sortie button) and every text of it.
struct ChromeKey {
    wchar_t pad[2][8]{};
    wchar_t kbd[2][16]{};
    wchar_t label[kTextMost]{};
    bool right=false, bold=false;
    std::uint32_t ink=0;
};
struct Chrome {
    bool top=false, bottom=false;
    uichrome::TopKind kind=uichrome::TopKind::hub;
    wchar_t title[kTextMost]{}, subtitle[kTextMost]{}, right[kTextMost]{};
    int keys=0;
    ChromeKey key[uichrome::kMostKeys]{};
    int at=0;
    void Top(const wchar_t* t,const wchar_t* sub,const wchar_t* r,uichrome::TopKind k) noexcept {
        top=true;kind=k;
        CopyText(title,kTextMost,t);CopyText(subtitle,kTextMost,sub);CopyText(right,kTextMost,r);
    }
    // One key of the bottom bar (bottom set); false: the bar is full.
    bool Add(const uichrome::Key& k) noexcept {
        bottom=true;
        if(keys>=uichrome::kMostKeys)return false;
        ChromeKey& c=key[keys++];
        for(int i=0;i<2;++i){CopyText(c.pad[i],std::size(c.pad[i]),k.pad[i]);CopyText(c.kbd[i],std::size(c.kbd[i]),k.kbd[i]);}
        CopyText(c.label,kTextMost,k.label);
        c.right=k.right;c.bold=k.bold;c.ink=k.ink;
        return true;
    }
    // Key `i` as the bar takes it (its strings this Chrome's).
    uichrome::Key KeyOf(int i) const noexcept {
        uichrome::Key k;
        if(i<0 || i>=keys)return k;
        const ChromeKey& c=key[i];
        for(int j=0;j<2;++j){k.pad[j]=c.pad[j];k.kbd[j]=c.kbd[j];}
        k.label=c.label;k.right=c.right;k.bold=c.bold;k.ink=c.ink;
        return k;
    }
};
// Two layers: the screen, then the popup over it (quads of a layer under its texts); the bars in the first.
struct View {
    Layer layer[2];
    Chrome chrome;
    bool open=false;
    uiskin::Theme theme{};   // the mission's look (src/ui_skin_logic.h): its colour set and background layer; kept by Clear
    void Clear() noexcept {
        for(Layer& l:layer){l.quads.n=0;l.quads.dropped=0;l.nt=0;l.droppedTexts=0;l.hole=skin::Rect{};l.holeQuads=0;}
        chrome=Chrome{};
        open=false;
    }
};

// ---- input ------------------------------------------------------------------------------------------------------------
// src/armory_keys.h says which key of the keyboard / the pad each is; src/armory_nav.h what it does.
enum Key : int {
    kUp,kDown,kLeft,kRight,kConfirm,kCancel,kTabPrev,kTabNext,kSubPrev,kSubNext,kStore,kPresetMenu,kBackspace,
    kToggle,kAltPrev,kAltNext,kJumpPrev,kJumpNext,kSearch,kMouseLeft,kMouseRight,kDigit1,kDigit8=kDigit1+7,
    kSortie,kUndo,kDelete,kRoomCopy,kRoomPaste,kNextPlayer,kKeyCount
};
struct Input {
    bool held[kKeyCount]{};
    bool pointer=false;   // x / y valid (the cursor over the window, design units)
    float x=0,y=0;
    int wheel=0;          // notches since the last frame, + away from the user (up)
    // The right stick past its dead zone, -1..1 (+ right / up), and the seconds since the last frame (0: not known):
    // the 3D view turns with it (Viewport::Look).
    float lookX=0,lookY=0,dt=0;
    wchar_t typed[ime::kTypedMost]{};   // characters typed since the last frame (WM_CHAR): only an open text box reads them
    int ntyped=0;
    bool pad=false;       // the pad was used last (the key bar names its buttons), else the keyboard / mouse
};

// The stock UI sound of what a frame did (HubEffects::cue; src/worldmap.h worldmapui::Sound): nothing done, none.
enum class Cue : int { none, move, confirm, cancel };

// ---- effects -------------------------------------------------------------------------------------------------------
// The preset chips as the runtime knows them this frame.
struct Presets {
    int count=0;                              // 0..kPresetMost
    int current=-1;                           // 0-based, -1 none
    wchar_t names[kPresetMost][kTextMost]{};
    bool modified=false;                      // what is in force is not the current preset (src/armory_edit.h Holds)
    bool canUndo=false;                       // a change to undo (src/armory_edit.h Session)
    bool roomOffer=false;                     // a room member's shared preset to take (src/preset_share_room.h)
};

// What the runtime does after Step (at most one preset operation per frame).
// share: the preset's code (src/preset_share.h) to the clipboard (and the room); import / takeRoom: a new preset of the
// clipboard's code / the room's latest share.
enum class Op : std::uint8_t { none,switchTo,store,add,copy,rename,remove,undo,share,import,takeRoom };
struct Effects {
    bool close=false;
    Op op=Op::none;
    int index=-1;                  // the preset (switchTo, store, copy, rename, remove, share)
    wchar_t name[kTextMost]{};     // add / copy / rename
};

// Localized words (hudtext), given by the runtime.
struct Words {
    const wchar_t* actions[9]{};      // PopupAction order: 更新方案, 另存为新方案, 撤销, 复制, 改名, 分享, 导入, 收下, 删除
    const wchar_t* renameTitle=L"";
    const wchar_t* suggest[kSuggestMost]{};   // names a pad cycles for a rename / new preset
    int nsuggest=0;
};

// The status strip over the key bar (the old room menu's status lines): the start held back and why, the last
// save's result, the variant generator, the host's settings, the room's sync, the PvP wait. The runtime fills it each
// frame (armory.cpp FillStatus); at most kStatusMost, in the order added, a warning drawn orange-red.
inline constexpr int kStatusMost=4;
struct StatusLines {
    wchar_t text[kStatusMost][kTextMost]{};
    bool warn[kStatusMost]{};
    int n=0;
    void Add(const wchar_t* line,bool isWarn) noexcept {
        if(n>=kStatusMost || !line || !*line)return;
        CopyText(text[n],kTextMost,line);
        warn[n++]=isWarn;
    }
};
inline constexpr std::uint32_t kStatusWarn=0xFFE05A3Cu;

// What is over the page (src/armory_popup.h): the preset menu, its name box, the shell's own menu (armory_nav.h
// Hub::system), a question before something that cannot be taken back (State::ask).
enum class Popup : std::uint8_t { none,actions,rename,system,ask };
// 更新方案 (store into the preset), 另存为新方案 (a new preset of what is in force), 撤销, then the book's own; 分享方案码,
// 导入方案码, 收下房间分享的方案 (src/preset_share.h; 2026-11-29 "方案支持一键分享"); 删除 last.
enum PopupAction : int { kActStore,kActNew,kActUndo,kActCopy,kActRename,kActShare,kActImport,kActTakeRoom,kActDelete,kActCount };
static_assert(kActCount==static_cast<int>(sizeof(Words::actions)/sizeof(Words::actions[0])),"a word for every action");

struct State {
    bool open=false;
    Popup popup=Popup::none;
    int popupTarget=-1;           // the preset the popup acts on
    int renameAction=kActRename;  // kActNew / kActCopy / kActRename: what the typed name is for
    wchar_t renameText[kTextMost]{};
    int suggestCursor=-1;
    int ask=-1;                   // Popup::ask: the page's control asked about; -1 the preset popupTarget to delete
    wchar_t askTitle[kTextMost]{};
    wchar_t askVerb[kTextMost]{};
    bool prev[kKeyCount]{};
    float holdTime[kKeyCount]{};
    bool repeatFire[kKeyCount]{};
    wchar_t note[kTextMost]{};
    bool noteWarn=true;
    int noteFrames=0;
};

inline constexpr int kNoteFrames=240;

inline void Note(State& s,const wchar_t* text,bool warn=true) noexcept {
    CopyText(s.note,kTextMost,text);
    s.noteWarn=warn;
    s.noteFrames=kNoteFrames;
}

// Open: the keys held now count as already down (the opening key does not fire again).
inline void Open(State& s,const Input& in) noexcept {
    s=State{};
    s.open=true;
    for(int k=0;k<kKeyCount;++k)s.prev[k]=in.held[k];
}
inline void Close(State& s) noexcept {
    s.open=false;
    s.popup=Popup::none;
}

namespace detail {
inline constexpr float kRepeatDelay=0.32f;
inline constexpr float kRepeatRate=0.055f;
inline constexpr bool Repeatable(int k) noexcept {
    return k==kUp || k==kDown || k==kLeft || k==kRight || k==kJumpPrev || k==kJumpNext || k==kBackspace;
}
inline int Clamp(int v,int lo,int hi) noexcept { return v<lo ? lo : v>hi ? hi : v; }
inline int Wrap(int v,int n) noexcept { return n<=0 ? 0 : ((v%n)+n)%n; }
inline bool Pressed(const State& s,const Input& in,int k) noexcept {
    return in.held[k] && (!s.prev[k] || s.repeatFire[k]);
}

// A menu in the middle of the screen: `n` rows under its head. The preset popup and the system menu (armory_nav.h) are
// this one box; a question and the name box take kAskRows of it, their two buttons on its last row.
inline constexpr float kMenuW=560.f,kMenuHead=76.f,kMenuRow=52.f,kMenuPad=24.f;
inline skin::Rect MenuBox(int n) noexcept {
    const float h=kMenuHead+kMenuRow*static_cast<float>(n)+kMenuPad,x=(skin::kWidth-kMenuW)*0.5f,y=(skin::kHeight-h)*0.5f;
    return skin::Rect{x,y,x+kMenuW,y+h};
}
inline skin::Rect MenuLine(int n,int i) noexcept {
    const skin::Rect b=MenuBox(n);
    const float y=b.y0+kMenuHead+kMenuRow*static_cast<float>(i);
    return skin::Rect{b.x0+kMenuPad,y,b.x1-kMenuPad,y+kMenuRow};
}
inline skin::Rect PopupBox() noexcept { return MenuBox(kActCount); }
inline skin::Rect PopupLine(int i) noexcept { return MenuLine(kActCount,i); }
// The presets, one under the other, joined to the left side of the preset popup: the one in force is changed here.
inline constexpr float kBookW=320.f;
inline skin::Rect BookBox() noexcept {
    const skin::Rect b=PopupBox();
    return skin::Rect{b.x0-kBookW,b.y0,b.x0,b.y1};
}
inline skin::Rect BookLine(int i) noexcept {
    const skin::Rect b=BookBox(),r=PopupLine(i);
    return skin::Rect{b.x0+kMenuPad,r.y0,b.x1,r.y1};
}
static_assert(kPresetMost<=kActCount,"every preset has a line");
inline constexpr int kAskRows=3;   // the question / the name box, a line of its own, the two buttons
inline skin::Rect AskButton(bool yes) noexcept {
    const skin::Rect r=MenuLine(kAskRows,kAskRows-1);
    const float mid=(r.x0+r.x1)*0.5f;
    return yes ? skin::Rect{mid+6.f,r.y0+2.f,r.x1,r.y1-2.f} : skin::Rect{r.x0,r.y0+2.f,mid-6.f,r.y1-2.f};
}
inline bool AppendChar(wchar_t* text,wchar_t c) noexcept {
    std::size_t n=0;
    while(n<kTextMost && text[n])++n;
    if(n+1>=kTextMost || c<0x20 || c==0x7F)return false;
    text[n]=c;text[n+1]=0;
    return true;
}
inline void PopChar(wchar_t* text) noexcept {
    std::size_t n=0;
    while(n<kTextMost && text[n])++n;
    if(n>0)text[n-1]=0;
}

inline void StartRename(State& s,const Presets& ps,int action,int target) noexcept {
    s.popup=Popup::rename;
    s.renameAction=action;
    s.popupTarget=target;
    s.suggestCursor=-1;
    if(action==kActNew)s.renameText[0]=0;
    else CopyText(s.renameText,kTextMost,target>=0 && target<ps.count ? ps.names[target] : L"");
}

}  // namespace detail

// 整备 closed for the world map: what it drew stays drawn over its screen until the select is in place (no frame of the
// HQ / room menu between them; armory.cpp). The select in place (the render thread's word) ends it at once; one UI
// frame of the held screen at a time here: asked (until the closing key is released and the select button pressed;
// the screen losing its input first: something else came over it, ended), pressed (the press made the select: the
// screen loses its input or the select draws; neither by the second frame with input after the press: nothing opened,
// ended), away (the select over it; the screen has its input again and the select no longer draws: it closed, ended).
enum class Handoff : std::uint8_t { none, asked, pressed, away };
struct HandoffState { Handoff phase=Handoff::none; int idle=0; };
inline void HandoffAsk(HandoffState& h) noexcept { h=HandoffState{};h.phase=Handoff::asked; }
inline void HandoffPressed(HandoffState& h,bool pressed) noexcept {
    if(h.phase!=Handoff::asked)return;
    h.phase=pressed ? Handoff::pressed : Handoff::none;
    h.idle=0;
}
// `selectDrawn`: the select drew since the last frame. False: the hold ended (phase none).
inline bool HandoffFrame(HandoffState& h,bool hasInput,bool selectDrawn) noexcept {
    switch(h.phase) {
        case Handoff::none: return false;
        case Handoff::asked: if(!hasInput)h.phase=Handoff::none;break;
        case Handoff::pressed:
            if(!hasInput || selectDrawn)h.phase=Handoff::away;
            else if(++h.idle>=2)h.phase=Handoff::none;
            break;
        case Handoff::away: if(hasInput && !selectDrawn)h.phase=Handoff::none;break;
    }
    return h.phase!=Handoff::none;
}

// Whether the HQ's / the room's stock picture is on the screen, as that screen's draw finds it: what the stock soldier
// panel (HUiHQCurrentStatus, a window of its own drawn before the screen) may be drawn with. `home`: 整备 is the screen's
// picture: only a stock sub-screen over it (the screen hidden after it had been shown: 战历, the settings) is stock; a
// screen not shown yet or a replaced one on its way out is not. Else: whatever 整备 did not paint.
inline bool StockPicture(bool home,bool shown,bool wasShown,bool painted) noexcept {
    return home ? !shown && wasShown : !painted;
}

// 整备 asked by the world map (B / Esc, armory.h AskOpen) opens on the screen under the select at once, while the
// select is still closing the stock way over it: it waits. Waiting it is drawn (over the select by the select's own draw,
// worldmap.cpp; on its screen once the select is gone) but reads nothing and takes nothing, and the screen having no
// input is not "something came over 整备": the screen is not closed for it, and there is nothing to write (the screen
// losing its input once open writes a drawer's kept edits, armory.cpp CommitEdits; a waiting screen has taken no key,
// so no page holds an edit yet). The first frame the screen has its input it arrives: the keys held then count as
// already down (Latch), as at Open.
enum class Arrival : std::uint8_t { none, waiting };
enum class ArrivalStep : std::uint8_t { open, waiting, arrived };
inline ArrivalStep ArrivalFrame(Arrival& a,bool hasInput) noexcept {
    if(a!=Arrival::waiting)return ArrivalStep::open;
    if(!hasInput)return ArrivalStep::waiting;
    a=Arrival::none;
    return ArrivalStep::arrived;
}
inline void Latch(State& s,const Input& in) noexcept {
    const float dt=in.dt>0.f ? (in.dt<0.25f ? in.dt : 0.25f) : 0.f;
    for(int k=0;k<kKeyCount;++k){
        const bool was=s.prev[k];
        const bool now=in.held[k];
        s.prev[k]=now;
        if(now && was && detail::Repeatable(k)){
            s.holdTime[k]+=dt;
            if(s.holdTime[k]>=detail::kRepeatDelay){
                s.holdTime[k]-=detail::kRepeatRate;
                s.repeatFire[k]=true;
            }else{
                s.repeatFire[k]=false;
            }
        }else{
            s.holdTime[k]=0.f;
            s.repeatFire[k]=false;
        }
    }
}

}  // namespace crew::armory

