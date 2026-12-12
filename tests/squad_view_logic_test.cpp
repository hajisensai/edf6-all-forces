// 整备的「小队编队」抽屉（src/squad_view_logic.h，设计稿 Squad.dc.html）：从出击准备的小队卡打开，卡片间移动、进字段改值、
// 复制 / 移除 / ＋添加 / 恢复默认，A / D 换小队、LB RB 换小队呼叫，3D 面板的洞与说明（并排同屏或只显示所选士兵），
// 关抽屉时一次写入（拒绝时留着改动并说原因），联机房间的禁用标记，以及随机按键下光标总在有效位置、画面装得下。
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
    sv::SquadCards cards;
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
        cards.Attach(&page);hub.cards[nav::kSquads]=&cards;
        hub.views[nav::kSquads]=&view;
        hub.classes=&classes;hub.preview=true;
        ps.count=1;ps.current=0;
        for(int k=0;k<nav::kHintCount;++k)hw.hint[k]=L"hint";
        nav::Open(h,ar::Input{},hub);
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
    void OpenDrawer(int card=0) {
        h.section=nav::kSquadCards;h.index[nav::kSquadCards]=card;
        Tap(ar::kConfirm);
    }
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
// A unit row whose squad has soldiers set (count > 0), else -1.
int RowWithSoldiers(const sp::SquadEdit& page) {
    for(int r=0;r<page.Rows();++r)if(model.menu.unit[page.UnitIndex(r)].squad.count>0)return r;
    return -1;
}

void Opening() {
    Rig r;
    Check(r.page.Rows()>0,"the default units have squads");
    r.OpenDrawer();
    Check(r.h.drawer==nav::kSquads,"a squad card opens the squad drawer");
    Check(r.view.At().row==0 && r.view.At().item==0 && r.view.Region()==0,"on the card's unit, its first card");
    ar::View& v=r.Built();
    Check(v.open && Said(v,L"\x652F\x63F4\x5C0F\x961F\x7F16\x6210"),"the assembly squad sub-bar");
    Check(Said(v,hudtext::Tr(Tx::armorySqNote)),"the note: shown at once, saved when the drawer closes");
    wchar_t tab[ar::kTextMost];
    sp::detail::Put(tab,hudtext::Tr(Tx::spSquadTab),1);
    Check(Said(v,tab),"the first squad panel");
    r.h.drawer=-1;
    r.OpenDrawer(r.page.Rows()>1 ? 1 : 0);
    Check(r.view.At().row==(r.page.Rows()>1 ? 1 : 0),"another card: its unit");
}

void AddEditRemove() {
    Rig r;
    r.OpenDrawer();
    const int start=r.Unit().squad.count;
    // to ＋添加 and add one
    for(int i=0;i<16;++i)r.Tap(ar::kRight);
    const int s=start>0 ? start : 1;
    Check(r.view.At().item==s,"right runs to ＋添加 (never accidentally jumping to 恢复默认)");
    // back onto ＋添加
    r.view.Open(0,0);
    for(int i=0;i<s;++i)r.Tap(ar::kRight);
    Check(r.view.At().item==s,"＋添加 after the soldiers");
    r.Tap(ar::kConfirm);
    Check(r.Unit().squad.count==start+1,"＋添加 adds a soldier");
    const int count=r.Unit().squad.count;
    Check(count>0,"soldiers now");
    // the 3D: a soldier has a model
    r.view.Open(0,0);
    skin::Rect hole{};
    Check(r.view.Hole(&hole) && hole.x0==sv::geo::kHole.x0,"a soldier: the 3D shows through the panel");
    Check(r.view.View().area.x0==sv::geo::kHole.x0 && r.view.View().AreaRect().w==sv::geo::kHole.W(),"the drawer's viewport is its hole");
    // into his fields, change his kind
    r.Tap(ar::kConfirm);
    Check(r.view.Region()==1 && r.view.At().field==0,"A on a soldier: his fields");
    const auto kind=r.Unit().squad.kind[0];
    r.Tap(ar::kRight);
    Check(r.Unit().squad.kind[0]!=kind,"right changes his kind");
    Check(rm::UnitChanged(r.Unit()),"the unit changed");
    ar::View& v=r.Built();
    Check(Said(v,hudtext::Tr(Tx::armoryUnitChanged)),"已改 in the top bar");
    // B: back to the cards, the drawer stays
    r.Tap(ar::kCancel);
    Check(r.h.drawer==nav::kSquads && r.view.Region()==0,"B in the fields: back to the cards");
    // 复制 then 移除: the last two fields
    r.Tap(ar::kConfirm);
    const int fields=r.page.Fields(r.view.At());
    for(int i=0;i<fields;++i)r.Tap(ar::kDown);
    Check(r.view.At().field==fields-1,"down to 移除");
    const int before=r.Unit().squad.count;
    r.Tap(ar::kUp);
    r.Tap(ar::kConfirm);
    Check(before<r.Unit().seats && r.Unit().squad.count==before+1,"复制 copies him");
    const int now=r.Unit().squad.count;
    for(int i=0;i<fields;++i)r.Tap(ar::kDown);
    r.Tap(ar::kConfirm);
    Check(r.Unit().squad.count==now-1,"移除 removes him");
    Check(r.view.At().item>=0 && r.view.At().item<=r.Unit().squad.count+1,"the cursor kept on a card");
    // closing writes the batch
    r.Tap(ar::kCancel);
    if(r.view.Region()==0 && r.h.drawer==nav::kSquads)r.Tap(ar::kCancel);
    Check(r.h.drawer<0,"B closes the drawer");
    Check(saves==1 && savedItems>0 && !r.page.Pending(),"closing writes the squad's edits once");
}

