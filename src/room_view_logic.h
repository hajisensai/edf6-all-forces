#pragma once
// 整备的房间版（设计稿 Room.dc.html，docs/plan-2026-11-28-armory-redesign.md 阶段 5）：右边成员列（每人一行：名字、兵种、
// 准备 / 模型生成中 / 还在配，点的颜色同稿：绿已准备、琥珀忙、灰还在配、红坏了；本机一行描橙边），下面「开始条件」面板
// （开房者开始闸门 room_sync_logic.h HoldOf 的原话，缺谁写谁），中间卡片下面「开房者规则」只读面板（价格倍率、禁用的支援）。
// 纯数据与画法：成员由 room_sync.h RoomMembers 给（运行时转成这里的 Member），文字由运行时给（hudtext），这里不碰
// 游戏、不碰 Coop。准备键本身在 armory_nav.h（HubEffects::arm，客人的 ≡ / Space / 顶栏按钮）。
#include "armory_logic.h"
#include <cstdint>
#include <cwchar>

namespace crew::armory::roomview {

inline constexpr int kRowsMost=64;    // full Coop room member list (scrollable in Room workspace; compact hub shows 4)
inline constexpr int kCompactRows=4;
inline constexpr int kNeedsMost=8;    // the start panel's lines
inline constexpr std::size_t kRulesCap=512;   // full unwrapped disabled-units list (never truncated at 64 chars)

enum class Files : std::uint8_t { checking, ready, generating, failed, old };   // room_sync.h MemberFiles
struct Member {
    std::uint32_t ordinal=0;
    bool host=false,self=false,armed=false;
    int cls=-1;                       // -1: not said
    Files files=Files::checking;
    int missing=0;                    // generating: the files still missing
    wchar_t displayName[64]{};        // real native player name from HUiRoom +0x900 (empty: fallback 成员 N)
};
enum class Dot : std::uint8_t { idle, busy, ready, warn };
struct Row {
    wchar_t name[kTextMost]{};
    wchar_t detail[kTextMost]{};
    Dot dot=Dot::idle;
    bool self=false;
};

// The words (hudtext, given by the runtime). `member` / `generating` / `membersHead` take one %d, `rulesLine` two %ls.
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
    const wchar_t* startRule=L"";
    const wchar_t* startGo=L"";
    const wchar_t* rulesHead=L"";
    const wchar_t* rulesLine=L"%ls %ls";
    const wchar_t* rulesNone=L"";
    const wchar_t* rulesWaiting=L"";
    const wchar_t* rulesNote=L"";
    const wchar_t* rulesHost=L"";
};

