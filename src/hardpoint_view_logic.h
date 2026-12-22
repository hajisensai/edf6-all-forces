#pragma once
// 整备 › 载具: left the vehicles by kind, middle the picked one with its slots called out, right what it carries; a slot
// opened there lists everything it can hold (docs/design-2026-12-22-armory-ui.md). Data and rules: support_edit_logic.h's
// VehicleEdit.
#include "armory_nav.h"
#include "support_edit_logic.h"
#include <vector>

namespace crew::supportpages::hardpointview {
namespace nav=crew::armory::nav;
namespace ui=crew::armory::ui;

enum Group : int { kGroupMech, kGroupOwn, kGroupJets, kGroupGround, kGroupCrew, kGroups };
// The list's group of unit `u`: the parts builds (OWN_MECH, OWN_GROUND, OWN_CRAWLER) first.
inline int GroupOf(const rm::Unit& u) noexcept {
    if(rm::IsParts(u))return kGroupMech;
    if(rm::IsCrewUnit(u))return kGroupCrew;
    if(u.key && std::wcsncmp(u.key,L"OWN_",4)==0)return kGroupOwn;
    return rm::IsTank(u) ? kGroupGround : kGroupJets;
}
inline Tx GroupName(int g) noexcept {
    static constexpr Tx kNames[kGroups]={Tx::armoryHpGroupMech,Tx::armoryHpGroupOwn,Tx::armoryHpGroupJets,
                                         Tx::armoryHpGroupGround,Tx::armoryHpGroupCrew};
    return kNames[g>=0 && g<kGroups ? g : kGroupCrew];
}

namespace geo {
inline constexpr float kLineH=40.f;
inline constexpr int kLinesShown=static_cast<int>(ui::kList.H()/kLineH);
constexpr skin::Rect Line(int v) noexcept { return ui::RowAt(skin::Rect{ui::kList.x0,0,ui::kList.x1-10.f,0},ui::kY0,v,kLineH); }
inline constexpr float kLoadH=56.f;   // under the view: what it weighs of what it may
inline constexpr skin::Rect kView=ui::kStage;
constexpr skin::Rect ViewOf(bool weighed) noexcept {
    return weighed ? skin::Rect{kView.x0,kView.y0,kView.x1,kView.y1-kLoadH-8.f} : kView;
}
inline constexpr skin::Rect kLoad{kView.x0,kView.y1-kLoadH,kView.x1,kView.y1};
// Right: the items; an item opened, the way back over what it can hold.
inline constexpr float kItemY=ui::kY0+48.f,kItemH=48.f;
inline constexpr int kItemsShown=static_cast<int>((ui::kY1-kItemY)/kItemH);
constexpr skin::Rect Item(int v) noexcept { return ui::RowAt(ui::kDetail,kItemY,v,kItemH); }
inline constexpr skin::Rect kBack{ui::kDetail.x0,ui::kY0,ui::kDetail.x1,ui::kY0+44.f};
inline constexpr float kPickY=ui::kY0+60.f,kPickH=52.f;
constexpr skin::Rect Pick(int v) noexcept { return ui::RowAt(skin::Rect{ui::kDetail.x0,0,ui::kDetail.x1-10.f,0},kPickY,v,kPickH); }
constexpr int PicksShown(bool buttons) noexcept { return static_cast<int>((ui::kY1-kPickY-(buttons ? 60.f : 0.f))/kPickH); }
inline constexpr skin::Rect kCopy{ui::kDetail.x0,ui::kY1-48.f,ui::kDetail.x0+242.f,ui::kY1};
inline constexpr skin::Rect kRemove{ui::kDetail.x1-242.f,ui::kY1-48.f,ui::kDetail.x1,ui::kY1};
inline constexpr float kPaletteY=kPickY+2.f*kPickH+12.f,kSwatchH=34.f,kSwatchGap=6.f;
inline constexpr int kSwatchColumns=7,kSwatchesMost=42;
constexpr skin::Rect Swatch(int i) noexcept {
    const float w=(ui::kDetail.W()-kSwatchGap*static_cast<float>(kSwatchColumns-1))/static_cast<float>(kSwatchColumns);
    const float x=ui::kDetail.x0+static_cast<float>(i%kSwatchColumns)*(w+kSwatchGap);
    const float y=kPaletteY+ui::kHeadH+4.f+static_cast<float>(i/kSwatchColumns)*(kSwatchH+kSwatchGap);
    return skin::Rect{x,y,x+w,y+kSwatchH};
}
}  // namespace geo

class HardpointView final : public nav::DrawerView {
public:
    void Attach(VehicleEdit* edit,bool preview=true) noexcept {
        page_=edit;preview_=preview;
        BuildList();
        vp_.area=geo::kView;
    }
    const Viewport& View() const noexcept { return vp_; }
    const ar::Pos& At() const noexcept { return pos_; }
    const ar::Pos& PreviewAt() const noexcept { return pos_; }
    int Region() const noexcept { return region_; }   // 0 the list, 1 the unit's items, 2 what the item can hold
    int Top() const noexcept { return top_; }
    int PickAt() const noexcept { return pick_; }     // region 2's row
    int PickTop() const noexcept { return pickTop_; }
    const std::vector<Choice>& Picks() const noexcept { return picks_; }
    struct ListLine { int group=0; int row=-1; };
    const std::vector<ListLine>& List() const noexcept { return lines_; }

