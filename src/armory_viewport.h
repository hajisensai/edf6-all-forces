#pragma once
// The 3D view every 整备 page shows its model in (docs/plans/design-2026-12-22-armory-ui.md): where it is on the page, the camera
// (自由 / 正面 / 侧面 / 俯视 / 特写), turned by dragging in it, the wheel, the right stick; its title, its camera buttons and its hole.
// Pure: the runtime (src/armory.cpp PreviewWanted) places the model in AreaRect from Camera.
#include "armory_ui.h"
#include "hudtext.h"
#include "preview_camera.h"

namespace crew::armory::ui {
namespace rp=crew::roompreview;

struct Viewport {
    // The view's place on the page: its title over it, the camera's choices under it, the model (the hole) between; nothing
    // of the page's is drawn on the model but the callouts.
    static constexpr float kTitleH=68.f,kCameraH=44.f,kGapY=8.f;
    skin::Rect frame{},area{};
    int camera=0;
    rp::FreeLook look{};   // 自由 turned by hand
    bool dragging=false,lookDown=false,turned=false;
    bool tapped=false;     // this frame: the press in the view let go without turning it (at dragX, dragY)
    float dragX=0,dragY=0;

    void Place(const skin::Rect& r) noexcept {
        frame=r;
        area=skin::Rect{r.x0,r.y0+kTitleH,r.x1,r.y1-kCameraH-kGapY};
    }
    constexpr skin::Rect CameraAt(int k) const noexcept {
        const float g=6.f,w=(frame.W()-g*static_cast<float>(rp::kCameraPresetCount-1))/static_cast<float>(rp::kCameraPresetCount),
                    x=frame.x0+(w+g)*static_cast<float>(k);
        return skin::Rect{x,frame.y1-kCameraH,x+w,frame.y1};
    }
    bool Cycle(int delta) noexcept { camera=armory::detail::Wrap(camera+delta,rp::kCameraPresetCount);return true; }
    void SetCamera(int k) noexcept { camera=armory::detail::Wrap(k,rp::kCameraPresetCount); }
    int CameraIndex() const noexcept { return camera; }
    rp::ViewCamera Camera() const noexcept { return camera==0 ? rp::CameraOf(look) : rp::kCameraPresets[camera]; }
    rp::ViewRect AreaRect() const noexcept { return rp::ViewRect{area.x0,area.y0,area.W(),area.H()}; }
    // By hand while the model shows (`shown`): the left button dragged from inside the view turns it,
    // the wheel over it zooms, the right stick turns it, from `standYaw` (where the view drew it); a preset camera moved
    // by hand becomes 自由. `free`: nothing of the page's is under the pointer (a press there is a click).
    void Look(const Input& in,bool shown,float standYaw,bool free=true) noexcept {
        const bool down=in.held[kMouseLeft];
        const bool wasDown=lookDown;
        lookDown=down;tapped=false;
        if(!shown){dragging=false;return;}
        const bool over=in.pointer && area.Contains(in.x,in.y);
        if(down && !wasDown && over && free){dragging=true;turned=false;dragX=in.x;dragY=in.y;}
        if(!down || !in.pointer){tapped=dragging && !turned && in.pointer;dragging=false;}
        if(dragging && (in.x!=dragX || in.y!=dragY)) {
            ToFree();
            rp::Turn(&look,(in.x-dragX)*rp::kLookRadPerUnit,(in.y-dragY)*rp::kLookRadPerUnit,standYaw);
            dragX=in.x;dragY=in.y;turned=true;
        }
        if(in.wheel && over){ToFree();rp::Zoom(&look,in.wheel,standYaw);}
        if(in.lookX!=0.f || in.lookY!=0.f) {
            const float dt=in.dt>0.f && in.dt<0.1f ? in.dt : 1.f/60.f;
            ToFree();
            rp::Turn(&look,in.lookX*rp::kLookStickRad*dt,in.lookY*rp::kLookStickRad*dt,standYaw);
        }
    }
    // 自由 from the view a preset shows, so the hand turns what is seen.
    void ToFree() noexcept {
        if(camera==0)return;
        const rp::ViewCamera& c=rp::kCameraPresets[camera];
        look=rp::FreeLook{c.yaw,c.pitch,c.distance,true};
        camera=0;
    }
    // The hole (`shown`) or a flat stage saying why there is no model; its title: the thing shown, a line under it, at the
    // right what the room says about it.
    void Draw(Layer& b,bool shown,const wchar_t* why) const noexcept {
        Stage(b,area,shown);
        if(!shown && why && *why)Say(b,why,MidX(area),MidY(area),kBody,skin::kTextDim,Align::centre,area.W()-2*kPad);
    }
    void Title(Layer& b,const wchar_t* name,const wchar_t* under=nullptr,const wchar_t* note=nullptr,bool refused=false) const noexcept {
        Say(b,name,frame.x0,frame.y0+18.f,kHead,skin::kText,Align::left,frame.W());
        const int right=note && *note ? Say(b,note,frame.x1,frame.y0+48.f,kLabel,refused ? kBad : skin::kTextDim,Align::right,frame.W()*0.6f) : -1;
        if(under && *under)b.GiveWay(Say(b,under,frame.x0,frame.y0+48.f,kLabel,skin::kTextDim,Align::left,frame.W()),right,16.f);
    }
    void AddCameras(focus::Spots* to,int id,unsigned char zone) const noexcept {
        for(int k=0;k<rp::kCameraPresetCount;++k)to->Add(id+k,CameraAt(k),zone);
    }
    void DrawCameras(Layer& b,const focus::Focus& f,int id) const noexcept {
        using hudtext::Tx;
        static constexpr Tx kNames[rp::kCameraPresetCount]={Tx::spCamFree,Tx::spCamFront,Tx::spCamSide,Tx::spCamTop,Tx::spCamClose};
        for(int k=0;k<rp::kCameraPresetCount;++k)Chip(b,CameraAt(k),hudtext::Tr(kNames[k]),k==camera,f.Of(id+k));
    }
};

}  // namespace crew::armory::ui
