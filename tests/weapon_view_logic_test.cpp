// 整备 › 武器（src/weapon_view_logic.h）离线测试：经外壳（armory_nav.h）驱动，假的游戏侧接小表。
// 覆盖：打开落在本槽装备上、3D 留洞、装备（键 / 点击 / 按钮）、灰行直接写原因、系列折叠、LT RT 与点击换槽、PgUp PgDn 与点击换
// 类别、开关行（只看持有、来源）、搜索框（/ 打开才打字、Enter 保留、Esc 清空）、R 收藏不当方案存、新 / 提升标记、滚轮、
// 每种槽数与类别数下控件互不重叠、随机操作下的不变式与 View 容量。
#include "../src/weapon_view_logic.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <random>
#include <string>
#include <vector>
#include "../src/i18n_lang.h"

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew;
using namespace crew::armory;

// 小表（Ranger）：突击步枪 Stork 系列三把（Lv5/10/30）、PA-11 一把、火箭 Goliath、EDF5 的 Slade、EDF4.1 的 Blazer、
// 空投（槽 2）一个。运行时行号 = 生成下标 + 10。
const wlist::WeaponRowInfo kRows[]={
    {L"A1",0,0,0,0,5,0,3,0,{L"Stork 1",L"鹳鸟１",L"鸛鳥１",L"ストーク１"}},
    {L"A2",1,0,0,0,10,0,3,0,{L"Stork 2",L"鹳鸟２",L"鸛鳥２",L"ストーク２"}},
    {L"A3",2,0,0,0,30,0,3,0,{L"Stork 3",L"鹳鸟３",L"鸛鳥３",L"ストーク３"}},
    {L"B1",3,0,0,0,8,1,3,0,{L"PA-11",L"ＰＡ－１１",L"ＰＡ－１１",L"ＰＡ－１１"}},
    {L"R1",4,0,0,3,12,2,3,0,{L"Goliath",L"歌利亚",L"歌利亞",L"ゴリアス"}},
    {L"P1",5,1,0,0,20,3,3,0,{L"Slade",L"史莱德",L"史萊德",L"スレイド"}},
    {L"Q1",6,2,0,0,15,4,3,0,{L"Blazer",L"火焰",L"火焰",L"ブレイザー"}},
    {L"S1",7,0,0,20,1,5,4,0,{L"Drop",L"空投",L"空投",L"ドロップ"}},
};
const wlist::WeaponSeriesInfo kSeries[]={
    {0,0,0,0,3,{L"Stork",L"鹳鸟",L"鸛鳥",L"ストーク"}},
    {0,0,0,3,1,{L"PA-11",L"ＰＡ－１１",L"ＰＡ－１１",L"ＰＡ－１１"}},
    {0,0,3,4,1,{L"Goliath",L"歌利亚",L"歌利亞",L"ゴリアス"}},
    {1,0,0,5,1,{L"Slade",L"史莱德",L"史萊德",L"スレイド"}},
    {2,0,0,6,1,{L"Blazer",L"火焰",L"火焰",L"ブレイザー"}},
    {0,0,20,7,1,{L"Drop",L"空投",L"空投",L"ドロップ"}},
};
const wlist::WeaponSlotRule kRules[]={
    {0,0,false,{0,1,2,3,-1,-1,-1,-1}},
    {0,1,false,{0,1,2,3,-1,-1,-1,-1}},
    {0,2,false,{20,-1,-1,-1,-1,-1,-1,-1}},
    {3,0,true,{200,-1,-1,-1,-1,-1,-1,-1}},
    {5,0,false,{500,-1,-1,-1,-1,-1,-1,-1}},   // the plugin's 刻印剑士 (its page only when the game has 6 classes)
    {5,1,false,{501,-1,-1,-1,-1,-1,-1,-1}},
    {5,2,false,{502,-1,-1,-1,-1,-1,-1,-1}},
};
int Row(const wchar_t* id) {
    for(const auto& r:kRows)if(std::wcscmp(r.id,id)==0)return r.index+10;
    return -1;
}

wlist::SpecLine SpecRow(const wchar_t* label,float value,int curve) {
    wlist::SpecLine ln;
    ln.label=label;ln.format=L"$0";ln.nodes=3;
    wlist::SpecParam p;
    p.value=value;p.curve=curve;
    ln.params.push_back(p);
    return ln;
}

