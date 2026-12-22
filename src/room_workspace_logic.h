#pragma once
// 整备 › 房间, pure: no game memory, no Windows, no D3D (docs/design-2026-12-22-armory-ui.md).
//   left   the room, its invite code, the members (the host may put one out), leaving;
//   middle the mission, the versus settings, the host's rules;
//   right  what the start waits for, a preset passed between members, the room's chat.
// Not in a room: the one button that joins by a code.
// Every control is a Spot (Spots()): the pointer, the keys and the picture read the same list.
#include "armory_nav.h"
#include "room_pvp_dialog.h"
#include "room_view_logic.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>

namespace crew::armory::roomws {

namespace nav=crew::armory::nav;
namespace rv=crew::armory::roomview;
namespace pm=crew::pvp_match;

inline constexpr int kChatRows=20;
inline constexpr int kMembersShown=10;

struct ChatMsg {
    wchar_t sender[64]{};
    wchar_t text[kTextMost]{};
};

// Runtime snapshot fed into RoomWorkspaceView each UI frame.
struct Data {
    bool online=false;
    bool host=true;
    int protocol=42;
    wchar_t roomName[128]{};
    wchar_t packName[64]{};
    wchar_t missionTitle[kTextMost]{};
    wchar_t missionDifficulty[64]{};
    bool armorLimit=false;
    bool weaponLimit=false;
    bool hasPassword=false;
    const rv::Panel* panel=nullptr;      // members (up to 64), start conditions, host rules
    roompvp::View pvp{};
    bool hasRoomOffer=false;
    wchar_t roomOfferName[kTextMost]{};
    int chatCount=0;
    ChatMsg chat[kChatRows]{};
    bool chatReady=false;
    bool kickReady=false;
};

// Actions emitted by RoomWorkspaceView for armory.cpp / room_ui.cpp to execute natively.
enum class ActionKind : std::uint8_t {
    none, copyInvite, pasteInvite, gotoMap, openSettings, openPack, leaveRoom,
    kickMember, sendChat, pvpChange, acceptPreset, sharePreset
};
struct Action {
    ActionKind kind=ActionKind::none;
    int memberIndex=-1;
    wchar_t chatText[kTextMost]{};
    roompvp::Action pvp{};
};

// What can be pressed on the page.
enum class Do : std::uint8_t {
    copy, paste, kick, leave, map, settings, pack, versus, preset, faction, role, unit, relation, accept, share, chat, send, join
};
struct Spot { Do what=Do::copy; int arg=0; skin::Rect r{}; };   // arg: a member, a preset, a faction, a role, row * 7 + column

namespace geo {
// Left: ui::kList.
inline constexpr float kLx=ui::kList.x0,kHalf=274.f;
inline constexpr skin::Rect kCopy{kLx,216,kLx+kHalf,260};
inline constexpr skin::Rect kPaste{ui::kList.x1-kHalf,216,ui::kList.x1,260};
inline constexpr float kMembersY=284.f,kMemberY0=kMembersY+ui::kHeadH,kMemberH=58.f;
constexpr skin::Rect Member(int v) noexcept { return ui::RowAt(skin::Rect{kLx,0,ui::kList.x1-10.f,0},kMemberY0,v,kMemberH); }
constexpr skin::Rect Kick(int v) noexcept { const skin::Rect r=Member(v);return skin::Rect{r.x1-108.f,r.y0+10.f,r.x1-8.f,r.y1-10.f}; }
inline constexpr skin::Rect kLeave{kLx,ui::kY1-44.f,kLx+kHalf,ui::kY1};
// Middle: ui::kStage.
inline constexpr float kMx=ui::kStage.x0,kMx1=ui::kStage.x1;
constexpr skin::Rect Third(int i,float y,float h) noexcept {
    const float w=232.f,x=kMx+(w+12.f)*static_cast<float>(i);
    return skin::Rect{x,y,x+w,y+h};
}
inline constexpr skin::Rect kMap=Third(0,248,44),kSettings=Third(1,248,44),kPack=Third(2,248,44);
inline constexpr float kPvpY=320.f;
inline constexpr skin::Rect kVersus{kMx1-140.f,kPvpY-4.f,kMx1,kPvpY+32.f};
constexpr skin::Rect Across(int i,int n,float y,float h) noexcept {
    const float gap=8.f,w=(kMx1-kMx-gap*static_cast<float>(n-1))/static_cast<float>(n),x=kMx+(w+gap)*static_cast<float>(i);
    return skin::Rect{x,y,x+w,y+h};
}
constexpr skin::Rect Preset(int i) noexcept { return Across(i,pm::kPresetCount,372,38); }
constexpr skin::Rect Faction(int i) noexcept { return Across(i,pm::kFactionCount,450,38); }
constexpr skin::Rect Role(int i) noexcept { return Across(i,pm::kRoleCount,528,38); }
inline constexpr skin::Rect kUnit{Role(pm::kRoleCount-1).x0,494,kMx1,524};
inline constexpr float kRelationY=584.f;
constexpr skin::Rect Relation(int r,int c) noexcept {
    const float w=84.f,h=24.f,x=kMx+110.f+(w+3.f)*static_cast<float>(c),y=kRelationY+48.f+(h+3.f)*static_cast<float>(r);
    return skin::Rect{x,y,x+w,y+h};
}
constexpr float RulesY(bool versus) noexcept { return versus ? 836.f : 392.f; }
// Right: ui::kDetail.
inline constexpr float kRx=ui::kDetail.x0,kRx1=ui::kDetail.x1,kRw=kRx1-kRx;
inline constexpr float kShareY=400.f;
inline constexpr skin::Rect kShare{kRx,kShareY+52.f,kRx+242.f,kShareY+96.f},kAccept{kRx1-242.f,kShareY+52.f,kRx1,kShareY+96.f};
inline constexpr float kChatY=548.f,kChatTop=kChatY+48.f,kChatEnd=ui::kY1-56.f;
inline constexpr skin::Rect kChatInput{kRx,ui::kY1-44.f,kRx1-108.f,ui::kY1},kSend{kRx1-96.f,ui::kY1-44.f,kRx1,ui::kY1};
// Not in a room.
inline constexpr skin::Rect kJoin{720,520,1200,576};
}  // namespace geo

class RoomWorkspaceView final : public nav::DrawerView {
public:
    static constexpr int kSpotsMost=128;
    void SetData(const Data* d) noexcept { data_=d; }
    bool TakeAction(Action* out) noexcept {
        if(pending_.kind==ActionKind::none)return false;
        if(out)*out=pending_;
        pending_=Action{};
        return true;
    }
    void Open(int,int) noexcept override {
        memTop_=chatBack_=0;typing_=false;chatBuf_[0]=0;pending_=Action{};kickAsk_=-1;
        cursor_=Spot{};keys_=false;at_=ui::Pointer{};
    }
    bool Typing() const noexcept override { return typing_; }
    bool Takes(int key) const noexcept override { return typing_ && key!=kToggle; }
    const Spot& Cursor() const noexcept { return cursor_; }

