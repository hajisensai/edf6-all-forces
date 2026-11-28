#pragma once
// 整备的「小队编队」抽屉（设计稿 Squad.dc.html）：顶栏（标题、◀ 小队呼叫 ▶、已改 / 本房间禁用、恢复默认），三个小队面板
// （每队四名士兵的卡片，第一名是队长，末尾虚线「＋添加」），左下 3D（这一小队并排同屏，所选的脚下橙圈；只能显示一个时就
// 只显示所选士兵并在面板上写明），右下所选士兵的字段（兵种、主色、副色、背包，◀▶ 改）与复制 / 移除。
// 数据与规则全在 support_edit_logic.h 的 SquadEdit（字段、编辑、保存批次、3D 规格、并排几人、联机时开房者规则），这里只是
// 抽屉的光标、3D 视口（Viewport：镜头、自由视角）与画面；标题区是 armory_nav.h 的 DrawHeading。
//
// 键位（抽屉外壳 armory_nav.h 管预设、Ctrl+Z、出击、关闭）：
//   ← → / 滚轮          卡片间移动（士兵、＋添加、恢复默认）
//   A / Enter / ↓ / 点击 士兵：进字段；＋添加 / 恢复默认：执行
//   字段里 ↑↓ 选、← → / 滚轮改、A 执行复制 / 移除、B 回卡片（在第一项再按 ↑ 也回）
//   A / D（键盘）       第 1 / 2 / 3 小队
//   LB RB / Q E         换小队呼叫
//   LT RT / Z C / 点击  换镜头；拖动 / 右摇杆转、滚轮（在 3D 上）缩放（Viewport::Look）
//   B / Esc             字段里回卡片，否则关抽屉
#include "armory_nav.h"
#include "support_edit_logic.h"

namespace crew::supportpages::squadview {
namespace nav=crew::armory::nav;

namespace geo {
inline constexpr skin::Rect kTitleBar=nav::kHeadingBar;
inline constexpr skin::Rect kUnitPrev{560,18,604,62};
inline constexpr skin::Rect kUnitNext{1180,18,1224,62};
inline constexpr skin::Rect kReset{1640,18,1872,62};
inline constexpr float kSquadX0=48,kSquadY0=112,kSquadW=592,kSquadH=204,kSquadGap=24;
inline constexpr float kTokenW=134,kTokenPitch=142;
inline constexpr skin::Rect kView3D{48,340,1088,944};
inline constexpr skin::Rect kHole{56,388,1080,936};      // the 3D shows through it (under the panel's caption)
inline constexpr skin::Rect kDetails{1120,340,1872,944};
inline constexpr float kFieldX0=1144,kFieldX1=1848,kFieldY0=420,kFieldPitch=60,kFieldH=52;
inline constexpr int kPanels=kSquadPanels;                 // 12 seats at most: three squads of four
inline skin::Rect Squad(int k) noexcept {
    const float x=kSquadX0+static_cast<float>(k)*(kSquadW+kSquadGap);
    return skin::Rect{x,kSquadY0,x+kSquadW,kSquadY0+kSquadH};
}
inline skin::Rect Token(int i) noexcept {
    const skin::Rect s=Squad(i/rp::kSquadMost);
    const float x=s.x0+16+kTokenPitch*static_cast<float>(i%rp::kSquadMost);
    return skin::Rect{x,s.y0+52,x+kTokenW,s.y1-14};
}
inline skin::Rect Field(int f) noexcept {
    const float y=kFieldY0+kFieldPitch*static_cast<float>(f);
    return skin::Rect{kFieldX0,y,kFieldX1,y+kFieldH};
}
inline rp::ViewRect HoleRect() noexcept { return rp::ViewRect{kHole.x0,kHole.y0,kHole.W(),kHole.H()}; }
}  // namespace geo

class SquadView final : public nav::DrawerView {
public:
    void Attach(SquadEdit* edit,bool preview=true) noexcept {
        page_=edit;preview_=preview;
        vp_.area=geo::kHole;   // the view's Look and the runtime's placement use this drawer's 3D panel
    }
    // The 3D viewport (its camera, 自由 turned by hand, the panel it shows in): the runtime places the model by it.
    const Viewport& View() const noexcept { return vp_; }
    float aspect=16.f/9.f;   // the screen's (room_preview.cpp reads the window's; the runtime sets it): the floor rings
    // The cursor (row: the squad call; item: SquadEdit's items: the soldiers / own load, ＋添加 at Soldiers(), 恢复默认
    // after it; field: the soldier's field while Region() is 1).
    const ar::Pos& At() const noexcept { return pos_; }
    int Region() const noexcept { return region_; }   // 0 the cards, 1 the selected soldier's fields
    // Where the 3D looks (the selected soldier; on ＋添加 / 恢复默认 the last soldier): the runtime's PreviewOf / SquadOf.
    ar::Pos PreviewAt() const noexcept {
        ar::Pos p=pos_;
        p.field=0;
        const rm::Unit* u=Unit();
        if(u && u->squad.count>0 && p.item>=u->squad.count)p.item=u->squad.count-1;
        return p;
    }
    // The soldiers the 3D shows side by side (0: none shown, 1: the selected soldier alone).
    int Together() const noexcept {
        if(!Hole(nullptr))return 0;
        const int n=page_->SquadOf(PreviewAt(),nullptr);
        return n>=2 ? n : 1;
    }

