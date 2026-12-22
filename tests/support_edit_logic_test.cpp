// 整备's support edits (src/support_edit_logic.h): rows and items of the default units, every edit through
// room_menu.h's editors (each one a value its parser takes back), each editor saving only its own units, the preview
// specs the 3D shows (PreviewOf / SquadOf), the callouts (src/menu_callouts.h: the file, the stacking; placed on the
// model or schematic), the host's rule text, and the drawer's Viewport (its camera and hand-turned 自由). What the
// drawers draw is checked by squad_view_logic_test.cpp / hardpoint_view_logic_test.cpp.
#include "../src/support_edit_logic.h"
#include "../src/room_dialog_logic.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <random>
#include <string>
#include <vector>

namespace {
namespace ar=crew::armory;
namespace rm=crew::roommenu;
namespace sp=crew::supportpages;
namespace rp=crew::roompreview;
namespace mc=crew::menucallouts;
namespace skin=crew::armory::skin;
using hudtext::Tx;
using crew::SupportWeapon;using crew::VehicleBody;using crew::kMechFields;

const skin::Rect kView{600,100,1560,640};   // a drawer's 3D panel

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
int RowOf(const sp::Units& page,const wchar_t* key) {
    for(int r=0;r<page.Rows();++r){
        const int i=page.UnitIndex(r);
        if(i>=0 && model.menu.unit[i].key && std::wcscmp(model.menu.unit[i].key,key)==0)return r;
    }
    return -1;
}
const rm::Unit& UnitOf(const sp::Units& page,int row) { return model.menu.unit[page.UnitIndex(row)]; }
template<class E> ar::Line LineOf(const E& p,const ar::Pos& at,int column) {
    ar::Line l;
    if(column==1)p.ItemLine(at,&l);else p.FieldLine(at,&l);
    return l;
}

void Rows() {
    Fresh();
    sp::SquadEdit squads;sp::VehicleEdit vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    int nSquad=0,nOther=0;
    for(int i=0;i<model.menu.unitCount;++i)(rm::IsSquad(model.menu.unit[i]) ? nSquad : nOther)++;
    Expect(squads.Rows()==nSquad && nSquad>0,"the squad editor lists every squad");
    Expect(vehicles.Rows()==nOther && nOther>0,"the vehicle editor lists every vehicle, the mech and the crews");
    Expect(RowOf(vehicles,L"OWN_MECH")>=0,"the mech is in the vehicle list");
    Expect(!squads.Pending() && !vehicles.Pending(),"nothing edited yet");
    for(int r=0;r<squads.Rows();++r){
        ar::Line l;squads.RowLine(r,&l);
        Expect(l.label[0]!=0,"a squad row is named");
    }
}

void SquadEdits() {
    Fresh();
    sp::SquadEdit page;page.Bind(&model);
    const int row=RowOf(page,L"SQUAD");
    ar::Pos p{0,row,0,0};
    Expect(page.Items(p)==3,"an empty squad: its own load, add, reset");
    Expect(page.Fields(p)==0,"the own-load line has no fields (confirm adds)");
    Expect(LineOf(page,ar::Pos{0,row,2,0},1).dim,"reset is grey on a stock squad");
    Expect(page.Activate(p),"confirm on the own load adds a soldier");
    Expect(UnitOf(page,row).squad.count==1 && page.Pending(),"one soldier, the editor dirty");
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
    Expect(rm::CollectSave(model.menu,&model.set),"every squad edit reads back");
}

void ExpandedCatalogSave() {
    constexpr int squadsInCatalog=140;
    std::vector<std::wstring> keys;
    std::vector<rm::UnitSpec> specs;
    keys.reserve(squadsInCatalog);
    for(int i=0;i<squadsInCatalog;++i){
        keys.push_back(L"SQUAD_"+std::to_wstring(i));
        specs.push_back({keys.back().c_str(),keys.back().c_str(),4,false});
    }
    specs.push_back({L"OWN_MECH",L"Mech",0,false});
    rm::Load(loaded,specs.data(),static_cast<int>(specs.size()),&NoIni,nullptr);
    sp::Bind(model,&loaded);
    model.saver=&FakeSaver;savedMenu=&model.menu;saved=Saved{};
    sp::SquadEdit squads;sp::VehicleEdit vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    Expect(squads.Rows()==squadsInCatalog && vehicles.UnitIndex(0)==squadsInCatalog,"both drawers include the full catalog");
    model.env.rule[vehicles.UnitIndex(0)]=sp::HostRule{true,false,120,3000};
    Expect(vehicles.RuleOfRow(0).price==3000,"the last vehicle has its own call rule");
    for(int i=0;i<squads.Rows();++i)squads.Activate(ar::Pos{0,i,0,0});
    vehicles.Step(ar::Pos{0,0,rm::kMechRowFrame,0},1);
    wchar_t why[ar::kTextMost]{};
    saved.fail=true;
    Expect(!squads.Commit(why,ar::kTextMost) && squads.Pending() && vehicles.Pending(),"failed large save retains both drawers' edits");
    saved=Saved{};
    Expect(squads.Commit(why,ar::kTextMost) && saved.calls==1 && saved.items==squadsInCatalog &&
           saved.squadOnly && !squads.Pending() && vehicles.Pending(),"all 140 squads saved together, leaving the mech pending");
    saved=Saved{};
    Expect(vehicles.Commit(why,ar::kTextMost) && saved.items==1 && saved.vehicleOnly && !vehicles.Pending(),"the mech after the last squad saves");
}

void Saving() {
    Fresh();
    sp::SquadEdit squads;sp::VehicleEdit vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    const int s=RowOf(squads,L"SQUAD"),v=RowOf(vehicles,L"FIGHTER");
    squads.Activate(ar::Pos{0,s,0,0});
    vehicles.DeletePylon(ar::Pos{0,v,1,0});
    Expect(squads.Pending() && vehicles.Pending(),"both editors edited");
    wchar_t why[ar::kTextMost]{};
    Expect(squads.Commit(why,ar::kTextMost),"the squad editor saves");
    Expect(saved.calls==1 && saved.items==1 && saved.squadOnly,"only the squad editor's unit was written");
    Expect(!squads.Pending() && vehicles.Pending(),"the vehicle editor's edit stays");
    Expect(squads.Commit(why,ar::kTextMost) && saved.calls==1,"nothing to save: the saver not called");
    saved.fail=true;
    Expect(!vehicles.Commit(why,ar::kTextMost),"a failing saver: not committed");
    Expect(std::wcsstr(why,L"disk full")!=nullptr,"the saver's reason is shown");
    Expect(vehicles.Pending(),"still dirty after a failed save");
    saved.fail=false;saved.squadOnly=saved.vehicleOnly=true;
    Expect(vehicles.Commit(nullptr,0),"a commit without a reason buffer (the screen lost its input)");
    Expect(saved.vehicleOnly && !vehicles.Pending(),"the vehicle editor wrote its own unit");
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
    sp::VehicleEdit page;page.Bind(&model);
    // a jet
    const int jet=RowOf(page,L"FIGHTER");
    ar::Pos p{0,jet,0,0};
    Expect(rm::AtDefault(UnitOf(page,jet)) && UnitOf(page,jet).vehicle.count>0 && !sp::VehicleEdit::CanReset(UnitOf(page,jet)),
           "an unset jet: its default pylons, nothing to reset");
    Expect(sp::VehicleEdit::ItemOf(UnitOf(page,jet),0).kind==sp::It::gun && page.Fields(p)==0,"its guns row first");
    while(UnitOf(page,jet).vehicle.count>0)if(!page.DeletePylon(ar::Pos{0,jet,1,0})){Expect(false,"every pylon comes off");break;}
    Expect(sp::VehicleEdit::CanReset(UnitOf(page,jet)) && UnitOf(page,jet).vehicle.On(),"emptied by hand: not the default");
    const int addAt=page.Items(p)-2;   // ＋添加挂架 before 恢复默认 (after the crew)
    Expect(sp::VehicleEdit::ItemOf(UnitOf(page,jet),addAt).kind==sp::It::addPylon,"the add pylon line");
    Expect(page.Activate(ar::Pos{0,jet,addAt,0}) && UnitOf(page,jet).vehicle.count==1,"a pylon added");
    ar::Pos pylon{0,jet,1,0};
    Expect(sp::VehicleEdit::ItemOf(UnitOf(page,jet),1).kind==sp::It::pylon && page.Fields(pylon)==4,"a pylon: 挂载 弹数 开火键 移除");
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
    ar::Pos gun{0,tank,0,0};
    Expect(page.Fields(gun)==1,"the tank's main gun steps");
    const bool ap=UnitOf(page,tank).vehicle.apGun;
    Expect(page.Step(gun,1) && UnitOf(page,tank).vehicle.apGun!=ap,"HE / AP");
    while(UnitOf(page,tank).vehicle.count>0)if(!page.DeletePylon(ar::Pos{0,tank,1,0})){Expect(false,"the rounds come off");break;}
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
    Expect(sp::VehicleEdit::ItemOf(UnitOf(page,tank),crewAt).kind==sp::It::crew,"the crew's colours");
    ar::Pos crewPrimary{0,tank,crewAt,0};
    Expect(page.Step(crewPrimary,1) && UnitOf(page,tank).crew.set,"the crew's colour steps");
    // the mech
    const int mech=RowOf(page,L"OWN_MECH");
    ar::Pos m{0,mech,0,0};
    Expect(rm::AtDefault(UnitOf(page,mech)),"an unset mech: its default");
    Expect(page.Items(m)==kMechFields+1,"a mech: request, frame, four slots, core, reset");
    for(int r=0;r<kMechFields;++r)
        Expect(sp::VehicleEdit::ItemOf(UnitOf(page,mech),r).kind==sp::It::mech && page.Fields(ar::Pos{0,mech,r,0})==1,"a mech row");
    const int frame=UnitOf(page,mech).vehicle.mech.frame;
    page.Step(ar::Pos{0,mech,rm::kMechRowFrame,0},1);
    Expect(UnitOf(page,mech).vehicle.mech.frame!=frame,"the frame steps");
    Expect(rm::CollectSave(model.menu,&model.set),"every vehicle edit reads back");
    // reset
    const int resetAt=page.Items(m)-1;
    Expect(page.Activate(ar::Pos{0,mech,resetAt,0}) && rm::AtDefault(UnitOf(page,mech)),"reset: the default mech");
    Expect(!page.Activate(ar::Pos{0,mech,resetAt,0}),"already the default: nothing to reset");
    // the ground vehicle and the crawler: the mech's seven rows (request, hull, four slots, engine), no callouts, no pylons
    for(const wchar_t* key:{L"OWN_GROUND",L"OWN_CRAWLER"}) {
        const int gr=RowOf(page,key);
        Expect(gr>=0,"the body is in the vehicle list");
        if(gr<0)continue;
        ar::Pos g{0,gr,0,0};
        const rm::Unit& gu=UnitOf(page,gr);
        int there=0;
        for(int r=0;r<rm::kPartsFields;++r)there+=rm::PartsRowThere(gu.vehicle,r);
        Expect(rm::AtDefault(gu) && page.Items(g)==there+1 && (gu.body!=VehicleBody::crawler || there==rm::kPartsFields-1),
               "the default; request, hull, the slots its hull has (the crawler no fourth), engine, reset");
        bool kinds=true;
        for(int i=0;i<there;++i)
            kinds=kinds && sp::VehicleEdit::ItemOf(gu,i).kind==sp::It::mech && page.Fields(ar::Pos{0,gr,i,0})==1;
        Expect(kinds,"every row an item of one field");
        bool named=true;
        for(int i=0;i<there;++i) {
            const int r=sp::VehicleEdit::ItemOf(gu,i).row;
            const ar::Line l=LineOf(page,ar::Pos{0,gr,i,0},1);
            named=named && !std::wcscmp(l.label,crew::roomdialog::PartsRowName(gu.body,r)) && l.value[0];
            const ar::Line f=LineOf(page,ar::Pos{0,gr,i,0},2);
            named=named && !std::wcscmp(f.label,crew::roomdialog::PartsRowName(gu.body,r)) && f.steps && f.value[0];
        }
        Expect(named,"each row's line and field name the row and its value");
        const int hull=gu.vehicle.ground.hull;
        const bool stepped=page.Step(ar::Pos{0,gr,rm::kPartsRowHull,0},1);
        Expect(stepped==(gu.vehicle.ground.hull!=hull) && GroundValid(gu.vehicle.ground,GroundFamilyOfBody(gu.body)),"the hull steps, still valid");
        Expect(!page.Step(ar::Pos{0,gr,page.Items(g)-1,0},1),"reset is no stepper");
        sp::CalloutSpot cs[sp::kCalloutSpotsMost];
        Expect(sp::CalloutSpots(model.env,gu,true,cs,kView)==0 && sp::CalloutSpots(model.env,gu,false,cs,kView)==0,"no callouts (no callouts file)");
        Expect(rm::CollectSave(model.menu,&model.set),"every edit reads back");
        Expect(page.Activate(ar::Pos{0,gr,page.Items(g)-1,0})==true && rm::AtDefault(gu),"reset: the default body");
    }
}
// The lists of what a slot can hold (2026-12-22 「没有装备可以换」): the whole family with what each needs; picking one above
// the build's request moves the build; what the player does not own is there, grey, with the reason.
void Lists() {
    Fresh();
    sp::VehicleEdit page;page.Bind(&model);
    const int cr=RowOf(page,L"OWN_CRAWLER");
    const ar::Pos arm{0,cr,rm::kPartsRowSlot,0};
    std::vector<sp::Choice> all;
    page.Choices(arm,&all);
    int current=0,moves=0;
    for(const sp::Choice& c:all){current+=c.current;moves+=c.request>=0;Expect(c.usable && c.name[0],"every weapon there and named");}
    Expect(all.size()>=6 && current==1 && moves>=5,"the crawler's right arm: the whole family, one of them on it");
    const crew::GroundLoadout was=UnitOf(page,cr).vehicle.ground;
    for(const sp::Choice& c:all)if(c.request>=0){Expect(page.Pick(arm,c),"one above the request is put on");break;}
    Expect(UnitOf(page,cr).vehicle.ground.request!=was.request && UnitOf(page,cr).vehicle.ground.weapon[0]>=0 &&
           crew::GroundWeaponIn(UnitOf(page,cr).vehicle.ground,1)==crew::GroundWeaponIn(was,1),"the build moved up, its other arm kept");
    Expect(rm::CollectSave(model.menu,&model.set),"it reads back");
    Fresh();
    page.Bind(&model);
    model.env.hasRequest=[](VehicleBody,int) noexcept {return false;};
    page.Choices(arm,&all);
    int grey=0;
    for(const sp::Choice& c:all){grey+=!c.usable;if(!c.usable)Expect(c.note[0] && !page.Pick(arm,c),"not owned: said so, not put on");}
    Expect(grey>=5,"nothing owned: the higher ones grey");
    model.env.hasRequest=nullptr;
    const int jet=RowOf(page,L"STRIKE");
    page.Choices(ar::Pos{0,jet,1,0},&all);
    Expect(all.size()>=6 && page.DuplicatePylon(ar::Pos{0,jet,1,0}),"a pylon: every store; copied");
}

// What the 3D shows: the soldier, the vehicle's unified file, the crew's soldier.
void PreviewSpecs() {
    Fresh(false);
    sp::SquadEdit squads;sp::VehicleEdit vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    const int s=RowOf(squads,L"SQUAD");
    squads.Activate(ar::Pos{0,s,0,0});
    rp::PreviewSpec spec{};
    Expect(squads.PreviewOf(ar::Pos{0,s,0,0},&spec) && spec.leader && spec.body==VehicleBody::none,"the soldier, a leader");
    Expect(!squads.PreviewOf(ar::Pos{0,s,1,0},&spec),"the add line: no model");
    const int jet=RowOf(vehicles,L"FIGHTER"),tank=RowOf(vehicles,L"TANK_CREWED"),mech=RowOf(vehicles,L"OWN_MECH");
    Expect(vehicles.PreviewOf(ar::Pos{0,jet,0,0},&spec) && spec.body!=VehicleBody::none,"a jet: its unified model");
    Expect(vehicles.PreviewOf(ar::Pos{0,tank,0,0},&spec) && spec.body==VehicleBody::tank && spec.load.On(),
           "the tank with its default rounds: its variant");
    Expect(vehicles.PreviewOf(ar::Pos{0,mech,0,0},&spec) && spec.body==VehicleBody::mech,"the mech: its unified base");
    // A file not there (a loadout edited, not generated yet): no model.
    static const wchar_t* asked=nullptr;
    model.env.fileThere=[](const wchar_t* f) noexcept {asked=f;return false;};
    Expect(!vehicles.PreviewOf(ar::Pos{0,tank,0,0},&spec) && asked && !std::wcscmp(asked,L"OBJECT\\V505_TANK_MISSION.SGO"),
           "neither the variant nor the base in Mods: no model");
    model.env.fileThere=nullptr;
    const int crewAt=vehicles.Items(ar::Pos{0,tank,0,0})-3;   // stock line, crew, add, reset
    Expect(sp::VehicleEdit::ItemOf(UnitOf(vehicles,tank),crewAt).kind==sp::It::crew,"the tank's crew row");
    Expect(vehicles.PreviewOf(ar::Pos{0,tank,crewAt,0},&spec),"its crew is a soldier: shown");
}

// The host's rules for a call, online (RuleText): disabled, its pt and price; the guest waiting for the host's word.
void Rules() {
    Fresh(true,true);
    sp::SquadEdit squads;
    squads.Bind(&model);
    const int s=RowOf(squads,L"SQUAD");
    model.env.rule[squads.UnitIndex(s)]=sp::HostRule{true,false,120,3000};
    model.env.host=false;
    ar::Line row;squads.RowLine(s,&row);
    Expect(row.dim,"online: a unit the host disabled is grey");
    wchar_t pt[ar::kTextMost],line[ar::kTextMost],got[ar::kTextMost];
    _snwprintf_s(pt,_TRUNCATE,hudtext::Tr(Tx::spRulePt),120u,3000);
    _snwprintf_s(line,_TRUNCATE,L"%ls  %ls",hudtext::Tr(Tx::spRuleOff),pt);
    bool refused=false;
    sp::RuleText(model.env,squads.RuleOfRow(s),got,ar::kTextMost,&refused);
    Expect(!std::wcscmp(got,line) && refused,"the host's rule: disabled, its pt and price");
    sp::RuleText(model.env,sp::HostRule{true,true,5,7},got,ar::kTextMost,&refused);
    Expect(!refused && !std::wcsncmp(got,hudtext::Tr(Tx::spRuleOn),std::wcslen(hudtext::Tr(Tx::spRuleOn))),"an enabled call: on");
    sp::RuleText(model.env,sp::HostRule{},got,ar::kTextMost,&refused);
    Expect(!refused && !std::wcscmp(got,hudtext::Tr(Tx::spRuleUnlisted)),"not in the catalog");
    // Before the host's word arrived: the panel waits, nothing greyed by a rule not known.
    model.env.rulesKnown=false;
    sp::RuleText(model.env,squads.RuleOfRow(s),got,ar::kTextMost,&refused);
    ar::Line waiting;squads.RowLine(s,&waiting);
    Expect(!std::wcscmp(got,hudtext::Tr(Tx::spRuleWaiting)) && !refused && !waiting.dim,
           "a guest without the host's rules yet: waiting, not this machine's");
    model.env.rulesKnown=true;
}

// The viewport's view buttons and the schematic callout boxes' places.
void ViewportParts() {
    sp::Viewport v;v.Place(kView);
    Expect(v.CameraIndex()==0,"the free view first");
    for(int k=0;k<rp::kCameraPresetCount;++k){
        const skin::Rect b=v.CameraAt(k);
        Expect(b.x0>=kView.x0 && b.x1<=kView.x1 && b.y0>=v.area.y1 && b.y1<=kView.y1,"a view button in the frame, under the model: nothing over anything");
    }
    v.SetCamera(3);
    Expect(v.CameraIndex()==3,"a view button picks its view");
    v.Cycle(1);v.Cycle(1);
    Expect(v.CameraIndex()==(3+2)%rp::kCameraPresetCount,"cycling moves the view");
    v.SetCamera(0);
    v.Cycle(-1);
    Expect(v.CameraIndex()==rp::kCameraPresetCount-1,"cycling back wraps");
    const rp::ViewRect r=v.AreaRect();
    Expect(r.x==v.area.x0 && r.y==v.area.y0 && r.w==v.area.W() && r.h==v.area.H(),"the area as the runtime places the model");
    for(int k=0;k<sp::kMechCallouts;++k){
        const skin::Rect c=sp::SchematicCallout(k,v.area);
        Expect(c.x0>=v.area.x0 && c.x1<=v.area.x1 && c.y0>=v.area.y0 && c.y1<=v.area.y1,"a callout inside the viewport");
    }
}

// The callouts file (menu_callouts.h) and the boxes placed by the model (CalloutSpots).
bool ParseText(const char* t,mc::Callouts* c) { return mc::Parse(t,std::strlen(t),c); }
mc::Callouts fakeCallouts;
bool fakePlacedOk=true,fakeCalloutsOk=true;
wchar_t askedCallouts[96];
bool FakePlaced(rp::Matrix4* m,float* aspect) noexcept {
    if(!fakePlacedOk)return false;
    *aspect=16.f/9.f;
    *m=rp::Place(rp::ViewRect{kView.x0,kView.y0,kView.W(),kView.H()},rp::PresetOf(rp::CameraPreset::front),rp::ModelFrame{4.f,2.f},0.f,*aspect);
    return true;
}
bool FakeCallouts(const wchar_t* file,mc::Callouts* out) noexcept {
    wcscpy_s(askedCallouts,file);
    if(!fakeCalloutsOk)return false;
    *out=fakeCallouts;
    return true;
}
void Set(int tag,float x,float y,float z) { fakeCallouts.p[tag][0]=x;fakeCallouts.p[tag][1]=y;fakeCallouts.p[tag][2]=z;fakeCallouts.have[tag]=true; }
// `n` spots: inside the viewport, no two of a column overlapping, each box on
// its point's side, its point where the matrix projects it.
void ExpectPlaced(const sp::CalloutSpot* s,int n,const int* tags,const char* what) {
    rp::Matrix4 m;float aspect=0;
    FakePlaced(&m,&aspect);
    const float mid=(kView.x0+kView.x1)/2;
    for(int k=0;k<n;++k){
        const skin::Rect& b=s[k].box;
        Expect(s[k].anchored,what);
        Expect(b.x0>=kView.x0 && b.x1<=kView.x1 && b.y0>=kView.y0 && b.y1<=kView.y1,what);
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
    sp::VehicleEdit page;page.Bind(&model);
    model.env.placed=&FakePlaced;model.env.callouts=&FakeCallouts;
    const int mech=RowOf(page,L"OWN_MECH");
    page.Activate(ar::Pos{0,mech,0,0});
    fakeCallouts=mc::Callouts{};
    Set(mc::kWeapon0,-1.2f,3.f,0.f);Set(mc::kWeapon0+1,1.2f,3.f,0.f);Set(mc::kWeapon0+2,-1.f,3.8f,-0.3f);
    Set(mc::kWeapon0+3,1.f,3.8f,-0.3f);Set(mc::kFrame,0.1f,2.5f,0.f);Set(mc::kCore,-0.1f,3.2f,0.f);
    sp::CalloutSpot s[sp::kCalloutSpotsMost];
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),true,s,kView)==sp::kMechCallouts,"a mech: six callouts");
    Expect(!std::wcsncmp(askedCallouts,L"OBJECT\\EDF6VC_LO_MECH_",22),"its loaded variant's callouts asked for");
    int tags[sp::kCalloutSpotsMost];
    for(int k=0;k<sp::kMechCallouts;++k){tags[k]=sp::CalloutTagOf(sp::kCalloutRow[k]);Expect(s[k].item==sp::kCalloutRow[k],"a mech callout's row");}
    ExpectPlaced(s,sp::kMechCallouts,tags,"a mech's callouts placed by its model");
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),false,s,kView)==sp::kMechCallouts && !s[0].anchored &&
           s[0].box.x0==sp::SchematicCallout(0,kView).x0 && s[3].box.y0==sp::SchematicCallout(3,kView).y0,"not shown: schematic");
    fakeCallouts.have[mc::kCore]=false;
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),true,s,kView)==sp::kMechCallouts && !s[5].anchored &&
           s[5].box.y0==sp::SchematicCallout(5,kView).y0,"a point missing: schematic");
    fakeCallouts.have[mc::kCore]=true;
    fakePlacedOk=false;
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),true,s,kView)==sp::kMechCallouts && !s[1].anchored,"not drawn this frame: schematic");
    fakePlacedOk=true;fakeCalloutsOk=false;
    Expect(sp::CalloutSpots(model.env,UnitOf(page,mech),true,s,kView)==sp::kMechCallouts && !s[2].anchored,"no callouts file: schematic");
    fakeCalloutsOk=true;
    // a jet: one callout a pylon, its item
    const int jet=RowOf(page,L"FIGHTER");
    for(int i=UnitOf(page,jet).vehicle.count;i<3;++i)page.Activate(ar::Pos{0,jet,page.Items(ar::Pos{0,jet,0,0})-2,0});
    Expect(UnitOf(page,jet).vehicle.count==3,"three pylons");
    Set(mc::kPylon0,0.f,0.2f,0.f);Set(mc::kPylon0+1,3.f,0.6f,0.f);Set(mc::kPylon0+2,-3.f,0.6f,0.f);
    Expect(sp::CalloutSpots(model.env,UnitOf(page,jet),true,s,kView)==3,"a jet: a callout a pylon");
    for(int k=0;k<3;++k){tags[k]=mc::kPylon0+k;Expect(s[k].item==k+1 && sp::VehicleEdit::ItemOf(UnitOf(page,jet),s[k].item).kind==sp::It::pylon,"a pylon callout's item");}
    ExpectPlaced(s,3,tags,"a jet's callouts placed by its model");
    fakeCallouts.have[mc::kPylon0+2]=false;
    Expect(sp::CalloutSpots(model.env,UnitOf(page,jet),true,s,kView)==0,"a pylon's point missing: listed instead");
    Expect(sp::CalloutSpots(model.env,UnitOf(page,jet),false,s,kView)==0,"not shown: listed");
    // a tank: none
    const int tank=RowOf(page,L"TANK_CREWED");
    page.Activate(ar::Pos{0,tank,0,0});
    page.Activate(ar::Pos{0,tank,page.Items(ar::Pos{0,tank,0,0})-2,0});
    Expect(sp::CalloutSpots(model.env,UnitOf(page,tank),true,s,kView)==0,"a tank: no callouts");
}