    // Everything that can be pressed now, in reading order.
    int Spots(Spot* out) const noexcept {
        int n=0;
        const auto add=[&](Do w,const skin::Rect& r,int arg=0) noexcept { if(n<kSpotsMost)out[n++]=Spot{w,arg,r}; };
        if(!data_ || !data_->online){add(Do::join,geo::kJoin);return n;}
        const Data& d=*data_;
        add(Do::copy,geo::kCopy);add(Do::paste,geo::kPaste);
        for(int v=0;d.host && d.kickReady && v<kMembersShown && memTop_+v<Members();++v)
            if(!d.panel->row[memTop_+v].self)add(Do::kick,geo::Kick(v),memTop_+v);
        add(Do::leave,geo::kLeave);
        add(Do::map,geo::kMap);
        if(d.host){add(Do::settings,geo::kSettings);add(Do::pack,geo::kPack);add(Do::versus,geo::kVersus);}
        if(d.pvp.settings.enabled){
            if(d.host)for(int i=0;i<pm::kPresetCount;++i)add(Do::preset,geo::Preset(i),i);
            for(int i=0;i<pm::kFactionCount;++i)add(Do::faction,geo::Faction(i),i);
            for(int i=0;i<pm::kRoleCount;++i)if(pm::RoleAllowed(d.pvp.mine.faction,i))add(Do::role,geo::Role(i),i);
            if(PlaysUnit())add(Do::unit,geo::kUnit);
            for(int c=0;d.host && Custom() && c<pm::kFactionCount*pm::kFactionCount;++c)
                if(c/pm::kFactionCount!=c%pm::kFactionCount)add(Do::relation,geo::Relation(c/pm::kFactionCount,c%pm::kFactionCount),c);
        }
        add(Do::share,geo::kShare);
        if(d.hasRoomOffer)add(Do::accept,geo::kAccept);
        if(d.chatReady){add(Do::chat,geo::kChatInput);add(Do::send,geo::kSend);}
        return n;
    }

