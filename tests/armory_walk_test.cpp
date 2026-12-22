// 整备界面逐控件遍历：真的外壳和页面（armory_nav.h + 各页 *_view_logic.h）、真的键位表（armory_keys.h），游戏侧是假
// 数据（armory_fixture.h）。每一页、每个弹窗的每个能点的东西：
//   - 画面：四种语言下文字不越界、不截断、不互相压，对比度 4.5:1；能点的不小于 40 px、不出页面、互不重叠、和画出来的
//     框一致；不能用的和没选中的看得出区别。
//   - 操作：键盘方向键和手柄十字键都走得到；Enter、A、鼠标点击结果相同；按下后移开再松开什么都不发生；危险动作先问；
//     弹窗开着时背后的页面收不到输入；滚轮不改值；拖模型不误点；Esc / B 一次一层；底栏写着的键都有用。
//   - 乱按几万帧，焦点始终在一个看得见、能用的东西上。
#include "armory_fixture.h"
#include "armory_view_check.h"
#include "../src/armory_keys.h"
#include "../src/ui_fit.h"
#include <cstring>
#include <deque>
#include <functional>
#include <memory>

namespace {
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
int failures=0,checks=0;
std::map<std::string,int> tally;
void Check(bool ok,const char* kind,const std::string& what) {
    ++checks;
    if(ok)return;
    ++failures;
    if(tally[kind]++<12)std::printf("FAIL [%s] %s\n",kind,what.c_str());
}
Page page;

// ---- 存下来、放回去的一页（指针都指在 page 里，放回同一个对象仍然有效；大的武器表不动） ----
struct Snap {
    nav::HubState h;ar::Presets ps;Weapons weapons;Look look;wpage::WeaponsPage page;look::LookEdit lookEdit;rm::Menu menu;sp::Model model;
    sp::SquadEdit squad;sp::VehicleEdit vehicle;ar::wview::WeaponView weaponView;sqv squadView;hpv hardView;ar::lookview::LookView lookView;
    rwv roomView;rw::Data room;rv::Panel panel;
    void Take() {
        h=::page.h;ps=::page.ps;weapons=::page.weapons;look=::page.lookGame;page=::page.page;lookEdit=::page.lookEdit;menu=::page.menu;model=::page.model;
        squad=::page.squad;vehicle=::page.vehicle;weaponView=::page.weaponView;squadView=::page.squadView;hardView=::page.hardView;
        lookView=::page.lookView;roomView=::page.roomView;room=::page.room;panel=::page.panel;
    }
    void Put() const {
        ::page.h=h;::page.ps=ps;::page.weapons=weapons;::page.lookGame=look;::page.page=page;::page.lookEdit=lookEdit;::page.menu=menu;::page.model=model;
        ::page.squad=squad;::page.vehicle=vehicle;::page.weaponView=weaponView;::page.squadView=squadView;::page.hardView=hardView;
        ::page.lookView=lookView;::page.roomView=roomView;::page.room=room;::page.panel=panel;
    }
};
std::unique_ptr<Snap> Now() { auto s=std::make_unique<Snap>();s->Take();return s; }

// ---- 一帧输入 ----
nav::HubEffects last;       // 最近几帧里做了什么（Clear 清）
rw::Action act;             // 房间页递出去的动作
void Clear() { last=nav::HubEffects{};act=rw::Action{}; }
void Frame(const ar::Input& in) {
    const nav::HubEffects e=nav::Step(page.h,page.hub,page.ps,page.w,page.hw,in);
    if(e.fx.op!=ar::Op::none || e.fx.close)last.fx=e.fx;
    last.sortie|=e.sortie;last.ready|=e.ready;last.classChanged|=e.classChanged;last.nextPlayer|=e.nextPlayer;
    last.roomCopy|=e.roomCopy;last.roomPaste|=e.roomPaste;if(e.system>=0)last.system=e.system;
    rw::Action a;
    if(page.roomView.TakeAction(&a))act=a;
}
std::string Effects() {
    char b[256];
    std::snprintf(b,sizeof(b),"op%d#%d close%d sortie%d ready%d class%d next%d copy%d paste%d sys%d room%d/%d/%d.%d.%d.%d.%d.%d.%d/%.2f",static_cast<int>(last.fx.op),
        last.fx.index,last.fx.close,last.sortie,last.ready,last.classChanged,last.nextPlayer,last.roomCopy,last.roomPaste,last.system,
        static_cast<int>(act.kind),act.memberIndex,static_cast<int>(act.pvp.change),act.pvp.fA,act.pvp.fB,act.pvp.rel,act.pvp.preset,act.pvp.pick.faction,act.pvp.pick.role,
        static_cast<double>(act.scale));
    return b;
}
const std::string kNothing=[]{ Clear();return Effects(); }();
bool Did() { return Effects()!=kNothing; }
// 键盘：按下的虚拟键（-1 结尾）；下一帧松开。
ar::Input Keys(std::initializer_list<int> down) {
    ar::Input in;
    ar::keys::Keyboard([&](int k){ for(const int d:down)if(d==k)return true;return false; },nav::Typing(page.h,page.hub),&in);
    return in;
}
void Kbd(std::initializer_list<int> down) { Frame(Keys(down));Frame(ar::Input{}); }
void PadTap(unsigned buttons,PadDir d=PadDir::none,bool lt=false,bool rt=false) {
    ar::Input in;in.pad=true;
    ar::keys::Pad(buttons,d,lt,rt,&in);
    Frame(in);
    ar::Input up;up.pad=true;
    Frame(up);
}
ar::Input At(float x,float y,bool down=false,int wheel=0) { ar::Input in;in.pointer=true;in.x=x;in.y=y;in.held[ar::kMouseLeft]=down;in.wheel=wheel;return in; }
void ClickAt(float x,float y) { Frame(At(x,y));Frame(At(x,y,true));Frame(At(x,y)); }

// ---- 看 ----
focus::Spots Spots() {
    focus::Spots s;
    if(page.h.screen.popup==ar::Popup::none)nav::detail::AllSpots(page.h,page.hub,page.ps,&s);
    else popup::Spots(page.h.screen,page.ps,page.hub.systems,&s);
    return s;
}
focus::Focus& F() { return page.h.screen.popup==ar::Popup::none ? page.h.focus : page.h.menu; }
void Draw() { nav::Build(page.h,page.hub,page.ps,page.w,page.hw,&page.status,&page.view); }
const ar::Layer& Shown() { return page.view.layer[page.h.screen.popup==ar::Popup::none ? 0 : 1]; }
std::string Texts() {   // 画出来的字
    Draw();
    std::string s=std::to_string(page.h.drawer)+"/"+std::to_string(static_cast<int>(page.h.screen.popup));
    for(const ar::Layer& l:page.view.layer)for(int i=0;i<l.nt;++i){s+='|';s+=ck::Utf8(l.texts[i].s);}
    return s;
}
std::string Picture() {   // 字和色块，全部（底栏除外）
    std::string s=Texts();
    for(const ar::Layer& l:page.view.layer)s.append(reinterpret_cast<const char*>(l.quads.q),sizeof(l.quads.q[0])*static_cast<std::size_t>(l.quads.n));
    return s;
}
// 存进存档、ini 的东西。
std::string Values() {
    std::string s=std::to_string(page.weapons.cls)+","+std::to_string(page.lookGame.accessory)+","+std::to_string(page.lookGame.outfit)+","+
        std::to_string(page.lookGame.edf41)+","+std::to_string(page.lookGame.listening)+","+std::to_string(page.lookGame.armor.used)+","+
        std::to_string(page.lookGame.discs.list.chosen)+","+std::to_string(page.squadView.HasPendingEdits())+std::to_string(page.hardView.HasPendingEdits());
    for(const int c:page.lookGame.pal.selected)s+=","+std::to_string(c);
    for(const auto& c:page.weapons.on)for(const int r:c)s+=","+std::to_string(r);
    return s;
}
int Level() {   // 弹窗开着、页里又打开了一层、在打字
    const nav::DrawerView& v=*page.hub.views[page.h.drawer];
    return static_cast<int>(page.h.screen.popup)*100+(v.Typing() ? 10 : 0)+(v.BackWord(page.h.focus.id) ? 1 : 0);
}
std::string Place() { return std::to_string(page.h.drawer)+"."+std::to_string(static_cast<int>(page.h.screen.popup))+"."+std::to_string(page.hardView.At().row)+"."+
                             std::to_string(page.hardView.Opened())+"."+std::to_string(page.weapons.cls); }
void Idle() { ar::Input in;in.pad=page.h.pad;Frame(in); }

// ---- 每一页 ----
struct Scene { const char* name; std::function<void()> set; };
void Fresh(bool online,int drawer) {
    page.ps.current=0;page.ps.canUndo=true;page.ps.roomOffer=false;page.hub.localPlayer=-1;page.hub.ready=false;page.weapons.cls=0;page.page.ClearSearch();
    page.Room(online);page.Go(drawer);Idle();
}
void OnUnit(const wchar_t* key) { Fresh(false,nav::kVehicles);page.Unit(key);Idle(); }
void UseSpot(int id) {
    const focus::Spots s=Spots();
    const focus::Spot* p=s.Find(id);
    if(!p){Check(false,"scene","no spot "+std::to_string(id));return;}
    ClickAt((p->r.x0+p->r.x1)/2,(p->r.y0+p->r.y1)/2);
}
int LineOf(const wchar_t* key) {
    const auto& l=page.hardView.List();
    for(std::size_t i=0;i<l.size();++i)if(key ? l[i].row>=0 && !_wcsicmp(page.vehicle.UnitOfRow(l[i].row)->key,key) : l[i].row<0 && l[i].group==sp::hardpointview::kGroupCrew)
        return hpv::kLineId+static_cast<int>(i);
    return -1;
}
void Unfold() { OnUnit(L"STRIKE");UseSpot(LineOf(nullptr)); }
const std::vector<Scene>& Scenes() {
    static const std::vector<Scene> k={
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
        {"no-undo",[]{Fresh(false,nav::kSquads);page.ps.canUndo=false;Idle();}},
        {"presets",[]{Fresh(false,nav::kWeapons);Kbd({'F'});}},
        {"presets-new",[]{Fresh(false,nav::kWeapons);page.ps.current=-1;Kbd({'F'});}},
        {"rename",[]{Fresh(false,nav::kWeapons);Kbd({'F'});UseSpot(popup::kAct+ar::kActRename);}},
        {"ask-delete",[]{Fresh(false,nav::kWeapons);Kbd({'F'});UseSpot(popup::kAct+ar::kActDelete);}},
        {"ask-kick",[]{Fresh(true,nav::kRoom);UseSpot(rwv::kKickId+3);}},
        {"system",[]{Fresh(false,nav::kWeapons);Kbd({vk::kEscape});}},
    };
    return k;
}

// 名字、武器和模型的长名可以截断，界面自己的词不行。
bool Named(const wchar_t* s) {
    for(const wchar_t* n:{L"Commander-Of-The-Fourth-Fleet"})if(std::wcsstr(s,n))return true;
    return false;
}
std::string Title(const Scene& s,int lang) { return std::string(s.name)+" lang"+std::to_string(lang)+": "; }

void Readable(const Scene& s,int lang) {
    Draw();
    std::vector<std::string> bad;
    ck::Rgb base=ck::Of(0xFF000000u|crew::uiskin::ScreenBase(crew::uiskin::Current().bg));
    ck::Rules k;
    k.off=ui::kOff;k.mayCut=&Named;
    ck::Check(Shown(),base,k,&bad);
    checks+=Shown().nt;
    for(const std::string& b:bad)Check(false,b.substr(0,b.find_first_of(" :")).c_str(),Title(s,lang)+b);
}
// 能点的：大小、位置、互不重叠、和画出来的框一致。
void HitAreas(const Scene& s,int lang) {
    const focus::Spots all=Spots();
    Check(all.n>0 && !all.dropped,"spots",Title(s,lang)+"none, or too many");
    const auto keep=Now();
    for(int i=0;i<all.n;++i){
        const focus::Spot& a=all.s[i];
        const std::string who=Title(s,lang)+"#"+std::to_string(a.id);
        Check(a.r.W()>=39.99f && a.r.H()>=39.99f,"small",who+" is "+std::to_string(a.r.W())+" x "+std::to_string(a.r.H()));
        Check(a.r.x0>=0 && a.r.y0>=0 && a.r.x1<=skin::kWidth && a.r.y1<=crew::uichrome::kFootTop,"offpage",who);
        for(int j=i+1;j<all.n;++j){
            const focus::Spot& b=all.s[j];
            const float w=(std::min)(a.r.x1,b.r.x1)-(std::max)(a.r.x0,b.r.x0),h=(std::min)(a.r.y1,b.r.y1)-(std::max)(a.r.y0,b.r.y0);
            Check(!(w>0.5f && h>0.5f),"overlap",who+" and #"+std::to_string(b.id));
        }
        if(a.usable){F().id=a.id;F().at=a.r;F().zone=a.zone;}
        Draw();
        skin::Rect box{9999,9999,-1,-1};   // 落在它里面的色块合起来（底、边框）
        const ar::Layer& l=Shown();
        for(int q=0;q<l.quads.n;++q){
            const auto& xy=l.quads.q[q].xy;
            const float x0=(std::min)(xy[0][0],xy[2][0]),y0=(std::min)(xy[0][1],xy[1][1]),x1=(std::max)(xy[1][0],xy[3][0]),y1=(std::max)(xy[2][1],xy[3][1]);
            if(x0<a.r.x0-3.5f || y0<a.r.y0-3.5f || x1>a.r.x1+3.5f || y1>a.r.y1+3.5f)continue;
            box=skin::Rect{(std::min)(box.x0,x0),(std::min)(box.y0,y0),(std::max)(box.x1,x1),(std::max)(box.y1,y1)};
        }
        const bool drawn=std::fabs(box.x0-a.r.x0)<=3.5f && std::fabs(box.y0-a.r.y0)<=3.5f && std::fabs(box.x1-a.r.x1)<=3.5f && std::fabs(box.y1-a.r.y1)<=3.5f;
        Check(drawn || !a.usable,"drawn",who+" has no box of its size on the picture");
        keep->Put();
    }
}
// 底栏放得下。
void KeyBar(const Scene& s,int lang,bool withPad) {
    page.h.pad=withPad;
    Draw();
    const ar::Chrome& c=page.view.chrome;
    crew::uichrome::Key keys[crew::uichrome::kMostKeys];
    crew::uichrome::Measured m[crew::uichrome::kMostKeys];
    crew::uichrome::Placed at[crew::uichrome::kMostKeys];
    for(int i=0;i<c.keys;++i){
        const ar::ChromeKey& k=c.key[i];
        for(int j=0;j<2;++j){
            keys[i].pad[j]=k.pad[j];keys[i].kbd[j]=k.kbd[j];
            m[i].pad[j]=static_cast<float>(ck::WidthOf(k.pad[j],crew::uichrome::kPadTextSize));
            m[i].kbd[j]=static_cast<float>(ck::WidthOf(k.kbd[j],crew::uichrome::kKbdTextSize));
        }
        keys[i].label=k.label;keys[i].right=k.right;
        m[i].label=static_cast<float>(ck::WidthOf(k.label,crew::uichrome::kLabelSize));
    }
    const int shown=crew::uichrome::LayOutBottom(keys,m,c.keys,at);
    Check(shown==c.keys && c.keys>0,"keybar",Title(s,lang)+(withPad ? "pad" : "keyboard")+" shows "+std::to_string(shown)+" of "+std::to_string(c.keys));
    page.h.pad=false;
}
// 各种分辨率：指针换算到设计坐标再换回来，每个能点的中心都点中它自己，且在屏幕里。
void Resolutions(const Scene& s) {
    const focus::Spots all=Spots();
    static const float kRes[][2]={{960,540},{1920,1080},{2560,1440},{3440,1440},{5760,3240},{1920,1200}};
    for(const auto& r:kRes){
        const crew::uifit::Map m=crew::uifit::Fit(r[0],r[1]);
        for(int i=0;i<all.n;++i){
            const skin::Rect& q=all.s[i].r;
            const float px=m.ox+m.sx*(q.x0+q.x1)/2,py=m.oy+m.sy*(q.y0+q.y1)/2;
            const crew::uifit::Pt d=crew::uifit::FromStretched(px/r[0]*crew::uifit::kW,py/r[1]*crew::uifit::kH,r[0]/r[1]);
            const focus::Spot* hit=all.At(d.x,d.y);
            Check(px>0 && py>0 && px<r[0] && py<r[1] && hit && hit->id==all.s[i].id,"resolution",Title(s,0)+std::to_string(static_cast<int>(r[0]))+" #"+std::to_string(all.s[i].id));
        }
    }
}
// 方向键一步步走：从刚进来的焦点出发，每个能用的都到得了。
void Reach(const Scene& s,bool withPad) {
    const focus::Spots all=Spots();
    const std::string home=Place();
    std::set<int> left;
    for(int i=0;i<all.n;++i)if(all.s[i].usable)left.insert(all.s[i].id);
    std::set<std::string> seen;
    std::deque<std::unique_ptr<Snap>> todo;
    const auto visit=[&]{
        // 载具页的光标走到哪台就看哪台：别的几行到了就算
        if(Place()==home || (page.h.drawer==nav::kVehicles && F().id>=hpv::kLineId && F().id<hpv::kPickId))left.erase(F().id);
        const std::string key=Place()+"/"+std::to_string(F().id);
        if(seen.insert(key).second)todo.push_back(Now());
    };
    const auto start=Now();
    visit();
    while(!todo.empty() && !left.empty() && seen.size()<3000){
        const std::unique_ptr<Snap> from=std::move(todo.front());
        todo.pop_front();
        for(int d=0;d<4;++d){
            from->Put();
            if(withPad)PadTap(0,d==0 ? PadDir::up : d==1 ? PadDir::down : d==2 ? PadDir::left : PadDir::right);
            else Kbd({d==0 ? vk::kUp : d==1 ? vk::kDown : d==2 ? vk::kLeft : vk::kRight});
            visit();
        }
    }
    start->Put();
    checks+=all.n;
    for(const int id:left)Check(false,"reach",Title(s,0)+(withPad ? "pad" : "keys")+" never gets to #"+std::to_string(id));
}
// 每个能点的：三种输入同样的结果；不能用的什么都不做；移开松手不算；危险的先问。
void Fires(const Scene& s) {
    const focus::Spots all=Spots();
    const auto start=Now();
    for(int i=0;i<all.n;++i){
        const focus::Spot& a=all.s[i];
        const std::string who=Title(s,0)+"#"+std::to_string(a.id);
        // 值左右调的：点右边的箭头 = Enter 加一
        const bool steps=page.h.screen.popup==ar::Popup::none && a.id<nav::kShell && page.hub.views[page.h.drawer]->Steps(a.id);
        const float x=steps ? a.r.x1-10.f : (a.r.x0+a.r.x1)/2,y=(a.r.y0+a.r.y1)/2;
        // 鼠标移上去：焦点到它；按下、移开、松开：什么都不发生
        start->Put();
        Frame(At(5,5));Frame(At(x,y));
        Check(a.usable ? F().id==a.id : F().id!=a.id,"hover",who);
        std::string before=Texts();const std::string stored=Values();
        const std::string idle=Picture();
        Clear();
        Frame(At(x,y,true));
        const bool nameBox=page.h.screen.popup==ar::Popup::rename && a.id==popup::kName;   // 一直在打字，按它没有别的
        if(a.usable && !nameBox)Check(Picture()!=idle,"pressed look",who);
        Check(!Did() && Values()==stored,"press",who+" already acts on the press");
        Frame(At(5,1070,true));Frame(At(5,1070));
        Check(!Did() && Texts()==before && Values()==stored,"outside",who+" let go beside it");
        // 点
        start->Put();
        Frame(At(5,5));Frame(At(x,y));
        before=Texts();
        const std::string was=Picture();
        Clear();
        Frame(At(x,y,true));Frame(At(x,y));Frame(At(x,y));
        const std::string clicked=Effects()+Texts()+Values();
        const bool did=Did() || Picture()!=was || Values()!=stored;
        const int level=static_cast<int>(page.h.screen.popup);
        if(!a.usable){Check(!Did() && Texts()==before && Values()==stored,"disabled",who+" acts");continue;}
        if(a.danger)Check(level==static_cast<int>(ar::Popup::ask) && !Did() && Values()==stored,"danger",who+" does not ask");
        // Enter、A
        for(const bool withPad:{false,true}){
            start->Put();
            Idle();
            F().To(Spots().Find(a.id));
            Idle();
            Clear();
            if(withPad)PadTap(pad::kA);else Kbd({vk::kReturn});
            const std::string got=Effects()+Texts()+Values();
            Check(got==clicked,"same",who+(withPad ? " A" : " Enter")+" is not the click");
        }
        // 点了没反应的：只能是已经生效的那一个
        start->Put();
        const wchar_t* const verb=page.h.screen.popup==ar::Popup::none && a.id<nav::kShell ? page.hub.views[page.h.drawer]->Verb(a.id) : L"";
        page.h.focus.id=page.h.menu.id=focus::kNone;Draw();
        bool inForce=!verb;   // 底栏没给它写 Enter
        const ar::Layer& l=Shown();
        for(int q=0;q<l.quads.n;++q){
            const auto& c=l.quads.q[q];
            const bool in=c.xy[0][0]>=a.r.x0-1 && c.xy[0][1]>=a.r.y0-1 && c.xy[3][0]<=a.r.x1+1 && c.xy[3][1]<=a.r.y1+1;
            inForce=inForce || (in && (c.argb[0]==ui::Accent() || c.argb[0]==skin::kText));
        }
        for(int t=0;t<l.nt;++t)inForce=inForce || (l.texts[t].s[0]==L'\x25C6' && a.r.Contains(l.texts[t].x,l.texts[t].y));
        Check(did || inForce,"dead",who+" does nothing and does not look chosen");
    }
    start->Put();
}
// 一问：取消什么都没变、焦点回到原处；确定才做。
void Dangers(const Scene& s) {
    if(page.h.screen.popup!=ar::Popup::none)return;
    const focus::Spots all=Spots();
    const auto start=Now();
    for(int i=0;i<all.n;++i){
        const focus::Spot& a=all.s[i];
        if(!a.danger || !a.usable)continue;
        const std::string who=Title(s,0)+"#"+std::to_string(a.id);
        start->Put();
        F().To(&a);Idle();
        const std::string texts=Texts(),values=Values();
        Clear();
        Kbd({vk::kReturn});
        Kbd({vk::kReturn});   // 焦点在「取消」上
        Check(page.h.screen.popup==ar::Popup::none && !Did() && Texts()==texts && Values()==values && F().id==a.id,"cancel",who);
        Kbd({vk::kReturn});
        Kbd({vk::kEscape});
        Check(page.h.screen.popup==ar::Popup::none && !Did() && Texts()==texts && F().id==a.id,"cancel",who+" by Esc");
        Kbd({vk::kReturn});
        Kbd({vk::kRight});Kbd({vk::kReturn});
        Check(page.h.screen.popup==ar::Popup::none && (Did() || Texts()!=texts),"confirm",who+" said yes to does nothing");
    }
    start->Put();
}
// 弹窗开着：在背后的页面上点、滚、按快捷键，页面不变。
void PopupOwnsInput(const Scene& s) {
    if(page.h.screen.popup==ar::Popup::none)return;
    const auto start=Now();
    focus::Spots behind;
    nav::detail::AllSpots(page.h,page.hub,page.ps,&behind);
    const std::string values=Values();
    const int drawer=page.h.drawer,at=page.h.focus.id;
    for(int i=0;i<behind.n;++i){
        const skin::Rect& r=behind.s[i].r;
        const float x=(r.x0+r.x1)/2,y=(r.y0+r.y1)/2;
        start->Put();
        if(popup::Inside(page.h.screen,page.hub.systems,x,y))continue;
        Clear();
        Frame(At(x,y));Frame(At(x,y,false,-3));
        Check(page.h.focus.id==at,"behind",Title(s,0)+"the page's focus follows the pointer");
        Frame(At(x,y,true));Frame(At(x,y));
        Check(!Did() && Values()==values && page.h.drawer==drawer,"behind",Title(s,0)+"a click got through to #"+std::to_string(behind.s[i].id));
    }
    for(const int k:std::initializer_list<int>{'Q','E','Z','C','R','A','D',vk::kSpace,vk::kDelete,vk::kNext,vk::kSlash}){
        start->Put();Clear();
        Kbd({k});
        Check(!Did() && Values()==values && page.h.drawer==drawer && page.h.screen.popup!=ar::Popup::none,"behind",Title(s,0)+"key "+std::to_string(k));
    }
    start->Put();
}
// 滚轮只滚：值不变，两边的栏以外什么都不变。
void WheelOnlyScrolls(const Scene& s) {
    if(page.h.screen.popup!=ar::Popup::none)return;
    const auto start=Now();
    for(float y=30;y<1010;y+=45)for(float x=60;x<1880;x+=60)for(const int n:{-2,2}){
        start->Put();
        Frame(At(5,5));Frame(At(x,y));
        const std::string texts=Texts(),values=Values();
        Clear();
        Frame(At(x,y,false,n));
        const bool list=ui::kList.Contains(x,y) || ui::kDetail.Contains(x,y);
        Check(!Did() && Values()==values && (list || Texts()==texts),"wheel",Title(s,0)+std::to_string(static_cast<int>(x))+","+std::to_string(static_cast<int>(y)));
    }
    start->Put();
}
// 从模型上按住拖到每个按钮上松开：不算点它。
void DragIsNotClick(const Scene& s) {
    skin::Rect hole;
    if(page.h.screen.popup!=ar::Popup::none || !page.hub.views[page.h.drawer]->Hole(&hole))return;
    const focus::Spots all=Spots();
    const auto start=Now();
    float x=0,y=0;
    for(float fy=0.5f;fy<0.9f && !x;fy+=0.05f)if(!all.At((hole.x0+hole.x1)/2,hole.y0+hole.H()*fy)){x=(hole.x0+hole.x1)/2;y=hole.y0+hole.H()*fy;}
    for(int i=0;i<all.n;++i){
        const skin::Rect& r=all.s[i].r;
        start->Put();
        const std::string texts=Texts(),values=Values();
        Clear();
        Frame(At(x,y));Frame(At(x,y,true));Frame(At((x+r.x0)/2,(y+r.y0)/2,true));Frame(At((r.x0+r.x1)/2,(r.y0+r.y1)/2,true));Frame(At((r.x0+r.x1)/2,(r.y0+r.y1)/2));
        Check(!Did() && Texts()==texts && Values()==values,"drag",Title(s,0)+"let go on #"+std::to_string(all.s[i].id));
    }
    start->Put();
}
// 底栏写着的每个键，按下去都有事发生。
bool Press(const std::string& cap,const std::string& cap0) {
    static const std::map<std::string,int> kKeys={{"Enter",vk::kReturn},{"Esc",vk::kEscape},{"Del",vk::kDelete},{"PgUp",vk::kPrior},{"PgDn",vk::kNext},{"/",vk::kSlash},
        {"\xE2\x86\x90",vk::kLeft},{"\xE2\x86\x92",vk::kRight},{"Q",'Q'},{"E",'E'},{"Z",'Z'},{"C",'C'},{"F",'F'},{"R",'R'},{"1\xE2\x80\x93\x38",'2'}};
    if(cap=="Ctrl+Shift+C"){Kbd({vk::kControl,vk::kShift,'C'});return true;}
    if(cap=="V" && cap0=="Ctrl+Shift+C"){Kbd({vk::kControl,vk::kShift,'V'});return true;}
    if(const auto it=kKeys.find(cap);it!=kKeys.end()){Kbd({it->second});return true;}
    static const std::map<std::string,unsigned> kPad={{"A",pad::kA},{"B",pad::kB},{"X",pad::kX},{"Y",pad::kY},{"LB",pad::kLb},{"RB",pad::kRb}};
    if(const auto it=kPad.find(cap);it!=kPad.end()){PadTap(it->second);return true;}
    if(cap=="LT" || cap=="RT"){PadTap(0,PadDir::none,cap=="LT",cap=="RT");return true;}
    return false;
}
void HintsWork(const Scene& s) {
    const auto start=Now();
    const focus::Spots all=Spots();
    for(const bool withPad:{false,true})for(int i=-1;i<all.n;++i){
        if(i>=0 && !all.s[i].usable)continue;
        start->Put();
        if(i>=0)F().To(&all.s[i]);
        page.h.pad=withPad;Idle();
        const auto here=Now();
        Draw();
        const ar::Chrome c=page.view.chrome;
        for(int k=0;k<c.keys;++k){
            const wchar_t* const caps[2]={withPad ? c.key[k].pad[0] : c.key[k].kbd[0],withPad ? c.key[k].pad[1] : c.key[k].kbd[1]};
            bool any=false;
            std::string names;
            for(int j=0;j<2;++j){
                const std::string cap=ck::Utf8(caps[j]);
                if(cap.empty())continue;
                names+=cap+" ";
                here->Put();
                const std::string was=Picture()+Values()+std::to_string(page.h.focus.id)+"."+std::to_string(page.h.menu.id)+"."+std::to_string(Level());
                Clear();
                if(!Press(cap,ck::Utf8(caps[0]))){Check(false,"hint",Title(s,0)+"unknown key "+cap);continue;}
                any=any || Did() || Picture()+Values()+std::to_string(page.h.focus.id)+"."+std::to_string(page.h.menu.id)+"."+std::to_string(Level())!=was;
            }
            // 已经生效的一项按下去可以没变化
            const bool chosen=false;
            Check(any || chosen,"hint",Title(s,0)+"on #"+std::to_string(i>=0 ? all.s[i].id : -1)+" "+names+"("+ck::Utf8(c.key[k].label)+") does nothing");
        }
    }
    start->Put();
}
// 按住下：到底为止，不跳出这一栏。
void HoldRepeats(const Scene& s) {
    const auto start=Now();
    if(page.h.screen.popup==ar::Popup::none){
        const int zone=page.h.focus.zone;
        std::set<int> visited;
        for(int i=0;i<400;++i){
            ar::Input in=Keys({vk::kDown});
            in.dt=0.016f;
            Frame(in);
            visited.insert(page.h.focus.id);
            Check(page.h.focus.zone==zone,"hold",Title(s,0)+"runs out of its column");
            if(page.h.focus.zone!=zone)break;
        }
        const focus::Spots all=Spots();
        int below=0;
        for(int i=0;i<all.n;++i)below+=all.s[i].zone==zone && all.s[i].usable;
        if(page.h.drawer==nav::kWeapons && zone==ar::wview::WeaponView::kZoneList && below>5)Check(visited.size()>10,"hold",Title(s,0)+"does not repeat");
    }
    start->Put();
}
// 乱按：焦点总在看得见、能用的东西上。
void Monkey() {
    unsigned seed=20261222;
    const auto rnd=[&](int n){ seed=seed*1103515245u+12345u;return static_cast<int>((seed>>16)%static_cast<unsigned>(n)); };
    static const int kKeys[]={vk::kUp,vk::kDown,vk::kLeft,vk::kRight,vk::kReturn,vk::kEscape,vk::kDelete,vk::kPrior,vk::kNext,vk::kSlash,vk::kBack,'Q','E','Z','C','R','F','1','2','3',vk::kDown,vk::kRight,vk::kUp,vk::kLeft};
    for(const Scene& s:Scenes()){
        s.set();
        float x=900,y=500;
        for(int i=0;i<2500;++i){
            ar::Input in;
            switch(rnd(6)){
            case 0:case 1:case 2:in=Keys({kKeys[rnd(static_cast<int>(std::size(kKeys)))]});break;
            case 3:x=static_cast<float>(rnd(1920));y=static_cast<float>(rnd(1010));in=At(x,y,rnd(2)==0);break;
            case 4:in=At(x,y,rnd(2)==0,rnd(5)-2);break;
            default:break;
            }
            if(rnd(20)==0){in.typed[0]=L'机';in.ntyped=1;}
            Frame(in);
            if(!page.h.screen.open){s.set();continue;}
            if(rnd(200)==0){page.ps.canUndo=!page.ps.canUndo;page.room.hasRoomOffer=!page.room.hasRoomOffer;page.room.host=page.room.pvp.host=rnd(2)==0;}
            const focus::Spots all=Spots();
            if(all.Usable(F().id)){++checks;continue;}
            Idle();   // 弹窗刚开、东西刚变：下一帧就位
            Check(!page.h.screen.open || Spots().Usable(F().id),"lost",std::string(s.name)+" step "+std::to_string(i)+": the focus is on #"+std::to_string(F().id));
        }
    }
}
// Esc / B 一次一层。
void OneLevelBack() {
    using P=ar::Popup;
    for(const bool withPad:{false,true}){
        const auto back=[&]{ if(withPad)PadTap(pad::kB);else Kbd({vk::kEscape}); };
        const char* const dev=withPad ? "B: " : "Esc: ";
        const auto at=[&](bool ok,const char* what){ Check(ok,"levels",std::string(dev)+what); };
        Fresh(false,nav::kWeapons);
        Kbd({'F'});UseSpot(popup::kAct+ar::kActRename);
        at(page.h.screen.popup==P::rename,"the name box is up");
        back();at(page.h.screen.popup==P::actions && page.h.menu.id==popup::kAct+ar::kActRename,"the name box to the menu, on 改名");
        back();at(page.h.screen.popup==P::none && page.h.screen.open,"the menu to the page");
        back();at(page.h.screen.popup==P::system,"the page to the system menu");
        back();at(page.h.screen.popup==P::none && page.h.screen.open,"the system menu to the page");
        Kbd({vk::kSlash});page.Type(L"雷");
        at(page.weaponView.Typing(),"typing");
        back();at(!page.weaponView.Typing() && page.page.Search()==L"雷","the box closes, the words stay");
        back();at(page.page.Search().empty() && page.h.screen.popup==P::none,"the words are cleared");
        back();at(page.h.screen.popup==P::system,"then the system menu");
        OnUnit(L"STRIKE");
        UseSpot(hpv::kItemId+2);at(page.hardView.Opened(),"a pylon opened");
        back();at(!page.hardView.Opened() && page.h.focus.id==hpv::kItemId+2,"back on the pylon's row");
        back();at(page.h.focus.id==LineOf(L"STRIKE") && page.h.screen.popup==P::none,"back on the vehicle");
        back();at(page.h.screen.popup==P::system,"then the system menu");
        Fresh(false,nav::kLook);
        UseSpot(kDisc);
        at(page.h.focus.id>=ar::lookview::LookView::kSourceId,"the sources are up");
        back();at(page.h.focus.id==kDisc && page.h.screen.popup==P::none,"the sources to the disc's tile");
        back();at(page.h.screen.popup==P::system,"then the system menu");
    }
}
// 换页、关弹窗后回到原位。
void ComesBack() {
    Fresh(false,nav::kWeapons);
    for(int i=0;i<5;++i)Kbd({vk::kDown});
    const int row=page.h.focus.id;
    Kbd({'E'});Kbd({'E'});Kbd({'Q'});Kbd({'Q'});
    Check(page.h.drawer==nav::kWeapons && page.h.focus.id==row,"return","after two pages and back");
    Kbd({'F'});Kbd({vk::kEscape});
    Check(page.h.focus.id==row,"return","after the preset menu");
}
// 打字：只有框开着才打字，开着时快捷键都不响；框关着时打出的字不去别处；带 Ctrl / Alt 的字母不当快捷键。
void Typing() {
    Fresh(false,nav::kWeapons);
    for(const wchar_t* t:{L"雷",L"x",L"0",L"/"}){
        page.Type(t);
        Check(!page.weaponView.Typing() && page.page.Search().empty(),"typing","\""+ck::Utf8(t)+"\" typed outside the box starts a search");
    }
    const auto start=Now();
    const int row=page.h.focus.id;
    std::vector<int> chars;
    for(int k='A';k<='Z';++k)chars.push_back(k);
    for(int k='0';k<='9';++k)chars.push_back(k);
    chars.push_back(vk::kSpace);
    for(const bool room:{false,true}){
        if(room){Fresh(true,nav::kRoom);}else start->Put();
        Kbd({vk::kSlash});
        const auto open=Now();
        for(const int k:chars){
            open->Put();
            const std::string values=Values();
            const int slot=page.weaponView.At().row;
            Clear();
            ar::Input in=Keys({k});
            in.typed[0]=static_cast<wchar_t>(k);in.ntyped=1;
            Frame(in);
            Frame(Keys({k}));Frame(ar::Input{});
            const std::wstring text=room ? page.roomView.ChatText() : page.page.Search();
            Check(!Did() && Values()==values && page.h.screen.popup==ar::Popup::none && page.hub.views[page.h.drawer]->Typing() && page.weaponView.At().row==slot && !text.empty(),
                  "typing",std::string(room ? "chat" : "search")+": key "+std::to_string(k)+" is not just a letter");
        }
    }
    start->Put();
    for(const int mod:{static_cast<int>(vk::kControl),static_cast<int>(vk::kMenu)})for(const int k:chars){
        start->Put();Clear();
        const std::string values=Values();
        Kbd({mod,k});
        const bool undo=mod==vk::kControl && k=='Z';
        Check(undo ? last.fx.op==ar::Op::undo : !Did() && Values()==values && page.h.focus.id==row && page.h.screen.popup==ar::Popup::none,"typing","with a modifier: key "+std::to_string(k));
    }
    start->Put();
    // 框里的字母还按着时按 Enter 关框：不当成快捷键
    Kbd({vk::kSlash});
    Frame(Keys({'F',vk::kReturn}));Frame(Keys({'F'}));
    Check(page.h.screen.popup==ar::Popup::none,"typing","the letter still down as the box closed opens the menu");
}
// 提示跟着设备走：按一下手柄就换，动一下键盘就换回来。
void DeviceFollows() {
    Fresh(false,nav::kWeapons);
    ar::Input in;in.pad=true;Frame(in);Draw();
    Check(page.view.chrome.key[0].pad[0][0] && !page.view.chrome.key[0].kbd[0][0],"device","the pad's");
    Frame(ar::Input{});Draw();
    Check(page.view.chrome.key[0].kbd[0][0] && !page.view.chrome.key[0].pad[0][0],"device","the keyboard's");
}
// 不能用的：看得清，又比没选中的暗一截。
void Inks() {
    const ck::Rgb ground=ck::Of(0xFF000000u|crew::uiskin::ScreenBase(crew::uiskin::Current().bg));
    const double off=ck::Contrast(ck::Of(ui::kOff),ground),dim=ck::Contrast(ck::Of(skin::kTextDim),ground);
    Check(off>=3.0,"inks","what cannot be used is too faint: "+std::to_string(off));
    Check(dim>=4.5 && dim/off>=1.4,"inks","not chosen "+std::to_string(dim)+" and not usable "+std::to_string(off)+" look alike");
}
// 没有可撤回的：没有撤回按钮。
void NoUndo() {
    Fresh(false,nav::kWeapons);
    Check(Spots().Find(nav::kUndoId)!=nullptr,"undo","shown while there is something");
    page.ps.canUndo=false;Idle();
    Check(!Spots().Find(nav::kUndoId),"undo","gone when there is nothing");
    Clear();Kbd({vk::kControl,'Z'});
    Check(!Did(),"undo","Ctrl+Z does nothing then");
}
}  // namespace

