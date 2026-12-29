// One-key room sharing, the pure parts (src/room_share.cpp does the game side; docs/notes/room-share.md): the room code a
// host or member copies (its All Forces room protocol and the Steam lobby it names), the Steam link beside it, and
// reading back whatever a player pasted -- the code, the link or the bare lobby number -- or what Steam put on the
// command line (+connect_lobby <lobby>) when it started the game from a friend's 加入游戏 / a joinlobby link.
// Direct link (EDF6Coop's DirectNet): the invite also names the room host's addresses ("1.2.3.4:27015",
// "[2408::5]:27015", "my.ddns.net:40000", from EDF6Coop_DirectShareAddresses), as the direct code
// AFD<protocol>-... (the lobby and up to four addresses, checked) and as plain text; a pasted direct code or bare
// "IPv4:port" / "[IPv6]:port" goes to EDF6Coop_DirectJoinAddresses, dialled first once the game is in the room.
// A code of another room protocol is refused here (the joiner is told the version the room needs); a code / link of
// this protocol is only the way in: mod_room.cpp JoinRoom still checks the room's protocol, pack and EDF6Coop before
// the game joins it, whichever way the lobby was named. No game, no Windows: tests/room_share_test.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

// One host address of a direct link: an IPv4, an IPv6 or a host name, and the port.
struct Address {
    enum Kind : std::uint8_t { none=0, v4=1, v6=2, name=3 } kind=none;
    std::uint8_t ip[16]{};
    char host[64]{};   // kind name: letters, digits, '.', '-' (with a letter), NUL-terminated
    std::uint16_t port=0;
};
constexpr int kMaxAddresses=4;          // EDF6Coop's kMaxHostCandidates
constexpr std::size_t kDirectSize=320;  // four names of 63 and their ports, space-separated

