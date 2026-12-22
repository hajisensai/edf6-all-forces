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
inline constexpr float kSquadY=ui::kY0+64.f,kSquadGap=8.f;
inline constexpr float kSquadH=ui::kHeadH+ui::kRow*static_cast<float>(rp::kSquadMost)+kSquadGap;
inline constexpr float kButtonY0=ui::kY1-48.f;
inline constexpr skin::Rect kAdd{ui::kList.x0,kButtonY0,ui::kList.x0+274.f,ui::kY1};
inline constexpr skin::Rect kReset{ui::kList.x1-274.f,kButtonY0,ui::kList.x1,ui::kY1};
constexpr float SquadHead(int k) noexcept { return kSquadY+kSquadH*static_cast<float>(k); }
constexpr skin::Rect Soldier(int i) noexcept {
    return ui::RowAt(ui::kList,SquadHead(i/rp::kSquadMost)+ui::kHeadH,i%rp::kSquadMost);
}
inline constexpr skin::Rect kView=ui::kStage;
// The picked soldier: his values, then the palette of the colour being set, then what else to do with him.
inline constexpr float kFieldY=ui::kY0+48.f,kFieldH=48.f;
constexpr skin::Rect Field(int f) noexcept { return ui::RowAt(ui::kDetail,kFieldY,f,kFieldH); }
inline constexpr float kPaletteY=kFieldY+4.f*kFieldH+12.f,kSwatchH=34.f,kSwatchGap=6.f;
inline constexpr int kSwatchColumns=7,kSwatchesMost=42;
constexpr skin::Rect Swatch(int i) noexcept {
    const float w=(ui::kDetail.W()-kSwatchGap*static_cast<float>(kSwatchColumns-1))/static_cast<float>(kSwatchColumns);
    const float x=ui::kDetail.x0+static_cast<float>(i%kSwatchColumns)*(w+kSwatchGap);
    const float y=kPaletteY+ui::kHeadH+4.f+static_cast<float>(i/kSwatchColumns)*(kSwatchH+kSwatchGap);
    return skin::Rect{x,y,x+w,y+kSwatchH};
}
constexpr skin::Rect Act(int i) noexcept {   // 设为队长, 全队同色 / 复制, 移除
    const float w=(ui::kDetail.W()-12.f)*0.5f,x=ui::kDetail.x0+static_cast<float>(i%2)*(w+12.f);
    const float y=ui::kY1-(i<2 ? 100.f : 48.f);
    return skin::Rect{x,y,x+w,y+44.f};
}
}  // namespace geo

class SquadView final : public nav::DrawerView {
public:
    void Attach(SquadEdit* edit,bool preview=true) noexcept { page_=edit;preview_=preview;vp_.area=geo::kView; }
    const Viewport& View() const noexcept { return vp_; }
    float aspect=16.f/9.f;
    const ar::Pos& At() const noexcept { return pos_; }
    int Region() const noexcept { return region_; }   // 0 the list, 1 the picked soldier's values
    bool OnCall() const noexcept { return onCall_; }
    ar::Pos PreviewAt() const noexcept {
        ar::Pos p=pos_;
        p.field=0;
        const rm::Unit* u=Unit();
        if(u && u->squad.count>0 && p.item>=u->squad.count)p.item=u->squad.count-1;
        return p;
    }
    int Together() const noexcept {
        if(!Hole(nullptr))return 0;
        const int n=page_->SquadOf(PreviewAt(),nullptr);
        return n>=2 ? n : 1;
    }