    bool Frame(const nav::DrawerKeys& k) noexcept override {
        if(!data_)return false;
        const Input& in=*k.in;
        const bool* press=k.press;
        at_.See(in);
        // someone left or joined since the first press: the row is another member's now
        if(kickAsk_>=0 && (kickAsk_>=Members() || std::wcscmp(data_->panel->row[kickAsk_].name,kickName_)))kickAsk_=-1;
        if(typing_)return TypingFrame(in,press);
        Spot all[kSpotsMost];
        const int n=Spots(all);
        const int most=Members()>kMembersShown ? Members()-kMembersShown : 0;
        if(in.wheel && in.pointer && ui::kList.Contains(in.x,in.y))memTop_-=in.wheel;
        memTop_+=(press[kSubNext] ? kMembersShown : 0)-(press[kSubPrev] ? kMembersShown : 0);
        memTop_=detail::Clamp(memTop_,0,most);
        if(in.wheel && in.pointer && ui::kDetail.Contains(in.x,in.y) && in.y>=geo::kChatY)chatBack_+=in.wheel;
        chatBack_=detail::Clamp(chatBack_,0,data_->chatCount>1 ? data_->chatCount-1 : 0);
        const int dy=(press[kDown] || press[kKeyS] ? 1 : 0)-(press[kUp] || press[kKeyW] ? 1 : 0);
        const int dx=(press[kRight] ? 1 : 0)-(press[kLeft] ? 1 : 0);
        if(dx || dy){Move(all,n,dx,dy);kickAsk_=-1;}
        else if(at_.moved)
            for(int i=0;i<n;++i)if(all[i].r.Contains(in.x,in.y)){cursor_=all[i];keys_=false;}
        if(press[kConfirm]){
            if(!data_->online){Use(all[0]);return true;}
            const int i=Find(all,n,cursor_);
            if(i>=0 && keys_){Use(all[i]);return true;}
            keys_=true;
            if(i<0)cursor_=all[0];
        }
        if(press[kMouseLeft] && in.pointer){
            for(int i=0;i<n;++i)if(all[i].r.Contains(in.x,in.y)){cursor_=all[i];keys_=false;Use(all[i]);return true;}
            kickAsk_=-1;
        }
        return false;
    }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const bool online=data_ && data_->online;
        const uichrome::Key keys[4]={
            Caps(typing_ ? EDF_TR(L"发送") : online ? EDF_TR(L"选择") : EDF_TR(L"粘贴房间码加入"),L"A",nullptr,L"Enter",nullptr),
            Caps(typing_ ? EDF_TR(L"取消") : nullptr,L"B",nullptr,L"Esc",nullptr),
            Caps(online && Members()>kMembersShown ? EDF_TR(L"翻成员") : nullptr,L"LT",L"RT",L"Z",L"C"),
            Caps(online && !typing_ ? EDF_TR(L"复制 / 粘贴房间码") : nullptr,nullptr,nullptr,L"Ctrl+Shift+C",L"V")};
        int n=0;
        for(const uichrome::Key& k:keys)if(n<most && k.label)out[n++]=k;
        return n;
    }

