// 整备武器页（src/weapon_page_logic.h）离线测试：直接驱动 WeaponsPage 的接口（Key / Relocate / Tick / Lines / ActAt ...），
// 假的游戏侧接小表。覆盖：槽行显示当前装备、换槽时光标落到装备上（系列自动展开）、系列折叠 / 展开、类别（A / D 与
// SetCategory）、来源开关、搜索（打字、Enter 保留、Esc 清空、打字时其它键不管）、首字跳转、确认键装备（立即写、重读后
// 列表与槽行跟着变）、装备不了时提示原因（上限 / 重复）、收藏与只看收藏、NEW / UP 标记、属性对比（标签配对、读一次缓存）、
// 3D 预览（光标试拿、换槽与关闭时换回、只在当前兵种）、以及随机操作下的不变式。
#include "../src/weapon_page_logic.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <random>
#include <string>
#include <vector>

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

wpage::Texts MakeTexts() {
    wpage::Texts t;
    t.name=L"武器";
    t.cls[0]=L"突击兵";t.cls[1]=L"翼装";t.cls[2]=L"空袭";t.cls[3]=L"剑士";t.cls[4]=L"载具手";t.cls[5]=L"刻印剑士";
    t.slotFormat=L"槽位 %d";
    t.empty=L"（空）";t.notReady=L"未载入";t.noWeapons=L"没有武器";t.all=L"全部";t.search=L"搜索";
    t.owned=L"持有";t.previewOther=L"只显示当前兵种";
    for(int i=0;i<8;++i)t.verdict[i]=L"?";
    t.verdict[static_cast<int>(wlist::Verdict::capped)]=L"超过等级上限";
    t.verdict[static_cast<int>(wlist::Verdict::duplicate)]=L"别的槽已装";
    t.verdict[static_cast<int>(wlist::Verdict::notOwned)]=L"未持有";
    t.lang=1;
    return t;
}

struct Rig {
    wlist::Catalog catalog;
    FakeGame game;
    wpage::Texts texts=MakeTexts();
    wpage::WeaponsPage page;
    Pos pos;
    Rig() {
        catalog=wlist::Catalog::Build(kRows,std::size(kRows),kSeries,std::size(kSeries),kRules,std::size(kRules),
                                     [](const wchar_t* id){ return Row(id); });
        game.catalog=&catalog;
        for(const auto& r:kRows)game.owned.insert(r.index+10);
        game.owned.erase(Row(L"A3"));
        game.equipped[0][0]=Row(L"A1");
        game.equipped[0][1]=Row(L"R1");
        page.Attach(&game,&catalog,&texts);
        Settle();
    }
    // 每帧：光标归位 + 3D 预览（onItem：光标在列表的行上）。
    void Settle(bool active=true) {
        page.Relocate(&pos);
        page.Tick(pos,true,active);
    }
    bool Tap(int key) {
        const bool took=page.Key(pos,key);
        Settle();
        return took;
    }
    // 光标挪到第 i 行（越界按边界）。
    void Goto(int i) {
        page.Relocate(&pos);   // 先让上一次的改动落定，再放光标
        const int n=static_cast<int>(page.Lines(pos).size());
        pos.item=n>0 ? (std::max)(0,(std::min)(i,n-1)) : 0;
        Settle();
    }
    int Count() { return static_cast<int>(page.Lines(pos).size()); }
    const wlist::Line* Cur() {
        static std::vector<wlist::Line> keep;
        keep=page.Lines(pos);
        return pos.item>=0 && pos.item<static_cast<int>(keep.size()) ? &keep[static_cast<std::size_t>(pos.item)] : nullptr;
    }
    // 列表里这一行（武器行或成员）的下标，没有 -1。
    int IndexOfRow(int row) {
        const std::vector<wlist::Line> lines=page.Lines(pos);
        for(std::size_t i=0;i<lines.size();++i)
            if(lines[i].kind!=wlist::LineKind::series && lines[i].row==row)return static_cast<int>(i);
        return -1;
    }
    void Type(const wchar_t* t) { page.Type(t,static_cast<int>(std::wcslen(t))); }
    std::wstring Note() {
        wchar_t buf[64]{};
        return page.TakeNote(buf,64) ? std::wstring(buf) : std::wstring();
    }
};

