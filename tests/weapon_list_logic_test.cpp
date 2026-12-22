// 武器页纯逻辑（src/weapon_list_logic.h）与生成数据（src/weapon_series.inc）离线测试：生成数据自洽（系列连续、按等级排、
// 槽位与 SoldierInit 规则一致、名字齐全）；小表上的折叠 / 展开、持有 / 上限 / 重复 / 槽位判定、搜索（全半角、大小写）、
// 来源与收藏筛选、NEW / UP 标记、光标移动与重建后归位、收藏读写、属性格式（同原版 0xD9B80）与对比；以及在整份生成数据上随机筛选后列表的不变式。
#include "../src/weapon_list_logic.h"
#include "../src/weapon_drop_band.h"
#include "../src/mission_armor_floor.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <random>
#include <string>
#include <tuple>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew::wlist;

void PreviousMissionDrops() {
    using namespace crew::wequip;
    DropBand band{};
    const float hard[]={0.1f,2.0f,0.25f};
    Check(PreviousDropBand(0,147,hard,band) && band.low==0.0f && band.high==hard[0],"first mission uses its own drops");
    Check(PreviousDropBand(1,147,hard,band) && band.high==hard[0],"second mission uses the first mission");
    Check(PreviousDropBand(2,3,hard,band) && band.high==0.5f*(2.0f-0.1f)+0.1f &&
          band.low==band.high-0.25f && band.starBonus==(2.0f-0.1f)*0.05f,"last mission uses the previous midpoint and starred allowance");
    const float dlc[]={1.05f,1.30f,0.20f};
    Check(PreviousDropBand(0,1,dlc,band) && band.high==dlc[0] && band.starBonus==0.05f,"single mission and DLC star minimum");
    Check(!PreviousDropBand(-1,2,dlc,band) && !PreviousDropBand(2,2,dlc,band) &&
          !PreviousDropBand(0,0,dlc,band),"no previous drops for an invalid mission");
}

void ArmorFloor() {
    using crew::missionarmor::EffectivePoints;
    Check(EffectivePoints(3,-1,200.0f,0.5f)==3,"unlimited rooms retain the player's choice");
    Check(EffectivePoints(0,100,200.0f,0.5f)==0,"base class HP already reaches this floor");
    // 200 + 0.5 * 5003 = 2701.5 HP. Displayed maximum 2701, floor 541.
    Check(EffectivePoints(0,5003,200.0f,0.5f)==682,"low armor reaches one fifth of class HP");
    Check(EffectivePoints(681,5003,200.0f,0.5f)==682,"previous pickup is half a point short");
    Check(EffectivePoints(683,5003,200.0f,0.5f)==683,"above the minimum keeps selected HP");
    Check(EffectivePoints(9000,5003,200.0f,0.5f)==5003,"native maximum still applies");
    Check(EffectivePoints(0,5003,100.0f,0.5f)==842,"a different class base changes the floor");
    Check(EffectivePoints(8,0,100.0f,0.5f)==0,"zero pickup cap preserves class base HP");
    // Stock online story, last Hard mission: 5000 pickups; Ranger and Wing Diver.
    const unsigned ranger=EffectivePoints(0,5000,200.0f,0.56f);
    const unsigned wing=EffectivePoints(0,5000,150.0f,0.35f);
    Check(static_cast<int>(200.0f+0.56f*ranger)==600 && static_cast<int>(150.0f+0.35f*wing)==380,
          "original class curves give a different displayed HP floor in the same mission");
}

