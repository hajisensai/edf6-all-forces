// 整备 › 载具（src/hardpoint_view_logic.h）：分组列表（我召唤的载具在最前，乘员配色收在末尾）、PgUp / PgDn 跳分组、进挂点打开可换清单并装上、改挂载量、
// 添加 / 复制 / 移除挂架（移除、恢复默认先问）、载重条，图上的标注能点，清单里没有拥有的载具写明原因，离开时一次写入（拒绝时留着改动并说原因），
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
using H=hv::HardpointView;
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
    // One of the page's controls clicked (a danger one's question answered yes).
    void Click(int id) {
        ar::focus::Spots all;
        view.Spots(&all);
        const ar::focus::Spot* p=all.Find(id);
        Check(p!=nullptr,"the control is on the page");
        in.pointer=true;in.x=ui::MidX(p->r);in.y=ui::MidY(p->r);
        Frame();
        Tap(ar::kMouseLeft);
        if(p->danger && p->usable){
            Check(h.screen.popup==ar::Popup::ask,"a danger control asks first");
            Yes();
        }
        in.pointer=false;
    }
    void Yes() {
        const skin::Rect y=ar::popup::AskButton(true);
        in.pointer=true;in.x=ui::MidX(y);in.y=ui::MidY(y);
        Frame();
        Tap(ar::kMouseLeft);
        in.pointer=false;
    }
    void Drop(float x0,float x1,float y) {   // pressed at x0, let go at x1
        in.pointer=true;in.x=x0;in.y=y;
        Frame();
        in.held[ar::kMouseLeft]=true;
        Frame();
        in.x=x1;
        Frame();
        in.held[ar::kMouseLeft]=false;
        Frame();
        in.pointer=false;
    }
    int Focus() const { return h.focus.id; }
    void At(int row) { view.Open(row,0);h.focus.id=view.Home(-1); }
    int Line(int row) const {   // the list's line of vehicle `row` (-1: folded away)
        for(std::size_t i=0;i<view.List().size();++i)if(view.List()[i].row==row)return static_cast<int>(i);
        return -1;
    }
    // Item `kind` (the first) of the vehicle on show opened.
    bool Item(sp::It kind) {
        for(int i=0;i<page.Items(view.At());++i)
            if(sp::VehicleEdit::ItemOf(Unit(),i).kind==kind){At(view.At().row);Click(H::kItemId+i);return true;}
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
    Check(n>0 && l[0].row<0 && l[0].group==hv::kGroupOwn,"我召唤的载具 first");
    Check(l[1].row>=0 && rm::IsMech(*r.page.UnitOfRow(l[1].row)),"the mech at its top");
    int last=-1,headers=0,rows=0,crews=0;
    for(int row=0;row<r.page.Rows();++row)crews+=hv::GroupOf(*r.page.UnitOfRow(row))==hv::kGroupCrew;
    for(int i=0;i<n;++i){
        if(l[i].group==hv::kGroups)continue;   // the gap
        if(l[i].row<0){Check(l[i].group>last,"the groups in order, each once");last=l[i].group;++headers;continue;}
        ++rows;
        Check(hv::GroupOf(*r.page.UnitOfRow(l[i].row))==last,"each unit under its group");
        Check((last==hv::kGroupOwn)==rm::IsParts(*r.page.UnitOfRow(l[i].row)),"what he summons is what he builds");
    }
    Check(crews>0 && rows==r.page.Rows()-crews && l[n-1].row<0 && l[n-1].group==hv::kGroupCrew,"every vehicle once; the crews folded, last");
    Check(headers==hv::kGroups,"own, aircraft, ground, crews");
    r.Click(H::kLineId+n-1);
    Check(static_cast<int>(r.view.List().size())==n+crews,"their line opens them");
    r.Click(H::kLineId+n-1);
    Check(static_cast<int>(r.view.List().size())==n,"and folds them again");
    // PgDn / PgUp jump between groups
    r.At(l[1].row);
    r.Tap(ar::kJumpNext);
    int next=1;
    while(next<n && l[next].row>=0)++next;
    Check(l[next].group==hv::kGroupJets && r.view.At().row==l[next+1].row && r.Focus()==H::kLineId+next+1,"PgDn: the first aircraft");
    r.Tap(ar::kJumpPrev);
    Check(r.view.At().row==l[1].row,"PgUp: back");
    r.At(l[next-1].row);
    r.Tap(ar::kDown);
    Check(r.view.At().row==l[next+1].row,"down: the next vehicle, the header skipped");
}

void LargeCatalog() {
    std::vector<rm::UnitSpec> specs(90,{L"STRIKE",L"Jet",0,false});
    specs.push_back({L"OWN_MECH",L"Mech",0,false});
    Rig r(true,false,specs.data(),static_cast<int>(specs.size()));
    Check(r.page.Rows()==91,"all 91 vehicles survive menu and editor binding");
    const auto& lines=r.view.List();
    Check(lines.size()==93 && lines[1].row==90 && lines.back().row==89,"late mech is promoted and the last jet is listed");
    r.At(90);
    Check(rm::IsMech(r.Unit()),"the vehicle past row 56 opens the mech");
    r.in.pointer=true;r.in.x=ui::kList.x0+40.f;r.in.y=ui::kList.y0+60.f;r.in.wheel=-2;
    r.Frame();
    r.in.wheel=0;r.Frame();
    Check(r.view.Top()==2 && r.view.At().row==90,"scrolling the list persists without changing the model");
    r.in.pointer=false;
    r.At(88);
    r.Tap(ar::kDown);
    Check(r.view.At().row==89 && r.view.Top()+hv::geo::kLinesShown==93,"the final jet scrolls into view");
    const skin::Rect before=hv::geo::Line(hv::geo::kLinesShown-2);
    r.in.pointer=true;r.in.x=ui::MidX(before);r.in.y=ui::MidY(before);
    r.Frame();
    Check(r.view.At().row==89,"hovering over a late row leaves the selected model in place");
    r.Click(H::kLineId+r.Line(88));
    Check(r.view.At().row==88,"a mouse click selects a row past the former limit");
}