void Basics() {
    Rig r;
    Check(r.page.Subs()==4 && r.page.Rows(0)==3 && r.page.Rows(1)==0 && r.page.Rows(3)==1,"slots per class from the rules");
    Check(r.page.Rows(5)==0 && std::wcscmp(r.page.SubName(4),L"")==0,"4 classes in the game: no page for the plugin's");
    // the plugin's classes in the game (soldier_classes): 6 pages, 刻印剑士 with its 3 slots, 载具手 without rules none
    r.game.classes=6;
    r.page.Refresh();
    Check(r.page.Subs()==6 && r.page.Rows(5)==3 && r.page.Rows(4)==0 && std::wcscmp(r.page.SubName(5),L"刻印剑士")==0,
          "6 classes: the plugin's pages");
    r.game.classes=9;   // more than the page knows: its 6
    r.page.Refresh();
    Check(r.page.Subs()==6,"at most kClasses pages");
    r.game.classes=-1;  // not readable: the stock 4
    r.page.Refresh();
    Check(r.page.Subs()==4 && r.page.Rows(5)==0,"class count not readable: the stock pages");
    r.game.classes=4;
    r.page.Refresh();
    Line row;
    r.page.RowLine(0,0,&row);
    Check(std::wcscmp(row.label,L"槽位 1")==0 && std::wcscmp(row.value,L"鹳鸟1")==0,"slot line: number and equipped");
    r.page.RowLine(0,2,&row);
    Check(std::wcscmp(row.value,L"（空）")==0,"empty slot");
    Check(r.page.Equipped(0,0)==Row(L"A1") && r.page.EquippedName(0,0)==L"鹳鸟1" && r.page.EquippedName(0,2).empty(),
          "equipped row and name");
    // 打开时光标在槽 1 的装备上：Stork 系列展开，光标在成员 A1
    const wlist::Line* c=r.Cur();
    Check(c && c->kind==wlist::LineKind::child && c->row==Row(L"A1") && c->equippedHere,"cursor on the equipped weapon");
    const std::vector<wlist::Line> lines=r.page.Lines(r.pos);
    Check(lines[0].kind==wlist::LineKind::series && lines[0].expanded && lines[0].equippedHere,"series open, marked equipped");
    Check(lines[0].owned==2 && lines[0].shown==2 && lines[0].levelMin==5 && lines[0].levelMax==10,
          "series: owned count and level range");
    Check(r.page.NameOf(lines[0])==L"鹳鸟" && r.page.NameOf(lines[1])==L"鹳鸟1" && r.page.LevelOf(lines[1])==5,
          "line name and level");
    Check(r.Count()==1+2+1+1+1+1,"Stork(2 owned) + PA-11 + Goliath + Slade + Blazer");
    // 折叠：光标到系列行，确认
    r.Goto(0);
    Check(r.page.Key(r.pos,kConfirm),"confirm on the series line is taken");
    r.Settle();
    Check(r.Count()==5 && !r.page.Lines(r.pos)[0].expanded && r.pos.item==0,"confirm folds the series");
    r.Tap(kConfirm);
    Check(r.Count()==7,"confirm opens it again");
    // 显示未持有
    Check(!r.page.ShowUnowned(),"unowned hidden by default");
    r.page.SetShowUnowned(true);
    r.Settle();
    const std::vector<wlist::Line> all=r.page.Lines(r.pos);
    Check(r.Count()==8 && all[0].owned==2 && all[0].shown==3,"show unowned: A3 listed");
    const int a3=r.IndexOfRow(Row(L"A3"));
    Check(a3>=0 && all[static_cast<std::size_t>(a3)].verdict==wlist::Verdict::notOwned,"unowned weapon greyed (verdict)");
    r.page.SetShowUnowned(false);
    r.Settle();
    Check(r.Count()==7,"hidden again");
    // 没有行时确认键不吃
    r.page.SetCategory(1);
    r.Settle();
    Check(r.Count()==0 && !r.page.Key(r.pos,kConfirm),"no line: confirm not taken");
    Check(!r.page.Key(r.pos,kUp),"other keys not taken");
    Check(r.page.Loaded() && r.page.Words()==&r.texts,"loaded, words");
}

