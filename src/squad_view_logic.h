#pragma once
// 整备 › 小队: left the call and its soldiers by squad, middle the squad as it lands, right the picked soldier
// (docs/design-2026-12-22-armory-ui.md). Data and rules: support_edit_logic.h's SquadEdit.
#include "armory_nav.h"
#include "support_edit_logic.h"

namespace crew::supportpages::squadview {
namespace nav=crew::armory::nav;
namespace ui=crew::armory::ui;

namespace geo {
inline constexpr skin::Rect kCall{ui::kList.x0,ui::kY0,ui::kList.x1,ui::kY0+48.f};   // which call, stepped
inline constexpr float kSquadY=ui::kY0+58.f,kSquadGap=10.f;
inline constexpr float kSquadH=ui::kHeadH+ui::kRow*static_cast<float>(rp::kSquadMost)+kSquadGap;
constexpr skin::Rect Half(const skin::Rect& p,int i,float y,float h) noexcept {
    const float w=(p.W()-12.f)*0.5f,x=p.x0+static_cast<float>(i)*(w+12.f);
    return skin::Rect{x,y,x+w,y+h};
}
inline constexpr skin::Rect kAdd=Half(ui::kList,0,ui::kY1-48.f,48.f),kReset=Half(ui::kList,1,ui::kY1-48.f,48.f);
constexpr float SquadHead(int k) noexcept { return kSquadY+kSquadH*static_cast<float>(k); }
constexpr skin::Rect Soldier(int i) noexcept {
    return ui::RowAt(ui::kList,SquadHead(i/rp::kSquadMost)+ui::kHeadH,i%rp::kSquadMost);
}
inline constexpr skin::Rect kView=ui::kStage;
// The picked soldier: who, what he is, his two colours, then what else to do with him, always at the bottom.
inline constexpr float kFieldY=ui::kY0+40.f,kFieldH=48.f;
constexpr skin::Rect Field(int i) noexcept { return ui::RowAt(ui::kDetail,kFieldY,i,kFieldH); }
inline constexpr float kPaletteY=kFieldY+2.f*kFieldH+8.f;
constexpr skin::Rect Act(int i) noexcept {   // 设为队长, 全队同色 / 复制, 移除
    return Half(ui::kDetail,i%2,ui::kY1-(i<2 ? 94.f : 44.f),44.f);
}
}  // namespace geo

class SquadView final : public nav::DrawerView {
public:
    enum Id : int { kCallId=0,kAddId,kResetId,kSoldierId=10,kCameraId=30,kKindId=40,kPackId,kActId=50,kPrimaryId=100,kSecondaryId=160 };
    enum Zone : unsigned char { kZoneList,kZoneDetail,kZoneCamera };
    enum Acts : int { kLeader,kSameColour,kCopy,kRemove };

    void Attach(SquadEdit* edit,bool preview=true) noexcept { page_=edit;preview_=preview;vp_.Place(geo::kView); }
    const Viewport& View() const noexcept { return vp_; }
    float aspect=16.f/9.f;
    const ar::Pos& At() const noexcept { return pos_; }   // item: the picked soldier
    ar::Pos PreviewAt() const noexcept { return pos_; }
    int Together() const noexcept {
        if(!Hole(nullptr))return 0;
        const int n=page_->SquadOf(PreviewAt(),nullptr);
        return n>=2 ? n : 1;
    }

