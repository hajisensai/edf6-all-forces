#pragma once
// 整备 › 房间, pure: no game memory, no Windows, no D3D (docs/plans/design-2026-12-22-armory-ui.md).
//   left   the room, its invite code, the members (each one's own menu of the game's: friend, voice, host; the host may put one out), leaving;
//   middle the mission, the versus settings (its table only for the custom relations);
//   right  what the start waits for, the room's chat.
// The host's rules and a preset passed between members are in the middle, or, the versus settings open, on the right.
// Not in a room: the one button that joins by a code.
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
    wchar_t roomName[128]{};
    wchar_t packName[64]{};
    wchar_t missionTitle[kTextMost]{};
    wchar_t missionDifficulty[64]{};
    bool armorLimit=false;
    bool weaponLimit=false;
    bool hasPassword=false;
    const rv::Panel* panel=nullptr;      // members (up to 64), start conditions, host rules
    roompvp::View pvp{};
    bool canShare=true;                  // a preset is in force
    bool hasRoomOffer=false;
    wchar_t roomOfferName[kTextMost]{};
    int chatCount=0;
    ChatMsg chat[kChatRows]{};
    bool chatReady=false;
    bool kickReady=false;
    bool menuReady=false;
};

// Actions emitted by RoomWorkspaceView for armory.cpp / room_ui.cpp to execute natively.
enum class ActionKind : std::uint8_t {
    none, copyInvite, pasteInvite, gotoMap, openSettings, openPack, leaveRoom,
    kickMember, memberMenu, sendChat, pvpChange, acceptPreset, sharePreset, priceScale
};
struct Action {
    ActionKind kind=ActionKind::none;
    char memberId[roomview::kIdMost]{};   // kickMember, memberMenu: whom
    wchar_t chatText[kTextMost]{};
    roompvp::Action pvp{};
    float scale=1.f;   // priceScale
};

// The host's price scale steps through these.
inline constexpr float kPriceSteps[]={0.f,0.25f,0.5f,0.75f,1.f,1.25f,1.5f,2.f,3.f,5.f};
// The next step from `now` that way (an ini's own value between two steps goes to its neighbour); the ends stay.
constexpr float PriceStep(float now,int d) noexcept {
    constexpr int n=static_cast<int>(sizeof(kPriceSteps)/sizeof(kPriceSteps[0]));
    if(d>0){for(int i=0;i<n;++i)if(kPriceSteps[i]>now+0.001f)return kPriceSteps[i];}
    else if(d<0)for(int i=n-1;i>=0;--i)if(kPriceSteps[i]<now-0.001f)return kPriceSteps[i];
    return now;
}