    void Open(int row,int) noexcept override {
        pos_=ar::Pos{0,row,0,0};
        region_=0;colour_=1;onCall_=false;at_=ui::Pointer{};
        Settle();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        const ar::Input& in=*k.in;
        const bool* press=k.press;
        at_.See(in);
        if(!page_ || page_->Rows()<=0)return false;
        Settle();
        const int looked=preview_ ? vp_.Look(in,Hole(nullptr),page_->StandYaw()) : 0;
        const auto key=[&](int which) noexcept { return press[which] && !(in.stickKeys&ar::KeyBit(which)); };
        if(const int d=(key(ar::kAltNext) ? 1 : 0)-(key(ar::kAltPrev) ? 1 : 0))StepCall(d);
        if(const int d=(press[ar::kSubNext] ? 1 : 0)-(press[ar::kSubPrev] ? 1 : 0))vp_.Cycle(d);
        const int dy=(press[ar::kDown] || press[ar::kKeyS] ? 1 : 0)-(press[ar::kUp] || press[ar::kKeyW] ? 1 : 0);
        const int dx=(press[ar::kRight] ? 1 : 0)-(press[ar::kLeft] ? 1 : 0);
        bool took=false;
        if(region_==0){
            if(onCall_){
                if(dy>0)onCall_=false;
                else if(dx)StepCall(dx);
            }else{
                if(dy<0 && pos_.item==0)onCall_=true;
                else if(dy)pos_.item=ar::detail::Clamp(pos_.item+dy,0,Soldiers()+1);
                if(OnSoldier() && (dx>0 || press[ar::kConfirm])){region_=1;pos_.field=0;}
                else if(press[ar::kConfirm])Act();
            }
        }else{
            if(dy)pos_.field=ar::detail::Clamp(pos_.field+dy,0,page_->Fields(pos_)-1);
            if(dx)page_->Step(pos_,dx);
            if(press[ar::kConfirm])Act();
            if(press[ar::kCancel] || press[ar::kDelete]){
                if(press[ar::kDelete])Remove();
                else region_=0;
                took=true;
            }
        }
        Settle();
        if(vp_.tapped)PickInView(vp_.dragX,vp_.dragY);
        if(in.pointer && !vp_.dragging){
            const int step=in.wheel>0 ? 1 : -1;
            if(in.wheel && !(looked&ar::kLookWheel) && OnSoldier())
                for(int f=0;f<Values();++f)
                    if(geo::Field(f).Contains(in.x,in.y)){region_=1;pos_.field=f;page_->Step(pos_,step);}
            if(press[ar::kMouseLeft])took=Click(in.x,in.y) || took;
            Settle();
        }
        if(region_==1 && (pos_.field==1 || pos_.field==2) && Values()>2)colour_=pos_.field;
        return took;
    }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override { return !page_ || page_->Commit(why,cap); }
    bool HasPendingEdits() const noexcept override { return page_ && page_->Pending(); }
    bool Hole(skin::Rect* out) const noexcept override {
        const Env* e=page_ ? page_->EnvOf() : nullptr;
        const rm::Unit* u=Unit();
        if(!preview_ || !e || !e->previewOn || !u || u->squad.count<=0 || !page_->PreviewOf(PreviewAt(),nullptr))return false;
        if(out)*out=geo::kView;
        return true;
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const uichrome::Key keys[5]={
            region_==1 ? Caps(hudtext::Tr(Tx::armoryUnitHintStep),L"\x271A",nullptr,L"\x2190\x2192",nullptr)
                       : Caps(hudtext::Tr(Tx::armorySqHintEdit),L"A",nullptr,L"Enter",nullptr),
            Caps(region_==1 ? EDF_TR(L"返回") : nullptr,L"B",nullptr,L"Esc",nullptr),
            Caps(region_==0 && page_ && page_->Rows()>1 ? EDF_TR(L"换呼叫") : nullptr,nullptr,nullptr,L"A",L"D"),
            Caps(region_==1 ? hudtext::Tr(Tx::spRemove) : nullptr,nullptr,nullptr,L"Del",nullptr),
            Caps(hudtext::Tr(Tx::armoryUnitHintCam),L"LT",L"RT",L"Z",L"C")};
        int n=0;
        for(const uichrome::Key& k:keys)if(n<most && k.label)out[n++]=k;
        return n;
    }
    void Build(ar::Layer* base) const noexcept override {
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
        DrawStage(b,*u,shown);
        DrawList(b,*u);
        if(OnSoldier())DrawSoldier(b,*u);
        else ui::Say(b,u->squad.count>0 ? hudtext::Tr(Tx::armorySqPick) : EDF_TR(L"用这个呼叫自带的兵员"),ui::kDetail.x0,ui::kY0+20.f,ui::kBody,
                     skin::kTextDim,ar::Align::left,ui::kDetail.W());
    }

private:
    SquadEdit* page_=nullptr;
    Viewport vp_{};
    bool preview_=true,onCall_=false;
    ar::Pos pos_{};
    int region_=0,colour_=1;   // colour_: the field the palette sets (1 primary, 2 secondary)
    ui::Pointer at_;

