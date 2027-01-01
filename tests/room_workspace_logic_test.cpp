// 整备 › 房间（src/room_workspace_logic.h）离线测试：没进房时粘贴房间码加入；在房间里的成员（真名）、移出先问、人换了行也不误踢、
// 房间码、任务 / 设置 / 资源包、对战与关系表、规则、方案分享、聊天输入；客人改不了规则。每个控件的位置、焦点：armory_walk_test。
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

using V=rw::RoomWorkspaceView;
// One of the page's controls used (not there, or not usable: nothing).
rw::Action Use(V& v,int id) {
    focus::Spots all;
    v.Spots(&all);
    if(all.Usable(id))v.Use(id,-1.f,-1.f);
    rw::Action a{};
    v.TakeAction(&a);
    return a;
}
bool There(const V& v,int id) { focus::Spots all;v.Spots(&all);return all.Find(id)!=nullptr; }

void OfflineJoinCard() {
    rw::RoomWorkspaceView v;
    rw::Data d{};
    d.online=false;
    v.SetData(&d);
    v.Open(0,0);
    Layer b;
    v.Build(&b,focus::Focus{});
    Check(SaidSub(b,L"\x7C98\x8D34") && b.droppedTexts==0,"offline card renders join button cleanly");
    const rw::Action a=Use(v,V::kJoinId);
    Check(a.kind==rw::ActionKind::pasteInvite,"offline paste button emits pasteInvite");
}

