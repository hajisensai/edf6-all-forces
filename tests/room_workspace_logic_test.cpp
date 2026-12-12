// Unit test for the full-screen Native Room Workspace (src/room_workspace_logic.h) and Unified 4-Workspace Command
// Shell (src/armory_nav.h flatShell): offline Join Room card, online 64-member list + real names + host Kick, Copy /
// Paste Invite, Mission Map / Settings / Pack, inline PvP + clickable 7x7 custom relation matrix, wrapped Host Rules,
// Room Preset Share, Native Chat typing & Send + Leave Room, floating non-truncating Toast, and flatShell Q/E & tabs.
#include "../src/room_workspace_logic.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(1);}
}
using namespace crew::armory;
namespace rw=crew::armory::roomws;
namespace rv=crew::armory::roomview;
namespace pm=crew::pvp_match;

bool SaidSub(const Layer& l,const wchar_t* sub) {
    for(int i=0;i<l.nt;++i)if(std::wcsstr(l.texts[i].s,sub))return true;
    return false;
}

class DummyView final : public nav::DrawerView {
public:
    int opens=0, commits=0;
    bool pending=false;
    int nextSwitch=-1, nextClass=-1;
    void Open(int,int) noexcept override { ++opens; }
    bool Frame(const nav::DrawerKeys&) noexcept override { return false; }
    void Build(Layer* base) const noexcept override { base->Say(L"DUMMY",100,200,20,skin::kText); }
    int Hints(crew::uichrome::Key*,int) const noexcept override { return 0; }
    bool Commit(wchar_t*,std::size_t) noexcept override { ++commits; pending=false; return true; }
    bool HasPendingEdits() const noexcept override { return pending; }
    int TakeSwitch() noexcept override { const int r=nextSwitch; nextSwitch=-1; return r; }
    int TakeClass() noexcept override { const int r=nextClass; nextClass=-1; return r; }
};

class DummyClasses final : public nav::Classes {
public:
    int cur=0;
    int Count() const noexcept override { return 6; }
    int Current() const noexcept override { return cur; }
    const wchar_t* Name(int) const noexcept override { return L"Cls"; }
    bool Use(int cls) noexcept override { cur=cls; return true; }
};

rw::Action ClickAt(rw::RoomWorkspaceView& v,const skin::Rect& r) {
    Input in{};
    in.pointer=true;in.x=(r.x0+r.x1)*0.5f;in.y=(r.y0+r.y1)*0.5f;
    nav::DrawerKeys k{};k.in=&in;k.press[kMouseLeft]=true;
    v.Frame(k);
    rw::Action a{};
    v.TakeAction(&a);
    return a;
}

void OfflineJoinCard() {
    rw::RoomWorkspaceView v;
    rw::Data d{};
    d.online=false;
    v.SetData(&d);
    v.Open(0,0);
    Layer b;
    v.Build(&b);
    Check(SaidSub(b,L"\x7C98\x8D34") && b.droppedTexts==0,"offline card renders join button cleanly");
    const rw::Action a=ClickAt(v,rw::geo::kOfflinePaste);
    Check(a.kind==rw::ActionKind::pasteInvite,"offline paste button emits pasteInvite");
}