    const rm::Unit* Unit() const noexcept { return page_ ? page_->UnitOfRow(pos_.row) : nullptr; }
    int Soldiers() const noexcept {
        const rm::Unit* u=Unit();
        return !u ? 0 : u->squad.count>0 ? u->squad.count : 1;
    }
    bool CanAdd() const noexcept { const rm::Unit* u=Unit(); return u && u->squad.count<u->seats; }
    bool CanReset() const noexcept { const rm::Unit* u=Unit(); return u && u->squad.count>0; }
    bool OnSoldier() const noexcept {
        const rm::Unit* u=Unit();
        return u && !onCall_ && pos_.item>=0 && pos_.item<u->squad.count;
    }
    int Values() const noexcept { return OnSoldier() ? page_->Fields(pos_)-2 : 0; }   // then 复制 / 移除
    void Settle() noexcept {
        if(!page_ || page_->Rows()<=0){pos_=ar::Pos{};region_=0;return;}
        pos_.row=ar::detail::Clamp(pos_.row,0,page_->Rows()-1);
        pos_.item=ar::detail::Clamp(pos_.item,0,Soldiers()+1);
        const int n=region_==1 && OnSoldier() ? page_->Fields(pos_) : 0;
        if(n<=0){region_=0;pos_.field=0;}
        else pos_.field=ar::detail::Clamp(pos_.field,0,n-1);
    }
    void StepCall(int d) noexcept {
        const int n=page_->Rows();
        if(n<2)return;
        pos_=ar::Pos{0,ar::detail::Wrap(pos_.row+d,n),0,0};
        region_=0;
        Settle();
    }
    void Act() noexcept {
        page_->Activate(pos_);
        if(region_==0 && page_->UnitOfRow(pos_.row)->squad.count>0)
            pos_.item=ar::detail::Clamp(pos_.item,0,Soldiers()+1);
    }
    void Remove() noexcept {
        ar::Pos p=pos_;
        p.field=page_->Fields(p)-1;
        page_->Activate(p);
    }
    void Soldier(int item) noexcept { pos_.item=item;pos_.field=0;onCall_=false; }
    bool Click(float x,float y) noexcept {
        if(vp_.Click(x,y))return true;
        if(geo::kCall.Contains(x,y)){
            if(page_->Rows()>1)StepCall(x<ui::MidX(geo::kCall) ? -1 : 1);
            return true;
        }
        const int n=Soldiers();
        for(int i=0;i<n;++i)if(geo::Soldier(i).Contains(x,y)){Soldier(i);region_=OnSoldier() ? 1 : 0;return true;}
        if(geo::kAdd.Contains(x,y) && CanAdd()){Soldier(n);region_=0;Act();Soldier(Soldiers()-1);return true;}
        if(geo::kReset.Contains(x,y) && CanReset()){Soldier(n+1);region_=0;Act();Soldier(0);return true;}
        if(OnSoldier()){
            if(geo::Act(0).Contains(x,y)){
                if(page_->PromoteLeader(pos_))pos_.item=pos_.item/rp::kSquadMost*rp::kSquadMost;
                return true;
            }
            if(geo::Act(1).Contains(x,y)){page_->ApplySquadColour(pos_);return true;}
            const int values=Values();
            if(geo::Act(2).Contains(x,y)){
                if(CanAdd()){ar::Pos p=pos_;p.field=values;page_->Activate(p);++pos_.item;}
                return true;
            }
            if(geo::Act(3).Contains(x,y)){Remove();return true;}
            for(int f=0;f<values;++f){
                const skin::Rect r=geo::Field(f);
                if(!r.Contains(x,y))continue;
                region_=1;pos_.field=f;
                if(x>=ui::StepAt(r,false).x0)page_->Step(pos_,x<(ui::StepAt(r,false).x1+ui::StepAt(r,true).x0)*0.5f ? -1 : 1);
                return true;
            }
            const rm::Menu* m=values>2 ? page_->MenuOf() : nullptr;
            for(int i=0;m && i<=m->palette.count && i<geo::kSwatchesMost;++i)
                if(geo::Swatch(i).Contains(x,y)){
                    page_->SetSoldierColour(pos_,colour_==1,i==0 ? kStockColour : m->palette.rgb[i-1]);
                    return true;
                }
        }
        return false;
    }
    // A soldier of the picture clicked (not a turn of the view).
    void PickInView(float x,float y) noexcept {
        const int together=Together(),c=together>=2 ? rp::SquadSlotAt(vp_.AreaRect(),together,x,y) : -1;
        if(c>=0){Soldier(PreviewAt().item/rp::kSquadMost*rp::kSquadMost+c);region_=0;}
    }