    void Open(int row,int) noexcept override {
        pos_=ar::Pos{0,row,0,0};
        region_=top_=itemTop_=0;browsing_=false;at_=ui::Pointer{};
        Settle();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        const ar::Input& in=*k.in;
        const bool* press=k.press;
        at_.See(in);
        if(!page_ || page_->Rows()<=0)return false;
        Settle();
        const int looked=preview_ ? vp_.Look(in,Hole(nullptr),page_->StandYaw(),!in.pointer || CalloutUnder(in.x,in.y)<0) : 0;
        const int wheel=looked&ar::kLookWheel || !in.pointer ? 0 : in.wheel;
        if(const int d=(press[ar::kSubNext] ? 1 : 0)-(press[ar::kSubPrev] ? 1 : 0))vp_.Cycle(d);
        const auto key=[&](int which) noexcept { return press[which] && !(in.stickKeys&ar::KeyBit(which)); };
        if(const int d=(key(ar::kAltNext) ? 1 : 0)-(key(ar::kAltPrev) ? 1 : 0))JumpGroup(d);
        const int dy=(press[ar::kDown] || press[ar::kKeyS] ? 1 : 0)-(press[ar::kUp] || press[ar::kKeyW] ? 1 : 0);
        const int dx=(press[ar::kRight] ? 1 : 0)-(press[ar::kLeft] ? 1 : 0);
        bool took=false;
        // Scrolling the list never changes the unit or leaves the edit on the right.
        if(wheel && ui::kList.Contains(in.x,in.y)){browsing_=true;top_-=wheel;}
        if(press[ar::kDelete] && region_>=1 && page_->DeletePylon(pos_)){region_=1;took=true;}
        else if(region_==0){
            if(dy){browsing_=false;StepUnit(dy);}
            if(dx>0 || press[ar::kConfirm]){region_=1;pos_.item=0;}
        }else if(region_==1){
            if(dy)pos_.item=ar::detail::Clamp(pos_.item+dy,0,Items()-1);
            if(wheel && ui::kDetail.Contains(in.x,in.y))itemTop_=ar::detail::Clamp(itemTop_-wheel,0,Most(Items(),geo::kItemsShown));
            if(dx<0 || press[ar::kCancel]){region_=0;took=press[ar::kCancel];}
            else if(dx>0){if(Opens())OpenItem();}
            else if(press[ar::kConfirm])Enter();
        }else took=PickFrame(k,dx,dy,wheel);
        Settle();
        if(in.pointer && press[ar::kMouseLeft] && !vp_.dragging){took=Click(in.x,in.y) || took;Settle();}
        return took;
    }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override { return !page_ || page_->Commit(why,cap); }
    bool HasPendingEdits() const noexcept override { return page_ && page_->Pending(); }
    bool Hole(skin::Rect* out) const noexcept override {
        const Env* e=page_ ? page_->EnvOf() : nullptr;
        if(!preview_ || !e || !e->previewOn || !page_->PreviewOf(pos_,nullptr))return false;
        if(out)*out=vp_.area;
        return true;
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const rm::Unit* u=Unit();
        const bool pylon=region_>=1 && u && ItemAt(*u).kind==It::pylon;
        const bool steps=region_==2 && Lead()>0 && pick_<Lead();
        const uichrome::Key keys[4]={
            steps ? Caps(hudtext::Tr(Tx::armoryUnitHintStep),L"\x271A",nullptr,L"\x2190\x2192",nullptr)
                  : Caps(region_==0 ? EDF_TR(L"配置") : region_==1 ? EDF_TR(L"更换") : EDF_TR(L"装上"),L"A",nullptr,L"Enter",nullptr),
            Caps(region_==0 ? EDF_TR(L"换类别") : EDF_TR(L"返回"),region_==0 ? nullptr : L"B",nullptr,region_==0 ? L"A" : L"Esc",region_==0 ? L"D" : nullptr),
            Caps(pylon ? EDF_TR(L"移除挂架") : nullptr,nullptr,nullptr,L"Del",nullptr),
            Caps(hudtext::Tr(Tx::armoryUnitHintCam),L"LT",L"RT",L"Z",L"C")};
        int n=0;
        for(const uichrome::Key& k:keys)if(n<most && k.label)out[n++]=k;
        return n;
    }
    void Build(ar::Layer* base) const noexcept override {
        ar::Layer& b=*base;
        const rm::Unit* u=Unit();
        DrawStage(b,u);
        DrawList(b);
        if(!u)return;
        DrawLoad(b,*u);
        if(region_==2)DrawPicks(b,*u);
        else DrawItems(b,*u);
    }

private:
    VehicleEdit* page_=nullptr;
    std::vector<ListLine> lines_;
    std::vector<Choice> picks_;   // region 2: what the open item can hold
    Viewport vp_{};
    bool preview_=true,browsing_=false;
    ar::Pos pos_{};
    int region_=0,top_=0,itemTop_=0,pick_=0,pickTop_=0,colour_=0;   // colour_: a crew's (0 primary, 1 secondary)
    ui::Pointer at_;