int main(int argc,char** argv) {
    page.Setup();
    const std::string only=argc>1 ? argv[1] : "";
    const auto each=[&](const auto& run){ for(const Scene& s:Scenes())if(only.empty() || only==s.name){s.set();run(s);} };
    for(int l=0;l<4;++l){
        i18n::Use(l);page.Words();
        each([&](const Scene& s){ Readable(s,l);HitAreas(s,l);KeyBar(s,l,false);KeyBar(s,l,true); });
    }
    i18n::Use(i18n::kSource);page.Words();
    each([](const Scene& s){ Resolutions(s); });
    each([](const Scene& s){ Reach(s,false); });
    each([](const Scene& s){ Reach(s,true); });
    each([](const Scene& s){ Fires(s); });
    each([](const Scene& s){ Dangers(s); });
    each([](const Scene& s){ PopupOwnsInput(s); });
    each([](const Scene& s){ WheelOnlyScrolls(s); });
    each([](const Scene& s){ DragIsNotClick(s); });
    each([](const Scene& s){ HintsWork(s); });
    each([](const Scene& s){ HoldRepeats(s); });
    if(only.empty()){OneLevelBack();ComesBack();Typing();DeviceFollows();Inks();NoUndo();Monkey();}
    std::printf("armory_walk_test: %d checks, %d failures\n",checks,failures);
    for(const auto& t:tally)std::printf("  %-12s %d\n",t.first.c_str(),t.second);
    return failures ? 1 : 0;
}
