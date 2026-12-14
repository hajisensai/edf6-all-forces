// 整备的「载具 / 机甲」抽屉（src/hardpoint_view_logic.h，设计稿 Vehicle.dc.html）：从出击准备的载具卡打开，分组列表
// （机甲提到最前、不再在「我召唤的」里）、LB RB 跳分组、进挂点改值、＋添加挂架 / 移除、载重条，3D 面板的洞与挂点图的说明
// （机甲按位置示意、战机列在右边、坦克不画在模型上），关抽屉时一次写入（拒绝时留着改动并说原因），联机房间的禁用标记，
// 以及随机按键下光标总在有效位置、画面装得下。
#include "../src/hardpoint_view_logic.h"
#include "../src/room_dialog_logic.h"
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
namespace hv=crew::supportpages::hardpointview;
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
    sp::VehicleEdit page;
    hv::VehicleCards cards;
    hv::HardpointView view;
    FakeClasses classes;
    nav::Hub hub;
    nav::HubState h;
    ar::Presets ps;
    ar::Words w;
    nav::HubWords hw;
    ar::Input in;
    explicit Rig(bool previewOn=true,bool online=false,const rm::UnitSpec* specs=rm::kDefaultUnits,int count=rm::kDefaultUnitCount) {
        loaded=rm::Menu{};
        rm::Load(loaded,specs,count,&NoIni,nullptr);
        sp::Bind(model,&loaded);
        model.env=sp::Env{};
        model.env.previewOn=previewOn;model.env.online=online;
        model.saver=&FakeSaver;
        saves=savedItems=0;refuse=false;
        page.Bind(&model);
        view.Attach(&page,true);
        cards.Attach(&page);hub.cards[nav::kVehicles]=&cards;
        hub.views[nav::kVehicles]=&view;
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
        h.section=nav::kVehicleCards;h.index[nav::kVehicleCards]=card;
        Tap(ar::kConfirm);
    }
    const rm::Unit& Unit() const { return *page.UnitOfRow(view.At().row); }
    ar::View& Built() {
        static ar::View v;
        nav::Build(h,hub,ps,w,hw,nullptr,&v);
        return v;
    }
    int RowWhere(bool (*want)(const rm::Unit&)) const {
        for(int r=0;r<page.Rows();++r)if(want(*page.UnitOfRow(r)))return r;
        return -1;
    }
};

bool Said(const ar::View& v,const wchar_t* part) {
    for(int l=0;l<2;++l)
        for(int i=0;i<v.layer[l].nt;++i)
            if(std::wcsstr(v.layer[l].texts[i].s,part))return true;
    for(int i=0;i<v.chrome.keys;++i)if(std::wcsstr(v.chrome.key[i].label,part))return true;   // the bottom bar
    return false;
}
bool Jet(const rm::Unit& u) { return !rm::IsCrewUnit(u) && !rm::IsMech(u) && !rm::IsTank(u); }
bool Mech(const rm::Unit& u) { return rm::IsMech(u); }
bool Tank(const rm::Unit& u) { return !rm::IsCrewUnit(u) && rm::IsTank(u); }

void Opening() {
    Rig r;
    Check(r.page.Rows()>0,"the default units have vehicles");
    r.OpenDrawer();
    Check(r.h.drawer==nav::kVehicles,"a vehicle card opens the vehicle drawer");
    Check(r.view.At().row==0 && r.view.Region()==0,"on the card's vehicle, in the list");
    ar::View& v=r.Built();
    Check(v.open && Said(v,L"\x673A\x7532\x4E0E\x81EA\x5B9A\x4E49\x8F7D\x5177"),"the assembly vehicle sub-bar");
    r.h.drawer=-1;
    r.OpenDrawer(2);
    Check(r.view.At().row==2,"another card: its vehicle");
}