void Generated() {
    std::set<std::wstring> ids;
    std::map<std::pair<int,int>,const WeaponSlotRule*> rules;
    for(const auto& r:kWeaponSlotRules)rules[{r.cls,r.slot}]=&r;
    Check(rules.size()==std::size(kWeaponSlotRules),"slot rules unique");
    Check(std::size(kWeaponRows)>kWeaponSeriesStockRows,"generated rows include calls and ports");
    std::size_t next=0;
    for(std::size_t s=0;s<std::size(kWeaponSeries);++s){
        const auto& ser=kWeaponSeries[s];
        Check(ser.first==next && ser.count>0,"series contiguous and non-empty");
        next+=ser.count;
        for(int k=0;k<kNameLangs;++k)Check(ser.label[k] && *ser.label[k],"series label in every language");
        int last=-1;
        for(std::size_t i=ser.first;i<ser.first+ser.count;++i){
            const auto& r=kWeaponRows[i];
            Check(r.series==s && r.source==ser.source && r.cls==ser.cls && r.category==ser.category,"row matches series");
            Check(r.level>=last,"series rows by level");
            last=r.level;
            Check(ids.insert(r.id).second,"unique WEAPONTABLE names");
            for(int k=0;k<kNameLangs;++k)Check(r.name[k] && *r.name[k],"row name in every language");
            int mask=0;
            for(int slot=0;slot<kSlotsMost;++slot){
                const auto it=rules.find({r.cls,slot});
                if(it!=rules.end() && Catalog::Takes(*it->second,r.category))mask|=1<<slot;
            }
            Check(mask!=0 && mask==r.slots,"row slots are the SoldierInit rule's");
        }
        if(s)Check(std::make_tuple(kWeaponSeries[s-1].source,kWeaponSeries[s-1].cls,kWeaponSeries[s-1].category)<=
                   std::make_tuple(ser.source,ser.cls,ser.category),"series ordered by source, class, category");
    }
    Check(next==std::size(kWeaponRows),"series cover every row");
    std::set<int> idx;
    for(const auto& r:kWeaponRows)idx.insert(r.index);
    Check(idx.size()==std::size(kWeaponRows) && *idx.begin()==0 && *idx.rbegin()==int(std::size(kWeaponRows))-1,
          "table indices are 0..n-1");
    Check(ids.count(L"AssultRifle01") && ids.count(L"aWeapon001"),"stock rows present");
    std::map<std::wstring_view,const WeaponRowInfo*> byId;
    for(const auto& row:kWeaponRows)byId.emplace(row.id,&row);
    std::set<std::wstring_view> customNames;
    for(const auto& pair:kVehicleRequestAliases) {
        const auto* alias=byId.at(pair.alias);
        const auto* source=byId.at(pair.source);
        customNames.emplace(alias->name[1]);
        Check(alias->index>=kWeaponSeriesStockRows && source->index<kWeaponSeriesStockRows &&
              alias->slots==source->slots && alias->cls==source->cls && alias->category==source->category &&
              alias->level==source->level,"custom request uses the source's class, vehicle slot and level");
        const wchar_t* prefixes[]={L"Custom ",L"自定义·",L"自訂·",L"カスタム・"};
        for(int lang=0;lang<kNameLangs;++lang)
            Check(std::wstring_view(alias->name[lang]).find(prefixes[lang])==0,"custom request has localized prefix");
    }
    Check(customNames==std::set<std::wstring_view>{L"自定义·机甲",L"自定义·地面载具",L"自定义·深渊爬行战车"},
          "backend request rows expose exactly the three equipment names");
    const auto catalog=Catalog::BuildGenerated([&](const wchar_t* id){return byId.at(id)->index;});
    const int selected=byId.at(L"EDF6VC_CUSTOM_EWEAPON418")->index;
    Loadout loadout;loadout.owned=[&](int row){return row==selected;};
    Filter filter;filter.cls=2;filter.slot=4;filter.showUnowned=true;
    int shown=0;
    for(const auto& line:BuildList(catalog,loadout,filter,{})) {
        if(line.kind!=LineKind::weapon || !(catalog.entries[line.entry].flags&kRowCustomRequest))continue;
        Check(line.row==selected,"Show Unowned must not expose inactive custom templates");++shown;
    }
    Check(shown==1,"the active tank is a single equipment entry");
    // Fencer 主武器槽可重复，其余不可（SoldierInit 第 4 项）。
    Check(rules[{3,0}]->allowDuplicate && !rules[{3,4}]->allowDuplicate && !rules[{0,0}]->allowDuplicate,"dup rules");
}

