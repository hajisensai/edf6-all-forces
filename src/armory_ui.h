#pragma once
// The 整备 pages' shared controls (docs/design-2026-12-22-armory-ui.md): the grid, the type scale, the states and every
// control a page draws (tabs, rows, buttons, steppers, section heads, badges, scroll bars). A page lays out and hit
// tests with the rects here and draws only through these functions, so all pages look and answer alike. Pure (quads and
// texts into a Layer); tests/armory_ui_test.cpp.
//
// The rules the controls follow:
//  - No frames. A group is told by the space round it; a panel is one flat dark surface; a row has no box of its own.
//  - One accent: the orange cursor bar is where the keys are, nowhere else. The set's accent colour fills what is picked
//    and the page's one primary button.
//  - Three inks: kText what to read, kTextDim what goes with it, Off what cannot be used now.
#include "armory_logic.h"
#include "i18n.h"
#include <cmath>

namespace crew::armory::ui {

// --- type scale (design units) ---
inline constexpr float kTitle=30.f,kHead=24.f,kBody=20.f,kLabel=18.f,kSmall=16.f;

// --- grid ---
inline constexpr float kSide=48.f,kGap=24.f,kPad=20.f,kRow=44.f;
inline constexpr float kX0=kSide,kX1=skin::kWidth-kSide;
inline constexpr skin::Rect kBar{0,0,skin::kWidth,80};             // the shell's bar
inline constexpr float kSubY0=92.f,kSubY1=136.f;                   // a page's own tabs
inline constexpr float kY0=152.f,kY1=976.f;                        // the page
inline constexpr skin::Rect kStatus{kX0,984,kX1,1010};             // the status line, over the key bar
inline constexpr skin::Rect kList{kX0,kY0,608,kY1};                // left: what to pick
inline constexpr skin::Rect kStage{632,kY0,1352,kY1};              // middle: the 3D view
inline constexpr skin::Rect kDetail{1376,kY0,kX1,kY1};             // right: the picked thing

// --- inks / fills ---
inline constexpr std::uint32_t kOff=0xFF6C675Au;          // cannot be used now
inline constexpr std::uint32_t kLineInk=0x2EFFFFFFu;      // a divider
inline constexpr std::uint32_t kGood=0xFF7FD48Au,kBad=0xFFE8705Au,kAmber=0xFFF5B742u;
constexpr std::uint32_t Alpha(std::uint32_t c,std::uint32_t a) noexcept { return (c&0x00FFFFFFu)|(a<<24); }
inline std::uint32_t Accent() noexcept { return uiskin::PaletteOf(uiskin::Current().set).accent; }
inline std::uint32_t Base() noexcept { return uiskin::ScreenBase(uiskin::Current().bg); }

constexpr skin::Rect Inset(const skin::Rect& r,float x,float y) noexcept { return skin::Rect{r.x0+x,r.y0+y,r.x1-x,r.y1-y}; }
constexpr float MidY(const skin::Rect& r) noexcept { return (r.y0+r.y1)*0.5f; }
constexpr float MidX(const skin::Rect& r) noexcept { return (r.x0+r.x1)*0.5f; }
// Row `i` of a list from `top`.
constexpr skin::Rect RowAt(const skin::Rect& area,float top,int i,float h=kRow) noexcept {
    return skin::Rect{area.x0,top+h*static_cast<float>(i),area.x1,top+h*static_cast<float>(i+1)};
}

// --- the pointer, as a page saw it last ---
struct Pointer {
    bool on=false,moved=false;
    float x=0,y=0;
    void See(const Input& in) noexcept {
        moved=in.pointer && (!on || in.x!=x || in.y!=y);
        on=in.pointer;x=in.x;y=in.y;
    }
    bool Over(const skin::Rect& r) const noexcept { return on && r.Contains(x,y); }
};

// The first row shown so row `at` of `n` is among the `vis` shown.
constexpr int Scrolled(int first,int at,int vis,int n) noexcept {
    if(at<first)first=at;
    if(at>=first+vis)first=at-vis+1;
    const int most=n>vis ? n-vis : 0;
    return first>most ? most : first<0 ? 0 : first;
}

// --- text ---
// One line, its middle on `cy`.
inline int Say(Layer& b,const wchar_t* s,float x,float cy,float size,std::uint32_t ink=skin::kText,Align a=Align::left,
               float maxW=0) noexcept {
    const int i=b.Say(s,x,cy,size,ink,a,false,maxW);
    if(i>=0)b.texts[i].mid=true;
    return i;
}
// `label` at the left of `r`, `value` at its right; the label gives way.
inline void Pair(Layer& b,const skin::Rect& r,const wchar_t* label,const wchar_t* value,float size=kBody,
                 std::uint32_t labelInk=skin::kTextDim,std::uint32_t valueInk=skin::kText) noexcept {
    const int l=Say(b,label,r.x0,MidY(r),size,labelInk,Align::left,r.W());
    if(!value || !*value)return;
    const int v=Say(b,value,r.x1,MidY(r),size,valueInk,Align::right,r.W()*0.72f);
    b.GiveWay(l,v,16.f);
}

// --- surfaces ---
// The page behind everything: flat, past the design space (ui_fit.h kBleed).
inline void Backdrop(Layer& b) noexcept {
    b.quads.Box(skin::Rect{-2000.f,-2000.f,skin::kWidth+2000.f,skin::kHeight+2000.f},Alpha(Base(),0xE4));
}
inline void Surface(Layer& b,const skin::Rect& r) noexcept { b.quads.Box(r,Alpha(0xFF05080Bu,0x78)); }
inline void Divider(Layer& b,float x0,float x1,float y) noexcept { b.quads.Box(skin::Rect{x0,y,x1,y+1.f},kLineInk); }
// A group's head: its name, a value at the right end, the line under it. Takes kHeadH.
inline constexpr float kHeadH=40.f;
inline void Section(Layer& b,float x0,float x1,float y,const wchar_t* name,const wchar_t* right=nullptr,bool focus=false) noexcept {
    Pair(b,skin::Rect{x0,y,x1,y+kHeadH-4.f},name,right,kLabel,focus ? skin::kCursor : skin::kTextDim,skin::kTextDim);
    Divider(b,x0,x1,y+kHeadH-4.f);
}

// --- rows ---
struct RowLook {
    bool cursor=false;   // the keys are here
    bool picked=false;   // chosen, the keys elsewhere
    bool hover=false;
};
inline void RowFill(Layer& b,const skin::Rect& r,const RowLook& k) noexcept {
    if(k.cursor){
        const std::uint32_t l=Alpha(Accent(),0xA8),e=Alpha(Accent(),0x40);
        b.quads.Add(r.x0,r.y0,r.x1,r.y0,r.x0,r.y1,r.x1,r.y1,l,e,l,e);
        b.quads.Box(skin::Rect{r.x0,r.y0,r.x0+4.f,r.y1},skin::kCursor);
    }else if(k.picked)b.quads.Box(r,0x26FFFFFFu);
    else if(k.hover)b.quads.Box(r,0x12FFFFFFu);
}
// A filled diamond before a row's text: this one is in force.
inline void Mark(Layer& b,float cx,float cy,std::uint32_t c=skin::kCursor,float s=6.f) noexcept {
    b.quads.Add(cx,cy-s,cx+s,cy,cx-s,cy,cx,cy+s,c,c,c,c);
}

// --- tabs: words with a line under the one shown ---
inline void Tab(Layer& b,const skin::Rect& r,const wchar_t* text,bool on,bool hover,float size=kBody) noexcept {
    Say(b,text,MidX(r),MidY(r),size,on || hover ? skin::kText : skin::kTextDim,Align::centre,r.W());
    if(on)b.quads.Box(skin::Rect{r.x0+8.f,r.y1-4.f,r.x1-8.f,r.y1-1.f},skin::kCursor);
}

// --- buttons ---
enum class Kind : std::uint8_t { primary,ghost,danger };
inline void Button(Layer& b,const skin::Rect& r,const wchar_t* text,Kind k,bool usable=true,bool hover=false,bool cursor=false,
                   float size=kBody) noexcept {
    std::uint32_t fill=0x1CFFFFFFu,ink=skin::kText;
    if(k==Kind::primary)fill=Alpha(Accent(),hover ? 0xFFu : 0xE0u);
    else if(hover)fill=0x34FFFFFFu;
    if(k==Kind::danger)ink=kBad;
    if(!usable){fill=0x0EFFFFFFu;ink=kOff;}
    b.quads.Box(r,fill);
    if(cursor)b.quads.Box(skin::Rect{r.x0,r.y0,r.x0+4.f,r.y1},skin::kCursor);
    if(text && *text)Say(b,text,MidX(r),MidY(r),size,ink,Align::centre,r.W()-16.f);
}
// A filter / choice: filled when on, words alone when off.
inline void Chip(Layer& b,const skin::Rect& r,const wchar_t* text,bool on,bool hover,bool cursor=false,float size=kLabel) noexcept {
    if(on)b.quads.Box(r,Alpha(Accent(),0x90));
    else b.quads.Box(r,hover ? 0x26FFFFFFu : 0x10FFFFFFu);
    if(cursor)b.quads.Box(skin::Rect{r.x0,r.y1-3.f,r.x1,r.y1},skin::kCursor);
    Say(b,text,MidX(r),MidY(r),size,on || hover || cursor ? skin::kText : skin::kTextDim,Align::centre,r.W()-10.f);
}
// Choices side by side in one strip (the camera): the picked one filled.
inline skin::Rect SegmentAt(const skin::Rect& r,int i,int n) noexcept {
    const float w=r.W()/static_cast<float>(n);
    return skin::Rect{r.x0+w*static_cast<float>(i),r.y0,r.x0+w*static_cast<float>(i+1),r.y1};
}
inline void Segments(Layer& b,const skin::Rect& r,const wchar_t* const* text,int n,int on,const Pointer& p) noexcept {
    b.quads.Box(r,0xE0080C10u);
    for(int i=0;i<n;++i){
        const skin::Rect s=SegmentAt(r,i,n);
        if(i==on)b.quads.Box(s,0x3CFFFFFFu);
        Say(b,text[i],MidX(s),MidY(s),kSmall,i==on || p.Over(s) ? skin::kText : skin::kTextDim,Align::centre,s.W()-8.f);
    }
}
// A colour to pick: `argb`, or (0) the stock one, by name. A mark on the one in force.
inline void Swatch(Layer& b,const skin::Rect& r,std::uint32_t argb,const wchar_t* stock,bool on,bool hover,bool cursor=false) noexcept {
    if(argb){
        b.quads.Box(skin::Rect{r.x0-1.f,r.y0-1.f,r.x1+1.f,r.y1+1.f},hover ? 0xB0FFFFFFu : 0x40FFFFFFu);
        b.quads.Box(r,argb);
    }else{
        b.quads.Box(r,hover ? 0x26FFFFFFu : 0x10FFFFFFu);
        Say(b,stock,MidX(r)+(on ? 7.f : 0.f),MidY(r),kSmall,on || hover ? skin::kText : skin::kTextDim,Align::centre,r.W()-(on ? 20.f : 6.f));
    }
    if(on){
        const float x=argb ? MidX(r) : r.x0+11.f;
        if(argb)Mark(b,x,MidY(r),0xE0101418u,12.f);
        Mark(b,x,MidY(r),argb ? skin::kText : skin::kCursor,argb ? 7.f : 5.f);
    }
    if(cursor)b.quads.Box(skin::Rect{r.x0,r.y1+2.f,r.x1,r.y1+6.f},skin::kCursor);
}
// A small filled word (新, a level).
inline void Badge(Layer& b,const skin::Rect& r,const wchar_t* text,std::uint32_t fill,std::uint32_t ink=skin::kTextDark) noexcept {
    b.quads.Box(r,fill);
    Say(b,text,MidX(r),MidY(r),kSmall,ink,Align::centre,r.W()-6.f);
}

// --- values ---
// The ‹ and › of a stepper in row `r`, and the value between them.
inline skin::Rect StepAt(const skin::Rect& r,bool next) noexcept {
    return next ? skin::Rect{r.x1-36.f,r.y0,r.x1,r.y1} : skin::Rect{r.x1-288.f,r.y0,r.x1-252.f,r.y1};
}
inline void Arrow(Layer& b,float cx,float cy,bool right,std::uint32_t c,float s=7.f) noexcept {
    const float d=right ? s : -s;
    b.quads.Add(cx-d*0.6f,cy-s,cx+d*0.6f,cy,cx-d*0.6f,cy+s,cx+d*0.6f,cy,c,c,c,c);
}
inline void Stepper(Layer& b,const skin::Rect& r,const wchar_t* label,const wchar_t* value,const RowLook& k,bool usable,
                    std::uint32_t swatch=0) noexcept {
    RowFill(b,r,k);
    const std::uint32_t arrow=usable ? (k.cursor || k.hover ? skin::kText : skin::kTextDim) : kOff;
    const skin::Rect prev=StepAt(r,false),next=StepAt(r,true);
    Say(b,label,r.x0+kPad,MidY(r),kLabel,skin::kTextDim,Align::left,prev.x0-r.x0-kPad-8.f);
    if(usable){Arrow(b,MidX(prev),MidY(r),false,arrow);Arrow(b,MidX(next),MidY(r),true,arrow);}
    float x0=prev.x1,x1=next.x0;
    if(swatch){b.quads.Box(skin::Rect{x0+4.f,r.y0+11.f,x0+30.f,r.y1-11.f},swatch);x0+=34.f;}
    Say(b,value,(x0+x1)*0.5f,MidY(r),kBody,usable ? skin::kText : kOff,Align::centre,x1-x0-8.f);
}
// Where a list of `n` with `vis` shown from `first` stands: a thin bar in `track` (nothing when all shows).
inline void ScrollBar(Layer& b,const skin::Rect& track,int first,int vis,int n) noexcept {
    if(n<=vis || vis<=0)return;
    b.quads.Box(track,0x14FFFFFFu);
    const float h=track.H()*static_cast<float>(vis)/static_cast<float>(n);
    const float len=h<28.f ? 28.f : h;
    const float y=track.y0+(track.H()-len)*static_cast<float>(first)/static_cast<float>(n-vis);
    b.quads.Box(skin::Rect{track.x0,y,track.x1,y+len},0x70FFFFFFu);
}
// A share of a whole (the load on a body): the bar filled, red past the whole.
inline void Meter(Layer& b,const skin::Rect& r,float share) noexcept {
    b.quads.Box(r,0x22FFFFFFu);
    const float s=share<0.f ? 0.f : share>1.f ? 1.f : share;
    b.quads.Box(skin::Rect{r.x0,r.y0,r.x0+r.W()*s,r.y1},share>1.f ? kBad : Accent());
}
// A text box: its text or, empty, what it is for.
inline void Field(Layer& b,const skin::Rect& r,const wchar_t* text,const wchar_t* hint,bool typing,bool hover) noexcept {
    b.quads.Box(r,typing ? 0x30FFFFFFu : hover ? 0x22FFFFFFu : 0x14FFFFFFu);
    b.quads.Box(skin::Rect{r.x0,r.y1-2.f,r.x1,r.y1},typing ? skin::kCursor : kLineInk);
    wchar_t shown[kTextMost]{};
    const bool has=text && *text;
    if(has || typing){CopyText(shown,kTextMost-1,has ? text : L"");if(typing)armory::detail::AppendChar(shown,L'_');}
    else CopyText(shown,kTextMost,hint);
    Say(b,shown,r.x0+14.f,MidY(r),kLabel,has || typing ? skin::kText : skin::kTextDim,Align::left,r.W()-28.f);
}

// --- the 3D view ---
// Its rect left open in what was drawn so far (Layer::hole); without the view a flat stage.
inline void Stage(Layer& b,const skin::Rect& r,bool open) noexcept {
    if(!open){Surface(b,r);return;}
    b.hole=r;
    b.holeQuads=b.quads.n;
}
// A name over the stage's top left corner, a line under it.
inline void StageTitle(Layer& b,const skin::Rect& r,const wchar_t* name,const wchar_t* under=nullptr) noexcept {
    const std::uint32_t top=0xA0080C10u,none=0x00080C10u;
    b.quads.Vertical(skin::Rect{r.x0,r.y0,r.x1,r.y0+96.f},top,none);
    Say(b,name,r.x0+kPad,r.y0+32.f,kHead,skin::kText,Align::left,r.W()-2*kPad);
    if(under && *under)Say(b,under,r.x0+kPad,r.y0+62.f,kLabel,skin::kTextDim,Align::left,r.W()-2*kPad);
}
// At the stage's top right: what the room says about the thing shown.
inline void StageNote(Layer& b,const skin::Rect& r,const wchar_t* note,bool refused) noexcept {
    Say(b,note,r.x1-kPad,r.y0+62.f,kLabel,refused ? kBad : skin::kTextDim,Align::right,r.W()*0.5f);
}

}  // namespace crew::armory::ui