void Groups() {
    Rig r;
    const auto& l=r.view.List();
    const int n=static_cast<int>(l.size());
    Check(n>0 && l[0].row<0 && l[0].group==hv::kGroupMech,"the mech's group first");
    Check(l[1].row>=0 && rm::IsMech(*r.page.UnitOfRow(l[1].row)),"the mech in it");
    Check(std::wcsncmp(r.page.UnitOfRow(l[1].row)->key,L"OWN_",4)==0,"the mech is the own summon's, promoted");
    int last=-1,headers=0,rows=0;
    for(int i=0;i<n;++i){
        if(l[i].row<0){Check(l[i].group>last,"the groups in order, each once");last=l[i].group;++headers;continue;}
        ++rows;
        Check(hv::GroupOf(*r.page.UnitOfRow(l[i].row))==last,"each unit under its group");
        if(last==hv::kGroupOwn)Check(!rm::IsMech(*r.page.UnitOfRow(l[i].row)),"no mech under 我召唤的");
    }
    Check(rows==r.page.Rows(),"every vehicle listed once");
    Check(headers>=3,"mech, own, jets and more");
    // LB RB jump between groups
    r.OpenDrawer(l[1].row);
    Check(r.view.At().row==l[1].row,"on the mech");
    r.Tap(ar::kTabNext);
    int nextHeader=1;
    while(nextHeader<n && l[nextHeader].row>=0)++nextHeader;
    Check(nextHeader+1<n && l[nextHeader].group==hv::kGroupJets && r.view.At().row==l[nextHeader+1].row,
          "RB skips the empty own group and selects the first jet");
    r.Tap(ar::kTabPrev);
    Check(r.view.At().row==l[1].row,"LB: back to the mech");
    // down walks the list's order (kGroupMech promotes OWN_MECH, OWN_GROUND, OWN_CRAWLER together)
    r.Tap(ar::kDown);
    int nextLine=2;
    while(nextLine<n && l[nextLine].row<0)++nextLine;
    Check(nextLine<n && r.view.At().row==l[nextLine].row,"down: the next line's vehicle, headers skipped");
}

void LargeCatalog() {
    std::vector<rm::UnitSpec> specs(90,{L"TEST_CREW",L"Crew",0,true});
    specs.push_back({L"OWN_MECH",L"Mech",0,false});
    Rig r(true,false,specs.data(),static_cast<int>(specs.size()));
    Check(r.cards.Count(0)==91,"all 91 cards survive menu and editor binding");
    const auto& lines=r.view.List();
    Check(lines.size()==93 && lines[1].row==90 && lines.back().row==89,"late mech is promoted and the final crew is listed");
    r.OpenDrawer(90);
    Check(rm::IsMech(r.Unit()),"the card past row 56 opens the mech");
    r.in.pointer=true;r.in.x=100;r.in.y=240;r.in.wheel=-2;
    r.Frame();
    r.in.wheel=0;r.Frame();
    Check(r.view.Top()==2 && r.view.At().row==90,"scrolling the list persists without changing the model");
    r.in.pointer=false;
    r.Tap(ar::kTabNext);
    Check(r.view.At().row==0,"the next group starts on the first crew");
    r.view.Open(88,0);
    r.Tap(ar::kDown);
    Check(r.view.At().row==89 && r.view.Top()+hv::geo::kLinesShown==93,"the final crew scrolls into view");
    r.Built();
    const auto penultimate=hv::geo::Line(hv::geo::kLinesShown-2);
    r.in.pointer=true;
    r.in.x=(penultimate.x0+penultimate.x1)*0.5f;
    r.in.y=(penultimate.y0+penultimate.y1)*0.5f;
    r.Frame();
    Check(r.view.At().row==89,"hovering over a late row leaves the selected model in place");
    r.Click(penultimate);
    Check(r.view.At().row==88,"a mouse click selects a row past the former limit");
}

void EditPylons() {
    Rig r;
    const int jet=r.RowWhere(&Jet);
    Check(jet>=0,"a jet");
    r.OpenDrawer(jet);
    r.view.Open(jet,0);
    Check(r.view.At().row==jet,"on the jet");
    // into its items: down to ＋添加挂架
    r.Tap(ar::kRight);
    Check(r.view.Region()==1,"right: its hardpoints");
    const int items=r.page.Items(r.view.At());
    int add=-1;
    for(int i=0;i<items;++i)if(sp::VehicleEdit::ItemOf(r.Unit(),i).kind==sp::It::addPylon)add=i;
    Check(add>=0,"＋添加挂架 listed");
    for(int i=0;i<add;++i)r.Tap(ar::kDown);
    Check(r.view.At().item==add,"on ＋添加挂架");
    const int before=r.Unit().vehicle.count;
    r.Tap(ar::kConfirm);
    Check(r.Unit().vehicle.count==before+1,"A adds a pylon");
    Check(rm::UnitChanged(r.Unit()),"the jet changed");
    ar::View& v=r.Built();
    Check(Said(v,hudtext::Tr(Tx::armoryUnitChanged)),"已改 shown");
    wchar_t load[ar::kTextMost];
    sp::detail::Put(load,hudtext::Tr(Tx::armoryHpLoad),rm::UnitMassKg(r.Unit()),rm::UnitBudgetKg(r.Unit()));
    Check(rm::UnitBudgetKg(r.Unit())<=0 || Said(v,load),"the payload bar says mass / budget");
    // the new pylon: its fields, change the store, 移除
    int pylon=-1;
    for(int i=0;i<r.page.Items(r.view.At());++i){
        const sp::ItemRef it=sp::VehicleEdit::ItemOf(r.Unit(),i);
        if(it.kind==sp::It::pylon && it.row==r.Unit().vehicle.count)pylon=i;
    }
    Check(pylon>=0,"the new pylon listed");
    r.view.Open(jet,0);
    r.Tap(ar::kRight);
    for(int i=0;i<pylon;++i)r.Tap(ar::kDown);
    r.Tap(ar::kConfirm);
    Check(r.view.Region()==2 && r.view.At().field==0,"A on a pylon: its fields");
    const auto store=r.Unit().vehicle.store[r.Unit().vehicle.count-1];
    r.Tap(ar::kRight);
    Check(r.Unit().vehicle.store[r.Unit().vehicle.count-1]!=store,"right changes its store");
    const int fields=r.page.Fields(r.view.At());
    for(int i=0;i<fields;++i)r.Tap(ar::kDown);
    const int had=r.Unit().vehicle.count;
    r.Tap(ar::kConfirm);
    Check(r.Unit().vehicle.count==had-1,"移除 removes it");
    Check(r.view.Region()>=1 && r.view.At().item<r.page.Items(r.view.At()),"the cursor kept on an item");
    // B: fields → items → list → closed, the batch written once
    for(int i=0;i<3 && r.h.drawer==nav::kVehicles;++i)r.Tap(ar::kCancel);
    Check(r.h.drawer<0,"B walks back and closes the drawer");
    Check(saves==1 && savedItems>0 && !r.page.Pending(),"closing writes the edits once");
}

