#pragma once
// 整备 › 房间 的数据：成员每人一行（名字、兵种、准备 / 模型生成中 / 还在配；点的颜色绿已准备、琥珀忙、灰还在配、红坏了）、
// 开始条件（开房者开始闸门 room_sync_logic.h HoldOf 的原话，缺谁写谁）、开房者的规则（价格倍率、禁用的支援）。纯数据：成员由
// room_sync.h RoomMembers 给（运行时转成这里的 Member），文字由运行时给（hudtext），不碰游戏、不碰 Coop。画在
// room_workspace_logic.h。
#include "armory_logic.h"
#include <cstdint>
#include <cstring>
#include <cwchar>

namespace crew::armory::roomview {

inline constexpr int kRowsMost=64;    // every member of a full room
inline constexpr int kNeedsMost=8;    // the start panel's lines
inline constexpr std::size_t kRulesCap=512;   // full unwrapped disabled-units list (never truncated at 64 chars)

enum class Files : std::uint8_t { checking, ready, generating, failed, old };   // room_sync.h MemberFiles
inline constexpr std::size_t kIdMost=65;   // the member's EOS ProductUserId text (coop_member_attribute_api.h memberId)
struct Member {
    char id[kIdMost]{};               // who it is, whatever its place in the list or its name; empty: not known
    std::uint32_t ordinal=0;
    bool host=false,self=false,armed=false;
    int cls=-1;                       // -1: not said
    Files files=Files::checking;
    int missing=0;                    // generating: the files still missing
    wchar_t displayName[64]{};        // real native player name from HUiRoom +0x900 (empty: fallback 成员 N)
};
enum class Dot : std::uint8_t { idle, busy, ready, warn };
struct Row {
    char id[kIdMost]{};
    wchar_t name[kTextMost]{};
    wchar_t detail[kTextMost]{};
    Dot dot=Dot::idle;
    bool self=false;
};

// The words (hudtext, given by the runtime). `member` / `generating` / `membersHead` take one %d, `rulesOff` one %ls.
struct Words {
    const wchar_t* membersHead=L"%d";
    const wchar_t* member=L"%d";
    const wchar_t* you=L"";
    const wchar_t* hostMark=L"";
    const wchar_t* armed=L"";
    const wchar_t* notArmed=L"";
    const wchar_t* hostPicks=L"";
    const wchar_t* checking=L"";
    const wchar_t* generating=L"%d";
    const wchar_t* failed=L"";
    const wchar_t* old=L"";
    const wchar_t* startHead=L"";
    const wchar_t* startGo=L"";
    const wchar_t* rulesHead=L"";
    const wchar_t* rulesPrice=L"";
    const wchar_t* rulesOff=L"%ls";
    const wchar_t* rulesNone=L"";
    const wchar_t* rulesWaiting=L"";
};

struct Panel {
    int members=0,shown=0;
    wchar_t membersHead[kTextMost]{};
    Row row[kRowsMost];
    const wchar_t* startHead=L"";
    bool go=false;
    int needs=0;
    wchar_t need[kNeedsMost][kTextMost]{};
    bool needWarn[kNeedsMost]{};
    const wchar_t* rulesHead=L"";
    bool rulesKnown=false;
    float ptScale=1.f;
    const wchar_t* priceLabel=L"";
    wchar_t price[16]{};                 // 「×1.5」
    wchar_t rules[kRulesCap]{};          // the units it disabled
};

inline constexpr std::uint32_t kDotReady=0xFF6CC070u, kDotBusy=0xFFF0C010u;
inline std::uint32_t DotColour(Dot d) noexcept {
    switch(d){
    case Dot::ready: return kDotReady;
    case Dot::busy: return kDotBusy;
    case Dot::warn: return kStatusWarn;
    case Dot::idle: break;
    }
    return skin::kTextDim;
}

namespace detail {
inline void Append(wchar_t* out,const wchar_t* s) noexcept {
    std::size_t n=std::wcslen(out);
    for(;s && *s && n+1<kTextMost;++s)out[n++]=*s;
    out[n]=0;
}
}  // namespace detail

// One member's row: 「★ 成员 2（你）」, 「<class> · <state>」. The files come first (a member generating is busy whatever its
// 准备), then the host picks the mission (its start is its 准备), then a guest's 准备.
inline Row RowOf(const Member& m,const wchar_t* const* classNames,int classCount,const Words& w) noexcept {
    Row r;
    r.self=m.self;
    std::memcpy(r.id,m.id,sizeof(r.id));
    wchar_t name[kTextMost]{};
    if(m.displayName[0])CopyText(name,kTextMost,m.displayName);
    else _snwprintf_s(name,_TRUNCATE,w.member,static_cast<int>(m.ordinal)+1);
    if(m.host){detail::Append(r.name,w.hostMark);}
    detail::Append(r.name,name);
    if(m.self)detail::Append(r.name,w.you);
    const wchar_t* cls=m.cls>=0 && m.cls<classCount && classNames && classNames[m.cls] ? classNames[m.cls] : L"";
    wchar_t state[kTextMost]{};
    switch(m.files){
    case Files::checking: CopyText(state,kTextMost,w.checking);r.dot=Dot::busy;break;
    case Files::generating: _snwprintf_s(state,_TRUNCATE,w.generating,m.missing);r.dot=Dot::busy;break;
    case Files::failed: CopyText(state,kTextMost,w.failed);r.dot=Dot::warn;break;
    case Files::old: CopyText(state,kTextMost,w.old);r.dot=Dot::warn;break;
    case Files::ready:
        if(m.host){CopyText(state,kTextMost,w.hostPicks);r.dot=Dot::ready;}
        else if(m.armed){CopyText(state,kTextMost,w.armed);r.dot=Dot::ready;}
        else{CopyText(state,kTextMost,w.notArmed);r.dot=Dot::idle;}
        break;
    }
    if(*cls){detail::Append(r.detail,cls);if(*state)detail::Append(r.detail,L" · ");}
    detail::Append(r.detail,state);
    return r;
}

// The member column and the start panel: `lines` are the start gate's own lines (room_sync.h RoomSyncLines: who is not
// armed, whose files are on their way or failed), `go` the gate's answer for the host's start.
inline void Compose(const Member* m,int n,const wchar_t* const* classNames,int classCount,const wchar_t* const* lines,
                    const bool* warn,int nl,bool go,const Words& w,Panel* out) noexcept {
    out->members=n<0 ? 0 : n;
    _snwprintf_s(out->membersHead,_TRUNCATE,w.membersHead,out->members);
    out->shown=0;
    for(int i=0;i<n && out->shown<kRowsMost;++i)out->row[out->shown++]=RowOf(m[i],classNames,classCount,w);
    out->startHead=w.startHead;
    out->go=go;
    out->needs=0;
    if(go){CopyText(out->need[0],kTextMost,w.startGo);out->needWarn[0]=false;out->needs=1;}
    for(int i=0;i<nl && out->needs<kNeedsMost;++i){
        if(!lines[i] || !*lines[i])continue;
        CopyText(out->need[out->needs],kTextMost,lines[i]);
        out->needWarn[out->needs]=warn && warn[i];
        ++out->needs;
    }
}

// The host's rules: the price scale and the units it disabled (`disabled`: their names joined, empty: none); a guest
// before the host's word arrived waits.
inline void ComposeRules(bool known,float ptScale,const wchar_t* disabled,const Words& w,Panel* out) noexcept {
    out->rulesHead=w.rulesHead;
    out->priceLabel=w.rulesPrice;
    out->rulesKnown=known;
    out->ptScale=ptScale;
    if(!known){CopyText(out->rules,kRulesCap,w.rulesWaiting);return;}
    _snwprintf_s(out->price,_TRUNCATE,L"\x00D7%.2f",static_cast<double>(ptScale));
    for(std::size_t n=std::wcslen(out->price);n && (out->price[n-1]==L'0' || out->price[n-1]==L'.');--n){   // 1.50: 1.5, 2.00: 2
        const bool point=out->price[n-1]==L'.';
        out->price[n-1]=0;
        if(point)break;
    }
    _snwprintf_s(out->rules,_TRUNCATE,w.rulesOff,disabled && *disabled ? disabled : w.rulesNone);
}

}  // namespace crew::armory::roomview
