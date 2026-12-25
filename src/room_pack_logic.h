// The online room's mission pack switch (the host picks another pack in the room: the stock 任务包 button,
// HUiRoom::OnRequest_DLCSelect / HUiRoomSetting::OnRequest_DLC), pure: no Windows, no game, no EDF6Coop
// (tests/room_pack_test.cpp). src/room_pack.cpp is the game's half (docs/re/pack-switch-re.md §4).
//
// Why: a guest is admitted to a room by the room's pack (mod_room.cpp RoomPackAdmitted: AF_PACK against its own
// packs.ini), but the host may switch the room's pack after the guest is in, and every guest's room then follows
// (HUiRoom::OnUpdate 0x8FE38D: the lobby's DLC differs from the guest's mode -> 0x9542B0 + 0x9002D0), with no check: a
// guest without that pack, with another version of it, or lacking rows the host can choose, would load missions it does
// not have. So every member tells the room which packs it has, in its host-settings word (host_settings_logic.h,
// EDF6X_AF_ROOM, field k=: a new key would be EDF6Coop's 17th published key of this process, past
// EDF6COOP_MEMBER_ATTRIBUTE_MAX_KEYS 16), and:
//   - the host's pack list in the room offers only the packs every member takes (Takes: the same admission as a join,
//     mission_packs.h Admit, against the member's entry); one member without a word (not read yet) and no other pack of
//     ours is offered;
//   - a guest whose room is about to follow a pack it does not take (GuestAdmit against the host's entry) does not
//     follow: it leaves the room the stock way and says why (room_pack.cpp). The host's word not read yet: it waits.
//
// The field: the installed packs in id order, ',' between them, each "<id>/<tag>/<digest>/<rows>/<missing>", <missing>
// the placeholder rows as ascending maximal runs "a" or "a-b" (0-based) joined by '.', empty when none. A pack that does
// not fit kTextSize is left out (this machine then does not take it in a room; room_pack.cpp logs it).
#pragma once
#include "mission_packs.h"
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace crew::roompack {

inline constexpr std::size_t kTextSize=384;   // the k= field with its NUL (host_settings_logic.h kWordMost counts it)

namespace detail {
inline bool Append(char* out,std::size_t size,std::size_t& n,const char* text) noexcept {
    const std::size_t len=std::strlen(text);
    if(n+len>=size)return false;
    std::memcpy(out+n,text,len);
    n+=len;
    out[n]=0;
    return true;
}
// A whole decimal number, no sign, no leading zero (but "0"), at most 4 digits.
inline bool Number(std::string_view v,int& out) noexcept {
    if(v.empty() || v.size()>4 || (v.size()>1 && v[0]=='0'))return false;
    int r=0;
    for(const char c:v) {
        if(c<'0' || c>'9')return false;
        r=r*10+(c-'0');
    }
    out=r;
    return true;
}
inline std::string_view Cut(std::string_view& rest,char sep) noexcept {
    const std::size_t at=rest.find(sep);
    const std::string_view head=rest.substr(0,at);
    rest=at==std::string_view::npos ? std::string_view{} : rest.substr(at+1);
    return head;
}
}  // namespace detail

// One pack's entry. False when it does not fit `size`.
inline bool FormatEntry(const packs::Pack& p,char* out,std::size_t size) noexcept {
    if(!out || !size)return false;
    out[0]=0;
    std::size_t n=0;
    char head[64]{};
    const int h=std::snprintf(head,sizeof(head),"%d/%s/%s/%d/",p.id,p.tag,p.digest,p.rows);
    if(h<=0 || static_cast<std::size_t>(h)>=sizeof(head) || !detail::Append(out,size,n,head))return false;
    bool first=true;
    for(int r=0;r<p.rows;) {
        if(!p.Missing(r)){++r;continue;}
        int end=r;
        while(end+1<p.rows && p.Missing(end+1))++end;
        char run[24]{};
        if(end==r)std::snprintf(run,sizeof(run),"%s%d",first ? "" : ".",r);
        else std::snprintf(run,sizeof(run),"%s%d-%d",first ? "" : ".",r,end);
        if(!detail::Append(out,size,n,run)){out[0]=0;return false;}
        first=false;
        r=end+1;
    }
    return true;
}

// The field for this machine's installed packs (`find(id)`: the pack of content id `id`, nullptr none; id order).
// `left`: the installed packs that did not fit.
template<class FindPack>
inline void FormatInstalled(FindPack&& find,char* out,std::size_t size,int* left) noexcept {
    if(left)*left=0;
    if(!out || !size)return;
    out[0]=0;
    std::size_t n=0;
    for(int i=0;i<packs::kCount;++i) {
        const packs::Pack* p=find(packs::kBase+i);
        if(!p)continue;
        char entry[kTextSize]{};
        const bool fits=FormatEntry(*p,entry,sizeof(entry)) && n+(n ? 1 : 0)+std::strlen(entry)<size;
        if(!fits){if(left)++*left;continue;}
        if(n)detail::Append(out,size,n,",");
        detail::Append(out,size,n,entry);
    }
}

// One entry read back (strict: anything else is no entry).
inline bool ParseEntry(std::string_view e,packs::Pack& out) noexcept {
    std::string_view rest=e;
    const std::string_view id=detail::Cut(rest,'/'),tag=detail::Cut(rest,'/'),digest=detail::Cut(rest,'/'),rows=detail::Cut(rest,'/');
    const std::string_view missing=rest;
    int slashes=0;
    for(const char c:e)slashes+=c=='/';
    if(slashes!=4)return false;
    int idValue=0,rowCount=0;
    if(!detail::Number(id,idValue) || !detail::Number(rows,rowCount) || rowCount<1 || rowCount>packs::kMaxRows)return false;
    char tagText[sizeof(packs::Pack{}.tag)]{},digestText[sizeof(packs::Pack{}.digest)]{};
    if(tag.size()>=sizeof(tagText) || digest.size()>=sizeof(digestText))return false;
    std::memcpy(tagText,tag.data(),tag.size());
    std::memcpy(digestText,digest.data(),digest.size());
    char zeros[packs::kMaxRows/4+1]{};
    std::memset(zeros,'0',static_cast<std::size_t>((rowCount+3)/4));
    packs::Pack p{};
    if(!packs::Make(idValue,tagText,digestText,rowCount,zeros,p))return false;
    std::string_view runs=missing;
    if(!runs.empty() && runs.back()=='.')return false;
    int next=0;   // the lowest row the next run may start at (runs ascending, maximal: never adjacent)
    while(!runs.empty()) {
        const std::string_view run=detail::Cut(runs,'.');
        const std::size_t dash=run.find('-');
        int from=0,to=0;
        if(dash==std::string_view::npos) {
            if(!detail::Number(run,from))return false;
            to=from;
        } else if(!detail::Number(run.substr(0,dash),from) || !detail::Number(run.substr(dash+1),to) || to<=from) {
            return false;   // "a-a" is written "a"
        }
        if(from<next || to>=rowCount)return false;
        for(int r=from;r<=to;++r)p.missing[r/8]|=static_cast<std::uint8_t>(1u<<(r%8));
        next=to+2;
    }
    out=p;
    return true;
}

// Every entry of a field in turn (`each(const packs::Pack&)`); false when the field does not read (nothing more
// called), or when ids are not ascending.
template<class Each>
inline bool EachEntry(std::string_view text,Each&& each) noexcept {
    if(text.size()>=kTextSize || (!text.empty() && text.back()==','))return false;
    int last=0;
    while(!text.empty()) {
        const std::string_view e=detail::Cut(text,',');
        packs::Pack p{};
        if(!ParseEntry(e,p) || p.id<=last)return false;
        last=p.id;
        each(static_cast<const packs::Pack&>(p));
    }
    return true;
}
inline bool Valid(std::string_view text) noexcept { return EachEntry(text,[](const packs::Pack&) noexcept {}); }
// The pack `id` of a field; false when the field holds none (or does not read).
inline bool Find(std::string_view text,std::int64_t id,packs::Pack& out) noexcept {
    bool found=false;
    const bool ok=EachEntry(text,[&](const packs::Pack& p) noexcept { if(p.id==id && !found){out=p;found=true;} });
    return ok && found;
}

// A guest's admission to the pack `id` the host switched the room to: the host's word's field (`hostText`) against
// this machine's pack (nullptr: not installed). The host's field without that pack (it did not fit, or does not read):
// kNoIdentity. kOk for every content id not ours.
inline packs::Admission GuestAdmit(std::int64_t id,std::string_view hostText,const packs::Pack* local) noexcept {
    if(!packs::Reserved(id))return packs::Admission{};
    packs::Pack host{};
    char line[packs::kLineSize]{};
    if(!Find(hostText,id,host) || !packs::Format(host,line))return packs::Admit(id,nullptr,local);
    return packs::Admit(id,line,local);
}
// Whether a member whose word's field is `memberText` takes the host's pack `host` (the same admission as its join
// would be: the same definition, every row the host can choose).
inline bool Takes(const packs::Pack& host,std::string_view memberText) noexcept {
    packs::Pack member{};
    char line[packs::kLineSize]{};
    if(!Find(memberText,host.id,member) || !packs::Format(host,line))return false;
    return packs::Admit(host.id,line,&member).verdict==packs::Verdict::kOk;
}

}  // namespace crew::roompack
