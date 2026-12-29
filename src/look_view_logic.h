#pragma once
// 整备 › 外观: left the outfit and the two colours, middle the player's own model, right the armour and the shared
// accessory (docs/plans/design-2026-12-22-armory-ui.md). Data and rules: armory_look_logic.h's LookEdit.
#include "armory_look_logic.h"
#include "armory_nav.h"
#include "armory_viewport.h"

namespace crew::armory::lookview {
namespace nav=crew::armory::nav;
namespace rp=crew::roompreview;
using look::LookEdit;

namespace geo {
inline constexpr float kTileH=44.f,kSwatchH=ui::kHit,kTileGap=8.f,kSectionGap=20.f,kNoteH=54.f;
constexpr bool Swatches(int section) noexcept { return section==look::kRowPrimary || section==look::kRowSecondary; }
constexpr bool Left(int section) noexcept { return section==look::kRowOutfit || Swatches(section); }
constexpr const skin::Rect& ColumnOf(int section) noexcept { return Left(section) ? ui::kList : ui::kDetail; }
constexpr int Columns(int section) noexcept { return Swatches(section) ? 6 : section==look::kRowReceive || section==look::kRowOutfit ? 2 : 3; }
constexpr float TileH(int section) noexcept { return Swatches(section) ? kSwatchH : kTileH; }
}  // namespace geo

class LookView final : public nav::DrawerView {
public:
    enum Id : int { kRowStep=100,kCameraId=2000,kSourceId=3000,kSourceBack=3900 };   // a tile: row * kRowStep + item
    enum Zone : unsigned char { kZoneLeft,kZoneRight,kZoneCamera };

    void Attach(LookEdit* edit,bool preview=true) noexcept { edit_=edit;preview_=preview;view_.Place(ui::kStage); }
    int Class() const noexcept { return cls_; }
    const ui::Viewport& View() const noexcept { return view_; }
    // Row `r`'s head, and tile `i` of it, down its column.
    float SectionY(int r) const noexcept {
        // the armour, the last row, heads its column
        const int me=edit_->Section(cls_,r);
        const auto order=[&](int k) noexcept { return edit_->Section(cls_,k)==look::kRowArmor ? -1 : k; };
        float y=ui::kY0;
        for(int k=0;k<edit_->Rows(cls_);++k){
            const int s=edit_->Section(cls_,k),cols=geo::Columns(s),lines=(edit_->Items(cls_,k)+cols-1)/cols;
            if(geo::Left(s)!=geo::Left(me) || order(k)>=order(r))continue;
            y+=ui::kHeadH+4.f+static_cast<float>(lines)*(geo::TileH(s)+geo::kTileGap)+geo::kSectionGap;
            if(NoteOf(k))y+=geo::kNoteH;
        }
        return y;
    }
    skin::Rect Tile(int r,int i) const noexcept {
        const int s=edit_->Section(cls_,r),cols=geo::Columns(s);
        const skin::Rect& p=geo::ColumnOf(s);
        const float w=(p.W()-geo::kTileGap*static_cast<float>(cols-1))/static_cast<float>(cols),h=geo::TileH(s);
        const float x=p.x0+static_cast<float>(i%cols)*(w+geo::kTileGap);
        const float y=SectionY(r)+ui::kHeadH+4.f+static_cast<float>(i/cols)*(h+geo::kTileGap);
        return skin::Rect{x,y,x+w,y+h};
    }

