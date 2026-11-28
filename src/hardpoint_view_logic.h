#pragma once
// 整备的「载具 / 机甲」抽屉（设计稿 Vehicle.dc.html）：左边分组列表（机甲单独放最前，不再藏在「我召唤的·机甲」里；我召唤的、
// 战机、地面载具、乘员；已改 / 本房间禁用标记），中间 3D 与挂点图（挂点位置用 menu_callouts 的骨骼投影，按编号标在模型上；
// 投影不到时机甲按位置示意、战机列在右边，并写明），下面载重条，右边这台的挂点 / 项目列表（编号与图上一致）和所选项的字段。
// 数据与规则全在 support_edit_logic.h 的 VehicleEdit（项目、字段、编辑、保存批次、3D 规格、CalloutSpots、联机时开房者规则），
// 这里只是抽屉的光标、3D 视口（Viewport）与画面；标题区是 armory_nav.h 的 DrawHeading。
//
// 键位（抽屉外壳 armory_nav.h 管预设、Ctrl+Z、出击、关闭）：
//   列表   ↑↓ / W S / 滚轮 选载具，→ / A 进挂点列表，LB RB / Q E 跳分组
//   挂点   ↑↓ 选，A：有字段进字段、否则执行（＋添加挂架 / 恢复默认 / 改装），← / B 回列表
//   字段   ↑↓ 选，← → / 滚轮改，A 执行（移除），B 回挂点
//   LT RT / Z C / 点击 换镜头；拖动 / 右摇杆转、滚轮（在 3D 上）缩放（Viewport::Look）；点图上的挂点选中它
//   B / Esc 在列表上关抽屉
#include "armory_nav.h"
#include "support_edit_logic.h"

namespace crew::supportpages::hardpointview {
namespace nav=crew::armory::nav;

enum Group : int { kGroupMech, kGroupOwn, kGroupJets, kGroupGround, kGroupCrew, kGroups };
// The list's group of unit `u`: the mech first (promoted out of 我召唤的), the player's own summons, the jets, the ground
// vehicles (the tanks), the crews.
inline int GroupOf(const rm::Unit& u) noexcept {
    if(rm::IsMech(u))return kGroupMech;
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
inline constexpr skin::Rect kList{48,112,560,1000};
inline constexpr float kLineX0=64,kLineX1=544,kLineY0=128,kLinePitch=46,kLineH=42;
inline constexpr int kLinesShown=18;
inline constexpr skin::Rect kView3D{584,112,1344,864};
inline constexpr skin::Rect kHole{592,152,1336,856};
inline constexpr skin::Rect kWeight{584,880,1344,1000};
inline constexpr skin::Rect kDetails{1368,112,1872,1000};
inline constexpr float kItemX0=1384,kItemX1=1856,kItemY0=200,kItemPitch=50,kItemH=46;
inline constexpr float kFieldY0=680,kFieldPitch=54,kFieldH=50;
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
        vp_.area=geo::kHole;   // the view's Look and the runtime's placement use this drawer's 3D panel
    }
    // The 3D viewport (its camera, 自由 turned by hand, the panel it shows in): the runtime places the model by it.
    const Viewport& View() const noexcept { return vp_; }
    // The cursor (row: VehicleEdit's unit row; item: its item; field: the item's field while Region() is 2).
    const ar::Pos& At() const noexcept { return pos_; }
    const ar::Pos& PreviewAt() const noexcept { return pos_; }   // what the 3D shows (the crew item: his soldier)
    int Region() const noexcept { return region_; }   // 0 the list, 1 the unit's items, 2 the item's fields
    int Top() const noexcept { return top_; }
    // The list as drawn: each line a group header (row -1, its group) or a unit row.
    struct ListLine { int group=0; int row=-1; };
    int List(ListLine* out,int most) const noexcept {
        int n=0;
        if(!page_)return 0;
        for(int g=0;g<kGroups;++g){
            bool header=false;
            for(int r=0;r<page_->Rows();++r){
                const rm::Unit* u=page_->UnitOfRow(r);
                if(!u || GroupOf(*u)!=g)continue;
                if(!header){if(n<most)out[n]=ListLine{g,-1};++n;header=true;}
                if(n<most)out[n]=ListLine{g,r};
                ++n;
            }
        }
        return n;
    }