    // The list stays in the same order while attached. Loadout edits only change what a row says.
    void BuildList() {
        lines_.clear();
        if(!page_)return;
        const int rows=page_->Rows();
        lines_.reserve(static_cast<std::size_t>(rows)+kGroups);
        for(int g=0;g<kGroups;++g){
            bool header=false;
            for(int r=0;r<rows;++r){
                const rm::Unit* u=page_->UnitOfRow(r);
                if(!u || GroupOf(*u)!=g)continue;
                if(!header){lines_.push_back({g,-1});header=true;}
                lines_.push_back({g,r});
            }
        }
    }
    static constexpr int Most(int n,int shown) noexcept { return n>shown ? n-shown : 0; }
    const rm::Unit* Unit() const noexcept { return page_ ? page_->UnitOfRow(pos_.row) : nullptr; }
    ItemRef ItemAt(const rm::Unit& u) const noexcept { return VehicleEdit::ItemOf(u,pos_.item); }
    int Items() const noexcept { return page_ ? page_->Items(pos_) : 0; }
    int LineOf(int row) const noexcept {
        for(int i=0;i<static_cast<int>(lines_.size());++i)if(lines_[static_cast<std::size_t>(i)].row==row)return i;
        return -1;
    }
    void StepUnit(int d) noexcept {
        for(int i=LineOf(pos_.row)+d;i>=0 && i<static_cast<int>(lines_.size());i+=d)
            if(lines_[static_cast<std::size_t>(i)].row>=0){SetUnit(lines_[static_cast<std::size_t>(i)].row);return;}
    }
    void JumpGroup(int d) noexcept {
        const int n=static_cast<int>(lines_.size()),at=LineOf(pos_.row);
        if(n<=0 || at<0)return;
        int heads[kGroups]{},k=0,mine=0;
        for(int i=0;i<n;++i)if(lines_[static_cast<std::size_t>(i)].row<0){if(i<=at)mine=k;heads[k++]=i;}
        const int to=heads[ar::detail::Wrap(mine+d,k)];
        if(to+1<n)SetUnit(lines_[static_cast<std::size_t>(to)+1].row);
    }
    void SetUnit(int row) noexcept {
        browsing_=false;
        if(row==pos_.row)return;
        pos_=ar::Pos{0,row,0,0};
        region_=0;
        Settle();
    }
    bool Weighed(const rm::Unit& u) const noexcept { return !rm::IsCrewUnit(u) && !rm::IsParts(u) && rm::UnitBudgetKg(u)>0; }
    void Settle() noexcept {
        if(!page_ || page_->Rows()<=0){pos_=ar::Pos{};region_=top_=0;return;}
        pos_.row=ar::detail::Clamp(pos_.row,0,page_->Rows()-1);
        const rm::Unit* u=Unit();
        vp_.area=geo::ViewOf(u && Weighed(*u));
        const int items=Items();
        pos_.item=items>0 ? ar::detail::Clamp(pos_.item,0,items-1) : 0;
        pos_.field=0;
        if(region_==0)pos_.item=0;
        if(region_==1 && !at_.on)itemTop_=ui::Scrolled(itemTop_,pos_.item,geo::kItemsShown,items);
        itemTop_=ar::detail::Clamp(itemTop_,0,Most(items,geo::kItemsShown));
        const int n=static_cast<int>(lines_.size()),at=LineOf(pos_.row);
        if(!browsing_ && at>=0){
            top_=ui::Scrolled(top_,at,geo::kLinesShown,n);
            if(at>0 && at-1<top_ && lines_[static_cast<std::size_t>(at)-1].row<0)top_=at-1;   // its group's name with the first
        }
        top_=ar::detail::Clamp(top_,0,Most(n,geo::kLinesShown));
    }
    int Spots(const rm::Unit& u,CalloutSpot* s) const noexcept { return CalloutSpots(*page_->EnvOf(),u,Hole(nullptr),s,vp_.area); }

