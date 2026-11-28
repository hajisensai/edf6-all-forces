// One-key room sharing, the pure parts (src/room_share.cpp does the game side; docs/room-share.md): the room code a
// host or member copies (its All Forces room protocol and the Steam lobby it names), the Steam link beside it, and
// reading back whatever a player pasted -- the code, the link or the bare lobby number -- or what Steam put on the
// command line (+connect_lobby <lobby>) when it started the game from a friend's 加入游戏 / a joinlobby link.
// A code of another room protocol is refused here (the joiner is told the version the room needs); a code / link of
// this protocol is only the way in: mod_room.cpp JoinRoom still checks the room's protocol, pack and EDF6Coop before
// the game joins it, whichever way the lobby was named. No game, no Windows: tests/room_share_test.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cwchar>

namespace crew::roomshare {

constexpr std::uint32_t kSteamAppId=2291060;   // EDF6 on Steam (tools/vanilla_launch.py STEAM_URL)
// A Steam lobby id: universe Public (1), account type Chat (8), the lobby instance flag (0x40000 | 0x20000): only
// the 32-bit account number differs between lobbies, so that is all the room code carries.
constexpr std::uint64_t kLobbyHigh=0x0186000000000000ull;
constexpr std::uint64_t kHighMask=0xFFFFFFFF00000000ull;
inline bool IsLobby(std::uint64_t id) noexcept { return (id&kHighMask)==kLobbyHigh && static_cast<std::uint32_t>(id)!=0; }
// A player's SteamID (universe Public, type Individual, desktop instance 1).
inline bool IsPlayer(std::uint64_t id) noexcept { return (id&kHighMask)==0x0110000100000000ull && static_cast<std::uint32_t>(id)!=0; }

// Crockford base32: no I L O U, read back case-insensitively with I/L as 1 and O as 0.
constexpr const char* kDigits="0123456789ABCDEFGHJKMNPQRSTVWXYZ";
inline int DigitValue(wchar_t c) noexcept {
    if(c>=L'a' && c<=L'z')c=static_cast<wchar_t>(c-L'a'+L'A');
    if(c==L'O')return 0;
    if(c==L'I' || c==L'L')return 1;
    for(int i=0;i<32;++i)if(static_cast<wchar_t>(kDigits[i])==c)return i;
    return -1;
}
// The check digit over the protocol and the account (each code differs from every one-digit misread / swap of it).
inline int CheckDigit(int protocol,std::uint32_t account) noexcept {
    std::uint32_t h=2166136261u^static_cast<std::uint32_t>(protocol);
    for(int i=0;i<4;++i)h=(h^((account>>(8*i))&0xFFu))*16777619u;
    return static_cast<int>((h^(h>>15)^(h>>27))&31u);
}

// "AF<protocol>-XXXX-XXXX": seven digits of the lobby's account number (35 bits, the top three zero) and a check
// digit. `out` gets at least 24 characters; false when `lobby` is not a lobby or the protocol is out of 1..999.
inline bool FormatCode(int protocol,std::uint64_t lobby,wchar_t* out,std::size_t size) noexcept {
    if(!out || size<24 || !IsLobby(lobby) || protocol<1 || protocol>999)return false;
    const auto account=static_cast<std::uint32_t>(lobby);
    wchar_t d[8];
    for(int i=0;i<7;++i)d[i]=static_cast<wchar_t>(kDigits[(account>>(5*(6-i)))&31u]);
    d[7]=static_cast<wchar_t>(kDigits[CheckDigit(protocol,account)]);
    std::swprintf(out,size,L"AF%d-%lc%lc%lc%lc-%lc%lc%lc%lc",protocol,d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]);
    return true;
}
// steam://joinlobby/<app>/<lobby>/<sharer>: what Steam opens (the game started with +connect_lobby when not running,
// GameLobbyJoinRequested in it when it is). `out` gets at least 80 characters.
inline bool FormatLink(std::uint64_t lobby,std::uint64_t sharer,wchar_t* out,std::size_t size) noexcept {
    if(!out || size<80 || !IsLobby(lobby) || !IsPlayer(sharer))return false;
    std::swprintf(out,size,L"steam://joinlobby/%u/%llu/%llu",kSteamAppId,static_cast<unsigned long long>(lobby),
        static_cast<unsigned long long>(sharer));
    return true;
}