void RefusedSave() {
    Rig r;
    const int jet=r.RowWhere(&Jet);
    r.OpenDrawer(jet);
    r.view.Open(jet,0);
    r.Tap(ar::kRight);
    for(int i=0;i<r.page.Items(r.view.At());++i)
        if(sp::VehicleEdit::ItemOf(r.Unit(),i).kind==sp::It::addPylon){
            while(r.view.At().item<i)r.Tap(ar::kDown);
            break;
        }
    r.Tap(ar::kConfirm);
    Check(r.page.Pending(),"an edit pending");
    refuse=true;
    r.Tap(ar::kCancel);
    r.Tap(ar::kCancel);
    Check(r.h.drawer==nav::kVehicles && r.page.Pending(),"refused: the drawer stays, the edits kept");
    ar::View& v=r.Built();
    Check(Said(v,L"disk full"),"the note says why");
    refuse=false;
    r.Tap(ar::kCancel);
    Check(r.h.drawer<0 && !r.page.Pending(),"then it closes and writes");
}

// The ground vehicle and the crawler: own summons (not promoted like the mech), eight items once explicit, no callout boxes,
// no payload bar.
void GroundBodies() {
    for(const wchar_t* key:{L"OWN_GROUND",L"OWN_CRAWLER"}) {
        Rig r;
        int row=-1;
        for(int i=0;i<r.page.Rows();++i)if(r.page.UnitOfRow(i)->key && !std::wcscmp(r.page.UnitOfRow(i)->key,key))row=i;
        Check(row>=0,"the body is listed");
        if(row<0)continue;
        Check(hv::GroupOf(*r.page.UnitOfRow(row))==hv::kGroupMech && rm::IsGround(*r.page.UnitOfRow(row)),
              "custom parts ground/crawler promoted alongside mech");
        r.OpenDrawer(row);
        if(!r.Unit().vehicle.On()){
            r.Tap(ar::kRight);
            r.Tap(ar::kConfirm);
        }
        Check(r.Unit().vehicle.On() && sp::VehicleEdit::ItemOf(r.Unit(),0).kind==sp::It::mech,"its slots made explicit");
        const auto previousLang=hudtext::InUse();
        hudtext::Use(hudtext::Lang::zhCN);
        const wchar_t* equipment=crew::roomdialog::PartsEquipmentName(r.Unit().body);
        Check(equipment && std::wcscmp(equipment,r.Unit().body==crew::VehicleBody::ground ?
              L"自定义·地面载具" : L"自定义·深渊爬行战车")==0,"equipment is named by the loadout category");
        hudtext::Use(previousLang);
        sp::CalloutSpot s[sp::kCalloutSpotsMost];
        Check(sp::CalloutSpots(model.env,r.Unit(),r.view.Hole(nullptr),s,hv::geo::kHole)==0,"no callouts on the model");
        ar::View& v=r.Built();
        Check(Said(v,crew::roomdialog::PartsRowName(r.Unit().body,rm::kPartsRowHull)),"the drawer lists the hull row");
    }
}