enum class Found : int {
    none,          // nothing of a room in the text
    code,          // a room code of this protocol
    link,          // a steam://joinlobby link of EDF6
    lobby,         // a bare lobby number (17-18 digits)
    otherProtocol, // a room / direct code of another All Forces version: `protocol` is the one it needs
    otherApp,      // a joinlobby link of another game
    badCheck,      // AF<n>-... / AFD<n>-... with a wrong check (mistyped)
    direct,        // a direct code of this protocol: the lobby and the host's addresses
    addressOnly,   // host addresses but no room: not joinable (a direct link needs the room, docs/notes/room-share.md)
};
// `direct`: the host addresses found (the direct code's, else the bare ones in the text), space-separated as
// EDF6Coop_DirectJoinAddresses takes them; "" none.
struct Parsed { Found found=Found::none; std::uint64_t lobby=0; int protocol=0; char direct[kDirectSize]{}; };
inline bool Joinable(const Parsed& p) noexcept {
    return p.found==Found::code || p.found==Found::link || p.found==Found::lobby || p.found==Found::direct;
}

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
template<class Ch> bool IsHex(Ch c) noexcept { return (c>='0' && c<='9') || (c>='a' && c<='f') || (c>='A' && c<='F'); }
template<class Ch> std::uint32_t HexValue(Ch c) noexcept {
    return static_cast<std::uint32_t>(c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : c-'A'+10);
}
template<class Ch> bool IsLetter(Ch c) noexcept { return (c>='a' && c<='z') || (c>='A' && c<='Z'); }
template<class Ch> bool IsNameChar(Ch c) noexcept { return IsLetter(c) || (c>='0' && c<='9') || c=='.' || c=='-'; }
// ":port" (1..65535) at `s`; its length, 0 when none.
template<class Ch> int PortAt(const Ch* s,std::uint16_t& port) noexcept {
    if(*s!=':')return 0;
    std::uint32_t v=0;int n=1;
    while(s[n]>='0' && s[n]<='9') {
        v=v*10+static_cast<std::uint32_t>(s[n]-'0');
        if(++n>6 || v>65535)return 0;
    }
    if(n==1 || v==0)return 0;
    port=static_cast<std::uint16_t>(v);
    return n;
}
// A dotted IPv4 at `s`; its length, 0 when none.
template<class Ch> int V4At(const Ch* s,std::uint8_t* ip) noexcept {
    int n=0;
    for(int part=0;part<4;++part) {
        if(part>0){if(s[n]!='.')return 0;++n;}
        std::uint32_t v=0;int d=0;
        while(s[n]>='0' && s[n]<='9'){v=v*10+static_cast<std::uint32_t>(s[n]-'0');++n;if(++d>3 || v>255)return 0;}
        if(d==0)return 0;
        ip[part]=static_cast<std::uint8_t>(v);
    }
    return n;
}
// An IPv6 between brackets at `s` ("[2408::5]"; no zone, no dotted tail); its length, 0 when none.
template<class Ch> int V6At(const Ch* s,std::uint8_t* ip) noexcept {
    if(*s!='[')return 0;
    std::uint16_t head[8]{},tail[8]{};int nh=0,nt=0;bool gap=false;
    int n=1;
    if(s[n]==':'){if(s[n+1]!=':')return 0;gap=true;n+=2;}
    while(s[n]!=']') {
        if(!IsHex(s[n]) || nh+nt>=8)return 0;
        std::uint32_t v=0;int d=0;
        while(IsHex(s[n])){v=(v<<4)|HexValue(s[n]);++n;if(++d>4)return 0;}
        (gap ? tail[nt++] : head[nh++])=static_cast<std::uint16_t>(v);
        if(s[n]==']')break;
        if(s[n]!=':')return 0;
        ++n;
        if(s[n]==':'){if(gap)return 0;gap=true;++n;}
        else if(s[n]==']')return 0;   // "1:]"
    }
    if(gap ? nh+nt>7 : nh!=8)return 0;
    std::uint16_t g[8]{};
    for(int i=0;i<nh;++i)g[i]=head[i];
    for(int i=0;i<nt;++i)g[8-nt+i]=tail[i];
    for(int i=0;i<8;++i){ip[2*i]=static_cast<std::uint8_t>(g[i]>>8);ip[2*i+1]=static_cast<std::uint8_t>(g[i]&0xFFu);}
    return n+1;
}
// A host name at `s` (letters, digits, '.', '-'; a letter in it, not starting with '.' / '-', at most 63) into
// `host` (64); its length, 0 when none.
template<class Ch> int NameAt(const Ch* s,char* host) noexcept {
    int n=0;bool letter=false;
    while(IsNameChar(s[n])) {
        if(n>=63)return 0;
        letter=letter || IsLetter(s[n]);
        host[n]=static_cast<char>(s[n]);++n;
    }
    host[n]=0;
    return letter && host[0]!='.' && host[0]!='-' ? n : 0;
}
// "IPv4:port", "[IPv6]:port" or (allowNames) "name:port" at `s`; its length, 0 when none.
template<class Ch> int AddressAt(const Ch* s,Address& a,bool allowNames) noexcept {
    a=Address{};
    int n=V6At(s,a.ip);
    if(n)a.kind=Address::v6;
    else if((n=V4At(s,a.ip))!=0 && s[n]==':')a.kind=Address::v4;
    else if(allowNames && (n=NameAt(s,a.host))!=0)a.kind=Address::name;
    else return 0;
    const int p=PortAt(s+n,a.port);
    if(!p){a=Address{};return 0;}
    return n+p;
}
// The address as text ("1.2.3.4:27015", "[2408::5]:27015" in RFC 5952 form, "name:port") in `out` (80); its length.
inline int AddressText(const Address& a,char* out) noexcept {
    char ip[64];
    if(a.kind==Address::v4)std::snprintf(ip,sizeof(ip),"%u.%u.%u.%u",a.ip[0],a.ip[1],a.ip[2],a.ip[3]);
    else if(a.kind==Address::name)std::snprintf(ip,sizeof(ip),"%s",a.host);
    else if(a.kind==Address::v6) {
        unsigned g[8];
        for(int i=0;i<8;++i)g[i]=(static_cast<unsigned>(a.ip[2*i])<<8)|a.ip[2*i+1];
        int best=-1,bestLen=1;   // the longest run of two or more zero groups (the first of equals) is "::"
        for(int i=0;i<8;) {
            if(g[i]){++i;continue;}
            int j=i;
            while(j<8 && !g[j])++j;
            if(j-i>bestLen){best=i;bestLen=j-i;}
            i=j;
        }
        std::size_t n=0;
        ip[n++]='[';
        for(int i=0;i<8;++i) {
            if(i==best){ip[n++]=':';ip[n++]=':';i+=bestLen-1;continue;}
            if(i>0 && i!=best+bestLen)ip[n++]=':';
            n+=static_cast<std::size_t>(std::snprintf(ip+n,sizeof(ip)-n,"%x",g[i]));
        }
        ip[n++]=']';ip[n]=0;
    } else {out[0]=0;return 0;}
    return std::snprintf(out,80,"%s:%u",ip,static_cast<unsigned>(a.port));
}
// `a` appended to the space-separated list `out` (kDirectSize) unless it is there already; false when it is full.
inline bool AppendAddress(char* out,int& count,const Address& a) noexcept {
    char one[80];
    const int n=AddressText(a,one);
    if(n<=0)return false;
    for(const char* p=out;(p=std::strstr(p,one))!=nullptr;p+=n)
        if((p==out || p[-1]==' ') && (p[n]==' ' || p[n]==0))return true;
    const std::size_t have=std::strlen(out);
    if(count>=kMaxAddresses || have+1+static_cast<std::size_t>(n)>=kDirectSize)return false;
    std::snprintf(out+have,kDirectSize-have,"%s%s",have ? " " : "",one);
    ++count;
    return true;
}

