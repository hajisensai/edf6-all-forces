#pragma once
// 装备工作区 — 外观与配色子页（统一顶栏 y=0..80 下方：兵种/子模式次栏 + 左侧可旋转3D预览 + 右侧外观/主色/副色面板）。
// 数据与编辑全在 armory_look_logic.h 的 LookEdit。
#include "armory_look_logic.h"
#include "armory_nav.h"
#include "preview_camera.h"
#include "hudtext.h"
#include "i18n.h"

namespace crew::armory::lookview {
namespace nav=crew::armory::nav;
namespace rp=crew::roompreview;
using look::LookEdit;

namespace geo {
inline constexpr skin::Rect kTitleBar=nav::kHeadingBar;
inline constexpr skin::Rect kSubBar{48,84,1872,128};
inline constexpr skin::Rect kModeWeapons{1524,86,1692,126};
inline constexpr skin::Rect kModeLook{1700,86,1872,126};
inline skin::Rect ClassBtn(int i,int n) noexcept {
    const int k=n>0 ? n : 1;
    const float total=1420.f, gap=8.f, w=(total-gap*static_cast<float>(k-1))/static_cast<float>(k);
    const float x=48.f+static_cast<float>(i)*(w+gap);
    return skin::Rect{x,86,x+w,126};
}

inline constexpr skin::Rect kView3D{48,136,988,996};
inline constexpr skin::Rect kHole{56,178,980,944};
inline skin::Rect CamBtn(int k) noexcept {
    const float w=86.f, gap=6.f, x1=kView3D.x1-12.f-static_cast<float>(rp::kCameraPresetCount-1-k)*(w+gap);
    return skin::Rect{x1-w,952,x1,986};
}
inline constexpr skin::Rect kList{1016,136,1872,996};
inline constexpr float kX0=1040,kX1=1848,kHeadH=42,kTileH=46,kTileGap=6,kSectionGap=16;
inline constexpr int kOutfitColumns=3,kSwatchColumns=6;
inline constexpr int Columns(int row) noexcept {
    if(row==look::kRowReceive)return 2;
    return row==look::kRowOutfit || row==look::kRowAccessory ? kOutfitColumns : kSwatchColumns;
}
inline constexpr int TileRows(int row) noexcept { return row>=look::kRowAccessory ? 1 : 2; }
inline float SectionY(int row) noexcept {
    float y=kList.y0+24;
    for(int r=0;r<row;++r)
        y+=kHeadH+kTileGap+static_cast<float>(TileRows(r))*(kTileH+kTileGap)+(r==look::kRowOutfit ? 30 : r==look::kRowAccessory ? 54 : 0)+kSectionGap;
    return y;
}
inline skin::Rect Head(int row) noexcept { const float y=SectionY(row); return skin::Rect{kX0,y,kX1,y+kHeadH}; }
inline skin::Rect Tile(int row,int item) noexcept {
    const int cols=Columns(row);
    const float w=(kX1-kX0-kTileGap*static_cast<float>(cols-1))/static_cast<float>(cols);
    const float x=kX0+static_cast<float>(item%cols)*(w+kTileGap);
    const float y=SectionY(row)+kHeadH+kTileGap+static_cast<float>(item/cols)*(kTileH+kTileGap);
    return skin::Rect{x,y,x+w,y+kTileH};
}
}  // namespace geo

class LookView final : public nav::DrawerView {
public:
    void Attach(LookEdit* edit,bool preview=true) noexcept { edit_=edit;preview_=preview; }
    int Row() const noexcept { return row_; }
    int Item() const noexcept { return item_; }
    int Class() const noexcept { return cls_; }
    rp::ViewCamera Camera() const noexcept {
        return camPreset_==0 ? rp::CameraOf(freeLook_) : rp::kCameraPresets[camPreset_];
    }