// Random edits on both editors: every state one the parsers take back, the cursor maps never out of range.
void RandomWalk() {
    Fresh(true,true);
    sp::SquadEdit squads;sp::VehicleEdit vehicles;
    squads.Bind(&model);vehicles.Bind(&model);
    std::mt19937 rng(1124);
    const auto one=[&](auto& page) {
        ar::Pos p;
        p.row=static_cast<int>(rng()%static_cast<unsigned>(page.Rows()));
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
    };
    for(int step=0;step<20000;++step){
        if(rng()%2)one(squads);else one(vehicles);
        if(step%500==0)Expect(rm::CollectSave(model.menu,&model.set),"random edits read back");
    }
    Expect(rm::CollectSave(model.menu,&model.set),"random edits read back at the end");
    Expect(squads.Commit(nullptr,0) && vehicles.Commit(nullptr,0) && !squads.Pending() && !vehicles.Pending(),"and save");
}

// The squad side by side (room_preview.h ShowSquad): SquadOf's four soldiers of the cursor's squad tab.
void SquadSideBySide() {
    Fresh(true);
    sp::SquadEdit squads;
    squads.Bind(&model);
    const int s=RowOf(squads,L"SQUAD");
    rp::PreviewSpec out[rp::kSquadMost]{};
    Expect(squads.SquadOf(ar::Pos{0,s,0,0},out)==0,"the own load: no squad");
    squads.Activate(ar::Pos{0,s,0,0});
    Expect(squads.SquadOf(ar::Pos{0,s,0,0},out)==1,"one soldier: one model");
    for(int i=0;i<5;++i)squads.Activate(ar::Pos{0,s,squads.Items(ar::Pos{0,s,0,0})-2,0});
    const rm::Unit& u=UnitOf(squads,s);
    Expect(u.squad.count==6,"six soldiers");
    Expect(squads.SquadOf(ar::Pos{0,s,2,0},out)==4,"the first tab: four");
    Expect(out[0].leader && !out[1].leader && !out[3].leader,"its first a leader");
    bool same=true;
    for(int k=0;k<4;++k)same=same && out[k].kind==u.squad.kind[k] && out[k].look.primary==u.squad.look[k].primary;
    Expect(same,"each soldier's kind and colours, left to right");
    Expect(squads.SquadOf(ar::Pos{0,s,5,0},out)==2 && out[0].leader && out[1].kind==u.squad.kind[5],
           "the second tab: the two there are, its first a leader");
    Expect(squads.SquadOf(ar::Pos{0,s,6,0},out)==0,"the add line: no squad");
    Expect(squads.SquadOf(ar::Pos{0,s,2,0},nullptr)==4,"only counted");
}