    // The row (room_menu.h) of the callout, or of its point on the model, under the pointer; -1 none.
    int CalloutUnder(float x,float y) const noexcept {
        const rm::Unit* u=Unit();
        CalloutSpot s[kCalloutSpotsMost];
        const int spots=u ? Spots(*u,s) : 0;
        for(int k=0;k<spots;++k){
            const skin::Rect dot{s[k].ax-18,s[k].ay-18,s[k].ax+18,s[k].ay+18};
            if(s[k].box.Contains(x,y) || (s[k].anchored && dot.Contains(x,y)))return s[k].row;
        }
        return -1;
    }

    // --- an item opened: rows before the choices (a pylon's rounds, a crew's two colours), then the choices ---
    int Lead() const noexcept {
        const rm::Unit* u=Unit();
        const It k=u ? ItemAt(*u).kind : It::reset;
        return k==It::pylon ? 1 : k==It::crew ? 2 : 0;
    }
    bool Opens() const noexcept {
        const rm::Unit* u=Unit();
        if(!u)return false;
        const It k=ItemAt(*u).kind;
        return k==It::pylon || k==It::mech || k==It::crew || (k==It::gun && rm::IsTank(*u));
    }
    int PickRows() const noexcept { return Lead()+static_cast<int>(picks_.size()); }
    bool PylonOpen() const noexcept { const rm::Unit* u=Unit(); return u && ItemAt(*u).kind==It::pylon; }
    void Refill() { page_->Choices(pos_,&picks_); }
    void OpenItem() {
        region_=2;pickTop_=0;colour_=0;
        Refill();
        pick_=Lead()==2 ? 0 : Lead();
        for(std::size_t i=0;i<picks_.size();++i)if(picks_[i].current)pick_=Lead()+static_cast<int>(i);
        pickTop_=ui::Scrolled(0,pick_,geo::PicksShown(PylonOpen()),PickRows());
    }
    void Enter() {
        if(Opens())OpenItem();
        else page_->Activate(pos_);
    }
    // Row `lead` of the open item stepped.
    void StepLead(int lead,int d) noexcept {
        ar::Pos p=pos_;
        p.field=PylonOpen() ? 1 : lead;
        page_->Step(p,d);
        colour_=lead;
    }
    void PickRow(int i) {
        if(i<Lead())return;
        page_->Pick(pos_,picks_[static_cast<std::size_t>(i-Lead())]);
        Refill();
    }
    bool PickFrame(const nav::DrawerKeys& k,int dx,int dy,int wheel) {
        const ar::Input& in=*k.in;
        const int rows=PickRows(),vis=geo::PicksShown(PylonOpen());
        pick_=ar::detail::Clamp(pick_,0,rows>0 ? rows-1 : 0);
        if(dy){pick_=ar::detail::Clamp(pick_+dy,0,rows-1);pickTop_=ui::Scrolled(pickTop_,pick_,vis,rows);}
        if(wheel && ui::kDetail.Contains(in.x,in.y))pickTop_=ar::detail::Clamp(pickTop_-wheel,0,Most(rows,vis));
        if(pick_<Lead())colour_=pick_;
        if(dx && pick_<Lead())StepLead(pick_,dx);
        else if(k.press[ar::kConfirm])PickRow(pick_);
        if(k.press[ar::kCancel] || (dx<0 && pick_>=Lead())){region_=1;return k.press[ar::kCancel];}
        return false;
    }
    bool Click(float x,float y) {
        if(vp_.Click(x,y))return true;
        const rm::Unit* u=Unit();
        if(u){
            const int row=CalloutUnder(x,y);
            if(row>=0){
                if(SelectRow(*u,row))OpenItem();
                return true;
            }
        }
        for(int v=0;v<geo::kLinesShown && top_+v<static_cast<int>(lines_.size());++v){
            const int row=lines_[static_cast<std::size_t>(top_+v)].row;
            if(row<0 || !geo::Line(v).Contains(x,y))continue;
            const int keep=top_;
            SetUnit(row);
            region_=0;top_=keep;browsing_=true;   // the row stays under the pointer
            return true;
        }
        if(region_==2)return ClickPicks(x,y);
        const int items=Items();
        for(int v=0;v<geo::kItemsShown && itemTop_+v<items;++v){
            if(!geo::Item(v).Contains(x,y))continue;
            pos_.item=itemTop_+v;region_=1;
            Enter();
            return true;
        }
        return false;
    }
    bool ClickPicks(float x,float y) {
        if(geo::kBack.Contains(x,y)){region_=1;return true;}
        if(PylonOpen()){
            if(geo::kCopy.Contains(x,y)){if(page_->DuplicatePylon(pos_))Refill();return true;}
            if(geo::kRemove.Contains(x,y)){page_->DeletePylon(pos_);region_=1;return true;}
        }
        const int rows=PickRows(),vis=geo::PicksShown(PylonOpen());
        for(int v=0;v<vis && pickTop_+v<rows;++v){
            const skin::Rect r=geo::Pick(v);
            if(!r.Contains(x,y))continue;
            pick_=pickTop_+v;
            if(pick_>=Lead())PickRow(pick_);
            else if(x>=ui::StepAt(r,false).x0)StepLead(pick_,x<(ui::StepAt(r,false).x1+ui::StepAt(r,true).x0)*0.5f ? -1 : 1);
            else colour_=pick_;
            return true;
        }
        const rm::Menu* m=Lead()==2 ? page_->MenuOf() : nullptr;
        for(int i=0;m && i<=m->palette.count && i<geo::kSwatchesMost;++i)
            if(geo::Swatch(i).Contains(x,y)){
                page_->SetCrewColour(pos_,colour_==0,i==0 ? kStockColour : m->palette.rgb[i-1]);
                return true;
            }
        return false;
    }
    // The item that edits room_menu.h row `row`.
    bool SelectRow(const rm::Unit& u,int row) noexcept {
        ItemRef all[rm::kPartsFields+kPylonsMost+4];
        const int n=VehicleEdit::ItemsOf(u,all);
        for(int i=0;i<n;++i)if((all[i].kind==It::mech || all[i].kind==It::pylon) && all[i].row==row){pos_.item=i;return true;}
        return false;
    }

