// 整备's 支援编成 / 载具 pages (src/support_pages.h): rows and items of the default units, every edit through room_menu.h's
// editors (each one a value its parser takes back), each page saving only its own units, the 3D viewport's hole and
// the squad ring, the callouts (src/menu_callouts.h: the file, the stacking; placed on the model or schematic), the view
// buttons, the online panel, and the pages inside the framework's Build.
#include "../src/support_pages.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <random>

namespace {
namespace ar=crew::armory;
namespace rm=crew::roommenu;
namespace sp=crew::supportpages;
namespace skin=crew::armory::skin;
using hudtext::Tx;
using crew::SupportWeapon;using crew::VehicleBody;using crew::kMechFields;

int failures=0;
void Expect(bool ok,const char* what) {
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
std::size_t NoIni(void*,const wchar_t*,wchar_t* out,std::size_t) noexcept { out[0]=0; return 0; }

struct Saved { int calls=0,items=0; bool fail=false; bool squadOnly=true,vehicleOnly=true; };
Saved saved;
const rm::Menu* savedMenu=nullptr;
bool FakeSaver(void*,const crew::roomui::SaveItem* items,int n,wchar_t* why,std::size_t cap) noexcept {
    ++saved.calls;saved.items+=n;
    for(int i=0;i<n;++i){
        const rm::Unit& u=savedMenu->unit[items[i].unitIndex];
        if(rm::IsSquad(u))saved.vehicleOnly=false;else saved.squadOnly=false;
        Expect(items[i].value && items[i].unit,"a save item has its unit and value");
    }
    if(saved.fail){ar::CopyText(why,cap,L"disk full");return false;}
    return true;
}

sp::Model model;   // big: static
rm::Menu loaded;

void Fresh(bool previewOn=false,bool online=false) {
    loaded=rm::Menu{};
    rm::Load(loaded,rm::kDefaultUnits,rm::kDefaultUnitCount,&NoIni,nullptr);
    sp::Bind(model,&loaded);
    model.env=sp::Env{};
    model.env.previewOn=previewOn;model.env.online=online;
    model.saver=&FakeSaver;
    savedMenu=&model.menu;
    saved=Saved{};
}
int RowOf(const sp::UnitsPage& page,const wchar_t* key) {
    for(int r=0;r<page.Rows(0);++r){
        const int i=page.UnitIndex(r);
        if(i>=0 && model.menu.unit[i].key && std::wcscmp(model.menu.unit[i].key,key)==0)return r;
    }
    return -1;
}
const rm::Unit& UnitOf(const sp::UnitsPage& page,int row) { return model.menu.unit[page.UnitIndex(row)]; }
ar::Line LineOf(const ar::Page& p,const ar::Pos& at,int column) {
    ar::Line l;
    if(column==1)p.ItemLine(at,&l);else p.FieldLine(at,&l);
    return l;
}

void Rows() {
    Fresh();
    sp::SquadPage squads;sp::VehiclePage vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    int nSquad=0,nOther=0;
    for(int i=0;i<model.menu.unitCount;++i)(rm::IsSquad(model.menu.unit[i]) ? nSquad : nOther)++;
    Expect(squads.Rows(0)==nSquad && nSquad>0,"the squad page lists every squad");
    Expect(vehicles.Rows(0)==nOther && nOther>0,"the vehicle page lists every vehicle, the mech and the crews");
    Expect(RowOf(vehicles,L"OWN_MECH")>=0,"the mech is in the vehicle list");
    Expect(!squads.Pending() && !vehicles.Pending(),"nothing edited yet");
    for(int r=0;r<squads.Rows(0);++r){
        ar::Line l;squads.RowLine(0,r,&l);
        Expect(l.label[0]!=0,"a squad row is named");
    }
}

void SquadEdits() {
    Fresh();
    sp::SquadPage page;page.Bind(&model);
    const int row=RowOf(page,L"SQUAD");
    ar::Pos p{0,row,0,0};
    Expect(page.Items(p)==3,"an empty squad: its own load, add, reset");
    Expect(page.Fields(p)==0,"the own-load line has no fields (confirm adds)");
    Expect(LineOf(page,ar::Pos{0,row,2,0},1).dim,"reset is grey on a stock squad");
    Expect(page.Activate(p),"confirm on the own load adds a soldier");
    Expect(UnitOf(page,row).squad.count==1 && page.Pending(),"one soldier, the page dirty");
    p.item=0;
    const int values=rm::FieldCount(UnitOf(page,row),0);
    Expect(page.Fields(p)==values+2,"a soldier: its values, copy, remove");
    const SupportWeapon before=UnitOf(page,row).squad.kind[0];
    p.field=0;
    Expect(page.Step(p,1) && UnitOf(page,row).squad.kind[0]!=before,"the kind steps");
    p.field=1;
    page.Step(p,1);
    const ar::Line colour=LineOf(page,p,2);
    Expect(colour.steps && colour.chip!=0,"a colour shows its chip");
    p.field=rm::FieldCount(UnitOf(page,row),0);   // 复制
    Expect(LineOf(page,p,2).acts,"copy acts");
    Expect(page.Activate(p) && UnitOf(page,row).squad.count==2,"copy adds a soldier");
    Expect(UnitOf(page,row).squad.kind[1]==UnitOf(page,row).squad.kind[0],"the copy is the same kind");
    p.field=rm::FieldCount(UnitOf(page,row),0)+1;   // 移除
    Expect(page.Activate(p) && UnitOf(page,row).squad.count==1,"remove takes one away");
    ar::Pos add{0,row,1,0};   // ＋添加士兵 (one soldier: item 1)
    Expect(page.Activate(add) && UnitOf(page,row).squad.count==2,"add soldier");
    ar::Pos reset{0,row,page.Items(p)-1,0};
    Expect(page.Activate(reset) && UnitOf(page,row).squad.count==0,"reset: back to the own load");
    Expect(!page.Pending(),"reset to what the ini held: nothing to save");
    // fill it: the add line greys at the seats
    for(int i=0;i<20;++i)page.Activate(ar::Pos{0,row,page.Items(ar::Pos{0,row,0,0})-2,0});
    Expect(UnitOf(page,row).squad.count==UnitOf(page,row).seats,"adds stop at the seats");
    Expect(LineOf(page,ar::Pos{0,row,page.Items(p)-2,0},1).dim,"the add line is grey when full");
    Expect(page.SquadTabs(p)==3,"twelve soldiers: three squad tabs");
    ar::Pos click{0,row,0,0};
    const skin::Rect t=sp::SquadTab(2);
    Expect(page.Click(click,(t.x0+t.x1)/2,(t.y0+t.y1)/2) && click.item==8,"the third squad tab selects soldier 9");
    // the same tabs from the keyboard / pad (A/D, right stick): next / previous squad, wrapping; not in the unit list
    const ar::Input none{};
    ar::Pos key{0,row,5,2};
    Expect(page.Key(key,1,ar::kAltNext,none) && key.item==8 && key.field==0,"A/D: soldier 6 -> squad 3's first");
    Expect(page.Key(key,2,ar::kAltNext,none) && key.item==0,"past the last squad: back to the first");
    Expect(page.Key(key,1,ar::kAltPrev,none) && key.item==8,"before the first: the last");
    Expect(!page.Key(key,0,ar::kAltNext,none) && key.item==8,"the unit list: not a squad key");
    Expect(!page.Key(key,1,ar::kJumpNext,none),"other keys are the state's");
    Expect(page.Hint(key,1)!=nullptr && page.Hint(key,0)==nullptr,"the hint says the squad keys where they work");
    Expect(rm::CollectSave(model.menu,&model.set),"every squad edit reads back");
}

void Saving() {
    Fresh();
    sp::SquadPage squads;sp::VehiclePage vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    const int s=RowOf(squads,L"SQUAD"),v=RowOf(vehicles,L"FIGHTER");
    squads.Activate(ar::Pos{0,s,0,0});
    vehicles.Activate(ar::Pos{0,v,0,0});   // stock -> customised
    Expect(squads.Pending() && vehicles.Pending(),"both pages edited");
    wchar_t why[ar::kTextMost]{};
    Expect(squads.Commit(why,ar::kTextMost),"the squad page saves");
    Expect(saved.calls==1 && saved.items==1 && saved.squadOnly,"only the squad page's unit was written");
    Expect(!squads.Pending() && vehicles.Pending(),"the vehicle page's edit stays");
    Expect(squads.Commit(why,ar::kTextMost) && saved.calls==1,"nothing to save: the saver not called");
    saved.fail=true;
    Expect(!vehicles.Commit(why,ar::kTextMost),"a failing saver: not committed");
    Expect(std::wcsstr(why,L"disk full")!=nullptr,"the saver's reason is shown");
    Expect(vehicles.Pending(),"still dirty after a failed save");
    saved.fail=false;saved.squadOnly=saved.vehicleOnly=true;
    Expect(vehicles.Commit(nullptr,0),"a commit without a reason buffer (the screen lost its input)");
    Expect(saved.vehicleOnly && !vehicles.Pending(),"the vehicle page wrote its own unit");
    // one save rule: edits are never thrown away, the next commit writes them
    squads.Activate(ar::Pos{0,s,1,0});
    Expect(squads.Pending(),"edited again");
    Expect(squads.Commit(nullptr,0) && !squads.Pending() && UnitOf(squads,s).squad.count==2,"written as edited");
    // no saver: refused with a reason
    model.saver=nullptr;
    squads.Activate(ar::Pos{0,s,squads.Items(ar::Pos{0,s,0,0})-2,0});   // ＋添加士兵
    Expect(squads.Pending(),"edited for the refused write");
    why[0]=0;
    Expect(!squads.Commit(why,ar::kTextMost) && why[0],"no saver: refused, said why");
}

void Vehicles() {
    Fresh();
    sp::VehiclePage page;page.Bind(&model);
    // a jet
    const int jet=RowOf(page,L"FIGHTER");
    ar::Pos p{0,jet,0,0};
    Expect(sp::VehiclePage::ItemOf(UnitOf(page,jet),0).kind==sp::It::stock,"a stock jet: its stock line first");
    Expect(page.Fields(p)==0 && page.Activate(p) && UnitOf(page,jet).vehicle.On(),"confirm customises it");
    Expect(sp::VehiclePage::ItemOf(UnitOf(page,jet),0).kind==sp::It::gun,"then its guns row");
    const int addAt=page.Items(p)-2;   // ＋添加挂架 before 恢复默认 (after the crew)
    Expect(sp::VehiclePage::ItemOf(UnitOf(page,jet),addAt).kind==sp::It::addPylon,"the add pylon line");
    Expect(page.Activate(ar::Pos{0,jet,addAt,0}) && UnitOf(page,jet).vehicle.count==1,"a pylon added");
    ar::Pos pylon{0,jet,1,0};
    Expect(sp::VehiclePage::ItemOf(UnitOf(page,jet),1).kind==sp::It::pylon && page.Fields(pylon)==4,"a pylon: 挂载 弹数 开火键 移除");
    // the fire keys as this machine binds them (the runtime fills them: armory.cpp FillFireKeys)
    wcscpy_s(model.env.switchKey,L"R / LB");
    wcscpy_s(model.env.ownKey[3],L"X / pad");
    for(auto& k:model.env.storeKey)k=3;   // a jet ignores the stores' own keys (jet_combat.cpp)
    const ar::Line fire=LineOf(page,ar::Pos{0,jet,1,2},2);
    wchar_t want[ar::kTextMost];
    std::swprintf(want,ar::kTextMost,hudtext::Tr(Tx::spFireWithPrimary),L"R / LB");
    Expect(!fire.steps && std::wcscmp(fire.value,want)==0,"a jet's store fires with the main weapon, its switch named");
    for(auto& k:model.env.storeKey)k=0;
    const std::uint8_t store=UnitOf(page,jet).vehicle.store[0];
    page.Step(pylon,1);
    Expect(UnitOf(page,jet).vehicle.store[0]!=store,"the store steps");
    Expect(!page.Step(ar::Pos{0,jet,1,2},1),"the fire key is shown, not stepped");
    Expect(page.Activate(ar::Pos{0,jet,1,3}) && UnitOf(page,jet).vehicle.count==0,"remove takes the pylon off");
    // a tank
    const int tank=RowOf(page,L"TANK_CREWED");
    page.Activate(ar::Pos{0,tank,0,0});
    ar::Pos gun{0,tank,0,0};
    Expect(page.Fields(gun)==1,"the tank's main gun steps");
    const bool ap=UnitOf(page,tank).vehicle.apGun;
    Expect(page.Step(gun,1) && UnitOf(page,tank).vehicle.apGun!=ap,"HE / AP");
    const int tankAdd=page.Items(gun)-2;
    Expect(page.Activate(ar::Pos{0,tank,tankAdd,0}),"rounds added");
    std::swprintf(want,ar::kTextMost,hudtext::Tr(Tx::spFireWithGun),L"R / LB");
    Expect(std::wcscmp(LineOf(page,ar::Pos{0,tank,1,2},2).value,want)==0,"a tank's rounds ride the main gun");
    // a store with its own key (StoreSpec::fireKey 3..6) on the tank: that key, as bound
    model.env.storeKey[UnitOf(page,tank).vehicle.store[0]]=3;
    std::swprintf(want,ar::kTextMost,hudtext::Tr(Tx::spFireOwnKey),3,L"X / pad");
    Expect(std::wcscmp(LineOf(page,ar::Pos{0,tank,1,2},2).value,want)==0,"a store on its own fire key: the key named");
    model.env.storeKey[UnitOf(page,tank).vehicle.store[0]]=2;   // the second trigger: read on the V603 alone
    std::swprintf(want,ar::kTextMost,hudtext::Tr(Tx::spFireWithGun),L"R / LB");
    Expect(std::wcscmp(LineOf(page,ar::Pos{0,tank,1,2},2).value,want)==0,"not an own key on the tank: the main gun's cycle");
    for(auto& k:model.env.storeKey)k=0;
    // the crew row
    const int crewAt=page.Items(gun)-3;
    Expect(sp::VehiclePage::ItemOf(UnitOf(page,tank),crewAt).kind==sp::It::crew,"the crew's colours");
    ar::Pos crewPrimary{0,tank,crewAt,0};
    Expect(page.Step(crewPrimary,1) && UnitOf(page,tank).crew.set,"the crew's colour steps");
    // the mech
    const int mech=RowOf(page,L"OWN_MECH");
    ar::Pos m{0,mech,0,0};
    Expect(page.Items(m)==2,"a stock mech: its stock line and reset");
    page.Activate(m);
    Expect(page.Items(m)==kMechFields+1,"a mech: request, frame, four slots, core, reset");
    for(int r=0;r<kMechFields;++r)
        Expect(sp::VehiclePage::ItemOf(UnitOf(page,mech),r).kind==sp::It::mech && page.Fields(ar::Pos{0,mech,r,0})==1,"a mech row");
    const int frame=UnitOf(page,mech).vehicle.mech.frame;
    page.Step(ar::Pos{0,mech,rm::kMechRowFrame,0},1);
    Expect(UnitOf(page,mech).vehicle.mech.frame!=frame,"the frame steps");
    for(int k=0;k<sp::kMechCallouts;++k){
        ar::Pos c{0,mech,0,0};
        const skin::Rect r=sp::SchematicCallout(k);
        Expect(page.Click(c,(r.x0+r.x1)/2,(r.y0+r.y1)/2) && c.item==sp::kCalloutRow[k],"a callout picks its slot");
    }
    Expect(rm::CollectSave(model.menu,&model.set),"every vehicle edit reads back");
    // reset
    const int resetAt=page.Items(m)-1;
    Expect(page.Activate(ar::Pos{0,mech,resetAt,0}) && !UnitOf(page,mech).vehicle.On(),"reset: the stock mech");
}

void Viewport() {
    Fresh(false);
    sp::SquadPage squads;sp::VehiclePage vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    const int s=RowOf(squads,L"SQUAD");
    squads.Activate(ar::Pos{0,s,0,0});
    skin::Rect hole{};
    Expect(!squads.Hole(ar::Pos{0,s,0,0},&hole),"preview off: no hole");
    model.env.previewOn=true;
    Expect(squads.Hole(ar::Pos{0,s,0,0},&hole) && hole.x0==sp::kView.x0 && hole.y1==sp::kView.y1,"a soldier: the viewport is open");
    Expect(!squads.Hole(ar::Pos{0,s,1,0},&hole),"the add line: no model");
    crew::roompreview::PreviewSpec spec{};
    Expect(squads.PreviewOf(ar::Pos{0,s,0,0},&spec) && spec.leader && spec.body==VehicleBody::none,"the soldier, a leader");
    const int jet=RowOf(vehicles,L"FIGHTER"),tank=RowOf(vehicles,L"TANK_CREWED"),mech=RowOf(vehicles,L"OWN_MECH");
    Expect(vehicles.PreviewOf(ar::Pos{0,jet,0,0},&spec) && spec.body!=VehicleBody::none,"a jet: its unified model");
    Expect(vehicles.Hole(ar::Pos{0,tank,0,0},&hole) && vehicles.PreviewOf(ar::Pos{0,tank,0,0},&spec) &&
           spec.body==VehicleBody::tank && !spec.load.On(),"a stock tank: its unified base");
    Expect(vehicles.Hole(ar::Pos{0,mech,0,0},&hole) && vehicles.PreviewOf(ar::Pos{0,mech,0,0},&spec) &&
           spec.body==VehicleBody::mech,"the mech: its unified base");
    // A file not there (a loadout edited, not generated yet): no model, the box says why.
    static const wchar_t* asked=nullptr;
    model.env.fileThere=[](const wchar_t* f) noexcept {asked=f;return false;};
    Expect(!vehicles.Hole(ar::Pos{0,tank,0,0},&hole) && asked && !std::wcscmp(asked,L"OBJECT\\V505_TANK_MISSION.SGO"),
           "a file not in Mods: no hole");
    model.env.fileThere=nullptr;
    const int crewAt=vehicles.Items(ar::Pos{0,tank,0,0})-3;   // stock line, crew, add, reset
    Expect(sp::VehiclePage::ItemOf(UnitOf(vehicles,tank),crewAt).kind==sp::It::crew,"the tank's crew row");
    Expect(vehicles.Hole(ar::Pos{0,tank,crewAt,0},&hole),"its crew is a soldier: shown");
    // the reserved tops
    Expect(squads.ColumnTop(1)==sp::kViewTop && ar::detail::TopRows(squads,1)==7,"seven rows over the centre column");
    Expect(ar::detail::LineRect(squads,1,0).y0>=sp::kTabsY1,"the centre rows start under the squad tabs");
    Expect(squads.ColumnTop(2)==0,"offline: no rules panel");
    model.env.online=true;
    Expect(squads.ColumnTop(2)==sp::kPanelTop && ar::detail::LineRect(squads,2,0).y0>=sp::kPanel.y1,"online: the panel over the details");
    // the view buttons, Z / C
    Expect(squads.CameraIndex()==0,"the free view first");
    ar::Pos any{0,s,0,0};
    const skin::Rect b=sp::CamButton(3);
    Expect(squads.Click(any,(b.x0+b.x1)/2,(b.y0+b.y1)/2) && squads.CameraIndex()==3,"a view button picks its view");
    Expect(sp::CamButton(0).y0>=sp::kView.y0 && sp::CamButton(crew::roompreview::kCameraPresetCount-1).x1<=sp::kView.x1,
           "the view buttons inside the viewport");
    squads.Cycle(any,1);squads.Cycle(any,1);
    Expect(squads.CameraIndex()==0,"Z / C cycle the views");
    // the ring: the feet in the viewport, under its centre
    float feet[2];
    sp::FeetOnScreen(squads.Camera(),16.f/9.f,feet);
    Expect(sp::kView.Contains(feet[0],feet[1]) && feet[1]>(sp::kView.y0+sp::kView.y1)/2,"the ring is in the viewport's lower half");
    for(int k=0;k<sp::kMechCallouts;++k){
        const skin::Rect r=sp::SchematicCallout(k);
        Expect(r.x0>=sp::kView.x0 && r.x1<=sp::kView.x1 && r.y1<sp::CamButton(0).y0,"a callout inside the viewport, over the buttons");
    }
}

// The pages inside the framework: the hole, the ring, the panel.
bool HasText(const ar::Layer& l,const wchar_t* s) {
    for(int i=0;i<l.nt;++i)if(std::wcscmp(l.texts[i].s,s)==0)return true;
    return false;
}
ar::View built;
void InBuild() {
    Fresh(true,true);
    sp::SquadPage squads;sp::VehiclePage vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    const int s=RowOf(squads,L"SQUAD");
    model.env.rule[squads.UnitIndex(s)]=sp::HostRule{true,false,120,3000};
    model.env.host=false;
    ar::Page* pages[]={&squads,&vehicles};
    ar::State st;ar::Presets ps;ar::Words w;
    ar::Open(st,ar::Input{},0);
    st.pos=ar::Pos{0,s,0,0};
    ar::Line row;squads.RowLine(0,s,&row);
    Expect(row.dim,"online: a unit the host disabled is grey");
    ar::Build(st,pages,2,ps,w,&built);
    const ar::Layer& base=built.layer[0];
    Expect(base.holeQuads==0,"the own-load line: no model, no hole");
    Expect(HasText(base,hudtext::Tr(Tx::spPanelTitle)),"the rules panel");
    Expect(HasText(base,hudtext::Tr(Tx::spGuestRules)),"a guest reads the host's rules");
    {
        // The host's price line (its SupportPtScale already applied by armory.cpp FillRules) and its refusal shown.
        wchar_t pt[ar::kTextMost],line[ar::kTextMost];
        _snwprintf_s(pt,_TRUNCATE,hudtext::Tr(Tx::spRulePt),120u,3000);
        _snwprintf_s(line,_TRUNCATE,L"%ls  %ls",hudtext::Tr(Tx::spRuleOff),pt);
        Expect(HasText(base,line),"the host's rule: disabled, its pt and price");
        // Before the host's word arrived: the panel waits, nothing greyed by a rule not known.
        model.env.rulesKnown=false;
        ar::Build(st,pages,2,ps,w,&built);
        ar::Line waiting;squads.RowLine(0,s,&waiting);
        Expect(HasText(built.layer[0],hudtext::Tr(Tx::spRuleWaiting)) && !HasText(built.layer[0],line) && !waiting.dim,
               "a guest without the host's rules yet: waiting, not this machine's");
        model.env.rulesKnown=true;
        model.env.host=true;
        ar::Build(st,pages,2,ps,w,&built);
        Expect(HasText(built.layer[0],hudtext::Tr(Tx::spHostRules)) && HasText(built.layer[0],line),"the host: its own rules, said so");
        model.env.host=false;
        ar::Build(st,pages,2,ps,w,&built);
    }
    Expect(HasText(base,hudtext::Tr(Tx::spOnlySelected)),"the box says the view shows the selected soldier");
    squads.Activate(ar::Pos{0,s,0,0});
    squads.Activate(ar::Pos{0,s,1,0});
    st.column=1;
    ar::Build(st,pages,2,ps,w,&built);
    Expect(base.holeQuads>0 && base.hole.x0==sp::kView.x0,"a soldier: the hole");
    Expect(HasText(base,hudtext::Tr(Tx::spMineEdited)),"my call: edited");
    int orange=0;
    for(int i=base.holeQuads;i<base.quads.n;++i)if(base.quads.q[i].argb[0]==sp::kRing)++orange;
    Expect(orange>=24,"the floor ring over the 3D");
    Expect(base.quads.dropped==0 && base.droppedTexts==0,"nothing dropped");
    // the vehicle page, a jet with pylons: the hardpoint list
    const int jet=RowOf(vehicles,L"FIGHTER");
    vehicles.Activate(ar::Pos{0,jet,0,0});
    vehicles.Activate(ar::Pos{0,jet,vehicles.Items(ar::Pos{0,jet,0,0})-2,0});
    st.tab=1;st.pos=ar::Pos{0,jet,1,0};st.column=1;
    ar::Build(st,pages,2,ps,w,&built);
    Expect(base.holeQuads>0,"a jet: the hole");
    Expect(!HasText(base,hudtext::Tr(Tx::spPylonsOffModel)),"a jet's stores hang on its model: not said to be off it");
    // a tank's rounds: listed, off the model (they leave from the main gun)
    const int tank=RowOf(vehicles,L"TANK_CREWED");
    vehicles.Activate(ar::Pos{0,tank,0,0});
    vehicles.Activate(ar::Pos{0,tank,vehicles.Items(ar::Pos{0,tank,0,0})-2,0});
    st.pos=ar::Pos{0,tank,1,0};
    ar::Build(st,pages,2,ps,w,&built);
    Expect(HasText(base,hudtext::Tr(Tx::spPylonsOffModel)),"a tank's rounds are said to be off the model");
    // the mech: callouts and no hole
    const int mech=RowOf(vehicles,L"OWN_MECH");
    vehicles.Activate(ar::Pos{0,mech,0,0});
    st.pos=ar::Pos{0,mech,2,0};
    ar::Build(st,pages,2,ps,w,&built);
    Expect(base.holeQuads>0,"the mech: its model, the hole");
    model.env.fileThere=[](const wchar_t*) noexcept {return false;};
    ar::Build(st,pages,2,ps,w,&built);
    Expect(base.holeQuads==0 && HasText(base,hudtext::Tr(Tx::spNotGenerated)),"its file not made yet: no hole, said so");
    model.env.fileThere=nullptr;
}

// The callouts file (menu_callouts.h) and the boxes placed by the model (CalloutSpots).
namespace mc=crew::menucallouts;
namespace rp=crew::roompreview;
bool ParseText(const char* t,mc::Callouts* c) { return mc::Parse(t,std::strlen(t),c); }
mc::Callouts fakeCallouts;
bool fakePlacedOk=true,fakeCalloutsOk=true;
wchar_t askedCallouts[96];
bool FakePlaced(rp::Matrix4* m,float* aspect) noexcept {
    if(!fakePlacedOk)return false;
    *aspect=16.f/9.f;
    *m=rp::Place(sp::ViewRectOf(),rp::PresetOf(rp::CameraPreset::front),rp::ModelFrame{4.f,2.f},0.f,*aspect);
    return true;
}
bool FakeCallouts(const wchar_t* file,mc::Callouts* out) noexcept {
    wcscpy_s(askedCallouts,file);
    if(!fakeCalloutsOk)return false;
    *out=fakeCallouts;
    return true;
}
void Set(int tag,float x,float y,float z) { fakeCallouts.p[tag][0]=x;fakeCallouts.p[tag][1]=y;fakeCallouts.p[tag][2]=z;fakeCallouts.have[tag]=true; }
// `n` spots: inside the viewport, the right column over the view buttons, no two of a column overlapping, each box on
// its point's side, its point where the matrix projects it.
void ExpectPlaced(const sp::CalloutSpot* s,int n,const int* tags,const char* what) {
    rp::Matrix4 m;float aspect=0;
    FakePlaced(&m,&aspect);
    const float mid=(sp::kView.x0+sp::kView.x1)/2;
    for(int k=0;k<n;++k){
        const skin::Rect& b=s[k].box;
        Expect(s[k].anchored,what);
        Expect(b.x0>=sp::kView.x0 && b.x1<=sp::kView.x1 && b.y0>=sp::kView.y0 && b.y1<=sp::kView.y1,what);
        if(b.x0>=mid)Expect(b.y1<=sp::CamButton(0).y0,what);
        Expect(((b.x0+b.x1)/2<mid)==(s[k].ax<mid),what);
        float xy[2];
        rp::ScreenOf(m,fakeCallouts.p[tags[k]],aspect,xy);
        Expect(std::fabs(xy[0]-s[k].ax)<0.01f && std::fabs(xy[1]-s[k].ay)<0.01f,what);
        for(int j=0;j<k;++j){
            const skin::Rect& o=s[j].box;
            Expect(o.x0!=b.x0 || o.y1<=b.y0 || b.y1<=o.y0,what);
        }
    }
}

void Callouts() {
    // the file
    mc::Callouts c;
    Expect(ParseText("# EDF6VC callouts 1\r\nweapon0 -2.4200 5.7600 2.4300\r\nframe 0.0000 5.2800 0.0000\r\npylon6 1 2 3\r\n",&c) &&
           c.have[mc::kWeapon0] && c.have[mc::kFrame] && c.have[mc::kPylon0+6] && !c.have[mc::kCore] &&
           c.p[mc::kWeapon0][0]==-2.42f && c.p[mc::kWeapon0][2]==2.43f,"a callouts file read");
    Expect(ParseText("# EDF6VC callouts 1\r\n",&c) && !c.have[mc::kFrame],"no points: read, none had");
    Expect(!ParseText("# EDF6VC callouts 2\r\nframe 0 1 0\r\n",&c),"another header: refused");
    Expect(!ParseText("# EDF6VC callouts 1\nframe 0 1 0\n",&c),"LF lines: refused");
    Expect(!ParseText("# EDF6VC callouts 1\r\nframe 0 1 0",&c),"no last line end: refused");
    Expect(!ParseText("# EDF6VC callouts 1\r\nwing 0 1 0\r\n",&c),"an unknown tag: refused");
    Expect(!ParseText("# EDF6VC callouts 1\r\npylon7 0 1 0\r\n",&c),"a pylon past the most: refused");
    Expect(!ParseText("# EDF6VC callouts 1\r\nframe 0 1 0\r\nframe 0 1 0\r\n",&c),"a tag twice: refused");
    Expect(!ParseText("# EDF6VC callouts 1\r\nframe 0 1\r\n",&c),"two numbers: refused");
    Expect(!ParseText("# EDF6VC callouts 1\r\nframe 0 1 0 4\r\n",&c),"four numbers: refused");
    Expect(!ParseText("# EDF6VC callouts 1\r\nframe 0 nan 0\r\n",&c) && !c.have[mc::kFrame],"not finite: refused, nothing kept");
    wchar_t f[96];
    Expect(mc::FileOf(L"OBJECT\\EDF6VC_LO_MECH_6000001648C3005B.SGO",f,96) &&
           !std::wcscmp(f,L"OBJECT\\EDF6VC_LO_MECH_6000001648C3005B_CALLOUTS.TXT"),"the callouts file beside the unified file");
    Expect(!mc::FileOf(L"OBJECT\\X.MRAB",f,96) && !mc::FileOf(L"OBJECT\\EDF6VC_LO_MECH_6000001648C3005B.SGO",f,20),
           "not an SGO, or no room: none");
    // the stacking: in order, apart, inside, each at its point when there is room
    {
        const float want[4]={300,180,305,600};
        float y0[4];
        mc::Stack(want,4,30,6,140,460,y0);
        Expect(y0[1]==165 && y0[0]==285 && y0[2]==285+36 && y0[3]==460-30,"stacked near their points, apart, inside");
        const float crowd[7]={200,200,200,200,200,200,200};
        float y1[7];
        mc::Stack(crowd,7,30,6,140,422,y1);
        bool apart=true;
        for(int k=1;k<7;++k)apart=apart && y1[k]>=y1[k-1]+36-0.001f;
        Expect(apart && y1[0]>=140 && y1[6]+30<=422,"seven at one height: a column of them, ties in order");
    }
    // a mech placed by its model
    Fresh(true);
    sp::VehiclePage page;page.Bind(&model);
    model.env.placed=&FakePlaced;model.env.callouts=&FakeCallouts;
    const int mech=RowOf(page,L"OWN_MECH");
    page.Activate(ar::Pos{0,mech,0,0});
    fakeCallouts=mc::Callouts{};
    Set(mc::kWeapon0,-1.2f,3.f,0.f);Set(mc::kWeapon0+1,1.2f,3.f,0.f);Set(mc::kWeapon0+2,-1.f,3.8f,-0.3f);
    Set(mc::kWeapon0+3,1.f,3.8f,-0.3f);Set(mc::kFrame,0.1f,2.5f,0.f);Set(mc::kCore,-0.1f,3.2f,0.f);
    sp::CalloutSpot s[sp::kCalloutSpotsMost];
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),true,s)==sp::kMechCallouts,"a mech: six callouts");
    Expect(!std::wcsncmp(askedCallouts,L"OBJECT\\EDF6VC_LO_MECH_",22),"its loaded variant's callouts asked for");
    int tags[sp::kCalloutSpotsMost];
    for(int k=0;k<sp::kMechCallouts;++k){tags[k]=sp::CalloutTagOf(sp::kCalloutRow[k]);Expect(s[k].item==sp::kCalloutRow[k],"a mech callout's row");}
    ExpectPlaced(s,sp::kMechCallouts,tags,"a mech's callouts placed by its model");
    for(int k=0;k<sp::kMechCallouts;++k){
        ar::Pos at{0,mech,0,0};
        Expect(page.Click(at,(s[k].box.x0+s[k].box.x1)/2,(s[k].box.y0+s[k].box.y1)/2) && at.item==s[k].item,"a placed callout picks its row");
    }
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),false,s)==sp::kMechCallouts && !s[0].anchored &&
           s[0].box.x0==sp::SchematicCallout(0).x0 && s[3].box.y0==sp::SchematicCallout(3).y0,"not shown: schematic");
    fakeCallouts.have[mc::kCore]=false;
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),true,s)==sp::kMechCallouts && !s[5].anchored &&
           s[5].box.y0==sp::SchematicCallout(5).y0,"a point missing: schematic");
    fakeCallouts.have[mc::kCore]=true;
    fakePlacedOk=false;
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),true,s)==sp::kMechCallouts && !s[1].anchored,"not drawn this frame: schematic");
    fakePlacedOk=true;fakeCalloutsOk=false;
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),true,s)==sp::kMechCallouts && !s[2].anchored,"no callouts file: schematic");
    fakeCalloutsOk=true;
    // drawn: a leader and a dot each
    {
        ar::Layer layer;
        static_cast<const ar::Page&>(page).Draw(ar::Pos{0,mech,rm::kMechRowCore,0},0,&layer);
        Expect(layer.quads.dropped==0 && layer.quads.n>=6*6,"the callouts drawn: boxes, frames, leaders, dots");
    }
    // a jet: one callout a pylon, its item
    const int jet=RowOf(page,L"FIGHTER");
    page.Activate(ar::Pos{0,jet,0,0});
    for(int i=0;i<3;++i)page.Activate(ar::Pos{0,jet,page.Items(ar::Pos{0,jet,0,0})-2,0});
    Expect(UnitOf(page,jet).vehicle.count==3,"three pylons");
    Set(mc::kPylon0,0.f,0.2f,0.f);Set(mc::kPylon0+1,3.f,0.6f,0.f);Set(mc::kPylon0+2,-3.f,0.6f,0.f);
    Expect(sp::CalloutSpots(model.env,UnitOf(page,jet),true,s)==3,"a jet: a callout a pylon");
    for(int k=0;k<3;++k){tags[k]=mc::kPylon0+k;Expect(s[k].item==k+1 && sp::VehiclePage::ItemOf(UnitOf(page,jet),s[k].item).kind==sp::It::pylon,"a pylon callout's item");}
    ExpectPlaced(s,3,tags,"a jet's callouts placed by its model");
    for(int k=0;k<3;++k){
        ar::Pos at{0,jet,0,0};
        Expect(page.Click(at,(s[k].box.x0+s[k].box.x1)/2,(s[k].box.y0+s[k].box.y1)/2) && at.item==k+1,"a pylon callout picks its pylon");
    }
    fakeCallouts.have[mc::kPylon0+2]=false;
    Expect(sp::CalloutSpots(model.env,UnitOf(page,jet),true,s)==0,"a pylon's point missing: listed instead");
    Expect(sp::CalloutSpots(model.env,UnitOf(page,jet),false,s)==0,"not shown: listed");
    // a tank: none
    const int tank=RowOf(page,L"TANK_CREWED");
    page.Activate(ar::Pos{0,tank,0,0});
    page.Activate(ar::Pos{0,tank,page.Items(ar::Pos{0,tank,0,0})-2,0});
    Expect(sp::CalloutSpots(model.env,UnitOf(page,tank),true,s)==0,"a tank: no callouts");
}