namespace geo {
inline constexpr float kTop=100.f;   // no page tabs over it
// Left: ui::kList.
inline constexpr float kLx=ui::kList.x0,kHalf=274.f;
inline constexpr skin::Rect kCopy{kLx,172,kLx+kHalf,216};
inline constexpr skin::Rect kPaste{ui::kList.x1-kHalf,172,ui::kList.x1,216};
inline constexpr float kMembersY=236.f,kMemberY0=kMembersY+ui::kHeadH,kMemberH=62.f;
constexpr skin::Rect Member(int v) noexcept { return ui::RowAt(skin::Rect{kLx,0,ui::kList.x1-10.f,0},kMemberY0,v,kMemberH); }
constexpr skin::Rect Kick(int v) noexcept { const skin::Rect r=Member(v);return skin::Rect{r.x1-108.f,r.y0+10.f,r.x1-8.f,r.y1-10.f}; }
// The game's menu of a member: beside 移出, or in its place where it is not.
constexpr skin::Rect Menu(int v,bool kick) noexcept { const skin::Rect r=Kick(v);const float d=kick ? 108.f : 0.f;return skin::Rect{r.x0-d,r.y0,r.x1-d,r.y1}; }
inline constexpr skin::Rect kLeave{kLx,ui::kY1-48.f,kLx+kHalf,ui::kY1};
// Middle: ui::kStage.
inline constexpr float kMx=ui::kStage.x0,kMx1=ui::kStage.x1;
constexpr skin::Rect Across(int i,int n,float y,float h,float gap=8.f) noexcept {
    const float w=(kMx1-kMx-gap*static_cast<float>(n-1))/static_cast<float>(n),x=kMx+(w+gap)*static_cast<float>(i);
    return skin::Rect{x,y,x+w,y+h};
}
inline constexpr skin::Rect kMap=Across(0,3,212,48,12),kSettings=Across(1,3,212,48,12),kPack=Across(2,3,212,48,12);
inline constexpr float kPvpY=292.f;
inline constexpr skin::Rect kVersus{kMx1-160.f,kPvpY-10.f,kMx1,kPvpY+30.f};
constexpr skin::Rect Preset(int i) noexcept { return Across(i,pm::kPresetCount,340,ui::kHit); }
constexpr skin::Rect Faction(int i) noexcept { return Across(i,pm::kFactionCount,416,ui::kHit); }
constexpr skin::Rect Role(int i) noexcept { return Across(i,pm::kRoleCount,492,ui::kHit); }
inline constexpr skin::Rect kUnit{kMx,540,kMx1,584};
inline constexpr float kRelationY=600.f;
inline constexpr std::uint32_t kAllyFill=0xFF1F4E82u,kFoeFill=0xFF6B2522u;   // blue, red; neither the picked green nor a danger button's edge
// A pair of factions has one relation, both ways (pvp_match.h Relations::Valid): one cell a pair, `c` < `r`.
constexpr skin::Rect Relation(int r,int c) noexcept {
    const float h=ui::kRow,x=kMx+104.f,w=(kMx1-x-4.f*static_cast<float>(pm::kFactionCount-2))/static_cast<float>(pm::kFactionCount-1);
    const float x0=x+(w+4.f)*static_cast<float>(c),y0=kRelationY+48.f+(h+4.f)*static_cast<float>(r-1);
    return skin::Rect{x0,y0,x0+w,y0+h};
}
// The rules and 方案互传: one panel, in the middle under the versus switch or, with that open, on the right.
struct Side { float x0,x1,rules,share; int lines; };
constexpr Side SideOf(bool versus) noexcept {
    return versus ? Side{ui::kDetail.x0,ui::kDetail.x1,336.f,484.f,1} : Side{kMx,kMx1,360.f,640.f,6};
}
constexpr skin::Rect Price(const Side& s) noexcept { return skin::Rect{s.x0,s.rules+ui::kHeadH+2.f,s.x1,s.rules+ui::kHeadH+46.f}; }
constexpr skin::Rect Share(const Side& s,int i) noexcept {
    const float w=(s.x1-s.x0-12.f)*0.5f,x=s.x0+(w+12.f)*static_cast<float>(i);
    return skin::Rect{x,s.share+ui::kHeadH+4.f,x+w,s.share+ui::kHeadH+48.f};
}
// Right: ui::kDetail.
inline constexpr float kRx=ui::kDetail.x0,kRx1=ui::kDetail.x1,kRw=kRx1-kRx;
constexpr float ChatY(bool versus) noexcept { return versus ? 616.f : 448.f; }
constexpr float NeedsEnd(bool versus) noexcept { return versus ? 320.f : 430.f; }
inline constexpr float kChatEnd=ui::kY1-56.f;
inline constexpr skin::Rect kChatInput{kRx,ui::kY1-44.f,kRx1-108.f,ui::kY1},kSend{kRx1-96.f,ui::kY1-44.f,kRx1,ui::kY1};
// Not in a room.
inline constexpr skin::Rect kJoin{720,520,1200,576};
}  // namespace geo

class RoomWorkspaceView final : public nav::DrawerView {
public:
    enum Id : int { kJoinId=0,kCopyId,kPasteId,kLeaveId,kMapId,kSettingsId,kPackId,kVersusId,kUnitId,kPriceId,kShareId,kAcceptId,kChatId,kSendId,
                    kPresetId=20,kFactionId=30,kRoleId=40,kKickId=100,kRelationId=200,kMenuId=300 };
    enum Zone : unsigned char { kZoneRoom,kZoneMission,kZoneStart };

    void SetData(const Data* d) noexcept { data_=d; }
    bool TakeAction(Action* out) noexcept {
        if(pending_.kind==ActionKind::none)return false;
        if(out)*out=pending_;
        pending_=Action{};
        return true;
    }
    const wchar_t* ChatText() const noexcept { return chatBuf_; }

