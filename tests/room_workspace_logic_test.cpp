// 整备 › 房间（src/room_workspace_logic.h）离线测试：没进房时粘贴房间码加入；在房间里的成员（真名）、踢人要按两次、
// 房间码、任务 / 设置 / 资源包、对战与关系表、规则、方案分享、聊天输入；只有能按的才在光标路径上，互不重叠。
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
    const rw::Action a=ClickAt(v,rw::geo::kJoin);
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
    d.chatReady=true;d.kickReady=true;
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
    Check(ClickAt(v,rw::geo::kCopy).kind==rw::ActionKind::copyInvite,"copy invite button");
    Check(ClickAt(v,rw::geo::kPaste).kind==rw::ActionKind::pasteInvite,"paste invite button");
    Check(ClickAt(v,rw::geo::kMap).kind==rw::ActionKind::gotoMap,"goto map button");
    Check(ClickAt(v,rw::geo::kSettings).kind==rw::ActionKind::openSettings,"room settings button");
    Check(ClickAt(v,rw::geo::kPack).kind==rw::ActionKind::openPack,"room pack button");
    Check(ClickAt(v,rw::geo::kAccept).kind==rw::ActionKind::acceptPreset,"accept room preset");
    Check(ClickAt(v,rw::geo::kShare).kind==rw::ActionKind::sharePreset,"share preset");
    Check(ClickAt(v,rw::geo::kLeave).kind==rw::ActionKind::leaveRoom,"native leave room");

    // Host Kick on member 1 (row 1)
    Check(ClickAt(v,rw::geo::Kick(1)).kind==rw::ActionKind::none,"踢出 asks first");
    const rw::Action kick=ClickAt(v,rw::geo::Kick(1));
    Check(kick.kind==rw::ActionKind::kickMember && kick.memberIndex==1,"host kick targets member 1");
    // asked about member 1, who leaves before the second press: the next member moved into his row is asked about anew
    ClickAt(v,rw::geo::Kick(1));
    const rv::Row left=panel.row[1];
    panel.row[1]=panel.row[2];
    Check(ClickAt(v,rw::geo::Kick(1)).kind==rw::ActionKind::none,"another member in the row asked about: not put out by the second press");
    panel.row[1]=left;
    ClickAt(v,rw::geo::kCopy);

    // Inline PvP 7x7 custom relation matrix click flips ally -> enemy
    const rw::Action rel=ClickAt(v,rw::geo::Relation(0,1));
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

// Everything that can be pressed, for a host and a guest: on the page, nothing over another, reached by the arrows.
void SpotsAndCursor() {
    for(const bool host:{true,false}){
        rw::RoomWorkspaceView v;
        rv::Words w{};
        w.membersHead=L"Members %d";w.member=L"Member %d";
        rv::Member m[14]{};
        for(int i=0;i<14;++i){m[i].ordinal=i;m[i].host=i==0;m[i].self=i==(host ? 0 : 1);}
        rv::Panel panel{};
        rv::Compose(m,14,nullptr,0,nullptr,nullptr,0,true,w,&panel);
        rw::Data d{};
        d.online=true;d.host=host;d.panel=&panel;d.kickReady=d.chatReady=true;d.hasRoomOffer=true;
        d.pvp.host=host;d.pvp.online=true;d.pvp.settings.enabled=true;
        d.pvp.settings.relations.preset=static_cast<std::uint8_t>(pm::Preset::custom);
        v.SetData(&d);v.Open(0,0);
        static rw::Spot s[rw::RoomWorkspaceView::kSpotsMost];
        const int n=v.Spots(s);
        Check(n>8 && n<rw::RoomWorkspaceView::kSpotsMost,"the page's buttons");
        for(int i=0;i<n;++i){
            const skin::Rect& a=s[i].r;
            Check(host || (s[i].what!=rw::Do::kick && s[i].what!=rw::Do::settings && s[i].what!=rw::Do::relation),"a guest changes no rule");
            Check(a.x0>=ui::kX0 && a.x1<=ui::kX1+0.5f && a.y0>=ui::kY0 && a.y1<=ui::kY1+0.5f,"inside the page");
            for(int k=0;k<i;++k){
                const skin::Rect& b=s[k].r;
                Check(a.x0>=b.x1 || a.x1<=b.x0 || a.y0>=b.y1 || a.y1<=b.y0,"apart");
            }
        }
        const int keys[]={kDown,kRight,kUp,kLeft};
        unsigned x=7;
        for(int i=0;i<400;++i){
            Input in{};
            nav::DrawerKeys k{};k.in=&in;
            x=x*1103515245u+12345u;
            k.press[keys[(x>>16)&3]]=true;
            v.Frame(k);
            bool on=false;
            const int now=v.Spots(s);
            for(int q=0;q<now;++q)on=on || (s[q].what==v.Cursor().what && s[q].arg==v.Cursor().arg);
            Check(on,"the cursor on something that can be pressed");
        }
        Layer b;
        v.Build(&b);
        Check(b.droppedTexts==0,"no dropped texts");
    }
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the checks read the source (Chinese) texts
    OfflineJoinCard();
    OnlineRoomAndPvpAndChat();
    SpotsAndCursor();
    std::printf("room_workspace_logic_test: %d checks passed\n",checks);
    return 0;
}
