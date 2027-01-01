#pragma once
// 整备界面的每一页、每个弹窗怎么走到，和一帧键盘、手柄、鼠标输入：遍历测试（armory_walk_test.cpp）和离线出图
// （tools/armory_shots.cpp）用同一份。
#include "armory_fixture.h"
#include "armory_view_check.h"
#include "../src/armory_keys.h"
#include <functional>
#include <string>
#include <vector>

namespace armoryscene {
using namespace armoryfix;
namespace ck=armorycheck;
namespace focus=crew::armory::focus;
namespace popup=crew::armory::popup;
namespace vk=crew::armory::keys::vk;
namespace pad=crew::armory::keys::pad;
namespace skin=crew::armory::skin;
namespace ui=crew::armory::ui;
using ar::keys::PadDir;
using rwv=rw::RoomWorkspaceView;
using hpv=sp::hardpointview::HardpointView;
using sqv=sp::squadview::SquadView;
constexpr int kDisc=3*ar::lookview::LookView::kRowStep+1;   // 共享唱片那一格
inline Page page;            // 大：静态
inline std::string sceneBad;   // 场景没走到（空：都走到了）

// ---- 一帧输入 ----
inline nav::HubEffects last;       // 最近几帧里做了什么（Clear 清）
inline rw::Action act;             // 房间页递出去的动作
inline void Clear() { last=nav::HubEffects{};act=rw::Action{}; }
inline void Frame(const ar::Input& in) {
    const nav::HubEffects e=nav::Step(page.h,page.hub,page.ps,page.w,page.hw,in);
    if(e.fx.op!=ar::Op::none || e.fx.close)last.fx=e.fx;
    last.sortie|=e.sortie;last.ready|=e.ready;last.classChanged|=e.classChanged;last.nextPlayer|=e.nextPlayer;
    last.roomCopy|=e.roomCopy;last.roomPaste|=e.roomPaste;if(e.system>=0)last.system=e.system;
    rw::Action a;
    if(page.roomView.TakeAction(&a))act=a;
}
inline std::string Effects() {
    char b[256];
    std::snprintf(b,sizeof(b),"op%d#%d close%d sortie%d ready%d class%d next%d copy%d paste%d sys%d room%d/%s/%d.%d.%d.%d.%d.%d.%d/%.2f",static_cast<int>(last.fx.op),
        last.fx.index,last.fx.close,last.sortie,last.ready,last.classChanged,last.nextPlayer,last.roomCopy,last.roomPaste,last.system,
        static_cast<int>(act.kind),act.memberId,static_cast<int>(act.pvp.change),act.pvp.fA,act.pvp.fB,act.pvp.rel,act.pvp.preset,act.pvp.pick.faction,act.pvp.pick.role,
        static_cast<double>(act.scale));
    return b;
}
inline const std::string kNothing=[]{ Clear();return Effects(); }();
inline bool Did() { return Effects()!=kNothing; }
// 键盘：按下的虚拟键（-1 结尾）；下一帧松开。
inline ar::Input Keys(std::initializer_list<int> down) {
    ar::Input in;
    ar::keys::Keyboard([&](int k){ for(const int d:down)if(d==k)return true;return false; },nav::Typing(page.h,page.hub),&in);
    return in;
}
inline void Kbd(std::initializer_list<int> down) { Frame(Keys(down));Frame(ar::Input{}); }
inline void PadTap(unsigned buttons,PadDir d=PadDir::none,bool lt=false,bool rt=false) {
    ar::Input in;in.pad=true;
    ar::keys::Pad(buttons,d,lt,rt,&in);
    Frame(in);
    ar::Input up;up.pad=true;
    Frame(up);
}
inline ar::Input At(float x,float y,bool down=false,int wheel=0) { ar::Input in;in.pointer=true;in.x=x;in.y=y;in.held[ar::kMouseLeft]=down;in.wheel=wheel;return in; }
inline void ClickAt(float x,float y) { Frame(At(x,y));Frame(At(x,y,true));Frame(At(x,y)); }

// ---- 看 ----
inline focus::Spots Spots() {
    focus::Spots s;
    if(page.h.screen.popup==ar::Popup::none)nav::detail::AllSpots(page.h,page.hub,page.ps,&s);
    else popup::Spots(page.h.screen,page.ps,page.hub.systems,&s);
    return s;
}
inline focus::Focus& F() { return page.h.screen.popup==ar::Popup::none ? page.h.focus : page.h.menu; }
inline void Draw() { nav::Build(page.h,page.hub,page.ps,page.w,page.hw,&page.status,&page.view); }
inline const ar::Layer& Shown() { return page.view.layer[page.h.screen.popup==ar::Popup::none ? 0 : 1]; }
inline void Idle() { ar::Input in;in.pad=page.h.pad;Frame(in); }

// ---- 每一页 ----
struct Scene { const char* name; std::function<void()> set; };
inline void Fresh(bool online,int drawer) {
    page.ps.current=0;page.ps.canUndo=true;page.ps.roomOffer=false;page.hub.localPlayer=-1;page.hub.ready=false;page.weapons.cls=0;page.page.ClearSearch();
    page.Room(online);page.Go(drawer);Idle();
}
inline void OnUnit(const wchar_t* key) { Fresh(false,nav::kVehicles);page.Unit(key);Idle(); }
inline void UseSpot(int id) {
    const focus::Spots s=Spots();
    const focus::Spot* p=s.Find(id);
    if(!p){sceneBad+=" no spot "+std::to_string(id);return;}
    ClickAt((p->r.x0+p->r.x1)/2,(p->r.y0+p->r.y1)/2);
}
inline int LineOf(const wchar_t* key) {
    const auto& l=page.hardView.List();
    for(std::size_t i=0;i<l.size();++i)if(key ? l[i].row>=0 && !_wcsicmp(page.vehicle.UnitOfRow(l[i].row)->key,key) : l[i].row<0 && l[i].group==sp::hardpointview::kGroupCrew)
        return hpv::kLineId+static_cast<int>(i);
    return -1;
}
inline void Unfold() { OnUnit(L"STRIKE");UseSpot(LineOf(nullptr)); }
inline const std::vector<Scene>& Scenes() {
    static const std::vector<Scene> k={
        {"base",[]{Fresh(false,nav::kBase);}},
        {"base-roster",[]{Fresh(false,nav::kBase);UseSpot(1);UseSpot(11);Idle();}},
        {"weapons",[]{Fresh(false,nav::kWeapons);}},
        {"weapons-series",[]{Fresh(false,nav::kWeapons);Kbd({vk::kDown});Kbd({vk::kReturn});Kbd({vk::kDown});}},
        {"weapons-search",[]{Fresh(false,nav::kWeapons);Kbd({vk::kSlash});page.Type(L"雷");Kbd({vk::kReturn});}},
        {"weapons-empty",[]{Fresh(false,nav::kWeapons);Kbd({vk::kSlash});page.Type(L"zzzz");Kbd({vk::kReturn});}},
        {"look",[]{Fresh(false,nav::kLook);}},
        {"look-source",[]{Fresh(false,nav::kLook);UseSpot(kDisc);Idle();}},
        {"squads",[]{Fresh(false,nav::kSquads);}},
        {"squads-seven",[]{Fresh(false,nav::kSquads);for(int i=0;i<6;++i)UseSpot(sqv::kAddId);Idle();}},
        {"vehicles-jet",[]{OnUnit(L"STRIKE");}},
        {"vehicles-pylon",[]{OnUnit(L"STRIKE");UseSpot(hpv::kItemId+2);}},
        {"vehicles-tank",[]{OnUnit(L"TANK_CREWED");}},
        {"vehicles-crawler",[]{OnUnit(L"OWN_CRAWLER");}},
        {"vehicles-part",[]{OnUnit(L"OWN_CRAWLER");UseSpot(hpv::kItemId+2);}},
        {"vehicles-crews",[]{Unfold();}},
        {"vehicles-crew",[]{Unfold();UseSpot(LineOf(nullptr)+1);}},
        {"room",[]{Fresh(true,nav::kRoom);}},
        {"room-preset",[]{Fresh(true,nav::kRoom);page.room.pvp.settings.relations.preset=0;Idle();}},
        {"room-peace",[]{Fresh(true,nav::kRoom);page.room.pvp.settings.enabled=false;page.room.canShare=true;Idle();}},
        {"room-guest",[]{Fresh(true,nav::kRoom);page.room.host=page.room.pvp.host=false;page.room.canShare=true;Idle();}},
        {"room-offline",[]{Fresh(false,nav::kRoom);}},
        {"split-screen",[]{Fresh(false,nav::kWeapons);page.hub.localPlayer=0;Idle();}},
        {"no-undo",[]{Fresh(false,nav::kWeapons);page.ps.canUndo=false;Idle();}},
        {"presets",[]{Fresh(false,nav::kWeapons);Kbd({'F'});}},
        {"presets-new",[]{Fresh(false,nav::kWeapons);page.ps.current=-1;Kbd({'F'});}},
        {"rename",[]{Fresh(false,nav::kWeapons);Kbd({'F'});UseSpot(popup::kAct+ar::kActRename);}},
        {"ask-delete",[]{Fresh(false,nav::kWeapons);Kbd({'F'});UseSpot(popup::kAct+ar::kActDelete);}},
        {"ask-kick",[]{Fresh(true,nav::kRoom);UseSpot(rwv::kKickId+3);}},
        {"system",[]{Fresh(false,nav::kWeapons);Kbd({vk::kEscape});}},
    };
    return k;
}

}  // namespace armoryscene
