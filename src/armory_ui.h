#pragma once
// The 整备 pages' shared controls (docs/plans/design-2026-12-22-armory-ui.md): the grid, the type scale, the states and every
// control a page draws (tabs, rows, buttons, steppers, section heads, badges, scroll bars). A page lays out and hit
// tests with the rects here and draws only through these functions, so all pages look and answer alike. Pure (quads and
// texts into a Layer); tests/armory_ui_test.cpp.
//
// The rules the controls follow:
//  - What can be pressed looks it: a button, a choice, a switch has a fill and an edge; a list's rows are told by the
//    list. What cannot be used now has no fill and a faint edge (Off).
//  - Orange is where the focus is (armory_focus.h: one for the keys, the pad and the mouse), nowhere else: a bar at a
//    row's left, a frame round the rest.
//  - The bright accent with dark words is the page's primary action and nothing else; what is picked is the dark one
//    with light words and a bright edge.
//  - What cannot be taken back (移除, 删除, 离开, 恢复默认) is red and asks first.
//  - Every control is at least kHit tall; its rect is what the pointer hits (Spots).
//  - Inks: kText to read, kTextDim beside it, both at least 4.5:1 on whatever is under them (tests/armory_walk_test.cpp).
#include "armory_focus.h"
#include "armory_logic.h"
#include "i18n.h"
#include <cmath>
#include <initializer_list>