void EditPylons() {
    Rig r;
    const int jet=r.RowWhere(&Jet);
    Check(jet>=0,"a jet");
    r.At(jet);
    Check(r.Unit().vehicle.On() && r.Unit().vehicle.count>0 && !rm::UnitChanged(r.Unit()),"never set: it carries its default");
    r.Tap(ar::kConfirm);
    Check(r.Focus()>=H::kItemId && r.Focus()<H::kLineId,"Enter on the vehicle: its first item");
    r.Tap(ar::kConfirm);
    Check(r.view.Opened() && r.view.Picks().size()>1,"Enter on a pylon: what it can hold");
    const auto store=r.Unit().vehicle.store[0];
    for(std::size_t i=0;i<r.view.Picks().size() && r.Unit().vehicle.store[0]==store;++i)
        if(r.view.Picks()[i].usable && !r.view.Picks()[i].current && static_cast<int>(i)<hv::geo::PicksShown(true)-1)r.Click(H::kPickId+static_cast<int>(i));
    Check(r.Unit().vehicle.store[0]!=store && r.view.Opened(),"another: hung, the list stays");
    Check(rm::UnitChanged(r.Unit()),"the jet changed");
    // removed, down to none: kept as emptied, not taken for never set
    int had=r.Unit().vehicle.count;
    r.h.focus.id=H::kRoundsId;
    r.Tap(ar::kDelete);
    Check(r.h.screen.popup==ar::Popup::ask && r.Unit().vehicle.count==had,"Del asks");
    r.Yes();
    Check(r.Unit().vehicle.count==had-1 && !r.view.Opened(),"移除: gone, back on the items");
    while((had=r.Unit().vehicle.count)>0){
        Check(r.Item(sp::It::pylon),"a pylon left");
        r.Click(H::kRemoveId);
        Check(r.Unit().vehicle.count==had-1,"移除 removes it");
    }
    Check(r.Unit().vehicle.On(),"emptied by hand: still a loadout of its own");
    Check(r.Item(sp::It::addPylon) && r.Unit().vehicle.count==1,"添加挂架 adds one");
    Check(r.Item(sp::It::reset) && r.Unit().vehicle.count>0 && !rm::UnitChanged(r.Unit()),"恢复默认: the default loadout again");
    wchar_t load[ar::kTextMost];
    sp::detail::Put(load,hudtext::Tr(Tx::armoryHpLoad),rm::UnitMassKg(r.Unit()),rm::UnitBudgetKg(r.Unit()));
    Check(rm::UnitBudgetKg(r.Unit())<=0 || Said(r.Built(),load),"the payload bar says mass / budget");
    // left with edits: written once
    Check(r.Item(sp::It::pylon),"a pylon");
    r.Click(H::kRemoveId);
    for(int i=0;i<4 && r.h.screen.open;++i)r.Tap(ar::kCancel);
    Check(!r.h.screen.open && saves==1 && savedItems>0 && !r.page.Pending(),"B walks back; leaving writes once");
}

void RefusedSave() {
    Rig r;
    r.At(r.RowWhere(&Jet));
    Check(r.Item(sp::It::pylon),"a pylon");
    r.Click(H::kRemoveId);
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
        Check(hv::GroupOf(r.Unit())==hv::kGroupOwn && r.Unit().vehicle.On(),"in the first group, with its default parts");
        const int items=r.page.Items(r.view.At());
        int slots=0,choices=0;
        for(int i=0;i<items;++i){
            if(sp::VehicleEdit::ItemOf(r.Unit(),i).kind!=sp::It::mech)continue;
            ++slots;
            r.At(row);
            r.Click(H::kItemId+i);
            Check(r.view.Opened() && !r.view.Picks().empty(),"a slot listed can be opened and has a choice");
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
    r.Click(H::kCalloutId+spots-1);
    Check(r.view.Opened() && sp::VehicleEdit::ItemOf(r.Unit(),r.view.At().item).row==s[spots-1].row,"a click on one opens its slot");
    r.At(r.RowWhere(&Tank));
    Check(sp::CalloutSpots(model.env,r.Unit(),true,s,r.view.View().area)==0,"a tank: none");
}

void OnlineRule() {
    Rig r(true,true);
    r.Frame();
    Check(r.Line(r.view.At().row)>=0 && r.Focus()==H::kLineId+r.Line(r.view.At().row),"the page opens on a vehicle of its list, not a folded crew");
    model.env.rulesKnown=true;
    model.env.rule[r.page.UnitIndex(r.view.At().row)]=sp::HostRule{true,false,120,3000};
    Check(Said(r.Built(),hudtext::Tr(Tx::armoryUnitDisabled)),"online: the host's refusal shown");
}

void Fuzz() {
    Rig r;
    std::mt19937 rng(7);
    const int keys[]={ar::kUp,ar::kDown,ar::kLeft,ar::kRight,ar::kConfirm,ar::kCancel,ar::kDelete,ar::kJumpNext,
                      ar::kSubNext,ar::kSubPrev,ar::kMouseLeft};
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
        Check(!r.view.Opened() || r.view.PickTop()>=0,"in an open item, a row of it");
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