void RefusedSave() {
    Rig r;
    r.OpenDrawer();
    const int s=r.Unit().squad.count>0 ? r.Unit().squad.count : 1;
    for(int i=0;i<s;++i)r.Tap(ar::kRight);
    r.Tap(ar::kConfirm);   // ＋添加
    Check(r.page.Pending(),"an edit pending");
    refuse=true;
    r.Tap(ar::kCancel);
    Check(r.h.drawer==nav::kSquads && r.page.Pending(),"refused: the drawer stays, the edits kept");
    ar::View& v=r.Built();
    Check(Said(v,L"disk full"),"the note says why");
    refuse=false;
    r.Tap(ar::kCancel);
    Check(r.h.drawer<0 && !r.page.Pending(),"then it closes and writes");
}

void SquadsAndUnits() {
    Rig r;
    int most=0;
    for(int row=1;row<r.page.Rows();++row)
        if(model.menu.unit[r.page.UnitIndex(row)].seats>model.menu.unit[r.page.UnitIndex(most)].seats)most=row;
    r.OpenDrawer(most);
    Check(r.Unit().seats>4,"a default squad has more than four seats");
    // fill the unit to twelve: three squad panels
    for(int i=0;i<16;++i){
        const int s=r.Unit().squad.count>0 ? r.Unit().squad.count : 1;
        if(r.Unit().squad.count>=r.Unit().seats)break;
        r.view.Open(most,0);
        for(int k=0;k<s;++k)r.Tap(ar::kRight);
        r.Tap(ar::kConfirm);
    }
    const int seats=r.Unit().seats;
    Check(r.Unit().squad.count==seats,"filled to its seats");
    r.view.Open(most,0);
    {
        r.Tap(ar::kAltNext);
        Check(r.view.At().item==4,"D: the second squad's leader");
        Check(r.view.PreviewAt().item==4,"the 3D on the second squad");
        r.Tap(ar::kAltPrev);
        Check(r.view.At().item==0,"A: back to the first");
        const int together=r.view.Together();
        Check(together==(seats>=4 ? 4 : seats),"the squad side by side (four at most)");
        ar::View& v=r.Built();
        wchar_t cap[ar::kTextMost];
        sp::detail::Put(cap,hudtext::Tr(Tx::armorySqTogether),1,together);
        Check(Said(v,cap),"the caption says how many stand side by side");
        // a click on the third soldier's column in the 3D picks him
        const crew::roompreview::ViewRect c=crew::roompreview::SquadRectOf(sv::geo::HoleRect(),together,2);
        r.Click(skin::Rect{c.x,c.y+c.h/2,c.x+c.w,c.y+c.h/2+2});
        Check(r.view.At().item==2,"a click on his column picks him");
    }
    // full: no ＋添加 card, right stays safely on last soldier; clicking 恢复默认 button resets the unit
    r.view.Open(most,0);
    for(int i=0;i<seats+4;++i)r.Tap(ar::kRight);
    Check(r.view.At().item==seats-1,"full: right stops safely on last soldier (never jumping to 恢复默认)");
    r.Click(sv::geo::kReset);
    Check(!rm::UnitChanged(r.Unit()),"clicking 恢复默认 resets the unit");
    // another squad call
    Check(r.page.Rows()>1,"more than one squad call");
    r.Tap(ar::kTabNext);
    Check(r.view.At().row==(most+1)%r.page.Rows() && r.view.At().item==0 && r.view.Region()==0,"RB: the next squad call");
    r.Tap(ar::kTabPrev);
    Check(r.view.At().row==most,"LB: back");
}