    void Open(int row,int) noexcept override { pos_=ar::Pos{0,row,0,0};Settle(); }
    void Frame(const nav::DrawerKeys& k) noexcept override {
        if(!page_ || page_->Rows()<=0)return;
        Settle();
        if(preview_)vp_.Look(*k.in,Hole(nullptr),page_->StandYaw(),k.free);
        if(const int d=(k.press[ar::kJumpNext] ? 1 : 0)-(k.press[ar::kJumpPrev] ? 1 : 0))StepCall(d);
        if(const int d=(k.press[ar::kSubNext] ? 1 : 0)-(k.press[ar::kSubPrev] ? 1 : 0))vp_.Cycle(d);
        if(vp_.tapped){   // a soldier of the picture clicked, not a turn of the view
            const int together=Together(),c=together>=2 ? rp::SquadSlotAt(vp_.AreaRect(),together,vp_.dragX,vp_.dragY) : -1;
            if(c>=0){pos_.item=pos_.item/rp::kSquadMost*rp::kSquadMost+c;Settle();want_=kSoldierId+pos_.item;}
        }
    }
    void Spots(ar::focus::Spots* out) const noexcept override {
        const rm::Unit* u=Unit();
        if(!u)return;
        if(page_->Rows()>1)out->Add(kCallId,geo::kCall,kZoneList);
        for(int i=0;i<u->squad.count;++i)out->Add(kSoldierId+i,geo::Soldier(i),kZoneList);
        out->Add(kAddId,geo::kAdd,kZoneList,CanAdd());
        out->Add(kResetId,geo::kReset,kZoneList,u->squad.count>0,true);
        if(Hole(nullptr))vp_.AddCameras(out,kCameraId,kZoneCamera);
        if(!OnSoldier())return;
        out->Add(kKindId,geo::Field(0),kZoneDetail);
        if(HasPack())out->Add(kPackId,geo::Field(1),kZoneDetail);
        if(HasColours()){
            const int n=Palettes::Count(page_->MenuOf());
            Palettes::Spots(out,PaletteY(0),n,kPrimaryId,kZoneDetail);
            Palettes::Spots(out,PaletteY(1),n,kSecondaryId,kZoneDetail);
        }
        for(int i=0;i<4;++i)out->Add(kActId+i,geo::Act(i),kZoneDetail,ActUsable(*u,i),i==kRemove);
    }
    int Home(int zone) const noexcept override {
        if(zone==-1 || zone==kZoneList)return OnSoldier() ? kSoldierId+pos_.item : zone==-1 ? kCallId : ar::focus::kNone;
        return ar::focus::kNone;
    }
    void Use(int id,float x,float) noexcept override {
        const rm::Unit* u=Unit();
        if(!u)return;
        if(id==kCallId)StepCall(x>=0.f && x<ui::MidX(geo::kCall) ? -1 : 1);
        else if(id==kAddId){
            ar::Pos p=pos_;
            p.item=u->squad.count>0 ? u->squad.count : 1;p.field=0;
            if(page_->Activate(p))pos_.item=u->squad.count-1;
        }else if(id==kResetId){
            ar::Pos p=pos_;
            p.item=u->squad.count+1;p.field=0;
            page_->Activate(p);
            pos_.item=0;
        }
        else if(id>=kSecondaryId)page_->SetSoldierColour(pos_,false,Palettes::Colour(*page_->MenuOf(),id-kSecondaryId));
        else if(id>=kPrimaryId)page_->SetSoldierColour(pos_,true,Palettes::Colour(*page_->MenuOf(),id-kPrimaryId));
        else if(id>=kActId)Act(id-kActId);
        else if(id==kKindId)StepField(0,ui::StepOf(geo::Field(0),x));
        else if(id==kPackId)StepField(3,ui::StepOf(geo::Field(1),x));
        else if(id>=kCameraId)vp_.SetCamera(id-kCameraId);
        else{pos_.item=id-kSoldierId;if(x<0.f)want_=kKindId;}   // Enter goes on to his values, a click picks him
        Settle();
    }
    int Arrow(int id,int dx,int dy) noexcept override {
        if(!dx || dy)return ar::focus::kNone;
        if(id==kCallId)StepCall(dx);
        else if(id==kKindId)StepField(0,dx);
        else if(id==kPackId)StepField(3,dx);
        else return ar::focus::kNone;
        return nav::kStay;
    }
    void Focused(int id,bool byKey) noexcept override {
        if(byKey && id>=kSoldierId && id<kCameraId){pos_.item=id-kSoldierId;Settle();}
    }
    int Back(int id) noexcept override { return id>=kKindId && OnSoldier() ? kSoldierId+pos_.item : nav::kNoBack; }
    const wchar_t* BackWord(int id) const noexcept override { return id>=kKindId && id<nav::kShell && OnSoldier() ? EDF_TR(L"返回") : nullptr; }
    int TakeFocus() noexcept override { const int f=want_;want_=ar::focus::kNone;return f; }
    void Ask(int id,wchar_t* text,std::size_t cap,const wchar_t** verb) const noexcept override {
        const rm::Unit* u=Unit();
        if(!u)return;
        if(id==kResetId){
            _snwprintf_s(text,cap,_TRUNCATE,EDF_TR(L"「%ls」恢复默认？"),roomdialog::UnitName(*u));
            *verb=hudtext::Tr(Tx::spReset);
        }else{
            _snwprintf_s(text,cap,_TRUNCATE,EDF_TR(L"移除 %d 号士兵？"),pos_.item+1);
            *verb=hudtext::Tr(Tx::spRemove);
        }
    }
    int DeleteKey(int id) const noexcept override { return OnSoldier() && (id>=kKindId || (id>=kSoldierId && id<kCameraId)) ? kActId+kRemove : ar::focus::kNone; }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override { return !page_ || page_->Commit(why,cap); }
    bool HasPendingEdits() const noexcept override { return page_ && page_->Pending(); }
    bool Hole(skin::Rect* out) const noexcept override {
        const Env* e=page_ ? page_->EnvOf() : nullptr;
        const rm::Unit* u=Unit();
        if(!preview_ || !e || !e->previewOn || !u || u->squad.count<=0 || !page_->PreviewOf(PreviewAt(),nullptr))return false;
        if(out)*out=vp_.area;
        return true;
    }
    const wchar_t* Verb(int id) const noexcept override {
        if(id==kCallId || id==kKindId || id==kPackId)return nullptr;   // left / right say it (Steps)
        if(id==kCameraId+vp_.CameraIndex())return nullptr;
        if(id>=kPrimaryId){
            const rm::Unit* u=Unit();
            if(!u || !OnSoldier())return nullptr;
            const bool first=id<kSecondaryId;
            const SupportLook& l=u->squad.look[pos_.item];
            return Palettes::Colour(*page_->MenuOf(),id-(first ? kPrimaryId : kSecondaryId))==(first ? l.primary : l.secondary) ? nullptr : EDF_TR(L"选择");
        }
        if(id>=kActId)return ActText(id-kActId);
        if(id==kAddId)return EDF_TR(L"添加");
        if(id==kResetId)return hudtext::Tr(Tx::spReset);
        return id>=kCameraId ? EDF_TR(L"选择") : EDF_TR(L"编辑");
    }
    bool Steps(int id) const noexcept override { return id==kCallId || id==kKindId || id==kPackId; }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        int n=0;
        if(n<most && page_ && page_->Rows()>1)out[n++]=Caps(EDF_TR(L"换呼叫"),nullptr,nullptr,L"PgUp",L"PgDn");
        if(n<most && Hole(nullptr))out[n++]=Caps(hudtext::Tr(Tx::armoryUnitHintCam),L"LT",L"RT",L"Z",L"C");
        return n;
    }
    void Build(ar::Layer* base,const ar::focus::Focus& f) const noexcept override {
        ar::Layer& b=*base;
        const rm::Unit* u=Unit();
        const bool shown=Hole(nullptr);
        if(!u){
            vp_.Draw(b,false,L"");
            ui::Say(b,hudtext::Tr(Tx::armorySqNone),ui::kX0,ui::kY0+20.f,ui::kBody,skin::kTextDim,ar::Align::left,ui::kList.W());
            return;
        }
        const Env& e=*page_->EnvOf();
        vp_.Draw(b,shown,hudtext::Tr(!preview_ || !e.previewOn ? Tx::spPreviewOff : Tx::armorySqNoSoldier));
        DrawStage(b,*u,shown,f);
        DrawList(b,*u,f);
        if(OnSoldier())DrawSoldier(b,*u,f);
        else ui::Say(b,EDF_TR(L"用这个呼叫自带的兵员"),ui::kDetail.x0,ui::kY0+20.f,ui::kBody,skin::kTextDim,ar::Align::left,ui::kDetail.W());
    }

private:
    SquadEdit* page_=nullptr;
    Viewport vp_{};
    bool preview_=true;
    ar::Pos pos_{};
    int want_=ar::focus::kNone;

