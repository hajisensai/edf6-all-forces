// 整备房间版的成员列 / 开始条件 / 开房者规则（src/room_view_logic.h）：每行的名字、兵种、状态与点色，闸门原话进开始条件，
// 规则行的倍率格式与禁用列表，画出来的文字都在。
#include "../src/room_view_logic.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace {
namespace ar=crew::armory;
namespace rv=crew::armory::roomview;

int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::printf("FAIL: %s\n",why);std::exit(1);}
}

rv::Words TestWords() {
    rv::Words w;
    w.membersHead=L"Members %d";w.member=L"M%d";w.you=L" (you)";w.hostMark=L"* ";
    w.armed=L"ready";w.notArmed=L"setting up";w.hostPicks=L"host picks";w.checking=L"checking";
    w.generating=L"making %d";w.failed=L"failed";w.old=L"old";
    w.startHead=L"To start";w.startGo=L"GO";
    w.rulesHead=L"Rules";w.rulesPrice=L"price";w.rulesOff=L"off:%ls";w.rulesNone=L"none";w.rulesWaiting=L"waiting";
    return w;
}
const wchar_t* const kClasses[]={L"Ranger",L"Wing",L"Air",L"Fencer"};

void Rows() {
    const rv::Words w=TestWords();
    rv::Member host;host.ordinal=0;host.host=true;host.self=true;host.cls=1;host.files=rv::Files::ready;
    rv::Row r=rv::RowOf(host,kClasses,4,w);
    Check(!std::wcscmp(r.name,L"* M1 (you)") && !std::wcscmp(r.detail,L"Wing · host picks") && r.dot==rv::Dot::ready && r.self,
          "the host, this machine: marked, its class, picks the mission");
    rv::Member g;g.ordinal=2;g.cls=3;g.files=rv::Files::ready;
    r=rv::RowOf(g,kClasses,4,w);
    Check(!std::wcscmp(r.name,L"M3") && !std::wcscmp(r.detail,L"Fencer · setting up") && r.dot==rv::Dot::idle && !r.self,
          "a guest not ready: grey");
    g.armed=true;
    r=rv::RowOf(g,kClasses,4,w);
    Check(!std::wcscmp(r.detail,L"Fencer · ready") && r.dot==rv::Dot::ready,"a guest ready: green");
    g.files=rv::Files::generating;g.missing=4;
    r=rv::RowOf(g,kClasses,4,w);
    Check(!std::wcscmp(r.detail,L"Fencer · making 4") && r.dot==rv::Dot::busy,"generating: amber, how many still missing");
    g.files=rv::Files::failed;
    Check(rv::RowOf(g,kClasses,4,w).dot==rv::Dot::warn,"failed: red");
    g.files=rv::Files::old;g.cls=-1;
    r=rv::RowOf(g,kClasses,4,w);
    Check(!std::wcscmp(r.detail,L"old") && r.dot==rv::Dot::warn,"no class said: only the state");
    g.cls=9;
    Check(!std::wcscmp(rv::RowOf(g,kClasses,4,w).detail,L"old"),"a class out of range: none shown");
}

void Compose() {
    const rv::Words w=TestWords();
    rv::Member m[5];
    for(int i=0;i<5;++i){m[i].ordinal=static_cast<std::uint32_t>(i);m[i].files=rv::Files::ready;}
    m[0].host=true;m[1].self=true;
    const wchar_t* lines[]={L"M3 is not ready",L"",L"M4 failed"};
    const bool warn[]={false,false,true};
    rv::Panel p;
    rv::Compose(m,5,kClasses,4,lines,warn,3,false,w,&p);
    Check(p.members==5 && p.shown==5 && !std::wcscmp(p.membersHead,L"Members 5"),"all 5 members kept (up to 64)");
    rv::Member manyM[rv::kRowsMost+5];
    for(int i=0;i<rv::kRowsMost+5;++i)manyM[i].ordinal=i;
    rv::Compose(manyM,rv::kRowsMost+5,kClasses,4,lines,warn,0,false,w,&p);
    Check(p.members==rv::kRowsMost+5 && p.shown==rv::kRowsMost,"capped cleanly at 64");
    rv::Member named{};
    named.ordinal=0;named.host=true;
    ar::CopyText(named.displayName,64,L"CaptainEDF");
    rv::Compose(&named,1,kClasses,4,lines,warn,0,false,w,&p);
    Check(std::wcsstr(p.row[0].name,L"CaptainEDF")!=nullptr,"real display name preferred over ordinal");
    rv::Compose(m,5,kClasses,4,lines,warn,3,false,w,&p);
    Check(p.needs==2 && !std::wcscmp(p.need[0],L"M3 is not ready") && !p.needWarn[0] && p.needWarn[1],
          "held: the gate's lines, who is missing (empty ones skipped)");
    rv::Compose(m,2,kClasses,4,lines,warn,0,true,w,&p);
    Check(p.go && p.needs==1 && !std::wcscmp(p.need[0],L"GO"),"go: says so");
    const wchar_t* many[10];bool none[10]{};
    for(auto& l:many)l=L"x";
    rv::Compose(m,2,kClasses,4,many,none,10,false,w,&p);
    Check(p.needs==rv::kNeedsMost,"the lines capped");
}

void Rules() {
    const rv::Words w=TestWords();
    rv::Panel p;
    rv::ComposeRules(true,1.5f,L"Jets、Tanks",w,&p);
    Check(p.rulesKnown && !std::wcscmp(p.price,L"\x00D7\x31.5") && !std::wcscmp(p.rules,L"off:Jets、Tanks"),"the host's scale and the disabled");
    rv::ComposeRules(true,2.0f,L"",w,&p);
    Check(!std::wcscmp(p.price,L"\x00D7\x32") && !std::wcscmp(p.rules,L"off:none"),"none disabled; no zeros after the point");
    rv::ComposeRules(true,0.25f,nullptr,w,&p);
    Check(!std::wcscmp(p.price,L"\x00D7\x30.25"),"two decimals where there are");
    rv::ComposeRules(true,10.f,nullptr,w,&p);
    Check(!std::wcscmp(p.price,L"\x00D7\x31\x30"),"a whole ten stays ten");
    rv::ComposeRules(false,1.0f,L"Jets",w,&p);
    Check(!p.rulesKnown && !std::wcscmp(p.rules,L"waiting"),"before the host's word: waits");
}

}  // namespace

int main() {
    Rows();
    Compose();
    Rules();
    std::printf("room_view_logic_test: %d checks ok\n",checks);
    return 0;
}