    void DrawList(ar::Layer& b) const noexcept {
        const Env& e=*page_->EnvOf();
        const int n=static_cast<int>(lines_.size());
        for(int v=0;v<geo::kLinesShown && top_+v<n;++v){
            const ListLine& ln=lines_[static_cast<std::size_t>(top_+v)];
            const skin::Rect r=geo::Line(v);
            if(ln.row<0){ui::Section(b,r.x0,r.x1,r.y0,hudtext::Tr(GroupName(ln.group)));continue;}
            const rm::Unit* u=page_->UnitOfRow(ln.row);
            if(!u)continue;
            const bool at=ln.row==pos_.row;
            ui::RowLook look;
            look.cursor=at && region_==0;look.picked=at && region_!=0;look.hover=at_.Over(r);
            ui::RowFill(b,r,look);
            wchar_t name[ar::kTextMost]{};
            roomdialog::UnitPlainName(*u,name,ar::kTextMost);
            const HostRule& rule=page_->RuleOfRow(ln.row);
            const bool off=e.online && e.rulesKnown && rule.listed && !rule.enabled;
            const wchar_t* tag=off ? hudtext::Tr(Tx::armoryUnitDisabled) : VehicleEdit::CanReset(*u) ? EDF_TR(L"自定义") : nullptr;
            const int right=tag ? ui::Say(b,tag,r.x1-14.f,ui::MidY(r),ui::kSmall,off ? kRuleOffColour : ui::kAmber,ar::Align::right,150.f) : -1;
            b.GiveWay(ui::Say(b,name,r.x0+ui::kPad,ui::MidY(r),ui::kBody,off ? ui::kOff : skin::kText,ar::Align::left,r.W()-34.f),right,12.f);
        }
        ui::ScrollBar(b,skin::Rect{ui::kList.x1-4.f,ui::kY0,ui::kList.x1,ui::kY0+geo::kLineH*static_cast<float>(geo::kLinesShown)},
                      top_,geo::kLinesShown,n);
    }
    void DrawStage(ar::Layer& b,const rm::Unit* u) const noexcept {
        const bool shown=u && Hole(nullptr);
        const Env* e=page_ ? page_->EnvOf() : nullptr;
        if(!u || !e){vp_.Draw(b,false,L"");return;}
        bool there=false;
        const bool model=VehicleModelOf(*e,*u,nullptr,&there),crew=ItemAt(*u).kind==It::crew;
        vp_.Draw(b,shown,hudtext::Tr(!preview_ || !e->previewOn ? Tx::spPreviewOff : model && !there ? Tx::spNotGenerated : Tx::armoryHpNoModel));
        wchar_t name[ar::kTextMost]{};
        if(const wchar_t* own=roomdialog::PartsEquipmentName(u->body))ar::CopyText(name,ar::kTextMost,own);
        else roomdialog::UnitPlainName(*u,name,ar::kTextMost);
        const bool pending=shown && page_->ModelPending(pos_);
        ui::StageTitle(b,vp_.area,name,pending ? EDF_TR(L"模型生成中，先显示原来的外形") : nullptr);
        if(page_->EnvOf()->online){
            bool refused=false;
            wchar_t rule[ar::kTextMost]{};
            RuleText(*page_->EnvOf(),page_->RuleOfRow(pos_.row),rule,ar::kTextMost,&refused);
            ui::StageNote(b,vp_.area,rule,refused);
        }
        if(shown)vp_.DrawCameras(b,at_);
        if(shown && crew)return;
        CalloutSpot s[kCalloutSpotsMost];
        const int spots=Spots(*u,s);
        const ItemRef at=ItemAt(*u);
        const bool mech=rm::IsMech(*u);
        for(int k=0;k<spots;++k){
            const bool sel=region_>=1 && at.kind==(mech ? It::mech : It::pylon) && at.row==s[k].row;
            const skin::Rect& r=s[k].box;
            const std::uint32_t c=sel ? skin::kCursor : 0xA0FFFFFFu;
            if(s[k].anchored){
                detail::Leader(&b.quads,r.x0<ui::MidX(vp_.area) ? r.x1 : r.x0,ui::MidY(r),s[k].ax,s[k].ay,sel ? 2.5f : 1.f,c);
                ui::Mark(b,s[k].ax,s[k].ay,c,7.f);
            }
            b.quads.Box(r,at_.Over(r) ? 0xE0242A30u : 0xB8080C10u);
            if(sel)b.quads.Box(skin::Rect{r.x0,r.y0,r.x0+3.f,r.y1},skin::kCursor);
            wchar_t t[ar::kTextMost];
            if(mech)ar::CopyText(t,ar::kTextMost,roomdialog::PartsValueName(u->vehicle,s[k].row));
            else detail::Put(t,L"%ls \x00D7%d",roomdialog::StoreName(u->vehicle.store[s[k].row-1]),kRoundCounts[u->vehicle.rounds[s[k].row-1]&0xF]);
            ui::Say(b,t,r.x0+12.f,ui::MidY(r),ui::kSmall,skin::kText,ar::Align::left,r.W()-20.f);
        }
    }
    void DrawLoad(ar::Layer& b,const rm::Unit& u) const noexcept {
        if(!Weighed(u))return;
        const int budget=rm::UnitBudgetKg(u),mass=rm::UnitMassKg(u);
        const skin::Rect& p=geo::kLoad;
        wchar_t t[ar::kTextMost];
        detail::Put(t,hudtext::Tr(Tx::armoryHpLoad),mass,budget);
        const wchar_t* why=rm::CanAddPylon(u) ? nullptr : u.vehicle.count>=rm::MostRows(u) ? EDF_TR(L"挂架已满") : EDF_TR(L"载重已满");
        ui::Pair(b,skin::Rect{p.x0,p.y0,p.x1,p.y0+32.f},t,why,ui::kLabel,skin::kText,ui::kAmber);
        ui::Meter(b,skin::Rect{p.x0,p.y0+38.f,p.x1,p.y0+48.f},static_cast<float>(mass)/static_cast<float>(budget));
    }
    void DrawItems(ar::Layer& b,const rm::Unit& u) const noexcept {
        const skin::Rect& p=ui::kDetail;
        ui::Say(b,rm::IsCrewUnit(u) ? EDF_TR(L"乘员") : EDF_TR(L"配置"),p.x0,p.y0+18.f,ui::kHead,skin::kText,ar::Align::left,p.W());
        const int items=Items();
        ItemRef all[rm::kPartsFields+kPylonsMost+4];
        VehicleEdit::ItemsOf(u,all);
        for(int v=0;v<geo::kItemsShown && itemTop_+v<items;++v){
            const int i=itemTop_+v;
            const skin::Rect r=geo::Item(v);
            ar::Pos q=pos_;
            q.item=i;q.field=0;
            ar::Line l;
            page_->ItemLine(q,&l);
            const It kind=all[i].kind;
            ui::RowLook look;
            look.cursor=region_==1 && pos_.item==i;look.hover=at_.Over(r);
            ui::RowFill(b,r,look);
            const bool opens=kind==It::pylon || kind==It::mech || kind==It::crew || (kind==It::gun && rm::IsTank(u));
            float x1=r.x1-14.f;
            if(opens){ui::Arrow(b,x1-4.f,ui::MidY(r),true,skin::kTextDim,6.f);x1-=24.f;}
            if(l.chip){b.quads.Box(skin::Rect{x1-20.f,ui::MidY(r)-10.f,x1,ui::MidY(r)+10.f},l.chip);x1-=30.f;}
            const bool slot=kind==It::mech || kind==It::crew;   // label small, value the thing; else the label is the thing
            ui::Pair(b,skin::Rect{r.x0+ui::kPad,r.y0,x1,r.y1},l.label,l.value,slot ? ui::kLabel : ui::kBody,
                     l.dim ? ui::kOff : slot ? skin::kTextDim : skin::kText,slot ? skin::kText : skin::kTextDim);
        }
        ui::ScrollBar(b,skin::Rect{p.x1+6.f,geo::kItemY,p.x1+10.f,geo::kItemY+geo::kItemH*static_cast<float>(geo::kItemsShown)},
                      itemTop_,geo::kItemsShown,items);
    }
    void DrawPicks(ar::Layer& b,const rm::Unit& u) const noexcept {
        const skin::Rect& p=ui::kDetail;
        const ItemRef it=ItemAt(u);
        ar::Line head;
        page_->ItemLine(pos_,&head);
        const bool over=at_.Over(geo::kBack);
        ui::Arrow(b,p.x0+10.f,p.y0+20.f,false,over ? skin::kText : skin::kTextDim,8.f);
        wchar_t title[ar::kTextMost]{};
        if(it.kind==It::pylon)detail::Put(title,EDF_TR(L"挂架 %d"),it.row);
        else ar::CopyText(title,ar::kTextMost,head.label);
        ui::Say(b,title,p.x0+32.f,p.y0+20.f,ui::kHead,skin::kText,ar::Align::left,p.W()-32.f);
        ui::Divider(b,p.x0,p.x1,p.y0+46.f);
        const int lead=Lead(),rows=PickRows(),vis=geo::PicksShown(it.kind==It::pylon);
        for(int v=0;v<vis && pickTop_+v<rows;++v){
            const int i=pickTop_+v;
            const skin::Rect r=geo::Pick(v);
            ui::RowLook look;
            look.cursor=i==pick_;look.hover=at_.Over(r);
            if(i<lead){
                ar::Pos q=pos_;
                q.field=it.kind==It::pylon ? 1 : i;
                ar::Line l;
                page_->FieldLine(q,&l);
                ui::Stepper(b,r,l.label,l.value,look,true,l.chip);
                continue;
            }
            const Choice& c=picks_[static_cast<std::size_t>(i-lead)];
            ui::RowFill(b,r,look);
            if(c.current)ui::Mark(b,r.x0+20.f,ui::MidY(r));
            const float x=r.x0+36.f,w=r.x1-14.f-x;
            const std::uint32_t ink=c.usable ? skin::kText : ui::kOff;
            // A note that names a template is long: under the name; a short one at the row's end.
            const bool under=c.note[0] && std::wcslen(c.note)>7;
            ui::Say(b,c.name,x,under ? r.y0+18.f : ui::MidY(r),ui::kBody,ink,ar::Align::left,under || !c.note[0] ? w : w-110.f);
            if(under)ui::Say(b,c.note,x,r.y0+39.f,ui::kSmall,c.usable ? skin::kTextDim : ui::kOff,ar::Align::left,w);
            else if(c.note[0])ui::Say(b,c.note,r.x1-14.f,ui::MidY(r),ui::kSmall,c.usable ? skin::kTextDim : ui::kOff,ar::Align::right,100.f);
        }
        ui::ScrollBar(b,skin::Rect{p.x1-4.f,geo::kPickY,p.x1,geo::kPickY+geo::kPickH*static_cast<float>(vis)},pickTop_,vis,rows);
        if(it.kind==It::pylon){
            ui::Button(b,geo::kCopy,EDF_TR(L"复制挂架"),ui::Kind::ghost,rm::CanAddPylon(u),at_.Over(geo::kCopy),false,ui::kLabel);
            ui::Button(b,geo::kRemove,EDF_TR(L"移除挂架"),ui::Kind::danger,true,at_.Over(geo::kRemove),false,ui::kLabel);
        }
        const rm::Menu* m=lead==2 ? page_->MenuOf() : nullptr;
        if(!m)return;
        ui::Section(b,p.x0,p.x1,geo::kPaletteY,colour_==0 ? EDF_TR(L"主色") : EDF_TR(L"副色"));
        const std::int32_t now=!u.crew.set ? INT32_MIN : colour_==0 ? u.crew.look.primary : u.crew.look.secondary;
        for(int i=0;i<=m->palette.count && i<geo::kSwatchesMost;++i){
            const skin::Rect r=geo::Swatch(i);
            const std::int32_t c=i==0 ? kStockColour : m->palette.rgb[i-1];
            ui::Swatch(b,r,Argb(c),EDF_TR(L"原版"),c==now,at_.Over(r));
        }
    }
};

}  // namespace crew::supportpages::hardpointview