    void Build(Layer* base) const noexcept override {
        Layer& b=*base;
        if(!data_ || !data_->online){
            ui::Say(b,EDF_TR(L"加入联机房间"),skin::kWidth*0.5f,430,ui::kTitle,skin::kText,Align::centre,900);
            ui::Say(b,EDF_TR(L"支持房间邀请码、直连码和 Steam 邀请链接"),skin::kWidth*0.5f,474,ui::kLabel,skin::kTextDim,Align::centre,900);
            ui::Button(b,geo::kJoin,EDF_TR(L"粘贴房间码"),ui::Kind::primary,true,at_.Over(geo::kJoin));
            return;
        }
        DrawRoom(b);
        DrawMission(b);
        DrawVersus(b);
        DrawRules(b);
        DrawStart(b);
        DrawShare(b);
        DrawChat(b);
    }

private:
    const Data* data_=nullptr;
    int memTop_=0,chatBack_=0;   // chatBack_: how many of the newest lines are scrolled away
    int kickAsk_=-1;             // the member asked about once: a second press puts him out
    wchar_t kickName_[kTextMost]{};   // his row's name then
    bool typing_=false,keys_=false;   // keys_: the cursor was moved by the keys (drawn)
    Spot cursor_{};
    ui::Pointer at_;
    wchar_t chatBuf_[kTextMost]{};
    Action pending_{};