void CategoriesSourcesSearch() {
    Rig r;
    // 类别 A / D：全部 -> 0 -> 1 -> 2 -> 3 -> 全部
    r.Tap(kAltNext);
    Check(r.page.Category()==0 && r.Count()==1+2+1+1+1,"category 0: assault rifles");
    r.Tap(kAltNext);
    Check(r.page.Category()==1 && r.Count()==0,"empty category: no lines");
    r.Tap(kAltPrev);r.Tap(kAltPrev);
    Check(r.page.Category()==-1,"back to all");
    r.Tap(kAltPrev);
    Check(r.page.Category()==3,"A wraps to the last category");
    Check(r.page.Categories(r.pos).size()==5,"all + four categories");
    r.page.SetCategory(3);
    r.Settle();
    Check(r.page.Category()==3 && r.Count()==1,"set a category");
    r.page.SetCategory(-1);
    r.Settle();
    Check(r.Count()==7,"all categories");
    // 来源开关
    r.page.FlipSource(1);
    r.Settle();
    Check((r.page.Sources()&(1u<<wlist::kSourceEdf5))==0 && r.Count()==6,"EDF5 off: Slade gone");
    r.page.FlipSource(0);
    r.Settle();
    Check(r.page.Sources()==(1u<<wlist::kSourceEdf41) && r.Count()==1,"EDF6 off too: only Blazer");
    r.page.FlipSource(2);
    Check(r.page.Sources()==(1u<<wlist::kSourceEdf41),"never all sources off");
    r.page.FlipSource(0);r.page.FlipSource(1);
    r.Settle();
    Check(r.page.Sources()==0xFu && r.Count()==7,"all back on");
    r.page.FlipSource(1);
    r.page.FlipSource(0);
    r.page.FlipSource(-1);r.page.FlipSource(3);
    Check(r.page.Sources()==(1u<<wlist::kSourceEdf41),"out of range index ignored");
    r.page.FlipSource(0);r.page.FlipSource(1);
    r.Settle();
    // 搜索：打字，其它键不管
    r.Tap(kSearch);
    Check(r.page.Typing(),"search key types");
    r.Type(L"ｐａ");
    r.Settle();
    Check(r.page.Search()==L"ｐａ" && r.Count()==1,"search: full-width folded");
    r.Tap(kBackspace);r.Tap(kBackspace);
    r.Type(L"pa-11");
    r.Settle();
    Check(r.Count()==1,"search: the half-width writing finds the full-width name");
    for(int i=0;i<5;++i)r.Tap(kBackspace);
    r.Type(L"ｐａ");
    r.Settle();
    const int before=r.pos.item;
    const bool took=r.Tap(kDown) || r.Tap(kAltNext) || r.Tap(kJumpNext);
    Check(!took && r.page.Typing() && r.pos.item==before && r.page.Category()==-1,"other keys idle while typing");
    r.Tap(kBackspace);
    Check(r.page.Search()==L"ｐ","backspace");
    r.Tap(kConfirm);
    Check(!r.page.Typing() && r.page.Search()==L"ｐ","enter keeps the text");
    r.page.StartTyping();
    Check(r.page.Typing(),"StartTyping types");
    r.Tap(kCancel);
    Check(!r.page.Typing() && r.page.Search().empty() && r.Count()==7,"esc clears");
    // 控制字符与长度上限
    r.page.StartTyping();
    const wchar_t junk[3]={0x07,L'a',0x7F};
    r.page.Type(junk,3);
    Check(r.page.Search()==L"a","control characters dropped");
    for(int i=0;i<60;++i)r.page.Type(L"b",1);
    Check(r.page.Search().size()==wpage::kSearchMost,"search bounded");
    r.Tap(kCancel);
    // 搜系列名命中整系列（展开）
    r.Tap(kSearch);r.Type(L"鹳");r.Tap(kConfirm);
    Check(r.Count()==3,"series name hit lists its members");
    r.Tap(kSearch);r.Tap(kCancel);
    Check(r.Count()==7,"cleared");
}

