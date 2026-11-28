#pragma once
// 整备的「换武器」抽屉（设计稿 Weapons.dc.html）：左边 3D（光标停在哪把，模型就拿哪把），右边抽屉——标题与槽位、搜索框、
// 类别芯片、来源 / 只看持有 / 收藏开关、系列折叠的列表（新 / 提升标记，装不了的行直接写原因）、对比面板与装备按钮。
// 数据与规则全在 weapon_page_logic.h 的 WeaponsPage（列表、筛选、装备、收藏、对比、3D 试拿），这里只是抽屉的光标与画面。
//
// 键位（抽屉外壳 armory_nav.h 管预设、Ctrl+Z、出击、关闭）：
//   ↑↓ / W S / 滚轮   列表；在第一行再按 ↑ 到开关行（← → 选，A 切），↓ 回列表
//   A / Enter / 点击   系列行展开 / 折叠，武器行装备（装不了：提示栏写原因）
//   X / R              收藏（武器行）
//   LB RB / Q E / ← →  类别
//   LT RT / Z C        槽位
//   Tab / 直接打字     搜索；Enter 保留，Esc 清空
//   B / Esc            开关行回列表，否则关抽屉
#include "armory_nav.h"
#include "weapon_page_logic.h"
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

namespace crew::armory::wview {
namespace nav=crew::armory::nav;

struct Words {
    const wchar_t* title=L"Weapons";
    const wchar_t* subtitle=L"%ls · %ls";        // 兵种名、槽名（Texts::slotFormat）
    const wchar_t* preview=L"";                  // 3D 面板的说明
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
inline constexpr skin::Rect kPreviewPanel{48,128,668,948};
inline constexpr skin::Rect kPreviewHole{56,170,660,900};
inline constexpr skin::Rect kDrawer{720,0,1920,1016};
inline constexpr skin::Rect kHeading{720,0,1920,108};   // the drawer's title area (DrawHeading, no bar)
inline constexpr skin::Rect kSearch{1520,28,1880,72};
inline constexpr skin::Rect kCompare{1428,216,1880,996};
inline constexpr skin::Rect kEquip{1452,920,1856,976};
inline constexpr float kListX0=760,kListX1=1400,kListY0=216,kRowPitch=62,kRowH=56;
inline constexpr int kRowsShown=12;
inline constexpr int kFilters=5;   // EDF6 / EDF5 / EDF4.1、只看持有、收藏
inline constexpr int kCategoriesShown=9;
inline skin::Rect Row(int v) noexcept {
    const float y=kListY0+kRowPitch*static_cast<float>(v);
    return skin::Rect{kListX0,y,kListX1,y+kRowH};
}
inline skin::Rect Category(int i) noexcept {
    const float x=760+118*static_cast<float>(i);
    return skin::Rect{x,108,x+110,148};
}
inline skin::Rect Filter(int i) noexcept {
    if(i<3){const float x=860+104*static_cast<float>(i);return skin::Rect{x,160,x+96,200};}
    return i==3 ? skin::Rect{1192,160,1352,200} : skin::Rect{1364,160,1504,200};
}
inline skin::Rect Slot(int i) noexcept {
    const float x=1180+52*static_cast<float>(i);
    return skin::Rect{x,64,x+44,100};
}
}  // namespace geo

class WeaponView final : public nav::DrawerView {
public:
    void Attach(wpage::WeaponsPage* page,const Words* words,bool preview=true) noexcept {
        page_=page;words_=words;preview_=preview;
    }
    // 3D 预览与 Tick 用的位置（sub 兵种、row 槽、item 列表行）。
    const Pos& At() const noexcept { return pos_; }
    int Top() const noexcept { return top_; }
    int FilterFocus() const noexcept { return filter_; }

