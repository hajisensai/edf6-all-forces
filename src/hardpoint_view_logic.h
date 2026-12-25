#pragma once
// 整备 › 载具: left the vehicles by whose they are, middle the picked one with its slots called out, right what it carries;
// a slot opened there lists everything it can hold (docs/plans/design-2026-12-22-armory-ui.md). Data and rules:
// support_edit_logic.h's VehicleEdit.
#include "armory_nav.h"
#include "support_edit_logic.h"
#include <vector>

namespace crew::supportpages::hardpointview {
namespace nav=crew::armory::nav;
namespace ui=crew::armory::ui;

// What the player drives himself, what he calls in by air and on the ground, and the crews' colours (put away until asked).
enum Group : int { kGroupOwn, kGroupJets, kGroupGround, kGroupCrew, kGroups };
inline int GroupOf(const rm::Unit& u) noexcept {
    if(rm::IsCrewUnit(u))return kGroupCrew;
    if(rm::IsParts(u) || (u.key && std::wcsncmp(u.key,L"OWN_",4)==0))return kGroupOwn;
    return rm::IsTank(u) ? kGroupGround : kGroupJets;
}
inline const wchar_t* GroupName(int g) noexcept {
    switch(g){
    case kGroupOwn:return EDF_TR(L"我召唤的载具");
    case kGroupJets:return EDF_TR(L"支援飞机");
    case kGroupGround:return EDF_TR(L"支援地面载具");
    default:return EDF_TR(L"支援乘员配色");
    }
}
// Its name in the list and over the model: the group says whose it is and that a crew is one.
inline const wchar_t* ShortName(const rm::Unit& u) noexcept {
    if(rm::IsParts(u))
        return rm::IsMech(u) ? EDF_TR(L"机甲") : u.body==VehicleBody::crawler ? EDF_TR(L"深渊爬行战车") : EDF_TR(L"地面载具");
    return roomdialog::UnitName(u);
}

namespace geo {
inline constexpr float kLineH=ui::kRow;
inline constexpr int kLinesShown=static_cast<int>(ui::kList.H()/kLineH);
constexpr skin::Rect Line(int v) noexcept { return ui::RowAt(skin::Rect{ui::kList.x0,0,ui::kList.x1-10.f,0},ui::kY0,v,kLineH); }
inline constexpr skin::Rect kView=ui::kStage;
// Right: what it weighs, its items, 添加挂架 and 恢复默认 at the bottom; an item opened, the way back over what it can hold,
// 复制挂架 and 移除挂架 at the bottom.
inline constexpr float kLoadY=ui::kY0+44.f,kButtonH=48.f,kBottom=ui::kY1-kButtonH-12.f;
constexpr float ItemY(bool weighed) noexcept { return weighed ? kLoadY+60.f : ui::kY0+48.f; }
inline constexpr float kItemH=60.f;
constexpr int ItemsShown(bool weighed) noexcept { return static_cast<int>((kBottom-ItemY(weighed))/kItemH); }
constexpr skin::Rect Item(int v,bool weighed) noexcept { return ui::RowAt(skin::Rect{ui::kDetail.x0,0,ui::kDetail.x1-10.f,0},ItemY(weighed),v,kItemH); }
inline constexpr skin::Rect kBack{ui::kDetail.x0,ui::kY0,ui::kDetail.x1,ui::kY0+44.f};
inline constexpr float kPickY=kBack.y1+12.f,kPickH=56.f;
constexpr skin::Rect Pick(int v) noexcept { return ui::RowAt(skin::Rect{ui::kDetail.x0,0,ui::kDetail.x1-10.f,0},kPickY,v,kPickH); }
constexpr int PicksShown(bool buttons) noexcept { return static_cast<int>(((buttons ? kBottom : ui::kY1)-kPickY)/kPickH); }
constexpr skin::Rect Button(int i) noexcept {
    const float w=(ui::kDetail.W()-12.f)*0.5f,x=ui::kDetail.x0+(w+12.f)*static_cast<float>(i);
    return skin::Rect{x,ui::kY1-kButtonH,x+w,ui::kY1};
}
}  // namespace geo

class HardpointView final : public nav::DrawerView {
public:
    enum Id : int { kCameraId=30,kBackId=40,kCopyId,kRemoveId,kRoundsId,kItemId=100,kPrimaryId=400,kSecondaryId=460,kCalloutId=600,kLineId=1000,kPickId=5000 };
    enum Zone : unsigned char { kZoneList,kZoneDetail,kZoneCamera,kZoneCallout };

    void Attach(VehicleEdit* edit,bool preview=true) noexcept {
        page_=edit;preview_=preview;
        BuildList();
        vp_.Place(geo::kView);
    }
    const Viewport& View() const noexcept { return vp_; }
    const ar::Pos& At() const noexcept { return pos_; }
    const ar::Pos& PreviewAt() const noexcept { return pos_; }
    bool Opened() const noexcept { return open_; }    // the right lists what item At().item can hold
    int Top() const noexcept { return top_; }
    int PickTop() const noexcept { return pickTop_; }
    const std::vector<Choice>& Picks() const noexcept { return picks_; }
    struct ListLine { int group=0; int row=-1; };     // row -1: the group's name (kGroups: a gap)
    const std::vector<ListLine>& List() const noexcept { return lines_; }