void Captions() {
    {
        Rig r(false);
        r.OpenDrawer();
        Check(!r.view.Hole(nullptr),"preview off: no hole");
        Check(Said(r.Built(),hudtext::Tr(Tx::spPreviewOff)),"preview off: said");
    }
    Rig r;
    r.OpenDrawer(r.RowWhere(&Mech));
    Check(rm::IsMech(r.Unit()),"on the mech");
    if(!r.Unit().vehicle.On()){
        r.Tap(ar::kRight);
        Check(sp::VehicleEdit::ItemOf(r.Unit(),0).kind==sp::It::stock,"a stock mech: its stock line first");
        r.Tap(ar::kConfirm);
        Check(r.Unit().vehicle.On() && sp::VehicleEdit::ItemOf(r.Unit(),0).kind==sp::It::mech,"A: its slots made explicit");
    }
    const bool shown=r.view.Hole(nullptr);
    sp::CalloutSpot s[sp::kCalloutSpotsMost];
    const int spots=sp::CalloutSpots(model.env,r.Unit(),shown,s,hv::geo::kHole);
    bool anchored=spots>0;
    for(int k=0;k<spots;++k){
        anchored=anchored && s[k].anchored;
        Check(s[k].box.x0>=hv::geo::kHole.x0 && s[k].box.x1<=hv::geo::kHole.x1 && s[k].box.y0>=hv::geo::kHole.y0 &&
              s[k].box.y1<=hv::geo::kHole.y1,"a callout inside the drawer's 3D panel");
    }
    ar::View& v=r.Built();
    if(!shown)Check(Said(v,hudtext::Tr(Tx::armoryHpNoModel)) || Said(v,hudtext::Tr(Tx::spNotGenerated)),"no model: said");
    else if(spots>0)Check(Said(v,hudtext::Tr(anchored ? Tx::armoryHpOnModel : Tx::armoryHpSchematic)),
                          "the mech's map: on the model or by place, said which");
    Check(spots>0,"the mech's slots have callouts");
    // a click on a callout picks its item
    if(spots>0){
        r.Click(s[spots-1].box);
        Check(r.view.Region()==1 && r.view.At().item==s[spots-1].item,"a click on a callout picks its slot");
    }
    // the mech has no payload bar; a tank's pylons are said to be off the model
    const int tank=r.RowWhere(&Tank);
    if(tank>=0){
        r.view.Open(tank,0);
        Check(sp::CalloutSpots(model.env,r.Unit(),true,s,hv::geo::kHole)==0,"a tank: no callouts");
    }
}

void OnlineRule() {
    Rig r(true,true);
    model.env.rulesKnown=true;
    model.env.rule[r.page.UnitIndex(0)]=sp::HostRule{true,false,120,3000};
    r.OpenDrawer();
    Check(Said(r.Built(),hudtext::Tr(Tx::armoryUnitDisabled)),"online: the host's refusal shown");
}

void Fuzz() {
    Rig r;
    r.OpenDrawer();
    std::mt19937 rng(7);
    const int keys[]={ar::kUp,ar::kDown,ar::kLeft,ar::kRight,ar::kConfirm,ar::kCancel,ar::kTabNext,ar::kTabPrev,
                      ar::kSubNext,ar::kSubPrev,ar::kMouseLeft,ar::kKeyW,ar::kKeyS};
    for(int i=0;i<3000;++i){
        if(r.h.drawer<0){r.OpenDrawer(static_cast<int>(rng()%static_cast<unsigned>(r.page.Rows())));continue;}
        const int k=keys[rng()%std::size(keys)];
        r.in.pointer=(rng()%3)==0;
        r.in.x=static_cast<float>(rng()%1920);r.in.y=static_cast<float>(rng()%1080);
        r.in.wheel=(rng()%9)==0 ? static_cast<int>(rng()%3)-1 : 0;
        r.Tap(k);
        r.in.wheel=0;
        if(r.h.drawer!=nav::kVehicles)continue;
        const ar::Pos p=r.view.At();
        Check(p.row>=0 && p.row<r.page.Rows(),"the cursor on a vehicle");
        Check(p.item>=0 && p.item<r.page.Items(p),"the cursor on an item");
        Check(r.view.Region()<2 || (p.field>=0 && p.field<r.page.Fields(p)),"in the fields only on a field");
        const rm::Unit& u=r.Unit();
        Check(!u.vehicle.On() || u.vehicle.count<=crew::kPylonsMost,"never past the pylons");
        ar::View& v=r.Built();
        Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.n<skin::Quads::kMost,"the layer holds it");
    }
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the tests assert the source (zh-CN) texts; the game default is en
    Opening();
    Groups();
    LargeCatalog();
    EditPylons();
    RefusedSave();
    Captions();
    GroundBodies();
    OnlineRule();
    Fuzz();
    std::printf("hardpoint_view_logic_test: %d checks ok\n",checks);
    return 0;
}