    void Open(int row,int cls) noexcept override {
        pos_=Pos{cls,row,0,0};
        top_=0;filter_=-1;hoverKnown_=false;
        if(Slots()>0){
            pos_.row=detail::Clamp(row,0,Slots()-1);
            page_->Relocate(&pos_,1);
            const int at=wlist::FindRowLine(page_->Lines(pos_),page_->Equipped(pos_.sub,pos_.row));
            if(at>=0)pos_.item=at;   // 再打开同一槽：也落在装着的那把上
            page_->Relocate(&pos_,1);
            Follow();
        }
    }
    void Search(const wchar_t* chars,int n) noexcept override {
        if(Slots()<=0)return;
        page_->StartTyping();
        if(n>0)page_->Type(chars,n);
        page_->Relocate(&pos_,1);
        filter_=-1;
        Follow();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        const Input& in=*k.in;
        const bool* press=k.press;
        if(k.cls>=0 && k.cls!=pos_.sub){pos_=Pos{k.cls,pos_.row,0,0};top_=0;}
        const int slots=Slots();
        if(slots<=0)return false;
        pos_.row=detail::Clamp(pos_.row,0,slots-1);
        page_->Relocate(&pos_,1);
        if(page_->Typing()){
            if(in.ntyped>0)page_->Type(in.typed,in.ntyped<8 ? in.ntyped : 8);
            const bool cancel=press[kCancel];
            for(const int key:{kConfirm,kCancel,kBackspace})
                if(press[key])page_->Key(pos_,1,key,in);
            page_->Relocate(&pos_,1);
            Follow();
            return cancel || press[kMouseRight];
        }
        bool took=false;
        // 槽位
        const int dslot=(press[kSubNext] ? 1 : 0)-(press[kSubPrev] ? 1 : 0);
        if(dslot)SetSlot(detail::Wrap(pos_.row+dslot,slots));
        // 类别（A / D 来自左摇杆的不算：摇杆是上下）
        const bool keyA=press[kAltPrev] && !(in.stickKeys&KeyBit(kAltPrev));
        const bool keyD=press[kAltNext] && !(in.stickKeys&KeyBit(kAltNext));
        const bool left=press[kLeft], right=press[kRight];
        int dcat=(press[kTabNext] || keyD ? 1 : 0)-(press[kTabPrev] || keyA ? 1 : 0);
        if(filter_<0)dcat+=(right ? 1 : 0)-(left ? 1 : 0);
        else filter_=detail::Clamp(filter_+(right ? 1 : 0)-(left ? 1 : 0),0,geo::kFilters-1);
        if(dcat)StepCategory(dcat>0 ? 1 : -1);
        if(press[kJumpPrev] || press[kJumpNext]){page_->Key(pos_,1,press[kJumpNext] ? kJumpNext : kJumpPrev,in);filter_=-1;}
        if(press[kSearch]){page_->StartTyping();filter_=-1;}
        if(press[kStore] && filter_<0)page_->FavouriteAt(pos_);
        // 上下
        const int dy=(press[kDown] || press[kKeyS] ? 1 : 0)-(press[kUp] || press[kKeyW] ? 1 : 0);
        const int n=Lines();
        if(dy<0 && filter_<0 && pos_.item<=0)filter_=0;
        else if(dy>0 && filter_>=0)filter_=-1;
        else if(dy && filter_<0 && n>0)pos_.item=detail::Clamp(pos_.item+dy,0,n-1);
        if(in.wheel && n>0 && in.pointer && geo::kDrawer.Contains(in.x,in.y)){
            pos_.item=detail::Clamp(pos_.item-in.wheel,0,n-1);
            filter_=-1;
        }
        // 指针：悬停选行，点击做事
        if(in.pointer){
            const bool moved=!hoverKnown_ || in.x!=hoverX_ || in.y!=hoverY_;
            hoverKnown_=true;hoverX_=in.x;hoverY_=in.y;
            const int v=RowAt(in.x,in.y);
            if(v>=0 && moved){pos_.item=top_+v;filter_=-1;}
            if(press[kMouseLeft])took=Click(in.x,in.y)||took;
        }
        if(press[kConfirm]){
            if(filter_>=0)Flip(filter_);
            else page_->ActAt(pos_);
        }
        if(press[kCancel] && filter_>=0){filter_=-1;took=true;}
        page_->Relocate(&pos_,1);
        Follow();
        return took;
    }
    bool Typing() const noexcept override { return page_ && page_->Typing(); }
    bool Takes(int key) const noexcept override { return key==kStore; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override { return page_ && page_->TakeNote(out,cap); }
    bool Hole(skin::Rect* out) const noexcept override {
        if(!preview_ || !page_ || !page_->CanPreview(pos_))return false;   // 只在玩家当前兵种（模型就是玩家自己）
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
                                     Caps(h[1],L"X",nullptr,L"R",nullptr),Caps(h[2],L"LB",L"RB",L"Q",L"E"),
                                     Caps(h[3],L"LT",L"RT",L"Z",L"C"),Caps(h[4],nullptr,nullptr,L"Tab",nullptr),
                                     Caps(h[5],L"B",nullptr,L"Esc",nullptr,true)};
        for(const uichrome::Key& k:keys)if(n<most && k.label && k.label[0])out[n++]=k;
        return n;
    }
    void Build(Layer* base) const noexcept override {
        Layer& b=*base;
        const wpage::Texts& t=*page_->Words();
        const skin::Rect screen{0,0,skin::kWidth,skin::kHeight};
        skin::Rect hole{};
        if(Hole(&hole)){
            skin::DiamondsAround(&b.quads,screen,hole);
            skin::PanelAround(&b.quads,geo::kPreviewPanel,hole);
            b.hole=hole;
            b.holeQuads=b.quads.n;
        }else{
            skin::Diamonds(&b.quads,screen);
            skin::Panel(&b.quads,geo::kPreviewPanel);
            if(preview_)b.Say(t.previewOther,(geo::kPreviewPanel.x0+geo::kPreviewPanel.x1)/2,
                  (geo::kPreviewPanel.y0+geo::kPreviewPanel.y1)/2-14,24,skin::kTextDim,Align::centre,false,
                  geo::kPreviewPanel.W()-40);
        }
        b.Say(words_->preview,geo::kPreviewPanel.x0+16,geo::kPreviewPanel.y0+10,20,skin::kTextDim,Align::left,false,
              geo::kPreviewPanel.W()-32);
        skin::Panel(&b.quads,geo::kDrawer);
        // 标题（armory_nav.h DrawHeading：侧抽屉的标题区）、兵种 · 槽、槽芯片、搜索框
        const int slots=Slots();
        if(slots<=0){
            nav::DrawHeading(b,geo::kHeading,nav::Heading{words_->title,nullptr,nullptr,400},false);
            b.Say(page_->Loaded() ? t.noWeapons : t.notReady,760,120,24,skin::kTextDim,Align::left,false,1100);
            return;
        }
        wchar_t slotName[kTextMost]{}, line[kTextMost]{};
        SlotName(pos_.row,slotName);
        std::swprintf(line,kTextMost,words_->subtitle,pos_.sub>=0 && pos_.sub<wpage::kClasses ? t.cls[pos_.sub] : L"",
                      slotName);
        nav::DrawHeading(b,geo::kHeading,nav::Heading{words_->title,line,nullptr,400},false);
        for(int i=0;i<slots && i<6;++i){
            const skin::Rect r=geo::Slot(i);
            const bool at=i==pos_.row;
            skin::Chip(&b.quads,r,at,false);
            wchar_t d[4]{static_cast<wchar_t>(L'1'+i),0};
            b.Say(d,(r.x0+r.x1)/2,r.y0+6,22,skin::TextOn(at),Align::centre,at);
        }
        skin::Cell(&b.quads,geo::kSearch);
        if(page_->Typing())skin::Cursor(&b.quads,geo::kSearch);
        {
            const std::wstring& q=page_->Search();
            wchar_t shown[kTextMost]{};
            const bool empty=q.empty() && !page_->Typing();
            CopyText(shown,kTextMost,empty ? t.search : (q+(page_->Typing() ? L"_" : L"")).c_str());
            b.Say(shown,geo::kSearch.x0+16,geo::kSearch.y0+10,22,empty ? skin::kTextDim : skin::kText,Align::left,false,
                  geo::kSearch.W()-32);
        }
        // 类别
        const std::vector<int> cats=page_->Categories(pos_);
        for(int i=0;i<static_cast<int>(cats.size()) && i<geo::kCategoriesShown;++i){
            const skin::Rect r=geo::Category(i);
            const int c=cats[static_cast<std::size_t>(i)];
            const bool at=c==page_->Category();
            skin::Tab(&b.quads,r,at);
            wchar_t name[kTextMost]{};
            const wchar_t* known=c<0 ? t.all : wlist::CategoryShortName(c,t.lang);
            if(known)CopyText(name,kTextMost,known);
            else std::swprintf(name,kTextMost,L"#%d",c);
            b.Say(name,(r.x0+r.x1)/2,r.y0+10,20,skin::TextOn(at),Align::centre,at,r.W()-8);
        }
        // 来源、只看持有、收藏
        b.Say(words_->source,760,168,20,skin::kTextDim,Align::left,false,90);
        for(int i=0;i<geo::kFilters;++i){
            const skin::Rect r=geo::Filter(i);
            const bool on=FilterOn(i);
            skin::Chip(&b.quads,r,on,filter_==i);
            wchar_t fav[kTextMost]{};
            std::swprintf(fav,kTextMost,L"\x2605 %ls",words_->favourites);
            const wchar_t* label=i<3 ? wpage::kSourceNames[i] : i==3 ? words_->ownedOnly : fav;
            b.Say(label,(r.x0+r.x1)/2,r.y0+9,20,skin::TextOn(on),Align::centre,on,r.W()-8);
            if(filter_==i)skin::Cursor(&b.quads,r);
        }
        // 列表
        const std::vector<wlist::Line> lines=page_->Lines(pos_);
        if(lines.empty())
            b.Say(t.noWeapons,geo::kListX0+20,geo::kListY0+16,24,skin::kTextDim,Align::left,false,
                  geo::kListX1-geo::kListX0-40);
        for(int v=0;v<geo::kRowsShown && top_+v<static_cast<int>(lines.size());++v)
            DrawRow(b,geo::Row(v),lines[static_cast<std::size_t>(top_+v)],top_+v==pos_.item && filter_<0);
        if(top_>0)b.Say(L"\x25B2",(geo::kListX0+geo::kListX1)/2,geo::kListY0-22,18,skin::kTextDim,Align::centre);
        if(top_+geo::kRowsShown<static_cast<int>(lines.size()))
            b.Say(L"\x25BC",(geo::kListX0+geo::kListX1)/2,geo::Row(geo::kRowsShown).y0-4,18,skin::kTextDim,Align::centre);
        // 对比面板
        DrawCompare(b,lines);
    }

private:
    wpage::WeaponsPage* page_=nullptr;
    const Words* words_=nullptr;
    bool preview_=true;   // the 3D preview on (off: the panel says why the model is not shown)
    Pos pos_{};
    int top_=0, filter_=-1;
    bool hoverKnown_=false;
    float hoverX_=0,hoverY_=0;