enum class Found : int {
    none,          // nothing of a room in the text
    code,          // a room code of this protocol
    link,          // a steam://joinlobby link of EDF6
    lobby,         // a bare lobby number (17-18 digits)
    otherProtocol, // a room code of another All Forces version: `protocol` is the one it needs
    otherApp,      // a joinlobby link of another game
    badCheck,      // AF<n>-... with a wrong check digit (mistyped)
};
struct Parsed { Found found=Found::none; std::uint64_t lobby=0; int protocol=0; };
inline bool Joinable(const Parsed& p) noexcept { return p.found==Found::code || p.found==Found::link || p.found==Found::lobby; }

namespace detail {
inline bool IsDigit(wchar_t c) noexcept { return c>=L'0' && c<=L'9'; }
inline bool IsSep(wchar_t c) noexcept { return c==L'-' || c==L' ' || c==L'_'; }
inline bool StartsWithNoCase(const wchar_t* s,const wchar_t* lit) noexcept {
    for(;*lit;++s,++lit) {
        wchar_t a=*s,b=*lit;
        if(a>=L'A' && a<=L'Z')a=static_cast<wchar_t>(a-L'A'+L'a');
        if(b>=L'A' && b<=L'Z')b=static_cast<wchar_t>(b-L'A'+L'a');
        if(a!=b)return false;
    }
    return true;
}
// A run of digits at `s` (no more than 20), its value; `len` its length, 0 when none or too long.
inline std::uint64_t Number(const wchar_t* s,int& len) noexcept {
    std::uint64_t v=0;len=0;
    while(IsDigit(s[len])) {
        if(len>=20){len=0;return 0;}
        const std::uint64_t d=static_cast<std::uint64_t>(s[len]-L'0');
        if(v>(~0ull-d)/10){len=0;return 0;}
        v=v*10+d;++len;
    }
    return v;
}
// A room code at `s` ("AF<n>" then eight digits in groups split by - / space / _ or none); false when `s` is not one.
inline bool CodeAt(const wchar_t* s,const wchar_t* begin,int ourProtocol,Parsed& out) noexcept {
    if(s>begin && (IsDigit(s[-1]) || DigitValue(s[-1])>=0))return false;   // inside a longer word
    if(!StartsWithNoCase(s,L"af"))return false;
    int len=0;
    const std::uint64_t protocol=Number(s+2,len);
    if(len==0 || len>3 || protocol==0)return false;
    const wchar_t* p=s+2+len;
    int digits[8];int n=0;
    while(n<8) {
        if(IsSep(*p)){++p;continue;}
        const int v=DigitValue(*p);
        if(v<0)break;
        digits[n++]=v;++p;
    }
    if(n<8 || DigitValue(*p)>=0)return false;
    std::uint64_t account=0;
    for(int i=0;i<7;++i)account=(account<<5)|static_cast<std::uint64_t>(digits[i]);
    if(account>0xFFFFFFFFull || account==0)return false;
    const int proto=static_cast<int>(protocol);
    out.protocol=proto;
    out.lobby=kLobbyHigh|account;
    if(digits[7]!=CheckDigit(proto,static_cast<std::uint32_t>(account))){out.found=Found::badCheck;out.lobby=0;return true;}
    out.found=proto==ourProtocol ? Found::code : Found::otherProtocol;
    if(out.found!=Found::code)out.lobby=0;
    return true;
}
}  // namespace detail