void Jump() {
    Rig r;
    // 顶层首字（zhCN）：鹳 P->p 歌 史 火；排序后循环
    std::set<int> seen;
    for(int i=0;i<8;++i){
        Check(r.Tap(kJumpNext),"jump key taken");
        const wlist::Line* c=r.Cur();
        Check(c && c->kind!=wlist::LineKind::child,"jump lands on a top-level line");
        seen.insert(r.pos.item);
    }
    Check(seen.size()==5,"jump visits every initial");
    const int at=r.pos.item;
    r.Tap(kJumpNext);r.Tap(kJumpPrev);
    Check(r.pos.item==at,"prev undoes next");
    r.page.SetCategory(1);
    r.Settle();
    r.Tap(kJumpNext);
    Check(r.pos.item==0,"no lines: jump stays");
}

void Equipping() {
    Rig r;
    // PA-11 装到槽 1：光标试拿
    const int pa=r.IndexOfRow(Row(L"B1"));
    Check(pa>=0,"PA-11 listed");
    r.Goto(pa);
    Check(!r.game.previews.empty() && r.game.previews.back()==std::array<int,3>{0,0,Row(L"B1")},"cursor previews");
    // 说明栏属性对比：候选的行序，标签配对，只在装着那把里有的接在后面。
    const std::vector<wlist::SpecDiff> d=r.page.Compare(r.pos);
    Check(d.size()==3 && d[0].label==L"Reload" && d[1].label==L"Damage" && d[2].label==L"Zoom","spec rows in candidate order");
    Check(d[0].equipped && *d[0].equipped==L"2" && d[0].candidate && *d[0].candidate==L"1.5" && d[0].better==1,
          "reload: better");
    Check(d[1].equipped && *d[1].equipped==L"100" && d[1].candidate && *d[1].candidate==L"90" && d[1].better==-1,
          "damage: worse");
    Check(!d[2].equipped && d[2].candidate && *d[2].candidate==L"2" && d[2].better==0,"candidate-only row");
    const int reads=r.game.specReads;
    for(int i=0;i<10;++i)r.page.Compare(r.pos);
    Check(reads>=2 && r.game.specReads==reads,"each row's spec read once (cached)");
    r.Goto(0);
    Check(r.page.Compare(r.pos).empty(),"series line: nothing to compare");
    r.Goto(pa);
    // 确认装备
    Check(r.page.Key(r.pos,kConfirm),"confirm equips");
    r.Settle();
    Check(r.game.equipped[0][0]==Row(L"B1"),"written at once");
    Line row;
    r.page.RowLine(0,0,&row);
    Check(std::wcscmp(row.value,L"PA-11")==0,"slot line follows");
    Check(r.Cur() && r.Cur()->row==Row(L"B1") && r.Cur()->equippedHere,"cursor stays, marked equipped");
    bool same=true;
    for(const wlist::SpecDiff& x:r.page.Compare(r.pos))same=same && x.better==0;
    Check(same,"equipped one: nothing better or worse");
    const int equips=r.game.equips;
    Check(!r.page.ActAt(r.pos) && r.game.equips==equips+1 && r.Note().empty(),"same weapon again: refused quietly");
    // 槽 2：R1 装在槽 2，换到槽 2 光标落在 Goliath
    r.pos.row=1;
    r.Settle();
    Check(r.Cur() && r.Cur()->row==Row(L"R1"),"slot change: cursor on its weapon");
    Check(r.game.previews.back()==std::array<int,3>{0,1,Row(L"R1")},"slot change previews its weapon");
    // 重复：PA-11 已在槽 1
    const int dup=r.IndexOfRow(Row(L"B1"));
    Check(dup>=0 && r.page.Lines(r.pos)[static_cast<std::size_t>(dup)].verdict==wlist::Verdict::duplicate,
          "duplicate greyed (verdict)");
    r.Goto(dup);
    const int before=r.game.equips;
    Check(r.page.Key(r.pos,kConfirm),"confirm on a line is taken even when refused");
    Check(r.game.equips==before+1 && r.game.equipped[0][1]==Row(L"R1") && r.Note()==L"别的槽已装","duplicate refused with why");
    Check(r.Note().empty(),"note is taken once");
    // 等级上限
    r.game.cap=9;
    r.page.Refresh();
    r.Settle();
    const int a2=r.IndexOfRow(Row(L"A2"));
    Check(a2>=0 && r.page.Lines(r.pos)[static_cast<std::size_t>(a2)].verdict==wlist::Verdict::capped && r.page.LevelCap(0)==9,
          "over the cap greyed (verdict)");
    r.Goto(a2);
    Check(!r.page.ActAt(r.pos),"capped: refused");
    Check(r.game.equipped[0][1]==Row(L"R1") && r.Note()==L"超过等级上限","capped refused with why");
    // 未持有
    r.game.cap=-1;
    r.page.Refresh();
    r.page.SetShowUnowned(true);
    r.Settle();
    r.Goto(r.IndexOfRow(Row(L"A3")));
    Check(!r.page.ActAt(r.pos) && r.Note()==L"未持有","unowned refused with why");
    // 关闭：预览换回装备
    r.Settle(false);
    Check(r.game.previews.back()==std::array<int,3>{0,1,Row(L"R1")},"close restores the preview");
}