    void Open(int row,int) noexcept override {
        pos_=ar::Pos{0,row,0,0};
        region_=0;top_=0;hoverKnown_=false;
        Settle();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        const ar::Input& in=*k.in;
        const bool* press=k.press;
        if(!page_ || page_->Rows()<=0)return false;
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
        if(region_==0){
            if(dy)StepUnit(dy);
            if(wheel && overList)StepUnit(wheel>0 ? -1 : 1);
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
            if(moved)Hover(in.x,in.y);
            if(press[ar::kMouseLeft])took=Click(in.x,in.y) || took;
            Settle();
        }
        return took;
    }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override { return !page_ || page_->Commit(why,cap); }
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
            Caps(hudtext::Tr(Tx::armoryHpHintGroup),L"LB",L"RB",L"Q",L"E"),
            Caps(hudtext::Tr(Tx::armoryUnitHintCam),L"LT",L"RT",L"Z",L"C"),
            Caps(hudtext::Tr(Tx::armoryUnitHintBack),L"B",nullptr,L"Esc",nullptr,true)};
        int n=0;
        for(int i=0;i<5 && n<most;++i)out[n++]=keys[i];
        return n;
    }
    void Build(ar::Layer* base) const noexcept override {
        ar::Layer& b=*base;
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
        wchar_t path[ar::kTextMost]{};
        nav::HeadingPath(hudtext::Tr(Tx::armoryHubTitle),hudtext::Tr(Tx::armoryHpTitle),path,ar::kTextMost);
        nav::DrawHeading(b,geo::kTitleBar,nav::Heading{hudtext::Tr(Tx::armoryHpTitle),path,nullptr,600},true);
        DrawList(b);
        const rm::Unit* u=Unit();
        if(!u)return;
        DrawView(b,*u,shown);
        DrawWeight(b,*u);
        DrawDetails(b,*u);
    }

