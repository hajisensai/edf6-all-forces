// 整备方案的一键分享 (the player, 2026-11-29: "方案支持一键分享"; docs/feedback-1129-preset-share.md): a preset
// (loadout_preset.h) as a short printable code the player copies, pastes in a chat and another player imports as a new
// preset, and the same code in the online room (the member attribute kRoomKey, preset_share_room.cpp). Pure, no game, no
// Windows: tests/preset_share_test.cpp runs it offline.
//
// The code: kPrefix (the format version in it) then base64url (RFC 4648 §5, no padding) of
//   u8      kVersion
//   str     the preset's name (UTF-8)
//   u8      class+1 (0: the preset does not hold the player's loadout)
//   varint  n, then n distinct strings in ascending byte order, each front-coded against the one before it:
//           varint shared prefix length, str the rest
//   (class held) per class 0..kClasses-1: u8 mask of the slots holding a weapon, then a varint string index per set bit
//   varint  support entry count, then per entry varint key index, varint value index (sorted by key, as a preset is)
//   u32 LE  CRC-32 (IEEE) of every byte before it
// with str = varint length + bytes and varint = LEB128 (at most 5 bytes, below 2^31). Only names travel: WeaponTable row
// names, the [VehicleCrew] support keys and their values (identifiers of units, weapons, colours). No path, no id of the
// machine. A code of another version is refused (no older reader is kept: every member of a room runs one build).
// Decode refuses the whole code on any malformed byte; what it returns passed loadout_preset.h ValidPreset.
// What the importing machine lacks (FitHere): a weapon its table does not have, a support entry its parsers refuse is
// left out (the slot empty, the stock load), counted for the one line the screen shows.
#pragma once
#include "loadout_preset.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace crew::preset::share {

inline constexpr char kPrefix[]="EDF6P1-";
inline constexpr std::uint8_t kVersion=1;
// The room's member attribute (EDF6Coop: at most 999 bytes, printable ASCII) holds "<serial hex>;<code>": a code at
// most this long fits it with its serial.
inline constexpr std::size_t kCodeMost=960;
inline constexpr std::size_t kSupportMost=192;   // loadout_store.h kLoadoutSaveMost: a switch writes at most this many
inline constexpr std::size_t kStringMost=kClasses*kSlots+2*kSupportMost;

enum class Error : std::uint8_t { none, notFound, version, malformed, checksum, invalid };

namespace detail {
inline std::uint32_t Crc32(const std::uint8_t* p,std::size_t n) noexcept {
    std::uint32_t c=0xFFFFFFFFu;
    for(std::size_t i=0;i<n;++i) {
        c^=p[i];
        for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1u)));
    }
    return ~c;
}
inline constexpr char kB64[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
inline int B64Value(char c) noexcept {
    if(c>='A' && c<='Z')return c-'A';
    if(c>='a' && c<='z')return c-'a'+26;
    if(c>='0' && c<='9')return c-'0'+52;
    if(c=='-')return 62;
    if(c=='_')return 63;
    return -1;
}
inline std::string B64(const std::vector<std::uint8_t>& in) {
    std::string out;
    std::uint32_t acc=0;
    int bits=0;
    for(std::uint8_t b:in) {
        acc=(acc<<8)|b;bits+=8;
        while(bits>=6){bits-=6;out+=kB64[(acc>>bits)&63u];}
    }
    if(bits>0)out+=kB64[(acc<<(6-bits))&63u];
    return out;
}
// False: a length no encoding gives (one char left over) or leftover bits not zero.
inline bool UnB64(std::string_view in,std::vector<std::uint8_t>* out) {
    if(in.size()%4==1)return false;
    std::uint32_t acc=0;
    int bits=0;
    for(char c:in) {
        const int v=B64Value(c);
        if(v<0)return false;
        acc=(acc<<6)|static_cast<std::uint32_t>(v);bits+=6;
        if(bits>=8){bits-=8;out->push_back(static_cast<std::uint8_t>((acc>>bits)&0xFFu));}
    }
    return (acc&((1u<<bits)-1u))==0;
}

struct Writer {
    std::vector<std::uint8_t> b;
    void U8(std::uint32_t v) { b.push_back(static_cast<std::uint8_t>(v)); }
    void Var(std::uint32_t v) {
        while(v>=0x80){b.push_back(static_cast<std::uint8_t>(v|0x80u));v>>=7;}
        b.push_back(static_cast<std::uint8_t>(v));
    }
    void Str(std::string_view s) { Var(static_cast<std::uint32_t>(s.size()));b.insert(b.end(),s.begin(),s.end()); }
};
struct Reader {
    const std::uint8_t* p;
    std::size_t n,at=0;
    bool ok=true;
    std::uint32_t U8() noexcept { if(at>=n){ok=false;return 0;} return p[at++]; }
    std::uint32_t Var() noexcept {
        std::uint32_t v=0;
        for(int i=0;i<5;++i) {
            const std::uint32_t c=U8();
            if(!ok)return 0;
            v|=(c&0x7Fu)<<(7*i);
            if(!(c&0x80u)) {
                if(i && !c){ok=false;return 0;}         // an overlong encoding: not what Writer writes
                if(v>=0x80000000u){ok=false;return 0;}
                return v;
            }
        }
        ok=false;
        return 0;
    }
    bool Bytes(std::size_t len,std::string* out) {
        if(!ok || len>n-at){ok=false;return false;}
        out->append(reinterpret_cast<const char*>(p+at),len);
        at+=len;
        return true;
    }
};
}  // namespace detail