// Whatever the player pasted (an invitation of ours with other words around it, a code typed by hand, the link
// alone, a lobby number): the first room code wins, then the first EDF6 joinlobby link, then a bare lobby number;
// a code with a wrong check digit is reported only when nothing else in the text names a room.
inline Parsed ParseInvite(const wchar_t* text,int ourProtocol) noexcept {
    Parsed r,bad;
    if(!text)return r;
    for(const wchar_t* s=text;*s;++s) {
        Parsed c;
        if(!detail::CodeAt(s,text,ourProtocol,c))continue;
        if(c.found!=Found::badCheck)return c;
        if(bad.found==Found::none)bad=c;   // a misread code: a link / lobby number further on still joins
    }
    for(const wchar_t* s=text;*s;++s) {
        if(!detail::StartsWithNoCase(s,L"steam://joinlobby/"))continue;
        const wchar_t* p=s+18;
        int len=0;
        const std::uint64_t app=detail::Number(p,len);
        if(len==0 || p[len]!=L'/')continue;
        p+=len+1;
        const std::uint64_t lobby=detail::Number(p,len);
        if(len==0 || !IsLobby(lobby))continue;
        if(app!=kSteamAppId){r.found=Found::otherApp;return r;}
        r.found=Found::link;r.lobby=lobby;
        return r;
    }
    for(const wchar_t* s=text;*s;++s) {
        if(!detail::IsDigit(*s) || (s>text && detail::IsDigit(s[-1])))continue;
        int len=0;
        const std::uint64_t v=detail::Number(s,len);
        if(len>=17 && IsLobby(v)){r.found=Found::lobby;r.lobby=v;return r;}
    }
    return bad;
}

// The lobby Steam named on the command line ("+connect_lobby 1097...": the game started from a friend's 加入游戏 or
// a joinlobby link); 0 when none. Only the first.
inline std::uint64_t ConnectLobby(const wchar_t* commandLine) noexcept {
    if(!commandLine)return 0;
    for(const wchar_t* s=commandLine;*s;++s) {
        if(*s!=L'+' || !detail::StartsWithNoCase(s+1,L"connect_lobby"))continue;
        const wchar_t* p=s+14;
        if(*p!=L' ' && *p!=L'\t' && *p!=L'=')continue;
        while(*p==L' ' || *p==L'\t' || *p==L'=' || *p==L'"')++p;
        int len=0;
        const std::uint64_t v=detail::Number(p,len);
        return len>0 && IsLobby(v) ? v : 0;
    }
    return 0;
}

// The invitation put on the clipboard, in the player's language (lang: 0 en, 1 zhCN, 2 zhTW, 3 ja; hudtext::Lang):
// the code, the link, how to join and what the room needs. False when the code or link could not be made.
inline bool FormatInvite(int lang,int protocol,std::uint64_t lobby,std::uint64_t sharer,wchar_t* out,std::size_t size) noexcept {
    wchar_t code[32],link[96];
    if(!out || !FormatCode(protocol,lobby,code,32) || !FormatLink(lobby,sharer,link,96))return false;
    const wchar_t* fmt=nullptr;
    switch(lang) {
    case 1: fmt=L"EDF6 全军出击 房间邀请\r\n房间码：%ls\r\nSteam 链接：%ls\r\n"
                L"加入：复制这段文字，在游戏总部或房间画面按 Ctrl+Shift+V；或打开上面的链接（Steam 会启动游戏并进房）。\r\n"
                L"需要：全军出击房间协议 %d（与房主同版本）和 EDF6Coop。";break;
    case 2: fmt=L"EDF6 全軍出擊 房間邀請\r\n房間碼：%ls\r\nSteam 連結：%ls\r\n"
                L"加入：複製這段文字，在遊戲總部或房間畫面按 Ctrl+Shift+V；或開啟上面的連結（Steam 會啟動遊戲並進房）。\r\n"
                L"需要：全軍出擊房間協定 %d（與房主同版本）和 EDF6Coop。";break;
    case 3: fmt=L"EDF6 All Forces ルーム招待\r\nルームコード：%ls\r\nSteam リンク：%ls\r\n"
                L"参加：この文をコピーして、本部かルーム画面で Ctrl+Shift+V。または上のリンクを開く（Steam がゲームを起動して入室）。\r\n"
                L"必要：All Forces ルームプロトコル %d（ホストと同じ版）と EDF6Coop。";break;
    default: fmt=L"EDF6 All Forces room invite\r\nRoom code: %ls\r\nSteam link: %ls\r\n"
                 L"Join: copy this text and press Ctrl+Shift+V in the HQ or room screen, or open the link above (Steam starts the game and joins).\r\n"
                 L"Needs: All Forces room protocol %d (the host's version) and EDF6Coop.";break;
    }
    const int n=std::swprintf(out,size,fmt,code,link,protocol);
    return n>0 && static_cast<std::size_t>(n)<size;
}

}  // namespace crew::roomshare
