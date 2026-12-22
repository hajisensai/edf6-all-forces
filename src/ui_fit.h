#pragma once
// How the 1920 x 1080 design space of a plugin page lies in the screen's viewport. Pure; tests/armory_ui_test.cpp.
//  - The stock UI and the world map stretch it over the whole viewport (Stretch).
//  - The 整备 screen keeps its proportions (Fit): the largest centred 16:9, so an ultrawide or a 16:10 screen has round
//    pictures and unstretched letters; what is left at the sides (or above and below) is covered by the parts a page
//    draws past the design space (kBleed: its background and bars).
// One mapping for the painter (ui_gpu.cpp), the pointer (armory.cpp ReadPointer) and the 3D view's rect (room_ui.cpp
// DrivePreview): room_preview.h takes that rect in stretched units.
namespace crew::uifit {

inline constexpr float kW=1920.f,kH=1080.f;
inline constexpr float kBleed=2000.f;   // a page's full-width parts reach this far past the design space (32:9 needs 960)

// pixels = o + design * s, per axis, from the viewport's corner.
struct Map { float ox=0,oy=0,sx=1,sy=1; };
constexpr Map Stretch(float w,float h) noexcept { return Map{0,0,w/kW,h/kH}; }
constexpr Map Fit(float w,float h) noexcept {
    const float s=w*kH<h*kW ? w/kW : h/kH;
    return Map{(w-kW*s)*0.5f,(h-kH*s)*0.5f,s,s};
}

struct Pt { float x=0,y=0; };
// A point of the fitted space in the stretched one, and back. `aspect`: the viewport's width / height.
constexpr Pt ToStretched(float x,float y,float aspect) noexcept {
    if(!(aspect>0.f))return Pt{x,y};
    const float k=(kW/kH)/aspect;
    return k<1.f ? Pt{kW/2+(x-kW/2)*k,y} : Pt{x,kH/2+(y-kH/2)/k};
}
constexpr Pt FromStretched(float x,float y,float aspect) noexcept {
    if(!(aspect>0.f))return Pt{x,y};
    const float k=(kW/kH)/aspect;
    return k<1.f ? Pt{kW/2+(x-kW/2)/k,y} : Pt{x,kH/2+(y-kH/2)*k};
}

}  // namespace crew::uifit