    void DrawStage(ar::Layer& b,const rm::Unit& u,bool shown) const noexcept {
        wchar_t name[ar::kTextMost]{},under[ar::kTextMost]{};
        roomdialog::UnitPlainName(u,name,ar::kTextMost);
        if(u.squad.count>0)detail::Put(under,EDF_TR(L"第%d小队 · %d / %d 人"),PreviewAt().item/rp::kSquadMost+1,u.squad.count,u.seats);
        ui::StageTitle(b,geo::kView,name,under);
        if(page_->EnvOf()->online){
            bool refused=false;
            wchar_t rule[ar::kTextMost]{};
            RuleText(*page_->EnvOf(),page_->RuleOfRow(pos_.row),rule,ar::kTextMost,&refused);
            ui::StageNote(b,geo::kView,rule,refused);
        }
        if(!shown)return;
        const rp::ViewCamera cam=vp_.Camera();
        const int together=Together(),at=PreviewAt().item%rp::kSquadMost;
        for(int c=0;c<together;++c){   // the picked one's ring on the floor
            if(together>=2 && c!=at)continue;
            float feet[2];
            rp::FeetOf(together>=2 ? rp::SquadRectOf(vp_.AreaRect(),together,c) : vp_.AreaRect(),cam,aspect,feet);
            if(geo::kView.Contains(feet[0],feet[1]))detail::Ring(&b.quads,feet[0],feet[1],together>2 ? 44.f : 56.f,16,5,kRing);
        }
        vp_.DrawCameras(b,at_);
    }
    void DrawList(ar::Layer& b,const rm::Unit& u) const noexcept {
        const Env& e=*page_->EnvOf();
        {
            const skin::Rect r=geo::kCall;
            wchar_t name[ar::kTextMost]{};
            roomdialog::UnitPlainName(u,name,ar::kTextMost);
            ui::RowLook look;
            look.cursor=onCall_ && region_==0;look.hover=true;
            ui::RowFill(b,r,look);
            const bool many=page_->Rows()>1;
            if(many){ui::Arrow(b,r.x0+24.f,ui::MidY(r),false,skin::kText);ui::Arrow(b,r.x1-24.f,ui::MidY(r),true,skin::kText);}
            const HostRule& rule=page_->RuleOfRow(pos_.row);
            const bool off=e.online && e.rulesKnown && rule.listed && !rule.enabled;
            ui::Say(b,name,ui::MidX(r),ui::MidY(r),ui::kBody,off ? kRuleOffColour : skin::kText,ar::Align::centre,r.W()-96.f);
        }
        const int soldiers=Soldiers();
        for(int k=0;k*rp::kSquadMost<soldiers;++k){
            wchar_t title[ar::kTextMost]{};
            detail::Put(title,hudtext::Tr(Tx::spSquadTab),k+1);
            ui::Section(b,ui::kList.x0,ui::kList.x1,geo::SquadHead(k),title);
        }
        for(int i=0;i<soldiers;++i){
            const skin::Rect r=geo::Soldier(i);
            const bool here=!onCall_ && pos_.item==i;
            ui::RowLook look;
            look.cursor=here && region_==0;look.picked=here && region_==1;look.hover=at_.Over(r);
            ui::RowFill(b,r,look);
            const float cy=ui::MidY(r);
            if(u.squad.count<=0){ui::Say(b,hudtext::Tr(Tx::roomOwnLoad),r.x0+ui::kPad,cy,ui::kBody,skin::kText,ar::Align::left,r.W()-2*ui::kPad);continue;}
            wchar_t n[ar::kTextMost]{};
            detail::Put(n,L"%d",i+1);
            ui::Say(b,n,r.x0+ui::kPad,cy,ui::kLabel,skin::kTextDim);
            const SupportLook& l=u.squad.look[i];
            if(l.primary!=kStockColour)b.quads.Box(skin::Rect{r.x0+56.f,cy-10.f,r.x0+72.f,cy+10.f},Argb(l.primary));
            if(l.secondary!=kStockColour)b.quads.Box(skin::Rect{r.x0+72.f,cy-10.f,r.x0+80.f,cy+10.f},Argb(l.secondary));
            const bool leader=i%rp::kSquadMost==0;
            const int tag=leader ? ui::Say(b,hudtext::Tr(Tx::armorySqLeader),r.x1-14.f,cy,ui::kSmall,skin::kTextDim,ar::Align::right,120.f) : -1;
            b.GiveWay(ui::Say(b,roomdialog::KindName(static_cast<int>(u.squad.kind[i])),r.x0+96.f,cy,ui::kBody,skin::kText,ar::Align::left,r.W()-110.f),tag,12.f);
        }
        const auto button=[&](const skin::Rect& r,int item,const wchar_t* text,bool usable) noexcept {
            ui::Button(b,r,text,ui::Kind::ghost,usable,at_.Over(r),!onCall_ && region_==0 && pos_.item==item,ui::kLabel);
        };
        button(geo::kAdd,soldiers,hudtext::Tr(Tx::spAddSoldier),CanAdd());
        button(geo::kReset,soldiers+1,hudtext::Tr(Tx::spReset),CanReset());
    }
    void DrawSoldier(ar::Layer& b,const rm::Unit& u) const noexcept {
        const skin::Rect& p=ui::kDetail;
        wchar_t who[ar::kTextMost]{};
        roomdialog::SoldierLine(u,pos_.item,who,ar::kTextMost);
        ui::Say(b,who,p.x0,p.y0+18.f,ui::kHead,skin::kText,ar::Align::left,p.W());
        const int values=Values();
        ar::Pos f=pos_;
        for(f.field=0;f.field<values;++f.field){
            ar::Line l;
            page_->FieldLine(f,&l);
            const skin::Rect r=geo::Field(f.field);
            ui::RowLook look;
            look.cursor=region_==1 && pos_.field==f.field;look.hover=at_.Over(r);
            ui::Stepper(b,r,l.label,l.value,look,true,l.chip);
        }
        if(values>2){
            ui::Section(b,p.x0,p.x1,geo::kPaletteY,colour_==1 ? EDF_TR(L"主色") : EDF_TR(L"副色"));
            const rm::Menu* m=page_->MenuOf();
            const std::int32_t now=colour_==1 ? u.squad.look[pos_.item].primary : u.squad.look[pos_.item].secondary;
            for(int i=0;m && i<=m->palette.count && i<geo::kSwatchesMost;++i){
                const skin::Rect r=geo::Swatch(i);
                const std::int32_t c=i==0 ? kStockColour : m->palette.rgb[i-1];
                ui::Swatch(b,r,Argb(c),EDF_TR(L"原版"),c==now,at_.Over(r));
            }
        }
        const wchar_t* const text[4]={EDF_TR(L"设为队长"),EDF_TR(L"全队同色"),hudtext::Tr(Tx::spCopy),hudtext::Tr(Tx::spRemove)};
        const bool usable[4]={pos_.item%rp::kSquadMost!=0,u.squad.count>1 && values>2,CanAdd(),true};
        for(int i=0;i<4;++i)
            ui::Button(b,geo::Act(i),text[i],i==3 ? ui::Kind::danger : ui::Kind::ghost,usable[i],at_.Over(geo::Act(i)),
                       region_==1 && i>=2 && pos_.field==values+i-2,ui::kLabel);
    }
};

}  // namespace crew::supportpages::squadview