    const rm::Unit* Unit() const noexcept { return page_ ? page_->UnitOfRow(pos_.row) : nullptr; }
    bool CanAdd() const noexcept { const rm::Unit* u=Unit(); return u && u->squad.count<u->seats; }
    bool OnSoldier() const noexcept {
        const rm::Unit* u=Unit();
        return u && pos_.item>=0 && pos_.item<u->squad.count;
    }
    int Values() const noexcept { return OnSoldier() ? page_->Fields(pos_)-2 : 0; }   // then 复制 / 移除
    bool HasColours() const noexcept { return Values()>2 && page_->MenuOf(); }
    bool HasPack() const noexcept { return Values()>3; }
    float PaletteY(int which) const noexcept { return geo::kPaletteY+static_cast<float>(which)*Palettes::Height(Palettes::Count(page_->MenuOf())); }
    bool SameColours(const rm::Unit& u) const noexcept {   // everybody wears this soldier's already
        for(int k=0;k<u.squad.count;++k)
            if(u.squad.look[k].primary!=u.squad.look[pos_.item].primary || u.squad.look[k].secondary!=u.squad.look[pos_.item].secondary)return false;
        return true;
    }
    bool ActUsable(const rm::Unit& u,int i) const noexcept {
        return i==kLeader ? pos_.item%rp::kSquadMost!=0 : i==kSameColour ? HasColours() && !SameColours(u) : i==kCopy ? CanAdd() : true;
    }
    static const wchar_t* ActText(int i) noexcept {
        return i==kLeader ? EDF_TR(L"设为队长") : i==kSameColour ? EDF_TR(L"全队同色") : hudtext::Tr(i==kCopy ? Tx::spCopy : Tx::spRemove);
    }
    void Settle() noexcept {
        if(!page_ || page_->Rows()<=0){pos_=ar::Pos{};return;}
        pos_.row=ar::detail::Clamp(pos_.row,0,page_->Rows()-1);
        const int n=Unit()->squad.count;
        pos_.item=ar::detail::Clamp(pos_.item,0,n>0 ? n-1 : 0);
        pos_.field=0;
    }
    void StepCall(int d) noexcept {
        const int n=page_->Rows();
        if(n<2)return;
        pos_=ar::Pos{0,ar::detail::Wrap(pos_.row+d,n),0,0};
        Settle();
    }
    void StepField(int field,int d) noexcept {
        if(!d)return;
        ar::Pos p=pos_;
        p.field=field;
        page_->Step(p,d);
    }
    void Act(int i) noexcept {
        ar::Pos p=pos_;
        if(i==kLeader){if(page_->PromoteLeader(pos_))pos_.item=pos_.item/rp::kSquadMost*rp::kSquadMost;}
        else if(i==kSameColour)page_->ApplySquadColour(pos_);
        else if(i==kCopy){p.field=Values();if(page_->Activate(p))++pos_.item;}
        else{p.field=Values()+1;page_->Activate(p);}
    }