// Random edits on both pages: every state one the parsers take back, the cursor maps never out of range.
void RandomWalk() {
    Fresh(true,true);
    sp::SquadPage squads;sp::VehiclePage vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    sp::UnitsPage* pages[]={&squads,&vehicles};
    std::mt19937 rng(1124);
    for(int step=0;step<20000;++step){
        sp::UnitsPage& page=*pages[rng()%2];
        ar::Pos p;
        p.row=static_cast<int>(rng()%static_cast<unsigned>(page.Rows(0)));
        const int items=page.Items(p);
        p.item=items>0 ? static_cast<int>(rng()%static_cast<unsigned>(items)) : 0;
        const int fields=page.Fields(p);
        p.field=fields>0 ? static_cast<int>(rng()%static_cast<unsigned>(fields)) : 0;
        ar::Line l;page.ItemLine(p,&l);
        if(fields>0)page.FieldLine(p,&l);
        switch(rng()%4){
        case 0:page.Step(p,1);break;
        case 1:page.Step(p,-1);break;
        default:page.Activate(p);break;
        }
        page.Hole(p,nullptr);
        if(step%500==0)Expect(rm::CollectSave(model.menu,&model.set),"random edits read back");
    }
    Expect(rm::CollectSave(model.menu,&model.set),"random edits read back at the end");
    Expect(squads.Commit(nullptr,0) && vehicles.Commit(nullptr,0) && !squads.Pending() && !vehicles.Pending(),"and save");
}