void Preview() {
    Rig r;
    Check(r.page.CanPreview(r.pos),"current class: can preview");
    Pos other=r.pos;
    other.sub=3;other.row=0;
    Check(!r.page.CanPreview(other),"another class: no preview");
    r.game.current=3;
    Check(!r.page.CanPreview(r.pos) && r.page.CanPreview(other),"current class follows the game");
    r.game.current=0;
    // 不在列表的行上（出击准备的卡）：试拿本槽装备
    r.Goto(r.IndexOfRow(Row(L"B1")));
    r.page.Tick(r.pos,false,true);
    Check(r.game.previews.back()==std::array<int,3>{0,0,Row(L"A1")},"not on a list line: the slot's own weapon");
    // 系列行：拿本槽装备
    r.Goto(0);
    r.page.Tick(r.pos,true,true);
    Check(r.game.previews.back()==std::array<int,3>{0,0,Row(L"A1")},"series line: the slot's own weapon");
    // 别的兵种当前：不动手
    r.game.current=3;
    const std::size_t n=r.game.previews.size();
    r.page.Tick(r.pos,true,true);
    Check(r.game.previews.size()>=n && (r.game.previews.size()==n || r.game.previews.back()[0]!=3),
          "another class current: nothing previewed for this page");
    r.game.current=0;
    // 没载入：什么也不做
    r.game.ready=false;
    r.page.Refresh();
    r.game.previews.clear();
    r.page.Tick(r.pos,true,true);
    Check(r.game.previews.empty(),"not ready: no preview");
}

void Badges() {
    Rig r;
    r.game.badges[Row(L"A2")]=wlist::Badge::fresh;
    r.game.badges[Row(L"B1")]=wlist::Badge::up;
    r.page.Refresh();
    r.Settle();
    bool fresh=false,up=false;
    for(const wlist::Line& l:r.page.Lines(r.pos)){
        if(l.row==Row(L"B1"))up=l.badge==wlist::Badge::up;
        if(l.kind==wlist::LineKind::series && l.series==0)fresh=l.badge==wlist::Badge::fresh;
    }
    Check(fresh && up,"NEW on the series holding A2, UP on PA-11");
}