void OnlineRoomAndPvpAndChat() {
    rw::RoomWorkspaceView v;
    rv::Words w{};
    w.membersHead=L"Members %d";w.member=L"Member %d";w.you=L" (you)";w.hostMark=L"* ";
    w.armed=L"Ready";w.notArmed=L"Prep";w.hostPicks=L"Host";w.startHead=L"Start";
    w.startRule=L"All ready";w.startGo=L"GO";w.rulesHead=L"Rules";w.rulesLine=L"x%ls off:%ls";
    w.rulesNone=L"none";w.rulesWaiting=L"wait";w.rulesNote=L"guest";w.rulesHost=L"host";

    rv::Member m[12]{};
    for(int i=0;i<12;++i){
        m[i].ordinal=i;m[i].host=(i==0);m[i].self=(i==0);m[i].armed=(i%2==0);m[i].files=rv::Files::ready;
        _snwprintf_s(m[i].displayName,64,_TRUNCATE,L"Soldier_%d",i+1);
    }
    rv::Panel panel{};
    rv::Compose(m,12,nullptr,0,nullptr,nullptr,0,true,w,&panel);
    rv::ComposeRules(true,true,1.5f,L"Alpha, Beta, Gamma, Delta, Epsilon, Zeta, Eta, Theta, Iota, Kappa",w,&panel);

    rw::Data d{};
    d.online=true;d.host=true;d.protocol=42;
    CopyText(d.roomName,128,L"EDF6 All Forces HQ");
    CopyText(d.missionTitle,kTextMost,L"M001 \x5F00\x59CB");
    CopyText(d.missionDifficulty,64,L"INFERNO");
    d.panel=&panel;
    d.pvp.host=true;d.pvp.online=true;
    d.pvp.settings.enabled=true;
    d.pvp.settings.relations.preset=static_cast<std::uint8_t>(pm::Preset::custom);
    d.pvp.settings.relations.rel[0][1]=pm::kFriend;
    d.hasRoomOffer=true;
    d.chatReady=true;d.leaveReady=true;d.kickReady=true;
    d.chatCount=1;
    CopyText(d.chat[0].sender,64,L"Soldier_2");
    CopyText(d.chat[0].text,kTextMost,L"Ready to roll!");

    v.SetData(&d);
    v.Open(0,0);
    Layer b;
    v.Build(&b);
    Check(SaidSub(b,L"EDF6 All Forces HQ"),"real room title shown");
    Check(SaidSub(b,L"Soldier_1") && SaidSub(b,L"Soldier_2"),"real member names shown");
    Check(SaidSub(b,L"Ready to roll!"),"native chat log shown");
    Check(!SaidSub(b,L"\x5730\x5F62\x6307\x7EB9"),"no terrain fingerprint badge clutter");
    Check(!SaidSub(b,L"\x6865\x63A5"),"no legacy bridge box");
    Check(b.droppedTexts==0,"no dropped texts");

    // Copy / Paste / Map / Settings / Pack / Kick / Leave
    Check(ClickAt(v,rw::geo::kBtnCopy).kind==rw::ActionKind::copyInvite,"copy invite button");
    Check(ClickAt(v,rw::geo::kBtnPaste).kind==rw::ActionKind::pasteInvite,"paste invite button");
    Check(ClickAt(v,rw::geo::kBtnMap).kind==rw::ActionKind::gotoMap,"goto map button");
    Check(ClickAt(v,rw::geo::kBtnSettings).kind==rw::ActionKind::openSettings,"room settings button");
    Check(ClickAt(v,rw::geo::kBtnPack).kind==rw::ActionKind::openPack,"room pack button");
    Check(ClickAt(v,rw::geo::kBtnAcceptOffer).kind==rw::ActionKind::acceptPreset,"accept room preset");
    Check(ClickAt(v,rw::geo::kBtnSharePreset).kind==rw::ActionKind::sharePreset,"share preset");
    Check(ClickAt(v,rw::geo::kBtnLeave).kind==rw::ActionKind::leaveRoom,"native leave room");

    // Host Kick on member 1 (row 1)
    const rw::Action kick=ClickAt(v,rw::geo::KickBtn(1));
    Check(kick.kind==rw::ActionKind::kickMember && kick.memberIndex==1,"host kick targets member 1");

    // Inline PvP 7x7 custom relation matrix click flips ally -> enemy
    const rw::Action rel=ClickAt(v,rw::geo::PvpMatrixCell(0,1));
    Check(rel.kind==rw::ActionKind::pvpChange && rel.pvp.change==crew::roompvp::Change::relation &&
          rel.pvp.fA==0 && rel.pvp.fB==1 && rel.pvp.rel==static_cast<int>(pm::kEnemy),"7x7 PvP matrix flips relation");

    // Native chat typing + Enter sends directly
    ClickAt(v,rw::geo::kChatInput);
    Check(v.Typing(),"clicking chat input enters typing mode");
    {
        Input in{};
        in.typed[0]=L'G';in.typed[1]=L'o';in.typed[2]=L'!';in.ntyped=3;
        nav::DrawerKeys k{};k.in=&in;k.press[kConfirm]=true;
        v.Frame(k);
        rw::Action sent{};
        Check(v.TakeAction(&sent) && sent.kind==rw::ActionKind::sendChat && !std::wcscmp(sent.chatText,L"Go!"),
              "typing + Enter emits native sendChat");
        Check(!v.Typing(),"Enter leaves chat typing mode");
    }
}