// The squad side by side (room_preview.h ShowSquad): the cursor's squad tab, a ring under each, a click picks one.
void SquadSideBySide() {
    namespace rp=crew::roompreview;
    Fresh(true);
    sp::SquadPage squads;sp::VehiclePage vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    const int s=RowOf(squads,L"SQUAD");
    rp::PreviewSpec out[rp::kSquadMost]{};
    Expect(squads.SquadOf(ar::Pos{0,s,0,0},out)==0,"the own load: no squad");
    squads.Activate(ar::Pos{0,s,0,0});
    Expect(squads.SquadOf(ar::Pos{0,s,0,0},out)==1 && squads.SquadSlot(ar::Pos{0,s,0,0})==0,"one soldier: one model");
    for(int i=0;i<5;++i)squads.Activate(ar::Pos{0,s,squads.Items(ar::Pos{0,s,0,0})-2,0});
    const rm::Unit& u=UnitOf(squads,s);
    Expect(u.squad.count==6,"six soldiers");
    Expect(squads.SquadOf(ar::Pos{0,s,2,0},out)==4 && squads.SquadSlot(ar::Pos{0,s,2,0})==2,"the first tab: four, the third in column 3");
    Expect(out[0].leader && !out[1].leader && !out[3].leader,"its first a leader");
    bool same=true;
    for(int k=0;k<4;++k)same=same && out[k].kind==u.squad.kind[k] && out[k].look.primary==u.squad.look[k].primary;
    Expect(same,"each soldier's kind and colours, left to right");
    Expect(squads.SquadOf(ar::Pos{0,s,5,0},out)==2 && out[0].leader && out[1].kind==u.squad.kind[5],
           "the second tab: the two there are, its first a leader");
    Expect(squads.SquadOf(ar::Pos{0,s,6,0},out)==0,"the add line: no squad");
    Expect(vehicles.SquadOf(ar::Pos{0,0,0,0},out)==0,"the vehicle page: never a squad");
    // a click on a soldier's column picks him (in the tab shown); the tabs and view buttons keep theirs
    const rp::ViewRect view=sp::ViewRectOf();
    const float midY=view.y+view.h*0.5f;
    for(int k=0;k<4;++k){
        const rp::ViewRect col=rp::SquadRectOf(view,4,k);
        ar::Pos c{0,s,1,3};
        Expect(squads.Click(c,col.x+col.w*0.5f,midY) && c.item==k && c.field==0,"a column picks its soldier");
    }
    ar::Pos second{0,s,5,0};
    const rp::ViewRect left=rp::SquadRectOf(view,2,0);
    Expect(squads.Click(second,left.x+left.w*0.5f,midY) && second.item==4,"in the second tab: soldier 5");
    const skin::Rect t=sp::SquadTab(1);
    ar::Pos tab{0,s,2,0};
    Expect(squads.Click(tab,(t.x0+t.x1)/2,(t.y0+t.y1)/2) && tab.item==4,"a squad tab still picks its squad");
    model.env.previewOn=false;
    ar::Pos off{0,s,1,0};
    Expect(!squads.Click(off,view.x+view.w*0.1f,midY) && off.item==1,"preview off: no columns to click");
    model.env.previewOn=true;
    // the rings: one orange under the selected soldier, dim under the other three, each in its column
    ar::Page* pages[]={&squads,&vehicles};
    ar::State st;ar::Presets ps;ar::Words w;
    ar::Open(st,ar::Input{},0);
    st.pos=ar::Pos{0,s,2,0};st.column=1;
    ar::Build(st,pages,2,ps,w,&built);
    const ar::Layer& base=built.layer[0];
    int orange=0,dim=0;
    float orangeX0=1e9f,orangeX1=-1e9f;
    for(int i=base.holeQuads;i<base.quads.n;++i){
        const auto& q=base.quads.q[i];
        if(q.argb[0]==sp::kRingOther)++dim;
        if(q.argb[0]==sp::kRing && sp::kView.Contains(q.xy[0][0],q.xy[0][1]) && q.xy[0][1]>midY){
            ++orange;orangeX0=q.xy[0][0]<orangeX0 ? q.xy[0][0] : orangeX0;orangeX1=q.xy[0][0]>orangeX1 ? q.xy[0][0] : orangeX1;
        }
    }
    const rp::ViewRect third=rp::SquadRectOf(view,4,2);
    Expect(dim==3*24,"three dim rings");
    Expect(orange==24 && orangeX0>=third.x && orangeX1<=third.x+third.w,"the orange ring under the third soldier's column");
    Expect(!HasText(base,hudtext::Tr(Tx::spOnlySelected)),"the squad shown: no 'only the selected one' note");
    Expect(base.quads.dropped==0 && base.droppedTexts==0,"nothing dropped");
}