// The direct code's check: ten bits over the protocol and the payload.
inline unsigned DirectCheck(int protocol,const std::uint8_t* bytes,std::size_t n) noexcept {
    std::uint32_t h=2166136261u^static_cast<std::uint32_t>(protocol);
    h=(h^static_cast<std::uint32_t>(n))*16777619u;
    for(std::size_t i=0;i<n;++i)h=(h^bytes[i])*16777619u;
    return (h^(h>>10)^(h>>20)^(h>>30))&1023u;
}
// The payload's most: the lobby's account (4), four addresses as long as a name can make them (kind, length, 63,
// port); and its base32 digits with the check's two.
constexpr std::size_t kDirectBytes=4+kMaxAddresses*(2+63+2);
constexpr std::size_t kDirectDigits=(kDirectBytes*8+4)/5+2;

// A direct code at `s` ("AFD<n>" then base32 digits in groups split by '-', the last two the check); its length in
// `len`; false when `s` is not one. found: direct (lobby and direct set), otherProtocol or badCheck.
inline bool DirectAt(const wchar_t* s,const wchar_t* begin,int ourProtocol,Parsed& out,int& len) noexcept {
    if(s>begin && (IsDigit(s[-1]) || DigitValue(s[-1])>=0))return false;   // inside a longer word
    if(!StartsWithNoCase(s,L"afd"))return false;
    int nlen=0;
    const std::uint64_t protocol=Number(s+3,nlen);
    if(nlen==0 || nlen>3 || protocol==0 || s[3+nlen]!=L'-')return false;
    const wchar_t* p=s+3+nlen;
    unsigned digits[kDirectDigits];std::size_t n=0;
    for(;;) {
        if(*p==L'-' && DigitValue(p[1])>=0){++p;continue;}
        const int v=DigitValue(*p);
        if(v<0)break;
        if(n>=kDirectDigits)return false;
        digits[n++]=static_cast<unsigned>(v);++p;
    }
    if(n<2+7)return false;   // the lobby's 4 bytes and the check at least
    len=static_cast<int>(p-s);
    const int proto=static_cast<int>(protocol);
    out=Parsed{};
    out.protocol=proto;
    out.found=Found::badCheck;
    const std::size_t payload=n-2,bytes=payload*5/8;
    if(bytes>kDirectBytes || (bytes*8+4)/5!=payload)return true;   // not a length FormatDirectCode writes
    std::uint8_t b[kDirectBytes]{};
    std::uint32_t acc=0;int bits=0;std::size_t k=0;
    for(std::size_t i=0;i<payload;++i) {
        acc=(acc<<5)|digits[i];bits+=5;
        if(bits>=8){bits-=8;if(k<bytes)b[k++]=static_cast<std::uint8_t>(acc>>bits);acc&=(1u<<bits)-1u;}
    }
    if(acc!=0 || ((digits[payload]<<5)|digits[payload+1])!=DirectCheck(proto,b,bytes))return true;
    // The payload: the lobby's account, then each address (kind; 4 / 16 bytes, or a length and a name; the port).
    const std::uint32_t account=(static_cast<std::uint32_t>(b[0])<<24)|(static_cast<std::uint32_t>(b[1])<<16)|
        (static_cast<std::uint32_t>(b[2])<<8)|b[3];
    if(!account)return true;
    std::size_t at=4;int count=0;
    while(at<bytes) {
        Address a;
        const unsigned kind=b[at++];
        std::size_t size=kind==Address::v4 ? 4 : kind==Address::v6 ? 16 : 0;
        if(kind==Address::name){if(at>=bytes)return true;size=b[at++];if(size==0 || size>63)return true;}
        else if(!size)return true;
        if(at+size+2>bytes)return true;
        if(kind==Address::name) {
            char name[64];
            for(std::size_t i=0;i<size;++i)name[i]=static_cast<char>(b[at+i]);
            name[size]=0;
            if(NameAt(name,a.host)!=static_cast<int>(size))return true;
        } else std::memcpy(a.ip,b+at,size);
        a.kind=static_cast<Address::Kind>(kind);
        at+=size;
        a.port=static_cast<std::uint16_t>((b[at]<<8)|b[at+1]);
        at+=2;
        if(!a.port || !AppendAddress(out.direct,count,a)){out.direct[0]=0;return true;}
    }
    if(!count)return true;
    if(proto!=ourProtocol){out.found=Found::otherProtocol;out.direct[0]=0;return true;}
    out.found=Found::direct;
    out.lobby=kLobbyHigh|account;
    return true;
}
// The bare "IPv4:port" / "[IPv6]:port" in `text` (not inside a longer word, number or link) into `out`
// (kDirectSize), at most four; how many.
inline int BareAddresses(const wchar_t* text,char* out) noexcept {
    out[0]=0;
    int count=0;
    for(const wchar_t* s=text;*s;++s) {
        if(*s!=L'[' && !IsDigit(*s))continue;
        if(s>text && (IsNameChar(s[-1]) || s[-1]==L':' || s[-1]==L'/'))continue;
        Address a;
        const int n=AddressAt(s,a,false);
        if(!n || IsNameChar(s[n]) || s[n]==L':')continue;
        if(!AppendAddress(out,count,a))break;
        s+=n-1;
    }
    return count;
}
}  // namespace detail