void FlatShellAndToast() {
    DummyView views[nav::kKinds];
    DummyClasses cls;
    nav::Hub hub{};
    for(int k=0;k<nav::kKinds;++k)hub.views[k]=&views[k];
    hub.classes=&cls;
    hub.flatShell=true;
    hub.pvp=true;
    hub.mission=L"M001";
    nav::HubState h{};
    Presets ps{};ps.count=2;ps.current=0;ps.modified=true;ps.canUndo=false;ps.roomOffer=true;
    CopyText(ps.names[0],kTextMost,L"Alpha");
    Words w{};
    nav::HubWords hw{};hw.sortie=L"Go";hw.ready=L"Ready";hw.unready=L"Unready";hw.hostPick=L"Host";hw.next=L"Next";

    nav::Open(h,Input{},hub,nav::kRoom);
    Check(h.drawer==nav::kRoom,"opens directly in Room workspace");

    // Q / E flat workspace switch: Room (0) -> Equip (1) -> Assembly (2) -> Map (3 -> sortie)
    auto tap=[&](int key){
        Input in{};in.held[key]=true;
        const nav::HubEffects e=nav::Step(h,hub,ps,w,hw,in);
        nav::Step(h,hub,ps,w,hw,Input{});
        return e;
    };
    tap(kTabNext);
    Check(h.drawer==nav::kWeapons,"E steps Room -> Equipment");
    tap(kTabNext);
    Check(h.drawer==nav::kVehicles,"E steps Equipment -> Assembly");

    // First-edit Ctrl+Z works even while ps.canUndo is false if view has pending edits
    views[nav::kVehicles].pending=true;
    const nav::HubEffects ue=tap(kUndo);
    Check(ue.fx.op==Op::undo && views[nav::kVehicles].commits>0,"Ctrl+Z commits pending edits and emits undo");

    // Global Ctrl+Shift+C / V
    Check(tap(kRoomCopy).roomCopy,"Ctrl+Shift+C emits global roomCopy");
    Check(tap(kRoomPaste).roomPaste,"Ctrl+Shift+V emits global roomPaste");

    // Floating multi-line toast renders long message completely on layer[1] without truncating in footer
    const wchar_t* longMsg=L"\x5DF2\x590D\x5236\x623F\x95F4\x9080\x8BF7\x7801 AF42-9K7M-2X4Q + \x76F4\x8FDE\x7801 AFD42-TEST-LONG-MESSAGE (\x542B 2 \x4E2A\x76F4\x8FDE\x5730\x5740)";
    Note(h.screen,longMsg,false);
    View out{};
    nav::Build(h,hub,ps,w,hw,nullptr,&out);
    Check(out.layer[1].nt>=2,"long toast wraps across multiple lines on layer[1]");
    Check(SaidSub(out.layer[1],L"AF42-9K7M-2X4Q"),"toast preserves code");
    Check(SaidSub(out.layer[1],L"\x5730\x5740)"),"toast preserves end without ellipsis clipping");

    // E from Assembly -> Map (sortie)
    const nav::HubEffects se=tap(kTabNext);
    Check(se.sortie && !h.screen.open,"E from Assembly opens Worldmap");
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the checks read the source (Chinese) texts
    OfflineJoinCard();
    OnlineRoomAndPvpAndChat();
    FlatShellAndToast();
    std::printf("room_workspace_logic_test: %d checks passed\n",checks);
    return 0;
}