// A squad that comes with a vehicle (a call with seats whose key is a vehicle's: its vehicle unit has the same key; none
// of the stock catalog's is, so a menu of its own) shows the vehicle as 载具编成 does, until a soldier is focused in the
// soldier list or his fields; a squad without one shows its soldiers.
void SquadVehicle() {
    namespace rp=crew::roompreview;
    Fresh(true);
    static constexpr rm::UnitSpec kSpecs[]={{L"SQUAD",L"squad",12},{L"TANK_CREWED",L"tank and riders",4,true}};
    loaded=rm::Menu{};
    rm::Load(loaded,kSpecs,2,&NoIni,nullptr);
    sp::Bind(model,&loaded);
    model.env.previewOn=true;
    sp::SquadPage squads;sp::VehiclePage vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    const int s=RowOf(squads,L"TANK_CREWED"),v=RowOf(vehicles,L"TANK_CREWED"),plain=RowOf(squads,L"SQUAD");
    Expect(s>=0 && v>=0,"the tank with riders: a squad and a vehicle");
    Expect(sp::LinkedVehicle(model.menu,UnitOf(squads,s))==vehicles.UnitIndex(v),"linked by the key");
    Expect(sp::LinkedVehicle(model.menu,UnitOf(squads,plain))<0,"the infantry squad: no vehicle");
    Expect(sp::LinkedVehicle(model.menu,UnitOf(vehicles,v))<0,"a vehicle unit links nothing");
    squads.Activate(ar::Pos{0,s,0,0});   // a soldier for the squad
    Expect(UnitOf(squads,s).squad.count>=1,"the riders have a soldier");
    rp::PreviewSpec want{},got{},out[rp::kSquadMost]{};
    skin::Rect hole{};
    Expect(vehicles.PreviewOf(ar::Pos{0,v,0,0},&want) && want.body!=VehicleBody::none,"the vehicle page shows it");
    // the unit list focused: the vehicle, no squad, no soldier to pick
    squads.Relocate(nullptr,0);
    Expect(squads.VehicleShown(ar::Pos{0,s,0,0})!=nullptr,"the unit list: the vehicle");
    Expect(squads.PreviewOf(ar::Pos{0,s,0,0},&got) && got.body==want.body && got.load.On()==want.load.On(),
           "the same model as the vehicle page");
    Expect(squads.Hole(ar::Pos{0,s,0,0},&hole) && squads.SquadOf(ar::Pos{0,s,0,0},out)==0,"shown alone");
    // a soldier focused: him
    squads.Relocate(nullptr,1);
    Expect(!squads.VehicleShown(ar::Pos{0,s,0,0}) && squads.PreviewOf(ar::Pos{0,s,0,0},&got) &&
           got.body==VehicleBody::none && got.kind==UnitOf(squads,s).squad.kind[0],"the soldier list: the soldier");
    squads.Relocate(nullptr,2);
    Expect(!squads.VehicleShown(ar::Pos{0,s,0,1}),"his fields: the soldier");
    // the add line in the soldier list: not a soldier, the vehicle
    const int add=UnitOf(squads,s).squad.count;
    squads.Relocate(nullptr,1);
    Expect(squads.VehicleShown(ar::Pos{0,s,add,0}) && squads.PreviewOf(ar::Pos{0,s,add,0},&got) && got.body==want.body,
           "the add line: the vehicle");
    // its file not generated: nothing shown, the box says so
    squads.Relocate(nullptr,0);
    model.env.fileThere=[](const wchar_t*) noexcept {return false;};
    Expect(!squads.Hole(ar::Pos{0,s,0,0},&hole) && !squads.PreviewOf(ar::Pos{0,s,0,0},nullptr),"no file: no model");
    model.env.fileThere=nullptr;
    // the infantry squad: its soldier in the unit list as before
    squads.Activate(ar::Pos{0,plain,0,0});
    Expect(!squads.VehicleShown(ar::Pos{0,plain,0,0}) && squads.PreviewOf(ar::Pos{0,plain,0,0},&got) &&
           got.body==VehicleBody::none,"no vehicle: the soldier");
}