    void Open(int row,int) noexcept override {
        pos_=ar::Pos{0,row,0,0};
        region_=0;hoverKnown_=false;
        if(page_ && page_->Rows()>0)pos_.row=ar::detail::Clamp(row,0,page_->Rows()-1);
        Settle();
    }
    bool Frame(const nav::DrawerKeys& k) noexcept override {
        const ar::Input& in=*k.in;
        const bool* press=k.press;
        if(!page_ || page_->Rows()<=0)return false;
        Settle();
        bool took=false;
        // look round the 3D (drag, right stick, the wheel over it)
        const int looked=preview_ ? vp_.Look(in,Hole(nullptr),page_->StandYaw()) : 0;
        const int wheel=looked&ar::kLookWheel ? 0 : in.wheel;
        // the squad call
        const int dunit=(press[ar::kTabNext] ? 1 : 0)-(press[ar::kTabPrev] ? 1 : 0);
        if(dunit)SetUnit(ar::detail::Wrap(pos_.row+dunit,page_->Rows()));
        // the camera
        const int dcam=(press[ar::kSubNext] ? 1 : 0)-(press[ar::kSubPrev] ? 1 : 0);
        if(dcam)vp_.Cycle(dcam);
        // 第 1 / 2 / 3 小队 (A / D from the keyboard: the right stick turns the 3D)
        const bool keyA=press[ar::kAltPrev] && !(in.stickKeys&ar::KeyBit(ar::kAltPrev));
        const bool keyD=press[ar::kAltNext] && !(in.stickKeys&ar::KeyBit(ar::kAltNext));
        if((keyA || keyD) && Panels()>=2){
            const int at=pos_.item/rp::kSquadMost<Panels() ? pos_.item/rp::kSquadMost : 0;
            pos_.item=rp::kSquadMost*ar::detail::Wrap(at+(keyD ? 1 : -1),Panels());
            region_=0;
            Settle();
        }
        const int dy=(press[ar::kDown] || press[ar::kKeyS] ? 1 : 0)-(press[ar::kUp] || press[ar::kKeyW] ? 1 : 0);
        const int dx=(press[ar::kRight] ? 1 : 0)-(press[ar::kLeft] ? 1 : 0);
        if(region_==0){
            if(dx)Move(dx);
            if(wheel && in.pointer && !geo::kView3D.Contains(in.x,in.y))Move(wheel>0 ? -1 : 1);
            if(dy>0 || press[ar::kConfirm]){
                if(OnSoldier()){region_=1;pos_.field=0;}
                else if(press[ar::kConfirm])page_->Activate(pos_);
            }
        }else{
            if(dy<0 && pos_.field<=0)region_=0;
            else if(dy)pos_.field=ar::detail::Clamp(pos_.field+dy,0,page_->Fields(pos_)-1);
            if(dx)page_->Step(pos_,dx);
            if(wheel && in.pointer && geo::kDetails.Contains(in.x,in.y))page_->Step(pos_,wheel>0 ? 1 : -1);
            if(press[ar::kConfirm])page_->Activate(pos_);
            if(press[ar::kCancel]){region_=0;took=true;}
        }
        Settle();
        // the pointer: hovering picks, a click does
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
    // The 3D panel's hole: the preview on and the selected soldier has a model (a unit with no soldiers set has none).
    bool Hole(ar::skin::Rect* out) const noexcept override {
        const Env* e=page_ ? page_->EnvOf() : nullptr;
        const rm::Unit* u=Unit();
        if(!preview_ || !e || !e->previewOn || !u || u->squad.count<=0)return false;
        const ar::Pos p=PreviewAt();
        if(!page_->PreviewOf(p,nullptr))return false;
        if(out)*out=geo::kHole;
        return true;
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const uichrome::Key keys[6]={
            Caps(hudtext::Tr(region_==1 ? Tx::armoryUnitHintStep : Tx::armorySqHintPick),L"\x271A",nullptr,L"\x2190\x2192",
                 nullptr),
            Caps(hudtext::Tr(Tx::armorySqHintEdit),L"A",nullptr,L"Enter",nullptr),
            Caps(hudtext::Tr(Tx::armorySqHintUnit),L"LB",L"RB",L"Q",L"E"),
            Caps(hudtext::Tr(Tx::armorySqHintSquad),nullptr,nullptr,L"A",L"D"),
            Caps(hudtext::Tr(Tx::armoryUnitHintCam),L"LT",L"RT",L"Z",L"C"),
            Caps(hudtext::Tr(Tx::armoryUnitHintBack),L"B",nullptr,L"Esc",nullptr,true)};
        int n=0;
        for(int i=0;i<6 && n<most;++i){
            if(i==3 && Panels()<2)continue;
            out[n++]=keys[i];
        }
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
        nav::HeadingPath(hudtext::Tr(Tx::armoryHubTitle),hudtext::Tr(Tx::armorySqTitle),path,ar::kTextMost);
        nav::DrawHeading(b,geo::kTitleBar,nav::Heading{hudtext::Tr(Tx::armorySqTitle),path,nullptr,
                                                       geo::kUnitPrev.x0-64},true);
        const rm::Unit* u=Unit();
        if(!u){
            b.Say(hudtext::Tr(Tx::armorySqNone),48,130,24,skin::kTextDim,ar::Align::left,false,1800);
            return;
        }
        DrawTop(b,*u);
        for(int k=0;k<Panels();++k)DrawSquad(b,*u,k);
        DrawView(b,*u,shown);
        DrawDetails(b,*u);
    }

private:
    SquadEdit* page_=nullptr;
    Viewport vp_{};
    bool preview_=true;
    ar::Pos pos_{};
    int region_=0;
    bool hoverKnown_=false;
    float hoverX_=0,hoverY_=0;

    const rm::Unit* Unit() const noexcept { return page_ ? page_->UnitOfRow(pos_.row) : nullptr; }
    // SquadEdit's items: the soldiers (or the unit's own load when none), ＋添加, 恢复默认.
    int Soldiers() const noexcept {
        const rm::Unit* u=Unit();
        return !u ? 0 : u->squad.count>0 ? u->squad.count : 1;
    }
    bool CanAdd() const noexcept { const rm::Unit* u=Unit(); return u && u->squad.count<u->seats; }
    bool CanReset() const noexcept { const rm::Unit* u=Unit(); return u && u->squad.count>0; }
    bool OnSoldier() const noexcept {
        const rm::Unit* u=Unit();
        return u && pos_.item>=0 && pos_.item<u->squad.count;
    }
    // The squad panels drawn: those the seats fill (at least one).
    int Panels() const noexcept {
        const rm::Unit* u=Unit();
        if(!u)return 0;
        const int seats=u->seats>0 ? u->seats : 1;
        const int n=(seats+rp::kSquadMost-1)/rp::kSquadMost;
        return n<1 ? 1 : n>geo::kPanels ? geo::kPanels : n;
    }
    // The card of item `i` (its token in the squad panels; 恢复默认: the top bar's button).
    bool CardOf(int i,skin::Rect* out) const noexcept {
        const int s=Soldiers();
        if(i>=0 && i<s){*out=geo::Token(i);return true;}
        if(i==s && CanAdd()){*out=geo::Token(s);return true;}
        if(i==s+1 && CanReset()){*out=geo::kReset;return true;}
        return false;
    }
    bool Navigable(int i) const noexcept { skin::Rect r; return CardOf(i,&r); }
    void Move(int d) noexcept {
        const int last=Soldiers()+1;
        for(int i=pos_.item+d;i>=0 && i<=last;i+=d)
            if(Navigable(i)){pos_.item=i;return;}
    }
    // The cursor kept on something there (after an edit, a removal, another squad call).
    void Settle() noexcept {
        if(!page_ || page_->Rows()<=0){pos_=ar::Pos{};region_=0;return;}
        pos_.row=ar::detail::Clamp(pos_.row,0,page_->Rows()-1);
        const int last=Soldiers()+1;
        pos_.item=ar::detail::Clamp(pos_.item,0,last);
        if(!Navigable(pos_.item)){
            int i=pos_.item;
            while(i>0 && !Navigable(i))--i;
            pos_.item=i;
        }
        if(region_==1){
            const int n=OnSoldier() ? page_->Fields(pos_) : 0;
            if(n<=0)region_=0;
            else pos_.field=ar::detail::Clamp(pos_.field,0,n-1);
        }
        if(region_==0)pos_.field=0;
    }
    void SetUnit(int row) noexcept {
        if(row==pos_.row)return;
        pos_=ar::Pos{0,row,0,0};
        region_=0;
        Settle();
    }
    void Hover(float x,float y) noexcept {
        const int last=Soldiers()+1;
        for(int i=0;i<=last;++i){
            skin::Rect r;
            if(CardOf(i,&r) && r.Contains(x,y) && i<=Soldiers()){
                if(pos_.item!=i)region_=0;
                pos_.item=i;
                return;
            }
        }
        if(OnSoldier()){
            const int n=page_->Fields(pos_);
            for(int f=0;f<n;++f)if(geo::Field(f).Contains(x,y)){region_=1;pos_.field=f;return;}
        }
    }
    bool Click(float x,float y) noexcept {
        if(geo::kUnitPrev.Contains(x,y)){SetUnit(ar::detail::Wrap(pos_.row-1,page_->Rows()));return true;}
        if(geo::kUnitNext.Contains(x,y)){SetUnit(ar::detail::Wrap(pos_.row+1,page_->Rows()));return true;}
        for(int c=0;c<rp::kCameraPresetCount;++c)
            if(CamButton(c,geo::kHole).Contains(x,y)){vp_.SetCamera(c);return true;}
        const int last=Soldiers()+1;
        for(int i=0;i<=last;++i){
            skin::Rect r;
            if(!CardOf(i,&r) || !r.Contains(x,y))continue;
            pos_.item=i;
            if(OnSoldier()){region_=1;pos_.field=0;}
            else{region_=0;page_->Activate(pos_);}
            return true;
        }
        if(OnSoldier()){
            const int n=page_->Fields(pos_);
            for(int f=0;f<n;++f){
                if(!geo::Field(f).Contains(x,y))continue;
                const bool again=region_==1 && pos_.field==f;
                region_=1;pos_.field=f;
                ar::Line l;
                page_->FieldLine(pos_,&l);
                if(l.acts)page_->Activate(pos_);
                else if(again || l.steps)page_->Step(pos_,x<geo::Field(f).x0+geo::Field(f).W()/2 ? -1 : 1);
                return true;
            }
        }
        // a soldier of the squad standing side by side: his column picks him
        const int together=Together();
        if(together>=2){
            const int c=rp::SquadSlotAt(geo::HoleRect(),together,x,y);
            if(c>=0){
                pos_.item=PreviewAt().item/rp::kSquadMost*rp::kSquadMost+c;
                region_=0;
                return true;
            }
        }
        return geo::kTitleBar.Contains(x,y) || geo::kDetails.Contains(x,y);
    }

    void DrawTop(ar::Layer& b,const rm::Unit& u) const noexcept {
        const Env& e=*page_->EnvOf();
        wchar_t name[ar::kTextMost]{};
        roomdialog::UnitLine(u,name,ar::kTextMost);
        const int units=page_->Rows();
        if(units>1){
            skin::Button(&b.quads,geo::kUnitPrev,false);
            skin::Button(&b.quads,geo::kUnitNext,false);
            b.Say(L"\x25C0",(geo::kUnitPrev.x0+geo::kUnitPrev.x1)/2,geo::kUnitPrev.y0+8,24,skin::kText,ar::Align::centre);
            b.Say(L"\x25B6",(geo::kUnitNext.x0+geo::kUnitNext.x1)/2,geo::kUnitNext.y0+8,24,skin::kText,ar::Align::centre);
        }
        b.Say(name,(geo::kUnitPrev.x1+geo::kUnitNext.x0)/2,24,28,uichrome::kBarInk,ar::Align::centre,true,
              geo::kUnitNext.x0-geo::kUnitPrev.x1-16);
        float x=geo::kUnitNext.x1+20;
        if(rm::UnitChanged(u)){
            b.quads.Box(skin::Rect{x,26,x+110,56},0xFFF0C010u);
            b.Say(hudtext::Tr(Tx::armoryUnitChanged),x+55,29,20,skin::kTextDark,ar::Align::centre,true,104);
            x+=124;
        }
        const HostRule& r=page_->RuleOfRow(pos_.row);
        if(e.online && e.rulesKnown && r.listed && !r.enabled)
            b.Say(hudtext::Tr(Tx::armoryUnitDisabled),x,29,22,kRuleOffColour,ar::Align::left,true,geo::kReset.x0-x-16);
        if(CanReset()){
            const bool at=pos_.item==Soldiers()+1;
            skin::Button(&b.quads,geo::kReset,at);
            b.Say(hudtext::Tr(Tx::spReset),(geo::kReset.x0+geo::kReset.x1)/2,geo::kReset.y0+10,22,skin::TextOn(at),
                  ar::Align::centre,at,geo::kReset.W()-12);
            if(at && region_==0)skin::Cursor(&b.quads,geo::kReset);
        }
    }
    void DrawSquad(ar::Layer& b,const rm::Unit& u,int k) const noexcept {
        const skin::Rect s=geo::Squad(k);
        skin::Panel(&b.quads,s);
        wchar_t title[ar::kTextMost]{};
        detail::Put(title,hudtext::Tr(Tx::spSquadTab),k+1);
        const bool here=PreviewAt().item/rp::kSquadMost==k;
        b.Say(title,s.x0+16,s.y0+12,24,here ? skin::kCursor : skin::kText,ar::Align::left,true,s.W()-32);
        const int soldiers=Soldiers();
        for(int j=0;j<rp::kSquadMost;++j){
            const int i=k*rp::kSquadMost+j;
            if(i>=u.seats && !(i==0 && u.squad.count==0))break;
            const skin::Rect r=geo::Token(i);
            const bool at=pos_.item==i;
            if(i<soldiers){
                skin::Cell(&b.quads,r);
                if(u.squad.count>0){
                    const SupportLook& l=u.squad.look[i];
                    b.quads.Box(skin::Rect{r.x0+12,r.y0+12,r.x0+44,r.y0+44},rm::Rgba(l.primary));
                    b.quads.Box(skin::Rect{r.x0+44,r.y0+12,r.x0+60,r.y0+44},rm::Rgba(l.secondary));
                    wchar_t number[ar::kTextMost]{};
                    detail::Put(number,L"%d",i+1);
                    b.Say(number,r.x1-12,r.y0+14,22,skin::kTextDim,ar::Align::right);
                    b.Say(roomdialog::KindName(static_cast<int>(u.squad.kind[i])),r.x0+12,r.y0+58,22,skin::kText,
                          ar::Align::left,at,r.W()-20);
                    if(i%rp::kSquadMost==0)
                        b.Say(hudtext::Tr(Tx::armorySqLeader),r.x0+12,r.y0+96,18,skin::kCursor,ar::Align::left,true,
                              r.W()-20);
                }else{
                    b.Say(hudtext::Tr(Tx::roomOwnLoad),r.x0+12,r.y0+58,22,skin::kText,ar::Align::left,at,r.W()-20);
                }
            }else if(i==soldiers && CanAdd()){
                detail::Frame(&b.quads,r,skin::kTextDim);   // the dashed ＋添加
                b.Say(hudtext::Tr(Tx::armorySqAdd),(r.x0+r.x1)/2,(r.y0+r.y1)/2-12,22,skin::kTextDim,ar::Align::centre,
                      false,r.W()-12);
            }else{
                continue;   // a seat left empty past ＋添加
            }
            if(at && region_==0)skin::Cursor(&b.quads,r);
            else if(at)detail::Frame(&b.quads,r,skin::kCursor);
        }
    }
    void DrawView(ar::Layer& b,const rm::Unit& u,bool shown) const noexcept {
        const Env& e=*page_->EnvOf();
        const skin::Rect& v=geo::kView3D;
        const float x=v.x0+16,w=v.W()-32;
        // the caption says what the 3D shows (the squad side by side, or the selected soldier alone)
        wchar_t caption[ar::kTextMost]{};
        const int together=Together();
        if(!preview_ || !e.previewOn)ar::CopyText(caption,ar::kTextMost,hudtext::Tr(Tx::spPreviewOff));
        else if(u.squad.count<=0)ar::CopyText(caption,ar::kTextMost,hudtext::Tr(Tx::armorySqNoSoldier));
        else if(together>=2)detail::Put(caption,hudtext::Tr(Tx::armorySqTogether),PreviewAt().item/rp::kSquadMost+1,together);
        else ar::CopyText(caption,ar::kTextMost,hudtext::Tr(Tx::spOnlySelected));
        b.Say(caption,x,v.y0+12,22,together>=2 || !shown ? skin::kTextDim : skin::kText,ar::Align::left,false,w);
        if(!shown)return;
        detail::Frame(&b.quads,geo::kHole,skin::kCellEdge);
        static constexpr Tx kCams[rp::kCameraPresetCount]={Tx::spCamFree,Tx::spCamFront,Tx::spCamSide,Tx::spCamTop,Tx::spCamClose};
        for(int c=0;c<rp::kCameraPresetCount;++c){
            const skin::Rect r=CamButton(c,geo::kHole);
            const bool at=c==vp_.CameraIndex();
            skin::Tab(&b.quads,r,at);
            b.Say(hudtext::Tr(kCams[c]),(r.x0+r.x1)/2,r.y0+6,20,skin::TextOn(at),ar::Align::centre,false,r.W()-8);
        }
        // the floor rings: each where the preview places that soldier (its column of the hole, the same camera)
        const rp::ViewCamera cam=vp_.Camera();
        const ar::Pos p=PreviewAt();
        if(together<2){
            float feet[2];
            rp::FeetOf(geo::HoleRect(),cam,aspect,feet);
            if(geo::kHole.Contains(feet[0],feet[1]))detail::Ring(&b.quads,feet[0],feet[1],60,16,5,kRing);
            return;
        }
        const int at=p.item%rp::kSquadMost;
        for(int c=0;c<together;++c){
            float feet[2];
            rp::FeetOf(rp::SquadRectOf(geo::HoleRect(),together,c),cam,aspect,feet);
            if(!geo::kHole.Contains(feet[0],feet[1]))continue;   // 特写: the feet under the panel
            detail::Ring(&b.quads,feet[0],feet[1],together>2 ? 44.f : 56.f,16,5,c==at ? kRing : kRingOther);
        }
    }
    void DrawDetails(ar::Layer& b,const rm::Unit& u) const noexcept {
        const skin::Rect& d=geo::kDetails;
        skin::Panel(&b.quads,d);
        const float x=d.x0+24,w=d.W()-48;
        if(!OnSoldier()){
            b.Say(hudtext::Tr(Tx::armorySqPick),x,d.y0+24,24,skin::kTextDim,ar::Align::left,false,w);
        }else{
            wchar_t who[ar::kTextMost]{};
            roomdialog::SoldierLine(u,pos_.item,who,ar::kTextMost);
            b.Say(who,x,d.y0+20,28,skin::kText,ar::Align::left,true,w);
            ar::Pos f=pos_;
            const int n=page_->Fields(f);
            for(f.field=0;f.field<n;++f.field){
                const skin::Rect r=geo::Field(f.field);
                ar::Line l;
                page_->FieldLine(f,&l);
                const bool at=region_==1 && pos_.field==f.field;
                skin::Cell(&b.quads,r);
                const std::uint32_t col=l.dim ? skin::kTextDim : skin::kText;
                if(l.acts){
                    b.Say(l.label,(r.x0+r.x1)/2,r.y0+13,22,col,ar::Align::centre,at,r.W()-24);
                }else{
                    b.Say(l.label,r.x0+16,r.y0+13,22,skin::kTextDim,ar::Align::left,false,200);
                    wchar_t value[ar::kTextMost]{};
                    detail::Put(value,L"\x25C0  %ls  \x25B6",l.value);
                    if(l.chip)b.quads.Box(skin::Rect{r.x0+232,r.y0+12,r.x0+260,r.y0+40},l.chip);
                    b.Say(value,r.x1-16,r.y0+13,22,col,ar::Align::right,at,r.W()-300);
                }
                if(at)skin::Cursor(&b.quads,r);
            }
        }
        // online: the host's rule for this call (read-only; a guest's until the host's word came: waiting)
        const Env& e=*page_->EnvOf();
        if(e.online){
            wchar_t rule[ar::kTextMost]{};
            bool refused=false;
            RuleText(e,page_->RuleOfRow(pos_.row),rule,ar::kTextMost,&refused);
            b.Say(rule,x,d.y1-120,22,refused ? kRuleOffColour : skin::kText,ar::Align::left,true,w);
            b.Say(hudtext::Tr(e.host ? Tx::spHostRules : Tx::spGuestRules),x,d.y1-88,18,skin::kTextDim,ar::Align::left,
                  false,w);
        }
        b.Say(hudtext::Tr(Tx::armorySqNote),x,d.y1-48,20,skin::kTextDim,ar::Align::left,false,w);
    }
};

// The hub's squad cards: SquadEdit's units.
class SquadCards final : public nav::Cards {
public:
    explicit SquadCards(const SquadEdit* edit=nullptr) noexcept : edit_(edit) {}
    void Attach(const SquadEdit* edit) noexcept { edit_=edit; }
    int Count(int) const noexcept override { return edit_ ? edit_->Rows() : 0; }
    void CardLine(int,int row,ar::Line* out) const noexcept override { if(edit_)edit_->RowLine(row,out); }
private:
    const SquadEdit* edit_=nullptr;
};

}  // namespace crew::supportpages::squadview