// 小表：Ranger 突击步枪（类别 0）两个系列 + 火箭（类别 3）一个，EDF5 一把，空投（类别 20）一个。
const WeaponRowInfo kRows[]={
    {L"A1",0,0,0,0,5,0,3,0,{L"Stork 1",L"鹳鸟１",L"鸛鳥１",L"ストーク１"}},
    {L"A2",1,0,0,0,10,0,3,0,{L"Stork 2",L"鹳鸟２",L"鸛鳥２",L"ストーク２"}},
    {L"A3",2,0,0,0,30,0,3,0,{L"Stork 3",L"鹳鸟３",L"鸛鳥３",L"ストーク３"}},
    {L"B1",3,0,0,0,8,1,3,0,{L"PA-11",L"ＰＡ－１１",L"ＰＡ－１１",L"ＰＡ－１１"}},
    {L"R1",4,0,0,3,12,2,3,0,{L"Goliath",L"歌利亚",L"歌利亞",L"ゴリアス"}},
    {L"P1",5,1,0,0,20,3,3,0,{L"Slade",L"史莱德",L"史萊德",L"スレイド"}},
    {L"S1",6,0,0,20,1,4,4,0,{L"Drop",L"空投",L"空投",L"ドロップ"}},
    {L"GONE",7,0,0,0,1,5,3,0,{L"Gone",L"无",L"無",L"なし"}},
};
const WeaponSeriesInfo kSeries[]={
    {0,0,0,0,3,{L"Stork",L"鹳鸟",L"鸛鳥",L"ストーク"}},
    {0,0,0,3,1,{L"PA-11",L"ＰＡ－１１",L"ＰＡ－１１",L"ＰＡ－１１"}},
    {0,0,3,4,1,{L"Goliath",L"歌利亚",L"歌利亞",L"ゴリアス"}},
    {1,0,0,5,1,{L"Slade",L"史莱德",L"史萊德",L"スレイド"}},
    {0,0,20,6,1,{L"Drop",L"空投",L"空投",L"ドロップ"}},
    {0,0,0,7,1,{L"Gone",L"无",L"無",L"なし"}},
};
const WeaponSlotRule kRules[]={
    {0,0,false,{0,1,2,3,-1,-1,-1,-1}},
    {0,1,false,{0,1,2,3,-1,-1,-1,-1}},
    {0,2,false,{20,-1,-1,-1,-1,-1,-1,-1}},
    {3,0,true,{200,-1,-1,-1,-1,-1,-1,-1}},
    {3,1,true,{200,-1,-1,-1,-1,-1,-1,-1}},
};

Catalog Small() {
    // 运行时行号与生成下标不同（表里先有别的 mod 行）；GONE 不在表里。
    return Catalog::Build(kRows,std::size(kRows),kSeries,std::size(kSeries),kRules,std::size(kRules),
                          [](const wchar_t* id)->int{
                              const std::wstring s(id);
                              if(s==L"GONE")return -1;
                              for(int i=0;i<int(std::size(kRows));++i)
                                  if(s==kRows[i].id)return 100+i;
                              return -1;
                          });
}

