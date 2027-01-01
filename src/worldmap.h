#pragma once
// The world map mission select (test site #46; docs/plans/plan-2026-11-10-worldmap.md, docs/re/worldmap-select-re.md): the
// stock mission select (ui::HUiHQMissionSelect, the same object the offline HQ, the online room, the room search and
// the room creation open) keeps everything it does; its list is hidden and a satellite map of the whole Earth (the
// JPEG tile pyramid Mods/Plugins/EDF6VehicleCrew.worldmap.bin) is drawn under its remaining windows. src/worldmap.cpp.
//
// The base map, pan and zoom, the opening move; one pin a place, the routes from the current mission, the chosen
// place's panel (right, over the window skins' empty frame), choosing by left / right, pins and panel lines
// (docs/plans/plan-2026-11-10-worldmap.md §5). Further overlays can draw and read input through the two hooks below.
#include "ui_gpu.h"
#include "ui_fit.h"
#include <cstddef>
#include "worldmap_logic.h"
#include "ui_skin_logic.h"

namespace crew {

// At load: the select's OnUpdate, Draw and destructor slots chained (REFUSED in the log, nothing patched, when the code
// is not as read). The tiles file is opened at the first select shown; without it the select stays stock.
bool InstallWorldMap() noexcept;

namespace worldmapui {

// The same fitted page for both draw passes, tile detail, mouse picking and the IME.
// The client can differ from the render target, and the viewport can start inside it.
struct Page {
    uigpu::Viewport viewport{};
    float targetW=0.f,targetH=0.f;

    constexpr uifit::Map Mapping() const noexcept { return uifit::Fit(viewport.w,viewport.h); }
    constexpr worldmap::Screen Screen() const noexcept {
        return {uifit::kW,uifit::kH,uifit::kW*Mapping().sx};
    }
    bool Valid(float cw,float ch) const noexcept {
        return cw>0.f && ch>0.f && targetW>0.f && targetH>0.f && viewport.w>0.f && viewport.h>0.f;
    }
    worldmap::Pixel FromClient(float x,float y,float cw,float ch) const noexcept {
        if(!Valid(cw,ch) || x<0.f || y<0.f || x>=cw || y>=ch)return {-1.f,-1.f};
        const auto m=Mapping();
        return {(x*targetW/cw-viewport.x-m.ox)/m.sx,(y*targetH/ch-viewport.y-m.oy)/m.sy};
    }
    worldmap::Pixel ToClient(worldmap::Pixel p,float cw,float ch) const noexcept {
        if(!Valid(cw,ch))return {};
        const auto m=Mapping();
        return {(viewport.x+m.ox+p.x*m.sx)*cw/targetW,(viewport.y+m.oy+p.y*m.sy)*ch/targetH};
    }
};

// Cover the stock screen even in the margins. Tiles often extend beyond the
// requested view, so don't let partial tiles or markers escape the fitted page.
inline uigpu::Renderer::Begun BeginPage(uigpu::Renderer& renderer,ID3D11DeviceContext* dc,
                                        const uigpu::Viewport& viewport,std::uint32_t base) noexcept {
    renderer.SetFit(true);
    const auto begun=renderer.Begin(dc,viewport);
    if(begun==uigpu::Renderer::Begun::ok) {
        const auto m=uifit::Fit(viewport.w,viewport.h);
        const float dx=m.ox/m.sx+1.f,dy=m.oy/m.sy+1.f;
        renderer.Rect(-dx,-dy,uifit::kW+dx,uifit::kH+dy,base);
        renderer.Clip(0.f,0.f,uifit::kW,uifit::kH);
    }
    return begun;
}

// One frame of the map as drawn: the view (worldmap_logic.h), the design screen (1920 x 1080, `px` the fitted
// width), the full viewport in render target pixels, the pointer in design units (pointerShown: the game in front and
// the pointer over the screen), the select object (its fields: docs/re/worldmap-select-re.md §3).
struct Frame {
    worldmap::View view;
    worldmap::Screen screen{1920.f,1080.f};
    uigpu::Viewport viewport{};
    worldmap::Pixel pointer{-1.f,-1.f};
    bool pointerShown=false;
    unsigned char* select=nullptr;
};

// Render thread, in the select's Draw: after the base map, before the stock draw (so the select's own windows and
// any dialog stay over what is drawn here). `paint` draws in design units.
using DrawHook=void(*)(uigpu::Painter& paint,const Frame& frame,void* user);
// UI thread, in the select's OnUpdate, after the map's own pan / zoom of this frame and before the stock OnUpdate;
// `input`: the select owns the input this frame (no dialog, no transition over it). True: the hook used this frame's
// input (a click on a pin): the stock OnUpdate then runs without it (its ctx's ui::Input* null, §5.2).
using UpdateHook=bool(*)(const Frame& frame,bool input,float dt,void* user);

// Set once (at load, before any select opens); null: none.
void SetDrawHook(DrawHook hook,void* user) noexcept;
void SetUpdateHook(UpdateHook hook,void* user) noexcept;

// UI thread, read only: the mission 出击 starts now, as the select opens on it (GameStatus +0x48, the last picked;
// docs/re/worldmap-select-re.md §4): its title, its place's name (empty: no place known) and the difficulty (+0x4C,
// mission_list_logic.h DifficultyName; -1 not readable). False (all empty): no mission row readable now.
bool NextMission(wchar_t* title,std::size_t titleCap,wchar_t* place,std::size_t placeCap,int* difficulty) noexcept;

// The mission's look (docs/re/worldmap-select-re.md §12): row's column 7 as the colour set and background layer
// (src/ui_skin_logic.h ThemeOf; the base look when the row or the code is not readable). Any thread, read only.
uiskin::Theme MissionTheme(int row) noexcept;
// The current mission row (GameStatus +0x48; -1 not readable). UI thread.
const wchar_t* CurrentKey() noexcept;
int CurrentMission() noexcept;
bool InUnitLab() noexcept;
// UI thread: the stock HQ's own switch to `row` (0x840A30 its HUiBG layer, 0x8406E0 its BGM faded in), as the HQ menu
// does on open (0x89F2DF). The mission select needs none: its OnUpdate does it for its cursor row (0x8A5A79 / 0x8A5AA7).
void ShowMissionLook(int row) noexcept;
// UI thread: a stock UI sound (0x7B2860 by its SE name): cursor moved, confirmed, cancelled.
enum class Se : int { move, confirm, cancel };
void Sound(Se se) noexcept;

// The ui::Input at ctx+8 (the merged masks and both pads' records) copied into `out` (kInputCopy bytes), the button bits in
// `strip` taken out of their held / pressed / repeat masks: false when it is not readable.
inline constexpr std::size_t kInputCopy=0x4530;
bool CopyStripped(const unsigned char* ctx,unsigned char* out,unsigned strip) noexcept;

}  // namespace worldmapui
}  // namespace crew
