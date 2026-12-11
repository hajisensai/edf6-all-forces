#pragma once
// 装配工作区 — 载具 / 自定义机甲与载具 / 乘员子页（统一顶栏 y=0..80 下方：装配子模式次栏 + 左分组列表 + 中3D挂点图与分段载重条 + 右明细与字段）。
// 数据与规则全在 support_edit_logic.h 的 VehicleEdit。
#include "armory_nav.h"
#include "support_edit_logic.h"
#include <vector>

namespace crew::supportpages::hardpointview {
namespace nav=crew::armory::nav;

enum Group : int { kGroupMech, kGroupOwn, kGroupJets, kGroupGround, kGroupCrew, kGroups };
// The list's group of unit `u`: ALL custom parts builds (OWN_MECH, OWN_GROUND, OWN_CRAWLER) promoted first!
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
inline constexpr skin::Rect kTitleBar=nav::kHeadingBar;
// [装配] Sub-bar (y = 84..128): 4 sub-modes
inline constexpr int kSubTabs=4;
inline skin::Rect SubTab(int i) noexcept {
    const float w=240.f, gap=10.f, x=48.f+static_cast<float>(i)*(w+gap);
    return skin::Rect{x,86,x+w,126};
}

inline constexpr skin::Rect kList{48,136,560,996};
inline constexpr float kLineX0=64,kLineX1=544,kLineY0=152,kLinePitch=44,kLineH=40;
inline constexpr int kLinesShown=18;
inline constexpr skin::Rect kView3D{584,136,1344,864};
inline constexpr skin::Rect kHole{592,176,1336,856};
inline constexpr skin::Rect kWeight{584,878,1344,996};
inline constexpr skin::Rect kDetails{1368,136,1872,996};
inline constexpr float kItemX0=1384,kItemX1=1856,kItemY0=214,kItemPitch=44,kItemH=40;
inline constexpr int kItemsShown=10;
inline constexpr skin::Rect kBtnDupPylon{1384,650,1614,686};
inline constexpr skin::Rect kBtnDelPylon{1626,650,1856,686};
inline constexpr float kFieldY0=698,kFieldPitch=52,kFieldH=48;
inline skin::Rect Line(int v) noexcept {
    const float y=kLineY0+kLinePitch*static_cast<float>(v);
    return skin::Rect{kLineX0,y,kLineX1,y+kLineH};
}
inline skin::Rect Item(int i) noexcept {
    const float y=kItemY0+kItemPitch*static_cast<float>(i);
    return skin::Rect{kItemX0,y,kItemX1,y+kItemH};
}
inline skin::Rect Field(int f) noexcept {
    const float y=kFieldY0+kFieldPitch*static_cast<float>(f);
    return skin::Rect{kItemX0,y,kItemX1,y+kFieldH};
}
}  // namespace geo

class HardpointView final : public nav::DrawerView {
public:
    void Attach(VehicleEdit* edit,bool preview=true) noexcept {
        page_=edit;preview_=preview;
        BuildList();
        vp_.area=geo::kHole;   // the view's Look and the runtime's placement use this drawer's 3D panel
    }
    const Viewport& View() const noexcept { return vp_; }
    const ar::Pos& At() const noexcept { return pos_; }
    const ar::Pos& PreviewAt() const noexcept { return pos_; }
    int Region() const noexcept { return region_; }   // 0 the list, 1 the unit's items, 2 the item's fields
    int Top() const noexcept { return top_; }
    struct ListLine { int group=0; int row=-1; };
    const std::vector<ListLine>& List() const noexcept { return lines_; }

