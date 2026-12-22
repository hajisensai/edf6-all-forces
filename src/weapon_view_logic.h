#pragma once
// 整备 › 武器: left what to pick (search, categories, sources, the list), middle the player holding it over his slots,
// right what it is against the one worn and the equip button (docs/design-2026-12-22-armory-ui.md). The data and the
// rules are weapon_page_logic.h's WeaponsPage; this is the page's cursor, its layout and its picture.
#include "armory_nav.h"
#include "armory_viewport.h"
#include "weapon_page_logic.h"
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

namespace crew::armory::wview {
namespace nav=crew::armory::nav;
namespace rp=crew::roompreview;

struct Words {
    const wchar_t* ownedOnly=L"Owned only";
    const wchar_t* favourites=L"Favourites";
    const wchar_t* versus=L"vs current: %ls";    // the worn weapon's name
    const wchar_t* equipTo=L"Equip to %ls";      // the slot's name
    const wchar_t* equipped=L"Equipped";
    const wchar_t* noSpec=L"";                   // its values cannot be read
    const wchar_t* hints[6]{};                   // equip / open, favourite, category, slot, search, (unused)
    const wchar_t* filterHint=L"";               // on the switches (instead of the first)
};

namespace geo {
inline constexpr float kX0=ui::kList.x0,kX1=ui::kList.x1;
inline constexpr skin::Rect kSearch{kX0,ui::kY0,kX1,ui::kY0+40.f};
inline constexpr skin::Rect kSearchClear{kX1-40.f,ui::kY0,kX1,ui::kY0+40.f};
inline constexpr int kFilters=5;      // EDF6 / EDF5 / EDF4.1, owned only, favourites
inline constexpr int kCategoriesShown=8,kCategoryColumns=4;
inline constexpr float kChipH=32.f,kChipGap=8.f,kCategoryY=ui::kY0+52.f;
inline skin::Rect ChipIn(int i,int n,float y) noexcept {
    const float w=(kX1-kX0-kChipGap*static_cast<float>(n-1))/static_cast<float>(n),x=kX0+(w+kChipGap)*static_cast<float>(i);
    return skin::Rect{x,y,x+w,y+kChipH};
}
constexpr int CategoryRows(int n) noexcept { return n>kCategoryColumns ? 2 : 1; }
inline skin::Rect Category(int i) noexcept {
    return ChipIn(i%kCategoryColumns,kCategoryColumns,kCategoryY+(kChipH+kChipGap)*static_cast<float>(i/kCategoryColumns));
}
constexpr float FilterY(int categories) noexcept { return kCategoryY+(kChipH+kChipGap)*static_cast<float>(CategoryRows(categories)); }
inline skin::Rect Filter(int i,int categories) noexcept { return ChipIn(i,kFilters,FilterY(categories)); }
constexpr float ListY(int categories) noexcept { return FilterY(categories)+kChipH+12.f; }
constexpr int RowsShown(int categories) noexcept { return static_cast<int>((ui::kY1-ListY(categories))/ui::kRow); }
inline skin::Rect Row(int v,int categories) noexcept {
    return ui::RowAt(skin::Rect{kX0,0,kX1-10.f,0},ListY(categories),v);
}
// The slots under the 3D: 2..6 of them, in rows of at most three.
inline constexpr float kSlotH=76.f,kSlotGap=8.f;
constexpr int SlotColumns(int n) noexcept { return n==4 ? 2 : n<3 ? (n<1 ? 1 : n) : 3; }
constexpr int SlotRows(int n) noexcept { return n<1 ? 0 : (n+SlotColumns(n)-1)/SlotColumns(n); }
constexpr skin::Rect StageOf(int slots) noexcept {
    return skin::Rect{ui::kStage.x0,ui::kStage.y0,ui::kStage.x1,ui::kStage.y1-(kSlotH+kSlotGap)*static_cast<float>(SlotRows(slots))};
}
inline skin::Rect Slot(int i,int n) noexcept {
    const int cols=SlotColumns(n);
    const float w=(ui::kStage.W()-kSlotGap*static_cast<float>(cols-1))/static_cast<float>(cols);
    const float x=ui::kStage.x0+(w+kSlotGap)*static_cast<float>(i%cols);
    const float y=StageOf(n).y1+kSlotGap+(kSlotH+kSlotGap)*static_cast<float>(i/cols);
    return skin::Rect{x,y,x+w,y+kSlotH};
}
inline constexpr skin::Rect kCompare=ui::kDetail;
inline constexpr skin::Rect kEquip{ui::kDetail.x0,ui::kY1-52.f,ui::kDetail.x1,ui::kY1};
inline constexpr float kSpecY=ui::kY0+84.f,kSpecH=40.f;
inline constexpr int kSpecsShown=16;
}  // namespace geo

class WeaponView final : public nav::DrawerView {
public:
    void Attach(wpage::WeaponsPage* page,const Words* words,bool preview=true) noexcept { page_=page;words_=words;preview_=preview; }
    const Pos& At() const noexcept { return pos_; }
    int Top() const noexcept { return top_; }
    int FilterFocus() const noexcept { return filter_; }
    const ui::Viewport& View() const noexcept { return view_; }