// `p`'s code; "" when `p` is not a valid preset or its code would be longer than kCodeMost.
inline std::string Encode(const Preset& p) {
    if(!ValidPreset(p,nullptr) || p.support.size()>kSupportMost)return {};
    std::vector<std::string> strings;
    if(p.player.cls>=0)
        for(int c=0;c<kClasses;++c)for(int s=0;s<kSlots;++s)if(!p.player.weapon[c][s].empty())strings.push_back(p.player.weapon[c][s]);
    for(const Entry& e:p.support){strings.push_back(e.key);strings.push_back(e.value);}
    std::sort(strings.begin(),strings.end());
    strings.erase(std::unique(strings.begin(),strings.end()),strings.end());
    const auto index=[&](const std::string& s){
        return static_cast<std::uint32_t>(std::lower_bound(strings.begin(),strings.end(),s)-strings.begin());
    };
    detail::Writer w;
    w.U8(kVersion);
    w.Str(p.name);
    w.U8(static_cast<std::uint32_t>(p.player.cls+1));
    w.Var(static_cast<std::uint32_t>(strings.size()));
    for(std::size_t i=0;i<strings.size();++i) {
        std::size_t shared=0;
        if(i){const std::string& a=strings[i-1];const std::string& b=strings[i];while(shared<a.size() && shared<b.size() && a[shared]==b[shared])++shared;}
        w.Var(static_cast<std::uint32_t>(shared));
        w.Str(std::string_view(strings[i]).substr(shared));
    }
    if(p.player.cls>=0)
        for(int c=0;c<kClasses;++c) {
            std::uint32_t mask=0;
            for(int s=0;s<kSlots;++s)if(!p.player.weapon[c][s].empty())mask|=1u<<s;
            w.U8(mask);
            for(int s=0;s<kSlots;++s)if(mask&(1u<<s))w.Var(index(p.player.weapon[c][s]));
        }
    w.Var(static_cast<std::uint32_t>(p.support.size()));
    for(const Entry& e:p.support){w.Var(index(e.key));w.Var(index(e.value));}
    const std::uint32_t crc=detail::Crc32(w.b.data(),w.b.size());
    for(int k=0;k<4;++k)w.U8((crc>>(8*k))&0xFFu);
    std::string out=kPrefix+detail::B64(w.b);
    if(out.size()>kCodeMost)return {};
    return out;
}

// The code found in `text` (a chat line pasted whole: the first kPrefix-like "EDF6P<digits>-" in it, up to the first
// character not of base64url), decoded into *out; *out untouched unless none. `why`: the screen's line.
inline Error Decode(std::string_view text,Preset* out,std::string* why) {
    auto no=[&](Error e,const char* w){if(why)*why=w;return e;};
    std::size_t at=text.find("EDF6P");
    if(at==std::string_view::npos)return no(Error::notFound,"剪贴板里没有方案码（EDF6P1-…）");
    at+=5;
    std::size_t digits=at;
    while(digits<text.size() && text[digits]>='0' && text[digits]<='9')++digits;
    if(digits==at || digits>=text.size() || text[digits]!='-')return no(Error::malformed,"方案码开头坏了");
    if(text.substr(at,digits-at)!=std::string_view(kPrefix+5,1))
        return no(Error::version,"方案码的版本和本插件不同（双方要装同一版全军出击）");
    std::size_t end=digits+1;
    while(end<text.size() && detail::B64Value(text[end])>=0)++end;
    if(end-(digits+1)>kCodeMost)return no(Error::malformed,"方案码太长");
    std::vector<std::uint8_t> bytes;
    if(!detail::UnB64(text.substr(digits+1,end-digits-1),&bytes) || bytes.size()<5)
        return no(Error::malformed,"方案码不完整（复制时少了字符？）");
    const std::size_t body=bytes.size()-4;
    std::uint32_t crc=0;
    for(int k=0;k<4;++k)crc|=static_cast<std::uint32_t>(bytes[body+static_cast<std::size_t>(k)])<<(8*k);
    if(crc!=detail::Crc32(bytes.data(),body))return no(Error::checksum,"方案码校验不对（复制时改动或少了字符？）");
    detail::Reader r{bytes.data(),body};
    if(r.U8()!=kVersion)return no(Error::version,"方案码的版本和本插件不同（双方要装同一版全军出击）");
    Preset p;
    const std::uint32_t nameLen=r.Var();
    if(!r.ok || nameLen>kPresetNameMost || !r.Bytes(nameLen,&p.name))return no(Error::malformed,"方案码里的方案名坏了");
    const std::uint32_t cls=r.U8();
    if(!r.ok || cls>static_cast<std::uint32_t>(kClasses))return no(Error::malformed,"方案码里的兵种坏了");
    p.player.cls=static_cast<int>(cls)-1;
    const std::uint32_t n=r.Var();
    if(!r.ok || n>kStringMost)return no(Error::malformed,"方案码里的名字表坏了");
    std::vector<std::string> strings(n);
    for(std::uint32_t i=0;i<n;++i) {
        const std::uint32_t shared=r.Var();
        const std::uint32_t len=r.ok ? r.Var() : 0;
        const std::size_t before=i ? strings[i-1].size() : 0;
        if(!r.ok || shared>before || std::size_t{shared}+len>kValueMost)return no(Error::malformed,"方案码里的名字表坏了");
        if(i)strings[i]=strings[i-1].substr(0,shared);
        if(!r.Bytes(len,&strings[i]) || (i && !(strings[i-1]<strings[i])))return no(Error::malformed,"方案码里的名字表坏了");
    }
    if(p.player.cls>=0)
        for(int c=0;c<kClasses;++c) {
            const std::uint32_t mask=r.U8();
            if(!r.ok || mask>=(1u<<kSlots))return no(Error::malformed,"方案码里的武器坏了");
            for(int s=0;s<kSlots;++s) {
                if(!(mask&(1u<<s)))continue;
                const std::uint32_t i=r.Var();
                if(!r.ok || i>=n)return no(Error::malformed,"方案码里的武器坏了");
                p.player.weapon[c][s]=strings[i];
            }
        }
    const std::uint32_t entries=r.Var();
    if(!r.ok || entries>kSupportMost)return no(Error::malformed,"方案码里的支援配置坏了");
    for(std::uint32_t k=0;k<entries;++k) {
        const std::uint32_t key=r.Var();
        const std::uint32_t value=r.ok ? r.Var() : 0;
        if(!r.ok || key>=n || value>=n)return no(Error::malformed,"方案码里的支援配置坏了");
        p.support.push_back(Entry{strings[key],strings[value]});
    }
    if(r.at!=body)return no(Error::malformed,"方案码末尾多了内容");
    std::string w;
    if(!ValidPreset(p,&w)) {
        if(why)*why="方案码里的方案无效："+w;
        return Error::invalid;
    }
    *out=std::move(p);
    if(why)why->clear();
    return Error::none;
}

