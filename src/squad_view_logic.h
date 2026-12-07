#pragma once
// 装配工作区 — 支援小队编成子页（统一顶栏 y=0..80 下方：装配子模式次栏 + 小队呼叫切换栏 + 3小队卡片 + 左下3D + 右下队员字段/队长提升/全队同色/色板）。
// 数据与规则全在 support_edit_logic.h 的 SquadEdit。
#include "armory_nav.h"
#include "support_edit_logic.h"

namespace crew::supportpages::squadview {
namespace nav=crew::armory::nav;

namespace geo {
inline constexpr skin::Rect kTitleBar=nav::kHeadingBar;
// [装配] Sub-bar (y = 84..128)
inline constexpr int kSubTabs=4;
inline skin::Rect SubTab(int i) noexcept {
    const float w=240.f, gap=10.f, x=48.f+static_cast<float>(i)*(w+gap);
    return skin::Rect{x,86,x+w,126};
}

// Squad call switcher bar (y = 136..178), separated cleanly from horizontal soldier card navigation
inline constexpr skin::Rect kUnitPrev{48,136,92,176};
inline constexpr skin::Rect kUnitNext{660,136,704,176};
inline constexpr skin::Rect kReset{1664,136,1872,176};

inline constexpr float kSquadX0=48,kSquadY0=186,kSquadW=592,kSquadH=196,kSquadGap=24;
inline constexpr float kTokenW=134,kTokenPitch=142;
inline constexpr skin::Rect kView3D{48,396,1088,996};
inline constexpr skin::Rect kHole{56,440,1080,988};
inline constexpr skin::Rect kDetails{1120,396,1872,996};
inline constexpr skin::Rect kBtnPromote{1144,454,1486,490};
inline constexpr skin::Rect kBtnSyncColor{1502,454,1848,490};
inline constexpr float kFieldX0=1144,kFieldX1=1848,kFieldY0=504,kFieldPitch=52,kFieldH=46;
inline constexpr skin::Rect kPaletteBox{1144,504,1848,844};
inline constexpr int kPaletteCols=7;
inline skin::Rect PaletteTile(int idx) noexcept {
    const int col=idx%kPaletteCols, row=idx/kPaletteCols;
    const float w=94.f, h=42.f, gx=6.f, gy=6.f;
    const float x=kPaletteBox.x0+10.f+static_cast<float>(col)*(w+gx);
    const float y=kPaletteBox.y0+46.f+static_cast<float>(row)*(h+gy);
    return skin::Rect{x,y,x+w,y+h};
}
inline constexpr int kPanels=kSquadPanels;
inline skin::Rect Squad(int k) noexcept {
    const float x=kSquadX0+static_cast<float>(k)*(kSquadW+kSquadGap);
    return skin::Rect{x,kSquadY0,x+kSquadW,kSquadY0+kSquadH};
}
inline skin::Rect Token(int i) noexcept {
    const skin::Rect s=Squad(i/rp::kSquadMost);
    const float x=s.x0+16+kTokenPitch*static_cast<float>(i%rp::kSquadMost);
    return skin::Rect{x,s.y0+48,x+kTokenW,s.y1-12};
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
        vp_.area=geo::kHole;
    }
    const Viewport& View() const noexcept { return vp_; }
    float aspect=16.f/9.f;
    const ar::Pos& At() const noexcept { return pos_; }
    int Region() const noexcept { return region_; }   // 0 the cards, 1 the selected soldier's fields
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
        region_=0;hoverKnown_=false;hoverAdd_=false;paletteField_=-1;reqSwitch_=-1;
        if(page_ && page_->Rows()>0)pos_.row=ar::detail::Clamp(row,0,page_->Rows()-1);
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
        // Visual 42-color Swatch Picker modal inside Details
        if(paletteField_>0){
            if(press[ar::kCancel] || (in.pointer && press[ar::kMouseRight])){paletteField_=-1;return true;}
            if(in.pointer && press[ar::kMouseLeft]){
                if(ClickPalette(in.x,in.y)){paletteField_=-1;return true;}
                if(!geo::kPaletteBox.Contains(in.x,in.y)){paletteField_=-1;return true;}
            }
            return true;
        }
        const int looked=preview_ ? vp_.Look(in,Hole(nullptr),page_->StandYaw()) : 0;
        const int wheel=looked&ar::kLookWheel ? 0 : in.wheel;
        const int dunit=(press[ar::kTabNext] ? 1 : 0)-(press[ar::kTabPrev] ? 1 : 0);
        if(dunit)SetUnit(ar::detail::Wrap(pos_.row+dunit,page_->Rows()));
        const int dcam=(press[ar::kSubNext] ? 1 : 0)-(press[ar::kSubPrev] ? 1 : 0);
        if(dcam)vp_.Cycle(dcam);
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
            if(press[ar::kConfirm]){
                if(pos_.field==1 || pos_.field==2)paletteField_=pos_.field;
                else page_->Activate(pos_);
            }
            if(press[ar::kCancel]){region_=0;took=true;}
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
    bool HasPendingEdits() const noexcept override { return page_ && page_->Pending(); }
    int TakeSwitch() noexcept override { const int r=reqSwitch_;reqSwitch_=-1;return r; }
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
            Caps(hudtext::Tr(Tx::armorySqHintSquad),nullptr,nullptr,L"A",L"D"),
            Caps(hudtext::Tr(Tx::armoryUnitHintCam),L"LT",L"RT",L"Z",L"C"),
            Caps(hudtext::Tr(Tx::armoryUnitHintBack),L"B",nullptr,L"Esc",nullptr,true),
            Caps(nullptr,nullptr,nullptr,nullptr,nullptr)};
        int n=0;
        for(int i=0;i<5 && n<most;++i){
            if(i==2 && Panels()<2)continue;
            out[n++]=keys[i];
        }
        return n;
    }
    void Build(ar::Layer* base) const noexcept override {
        ar::Layer& b=*base;
        // [装配] Sub-bar
        static constexpr const wchar_t* kSubNames[geo::kSubTabs]={
            L"\x673A\x7532\x4E0E\x81EA\x5B9A\x4E49\x8F7D\x5177",
            L"\x6218\x673A\x4E0E\x5766\x514B\x6302\x8F7D",
            L"\x652F\x63F4\x5C0F\x961F\x7F16\x6210",
            L"\x652F\x63F4\x4E58\x5458\x914D\x8272"};
        for(int i=0;i<geo::kSubTabs;++i){
            const skin::Rect r=geo::SubTab(i);
            const bool on=i==2;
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
        const rm::Unit* u=Unit();
        if(!u){
            b.Say(hudtext::Tr(Tx::armorySqNone),48,150,24,skin::kTextDim,ar::Align::left,false,1800);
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
    bool hoverAdd_=false;
    int paletteField_=-1;   // 1 = primary colour picker open, 2 = secondary colour picker open
    int reqSwitch_=-1;

    const rm::Unit* Unit() const noexcept { return page_ ? page_->UnitOfRow(pos_.row) : nullptr; }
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
    int Panels() const noexcept {
        const rm::Unit* u=Unit();
        if(!u)return 0;
        const int seats=u->seats>0 ? u->seats : 1;
        const int n=(seats+rp::kSquadMost-1)/rp::kSquadMost;
        return n<1 ? 1 : n>geo::kPanels ? geo::kPanels : n;
    }
    bool CardOf(int i,skin::Rect* out) const noexcept {
        const int s=Soldiers();
        if(i>=0 && i<s){*out=geo::Token(i);return true;}
        if(i==s && CanAdd()){*out=geo::Token(s);return true;}
        return false;
    }
    bool Navigable(int i) const noexcept { skin::Rect r; return CardOf(i,&r); }
    void Move(int d) noexcept {
        // Horizontal navigation only traverses soldiers + ＋添加 (NEVER jumps into 恢复默认!)
        const int last=Soldiers();
        for(int i=pos_.item+d;i>=0 && i<=last;i+=d)
            if(Navigable(i)){pos_.item=i;return;}
    }
    void Settle() noexcept {
        if(!page_ || page_->Rows()<=0){pos_=ar::Pos{};region_=0;return;}
        pos_.row=ar::detail::Clamp(pos_.row,0,page_->Rows()-1);
        const int last=Soldiers();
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
        region_=0;paletteField_=-1;
        Settle();
    }
    // Hovering ＋添加 ONLY highlights visually; never steals focus from selected soldier's details panel!
    void Hover(float x,float y) noexcept {
        hoverAdd_=false;
        const int s=Soldiers();
        if(CanAdd()){
            skin::Rect addR{};
            if(CardOf(s,&addR) && addR.Contains(x,y)){hoverAdd_=true;return;}
        }
        for(int i=0;i<s;++i){
            skin::Rect r;
            if(CardOf(i,&r) && r.Contains(x,y)){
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
    bool ClickSubBar(float x,float y) noexcept {
        for(int i=0;i<geo::kSubTabs;++i){
            if(!geo::SubTab(i).Contains(x,y))continue;
            if(i!=2)reqSwitch_=nav::kVehicles;
            return true;
        }
        return false;
    }
    bool ClickPalette(float x,float y) noexcept {
        const rm::Menu* m=page_ ? page_->MenuOf() : nullptr;
        if(!m)return false;
        const bool primary=paletteField_==1;
        const int total=m->palette.count+1;
        for(int idx=0;idx<total && idx<42;++idx){
            if(!geo::PaletteTile(idx).Contains(x,y))continue;
            const std::int32_t col=idx==0 ? kStockColour : m->palette.rgb[idx-1];
            page_->SetSoldierColour(pos_,primary,col);
            return true;
        }
        return false;
    }
    bool Click(float x,float y) noexcept {
        if(ClickSubBar(x,y))return true;
        if(geo::kUnitPrev.Contains(x,y)){SetUnit(ar::detail::Wrap(pos_.row-1,page_->Rows()));return true;}
        if(geo::kUnitNext.Contains(x,y)){SetUnit(ar::detail::Wrap(pos_.row+1,page_->Rows()));return true;}
        if(CanReset() && geo::kReset.Contains(x,y)){
            ar::Pos rpPos=pos_;
            rpPos.item=Soldiers()+1;
            rpPos.field=0;
            page_->Activate(rpPos);
            return true;
        }
        for(int c=0;c<rp::kCameraPresetCount;++c)
            if(CamButton(c,geo::kHole).Contains(x,y)){vp_.SetCamera(c);return true;}
        const int last=Soldiers();
        for(int i=0;i<=last;++i){
            skin::Rect r;
            if(!CardOf(i,&r) || !r.Contains(x,y))continue;
            pos_.item=i;
            if(OnSoldier()){region_=1;pos_.field=0;}
            else{region_=0;page_->Activate(pos_);}
            return true;
        }
        if(OnSoldier()){
            // Quick [设为队长] & [全队同色] buttons
            if(geo::kBtnPromote.Contains(x,y)){
                if(page_->PromoteLeader(pos_))pos_.item=(pos_.item/4)*4;
                return true;
            }
            if(geo::kBtnSyncColor.Contains(x,y)){
                page_->ApplySquadColour(pos_);
                return true;
            }
            const int n=page_->Fields(pos_);
            for(int f=0;f<n;++f){
                if(!geo::Field(f).Contains(x,y))continue;
                region_=1;pos_.field=f;
                ar::Line l;
                page_->FieldLine(pos_,&l);
                // Clicking the swatch chip area on Primary/Secondary opens visual 42-color Swatch Grid!
                if((f==1 || f==2) && x>=geo::Field(f).x0+220 && x<=geo::Field(f).x0+280){
                    paletteField_=f;
                    return true;
                }
                if(l.acts)page_->Activate(pos_);
                else if(l.steps)page_->Step(pos_,x<geo::Field(f).x0+geo::Field(f).W()*0.5f ? -1 : 1);
                return true;
            }
        }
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
        roomdialog::UnitPlainName(u,name,ar::kTextMost);
        const int units=page_->Rows();
        if(units>1){
            skin::Pill(&b.quads,geo::kUnitPrev,uiskin::State::normal,false,hoverKnown_ && geo::kUnitPrev.Contains(hoverX_,hoverY_));
            skin::Pill(&b.quads,geo::kUnitNext,uiskin::State::normal,false,hoverKnown_ && geo::kUnitNext.Contains(hoverX_,hoverY_));
            b.Say(L"\x25C0",(geo::kUnitPrev.x0+geo::kUnitPrev.x1)*0.5f,geo::kUnitPrev.y0+6,22,skin::kText,ar::Align::centre);
            b.Say(L"\x25B6",(geo::kUnitNext.x0+geo::kUnitNext.x1)*0.5f,geo::kUnitNext.y0+6,22,skin::kText,ar::Align::centre);
        }
        b.Say(name,(geo::kUnitPrev.x1+geo::kUnitNext.x0)*0.5f,142,24,skin::kText,ar::Align::centre,true,
              geo::kUnitNext.x0-geo::kUnitPrev.x1-16);
        float x=geo::kUnitNext.x1+20;
        if(rm::UnitChanged(u)){
            b.quads.Box(skin::Rect{x,142,x+96,170},0xFFF0C010u);
            b.Say(hudtext::Tr(Tx::armoryUnitChanged),x+48,145,18,skin::kTextDark,ar::Align::centre,true,90);
            x+=110;
        }
        const HostRule& r=page_->RuleOfRow(pos_.row);
        if(e.online && e.rulesKnown && r.listed && !r.enabled)
            b.Say(hudtext::Tr(Tx::armoryUnitDisabled),x,145,20,kRuleOffColour,ar::Align::left,true,geo::kReset.x0-x-16);
        if(CanReset()){
            skin::Pill(&b.quads,geo::kReset,uiskin::State::normal,false,hoverKnown_ && geo::kReset.Contains(hoverX_,hoverY_));
            b.Say(hudtext::Tr(Tx::spReset),(geo::kReset.x0+geo::kReset.x1)*0.5f,geo::kReset.y0+8,20,skin::kText,
                  ar::Align::centre,true,geo::kReset.W()-12);
        }
    }
    void DrawSquad(ar::Layer& b,const rm::Unit& u,int k) const noexcept {
        const skin::Rect s=geo::Squad(k);
        skin::PanelSolid(&b.quads,s);
        wchar_t title[ar::kTextMost]{};
        detail::Put(title,hudtext::Tr(Tx::spSquadTab),k+1);
        const bool here=PreviewAt().item/rp::kSquadMost==k;
        b.Say(title,s.x0+16,s.y0+10,22,here ? skin::kCursor : skin::kText,ar::Align::left,true,s.W()-32);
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
                    b.quads.Box(skin::Rect{r.x0+12,r.y0+10,r.x0+44,r.y0+40},rm::Rgba(l.primary));
                    b.quads.Box(skin::Rect{r.x0+44,r.y0+10,r.x0+60,r.y0+40},rm::Rgba(l.secondary));
                    wchar_t number[ar::kTextMost]{};
                    detail::Put(number,L"%d",i+1);
                    b.Say(number,r.x1-12,r.y0+12,20,skin::kTextDim,ar::Align::right);
                    b.Say(roomdialog::KindName(static_cast<int>(u.squad.kind[i])),r.x0+12,r.y0+52,20,skin::kText,
                          ar::Align::left,at,r.W()-20);
                    if(i%rp::kSquadMost==0)
                        b.Say(hudtext::Tr(Tx::armorySqLeader),r.x0+12,r.y0+88,17,skin::kCursor,ar::Align::left,true,
                              r.W()-20);
                }else{
                    b.Say(hudtext::Tr(Tx::roomOwnLoad),r.x0+12,r.y0+52,20,skin::kText,ar::Align::left,at,r.W()-20);
                }
            }else if(i==soldiers && CanAdd()){
                detail::Frame(&b.quads,r,hoverAdd_ ? skin::kCursor : skin::kTextDim);
                b.Say(hudtext::Tr(Tx::armorySqAdd),(r.x0+r.x1)*0.5f,(r.y0+r.y1)*0.5f-11,20,
                      hoverAdd_ ? skin::kText : skin::kTextDim,ar::Align::centre,hoverAdd_,r.W()-12);
            }else{
                continue;
            }
            if(at && region_==0)skin::Cursor(&b.quads,r);
            else if(at)detail::Frame(&b.quads,r,skin::kCursor);
        }
    }
    void DrawView(ar::Layer& b,const rm::Unit& u,bool shown) const noexcept {
        const Env& e=*page_->EnvOf();
        const skin::Rect& v=geo::kView3D;
        const float x=v.x0+16,w=v.W()-32;
        wchar_t caption[ar::kTextMost]{};
        const int together=Together();
        if(!preview_ || !e.previewOn)ar::CopyText(caption,ar::kTextMost,hudtext::Tr(Tx::spPreviewOff));
        else if(u.squad.count<=0)ar::CopyText(caption,ar::kTextMost,hudtext::Tr(Tx::armorySqNoSoldier));
        else if(together>=2)detail::Put(caption,hudtext::Tr(Tx::armorySqTogether),PreviewAt().item/rp::kSquadMost+1,together);
        else ar::CopyText(caption,ar::kTextMost,hudtext::Tr(Tx::spOnlySelected));
        b.Say(caption,x,v.y0+10,20,together>=2 || !shown ? skin::kTextDim : skin::kText,ar::Align::left,false,w);
        if(!shown)return;
        detail::Frame(&b.quads,geo::kHole,skin::CellEdge());
        static constexpr Tx kCams[rp::kCameraPresetCount]={Tx::spCamFree,Tx::spCamFront,Tx::spCamSide,Tx::spCamTop,Tx::spCamClose};
        for(int c=0;c<rp::kCameraPresetCount;++c){
            const skin::Rect r=CamButton(c,geo::kHole);
            const bool at=c==vp_.CameraIndex();
            skin::Pill(&b.quads,r,at,at,hoverKnown_ && r.Contains(hoverX_,hoverY_));
            b.Say(hudtext::Tr(kCams[c]),(r.x0+r.x1)*0.5f,r.y0+6,17,skin::TextOn(at),ar::Align::centre,at,r.W()-8);
        }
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
            if(!geo::kHole.Contains(feet[0],feet[1]))continue;
            detail::Ring(&b.quads,feet[0],feet[1],together>2 ? 44.f : 56.f,16,5,c==at ? kRing : kRingOther);
        }
    }
    void DrawDetails(ar::Layer& b,const rm::Unit& u) const noexcept {
        const skin::Rect& d=geo::kDetails;
        skin::PanelSolid(&b.quads,d);
        const float x=d.x0+24,w=d.W()-48;
        if(!OnSoldier()){
            b.Say(hudtext::Tr(Tx::armorySqPick),x,d.y0+24,22,skin::kTextDim,ar::Align::left,false,w);
        }else{
            wchar_t who[ar::kTextMost]{};
            roomdialog::SoldierLine(u,pos_.item,who,ar::kTextMost);
            b.Say(who,x,d.y0+16,26,skin::kText,ar::Align::left,true,w);
            // Quick [设为队长] & [全队同色] buttons
            const bool canPromote=(pos_.item%4)!=0;
            skin::Pill(&b.quads,geo::kBtnPromote,canPromote ? uiskin::State::normal : uiskin::State::disable,false,canPromote && hoverKnown_ && geo::kBtnPromote.Contains(hoverX_,hoverY_));
            b.Say(L"\x2605 \x8BBE\x4E3A\x961F\x957F",(geo::kBtnPromote.x0+geo::kBtnPromote.x1)*0.5f,
                  geo::kBtnPromote.y0+7,18,canPromote ? skin::kText : skin::kTextDim,ar::Align::centre,true);
            const bool canSync=u.squad.count>1;
            skin::Pill(&b.quads,geo::kBtnSyncColor,canSync ? uiskin::State::normal : uiskin::State::disable,false,canSync && hoverKnown_ && geo::kBtnSyncColor.Contains(hoverX_,hoverY_));
            b.Say(L"\x5168\x961F\x5E94\x7528\x6B64\x914D\x8272",(geo::kBtnSyncColor.x0+geo::kBtnSyncColor.x1)*0.5f,
                  geo::kBtnSyncColor.y0+7,18,canSync ? skin::kText : skin::kTextDim,ar::Align::centre,true);

            if(paletteField_>0){
                // Visual 42-color Swatch Grid Picker
                b.quads.Box(geo::kPaletteBox,0xF212151Cu);
                detail::Frame(&b.quads,geo::kPaletteBox,skin::kCursor,2.f);
                b.Say(paletteField_==1 ? L"\x9009\x62E9\x4E3B\x8272 (Esc \x5173\x95ED)"
                                       : L"\x9009\x62E9\x526F\x8272 (Esc \x5173\x95ED)",
                      geo::kPaletteBox.x0+14,geo::kPaletteBox.y0+10,20,skin::kCursor,ar::Align::left,true,600);
                const rm::Menu* m=page_->MenuOf();
                const int total=m ? m->palette.count+1 : 1;
                const std::int32_t curCol=paletteField_==1 ? u.squad.look[pos_.item].primary : u.squad.look[pos_.item].secondary;
                for(int idx=0;idx<total && idx<42;++idx){
                    const skin::Rect tr=geo::PaletteTile(idx);
                    const std::int32_t col=idx==0 ? kStockColour : m->palette.rgb[idx-1];
                    if(idx==0){
                        skin::Cell(&b.quads,tr);
                        b.Say(L"\x539F\x7248",(tr.x0+tr.x1)*0.5f,tr.y0+10,16,skin::kText,ar::Align::centre,true);
                    }else{
                        b.quads.Box(tr,rm::Rgba(col));
                    }
                    if(col==curCol)detail::Frame(&b.quads,tr,0xFFFFFFFFu,3.f);
                }
            }else{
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
                        b.Say(l.label,(r.x0+r.x1)*0.5f,r.y0+11,20,col,ar::Align::centre,at,r.W()-24);
                    }else{
                        b.Say(l.label,r.x0+16,r.y0+11,20,skin::kTextDim,ar::Align::left,false,190);
                        wchar_t value[ar::kTextMost]{};
                        detail::Put(value,L"\x25C0  %ls  \x25B6",l.value);
                        if(f.field==1 || f.field==2){
                            const skin::Rect sw{r.x0+228,r.y0+9,r.x0+268,r.y0+37};
                            b.quads.Box(sw,l.chip ? l.chip : 0xFF333844u);
                            detail::Frame(&b.quads,sw,skin::kTextDim,1.f);
                        }
                        b.Say(value,r.x1-16,r.y0+11,20,col,ar::Align::right,at,r.W()-300);
                    }
                    if(at)skin::Cursor(&b.quads,r);
                }
            }
        }
        const Env& e=*page_->EnvOf();
        if(e.online){
            wchar_t rule[ar::kTextMost]{};
            bool refused=false;
            RuleText(e,page_->RuleOfRow(pos_.row),rule,ar::kTextMost,&refused);
            b.Say(rule,x,d.y1-106,20,refused ? kRuleOffColour : skin::kText,ar::Align::left,true,w);
            b.Say(hudtext::Tr(e.host ? Tx::spHostRules : Tx::spGuestRules),x,d.y1-78,16,skin::kTextDim,ar::Align::left,
                  false,w);
        }
        b.Say(hudtext::Tr(Tx::armorySqNote),x,d.y1-44,18,skin::kTextDim,ar::Align::left,false,w);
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