void OnlineRoomAndPvpAndChat() {
    rw::RoomWorkspaceView v;
    rv::Words w{};
    w.membersHead=L"Members %d";w.member=L"Member %d";w.you=L" (you)";w.hostMark=L"* ";
    w.armed=L"Ready";w.notArmed=L"Prep";w.hostPicks=L"Host";w.startHead=L"Start";
    w.startGo=L"GO";w.rulesHead=L"Rules";w.rulesPrice=L"Price";w.rulesOff=L"off:%ls";
    w.rulesNone=L"none";w.rulesWaiting=L"wait";

    rv::Member m[12]{};
    for(int i=0;i<12;++i){
        m[i].ordinal=i;m[i].host=(i==0);m[i].self=(i==0);m[i].armed=(i%2==0);m[i].files=rv::Files::ready;
        _snprintf_s(m[i].id,_TRUNCATE,"id%d",i);
        _snwprintf_s(m[i].displayName,64,_TRUNCATE,L"Soldier_%d",i+1);
    }
    rv::Panel panel{};
    rv::Compose(m,12,nullptr,0,nullptr,nullptr,0,true,w,&panel);
    rv::ComposeRules(true,1.5f,L"Alpha, Beta, Gamma, Delta, Epsilon, Zeta, Eta, Theta, Iota, Kappa",w,&panel);

    rw::Data d{};
    d.online=true;d.host=true;
    CopyText(d.roomName,128,L"EDF6 All Forces HQ");
    CopyText(d.missionTitle,kTextMost,L"M001 \x5F00\x59CB");
    CopyText(d.missionDifficulty,64,L"INFERNO");
    d.panel=&panel;
    d.pvp.host=true;d.pvp.online=true;
    d.pvp.settings.enabled=true;
    d.pvp.settings.relations.preset=static_cast<std::uint8_t>(pm::Preset::custom);
    d.pvp.settings.relations.rel[0][1]=d.pvp.settings.relations.rel[1][0]=pm::kFriend;
    d.hasRoomOffer=true;
    d.chatReady=true;d.kickReady=true;
    d.chatCount=1;
    CopyText(d.chat[0].sender,64,L"Soldier_2");
    CopyText(d.chat[0].text,kTextMost,L"Ready to roll!");

    v.SetData(&d);
    v.Open(0,0);
    Layer b;
    v.Build(&b,focus::Focus{});
    Check(SaidSub(b,L"EDF6 All Forces HQ"),"real room title shown");
    Check(SaidSub(b,L"Soldier_1") && SaidSub(b,L"Soldier_2"),"real member names shown");
    Check(SaidSub(b,L"Ready to roll!"),"native chat log shown");
    Check(!SaidSub(b,L"\x5730\x5F62\x6307\x7EB9"),"no terrain fingerprint badge clutter");
    Check(!SaidSub(b,L"\x6865\x63A5"),"no legacy bridge box");
    Check(b.droppedTexts==0,"no dropped texts");

    // Copy / Paste / Map / Settings / Pack / Kick / Leave
    Check(Use(v,V::kCopyId).kind==rw::ActionKind::copyInvite,"copy invite button");
    Check(Use(v,V::kPasteId).kind==rw::ActionKind::pasteInvite,"paste invite button");
    Check(Use(v,V::kMapId).kind==rw::ActionKind::gotoMap,"goto map button");
    Check(Use(v,V::kSettingsId).kind==rw::ActionKind::openSettings,"room settings button");
    Check(Use(v,V::kPackId).kind==rw::ActionKind::openPack,"room pack button");
    Check(Use(v,V::kAcceptId).kind==rw::ActionKind::acceptPreset,"accept room preset");
    Check(Use(v,V::kShareId).kind==rw::ActionKind::sharePreset,"share preset");
    Check(Use(v,V::kLeaveId).kind==rw::ActionKind::leaveRoom,"native leave room");

    // the host puts a member out: asked by name first (nav's question), then done
    Check(!There(v,V::kKickId) && There(v,V::kKickId+1),"nobody puts himself out");
    wchar_t text[kTextMost]{};
    const wchar_t* verb=L"";
    v.Ask(V::kKickId+1,text,kTextMost,&verb);
    Check(std::wcsstr(text,L"Soldier_2") && *verb,"the question says whom");
    rw::Action kick=Use(v,V::kKickId+1);
    Check(kick.kind==rw::ActionKind::kickMember && !std::strcmp(kick.memberId,"id1"),"移出 targets him");
    // asked about member 1, who moves to another row before the answer, or leaves
    v.Ask(V::kKickId+1,text,kTextMost,&verb);
    const rv::Row him=panel.row[1];
    panel.row[1]=panel.row[2];panel.row[2]=him;
    kick=Use(v,V::kKickId+1);
    Check(kick.kind==rw::ActionKind::kickMember && !std::strcmp(kick.memberId,"id1") && v.AskStands(V::kKickId+1),"his row moved: still him");
    // another of the same name is not him
    std::memcpy(panel.row[3].name,him.name,sizeof(him.name));
    panel.row[2]=panel.row[3];
    Check(!v.AskStands(V::kKickId+1),"gone: the question goes too");
    Check(Use(v,V::kKickId+1).kind==rw::ActionKind::none,"gone: nobody else is put out");
    panel.row[2]=panel.row[1];panel.row[1]=him;
    // the game's own menu of a member: everyone's but one's own, the guest's too; nothing asked first
    Check(!There(v,V::kMenuId+1),"no menu where the game's cannot be opened");
    d.menuReady=true;
    Check(!There(v,V::kMenuId) && There(v,V::kMenuId+1),"not his own");
    rw::Action menu=Use(v,V::kMenuId+1);
    Check(menu.kind==rw::ActionKind::memberMenu && !std::strcmp(menu.memberId,"id1"),"更多 names him");
    text[0]=0;
    v.Ask(V::kMenuId+1,text,kTextMost,&verb);
    Check(!text[0],"no question: the game's menu asks its own");
    Check(rw::geo::Menu(0,true).x1<=rw::geo::Kick(0).x0 && rw::geo::Menu(0,false).x1==rw::geo::Kick(0).x1,"beside 移出, or in its place");
    d.host=false;
    Check(There(v,V::kMenuId+1) && !There(v,V::kKickId+1),"a guest: the menu, no 移出");
    d.host=true;d.menuReady=false;
    // the price, on the page itself
    v.Arrow(V::kPriceId,1,0);
    rw::Action price{};
    Check(v.TakeAction(&price) && price.kind==rw::ActionKind::priceScale && price.scale==2.f,"right on the price: the next step");
    Check(rw::PriceStep(5.f,1)==5.f && rw::PriceStep(0.f,-1)==0.f && rw::PriceStep(1.1f,1)==1.25f,"the steps' ends, a value between two");

    // One cell a pair; a press goes on: ally -> neutral -> enemy -> ally
    const int pair=V::kRelationId+pm::kFactionCount;
    Check(!There(v,V::kRelationId+1),"the pair's other half is not there twice");
    const rw::Action rel=Use(v,pair);
    Check(rel.kind==rw::ActionKind::pvpChange && rel.pvp.change==crew::roompvp::Change::relation &&
          rel.pvp.fA==1 && rel.pvp.fB==0 && rel.pvp.rel==static_cast<int>(pm::kNeutral),"ally to neutral");
    auto& table=d.pvp.settings.relations.rel;
    table[0][1]=table[1][0]=pm::kNeutral;
    Check(Use(v,pair).pvp.rel==static_cast<int>(pm::kEnemy),"neutral to enemy");
    table[0][1]=table[1][0]=pm::kEnemy;
    Check(Use(v,pair).pvp.rel==static_cast<int>(pm::kFriend),"enemy to ally");
    d.pvp.settings.relations.preset=0;
    Check(!There(v,pair),"a ready-made preset: no table");
    d.pvp.settings.enabled=false;
    Check(!There(v,V::kPresetId) && !There(v,V::kFactionId),"no versus: none of its rows");
    d.pvp.settings.enabled=true;

    Check(!There(v,V::kSendId) || Use(v,V::kSendId).kind==rw::ActionKind::none,"nothing typed: nothing to send");
    Use(v,V::kChatId);
    Check(v.Typing(),"the chat box takes the typing");
    v.Type(L"Go!!",4,false);
    v.Type(L"",0,true);
    v.EndTyping(false);
    Check(!v.Typing() && !std::wcscmp(v.ChatText(),L"Go!"),"Esc leaves the box, the text stays");
    Use(v,V::kChatId);
    v.EndTyping(true);
    rw::Action sent{};
    Check(v.TakeAction(&sent) && sent.kind==rw::ActionKind::sendChat && !std::wcscmp(sent.chatText,L"Go!") && !v.ChatText()[0],"Enter sends it");
}

