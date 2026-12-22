// 整备 › 小队（src/squad_view_logic.h）：列表里移动、进所选士兵改值、复制 / 移除 / 添加 / 恢复默认、设为队长、换呼叫，
// 3D 的洞与点人选人，离开时一次写入（拒绝时留着改动并说原因），联机房间的禁用标记，控件互不重叠，以及随机按键下光标总在
// 有效位置、画面装得下。
#include "../src/squad_view_logic.h"
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <cwchar>
#include <random>
#include "../src/i18n_lang.h"

namespace {
namespace ar=crew::armory;
namespace nav=crew::armory::nav;
namespace rm=crew::roommenu;
namespace sp=crew::supportpages;
namespace sv=crew::supportpages::squadview;
namespace skin=crew::armory::skin;
namespace ui=crew::armory::ui;
using hudtext::Tx;

int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::printf("FAIL: %s\n",why);std::exit(1);}
}
std::size_t NoIni(void*,const wchar_t*,wchar_t* out,std::size_t) noexcept { out[0]=0; return 0; }

int saves=0,savedItems=0;
bool refuse=false;
bool FakeSaver(void*,const crew::roomui::SaveItem*,int n,wchar_t* why,std::size_t cap) noexcept {
    ++saves;savedItems+=n;
    if(refuse){ar::CopyText(why,cap,L"disk full");return false;}
    return true;
}

class FakeClasses final : public nav::Classes {
public:
    int Count() const noexcept override { return 4; }
    int Current() const noexcept override { return 0; }
    const wchar_t* Name(int) const noexcept override { return L"Class"; }
    bool Use(int) noexcept override { return true; }
};

sp::Model model;   // big: static
rm::Menu loaded;

struct Rig {
    sp::SquadEdit page;
    sv::SquadView view;
    FakeClasses classes;
    nav::Hub hub;
    nav::HubState h;
    ar::Presets ps;
    ar::Words w;
    nav::HubWords hw;
    ar::Input in;
    explicit Rig(bool previewOn=true,bool online=false) {
        loaded=rm::Menu{};
        rm::Load(loaded,rm::kDefaultUnits,rm::kDefaultUnitCount,&NoIni,nullptr);
        sp::Bind(model,&loaded);
        model.env=sp::Env{};
        model.env.previewOn=previewOn;model.env.online=online;
        model.saver=&FakeSaver;
        saves=savedItems=0;refuse=false;
        page.Bind(&model);
        view.Attach(&page,true);
        hub.views[nav::kSquads]=&view;
        hub.classes=&classes;hub.lobby=true;
        ps.count=1;ps.current=0;
        nav::Open(h,ar::Input{},hub,nav::kSquads);
    }
    nav::HubEffects Frame() { return nav::Step(h,hub,ps,w,hw,in); }
    nav::HubEffects Tap(int k) {
        in.held[k]=true;
        const nav::HubEffects e=Frame();
        in.held[k]=false;
        Frame();
        return e;
    }
    void Click(const skin::Rect& r) {
        in.pointer=true;in.x=(r.x0+r.x1)/2;in.y=(r.y0+r.y1)/2;
        Frame();
        Tap(ar::kMouseLeft);
        in.pointer=false;
    }
    void At(int row) { view.Open(row,0); }
    void To(int item) { At(view.At().row);for(int i=0;i<item;++i)Tap(ar::kDown); }
    int Soldiers() const { return Unit().squad.count; }
    const rm::Unit& Unit() const { return model.menu.unit[page.UnitIndex(view.At().row)]; }
    ar::View& Built() {
        static ar::View v;
        nav::Build(h,hub,ps,w,hw,nullptr,&v);
        return v;
    }
};

bool Said(const ar::View& v,const wchar_t* part) {
    for(int l=0;l<2;++l)
        for(int i=0;i<v.layer[l].nt;++i)
            if(std::wcsstr(v.layer[l].texts[i].s,part))return true;
    for(int i=0;i<v.chrome.keys;++i)if(std::wcsstr(v.chrome.key[i].label,part))return true;   // the bottom bar
    return false;
}
// A call with two soldiers set and seats left.
int Roomy(Rig& r) {
    for(int row=0;row<r.page.Rows();++row){
        if(r.page.UnitOfRow(row)->seats<4)continue;
        r.At(row);
        while(r.Soldiers()<2)r.Click(sv::geo::kAdd);
        r.At(row);
        return row;
    }
    return -1;
}