    void Open(int,int) noexcept override { memTop_=chatBack_=0;typing_=false;chatBuf_[0]=0;pending_=Action{}; }
    void Frame(const nav::DrawerKeys& k) noexcept override {
        if(!data_)return;
        if(!data_->chatReady)typing_=false;
        const bool next=k.press[kSubNext] || k.press[kJumpNext],prev=k.press[kSubPrev] || k.press[kJumpPrev];
        Scroll((next ? kMembersShown : 0)-(prev ? kMembersShown : 0));
        chatBack_=detail::Clamp(chatBack_,0,data_->chatCount>1 ? data_->chatCount-1 : 0);
    }
    void Spots(focus::Spots* out) const noexcept override {
        if(!data_ || !data_->online){out->Add(kJoinId,geo::kJoin,kZoneMission);return;}
        const Data& d=*data_;
        const bool versus=d.pvp.settings.enabled;
        out->Add(kCopyId,geo::kCopy,kZoneRoom);out->Add(kPasteId,geo::kPaste,kZoneRoom);
        for(int v=0;v<kMembersShown && memTop_+v<Members();++v)
        {
            const int i=memTop_+v;
            if(HasMenu(i))out->Add(kMenuId+i,geo::Menu(v,CanKick(i)),kZoneRoom);
            if(CanKick(i))out->Add(kKickId+i,geo::Kick(v),kZoneRoom,true,true);
        }
        out->Add(kLeaveId,geo::kLeave,kZoneRoom);   // the game's own dialog asks
        out->Add(kMapId,geo::kMap,kZoneMission);
        if(d.host){
            out->Add(kSettingsId,geo::kSettings,kZoneMission);
            out->Add(kPackId,geo::kPack,kZoneMission);
            out->Add(kVersusId,geo::kVersus,kZoneMission);
        }
        if(versus){
            if(d.host)for(int i=0;i<pm::kPresetCount;++i)out->Add(kPresetId+i,geo::Preset(i),kZoneMission);
            for(int i=0;i<pm::kFactionCount;++i)out->Add(kFactionId+i,geo::Faction(i),kZoneMission);
            for(int i=0;i<pm::kRoleCount;++i)out->Add(kRoleId+i,geo::Role(i),kZoneMission,pm::RoleAllowed(d.pvp.mine.faction,i));
            if(PlaysUnit())out->Add(kUnitId,geo::kUnit,kZoneMission);
            for(int c=0;d.host && Custom() && c<pm::kFactionCount*pm::kFactionCount;++c)
                if(c%pm::kFactionCount<c/pm::kFactionCount)out->Add(kRelationId+c,geo::Relation(c/pm::kFactionCount,c%pm::kFactionCount),kZoneMission);
        }
        const geo::Side side=geo::SideOf(versus);
        const unsigned char zone=versus ? kZoneStart : kZoneMission;
        if(d.host && d.panel)out->Add(kPriceId,geo::Price(side),zone);
        out->Add(kShareId,geo::Share(side,0),zone,d.canShare);
        out->Add(kAcceptId,geo::Share(side,1),zone,d.hasRoomOffer);
        if(d.chatReady){
            out->Add(kChatId,geo::kChatInput,kZoneStart);
            out->Add(kSendId,geo::kSend,kZoneStart,chatBuf_[0]!=0);
        }
    }
    int Home(int zone) const noexcept override {
        return !data_ || !data_->online ? kJoinId : zone==-1 || zone==kZoneMission ? kMapId : focus::kNone;
    }
    void Use(int id,float x,float) noexcept override {
        const Data& d=*data_;
        if(id>=kMenuId){
            if(id-kMenuId>=Members())return;
            pending_.kind=ActionKind::memberMenu;std::memcpy(pending_.memberId,d.panel->row[id-kMenuId].id,sizeof(pending_.memberId));
        }
        else if(id>=kRelationId){
            const int r=(id-kRelationId)/pm::kFactionCount,c=(id-kRelationId)%pm::kFactionCount;
            Versus(roompvp::Change::relation);
            pending_.pvp.fA=r;pending_.pvp.fB=c;
            pending_.pvp.rel=static_cast<int>(NextRelation(d.pvp.settings.relations.rel[r][c]));
        }
        else if(id>=kKickId)Kick();
        else if(id>=kRoleId){Versus(roompvp::Change::pick);pending_.pvp.pick=roompvp::WithRole(d.pvp.mine,id-kRoleId);}
        else if(id>=kFactionId){Versus(roompvp::Change::pick);pending_.pvp.pick=roompvp::WithFaction(d.pvp.mine,id-kFactionId);}
        else if(id>=kPresetId){Versus(roompvp::Change::preset);pending_.pvp.preset=id-kPresetId;}
        else switch(id){
        case kCopyId:pending_.kind=ActionKind::copyInvite;break;
        case kJoinId:
        case kPasteId:pending_.kind=ActionKind::pasteInvite;break;
        case kLeaveId:pending_.kind=ActionKind::leaveRoom;break;
        case kMapId:pending_.kind=ActionKind::gotoMap;break;
        case kSettingsId:pending_.kind=ActionKind::openSettings;break;
        case kPackId:pending_.kind=ActionKind::openPack;break;
        case kVersusId:Versus(roompvp::Change::mode);pending_.pvp.enabled=!d.pvp.settings.enabled;break;
        case kUnitId:StepUnit(ui::StepOf(geo::kUnit,x));break;
        case kPriceId:StepPrice(ui::StepOf(geo::Price(geo::SideOf(d.pvp.settings.enabled)),x));break;
        case kShareId:pending_.kind=ActionKind::sharePreset;break;
        case kAcceptId:pending_.kind=ActionKind::acceptPreset;break;
        case kChatId:typing_=true;break;
        case kSendId:Send();break;
        default:break;
        }
    }
    int Arrow(int id,int dx,int dy) noexcept override {
        if(dx && id==kUnitId){StepUnit(dx);return nav::kStay;}
        if(dx && id==kPriceId){StepPrice(dx);return nav::kStay;}
        if(dy && id>=kKickId && id<kRelationId)   // on past the members shown
            for(int i=id-kKickId+dy;i>=0 && i<Members();i+=dy)
                if(CanKick(i)){memTop_=ui::Scrolled(memTop_,i,kMembersShown,Members());return kKickId+i;}
        if(dy && id>=kMenuId)
            for(int i=id-kMenuId+dy;i>=0 && i<Members();i+=dy)
                if(HasMenu(i)){memTop_=ui::Scrolled(memTop_,i,kMembersShown,Members());return kMenuId+i;}
        return focus::kNone;
    }
    void Ask(int id,wchar_t* text,std::size_t cap,const wchar_t** verb) const noexcept override {
        const int i=id-kKickId;
        if(i<0 || id>=kRelationId || i>=Members())return;
        std::memcpy(kickId_,data_->panel->row[i].id,sizeof(kickId_));
        _snwprintf_s(text,cap,_TRUNCATE,EDF_TR(L"把「%ls」移出房间？"),data_->panel->row[i].name);
        *verb=EDF_TR(L"移出");
    }
    bool AskStands(int id) const noexcept override { return id<kKickId || id>=kRelationId || Asked()>=0; }
    int DeleteKey(int id) const noexcept override { return id>=kKickId && id<kRelationId ? id : focus::kNone; }
    void Wheel(float x,float y,int n) noexcept override {
        if(ui::kList.Contains(x,y))Scroll(-n);
        else if(data_ && x>=geo::kRx && y>=geo::ChatY(data_->pvp.settings.enabled))
            chatBack_=detail::Clamp(chatBack_+n,0,data_->chatCount>1 ? data_->chatCount-1 : 0);
    }
    int SearchBox() const noexcept override { return data_ && data_->online && data_->chatReady ? kChatId : focus::kNone; }
    bool Typing() const noexcept override { return typing_; }
    void Type(const wchar_t* chars,int n,bool erase) noexcept override {
        for(int i=0;i<n;++i)if(chars[i]>=0x20 && chars[i]!=0x7F)armory::detail::AppendChar(chatBuf_,chars[i]);
        if(erase)armory::detail::PopChar(chatBuf_);
    }
    void EndTyping(bool enter) noexcept override { typing_=false;if(enter)Send(); }   // left otherwise: the text stays
    const wchar_t* Verb(int id) const noexcept override {
        if(id==kChatId)return typing_ ? EDF_TR(L"发送") : EDF_TR(L"输入");
        if(id==kVersusId)return EDF_TR(L"开关");
        if(id==kUnitId || id==kPriceId)return nullptr;   // left / right say it (Steps)
        if(id==kPresetId+data_->pvp.settings.relations.preset || id==kFactionId+data_->pvp.mine.faction || id==kRoleId+data_->pvp.mine.role)return nullptr;
        if(id>=kKickId && id<kRelationId)return EDF_TR(L"移出");
        return id==kJoinId ? EDF_TR(L"粘贴房间码") : id==kSendId ? EDF_TR(L"发送") : id>=kMenuId ? EDF_TR(L"打开") : id>=kRelationId ? EDF_TR(L"改关系") : EDF_TR(L"选择");
    }
    bool Steps(int id) const noexcept override { return id==kUnitId || id==kPriceId; }
    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        int n=0;
        if(!data_ || !data_->online)return 0;
        if(n<most && Members()>kMembersShown)out[n++]=Caps(EDF_TR(L"翻成员"),L"LT",L"RT",L"PgUp",L"PgDn");
        if(n<most && data_->chatReady)out[n++]=Caps(EDF_TR(L"聊天"),nullptr,nullptr,L"/",nullptr);
        if(n<most)out[n++]=Caps(EDF_TR(L"复制 / 粘贴房间码"),nullptr,nullptr,L"Ctrl+Shift+C",L"V");
        return n;
    }

    void Build(Layer* base,const focus::Focus& f) const noexcept override {
        Layer& b=*base;
        if(!data_ || !data_->online){
            ui::Say(b,EDF_TR(L"加入联机房间"),skin::kWidth*0.5f,430,ui::kTitle,skin::kText,Align::centre,900);
            ui::Say(b,EDF_TR(L"支持房间邀请码、直连码和 Steam 邀请链接"),skin::kWidth*0.5f,474,ui::kLabel,skin::kTextDim,Align::centre,900);
            ui::Button(b,geo::kJoin,EDF_TR(L"粘贴房间码"),ui::Kind::primary,f.Of(kJoinId));
            return;
        }
        DrawRoom(b,f);
        DrawMission(b,f);
        DrawVersus(b,f);
        DrawSide(b,f);
        DrawStart(b);
        DrawChat(b,f);
    }