// What FitHere left out of an imported preset.
struct Fit {
    int weapons=0;   // slots whose weapon this machine's table does not have: left empty
    int support=0;   // support entries this machine's parsers refuse (a unit or a value it does not know): stock load
};
// `p` made what this machine can hold: known(name) says the weapon table has that row, supportOk(key, value) that the
// plugin's parsers take the entry.
template<class Known,class SupportOk>
Fit FitHere(Preset& p,Known known,SupportOk supportOk) {
    Fit f;
    for(int c=0;c<kClasses;++c)
        for(int s=0;s<kSlots;++s) {
            std::string& w=p.player.weapon[c][s];
            if(!w.empty() && !known(static_cast<const std::string&>(w))){w.clear();++f.weapons;}
        }
    std::vector<Entry> kept;
    for(Entry& e:p.support) {
        if(supportOk(static_cast<const std::string&>(e.key),static_cast<const std::string&>(e.value)))kept.push_back(std::move(e));
        else ++f.support;
    }
    p.support.swap(kept);
    return f;
}

// --- The room: "<serial, 8 hex digits>;<code>" ---
inline std::string RoomValue(std::uint32_t serial,const std::string& code) {
    static constexpr char kHex[]="0123456789ABCDEF";
    std::string out(8,'0');
    for(int i=0;i<8;++i)out[static_cast<std::size_t>(7-i)]=kHex[(serial>>(4*i))&15u];
    return out+";"+code;
}
inline bool ParseRoomValue(std::string_view v,std::uint32_t* serial,std::string_view* code) noexcept {
    if(v.size()<10 || v[8]!=';')return false;
    std::uint32_t s=0;
    for(std::size_t i=0;i<8;++i) {
        const char c=v[i];
        const int d=c>='0' && c<='9' ? c-'0' : c>='A' && c<='F' ? c-'A'+10 : -1;
        if(d<0)return false;
        s=(s<<4)|static_cast<std::uint32_t>(d);
    }
    *serial=s;
    *code=v.substr(9);
    return true;
}

// Which shares of the room's other members were seen: a member's (id, serial) not seen before is an offer. A member
// gone and back with the same serial is seen again (Forget at another room).
class Offers {
public:
    static constexpr std::size_t kMembersMost=64;
    // True: new (the caller takes it as the latest offer).
    bool See(std::string_view member,std::uint32_t serial) {
        for(Seen& s:seen_)
            if(s.member==member) {
                if(s.serial==serial)return false;
                s.serial=serial;
                return true;
            }
        if(seen_.size()>=kMembersMost)seen_.erase(seen_.begin());
        seen_.push_back(Seen{std::string(member),serial});
        return true;
    }
    void Forget() noexcept { seen_.clear(); }
private:
    struct Seen { std::string member; std::uint32_t serial=0; };
    std::vector<Seen> seen_;
};

}  // namespace crew::preset::share