void Lists() {
    Catalog c=Small();
    Check(c.entries.size()==7 && !c.ByRow(107),"rows absent from the table are not listed");
    std::set<int> owned{100,101,103,104,105,106};
    Loadout l;
    l.owned=[&](int row){return owned.count(row)!=0;};
    l.equipped={101,103,106,-1,-1,-1};
    Filter f;
    ExpandState x;
    auto lines=BuildList(c,l,f,x);
    // Stork（2 把持有：1、2）折叠成一行；PA-11、Goliath、Slade 单行；空投不在槽 0。
    Check(lines.size()==4,"folded list");
    Check(lines[0].kind==LineKind::series && lines[0].shown==2 && lines[0].owned==2 && lines[0].levelMin==5 &&
          lines[0].levelMax==10 && lines[0].equippedHere && !lines[0].expanded,"series header");
    Check(lines[1].kind==LineKind::weapon && lines[1].row==103 && lines[1].verdict==Verdict::duplicate,"dup elsewhere");
    Check(lines[2].row==104 && lines[2].verdict==Verdict::ok,"rocket ok");
    Check(lines[3].row==105 && c.entries[lines[3].entry].source==kSourceEdf5,"EDF5 row after EDF6 series");
    f.showUnowned=true;
    lines=BuildList(c,l,f,x);
    Check(lines[0].shown==3 && lines[0].owned==2 && lines[0].levelMax==30,"unowned shown");
    x.Toggle(lines[0].series);
    lines=BuildList(c,l,f,x);
    Check(lines.size()==7 && lines[0].expanded && lines[1].kind==LineKind::child && lines[3].row==102,"expanded");
    Check(lines[3].verdict==Verdict::notOwned && lines[2].verdict==Verdict::same && lines[1].verdict==Verdict::ok,
          "child verdicts");
    owned.insert(102);
    l.levelCap=20;
    Check(CheckEquip(c,l,0,0,102)==Verdict::capped,"level cap");
    Check(CheckEquip(c,l,0,0,105)==Verdict::ok && CheckEquip(c,l,0,0,104)==Verdict::ok,"cap is inclusive");
    l.levelCap=-1;
    Check(CheckEquip(c,l,0,0,102)==Verdict::ok,"no cap");
    Check(CheckEquip(c,l,0,2,100)==Verdict::wrongSlot && CheckEquip(c,l,0,0,106)==Verdict::wrongSlot,"wrong slot");
    Check(CheckEquip(c,l,3,0,100)==Verdict::wrongSlot && CheckEquip(c,l,0,0,999)==Verdict::absent,"class / absent");
    Check(CheckEquip(c,l,0,1,103)==Verdict::same && CheckEquip(c,l,0,1,101)==Verdict::duplicate,"same / dup");

    // 来源、类别筛选。
    f.sources=1u<<kSourceEdf5;
    lines=BuildList(c,l,f,x);
    Check(lines.size()==1 && lines[0].row==105,"source filter");
    f.sources=0xF;f.category=3;
    lines=BuildList(c,l,f,x);
    Check(lines.size()==1 && lines[0].row==104,"category filter");
    f.category=-1;

    // 搜索：中文名、全角半角、大小写；命中系列名时全部成员可见并展开。
    x=ExpandState();
    f.lang=1;f.search=L"pa11";
    lines=BuildList(c,l,f,x);
    Check(lines.size()==1 && lines[0].row==103,"search folds width, case and hyphen");
    f.search=L"鹳鸟";
    lines=BuildList(c,l,f,x);
    Check(lines.size()==4 && lines[0].expanded && lines[0].shown==3,"search on series label expands");
    f.search=L"３";
    lines=BuildList(c,l,f,x);
    Check(lines.size()==1 && lines[0].kind==LineKind::weapon && lines[0].row==102,"one hit in a series is a plain row");
    f.lang=3;f.search=L"すとーく";
    lines=BuildList(c,l,f,x);
    Check(!lines.empty() && lines[0].shown==3,"katakana matches hiragana");
    f.lang=0;f.search=L"zzz";
    Check(BuildList(c,l,f,x).empty(),"no hit");
    f.search.clear();

    // 收藏。
    ToggleFavourite(&l.favourites,L"A3");
    f.favouritesOnly=true;
    lines=BuildList(c,l,f,x);
    Check(lines.size()==1 && lines[0].row==102 && lines[0].favourite,"favourites only");
    f.favouritesOnly=false;
    std::set<std::wstring> favs;
    Check(ParseFavourites(" aWeapon001 ,, AssultRifle01",&favs) && favs.size()==2 && favs.count(L"aWeapon001"),"parse");
    Check(SerializeFavourites(favs)=="AssultRifle01,aWeapon001","serialize sorted");
    Check(!ParseFavourites("ok,bad name",&favs) && favs.size()==2,"bad favourites refused whole");
    Check(ParseFavourites("",&favs) && favs.empty(),"empty favourites");

    // 光标：移动、折叠后回到系列行、展开后回到同一武器。
    x=ExpandState();
    x.Open(0);
    lines=BuildList(c,l,f,x);
    const int at=FindRowLine(lines,101);
    Check(at==2 && lines[at].kind==LineKind::child,"cursor on equipped child");
    Check(MoveCursor(lines,0,-1,true)==int(lines.size())-1 && MoveCursor(lines,0,-1,false)==0,"move wrap / clamp");
    const LineKey key=KeyOf(lines[at]);
    x.Close(0);
    auto folded=BuildList(c,l,f,x);
    Check(RelocateCursor(folded,key,at)==0,"collapsed: cursor on the series");
    Check(FindRowLine(folded,101)==0,"equipped row inside a folded series");
    f.search=L"Stork 2";
    auto searched=BuildList(c,l,f,x);
    Check(RelocateCursor(searched,key,at)==0 && searched[0].kind==LineKind::weapon,"same weapon as a plain row");
    f.search.clear();
    Check(SeriesOfRow(c,101)==0u && !SeriesOfRow(c,5),"series of a row");
    Check(RelocateCursor({},key,3)==-1,"empty list");

    // 运行时额外行。
    f.showUnowned=false;
    Check(c.AddExtra(50,3,40,L"Mod Rocket") && !c.AddExtra(50,3,1,L"x") && !c.AddExtra(51,999,1,L"x"),"extra rows");
    f.category=3;
    lines=BuildList(c,l,f,x);
    Check(lines.size()==1,"extra row unowned hidden");
    owned.insert(50);
    lines=BuildList(c,l,f,x);
    Check(lines.size()==2 && lines[1].row==50 && c.entries[lines[1].entry].Name(2)==L"Mod Rocket","extra row listed");
    f.category=-1;
}