    void Open(int,int cls) noexcept override {
        cls_=cls;picker_.Close();
        if(edit_)edit_->Refresh();
    }
    void Frame(const nav::DrawerKeys& k) noexcept override {
        if(!edit_)return;
        edit_->Refresh();
        cls_=k.cls;
        view_.Look(*k.in,Hole(nullptr),0.f,k.free);
        if(edit_->Rows(cls_)<=0 || !edit_->DiscSources())picker_.Close();
        if(picker_.Up())if(const int to=picker_.Follow();to>=0)want_=kSourceId+to;
    }
    void Spots(focus::Spots* out) const noexcept override {
        if(!edit_)return;
        if(Hole(nullptr))view_.AddCameras(out,kCameraId,kZoneCamera);
        for(int r=0;r<edit_->Rows(cls_);++r){
            const bool left=geo::Left(edit_->Section(cls_,r));
            if(!left && picker_.Up())continue;
            for(int i=0;i<edit_->Items(cls_,r);++i)out->Add(r*kRowStep+i,Tile(r,i),left ? kZoneLeft : kZoneRight);
        }
        if(picker_.Up())picker_.Spots(out,ui::kDetail,kSourceId,kSourceBack,kZoneRight);
    }
    int Home(int zone) const noexcept override { return zone==-1 && edit_ && edit_->Rows(cls_)>0 ? Now(0) : focus::kNone; }
    void Use(int id,float,float) noexcept override {
        if(!edit_)return;
        if(id==kSourceBack){ClosePicker();return;}
        if(id>=kSourceId){if(picker_.Use(id-kSourceId)){edit_->Refresh();want_=Disc();}return;}
        if(id>=kCameraId){view_.SetCamera(id-kCameraId);return;}
        look::Sources* const sources=edit_->DiscSources();
        if(sources && id==Disc()){picker_.Open(sources);want_=kSourceBack;}
        else edit_->Activate(cls_,id/kRowStep,id%kRowStep);
    }
    int Back(int) noexcept override {
        if(!picker_.Up())return nav::kNoBack;
        ClosePicker();
        return nav::kStay;
    }
    const wchar_t* BackWord(int) const noexcept override { return picker_.Up() ? EDF_TR(L"返回") : nullptr; }
    int TakeFocus() noexcept override { const int f=want_;want_=focus::kNone;return f; }
    const wchar_t* Verb(int id) const noexcept override {
        if(id==kSourceBack)return EDF_TR(L"返回");
        if(id==kCameraId+view_.CameraIndex())return nullptr;
        if(id<kCameraId && id==Now(id/kRowStep) && id!=Disc())return nullptr;
        return id>=kCameraId ? EDF_TR(L"选择") : Texts() ? Texts()->hintUse : nullptr;
    }
    bool Hole(skin::Rect* out) const noexcept override {
        if(!preview_ || !edit_ || !edit_->CanPreview(cls_))return false;
        if(out)*out=view_.area;
        return true;
    }
    bool StepsClass() const noexcept override { return true; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override { return edit_ && edit_->TakeNote(out,cap); }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const look::Texts* t=Texts();
        if(!t || edit_->Classes()<=1 || most<1)return 0;
        out[0]=Caps(t->hintClass,L"LT",L"RT",L"Z",L"C");
        return 1;
    }
    void Build(Layer* base,const focus::Focus& f) const noexcept override {
        Layer& b=*base;
        const look::Texts* t=Texts();
        const bool shown=Hole(nullptr),ready=t && edit_->Ready() && edit_->Rows(cls_)>0;
        view_.Draw(b,shown,!t ? L"" : !ready ? t->notReady : !preview_ ? t->previewOff : t->previewOther);
        if(!ready)return;
        Line worn;
        edit_->RowLine(cls_,look::kRowOutfit,&worn);
        view_.Title(b,edit_->ClassName(cls_),worn.value);
        if(shown)view_.DrawCameras(b,f,kCameraId);
        for(int r=0;r<edit_->Rows(cls_);++r)
            if(geo::Left(edit_->Section(cls_,r)) || !picker_.Up())DrawSection(b,r,f);
        if(picker_.Up())picker_.Build(b,ui::kDetail,f,kSourceId,kSourceBack);
    }

private:
    LookEdit* edit_=nullptr;
    bool preview_=true;
    int cls_=-1,want_=focus::kNone;
    ui::Viewport view_;
    look::SourcePicker picker_;

    const look::Texts* Texts() const noexcept { return edit_ ? edit_->Words() : nullptr; }
    // What a row has to say under its tiles: the outfits locked, what the shared accessory does.
    const wchar_t* NoteOf(int r) const noexcept {
        const look::Texts* t=Texts();
        if(!t)return nullptr;
        if(edit_->Section(cls_,r)==look::kRowAccessory)return edit_->Current(cls_,r)==1 ? t->shareRange : nullptr;
        return r==look::kRowOutfit && edit_->Locked() ? t->locked : nullptr;
    }
    // The tile of row `r` in force now.
    int Now(int r) const noexcept { const int at=edit_->Current(cls_,r);return r*kRowStep+(at>=0 ? at : 0); }
    // The shared disc's tile.
    int Disc() const noexcept {
        for(int r=0;r<edit_->Rows(cls_);++r)if(edit_->Section(cls_,r)==look::kRowAccessory)return r*kRowStep+1;
        return focus::kNone;
    }
    void ClosePicker() noexcept { picker_.Close();want_=Disc(); }
    void DrawSection(Layer& b,int r,const focus::Focus& f) const noexcept {
        const int section=edit_->Section(cls_,r);
        const skin::Rect& p=geo::ColumnOf(section);
        Line l;
        edit_->RowLine(cls_,r,&l);
        const float y=SectionY(r);
        const look::Sources* const sources=edit_->DiscSources();
        if(section==look::kRowAccessory && edit_->Current(cls_,r)==1 && sources){   // whose sound it is
            wchar_t name[disc_source::kNameChars];
            sources->Name(name);
            _snwprintf_s(l.value,_TRUNCATE,hudtext::Tr(hudtext::Tx::discSourceNow),name);
        }
        ui::Section(b,p.x0,p.x1,y,l.label,l.value);
        const int n=edit_->Items(cls_,r),current=edit_->Current(cls_,r);
        for(int i=0;i<n;++i){
            const skin::Rect c=Tile(r,i);
            Line it;
            edit_->ItemLine(cls_,r,i,&it);
            if(geo::Swatches(section))ui::Swatch(b,c,it.chip ? it.chip : 0xFF202428u,L"",i==current,f.Of(r*kRowStep+i));
            else ui::Chip(b,c,it.label,i==current,f.Of(r*kRowStep+i));
        }
        if(const wchar_t* note=NoteOf(r))
            b.SayWrapped(note,p.x0,n>0 ? Tile(r,n-1).y1+8.f : y+ui::kHeadH,ui::kSmall,skin::kTextDim,p.W(),22.f,2);
    }
};

}  // namespace crew::armory::lookview