    int Members() const noexcept { return data_ && data_->panel ? data_->panel->shown : 0; }
    bool Custom() const noexcept { return data_->pvp.settings.relations.preset==static_cast<std::uint8_t>(pm::Preset::custom); }
    bool PlaysUnit() const noexcept { return data_->pvp.mine.role==static_cast<std::uint8_t>(pm::Role::unit); }
    static int Find(const Spot* s,int n,const Spot& want) noexcept {
        for(int i=0;i<n;++i)if(s[i].what==want.what && s[i].arg==want.arg)return i;
        return -1;
    }
    bool At(Do what,int arg=0) const noexcept { return keys_ && cursor_.what==what && cursor_.arg==arg; }
    // The nearest control that way, one straight ahead before one aside.
    void Move(const Spot* s,int n,int dx,int dy) noexcept {
        const int from=Find(s,n,cursor_);
        if(from<0 || !keys_){
            keys_=true;
            if(from<0 && n>0)cursor_=s[0];
            return;
        }
        const skin::Rect& a=s[from].r;
        int best=-1;
        float least=0;
        for(int i=0;i<n;++i){
            const skin::Rect& r=s[i].r;
            const float ahead=dx ? static_cast<float>(dx)*(ui::MidX(r)-ui::MidX(a)) : static_cast<float>(dy)*(ui::MidY(r)-ui::MidY(a));
            if(i==from || ahead<4.f)continue;
            const float lo=dx ? (r.y0>a.y0 ? r.y0 : a.y0)-(r.y1<a.y1 ? r.y1 : a.y1) : (r.x0>a.x0 ? r.x0 : a.x0)-(r.x1<a.x1 ? r.x1 : a.x1);
            const float aside=lo>0 ? lo+40.f : 0.f,off=dx ? std::fabs(ui::MidY(r)-ui::MidY(a)) : std::fabs(ui::MidX(r)-ui::MidX(a));
            const float cost=ahead+aside*3.f+off*0.1f;
            if(best<0 || cost<least){best=i;least=cost;}
        }
        if(best>=0)cursor_=s[best];
        // the members run on past the rows shown
        else if(cursor_.what==Do::kick && dy)memTop_=detail::Clamp(memTop_+dy,0,Members()>kMembersShown ? Members()-kMembersShown : 0);
    }
    void Send() noexcept {
        if(chatBuf_[0]){
            pending_.kind=ActionKind::sendChat;
            CopyText(pending_.chatText,kTextMost,chatBuf_);
            chatBuf_[0]=0;
        }
        typing_=false;
    }
    bool TypingFrame(const Input& in,const bool* press) noexcept {
        for(int i=0;i<in.ntyped && i<8;++i){
            const wchar_t ch=in.typed[i];
            if(ch>=0x20 && ch!=0x7F)armory::detail::AppendChar(chatBuf_,ch);
        }
        if(press[kBackspace])armory::detail::PopChar(chatBuf_);
        if(press[kConfirm])Send();
        else if(press[kCancel])typing_=false;
        else if(press[kMouseLeft] && in.pointer){
            if(geo::kSend.Contains(in.x,in.y))Send();
            else if(!geo::kChatInput.Contains(in.x,in.y))typing_=false;
        }
        return true;
    }
    void Versus(roompvp::Change c) noexcept { pending_.kind=ActionKind::pvpChange;pending_.pvp=roompvp::Action{};pending_.pvp.change=c; }
    void Use(const Spot& s) noexcept {
        const Data& d=*data_;
        const int asked=kickAsk_;
        kickAsk_=-1;
        switch(s.what){
        case Do::copy:pending_.kind=ActionKind::copyInvite;break;
        case Do::join:
        case Do::paste:pending_.kind=ActionKind::pasteInvite;break;
        case Do::kick:
            if(asked!=s.arg){kickAsk_=s.arg;CopyText(kickName_,kTextMost,d.panel->row[s.arg].name);break;}
            pending_.kind=ActionKind::kickMember;pending_.memberIndex=s.arg;
            break;
        case Do::leave:pending_.kind=ActionKind::leaveRoom;break;
        case Do::map:pending_.kind=ActionKind::gotoMap;break;
        case Do::settings:pending_.kind=ActionKind::openSettings;break;
        case Do::pack:pending_.kind=ActionKind::openPack;break;
        case Do::accept:pending_.kind=ActionKind::acceptPreset;break;
        case Do::share:pending_.kind=ActionKind::sharePreset;break;
        case Do::chat:typing_=true;break;
        case Do::send:if(chatBuf_[0])Send();else typing_=true;break;
        case Do::versus:Versus(roompvp::Change::mode);pending_.pvp.enabled=!d.pvp.settings.enabled;break;
        case Do::preset:Versus(roompvp::Change::preset);pending_.pvp.preset=s.arg;break;
        case Do::faction:Versus(roompvp::Change::pick);pending_.pvp.pick=roompvp::WithFaction(d.pvp.mine,s.arg);break;
        case Do::role:Versus(roompvp::Change::pick);pending_.pvp.pick=roompvp::WithRole(d.pvp.mine,s.arg);break;
        case Do::unit:{
            const auto side=pm::kFactions[d.pvp.mine.faction].side;
            Versus(roompvp::Change::pick);
            pending_.pvp.pick=d.pvp.mine;
            for(int step=1;step<=debugspawn::kEntryCount;++step){
                const int to=(d.pvp.mine.unit+step)%debugspawn::kEntryCount;
                if(pvp_units::Playable(to,side)){pending_.pvp.pick.unit=static_cast<std::uint16_t>(to);break;}
            }
            break;
        }
        case Do::relation:{
            const int r=s.arg/pm::kFactionCount,c=s.arg%pm::kFactionCount;
            Versus(roompvp::Change::relation);
            pending_.pvp.fA=r;pending_.pvp.fB=c;
            pending_.pvp.rel=static_cast<int>(d.pvp.settings.relations.rel[r][c]==pm::kFriend ? pm::kEnemy : pm::kFriend);
            break;
        }
        }
    }