// 写入前的判定（weapon_equip.cpp 用的那一个），用生成的 SoldierInit 规则。
void RawRows() {
    const std::array<int,kSlotsMost> eq{10,11,12,13,14,15};
    const WeaponSlotRule* r=kWeaponSlotRules;
    const std::size_t n=std::size(kWeaponSlotRules);
    Check(CheckEquipRow(r,n,3,1,10,200,5,true,-1,eq)==Verdict::ok,"Fencer hand slots may repeat");
    Check(CheckEquipRow(r,n,3,5,14,206,5,true,-1,eq)==Verdict::duplicate,"Fencer support slots may not");
    Check(CheckEquipRow(r,n,0,1,10,0,5,true,-1,eq)==Verdict::duplicate,"Ranger main slots may not");
    Check(CheckEquipRow(r,n,0,0,99,7,5,true,-1,eq)==Verdict::wrongSlot,"support category in a main slot");
    Check(CheckEquipRow(r,n,0,3,99,7,5,true,-1,eq)==Verdict::ok,"support category in its slot");
    Check(CheckEquipRow(r,n,0,4,99,0,5,true,-1,eq)==Verdict::absent,"Ranger has four slots");
    Check(CheckEquipRow(r,n,0,0,99,0,101,true,100,eq)==Verdict::capped,"over the cap");
    Check(CheckEquipRow(r,n,0,0,99,0,100,true,100,eq)==Verdict::ok,"at the cap");
    Check(CheckEquipRow(r,n,0,0,99,0,0,false,-1,eq)==Verdict::notOwned,"not owned");
    Check(CheckEquipRow(r,n,0,0,10,0,0,false,-1,eq)==Verdict::same,"already there");
    Check(CheckEquipRow(r,n,0,0,-1,0,0,true,-1,eq)==Verdict::absent,"no row");
}

