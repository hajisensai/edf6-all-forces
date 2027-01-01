#pragma once
#include "../src/base_view_logic.h"
// 整备各页的假数据：假的游戏侧（武器表、外观、兵种、ini）和一屋子人，经真的外壳（armory_nav.h）驱动。离线出图
// （tools/armory_shots.cpp）和逐控件的遍历测试（tests/armory_walk_test.cpp）共用。
#include "../src/armory_nav.h"
#include "../src/hardpoint_view_logic.h"
#include "../src/look_view_logic.h"
#include "../src/room_workspace_logic.h"
#include "../src/squad_view_logic.h"
#include "../src/weapon_view_logic.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace armoryfix {
namespace ar=crew::armory;
namespace nav=crew::armory::nav;
namespace rm=crew::roommenu;
namespace sp=crew::supportpages;
namespace rw=crew::armory::roomws;
namespace rv=crew::armory::roomview;
namespace pm=crew::pvp_match;
namespace wlist=crew::wlist;
namespace wpage=crew::armory::wpage;
namespace look=crew::armory::look;
using hudtext::Tx;

// --- 假的游戏侧 ---
inline std::map<std::wstring,int> rowOf;
inline int Row(const wchar_t* id) { const auto it=rowOf.emplace(id,static_cast<int>(rowOf.size())).first;return it->second; }
class Weapons final : public wpage::Game {
public:
    const wlist::Catalog* catalog=nullptr;
    std::array<std::array<int,wlist::kSlotsMost>,wpage::kClasses> on{};
    bool Ready() const noexcept override { return true; }
    int CurrentClass() const noexcept override { return cls; }
    int Classes() const noexcept override { return 6; }
    int cls=0;
    bool Read(int c,wlist::Loadout* out) noexcept override {
        out->owned=[](int row){ return row%5!=3; };
        out->badge=[](int row){ return row%11==0 ? wlist::Badge::fresh : wlist::Badge::none; };
        out->levelCap=-1;
        out->equipped=on[static_cast<std::size_t>(c)];
        return true;
    }
    wlist::Verdict Equip(int c,int s,int row) noexcept override { on[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)]=row;return wlist::Verdict::ok; }
    void Preview(int,int,int) noexcept override {}
    bool UseClass(int c) noexcept override { cls=c;return true; }
    void SaveFavourites(const std::set<std::wstring>&) noexcept override {}
    bool ReadSpec(int row,wlist::WeaponSpec* out) noexcept override {
        struct L { const wchar_t* label;const wchar_t* fmt;float v;int curve; };
        const float k=1.f+static_cast<float>(row%7)*0.13f;
        const L ls[]={{L"弹仓容量",L"$0",120*k,0},{L"连射速度",L"$0 发/秒",12*k,0},{L"伤害",L"$0",38.5f*k,0},
                      {L"射程",L"$0 米",150*k,0},{L"装填时间",L"$0 秒",2.4f*k,1},{L"命中精度",L"$0",0.7f,-1}};
        for(const L& l:ls){
            wlist::SpecLine ln;ln.label=l.label;ln.format=l.fmt;ln.nodes=3;
            wlist::SpecParam p;p.value=l.v;p.curve=l.curve;ln.params.push_back(p);out->push_back(ln);
        }
        return true;
    }
};
// 三个在发声的应用。
struct Discs final : look::Sources {
    disc_source::List list;
    Discs() { list.serial=1;for(const wchar_t* n:{L"Fushi",L"Spotify",L"Chrome"}){auto& a=list.apps[list.count++];wcscpy_s(a.name,n);a.live=true;} }
    void Watch(disc_source::List* out) noexcept override { *out=list; }
    bool Share(unsigned,int app) noexcept override { list.chosen=app;return true; }
    void Name(wchar_t (&out)[disc_source::kNameChars]) const noexcept override { wcscpy_s(out,list.chosen<0 ? L"" : list.apps[list.chosen].name); }
};
struct Look final : look::Game {
    look::Palette pal{};
    Discs discs;
    int accessory=0,outfit=1;
    bool listening=true,edf41=false;
    Look() {
        static const float base[12][3]={{.86f,.85f,.8f},{.55f,.55f,.52f},{.2f,.21f,.23f},{.7f,.15f,.12f},{.85f,.45f,.1f},{.85f,.75f,.2f},
                                        {.3f,.5f,.22f},{.15f,.4f,.35f},{.15f,.35f,.65f},{.2f,.2f,.5f},{.45f,.25f,.5f},{.75f,.5f,.55f}};
        for(int ch=0;ch<look::kChannels;++ch){
            pal.selected[ch]=ch;
            for(int i=0;i<look::kSwatches;++i)for(int c=0;c<4;++c)pal.rgba[ch][i][c]=c==3 ? 1.f : base[i%12][c];
        }
    }
    int Accessory() const noexcept override { return accessory; }
    bool Listening() const noexcept override { return listening; }
    void Equip(int a) noexcept override { accessory=a; }
    void Listen(bool on) noexcept override { listening=on; }
    look::Sources* DiscSources() noexcept override { return &discs; }
    bool Ready() const noexcept override { return true; }
    int CurrentClass() const noexcept override { return 0; }
    int Classes() const noexcept override { return 6; }
    int Outfit() const noexcept override { return outfit; }
    int WornOutfit() const noexcept override { return outfit<0 ? 0 : outfit; }
    bool Unlocked() const noexcept override { return true; }
    bool Edf41Offered(int c) const noexcept override { return c<4; }
    bool Edf41Chosen() const noexcept override { return edf41; }
    bool PickOutfit(const look::Option& o) noexcept override { outfit=o.outfit;edf41=o.edf41;return true; }
    bool ReadColours(int,int,look::Palette* o) noexcept override { *o=pal;return true; }
    bool PickColour(int,int,int ch,int i) noexcept override { pal.selected[ch]=i;return true; }
    bool ReadArmor(int,look::Armor* o) const noexcept override { *o=armor;return true; }
    bool PickArmor(int,int points,bool fixed) noexcept override { armor.used=points;armor.fixed=fixed;return true; }
    look::Armor armor{1850,1850,false,200.f,.5f};
};
class Classes final : public nav::Classes {
public:
    Weapons* g=nullptr;
    int Count() const noexcept override { return 6; }
    int Current() const noexcept override { return g->cls; }
    const wchar_t* Name(int c) const noexcept override {
        static const wchar_t* n[]={N_(L"突击兵"),N_(L"飞翼潜行兵"),N_(L"空袭兵"),N_(L"剑兵"),N_(L"载具手"),N_(L"刻印剑士")};
        return i18n::Tr(n[c]);
    }
    bool Use(int c) noexcept override { g->cls=c;return true; }
};
// 玩家 ini 里会有的几行（其余原版）。
inline std::size_t Ini(void*,const wchar_t* key,wchar_t* out,std::size_t cap) noexcept {
    static const struct { const wchar_t* k;const wchar_t* v; } kLines[]={
        {L"SupportVehicle_OWN_CRAWLER",L"GROUNDROBO01,CRAWLER,COMPACT_CANNON,COMPACT_CANNON,FK200,-,QSB45"}};
    out[0]=0;
    for(const auto& l:kLines)if(!_wcsicmp(l.k,key))wcscpy_s(out,cap,l.v);
    return std::wcslen(out);
}
inline bool Save(void*,const crew::roomui::SaveItem*,int,wchar_t*,std::size_t) noexcept { return true; }