void AddEditRemove() {
    Rig r;
    Check(r.page.Rows()>1 && r.view.At().row==0 && r.view.Region()==0,"opens on the first call's list");
    const int row=Roomy(r);
    Check(row>=0,"a call with room for one more");
    r.At(row);
    const int start=r.Soldiers();
    r.To(start);
    r.Tap(ar::kConfirm);
    Check(r.Soldiers()==start+1,"after the last soldier: one more");
    r.At(row);
    skin::Rect hole{};
    Check(r.view.Hole(&hole) && hole.x0==sv::geo::kView.x0 && r.view.View().AreaRect().w==hole.W(),"the squad's 3D in its view");
    r.Tap(ar::kConfirm);
    Check(r.view.Region()==1 && r.view.At().field==0,"A on a soldier: his values");
    const auto kind=r.Unit().squad.kind[0];
    r.Tap(ar::kRight);
    Check(r.Unit().squad.kind[0]!=kind && rm::UnitChanged(r.Unit()),"right changes his kind");
    r.Tap(ar::kCancel);
    Check(r.h.screen.open && r.view.Region()==0,"B: back to the list");
    // the buttons: 复制, 移除, 设为队长, 全队同色
    r.Tap(ar::kConfirm);
    const int before=r.Soldiers();
    if(before<r.Unit().seats){
        r.Click(sv::geo::Act(2));
        Check(r.Soldiers()==before+1,"复制 copies him");
    }
    const int now=r.Soldiers();
    r.Click(sv::geo::Act(3));
    Check(r.Soldiers()==now-1,"移除 removes him");
    r.At(row);
    if(r.Soldiers()>1){
        r.Click(sv::geo::Soldier(1));
        Check(r.view.At().item==1 && r.view.Region()==1,"a click on a soldier picks him");
        const auto second=r.Unit().squad.kind[1],first=r.Unit().squad.kind[0];
        r.Click(sv::geo::Act(0));
        Check(r.view.At().item==0 && r.Unit().squad.kind[0]==second && r.Unit().squad.kind[1]==first,"设为队长 swaps him with the leader");
    }
    r.Click(sv::geo::kReset);
    Check(!rm::UnitChanged(r.Unit()),"恢复默认");
    // written once when the page is left
    r.To(r.Soldiers());
    r.Tap(ar::kConfirm);
    r.At(row);
    Check(r.Tap(ar::kCancel).fx.close && !r.h.screen.open,"B in the list: closed");
    Check(saves==1 && savedItems>0 && !r.page.Pending(),"leaving writes the edits once");
}

void RefusedSave() {
    Rig r;
    const int row=Roomy(r);
    r.At(row);
    r.To(r.Soldiers());
    r.Tap(ar::kConfirm);
    Check(r.page.Pending(),"an edit pending");
    r.At(row);
    refuse=true;
    r.Tap(ar::kCancel);
    Check(r.h.screen.open && r.page.Pending(),"refused: the page stays, the edits kept");
    Check(Said(r.Built(),L"disk full"),"the note says why");
    refuse=false;
    r.Tap(ar::kCancel);
    Check(!r.h.screen.open && !r.page.Pending(),"then it closes and writes");
}