    void Open(int row,int) noexcept override {
        pos_=ar::Pos{0,row,0,0};
        region_=0;top_=0;browsing_=false;hoverKnown_=false;hoverListRow_=-1;reqSwitch_=-1;
        Settle();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        const ar::Input& in=*k.in;
        const bool* press=k.press;
        if(!page_ || page_->Rows()<=0){
            if(in.pointer && press[ar::kMouseLeft])return ClickSubBar(in.x,in.y);
            return false;
        }
        Settle();
        bool took=false;
        const int looked=preview_ ? vp_.Look(in,Hole(nullptr),page_->StandYaw()) : 0;
        const int wheel=looked&ar::kLookWheel ? 0 : in.wheel;
        const int dcam=(press[ar::kSubNext] ? 1 : 0)-(press[ar::kSubPrev] ? 1 : 0);
        if(dcam)vp_.Cycle(dcam);
        const int dgroup=(press[ar::kTabNext] ? 1 : 0)-(press[ar::kTabPrev] ? 1 : 0);
        if(dgroup)JumpGroup(dgroup);
        const int dy=(press[ar::kDown] || press[ar::kKeyS] ? 1 : 0)-(press[ar::kUp] || press[ar::kKeyW] ? 1 : 0);
        const int dx=(press[ar::kRight] ? 1 : 0)-(press[ar::kLeft] ? 1 : 0);
        const bool overList=in.pointer && geo::kList.Contains(in.x,in.y);
        const bool overDetails=in.pointer && geo::kDetails.Contains(in.x,in.y);
        const bool overItems=overDetails && in.y>=geo::kItemY0 && in.y<geo::kBtnDupPylon.y0;
        // Scrolling the catalog never changes the model or abandons the edit on the right.
        // Selecting a row or moving the keyboard / pad focus returns to following the selection.
        if(wheel && overList){
            browsing_=true;
            top_-=wheel;
        }
        if(wheel && overItems && Items()>0){
            region_=1;
            itemTop_=ar::detail::Clamp(itemTop_-wheel,0,MaxItemTop());
        }
        // 1-key Delete on a pylon (when in item or field region)
        if(press[ar::kDelete] && region_>=1){
            if(page_->DeletePylon(pos_)){took=true;Settle();}
        }
        if(region_==0){
            if(dy){browsing_=false;StepUnit(dy);}
            if(dx>0 || press[ar::kConfirm]){region_=1;pos_.item=0;}
        }else if(region_==1){
            const int n=Items();
            if(dy && n>0)pos_.item=ar::detail::Clamp(pos_.item+dy,0,n-1);
            if(wheel && overDetails && n>0)pos_.item=ar::detail::Clamp(pos_.item-wheel,0,n-1);
            if(dx<0 || press[ar::kCancel]){region_=0;took=press[ar::kCancel];}
            else if(dx>0 && Fields()>0){region_=2;pos_.field=0;}
            else if(press[ar::kConfirm]){
                if(Fields()>0){region_=2;pos_.field=0;}
                else page_->Activate(pos_);
            }
        }else{
            const int n=Fields();
            if(dy && n>0)pos_.field=ar::detail::Clamp(pos_.field+dy,0,n-1);
            if(dx)page_->Step(pos_,dx);
            if(wheel && overDetails)page_->Step(pos_,wheel>0 ? 1 : -1);
            if(press[ar::kConfirm])page_->Activate(pos_);
            if(press[ar::kCancel]){region_=1;took=true;}
        }
        Settle();
        if(in.pointer){
            const bool moved=!hoverKnown_ || in.x!=hoverX_ || in.y!=hoverY_;
            hoverKnown_=true;hoverX_=in.x;hoverY_=in.y;
            if((moved && !wheel) || (wheel && overList))Hover(in.x,in.y);
            if(press[ar::kMouseLeft])took=Click(in.x,in.y) || took;
            Settle();
        }
        return took;
    }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override { return !page_ || page_->Commit(why,cap); }
    bool HasPendingEdits() const noexcept override { return page_ && page_->Pending(); }
    int TakeSwitch() noexcept override { const int r=reqSwitch_;reqSwitch_=-1;return r; }
    bool Hole(ar::skin::Rect* out) const noexcept override {
        const Env* e=page_ ? page_->EnvOf() : nullptr;
        if(!preview_ || !e || !e->previewOn || !page_->PreviewOf(pos_,nullptr))return false;
        if(out)*out=geo::kHole;
        return true;
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const Tx first=region_==0 ? Tx::armoryHpHintUnit : region_==1 ? Tx::armoryHpHintPoint : Tx::armoryUnitHintStep;
        const uichrome::Key keys[5]={
            region_==2 ? Caps(hudtext::Tr(first),L"\x271A",nullptr,L"\x2190\x2192",nullptr)
                       : Caps(hudtext::Tr(first),L"\x271A",nullptr,L"\x2191\x2193",nullptr),
            Caps(hudtext::Tr(Tx::armoryHpHintEnter),L"A",nullptr,L"Enter",nullptr),
            Caps(L"\x5220\x9664\x6302\x67B6",nullptr,nullptr,L"Del",nullptr),
            Caps(hudtext::Tr(Tx::armoryUnitHintCam),L"LT",L"RT",L"Z",L"C"),
            Caps(hudtext::Tr(Tx::armoryUnitHintBack),L"B",nullptr,L"Esc",nullptr,true)};
        int n=0;
        for(int i=0;i<5 && n<most;++i)out[n++]=keys[i];
        return n;
    }
    void Build(ar::Layer* base) const noexcept override {
        ar::Layer& b=*base;
        // [装配] Sub-bar
        const rm::Unit* curU=Unit();
        const int curGroup=curU ? GroupOf(*curU) : kGroupMech;
        const int activeSub=curGroup==kGroupMech ? 0 : curGroup==kGroupCrew ? 3 : 1;
        static constexpr const wchar_t* kSubNames[geo::kSubTabs]={
            L"\x673A\x7532\x4E0E\x81EA\x5B9A\x4E49\x8F7D\x5177",
            L"\x6218\x673A\x4E0E\x5766\x514B\x6302\x8F7D",
            L"\x652F\x63F4\x5C0F\x961F\x7F16\x6210",
            L"\x652F\x63F4\x4E58\x5458\x914D\x8272"};
        for(int i=0;i<geo::kSubTabs;++i){
            const skin::Rect r=geo::SubTab(i);
            const bool on=i==activeSub;
            skin::Pill(&b.quads,r,on,on,hoverKnown_ && r.Contains(hoverX_,hoverY_));
            b.Say(kSubNames[i],(r.x0+r.x1)*0.5f,r.y0+9,19,skin::TextOn(on),ar::Align::centre,on,r.W()-12);
        }

        skin::Rect hole{};
        const bool shown=Hole(&hole);
        if(shown){
            skin::PanelAround(&b.quads,geo::kView3D,hole);
            b.hole=hole;
            b.holeQuads=b.quads.n;
        }else{
            skin::PanelSolid(&b.quads,geo::kView3D);
        }
        DrawList(b);
        if(!curU)return;
        DrawView(b,*curU,shown);
        DrawWeight(b,*curU);
        DrawDetails(b,*curU);
    }

private:
    VehicleEdit* page_=nullptr;
    std::vector<ListLine> lines_;
    Viewport vp_{};
    bool preview_=true;
    ar::Pos pos_{};
    int region_=0,top_=0,itemTop_=0;
    bool hoverKnown_=false,browsing_=false;
    float hoverX_=0,hoverY_=0;
    int hoverListRow_=-1;
    int reqSwitch_=-1;