// 自由 by hand: a drag from inside the viewport turns it, the wheel over it zooms (and is taken), the stick turns it (and
// is taken); not on another preset, not without a model, not from the view's buttons; back on 自由 the view as left.
crew::roompreview::Matrix4 drawnWith;
void LookRound() {
    namespace rp=crew::roompreview;
    Fresh(true);
    sp::SquadPage squads;
    squads.Bind(&model);
    const int s=RowOf(squads,L"SQUAD");
    squads.Activate(ar::Pos{0,s,0,0});
    const ar::Pos at{0,s,0,0};
    // the view drew the model turned 0.5
    drawnWith=rp::Place(sp::ViewRectOf(),rp::kCameraPresets[1],rp::ModelFrame{},0.f,16.f/9.f);
    {
        rp::ViewCamera c=rp::kCameraPresets[1];c.yaw=0.5f;
        drawnWith=rp::Place(sp::ViewRectOf(),c,rp::ModelFrame{},0.f,16.f/9.f);
    }
    model.env.placed=[](rp::Matrix4* m,float* aspect) noexcept {*m=drawnWith;*aspect=16.f/9.f;return true;};
    Expect(squads.Camera().followStand,"untouched: the free preset");
    ar::Input in;
    in.pointer=true;in.x=900;in.y=300;
    Expect(squads.Look(at,1,in)==0,"hovering: nothing taken");
    in.held[ar::kMouseLeft]=true;
    squads.Look(at,1,in);   // pressed inside the view
    in.x=950;in.y=290;
    squads.Look(at,1,in);
    rp::ViewCamera c=squads.Camera();
    Expect(!c.followStand && std::fabs(c.yaw-(0.5f+50*rp::kLookRadPerUnit))<1e-3f &&
           std::fabs(c.pitch-(rp::kCameraPresets[0].pitch-10*rp::kLookRadPerUnit))<1e-3f,"dragged: turned from where it was drawn");
    in.held[ar::kMouseLeft]=false;
    squads.Look(at,1,in);
    in.x=1000;
    squads.Look(at,1,in);
    Expect(std::fabs(squads.Camera().yaw-c.yaw)<1e-6f,"released: no more turning");
    // a press on a view button does not drag
    const skin::Rect b=sp::CamButton(2);
    in.x=(b.x0+b.x1)/2;in.y=(b.y0+b.y1)/2;in.held[ar::kMouseLeft]=true;
    squads.Look(at,1,in);
    in.x-=60;
    squads.Look(at,1,in);
    in.held[ar::kMouseLeft]=false;squads.Look(at,1,in);
    Expect(std::fabs(squads.Camera().yaw-c.yaw)<1e-6f,"from a view button: no drag");
    // the wheel over the view: zoom, taken; outside: left to the list
    in.x=900;in.y=300;in.wheel=1;
    Expect(squads.Look(at,1,in)==ar::kLookWheel && squads.Camera().distance<c.distance,"the wheel over the view zooms");
    in.x=200;
    Expect(squads.Look(at,1,in)==0,"the wheel elsewhere: the list's");
    in.wheel=0;
    // the stick: turns, taken
    in.lookX=1.f;in.dt=0.05f;
    const float before=squads.Camera().yaw;
    Expect(squads.Look(at,1,in)==ar::kLookStick && std::fabs(squads.Camera().yaw-(before+rp::kLookStickRad*0.05f))<1e-3f,
           "the stick turns it");
    in.lookX=0;
    const rp::ViewCamera left=squads.Camera();
    // another preset: as it always was, nothing taken; back on 自由 the view as left
    squads.Cycle(at,1);
    in.lookX=1.f;in.wheel=1;
    Expect(squads.Look(at,1,in)==0,"正面: nothing taken");
    const rp::ViewCamera front=squads.Camera();
    Expect(front.yaw==rp::kCameraPresets[1].yaw && front.distance==rp::kCameraPresets[1].distance,"正面 as it was");
    squads.Cycle(at,-1);
    in.lookX=0;in.wheel=0;
    Expect(squads.Camera().yaw==left.yaw && squads.Camera().distance==left.distance && !squads.Camera().followStand,
           "back on 自由: the view left");
    // no model (the add line): nothing taken
    in.lookX=1.f;
    Expect(squads.Look(ar::Pos{0,s,1,0},1,in)==0,"no model: the stick left alone");
    model.env.placed=nullptr;
}
}  // namespace

int main() {
    Rows();
    SquadEdits();
    Saving();
    Vehicles();
    Viewport();
    InBuild();
    Callouts();
    SquadSideBySide();
    SquadVehicle();
    LookRound();
    RandomWalk();
    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("support_pages: all passed\n");
    return 0;
}