    int Slots() const noexcept { return page_ && pos_.sub>=0 ? page_->Rows(pos_.sub) : 0; }
    int Lines() const { return static_cast<int>(page_->Lines(pos_).size()); }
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
        pos_.row=slot;pos_.item=0;top_=0;
        page_->Relocate(&pos_,1);   // 换了槽：光标到这一槽的装备上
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
    bool Click(float x,float y) {
        if(const int v=RowAt(x,y);v>=0){pos_.item=top_+v;filter_=-1;page_->ActAt(pos_);return true;}
        if(geo::kEquip.Contains(x,y)){page_->ActAt(pos_);return true;}
        if(geo::kSearch.Contains(x,y)){page_->StartTyping();filter_=-1;return true;}
        const std::vector<int> cats=page_->Categories(pos_);
        for(int i=0;i<static_cast<int>(cats.size()) && i<geo::kCategoriesShown;++i)
            if(geo::Category(i).Contains(x,y)){page_->SetCategory(cats[static_cast<std::size_t>(i)]);return true;}
        for(int i=0;i<geo::kFilters;++i)
            if(geo::Filter(i).Contains(x,y)){filter_=i;Flip(i);return true;}
        for(int i=0;i<Slots() && i<6;++i)
            if(geo::Slot(i).Contains(x,y)){SetSlot(i);return true;}
        return geo::kDrawer.Contains(x,y);   // 抽屉里的空处：不算右键外的「关闭」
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
        b.quads.Box(skin::Rect{x,y,x+64,y+28},fresh ? 0xFF6CC070u : 0xFFF0C010u);
        b.Say(fresh ? t.badgeNew : t.badgeUp,x+32,y+3,18,skin::kTextDark,Align::centre,true,60);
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
        const float indent=ln.kind==wlist::LineKind::child ? 32.f : 0.f;
        if(series){
            if(ln.levelMin==ln.levelMax)
                std::swprintf(value,kTextMost,L"%ls %d/%d  Lv%d",t.owned,ln.owned,ln.shown,ln.levelMin);
            else
                std::swprintf(value,kTextMost,L"%ls %d/%d  Lv%d\x2013%d",t.owned,ln.owned,ln.shown,ln.levelMin,ln.levelMax);
        }else if(Refused(ln)){
            CopyText(value,kTextMost,Reason(ln));   // 灰掉的行直接写原因
        }else{
            std::swprintf(value,kTextMost,L"Lv%d",page_->LevelOf(ln));
        }
        b.Say(label,r.x0+20+indent,r.y0+14,24,col,Align::left,series || ln.equippedHere,r.W()-330-indent);
        b.Say(value,r.x1-18,r.y0+16,20,Refused(ln) ? kStatusWarn : skin::kTextDim,Align::right,false,220);
        Badge(b,r.x1-306,r.y0+14,ln.badge);
        if(focused)skin::Cursor(&b.quads,r);
    }
    void DrawCompare(Layer& b,const std::vector<wlist::Line>& lines) const {
        const wpage::Texts& t=*page_->Words();
        const skin::Rect& p=geo::kCompare;
        skin::Panel(&b.quads,p);
        const wlist::Line* ln=pos_.item>=0 && pos_.item<static_cast<int>(lines.size())
            ? &lines[static_cast<std::size_t>(pos_.item)] : nullptr;
        if(!ln)return;
        const float x=p.x0+24, w=p.W()-48;
        wchar_t text[kTextMost]{};
        CopyText(text,kTextMost,page_->NameOf(*ln).c_str());
        b.Say(text,x,p.y0+20,28,skin::kText,Align::left,true,w);
        wchar_t slotName[kTextMost]{};
        SlotName(pos_.row,slotName);
        if(ln->kind==wlist::LineKind::series){
            std::swprintf(text,kTextMost,L"%ls %d/%d",t.owned,ln->owned,ln->shown);
            b.Say(text,x,p.y0+64,22,skin::kTextDim,Align::left,false,w);
        }else{
            const std::wstring had=page_->EquippedName(pos_.sub,pos_.row);
            std::swprintf(text,kTextMost,words_->versus,had.empty() ? t.empty : had.c_str());
            b.Say(text,x,p.y0+64,22,skin::kTextDim,Align::left,false,w);
            const std::vector<wlist::SpecDiff> diffs=page_->Compare(pos_);
            if(diffs.empty())b.Say(words_->noSpec,x,p.y0+112,22,skin::kTextDim,Align::left,false,w);
            float y=p.y0+108;
            for(const wlist::SpecDiff& d:diffs){
                if(y>geo::kEquip.y0-120)break;
                wchar_t label[kTextMost]{};
                CopyText(label,kTextMost,d.label.c_str());
                std::wstring v=d.equipped ? *d.equipped : L"\x2014";
                v+=L" \x2192 ";
                v+=d.candidate ? *d.candidate : L"\x2014";
                const wchar_t* mark=!(d.equipped && d.candidate) ? L"" : d.better>0 ? L" \x25B2" : d.better<0 ? L" \x25BC" :
                                    *d.equipped==*d.candidate ? L" \xFF1D" : L"";
                v+=mark;
                const std::uint32_t col=d.better>0 ? 0xFF6CC070u : d.better<0 ? kStatusWarn : skin::kText;
                const int at=b.Say(label,x,y,22,skin::kTextDim,Align::left,false,w);
                CopyText(text,kTextMost,v.c_str());
                const int vat=b.Say(text,p.x1-24,y,22,col,Align::right,d.better!=0,w);
                (b.Yield)(at,vat,16);   // parenthesised: Windows.h defines a Yield macro
                y+=44;
            }
            if(Refused(*ln))b.Say(Reason(*ln),x,geo::kEquip.y0-48,22,kStatusWarn,Align::left,true,w);
        }
        // 按钮：系列展开 / 折叠，武器装备（装着的：已装备；装不了：灰）
        const bool series=ln->kind==wlist::LineKind::series;
        const bool same=!series && ln->verdict==wlist::Verdict::same;
        const bool can=series || ln->verdict==wlist::Verdict::ok;
        if(can)b.quads.Box(geo::kEquip,skin::kCursor);
        else skin::Cell(&b.quads,geo::kEquip);
        if(series)CopyText(text,kTextMost,ln->expanded ? t.collapse : t.expand);
        else if(same)CopyText(text,kTextMost,words_->equipped);
        else std::swprintf(text,kTextMost,words_->equipTo,slotName);
        b.Say(text,(geo::kEquip.x0+geo::kEquip.x1)/2,geo::kEquip.y0+14,24,can ? skin::kTextDark : skin::kTextDim,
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