    // The catalog stays in the same order while attached. Loadout edits only change row content.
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

    const rm::Unit* Unit() const noexcept { return page_ ? page_->UnitOfRow(pos_.row) : nullptr; }
    int Items() const noexcept { return page_ ? page_->Items(pos_) : 0; }
    int MaxItemTop() const noexcept {
        const int n=Items();
        return n>geo::kItemsShown ? n-geo::kItemsShown : 0;
    }
    int Fields() const noexcept { return page_ ? page_->Fields(pos_) : 0; }
    int LineOf(int row) const noexcept {
        for(int i=0;i<static_cast<int>(lines_.size());++i)if(lines_[i].row==row)return i;
        return -1;
    }
    void StepUnit(int d) noexcept {
        for(int i=LineOf(pos_.row)+d;i>=0 && i<static_cast<int>(lines_.size());i+=d)
            if(lines_[i].row>=0){SetUnit(lines_[i].row);return;}
    }
    void JumpToGroup(int g) noexcept {
        for(const auto& line:lines_)if(line.group==g && line.row>=0){SetUnit(line.row);return;}
    }
    void JumpGroup(int d) noexcept {
        const int n=static_cast<int>(lines_.size());
        const int at=LineOf(pos_.row);
        if(n<=0 || at<0)return;
        int heads[kGroups]{},k=0,mine=0;
        for(int i=0;i<n;++i)if(lines_[i].row<0){if(i<=at)mine=k;heads[k++]=i;}
        const int to=heads[ar::detail::Wrap(mine+d,k)];
        if(to+1<n)SetUnit(lines_[to+1].row);
    }
    void SetUnit(int row) noexcept {
        browsing_=false;
        if(row==pos_.row)return;
        pos_=ar::Pos{0,row,0,0};
        region_=0;
        Settle();
    }
    void Settle() noexcept {
        if(!page_ || page_->Rows()<=0){pos_=ar::Pos{};region_=0;top_=0;return;}
        pos_.row=ar::detail::Clamp(pos_.row,0,page_->Rows()-1);
        const int items=Items();
        pos_.item=items>0 ? ar::detail::Clamp(pos_.item,0,items-1) : 0;
        if(region_==2){
            const int n=Fields();
            if(n<=0)region_=1;
            else pos_.field=ar::detail::Clamp(pos_.field,0,n-1);
        }
        if(region_<2)pos_.field=0;
        if(region_==0)pos_.item=0;
        if(pos_.item<itemTop_)itemTop_=pos_.item;
        if(pos_.item>=itemTop_+geo::kItemsShown)itemTop_=pos_.item-geo::kItemsShown+1;
        itemTop_=ar::detail::Clamp(itemTop_,0,MaxItemTop());
        // the list scrolled to the cursor
        const int n=static_cast<int>(lines_.size());
        const int at=LineOf(pos_.row);
        if(!browsing_){
            if(at>=0 && at<top_+1)top_=at>0 && lines_[at-1].row<0 ? at-1 : at;   // its group's header shown with the first
            if(at>=top_+geo::kLinesShown)top_=at-geo::kLinesShown+1;
        }
        top_=ar::detail::Clamp(top_,0,n>geo::kLinesShown ? n-geo::kLinesShown : 0);
    }
    int Spots(const rm::Unit& u,CalloutSpot* s) const noexcept {
        return CalloutSpots(*page_->EnvOf(),u,Hole(nullptr),s,geo::kHole);
    }
    int NumberOf(const CalloutSpot* s,int spots,int item) const noexcept {
        for(int k=0;k<spots;++k)if(s[k].item==item)return k+1;
        return 0;
    }
    // Hover NEVER steals selected unit from left list (only highlights visually); clicking selects unit!
    void Hover(float x,float y) noexcept {
        hoverListRow_=-1;
        for(int v=0;v<geo::kLinesShown && top_+v<static_cast<int>(lines_.size());++v){
            const int row=lines_[top_+v].row;
            if(geo::Line(v).Contains(x,y) && row>=0){
                hoverListRow_=row;
                return;
            }
        }
        const int items=Items();
        for(int i=itemTop_;i<items && i<itemTop_+geo::kItemsShown;++i)
            if(geo::Item(i-itemTop_).Contains(x,y)){if(pos_.item!=i || region_==0)region_=1;pos_.item=i;return;}
        const int fields=region_>=1 ? Fields() : 0;
        for(int f=0;f<fields;++f)if(geo::Field(f).Contains(x,y)){region_=2;pos_.field=f;return;}
    }
    bool ClickSubBar(float x,float y) noexcept {
        for(int i=0;i<geo::kSubTabs;++i){
            if(!geo::SubTab(i).Contains(x,y))continue;
            if(i==0)JumpToGroup(kGroupMech);
            else if(i==1){
                JumpToGroup(kGroupJets);
                if(const rm::Unit* u=Unit();!u || GroupOf(*u)==kGroupMech)JumpToGroup(kGroupGround);
            }else if(i==2){reqSwitch_=nav::kSquads;}
            else if(i==3)JumpToGroup(kGroupCrew);
            return true;
        }
        return false;
    }
    bool Click(float x,float y) noexcept {
        if(ClickSubBar(x,y))return true;
        for(int c=0;c<rp::kCameraPresetCount;++c)
            if(CamButton(c,geo::kHole).Contains(x,y)){vp_.SetCamera(c);return true;}
        if(const rm::Unit* u=Unit()){
            CalloutSpot s[kCalloutSpotsMost];
            const int spots=Spots(*u,s);
            for(int k=0;k<spots;++k){
                const skin::Rect dot{s[k].ax-18,s[k].ay-18,s[k].ax+18,s[k].ay+18};
                if(s[k].box.Contains(x,y) || (s[k].anchored && dot.Contains(x,y))){
                    pos_.item=s[k].item;region_=1;pos_.field=0;
                    return true;
                }
            }
            // Quick Pylon Duplicate / Delete buttons
            if(region_>=1 && ItemAt(*u).kind==It::pylon){
                if(geo::kBtnDupPylon.Contains(x,y)){page_->DuplicatePylon(pos_);return true;}
                if(geo::kBtnDelPylon.Contains(x,y)){page_->DeletePylon(pos_);return true;}
            }
        }
        {
            for(int v=0;v<geo::kLinesShown && top_+v<static_cast<int>(lines_.size());++v){
                const int row=lines_[top_+v].row;
                if(geo::Line(v).Contains(x,y) && row>=0){
                    SetUnit(row);
                    region_=0;
                    return true;
                }
            }
        }
        const int items=Items();
        for(int i=itemTop_;i<items && i<itemTop_+geo::kItemsShown;++i){
            if(!geo::Item(i-itemTop_).Contains(x,y))continue;
            pos_.item=i;
            if(Fields()>0){region_=2;pos_.field=0;}
            else{region_=1;page_->Activate(pos_);}
            return true;
        }
        const int fields=Fields();
        for(int f=0;f<fields;++f){
            if(!geo::Field(f).Contains(x,y))continue;
            region_=2;pos_.field=f;
            ar::Line l;
            page_->FieldLine(pos_,&l);
            if(l.acts)page_->Activate(pos_);
            else if(l.steps)page_->Step(pos_,x<geo::Field(f).x0+geo::Field(f).W()*0.5f ? -1 : 1);
            return true;
        }
        return geo::kTitleBar.Contains(x,y) || geo::kDetails.Contains(x,y) || geo::kList.Contains(x,y);
    }