    void Open(int,int cls) noexcept override {
        cls_=cls;row_=0;item_=0;hoverKnown_=false;
        reqSwitch_=-1;reqClass_=-1;dragging_=false;picker_.Close();
        if(edit_)edit_->Refresh();
        Place();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        if(!edit_)return false;
        const Input& in=*k.in;
        const bool* press=k.press;
        const int oldRows=edit_->Rows(cls_);
        edit_->Refresh();
        if(k.cls!=cls_ || edit_->Rows(k.cls)!=oldRows){cls_=k.cls;Place();}
        // Rotatable 3D preview
        if(preview_){
            if(in.lookX!=0.f || in.lookY!=0.f){
                const float dt=in.dt>0.f && in.dt<0.1f ? in.dt : 1.f/60.f;
                camPreset_=0;
                rp::Turn(&freeLook_,in.lookX*rp::kLookStickRad*dt,in.lookY*rp::kLookStickRad*dt,0.f);
            }
            if(in.pointer && press[kMouseLeft] && geo::kHole.Contains(in.x,in.y)){
                dragging_=true;dragX_=in.x;dragY_=in.y;
            }
            if(!in.held[kMouseLeft] || !in.pointer)dragging_=false;
            if(dragging_ && (in.x!=dragX_ || in.y!=dragY_)){
                camPreset_=0;
                rp::Turn(&freeLook_,(in.x-dragX_)*rp::kLookRadPerUnit,(in.y-dragY_)*rp::kLookRadPerUnit,0.f);
                dragX_=in.x;dragY_=in.y;
            }
            if(in.wheel && in.pointer && geo::kHole.Contains(in.x,in.y)){
                camPreset_=0;
                rp::Zoom(&freeLook_,in.wheel,0.f);
            }
        }
        const int rows=edit_->Rows(cls_);
        if(picker_.Up()){   // 共享唱片的来源列表：盖在右侧面板上，返回键先关它
            const bool sub=in.pointer && press[kMouseLeft] && ClickSubBar(in.x,in.y);
            if(rows<=0 || sub || !edit_->DiscSources())picker_.Close();
            else picker_.Frame(in,k.press,geo::kList);
            edit_->Refresh();
            return true;
        }
        if(rows<=0){
            if(in.pointer && press[kMouseLeft])return ClickSubBar(in.x,in.y);
            return false;
        }
        if(row_>=rows){row_=rows-1;Place();}
        bool took=false;
        const int dy=(press[kDown] || press[kKeyS] ? 1 : 0)-(press[kUp] || press[kKeyW] ? 1 : 0);
        const int dx=(press[kRight] ? 1 : 0)-(press[kLeft] ? 1 : 0);
        if(dy){
            const int to=detail::Clamp(row_+dy,0,rows-1);
            if(to!=row_){row_=to;Place();}
        }
        if(dx)Step(dx);
        if(in.wheel && in.pointer && geo::kList.Contains(in.x,in.y))Step(in.wheel>0 ? -1 : 1);
        if(press[kConfirm])Use();
        if(in.pointer){
            const bool moved=!hoverKnown_ || in.x!=hoverX_ || in.y!=hoverY_;
            hoverKnown_=true;hoverX_=in.x;hoverY_=in.y;
            int r=-1,i=-1;
            const bool on=TileAt(in.x,in.y,&r,&i);
            if(moved && on && !dragging_){row_=r;item_=i;}
            if(press[kMouseLeft] && !dragging_){
                if(ClickSubBar(in.x,in.y)){took=true;}
                else{
                    bool hitCam=false;
                    if(preview_){
                        for(int c=0;c<rp::kCameraPresetCount;++c)
                            if(geo::CamBtn(c).Contains(in.x,in.y)){camPreset_=c;hitCam=true;took=true;break;}
                    }
                    if(!hitCam){
                        if(on){row_=r;item_=i;Use();took=true;}
                        else took=geo::kList.Contains(in.x,in.y) || geo::kView3D.Contains(in.x,in.y) || geo::kTitleBar.Contains(in.x,in.y);
                    }
                }
            }
        }
        return took;
    }
    bool Hole(skin::Rect* out) const noexcept override {
        if(!preview_ || !edit_ || !edit_->CanPreview(cls_))return false;
        if(out)*out=geo::kHole;
        return true;
    }
    bool StepsClass() const noexcept override { return true; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override { return edit_ && edit_->TakeNote(out,cap); }
    int TakeSwitch() noexcept override { const int r=reqSwitch_;reqSwitch_=-1;return r; }
    int TakeClass() noexcept override { const int r=reqClass_;reqClass_=-1;return r; }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const look::Texts* t=Texts();
        if(!t)return 0;
        if(picker_.Up())return picker_.Hints(t->hintPick,t->hintUse,t->hintBack,out,most);
        const bool live=edit_->Rows(cls_)>0;
        const uichrome::Key keys[5]={
            Caps(t->hintRow,L"\x271A",nullptr,L"\x2191\x2193",nullptr),
            Caps(t->hintPick,nullptr,nullptr,L"\x2190\x2192",nullptr),
            Caps(t->hintUse,L"A",nullptr,L"Enter",nullptr),
            Caps(t->hintClass,L"LT",L"RT",L"Z",L"C"),
            Caps(t->hintBack,L"B",nullptr,L"Esc",nullptr,true)};
        int n=0;
        for(int i=0;i<5 && n<most;++i){
            if(i<3 && !live)continue;
            if(i==3 && edit_->Classes()<2)continue;
            out[n++]=keys[i];
        }
        return n;
    }
    void Build(Layer* base) const noexcept override {
        Layer& b=*base;
        const look::Texts* t=Texts();
        // Sub-bar: 6 Class buttons + [武器装备] / [外观与配色] toggle
        const int classes=edit_->Classes();
        for(int i=0;i<classes && i<look::kClasses;++i){
            const skin::Rect r=geo::ClassBtn(i,classes);
            const bool cur=i==cls_;
            skin::Pill(&b.quads,r,cur,cur,hoverKnown_ && r.Contains(hoverX_,hoverY_));
            b.Say(edit_->ClassName(i),(r.x0+r.x1)*0.5f,r.y0+9,19,skin::TextOn(cur),Align::centre,cur,r.W()-10);
        }
        skin::Pill(&b.quads,geo::kModeWeapons,false,false,hoverKnown_ && geo::kModeWeapons.Contains(hoverX_,hoverY_));
        b.Say(EDF_TR(L"武器装备"),(geo::kModeWeapons.x0+geo::kModeWeapons.x1)*0.5f,geo::kModeWeapons.y0+9,19,
              skin::TextOn(false),Align::centre,false,geo::kModeWeapons.W()-10);
        skin::Pill(&b.quads,geo::kModeLook,true,true,hoverKnown_ && geo::kModeLook.Contains(hoverX_,hoverY_));
        b.Say(EDF_TR(L"外观与配色"),(geo::kModeLook.x0+geo::kModeLook.x1)*0.5f,geo::kModeLook.y0+9,19,
              skin::TextOn(true),Align::centre,true,geo::kModeLook.W()-10);

        skin::Rect hole{};
        const bool shown=Hole(&hole);
        if(shown){
            skin::PanelAround(&b.quads,geo::kView3D,hole);
            b.hole=hole;
            b.holeQuads=b.quads.n;
        }else{
            skin::PanelSolid(&b.quads,geo::kView3D);
        }
        skin::PanelSolid(&b.quads,geo::kList);
        if(!t)return;
        const float x=geo::kView3D.x0+42,w=geo::kView3D.W()-60;
        if(!edit_->Ready() || edit_->Rows(cls_)<=0){
            b.Say(t->notReady,geo::kX0,geo::kList.y0+24,24,skin::kTextDim,Align::left,false,geo::kX1-geo::kX0);
            return;
        }
        const wchar_t* caption=!preview_ ? t->previewOff : shown ? edit_->ClassName(cls_) : t->previewOther;
        b.Say(caption,x,geo::kView3D.y0+12,22,shown ? skin::kText : skin::kTextDim,Align::left,shown,w);
        if(shown){
            static constexpr hudtext::Tx kCamNames[rp::kCameraPresetCount]={hudtext::Tx::spCamFree,hudtext::Tx::spCamFront,
                hudtext::Tx::spCamSide,hudtext::Tx::spCamTop,hudtext::Tx::spCamClose};
            for(int c=0;c<rp::kCameraPresetCount;++c){
                const skin::Rect r=geo::CamBtn(c);
                const bool on=c==camPreset_;
                skin::Pill(&b.quads,r,on,on,hoverKnown_ && r.Contains(hoverX_,hoverY_));
                b.Say(hudtext::Tr(kCamNames[c]),(r.x0+r.x1)*0.5f,r.y0+7,16,skin::TextOn(on),Align::centre,on,r.W()-8);
            }
        }
        if(picker_.Up()){picker_.Build(b,geo::kList);return;}
        for(int r=0;r<edit_->Rows(cls_);++r)DrawSection(b,*t,r);
    }

private:
    LookEdit* edit_=nullptr;
    bool preview_=true;
    int cls_=-1,row_=0,item_=0;
    bool hoverKnown_=false;
    float hoverX_=0,hoverY_=0;
    int reqSwitch_=-1, reqClass_=-1;
    int camPreset_=0;
    rp::FreeLook freeLook_{};
    bool dragging_=false;
    float dragX_=0, dragY_=0;
    look::SourcePicker picker_;