    void Press(Layer& b,Do what,const skin::Rect& r,const wchar_t* text,ui::Kind k=ui::Kind::ghost,bool usable=true,int arg=0) const noexcept {
        ui::Button(b,r,text,k,usable,usable && at_.Over(r),At(what,arg),ui::kLabel);
    }
    void DrawRoom(Layer& b) const noexcept {
        const Data& d=*data_;
        const float w=ui::kList.W();
        ui::Say(b,d.roomName[0] ? d.roomName : EDF_TR(L"联机作战房间"),geo::kLx,170,ui::kHead,skin::kText,Align::left,w);
        wchar_t meta[kTextMost]{};
        _snwprintf_s(meta,_TRUNCATE,EDF_TR(L"协议 AF v%d · %ls%ls"),d.protocol,d.packName[0] ? d.packName : L"EDF6",
                     d.hasPassword ? EDF_TR(L" · 有密码") : L"");
        ui::Say(b,meta,geo::kLx,200,ui::kSmall,skin::kTextDim,Align::left,w);
        Press(b,Do::copy,geo::kCopy,EDF_TR(L"复制邀请码"));
        Press(b,Do::paste,geo::kPaste,EDF_TR(L"加入其他房间"));
        const int n=Members();
        if(d.panel)ui::Section(b,geo::kLx,ui::kList.x1,geo::kMembersY,d.panel->membersHead);
        for(int v=0;v<kMembersShown && memTop_+v<n;++v){
            const int i=memTop_+v;
            const rv::Row& m=d.panel->row[i];
            const skin::Rect r=geo::Member(v);
            ui::RowLook look;
            look.picked=m.self;look.hover=at_.Over(r);
            ui::RowFill(b,r,look);
            ui::Mark(b,r.x0+20.f,ui::MidY(r),rv::DotColour(m.dot),7.f);
            const bool kick=d.host && d.kickReady && !m.self;
            const float x=r.x0+44.f,room=r.x1-x-(kick ? 124.f : 14.f);
            ui::Say(b,m.name,x,r.y0+20.f,ui::kBody,skin::kText,Align::left,room);
            ui::Say(b,m.detail,x,r.y0+43.f,ui::kSmall,m.dot==rv::Dot::warn ? ui::kBad : skin::kTextDim,Align::left,room);
            if(kick)Press(b,Do::kick,geo::Kick(v),kickAsk_==i ? EDF_TR(L"确认移出") : EDF_TR(L"移出"),kickAsk_==i ? ui::Kind::danger : ui::Kind::ghost,true,i);
        }
        ui::ScrollBar(b,skin::Rect{ui::kList.x1-4.f,geo::kMemberY0,ui::kList.x1,geo::kMemberY0+geo::kMemberH*kMembersShown},memTop_,kMembersShown,n);
        Press(b,Do::leave,geo::kLeave,EDF_TR(L"离开房间"),ui::Kind::danger);
    }
    void DrawMission(Layer& b) const noexcept {
        const Data& d=*data_;
        const float w=geo::kMx1-geo::kMx;
        ui::Say(b,EDF_TR(L"当前任务"),geo::kMx,162,ui::kLabel,skin::kTextDim);
        ui::Say(b,d.missionTitle[0] ? d.missionTitle : EDF_TR(L"（未选择任务）"),geo::kMx,192,ui::kHead,skin::kText,Align::left,w);
        wchar_t sub[kTextMost]{};
        _snwprintf_s(sub,_TRUNCATE,L"%ls%ls%ls",d.missionDifficulty,d.armorLimit ? EDF_TR(L" · 护甲限制") : L"",
                     d.weaponLimit ? EDF_TR(L" · 武器限制") : L"");
        ui::Say(b,sub,geo::kMx,222,ui::kLabel,skin::kTextDim,Align::left,w);
        Press(b,Do::map,geo::kMap,d.host ? EDF_TR(L"选择任务") : EDF_TR(L"在地图上查看"));
        if(!d.host)return;
        Press(b,Do::settings,geo::kSettings,EDF_TR(L"房间设置"));
        Press(b,Do::pack,geo::kPack,EDF_TR(L"切换任务包"));
    }
    void DrawVersus(Layer& b) const noexcept {
        const Data& d=*data_;
        const bool on=d.pvp.settings.enabled;
        ui::Section(b,geo::kMx,geo::kMx1,geo::kPvpY,EDF_TR(L"对战"),d.host ? nullptr : on ? EDF_TR(L"已开启") : EDF_TR(L"未开启"));
        if(d.host)ui::Chip(b,geo::kVersus,on ? EDF_TR(L"已开启") : EDF_TR(L"未开启"),on,at_.Over(geo::kVersus),At(Do::versus));
        if(!on)return;
        const auto chip=[&](Do what,int arg,const skin::Rect& r,const wchar_t* text,bool picked,bool can) noexcept {
            ui::Chip(b,r,text,picked,can && at_.Over(r),At(what,arg),ui::kLabel);
        };
        for(int i=0;i<pm::kPresetCount;++i)
            chip(Do::preset,i,geo::Preset(i),hudtext::Tr(roompvp::PresetText(i)),d.pvp.settings.relations.preset==static_cast<std::uint8_t>(i),d.host);
        ui::Say(b,EDF_TR(L"我的阵营"),geo::kMx,432,ui::kLabel,skin::kTextDim);
        for(int f=0;f<pm::kFactionCount;++f){
            const skin::Rect r=geo::Faction(f);
            chip(Do::faction,f,r,hudtext::Tr(roompvp::FactionText(f)),d.pvp.mine.faction==f,true);
            b.quads.Box(skin::Rect{r.x0,r.y0,r.x1,r.y0+3.f},pm::kFactions[f].color);
        }
        ui::Say(b,EDF_TR(L"我的身份"),geo::kMx,510,ui::kLabel,skin::kTextDim);
        for(int i=0;i<pm::kRoleCount;++i){
            const skin::Rect r=geo::Role(i);
            if(pm::RoleAllowed(d.pvp.mine.faction,i))chip(Do::role,i,r,hudtext::Tr(roompvp::RoleText(i)),d.pvp.mine.role==i,true);
            else ui::Button(b,r,hudtext::Tr(roompvp::RoleText(i)),ui::Kind::ghost,false,false,false,ui::kLabel);
        }
        if(PlaysUnit())Press(b,Do::unit,geo::kUnit,roompvp::UnitText(d.pvp.mine));
        if(!Custom()){
            ui::Section(b,geo::kMx,geo::kMx1,geo::kRelationY,EDF_TR(L"全员编排"));
            for(int i=0;i<d.pvp.count && i<6;++i){
                wchar_t line[kTextMost]{};
                roompvp::MemberLine(d.pvp.lines[i],line,kTextMost);
                ui::Say(b,line,geo::kMx,geo::kRelationY+60.f+30.f*static_cast<float>(i),ui::kLabel,skin::kText,Align::left,geo::kMx1-geo::kMx);
            }
            return;
        }
        ui::Say(b,EDF_TR(L"阵营关系"),geo::kMx,geo::kRelationY+10.f,ui::kLabel,skin::kTextDim);
        for(int r=0;r<pm::kFactionCount;++r){
            const skin::Rect head=geo::Relation(0,r),row=geo::Relation(r,0);
            ui::Say(b,hudtext::Tr(roompvp::FactionText(r)),ui::MidX(head),head.y0-12.f,14.f,skin::kTextDim,Align::centre,head.W()-4.f);
            ui::Say(b,hudtext::Tr(roompvp::FactionText(r)),geo::kMx,ui::MidY(row),ui::kSmall,skin::kTextDim,Align::left,104.f);
            for(int c=0;c<pm::kFactionCount;++c){
                const skin::Rect q=geo::Relation(r,c);
                if(r==c){b.quads.Box(q,0x0CFFFFFFu);continue;}
                const bool ally=d.pvp.settings.relations.rel[r][c]==pm::kFriend;
                b.quads.Box(q,ally ? 0x803A8A50u : d.host && at_.Over(q) ? 0x34FFFFFFu : 0x1CFFFFFFu);
                if(At(Do::relation,r*pm::kFactionCount+c))b.quads.Box(skin::Rect{q.x0,q.y1-3.f,q.x1,q.y1},skin::kCursor);
                ui::Say(b,ally ? EDF_TR(L"盟") : EDF_TR(L"敌"),ui::MidX(q),ui::MidY(q),ui::kSmall,ally ? skin::kText : skin::kTextDim,Align::centre,q.W()-4.f);
            }
        }
    }
    void DrawRules(Layer& b) const noexcept {
        const Data& d=*data_;
        if(!d.panel)return;
        const float y=geo::RulesY(d.pvp.settings.enabled),w=geo::kMx1-geo::kMx;
        ui::Section(b,geo::kMx,geo::kMx1,y,d.panel->rulesHead);
        const int rows=b.SayWrapped(d.panel->rules,geo::kMx,y+50.f,ui::kLabel,skin::kText,w,26.f,d.pvp.settings.enabled ? 3 : 12);
        if(d.host)ui::Say(b,d.panel->rulesNote,geo::kMx,y+62.f+26.f*static_cast<float>(rows),ui::kSmall,skin::kTextDim,Align::left,w);
    }
    void DrawStart(Layer& b) const noexcept {
        const Data& d=*data_;
        if(!d.panel)return;
        const rv::Panel& p=*d.panel;
        ui::Section(b,geo::kRx,geo::kRx1,ui::kY0-4.f,p.startHead);
        float y=ui::kY0+48.f;
        for(int i=0;i<p.needs && y<geo::kShareY-40.f;++i){
            const bool go=p.go && i==0;
            const std::uint32_t c=go ? ui::kGood : p.needWarn[i] ? ui::kBad : skin::kText;
            ui::Mark(b,geo::kRx+6.f,y+11.f,c,5.f);
            const int rows=b.SayWrapped(p.need[i],geo::kRx+24.f,y,ui::kLabel,c,geo::kRw-24.f,26.f,2);
            y+=26.f*static_cast<float>(rows>0 ? rows : 1)+10.f;
        }
    }
    void DrawShare(Layer& b) const noexcept {
        const Data& d=*data_;
        wchar_t offer[kTextMost]{};
        if(d.hasRoomOffer)_snwprintf_s(offer,_TRUNCATE,EDF_TR(L"队友分享了方案：%ls"),d.roomOfferName[0] ? d.roomOfferName : EDF_TR(L"（未命名）"));
        ui::Section(b,geo::kRx,geo::kRx1,geo::kShareY,EDF_TR(L"方案互传"));
        Press(b,Do::share,geo::kShare,EDF_TR(L"分享当前方案"));
        Press(b,Do::accept,geo::kAccept,EDF_TR(L"收下队友的方案"),ui::Kind::ghost,d.hasRoomOffer);
        ui::Say(b,offer,geo::kRx,geo::kShareY+116.f,ui::kSmall,ui::kGood,Align::left,geo::kRw);
    }
    void DrawChat(Layer& b) const noexcept {
        const Data& d=*data_;
        ui::Section(b,geo::kRx,geo::kRx1,geo::kChatY,EDF_TR(L"聊天"));
        // the newest at the bottom, up from there while whole lines fit
        constexpr float kStep=24.f,kGap=12.f;
        float y=geo::kChatEnd;
        for(int i=d.chatCount-1-chatBack_;i>=0;--i){
            const ChatMsg& m=d.chat[i];
            const int rows=Layer::WrappedRows(m.text,ui::kLabel,geo::kRw,4);
            const float h=kStep*static_cast<float>(rows)+(m.sender[0] ? kStep : 0.f)+kGap;
            if(y-h<geo::kChatTop)break;
            y-=h;
            float at=y;
            if(m.sender[0]){ui::Say(b,m.sender,geo::kRx,at+10.f,ui::kSmall,skin::kTextDim,Align::left,geo::kRw);at+=kStep;}
            b.SayWrapped(m.text,geo::kRx,at,ui::kLabel,skin::kText,geo::kRw,kStep,4);
        }
        if(!d.chatReady)return;
        ui::Field(b,geo::kChatInput,chatBuf_,EDF_TR(L"说点什么"),typing_,at_.Over(geo::kChatInput));
        if(At(Do::chat))b.quads.Box(skin::Rect{geo::kChatInput.x0,geo::kChatInput.y0,geo::kChatInput.x0+4.f,geo::kChatInput.y1},skin::kCursor);
        Press(b,Do::send,geo::kSend,EDF_TR(L"发送"));
    }
};

}  // namespace crew::armory::roomws