void CallsAndView() {
    Rig r;
    int most=0;
    for(int row=1;row<r.page.Rows();++row)if(r.page.UnitOfRow(row)->seats>r.page.UnitOfRow(most)->seats)most=row;
    r.At(most);
    const int seats=r.Unit().seats;
    Check(seats>4,"a call with more than one squad");
    for(int i=0;i<16 && r.Soldiers()<seats;++i)r.Click(sv::geo::kAdd);
    Check(r.Soldiers()==seats,"filled to its seats");
    r.Click(sv::geo::kAdd);
    Check(r.Soldiers()==seats,"full: 添加 does nothing");
    r.At(most);
    const int together=r.view.Together();
    Check(together==4,"the squad side by side");
    const crew::roompreview::ViewRect c=crew::roompreview::SquadRectOf(r.view.View().AreaRect(),together,2);
    r.Click(skin::Rect{c.x,c.y+c.h/2,c.x+c.w,c.y+c.h/2+2});
    Check(r.view.At().item==2,"a click on a soldier of the picture picks him");
    r.in.pointer=true;r.in.x=c.x+c.w/2;r.in.y=c.y+c.h/2;r.in.held[ar::kMouseLeft]=true;
    r.Frame();
    r.in.x-=c.w*2;
    r.Frame();
    r.in.held[ar::kMouseLeft]=false;
    r.Frame();
    r.in.pointer=false;
    Check(r.view.At().item==2 && r.view.View().look.moved,"a drag turns the view and picks nobody");
    r.To(4);
    Check(r.view.PreviewAt().item==4,"the second squad's leader: the 3D on that squad");
    // up from the first soldier: which call; left / right, A / D and a click step it
    r.At(most);
    r.Tap(ar::kUp);
    Check(r.view.OnCall(),"up past the first soldier: the call");
    r.Tap(ar::kRight);
    Check(r.view.At().row==(most+1)%r.page.Rows(),"right: the next call");
    r.Tap(ar::kAltPrev);
    Check(r.view.At().row==most,"A: the one before");
    skin::Rect right=sv::geo::kCall;
    right.x0=right.x1-40.f;
    r.Click(right);
    Check(r.view.At().row==(most+1)%r.page.Rows(),"a click on its arrow");
    Rig off(false);
    Check(!off.view.Hole(nullptr) && Said(off.Built(),hudtext::Tr(Tx::spPreviewOff)),"preview off: no hole, said");
}

void Layout() {
    namespace g=sv::geo;
    Check(g::Soldier(11).y1<=g::kAdd.y0,"twelve soldiers over the buttons");
    Check(g::kAdd.x1<=g::kReset.x0,"the buttons apart");
    Check(g::Field(3).y1<=g::kPaletteY && g::Swatch(g::kSwatchesMost-1).y1<=g::Act(0).y0,"values, palette, buttons");
    Check(g::Act(1).y1<=g::Act(2).y0 && g::Act(3).y1<=ui::kY1+0.5f,"inside the page");
}

void OnlineRule() {
    Rig r(true,true);
    model.env.rulesKnown=true;
    model.env.rule[r.page.UnitIndex(0)]=sp::HostRule{true,false,120,3000};
    ar::View& v=r.Built();
    Check(Said(v,hudtext::Tr(Tx::spRuleOff)),"online: the host's refusal said");
}

void Fuzz() {
    Rig r;
    std::mt19937 rng(11);
    const int keys[]={ar::kUp,ar::kDown,ar::kLeft,ar::kRight,ar::kConfirm,ar::kCancel,ar::kDelete,
                      ar::kSubNext,ar::kSubPrev,ar::kAltPrev,ar::kAltNext,ar::kMouseLeft};
    for(int i=0;i<3000;++i){
        if(!r.h.screen.open){nav::Open(r.h,ar::Input{},r.hub,nav::kSquads);r.At(static_cast<int>(rng()%static_cast<unsigned>(r.page.Rows())));continue;}
        const int k=keys[rng()%std::size(keys)];
        r.in.pointer=(rng()%3)==0;
        r.in.x=static_cast<float>(rng()%1920);r.in.y=static_cast<float>(rng()%1080);
        r.in.wheel=(rng()%9)==0 ? static_cast<int>(rng()%3)-1 : 0;
        r.Tap(k);
        r.in.wheel=0;
        if(!r.h.screen.open)continue;
        const rm::Unit& u=r.Unit();
        const ar::Pos p=r.view.At();
        Check(p.row>=0 && p.row<r.page.Rows(),"the cursor on a unit");
        Check(p.item>=0 && p.item<=(u.squad.count>0 ? u.squad.count : 1)+1,"the cursor on a card");
        Check(u.squad.count<=u.seats,"never past the seats");
        Check(r.view.Region()==0 || (p.item<u.squad.count && p.field>=0 && p.field<r.page.Fields(p)),
              "in the fields only on a soldier's field");
        ar::View& v=r.Built();
        Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.n<skin::Quads::kMost,"the layer holds it");
    }
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the tests assert the source (zh-CN) texts; the game default is en
    AddEditRemove();
    RefusedSave();
    CallsAndView();
    Layout();
    OnlineRule();
    Fuzz();
    std::printf("squad_view_logic_test: %d checks ok\n",checks);
    return 0;
}