// The longest direct code and its NUL: "AFD999", every digit, a '-' before each group of four.
constexpr std::size_t kDirectCodeSize=6+detail::kDirectDigits+(detail::kDirectDigits+3)/4+1;

// "AFD<protocol>-XXXX-...": the lobby and the direct-link host addresses `addresses` names (space-separated
// "IPv4:port" / "[IPv6]:port" / "name:port" as EDF6Coop_DirectShareAddresses gives them; the first four that
// parse) with a ten-bit check. False when none parses, `lobby` is not a lobby or `out` is too small (kDirectCodeSize
// is enough for any four; three IP addresses take about 80).
inline bool FormatDirectCode(int protocol,std::uint64_t lobby,const char* addresses,wchar_t* out,std::size_t size) noexcept {
    if(!out || !size || !addresses || !IsLobby(lobby) || protocol<1 || protocol>999)return false;
    out[0]=0;
    std::uint8_t b[detail::kDirectBytes];
    const auto account=static_cast<std::uint32_t>(lobby);
    for(int i=0;i<4;++i)b[i]=static_cast<std::uint8_t>(account>>(24-8*i));
    std::size_t n=4;int count=0;
    for(const char* s=addresses;*s && count<kMaxAddresses;) {
        if(*s==' '){++s;continue;}
        Address a;
        const int len=detail::AddressAt(s,a,true);
        if(!len || (s[len]!=' ' && s[len]!=0)){while(*s && *s!=' ')++s;continue;}   // not one a code carries
        s+=len;
        b[n++]=a.kind;
        if(a.kind==Address::name) {
            const std::size_t h=std::strlen(a.host);
            b[n++]=static_cast<std::uint8_t>(h);
            std::memcpy(b+n,a.host,h);n+=h;
        } else {
            const std::size_t ip=a.kind==Address::v4 ? 4 : 16;
            std::memcpy(b+n,a.ip,ip);n+=ip;
        }
        b[n++]=static_cast<std::uint8_t>(a.port>>8);b[n++]=static_cast<std::uint8_t>(a.port&0xFFu);
        ++count;
    }
    if(!count)return false;
    unsigned digits[detail::kDirectDigits];std::size_t d=0;
    std::uint32_t acc=0;int bits=0;
    for(std::size_t i=0;i<n;++i) {
        acc=(acc<<8)|b[i];bits+=8;
        while(bits>=5){bits-=5;digits[d++]=(acc>>bits)&31u;}
        acc&=(1u<<bits)-1u;
    }
    if(bits)digits[d++]=(acc<<(5-bits))&31u;
    const unsigned check=detail::DirectCheck(protocol,b,n);
    digits[d++]=check>>5;digits[d++]=check&31u;
    const int w=std::swprintf(out,size,L"AFD%d",protocol);
    if(w<0)return false;
    std::size_t at=static_cast<std::size_t>(w);
    for(std::size_t i=0;i<d;++i) {
        if(at+3>size){out[0]=0;return false;}
        if(i%4==0)out[at++]=L'-';
        out[at++]=static_cast<wchar_t>(kDigits[digits[i]]);
    }
    out[at]=0;
    return true;
}