private:
    // 敌 -> 友 -> 中立 -> 敌.
    static std::uint8_t NextRelation(std::uint8_t v) noexcept {
        return static_cast<std::uint8_t>(v==pm::kEnemy ? pm::kFriend : v==pm::kFriend ? pm::kNeutral : pm::kEnemy);
    }
    // Seven side by side: an EDF army by its number alone.
    static const wchar_t* FactionName(int f) noexcept {
        const wchar_t* name=hudtext::Tr(roompvp::FactionText(f));
        return std::wcsncmp(name,L"EDF ",4) ? name : name+4;
    }
    const Data* data_=nullptr;
    int memTop_=0,chatBack_=0;   // chatBack_: how many of the newest lines are scrolled away
    mutable char kickId_[roomview::kIdMost]{};   // who was asked about: his row may be another's when it is answered
    bool typing_=false;
    wchar_t chatBuf_[kTextMost]{};
    Action pending_{};

    int Members() const noexcept { return data_ && data_->panel ? data_->panel->shown : 0; }
    bool CanKick(int i) const noexcept { return data_->host && data_->kickReady && !data_->panel->row[i].self && data_->panel->row[i].id[0]; }
    bool HasMenu(int i) const noexcept { return data_->menuReady && !data_->panel->row[i].self && data_->panel->row[i].id[0]; }
    void Scroll(int d) noexcept { memTop_=detail::Clamp(memTop_+d,0,Members()>kMembersShown ? Members()-kMembersShown : 0); }
    bool Custom() const noexcept { return data_->pvp.settings.relations.preset==static_cast<std::uint8_t>(pm::Preset::custom); }
    bool PlaysUnit() const noexcept { return data_->pvp.mine.role==static_cast<std::uint8_t>(pm::Role::unit); }
    void Send() noexcept {
        if(!chatBuf_[0])return;
        pending_.kind=ActionKind::sendChat;
        CopyText(pending_.chatText,kTextMost,chatBuf_);
        chatBuf_[0]=0;
    }
    void Versus(roompvp::Change c) noexcept { pending_.kind=ActionKind::pvpChange;pending_.pvp=roompvp::Action{};pending_.pvp.change=c; }
    // The member asked about, wherever his row is now; gone: nobody.
    int Asked() const noexcept {
        for(int i=0;i<Members();++i)if(CanKick(i) && !std::strcmp(data_->panel->row[i].id,kickId_))return i;
        return -1;
    }
    void Kick() noexcept {
        if(Asked()<0)return;
        pending_.kind=ActionKind::kickMember;std::memcpy(pending_.memberId,kickId_,sizeof(pending_.memberId));
    }
    void StepUnit(int d) noexcept {
        if(!d)return;
        const auto side=pm::kFactions[data_->pvp.mine.faction].side;
        constexpr int n=debugspawn::kEntryCount;
        for(int step=1;step<=n;++step){
            const int to=((data_->pvp.mine.unit+d*step)%n+n)%n;
            if(!pvp_units::Playable(to,side))continue;
            Versus(roompvp::Change::pick);
            pending_.pvp.pick=data_->pvp.mine;
            pending_.pvp.pick.unit=static_cast<std::uint16_t>(to);
            return;
        }
    }
    void StepPrice(int d) noexcept {
        const float now=data_->panel->ptScale,to=PriceStep(now,d);
        if(to==now)return;
        pending_.kind=ActionKind::priceScale;pending_.scale=to;
    }

    static void Press(Layer& b,const focus::Focus& f,int id,const skin::Rect& r,const wchar_t* text,ui::Kind k=ui::Kind::ghost,bool usable=true) noexcept {
        ui::Button(b,r,text,k,f.Of(id),usable);
    }
    void DrawRoom(Layer& b,const focus::Focus& f) const noexcept {
        const Data& d=*data_;
        const float w=ui::kList.W();
        ui::Say(b,d.roomName[0] ? d.roomName : EDF_TR(L"联机作战房间"),geo::kLx,geo::kTop+18.f,ui::kTitle,skin::kText,Align::left,w);
        wchar_t meta[kTextMost]{};
        _snwprintf_s(meta,_TRUNCATE,L"%ls%ls",d.packName[0] ? d.packName : L"EDF6",d.hasPassword ? EDF_TR(L" · 有密码") : L"");
        ui::Say(b,meta,geo::kLx,geo::kTop+52.f,ui::kLabel,skin::kTextDim,Align::left,w);
        Press(b,f,kCopyId,geo::kCopy,EDF_TR(L"复制邀请码"));
        Press(b,f,kPasteId,geo::kPaste,EDF_TR(L"加入其他房间"));
        const int n=Members();
        if(d.panel)ui::Section(b,geo::kLx,ui::kList.x1,geo::kMembersY,d.panel->membersHead);
        for(int v=0;v<kMembersShown && memTop_+v<n;++v){
            const int i=memTop_+v;
            const rv::Row& m=d.panel->row[i];
            const skin::Rect r=geo::Member(v);
            ui::RowFill(b,r,{},m.self);
            ui::Mark(b,r.x0+20.f,ui::MidY(r),rv::DotColour(m.dot),7.f);
            const bool kick=CanKick(i),menu=HasMenu(i);
            const float x=r.x0+44.f,room=r.x1-x-(kick && menu ? 232.f : kick || menu ? 124.f : 14.f);
            ui::Say(b,m.name,x,r.y0+20.f,ui::kBody,skin::kText,Align::left,room);
            const std::uint32_t ink=m.dot==rv::Dot::warn ? ui::kBad : m.dot==rv::Dot::ready ? ui::kGood : m.dot==rv::Dot::busy ? ui::kAmber : skin::kTextDim;
            ui::Say(b,m.detail,x,r.y0+45.f,ui::kSmall,ink,Align::left,room);
            if(menu)Press(b,f,kMenuId+i,geo::Menu(v,kick),EDF_TR(L"更多"));
            if(kick)Press(b,f,kKickId+i,geo::Kick(v),EDF_TR(L"移出"),ui::Kind::danger);
        }
        ui::ScrollBar(b,skin::Rect{ui::kList.x1-4.f,geo::kMemberY0,ui::kList.x1,geo::kMemberY0+geo::kMemberH*kMembersShown},memTop_,kMembersShown,n);
        Press(b,f,kLeaveId,geo::kLeave,EDF_TR(L"离开房间"),ui::Kind::danger);
    }
    void DrawMission(Layer& b,const focus::Focus& f) const noexcept {
        const Data& d=*data_;
        const float w=geo::kMx1-geo::kMx;
        ui::Say(b,EDF_TR(L"当前任务"),geo::kMx,geo::kTop+12.f,ui::kLabel,skin::kTextDim);
        ui::Say(b,d.missionTitle[0] ? d.missionTitle : EDF_TR(L"（未选择任务）"),geo::kMx,geo::kTop+48.f,ui::kTitle,skin::kText,Align::left,w);
        wchar_t sub[kTextMost]{};
        _snwprintf_s(sub,_TRUNCATE,L"%ls%ls%ls",d.missionDifficulty,d.armorLimit ? EDF_TR(L" · 护甲限制") : L"",
                     d.weaponLimit ? EDF_TR(L" · 武器限制") : L"");
        ui::Say(b,sub,geo::kMx,geo::kTop+84.f,ui::kBody,skin::kTextDim,Align::left,w);
        Press(b,f,kMapId,geo::kMap,d.host ? EDF_TR(L"选择任务") : EDF_TR(L"在地图上查看"));
        if(!d.host)return;
        Press(b,f,kSettingsId,geo::kSettings,EDF_TR(L"房间设置"));
        Press(b,f,kPackId,geo::kPack,EDF_TR(L"切换任务包"));
    }
    void DrawVersus(Layer& b,const focus::Focus& f) const noexcept {
        const Data& d=*data_;
        const bool on=d.pvp.settings.enabled;
        const wchar_t* state=on ? EDF_TR(L"已开启") : EDF_TR(L"未开启");
        ui::Section(b,geo::kMx,geo::kMx1,geo::kPvpY,EDF_TR(L"对战"),d.host ? nullptr : state);
        if(d.host)ui::Toggle(b,geo::kVersus,state,on,f.Of(kVersusId));
        if(!on)return;
        const auto chip=[&](int id,const skin::Rect& r,const wchar_t* text,bool picked,bool can,float size=ui::kLabel) noexcept {
            ui::Chip(b,r,text,picked,f.Of(id),size,can);
        };
        if(d.host)for(int i=0;i<pm::kPresetCount;++i)
            chip(kPresetId+i,geo::Preset(i),hudtext::Tr(roompvp::PresetText(i)),d.pvp.settings.relations.preset==static_cast<std::uint8_t>(i),true);
        else ui::Pair(b,skin::Rect{geo::kMx,geo::Preset(0).y0,geo::kMx1,geo::Preset(0).y1},EDF_TR(L"规则"),
                      hudtext::Tr(roompvp::PresetText(d.pvp.settings.relations.preset)),ui::kLabel);
        ui::Say(b,EDF_TR(L"我的阵营"),geo::kMx,geo::Faction(0).y0-15.f,ui::kLabel,skin::kTextDim);
        for(int k=0;k<pm::kFactionCount;++k){
            const skin::Rect r=geo::Faction(k);
            chip(kFactionId+k,r,FactionName(k),d.pvp.mine.faction==k,true,ui::kSmall);
            b.quads.Box(skin::Rect{r.x0,r.y1-3.f,r.x1,r.y1},pm::kFactions[k].color);
        }
        ui::Say(b,EDF_TR(L"我的身份"),geo::kMx,geo::Role(0).y0-15.f,ui::kLabel,skin::kTextDim);
        for(int i=0;i<pm::kRoleCount;++i)
            chip(kRoleId+i,geo::Role(i),hudtext::Tr(roompvp::RoleText(i)),d.pvp.mine.role==i,pm::RoleAllowed(d.pvp.mine.faction,i));
        if(PlaysUnit())ui::Stepper(b,geo::kUnit,EDF_TR(L"扮演的单位"),roompvp::UnitText(d.pvp.mine),f.Of(kUnitId));
        if(!Custom()){
            if(d.pvp.count>0)ui::Section(b,geo::kMx,geo::kMx1,geo::kRelationY,EDF_TR(L"全员编排"));
            for(int i=0;i<d.pvp.count && i<10;++i){
                wchar_t line[kTextMost]{};
                roompvp::MemberLine(d.pvp.lines[i],line,kTextMost);
                ui::Say(b,line,geo::kMx,geo::kRelationY+60.f+32.f*static_cast<float>(i),ui::kLabel,skin::kText,Align::left,geo::kMx1-geo::kMx);
            }
            return;
        }
        ui::Say(b,EDF_TR(L"阵营关系"),geo::kMx,geo::kRelationY+14.f,ui::kLabel,skin::kText,Align::left,400.f);
        for(int r=1;r<pm::kFactionCount;++r){
            const skin::Rect head=geo::Relation(1,r-1),row=geo::Relation(r,0);
            ui::Say(b,FactionName(r-1),ui::MidX(head),head.y0-12.f,ui::kSmall,skin::kTextDim,Align::centre,head.W());
            ui::Say(b,FactionName(r),geo::kMx,ui::MidY(row),ui::kSmall,skin::kTextDim,Align::left,100.f);
            for(int c=0;c<r;++c){
                const skin::Rect q=geo::Relation(r,c);
                const std::uint8_t v=d.pvp.settings.relations.rel[r][c];
                b.quads.Box(q,v==pm::kFriend ? geo::kAllyFill : v==pm::kEnemy ? geo::kFoeFill : 0x16FFFFFFu);
                if(d.host){ui::Frame(b,q,0x4CFFFFFFu);ui::Hot(b,q,f.Of(kRelationId+r*pm::kFactionCount+c));}
                ui::Say(b,v==pm::kFriend ? EDF_TR(L"友") : v==pm::kEnemy ? EDF_TR(L"敌") : EDF_TR(L"中立"),ui::MidX(q),ui::MidY(q),ui::kLabel,
                        v==pm::kNeutral ? skin::kTextDim : skin::kText,Align::centre,q.W()-8.f);
            }
        }
    }
    void DrawSide(Layer& b,const focus::Focus& f) const noexcept {
        const Data& d=*data_;
        const geo::Side s=geo::SideOf(d.pvp.settings.enabled);
        if(d.panel){
            const rv::Panel& p=*d.panel;
            const skin::Rect r=geo::Price(s);
            ui::Section(b,s.x0,s.x1,s.rules,p.rulesHead);
            if(d.host)ui::Stepper(b,r,p.priceLabel,p.price,f.Of(kPriceId));
            else if(p.rulesKnown)ui::Pair(b,r,p.priceLabel,p.price,ui::kLabel,skin::kText,skin::kText);
            const float y=p.rulesKnown || d.host ? r.y1+8.f : r.y0+8.f;
            b.SayWrapped(p.rules,s.x0,y,ui::kLabel,skin::kTextDim,s.x1-s.x0,26.f,s.lines);
        }
        wchar_t offer[kTextMost]{};
        if(d.hasRoomOffer)_snwprintf_s(offer,_TRUNCATE,EDF_TR(L"队友分享了方案：%ls"),d.roomOfferName[0] ? d.roomOfferName : EDF_TR(L"（未命名）"));
        ui::Section(b,s.x0,s.x1,s.share,EDF_TR(L"方案互传"));
        Press(b,f,kShareId,geo::Share(s,0),EDF_TR(L"分享当前方案"),ui::Kind::ghost,d.canShare);
        Press(b,f,kAcceptId,geo::Share(s,1),EDF_TR(L"收下队友的方案"),ui::Kind::ghost,d.hasRoomOffer);
        ui::Say(b,offer,s.x0,geo::Share(s,0).y1+18.f,ui::kSmall,ui::kGood,Align::left,s.x1-s.x0);
    }
    void DrawStart(Layer& b) const noexcept {
        const Data& d=*data_;
        if(!d.panel)return;
        const rv::Panel& p=*d.panel;
        ui::Say(b,p.startHead,geo::kRx,geo::kTop+18.f,ui::kHead,skin::kText,Align::left,geo::kRw);
        ui::Divider(b,geo::kRx,geo::kRx1,geo::kTop+40.f);
        float y=geo::kTop+54.f;
        for(int i=0;i<p.needs;++i){
            const bool go=p.go && i==0;
            const std::uint32_t c=go ? ui::kGood : p.needWarn[i] ? ui::kBad : skin::kText;
            const int rows=Layer::WrappedRows(p.need[i],ui::kBody,geo::kRw-26.f,2);
            const float h=28.f*static_cast<float>(rows>0 ? rows : 1);
            if(y+h>geo::NeedsEnd(d.pvp.settings.enabled))break;
            ui::Mark(b,geo::kRx+8.f,y+13.f,c,6.f);
            b.SayWrapped(p.need[i],geo::kRx+26.f,y,ui::kBody,c,geo::kRw-26.f,28.f,2);
            y+=h+8.f;
        }
    }
    void DrawChat(Layer& b,const focus::Focus& f) const noexcept {
        const Data& d=*data_;
        const float top=geo::ChatY(d.pvp.settings.enabled);
        ui::Section(b,geo::kRx,geo::kRx1,top,EDF_TR(L"聊天"));
        // the newest at the bottom, up from there while whole lines fit
        constexpr float kStep=24.f,kGap=12.f;
        float y=geo::kChatEnd;
        for(int i=d.chatCount-1-chatBack_;i>=0;--i){
            const ChatMsg& m=d.chat[i];
            const int rows=Layer::WrappedRows(m.text,ui::kLabel,geo::kRw,4);
            const float h=kStep*static_cast<float>(rows)+(m.sender[0] ? kStep : 0.f)+kGap;
            if(y-h<top+ui::kHeadH+4.f)break;
            y-=h;
            float at=y;
            if(m.sender[0]){ui::Say(b,m.sender,geo::kRx,at+10.f,ui::kSmall,skin::kTextDim,Align::left,geo::kRw);at+=kStep;}
            b.SayWrapped(m.text,geo::kRx,at,ui::kLabel,skin::kText,geo::kRw,kStep,4);
        }
        if(!d.chatReady)return;
        ui::Field(b,geo::kChatInput,chatBuf_,EDF_TR(L"说点什么"),typing_,f.Of(kChatId));
        Press(b,f,kSendId,geo::kSend,EDF_TR(L"发送"),ui::Kind::ghost,chatBuf_[0]!=0);
    }
};

}  // namespace crew::armory::roomws