    void Open(int row,int) noexcept override {
        pos_=ar::Pos{0,row,0,0};
        top_=itemTop_=pickTop_=0;open_=crews_=false;
        BuildList();
        if(LineOf(pos_.row)<0)for(const ListLine& l:lines_)if(l.row>=0){pos_.row=l.row;break;}   // a crew, folded: the first vehicle
        Settle();
        Show(LineOf(pos_.row));
    }
    void Frame(const nav::DrawerKeys& k) noexcept override {
        if(!page_ || page_->Rows()<=0)return;
        Settle();
        if(preview_)vp_.Look(*k.in,Hole(nullptr),page_->StandYaw(),k.free);
        if(const int d=(k.press[ar::kSubNext] ? 1 : 0)-(k.press[ar::kSubPrev] ? 1 : 0))vp_.Cycle(d);
        if(const int d=(k.press[ar::kJumpNext] ? 1 : 0)-(k.press[ar::kJumpPrev] ? 1 : 0))JumpGroup(d);
    }
    void Spots(ar::focus::Spots* out) const noexcept override {
        const rm::Unit* u=Unit();
        if(!u)return;
        for(int v=0;v<geo::kLinesShown && top_+v<static_cast<int>(lines_.size());++v){
            const ListLine& ln=lines_[static_cast<std::size_t>(top_+v)];
            if(ln.row>=0 || ln.group==kGroupCrew)out->Add(kLineId+top_+v,geo::Line(v),kZoneList);
        }
        const bool crew=ItemAt(*u).kind==It::crew && Detail(*u);
        if(Hole(nullptr)){
            vp_.AddCameras(out,kCameraId,kZoneCamera);
            CalloutSpot s[kCalloutSpotsMost];
            const int n=crew ? 0 : Callouts(*u,s);
            for(int k=0;k<n;++k)out->Add(kCalloutId+k,s[k].box,kZoneCallout);
        }
        if(!Detail(*u)){
            const bool weighed=Weighed(*u);
            for(int v=0;v<geo::ItemsShown(weighed) && itemTop_+v<Rows(*u);++v)
                if(Opens(*u,itemTop_+v))out->Add(kItemId+itemTop_+v,geo::Item(v,weighed),kZoneDetail);
            AddButtons(out,*u);
            return;
        }
        if(open_)out->Add(kBackId,geo::kBack,kZoneDetail);
        if(crew){
            const int n=Palettes::Count(page_->MenuOf());
            Palettes::Spots(out,PaletteY(0),n,kPrimaryId,kZoneDetail);
            Palettes::Spots(out,PaletteY(1),n,kSecondaryId,kZoneDetail);
            if(!open_)AddButtons(out,*u);
            return;
        }
        const bool pylon=ItemAt(*u).kind==It::pylon;
        if(pylon)out->Add(kRoundsId,geo::Pick(0),kZoneDetail);
        const int lead=pylon ? 1 : 0;
        for(int v=lead;v<geo::PicksShown(pylon) && pickTop_+v-lead<static_cast<int>(picks_.size());++v){
            const int i=pickTop_+v-lead;
            out->Add(kPickId+i,geo::Pick(v),kZoneDetail,picks_[static_cast<std::size_t>(i)].usable);
        }
        if(pylon){
            out->Add(kCopyId,geo::Button(0),kZoneDetail,rm::CanAddPylon(*u));
            out->Add(kRemoveId,geo::Button(1),kZoneDetail,true,true);
        }
    }
    int Home(int zone) const noexcept override {
        const rm::Unit* u=Unit();
        if(!u)return ar::focus::kNone;
        if(zone==-1 || zone==kZoneList){const int at=LineOf(pos_.row);return at>=0 ? kLineId+at : ar::focus::kNone;}
        return zone==kZoneDetail && !Detail(*u) ? kItemId+pos_.item : ar::focus::kNone;
    }
    void Use(int id,float x,float) noexcept override {
        const rm::Unit* u=Unit();
        if(!u)return;
        if(id>=kPickId)PickRow(id-kPickId);
        else if(id>=kLineId)UseLine(id-kLineId,x<0.f);
        else if(id>=kCalloutId){
            CalloutSpot s[kCalloutSpotsMost];
            if(id-kCalloutId<Callouts(*u,s) && SelectRow(*u,s[id-kCalloutId].row))OpenItem();
        }
        else if(id>=kSecondaryId)page_->SetCrewColour(pos_,false,Palettes::Colour(*page_->MenuOf(),id-kSecondaryId));
        else if(id>=kPrimaryId)page_->SetCrewColour(pos_,true,Palettes::Colour(*page_->MenuOf(),id-kPrimaryId));
        else if(id>=kItemId){
            ar::Pos p=pos_;
            p.item=id-kItemId;
            if(p.item<Rows(*u)){pos_.item=p.item;OpenItem();}
            else page_->Activate(p);   // 添加挂架, 恢复默认
        }
        else if(id==kRoundsId)StepRounds(ui::StepOf(geo::Pick(0),x));
        else if(id==kRemoveId){const int item=pos_.item;page_->DeletePylon(pos_);open_=false;pos_.item=item>0 ? item-1 : 0;want_=kItemId+pos_.item;}
        else if(id==kCopyId){if(page_->DuplicatePylon(pos_))Refill();}
        else if(id==kBackId)CloseItem();
        else if(id>=kCameraId)vp_.SetCamera(id-kCameraId);
        Settle();
    }
    int Arrow(int id,int dx,int dy) noexcept override {
        if(id==kRoundsId && dx){StepRounds(dx);return nav::kStay;}
        if(id>=kPickId){
            if(!dy)return ar::focus::kNone;
            for(int i=id-kPickId+dy;i>=0 && i<static_cast<int>(picks_.size());i+=dy)
                if(picks_[static_cast<std::size_t>(i)].usable){ShowPick(i);return kPickId+i;}
            return ar::focus::kNone;
        }
        if(id>=kLineId){
            if(dx>0)return ar::focus::kNone;
            if(dx<0)return nav::kStay;
            const int n=static_cast<int>(lines_.size());
            for(int i=id-kLineId+dy;i>=0 && i<n;i+=dy)
                if(lines_[static_cast<std::size_t>(i)].row>=0 || lines_[static_cast<std::size_t>(i)].group==kGroupCrew){Show(i);return kLineId+i;}
            return dy<0 ? ar::focus::kNone : nav::kStay;
        }
        if(const rm::Unit* u=Unit();u && dy && id>=kItemId && id<kItemId+Rows(*u))
            for(int i=id-kItemId+dy;i>=0 && i<Rows(*u);i+=dy)if(Opens(*u,i)){ShowItem(i);return kItemId+i;}
        return ar::focus::kNone;
    }
    // The keys on a vehicle's line show it; the mouse passing over does not.
    void Focused(int id,bool byKey) noexcept override {
        if(byKey && id>=kLineId && id<kPickId){
            const int row=lines_[static_cast<std::size_t>(id-kLineId)].row;
            if(row>=0)SetUnit(row);
        }else if(const rm::Unit* u=Unit();u && !open_ && id>=kItemId && id<kItemId+Rows(*u))pos_.item=id-kItemId;
    }
    int Back(int id) noexcept override {
        if(open_){CloseItem();return nav::kStay;}
        if(id>=kItemId && id<kLineId){const int at=LineOf(pos_.row);if(at>=0){Show(at);return kLineId+at;}}
        return nav::kNoBack;
    }
    const wchar_t* BackWord(int id) const noexcept override { return open_ || (id>=kItemId && id<kLineId) ? EDF_TR(L"返回") : nullptr; }
    int TakeFocus() noexcept override { const int f=want_;want_=ar::focus::kNone;return f; }
    void Ask(int id,wchar_t* text,std::size_t cap,const wchar_t** verb) const noexcept override {
        const rm::Unit* u=Unit();
        if(!u)return;
        if(id==kRemoveId){_snwprintf_s(text,cap,_TRUNCATE,EDF_TR(L"移除挂架 %d？"),ItemAt(*u).row);*verb=EDF_TR(L"移除");}
        else{_snwprintf_s(text,cap,_TRUNCATE,EDF_TR(L"「%ls」恢复默认？"),ShortName(*u));*verb=hudtext::Tr(Tx::spReset);}
    }
    int DeleteKey(int id) const noexcept override {
        const rm::Unit* u=Unit();
        const bool there=(id>=kBackId && id<=kRoundsId) || id>=kPickId;   // on the open pylon's side
        return u && open_ && there && ItemAt(*u).kind==It::pylon ? kRemoveId : ar::focus::kNone;
    }
    void Wheel(float x,float y,int n) noexcept override {
        const rm::Unit* u=Unit();
        if(!u)return;
        if(ui::kList.Contains(x,y))top_=Clamped(top_-n,static_cast<int>(lines_.size()),geo::kLinesShown);
        else if(!ui::kDetail.Contains(x,y))return;
        else if(!Detail(*u))itemTop_=Clamped(itemTop_-n,Rows(*u),geo::ItemsShown(Weighed(*u)));
        else pickTop_=Clamped(pickTop_-n,static_cast<int>(picks_.size()),PicksShown());
    }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override { return !page_ || page_->Commit(why,cap); }
    bool HasPendingEdits() const noexcept override { return page_ && page_->Pending(); }
    bool Hole(skin::Rect* out) const noexcept override {
        const Env* e=page_ ? page_->EnvOf() : nullptr;
        if(!preview_ || !e || !e->previewOn || !page_->PreviewOf(pos_,nullptr))return false;
        if(out)*out=vp_.area;
        return true;
    }
    const wchar_t* Verb(int id) const noexcept override {
        if(id>=kPickId)return picks_[static_cast<std::size_t>(id-kPickId)].current ? nullptr : EDF_TR(L"装上");
        if(id>=kLineId)return lines_[static_cast<std::size_t>(id-kLineId)].row>=0 ? EDF_TR(L"配置") : crews_ ? EDF_TR(L"收起") : EDF_TR(L"展开");
        if(id>=kCalloutId)return EDF_TR(L"更换");
        if(id==kCameraId+vp_.CameraIndex())return nullptr;
        if(id>=kPrimaryId){
            const bool first=id<kSecondaryId;
            return Unit() && Palettes::Colour(*page_->MenuOf(),id-(first ? kPrimaryId : kSecondaryId))==CrewNow(*Unit(),first) ? nullptr : EDF_TR(L"选择");
        }
        if(const rm::Unit* u=Unit();u && id>=kItemId){
            const It k=VehicleEdit::ItemOf(*u,id-kItemId).kind;
            return k==It::reset ? hudtext::Tr(Tx::spReset) : k==It::addPylon ? EDF_TR(L"添加") : EDF_TR(L"更换");
        }
        return id==kBackId ? EDF_TR(L"返回") : id==kRemoveId ? EDF_TR(L"移除") : id==kCopyId ? EDF_TR(L"复制") : id==kRoundsId ? nullptr : EDF_TR(L"选择");
    }
    bool Steps(int id) const noexcept override { return id==kRoundsId; }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        int n=0;
        if(!Unit())return 0;
        if(n<most)out[n++]=Caps(EDF_TR(L"换类别"),nullptr,nullptr,L"PgUp",L"PgDn");
        if(n<most && Hole(nullptr))out[n++]=Caps(hudtext::Tr(Tx::armoryUnitHintCam),L"LT",L"RT",L"Z",L"C");
        return n;
    }
    void Build(ar::Layer* base,const ar::focus::Focus& f) const noexcept override {
        ar::Layer& b=*base;
        const rm::Unit* u=Unit();
        DrawStage(b,u,f);
        DrawList(b,f);
        if(!u)return;
        if(!Detail(*u))DrawItems(b,*u,f);
        else if(ItemAt(*u).kind==It::crew)DrawCrew(b,*u,f);
        else DrawPicks(b,*u,f);
    }

private:
    VehicleEdit* page_=nullptr;
    std::vector<ListLine> lines_;
    std::vector<Choice> picks_;   // what the open item can hold
    Viewport vp_{};
    bool preview_=true,open_=false,crews_=false;   // crews_: their group unfolded
    ar::Pos pos_{};
    int top_=0,itemTop_=0,pickTop_=0,want_=ar::focus::kNone;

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
                if(!header){if(g==kGroupCrew && !lines_.empty())lines_.push_back({kGroups,-1});lines_.push_back({g,-1});header=true;}
                if(g!=kGroupCrew || crews_)lines_.push_back({g,r});
            }
        }
    }
    static int Clamped(int top,int n,int shown) noexcept { return ar::detail::Clamp(top,0,n>shown ? n-shown : 0); }
    const rm::Unit* Unit() const noexcept { return page_ ? page_->UnitOfRow(pos_.row) : nullptr; }
    ItemRef ItemAt(const rm::Unit& u) const noexcept { return VehicleEdit::ItemOf(u,pos_.item); }
    // The items that are rows (添加挂架 and 恢复默认, after them, are buttons).
    static int Rows(const rm::Unit& u) noexcept { return VehicleEdit::ItemsOf(u,nullptr)-(rm::IsCrewUnit(u) || rm::IsParts(u) ? 1 : 2); }
    static bool Opens(const rm::Unit& u,int item) noexcept {
        const It k=VehicleEdit::ItemOf(u,item).kind;
        return k==It::pylon || k==It::mech || k==It::crew || (k==It::gun && rm::IsTank(u));
    }
    static int FirstOpen(const rm::Unit& u) noexcept {
        for(int i=0;i<Rows(u);++i)if(Opens(u,i))return i;
        return 0;
    }
    // The right shows one item's choices: opened, or a crew's colours, the only thing it has.
    bool Detail(const rm::Unit& u) const noexcept { return open_ || rm::IsCrewUnit(u); }
    float PaletteY(int which) const noexcept {
        return geo::kPickY+static_cast<float>(which)*(Palettes::Height(Palettes::Count(page_->MenuOf()))+6.f);
    }
    void AddButtons(ar::focus::Spots* out,const rm::Unit& u) const noexcept {
        const int rows=Rows(u);
        if(VehicleEdit::ItemOf(u,rows).kind==It::addPylon){
            out->Add(kItemId+rows,geo::Button(0),kZoneDetail,rm::CanAddPylon(u));
            out->Add(kItemId+rows+1,geo::Button(1),kZoneDetail,VehicleEdit::CanReset(u),true);
        }else out->Add(kItemId+rows,geo::Button(1),kZoneDetail,VehicleEdit::CanReset(u),true);
    }
    // The crew's colour as set (its default in force: none of the swatches).
    static std::int32_t CrewNow(const rm::Unit& u,bool primary) noexcept {
        return !u.crew.set ? INT32_MIN : primary ? u.crew.look.primary : u.crew.look.secondary;
    }
    int LineOf(int row) const noexcept {
        for(int i=0;i<static_cast<int>(lines_.size());++i)if(lines_[static_cast<std::size_t>(i)].row==row)return i;
        return -1;
    }
    void Show(int line) noexcept {
        if(line<0)return;
        const int n=static_cast<int>(lines_.size());
        top_=ui::Scrolled(top_,line,geo::kLinesShown,n);
        if(line>0 && line-1<top_ && lines_[static_cast<std::size_t>(line)-1].row<0)top_=line-1;   // its group's name with the first
    }
    void ShowItem(int i) noexcept {
        const rm::Unit* u=Unit();
        if(u)itemTop_=ui::Scrolled(itemTop_,i,geo::ItemsShown(Weighed(*u)),Rows(*u));
    }
    int PicksShown() const noexcept { const rm::Unit* u=Unit();const bool pylon=u && ItemAt(*u).kind==It::pylon;return geo::PicksShown(pylon)-(pylon ? 1 : 0); }
    void ShowPick(int i) noexcept { pickTop_=ui::Scrolled(pickTop_,i,PicksShown(),static_cast<int>(picks_.size())); }
    void JumpGroup(int d) noexcept {
        const int n=static_cast<int>(lines_.size()),at=LineOf(pos_.row);
        int heads[kGroups]{},k=0,mine=0;
        for(int i=0;i+1<n;++i)if(lines_[static_cast<std::size_t>(i)].row<0 && lines_[static_cast<std::size_t>(i)+1].row>=0){if(i<=at)mine=k;heads[k++]=i;}
        if(!k)return;
        const int to=heads[ar::detail::Wrap(mine+d,k)]+1;
        SetUnit(lines_[static_cast<std::size_t>(to)].row);
        Show(to);
        want_=kLineId+to;
    }
    void SetUnit(int row) noexcept {
        if(row==pos_.row)return;
        pos_=ar::Pos{0,row,0,0};
        open_=false;itemTop_=0;
        Settle();
    }
    void UseLine(int line,bool byKey) noexcept {
        const ListLine ln=lines_[static_cast<std::size_t>(line)];
        if(ln.row<0){   // unfolded: as much of it as fits, its name still there
            crews_=!crews_;
            BuildList();
            if(crews_){const int last=static_cast<int>(lines_.size())-1,fits=line+geo::kLinesShown-1;Show(last<fits ? last : fits);}
            Show(line);
            return;
        }
        SetUnit(ln.row);
        const rm::Unit* u=Unit();
        if(byKey && u && open_)ToOpened();
        else if(byKey && u)want_=rm::IsCrewUnit(*u) ? kPrimaryId : kItemId+FirstOpen(*u);
    }
    static bool Weighed(const rm::Unit& u) noexcept { return !rm::IsCrewUnit(u) && !rm::IsParts(u) && rm::UnitBudgetKg(u)>0; }
    void Settle() noexcept {
        if(!page_ || page_->Rows()<=0){pos_=ar::Pos{};open_=false;top_=0;return;}
        pos_.row=ar::detail::Clamp(pos_.row,0,page_->Rows()-1);
        pos_.field=0;
        vp_.Place(geo::kView);
        const rm::Unit* u=Unit();
        const int rows=u ? Rows(*u) : 0;
        if(pos_.item>=rows || !u || !Opens(*u,pos_.item)){pos_.item=u ? FirstOpen(*u) : 0;open_=false;}
        if(u)itemTop_=Clamped(itemTop_,rows,geo::ItemsShown(Weighed(*u)));
        if(open_)Refill();   // a preset may have changed what is in it
        top_=Clamped(top_,static_cast<int>(lines_.size()),geo::kLinesShown);
    }
    int Callouts(const rm::Unit& u,CalloutSpot* s) const noexcept { return CalloutSpots(*page_->EnvOf(),u,Hole(nullptr),s,vp_.area); }

    void Refill() { page_->Choices(pos_,&picks_);pickTop_=Clamped(pickTop_,static_cast<int>(picks_.size()),PicksShown()); }
    void OpenItem() {
        open_=true;pickTop_=0;
        Refill();
        ToOpened();
    }
    // The focus on what the open item holds.
    void ToOpened() {
        const rm::Unit* u=Unit();
        if(u && ItemAt(*u).kind==It::crew){want_=kPrimaryId;return;}
        want_=kBackId;
        for(std::size_t i=0;i<picks_.size();++i)if(picks_[i].current){ShowPick(static_cast<int>(i));want_=kPickId+static_cast<int>(i);}
    }
    void CloseItem() noexcept { open_=false;ShowItem(pos_.item);want_=kItemId+pos_.item; }
    void StepRounds(int d) noexcept {
        if(!d)return;
        ar::Pos p=pos_;
        p.field=1;
        page_->Step(p,d);
    }
    void PickRow(int i) {
        if(i<0 || i>=static_cast<int>(picks_.size()))return;
        page_->Pick(pos_,picks_[static_cast<std::size_t>(i)]);
        Refill();
    }
    // The item that edits room_menu.h row `row`.
    bool SelectRow(const rm::Unit& u,int row) noexcept {
        ItemRef all[rm::kPartsFields+kPylonsMost+4];
        const int n=VehicleEdit::ItemsOf(u,all);
        for(int i=0;i<n;++i)if((all[i].kind==It::mech || all[i].kind==It::pylon) && all[i].row==row){pos_.item=i;return true;}
        return false;
    }

    void DrawList(ar::Layer& b,const ar::focus::Focus& f) const noexcept {
        if(!page_)return;
        const Env& e=*page_->EnvOf();
        const int n=static_cast<int>(lines_.size());
        for(int v=0;v<geo::kLinesShown && top_+v<n;++v){
            const ListLine& ln=lines_[static_cast<std::size_t>(top_+v)];
            const skin::Rect r=geo::Line(v);
            if(ln.group==kGroups)continue;
            const ar::focus::Look look=f.Of(kLineId+top_+v);
            if(ln.row<0 && ln.group!=kGroupCrew){   // low in its line: the space over it parts the groups
                ui::Section(b,r.x0,r.x1,r.y0+9.f,GroupName(ln.group));
                continue;
            }
            if(ln.row<0){
                const skin::Rect q{r.x0,r.y0+2.f,r.x1,r.y1-2.f};
                ui::Button(b,q,nullptr,ui::Kind::ghost,look);
                if(crews_)b.quads.Add(r.x0+14.f,ui::MidY(r)-3.f,r.x0+26.f,ui::MidY(r)-3.f,r.x0+20.f,ui::MidY(r)+5.f,r.x0+20.f,ui::MidY(r)+5.f,skin::kText,skin::kText,skin::kText,skin::kText);
                else ui::Arrow(b,r.x0+20.f,ui::MidY(r),true,skin::kText,6.f);
                ui::Say(b,GroupName(ln.group),r.x0+40.f,ui::MidY(r),ui::kLabel,skin::kText,ar::Align::left,r.W()-60.f);
                continue;
            }
            const rm::Unit* u=page_->UnitOfRow(ln.row);
            if(!u)continue;
            ui::RowFill(b,r,look,ln.row==pos_.row);
            const HostRule& rule=page_->RuleOfRow(ln.row);
            const bool off=e.online && e.rulesKnown && rule.listed && !rule.enabled;
            const wchar_t* tag=off ? hudtext::Tr(Tx::armoryUnitDisabled) : VehicleEdit::CanReset(*u) ? EDF_TR(L"自定义") : nullptr;
            const int right=tag ? ui::Say(b,tag,r.x1-14.f,ui::MidY(r),ui::kSmall,off ? ui::kBad : ui::kAmber,ar::Align::right,150.f) : -1;
            b.GiveWay(ui::Say(b,ShortName(*u),r.x0+ui::kPad,ui::MidY(r),ui::kBody,off && !look.focus ? ui::kOff : skin::kText,ar::Align::left,r.W()-34.f),right,12.f);
        }
        ui::ScrollBar(b,skin::Rect{ui::kList.x1-4.f,ui::kY0,ui::kList.x1,ui::kY0+geo::kLineH*static_cast<float>(geo::kLinesShown)},
                      top_,geo::kLinesShown,n);
    }
    void DrawStage(ar::Layer& b,const rm::Unit* u,const ar::focus::Focus& f) const noexcept {
        const bool shown=u && Hole(nullptr);
        const Env* e=page_ ? page_->EnvOf() : nullptr;
        if(!u || !e){vp_.Draw(b,false,L"");return;}
        bool there=false,refused=false;
        const bool model=VehicleModelOf(*e,*u,nullptr,&there),crew=ItemAt(*u).kind==It::crew && Detail(*u);
        vp_.Draw(b,shown,hudtext::Tr(!preview_ || !e->previewOn ? Tx::spPreviewOff : model && !there ? Tx::spNotGenerated : Tx::armoryHpNoModel));
        wchar_t rule[ar::kTextMost]{};
        if(e->online)RuleText(*e,page_->RuleOfRow(pos_.row),rule,ar::kTextMost,&refused);
        const bool pending=shown && page_->ModelPending(pos_);
        vp_.Title(b,ShortName(*u),pending ? EDF_TR(L"模型生成中，先显示原来的外形") : nullptr,rule,refused);
        if(!shown)return;
        vp_.DrawCameras(b,f,kCameraId);
        if(crew)return;
        CalloutSpot s[kCalloutSpotsMost];
        const int spots=Callouts(*u,s);
        const ItemRef at=ItemAt(*u);
        const bool mech=rm::IsMech(*u);
        for(int k=0;k<spots;++k){
            const ar::focus::Look look=f.Of(kCalloutId+k);
            const bool sel=look.focus || (open_ && at.kind==(mech ? It::mech : It::pylon) && at.row==s[k].row);
            if(!s[k].anchored)continue;
            const std::uint32_t c=look.focus ? skin::kCursor : sel ? skin::kText : 0xA0FFFFFFu;
            detail::Leader(&b.quads,s[k].box.x0<ui::MidX(vp_.area) ? s[k].box.x1 : s[k].box.x0,ui::MidY(s[k].box),s[k].ax,s[k].ay,sel ? 2.5f : 1.f,c);
            ui::Mark(b,s[k].ax,s[k].ay,c,7.f);
        }
        for(int k=0;k<spots;++k){   // the boxes over every line
            const skin::Rect& r=s[k].box;
            b.quads.Box(r,0xF4141A20u);
            ui::Button(b,r,nullptr,ui::Kind::ghost,f.Of(kCalloutId+k));
            wchar_t t[ar::kTextMost];
            if(mech)ar::CopyShown(t,ar::kTextMost,roomdialog::PartsValueName(u->vehicle,s[k].row));
            else detail::Put(t,L"%ls \x00D7%d",roomdialog::StoreName(u->vehicle.store[s[k].row-1]),kRoundCounts[u->vehicle.rounds[s[k].row-1]&0xF]);
            ui::Say(b,t,r.x0+12.f,ui::MidY(r),ui::kSmall,skin::kText,ar::Align::left,r.W()-24.f);
        }
    }
    void DrawLoad(ar::Layer& b,const rm::Unit& u) const noexcept {
        const int budget=rm::UnitBudgetKg(u),mass=rm::UnitMassKg(u);
        const skin::Rect& p=ui::kDetail;
        wchar_t t[ar::kTextMost];
        detail::Put(t,hudtext::Tr(Tx::armoryHpLoad),mass,budget);
        const wchar_t* why=rm::CanAddPylon(u) ? nullptr : u.vehicle.count>=rm::MostRows(u) ? EDF_TR(L"挂架已满") : EDF_TR(L"载重已满");
        ui::Pair(b,skin::Rect{p.x0,geo::kLoadY,p.x1,geo::kLoadY+28.f},t,why,ui::kLabel,skin::kText,ui::kAmber);
        ui::Meter(b,skin::Rect{p.x0,geo::kLoadY+34.f,p.x1,geo::kLoadY+42.f},static_cast<float>(mass)/static_cast<float>(budget));
    }
    void DrawButtons(ar::Layer& b,const rm::Unit& u,const ar::focus::Focus& f) const noexcept {
        const int rows=Rows(u);
        const bool adds=VehicleEdit::ItemOf(u,rows).kind==It::addPylon;
        if(adds)ui::Button(b,geo::Button(0),rm::IsTank(u) ? hudtext::Tr(Tx::spAddRounds) : EDF_TR(L"＋ 添加挂架"),ui::Kind::ghost,f.Of(kItemId+rows),rm::CanAddPylon(u));
        ui::Button(b,geo::Button(1),hudtext::Tr(Tx::spReset),ui::Kind::danger,f.Of(kItemId+rows+(adds ? 1 : 0)),VehicleEdit::CanReset(u));
    }
    void DrawItems(ar::Layer& b,const rm::Unit& u,const ar::focus::Focus& f) const noexcept {
        const skin::Rect& p=ui::kDetail;
        ui::Say(b,EDF_TR(L"配置"),p.x0,p.y0+18.f,ui::kHead,skin::kText,ar::Align::left,p.W());
        const bool weighed=Weighed(u);
        if(weighed)DrawLoad(b,u);
        const int rows=Rows(u),shown=geo::ItemsShown(weighed);
        for(int v=0;v<shown && itemTop_+v<rows;++v){
            const int i=itemTop_+v;
            const skin::Rect r=geo::Item(v,weighed);
            ar::Pos q=pos_;
            q.item=i;q.field=0;
            ar::Line l;
            page_->ItemLine(q,&l);
            const It kind=VehicleEdit::ItemOf(u,i).kind;
            ui::RowFill(b,r,f.Of(kItemId+i));
            float x1=r.x1-14.f;
            if(Opens(u,i))ui::Arrow(b,x1-4.f,ui::MidY(r),true,skin::kTextDim,6.f);
            x1-=24.f;   // the values end in one line, an arrow or none
            if(l.chip){b.quads.Box(skin::Rect{x1-20.f,ui::MidY(r)-10.f,x1,ui::MidY(r)+10.f},l.chip);x1-=30.f;}
            if(kind==It::pylon){   // what it is and how many; under it the key it fires with
                ui::Pair(b,skin::Rect{r.x0+ui::kPad,r.y0+6.f,x1,r.y0+34.f},l.label,l.value,ui::kBody,skin::kText,skin::kText);
                ar::Line key;
                q.field=2;
                page_->FieldLine(q,&key);
                ui::Say(b,key.value,r.x0+ui::kPad,r.y0+45.f,ui::kSmall,skin::kTextDim,ar::Align::left,x1-r.x0-ui::kPad);
            }else ui::Pair(b,skin::Rect{r.x0+ui::kPad,r.y0,x1,r.y1},l.label,l.value,ui::kLabel,skin::kTextDim,skin::kText);
        }
        ui::ScrollBar(b,skin::Rect{p.x1-4.f,geo::ItemY(weighed),p.x1,geo::ItemY(weighed)+geo::kItemH*static_cast<float>(shown)},itemTop_,shown,rows);
        DrawButtons(b,u,f);
    }
    void DrawHead(ar::Layer& b,const wchar_t* title,const ar::focus::Focus& f) const noexcept {
        if(!open_){ui::Say(b,title,ui::kDetail.x0,ui::kDetail.y0+18.f,ui::kHead,skin::kText,ar::Align::left,ui::kDetail.W());return;}
        const skin::Rect r=geo::kBack;
        ui::Button(b,r,nullptr,ui::Kind::ghost,f.Of(kBackId));
        ui::Arrow(b,r.x0+20.f,ui::MidY(r),false,skin::kText,8.f);
        ui::Say(b,title,r.x0+44.f,ui::MidY(r),ui::kBody,skin::kText,ar::Align::left,r.W()-60.f);
    }
    void DrawCrew(ar::Layer& b,const rm::Unit& u,const ar::focus::Focus& f) const noexcept {
        DrawHead(b,EDF_TR(L"乘员配色"),f);
        const rm::Menu& m=*page_->MenuOf();
        for(int c=0;c<2;++c){
            ar::Pos q=pos_;
            q.field=c;
            ar::Line l;
            page_->FieldLine(q,&l);
            Palettes::Draw(b,PaletteY(c),m,l.label,l.value,CrewNow(u,c==0),f,c==0 ? kPrimaryId : kSecondaryId);
        }
        if(!open_)DrawButtons(b,u,f);
    }
    void DrawPicks(ar::Layer& b,const rm::Unit& u,const ar::focus::Focus& f) const noexcept {
        const skin::Rect& p=ui::kDetail;
        const ItemRef it=ItemAt(u);
        const bool pylon=it.kind==It::pylon;
        ar::Line head;
        page_->ItemLine(pos_,&head);
        wchar_t title[ar::kTextMost]{};
        if(pylon)detail::Put(title,EDF_TR(L"挂架 %d"),it.row);
        else ar::CopyText(title,ar::kTextMost,head.label);
        DrawHead(b,title,f);
        const int lead=pylon ? 1 : 0,shown=PicksShown(),n=static_cast<int>(picks_.size());
        if(pylon){
            ar::Pos q=pos_;
            q.field=1;
            ar::Line l;
            page_->FieldLine(q,&l);
            ui::Stepper(b,geo::Pick(0),l.label,l.value,f.Of(kRoundsId),l.chip);
        }
        for(int v=0;v<shown && pickTop_+v<n;++v){
            const int i=pickTop_+v;
            const skin::Rect r=geo::Pick(v+lead);
            const Choice& c=picks_[static_cast<std::size_t>(i)];
            ui::RowFill(b,r,f.Of(kPickId+i),c.current);
            if(c.current)ui::Mark(b,r.x0+20.f,ui::MidY(r));
            const float x=r.x0+36.f,w=r.x1-14.f-x;
            const std::uint32_t ink=c.usable ? skin::kText : ui::kOff,faint=c.usable ? skin::kTextDim : ui::kOff;
            // A note that names a template is long: under the name; a short one at the row's end.
            const bool under=std::wcslen(c.note)>7;
            const int name=ui::Say(b,c.name,x,under ? r.y0+19.f : ui::MidY(r),ui::kBody,ink,ar::Align::left,w);
            if(under)ui::Say(b,c.note,x,r.y0+42.f,ui::kSmall,faint,ar::Align::left,w);
            else if(c.note[0])b.GiveWay(name,ui::Say(b,c.note,r.x1-14.f,ui::MidY(r),ui::kSmall,faint,ar::Align::right,130.f),12.f);
        }
        const float y0=geo::Pick(lead).y0;
        ui::ScrollBar(b,skin::Rect{p.x1-4.f,y0,p.x1,y0+geo::kPickH*static_cast<float>(shown)},pickTop_,shown,n);
        if(!pylon)return;
        ui::Button(b,geo::Button(0),EDF_TR(L"复制挂架"),ui::Kind::ghost,f.Of(kCopyId),rm::CanAddPylon(u));
        ui::Button(b,geo::Button(1),EDF_TR(L"移除挂架"),ui::Kind::danger,f.Of(kRemoveId));
    }
};

}  // namespace crew::supportpages::hardpointview