    void Tags(ar::Layer& b,const rm::Unit& u,int row,float x1,float y) const noexcept {
        const Env& e=*page_->EnvOf();
        const HostRule& r=page_->RuleOfRow(row);
        float x=x1;
        if(e.online && e.rulesKnown && r.listed && !r.enabled){
            b.Say(hudtext::Tr(Tx::armoryUnitDisabled),x,y,17,kRuleOffColour,ar::Align::right,true,150);
            x-=160;
        }
        if(rm::UnitChanged(u)){
            b.quads.Box(skin::Rect{x-66,y-2,x,y+22},0xFFF0C010u);
            b.Say(hudtext::Tr(Tx::armoryUnitChanged),x-33,y,17,skin::kTextDark,ar::Align::centre,true,62);
        }
    }
    void DrawList(ar::Layer& b) const noexcept {
        skin::PanelSolid(&b.quads,geo::kList);
        const int n=static_cast<int>(lines_.size());
        for(int v=0;v<geo::kLinesShown && top_+v<n;++v){
            const ListLine& ln=lines_[top_+v];
            const skin::Rect r=geo::Line(v);
            if(ln.row<0){
                b.Say(hudtext::Tr(GroupName(ln.group)),r.x0+4,r.y0+10,19,skin::kCursor,ar::Align::left,true,r.W()-8);
                continue;
            }
            const rm::Unit* u=page_->UnitOfRow(ln.row);
            if(!u)continue;
            const bool at=ln.row==pos_.row;
            const bool hovered=ln.row==hoverListRow_ && !at;
            skin::Cell(&b.quads,r);
            if(hovered)skin::RowHighlight(&b.quads,r,true);
            wchar_t name[ar::kTextMost]{};
            roomdialog::UnitPlainName(*u,name,ar::kTextMost);
            const HostRule& hr=page_->RuleOfRow(ln.row);
            const Env& e=*page_->EnvOf();
            const bool dim=e.online && e.rulesKnown && hr.listed && !hr.enabled;
            b.Say(name,r.x0+14,r.y0+9,20,dim ? skin::kTextDim : skin::kText,ar::Align::left,at,r.W()-190);
            Tags(b,*u,ln.row,r.x1-10,r.y0+9);
            if(at && region_==0)skin::RowHighlight(&b.quads,r);
            else if(at)detail::Frame(&b.quads,r,skin::kCursor);
        }
        if(top_>0)b.Say(L"\x25B2",(geo::kLineX0+geo::kLineX1)*0.5f,geo::kList.y0-2,16,skin::kTextDim,ar::Align::centre);
        if(top_+geo::kLinesShown<n)
            b.Say(L"\x25BC",(geo::kLineX0+geo::kLineX1)*0.5f,geo::kList.y1-22,16,skin::kTextDim,ar::Align::centre);
    }
    void DrawView(ar::Layer& b,const rm::Unit& u,bool shown) const noexcept {
        const Env& e=*page_->EnvOf();
        const skin::Rect& v=geo::kView3D;
        const float x=v.x0+42,w=v.W()-60;
        CalloutSpot s[kCalloutSpotsMost];
        const int spots=Spots(u,s);
        bool anchored=spots>0;
        for(int k=0;k<spots;++k)anchored=anchored && s[k].anchored;
        bool there=false;
        const bool model=VehicleModelOf(e,u,nullptr,&there);
        const bool crewShown=ItemAt(u).kind==It::crew;
        Tx caption=Tx::armoryHpOnModel;
        if(!preview_ || !e.previewOn)caption=Tx::spPreviewOff;
        else if(!shown)caption=model && !there ? Tx::spNotGenerated : Tx::armoryHpNoModel;
        else if(crewShown)caption=Tx::armoryHpNoModel;
        else if(rm::IsTank(u))caption=Tx::spPylonsOffModel;
        else if(spots>0 && !anchored)caption=Tx::armoryHpSchematic;
        else if(spots==0)caption=Tx::armoryHpListed;
        if(!(shown && crewShown))
            b.Say(hudtext::Tr(caption),x,v.y0+10,20,caption==Tx::armoryHpOnModel ? skin::kText : skin::kTextDim,
                  ar::Align::left,false,w);
        if(shown){
            detail::Frame(&b.quads,geo::kHole,skin::CellEdge());
            // Amber corner pill when showing base fallback model while edited variant builds in background
            if(page_->ModelPending(pos_)){
                const skin::Rect badge{geo::kHole.x1-310,geo::kHole.y0+10,geo::kHole.x1-10,geo::kHole.y0+42};
                b.quads.Box(badge,0xE8382808u);
                detail::Frame(&b.quads,badge,0xFFF0C010u,1.5f);
                b.Say(L"\x914D\x7F6E\x5DF2\x6539 \x00B7 \x540E\x53F0\x751F\x6210\x6A21\x578B\x4E2D",
                      (badge.x0+badge.x1)*0.5f,badge.y0+7,16,0xFFF5D060u,ar::Align::centre,true,badge.W()-12);
            }
            static constexpr Tx kCams[rp::kCameraPresetCount]={Tx::spCamFree,Tx::spCamFront,Tx::spCamSide,Tx::spCamTop,
                                                               Tx::spCamClose};
            for(int c=0;c<rp::kCameraPresetCount;++c){
                const skin::Rect r=CamButton(c,geo::kHole);
                const bool at=c==vp_.CameraIndex();
                skin::Pill(&b.quads,r,at,at,hoverKnown_ && r.Contains(hoverX_,hoverY_));
                b.Say(hudtext::Tr(kCams[c]),(r.x0+r.x1)*0.5f,r.y0+6,17,skin::TextOn(at),ar::Align::centre,at,r.W()-8);
            }
        }
        if(shown && crewShown)return;
        const ItemRef at=ItemAt(u);
        const bool mech=rm::IsMech(u);
        for(int k=0;k<spots;++k){
            const bool sel=region_>=1 && at.kind==(mech ? It::mech : It::pylon) && at.row==s[k].row;
            const std::uint32_t c=sel ? skin::kCursor : skin::CellEdge();
            const skin::Rect& r=s[k].box;
            if(s[k].anchored){
                const float ex=r.x0<(geo::kHole.x0+geo::kHole.x1)*0.5f ? r.x1 : r.x0;
                detail::Leader(&b.quads,ex,(r.y0+r.y1)*0.5f,s[k].ax,s[k].ay,sel ? 2.5f : 1.5f,c);
                b.quads.Box(skin::Rect{s[k].ax-14,s[k].ay-14,s[k].ax+14,s[k].ay+14},sel ? skin::kCursor : 0xE0141310u);
                detail::Frame(&b.quads,skin::Rect{s[k].ax-14,s[k].ay-14,s[k].ax+14,s[k].ay+14},c);
                wchar_t num[ar::kTextMost];
                detail::Put(num,L"%d",mech ? k+1 : s[k].row);
                b.Say(num,s[k].ax,s[k].ay-11,18,sel ? skin::kTextDark : skin::kText,ar::Align::centre,true);
            }
            b.quads.Box(r,0xC0141310u);
            detail::Frame(&b.quads,r,c,sel ? 3.f : 1.f);
            wchar_t t[ar::kTextMost];
            if(mech)detail::Put(t,L"%d %ls\xFF1A%ls",k+1,roomdialog::PartsRowName(u.body,s[k].row),
                                roomdialog::PartsValueName(u.vehicle,s[k].row));
            else {
                const int i=s[k].row-1;
                detail::Put(t,L"#%d %ls \x00D7%d",i+1,roomdialog::StoreName(u.vehicle.store[i]),kRoundCounts[u.vehicle.rounds[i]&0xF]);
            }
            b.Say(t,r.x0+8,r.y0+(r.H()-20)*0.5f,mech ? 18.f : 16.f,skin::kText,ar::Align::left,false,r.W()-16);
        }
    }
    void DrawWeight(ar::Layer& b,const rm::Unit& u) const noexcept {
        const int budget=rm::UnitBudgetKg(u),mass=rm::UnitMassKg(u);
        if(rm::IsCrewUnit(u) || rm::IsParts(u) || budget<=0)return;
        const skin::Rect& p=geo::kWeight;
        skin::PanelSolid(&b.quads,p);
        wchar_t t[ar::kTextMost];
        const int remain=budget-mass;
        detail::Put(t,L"%ls  (\x5269\x4F59 %d kg)",hudtext::Tr(Tx::armoryHpLoad),remain>0 ? remain : 0);
        // Format mass/budget into armoryHpLoad first
        wchar_t base[ar::kTextMost];
        detail::Put(base,hudtext::Tr(Tx::armoryHpLoad),mass,budget);
        detail::Put(t,L"%ls  \x00B7  \x5269\x4F59 %d kg",base,remain>0 ? remain : 0);
        const bool over=mass>budget;
        b.Say(t,p.x0+20,p.y0+14,20,over ? ar::kStatusWarn : skin::kText,ar::Align::left,true,p.W()-240);
        // Explicit cap reason right-aligned when cannot add pylon
        if(!rm::CanAddPylon(u)){
            const wchar_t* reason=u.vehicle.count>=kPylonsMost
                ? L"\x6302\x67B6\x5DF2\x6EE1 (\x4E0A\x9650 8)"
                : L"\x5269\x4F59\x8F7D\x91CD\x4E0D\x8DB3";
            b.Say(reason,p.x1-20,p.y0+16,18,ar::kStatusWarn,ar::Align::right,true,220);
        }
        // Segmented weight bar (each pylon gets its proportional colored segment)
        const skin::Rect bar{p.x0+20,p.y0+56,p.x1-20,p.y0+86};
        b.quads.Box(bar,skin::CellFill());
        static constexpr std::uint32_t kSegCol[8]={
            0xFFE8A430u,0xFF56B4E9u,0xFF6CC070u,0xFFE07A5Fu,0xFFB48EEAu,0xFFF0D040u,0xFF4ECDC4u,0xFFFF6B6Bu};
        if(u.vehicle.count>0 && budget>0){
            float xCur=bar.x0;
            const ItemRef at=ItemAt(u);
            for(int i=0;i<u.vehicle.count && xCur<bar.x1;++i){
                const StoreSpec* sp=LoadSpecOf(u.vehicle.store[i]);
                const std::int32_t rnds=kRoundCounts[u.vehicle.rounds[i]&0xF];
                const float wkg=sp ? burden::HolderLoad(*sp,rnds,rnds).kg : 0.f;
                const float segW=bar.W()*wkg/static_cast<float>(budget);
                const float xEnd=(xCur+segW)<bar.x1 ? (xCur+segW) : bar.x1;
                const bool sel=region_>=1 && at.kind==It::pylon && at.row==i+1;
                b.quads.Box(skin::Rect{xCur,bar.y0,xEnd-1.5f>xCur ? xEnd-1.5f : xEnd,bar.y1},
                            over ? ar::kStatusWarn : kSegCol[i%8]);
                if(sel)detail::Frame(&b.quads,skin::Rect{xCur,bar.y0-2,xEnd,bar.y1+2},0xFFFFFFFFu,2.f);
                xCur=xEnd;
            }
        }
        detail::Frame(&b.quads,bar,skin::CellEdge());
    }
    ItemRef ItemAt(const rm::Unit& u) const noexcept { return VehicleEdit::ItemOf(u,pos_.item); }
    void DrawDetails(ar::Layer& b,const rm::Unit& u) const noexcept {
        const skin::Rect& d=geo::kDetails;
        skin::PanelSolid(&b.quads,d);
        const float x=d.x0+24,w=d.W()-44;
        wchar_t headName[ar::kTextMost]{};
        if(const wchar_t* equipment=roomdialog::PartsEquipmentName(u.body))
            ar::CopyText(headName,ar::kTextMost,equipment);
        else roomdialog::UnitPlainName(u,headName,ar::kTextMost);
        b.Say(headName,x,d.y0+16,24,skin::kText,ar::Align::left,true,w);
        Tags(b,u,pos_.row,d.x1-16,d.y0+50);
        const Env& e=*page_->EnvOf();
        if(e.online){
            wchar_t rule[ar::kTextMost]{};
            bool refused=false;
            RuleText(e,page_->RuleOfRow(pos_.row),rule,ar::kTextMost,&refused);
            b.Say(rule,x,d.y1-64,19,refused ? kRuleOffColour : skin::kText,ar::Align::left,true,w);
            b.Say(hudtext::Tr(e.host ? Tx::spHostRules : Tx::spGuestRules),x,d.y1-36,15,skin::kTextDim,ar::Align::left,
                  false,w);
        }
        CalloutSpot s[kCalloutSpotsMost];
        const int spots=Spots(u,s);
        const int items=Items();
        for(int i=itemTop_;i<items && i<itemTop_+geo::kItemsShown;++i){
            const skin::Rect r=geo::Item(i-itemTop_);
            ar::Pos p=pos_;
            p.item=i;p.field=0;
            ar::Line l;
            page_->ItemLine(p,&l);
            const bool at=region_>=1 && pos_.item==i;
            skin::Cell(&b.quads,r);
            wchar_t label[ar::kTextMost];
            const int number=rm::IsMech(u) ? NumberOf(s,spots,i) : 0;
            if(number>0)detail::Put(label,L"%d  %ls",number,l.label);
            else ar::CopyText(label,ar::kTextMost,l.label);
            b.Say(label,r.x0+12,r.y0+9,19,l.dim ? skin::kTextDim : skin::kText,ar::Align::left,at,r.W()-140);
            if(l.chip)b.quads.Box(skin::Rect{r.x1-136,r.y0+8,r.x1-110,r.y0+32},l.chip);
            if(l.value[0])b.Say(l.value,r.x1-12,r.y0+10,19,skin::kTextDim,ar::Align::right,false,100);
            if(at && region_==1)skin::RowHighlight(&b.quads,r);
            else if(at)detail::Frame(&b.quads,r,skin::kCursor);
        }
        if(region_<1)return;
        // Quick Pylon Duplicate / Delete bar when on a pylon item
        if(ItemAt(u).kind==It::pylon){
            const bool canDup=rm::CanAddPylon(u);
            skin::Pill(&b.quads,geo::kBtnDupPylon,canDup ? uiskin::State::normal : uiskin::State::disable,false,canDup && hoverKnown_ && geo::kBtnDupPylon.Contains(hoverX_,hoverY_));
            b.Say(L"\x590D\x5236\x6302\x67B6",(geo::kBtnDupPylon.x0+geo::kBtnDupPylon.x1)*0.5f,geo::kBtnDupPylon.y0+7,18,
                  canDup ? skin::kText : skin::kTextDim,ar::Align::centre,true);
            skin::Pill(&b.quads,geo::kBtnDelPylon,uiskin::State::normal,false,hoverKnown_ && geo::kBtnDelPylon.Contains(hoverX_,hoverY_));
            b.Say(L"\x79FB\x9664\x6302\x67B6 (Del)",(geo::kBtnDelPylon.x0+geo::kBtnDelPylon.x1)*0.5f,geo::kBtnDelPylon.y0+7,18,
                  ar::kStatusWarn,ar::Align::centre,true);
        }
        const int fields=Fields();
        for(int f=0;f<fields;++f){
            const skin::Rect r=geo::Field(f);
            ar::Pos p=pos_;
            p.field=f;
            ar::Line l;
            page_->FieldLine(p,&l);
            const bool at=region_==2 && pos_.field==f;
            skin::Cell(&b.quads,r);
            if(l.acts){
                b.Say(l.label,(r.x0+r.x1)*0.5f,r.y0+12,20,l.dim ? skin::kTextDim : skin::kText,ar::Align::centre,at,r.W()-24);
            }else{
                b.Say(l.label,r.x0+12,r.y0+12,19,skin::kTextDim,ar::Align::left,false,150);
                wchar_t value[ar::kTextMost];
                if(l.steps)detail::Put(value,L"\x25C0  %ls  \x25B6",l.value);
                else ar::CopyText(value,ar::kTextMost,l.value);
                if(l.chip)b.quads.Box(skin::Rect{r.x0+160,r.y0+10,r.x0+186,r.y0+36},l.chip);
                b.Say(value,r.x1-12,r.y0+12,19,skin::kText,ar::Align::right,at,r.W()-210);
            }
            if(at)skin::RowHighlight(&b.quads,r);
        }
    }
};

// The hub's vehicle cards: VehicleEdit's units.
class VehicleCards final : public nav::Cards {
public:
    explicit VehicleCards(const VehicleEdit* edit=nullptr) noexcept : edit_(edit) {}
    void Attach(const VehicleEdit* edit) noexcept { edit_=edit; }
    int Count(int) const noexcept override { return edit_ ? edit_->Rows() : 0; }
    void CardLine(int,int row,ar::Line* out) const noexcept override { if(edit_)edit_->RowLine(row,out); }
private:
    const VehicleEdit* edit_=nullptr;
};

}  // namespace crew::supportpages::hardpointview
