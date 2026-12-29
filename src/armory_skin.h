#pragma once
// 整备 screen skin (docs/plans/plan-2026-11-24-ui-rewrite.md stage 2): every element's geometry as quads and corner colours,
// pure (no D3D) so the offline test (tests/armory_skin_test.cpp) checks shapes, colours and the layout, and
// src/armory_draw.cpp only hands the quads to uigpu::Painter::QuadColours. Design space 1920 x 1080 (the stock UI's).
// Corner order is the Painter's: top-left, top-right, bottom-left, bottom-right (a triangle strip: TL TR BL / TR BL BR).
#include <cmath>
#include <cstdint>
#include "ui_skin_logic.h"

namespace crew::armory::skin {

constexpr float kWidth=1920.0f, kHeight=1080.0f;

// Palette (0xAARRGGBB): the shared skin table's (src/ui_skin_logic.h). The text inks and the cursor orange are the same
// on every colour set; what changes with the mission's set is drawn from the stock textures (Piece) or read from the
// current palette (CellFill / CellEdge).
constexpr std::uint32_t kCursor=uiskin::kCursorBar;
constexpr std::uint32_t kText=uiskin::kInk, kTextDark=uiskin::kInkDark;
// 次要的字：原版那档（uiskin::kInkDim）压在焦点行和按钮上不到 4.5:1，提亮一档（tests/armory_walk_test.cpp 验）。
constexpr std::uint32_t kTextDim=0xFFB8AF98u;
inline std::uint32_t CellFill() noexcept { return uiskin::PaletteOf(uiskin::Current().set).row; }
inline std::uint32_t CellEdge() noexcept { return uiskin::PaletteOf(uiskin::Current().set).rowEdge; }

struct Rect {
    float x0=0,y0=0,x1=0,y1=0;
    constexpr bool Contains(float x,float y) const noexcept { return x>=x0 && x<x1 && y>=y0 && y<y1; }
    constexpr float W() const noexcept { return x1-x0; }
    constexpr float H() const noexcept { return y1-y0; }
};

// A flat quad (piece none: its four corner colours) or a part of a stock texture (piece: the texture of `set`, uv its
// u0 v0 u1 v1 over the axis-aligned xy, argb[0] the tint). Fields set by Quads::Add / Image (no initialisers: the
// fixed list stays trivially constructed).
struct Quad {
    float xy[4][2];
    std::uint32_t argb[4];
    uiskin::Piece piece;
    std::uint8_t set;
    float uv[4];
};

// A fixed list of quads (no allocation: built on the UI thread or the render thread alike). Add past kMost is dropped
// and counted (the test asserts no element overflows).
struct Quads {
    static constexpr int kMost=1024;
    Quad q[kMost];
    int n=0;
    int dropped=0;
    void Add(float x0,float y0,float x1,float y1,float x2,float y2,float x3,float y3,std::uint32_t c0,std::uint32_t c1,
             std::uint32_t c2,std::uint32_t c3) noexcept {
        if(n>=kMost){++dropped;return;}
        Quad& o=q[n++];
        o.xy[0][0]=x0;o.xy[0][1]=y0;o.xy[1][0]=x1;o.xy[1][1]=y1;o.xy[2][0]=x2;o.xy[2][1]=y2;o.xy[3][0]=x3;o.xy[3][1]=y3;
        o.argb[0]=c0;o.argb[1]=c1;o.argb[2]=c2;o.argb[3]=c3;
        o.piece=uiskin::Piece::none;o.set=0;o.uv[0]=o.uv[1]=o.uv[2]=o.uv[3]=0;
    }
    void Image(const uiskin::Slice& sl,uiskin::Piece p,int set,std::uint32_t tint=0xFFFFFFFFu) noexcept {
        if(n>=kMost){++dropped;return;}
        Add(sl.x0,sl.y0,sl.x1,sl.y0,sl.x0,sl.y1,sl.x1,sl.y1,tint,tint,tint,tint);
        Quad& o=q[n-1];
        o.piece=p;o.set=static_cast<std::uint8_t>(uiskin::SetOf(set));
        o.uv[0]=sl.u0;o.uv[1]=sl.v0;o.uv[2]=sl.u1;o.uv[3]=sl.v1;
    }
    void Box(const Rect& r,std::uint32_t c) noexcept { Add(r.x0,r.y0,r.x1,r.y0,r.x0,r.y1,r.x1,r.y1,c,c,c,c); }
    void Vertical(const Rect& r,std::uint32_t top,std::uint32_t bottom) noexcept {
        Add(r.x0,r.y0,r.x1,r.y0,r.x0,r.y1,r.x1,r.y1,top,top,bottom,bottom);
    }
};

// ---- elements --------------------------------------------------------------------------------------------------------

// ---- a hole for the 3D view (room_preview.h SetViewPlacement): the model is drawn before every UI layer, so nothing of
// the screen may cover its rect. Shapes are cut to the area round the hole, not drawn over it.

// Rect `a` and `b` share some area.
constexpr bool Overlap(const Rect& a,const Rect& b) noexcept { return a.x0<b.x1 && b.x0<a.x1 && a.y0<b.y1 && b.y0<a.y1; }

// The convex polygon `in` (n corners in order round it, n <= 8) cut to `r` (Sutherland-Hodgman); its corners into `out`
// (room for n + 4), how many (0: nothing of it in `r`).
inline int ClipToRect(const float (*in)[2],int n,const Rect& r,float (*out)[2]) noexcept {
    float a[12][2], b[12][2];
    int m=n<8 ? n : 8;
    for(int i=0;i<m;++i){a[i][0]=in[i][0];a[i][1]=in[i][1];}
    for(int edge=0;edge<4 && m>0;++edge){
        // keep: x >= x0, x <= x1, y >= y0, y <= y1
        const int axis=edge/2;
        const bool low=edge%2==0;
        const float lim=axis==0 ? (low ? r.x0 : r.x1) : (low ? r.y0 : r.y1);
        auto in_=[&](const float* p){ return low ? p[axis]>=lim : p[axis]<=lim; };
        int k=0;
        for(int i=0;i<m;++i){
            const float* p=a[i];
            const float* q=a[(i+1)%m];
            const bool pin=in_(p), qin=in_(q);
            if(pin){b[k][0]=p[0];b[k][1]=p[1];++k;}
            if(pin!=qin){
                const float t=(lim-p[axis])/(q[axis]-p[axis]);
                b[k][0]=p[0]+(q[0]-p[0])*t;b[k][1]=p[1]+(q[1]-p[1])*t;
                b[k][axis]=lim;
                ++k;
            }
        }
        m=k;
        for(int i=0;i<m;++i){a[i][0]=b[i][0];a[i][1]=b[i][1];}
    }
    // a corner on the cut line comes out twice: keep it once
    int k=0;
    for(int i=0;i<m;++i){
        const float* p=a[i];
        const float* last=k>0 ? out[k-1] : a[m-1];
        if(std::fabs(p[0]-last[0])<1e-3f && std::fabs(p[1]-last[1])<1e-3f)continue;
        out[k][0]=p[0];out[k][1]=p[1];++k;
    }
    return k<3 ? 0 : k;
}

// A convex polygon (corners in order round it) in one colour: 4 corners one quad, more a fan of triangles (each a quad
// with its last corner repeated).
inline void Polygon(Quads* out,const float (*p)[2],int n,std::uint32_t c) {
    if(n==4){
        out->Add(p[0][0],p[0][1],p[1][0],p[1][1],p[3][0],p[3][1],p[2][0],p[2][1],c,c,c,c);
        return;
    }
    for(int i=1;i+1<n;++i)
        out->Add(p[0][0],p[0][1],p[i][0],p[i][1],p[i+1][0],p[i+1][1],p[i+1][0],p[i+1][1],c,c,c,c);
}

// The four bands of `outer` round `hole` (top, bottom, left, right; empty ones are empty rects).
inline void Around(const Rect& outer,const Rect& hole,Rect band[4]) noexcept {
    const float hx0=hole.x0>outer.x0 ? hole.x0 : outer.x0, hx1=hole.x1<outer.x1 ? hole.x1 : outer.x1;
    const float hy0=hole.y0>outer.y0 ? hole.y0 : outer.y0, hy1=hole.y1<outer.y1 ? hole.y1 : outer.y1;
    band[0]=Rect{outer.x0,outer.y0,outer.x1,hy0};
    band[1]=Rect{outer.x0,hy1,outer.x1,outer.y1};
    band[2]=Rect{outer.x0,hy0,hx0,hy1};
    band[3]=Rect{hx1,hy0,outer.x1,hy1};
}
// A stock piece over `r` in state `st`, the current colour set (uiskin::Current), as its slices.
inline void StockPiece(Quads* out,uiskin::Piece p,uiskin::State st,const Rect& r) {
    uiskin::Slice sl[9];
    const int set=uiskin::Current().set;
    const int n=uiskin::Slices(p,set,st,uiskin::Rect{r.x0,r.y0,r.x1,r.y1},sl);
    for(int i=0;i<n;++i)out->Image(sl[i],p,set);
}
// The same cut to `clip` (texture coordinates cut with it).
inline void PieceIn(Quads* out,uiskin::Piece p,uiskin::State st,const Rect& r,const Rect& clip) {
    if(clip.x1<=clip.x0 || clip.y1<=clip.y0)return;
    uiskin::Slice sl[9];
    const int set=uiskin::Current().set;
    const int n=uiskin::Slices(p,set,st,uiskin::Rect{r.x0,r.y0,r.x1,r.y1},sl);
    for(int i=0;i<n;++i){
        uiskin::Slice c=sl[i];
        const float x0=c.x0>clip.x0 ? c.x0 : clip.x0, x1=c.x1<clip.x1 ? c.x1 : clip.x1;
        const float y0=c.y0>clip.y0 ? c.y0 : clip.y0, y1=c.y1<clip.y1 ? c.y1 : clip.y1;
        if(!(x1>x0) || !(y1>y0))continue;
        const float du=(c.u1-c.u0)/(c.x1-c.x0), dv=(c.v1-c.v0)/(c.y1-c.y0);
        c.u0=sl[i].u0+(x0-sl[i].x0)*du;c.u1=sl[i].u0+(x1-sl[i].x0)*du;
        c.v0=sl[i].v0+(y0-sl[i].y0)*dv;c.v1=sl[i].v0+(y1-sl[i].y0)*dv;
        c.x0=x0;c.x1=x1;c.y0=y0;c.y1=y1;
        out->Image(c,p,set);
    }
}

// A window (the stock Window9_Common, 9-slice): its translucent body lets HUiBG's layer through.
inline void Panel(Quads* out,const Rect& r) { StockPiece(out,uiskin::Piece::window,uiskin::State::normal,r); }

// High-opacity dark backing behind a window so underlying stock HQ panels / 3D models never bleed through.
inline void PanelSolid(Quads* out,const Rect& r) {
    const std::uint32_t base=(uiskin::ScreenBase(uiskin::Current().bg)&0x00FFFFFFu)|0xEB000000u;
    out->Box(Rect{r.x0+4.f,r.y0+4.f,r.x1-4.f,r.y1-4.f},base);
    Panel(out,r);
}

// A window with the 3D view's hole in it: the window cut to the four bands round the hole (never over the view), the
// hole framed by the window's edge line.
inline void PanelAround(Quads* out,const Rect& r,const Rect& hole) {
    if(!Overlap(r,hole)){Panel(out,r);return;}
    Rect band[4];
    Around(r,hole,band);
    const std::uint32_t base=(uiskin::ScreenBase(uiskin::Current().bg)&0x00FFFFFFu)|0xD8000000u;
    for(const Rect& b:band){
        if(b.x1>b.x0 && b.y1>b.y0)out->Box(b,base);
        PieceIn(out,uiskin::Piece::window,uiskin::State::normal,r,b);
    }
    const std::uint32_t e=uiskin::PaletteOf(uiskin::Current().set).panelEdge;
    const Rect f{hole.x0-2,hole.y0-2,hole.x1+2,hole.y1+2};
    out->Box(Rect{f.x0,f.y0,f.x1,hole.y0},e);
    out->Box(Rect{f.x0,hole.y1,f.x1,f.y1},e);
    out->Box(Rect{f.x0,hole.y0,hole.x0,hole.y1},e);
    out->Box(Rect{hole.x1,hole.y0,f.x1,hole.y1},e);
}

// Crisp EDF6-palette tactical button/chip (avoids 3-slice diagonal cap collision on compact buttons/tabs).
inline void Pill(Quads* out,const Rect& r,uiskin::State st,bool accentBar=false,bool hover=false) {
    const uiskin::Palette pal=uiskin::PaletteOf(uiskin::Current().set);
    const std::uint32_t baseRgb=uiskin::ScreenBase(uiskin::Current().bg)&0x00FFFFFFu;
    std::uint32_t top=0, bot=0, edge=pal.rowEdge;
    switch(st){
    case uiskin::State::focus:
        top=(pal.accent&0x00FFFFFFu)|0xD8000000u;
        bot=(pal.accent&0x00FFFFFFu)|0xA8000000u;
        edge=kCursor;
        break;
    case uiskin::State::press:
        top=(pal.accent&0x00FFFFFFu)|0xF0000000u;
        bot=(pal.accent&0x00FFFFFFu)|0xCC000000u;
        edge=pal.panelEdge;
        break;
    case uiskin::State::disable:
        top=baseRgb|0x98000000u;
        bot=baseRgb|0x88000000u;
        edge=(pal.rowEdge&0x00FFFFFFu)|0x60000000u;
        break;
    default:
        top=hover ? ((pal.button&0x00FFFFFFu)|0xB0000000u) : (baseRgb|0xD4000000u);
        bot=hover ? ((pal.button&0x00FFFFFFu)|0x88000000u) : (baseRgb|0xBC000000u);
        edge=hover ? pal.panelEdge : pal.rowEdge;
        break;
    }
    out->Vertical(r,top,bot);
    out->Box(Rect{r.x0,r.y0,r.x1,r.y0+1.f},edge);
    out->Box(Rect{r.x0,r.y1-1.f,r.x1,r.y1},edge);
    out->Box(Rect{r.x0,r.y0,r.x0+1.f,r.y1},edge);
    out->Box(Rect{r.x1-1.f,r.y0,r.x1,r.y1},edge);
    if(accentBar)out->Box(Rect{r.x0+2.f,r.y1-3.f,r.x1-2.f,r.y1},kCursor);
}
inline void Pill(Quads* out,const Rect& r,bool selected,bool accentBar=false,bool hover=false) {
    Pill(out,r,selected ? uiskin::State::focus : uiskin::State::normal,accentBar,hover);
}

// Clean row selection/hover highlight (no right-end dark notch from Cursor01.b.DDS covering right-aligned labels).
inline void RowHighlight(Quads* out,const Rect& r,bool hover=false) {
    if(hover){
        out->Box(r,0x28FFFFFFu);
        return;
    }
    const uiskin::Palette pal=uiskin::PaletteOf(uiskin::Current().set);
    const std::uint32_t leftCol=(pal.accent&0x00FFFFFFu)|0xB8000000u;
    const std::uint32_t rightCol=(pal.accent&0x00FFFFFFu)|0x38000000u;
    out->Add(r.x0,r.y0,r.x1,r.y0,r.x0,r.y1,r.x1,r.y1,leftCol,rightCol,leftCol,rightCol);
    out->Box(Rect{r.x0,r.y0,r.x0+4.f,r.y1},kCursor);
    out->Box(Rect{r.x0,r.y0,r.x1,r.y0+1.f},(kCursor&0x00FFFFFFu)|0x90000000u);
    out->Box(Rect{r.x0,r.y1-1.f,r.x1,r.y1},(kCursor&0x00FFFFFFu)|0x90000000u);
}

// A stock button (button02_main of the set, 3-slice) in a state; selected: the focus row.
inline void Button(Quads* out,const Rect& r,uiskin::State st) { StockPiece(out,uiskin::Piece::button,st,r); }
inline void Button(Quads* out,const Rect& r,bool selected) {
    Button(out,r,selected ? uiskin::State::focus : uiskin::State::normal);
}

// The stock cursor over `r` (Cursor01: the orange bar at its left, a translucent band over the row; the row's text is
// drawn after the quads, over it).
inline void Cursor(Quads* out,const Rect& r) { StockPiece(out,uiskin::Piece::cursor,uiskin::State::normal,r); }

// A label cell (the stock WeaponSel_CellBase01, 9-slice).
inline void Cell(Quads* out,const Rect& r) { StockPiece(out,uiskin::Piece::cell,uiskin::State::normal,r); }

// Tab: a button; selected the focus row.
inline void Tab(Quads* out,const Rect& r,bool selected) { Button(out,r,selected); }

// Preset chip: a button, the current preset the focus row; the chip under the pointer / cursor underlined orange.
inline void Chip(Quads* out,const Rect& r,bool current,bool focused) {
    Button(out,r,current);
    if(focused)out->Box(Rect{r.x0,r.y1,r.x1,r.y1+3.0f},kCursor);
}

// The text colour on an element: light on every stock piece (their bodies are dark or saturated).
constexpr std::uint32_t TextOn(bool) noexcept { return kText; }

}  // namespace crew::armory::skin