// 自由 by hand: a drag from inside the viewport turns it, the wheel over it zooms the stick turns it; not without a model, not
// from something of the page's on it; back on 自由 the view as left.
void LookRound() {
    sp::Viewport v;v.area=kView;
    const float stand=0.5f;   // where the view drew the model
    Expect(v.Camera().followStand,"untouched: the free preset");
    ar::Input in;
    in.pointer=true;in.x=900;in.y=300;
    v.Look(in,true,stand);
    Expect(v.Camera().followStand,"hovering turns nothing");
    in.held[ar::kMouseLeft]=true;
    v.Look(in,true,stand);   // pressed inside the view
    in.x=950;in.y=290;
    v.Look(in,true,stand);
    rp::ViewCamera c=v.Camera();
    Expect(!c.followStand && std::fabs(c.yaw-(0.5f+50*rp::kLookRadPerUnit))<1e-3f &&
           std::fabs(c.pitch-(rp::kCameraPresets[0].pitch-10*rp::kLookRadPerUnit))<1e-3f,"dragged: turned from where it was drawn");
    in.held[ar::kMouseLeft]=false;
    v.Look(in,true,stand);
    in.x=1000;
    v.Look(in,true,stand);
    Expect(std::fabs(v.Camera().yaw-c.yaw)<1e-6f,"released: no more turning");
    Expect(!v.tapped,"a drag is no tap");
    // a press on something drawn over the view does not drag
    in.x=900;in.held[ar::kMouseLeft]=true;
    v.Look(in,true,stand,false);
    in.x-=60;
    v.Look(in,true,stand,false);
    in.held[ar::kMouseLeft]=false;v.Look(in,true,stand);
    Expect(std::fabs(v.Camera().yaw-c.yaw)<1e-6f && !v.tapped,"from a button: no drag");
    in.held[ar::kMouseLeft]=true;v.Look(in,true,stand);
    in.held[ar::kMouseLeft]=false;v.Look(in,true,stand);
    Expect(v.tapped && std::fabs(v.Camera().yaw-c.yaw)<1e-6f,"pressed and let go in place: a tap");
    // the wheel over the view: zoom; outside: the list's
    in.x=900;in.y=300;in.wheel=1;
    v.Look(in,true,stand);
    const float zoomed=v.Camera().distance;
    Expect(zoomed<c.distance,"the wheel over the view zooms");
    in.x=200;
    v.Look(in,true,stand);
    Expect(v.Camera().distance==zoomed,"the wheel elsewhere: the list's");
    in.wheel=0;
    // the stick: turns
    in.lookX=1.f;in.dt=0.05f;
    const float before=v.Camera().yaw;
    v.Look(in,true,stand);
    Expect(std::fabs(v.Camera().yaw-(before+rp::kLookStickRad*0.05f))<1e-3f,
           "the stick turns it");
    in.lookX=0;
    const rp::ViewCamera left=v.Camera();
    // another preset: as it always was; back on 自由 the view as left; moved by hand 自由 from what it showed
    v.Cycle(1);
    const rp::ViewCamera front=v.Camera();
    Expect(front.yaw==rp::kCameraPresets[1].yaw && front.distance==rp::kCameraPresets[1].distance,"正面 as it was");
    v.Cycle(-1);
    Expect(v.Camera().yaw==left.yaw && v.Camera().distance==left.distance && !v.Camera().followStand,
           "back on 自由: the view left");
    v.SetCamera(2);
    in.wheel=1;
    v.Look(in,true,stand);
    Expect(v.CameraIndex()==2,"the wheel off the view: the list's");
    in.x=900;
    v.Look(in,true,stand);
    Expect(v.CameraIndex()==0 && v.Camera().yaw==rp::kCameraPresets[2].yaw &&
           v.Camera().distance<rp::kCameraPresets[2].distance,"侧面 zoomed by hand: 自由 from the side view");
    in.wheel=0;
    // no model shown: nothing turns
    const float still=v.Camera().yaw;
    in.lookX=1.f;
    v.Look(in,false,stand);
    Expect(v.Camera().yaw==still,"no model: the stick turns nothing");
}