class FakeGame final : public wpage::Game {
public:
    bool ready=true;
    int current=0;
    int classes=4;   // the game's SoldierInit: 4 stock, 6 with the plugin's classes
    int cap=-1;
    std::set<int> owned;
    std::array<std::array<int,wlist::kSlotsMost>,wpage::kClasses> equipped{};
    const wlist::Catalog* catalog=nullptr;
    std::vector<std::array<int,3>> previews;
    std::set<std::wstring> saved;
    int saves=0,equips=0;
    std::map<int,wlist::Badge> badges;
    std::map<int,wlist::WeaponSpec> specs;
    int specReads=0;
    FakeGame() {
        for(auto& c:equipped)c.fill(-1);
        specs[Row(L"A1")]={SpecRow(L"Damage",100.0f,0),SpecRow(L"Reload",2.0f,1)};
        specs[Row(L"B1")]={SpecRow(L"Reload",1.5f,1),SpecRow(L"Damage",90.0f,0),SpecRow(L"Zoom",2.0f,-1)};
    }
    bool Ready() const noexcept override { return ready; }
    int CurrentClass() const noexcept override { return current; }
    int Classes() const noexcept override { return classes; }
    bool Read(int cls,wlist::Loadout* out) noexcept override {
        out->owned=[this](int row){ return owned.count(row)!=0; };
        out->levelCap=cap;
        out->badge=[this](int row){
            const auto it=badges.find(row);
            return it==badges.end() ? wlist::Badge::none : it->second;
        };
        out->equipped=equipped[static_cast<std::size_t>(cls)];
        return true;
    }
    wlist::Verdict Equip(int cls,int slot,int row) noexcept override {
        ++equips;
        wlist::Loadout l;
        Read(cls,&l);
        const wlist::Verdict v=wlist::CheckEquip(*catalog,l,cls,slot,row);
        if(v==wlist::Verdict::ok)equipped[static_cast<std::size_t>(cls)][static_cast<std::size_t>(slot)]=row;
        return v;
    }
    void Preview(int cls,int slot,int row) noexcept override { previews.push_back({cls,slot,row}); }
    bool classWrites=true;
    std::vector<int> classUses;
    bool UseClass(int cls) noexcept override {
        classUses.push_back(cls);
        if(!classWrites)return false;
        current=cls;
        return true;
    }
    void SaveFavourites(const std::set<std::wstring>& ids) noexcept override { saved=ids; ++saves; }
    bool ReadSpec(int row,wlist::WeaponSpec* out) noexcept override {
        ++specReads;
        const auto it=specs.find(row);
        if(it==specs.end())return false;
        *out=it->second;
        return true;
    }
};

class FakeClasses final : public nav::Classes {
public:
    FakeGame* game=nullptr;
    int Count() const noexcept override { return 4; }
    int Current() const noexcept override { return game->current; }
    const wchar_t* Name(int) const noexcept override { return L"Class"; }
    bool Use(int cls) noexcept override { game->current=cls; return true; }
};

