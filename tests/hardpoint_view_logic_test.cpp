// 整备 › 载具（src/hardpoint_view_logic.h）：分组列表（自定义载具在最前）、A / D 跳分组、进挂点打开可换清单并装上、改挂载量、
// 添加 / 复制 / 移除挂架、载重条，图上的标注能点，清单里没有拥有的载具写明原因，离开时一次写入（拒绝时留着改动并说原因），
// 联机房间的禁用标记，以及随机按键下光标总在有效位置、画面装得下。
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
    sp::VehicleEdit page;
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
        hub.views[nav::kVehicles]=&view;
        hub.classes=&classes;hub.lobby=true;
        ps.count=1;ps.current=0;
        nav::Open(h,ar::Input{},hub,nav::kVehicles);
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
    // Item `kind` (the first) of the vehicle on show, under the cursor.
    bool Item(sp::It kind) {
        At(view.At().row);
        Tap(ar::kRight);
        for(int i=0;i<page.Items(view.At());++i)
            if(sp::VehicleEdit::ItemOf(Unit(),i).kind==kind){while(view.At().item<i)Tap(ar::kDown);return true;}
        return false;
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
    // A / D jump between groups
    r.At(l[1].row);
    r.Tap(ar::kAltNext);
    int nextHeader=1;
    while(nextHeader<n && l[nextHeader].row>=0)++nextHeader;
    Check(nextHeader+1<n && l[nextHeader].group==hv::kGroupJets && r.view.At().row==l[nextHeader+1].row,
          "D skips the empty own group and selects the first jet");
    r.Tap(ar::kAltPrev);
    Check(r.view.At().row==l[1].row,"A: back to the mech");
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
    Check(r.page.Rows()==91,"all 91 vehicles survive menu and editor binding");
    const auto& lines=r.view.List();
    Check(lines.size()==93 && lines[1].row==90 && lines.back().row==89,"late mech is promoted and the final crew is listed");
    r.At(90);
    Check(rm::IsMech(r.Unit()),"the vehicle past row 56 opens the mech");
    r.in.pointer=true;r.in.x=ui::kList.x0+40.f;r.in.y=ui::kList.y0+60.f;r.in.wheel=-2;
    r.Frame();
    r.in.wheel=0;r.Frame();
    Check(r.view.Top()==2 && r.view.At().row==90,"scrolling the list persists without changing the model");
    r.in.pointer=false;
    r.Tap(ar::kAltNext);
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
    r.At(jet);
    Check(r.Unit().vehicle.On() && r.Unit().vehicle.count>0 && !rm::UnitChanged(r.Unit()),"never set: it carries its default");
    // a pylon opened: everything it can hold, picked, the list still open
    Check(r.Item(sp::It::pylon),"its pylons listed");
    r.Tap(ar::kConfirm);
    Check(r.view.Region()==2 && r.view.Picks().size()>1,"A on a pylon: what it can hold");
    const auto store=r.Unit().vehicle.store[0];
    const int at=r.view.PickAt();
    bool moved=false;
    for(int d:{ar::kDown,ar::kUp,ar::kUp}){
        if(moved)break;
        r.Tap(d);
        if(r.view.PickAt()<1)continue;
        const auto& c=r.view.Picks()[static_cast<std::size_t>(r.view.PickAt()-1)];
        if(!c.usable || c.current)continue;
        r.Tap(ar::kConfirm);
        moved=r.Unit().vehicle.store[0]!=store;
    }
    Check(moved && r.view.Region()==2 && at>=1,"A on another: hung, the list stays");
    Check(rm::UnitChanged(r.Unit()),"the jet changed");
    wchar_t load[ar::kTextMost];
    sp::detail::Put(load,hudtext::Tr(Tx::armoryHpLoad),rm::UnitMassKg(r.Unit()),rm::UnitBudgetKg(r.Unit()));
    Check(rm::UnitBudgetKg(r.Unit())<=0 || Said(r.Built(),load),"the payload bar says mass / budget");
    // removed, down to none: kept as emptied, not taken for never set
    const int had=r.Unit().vehicle.count;
    r.Click(hv::geo::kRemove);
    Check(r.Unit().vehicle.count==had-1 && r.view.Region()==1,"移除: gone, back on the items");
    while(r.Unit().vehicle.count>0){Check(r.Item(sp::It::pylon),"a pylon left");r.Tap(ar::kDelete);}
    Check(r.Unit().vehicle.On(),"emptied by hand: still a loadout of its own");
    Check(r.Item(sp::It::addPylon),"添加挂架 listed");
    r.Tap(ar::kConfirm);
    Check(r.Unit().vehicle.count==1,"A adds a pylon");
    Check(r.Item(sp::It::reset),"恢复默认 listed once changed");
    r.Tap(ar::kConfirm);
    Check(r.Unit().vehicle.count>0 && !rm::UnitChanged(r.Unit()),"恢复默认: the default loadout again");
    // left with edits: written once
    Check(r.Item(sp::It::pylon),"a pylon");
    r.Tap(ar::kDelete);
    for(int i=0;i<4 && r.h.screen.open;++i)r.Tap(ar::kCancel);
    Check(!r.h.screen.open && saves==1 && savedItems>0 && !r.page.Pending(),"B walks back; leaving writes once");
}

