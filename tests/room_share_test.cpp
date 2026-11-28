// One-key room sharing, the pure parts (src/room_share_logic.h): the room code round trip, its check digit, the
// protocol refusal, the steam://joinlobby link, reading a pasted invitation / link / lobby number, +connect_lobby.
// No game, no Windows.
#include "../src/room_share_logic.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace {
using namespace crew::roomshare;
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(1);}
}
constexpr int kProto=32;
constexpr std::uint64_t kLobby=0x0186000012345678ull;
constexpr std::uint64_t kMe=0x0110000100ABCDEFull;
}  // namespace

int main() {
    // The ids.
    Check(IsLobby(kLobby),"a lobby id");
    Check(!IsLobby(0x0186000000000000ull),"account 0 is no lobby");
    Check(!IsLobby(kMe),"a player is no lobby");
    Check(IsPlayer(kMe) && !IsPlayer(kLobby),"a player id");

    // The code: round trip over the account's whole range.
    const std::uint32_t accounts[]={1u,31u,32u,0x12345678u,0x7FFFFFFFu,0x80000000u,0xFFFFFFFFu};
    for(std::uint32_t a:accounts) {
        wchar_t code[32];
        const std::uint64_t lobby=kLobbyHigh|a;
        Check(FormatCode(kProto,lobby,code,32),"the code made");
        Check(std::wcsncmp(code,L"AF32-",5)==0 && std::wcslen(code)==14 && code[9]==L'-',"the code's shape AF32-XXXX-XXXX");
        const Parsed p=ParseInvite(code,kProto);
        Check(p.found==Found::code && p.lobby==lobby && p.protocol==kProto,"the code read back");
        // lower case, separators dropped or changed, I/L/O for 1/1/0
        wchar_t loose[32];int n=0;
        for(const wchar_t* c=code;*c;++c) {
            if(*c==L'-'){loose[n++]=L' ';continue;}
            wchar_t ch=*c;
            if(ch==L'1')ch=L'l';else if(ch==L'0')ch=L'o';
            else if(ch>=L'A' && ch<=L'Z')ch=static_cast<wchar_t>(ch-L'A'+L'a');
            loose[n++]=ch;
        }
        loose[n]=0;
        const Parsed q=ParseInvite(loose,kProto);
        Check(q.found==Found::code && q.lobby==lobby,"the code read back loosely typed");
    }
    Check(!FormatCode(kProto,kMe,nullptr,0),"no code without a buffer");
    {wchar_t c[32];Check(!FormatCode(kProto,kMe,c,32),"no code for a player id");}
    {wchar_t c[32];Check(!FormatCode(0,kLobby,c,32) && !FormatCode(1000,kLobby,c,32),"no code outside protocol 1..999");}

    // Every single-digit misread and every swap of two neighbours is caught (or names the same lobby).
    {
        wchar_t code[32];
        FormatCode(kProto,kLobby,code,32);
        const int pos[]={5,6,7,8,10,11,12,13};
        int caught=0,tried=0;
        for(int i:pos)for(int d=0;d<32;++d) {
            wchar_t m[32];std::wmemcpy(m,code,32);
            if(m[i]==static_cast<wchar_t>(kDigits[d]))continue;
            m[i]=static_cast<wchar_t>(kDigits[d]);
            const Parsed p=ParseInvite(m,kProto);
            ++tried;
            if(p.found==Found::badCheck || p.found==Found::none)++caught;   // none: past the 32-bit account
            else Check(p.found==Found::code && p.lobby!=kLobby,"a misread is a wrong check, no code or another lobby");
        }
        Check(caught*10>=tried*9,"at least nine in ten single misreads caught by the check digit");
        wchar_t s[32];std::wmemcpy(s,code,32);
        const wchar_t t=s[5];s[5]=s[6];s[6]=t;
        if(s[5]!=s[6])Check(ParseInvite(s,kProto).found!=Found::code || ParseInvite(s,kProto).lobby!=kLobby,"a swap does not name the same room");
    }

    // Another protocol: refused with the one it needs.
    {
        wchar_t code[32];
        FormatCode(31,kLobby,code,32);
        const Parsed p=ParseInvite(code,kProto);
        Check(p.found==Found::otherProtocol && p.protocol==31 && p.lobby==0 && !Joinable(p),"an older room's code refused");
        FormatCode(33,kLobby,code,32);
        Check(ParseInvite(code,kProto).found==Found::otherProtocol,"a newer room's code refused");
    }

    // The link.
    {
        wchar_t link[96];
        Check(FormatLink(kLobby,kMe,link,96),"the link made");
        Check(std::wcscmp(link,L"steam://joinlobby/2291060/109775241222575736/76561197971525103")==0,"the link's text");
        Check(!FormatLink(kLobby,0,link,96) && !FormatLink(kMe,kMe,link,96),"no link without a lobby and a sharer");
        const Parsed p=ParseInvite(L"join: steam://joinlobby/2291060/109775241222575736/76561197971525103 !",kProto);
        Check(p.found==Found::link && p.lobby==kLobby && Joinable(p),"the link read");
        Check(ParseInvite(L"STEAM://JoinLobby/2291060/109775241222575736",kProto).found==Found::link,"the link without the sharer, any case");
        Check(ParseInvite(L"steam://joinlobby/1234/109775241222575736/76561197971525103",kProto).found==Found::otherApp,"another game's link");
        Check(ParseInvite(L"steam://joinlobby/2291060/76561197971525103",kProto).found==Found::none,"a link naming no lobby");
    }

    // A bare lobby number, and nothing.
    Check(ParseInvite(L"lobby 109775241222575736",kProto).found==Found::lobby,"a bare lobby number");
    Check(ParseInvite(L"1097752412225757360",kProto).found==Found::none,"a longer number is none");
    Check(ParseInvite(L"76561197971525103",kProto).found==Found::none,"a player id is no lobby");
    Check(ParseInvite(L"",kProto).found==Found::none && ParseInvite(nullptr,kProto).found==Found::none,"empty");
    Check(ParseInvite(L"after the mission AF is fine",kProto).found==Found::none,"words with af are none");
    Check(ParseInvite(L"EDF6 All Forces",kProto).found==Found::none,"the game's name is none");

    // The whole invitation, every language: the code read back first; a misread code still joins by the link.
    for(int lang=0;lang<4;++lang) {
        wchar_t text[1024];
        Check(FormatInvite(lang,kProto,kLobby,kMe,text,1024),"the invitation made");
        const Parsed p=ParseInvite(text,kProto);
        Check(p.found==Found::code && p.lobby==kLobby,"the invitation read back as its code");
        Check(std::wcsstr(text,L"Ctrl+Shift+V")!=nullptr && std::wcsstr(text,L"steam://joinlobby/2291060/")!=nullptr,"it says how to join");
        Check(std::wcsstr(text,L"32")!=nullptr && std::wcsstr(text,L"EDF6Coop")!=nullptr,"it says what the room needs");
        wchar_t* code=std::wcsstr(text,L"AF32-");
        code[13]=code[13]==L'0' ? L'1' : L'0';   // the check digit misread
        const Parsed q=ParseInvite(text,kProto);
        Check(q.found==Found::link && q.lobby==kLobby,"a misread code: the link joins");
    }
    {wchar_t small[16];Check(!FormatInvite(1,kProto,kLobby,kMe,small,16),"too small a buffer");}
    Check(ParseInvite(L"AF32-0000-0001",kProto).found!=Found::code,"account 0 / a made-up code is no room");

    // +connect_lobby.
    Check(ConnectLobby(L"\"D:\\Steam\\EDF6.exe\" +connect_lobby 109775241222575736")==kLobby,"+connect_lobby read");
    Check(ConnectLobby(L"EDF6.exe -foo +CONNECT_LOBBY=109775241222575736 +bar")==kLobby,"+connect_lobby= any case");
    Check(ConnectLobby(L"EDF6.exe +connect_lobby \"109775241222575736\"")==kLobby,"+connect_lobby quoted");
    Check(ConnectLobby(L"EDF6.exe +connect_lobbyx 109775241222575736")==0,"another switch");
    Check(ConnectLobby(L"EDF6.exe +connect_lobby 76561197971525103")==0,"not a lobby");
    Check(ConnectLobby(L"EDF6.exe")==0 && ConnectLobby(nullptr)==0,"none");

    std::printf("room_share: %d checks passed\n",checks);
    return 0;
}