// A guest changes no rule and puts nobody out; a long member list turns by pages.
void Guest() {
    V v;
    rv::Words w{};
    w.membersHead=L"Members %d";w.member=L"Member %d";
    rv::Member m[14]{};
    for(int i=0;i<14;++i){_snprintf_s(m[i].id,_TRUNCATE,"id%d",i);m[i].ordinal=i;m[i].host=i==0;m[i].self=i==1;}
    rv::Panel panel{};
    rv::Compose(m,14,nullptr,0,nullptr,nullptr,0,true,w,&panel);
    rv::ComposeRules(true,1.f,L"",w,&panel);
    rw::Data d{};
    d.online=true;d.host=false;d.panel=&panel;d.kickReady=d.chatReady=true;d.hasRoomOffer=true;
    d.pvp.host=false;d.pvp.online=true;d.pvp.settings.enabled=true;
    d.pvp.settings.relations.preset=static_cast<std::uint8_t>(pm::Preset::custom);
    v.SetData(&d);v.Open(0,0);
    const int hosts[]={V::kSettingsId,V::kPackId,V::kVersusId,V::kPriceId,V::kPresetId,V::kRelationId+pm::kFactionCount,V::kKickId+2};
    for(const int id:hosts)Check(!There(v,id),"not a guest's to press");
    Check(There(v,V::kFactionId) && There(v,V::kMapId) && There(v,V::kAcceptId),"his own side is");
    static Layer b;
    v.Build(&b,focus::Focus{});
    Check(!SaidSub(b,L"Member 12") && !b.droppedTexts,"the first page of members");
    Input in{};
    nav::DrawerKeys k{};k.in=&in;k.press[kSubNext]=true;
    v.Frame(k);
    b=Layer{};
    v.Build(&b,focus::Focus{});
    Check(SaidSub(b,L"Member 12"),"RT: the next");
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the checks read the source (Chinese) texts
    OfflineJoinCard();
    OnlineRoomAndPvpAndChat();
    Guest();
    std::printf("room_workspace_logic_test: %d checks passed\n",checks);
    return 0;
}
