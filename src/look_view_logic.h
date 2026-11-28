#pragma once
// 整备的「外观」抽屉（设计稿 Main.dc.html 的外观卡、Weapons.dc.html 的抽屉样式）：顶栏（标题、出击准备 › 外观、右端兵种
// 名），左边 3D（玩家自己的模型，换完立即重建；只能显示当前兵种），右边三段：外观（随任务 / 外观 1..4 / EDF4.1，未解锁
// 一行说明）、主色、副色（各 12 个色块）。◆ 现在的选择，换上立即写（没有「保存」一步）。
// 数据与编辑全在 armory_look_logic.h 的 LookEdit，这里只是抽屉的光标与画面；标题区是 armory_nav.h 的 DrawHeading。
// 出击准备的外观卡也读 LookEdit（LookCards）。
//
// 键位（抽屉外壳 armory_nav.h 管预设、Ctrl+Z、出击、关闭，LT / RT 换兵种：StepsClass）：
//   ↑ ↓ / W S        外观 / 主色 / 副色
//   ← → / 滚轮       这一段里的选项
//   A / Enter / 点击 换上
//   B / Esc          关闭
#include "armory_look_logic.h"
#include "armory_nav.h"

namespace crew::armory::lookview {
namespace nav=crew::armory::nav;
using look::LookEdit;

namespace geo {
inline constexpr skin::Rect kTitleBar=nav::kHeadingBar;
inline constexpr skin::Rect kView3D{48,112,1000,944};
inline constexpr skin::Rect kHole{56,160,992,936};       // the 3D shows through it (under the panel's caption)
inline constexpr skin::Rect kList{1032,112,1872,944};
inline constexpr float kX0=1056,kX1=1848,kHeadH=48,kTileH=52,kTileGap=8,kSectionGap=28;
inline constexpr int kOutfitColumns=3,kSwatchColumns=6;
inline constexpr int Columns(int row) noexcept { return row==look::kRowOutfit ? kOutfitColumns : kSwatchColumns; }
inline constexpr int TileRows(int) noexcept { return 2; }   // 6 outfits / 12 swatches
// The section header of `row` (its label and current value) and the y its tiles start at.
inline float SectionY(int row) noexcept {
    float y=kList.y0+24;
    for(int r=0;r<row;++r)
        y+=kHeadH+kTileGap+static_cast<float>(TileRows(r))*(kTileH+kTileGap)+(r==look::kRowOutfit ? 36 : 0)+kSectionGap;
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

    void Open(int,int cls) noexcept override {
        cls_=cls;row_=0;item_=0;hoverKnown_=false;
        if(edit_)edit_->Refresh();
        Place();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        if(!edit_)return false;
        const Input& in=*k.in;
        const bool* press=k.press;
        edit_->Refresh();   // GameStatus may have changed elsewhere (a preset switch, the room's sync)
        if(k.cls!=cls_){cls_=k.cls;Place();}
        const int rows=edit_->Rows(cls_);
        if(rows<=0)return false;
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
            if(moved && on){row_=r;item_=i;}
            if(press[kMouseLeft]){
                if(on){row_=r;item_=i;Use();took=true;}
                else took=geo::kList.Contains(in.x,in.y) || geo::kTitleBar.Contains(in.x,in.y);
            }
        }
        return took;
    }
    // The player's own model in the 3D panel: the preview on, the look readable, the player's class.
    bool Hole(skin::Rect* out) const noexcept override {
        if(!preview_ || !edit_ || !edit_->CanPreview(cls_))return false;
        if(out)*out=geo::kHole;
        return true;
    }
    bool StepsClass() const noexcept override { return true; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override { return edit_ && edit_->TakeNote(out,cap); }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const look::Texts* t=Texts();
        if(!t)return 0;
        const bool live=edit_->Rows(cls_)>0;
        const uichrome::Key keys[5]={
            Caps(t->hintRow,L"\x271A",nullptr,L"\x2191\x2193",nullptr),
            Caps(t->hintPick,nullptr,nullptr,L"\x2190\x2192",nullptr),
            Caps(t->hintUse,L"A",nullptr,L"Enter",nullptr),
            Caps(t->hintClass,L"LT",L"RT",nullptr,nullptr),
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
        const skin::Rect screen{0,0,skin::kWidth,skin::kHeight};
        skin::Rect hole{};
        const bool shown=Hole(&hole);
        if(shown){
            skin::DiamondsAround(&b.quads,screen,hole);
            skin::PanelAround(&b.quads,geo::kView3D,hole);
            b.hole=hole;
            b.holeQuads=b.quads.n;
        }else{
            skin::Diamonds(&b.quads,screen);
            skin::Panel(&b.quads,geo::kView3D);
        }
        skin::Panel(&b.quads,geo::kList);
        if(!t)return;
        wchar_t path[kTextMost]{};
        nav::HeadingPath(t->hub,t->name,path,kTextMost);
        nav::DrawHeading(b,geo::kTitleBar,nav::Heading{t->name,path,edit_->ClassName(cls_),760},true);
        const float x=geo::kView3D.x0+16,w=geo::kView3D.W()-32;
        if(!edit_->Ready() || edit_->Rows(cls_)<=0){
            b.Say(t->notReady,geo::kX0,geo::kList.y0+24,24,skin::kTextDim,Align::left,false,geo::kX1-geo::kX0);
            return;
        }
        // the caption over the 3D: the class it shows, or why it shows nothing
        const wchar_t* caption=!preview_ ? t->previewOff : shown ? edit_->ClassName(cls_) : t->previewOther;
        b.Say(caption,x,geo::kView3D.y0+12,22,shown ? skin::kText : skin::kTextDim,Align::left,shown,w);
        for(int r=0;r<edit_->Rows(cls_);++r)DrawSection(b,*t,r);
    }

private:
    LookEdit* edit_=nullptr;
    bool preview_=true;
    int cls_=-1,row_=0,item_=0;
    bool hoverKnown_=false;
    float hoverX_=0,hoverY_=0;

    const look::Texts* Texts() const noexcept { return edit_ ? edit_->Words() : nullptr; }
    // The cursor onto the row's current choice (none: the first).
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
        if(item_>=0 && item_<edit_->Items(cls_,row_))edit_->Activate(cls_,row_,item_);
    }
    bool TileAt(float x,float y,int* row,int* item) const noexcept {
        const int rows=edit_->Rows(cls_);
        for(int r=0;r<rows;++r){
            const int n=edit_->Items(cls_,r);
            for(int i=0;i<n;++i)
                if(geo::Tile(r,i).Contains(x,y)){*row=r;*item=i;return true;}
        }
        return false;
    }
    void DrawSection(Layer& b,const look::Texts& t,int r) const noexcept {
        const skin::Rect h=geo::Head(r);
        Line l;
        edit_->RowLine(cls_,r,&l);
        const bool here=r==row_;
        b.Say(l.label,h.x0,h.y0+10,24,here ? skin::kCursor : skin::kText,Align::left,true,320);
        if(l.chip)b.quads.Box(skin::Rect{h.x1-300,h.y0+10,h.x1-272,h.y0+38},l.chip);
        b.Say(l.value,h.x1,h.y0+12,22,skin::kTextDim,Align::right,false,260);
        const int n=edit_->Items(cls_,r);
        for(int i=0;i<n;++i){
            const skin::Rect c=geo::Tile(r,i);
            Line it;
            edit_->ItemLine(cls_,r,i,&it);
            const bool at=here && i==item_;
            const bool current=i==edit_->Current(cls_,r);
            if(r==look::kRowOutfit){
                skin::Button(&b.quads,c,current);
                b.Say(it.label,(c.x0+c.x1)/2,c.y0+13,22,skin::TextOn(current),Align::centre,at,c.W()-12);
            }else{
                skin::Cell(&b.quads,c);
                b.quads.Box(skin::Rect{c.x0+6,c.y0+6,c.x1-6,c.y1-6},it.chip);
                if(current)b.Say(L"\x25C6",(c.x0+c.x1)/2,c.y0+12,24,skin::kText,Align::centre,true);
            }
            if(at)skin::Cursor(&b.quads,c);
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
    int Count(int cls) const noexcept override { return edit_ ? edit_->Rows(cls) : 0; }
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
