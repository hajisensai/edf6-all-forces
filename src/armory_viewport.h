#pragma once
// The 3D view every 整备 page shows its model in (docs/design-2026-12-22-armory-ui.md): where it is on the page, the camera
// (自由 / 正面 / 侧面 / 俯视 / 特写), turned by dragging in it, the wheel, the right stick; its camera strip and its hole.
// Pure: the runtime (src/armory.cpp PreviewWanted) places the model in AreaRect from Camera.
#include "armory_ui.h"
#include "hudtext.h"
#include "preview_camera.h"

namespace crew::armory::ui {
namespace rp=crew::roompreview;

struct Viewport {
    skin::Rect area{};
    int camera=0;
    rp::FreeLook look{};   // 自由 turned by hand
    bool dragging=false,lookDown=false,turned=false;
    bool tapped=false;     // this frame: the press in the view let go without turning it (at dragX, dragY)
    float dragX=0,dragY=0;

    static constexpr skin::Rect CameraBar(const skin::Rect& v) noexcept { return skin::Rect{v.x1-12.f-340.f,v.y1-12.f-34.f,v.x1-12.f,v.y1-12.f}; }
    bool Cycle(int delta) noexcept { camera=armory::detail::Wrap(camera+delta,rp::kCameraPresetCount);return true; }
    void SetCamera(int k) noexcept { camera=armory::detail::Wrap(k,rp::kCameraPresetCount); }
    int CameraIndex() const noexcept { return camera; }
    rp::ViewCamera Camera() const noexcept { return camera==0 ? rp::CameraOf(look) : rp::kCameraPresets[camera]; }
    rp::ViewRect AreaRect() const noexcept { return rp::ViewRect{area.x0,area.y0,area.W(),area.H()}; }
    // A click on the camera strip (true: taken).
    bool Click(float x,float y) noexcept {
        const skin::Rect bar=CameraBar(area);
        for(int k=0;k<rp::kCameraPresetCount;++k)if(SegmentAt(bar,k,rp::kCameraPresetCount).Contains(x,y)){SetCamera(k);return true;}
        return false;
    }
    // By hand while the model shows (`shown`): the left button dragged from inside the view (not from its strip) turns it,
    // the wheel over it zooms, the right stick turns it, from `standYaw` (where the view drew it); a preset camera moved
    // by hand becomes 自由. `free`: nothing of the page's is under the pointer (a press there is a click). Returns what it took (kLookWheel / kLookStick).
    int Look(const Input& in,bool shown,float standYaw,bool free=true) noexcept {
        const bool down=in.held[kMouseLeft];
        const bool wasDown=lookDown;
        lookDown=down;tapped=false;
        if(!shown){dragging=false;return 0;}
        const bool over=in.pointer && area.Contains(in.x,in.y);
        if(down && !wasDown && over && free && !CameraBar(area).Contains(in.x,in.y)){dragging=true;turned=false;dragX=in.x;dragY=in.y;}
        if(!down || !in.pointer){tapped=dragging && !turned && in.pointer;dragging=false;}
        int took=0;
        if(dragging && (in.x!=dragX || in.y!=dragY)) {
            ToFree();
            rp::Turn(&look,(in.x-dragX)*rp::kLookRadPerUnit,(in.y-dragY)*rp::kLookRadPerUnit,standYaw);
            dragX=in.x;dragY=in.y;turned=true;
        }
        if(in.wheel && over){ToFree();rp::Zoom(&look,in.wheel,standYaw);took|=kLookWheel;}
        if(in.lookX!=0.f || in.lookY!=0.f) {
            const float dt=in.dt>0.f && in.dt<0.1f ? in.dt : 1.f/60.f;
            ToFree();
            rp::Turn(&look,in.lookX*rp::kLookStickRad*dt,in.lookY*rp::kLookStickRad*dt,standYaw);
            took|=kLookStick;
        }
        return took;
    }
    // 自由 from the view a preset shows, so the hand turns what is seen.
    void ToFree() noexcept {
        if(camera==0)return;
        const rp::ViewCamera& c=rp::kCameraPresets[camera];
        look=rp::FreeLook{c.yaw,c.pitch,c.distance,true};
        camera=0;
    }
    // The hole (`shown`) or a flat stage saying why there is no model.
    void Draw(Layer& b,bool shown,const wchar_t* why) const noexcept {
        Stage(b,area,shown);
        if(!shown && why && *why)Say(b,why,MidX(area),MidY(area),kBody,skin::kTextDim,Align::centre,area.W()-2*kPad);
    }
    void DrawCameras(Layer& b,const Pointer& at) const noexcept {
        using hudtext::Tx;
        static constexpr Tx kNames[rp::kCameraPresetCount]={Tx::spCamFree,Tx::spCamFront,Tx::spCamSide,Tx::spCamTop,Tx::spCamClose};
        const wchar_t* text[rp::kCameraPresetCount];
        for(int k=0;k<rp::kCameraPresetCount;++k)text[k]=hudtext::Tr(kNames[k]);
        Segments(b,CameraBar(area),text,rp::kCameraPresetCount,camera,at);
    }
};

}  // namespace crew::armory::ui