// 整备方案一次写一个兵种（PlanClassSlots）：互换、被拒留原值后的连锁重复、随机下的不变式。
void ClassSlots() {
    const WeaponSlotRule* r=kWeaponSlotRules;
    const std::size_t n=std::size(kWeaponSlotRules);
    // 行 100..199：类别 = 行 % 7（Ranger 主武器类别 0..6），等级 = 行 - 100，190 起没持有
    auto facts=[](int row,int* category,int* level,bool* owned){
        if(row<100 || row>=200)return false;
        *category=row%7;*level=row-100;*owned=row<190;
        return true;
    };
    const std::array<int,kSlotsMost> cur{100,101,-1,-1,-1,-1};
    ClassPlan p=PlanClassSlots(r,n,0,cur,{101,100,-1,-1,-1,-1},-1,facts);
    Check(p.slots[0]==101 && p.slots[1]==100 && p.changed==2,"two main slots swapped");
    Check(p.verdict[0]==Verdict::ok && p.verdict[1]==Verdict::ok && p.verdict[2]==Verdict::same,"swap verdicts");
    // 槽 1 要写没持有的 190 被拒、留 101；槽 0 要写 101 于是与它重复，也留原值
    p=PlanClassSlots(r,n,0,cur,{101,190,-1,-1,-1,-1},-1,facts);
    Check(p.slots==cur && p.changed==0,"a refusal leaves a duplicate: nothing written");
    Check(p.verdict[1]==Verdict::notOwned && p.verdict[0]==Verdict::duplicate,"chained refusal verdicts");
    p=PlanClassSlots(r,n,0,cur,{150,-1,-1,-1,-1,-1},40,facts);
    Check(p.slots==cur && p.verdict[0]==Verdict::capped,"over the cap left");
    p=PlanClassSlots(r,n,0,cur,{300,-1,-1,-1,-1,-1},-1,facts);
    Check(p.verdict[0]==Verdict::absent && p.slots==cur,"not in the table");
    p=PlanClassSlots(r,n,0,cur,{100,-1,-1,-1,-1,-1},-1,facts);
    Check(p.verdict[0]==Verdict::same && p.changed==0,"already there");
    // 随机：写完以后每个改了的槽都通过原版判定（以写完的样子），没改的要么 want -1 / 原值，要么有拒绝原因
    std::mt19937 rng(7);
    for(int run=0;run<20000;++run){
        const int cls=static_cast<int>(rng()%4);
        std::array<int,kSlotsMost> now{},want{};
        for(std::size_t s=0;s<now.size();++s){
            now[s]=rng()%3==0 ? -1 : 100+static_cast<int>(rng()%100);
            want[s]=rng()%3==0 ? -1 : 95+static_cast<int>(rng()%110);
        }
        auto anyFacts=[cls](int row,int* category,int* level,bool* owned){
            if(row<100 || row>=200)return false;
            const int base=cls==0 ? 0 : cls==1 ? 100 : cls==2 ? 310 : 200;
            *category=base+row%5;*level=row-100;*owned=row<190;
            return true;
        };
        const int cap=rng()%2 ? -1 : static_cast<int>(rng()%100);
        const ClassPlan q=PlanClassSlots(r,n,cls,now,want,cap,anyFacts);
        int changed=0;
        for(std::size_t s=0;s<now.size();++s){
            if(q.slots[s]==now[s]){
                Check(want[s]<0 || want[s]==now[s] ? q.verdict[s]==Verdict::same :
                      q.verdict[s]!=Verdict::ok && q.verdict[s]!=Verdict::same,"kept slots: same or a reason");
                continue;
            }
            ++changed;
            Check(q.slots[s]==want[s] && q.verdict[s]==Verdict::ok,"a changed slot is the wanted row");
            std::array<int,kSlotsMost> probe=q.slots;
            probe[s]=now[s];
            int c=0,l=0;bool o=false;
            Check(anyFacts(want[s],&c,&l,&o) &&
                  CheckEquipRow(r,n,cls,static_cast<int>(s),want[s],c,l,o,cap,probe)==Verdict::ok,
                  "a changed slot passes the rules against the result");
        }
        Check(changed==q.changed,"changed counted");
    }
}

SpecParam Arr(float v,int curve,int type=0,bool isFloat=true) {
    SpecParam p;
    p.value=v;p.curve=curve;p.type=type;p.isFloat=isFloat;p.star=5;p.maxStar=5;
    return p;
}
SpecLine Spec(const wchar_t* label,const wchar_t* format,std::vector<SpecParam> params) {
    SpecLine ln;
    ln.label=label;ln.format=format;ln.params=std::move(params);ln.nodes=2+static_cast<int>(ln.params.size());
    return ln;
}