    void Open(int row,int cls) noexcept override {
        pos_=Pos{cls,row,0,0};
        top_=specTop_=0;filter_=-1;at_=ui::Pointer{};
        if(Slots()>0){
            pos_.row=detail::Clamp(row,0,Slots()-1);
            page_->Relocate(&pos_);
            const int at=wlist::FindRowLine(page_->Lines(pos_),page_->Equipped(pos_.sub,pos_.row));
            if(at>=0)pos_.item=at;
            page_->Relocate(&pos_);
            Follow();
        }
        view_.area=geo::StageOf(Slots());
    }
    void Search(const wchar_t* chars,int n) noexcept override {
        if(Slots()<=0)return;
        page_->StartTyping();
        if(n>0)page_->Type(chars,n);
        page_->Relocate(&pos_);
        filter_=-1;specTop_=0;
        Follow();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        const Input& in=*k.in;
        const bool* press=k.press;
        if(k.cls>=0 && k.cls!=pos_.sub){pos_=Pos{k.cls,pos_.row,0,0};top_=specTop_=0;}
        at_.See(in);
        const int slots=Slots();
        view_.area=geo::StageOf(slots);
        const int looked=view_.Look(in,Hole(nullptr),0.f);
        if(slots<=0)return false;
        pos_.row=detail::Clamp(pos_.row,0,slots-1);
        page_->Relocate(&pos_);
        if(page_->Typing()){
            if(in.ntyped>0)page_->Type(in.typed,in.ntyped<8 ? in.ntyped : 8);
            const bool cancel=press[kCancel];
            for(const int key:{kConfirm,kCancel,kBackspace})
                if(press[key])page_->Key(pos_,key);
            if(in.pointer && press[kMouseLeft]){
                if(geo::kSearchClear.Contains(in.x,in.y))page_->ClearSearch();
                else if(!geo::kSearch.Contains(in.x,in.y)){page_->Key(pos_,kConfirm);Click(in.x,in.y);}
            }
            page_->Relocate(&pos_);
            if(!(looked&kLookWheel))Scroll(in,Lines());
            Follow();
            return cancel || press[kMouseRight];
        }
        const int dslot=(press[kSubNext] ? 1 : 0)-(press[kSubPrev] ? 1 : 0);
        if(dslot)SetSlot(detail::Wrap(pos_.row+dslot,slots));
        // the category: A / D, left / right (the right stick turns the model)
        const bool stick=(looked&kLookStick)!=0;
        const auto key=[&](int which) noexcept { return press[which] && !(stick && (in.stickKeys&KeyBit(which))); };
        const int dx=(press[kRight] ? 1 : 0)-(press[kLeft] ? 1 : 0);
        int dcat=(key(kAltNext) ? 1 : 0)-(key(kAltPrev) ? 1 : 0);
        if(filter_<0)dcat+=dx;
        else filter_=detail::Clamp(filter_+dx,0,geo::kFilters-1);
        if(dcat){StepCategory(dcat>0 ? 1 : -1);specTop_=0;}
        if(key(kJumpPrev) || key(kJumpNext)){page_->Key(pos_,key(kJumpNext) ? kJumpNext : kJumpPrev);filter_=-1;specTop_=0;}
        if(press[kSearch] || press[kSlash]){page_->StartTyping();filter_=-1;}
        if(press[kStore] && filter_<0)page_->FavouriteAt(pos_);
        const int prevItem=pos_.item;
        const int dy=(press[kDown] || press[kKeyS] ? 1 : 0)-(press[kUp] || press[kKeyW] ? 1 : 0);
        const int n=Lines();
        if(dy<0 && filter_<0 && pos_.item<=0)filter_=0;
        else if(dy>0 && filter_>=0)filter_=-1;
        else if(dy && filter_<0 && n>0)pos_.item=detail::Clamp(pos_.item+dy,0,n-1);
        if(!(looked&kLookWheel))Scroll(in,n);
        bool took=false;
        if(in.pointer){
            const int v=RowUnder(in.x,in.y);
            if(v>=0 && at_.moved && !in.wheel && !view_.dragging){pos_.item=top_+v;filter_=-1;}
            if(press[kMouseLeft] && !view_.dragging)took=Click(in.x,in.y);
        }
        if(pos_.item!=prevItem)specTop_=0;
        if(press[kConfirm]){
            if(filter_>=0)Flip(filter_);
            else page_->ActAt(pos_);
        }
        if(press[kCancel] && filter_>=0){filter_=-1;took=true;}
        else if(press[kCancel] && !page_->Search().empty()){page_->ClearSearch();took=true;}
        page_->Relocate(&pos_);
        Follow();
        return took;
    }
    bool Typing() const noexcept override { return page_ && page_->Typing(); }
    bool Takes(int key) const noexcept override { return key==kStore; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override { return page_ && page_->TakeNote(out,cap); }
    bool Hole(skin::Rect* out) const noexcept override {
        if(!preview_ || !page_ || !page_->CanPreview(pos_))return false;
        if(out)*out=view_.area;
        return true;
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        int n=0;
        if(!page_ || !words_)return 0;
        if(page_->Typing()){
            const uichrome::Key keys[2]={Caps(EDF_TR(L"完成"),L"A",nullptr,L"Enter",nullptr),Caps(EDF_TR(L"清空"),L"B",nullptr,L"Esc",nullptr)};
            for(const uichrome::Key& k:keys)if(n<most)out[n++]=k;
            return n;
        }
        const wchar_t* const* h=words_->hints;
        const uichrome::Key keys[5]={Caps(filter_>=0 ? words_->filterHint : h[0],L"A",nullptr,L"Enter",nullptr),
                                     Caps(h[1],L"X",nullptr,L"R",nullptr),Caps(h[2],L"\x2190\x2192",nullptr,L"\x2190\x2192",nullptr),
                                     Caps(h[3],L"LT",L"RT",L"Z",L"C"),Caps(h[4],nullptr,nullptr,L"/",nullptr)};
        for(const uichrome::Key& k:keys)if(n<most && k.label && k.label[0])out[n++]=k;
        return n;
    }
    void Build(Layer* base) const noexcept override {
        Layer& b=*base;
        const wpage::Texts& t=*page_->Words();
        const int slots=Slots();
        const std::vector<wlist::Line> lines=slots>0 ? page_->Lines(pos_) : std::vector<wlist::Line>{};
        const wlist::Line* ln=pos_.item>=0 && pos_.item<static_cast<int>(lines.size()) ? &lines[static_cast<std::size_t>(pos_.item)] : nullptr;
        DrawStage(b,t,slots,ln);
        if(slots<=0){
            ui::Say(b,page_->Loaded() ? t.noWeapons : t.notReady,geo::kX0,ui::kY0+20.f,ui::kBody,skin::kTextDim,Align::left,geo::kX1-geo::kX0);
            return;
        }
        DrawFilters(b,t);
        const int cats=Categories(),vis=geo::RowsShown(cats),n=static_cast<int>(lines.size());
        if(lines.empty())ui::Say(b,t.noWeapons,geo::kX0+ui::kPad,ui::MidY(geo::Row(0,cats)),ui::kBody,skin::kTextDim,Align::left,480.f);
        for(int v=0;v<vis && top_+v<n;++v)
            DrawRow(b,geo::Row(v,cats),lines[static_cast<std::size_t>(top_+v)],top_+v==pos_.item);
        const float y0=geo::ListY(cats);
        ui::ScrollBar(b,skin::Rect{geo::kX1-4.f,y0,geo::kX1,y0+ui::kRow*static_cast<float>(vis)},top_,vis,n);
        if(ln)DrawDetail(b,t,*ln);
    }

private:
    wpage::WeaponsPage* page_=nullptr;
    const Words* words_=nullptr;
    bool preview_=true;
    Pos pos_{};
    int top_=0,specTop_=0,filter_=-1;
    ui::Pointer at_;
    ui::Viewport view_;

    int Slots() const noexcept { return page_ && pos_.sub>=0 ? page_->Rows(pos_.sub) : 0; }
    int Lines() const { return static_cast<int>(page_->Lines(pos_).size()); }
    int Categories() const { return static_cast<int>(page_->Categories(pos_).size()); }
    void Scroll(const Input& in,int n) noexcept {
        if(!in.wheel || !in.pointer)return;
        if(geo::kCompare.Contains(in.x,in.y)){
            const int total=static_cast<int>(page_->Compare(pos_).size());
            specTop_=detail::Clamp(specTop_-in.wheel,0,total>geo::kSpecsShown ? total-geo::kSpecsShown : 0);
        }else if(n>0 && ui::kList.Contains(in.x,in.y)){
            // the window moves at once, the row under the pointer picked (a cursor alone left the first notches on one screen)
            const int vis=geo::RowsShown(Categories()),most=n>vis ? n-vis : 0;
            top_=detail::Clamp(top_-in.wheel,0,most);
            const int v=RowUnder(in.x,in.y);
            pos_.item=most && v>=0 ? top_+v : detail::Clamp(pos_.item-in.wheel,top_,most ? top_+vis-1 : n-1);
            filter_=-1;
        }
    }
    void Follow() noexcept {
        const int n=Lines();
        if(n<=0){pos_.item=0;top_=0;return;}
        pos_.item=detail::Clamp(pos_.item,0,n-1);
        top_=ui::Scrolled(top_,pos_.item,geo::RowsShown(Categories()),n);
    }
    void SetSlot(int slot) noexcept {
        if(slot==pos_.row)return;
        pos_.row=slot;pos_.item=0;top_=specTop_=0;
        page_->Relocate(&pos_);
    }
    void StepCategory(int d) {
        const std::vector<int> cats=page_->Categories(pos_);
        int at=0;
        for(std::size_t i=0;i<cats.size();++i)if(cats[i]==page_->Category())at=static_cast<int>(i);
        page_->SetCategory(cats[static_cast<std::size_t>(detail::Wrap(at+d,static_cast<int>(cats.size())))]);
    }
    bool FilterOn(int i) const noexcept {
        if(i<3)return (page_->Sources()&wpage::kSourceBits[i])!=0;
        return i==3 ? !page_->ShowUnowned() : page_->FavouritesOnly();
    }
    void Flip(int i) noexcept {
        if(i<3)page_->FlipSource(i);
        else if(i==3)page_->SetShowUnowned(!page_->ShowUnowned());
        else page_->SetFavouritesOnly(!page_->FavouritesOnly());
    }
    int RowUnder(float x,float y) const {
        const int n=Lines(),cats=Categories();
        for(int v=0;v<geo::RowsShown(cats) && top_+v<n;++v)if(geo::Row(v,cats).Contains(x,y))return v;
        return -1;
    }
    bool Click(float x,float y) {
        if(view_.Click(x,y))return true;
        const int slots=Slots();
        for(int i=0;i<slots;++i)if(geo::Slot(i,slots).Contains(x,y)){SetSlot(i);return true;}
        if(!page_->Search().empty() && geo::kSearchClear.Contains(x,y)){page_->ClearSearch();return true;}
        if(geo::kSearch.Contains(x,y)){page_->StartTyping();filter_=-1;return true;}
        if(const int v=RowUnder(x,y);v>=0){pos_.item=top_+v;filter_=-1;page_->ActAt(pos_);return true;}
        if(geo::kEquip.Contains(x,y)){page_->ActAt(pos_);return true;}
        const std::vector<int> cats=page_->Categories(pos_);
        const int n=static_cast<int>(cats.size());
        for(int i=0;i<n && i<geo::kCategoriesShown;++i)
            if(geo::Category(i).Contains(x,y)){page_->SetCategory(cats[static_cast<std::size_t>(i)]);specTop_=0;return true;}
        for(int i=0;i<geo::kFilters;++i)if(geo::Filter(i,n).Contains(x,y)){Flip(i);specTop_=0;return true;}
        return false;
    }
    void SlotName(int slot,wchar_t* out) const noexcept { std::swprintf(out,kTextMost,page_->Words()->slotFormat,slot+1); }
    static bool Refused(const wlist::Line& ln) noexcept {
        return ln.kind!=wlist::LineKind::series && ln.verdict!=wlist::Verdict::ok && ln.verdict!=wlist::Verdict::same;
    }
    const wchar_t* Reason(const wlist::Line& ln) const noexcept {
        const wchar_t* r=page_->Words()->verdict[static_cast<int>(ln.verdict)];
        return r && r[0] ? r : L"!";
    }
    void DrawStage(Layer& b,const wpage::Texts& t,int slots,const wlist::Line* ln) const {
        const bool shown=Hole(nullptr);
        view_.Draw(b,shown,preview_ && slots>0 ? t.previewOther : L"");
        if(slots>0){
            const std::wstring name=ln && ln->kind!=wlist::LineKind::series ? page_->NameOf(*ln) : page_->EquippedName(pos_.sub,pos_.row);
            wchar_t slot[kTextMost]{};
            SlotName(pos_.row,slot);
            ui::StageTitle(b,view_.area,name.empty() ? t.empty : name.c_str(),slot);
        }
        if(shown)view_.DrawCameras(b,at_);
        for(int i=0;i<slots;++i){
            const skin::Rect r=geo::Slot(i,slots);
            const bool on=i==pos_.row;
            b.quads.Box(r,on ? 0x2CFFFFFFu : at_.Over(r) ? 0x1CFFFFFFu : 0x0EFFFFFFu);
            if(on)b.quads.Box(skin::Rect{r.x0,r.y1-3.f,r.x1,r.y1},ui::Accent());
            Line l;
            page_->RowLine(pos_.sub,i,&l);
            ui::Say(b,l.label,r.x0+14.f,r.y0+22.f,ui::kSmall,skin::kTextDim,Align::left,r.W()-28.f);
            ui::Say(b,l.value,r.x0+14.f,r.y0+50.f,ui::kBody,skin::kText,Align::left,r.W()-28.f);
        }
    }
    void DrawFilters(Layer& b,const wpage::Texts& t) const {
        const std::wstring& q=page_->Search();
        ui::Field(b,geo::kSearch,q.c_str(),EDF_TR(L"搜索武器"),page_->Typing(),at_.Over(geo::kSearch));
        if(!q.empty())ui::Say(b,L"\x00D7",ui::MidX(geo::kSearchClear),ui::MidY(geo::kSearchClear),ui::kHead,
                              at_.Over(geo::kSearchClear) ? skin::kText : skin::kTextDim,Align::centre);
        const std::vector<int> cats=page_->Categories(pos_);
        const int n=static_cast<int>(cats.size());
        for(int i=0;i<n && i<geo::kCategoriesShown;++i){
            const int c=cats[static_cast<std::size_t>(i)];
            wchar_t name[kTextMost]{};
            const wchar_t* known=c<0 ? t.all : wlist::CategoryShortName(c,t.lang);
            if(known)CopyText(name,kTextMost,known);
            else std::swprintf(name,kTextMost,L"#%d",c);
            ui::Chip(b,geo::Category(i),name,c==page_->Category(),at_.Over(geo::Category(i)));
        }
        for(int i=0;i<geo::kFilters;++i){   // switches: a dot lit when on, no fill (the categories are the choice)
            const skin::Rect r=geo::Filter(i,n);
            const bool on=FilterOn(i),hot=filter_==i || at_.Over(r);
            const wchar_t* label=i<3 ? wpage::kSourceNames[i] : i==3 ? words_->ownedOnly : words_->favourites;
            if(filter_==i)b.quads.Box(skin::Rect{r.x0,r.y1-3.f,r.x1,r.y1},skin::kCursor);
            b.quads.Box(skin::Rect{r.x0+4.f,ui::MidY(r)-5.f,r.x0+14.f,ui::MidY(r)+5.f},on ? ui::Accent() : 0x38FFFFFFu);
            ui::Say(b,label,r.x0+22.f,ui::MidY(r),ui::kSmall,on || hot ? skin::kText : skin::kTextDim,Align::left,r.W()-24.f);
        }
    }
    void DrawRow(Layer& b,const skin::Rect& r,const wlist::Line& ln,bool here) const {
        const wpage::Texts& t=*page_->Words();
        const bool series=ln.kind==wlist::LineKind::series;
        const int cap=page_->LevelCap(pos_.sub);
        const bool off=series ? ln.owned==0 || (cap>=0 && ln.levelMin>cap) : Refused(ln);
        ui::RowLook look;
        look.cursor=here && filter_<0;look.picked=here && filter_>=0;look.hover=at_.Over(r);
        ui::RowFill(b,r,look);
        const float cy=ui::MidY(r);
        float x=r.x0+ui::kPad+(ln.kind==wlist::LineKind::child ? 24.f : 0.f);
        if(series){
            if(ln.expanded)b.quads.Add(x,cy-3.f,x+12.f,cy-3.f,x+6.f,cy+5.f,x+6.f,cy+5.f,skin::kTextDim,skin::kTextDim,skin::kTextDim,skin::kTextDim);
            else ui::Arrow(b,x+6.f,cy,true,skin::kTextDim,6.f);
            x+=22.f;
        }
        if(ln.equippedHere){ui::Mark(b,x+6.f,cy);x+=20.f;}
        if(!series && ln.favourite){ui::Say(b,L"\x2605",x,cy,ui::kLabel,ui::kAmber);x+=24.f;}
        wchar_t value[kTextMost]{};
        if(series)std::swprintf(value,kTextMost,L"%d / %d",ln.owned,ln.shown);
        else std::swprintf(value,kTextMost,L"Lv %d",page_->LevelOf(ln));
        ui::Say(b,value,r.x1-14.f,cy,ui::kLabel,off ? ui::kOff : skin::kTextDim,Align::right,90.f);
        float x1=r.x1-110.f;
        if(ln.badge!=wlist::Badge::none){
            const bool fresh=ln.badge==wlist::Badge::fresh;
            ui::Badge(b,skin::Rect{x1-52.f,cy-12.f,x1,cy+12.f},fresh ? t.badgeNew : t.badgeUp,fresh ? ui::kGood : ui::kAmber);
            x1-=62.f;
        }
        ui::Say(b,page_->NameOf(ln).c_str(),x,cy,ui::kBody,off ? ui::kOff : skin::kText,Align::left,x1-x);
    }
    void DrawDetail(Layer& b,const wpage::Texts& t,const wlist::Line& ln) const {
        const skin::Rect& p=ui::kDetail;
        const bool series=ln.kind==wlist::LineKind::series;
        wchar_t text[kTextMost]{};
        ui::Say(b,page_->NameOf(ln).c_str(),p.x0,p.y0+18.f,ui::kHead,skin::kText,Align::left,p.W());
        if(series){
            if(ln.levelMin==ln.levelMax)_snwprintf_s(text,kTextMost,_TRUNCATE,L"%ls %d / %d    Lv %d",t.owned,ln.owned,ln.shown,ln.levelMin);
            else _snwprintf_s(text,kTextMost,_TRUNCATE,L"%ls %d / %d    Lv %d \x2013 %d",t.owned,ln.owned,ln.shown,ln.levelMin,ln.levelMax);
            ui::Say(b,text,p.x0,p.y0+50.f,ui::kLabel,skin::kTextDim,Align::left,p.W());
            ui::Divider(b,p.x0,p.x1,p.y0+72.f);
            const std::vector<wpage::WeaponsPage::Member> all=page_->MembersOf(pos_.sub,ln);
            for(int i=0;i<geo::kSpecsShown && i<static_cast<int>(all.size());++i){
                const wpage::WeaponsPage::Member& m=all[static_cast<std::size_t>(i)];
                std::swprintf(text,kTextMost,L"Lv %d",m.level);
                const std::uint32_t ink=m.owned ? skin::kText : ui::kOff;
                ui::Pair(b,ui::RowAt(skin::Rect{p.x0,0,p.x1-14.f,0},geo::kSpecY,i,geo::kSpecH),m.name.c_str(),text,ui::kLabel,ink,m.owned ? skin::kTextDim : ui::kOff);
            }
        }else{
            const std::wstring had=page_->EquippedName(pos_.sub,pos_.row);
            if(ln.verdict==wlist::Verdict::same)std::swprintf(text,kTextMost,L"Lv %d",ln.levelMin);   // against itself: nothing to say
            else _snwprintf_s(text,kTextMost,_TRUNCATE,words_->versus,had.empty() ? t.empty : had.c_str());
            ui::Say(b,text,p.x0,p.y0+50.f,ui::kLabel,skin::kTextDim,Align::left,p.W());
            ui::Divider(b,p.x0,p.x1,p.y0+72.f);
            DrawSpecs(b);
            if(Refused(ln))b.SayWrapped(Reason(ln),p.x0,geo::kEquip.y0-58.f,ui::kLabel,kStatusWarn,p.W(),24.f,2);
        }
        const bool same=!series && ln.verdict==wlist::Verdict::same;
        if(series)CopyText(text,kTextMost,ln.expanded ? t.collapse : t.expand);
        else if(same)CopyText(text,kTextMost,words_->equipped);
        else{
            wchar_t slot[kTextMost]{};
            SlotName(pos_.row,slot);
            _snwprintf_s(text,kTextMost,_TRUNCATE,words_->equipTo,slot);
        }
        ui::Button(b,geo::kEquip,text,ui::Kind::ghost,series || ln.verdict==wlist::Verdict::ok,at_.Over(geo::kEquip));
    }
    // Each value: the worn weapon's, then this one's (green better, red worse).
    void DrawSpecs(Layer& b) const {
        const skin::Rect& p=ui::kDetail;
        const std::vector<wlist::SpecDiff> diffs=page_->Compare(pos_);
        const int n=static_cast<int>(diffs.size());
        if(!n){ui::Say(b,words_->noSpec,p.x0,geo::kSpecY+20.f,ui::kLabel,skin::kTextDim,Align::left,p.W());return;}
        const int first=detail::Clamp(specTop_,0,n>geo::kSpecsShown ? n-geo::kSpecsShown : 0);
        for(int i=0;i<geo::kSpecsShown && first+i<n;++i){
            const wlist::SpecDiff& d=diffs[static_cast<std::size_t>(first+i)];
            const skin::Rect r=ui::RowAt(skin::Rect{p.x0,0,p.x1-14.f,0},geo::kSpecY,i,geo::kSpecH);
            const float cy=ui::MidY(r);
            wchar_t label[kTextMost]{},value[kTextMost]{};
            if(d.maxStar>0)_snwprintf_s(label,kTextMost,_TRUNCATE,L"%ls  \x2605%d/%d",d.label.c_str(),d.star,d.maxStar);
            else CopyText(label,kTextMost,d.label.c_str());
            const bool changed=d.equipped && d.candidate && *d.equipped!=*d.candidate;
            if(changed)_snwprintf_s(value,kTextMost,_TRUNCATE,L"%ls \x2192 %ls",d.equipped->c_str(),d.candidate->c_str());
            else CopyText(value,kTextMost,d.candidate ? d.candidate->c_str() : L"\x2014");
            const std::uint32_t ink=d.better>0 ? ui::kGood : d.better<0 ? ui::kBad : skin::kText;
            const int v=ui::Say(b,value,r.x1,cy,ui::kLabel,ink,Align::right,r.W()*0.66f);
            b.GiveWay(ui::Say(b,label,r.x0,cy,ui::kLabel,d.maxStar>0 && d.star>=d.maxStar ? ui::kAmber : skin::kTextDim,Align::left,r.W()),v,12.f);
        }
        ui::ScrollBar(b,skin::Rect{p.x1-4.f,geo::kSpecY,p.x1,geo::kSpecY+geo::kSpecH*static_cast<float>(geo::kSpecsShown)},first,geo::kSpecsShown,n);
    }
};

}  // namespace crew::armory::wview