namespace crew::armory::ui {

// --- type scale (design units) ---
inline constexpr float kTitle=30.f,kHead=24.f,kBody=20.f,kLabel=18.f,kSmall=16.f;

// --- grid ---
inline constexpr float kSide=48.f,kGap=24.f,kPad=20.f,kRow=44.f,kHit=40.f;
inline constexpr float kX0=kSide,kX1=skin::kWidth-kSide;
inline constexpr skin::Rect kBar{0,0,skin::kWidth,80};             // the shell's bar
inline constexpr float kSubY0=92.f,kSubY1=136.f;                   // a page's own tabs
inline constexpr float kY0=152.f,kY1=976.f;                        // the page
inline constexpr skin::Rect kStatus{kX0,984,kX1,1010};             // the status line, over the key bar
inline constexpr skin::Rect kList{kX0,kY0,608,kY1};                // left: what to pick
inline constexpr skin::Rect kStage{632,kY0,1352,kY1};              // middle: the 3D view
inline constexpr skin::Rect kDetail{1376,kY0,kX1,kY1};             // right: the picked thing

// --- inks / fills ---
inline constexpr std::uint32_t kOff=0xFF857F6Eu;          // cannot be used now
inline constexpr std::uint32_t kOnAccent=0xFF0A0806u;     // the words on the accent
inline constexpr std::uint32_t kLineInk=0x2EFFFFFFu;      // a divider
inline constexpr std::uint32_t kGood=0xFF7FD48Au,kBad=0xFFF08C78u,kAmber=0xFFF5B742u;
constexpr std::uint32_t Alpha(std::uint32_t c,std::uint32_t a) noexcept { return (c&0x00FFFFFFu)|(a<<24); }
inline std::uint32_t Accent() noexcept { return uiskin::PaletteOf(uiskin::Current().set).accent; }
inline std::uint32_t Bright() noexcept { return uiskin::Bright(uiskin::Current().set); }
inline std::uint32_t Picked() noexcept { return uiskin::Picked(uiskin::Current().set,uiskin::Current().bg); }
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
inline void Section(Layer& b,float x0,float x1,float y,const wchar_t* name,const wchar_t* right=nullptr) noexcept {
    Pair(b,skin::Rect{x0,y,x1,y+kHeadH-6.f},name,right,kLabel,skin::kText,skin::kTextDim);
    Divider(b,x0,x1,y+kHeadH-6.f);
}
// A frame inside `r`.
inline void Frame(Layer& b,const skin::Rect& r,std::uint32_t c,float w=1.f) noexcept {
    b.quads.Box(skin::Rect{r.x0,r.y0,r.x1,r.y0+w},c);
    b.quads.Box(skin::Rect{r.x0,r.y1-w,r.x1,r.y1},c);
    b.quads.Box(skin::Rect{r.x0,r.y0+w,r.x0+w,r.y1-w},c);
    b.quads.Box(skin::Rect{r.x1-w,r.y0+w,r.x1,r.y1-w},c);
}

// --- what the focus and the press add ---
using Look=focus::Look;
inline constexpr std::uint32_t kPressed=0x30FFFFFFu;
// Round a button, a choice, a colour: pressed lighter, focused framed (`onAccent`: the frame light and dark, the fill may be orange).
inline void Hot(Layer& b,const skin::Rect& r,Look k,bool onAccent=false) noexcept {
    if(k.pressed)b.quads.Box(r,kPressed);
    if(!k.focus)return;
    Frame(b,r,onAccent ? skin::kText : skin::kCursor,3.f);
    if(onAccent)Frame(b,Inset(r,3.f,3.f),kOnAccent,2.f);   // light on bright alone is hard to see
}

// --- rows ---
inline void RowFill(Layer& b,const skin::Rect& r,Look k,bool picked=false) noexcept {
    if(k.focus){
        const std::uint32_t l=Alpha(Accent(),0x48),e=Alpha(Accent(),0x24);
        b.quads.Add(r.x0,r.y0,r.x1,r.y0,r.x0,r.y1,r.x1,r.y1,l,e,l,e);
        b.quads.Box(skin::Rect{r.x0,r.y0,r.x0+5.f,r.y1},skin::kCursor);
    }else if(picked){
        b.quads.Box(r,0x24FFFFFFu);
        b.quads.Box(skin::Rect{r.x0,r.y0,r.x0+4.f,r.y1},Bright());
    }
    if(k.pressed)b.quads.Box(r,0x18FFFFFFu);
}
// A filled diamond before a row's text: this one is in force.
inline void Mark(Layer& b,float cx,float cy,std::uint32_t c=skin::kText,float s=6.f) noexcept {
    b.quads.Add(cx,cy-s,cx+s,cy,cx-s,cy,cx,cy+s,c,c,c,c);
}

// --- tabs: words, the one shown filled over a bright line ---
inline void Tab(Layer& b,const skin::Rect& r,const wchar_t* text,bool on,Look k,float size=kBody) noexcept {
    if(on)b.quads.Box(r,Picked());
    Say(b,text,MidX(r),MidY(r),size,on ? skin::kText : skin::kTextDim,Align::centre,r.W()-12.f);
    if(on)b.quads.Box(skin::Rect{r.x0,r.y1-4.f,r.x1,r.y1},Bright());
    Hot(b,r,k);
}

// --- buttons ---
enum class Kind : std::uint8_t { primary,ghost,danger };
inline void Button(Layer& b,const skin::Rect& r,const wchar_t* text,Kind kind,Look k={},bool usable=true,float size=kLabel) noexcept {
    std::uint32_t ink=skin::kText;
    if(!usable){Frame(b,r,0x20FFFFFFu);ink=kOff;}
    else if(kind==Kind::primary){b.quads.Box(r,Bright());ink=kOnAccent;}
    else if(kind==Kind::danger){b.quads.Box(r,Alpha(kBad,0x22));Frame(b,r,Alpha(kBad,0x90));ink=kBad;}
    else{b.quads.Box(r,0x1EFFFFFFu);Frame(b,r,0x4CFFFFFFu);}
    if(usable)Hot(b,r,k,kind==Kind::primary);
    if(text && *text)Say(b,text,MidX(r),MidY(r),size,ink,Align::centre,r.W()-16.f);
}
// `size`, or the small one for a word too long for `room` (the ink's width as the layout counts it: a wide character an
// em, the others 0.56).
inline float SizeFor(const wchar_t* text,float size,float room) noexcept {
    float w=0;
    for(const wchar_t* c=text ? text : L"";*c;++c)w+=*c>=0x2E80 ? 1.f : 0.56f;
    return w*size>room && size>kSmall ? kSmall : size;
}
// One of several: the picked one filled, bright at the edge.
inline void Chip(Layer& b,const skin::Rect& r,const wchar_t* text,bool on,Look k={},float size=kLabel,bool usable=true) noexcept {
    if(on){b.quads.Box(r,Picked());if(usable)Frame(b,r,Bright(),2.f);}
    else if(usable){b.quads.Box(r,0x16FFFFFFu);Frame(b,r,0x34FFFFFFu);}
    else Frame(b,r,0x18FFFFFFu);
    if(usable)Hot(b,r,k);
    Say(b,text,MidX(r),MidY(r),SizeFor(text,size,r.W()-10.f),on || usable ? skin::kText : kOff,Align::centre,r.W()-10.f);
}
// On or off: a box ticked.
inline void Toggle(Layer& b,const skin::Rect& r,const wchar_t* text,bool on,Look k={},float size=kLabel) noexcept {
    b.quads.Box(r,0x16FFFFFFu);
    Frame(b,r,0x34FFFFFFu);
    const skin::Rect box{r.x0+9.f,MidY(r)-8.f,r.x0+25.f,MidY(r)+8.f};
    Frame(b,box,on ? skin::kText : skin::kTextDim,2.f);
    if(on)b.quads.Box(Inset(box,4.f,4.f),skin::kText);
    Hot(b,r,k);
    Say(b,text,r.x0+31.f,MidY(r),size,on ? skin::kText : skin::kTextDim,Align::left,r.W()-36.f);
}
// A colour to pick: `argb`, or (0) the stock one, by name. A mark on the one in force.
inline void Swatch(Layer& b,const skin::Rect& r,std::uint32_t argb,const wchar_t* stock,bool on,Look k={}) noexcept {
    if(argb){
        b.quads.Box(r,0x58FFFFFFu);
        b.quads.Box(Inset(r,1.f,1.f),argb);
    }else{
        b.quads.Box(r,0x16FFFFFFu);
        Frame(b,r,0x34FFFFFFu);
        Say(b,stock,MidX(r)+(on ? 7.f : 0.f),MidY(r),kSmall,skin::kText,Align::centre,r.W()-(on ? 22.f : 8.f));
    }
    if(on){
        if(argb)Mark(b,MidX(r),MidY(r),0xE0101418u,12.f);
        Mark(b,argb ? MidX(r) : r.x0+11.f,MidY(r),skin::kText,argb ? 7.f : 5.f);
    }
    if(k.pressed)b.quads.Box(r,kPressed);
    if(k.focus)Frame(b,skin::Rect{r.x0-3.f,r.y0-3.f,r.x1+3.f,r.y1+3.f},skin::kCursor,3.f);
}
// A small filled word (新, a level).
inline void Badge(Layer& b,const skin::Rect& r,const wchar_t* text,std::uint32_t fill,std::uint32_t ink=skin::kTextDark) noexcept {
    b.quads.Box(r,fill);
    Say(b,text,MidX(r),MidY(r),kSmall,ink,Align::centre,r.W()-6.f);
}

// --- values ---
// The ‹ and › of a stepper in row `r`, the value between them.
inline constexpr float kStepW=44.f,kStepsW=316.f;
inline skin::Rect StepAt(const skin::Rect& r,bool next) noexcept {
    return next ? skin::Rect{r.x1-kStepW,r.y0+2.f,r.x1,r.y1-2.f} : skin::Rect{r.x1-kStepsW,r.y0+2.f,r.x1-kStepsW+kStepW,r.y1-2.f};
}
// Which way a press at `x` steps: the half of the value it is on; its name not at all (0); a key's (x < 0) on.
inline int StepOf(const skin::Rect& r,float x) noexcept {
    if(x<0.f)return 1;
    const float x0=StepAt(r,false).x0;
    return x<x0 ? 0 : x<(x0+r.x1)*0.5f ? -1 : 1;
}
inline void Arrow(Layer& b,float cx,float cy,bool right,std::uint32_t c,float s=7.f) noexcept {
    const float d=right ? s : -s;
    b.quads.Add(cx-d*0.6f,cy-s,cx+d*0.6f,cy,cx-d*0.6f,cy+s,cx+d*0.6f,cy,c,c,c,c);
}
inline void Stepper(Layer& b,const skin::Rect& r,const wchar_t* label,const wchar_t* value,Look k,std::uint32_t swatch=0) noexcept {
    RowFill(b,r,k);
    const skin::Rect prev=StepAt(r,false),next=StepAt(r,true);
    Say(b,label,r.x0+kPad,MidY(r),kLabel,skin::kText,Align::left,prev.x0-r.x0-kPad-8.f);
    for(const skin::Rect& a:{prev,next}){b.quads.Box(a,0x1EFFFFFFu);Frame(b,a,0x4CFFFFFFu);}
    Arrow(b,MidX(prev),MidY(r),false,skin::kText);
    Arrow(b,MidX(next),MidY(r),true,skin::kText);
    float x0=prev.x1;
    if(swatch){b.quads.Box(skin::Rect{x0+8.f,MidY(r)-10.f,x0+32.f,MidY(r)+10.f},swatch);x0+=34.f;}
    Say(b,value,(x0+next.x0)*0.5f,MidY(r),kBody,skin::kText,Align::centre,next.x0-x0-12.f);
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
inline void Field(Layer& b,const skin::Rect& r,const wchar_t* text,const wchar_t* hint,bool typing,Look k={}) noexcept {
    b.quads.Box(r,typing ? 0x30FFFFFFu : 0x16FFFFFFu);
    Frame(b,r,typing ? skin::kText : 0x4CFFFFFFu);
    if(!typing)Hot(b,r,k);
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
}  // namespace crew::armory::ui

namespace crew::armory {

// The last thing said, over the page's top middle (no button is there): wrapped, never cut.
inline void DrawToast(Layer& layer,const wchar_t* text,bool warn) noexcept {
    if(!text || !*text)return;
    constexpr float kX0=ui::kStage.x0,kW=ui::kStage.W(),kStep=28.f,kPadY=16.f,kTop=ui::kY0;
    const float maxW=kW-2.f*ui::kPad-4.f;
    const int lines=Layer::WrappedRows(text,ui::kBody,maxW,4);
    const skin::Rect r{kX0,kTop,kX0+kW,kTop+kPadY*2.f+kStep*static_cast<float>(lines)};
    layer.quads.Box(r,0xFA141A20u);
    layer.quads.Box(skin::Rect{r.x0,r.y0,r.x0+4.f,r.y1},warn ? ui::kBad : ui::kGood);
    layer.SayWrapped(text,r.x0+ui::kPad+4.f,r.y0+kPadY+2.f,ui::kBody,skin::kText,maxW,kStep,4);
}

}  // namespace crew::armory