void Badges() {
    Check(BadgeOf(0)==Badge::none && BadgeOf(1)==Badge::none,"no bits");
    Check(BadgeOf(1|4)==Badge::fresh && BadgeOf(1|4|8)==Badge::fresh,"bit2 without bit1: NEW (state 1)");
    Check(BadgeOf(1|2|4)==Badge::none && BadgeOf(1|2|4|8)==Badge::up,"bit1: 2 + bit3");
    Check(BadgeOf(1|8)==Badge::up,"bit3 alone: state 4");
    // 列表：成员的标记，系列行取 NEW 优先。
    Catalog c=Small();
    Loadout l;
    l.owned=[](int){return true;};
    l.badge=[](int row){return row==101 ? Badge::up : row==102 ? Badge::fresh : Badge::none;};
    Filter f;
    ExpandState x;
    auto lines=BuildList(c,l,f,x);
    Check(!lines.empty() && lines[0].kind==LineKind::series && lines[0].badge==Badge::fresh,"series takes NEW first");
    x.Open(lines[0].series);
    lines=BuildList(c,l,f,x);
    Check(lines[1].badge==Badge::none && lines[2].badge==Badge::up && lines[3].badge==Badge::fresh,"children");
    l.badge=nullptr;
    Check(BuildList(c,l,f,x)[0].badge==Badge::none,"no reader: no badge");
}

void Specs() {
    // 格式与 0xD9B80 相同：小数按大小取位数，整数四舍五入，60/值，精度等级。
    Check(FormatSpecParam(Arr(123.4f,0))==L"123.4" && FormatSpecParam(Arr(0.5f,0))==L"0.5" &&
          FormatSpecParam(Arr(0.05f,0))==L"0.05","decimals by size, no zeros at the end");
    Check(FormatSpecParam(Arr(120.f,0))==L"120" && FormatSpecParam(Arr(100.f,0))==L"100" && FormatSpecParam(Arr(0.f,0))==L"0" && FormatSpecParam(Arr(1.5f,0))==L"1.5","whole numbers stay whole");
    Check(FormatSpecParam(Arr(-2.0f,0))==L"-2","negative: no empty decimals either");
    Check(FormatSpecParam(Arr(2.5f,0,0,false))==L"3" && FormatSpecParam(Arr(-2.5f,0,0,false))==L"-3","round half away");
    Check(FormatSpecParam(Arr(6.0f,1,6))==L"10" && FormatSpecParam(Arr(240.4f,1,7))==L"0.25","60/value");
    Check(FormatSpecParam(Arr(0.0f,1,3))==L"S++" && FormatSpecParam(Arr(0.0005f,1,3))==L"S+" &&
          FormatSpecParam(Arr(0.12f,1,3))==L"C+" && FormatSpecParam(Arr(1.0e8f,1,3))==L"Z","rank upper_bound");
    Check(FormatSpecLine(Spec(L"Damage",L"$0 x $1",{Arr(10,0,0,false),Arr(3,0,0,false)}))==L"10 x 3","$n");
    Check(FormatSpecLine(Spec(L"x",L"a$xb$9c$",{Arr(1,0)}))==L"abc","$ + non-digit dropped, out of range empty, $ at end");
    SpecLine verbatim=Spec(L"Note",L"$0 kept",{});
    Check(FormatSpecLine(verbatim)==L"$0 kept","two nodes: the format as is");
    verbatim.nodes=1;
    Check(FormatSpecLine(verbatim).empty(),"one node: no value");
    // 对比：按标签配对，方向看曲线。
    const WeaponSpec had{Spec(L"Damage",L"$0",{Arr(100,0)}),Spec(L"Reload",L"$0",{Arr(2.0f,1)}),
                         Spec(L"Ammo",L"$0",{Arr(30,0,0,false)}),Spec(L"Only",L"$0",{Arr(1,0)})};
    const WeaponSpec want{Spec(L"Reload",L"$0",{Arr(1.5f,1)}),Spec(L"Damage",L"$0",{Arr(90,0)}),
                          Spec(L"Ammo",L"$0",{Arr(30,0,0,false)}),Spec(L"New",L"$0",{Arr(5,0)})};
    const auto d=CompareSpecs(&had,&want);
    Check(d.size()==5,"candidate lines, then the equipped-only one");
    Check(d[0].label==L"Reload" && d[0].better==1 && *d[0].equipped==L"2" && *d[0].candidate==L"1.5","lower is better");
    Check(d[1].label==L"Damage" && d[1].better==-1,"higher is better");
    Check(d[2].better==0,"equal");
    Check(d[3].label==L"New" && !d[3].equipped && d[3].better==0,"candidate only");
    Check(d[4].label==L"Only" && !d[4].candidate,"equipped only");
    // 标量没有方向；混合结论不给方向；一边是标量时用另一边的曲线。
    SpecParam scalar;scalar.value=5;
    Check(CompareSpecLine(Spec(L"s",L"$0",{scalar}),Spec(L"s",L"$0",{Arr(1,-1)}))==0,"scalars: no direction");
    Check(CompareSpecLine(Spec(L"s",L"$0",{scalar}),Spec(L"s",L"$0",{Arr(9,0)}))==1,"one-sided curve");
    Check(CompareSpecLine(Spec(L"m",L"$0$1",{Arr(1,0),Arr(1,0)}),Spec(L"m",L"$0$1",{Arr(2,0),Arr(0,0)}))==0,"mixed");
    Check(CompareSpecs(nullptr,&want).size()==4 && CompareSpecs(&had,nullptr).size()==4 &&
          CompareSpecs(nullptr,nullptr).empty(),"missing sides");
}

