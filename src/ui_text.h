#pragma once
// The plugin UI's words and marks (src/worldmap.cpp, src/armory.cpp: a screen's draw; render thread only, under the
// screen's draw lock).
//  - Labels: a string rasterized by GDI (the system's CJK UI font for the game's language: Microsoft YaHei UI, Microsoft
//    JhengHei UI, Yu Gothic UI, Segoe UI; grey-scale antialiasing) into a white texture whose alpha is the coverage,
//    drawn with Painter::Image times a colour. Rasterized at the target's pixel size (Painter::Scale), kept by string
//    and size while drawn (at most kLabels; the least recently drawn goes), so a line is made once, not every frame.
//    Why not the game's own text: its renderer (src/glyphs.cpp, docs/re/hud-re.md) queues glyph quads into the HUD's and
//    the layout's own draw lists with their own state; nothing of it can be called between our Begin and End, and its
//    glyph cache is not safe from another thread (glyphs.cpp locks it for that).
//  - Sprites: an antialiased disc and ring (the pins, the current mission's ring), made once per device.
#include "hudtext.h"
#include "text_fit.h"
#include "ui_gpu.h"

#include <cstdint>
#include <memory>

namespace crew::uitext {

inline constexpr int kLabels=192;

enum class Align : unsigned char { left, centre, right };

struct Label {
    ID3D11ShaderResourceView* view=nullptr;   // null: not made (no device, GDI or D3D failed)
    float w=0.f,h=0.f;                        // design units
};

// How a line goes into a width (src/text_fit.h): maxW 0 not fitted; `policy` text_fit's (shrink: smaller then cut;
// ellipsis: cut at its size; wrap: two rows before smaller, `size2` tall or the line's size); minSize 0 text_fit's floor
// (MinSizeOf); size2 > 0 with shrink: when one row does not fit even shrunk it may take two, `size2` tall. Two rows:
// their tops at rowY[0] / rowY[1].
struct Fit { float maxW=0.f,minSize=0.f,size2=0.f; float rowY[2]{}; textfit::Policy policy=textfit::Policy::shrink; };

class Labels {
public:
    Labels() noexcept;
    ~Labels() noexcept;
    Labels(const Labels&)=delete;
    Labels& operator=(const Labels&)=delete;

    // `text` `size` design units tall (the font's em), bold or not, in `lang`'s font, for `paint`'s device and scale;
    // marked drawn in `frame`.
    Label Get(uigpu::Painter& paint,const wchar_t* text,float size,bool bold,hudtext::Lang lang,unsigned frame) noexcept;
    // The language whose stock font `text` is drawn in whole: `lang`'s, or, when that one lacks one of its Chinese /
    // Japanese characters, the next of the game's (its own order, docs/re/hud-re.md 11.2) that has them all. One font for the
    // whole text: GDI's own fallback goes character by character and mixes two weights in a word.
    hudtext::Lang LangFor(const wchar_t* text,hudtext::Lang lang) noexcept;
    // White, alpha the shape, 64 x 64: a disc filling it, a ring 6 / 64 thick at its edge.
    ID3D11ShaderResourceView* Disc(uigpu::Painter& paint) noexcept;
    ID3D11ShaderResourceView* Ring(uigpu::Painter& paint) noexcept;
    // The installed stock UI texture `index` (uiskin::TextureIndex) for `paint`'s device; null when the skin file is
    // missing (src/ui_skin.h logs it once) or the device refused it.
    ID3D11ShaderResourceView* Skin(uigpu::Painter& paint,int index) noexcept;
    // `text` drawn with its anchor at (x, y): the top of the line, its left / centre / right by `align`; at most `maxW`
    // design units wide (0: any width) from the anchor's side, fitted as text_fit.h says (smaller, then cut with an
    // ellipsis); a dark copy 1.5 units down-right first when `shadow`. What was drawn: its width, its height (both rows),
    // the first row's view (null when nothing was made).
    Label Draw(uigpu::Painter& paint,const wchar_t* text,float x,float y,float size,std::uint32_t argb,Align align,bool bold,
               hudtext::Lang lang,unsigned frame,float maxW=0.f,bool shadow=false) noexcept;
    Label DrawFit(uigpu::Painter& paint,const wchar_t* text,float x,float y,float size,std::uint32_t argb,Align align,
                  bool bold,hudtext::Lang lang,unsigned frame,const Fit& fit,bool shadow=false) noexcept;
    // Every texture released (the screen gone; with the renderer's Reset).
    void Reset() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace crew::uitext
