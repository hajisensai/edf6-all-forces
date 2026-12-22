#pragma once
// 整备 › 武器: left what to pick (search, categories, sources, the list), middle the player holding it over his slots,
// right what it is against the one worn and the equip button (docs/design-2026-12-22-armory-ui.md). The data and the
// rules are weapon_page_logic.h's WeaponsPage; this is the page's cursor, its layout and its picture.
#include "armory_nav.h"
#include "armory_viewport.h"
#include "weapon_page_logic.h"
#include <cstdio>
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
    const wchar_t* hints[4]{};                   // favourite, category, slot, search
};

namespace geo {
inline constexpr float kX0=ui::kList.x0,kX1=ui::kList.x1;
inline constexpr float kSearchH=44.f;
constexpr skin::Rect Search(bool text) noexcept { return skin::Rect{kX0,ui::kY0,text ? kX1-52.f : kX1,ui::kY0+kSearchH}; }
inline constexpr skin::Rect kSearchClear{kX1-44.f,ui::kY0,kX1,ui::kY0+kSearchH};
inline constexpr int kFilters=5;      // EDF6 / EDF5 / EDF4.1, owned only, favourites
inline constexpr int kCategoriesShown=8,kCategoryColumns=4;
inline constexpr float kChipH=ui::kHit,kChipGap=8.f,kCategoryY=ui::kY0+kSearchH+12.f;
constexpr int CategoryRows(int n) noexcept { return n>kCategoryColumns ? 2 : 1; }
inline skin::Rect Category(int i) noexcept {
    const float w=(kX1-kX0-kChipGap*static_cast<float>(kCategoryColumns-1))/static_cast<float>(kCategoryColumns);
    const float x=kX0+(w+kChipGap)*static_cast<float>(i%kCategoryColumns),y=kCategoryY+(kChipH+kChipGap)*static_cast<float>(i/kCategoryColumns);
    return skin::Rect{x,y,x+w,y+kChipH};
}
constexpr float FilterY(int categories) noexcept { return kCategoryY+(kChipH+kChipGap)*static_cast<float>(CategoryRows(categories)); }
constexpr skin::Rect Filter(int i,int categories) noexcept {
    constexpr float kSource=88.f,kOther=132.f;
    const float w=i<3 ? kSource : kOther,x=kX0+(i<3 ? (kSource+kChipGap)*static_cast<float>(i) : 3.f*(kSource+kChipGap)+(kOther+kChipGap)*static_cast<float>(i-3));
    return skin::Rect{x,FilterY(categories),x+w,FilterY(categories)+kChipH};
}
constexpr float ListY(int categories) noexcept { return FilterY(categories)+kChipH+14.f; }
constexpr int RowsShown(int categories) noexcept { return static_cast<int>((ui::kY1-ListY(categories))/ui::kRow); }
inline skin::Rect Row(int v,int categories) noexcept {
    return ui::RowAt(skin::Rect{kX0,0,kX1-10.f,0},ListY(categories),v);
}
// The slots under the 3D: 2..6 of them, in rows of at most three.
inline constexpr float kSlotH=76.f,kSlotGap=8.f;
constexpr int SlotColumns(int n) noexcept { return n==4 ? 2 : n<3 ? (n<1 ? 1 : n) : 3; }
constexpr int SlotRows(int n) noexcept { return n<1 ? 0 : (n+SlotColumns(n)-1)/SlotColumns(n); }
constexpr skin::Rect StageOf(int slots) noexcept {
    return skin::Rect{ui::kStage.x0,ui::kStage.y0,ui::kStage.x1,ui::kStage.y1-(kSlotH+kSlotGap)*static_cast<float>(SlotRows(slots))-(slots>0 ? 8.f : 0.f)};
}
inline skin::Rect Slot(int i,int n) noexcept {
    const int cols=SlotColumns(n);
    const float w=(ui::kStage.W()-kSlotGap*static_cast<float>(cols-1))/static_cast<float>(cols);
    const float x=ui::kStage.x0+(w+kSlotGap)*static_cast<float>(i%cols);
    const float y=StageOf(n).y1+16.f+(kSlotH+kSlotGap)*static_cast<float>(i/cols);
    return skin::Rect{x,y,x+w,y+kSlotH};
}
// Right: the name, what it is against, its values, why it cannot be worn, the button; each at one height always.
inline constexpr skin::Rect kEquip{ui::kDetail.x0,ui::kY1-56.f,ui::kDetail.x1,ui::kY1};
inline constexpr float kReasonY=kEquip.y0-58.f,kSpecY=ui::kY0+84.f,kSpecEnd=kReasonY-8.f;
// All the values at once: closer together the more there are.
constexpr float SpecH(int n) noexcept {
    const float h=(kSpecEnd-kSpecY)/static_cast<float>(n>0 ? n : 1);
    return h>40.f ? 40.f : h<26.f ? 26.f : h;
}
constexpr int SpecsShown(int n) noexcept { return static_cast<int>((kSpecEnd-kSpecY)/SpecH(n)+0.01f); }
}  // namespace geo