    void DrawStage(ar::Layer& b,const rm::Unit& u,bool shown,const ar::focus::Focus& f) const noexcept {
        wchar_t name[ar::kTextMost]{},under[ar::kTextMost]{};
        roomdialog::UnitPlainName(u,name,ar::kTextMost);
        if(u.squad.count>0)detail::Put(under,EDF_TR(L"第%d小队 · %d / %d 人"),PreviewAt().item/rp::kSquadMost+1,u.squad.count,u.seats);
        bool refused=false;
        wchar_t rule[ar::kTextMost]{};
        if(page_->EnvOf()->online)RuleText(*page_->EnvOf(),page_->RuleOfRow(pos_.row),rule,ar::kTextMost,&refused);
        vp_.Title(b,name,under,rule,refused);
        if(!shown)return;
        const rp::ViewCamera cam=vp_.Camera();
        const int together=Together(),at=PreviewAt().item%rp::kSquadMost;
        for(int c=0;c<together;++c){   // the picked one's ring on the floor
            if(together>=2 && c!=at)continue;
            float feet[2];
            rp::FeetOf(together>=2 ? rp::SquadRectOf(vp_.AreaRect(),together,c) : vp_.AreaRect(),cam,aspect,feet);
            const float rx=together>2 ? 44.f : 56.f;
            if(vp_.area.Contains(feet[0]-rx,feet[1]-16.f) && vp_.area.Contains(feet[0]+rx,feet[1]+16.f))   // whole, on the picture alone
                detail::Ring(&b.quads,feet[0],feet[1],rx,16,5,kRing);
        }
        vp_.DrawCameras(b,f,kCameraId);
    }
    void DrawList(ar::Layer& b,const rm::Unit& u,const ar::focus::Focus& f) const noexcept {
        const Env& e=*page_->EnvOf();
        {
            const skin::Rect r=geo::kCall;
            wchar_t name[ar::kTextMost]{};
            roomdialog::UnitPlainName(u,name,ar::kTextMost);
            const HostRule& rule=page_->RuleOfRow(pos_.row);
            const bool off=e.online && e.rulesKnown && rule.listed && !rule.enabled;
            const std::uint32_t ink=off ? ui::kBad : skin::kText;
            if(page_->Rows()>1){
                ui::Button(b,r,nullptr,ui::Kind::ghost,f.Of(kCallId));
                ui::Divider(b,r.x0,r.x1,r.y1-1.f);
                ui::Arrow(b,r.x0+24.f,ui::MidY(r),false,skin::kText);
                ui::Arrow(b,r.x1-24.f,ui::MidY(r),true,skin::kText);
            }
            ui::Say(b,name,ui::MidX(r),ui::MidY(r),ui::kBody,ink,ar::Align::centre,r.W()-96.f);
        }
        if(u.squad.count<=0)ui::Say(b,hudtext::Tr(Tx::roomOwnLoad),ui::kList.x0+ui::kPad,ui::MidY(geo::Soldier(0)),ui::kBody,skin::kText,ar::Align::left,ui::kList.W()-2*ui::kPad);
        for(int k=0;k*rp::kSquadMost<u.squad.count;++k){
            wchar_t title[ar::kTextMost]{};
            detail::Put(title,hudtext::Tr(Tx::spSquadTab),k+1);
            ui::Section(b,ui::kList.x0,ui::kList.x1,geo::SquadHead(k),title);
        }
        for(int i=0;i<u.squad.count;++i){
            const skin::Rect r=geo::Soldier(i);
            ui::RowFill(b,r,f.Of(kSoldierId+i),pos_.item==i);
            const float cy=ui::MidY(r);
            wchar_t n[ar::kTextMost]{};
            detail::Put(n,L"%d",i+1);
            ui::Say(b,n,r.x0+ui::kPad,cy,ui::kLabel,skin::kTextDim);
            const SupportLook& l=u.squad.look[i];
            if(l.primary!=kStockColour)b.quads.Box(skin::Rect{r.x0+56.f,cy-10.f,r.x0+72.f,cy+10.f},Argb(l.primary));
            if(l.secondary!=kStockColour)b.quads.Box(skin::Rect{r.x0+72.f,cy-10.f,r.x0+80.f,cy+10.f},Argb(l.secondary));
            const int tag=i%rp::kSquadMost==0 ? ui::Say(b,hudtext::Tr(Tx::armorySqLeader),r.x1-14.f,cy,ui::kSmall,skin::kTextDim,ar::Align::right,120.f) : -1;
            b.GiveWay(ui::Say(b,roomdialog::KindName(static_cast<int>(u.squad.kind[i])),r.x0+96.f,cy,ui::kBody,skin::kText,ar::Align::left,r.W()-110.f),tag,12.f);
        }
        ui::Button(b,geo::kAdd,hudtext::Tr(Tx::spAddSoldier),ui::Kind::ghost,f.Of(kAddId),CanAdd());
        ui::Button(b,geo::kReset,hudtext::Tr(Tx::spReset),ui::Kind::danger,f.Of(kResetId),u.squad.count>0);
    }
    void DrawSoldier(ar::Layer& b,const rm::Unit& u,const ar::focus::Focus& f) const noexcept {
        const skin::Rect& p=ui::kDetail;
        wchar_t who[ar::kTextMost]{};
        roomdialog::SoldierLine(u,pos_.item,who,ar::kTextMost);
        ui::Say(b,who,p.x0,p.y0+16.f,ui::kHead,skin::kText,ar::Align::left,p.W());
        const auto line=[&](int field) noexcept { ar::Pos q=pos_;q.field=field;ar::Line l;page_->FieldLine(q,&l);return l; };
        {const ar::Line l=line(0);ui::Stepper(b,geo::Field(0),l.label,l.value,f.Of(kKindId));}
        if(HasPack()){const ar::Line l=line(3);ui::Stepper(b,geo::Field(1),l.label,l.value,f.Of(kPackId));}
        if(HasColours()){
            const rm::Menu& m=*page_->MenuOf();
            const ar::Line a=line(1),c=line(2);
            Palettes::Draw(b,PaletteY(0),m,a.label,a.value,u.squad.look[pos_.item].primary,f,kPrimaryId);
            Palettes::Draw(b,PaletteY(1),m,c.label,c.value,u.squad.look[pos_.item].secondary,f,kSecondaryId);
        }
        for(int i=0;i<4;++i)ui::Button(b,geo::Act(i),ActText(i),i==kRemove ? ui::Kind::danger : ui::Kind::ghost,f.Of(kActId+i),ActUsable(u,i));
    }
};

}  // namespace crew::supportpages::squadview