void OnlySelectedAndOff() {
    {
        Rig r(false);
        r.OpenDrawer();
        Check(!r.view.Hole(nullptr),"preview off: no hole");
        ar::View& v=r.Built();
        Check(Said(v,hudtext::Tr(Tx::spPreviewOff)),"preview off: said");
    }
    Rig r;
    const int with=RowWithSoldiers(r.page);
    if(with<0){
        // no default squad with soldiers: the own load says so
        r.OpenDrawer();
        ar::View& v=r.Built();
        Check(!r.view.Hole(nullptr) && Said(v,hudtext::Tr(Tx::armorySqNoSoldier)),"no soldiers: no model, said");
    }
    // one soldier: the selected soldier alone, said honestly
    Rig one;
    one.OpenDrawer();
    if(one.Unit().squad.count==0){
        one.Tap(ar::kConfirm);   // the own load: one more, a copy
    }
    while(one.Unit().squad.count>1){
        one.view.Open(0,0);
        one.Tap(ar::kConfirm);
        const int fields=one.page.Fields(one.view.At());
        for(int i=0;i<fields;++i)one.Tap(ar::kDown);
        one.Tap(ar::kConfirm);
        one.Tap(ar::kCancel);
    }
    one.view.Open(0,0);
    Check(one.Unit().squad.count==1 && one.view.Together()==1,"one soldier: shown alone");
    ar::View& v=one.Built();
    Check(Said(v,hudtext::Tr(Tx::spOnlySelected)),"the caption: the selected soldier only");
}

void OnlineRule() {
    Rig r(true,true);
    model.env.rulesKnown=true;
    model.env.rule[r.page.UnitIndex(0)]=sp::HostRule{true,false,120,3000};
    r.OpenDrawer();
    ar::View& v=r.Built();
    Check(Said(v,hudtext::Tr(Tx::armoryUnitDisabled)),"online: the host's refusal shown in the top bar");
}

void Fuzz() {
    Rig r;
    r.OpenDrawer();
    std::mt19937 rng(11);
    const int keys[]={ar::kUp,ar::kDown,ar::kLeft,ar::kRight,ar::kConfirm,ar::kCancel,ar::kTabNext,ar::kTabPrev,
                      ar::kSubNext,ar::kSubPrev,ar::kAltPrev,ar::kAltNext,ar::kMouseLeft};
    for(int i=0;i<3000;++i){
        if(r.h.drawer<0){r.OpenDrawer(static_cast<int>(rng()%static_cast<unsigned>(r.page.Rows())));continue;}
        const int k=keys[rng()%std::size(keys)];
        r.in.pointer=(rng()%3)==0;
        r.in.x=static_cast<float>(rng()%1920);r.in.y=static_cast<float>(rng()%1080);
        r.in.wheel=(rng()%9)==0 ? static_cast<int>(rng()%3)-1 : 0;
        r.Tap(k);
        r.in.wheel=0;
        if(r.h.drawer!=nav::kSquads)continue;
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
    Opening();
    AddEditRemove();
    RefusedSave();
    SquadsAndUnits();
    OnlySelectedAndOff();
    OnlineRule();
    Fuzz();
    std::printf("squad_view_logic_test: %d checks ok\n",checks);
    return 0;
}