// 整份生成数据，全部行都在表里，随机持有 / 筛选 / 展开：列表不变式。
void Fuzz() {
    const Catalog c=Catalog::BuildGenerated([](const wchar_t* id)->int{
        for(const auto& r:kWeaponRows)
            if(std::wcscmp(r.id,id)==0)return r.index;
        return -1;
    });
    Check(c.entries.size()==std::size(kWeaponRows),"generated catalog complete");
    std::mt19937 rng(1124);
    for(int round=0;round<300;++round){
        std::set<int> owned;
        for(const auto& e:c.entries)
            if(rng()%3==0)owned.insert(e.row);
        Loadout l;
        l.owned=[&](int row){return owned.count(row)!=0;};
        l.levelCap=(rng()%2)?int(rng()%60):-1;
        Filter f;
        f.cls=int(rng()%4);
        f.slot=int(rng()%unsigned(c.SlotCount(f.cls)));
        f.showUnowned=rng()%2==0;
        f.sources=1u+rng()%15u;
        f.lang=int(rng()%4);
        ExpandState x;
        for(std::uint32_t s=0;s<c.series.size();++s)
            if(rng()%2)x.Open(s);
        const auto lines=BuildList(c,l,f,x);
        const WeaponSlotRule* rule=c.Rule(f.cls,f.slot);
        std::set<int> rows;
        for(std::size_t i=0;i<lines.size();++i){
            const Line& ln=lines[i];
            const Series& s=c.series[ln.series];
            Check(s.cls==f.cls && Catalog::Takes(*rule,s.category) && ((f.sources>>s.source)&1u),"line in filter");
            if(ln.kind==LineKind::series){
                Check(ln.shown>=2 && ln.levelMin<=ln.levelMax,"header aggregates");
                int children=0;
                for(std::size_t j=i+1;j<lines.size() && lines[j].kind==LineKind::child;++j)++children;
                Check(children==(ln.expanded?ln.shown:0),"children follow an open header");
            }else{
                Check(rows.insert(ln.row).second,"a row once");
                Check(f.showUnowned || owned.count(ln.row),"unowned hidden");
                const Verdict v=CheckEquip(c,l,f.cls,f.slot,ln.row);
                Check(v==ln.verdict && v!=Verdict::wrongSlot && v!=Verdict::absent,"verdict");
                if(v==Verdict::ok)Check(owned.count(ln.row) &&
                                        (l.levelCap<0 || c.ByRow(ln.row)->level<=l.levelCap),"ok means equippable");
                if(ln.kind==LineKind::child)Check(i>0,"child after header");
            }
        }
    }
}
}  // namespace

int main() {
    PreviousMissionDrops();
    ArmorFloor();
    Generated();
    Lists();
    RawRows();
    ClassSlots();
    Badges();
    Specs();
    Fuzz();
    std::printf("weapon_list_logic: %d checks passed\n",checks);
    return 0;
}