struct Rig {
    wlist::Catalog catalog;
    FakeGame game;
    wpage::Texts texts;
    wpage::WeaponsPage page;
    wview::Words words;
    wview::WeaponView view;
    FakeClasses classes;
    nav::Hub hub;
    nav::HubState h;
    Presets ps;
    Words w;
    nav::HubWords hw;
    Input in;
    Rig() {
        texts.cls[0]=L"突击兵";texts.slotFormat=L"武器 %d";texts.all=L"全部";texts.search=L"搜索";
        texts.noWeapons=L"没有武器";texts.owned=L"持有";
        for(int i=0;i<8;++i)texts.verdict[i]=L"?";
        texts.verdict[static_cast<int>(wlist::Verdict::capped)]=L"超过等级上限";
        texts.verdict[static_cast<int>(wlist::Verdict::notOwned)]=L"尚未持有";
        texts.lang=1;
        words.versus=L"对比当前：%ls";words.equipTo=L"装备到%ls";
        for(int i=0;i<4;++i)words.hints[i]=L"hint";
        catalog=wlist::Catalog::Build(kRows,std::size(kRows),kSeries,std::size(kSeries),kRules,std::size(kRules),
                                     [](const wchar_t* id){ return Row(id); });
        game.catalog=&catalog;
        for(const auto& r:kRows)game.owned.insert(r.index+10);
        game.owned.erase(Row(L"A3"));
        game.equipped[0][0]=Row(L"A1");
        game.equipped[0][1]=Row(L"R1");
        page.Attach(&game,&catalog,&texts);
        view.Attach(&page,&words);
        classes.game=&game;
        hub.views[nav::kWeapons]=&view;
        hub.classes=&classes;hub.home=true;hub.lobby=true;
        ps.count=2;ps.current=0;ps.canUndo=true;
        nav::Open(h,Input{},hub,nav::kWeapons);
    }
    nav::HubEffects Frame() {
        const nav::HubEffects e=nav::Step(h,hub,ps,w,hw,in);
        page.Tick(view.At(),1,h.screen.open);
        return e;
    }
    nav::HubEffects Tap(int k) {
        in.held[k]=true;
        const nav::HubEffects e=Frame();
        in.held[k]=false;
        Frame();
        return e;
    }
    // One of the page's controls clicked.
    void Click(int id) {
        focus::Spots all;
        view.Spots(&all);
        const focus::Spot* p=all.Find(id);
        Check(p!=nullptr,"the control is on the page");
        in.pointer=true;in.x=ui::MidX(p->r);in.y=ui::MidY(p->r);
        Frame();
        Tap(kMouseLeft);
        in.pointer=false;
    }
    int Focus() const { return h.focus.id; }
    void Type(const wchar_t* t) {
        in.ntyped=0;
        for(;*t && in.ntyped<crew::ime::kTypedMost;++t)in.typed[in.ntyped++]=*t;
        Frame();
        in.ntyped=0;
    }
    const wlist::Line* Cur() {
        static std::vector<wlist::Line> keep;
        keep=page.Lines(view.At());
        const int i=view.At().item;
        return i>=0 && i<static_cast<int>(keep.size()) ? &keep[static_cast<std::size_t>(i)] : nullptr;
    }
    std::wstring CurName() { const wlist::Line* l=Cur(); return l ? page.NameOf(*l) : std::wstring(); }
    bool Goto(const wchar_t* name) {
        for(int i=0;i<20 && CurName()!=name;++i)Tap(kUp);
        for(int i=0;i<40 && CurName()!=name;++i)Tap(kDown);
        return CurName()==name;
    }
    View& Built() {
        static View v;
        nav::Build(h,hub,ps,w,hw,nullptr,&v);
        return v;
    }
};

bool Said(const View& v,const wchar_t* part) {
    for(int l=0;l<2;++l)
        for(int i=0;i<v.layer[l].nt;++i)
            if(std::wcsstr(v.layer[l].texts[i].s,part))return true;
    for(int i=0;i<v.chrome.keys;++i)if(std::wcsstr(v.chrome.key[i].label,part))return true;   // the bottom bar
    return false;
}

void Opening() {
    Rig r;
    Check(r.view.At().sub==0 && r.view.At().row==0,"on the player's class, slot 1");
    Check(r.CurName()==L"鹳鸟1" && r.Cur()->equippedHere,"the cursor on the slot's weapon (its series opened)");
    View& v=r.Built();
    Check(v.open && Said(v,L"武器 1") && Said(v,L"鹳鸟1"),"the slot and its weapon");
    skin::Rect hole{};
    Check(r.view.Hole(&hole) && hole.x0==ui::kStage.x0 && hole.y1<wview::geo::Slot(0,r.page.Rows(0)).y0 && v.layer[0].hole.W()>0,
          "the player's class: the model shows over his slots");
    Check(v.layer[0].droppedTexts==0 && v.layer[1].droppedTexts==0,"the layers hold the drawer");
    r.game.current=1;   // a class without weapon slots in the table
    r.Frame();
    Check(r.view.At().sub==1,"a class written elsewhere: the drawer follows");
    r.game.current=0;
    r.Frame();
}

void Equipping() {
    Rig r;
    // the Stork series: 鹳鸟 header, 1, 2 (3 not owned: hidden)
    r.Tap(kDown);
    Check(r.CurName()==L"鹳鸟2","down: the next line");
    r.Tap(kConfirm);
    Check(r.game.equipped[0][0]==Row(L"A2"),"A on a weapon line: equipped at once");
    Check(r.Cur() && r.Cur()->equippedHere,"the cursor stays on it, marked equipped");
    // capped: the row greyed with its reason, equipping refused with the note
    r.game.cap=6;
    r.page.Refresh();
    r.Frame();
    Check(r.Goto(L"PA-11"),"to PA-11 (Lv8, over the cap)");
    Check(Said(r.Built(),L"超过等级上限"),"a weapon that cannot be worn says why");
    Check(!r.view.Verb(r.Focus()),"nothing said of Enter");
    r.Tap(kConfirm);
    Check(r.game.equipped[0][0]==Row(L"A2"),"refused: the slot keeps its weapon");
    r.game.cap=-1;
    r.page.Refresh();
    r.Frame();
    // a click on a row equips it (row 1: 鹳鸟1 under the header)
    r.Goto(L"鹳鸟");
    r.Click(wview::WeaponView::kRowId+r.view.At().item+1);
    Check(r.game.equipped[0][0]==Row(L"A1"),"a click on a weapon row equips it");
    r.Goto(L"鹳鸟2");
    r.Click(wview::WeaponView::kEquipId);
    Check(r.game.equipped[0][0]==Row(L"A2"),"the equip button too");
    r.h.focus.id=wview::WeaponView::kRowId+r.view.At().item;
    int guard=0;
    while(r.Cur() && r.Cur()->kind!=wlist::LineKind::series && guard++<10)r.Tap(kUp);
    Check(r.Cur() && r.Cur()->kind==wlist::LineKind::series,"up to the series header");
    const std::size_t before=r.page.Lines(r.view.At()).size();
    r.Tap(kConfirm);
    Check(r.page.Lines(r.view.At()).size()<before,"A on a series: folded");
}