struct Panel {
    int members=0,shown=0;
    wchar_t membersHead[kTextMost]{};
    Row row[kRowsMost];
    const wchar_t* startHead=L"";
    const wchar_t* startRule=L"";
    bool go=false;
    int needs=0;
    wchar_t need[kNeedsMost][kTextMost]{};
    bool needWarn[kNeedsMost]{};
    const wchar_t* rulesHead=L"";
    wchar_t rules[kRulesCap]{};
    const wchar_t* rulesNote=L"";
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
    out->startRule=w.startRule;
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

// The host's rules, read-only: the price scale and the units it disabled (`disabled`: their names joined, empty: none);
// a guest before the host's word arrived waits; the host is told where it changes them.
inline void ComposeRules(bool known,bool host,float ptScale,const wchar_t* disabled,const Words& w,Panel* out) noexcept {
    out->rulesHead=w.rulesHead;
    out->rulesNote=host ? w.rulesHost : w.rulesNote;
    if(!known){CopyText(out->rules,kRulesCap,w.rulesWaiting);return;}
    wchar_t scale[16]{};
    const int tenths=static_cast<int>(ptScale*10.0f+(ptScale>=0 ? 0.5f : -0.5f));
    if(tenths%10==0)_snwprintf_s(scale,_TRUNCATE,L"%d",tenths/10);
    else _snwprintf_s(scale,_TRUNCATE,L"%d.%d",tenths/10,(tenths<0 ? -tenths : tenths)%10);
    _snwprintf_s(out->rules,_TRUNCATE,w.rulesLine,scale,disabled && *disabled ? disabled : w.rulesNone);
}

// ---- the picture (design units 1920 x 1080) ---------------------------------------------------------------------------
namespace geo {
inline constexpr skin::Rect kMembers{1452,128,1872,500};
inline constexpr float kRowY0=166,kRowH=72,kRowPitch=82;
inline constexpr skin::Rect kStart{1452,520,1872,940};
inline constexpr skin::Rect kRules{792,764,1420,940};
constexpr skin::Rect RowRect(int i) noexcept {
    return skin::Rect{kMembers.x0,kRowY0+kRowPitch*static_cast<float>(i),kMembers.x1,
                      kRowY0+kRowPitch*static_cast<float>(i)+kRowH};
}
}  // namespace geo

inline void Draw(Layer& b,const Panel& p) noexcept {
    // members (compact hub column shows up to kCompactRows; full Room workspace shows scrollable 64)
    b.Say(p.membersHead,geo::kMembers.x0,geo::kMembers.y0,26,skin::kText,Align::left,true,geo::kMembers.W());
    const int compact=p.shown<kCompactRows ? p.shown : kCompactRows;
    for(int i=0;i<compact;++i){
        const Row& r=p.row[i];
        const skin::Rect c=geo::RowRect(i);
        skin::Cell(&b.quads,c);
        if(r.self){
            constexpr float e=2;
            b.quads.Box(skin::Rect{c.x0,c.y0,c.x1,c.y0+e},skin::kCursor);
            b.quads.Box(skin::Rect{c.x0,c.y1-e,c.x1,c.y1},skin::kCursor);
            b.quads.Box(skin::Rect{c.x0,c.y0,c.x0+e,c.y1},skin::kCursor);
            b.quads.Box(skin::Rect{c.x1-e,c.y0,c.x1,c.y1},skin::kCursor);
        }
        b.quads.Box(skin::Rect{c.x0+16,c.y0+29,c.x0+30,c.y0+43},DotColour(r.dot));
        b.Say(r.name,c.x0+44,c.y0+8,24,skin::kText,Align::left,true,c.W()-60);
        b.Say(r.detail,c.x0+44,c.y0+40,20,r.dot==Dot::warn ? kStatusWarn : skin::kTextDim,Align::left,false,c.W()-60);
    }
    // the start conditions
    skin::Panel(&b.quads,geo::kStart);
    b.Say(p.startHead,geo::kStart.x0+18,geo::kStart.y0+14,24,skin::kText,Align::left,true,geo::kStart.W()-36);
    b.Say(p.startRule,geo::kStart.x0+18,geo::kStart.y0+50,20,skin::kTextDim,Align::left,false,geo::kStart.W()-36);
    for(int i=0;i<p.needs;++i){
        const std::uint32_t c=p.go && i==0 ? kDotReady : p.needWarn[i] ? kStatusWarn : skin::kText;
        b.Say(p.need[i],geo::kStart.x0+18,geo::kStart.y0+92+46*static_cast<float>(i),20,c,Align::left,p.go && i==0,
              geo::kStart.W()-36);
    }
    // the host's rules (wrapped cleanly so long disabled lists never clip)
    skin::Panel(&b.quads,geo::kRules);
    b.Say(p.rulesHead,geo::kRules.x0+18,geo::kRules.y0+12,24,skin::kText,Align::left,true,geo::kRules.W()-36);
    b.SayWrapped(p.rules,geo::kRules.x0+18,geo::kRules.y0+48,20,skin::kText,geo::kRules.W()-36,24,3,false);
    b.Say(p.rulesNote,geo::kRules.x0+18,geo::kRules.y1-34,18,skin::kTextDim,Align::left,false,geo::kRules.W()-36);
}

}  // namespace crew::armory::roomview