void RefusedSave() {
    Rig r;
    r.At(r.RowWhere(&Jet));
    Check(r.Item(sp::It::pylon),"a pylon");
    r.Tap(ar::kDelete);
    Check(r.page.Pending(),"an edit pending");
    refuse=true;
    r.At(r.view.At().row);
    r.Tap(ar::kCancel);
    Check(r.h.screen.open && r.page.Pending() && Said(r.Built(),L"disk full"),"refused: the page stays, the edits kept, said why");
    refuse=false;
    r.Tap(ar::kCancel);
    Check(!r.h.screen.open && !r.page.Pending(),"then it closes and writes");
}

// Every parts build (the mech, the ground vehicle, the crawler): each slot listed opens onto something to fit.
void PartsBuilds() {
    int seen=0;
    Rig r;
    for(int row=0;row<r.page.Rows();++row){
        if(!rm::IsParts(*r.page.UnitOfRow(row)))continue;
        ++seen;
        r.At(row);
        Check(hv::GroupOf(r.Unit())==hv::kGroupMech && r.Unit().vehicle.On(),"in the first group, with its default parts");
        const int items=r.page.Items(r.view.At());
        int slots=0,choices=0;
        for(int i=0;i<items;++i){
            if(sp::VehicleEdit::ItemOf(r.Unit(),i).kind!=sp::It::mech)continue;
            ++slots;
            r.At(row);
            r.Tap(ar::kRight);
            while(r.view.At().item<i)r.Tap(ar::kDown);
            r.Tap(ar::kConfirm);
            Check(r.view.Region()==2 && !r.view.Picks().empty(),"a slot listed can be opened and has a choice");
            if(r.view.Picks().size()>1)++choices;
        }
        Check(slots>1 && choices>=slots-1,"nearly every slot has more than what it wears");
        r.Built();
    }
    Check(seen==3,"the mech, the ground vehicle and the crawler");
}

void Callouts() {
    Rig off(false);
    Check(!off.view.Hole(nullptr) && Said(off.Built(),hudtext::Tr(Tx::spPreviewOff)),"preview off: no hole, said");
    Rig r;
    r.At(r.RowWhere(&Mech));
    const skin::Rect area=r.view.View().area;
    sp::CalloutSpot s[sp::kCalloutSpotsMost];
    const int spots=sp::CalloutSpots(model.env,r.Unit(),r.view.Hole(nullptr),s,area);
    Check(spots>0,"the mech's slots have callouts");
    for(int k=0;k<spots;++k){
        Check(s[k].box.x0>=area.x0 && s[k].box.x1<=area.x1 && s[k].box.y0>=area.y0 && s[k].box.y1<=area.y1,"a callout inside the view");
        for(int j=0;j<k;++j)
            Check(s[k].box.x0>=s[j].box.x1 || s[k].box.x1<=s[j].box.x0 || s[k].box.y0>=s[j].box.y1 || s[k].box.y1<=s[j].box.y0,"callouts apart");
    }
    r.Click(s[spots-1].box);
    Check(r.view.Region()==2 && sp::VehicleEdit::ItemOf(r.Unit(),r.view.At().item).row==s[spots-1].row,"a click on one opens its slot");
    r.At(r.RowWhere(&Tank));
    Check(sp::CalloutSpots(model.env,r.Unit(),true,s,r.view.View().area)==0,"a tank: none");
}

void OnlineRule() {
    Rig r(true,true);
    model.env.rulesKnown=true;
    model.env.rule[r.page.UnitIndex(0)]=sp::HostRule{true,false,120,3000};
    Check(Said(r.Built(),hudtext::Tr(Tx::armoryUnitDisabled)),"online: the host's refusal shown");
}

void Fuzz() {
    Rig r;
    std::mt19937 rng(7);
    const int keys[]={ar::kUp,ar::kDown,ar::kLeft,ar::kRight,ar::kConfirm,ar::kCancel,ar::kDelete,ar::kAltNext,
                      ar::kSubNext,ar::kSubPrev,ar::kMouseLeft,ar::kKeyW,ar::kKeyS};
    for(int i=0;i<3000;++i){
        if(!r.h.screen.open){nav::Open(r.h,ar::Input{},r.hub,nav::kVehicles);r.At(static_cast<int>(rng()%static_cast<unsigned>(r.page.Rows())));continue;}
        const int k=keys[rng()%std::size(keys)];
        r.in.pointer=(rng()%3)==0;
        r.in.x=static_cast<float>(rng()%1920);r.in.y=static_cast<float>(rng()%1080);
        r.in.wheel=(rng()%9)==0 ? static_cast<int>(rng()%3)-1 : 0;
        r.Tap(k);
        r.in.wheel=0;
        if(!r.h.screen.open)continue;
        const ar::Pos p=r.view.At();
        Check(p.row>=0 && p.row<r.page.Rows(),"the cursor on a vehicle");
        Check(p.item>=0 && p.item<r.page.Items(p),"the cursor on an item");
        Check(r.view.Region()<2 || (r.view.PickAt()>=0 && r.view.PickTop()>=0),"in an open item, a row of it");
        const rm::Unit& u=r.Unit();
        Check(!u.vehicle.On() || u.vehicle.count<=crew::kPylonsMost,"never past the pylons");
        ar::View& v=r.Built();
        Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.n<skin::Quads::kMost,"the layer holds it");
    }
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the tests assert the source (zh-CN) texts; the game default is en
    Groups();
    LargeCatalog();
    EditPylons();
    RefusedSave();
    PartsBuilds();
    Callouts();
    OnlineRule();
    Fuzz();
    std::printf("hardpoint_view_logic_test: %d checks ok\n",checks);
    return 0;
}
