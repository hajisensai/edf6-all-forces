#pragma once
// 装备工作区 — 武器子页（统一顶栏 y=0..80 下方：兵种/子模式次栏 + 左侧可旋转3D与全槽位网格 + 右侧武器列表与可滚动对比面板）。
// 数据与规则全在 weapon_page_logic.h 的 WeaponsPage，这里只是视图的光标、3D相机与画面。
#include "armory_nav.h"
#include "preview_camera.h"
#include "weapon_page_logic.h"
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>
#include "hudtext.h"
#include "i18n.h"

namespace crew::armory::wview {
namespace nav=crew::armory::nav;
namespace rp=crew::roompreview;

struct Words {
    const wchar_t* title=L"Weapons";
    const wchar_t* subtitle=L"%ls · %ls";        // 兵种名、槽名（Texts::slotFormat）
    const wchar_t* source=L"Source";
    const wchar_t* ownedOnly=L"Owned only";
    const wchar_t* favourites=L"Favourites";
    const wchar_t* versus=L"vs current: %ls";    // 当前装备的名字
    const wchar_t* equipTo=L"Equip to %ls";      // 槽名
    const wchar_t* equipped=L"Equipped";
    const wchar_t* noSpec=L"";                   // 属性读不到
    const wchar_t* hints[6]{};                   // 装备 / 展开、收藏、类别、槽位、搜索、关闭
    const wchar_t* filterHint=L"";               // 在开关行时（替换第一条）
};

namespace geo {
// Sub-bar under unified shell top bar (y = 84..128): 6 class chips + [武器装备] / [外观与配色] toggle
inline constexpr skin::Rect kSubBar{48,84,1872,128};
inline constexpr skin::Rect kModeWeapons{1524,86,1692,126};
inline constexpr skin::Rect kModeLook{1700,86,1872,126};
inline skin::Rect ClassBtn(int i,int n) noexcept {
    const int k=n>0 ? n : 1;
    const float total=1420.f, gap=8.f, w=(total-gap*static_cast<float>(k-1))/static_cast<float>(k);
    const float x=48.f+static_cast<float>(i)*(w+gap);
    return skin::Rect{x,86,x+w,126};
}

// Left column: rotatable 3D preview (top) + all 2..6 weapon slot cards (bottom)
inline constexpr skin::Rect kPreviewPanel{48,136,668,636};
inline constexpr skin::Rect kPreviewHole{56,174,660,588};
inline skin::Rect CamBtn(int k) noexcept {
    const float w=84.f, gap=6.f, x1=kPreviewPanel.x1-10.f-static_cast<float>(rp::kCameraPresetCount-1-k)*(w+gap);
    return skin::Rect{x1-w,594,x1,628};
}
inline constexpr skin::Rect kSlotPanel{48,646,668,996};
inline skin::Rect Slot(int i) noexcept {
    const int col=i%2, row=i/2;
    const float w=290.f, h=98.f, gx=12.f, gy=10.f;
    const float x=62.f+static_cast<float>(col)*(w+gx);
    const float y=664.f+static_cast<float>(row)*(h+gy);
    return skin::Rect{x,y,x+w,y+h};
}

// Right column: categories + search + filters + list + scrollable compare panel
inline constexpr skin::Rect kDrawer{692,136,1872,996};
inline constexpr skin::Rect kSearch{1510,148,1814,188};
inline constexpr skin::Rect kSearchClear{1818,148,1856,188};
inline constexpr skin::Rect kCompare{1372,244,1858,984};
inline constexpr skin::Rect kEquip{1392,916,1838,970};
inline constexpr float kListX0=710,kListX1=1356,kListY0=244,kRowPitch=60,kRowH=54;
inline constexpr int kRowsShown=12;
inline constexpr int kCompareRowsShown=11;
inline constexpr int kFilters=5;   // EDF6 / EDF5 / EDF4.1、只看持有、收藏
inline constexpr int kCategoriesShown=8;
inline skin::Rect Row(int v) noexcept {
    const float y=kListY0+kRowPitch*static_cast<float>(v);
    return skin::Rect{kListX0,y,kListX1,y+kRowH};
}
inline skin::Rect Category(int i) noexcept {
    const float x=710+96*static_cast<float>(i);
    return skin::Rect{x,148,x+90,188};
}
inline skin::Rect Filter(int i) noexcept {
    if(i<3){const float x=788+94*static_cast<float>(i);return skin::Rect{x,198,x+86,234};}
    return i==3 ? skin::Rect{1080,198,1228,234} : skin::Rect{1238,198,1368,234};
}
}  // namespace geo

class WeaponView final : public nav::DrawerView {
public:
    void Attach(wpage::WeaponsPage* page,const Words* words,bool preview=true) noexcept {
        page_=page;words_=words;preview_=preview;
    }
    const Pos& At() const noexcept { return pos_; }
    int Top() const noexcept { return top_; }
    int FilterFocus() const noexcept { return filter_; }
    rp::ViewCamera Camera() const noexcept {
        return camPreset_==0 ? rp::CameraOf(freeLook_) : rp::kCameraPresets[camPreset_];
    }

