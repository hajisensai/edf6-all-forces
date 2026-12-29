#pragma once
// The plugin screens' shared chrome (docs/plans/plan-2026-11-28-armory-redesign.md §2 「外框重做」): the stock frame
// (ui::HUiMainFrame: the 「选择任务」 title strip, the corner rings, the border, the key hint strip) not drawn while a
// plugin screen covers the screen, and the top / bottom bars that take its place, the same on every plugin page.
// Geometry and the hiding rule: src/ui_chrome_logic.h. RE: docs/re/worldmap-select-re.md §11.3.
//  - The frame's own vtable 0x1806D30 (written only by its constructor, 0x8C0958) slot 2 (Draw, at 0x1806D40), the
//    stock HUiBase::Draw 0x7FA970 there (read and chained). Its update (slot 1, 0x8C12B0) is not touched: its text,
//    fade and slide go on as stock, only its drawing is left out.
#include "hudtext.h"
#include "ui_chrome_logic.h"
#include "ui_gpu.h"
#include "ui_text.h"

namespace crew::uichrome {

// At load (module_table.h kUiChrome): the frame's Draw slot chained. False (logged REFUSED): the frame stays drawn.
bool InstallUiChrome() noexcept;

// Render thread: a plugin screen painted over the whole screen in this UI draw (armory.cpp Paint, worldmap.cpp's
// select Draw): the stock frame's next draw is left out (FrameCover). Nothing to undo: a frame without it draws.
void CoverStockFrame() noexcept;

// What the bars draw with: inside a screen's Begin / End (design units), the screen's labels, its language and frame.
struct Canvas {
    uigpu::Painter& paint;
    uitext::Labels& labels;
    hudtext::Lang lang;
    unsigned frame;
    int set=0;   // the colour set the bars are drawn in (uiskin::PaletteOf; the mission's, ui_skin_logic.h ThemeOf)
};

// The top bar (the set's gradient) across the screen (y 0 .. Top(kind).height): `title` bold at the left, `subtitle` under it (hub) or
// after it (map), `rightText` bold at the right end. Null / empty strings are left out.
void DrawTopBar(const Canvas& c,const wchar_t* title,const wchar_t* subtitle,const wchar_t* rightText,
                TopKind kind=TopKind::hub) noexcept;

// The dark bottom bar (y kFootTop .. 1080): each key's round pad buttons, framed keyboard keys and label
// (LayOutBottom: the ones that do not fit are left out). At most kMostKeys.
void DrawBottomBar(const Canvas& c,const Key* keys,int count) noexcept;
template<int N> void DrawBottomBar(const Canvas& c,const Key (&keys)[N]) noexcept { DrawBottomBar(c,keys,N); }

}  // namespace crew::uichrome