void SlotsCategoriesFilters() {
    Rig r;
    r.Tap(kSubNext);
    Check(r.view.At().row==1 && r.CurName()==L"歌利亚","RT: slot 2, the cursor on its weapon");
    r.Tap(kSubPrev);
    Check(r.view.At().row==0,"LT: back");
    const int cat=r.page.Category();
    r.Click(wview::WeaponView::kSlotId+1);
    Check(r.view.At().row==1,"a click on a slot");
    r.Tap(kSubPrev);
    r.Tap(kJumpNext);
    Check(r.page.Category()!=cat,"PgDn: the next category");
    r.Tap(kJumpPrev);
    Check(r.page.Category()==cat,"PgUp: back");
    r.Click(wview::WeaponView::kCategoryId+1);
    Check(r.page.Category()==r.page.Categories(r.view.At())[1],"a click on a category");
    r.Tap(kJumpPrev);
    // up from the first line: the filter row
    r.h.focus.id=r.view.Home(-1);
    for(int i=0;i<10 && r.Focus()>=wview::WeaponView::kRowId;++i)r.Tap(kUp);
    Check(r.Focus()>=wview::WeaponView::kFilterId && r.Focus()<wview::WeaponView::kCameraId,"up past the first line: the filters");
    while(r.Focus()<wview::WeaponView::kFilterId+3)r.Tap(kRight);
    Check(r.Focus()==wview::WeaponView::kFilterId+3,"right: along the filters");
    Check(!r.page.ShowUnowned(),"owned only by default");
    r.Tap(kConfirm);
    Check(r.page.ShowUnowned(),"A: 只看持有 off");
    bool hasA3=false;
    for(const wlist::Line& l:r.page.Lines(r.view.At()))if(l.row==Row(L"A3"))hasA3=true;
    Check(hasA3,"the unowned weapon listed");
    r.Tap(kDown);
    Check(r.Focus()==wview::WeaponView::kRowId+r.view.At().item,"down: back in the list, where it was");
    // a click on the EDF5 chip: that source off
    r.Click(wview::WeaponView::kFilterId+1);
    Check((r.page.Sources()&wpage::kSourceBits[1])==0,"a click on EDF5: off");
    Check((r.page.Sources()&wpage::kSourceBits[0])!=0,"EDF6 still on");
}

void SearchAndFavourite() {
    Rig r;
    r.Type(L"Go");
    Check(!r.page.Typing() && r.page.Search().empty(),"characters with the box closed go nowhere");
    r.in.typed[0]=L'/';r.in.ntyped=1;
    r.in.held[kSearch]=true;
    r.Frame();
    r.in.held[kSearch]=false;r.in.ntyped=0;
    r.Frame();
    Check(r.page.Typing() && r.page.Search().empty() && r.Focus()==wview::WeaponView::kSearchId,"/: the box open, empty");
    r.Type(L"Go");
    Check(r.h.drawer==nav::kWeapons && r.page.Search()==L"Go","typing in it searches");
    r.Type(L"l");
    Check(r.page.Search()==L"Gol","typed once each");
    r.Tap(kConfirm);
    Check(!r.page.Typing() && r.page.Search()==L"Gol" && r.h.drawer==nav::kWeapons,"Enter keeps the search");
    r.Tap(kSearch);
    Check(r.page.Typing(),"Tab: typing again");
    r.Tap(kCancel);
    Check(!r.page.Typing() && r.page.Search()==L"Gol","Esc closes the box");
    r.Tap(kCancel);
    Check(r.page.Search().empty() && r.h.drawer==nav::kWeapons && r.h.screen.popup==Popup::none,"Esc again clears it");
    // R / X: favourite, not the preset store
    r.view.Open(0,0);
    r.Frame();
    const nav::HubEffects e=r.Tap(kStore);
    Check(e.fx.op==Op::none,"R in the weapons drawer is not the preset store");
    Check(r.page.Favourites().count(L"A1")==1 && r.game.saves==1,"R: the weapon a favourite");
    Check(Said(r.Built(),L"\x2605"),"the favourite marked");
}