    void Open(int row,int cls) noexcept override {
        pos_=Pos{cls,row,0,0};
        top_=0;compareTop_=0;filter_=-1;hoverKnown_=false;
        reqSwitch_=-1;reqClass_=-1;dragging_=false;
        if(Slots()>0){
            pos_.row=detail::Clamp(row,0,Slots()-1);
            page_->Relocate(&pos_);
            const int at=wlist::FindRowLine(page_->Lines(pos_),page_->Equipped(pos_.sub,pos_.row));
            if(at>=0)pos_.item=at;
            page_->Relocate(&pos_);
            Follow();
        }
    }
    void Search(const wchar_t* chars,int n) noexcept override {
        if(Slots()<=0)return;
        page_->StartTyping();
        if(n>0)page_->Type(chars,n);
        page_->Relocate(&pos_);
        filter_=-1;compareTop_=0;
        Follow();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        const Input& in=*k.in;
        const bool* press=k.press;
        if(k.cls>=0 && k.cls!=pos_.sub){pos_=Pos{k.cls,pos_.row,0,0};top_=0;compareTop_=0;}
        const int slots=Slots();
        if(slots<=0){
            if(in.pointer && press[kMouseLeft])return ClickSubBar(in.x,in.y);
            return false;
        }
        pos_.row=detail::Clamp(pos_.row,0,slots-1);
        page_->Relocate(&pos_);
        if(page_->Typing()){
            if(in.ntyped>0)page_->Type(in.typed,in.ntyped<8 ? in.ntyped : 8);
            const bool cancel=press[kCancel];
            for(const int key:{kConfirm,kCancel,kBackspace})
                if(press[key])page_->Key(pos_,key);
            if(in.pointer && press[kMouseLeft]){
                if(geo::kSearchClear.Contains(in.x,in.y)){page_->ClearSearch();}
                else if(!geo::kSearch.Contains(in.x,in.y)){
                    page_->Key(pos_,kConfirm);
                    Click(in.x,in.y);
                }
            }
            page_->Relocate(&pos_);
            Scroll(in,Lines());
            Follow();
            return cancel || press[kMouseRight];
        }
        bool took=false;
        // Rotatable 3D preview (drag inside hole, right stick, wheel over hole)
        if(preview_){
            if(in.lookX!=0.f || in.lookY!=0.f){
                const float dt=in.dt>0.f && in.dt<0.1f ? in.dt : 1.f/60.f;
                camPreset_=0;
                rp::Turn(&freeLook_,in.lookX*rp::kLookStickRad*dt,in.lookY*rp::kLookStickRad*dt,0.f);
            }
            if(in.pointer && press[kMouseLeft] && geo::kPreviewHole.Contains(in.x,in.y)){
                dragging_=true;dragX_=in.x;dragY_=in.y;
            }
            if(!in.held[kMouseLeft] || !in.pointer)dragging_=false;
            if(dragging_ && (in.x!=dragX_ || in.y!=dragY_)){
                camPreset_=0;
                rp::Turn(&freeLook_,(in.x-dragX_)*rp::kLookRadPerUnit,(in.y-dragY_)*rp::kLookRadPerUnit,0.f);
                dragX_=in.x;dragY_=in.y;
            }
            if(in.wheel && in.pointer && geo::kPreviewHole.Contains(in.x,in.y)){
                camPreset_=0;
                rp::Zoom(&freeLook_,in.wheel,0.f);
            }
        }
        // 槽位 (LT / RT / Z / C)
        const int dslot=(press[kSubNext] ? 1 : 0)-(press[kSubPrev] ? 1 : 0);
        if(dslot)SetSlot(detail::Wrap(pos_.row+dslot,slots));
        // 类别（A / D / ← / →，以及非统一顶栏时的 Q / E）
        const bool keyA=press[kAltPrev] && !(in.stickKeys&KeyBit(kAltPrev));
        const bool keyD=press[kAltNext] && !(in.stickKeys&KeyBit(kAltNext));
        const bool left=press[kLeft], right=press[kRight];
        int dcat=(press[kTabNext] || keyD ? 1 : 0)-(press[kTabPrev] || keyA ? 1 : 0);
        if(filter_<0)dcat+=(right ? 1 : 0)-(left ? 1 : 0);
        else filter_=detail::Clamp(filter_+(right ? 1 : 0)-(left ? 1 : 0),0,geo::kFilters-1);
        if(dcat){StepCategory(dcat>0 ? 1 : -1);compareTop_=0;}
        // A preview owns the right stick. Physical PgUp / PgDn still jump through the list.
        const bool jumpPrev=press[kJumpPrev] && !(preview_ && (in.stickKeys&KeyBit(kJumpPrev)));
        const bool jumpNext=press[kJumpNext] && !(preview_ && (in.stickKeys&KeyBit(kJumpNext)));
        if(jumpPrev || jumpNext){page_->Key(pos_,jumpNext ? kJumpNext : kJumpPrev);filter_=-1;compareTop_=0;}
        if(press[kSearch] || press[kSlash]){page_->StartTyping();filter_=-1;}
        if(press[kStore] && filter_<0)page_->FavouriteAt(pos_);
        // 上下
        const int prevItem=pos_.item;
        const int dy=(press[kDown] || press[kKeyS] ? 1 : 0)-(press[kUp] || press[kKeyW] ? 1 : 0);
        const int n=Lines();
        if(dy<0 && filter_<0 && pos_.item<=0)filter_=0;
        else if(dy>0 && filter_>=0)filter_=-1;
        else if(dy && filter_<0 && n>0)pos_.item=detail::Clamp(pos_.item+dy,0,n-1);
        Scroll(in,n);
        // 指针：悬停选行，点击做事
        if(in.pointer){
            const bool moved=!hoverKnown_ || in.x!=hoverX_ || in.y!=hoverY_;
            hoverKnown_=true;hoverX_=in.x;hoverY_=in.y;
            const int v=RowAt(in.x,in.y);
            if(v>=0 && moved && !in.wheel && !dragging_){pos_.item=top_+v;filter_=-1;}
            if(press[kMouseLeft] && !dragging_)took=Click(in.x,in.y)||took;
        }
        if(pos_.item!=prevItem)compareTop_=0;
        if(press[kConfirm]){
            if(filter_>=0)Flip(filter_);
            else page_->ActAt(pos_);
        }
        if(press[kCancel] && filter_>=0){filter_=-1;took=true;}
        page_->Relocate(&pos_);
        Follow();
        return took;
    }
    bool Typing() const noexcept override { return page_ && page_->Typing(); }
    bool Takes(int key) const noexcept override { return key==kStore; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override { return page_ && page_->TakeNote(out,cap); }
    int TakeSwitch() noexcept override { const int r=reqSwitch_;reqSwitch_=-1;return r; }
    int TakeClass() noexcept override { const int r=reqClass_;reqClass_=-1;return r; }
    bool Hole(skin::Rect* out) const noexcept override {
        if(!preview_ || !page_ || !page_->CanPreview(pos_))return false;
        *out=geo::kPreviewHole;
        return true;
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        int n=0;
        if(!page_ || !words_)return 0;
        if(page_->Typing()){
            if(most>0)out[n++]=Caps(page_->Words()->typingHint,nullptr,nullptr,nullptr,nullptr);
            return n;
        }
        const wchar_t* const* h=words_->hints;
        const uichrome::Key keys[6]={Caps(filter_>=0 ? words_->filterHint : h[0],L"A",nullptr,L"Enter",nullptr),
                                     Caps(h[1],L"X",nullptr,L"R",nullptr),Caps(h[2],nullptr,nullptr,L"\x2190\x2192",nullptr),
                                     Caps(h[3],L"LT",L"RT",L"Z",L"C"),Caps(h[4],nullptr,nullptr,L"/",L"Tab"),
                                     Caps(h[5],L"B",nullptr,L"Esc",nullptr,true)};
        for(const uichrome::Key& k:keys)if(n<most && k.label && k.label[0])out[n++]=k;
        return n;
    }
    void Build(Layer* base) const noexcept override {
        Layer& b=*base;
        const wpage::Texts& t=*page_->Words();
        auto hovered=[&](const skin::Rect& r) noexcept { return hoverKnown_ && r.Contains(hoverX_,hoverY_); };
        // Sub-bar: 6 Class buttons + [武器装备] / [外观与配色] toggle
        const int classes=page_->Subs();
        for(int i=0;i<classes && i<wpage::kClasses;++i){
            const skin::Rect r=geo::ClassBtn(i,classes);
            const bool cur=i==pos_.sub;
            skin::Pill(&b.quads,r,cur,cur,hovered(r));
            b.Say(page_->SubName(i),(r.x0+r.x1)*0.5f,r.y0+9,19,skin::TextOn(cur),Align::centre,cur,r.W()-10);
        }
        skin::Pill(&b.quads,geo::kModeWeapons,true,true,hovered(geo::kModeWeapons));
        b.Say(EDF_TR(L"武器装备"),(geo::kModeWeapons.x0+geo::kModeWeapons.x1)*0.5f,geo::kModeWeapons.y0+9,19,
              skin::TextOn(true),Align::centre,true,geo::kModeWeapons.W()-10);
        skin::Pill(&b.quads,geo::kModeLook,false,false,hovered(geo::kModeLook));
        b.Say(EDF_TR(L"外观与配色"),(geo::kModeLook.x0+geo::kModeLook.x1)*0.5f,geo::kModeLook.y0+9,19,
              skin::TextOn(false),Align::centre,false,geo::kModeLook.W()-10);

        // Left: rotatable 3D preview panel
        skin::Rect hole{};
        const bool shown=Hole(&hole);
        if(shown){
            skin::PanelAround(&b.quads,geo::kPreviewPanel,hole);
            b.hole=hole;
            b.holeQuads=b.quads.n;
        }else{
            skin::PanelSolid(&b.quads,geo::kPreviewPanel);
            if(preview_)b.Say(t.previewOther,(geo::kPreviewPanel.x0+geo::kPreviewPanel.x1)*0.5f,
                  (geo::kPreviewPanel.y0+geo::kPreviewPanel.y1)*0.5f-14,22,skin::kTextDim,Align::centre,false,
                  geo::kPreviewPanel.W()-40);
        }
        {
            wchar_t slotName[kTextMost]{}, head[kTextMost]{};
            SlotName(pos_.row,slotName);
            std::swprintf(head,kTextMost,words_->subtitle,pos_.sub>=0 && pos_.sub<wpage::kClasses ? t.cls[pos_.sub] : L"",
                          slotName);
            b.Say(head,geo::kPreviewPanel.x0+38,geo::kPreviewPanel.y0+10,20,skin::kText,Align::left,true,
                  geo::kPreviewPanel.W()-56);
        }
        if(shown){
            static constexpr hudtext::Tx kCamNames[rp::kCameraPresetCount]={hudtext::Tx::spCamFree,hudtext::Tx::spCamFront,
                hudtext::Tx::spCamSide,hudtext::Tx::spCamTop,hudtext::Tx::spCamClose};
            for(int c=0;c<rp::kCameraPresetCount;++c){
                const skin::Rect r=geo::CamBtn(c);
                const bool on=c==camPreset_;
                skin::Pill(&b.quads,r,on,on,hovered(r));
                b.Say(hudtext::Tr(kCamNames[c]),(r.x0+r.x1)*0.5f,r.y0+7,16,skin::TextOn(on),Align::centre,on,r.W()-8);
            }
        }

        // Left bottom: all 2..6 weapon slot cards visible simultaneously
        skin::PanelSolid(&b.quads,geo::kSlotPanel);
        const int slots=Slots();
        for(int i=0;i<slots && i<6;++i){
            const skin::Rect r=geo::Slot(i);
            const bool at=i==pos_.row;
            skin::Cell(&b.quads,r);
            if(at)skin::RowHighlight(&b.quads,r);
            else if(hovered(r))skin::RowHighlight(&b.quads,r,true);
            Line sl;
            page_->RowLine(pos_.sub,i,&sl);
            b.Say(sl.label,r.x0+16,r.y0+10,16,at ? skin::kCursor : skin::kTextDim,Align::left,at,r.W()-28);
            b.Say(sl.value,r.x0+16,r.y0+40,21,skin::kText,Align::left,true,r.W()-28);
        }

        // Right drawer panel
        skin::PanelSolid(&b.quads,geo::kDrawer);
        if(slots<=0){
            b.Say(page_->Loaded() ? t.noWeapons : t.notReady,720,170,24,skin::kTextDim,Align::left,false,1100);
            return;
        }
        // Categories + Search Box + Clear '×'
        const std::vector<int> cats=page_->Categories(pos_);
        for(int i=0;i<static_cast<int>(cats.size()) && i<geo::kCategoriesShown;++i){
            const skin::Rect r=geo::Category(i);
            const int c=cats[static_cast<std::size_t>(i)];
            const bool at=c==page_->Category();
            skin::Pill(&b.quads,r,at,at,hovered(r));
            wchar_t name[kTextMost]{};
            const wchar_t* known=c<0 ? t.all : wlist::CategoryShortName(c,t.lang);
            if(known)CopyText(name,kTextMost,known);
            else std::swprintf(name,kTextMost,L"#%d",c);
            b.Say(name,(r.x0+r.x1)*0.5f,r.y0+9,17,skin::TextOn(at),Align::centre,at,r.W()-8);
        }
        skin::Pill(&b.quads,geo::kSearch,page_->Typing() ? uiskin::State::focus : uiskin::State::normal,page_->Typing(),hovered(geo::kSearch));
        {
            const std::wstring& q=page_->Search();
            wchar_t shownQ[kTextMost]{};
            const bool empty=q.empty() && !page_->Typing();
            CopyText(shownQ,kTextMost,empty ? EDF_TR(L"/ 搜索武器...") : (q+(page_->Typing() ? L"_" : L"")).c_str());
            b.Say(shownQ,geo::kSearch.x0+12,geo::kSearch.y0+8,19,empty ? skin::kTextDim : skin::kText,Align::left,false,
                  geo::kSearch.W()-24);
            if(!q.empty()){
                skin::Pill(&b.quads,geo::kSearchClear,uiskin::State::normal,false,hovered(geo::kSearchClear));
                b.Say(L"\x00D7",(geo::kSearchClear.x0+geo::kSearchClear.x1)*0.5f,geo::kSearchClear.y0+6,22,
                      skin::kText,Align::centre,true);
            }
        }
        // Filters: Source / Owned / Favourites
        b.Say(words_->source,710,204,18,skin::kTextDim,Align::left,false,72);
        for(int i=0;i<geo::kFilters;++i){
            const skin::Rect r=geo::Filter(i);
            const bool on=FilterOn(i);
            skin::Pill(&b.quads,r,on,filter_==i,hovered(r));
            wchar_t fav[kTextMost]{};
            std::swprintf(fav,kTextMost,L"\x2605 %ls",words_->favourites);
            const wchar_t* label=i<3 ? wpage::kSourceNames[i] : i==3 ? words_->ownedOnly : fav;
            b.Say(label,(r.x0+r.x1)*0.5f,r.y0+7,17,skin::TextOn(on),Align::centre,on,r.W()-10);
        }
        // Weapon List
        const std::vector<wlist::Line> lines=page_->Lines(pos_);
        if(lines.empty())
            b.Say(t.noWeapons,geo::kListX0+20,geo::kListY0+16,22,skin::kTextDim,Align::left,false,
                  geo::kListX1-geo::kListX0-40);
        for(int v=0;v<geo::kRowsShown && top_+v<static_cast<int>(lines.size());++v)
            DrawRow(b,geo::Row(v),lines[static_cast<std::size_t>(top_+v)],top_+v==pos_.item && filter_<0);
        if(top_>0)b.Say(L"\x25B2",(geo::kListX0+geo::kListX1)*0.5f,geo::kListY0-18,16,skin::kTextDim,Align::centre);
        if(top_+geo::kRowsShown<static_cast<int>(lines.size()))
            b.Say(L"\x25BC",(geo::kListX0+geo::kListX1)*0.5f,geo::Row(geo::kRowsShown).y0-4,16,skin::kTextDim,Align::centre);
        // Scrollable Compare Panel with Star Progress
        DrawCompare(b,lines);
    }

private:
    wpage::WeaponsPage* page_=nullptr;
    const Words* words_=nullptr;
    bool preview_=true;
    Pos pos_{};
    int top_=0, compareTop_=0, filter_=-1;
    bool hoverKnown_=false;
    float hoverX_=0,hoverY_=0;
    int reqSwitch_=-1, reqClass_=-1;
    int camPreset_=0;
    rp::FreeLook freeLook_{};
    bool dragging_=false;
    float dragX_=0, dragY_=0;

    int Slots() const noexcept { return page_ && pos_.sub>=0 ? page_->Rows(pos_.sub) : 0; }
    int Lines() const { return static_cast<int>(page_->Lines(pos_).size()); }
    void Scroll(const Input& in,int n) noexcept {
        if(!in.wheel || !in.pointer)return;
        if(geo::kCompare.Contains(in.x,in.y)){
            const int total=static_cast<int>(page_->Compare(pos_).size());
            const int maxTop=total>geo::kCompareRowsShown ? total-geo::kCompareRowsShown : 0;
            compareTop_=detail::Clamp(compareTop_-in.wheel,0,maxTop);
        }else if(n>0 && geo::kDrawer.Contains(in.x,in.y)){
            // Scroll the visible window immediately. Merely moving the cursor left the first
            // eleven notches on one screen, and a hover could move it back each frame.
            const int maxTop=n>geo::kRowsShown ? n-geo::kRowsShown : 0;
            top_=detail::Clamp(top_-in.wheel,0,maxTop);
            const int v=RowAt(in.x,in.y);
            const int last=maxTop ? top_+geo::kRowsShown-1 : n-1;
            pos_.item=maxTop && v>=0 ? top_+v : detail::Clamp(pos_.item-in.wheel,top_,last);
            filter_=-1;
        }
    }
    void Follow() noexcept {
        const int n=Lines();
        if(n<=0){pos_.item=0;top_=0;return;}
        pos_.item=detail::Clamp(pos_.item,0,n-1);
        if(pos_.item<top_)top_=pos_.item;
        if(pos_.item>=top_+geo::kRowsShown)top_=pos_.item-geo::kRowsShown+1;
        top_=detail::Clamp(top_,0,n>geo::kRowsShown ? n-geo::kRowsShown : 0);
    }
    void SetSlot(int slot) noexcept {
        if(slot==pos_.row)return;
        pos_.row=slot;pos_.item=0;top_=0;compareTop_=0;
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
    int RowAt(float x,float y) const {
        const int n=Lines();
        for(int v=0;v<geo::kRowsShown && top_+v<n;++v)if(geo::Row(v).Contains(x,y))return v;
        return -1;
    }
    bool ClickSubBar(float x,float y) noexcept {
        const int classes=page_->Subs();
        for(int i=0;i<classes && i<wpage::kClasses;++i)
            if(geo::ClassBtn(i,classes).Contains(x,y)){reqClass_=i;return true;}
        if(geo::kModeLook.Contains(x,y)){reqSwitch_=nav::kLook;return true;}
        if(geo::kModeWeapons.Contains(x,y))return true;
        return false;
    }
    bool Click(float x,float y) {
        if(ClickSubBar(x,y))return true;
        if(preview_){
            for(int c=0;c<rp::kCameraPresetCount;++c)
                if(geo::CamBtn(c).Contains(x,y)){camPreset_=c;return true;}
        }
        for(int i=0;i<Slots() && i<6;++i)
            if(geo::Slot(i).Contains(x,y)){SetSlot(i);return true;}
        if(!page_->Search().empty() && geo::kSearchClear.Contains(x,y)){page_->ClearSearch();return true;}
        if(geo::kSearch.Contains(x,y)){page_->StartTyping();filter_=-1;return true;}
        if(const int v=RowAt(x,y);v>=0){pos_.item=top_+v;filter_=-1;page_->ActAt(pos_);return true;}
        if(geo::kEquip.Contains(x,y)){page_->ActAt(pos_);return true;}
        const std::vector<int> cats=page_->Categories(pos_);
        for(int i=0;i<static_cast<int>(cats.size()) && i<geo::kCategoriesShown;++i)
            if(geo::Category(i).Contains(x,y)){page_->SetCategory(cats[static_cast<std::size_t>(i)]);compareTop_=0;return true;}
        for(int i=0;i<geo::kFilters;++i)
            if(geo::Filter(i).Contains(x,y)){filter_=i;Flip(i);compareTop_=0;return true;}
        return geo::kDrawer.Contains(x,y) || geo::kSlotPanel.Contains(x,y) || geo::kPreviewPanel.Contains(x,y);
    }
    void SlotName(int slot,wchar_t* out) const noexcept {
        std::swprintf(out,kTextMost,page_->Words()->slotFormat,slot+1);
    }
    bool Refused(const wlist::Line& ln) const noexcept {
        return ln.kind!=wlist::LineKind::series && ln.verdict!=wlist::Verdict::ok && ln.verdict!=wlist::Verdict::same;
    }
    const wchar_t* Reason(const wlist::Line& ln) const noexcept {
        const wchar_t* r=page_->Words()->verdict[static_cast<int>(ln.verdict)];
        return r && r[0] ? r : L"!";
    }
    void Badge(Layer& b,float x,float y,wlist::Badge badge) const noexcept {
        if(badge==wlist::Badge::none)return;
        const wpage::Texts& t=*page_->Words();
        const bool fresh=badge==wlist::Badge::fresh;
        b.quads.Box(skin::Rect{x,y,x+58,y+26},fresh ? 0xFF6CC070u : 0xFFF0C010u);
        b.Say(fresh ? t.badgeNew : t.badgeUp,x+29,y+3,16,skin::kTextDark,Align::centre,true,54);
    }
    void DrawRow(Layer& b,const skin::Rect& r,const wlist::Line& ln,bool focused) const {
        const wpage::Texts& t=*page_->Words();
        skin::Cell(&b.quads,r);
        const bool series=ln.kind==wlist::LineKind::series;
        const int cap=page_->LevelCap(pos_.sub);
        const bool dim=series ? ln.owned==0 || (cap>=0 && ln.levelMin>cap) : Refused(ln);
        const std::uint32_t col=dim ? skin::kTextDim : skin::kText;
        std::wstring name;
        if(series)name=ln.expanded ? L"\x25BE " : L"\x25B8 ";
        if(ln.equippedHere)name+=L"\x25C6 ";
        if(!series && ln.favourite)name+=L"\x2605 ";
        name+=page_->NameOf(ln);
        wchar_t label[kTextMost]{}, value[kTextMost]{};
        CopyText(label,kTextMost,name.c_str());
        const float indent=ln.kind==wlist::LineKind::child ? 28.f : 0.f;
        if(series){
            if(ln.levelMin==ln.levelMax)
                std::swprintf(value,kTextMost,L"%ls %d/%d  Lv%d",t.owned,ln.owned,ln.shown,ln.levelMin);
            else
                std::swprintf(value,kTextMost,L"%ls %d/%d  Lv%d\x2013%d",t.owned,ln.owned,ln.shown,ln.levelMin,ln.levelMax);
        }else if(Refused(ln)){
            CopyText(value,kTextMost,Reason(ln));
        }else{
            std::swprintf(value,kTextMost,L"Lv%d",page_->LevelOf(ln));
        }
        b.Say(label,r.x0+16+indent,r.y0+13,22,col,Align::left,series || ln.equippedHere,r.W()-290-indent);
        b.Say(value,r.x1-14,r.y0+15,18,Refused(ln) ? kStatusWarn : skin::kTextDim,Align::right,false,200);
        Badge(b,r.x1-278,r.y0+13,ln.badge);
        if(focused)skin::RowHighlight(&b.quads,r);
        else if(hoverKnown_ && r.Contains(hoverX_,hoverY_))skin::RowHighlight(&b.quads,r,true);
    }
    void DrawCompare(Layer& b,const std::vector<wlist::Line>& lines) const {
        const wpage::Texts& t=*page_->Words();
        const skin::Rect& p=geo::kCompare;
        skin::PanelSolid(&b.quads,p);
        const wlist::Line* ln=pos_.item>=0 && pos_.item<static_cast<int>(lines.size())
            ? &lines[static_cast<std::size_t>(pos_.item)] : nullptr;
        if(!ln)return;
        const float x=p.x0+20, w=p.W()-40;
        wchar_t text[kTextMost]{};
        if(ln->kind==wlist::LineKind::series){
            CopyText(text,kTextMost,page_->NameOf(*ln).c_str());
            b.Say(text,x,p.y0+16,26,skin::kText,Align::left,true,w);
            std::swprintf(text,kTextMost,L"%ls %d/%d",t.owned,ln->owned,ln->shown);
            b.Say(text,x,p.y0+56,20,skin::kTextDim,Align::left,false,w);
        }else{
            const int lv=page_->LevelOf(*ln);
            _snwprintf_s(text,kTextMost,_TRUNCATE,L"%ls  Lv.%d",page_->NameOf(*ln).c_str(),lv);
            b.Say(text,x,p.y0+16,24,skin::kText,Align::left,true,w);
            const std::wstring had=page_->EquippedName(pos_.sub,pos_.row);
            std::swprintf(text,kTextMost,words_->versus,had.empty() ? t.empty : had.c_str());
            b.Say(text,x,p.y0+52,18,skin::kTextDim,Align::left,false,w);
            const std::vector<wlist::SpecDiff> diffs=page_->Compare(pos_);
            if(diffs.empty())b.Say(words_->noSpec,x,p.y0+94,20,skin::kTextDim,Align::left,false,w);
            const int total=static_cast<int>(diffs.size());
            const int start=detail::Clamp(compareTop_,0,total>geo::kCompareRowsShown ? total-geo::kCompareRowsShown : 0);
            if(start>0)b.Say(L"\x25B2",(p.x0+p.x1)*0.5f,p.y0+78,14,skin::kTextDim,Align::centre);
            float y=p.y0+96;
            for(int i=start;i<total && i<start+geo::kCompareRowsShown;++i){
                const wlist::SpecDiff& d=diffs[static_cast<std::size_t>(i)];
                wchar_t label[kTextMost]{};
                if(d.maxStar>0){
                    if(d.star>=d.maxStar)_snwprintf_s(label,kTextMost,_TRUNCATE,L"%ls [MAX\x2605]",d.label.c_str());
                    else _snwprintf_s(label,kTextMost,_TRUNCATE,L"%ls [\x2605%d/%d]",d.label.c_str(),d.star,d.maxStar);
                }else{
                    CopyText(label,kTextMost,d.label.c_str());
                }
                std::wstring v=d.equipped ? *d.equipped : L"\x2014";
                v+=L" \x2192 ";
                v+=d.candidate ? *d.candidate : L"\x2014";
                const wchar_t* mark=!(d.equipped && d.candidate) ? L"" : d.better>0 ? L" \x25B2" : d.better<0 ? L" \x25BC" :
                                    *d.equipped==*d.candidate ? L" ＝" : L"";
                v+=mark;
                const std::uint32_t col=d.better>0 ? 0xFF6CC070u : d.better<0 ? kStatusWarn : skin::kText;
                const std::uint32_t lblCol=(d.maxStar>0 && d.star>=d.maxStar) ? 0xFFF5C842u : skin::kTextDim;
                const int at=b.Say(label,x,y,18,lblCol,Align::left,false,w);
                CopyText(text,kTextMost,v.c_str());
                const int vat=b.Say(text,p.x1-20,y,18,col,Align::right,d.better!=0,w);
                (b.Yield)(at,vat,12);
                y+=44;
            }
            if(start+geo::kCompareRowsShown<total)
                b.Say(EDF_TR(L"▼ 滚轮查看更多属性"),(p.x0+p.x1)*0.5f,geo::kEquip.y0-58,15,
                      skin::kTextDim,Align::centre);
            if(Refused(*ln))b.SayWrapped(Reason(*ln),x,geo::kEquip.y0-42,18,kStatusWarn,w,20,2,true);
        }
        wchar_t slotName[kTextMost]{};
        SlotName(pos_.row,slotName);
        const bool series=ln->kind==wlist::LineKind::series;
        const bool same=!series && ln->verdict==wlist::Verdict::same;
        const bool can=series || ln->verdict==wlist::Verdict::ok;
        skin::Pill(&b.quads,geo::kEquip,can ? uiskin::State::focus : uiskin::State::disable,can,can && hoverKnown_ && geo::kEquip.Contains(hoverX_,hoverY_));
        if(series)CopyText(text,kTextMost,ln->expanded ? t.collapse : t.expand);
        else if(same)CopyText(text,kTextMost,words_->equipped);
        else std::swprintf(text,kTextMost,words_->equipTo,slotName);
        b.Say(text,(geo::kEquip.x0+geo::kEquip.x1)*0.5f,geo::kEquip.y0+13,22,can ? skin::kText : skin::kTextDim,
              Align::centre,true,geo::kEquip.W()-24);
    }
};

// The hub's weapon cards: the class's slots.
class WeaponCards final : public nav::Cards {
public:
    explicit WeaponCards(const wpage::WeaponsPage* page=nullptr) noexcept : page_(page) {}
    void Attach(const wpage::WeaponsPage* page) noexcept { page_=page; }
    int Count(int cls) const noexcept override { return page_ && cls>=0 ? page_->Rows(cls) : 0; }
    void CardLine(int cls,int row,Line* out) const noexcept override { if(page_)page_->RowLine(cls,row,out); }
private:
    const wpage::WeaponsPage* page_=nullptr;
};

}  // namespace crew::armory::wview