struct Page {
    ar::View view;
    ar::baseview::BaseView baseView;
    sp::Model model;
    rm::Menu menu;
    wlist::Catalog catalog;
    Weapons weapons;
    Look lookGame;
    Classes classes;
    wpage::Texts wt;
    wpage::WeaponsPage page;
    ar::wview::Words wvw;
    ar::wview::WeaponView weaponView;
    sp::SquadEdit squad;
    sp::VehicleEdit vehicle;
    sp::squadview::SquadView squadView;
    sp::hardpointview::HardpointView hardView;
    look::Texts lt;
    look::LookEdit lookEdit;
    ar::lookview::LookView lookView;
    rw::RoomWorkspaceView roomView;
    rw::Data room;
    rv::Panel panel;
    rv::Words roomWords;
    nav::Hub hub;
    nav::HubState h;
    nav::HubWords hw;
    ar::Presets ps;
    ar::Words w;
    ar::StatusLines status;

    void Words() {
        for(int c=0;c<6;++c){wt.cls[c]=classes.Name(c);lt.cls[c]=wt.cls[c];}
        wt.slotFormat=hudtext::Tr(Tx::armorySlot);wt.empty=hudtext::Tr(Tx::armoryEmpty);wt.notReady=hudtext::Tr(Tx::armoryNoPlayer);
        wt.noWeapons=hudtext::Tr(Tx::armoryWpNone);wt.all=hudtext::Tr(Tx::armoryWpAll);wt.search=hudtext::Tr(Tx::armoryWpSearch);
        wt.owned=hudtext::Tr(Tx::armoryWpOwned);wt.expand=hudtext::Tr(Tx::armoryWpExpand);wt.collapse=hudtext::Tr(Tx::armoryWpCollapse);
        wt.badgeNew=hudtext::Tr(Tx::armoryWpNew);wt.badgeUp=hudtext::Tr(Tx::armoryWpUp);wt.previewOther=hudtext::Tr(Tx::armoryWpPreviewOther);
        wt.verdict[static_cast<int>(wlist::Verdict::notOwned)]=hudtext::Tr(Tx::armoryWpNotOwned);
        wt.verdict[static_cast<int>(wlist::Verdict::capped)]=hudtext::Tr(Tx::armoryWpCapped);
        wt.verdict[static_cast<int>(wlist::Verdict::wrongSlot)]=hudtext::Tr(Tx::armoryWpWrongSlot);
        wt.verdict[static_cast<int>(wlist::Verdict::duplicate)]=hudtext::Tr(Tx::armoryWpDuplicate);
        wt.verdict[static_cast<int>(wlist::Verdict::absent)]=hudtext::Tr(Tx::armoryWpAbsent);
        wt.lang=static_cast<int>(hudtext::InUse());
        wvw.ownedOnly=hudtext::Tr(Tx::armoryWvOwnedOnly);
        wvw.favourites=hudtext::Tr(Tx::armoryWvFavourites);wvw.versus=hudtext::Tr(Tx::armoryWvVersus);wvw.equipTo=hudtext::Tr(Tx::armoryWvEquipTo);
        wvw.equipped=hudtext::Tr(Tx::armoryWvEquipped);wvw.noSpec=hudtext::Tr(Tx::armoryWvNoSpec);
        static constexpr Tx kWv[]={Tx::armoryWvHintFav,Tx::armoryWvHintCat,Tx::armoryWvHintSlot,Tx::armoryWvHintSearch};
        for(std::size_t i=0;i<std::size(kWv);++i)wvw.hints[i]=hudtext::Tr(kWv[i]);
        lt.outfit=hudtext::Tr(Tx::armoryLookOutfit);lt.primary=hudtext::Tr(Tx::armoryLookPrimary);lt.secondary=hudtext::Tr(Tx::armoryLookSecondary);
        lt.accessory=hudtext::Tr(Tx::armoryLookAccessory);lt.accessories[0]=hudtext::Tr(Tx::armoryLookEmpty);
        lt.accessories[1]=hudtext::Tr(Tx::armoryLookDisc);lt.accessories[2]=hudtext::Tr(Tx::armoryLookBadge);
        lt.shareRange=hudtext::Tr(Tx::armoryLookShareRange);
        lt.receive=hudtext::Tr(Tx::armoryLookReceive);lt.reception[0]=hudtext::Tr(Tx::armoryLookMute);lt.reception[1]=hudtext::Tr(Tx::armoryLookListen);
        lt.mission=hudtext::Tr(Tx::armoryLookMission);lt.numbered=hudtext::Tr(Tx::armoryLookNumbered);lt.colour=hudtext::Tr(Tx::armoryLookColour);
        lt.armor=hudtext::Tr(Tx::armoryLookArmor);lt.armorMost=hudtext::Tr(Tx::armoryLookArmorMost);lt.edf41=hudtext::Tr(Tx::outfit41Item);lt.locked=hudtext::Tr(Tx::armoryLookLocked);
        lt.hintUse=hudtext::Tr(Tx::armoryLookHintUse);lt.hintClass=hudtext::Tr(Tx::armoryLookHintClass);
        w.actions[ar::kActNew]=hudtext::Tr(Tx::armoryActNew);w.actions[ar::kActCopy]=hudtext::Tr(Tx::armoryActCopy);
        w.actions[ar::kActRename]=hudtext::Tr(Tx::armoryActRename);w.actions[ar::kActDelete]=hudtext::Tr(Tx::armoryActDelete);
        w.actions[ar::kActStore]=hudtext::Tr(Tx::armoryActStore);w.actions[ar::kActUndo]=hudtext::Tr(Tx::armoryActUndo);
        w.actions[ar::kActShare]=hudtext::Tr(Tx::armoryActShare);w.actions[ar::kActImport]=hudtext::Tr(Tx::armoryActImport);
        w.actions[ar::kActTakeRoom]=hudtext::Tr(Tx::armoryActTakeRoom);
        w.renameTitle=hudtext::Tr(Tx::armoryRenameTitle);
        hw.sortie=hudtext::Tr(Tx::armoryHubSortie);hw.ready=hudtext::Tr(Tx::armoryRoomReady);hw.unready=hudtext::Tr(Tx::armoryRoomUnready);
        hw.next=hudtext::Tr(Tx::armoryHubNext);hw.hostPick=hudtext::Tr(Tx::armoryHubHostPick);
        rv::Words& r=roomWords;
        r.membersHead=hudtext::Tr(Tx::armoryRoomMembers);r.member=hudtext::Tr(Tx::armoryRoomMember);r.you=hudtext::Tr(Tx::armoryRoomYou);
        r.hostMark=hudtext::Tr(Tx::armoryRoomHostMark);r.armed=hudtext::Tr(Tx::armoryRoomArmed);r.notArmed=hudtext::Tr(Tx::armoryRoomNotArmed);
        r.hostPicks=hudtext::Tr(Tx::armoryRoomHostPicks);r.checking=hudtext::Tr(Tx::armoryRoomChecking);r.generating=hudtext::Tr(Tx::armoryRoomGenerating);
        r.failed=hudtext::Tr(Tx::armoryRoomFailed);r.old=hudtext::Tr(Tx::armoryRoomOld);r.startHead=hudtext::Tr(Tx::armoryRoomStart);
        r.startGo=hudtext::Tr(Tx::armoryRoomStartGo);r.rulesHead=hudtext::Tr(Tx::armoryRoomRules);
        r.rulesPrice=hudtext::Tr(Tx::armoryRoomRulesPrice);r.rulesOff=hudtext::Tr(Tx::armoryRoomRulesOff);r.rulesNone=hudtext::Tr(Tx::armoryRoomRulesNone);r.rulesWaiting=hudtext::Tr(Tx::armoryRoomRulesWaiting);
    }
    void Room(bool online) {
        room=rw::Data{};
        room.online=online;room.host=true;
        rv::Member m[7]{};
        static const wchar_t* names[]={L"hajimi",L"StormOne",L"夜航_西瓜",L"Commander-Of-The-Fourth-Fleet",L"moko",L"第八小队队长",L"rin"};
        for(int i=0;i<7;++i){
            _snprintf_s(m[i].id,_TRUNCATE,"0002%012d",i);
            m[i].ordinal=i;m[i].host=i==0;m[i].self=i==0;m[i].armed=i%3!=1;m[i].cls=i%4;
            m[i].files=i==4 ? rv::Files::generating : rv::Files::ready;m[i].missing=i==4 ? 3 : 0;
            ar::CopyText(m[i].displayName,std::size(m[i].displayName),names[i]);
        }
        const wchar_t* cn[6];for(int i=0;i<6;++i)cn[i]=classes.Name(i);
        const wchar_t* need[]={L"StormOne 还没有完成出击准备",L"moko 正在生成 3 个支援文件"};
        const bool warn[]={true,false};
        rv::Compose(m,7,cn,6,need,warn,2,false,roomWords,&panel);
        rv::ComposeRules(true,1.5f,L"轰炸机编队、卫星炮、自定义机甲",roomWords,&panel);
        ar::CopyText(room.roomName,std::size(room.roomName),L"全军出击 · 周六开荒房");
        ar::CopyText(room.missionTitle,std::size(room.missionTitle),L"M058 破坏者的巢穴 · 柏林");
        ar::CopyText(room.missionDifficulty,std::size(room.missionDifficulty),L"难度 INFERNO");
        room.weaponLimit=true;room.panel=&panel;room.hasRoomOffer=true;room.chatReady=room.kickReady=true;
        room.pvp.host=room.pvp.online=true;room.pvp.settings.enabled=true;
        room.pvp.settings.relations.preset=static_cast<std::uint8_t>(pm::Preset::custom);
        const auto pair=[this](int a,int b,int v){ room.pvp.settings.relations.rel[a][b]=room.pvp.settings.relations.rel[b][a]=static_cast<std::uint8_t>(v); };
        pair(0,1,pm::kFriend);pair(2,3,pm::kFriend);pair(4,5,pm::kNeutral);pair(5,6,pm::kNeutral);
        room.pvp.count=7;
        for(int i=0;i<7;++i){
            auto& l=room.pvp.lines[i];
            l.ordinal=i;l.host=l.self=i==0;l.hasPick=i!=1;l.acked=i%3==0;
            l.pick.faction=static_cast<std::uint8_t>(i%4);
        }
        static const wchar_t* chat[][2]={{L"StormOne",L"等我换个狙击"},{L"moko",L"支援文件还在生成，再等一下"},{L"第八小队队长",L"这关建议至少两个人带防空，上次地面全被飞的带走了，别都拿火箭筒"},{L"rin",L"好"}};
        room.chatCount=4;
        for(int i=0;i<4;++i){ar::CopyText(room.chat[i].sender,64,chat[i][0]);ar::CopyText(room.chat[i].text,ar::kTextMost,chat[i][1]);}
        roomView.SetData(&room);
        hub.room=online;
        int n=0;
        if(online)for(const wchar_t* s:{EDF_TR(L"战历"),EDF_TR(L"选项"),EDF_TR(L"房间设置"),EDF_TR(L"离开房间")})hub.system[n++]=s;
        else for(const wchar_t* s:{EDF_TR(L"战历"),EDF_TR(L"游戏设置、操作说明书"),EDF_TR(L"系统设置"),EDF_TR(L"返回标题")})hub.system[n++]=s;
        hub.systems=n;
    }
    void Setup() {
        classes.g=&weapons;
        Words();
        catalog=wlist::Catalog::BuildGenerated([](const wchar_t* id){ return Row(id); });
        weapons.catalog=&catalog;
        for(auto& c:weapons.on)c.fill(-1);
        page.Attach(&weapons,&catalog,&wt);
        // 每个兵种每个槽装上该槽第一把能装的
        for(int c=0;c<6;++c)
            for(int s=0;s<wlist::kSlotsMost;++s){
                wlist::Loadout l;weapons.Read(c,&l);
                int skip=s;
                for(const auto& kv:rowOf){
                    if(wlist::CheckEquip(catalog,l,c,s,kv.second)!=wlist::Verdict::ok)continue;
                    if(skip-->0)continue;
                    weapons.on[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)]=kv.second;break;
                }
            }
        page.Refresh();
        rm::Load(menu,rm::kDefaultUnits,rm::kDefaultUnitCount,&Ini,nullptr);
        sp::Bind(model,&menu);
        model.env=sp::Env{};model.env.previewOn=true;
        wcscpy_s(model.env.switchKey,L"X / LB");
        for(int k=sp::kFirstOwnKey;k<=sp::kOwnKeysLast;++k)_snwprintf_s(model.env.ownKey[k],_TRUNCATE,L"%d",k);
        model.saver=&Save;
        squad.Bind(&model);vehicle.Bind(&model);
        weaponView.Attach(&page,&wvw,true);
        squadView.Attach(&squad,true);hardView.Attach(&vehicle,true);
        lookEdit.Attach(&lookGame,&lt);lookView.Attach(&lookEdit,true);
        baseView.data={};baseView.data.available=true;
        baseView.data.state.supplies=520;
        baseView.data.state.samples=4;
        baseView.data.state.units[1].aliveSlotMask=5;
        crew::campaign::Restore(baseView.data.state.units[1],50);
        hub.views[nav::kBase]=&baseView;
        hub.views[nav::kWeapons]=&weaponView;hub.views[nav::kSquads]=&squadView;hub.views[nav::kVehicles]=&hardView;
        hub.views[nav::kLook]=&lookView;hub.views[nav::kRoom]=&roomView;
        hub.classes=&classes;hub.home=true;
        hub.mission=L"破坏者的巢穴 · 柏林";hub.missionDifficulty=L"难度 INFERNO";
        ps.count=3;ps.current=0;ps.modified=true;ps.canUndo=true;
        ar::CopyText(ps.names[0],ar::kTextMost,L"主力");ar::CopyText(ps.names[1],ar::kTextMost,L"对空");ar::CopyText(ps.names[2],ar::kTextMost,L"据守");
        Room(false);
    }
    void Go(int drawer) { nav::Open(h,ar::Input{},hub,drawer); }
    void Tap(int key,int times=1) {
        for(int i=0;i<times;++i){
            ar::Input in;in.held[key]=true;nav::Step(h,hub,ps,w,hw,in);
            nav::Step(h,hub,ps,w,hw,ar::Input{});
        }
    }
    void Type(const wchar_t* t) { ar::Input in;for(;*t && in.ntyped<crew::ime::kTypedMost;++t)in.typed[in.ntyped++]=*t;nav::Step(h,hub,ps,w,hw,in); }
    void Click(const ar::skin::Rect& r) {
        ar::Input in;in.pointer=true;in.x=(r.x0+r.x1)/2;in.y=(r.y0+r.y1)/2;
        nav::Step(h,hub,ps,w,hw,in);
        in.held[ar::kMouseLeft]=true;nav::Step(h,hub,ps,w,hw,in);
        in.held[ar::kMouseLeft]=false;nav::Step(h,hub,ps,w,hw,in);
    }
    bool Unit(const wchar_t* key) {   // 载具页的光标到这个单位
        for(int r=0;r<vehicle.Rows();++r)
            if(!_wcsicmp(vehicle.UnitOfRow(r)->key,key)){hardView.Open(r,0);h.focus.id=hardView.Home(-1);return true;}
        std::printf("no unit %ls\n",key);return false;
    }
};
}  // namespace armoryfix