void Badges() {
    Rig r;
    r.game.badges[Row(L"A2")]=wlist::Badge::fresh;
    r.game.badges[Row(L"B1")]=wlist::Badge::up;
    r.page.Refresh();
    View& v=r.Built();
    Check(Said(v,r.texts.badgeNew) && Said(v,r.texts.badgeUp),"NEW / UP badges on the rows");
}

void WheelAndPreview() {
    Rig r;
    for(int i=0;i<30;++i){
        Check(r.catalog.AddExtra(100+i,0,i,L"Test"),"long list");
        r.game.owned.insert(100+i);
    }
    r.page.Refresh();
    const skin::Rect first=wview::geo::Row(0,static_cast<int>(r.page.Categories(r.view.At()).size()));
    r.in.pointer=true;r.in.x=first.x0+100.f;r.in.y=ui::MidY(first);r.in.wheel=-1;
    r.Frame();
    Check(r.view.Top()==1,"the first notch scrolls the list under the pointer");
    r.in.wheel=-3;r.Frame();
    Check(r.view.Top()==4,"multiple notches in one frame");
    r.in.wheel=0;r.in.lookY=-1.f;
    const int item=r.view.At().item,top=r.view.Top();
    r.Frame();
    Check(r.view.At().item==item && r.view.Top()==top,"turning the preview does not move the list");
}

// Every count of slots and categories the classes have: nothing over anything else.
void Layout() {
    namespace g=wview::geo;
    for(int slots=1;slots<=6;++slots){
        Check(g::StageOf(slots).H()>300.f,"the 3D keeps the middle");
        for(int i=0;i<slots;++i){
            const skin::Rect a=g::Slot(i,slots);
            Check(a.y0>=g::StageOf(slots).y1 && a.y1<=ui::kY1+0.5f && a.x1<=ui::kStage.x1+0.5f,"a slot under the 3D, inside the page");
            for(int k=0;k<i;++k){const skin::Rect b=g::Slot(k,slots);Check(a.x0>=b.x1 || a.y0>=b.y1,"the slots apart");}
        }
    }
    for(int cats=1;cats<=g::kCategoriesShown;++cats){
        Check(g::Category(cats-1).y1<=g::FilterY(cats) && g::Filter(0,cats).y1<=g::ListY(cats),"categories, switches, list");
        Check(g::RowsShown(cats)>=10 && g::Row(g::RowsShown(cats)-1,cats).y1<=ui::kY1+0.5f,"the list inside the page");
    }
}

void Fuzz() {
    Rig r;
    std::mt19937 rng(7);
    const int keys[]={kUp,kDown,kLeft,kRight,kConfirm,kSubNext,kSubPrev,kStore,kSearch,kJumpNext,
                      kBackspace,kMouseLeft};
    for(int i=0;i<3000;++i){
        const int k=keys[rng()%std::size(keys)];
        r.in.pointer=(rng()%3)==0;
        r.in.x=static_cast<float>(rng()%1920);r.in.y=static_cast<float>(rng()%1080);
        r.in.wheel=(rng()%9)==0 ? static_cast<int>(rng()%3)-1 : 0;
        if((rng()%23)==0)r.Type(L"o");
        r.Tap(k);
        r.in.wheel=0;
        const int n=static_cast<int>(r.page.Lines(r.view.At()).size());
        Check(r.h.screen.open,"the screen stays open");
        Check(n==0 || (r.view.At().item>=0 && r.view.At().item<n),"the cursor on a line");
        Check(r.view.Top()>=0 && r.view.Top()<=r.view.At().item+1,"the list scrolled to the cursor");
        Check(r.view.At().item<r.view.Top()+wview::geo::RowsShown(static_cast<int>(r.page.Categories(r.view.At()).size())),"the cursor shown");
        View& v=r.Built();
        Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.n<skin::Quads::kMost,"the layer holds it");
    }
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the tests assert the source (zh-CN) texts; the game default is en
    Opening();
    Equipping();
    SlotsCategoriesFilters();
    SearchAndFavourite();
    Badges();
    WheelAndPreview();
    Layout();
    Fuzz();
    std::printf("weapon_view_logic_test: %d checks ok\n",checks);
    return 0;
}
