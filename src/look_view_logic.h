#pragma once
// 整备 › 外观: left the outfit, the two colours and the shared accessory, the rest of the page the player's own model
// (docs/design-2026-12-22-armory-ui.md). Data and rules: armory_look_logic.h's LookEdit.
#include "armory_look_logic.h"
#include "armory_nav.h"
#include "armory_viewport.h"

namespace crew::armory::lookview {
namespace nav=crew::armory::nav;
namespace rp=crew::roompreview;
using look::LookEdit;

namespace geo {
inline constexpr skin::Rect kList=ui::kList;
inline constexpr skin::Rect kView{ui::kStage.x0,ui::kY0,ui::kX1,ui::kY1};
inline constexpr float kTileH=44.f,kSwatchH=40.f,kTileGap=8.f,kSectionGap=10.f,kNoteH=52.f;
constexpr bool Swatches(int section) noexcept { return section==look::kRowPrimary || section==look::kRowSecondary; }
constexpr int Columns(int section) noexcept {
    return Swatches(section) || section==look::kRowArmor ? 6 : section==look::kRowReceive ? 2 : 3;
}
constexpr float TileH(int section) noexcept { return Swatches(section) ? kSwatchH : kTileH; }
}  // namespace geo

class LookView final : public nav::DrawerView {
public:
    void Attach(LookEdit* edit,bool preview=true) noexcept { edit_=edit;preview_=preview;view_.area=geo::kView; }
    int Row() const noexcept { return row_; }
    int Item() const noexcept { return item_; }
    int Class() const noexcept { return cls_; }
    const ui::Viewport& View() const noexcept { return view_; }
    // Row `r`'s head, and tile `i` of it, down the left column.
    float SectionY(int r) const noexcept {
        float y=ui::kY0;
        for(int k=0;k<r;++k){
            const int s=edit_->Section(cls_,k),cols=geo::Columns(s),lines=(edit_->Items(cls_,k)+cols-1)/cols;
            y+=ui::kHeadH+4.f+static_cast<float>(lines)*(geo::TileH(s)+geo::kTileGap)+geo::kSectionGap;
            if(NoteOf(k))y+=geo::kNoteH;
        }
        return y;
    }
    skin::Rect Tile(int r,int i) const noexcept {
        const int s=edit_->Section(cls_,r),cols=geo::Columns(s);
        const float w=(geo::kList.W()-geo::kTileGap*static_cast<float>(cols-1))/static_cast<float>(cols),h=geo::TileH(s);
        const float x=geo::kList.x0+static_cast<float>(i%cols)*(w+geo::kTileGap);
        const float y=SectionY(r)+ui::kHeadH+4.f+static_cast<float>(i/cols)*(h+geo::kTileGap);
        return skin::Rect{x,y,x+w,y+h};
    }

    void Open(int,int cls) noexcept override {
        cls_=cls;row_=0;item_=0;at_=ui::Pointer{};picker_.Close();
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
        at_.See(in);
        const int looked=view_.Look(in,Hole(nullptr),0.f);
        const int rows=edit_->Rows(cls_);
        if(rows<=0){picker_.Close();return false;}
        if(picker_.Up()){   // 共享唱片的来源列表：盖在左列上，返回键先关它
            if(!edit_->DiscSources())picker_.Close();
            else picker_.Frame(in,k.press,geo::kList);
            edit_->Refresh();
            return true;
        }
        if(row_>=rows){row_=rows-1;Place();}
        // up / down along the tiles of a row's lines, then to the next row; the column kept
        const int dy=(press[kDown] || press[kKeyS] ? 1 : 0)-(press[kUp] || press[kKeyW] ? 1 : 0);
        const int dx=(press[kRight] ? 1 : 0)-(press[kLeft] ? 1 : 0);
        if(dy)Vertical(dy,rows);
        if(dx)Step(dx);
        if(in.wheel && in.pointer && !(looked&kLookWheel) && geo::kList.Contains(in.x,in.y))Step(in.wheel>0 ? -1 : 1);
        if(press[kConfirm])Use();
        if(!in.pointer || view_.dragging)return false;
        int r=-1,i=-1;
        const bool on=TileAt(in.x,in.y,&r,&i);
        if(at_.moved && on){row_=r;item_=i;}
        if(!press[kMouseLeft])return false;
        if(view_.Click(in.x,in.y))return true;
        if(!on)return false;
        row_=r;item_=i;
        Use();
        return true;
    }
    bool Hole(skin::Rect* out) const noexcept override {
        if(!preview_ || !edit_ || !edit_->CanPreview(cls_))return false;
        if(out)*out=geo::kView;
        return true;
    }
    bool StepsClass() const noexcept override { return true; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override { return edit_ && edit_->TakeNote(out,cap); }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const look::Texts* t=Texts();
        if(!t)return 0;
        if(picker_.Up())return picker_.Hints(t->hintPick,t->hintUse,t->hintBack,out,most);
        const bool live=edit_->Rows(cls_)>0;
        int n=0;
        if(live && n<most)out[n++]=Caps(t->hintUse,L"A",nullptr,L"Enter",nullptr);
        if(edit_->Classes()>1 && n<most)out[n++]=Caps(t->hintClass,L"LT",L"RT",L"Z",L"C");
        return n;
    }
    void Build(Layer* base) const noexcept override {
        Layer& b=*base;
        const look::Texts* t=Texts();
        const bool shown=Hole(nullptr),ready=t && edit_->Ready() && edit_->Rows(cls_)>0;
        view_.Draw(b,shown,!t ? L"" : !ready ? t->notReady : !preview_ ? t->previewOff : t->previewOther);
        if(!ready)return;
        Line worn;
        edit_->RowLine(cls_,look::kRowOutfit,&worn);
        ui::StageTitle(b,geo::kView,edit_->ClassName(cls_),worn.value);
        if(shown)view_.DrawCameras(b,at_);
        if(picker_.Up()){picker_.Build(b,geo::kList);return;}
        for(int r=0;r<edit_->Rows(cls_);++r)DrawSection(b,r);
    }

private:
    LookEdit* edit_=nullptr;
    bool preview_=true;
    int cls_=-1,row_=0,item_=0;
    ui::Pointer at_;
    ui::Viewport view_;
    look::SourcePicker picker_;