    const look::Texts* Texts() const noexcept { return edit_ ? edit_->Words() : nullptr; }
    void Place() noexcept {
        if(!edit_)return;
        const int at=edit_->Current(cls_,row_);
        item_=at>=0 ? at : 0;
    }
    void Step(int d) noexcept {
        const int n=edit_->Items(cls_,row_);
        if(n>0)item_=detail::Wrap(item_+d,n);
    }
    void Use() noexcept {
        if(item_<0 || item_>=edit_->Items(cls_,row_))return;
        look::Sources* const sources=edit_->DiscSources();
        if(sources && item_==1 && edit_->Section(cls_,row_)==look::kRowAccessory)picker_.Open(sources);
        else edit_->Activate(cls_,row_,item_);
    }
    bool ClickSubBar(float x,float y) noexcept {
        const int classes=edit_->Classes();
        for(int i=0;i<classes && i<look::kClasses;++i)
            if(geo::ClassBtn(i,classes).Contains(x,y)){reqClass_=i;return true;}
        if(geo::kModeWeapons.Contains(x,y)){reqSwitch_=nav::kWeapons;return true;}
        if(geo::kModeLook.Contains(x,y))return true;
        return false;
    }
    bool TileAt(float x,float y,int* row,int* item) const noexcept {
        const int rows=edit_->Rows(cls_);
        for(int r=0;r<rows;++r){
            const int n=edit_->Items(cls_,r);
            for(int i=0;i<n;++i)
                if(geo::Tile(edit_->Section(cls_,r),i).Contains(x,y)){*row=r;*item=i;return true;}
        }
        return false;
    }
    void DrawSection(Layer& b,const look::Texts& t,int r) const noexcept {
        const int section=edit_->Section(cls_,r);
        const skin::Rect h=geo::Head(section);
        Line l;
        edit_->RowLine(cls_,r,&l);
        const bool here=r==row_;
        b.Say(l.label,h.x0,h.y0+10,24,here ? skin::kCursor : skin::kText,Align::left,true,320);
        if(l.chip)b.quads.Box(skin::Rect{h.x1-300,h.y0+10,h.x1-272,h.y0+38},l.chip);
        b.Say(l.value,h.x1,h.y0+12,22,skin::kTextDim,Align::right,false,260);
        const int n=edit_->Items(cls_,r);
        for(int i=0;i<n;++i){
            const skin::Rect c=geo::Tile(section,i);
            Line it;
            edit_->ItemLine(cls_,r,i,&it);
            const bool at=here && i==item_;
            const bool current=i==edit_->Current(cls_,r);
            if(section==look::kRowOutfit || section>=look::kRowAccessory){
                skin::Button(&b.quads,c,current);
                b.Say(it.label,(c.x0+c.x1)*0.5f,c.y0+10,22,skin::TextOn(current),Align::centre,at,c.W()-12);
            }else{
                skin::Cell(&b.quads,c);
                b.quads.Box(skin::Rect{c.x0+6,c.y0+6,c.x1-6,c.y1-6},it.chip);
                if(current)b.Say(L"\x25C6",(c.x0+c.x1)*0.5f,c.y0+9,24,skin::kText,Align::centre,true);
            }
            if(at)skin::Cursor(&b.quads,c);
        }
        if(section==look::kRowAccessory){
            const float y=geo::Tile(section,0).y1+8;
            const bool sharing=edit_->Current(cls_,r)==1;
            wchar_t from[kTextMost];
            CopyText(from,kTextMost,t.shareSource);
            const look::Sources* const sources=edit_->DiscSources();
            if(sharing && sources){
                wchar_t name[disc_source::kNameChars];
                sources->Name(name);
                _snwprintf_s(from,_TRUNCATE,hudtext::Tr(hudtext::Tx::discSourceNow),name);
            }
            b.Say(from,geo::kX0,y,19,sharing ? skin::kCursor : skin::kText,Align::left,sharing,geo::kX1-geo::kX0);
            b.Say(t.shareRange,geo::kX0,y+24,19,skin::kTextDim,Align::left,false,geo::kX1-geo::kX0);
        }
        if(r==look::kRowOutfit && edit_->Locked()){
            const skin::Rect last=geo::Tile(r,geo::kOutfitColumns*geo::TileRows(r)-1);
            b.Say(t.locked,geo::kX0,last.y1+8,20,skin::kTextDim,Align::left,false,geo::kX1-geo::kX0);
        }
    }
};

// The hub's look card: the outfit row of the player's class, the worn colours as its swatches.
class LookCards final : public nav::Cards {
public:
    explicit LookCards(const LookEdit* edit=nullptr) noexcept : edit_(edit) {}
    void Attach(const LookEdit* edit) noexcept { edit_=edit; }
    int Count(int cls) const noexcept override { return edit_ ? edit_->OutfitRows(cls) : 0; }
    void CardLine(int cls,int /*row*/,Line* out) const noexcept override {
        if(edit_)edit_->RowLine(cls,look::kRowOutfit,out);
    }
    int Swatches(int cls,std::uint32_t* out,int most) const noexcept override {
        return edit_ ? edit_->Swatches(cls,out,most) : 0;
    }
private:
    const LookEdit* edit_=nullptr;
};

}  // namespace crew::armory::lookview