// StandYaw: the yaw the view drew the model with, 0 when it cannot say.
void StandYaw() {
    Fresh(true);
    sp::SquadEdit squads;
    squads.Bind(&model);
    Expect(squads.StandYaw()==0.f,"no placement: 0");
    static rp::Matrix4 drawn;
    rp::ViewCamera c=rp::kCameraPresets[1];c.yaw=0.5f;
    drawn=rp::Place(rp::ViewRect{kView.x0,kView.y0,kView.W(),kView.H()},c,rp::ModelFrame{},0.f,16.f/9.f);
    model.env.placed=[](rp::Matrix4* m,float* aspect) noexcept {*m=drawn;*aspect=16.f/9.f;return true;};
    Expect(std::fabs(squads.StandYaw()-rp::YawOf(drawn))<1e-6f,"the placed model's yaw");
    model.env.placed=nullptr;
}
}  // namespace

int main() {
    Rows();
    SquadEdits();
    Saving();
    ExpandedCatalogSave();
    Vehicles();
    Lists();
    PreviewSpecs();
    Rules();
    ViewportParts();
    Callouts();
    SquadSideBySide();
    LookRound();
    StandYaw();
    RandomWalk();
    if(failures){std::printf("%d failure(s)\n",failures);return 1;}
    std::printf("support_edit_logic: all passed\n");
    return 0;
}