void Favourites() {
    Rig r;
    // 光标在装备的 A1 上
    Check(r.page.FavouriteAt(r.pos),"favourite taken");
    Check(r.game.saves==1 && r.game.saved.count(L"A1")==1 && r.page.Favourites().count(L"A1")==1,"favourite saved by name");
    Check(r.Cur() && r.Cur()->favourite,"favourite mark");
    r.page.SetFavouritesOnly(true);
    r.Settle();
    Check(r.page.FavouritesOnly() && r.Count()==1,"favourites only: one line");
    r.page.SetFavouritesOnly(false);
    r.Settle();
    Check(r.Count()==7,"favourites only off");
    Check(r.page.FavouriteAt(r.pos) && r.game.saves==2 && r.game.saved.empty() && !r.Cur()->favourite,"unfavourite");
    // 系列行不能收藏
    r.Goto(0);
    Check(!r.page.FavouriteAt(r.pos) && r.game.saves==2,"series line: no favourite");
    // 外面给的收藏
    r.page.SetFavourites({L"B1"});
    r.Settle();
    Check(r.page.Lines(r.pos)[static_cast<std::size_t>(r.IndexOfRow(Row(L"B1")))].favourite,"favourites set from outside");
}

void NotReady() {
    Rig r;
    r.game.ready=false;
    r.page.Refresh();
    r.Settle();
    Check(r.page.Rows(0)==0 && !r.page.Loaded(),"not ready: no slots");
    Check(r.page.Lines(r.pos).empty() && !r.page.Key(r.pos,kConfirm) && !r.page.CanPreview(r.pos),"not ready: nothing to do");
    Check(r.page.Equipped(0,0)==-1,"not ready: no equipped");
    r.game.ready=true;
    r.page.Refresh();
    r.Settle();
    Check(r.page.Rows(0)==3 && r.Count()==7,"ready again");
}

void RandomWalk() {
    std::mt19937 rng(20261124u);
    const int keys[]={kUp,kDown,kConfirm,kCancel,kBackspace,kAltPrev,kAltNext,kJumpPrev,kJumpNext,kSearch};
    for(int run=0;run<20;++run){
        Rig r;
        r.game.cap=static_cast<int>(rng()%40)-1;
        r.page.Refresh();
        for(int f=0;f<3000;++f){
            switch(rng()%14){
            case 0:case 1:case 2:case 3:r.page.Key(r.pos,keys[rng()%std::size(keys)]);break;
            case 4:{
                const wchar_t c=static_cast<wchar_t>(L'a'+rng()%26);
                r.page.Type(&c,1);
                break;
            }
            case 5:r.pos.row=static_cast<int>(rng()%4);break;
            case 6:r.pos.sub=static_cast<int>(rng()%4);break;
            case 7:r.page.SetCategory(static_cast<int>(rng()%5)-1);break;
            case 8:r.page.FlipSource(static_cast<int>(rng()%3));break;
            case 9:r.page.SetShowUnowned(rng()%2==0);r.page.SetFavouritesOnly(rng()%4==0);break;
            case 10:r.page.FavouriteAt(r.pos);break;
            case 11:r.page.ActAt(r.pos);break;
            case 12:r.game.current=static_cast<int>(rng()%4);break;
            default:r.page.Refresh();break;
            }
            const int n=static_cast<int>(r.page.Lines(r.pos).size());
            if(n>0 && rng()%3==0)r.pos.item=static_cast<int>(rng()%static_cast<unsigned>(n));
            r.page.Relocate(&r.pos);
            r.page.Tick(r.pos,rng()%2==0,rng()%4!=0);
            const int m=static_cast<int>(r.page.Lines(r.pos).size());
            // 没有槽的兵种页（Rows 为 0）光标归不归位页面不管
            if(r.page.Rows(r.pos.sub)>0)Check(m>0 ? (r.pos.item>=0 && r.pos.item<m) : r.pos.item==0,"walk: cursor inside the list");
            // 槽 1 / 2 不许装同一把（假游戏只在判定 ok 时写）
            const int a=r.game.equipped[0][0],b=r.game.equipped[0][1];
            Check(a<0 || a!=b,"walk: no duplicate in non-duplicate slots");
            Check(r.page.Search().size()<=wpage::kSearchMost,"walk: search bounded");
            Check((r.page.Sources()&0x7u)!=0,"walk: some source on");
        }
    }
}
}  // namespace

int main() {
    Basics();
    CategoriesSourcesSearch();
    Jump();
    Equipping();
    Preview();
    Favourites();
    Badges();
    NotReady();
    RandomWalk();
    std::printf("weapon_page_logic: %d checks passed\n",checks);
    return 0;
}