private:
    VehicleEdit* page_=nullptr;
    Viewport vp_{};
    bool preview_=true;
    ar::Pos pos_{};
    int region_=0,top_=0;
    bool hoverKnown_=false;
    float hoverX_=0,hoverY_=0;

    const rm::Unit* Unit() const noexcept { return page_ ? page_->UnitOfRow(pos_.row) : nullptr; }
    int Items() const noexcept { return page_ ? page_->Items(pos_) : 0; }
    int Fields() const noexcept { return page_ ? page_->Fields(pos_) : 0; }
    int LineOf(int row) const noexcept {
        ListLine l[rm::kMostUnits+kGroups];
        const int n=List(l,rm::kMostUnits+kGroups);
        for(int i=0;i<n;++i)if(l[i].row==row)return i;
        return -1;
    }
    // The next / previous unit in the list's order (headers skipped).
    void StepUnit(int d) noexcept {
        ListLine l[rm::kMostUnits+kGroups];
        const int n=List(l,rm::kMostUnits+kGroups);
        for(int i=LineOf(pos_.row)+d;i>=0 && i<n;i+=d)
            if(l[i].row>=0){SetUnit(l[i].row);return;}
    }
    // The first unit of the next / previous group there is (wrapping).
    void JumpGroup(int d) noexcept {
        ListLine l[rm::kMostUnits+kGroups];
        const int n=List(l,rm::kMostUnits+kGroups);
        const int at=LineOf(pos_.row);
        if(n<=0 || at<0)return;
        int heads[kGroups]{},k=0,mine=0;
        for(int i=0;i<n;++i)if(l[i].row<0){if(i<=at)mine=k;heads[k++]=i;}
        const int to=heads[ar::detail::Wrap(mine+d,k)];
        if(to+1<n)SetUnit(l[to+1].row);
    }
    void SetUnit(int row) noexcept {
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
        // the list scrolled to the cursor
        ListLine l[rm::kMostUnits+kGroups];
        const int n=List(l,rm::kMostUnits+kGroups);
        const int at=LineOf(pos_.row);
        if(at>=0 && at<top_+1)top_=at>0 && l[at-1].row<0 ? at-1 : at;   // its group's header shown with the first
        if(at>=top_+geo::kLinesShown)top_=at-geo::kLinesShown+1;
        top_=ar::detail::Clamp(top_,0,n>geo::kLinesShown ? n-geo::kLinesShown : 0);
    }
    int Spots(const rm::Unit& u,CalloutSpot* s) const noexcept {
        return CalloutSpots(*page_->EnvOf(),u,Hole(nullptr),s,geo::kHole);
    }
    // The hardpoint number item `item` has on the model's map (0: none).
    int NumberOf(const CalloutSpot* s,int spots,int item) const noexcept {
        for(int k=0;k<spots;++k)if(s[k].item==item)return k+1;
        return 0;
    }
    void Hover(float x,float y) noexcept {
        for(int v=0;v<geo::kLinesShown;++v){
            ListLine l[rm::kMostUnits+kGroups];
            const int n=List(l,rm::kMostUnits+kGroups);
            if(top_+v>=n)break;
            if(geo::Line(v).Contains(x,y) && l[top_+v].row>=0){
                if(l[top_+v].row!=pos_.row)SetUnit(l[top_+v].row);
                region_=0;
                return;
            }
        }
        const int items=Items();
        for(int i=0;i<items;++i)if(geo::Item(i).Contains(x,y)){if(pos_.item!=i || region_==0)region_=1;pos_.item=i;return;}
        const int fields=region_>=1 ? Fields() : 0;
        for(int f=0;f<fields;++f)if(geo::Field(f).Contains(x,y)){region_=2;pos_.field=f;return;}
    }
    bool Click(float x,float y) noexcept {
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
        }
        for(int v=0;v<geo::kLinesShown;++v)
            if(geo::Line(v).Contains(x,y)){region_=0;return true;}   // Hover picked it
        const int items=Items();
        for(int i=0;i<items;++i){
            if(!geo::Item(i).Contains(x,y))continue;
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
            else if(l.steps)page_->Step(pos_,x<geo::Field(f).x0+geo::Field(f).W()/2 ? -1 : 1);
            return true;
        }
        return geo::kTitleBar.Contains(x,y) || geo::kDetails.Contains(x,y) || geo::kList.Contains(x,y);
    }

    void Tags(ar::Layer& b,const rm::Unit& u,int row,float x1,float y) const noexcept {
        const Env& e=*page_->EnvOf();
        const HostRule& r=page_->RuleOfRow(row);
        float x=x1;
        if(e.online && e.rulesKnown && r.listed && !r.enabled){
            b.Say(hudtext::Tr(Tx::armoryUnitDisabled),x,y,18,kRuleOffColour,ar::Align::right,true,170);
            x-=180;
        }
        if(rm::UnitChanged(u)){
            b.quads.Box(skin::Rect{x-72,y-2,x,y+24},0xFFF0C010u);
            b.Say(hudtext::Tr(Tx::armoryUnitChanged),x-36,y,18,skin::kTextDark,ar::Align::centre,true,68);
        }
    }
    void DrawList(ar::Layer& b) const noexcept {
        skin::Panel(&b.quads,geo::kList);
        ListLine l[rm::kMostUnits+kGroups];
        const int n=List(l,rm::kMostUnits+kGroups);
        for(int v=0;v<geo::kLinesShown && top_+v<n;++v){
            const ListLine& ln=l[top_+v];
            const skin::Rect r=geo::Line(v);
            if(ln.row<0){
                b.Say(hudtext::Tr(GroupName(ln.group)),r.x0+4,r.y0+12,20,skin::kCursor,ar::Align::left,true,r.W()-8);
                continue;
            }
            const rm::Unit* u=page_->UnitOfRow(ln.row);
            if(!u)continue;
            const bool at=ln.row==pos_.row;
            skin::Cell(&b.quads,r);
            ar::Line line;
            page_->RowLine(ln.row,&line);
            b.Say(line.label,r.x0+14,r.y0+10,22,line.dim ? skin::kTextDim : skin::kText,ar::Align::left,at,r.W()-210);
            Tags(b,*u,ln.row,r.x1-10,r.y0+10);
            if(at && region_==0)skin::Cursor(&b.quads,r);
            else if(at)detail::Frame(&b.quads,r,skin::kCursor);
        }
        if(top_>0)b.Say(L"\x25B2",(geo::kLineX0+geo::kLineX1)/2,geo::kList.y0-2,16,skin::kTextDim,ar::Align::centre);
        if(top_+geo::kLinesShown<n)
            b.Say(L"\x25BC",(geo::kLineX0+geo::kLineX1)/2,geo::kList.y1-22,16,skin::kTextDim,ar::Align::centre);
    }
    void DrawView(ar::Layer& b,const rm::Unit& u,bool shown) const noexcept {
        const Env& e=*page_->EnvOf();
        const skin::Rect& v=geo::kView3D;
        const float x=v.x0+16,w=v.W()-32;
        CalloutSpot s[kCalloutSpotsMost];
        const int spots=Spots(u,s);
        bool anchored=spots>0;
        for(int k=0;k<spots;++k)anchored=anchored && s[k].anchored;
        // the caption: what the 3D and the hardpoint map show
        bool there=false;
        const bool model=VehicleModelOf(e,u,nullptr,&there);
        const bool crewShown=ItemAt(u).kind==It::crew;
        Tx caption=Tx::armoryHpOnModel;
        if(!preview_ || !e.previewOn)caption=Tx::spPreviewOff;
        else if(!shown)caption=model && !there ? Tx::spNotGenerated : Tx::armoryHpNoModel;
        else if(crewShown)caption=Tx::armoryHpNoModel;   // not drawn: the crew's soldier is (his own caption-free view)
        else if(rm::IsTank(u))caption=Tx::spPylonsOffModel;
        else if(spots>0 && !anchored)caption=Tx::armoryHpSchematic;
        else if(spots==0)caption=Tx::armoryHpListed;
        if(!(shown && crewShown))
            b.Say(hudtext::Tr(caption),x,v.y0+10,22,caption==Tx::armoryHpOnModel ? skin::kText : skin::kTextDim,
                  ar::Align::left,false,w);
        if(shown){
            detail::Frame(&b.quads,geo::kHole,skin::kCellEdge);
            static constexpr Tx kCams[rp::kCameraPresetCount]={Tx::spCamFree,Tx::spCamFront,Tx::spCamSide,Tx::spCamTop,
                                                               Tx::spCamClose};
            for(int c=0;c<rp::kCameraPresetCount;++c){
                const skin::Rect r=CamButton(c,geo::kHole);
                const bool at=c==vp_.CameraIndex();
                skin::Tab(&b.quads,r,at);
                b.Say(hudtext::Tr(kCams[c]),(r.x0+r.x1)/2,r.y0+6,20,skin::TextOn(at),ar::Align::centre,false,r.W()-8);
            }
        }
        if(shown && crewShown)return;
        // the hardpoint map: each numbered, a leader from its box to its point on the model
        const ItemRef at=ItemAt(u);
        const bool mech=rm::IsMech(u);
        for(int k=0;k<spots;++k){
            const bool sel=region_>=1 && at.kind==(mech ? It::mech : It::pylon) && at.row==s[k].row;
            const std::uint32_t c=sel ? skin::kCursor : skin::kCellEdge;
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
            if(mech)detail::Put(t,L"%d %ls：%ls",k+1,roomdialog::MechRowName(s[k].row),
                                roomdialog::MechValueName(s[k].row,rm::MechRowValue(u.vehicle.mech,s[k].row)));
            else {
                const int i=s[k].row-1;
                detail::Put(t,L"#%d %ls ×%d",i+1,roomdialog::StoreName(u.vehicle.store[i]),kRoundCounts[u.vehicle.rounds[i]&0xF]);
            }
            b.Say(t,r.x0+8,r.y0+(r.H()-20)*0.5f,mech ? 18.f : 16.f,skin::kText,ar::Align::left,false,r.W()-16);
        }
    }
    void DrawWeight(ar::Layer& b,const rm::Unit& u) const noexcept {
        const int budget=rm::UnitBudgetKg(u),mass=rm::UnitMassKg(u);
        if(rm::IsCrewUnit(u) || rm::IsMech(u) || budget<=0)return;
        const skin::Rect& p=geo::kWeight;
        skin::Panel(&b.quads,p);
        wchar_t t[ar::kTextMost];
        detail::Put(t,hudtext::Tr(Tx::armoryHpLoad),mass,budget);
        const bool over=mass>budget;
        b.Say(t,p.x0+20,p.y0+16,22,over ? ar::kStatusWarn : skin::kText,ar::Align::left,true,p.W()-40);
        const skin::Rect bar{p.x0+20,p.y0+62,p.x1-20,p.y0+90};
        b.quads.Box(bar,skin::kCell);
        const float f=mass<=0 ? 0.f : mass>=budget ? 1.f : static_cast<float>(mass)/static_cast<float>(budget);
        if(f>0)b.quads.Box(skin::Rect{bar.x0,bar.y0,bar.x0+bar.W()*f,bar.y1},over ? ar::kStatusWarn : skin::kCursor);
        detail::Frame(&b.quads,bar,skin::kCellEdge);
    }
    ItemRef ItemAt(const rm::Unit& u) const noexcept { return VehicleEdit::ItemOf(u,pos_.item); }
    void DrawDetails(ar::Layer& b,const rm::Unit& u) const noexcept {
        const skin::Rect& d=geo::kDetails;
        skin::Panel(&b.quads,d);
        const float x=d.x0+16,w=d.W()-32;
        ar::Line head;
        page_->RowLine(pos_.row,&head);
        b.Say(head.label,x,d.y0+18,26,skin::kText,ar::Align::left,true,w);
        Tags(b,u,pos_.row,d.x1-16,d.y0+56);
        // online: the host's rule for this call (read-only; a guest's until the host's word came: waiting)
        const Env& e=*page_->EnvOf();
        if(e.online){
            wchar_t rule[ar::kTextMost]{};
            bool refused=false;
            RuleText(e,page_->RuleOfRow(pos_.row),rule,ar::kTextMost,&refused);
            b.Say(rule,x,d.y1-68,20,refused ? kRuleOffColour : skin::kText,ar::Align::left,true,w);
            b.Say(hudtext::Tr(e.host ? Tx::spHostRules : Tx::spGuestRules),x,d.y1-38,16,skin::kTextDim,ar::Align::left,
                  false,w);
        }
        CalloutSpot s[kCalloutSpotsMost];
        const int spots=Spots(u,s);
        const int items=Items();
        for(int i=0;i<items;++i){
            const skin::Rect r=geo::Item(i);
            ar::Pos p=pos_;
            p.item=i;p.field=0;
            ar::Line l;
            page_->ItemLine(p,&l);
            const bool at=region_>=1 && pos_.item==i;
            skin::Cell(&b.quads,r);
            wchar_t label[ar::kTextMost];
            const int number=rm::IsMech(u) ? NumberOf(s,spots,i) : 0;   // a pylon's own line has its #
            if(number>0)detail::Put(label,L"%d  %ls",number,l.label);
            else ar::CopyText(label,ar::kTextMost,l.label);
            b.Say(label,r.x0+12,r.y0+11,20,l.dim ? skin::kTextDim : skin::kText,ar::Align::left,at,r.W()-140);
            if(l.chip)b.quads.Box(skin::Rect{r.x1-140,r.y0+10,r.x1-112,r.y0+36},l.chip);
            if(l.value[0])b.Say(l.value,r.x1-12,r.y0+12,20,skin::kTextDim,ar::Align::right,false,100);
            if(at && region_==1)skin::Cursor(&b.quads,r);
            else if(at)detail::Frame(&b.quads,r,skin::kCursor);
        }
        if(region_<1)return;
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
                b.Say(l.label,(r.x0+r.x1)/2,r.y0+13,22,l.dim ? skin::kTextDim : skin::kText,ar::Align::centre,at,r.W()-24);
            }else{
                b.Say(l.label,r.x0+12,r.y0+13,20,skin::kTextDim,ar::Align::left,false,150);
                wchar_t value[ar::kTextMost];
                if(l.steps)detail::Put(value,L"\x25C0  %ls  \x25B6",l.value);
                else ar::CopyText(value,ar::kTextMost,l.value);
                if(l.chip)b.quads.Box(skin::Rect{r.x0+160,r.y0+11,r.x0+186,r.y0+37},l.chip);
                b.Say(value,r.x1-12,r.y0+13,20,skin::kText,ar::Align::right,at,r.W()-210);
            }
            if(at)skin::Cursor(&b.quads,r);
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