namespace crew::armory {

// --- over the page: the note, the menus ---
// The last thing said, at the bottom right over the status line: wrapped, never cut.
inline void DrawToast(Layer& layer,const wchar_t* text,bool warn) noexcept {
    if(!text || !*text)return;
    constexpr float kW=720.f,kX1=ui::kX1,kX0=kX1-kW,kStep=28.f,kPadY=16.f,kBottom=ui::kY1;
    const float maxW=kW-2.f*ui::kPad-4.f;
    const int lines=Layer::WrappedRows(text,ui::kBody,maxW,4);
    const skin::Rect r{kX0,kBottom-kPadY*2.f-kStep*static_cast<float>(lines),kX1,kBottom};
    layer.quads.Box(r,0xF4141A20u);
    layer.quads.Box(skin::Rect{r.x0,r.y0,r.x0+4.f,r.y1},warn ? ui::kBad : ui::kGood);
    layer.SayWrapped(text,r.x0+ui::kPad+4.f,r.y0+kPadY+2.f,ui::kBody,skin::kText,maxW,kStep,4);
}

namespace ui {
// The page under a menu dimmed down to the key bar (which names the menu's keys), the menu's box and its title.
inline skin::Rect MenuFrame(Layer& b,const wchar_t* title,int rows) noexcept {
    b.quads.Box(skin::Rect{-2000.f,-2000.f,skin::kWidth+2000.f,uichrome::kFootTop},0xA0000000u);
    const skin::Rect box=armory::detail::MenuBox(rows);
    b.quads.Box(box,0xFC12181Eu);
    b.quads.Box(skin::Rect{box.x0,box.y0,box.x1,box.y0+3.f},Accent());
    Say(b,title,box.x0+armory::detail::kMenuPad+kPad,box.y0+42.f,kTitle,skin::kText,Align::left,box.W()-2*(armory::detail::kMenuPad+kPad));
    return box;
}
inline void MenuRow(Layer& b,int n,int i,const wchar_t* text,bool cursor,bool usable) noexcept {
    const skin::Rect r=armory::detail::MenuLine(n,i);
    RowLook k;
    k.cursor=cursor;
    RowFill(b,r,k);
    Say(b,text,r.x0+kPad,MidY(r),kBody,usable ? skin::kText : kOff,Align::left,r.W()-2*kPad);
}
}  // namespace ui

// The preset menu, its delete question and its name box (none: nothing) over the page, on their own layer.
inline void BuildPopup(const State& s,const Presets& ps,const Words& w,Layer* layer) noexcept {
    using namespace detail;
    if(s.popup==Popup::none || s.popup==Popup::system)return;
    Layer& b=*layer;
    const bool have=s.popupTarget>=0 && s.popupTarget<ps.count;
    const wchar_t* target=have ? ps.names[s.popupTarget] : L"";
    if(s.popup==Popup::actions){
        ui::MenuFrame(b,have ? target : EDF_TR(L"方案"),kActCount);
        const bool full=ps.count>=kPresetMost;
        for(int i=0;i<kActCount;++i){
            const bool off=(i==kActUndo && !ps.canUndo) || (i==kActTakeRoom && (!ps.roomOffer || full))
                           || ((i==kActStore || i==kActRename || i==kActDelete || i==kActShare) && !have)
                           || (i==kActCopy && (!have || full)) || ((i==kActNew || i==kActImport) && full);
            ui::MenuRow(b,kActCount,i,w.actions[i],i==s.popupCursor,!off);
        }
        const skin::Rect book=BookBox();
        b.quads.Box(book,0xFC0C1116u);
        b.quads.Box(skin::Rect{book.x0,book.y0,book.x1,book.y0+3.f},ui::Accent());
        ui::Say(b,EDF_TR(L"方案"),book.x0+kMenuPad+ui::kPad,book.y0+42.f,ui::kHead,skin::kTextDim);
        for(int i=0;i<ps.count && i<kPresetMost;++i){
            const skin::Rect r=BookLine(i);
            ui::RowLook k;
            k.picked=i==ps.current;
            k.hover=s.pointerSeen && r.Contains(s.pointerX,s.pointerY);
            ui::RowFill(b,r,k);
            if(k.picked)ui::Mark(b,r.x0+9.f,ui::MidY(r));
            wchar_t n[2]{static_cast<wchar_t>(L'1'+i),0};
            ui::Say(b,n,r.x0+ui::kPad,ui::MidY(r),ui::kLabel,skin::kTextDim);
            ui::Say(b,ps.names[i],r.x0+ui::kPad+26.f,ui::MidY(r),ui::kBody,skin::kText,Align::left,r.W()-ui::kPad-40.f);
        }
        return;
    }
    const bool del=s.popup==Popup::confirmDelete;
    const skin::Rect box=ui::MenuFrame(b,del ? target : w.renameTitle,kAskRows);
    const float x=box.x0+kMenuPad+ui::kPad,width=box.W()-2*(kMenuPad+ui::kPad);
    if(del)ui::Say(b,w.confirmDelete,x,ui::MidY(MenuLine(kAskRows,0)),ui::kBody,skin::kText,Align::left,width);
    else{
        const skin::Rect r=MenuLine(kAskRows,0);
        ui::Field(b,skin::Rect{r.x0,r.y0+2.f,r.x1,r.y1-2.f},s.renameText,L"",true,false);
        ui::Say(b,w.renameHint,x,ui::MidY(MenuLine(kAskRows,1)),ui::kLabel,skin::kTextDim,Align::left,width);
    }
    const ui::Pointer at{s.pointerSeen,false,s.pointerX,s.pointerY};
    ui::Button(b,AskButton(false),EDF_TR(L"取消"),ui::Kind::ghost,true,at.Over(AskButton(false)));
    ui::Button(b,AskButton(true),del ? EDF_TR(L"删除") : EDF_TR(L"确定"),del ? ui::Kind::danger : ui::Kind::primary,
               del || s.renameText[0]!=0,at.Over(AskButton(true)));
}

}  // namespace crew::armory
