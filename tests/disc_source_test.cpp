// Which process tree a shared disc source is (src/disc_source_logic.h), and the messages' sizes (src/disc_wire.h).
#include "../src/disc_source_logic.h"
#include "../src/disc_wire.h"
#include <cstdio>

namespace {
int failures=0;
void Check(bool ok,const char* why) { if(!ok){std::printf("FAIL %s\n",why);++failures;} }
using disc_source::Process;
using disc_source::Tree;
}  // namespace

int main() {
    const wchar_t* const chrome=L"C:\\Chrome\\chrome.exe";
    const Process rows[]={
        {4,0,1,nullptr},
        {10,4,10,L"C:\\Windows\\explorer.exe"},
        {20,10,20,L"D:\\Steam\\steam.exe"},
        {21,20,21,L"D:\\Steam\\steamwebhelper.exe"},
        {22,21,22,L"D:\\Steam\\steamwebhelper.exe"},
        {30,20,30,L"D:\\EDF6\\EDF6.exe"},            // the game
        {31,30,31,L"D:\\EDF6\\report.exe"},
        {40,10,40,chrome},{41,40,41,chrome},{42,41,42,L"c:\\chrome\\CHROME.EXE"},
        {50,10,50,L"C:\\Fushi\\fushi.exe"},{51,50,51,L"C:\\Fushi\\mpv.exe"},
        {60,10,60,L"C:\\Teams\\ms-teams.exe"},{61,60,61,L"C:\\WebView\\msedgewebview2.exe"},
        {62,61,62,L"C:\\WebView\\msedgewebview2.exe"},
        {70,10,70,L"C:\\Fushi\\fushi.exe"},
        {80,81,80,L"C:\\Music\\player.exe"},{81,10,90,L"C:\\Music\\player.exe"},   // 81's id was taken again after 80 began
        {90,91,0,L"C:\\Loop\\a.exe"},{91,90,0,L"C:\\Loop\\a.exe"},                 // unknown times, a ring
        {95,10,95,nullptr},                                                        // a protected process
    };
    const Tree tree(rows,sizeof(rows)/sizeof(rows[0]),30);
    const auto root=[&](std::uint32_t pid) { const Process* p=tree.Root(pid); return p ? p->pid : 0u; };
    Check(root(42)==40 && root(40)==40,"a browser's audio service is its top process");
    Check(root(62)==60,"a WebView2 helper is its host app");
    Check(root(51)==51 && root(50)==50 && root(70)==70,"another program under an app is its own source, two instances are two");
    Check(root(22)==21,"Steam's web player stops below steam.exe, whose tree has the game");
    Check(!root(30) && !root(31) && !root(20) && !root(10),"never the game, what it started or what started it");
    Check(!root(95) && !root(0) && !root(999),"an unknown process is no source");
    Check(root(80)==80,"a reused parent id is no parent");
    Check(root(90)!=0,"a ring ends");
    Check(tree.Under(42,10) && !tree.Under(10,42),"under");
    // Started by the player itself (a launcher that sounds): its tree holds the game.
    const Process own[]={{1,0,1,L"C:\\L\\launcher.exe"},{2,1,2,L"C:\\L\\launcher.exe"},{3,1,3,L"C:\\EDF6.exe"}};
    const Tree launched(own,3,3);
    Check(!launched.Root(1) && launched.Root(2) && launched.Root(2)->pid==2,"the climb stops under what started the game");

    using namespace disc_wire;
    Check(SizeFits(kOffer,44) && SizeFits(kAccept,44) && !SizeFits(kOffer,45) && !SizeFits(kSound,12) && SizeFits(kSound,13) &&
          !SizeFits(0,44) && !SizeFits(4,44),"sizes by kind");
    std::printf("disc_source: %d failures\n",failures);
    return failures ? 1 : 0;
}