// Whatever the player pasted (an invitation of ours with other words around it, a code typed by hand, the link
// alone, a lobby number, host addresses): the first direct code wins (the room and its host's addresses), then
// the first room code, then the first EDF6 joinlobby link, then a bare lobby number -- these with the bare host
// addresses in the text as `direct`. Bare addresses and no room are addressOnly. A code with a wrong check is
// reported only when nothing else in the text names a room.
inline Parsed ParseInvite(const wchar_t* text,int ourProtocol) noexcept {
    Parsed r,bad;
    if(!text)return r;
    const wchar_t* badFrom=nullptr;const wchar_t* badTo=nullptr;   // a misread direct code: no room code inside it
    for(const wchar_t* s=text;*s;++s) {
        int len=0;
        if(!detail::DirectAt(s,text,ourProtocol,r,len))continue;
        if(r.found!=Found::badCheck)return r;
        if(bad.found==Found::none){bad=r;badFrom=s;badTo=s+len;}
        s+=len-1;
    }
    r=Parsed{};
    const auto named=[&]() noexcept {
        for(const wchar_t* s=text;*s;++s) {
            if(s>=badFrom && s<badTo)continue;
            Parsed c;
            if(!detail::CodeAt(s,text,ourProtocol,c))continue;
            if(c.found!=Found::badCheck){r=c;return;}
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
            if(app!=kSteamAppId){r.found=Found::otherApp;return;}
            r.found=Found::link;r.lobby=lobby;
            return;
        }
        for(const wchar_t* s=text;*s;++s) {
            if(!detail::IsDigit(*s) || (s>text && detail::IsDigit(s[-1])))continue;
            int len=0;
            const std::uint64_t v=detail::Number(s,len);
            if(len>=17 && IsLobby(v)){r.found=Found::lobby;r.lobby=v;return;}
        }
    };
    named();
    if(Joinable(r)){detail::BareAddresses(text,r.direct);return r;}
    if(r.found!=Found::none)return r;   // otherProtocol / otherApp
    if(bad.found==Found::none && detail::BareAddresses(text,r.direct)>0){r.found=Found::addressOnly;return r;}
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
// the code, the link, how to join and what the room needs; with `direct` (the host's direct-link addresses,
// EDF6Coop_DirectShareAddresses; null / "" none) also the direct code and the addresses. False when the code or
// link could not be made.
inline bool FormatInvite(int lang,int protocol,std::uint64_t lobby,std::uint64_t sharer,const char* direct,
                         wchar_t* out,std::size_t size) noexcept {
    wchar_t code[32],link[96];
    if(!out || !FormatCode(protocol,lobby,code,32) || !FormatLink(lobby,sharer,link,96))return false;
    wchar_t directCode[kDirectCodeSize];
    if(!direct || !*direct || !FormatDirectCode(protocol,lobby,direct,directCode,kDirectCodeSize))directCode[0]=0;
    wchar_t extra[kDirectSize+kDirectCodeSize+120];   // the direct part: "" without addresses
    extra[0]=0;
    if(directCode[0]) {
        wchar_t addresses[kDirectSize];
        std::size_t n=0;
        for(;direct[n] && n+1<kDirectSize;++n)addresses[n]=static_cast<wchar_t>(static_cast<unsigned char>(direct[n]));
        addresses[n]=0;
        const wchar_t* dfmt=nullptr;
        switch(lang) {
        case 1: dfmt=L"直连码：%ls\r\n直连地址：%ls（进房后先直连这些地址，同一局域网也能直连）\r\n";break;
        case 2: dfmt=L"直連碼：%ls\r\n直連位址：%ls（進房後先直連這些位址，同一區域網路也能直連）\r\n";break;
        case 3: dfmt=L"直結コード：%ls\r\n直結アドレス：%ls（入室後まずこれらに直結。同じ LAN でも直結可）\r\n";break;
        default: dfmt=L"Direct code: %ls\r\nDirect addresses: %ls (dialled first once in the room; LAN works too)\r\n";break;
        }
        if(std::swprintf(extra,sizeof(extra)/sizeof(extra[0]),dfmt,directCode,addresses)<0)return false;
    }
    const wchar_t* fmt=nullptr;
    switch(lang) {
    case 1: fmt=L"EDF6 全军出击 房间邀请\r\n房间码：%ls\r\nSteam 链接：%ls\r\n%ls"
                L"加入：复制这段文字，在游戏总部或房间画面按 Ctrl+Shift+V；或打开上面的链接（Steam 会启动游戏并进房）。\r\n"
                L"需要：全军出击房间协议 %d（与房主同版本）和 EDF6Coop。";break;
    case 2: fmt=L"EDF6 全軍出擊 房間邀請\r\n房間碼：%ls\r\nSteam 連結：%ls\r\n%ls"
                L"加入：複製這段文字，在遊戲總部或房間畫面按 Ctrl+Shift+V；或開啟上面的連結（Steam 會啟動遊戲並進房）。\r\n"
                L"需要：全軍出擊房間協定 %d（與房主同版本）和 EDF6Coop。";break;
    case 3: fmt=L"EDF6 All Forces ルーム招待\r\nルームコード：%ls\r\nSteam リンク：%ls\r\n%ls"
                L"参加：この文をコピーして、本部かルーム画面で Ctrl+Shift+V。または上のリンクを開く（Steam がゲームを起動して入室）。\r\n"
                L"必要：All Forces ルームプロトコル %d（ホストと同じ版）と EDF6Coop。";break;
    default: fmt=L"EDF6 All Forces room invite\r\nRoom code: %ls\r\nSteam link: %ls\r\n%ls"
                 L"Join: copy this text and press Ctrl+Shift+V in the HQ or room screen, or open the link above (Steam starts the game and joins).\r\n"
                 L"Needs: All Forces room protocol %d (the host's version) and EDF6Coop.";break;
    }
    const int n=std::swprintf(out,size,fmt,code,link,extra,protocol);
    return n>0 && static_cast<std::size_t>(n)<size;
}

}  // namespace crew::roomshare