class WeaponView final : public nav::DrawerView {
public:
    enum Id : int { kSearchId=0,kClearId,kCategoryId=10,kFilterId=20,kCameraId=30,kSlotId=40,kEquipId=50,kRowId=1000 };
    enum Zone : unsigned char { kZoneList,kZoneFilter,kZoneCamera,kZoneSlot,kZoneDetail };

    void Attach(wpage::WeaponsPage* page,const Words* words,bool preview=true) noexcept { page_=page;words_=words;preview_=preview; }
    const Pos& At() const noexcept { return pos_; }
    int Top() const noexcept { return top_; }
    const ui::Viewport& View() const noexcept { return view_; }

    void Open(int row,int cls) noexcept override {
        pos_=Pos{cls,row,0,0};
        top_=specTop_=0;
        ToSlot(row);
        view_.Place(geo::StageOf(Slots()));
    }
    void Frame(const nav::DrawerKeys& k) noexcept override {
        if(k.cls>=0 && k.cls!=pos_.sub){pos_=Pos{k.cls,pos_.row,0,0};ToSlot(pos_.row);}
        const int slots=Slots();
        view_.Place(geo::StageOf(slots));
        view_.Look(*k.in,Hole(nullptr),0.f,k.free);
        if(slots<=0)return;
        pos_.row=detail::Clamp(pos_.row,0,slots-1);
        page_->Relocate(&pos_);
        if(!page_->Typing()){
            const int dslot=(k.press[kSubNext] ? 1 : 0)-(k.press[kSubPrev] ? 1 : 0),dcat=(k.press[kJumpNext] ? 1 : 0)-(k.press[kJumpPrev] ? 1 : 0);
            if(dslot)ToSlot(detail::Wrap(pos_.row+dslot,slots));
            if(dcat)StepCategory(dcat);
            if(k.press[kStore])page_->FavouriteAt(pos_);
            page_->Relocate(&pos_);
        }
        Follow();
    }
    void Spots(focus::Spots* out) const noexcept override {
        const int slots=Slots();
        if(slots<=0)return;
        const std::vector<wlist::Line> lines=page_->Lines(pos_);
        const bool text=!page_->Search().empty();
        out->Add(kSearchId,geo::Search(text),kZoneFilter);
        if(text)out->Add(kClearId,geo::kSearchClear,kZoneFilter);
        const int cats=Categories(),n=static_cast<int>(lines.size());
        for(int i=0;i<cats && i<geo::kCategoriesShown;++i)out->Add(kCategoryId+i,geo::Category(i),kZoneFilter);
        for(int i=0;i<geo::kFilters;++i)out->Add(kFilterId+i,geo::Filter(i,cats),kZoneFilter);
        for(int v=0;v<geo::RowsShown(cats) && top_+v<n;++v)out->Add(kRowId+top_+v,geo::Row(v,cats),kZoneList);
        if(Hole(nullptr))view_.AddCameras(out,kCameraId,kZoneCamera);
        for(int i=0;i<slots;++i)out->Add(kSlotId+i,geo::Slot(i,slots),kZoneSlot);
        if(pos_.item>=0 && pos_.item<n)out->Add(kEquipId,geo::kEquip,kZoneDetail,CanAct(lines[static_cast<std::size_t>(pos_.item)]));
    }
    int Home(int zone) const noexcept override {
        const bool rows=Slots()>0 && Lines()>0;
        switch(zone){
        case -1:return rows ? kRowId+pos_.item : kSearchId;
        case kZoneList:return rows ? kRowId+pos_.item : focus::kNone;
        case kZoneSlot:return kSlotId+pos_.row;
        default:return focus::kNone;
        }
    }
    void Use(int id,float,float) noexcept override {
        if(id>=kRowId){pos_.item=id-kRowId;page_->ActAt(pos_);}
        else if(id==kEquipId)page_->ActAt(pos_);
        else if(id>=kSlotId)ToSlot(id-kSlotId);
        else if(id>=kCameraId)view_.SetCamera(id-kCameraId);
        else if(id>=kFilterId)Flip(id-kFilterId);
        else if(id>=kCategoryId){
            const std::vector<int> cats=page_->Categories(pos_);
            if(const std::size_t i=static_cast<std::size_t>(id-kCategoryId);i<cats.size())page_->SetCategory(cats[i]);
        }
        else if(id==kClearId)page_->ClearSearch();
        else page_->StartTyping();
        page_->Relocate(&pos_);
        Follow();
    }
    int Arrow(int id,int dx,int dy) noexcept override {
        if(id<kRowId || dx>0)return focus::kNone;
        const int to=id-kRowId+dy,n=Lines();
        if(dx<0 || to>=n)return nav::kStay;
        if(to<0)return focus::kNone;   // up out of the list, to the filters
        pos_.item=to;
        Follow();
        return kRowId+to;
    }
    void Focused(int id,bool) noexcept override {
        if(id>=kRowId && id-kRowId!=pos_.item){pos_.item=id-kRowId;specTop_=0;Follow();}
    }
    int Back(int id) noexcept override {
        if(page_ && !page_->Search().empty()){page_->ClearSearch();page_->Relocate(&pos_);Follow();return id==kClearId ? kSearchId : nav::kStay;}
        return nav::kNoBack;
    }
    const wchar_t* BackWord(int) const noexcept override { return page_ && !page_->Search().empty() ? EDF_TR(L"清空搜索") : nullptr; }
    int TakeFocus() noexcept override { const int f=want_;want_=focus::kNone;return f; }
    void Wheel(float x,float y,int n) noexcept override {
        if(Slots()<=0)return;
        if(ui::kList.Contains(x,y) && y>=geo::ListY(Categories())){
            const int all=Lines(),vis=geo::RowsShown(Categories());
            top_=detail::Clamp(top_-n,0,all>vis ? all-vis : 0);
        }else if(ui::kDetail.Contains(x,y)){
            const int all=static_cast<int>(page_->Compare(pos_).size()),vis=geo::SpecsShown(all);
            specTop_=detail::Clamp(specTop_-n,0,all>vis ? all-vis : 0);
        }
    }
    int SearchBox() const noexcept override { return Slots()>0 ? kSearchId : focus::kNone; }
    bool Typing() const noexcept override { return page_ && page_->Typing(); }
    void Type(const wchar_t* chars,int n,bool erase) noexcept override {
        if(n>0)page_->Type(chars,n);
        if(erase)page_->Key(pos_,kBackspace);
        page_->Relocate(&pos_);
        specTop_=0;
        Follow();
    }
    void EndTyping(bool) noexcept override { page_->Key(pos_,kConfirm); }   // the words stay; Esc again clears them (Back)
    bool Takes(int key) const noexcept override { return key==kStore; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override { return page_ && page_->TakeNote(out,cap); }
    bool Hole(skin::Rect* out) const noexcept override {
        if(!preview_ || !page_ || !page_->CanPreview(pos_))return false;
        if(out)*out=view_.area;
        return true;
    }
    const wchar_t* Verb(int id) const noexcept override {
        if(Typing())return EDF_TR(L"完成");
        if(id>=kRowId || id==kEquipId){
            const std::vector<wlist::Line> lines=page_->Lines(pos_);
            if(pos_.item<0 || pos_.item>=static_cast<int>(lines.size()))return nullptr;
            const wlist::Line& ln=lines[static_cast<std::size_t>(pos_.item)];
            if(!CanAct(ln))return nullptr;
            return ln.kind!=wlist::LineKind::series ? EDF_TR(L"装备") : ln.expanded ? page_->Words()->collapse : page_->Words()->expand;
        }
        if(id==kCameraId+view_.CameraIndex() || (id==kSlotId+pos_.row && Lines()<=0))return nullptr;
        if(id>=kCategoryId && id<kFilterId){
            const std::vector<int> cats=page_->Categories(pos_);
            const std::size_t i=static_cast<std::size_t>(id-kCategoryId);
            if(i<cats.size() && cats[i]==page_->Category())return nullptr;
        }
        if(id>=kFilterId && id<kCameraId)return EDF_TR(L"开关");
        return id==kClearId ? EDF_TR(L"清空搜索") : id==kSearchId ? EDF_TR(L"输入") : EDF_TR(L"选择");
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        if(!page_ || !words_ || Slots()<=0)return 0;
        const wchar_t* const* h=words_->hints;
        const uichrome::Key keys[4]={Caps(OnWeapon() ? h[0] : nullptr,L"X",nullptr,L"R",nullptr),Caps(h[1],nullptr,nullptr,L"PgUp",L"PgDn"),
                                     Caps(h[2],L"LT",L"RT",L"Z",L"C"),Caps(h[3],nullptr,nullptr,L"/",nullptr)};
        int n=0;
        for(const uichrome::Key& k:keys)if(n<most && k.label && k.label[0])out[n++]=k;
        return n;
    }
    void Build(Layer* base,const focus::Focus& f) const noexcept override {
        Layer& b=*base;
        const wpage::Texts& t=*page_->Words();
        const int slots=Slots();
        const std::vector<wlist::Line> lines=slots>0 ? page_->Lines(pos_) : std::vector<wlist::Line>{};
        const wlist::Line* ln=pos_.item>=0 && pos_.item<static_cast<int>(lines.size()) ? &lines[static_cast<std::size_t>(pos_.item)] : nullptr;
        DrawStage(b,t,slots,ln,f);
        if(slots<=0){
            ui::Say(b,page_->Loaded() ? t.noWeapons : t.notReady,geo::kX0,ui::kY0+20.f,ui::kBody,skin::kTextDim,Align::left,geo::kX1-geo::kX0);
            return;
        }
        DrawFilters(b,t,f);
        const int cats=Categories(),vis=geo::RowsShown(cats),n=static_cast<int>(lines.size());
        if(lines.empty())ui::Say(b,t.noWeapons,geo::kX0+ui::kPad,ui::MidY(geo::Row(0,cats)),ui::kBody,skin::kTextDim,Align::left,480.f);
        for(int v=0;v<vis && top_+v<n;++v)
            DrawRow(b,geo::Row(v,cats),lines[static_cast<std::size_t>(top_+v)],f.Of(kRowId+top_+v),top_+v==pos_.item);
        const float y0=geo::ListY(cats);
        ui::ScrollBar(b,skin::Rect{geo::kX1-4.f,y0,geo::kX1,y0+ui::kRow*static_cast<float>(vis)},top_,vis,n);
        if(ln)DrawDetail(b,t,*ln,f);
    }

private:
    wpage::WeaponsPage* page_=nullptr;
    const Words* words_=nullptr;
    bool preview_=true;
    Pos pos_{};
    int top_=0,specTop_=0,want_=focus::kNone;
    ui::Viewport view_;

    int Slots() const noexcept { return page_ && pos_.sub>=0 ? page_->Rows(pos_.sub) : 0; }
    int Lines() const { return static_cast<int>(page_->Lines(pos_).size()); }
    int Categories() const { return static_cast<int>(page_->Categories(pos_).size()); }
    void Follow() noexcept {
        const int n=Lines();
        if(n<=0){pos_.item=0;top_=0;return;}
        pos_.item=detail::Clamp(pos_.item,0,n-1);
        top_=ui::Scrolled(top_,pos_.item,geo::RowsShown(Categories()),n);
    }
    // Slot `slot`, on the weapon worn in it.
    void ToSlot(int slot) noexcept {
        top_=specTop_=0;
        if(Slots()<=0)return;
        pos_.row=detail::Clamp(slot,0,Slots()-1);
        pos_.item=0;
        page_->Relocate(&pos_);
        const int at=wlist::FindRowLine(page_->Lines(pos_),page_->Equipped(pos_.sub,pos_.row));
        if(at>=0)pos_.item=at;
        page_->Relocate(&pos_);
        Follow();
        if(Lines()>0)want_=kRowId+pos_.item;
    }
    // A search shows every series open: nothing to fold.
    bool CanAct(const wlist::Line& ln) const noexcept {
        return ln.kind==wlist::LineKind::series ? page_->Search().empty() : ln.verdict==wlist::Verdict::ok;
    }
    bool OnWeapon() const {
        const std::vector<wlist::Line> lines=page_->Lines(pos_);
        return pos_.item>=0 && pos_.item<static_cast<int>(lines.size()) && lines[static_cast<std::size_t>(pos_.item)].kind!=wlist::LineKind::series;
    }
    void StepCategory(int d) {
        const std::vector<int> cats=page_->Categories(pos_);
        int at=0;
        for(std::size_t i=0;i<cats.size();++i)if(cats[i]==page_->Category())at=static_cast<int>(i);
        page_->SetCategory(cats[static_cast<std::size_t>(detail::Wrap(at+d,static_cast<int>(cats.size())))]);
        specTop_=0;
    }
    bool FilterOn(int i) const noexcept {
        if(i<3)return (page_->Sources()&wpage::kSourceBits[i])!=0;
        return i==3 ? !page_->ShowUnowned() : page_->FavouritesOnly();
    }
    void Flip(int i) noexcept {
        if(i<3)page_->FlipSource(i);
        else if(i==3)page_->SetShowUnowned(!page_->ShowUnowned());
        else page_->SetFavouritesOnly(!page_->FavouritesOnly());
        specTop_=0;
    }
    void SlotName(int slot,wchar_t* out) const noexcept { std::swprintf(out,kTextMost,page_->Words()->slotFormat,slot+1); }
    static bool Refused(const wlist::Line& ln) noexcept {
        return ln.kind!=wlist::LineKind::series && ln.verdict!=wlist::Verdict::ok && ln.verdict!=wlist::Verdict::same;
    }
    const wchar_t* Reason(const wlist::Line& ln) const noexcept {
        const wchar_t* r=page_->Words()->verdict[static_cast<int>(ln.verdict)];
        return r && r[0] ? r : L"!";
    }
    void DrawStage(Layer& b,const wpage::Texts& t,int slots,const wlist::Line* ln,const focus::Focus& f) const {
        const bool shown=Hole(nullptr);
        view_.Draw(b,shown,preview_ && slots>0 ? t.previewOther : L"");
        if(slots<=0)return;
        const std::wstring name=ln && ln->kind!=wlist::LineKind::series ? page_->NameOf(*ln) : page_->EquippedName(pos_.sub,pos_.row);
        wchar_t slot[kTextMost]{};
        SlotName(pos_.row,slot);
        view_.Title(b,name.empty() ? t.empty : name.c_str(),slot);
        if(shown)view_.DrawCameras(b,f,kCameraId);
        for(int i=0;i<slots;++i){
            const skin::Rect r=geo::Slot(i,slots);
            const bool on=i==pos_.row;
            b.quads.Box(r,on ? 0x2CFFFFFFu : 0x12FFFFFFu);
            ui::Frame(b,r,0x34FFFFFFu);
            if(on)b.quads.Box(skin::Rect{r.x0,r.y1-4.f,r.x1,r.y1},ui::Accent());
            Line l;
            page_->RowLine(pos_.sub,i,&l);
            ui::Say(b,l.label,r.x0+14.f,r.y0+22.f,ui::kSmall,skin::kTextDim,Align::left,r.W()-28.f);
            ui::Say(b,l.value,r.x0+14.f,r.y0+50.f,ui::kBody,skin::kText,Align::left,r.W()-28.f);
            ui::Hot(b,r,f.Of(kSlotId+i));
        }
    }
    void DrawFilters(Layer& b,const wpage::Texts& t,const focus::Focus& f) const {
        const std::wstring& q=page_->Search();
        ui::Field(b,geo::Search(!q.empty()),q.c_str(),EDF_TR(L"搜索武器"),page_->Typing(),f.Of(kSearchId));
        if(!q.empty())ui::Button(b,geo::kSearchClear,L"\x00D7",ui::Kind::ghost,f.Of(kClearId),true,ui::kHead);
        const std::vector<int> cats=page_->Categories(pos_);
        const int n=static_cast<int>(cats.size());
        for(int i=0;i<n && i<geo::kCategoriesShown;++i){
            const int c=cats[static_cast<std::size_t>(i)];
            wchar_t name[kTextMost]{};
            const wchar_t* known=c<0 ? t.all : wlist::CategoryShortName(c,t.lang);
            if(known)CopyText(name,kTextMost,known);
            else std::swprintf(name,kTextMost,L"#%d",c);
            ui::Chip(b,geo::Category(i),name,c==page_->Category(),f.Of(kCategoryId+i));
        }
        for(int i=0;i<geo::kFilters;++i)
            ui::Toggle(b,geo::Filter(i,n),i<3 ? wpage::kSourceNames[i] : i==3 ? words_->ownedOnly : words_->favourites,FilterOn(i),f.Of(kFilterId+i));
    }
    void DrawRow(Layer& b,const skin::Rect& r,const wlist::Line& ln,focus::Look look,bool here) const {
        const wpage::Texts& t=*page_->Words();
        const bool series=ln.kind==wlist::LineKind::series;
        const int cap=page_->LevelCap(pos_.sub);
        const bool off=series ? ln.owned==0 || (cap>=0 && ln.levelMin>cap) : Refused(ln);
        const std::uint32_t dim=off && !look.focus ? ui::kOff : skin::kTextDim;
        ui::RowFill(b,r,look,here);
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
        ui::Say(b,value,r.x1-14.f,cy,ui::kLabel,dim,Align::right,90.f);
        float x1=r.x1-110.f;
        if(ln.badge!=wlist::Badge::none){
            const bool fresh=ln.badge==wlist::Badge::fresh;
            ui::Badge(b,skin::Rect{x1-52.f,cy-12.f,x1,cy+12.f},fresh ? t.badgeNew : t.badgeUp,fresh ? ui::kGood : ui::kAmber);
            x1-=62.f;
        }
        ui::Say(b,page_->NameOf(ln).c_str(),x,cy,ui::kBody,off ? dim : skin::kText,Align::left,x1-x);
    }
    void DrawDetail(Layer& b,const wpage::Texts& t,const wlist::Line& ln,const focus::Focus& f) const {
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
            const int n=static_cast<int>(all.size());
            for(int i=0;i<geo::SpecsShown(n) && i<n;++i){
                const wpage::WeaponsPage::Member& m=all[static_cast<std::size_t>(i)];
                std::swprintf(text,kTextMost,L"Lv %d",m.level);
                const std::uint32_t ink=m.owned ? skin::kText : ui::kOff;
                ui::Pair(b,ui::RowAt(skin::Rect{p.x0,0,p.x1,0},geo::kSpecY,i,geo::SpecH(n)),m.name.c_str(),text,ui::kLabel,ink,m.owned ? skin::kTextDim : ui::kOff);
            }
        }else{
            const std::wstring had=page_->EquippedName(pos_.sub,pos_.row);
            if(ln.verdict==wlist::Verdict::same)std::swprintf(text,kTextMost,L"Lv %d",ln.levelMin);   // against itself: nothing to say
            else _snwprintf_s(text,kTextMost,_TRUNCATE,words_->versus,had.empty() ? t.empty : had.c_str());
            ui::Say(b,text,p.x0,p.y0+50.f,ui::kLabel,skin::kTextDim,Align::left,p.W());
            ui::Divider(b,p.x0,p.x1,p.y0+72.f);
            DrawSpecs(b);
            if(Refused(ln))b.SayWrapped(Reason(ln),p.x0,geo::kReasonY,ui::kLabel,kStatusWarn,p.W(),24.f,2);
        }
        const bool same=!series && ln.verdict==wlist::Verdict::same;
        if(series)CopyText(text,kTextMost,ln.expanded ? t.collapse : t.expand);
        else if(same)CopyText(text,kTextMost,words_->equipped);
        else{
            wchar_t slot[kTextMost]{};
            SlotName(pos_.row,slot);
            _snwprintf_s(text,kTextMost,_TRUNCATE,words_->equipTo,slot);
        }
        ui::Button(b,geo::kEquip,text,series ? ui::Kind::ghost : ui::Kind::primary,f.Of(kEquipId),CanAct(ln),ui::kBody);
    }
    // Each value: the worn weapon's, then this one's (green better, red worse).
    void DrawSpecs(Layer& b) const {
        const skin::Rect& p=ui::kDetail;
        const std::vector<wlist::SpecDiff> diffs=page_->Compare(pos_);
        const int n=static_cast<int>(diffs.size());
        if(!n){ui::Say(b,words_->noSpec,p.x0,geo::kSpecY+20.f,ui::kLabel,skin::kTextDim,Align::left,p.W());return;}
        const int vis=geo::SpecsShown(n);
        const float h=geo::SpecH(n);
        const int first=detail::Clamp(specTop_,0,n>vis ? n-vis : 0);
        for(int i=0;i<vis && first+i<n;++i){
            const wlist::SpecDiff& d=diffs[static_cast<std::size_t>(first+i)];
            const skin::Rect r=ui::RowAt(skin::Rect{p.x0,0,n>vis ? p.x1-14.f : p.x1,0},geo::kSpecY,i,h);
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
        ui::ScrollBar(b,skin::Rect{p.x1-4.f,geo::kSpecY,p.x1,geo::kSpecY+h*static_cast<float>(vis)},first,vis,n);
    }
};

}  // namespace crew::armory::wview