    const look::Texts* Texts() const noexcept { return edit_ ? edit_->Words() : nullptr; }
    // What a row has to say under its tiles: the outfits locked, what the shared accessory does.
    const wchar_t* NoteOf(int r) const noexcept {
        const look::Texts* t=Texts();
        if(!t)return nullptr;
        if(edit_->Section(cls_,r)==look::kRowAccessory)return edit_->Current(cls_,r)==1 ? t->shareRange : t->shareSource;
        return r==look::kRowOutfit && edit_->Locked() ? t->locked : nullptr;
    }
    void Place() noexcept {
        if(!edit_)return;
        const int at=edit_->Current(cls_,row_);
        item_=at>=0 ? at : 0;
    }
    void Step(int d) noexcept {
        const int n=edit_->Items(cls_,row_);
        if(n>0)item_=detail::Wrap(item_+d,n);
    }
    void Vertical(int d,int rows) noexcept {
        const int cols=geo::Columns(edit_->Section(cls_,row_)),n=edit_->Items(cls_,row_);
        const int to=item_+d*cols;
        if(to>=0 && to<n){item_=to;return;}
        if(d>0 && item_/cols<(n-1)/cols){item_=n-1;return;}
        const int next=row_+d;
        if(next<0 || next>=rows)return;
        const float share=(static_cast<float>(item_%cols)+0.5f)/static_cast<float>(cols);
        row_=next;
        const int c=geo::Columns(edit_->Section(cls_,row_)),m=edit_->Items(cls_,row_);
        const int col=static_cast<int>(share*static_cast<float>(c)),line=d>0 ? 0 : (m-1)/c;
        item_=detail::Clamp(line*c+col,0,m>0 ? m-1 : 0);
    }
    void Use() noexcept {
        if(item_<0 || item_>=edit_->Items(cls_,row_))return;
        look::Sources* const sources=edit_->DiscSources();
        if(sources && item_==1 && edit_->Section(cls_,row_)==look::kRowAccessory)picker_.Open(sources);
        else edit_->Activate(cls_,row_,item_);
    }
    bool TileAt(float x,float y,int* row,int* item) const noexcept {
        for(int r=0;r<edit_->Rows(cls_);++r)
            for(int i=0;i<edit_->Items(cls_,r);++i)
                if(Tile(r,i).Contains(x,y)){*row=r;*item=i;return true;}
        return false;
    }
    void DrawSection(Layer& b,int r) const noexcept {
        const int section=edit_->Section(cls_,r);
        const skin::Rect& p=geo::kList;
        Line l;
        edit_->RowLine(cls_,r,&l);
        const float y=SectionY(r);
        const look::Sources* const sources=edit_->DiscSources();
        if(section==look::kRowAccessory && edit_->Current(cls_,r)==1 && sources){   // whose sound it is
            wchar_t name[disc_source::kNameChars];
            sources->Name(name);
            _snwprintf_s(l.value,_TRUNCATE,hudtext::Tr(hudtext::Tx::discSourceNow),name);
        }
        ui::Section(b,p.x0,p.x1,y,l.label,l.value,r==row_);
        const int n=edit_->Items(cls_,r),current=edit_->Current(cls_,r);
        for(int i=0;i<n;++i){
            const skin::Rect c=Tile(r,i);
            Line it;
            edit_->ItemLine(cls_,r,i,&it);
            const bool at=r==row_ && i==item_;
            if(geo::Swatches(section)){
                ui::Swatch(b,c,it.chip ? it.chip : 0xFF202428u,L"",i==current,at_.Over(c),at);
            }else ui::Chip(b,c,it.label,i==current,at_.Over(c),at,ui::kLabel);
        }
        if(const wchar_t* note=NoteOf(r))
            b.SayWrapped(note,p.x0,n>0 ? Tile(r,n-1).y1+8.f : y+ui::kHeadH,ui::kSmall,skin::kTextDim,p.W(),22.f,2);
    }
};

}  // namespace crew::armory::lookview
