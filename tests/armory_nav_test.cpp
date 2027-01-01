// 整备外壳（src/armory_nav.h）离线测试：假的页面（记下 Open / Frame / Commit / Search，可拒绝写入）、假的兵种。
// 覆盖：开在哪一页、Q E 与页签换页（先写入改动，拒绝就留下并说原因）、整备就是画面时没有关闭（Esc 只到系统菜单）、
// 在大厅 / 房间 / 本部各有哪些页和主按钮、准备 / 取消准备、兵种、方案键、撤回、搜索框、分屏换人、按键栏只写当前设备的键，
// 以及随机操作下的不变式与 View 容量。
#include "../src/armory_nav.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <random>
#include "../src/i18n_lang.h"

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew::armory;
namespace nv=crew::armory::nav;

class FakeView final : public nv::DrawerView {
public:
    enum : int { kRow,kDanger,kBox };
    int opens=0,openCls=-2,frames=0,commits=0,lastCls=-2,used=-1,backs=0;
    bool failCommit=false,typing=false,stepsClass=false,back=false,pending=false;
    bool takes[kKeyCount]{},saw[kKeyCount]{};
    wchar_t text[16]{},note[32]{};
    void Open(int row,int cls) noexcept override { Check(row==0,"a page opens at its top");++opens;openCls=cls; }
    void Frame(const nv::DrawerKeys& k) noexcept override {
        ++frames;lastCls=k.cls;
        for(int i=0;i<kKeyCount;++i)if(k.press[i])saw[i]=true;
    }
    void Spots(focus::Spots* out) const noexcept override {
        out->Add(kRow,skin::Rect{100,300,500,344},0);
        out->Add(kDanger,skin::Rect{100,360,500,404},0,true,true);
        out->Add(kBox,skin::Rect{100,420,500,464},0);
    }
    int Home(int) const noexcept override { return kRow; }
    void Use(int id,float,float) noexcept override { used=id;if(id==kBox)typing=true; }
    int Back(int) noexcept override { if(!back)return nv::kNoBack;back=false;++backs;return nv::kStay; }
    void Ask(int,wchar_t* out,std::size_t cap,const wchar_t** verb) const noexcept override { CopyText(out,cap,L"REALLY?");*verb=L"DROP"; }
    int DeleteKey(int id) const noexcept override { return id==kRow ? kDanger : focus::kNone; }
    int SearchBox() const noexcept override { return kBox; }
    void Type(const wchar_t* c,int n,bool erase) noexcept override { for(int i=0;i<n;++i)crew::armory::detail::AppendChar(text,c[i]);if(erase)crew::armory::detail::PopChar(text); }
    void EndTyping(bool) noexcept override { typing=false; }
    const wchar_t* Verb(int) const noexcept override { return L"VERB"; }
    void Build(Layer* base,const focus::Focus&) const noexcept override { base->Say(L"PAGE",100,300,20,skin::kText,Align::left,false,300); }
    int Hints(crew::uichrome::Key* out,int most) const noexcept override {
        int n=0;
        for(;n<most && n<4;++n)out[n]=crew::uichrome::Caps(L"HINT",L"A",nullptr,L"Enter",nullptr);
        return n;
    }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override {
        ++commits;
        if(failCommit){CopyText(why,cap,L"nope");return false;}
        pending=false;
        return true;
    }
    bool HasPendingEdits() const noexcept override { return pending; }
    bool Typing() const noexcept override { return typing; }
    bool Takes(int key) const noexcept override { return takes[key]; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override {
        if(!note[0])return false;
        CopyText(out,cap,note);note[0]=0;
        return true;
    }
    bool StepsClass() const noexcept override { return stepsClass; }
};

class FakeClasses final : public nv::Classes {
public:
    int n=4,cur=0;
    bool refuse=false;
    int Count() const noexcept override { return n; }
    int Current() const noexcept override { return cur; }
    const wchar_t* Name(int) const noexcept override { return L"Class"; }
    bool Use(int cls) noexcept override {
        if(refuse || cls<0 || cls>=n)return false;
        cur=cls;
        return true;
    }
};

struct Rig {
    FakeView views[nv::kKinds];
    FakeClasses classes;
    nv::Hub hub;
    nv::HubState h;
    Presets ps;
    Words w;
    nv::HubWords hw;
    explicit Rig(int kind=nv::kWeapons,bool home=true) {
        for(int k=0;k<nv::kKinds;++k)hub.views[k]=&views[k];
        views[nv::kLook].stepsClass=true;
        hub.classes=&classes;hub.home=home;
        hub.system[0]=L"SYS0";hub.system[1]=L"SYS1";hub.systems=2;
        ps.count=2;ps.current=0;
        CopyText(ps.names[0],kTextMost,L"Alpha");CopyText(ps.names[1],kTextMost,L"Beta");
        hw.sortie=L"SORTIE";hw.ready=L"READY";hw.unready=L"UNREADY";hw.next=L"NEXT";hw.hostPick=L"HOSTPICK";hw.classFailed=L"CLASSFAIL";
        nv::Open(h,Input{},hub,kind);
    }
    FakeView& On() { return views[h.drawer]; }
    nv::HubEffects Frame(const Input& in) { return nv::Step(h,hub,ps,w,hw,in); }
    nv::HubEffects Tap(int key) {
        Input in;in.held[key]=true;
        const nv::HubEffects e=Frame(in);
        Frame(Input{});
        return e;
    }
    nv::HubEffects Click(const skin::Rect& r) {
        Input in;in.pointer=true;in.x=(r.x0+r.x1)/2;in.y=(r.y0+r.y1)/2;
        Frame(in);
        in.held[kMouseLeft]=true;
        const nv::HubEffects down=Frame(in);
        Check(down.fx.op==Op::none && !down.sortie && !down.ready && !down.classChanged && !down.nextPlayer && down.system<0,"nothing on the press itself");
        in.held[kMouseLeft]=false;
        return Frame(in);
    }
    const View& Built(const StatusLines* st=nullptr) {
        static View v;
        nv::Build(h,hub,ps,w,hw,st,&v);
        return v;
    }
};

bool Said(const View& v,const wchar_t* s) {
    for(int l=0;l<2;++l)for(int i=0;i<v.layer[l].nt;++i)if(std::wcsstr(v.layer[l].texts[i].s,s))return true;
    for(int i=0;i<v.chrome.keys;++i)if(std::wcsstr(v.chrome.key[i].label,s))return true;
    return false;
}

void Opening() {
    Rig r;
    Check(r.h.screen.open && r.h.drawer==nv::kWeapons && r.On().opens==1 && r.On().openCls==0,"opens on the weapons, the player's class");
    Input in;in.held[kConfirm]=true;
    nv::Open(r.h,in,r.hub,nv::kSquads);
    r.Frame(in);
    Check(r.h.drawer==nv::kSquads && !r.On().saw[kConfirm],"the key that opened it, still held, does nothing");
    r.hub.views[nv::kSquads]=nullptr;
    nv::Open(r.h,Input{},r.hub,nv::kSquads);
    Check(r.h.drawer==nv::kWeapons,"a page that is not there: the first one");
}

void Pages() {
    Rig r(nv::kRoom);
    const int order[]={nv::kWeapons,nv::kLook,nv::kVehicles,nv::kSquads,nv::kBase};
    for(const int k:order){r.Tap(kTabNext);Check(r.h.drawer==k,"E walks the pages in one row");}
    Check(r.Tap(kTabNext).sortie && !r.h.screen.open,"past the base: the map (the mission select)");
    Rig b;
    b.Tap(kTabPrev);
    Check(b.h.drawer==nv::kRoom,"Q: back to the room");
    // the tabs: [武器与外观] and [支援] open the page of the pair used last
    b.Click(nv::geo::kTopTab[2]);
    Check(b.h.drawer==nv::kVehicles,"[支援]: the vehicles first");
    b.Click(nv::geo::PairTab(1));
    Check(b.h.drawer==nv::kSquads,"[小队]");
    b.Click(nv::geo::kTopTab[1]);
    Check(b.h.drawer==nv::kWeapons,"[武器与外观]");
    b.Click(nv::geo::kTopTab[2]);
    Check(b.h.drawer==nv::kSquads,"[支援] again: the squads, as left");
    // a page's edits are written before it is left; refused, it stays and says why
    b.On().failCommit=true;
    b.Tap(kTabPrev);
    Check(b.h.drawer==nv::kSquads && !std::wcscmp(b.h.screen.note,L"nope") && Said(b.Built(),L"nope"),"refused: the page stays, the reason said");
    Check(!b.Tap(kSortie).sortie && b.h.screen.open,"refused: no sortie either");
    b.On().failCommit=false;
    const int commits=b.views[nv::kSquads].commits;
    b.Tap(kTabPrev);
    Check(b.h.drawer==nv::kVehicles && b.views[nv::kSquads].commits>commits,"written, then left");
}

void HomeAndSystem() {
    Rig r;
    Check(!r.Tap(kCancel).fx.close && r.h.screen.open && r.h.screen.popup==Popup::system,"home: Esc is the system menu, never the stock menu");
    Check(Said(r.Built(),L"SYS0") && Said(r.Built(),L"SYS1"),"its rows");
    r.Tap(kCancel);
    Check(r.h.screen.popup==Popup::none && r.h.screen.open,"Esc again: back on the page");
    r.Tap(kCancel);
    r.Tap(kDown);
    const int used=r.On().used;
    const nv::HubEffects e=r.Tap(kConfirm);
    Check(r.On().used==used,"the page behind hears nothing");
    Check(e.system==1 && r.h.screen.popup==Popup::none && r.h.screen.open,"a row chosen: said once, the menu closed");
    r.Click(nv::geo::kSystem);
    Check(r.h.screen.popup==Popup::system,"its button in the top bar");
    r.Tap(kToggle);
    Check(r.h.screen.popup==Popup::none && r.h.screen.open,"the toggle key closes the menu, not the home screen");
    r.On().back=true;
    r.Tap(kCancel);
    Check(r.h.screen.popup==Popup::none && r.On().backs==1,"a level open on the page: Esc closes that one alone");
    // not home (the stock menu kept by the player): Esc closes, writing first
    Rig n(nv::kSquads,false);
    n.On().failCommit=true;
    Check(!n.Tap(kCancel).fx.close && n.h.screen.open,"not home, the write refused: stays");
    n.On().failCommit=false;
    Check(n.Tap(kCancel).fx.close && !n.h.screen.open,"not home: Esc closes");
}

void RoomAndLobby() {
    Rig r;
    Check(r.Tap(kSortie).sortie && !r.h.screen.open,"HQ: Space is the mission select");
    Rig o;
    o.hub.room=true;o.hub.mission=L"M1";o.hub.missionDifficulty=L"HARD";
    Check(Said(o.Built(),L"READY") && !Said(o.Built(),L"SORTIE") && Said(o.Built(),L"HOSTPICK") && Said(o.Built(),L"M1"),
          "the room: 准备 and the mission picked");
    nv::HubEffects e=o.Tap(kSortie);
    Check(e.ready && !e.sortie && o.h.screen.open,"Space: 准备, the screen stays");
    e=o.Click(nv::geo::kPrimary);
    Check(e.ready && o.h.screen.open,"the button too");
    o.hub.ready=true;
    Check(Said(o.Built(),L"UNREADY"),"ready: 取消准备");
    o.On().failCommit=true;
    Check(!o.Tap(kSortie).ready,"edits that cannot be written: not ready");
    o.On().failCommit=false;
    Check(o.Click(nv::geo::kMission).sortie,"the mission: the mission select");
    Rig l(nv::kRoom);
    l.hub.lobby=true;
    nv::Open(l.h,Input{},l.hub,nv::kRoom);
    Check(l.h.drawer==nv::kWeapons,"the lobby has no room page");
    l.Tap(kTabPrev);
    Check(l.h.drawer==nv::kSquads,"nor a map");
    Check(!l.Tap(kSortie).sortie && l.h.screen.open && !Said(l.Built(),L"SORTIE"),"nor a sortie");
}

void PlayerClass() {
    Rig r;
    Check(r.Click(nv::geo::ClassTab(2,4)).classChanged && r.classes.cur==2,"a class tab writes it at once");
    r.Frame(Input{});
    Check(r.On().lastCls==2,"the page is told");
    r.Tap(kSubNext);
    Check(r.On().saw[kSubNext] && r.classes.cur==2,"RT on the weapons is the page's");
    r.Tap(kTabNext);
    Check(r.Tap(kSubNext).classChanged && r.classes.cur==3 && !r.On().saw[kSubNext],"RT on the look page: the class");
    r.classes.refuse=true;
    r.Tap(kSubNext);
    Check(r.classes.cur==3 && !std::wcscmp(r.h.screen.note,L"CLASSFAIL"),"refused: said");
}

void PresetsAndUndo() {
    Rig r;
    nv::HubEffects e=r.Tap(kDigit1+1);
    Check(e.fx.op==Op::switchTo && e.fx.index==1,"2: the second preset");
    Check(r.Tap(kDigit1+4).fx.op==Op::none,"a number past the presets: nothing");
    e=r.Tap(kStore);
    Check(e.fx.op==Op::store && e.fx.index==0,"R: 更新方案");
    r.On().takes[kStore]=true;
    Check(r.Tap(kStore).fx.op==Op::none && r.On().saw[kStore],"R is the page's where it uses it");
    Check(r.Tap(kUndo).fx.op==Op::none,"nothing to undo");
    r.On().pending=true;
    const int commits=r.On().commits;
    Check(r.Tap(kUndo).fx.op==Op::undo && r.On().commits>commits,"edits not written yet: written, then undone in one key");
    r.ps.canUndo=true;
    Check(r.Click(nv::geo::kUndo).fx.op==Op::undo,"the button");
    r.Tap(kPresetMenu);
    Check(r.h.screen.popup==Popup::actions,"F: the preset menu");
    r.Tap(kCancel);
    Check(r.h.screen.popup==Popup::none && r.h.screen.open,"Esc closes the menu only");
    r.Click(nv::geo::kPreset);
    Check(r.h.screen.popup==Popup::actions,"the preset in the top bar: the same menu");
    const skin::Rect beta=crew::armory::detail::BookLine(1);
    e=r.Click(skin::Rect{beta.x0+4,beta.y0+4,beta.x1,beta.y1-4});
    Check(e.fx.op==Op::switchTo && e.fx.index==1 && r.h.screen.popup==Popup::actions,"a click on another preset in the menu: switched, the menu stays");
    r.ps.current=1;
    r.h.menu.id=popup::kAct+kActNew;
    r.Tap(kLeft);
    Check(r.h.menu.id==popup::kBook,"left: into the presets (a pad's way), past the one in force");
    e=r.Tap(kConfirm);
    Check(e.fx.op==Op::switchTo && e.fx.index==0,"and one is switched to");
    Check(r.Tap(kDigit1+1).fx.op==Op::none && r.Tap(kDigit1).fx.index==0,"its number, not the one in force");
    r.ps.current=0;
    r.Frame(Input{});
    r.h.menu.id=popup::kAct+kActStore;
    e=r.Tap(kConfirm);
    Check(e.fx.op==Op::store && e.fx.index==0,"the actions act on the preset in force");
    r.Tap(kPresetMenu);
    r.Tap(kCancel);
    r.ps.roomOffer=true;
    Check(r.Click(nv::geo::kOffer).fx.op==Op::takeRoom,"a team mate's preset taken");
    Check(r.Tap(kRoomCopy).roomCopy && r.Tap(kRoomPaste).roomPaste,"the room code's keys on every page");
}

void Typing() {
    Rig r;
    Input in;in.typed[0]=L'g';in.typed[1]=L'o';in.ntyped=2;
    r.Frame(in);
    Check(!r.On().typing && !r.On().text[0],"characters with no box open go nowhere");
    in=Input{};in.held[kSearch]=true;in.typed[0]=L'/';in.ntyped=1;
    r.Frame(in);
    Check(r.On().typing && !r.On().text[0] && nv::Typing(r.h,r.hub),"/: the box is open, the / not in it");
    in=Input{};in.typed[0]=L'q';in.typed[1]=L'1';in.ntyped=2;
    r.Frame(in);
    Check(!std::wcscmp(r.On().text,L"q1") && r.h.drawer==nv::kWeapons,"typed into it");
    const nv::HubEffects e=r.Tap(kSortie);
    Check(!e.sortie && !r.On().saw[kSortie] && r.h.screen.open,"typing: the shell's keys are off");
    r.Tap(kTabNext);
    Check(r.h.drawer==nv::kWeapons,"typing: no page change");
    r.Tap(kCancel);
    Check(!r.On().typing && r.h.screen.popup==Popup::none,"typing: Esc closes the box, nothing more");
    r.Tap(kCancel);
    Check(r.h.screen.popup==Popup::system,"the next Esc is the page's");
}

// The danger ones ask; a press let go elsewhere is none; what was asked comes back to where it was.
void Presses() {
    Rig r;
    r.Click(skin::Rect{100,360,500,404});
    Check(r.On().used<0 && r.h.screen.popup==Popup::ask && Said(r.Built(),L"REALLY?") && Said(r.Built(),L"DROP"),"a danger button asks");
    r.Tap(kConfirm);
    Check(r.On().used<0 && r.h.screen.popup==Popup::none,"Enter at once: not done");
    r.h.focus.id=FakeView::kRow;
    r.Tap(kDelete);
    Check(r.h.screen.popup==Popup::ask,"Del asks too");
    r.Click(crew::armory::detail::AskButton(true));
    Check(r.On().used==FakeView::kDanger && r.h.screen.popup==Popup::none,"yes: done");
    r.On().used=-1;
    Input in;in.pointer=true;in.x=300;in.y=320;in.held[kMouseLeft]=true;
    r.Frame(in);
    in.y=440;
    r.Frame(in);
    in.held[kMouseLeft]=false;
    r.Frame(in);
    Check(r.On().used<0,"pressed here, let go there: nothing");
    in.held[kMouseLeft]=true;r.Frame(in);
    in.x=1900;in.y=1000;in.held[kMouseLeft]=false;r.Frame(in);
    Check(r.On().used<0,"let go outside: nothing");
}

void LocalPlayer() {
    Rig r;
    Check(!r.Tap(kNextPlayer).nextPlayer,"one player: no switch");
    r.hub.localPlayer=0;
    Check(r.Tap(kNextPlayer).nextPlayer && r.Click(nv::geo::kOffer).nextPlayer,"split screen: the key and the button");
    r.On().failCommit=true;
    Check(!r.Tap(kNextPlayer).nextPlayer,"edits refused: the player kept");
    r.hub.localPlayer=1;
    Check(Said(r.Built(),L"2P"),"who is being dressed is said");
}

void Bars() {
    Rig r;
    StatusLines st;
    st.Add(L"HELD BACK",true);
    const View& v=r.Built(&st);
    Check(v.open && Said(v,L"PAGE") && Said(v,L"Alpha") && Said(v,L"HELD BACK"),"page, preset, status");
    Check(v.chrome.bottom && !v.chrome.top,"one key bar");
    for(int i=0;i<v.chrome.keys;++i)Check(!crew::uichrome::Present(v.chrome.key[i].pad[0]),"keyboard in use: no pad button named");
    Input in;in.pad=true;
    r.Frame(in);
    const View& p=r.Built();
    for(int i=0;i<p.chrome.keys;++i)Check(crew::uichrome::Present(p.chrome.key[i].pad[0]) && !crew::uichrome::Present(p.chrome.key[i].kbd[0]),"pad in use: its buttons alone");
    // the bars never overlap each other
    const skin::Rect top[]={nv::geo::kTopTab[0],nv::geo::kTopTab[1],nv::geo::kTopTab[2],nv::geo::kTopTab[3],nv::geo::kTopTab[4],nv::geo::kPreset,
                            nv::geo::kUndo,nv::geo::kOffer,nv::geo::kMission,nv::geo::kPrimary,nv::geo::kSystem};
    for(std::size_t i=1;i<std::size(top);++i)Check(top[i].x0>=top[i-1].x1 && top[i].x1<=skin::kWidth-ui::kX0,"the top bar's parts in a row");
    Check(nv::geo::ClassTab(0,6).x0>nv::geo::PairTab(1).x1 && nv::geo::ClassTab(5,6).x1<=ui::kX1+0.5f,"the sub-bar's too");
}

void RandomWalk() {
    Rig r;
    std::mt19937 rng(1222);
    for(int i=0;i<30000;++i){
        Input in;
        for(int k=0;k<kKeyCount;++k)if(rng()%29==0)in.held[k]=true;
        if(rng()%3==0){in.pointer=true;in.x=static_cast<float>(rng()%1920);in.y=static_cast<float>(rng()%1080);}
        if(rng()%31==0){in.typed[0]=static_cast<wchar_t>(L'a'+rng()%26);in.ntyped=1;}
        if(rng()%17==0)in.wheel=static_cast<int>(rng()%3)-1;
        if(rng()%50==0)r.hub.room=!r.hub.room;
        if(rng()%70==0)r.hub.lobby=!r.hub.lobby;
        if(rng()%60==0){r.classes.n=static_cast<int>(rng()%9);r.classes.cur=static_cast<int>(rng()%static_cast<unsigned>(r.classes.n+1))-1;}
        if(rng()%40==0){FakeView& v=r.views[rng()%nv::kKinds];v.failCommit=!v.failCommit;}
        if(rng()%43==0){FakeView& v=r.views[rng()%nv::kKinds];v.typing=!v.typing;}
        const nv::HubEffects e=r.Frame(in);
        Check(!e.fx.close,"home: never closed to a stock menu");
        Check(r.h.screen.open || e.sortie,"home: only the mission select closes it");
        if(!r.h.screen.open){nv::Open(r.h,Input{},r.hub,r.h.drawer);continue;}
        Check(nv::PageThere(r.hub,r.h.drawer) && r.h.drawer<nv::kKinds && r.On().opens>0,"always on a page that is there");
        const View& v=r.Built();
        Check(v.open && !v.layer[0].droppedTexts && !v.layer[1].droppedTexts && !v.layer[0].quads.dropped && v.chrome.keys<=crew::uichrome::kMostKeys,
              "every View fits");
    }
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);
    Opening();Pages();HomeAndSystem();RoomAndLobby();PlayerClass();PresetsAndUndo();Typing();Presses();LocalPlayer();Bars();RandomWalk();
    std::printf("armory_nav: %d checks passed\n",checks);
    return 0;
}
