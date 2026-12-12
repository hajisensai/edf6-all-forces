#pragma once
// Full-screen Native Room Workspace ([房间] / offline [加入房间]), pure: no game memory, no Windows, no D3D.
// Replaces the cramped room sidebar and native PvP popup jump with a first-class 3-column tactical room screen:
//   - Left   : Room header (real room name, protocol, pack; NO "terrain fingerprint" clutter — mismatch refused pre-join),
//              explicit Copy Invite / Paste Join buttons, scrollable 64-member list with real names, status dots, PvP
//              badges, and host Kick action;
//   - Center : Current mission card (Go to Map / Host Pack / Host Room Settings), full inline PvP panel (toggle,
//              5 relation presets, clickable 7x7 custom relation matrix, 7 factions, 3 roles, unit cycler), and full
//              multi-line wrapped Host Rules panel (no 64-char truncation);
//   - Right  : Start Conditions checklist, Room Preset Share card (1-click accept teammate's preset / share own),
//              and Native Room Chat (live 20-line chat feed + inline text input & direct send + Leave Room button).
// Offline mode renders a clean Join Room screen (Paste Room / Direct-Connect Code).
#include "armory_nav.h"
#include "room_pvp_dialog.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>

namespace crew::armory::roomws {

namespace nav=crew::armory::nav;
namespace rv=crew::armory::roomview;
namespace pm=crew::pvp_match;

inline constexpr int kChatRows=20;
inline constexpr int kMembersShown=8;
inline constexpr int kChatShown=8;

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
    bool leaveReady=false;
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

namespace geo {
// Left column (48..540)
inline constexpr skin::Rect kLeftPanel{48,108,540,992};
inline constexpr skin::Rect kBtnCopy{64,196,288,236};
inline constexpr skin::Rect kBtnPaste{300,196,524,236};
inline constexpr float kMemY0=278, kMemH=72, kMemPitch=78;
inline constexpr skin::Rect kBtnKick{430,278,524,312};
inline skin::Rect MemRow(int v) noexcept {
    const float y=kMemY0+kMemPitch*static_cast<float>(v);
    return skin::Rect{64,y,524,y+kMemH};
}
inline skin::Rect KickBtn(int v) noexcept {
    const float y=kMemY0+kMemPitch*static_cast<float>(v)+18;
    return skin::Rect{444,y,516,y+36};
}

// Center column (564..1280)
inline constexpr skin::Rect kMissionCard{564,108,1280,224};
inline constexpr skin::Rect kBtnMap{1056,124,1264,164};
inline constexpr skin::Rect kBtnSettings{916,174,1082,210};
inline constexpr skin::Rect kBtnPack{1094,174,1264,210};

inline constexpr skin::Rect kPvpCard{564,240,1280,740};
inline constexpr skin::Rect kBtnPvpToggle{1090,254,1264,292};
inline constexpr float kPvpPresetY=306;
inline skin::Rect PvpPresetBtn(int i) noexcept {
    const float w=132, gap=8, x=580+static_cast<float>(i)*(w+gap);
    return skin::Rect{x,kPvpPresetY,x+w,kPvpPresetY+34};
}
inline skin::Rect PvpFactionBtn(int i) noexcept {
    const float w=92, gap=6, x=580+static_cast<float>(i)*(w+gap);
    return skin::Rect{x,384,x+w,418};
}
inline skin::Rect PvpRoleBtn(int i) noexcept {
    const float w=136, gap=8, x=580+static_cast<float>(i)*(w+gap);
    return skin::Rect{x,456,x+w,490};
}
inline constexpr skin::Rect kBtnPvpUnit{1016,456,1264,490};
inline skin::Rect PvpMatrixCell(int r,int c) noexcept {
    const float x0=676, y0=534, w=46, h=24, gx=4, gy=3;
    return skin::Rect{x0+static_cast<float>(c)*(w+gx),y0+static_cast<float>(r)*(h+gy),
                      x0+static_cast<float>(c)*(w+gx)+w,y0+static_cast<float>(r)*(h+gy)+h};
}

inline constexpr skin::Rect kRulesCard{564,756,1280,992};

// Right column (1304..1872)
inline constexpr skin::Rect kStartCard{1304,108,1872,360};
inline constexpr skin::Rect kShareCard{1304,376,1872,532};
inline constexpr skin::Rect kBtnAcceptOffer{1320,446,1856,482};
inline constexpr skin::Rect kBtnSharePreset{1320,488,1856,522};
inline constexpr skin::Rect kChatCard{1304,548,1872,992};
inline constexpr skin::Rect kBtnLeave{1732,560,1856,592};
inline constexpr skin::Rect kChatInput{1320,936,1758,978};
inline constexpr skin::Rect kBtnSendChat{1768,936,1856,978};

// Offline centered join card
inline constexpr skin::Rect kOfflineCard{540,260,1380,680};
inline constexpr skin::Rect kOfflinePaste{720,450,1200,516};
}  // namespace geo

class RoomWorkspaceView final : public nav::DrawerView {
public:
    void SetData(const Data* d) noexcept { data_=d; }
    bool TakeAction(Action* out) noexcept {
        if(pending_.kind==ActionKind::none)return false;
        if(out)*out=pending_;
        pending_=Action{};
        return true;
    }

    void Open(int,int) noexcept override {
        memTop_=0;chatTop_=0;typingChat_=false;chatBuf_[0]=0;pending_=Action{};
    }
    bool Typing() const noexcept override { return typingChat_; }
    bool Takes(int key) const noexcept override { return typingChat_ && key!=kToggle; }
    bool Hole(skin::Rect*) const noexcept override { return false; }

    bool Frame(const nav::DrawerKeys& k) noexcept override {
        if(!data_)return false;
        const Input& in=*k.in;
        const bool* press=k.press;
        const Data& d=*data_;

        // Chat text input mode
        if(typingChat_){
            for(int i=0;i<in.ntyped && i<8;++i){
                const wchar_t ch=in.typed[i];
                if(ch>=0x20 && ch!=0x7F)armory::detail::AppendChar(chatBuf_,ch);
            }
            if(press[kBackspace])armory::detail::PopChar(chatBuf_);
            if(press[kConfirm]){
                if(chatBuf_[0]){
                    pending_.kind=ActionKind::sendChat;
                    CopyText(pending_.chatText,kTextMost,chatBuf_);
                    chatBuf_[0]=0;
                }
                typingChat_=false;
                return true;
            }
            if(press[kCancel]){typingChat_=false;return true;}
            if(press[kMouseLeft] && in.pointer){
                if(geo::kBtnSendChat.Contains(in.x,in.y)){
                    if(chatBuf_[0]){
                        pending_.kind=ActionKind::sendChat;
                        CopyText(pending_.chatText,kTextMost,chatBuf_);
                        chatBuf_[0]=0;
                    }
                    typingChat_=false;
                    return true;
                }
                if(!geo::kChatInput.Contains(in.x,in.y))typingChat_=false;
                else return true;
            }
            return true;
        }

        // Offline Join Room mode
        if(!d.online){
            if(press[kConfirm] || (press[kMouseLeft] && in.pointer && geo::kOfflinePaste.Contains(in.x,in.y))){
                pending_.kind=ActionKind::pasteInvite;
                return true;
            }
            return false;
        }

        // Member list & chat scroll
        const int totalMem=d.panel ? d.panel->shown : 0;
        const int maxMemTop=totalMem>kMembersShown ? totalMem-kMembersShown : 0;
        if(in.wheel && in.pointer && geo::kLeftPanel.Contains(in.x,in.y))
            memTop_=detail::Clamp(memTop_-in.wheel,0,maxMemTop);
        if(press[kUp] || press[kKeyW])memTop_=detail::Clamp(memTop_-1,0,maxMemTop);
        if(press[kDown] || press[kKeyS])memTop_=detail::Clamp(memTop_+1,0,maxMemTop);

        const int maxChatTop=d.chatCount>kChatShown ? d.chatCount-kChatShown : 0;
        if(in.wheel && in.pointer && geo::kChatCard.Contains(in.x,in.y))
            chatTop_=detail::Clamp(chatTop_-in.wheel,0,maxChatTop);
        else if(chatTop_>maxChatTop)chatTop_=maxChatTop;

        if(press[kMouseLeft] && in.pointer){
            const float x=in.x, y=in.y;
            if(geo::kBtnCopy.Contains(x,y)){pending_.kind=ActionKind::copyInvite;return true;}
            if(geo::kBtnPaste.Contains(x,y)){pending_.kind=ActionKind::pasteInvite;return true;}
            if(geo::kBtnMap.Contains(x,y)){pending_.kind=ActionKind::gotoMap;return true;}
            if(d.host && geo::kBtnSettings.Contains(x,y)){pending_.kind=ActionKind::openSettings;return true;}
            if(d.host && geo::kBtnPack.Contains(x,y)){pending_.kind=ActionKind::openPack;return true;}
            if(d.leaveReady && geo::kBtnLeave.Contains(x,y)){pending_.kind=ActionKind::leaveRoom;return true;}
            if(d.hasRoomOffer && geo::kBtnAcceptOffer.Contains(x,y)){pending_.kind=ActionKind::acceptPreset;return true;}
            if(geo::kBtnSharePreset.Contains(x,y)){pending_.kind=ActionKind::sharePreset;return true;}
            if(d.chatReady && geo::kChatInput.Contains(x,y)){typingChat_=true;return true;}
            if(d.chatReady && geo::kBtnSendChat.Contains(x,y)){
                if(chatBuf_[0]){
                    pending_.kind=ActionKind::sendChat;
                    CopyText(pending_.chatText,kTextMost,chatBuf_);
                    chatBuf_[0]=0;
                }else typingChat_=true;
                return true;
            }
            // Host member kick button
            if(d.host && d.kickReady && d.panel){
                for(int v=0;v<kMembersShown && memTop_+v<d.panel->shown;++v){
                    const int idx=memTop_+v;
                    if(!d.panel->row[idx].self && geo::KickBtn(v).Contains(x,y)){
                        pending_.kind=ActionKind::kickMember;
                        pending_.memberIndex=idx;
                        return true;
                    }
                }
            }
            // Inline PvP controls
            if(d.host && geo::kBtnPvpToggle.Contains(x,y)){
                pending_.kind=ActionKind::pvpChange;
                pending_.pvp.change=roompvp::Change::mode;
                pending_.pvp.enabled=!d.pvp.settings.enabled;
                return true;
            }
            if(d.pvp.settings.enabled){
                if(d.host){
                    for(int i=0;i<pm::kPresetCount;++i)
                        if(geo::PvpPresetBtn(i).Contains(x,y)){
                            pending_.kind=ActionKind::pvpChange;
                            pending_.pvp.change=roompvp::Change::preset;
                            pending_.pvp.preset=i;
                            return true;
                        }
                    if(d.pvp.settings.relations.preset==static_cast<std::uint8_t>(pm::Preset::custom)){
                        for(int r=0;r<pm::kFactionCount;++r)
                            for(int c=0;c<pm::kFactionCount;++c){
                                if(r==c)continue;
                                if(geo::PvpMatrixCell(r,c).Contains(x,y)){
                                    const int cur=d.pvp.settings.relations.rel[r][c];
                                    pending_.kind=ActionKind::pvpChange;
                                    pending_.pvp.change=roompvp::Change::relation;
                                    pending_.pvp.fA=r;pending_.pvp.fB=c;
                                    pending_.pvp.rel=(cur==static_cast<int>(pm::kFriend)) ? static_cast<int>(pm::kEnemy)
                                                                                          : static_cast<int>(pm::kFriend);
                                    return true;
                                }
                            }
                    }
                }
                for(int f=0;f<pm::kFactionCount;++f)
                    if(geo::PvpFactionBtn(f).Contains(x,y)){
                        pending_.kind=ActionKind::pvpChange;
                        pending_.pvp.change=roompvp::Change::pick;
                        pending_.pvp.pick=roompvp::WithFaction(d.pvp.mine,f);
                        return true;
                    }
                for(int r=0;r<pm::kRoleCount;++r)
                    if(pm::RoleAllowed(d.pvp.mine.faction,r) && geo::PvpRoleBtn(r).Contains(x,y)){
                        pending_.kind=ActionKind::pvpChange;
                        pending_.pvp.change=roompvp::Change::pick;
                        pending_.pvp.pick=roompvp::WithRole(d.pvp.mine,r);
                        return true;
                    }
                if(d.pvp.mine.role==static_cast<std::uint8_t>(pm::Role::unit) && geo::kBtnPvpUnit.Contains(x,y)){
                    const auto side=pm::kFactions[d.pvp.mine.faction].side;
                    int next=d.pvp.mine.unit;
                    for(int step=1;step<=debugspawn::kEntryCount;++step){
                        const int cand=(d.pvp.mine.unit+step)%debugspawn::kEntryCount;
                        if(pvp_units::Playable(cand,side)){next=cand;break;}
                    }
                    pm::Pick p=d.pvp.mine;p.unit=static_cast<std::uint16_t>(next);
                    pending_.kind=ActionKind::pvpChange;
                    pending_.pvp.change=roompvp::Change::pick;
                    pending_.pvp.pick=p;
                    return true;
                }
            }
            return true;   // consume left click inside room workspace
        }
        return false;
    }

    int Hints(uichrome::Key* out,int most) const noexcept override {
        using uichrome::Caps;
        const bool offline=!data_ || !data_->online;
        const uichrome::Key keys[5]={
            Caps(EDF_TR(L"切换工作台"),L"LB",L"RB",L"Q",L"E"),
            Caps(offline ? EDF_TR(L"粘贴房间码加入") : EDF_TR(L"操作 / 聊天"),L"A",nullptr,L"Enter",nullptr),
            Caps(EDF_TR(L"方案管理"),L"Y",nullptr,L"F",nullptr),
            Caps(EDF_TR(L"复制 / 粘贴房间码"),nullptr,nullptr,L"Ctrl+Shift+C",L"V"),
            Caps(EDF_TR(L"关闭终端"),L"B",nullptr,L"Esc",nullptr,true),
        };
        int n=0;
        for(int i=0;i<5 && n<most;++i)out[n++]=keys[i];
        return n;
    }

    void Build(Layer* base) const noexcept override {
        Layer& b=*base;
        if(!data_ || !data_->online){
            skin::PanelSolid(&b.quads,geo::kOfflineCard);
            b.Say(EDF_TR(L"离线总部 · 快速加入联机房间"),960,300,32,skin::kText,Align::centre,true,780);
            b.SayWrapped(EDF_TR(L"无需退出整备，直接粘贴房间邀请码（AF42-...）、直连码（AFD42-...）或 Steam 邀请链接即可一键进房。"
                         L"版本、任务包与地形破坏数据将在进房前自动校验。"),
                         600,360,22,skin::kTextDim,720,30,3);
            skin::Pill(&b.quads,geo::kOfflinePaste,uiskin::State::focus,true);
            b.Say(EDF_TR(L"粘贴房间码 / 直连码加入 (Ctrl+Shift+V)"),960,468,26,skin::kText,Align::centre,true,450);
            return;
        }
        const Data& d=*data_;
        // ---- Left column: Room header + Share/Join + Scrollable 64-member list ----
        skin::PanelSolid(&b.quads,geo::kLeftPanel);
        const wchar_t* rname=d.roomName[0] ? d.roomName : EDF_TR(L"联机作战房间");
        b.Say(rname,64,122,26,skin::kText,Align::left,true,460);
        wchar_t meta[kTextMost]{};
        _snwprintf_s(meta,_TRUNCATE,EDF_TR(L"协议 AF v%d · %ls%ls"),d.protocol,d.packName[0] ? d.packName : L"EDF6",
                     d.hasPassword ? EDF_TR(L" · 有密码") : L"");
        b.Say(meta,64,158,19,skin::kTextDim,Align::left,false,460);
        skin::Pill(&b.quads,geo::kBtnCopy,uiskin::State::focus,true);
        b.Say(EDF_TR(L"复制邀请/直连码"),(geo::kBtnCopy.x0+geo::kBtnCopy.x1)/2,geo::kBtnCopy.y0+8,19,skin::kText,Align::centre,true,210);
        skin::Pill(&b.quads,geo::kBtnPaste,uiskin::State::normal);
        b.Say(EDF_TR(L"粘贴码进其他房"),(geo::kBtnPaste.x0+geo::kBtnPaste.x1)/2,geo::kBtnPaste.y0+8,19,skin::kText,Align::centre,false,210);
        if(d.panel){
            b.Say(d.panel->membersHead,64,246,22,skin::kText,Align::left,true,460);
            for(int v=0;v<kMembersShown && memTop_+v<d.panel->shown;++v){
                const int i=memTop_+v;
                const rv::Row& r=d.panel->row[i];
                const skin::Rect rc=geo::MemRow(v);
                skin::Cell(&b.quads,rc);
                if(r.self){
                    b.quads.Box(skin::Rect{rc.x0,rc.y0,rc.x1,rc.y0+2},skin::kCursor);
                    b.quads.Box(skin::Rect{rc.x0,rc.y1-2,rc.x1,rc.y1},skin::kCursor);
                    b.quads.Box(skin::Rect{rc.x0,rc.y0,rc.x0+3,rc.y1},skin::kCursor);
                }
                b.quads.Box(skin::Rect{rc.x0+14,rc.y0+28,rc.x0+26,rc.y0+40},rv::DotColour(r.dot));
                const float textW=d.host && d.kickReady && !r.self ? rc.W()-124 : rc.W()-48;
                b.Say(r.name,rc.x0+38,rc.y0+8,22,skin::kText,Align::left,true,textW);
                b.Say(r.detail,rc.x0+38,rc.y0+38,18,r.dot==rv::Dot::warn ? kStatusWarn : skin::kTextDim,Align::left,false,textW);
                if(d.host && d.kickReady && !r.self){
                    const skin::Rect kb=geo::KickBtn(v);
                    skin::Pill(&b.quads,kb,uiskin::State::normal);
                    b.Say(EDF_TR(L"踢出"),(kb.x0+kb.x1)/2,kb.y0+7,18,kStatusWarn,Align::centre,true,64);
                }
            }
            if(memTop_>0)b.Say(L"\x25B2",294,254,16,skin::kTextDim,Align::centre);
            if(memTop_+kMembersShown<d.panel->shown)b.Say(L"\x25BC",294,966,16,skin::kTextDim,Align::centre);
        }

        // ---- Center column: Mission card + Inline PvP + Full Wrapped Host Rules ----
        skin::PanelSolid(&b.quads,geo::kMissionCard);
        b.Say(EDF_TR(L"当前任务"),580,120,18,skin::kTextDim,Align::left,false,420);
        b.Say(d.missionTitle[0] ? d.missionTitle : EDF_TR(L"（未选择任务）"),580,144,26,skin::kText,Align::left,true,460);
        wchar_t mSub[kTextMost]{};
        _snwprintf_s(mSub,_TRUNCATE,L"%ls%ls%ls",d.missionDifficulty,
                     d.armorLimit ? EDF_TR(L" · 护甲限制") : L"",d.weaponLimit ? EDF_TR(L" · 武器限制") : L"");
        b.Say(mSub,580,180,18,skin::kTextDim,Align::left,false,320);
        skin::Pill(&b.quads,geo::kBtnMap,uiskin::State::focus,true);
        b.Say(d.host ? EDF_TR(L"去地图换关 ▶") : EDF_TR(L"在地图查看 ▶"),(geo::kBtnMap.x0+geo::kBtnMap.x1)/2,geo::kBtnMap.y0+8,20,skin::kText,Align::centre,true,190);
        if(d.host){
            skin::Pill(&b.quads,geo::kBtnSettings,uiskin::State::normal);
            b.Say(EDF_TR(L"房间设置"),(geo::kBtnSettings.x0+geo::kBtnSettings.x1)/2,geo::kBtnSettings.y0+7,18,skin::kText,Align::centre,false,150);
            skin::Pill(&b.quads,geo::kBtnPack,uiskin::State::normal);
            b.Say(EDF_TR(L"切换任务包"),(geo::kBtnPack.x0+geo::kBtnPack.x1)/2,geo::kBtnPack.y0+7,18,skin::kText,Align::centre,false,150);
        }

        // Inline PvP Panel
        skin::PanelSolid(&b.quads,geo::kPvpCard);
        b.Say(EDF_TR(L"对战模式 (PvP)"),580,256,24,skin::kText,Align::left,true,300);
        if(d.host){
            skin::Pill(&b.quads,geo::kBtnPvpToggle,d.pvp.settings.enabled ? uiskin::State::press : uiskin::State::normal,d.pvp.settings.enabled);
            b.Say(d.pvp.settings.enabled ? EDF_TR(L"对战：已开启") : EDF_TR(L"对战：已关闭"),
                  (geo::kBtnPvpToggle.x0+geo::kBtnPvpToggle.x1)/2,geo::kBtnPvpToggle.y0+8,19,skin::kText,Align::centre,true,160);
        }else{
            b.Say(d.pvp.settings.enabled ? EDF_TR(L"开房者已开启对战") : EDF_TR(L"合作模式（未开启对战）"),1264,260,19,skin::kTextDim,Align::right,false,320);
        }
        if(d.pvp.settings.enabled){
            for(int i=0;i<pm::kPresetCount;++i){
                const skin::Rect pr=geo::PvpPresetBtn(i);
                const bool on=d.pvp.settings.relations.preset==static_cast<std::uint8_t>(i);
                skin::Pill(&b.quads,pr,on ? uiskin::State::focus : uiskin::State::normal,on);
                b.Say(hudtext::Tr(roompvp::PresetText(i)),(pr.x0+pr.x1)/2,pr.y0+7,17,skin::TextOn(on),Align::centre,on,pr.W()-8);
            }
            b.Say(EDF_TR(L"我的阵营"),580,354,18,skin::kTextDim,Align::left,false,200);
            for(int f=0;f<pm::kFactionCount;++f){
                const skin::Rect fr=geo::PvpFactionBtn(f);
                const bool on=d.pvp.mine.faction==static_cast<std::uint8_t>(f);
                skin::Pill(&b.quads,fr,on ? uiskin::State::focus : uiskin::State::normal,on);
                b.quads.Box(skin::Rect{fr.x0+2,fr.y0+2,fr.x0+7,fr.y1-2},pm::kFactions[f].color);
                b.Say(hudtext::Tr(roompvp::FactionText(f)),(fr.x0+fr.x1)/2+2,fr.y0+7,16,skin::TextOn(on),Align::centre,on,fr.W()-10);
            }
            b.Say(EDF_TR(L"我的身份"),580,428,18,skin::kTextDim,Align::left,false,200);
            for(int r=0;r<pm::kRoleCount;++r){
                const skin::Rect rr=geo::PvpRoleBtn(r);
                const bool ok=pm::RoleAllowed(d.pvp.mine.faction,r);
                const bool on=d.pvp.mine.role==static_cast<std::uint8_t>(r);
                skin::Pill(&b.quads,rr,!ok ? uiskin::State::disable : on ? uiskin::State::focus : uiskin::State::normal,on);
                b.Say(hudtext::Tr(roompvp::RoleText(r)),(rr.x0+rr.x1)/2,rr.y0+7,18,ok ? skin::TextOn(on) : skin::kTextDim,Align::centre,on,rr.W()-8);
            }
            if(d.pvp.mine.role==static_cast<std::uint8_t>(pm::Role::unit)){
                skin::Pill(&b.quads,geo::kBtnPvpUnit,uiskin::State::focus,true);
                b.Say(roompvp::UnitText(d.pvp.mine),(geo::kBtnPvpUnit.x0+geo::kBtnPvpUnit.x1)/2,geo::kBtnPvpUnit.y0+7,18,skin::kText,Align::centre,true,geo::kBtnPvpUnit.W()-12);
            }
            if(d.pvp.settings.relations.preset==static_cast<std::uint8_t>(pm::Preset::custom)){
                b.Say(EDF_TR(L"自定义阵营关系（点击切换 同盟 / 敌对）"),580,502,17,skin::kTextDim,Align::left,false,520);
                for(int r=0;r<pm::kFactionCount;++r){
                    const skin::Rect row0=geo::PvpMatrixCell(r,0);
                    b.Say(hudtext::Tr(roompvp::FactionText(r)),668,row0.y0+2,15,pm::kFactions[r].color,Align::right,false,86);
                    for(int c=0;c<pm::kFactionCount;++c){
                        const skin::Rect mc=geo::PvpMatrixCell(r,c);
                        if(r==c){b.quads.Box(mc,0x40FFFFFFu);continue;}
                        const bool ally=d.pvp.settings.relations.rel[r][c]==pm::kFriend;
                        b.quads.Box(mc,ally ? 0xAA1C6B38u : 0xAA8C2626u);
                        b.Say(ally ? EDF_TR(L"盟") : EDF_TR(L"敌"),(mc.x0+mc.x1)/2,mc.y0+3,15,skin::kText,Align::centre,true,mc.W()-4);
                    }
                }
            }else{
                // Show members' PvP picks summary
                b.Say(EDF_TR(L"全员对战编排"),580,508,18,skin::kTextDim,Align::left,false,300);
                for(int i=0;i<d.pvp.count && i<6;++i){
                    wchar_t line[kTextMost]{};
                    roompvp::MemberLine(d.pvp.lines[i],line,kTextMost);
                    b.Say(line,580,538+30.f*static_cast<float>(i),19,skin::kText,Align::left,false,680);
                }
            }
        }else{
            b.SayWrapped(EDF_TR(L"当前为合作模式。开房者可在此直接开启对战并配置阵营、身份（士兵/指挥官/操控单位）与自定义阵营关系矩阵，无需跳出原版弹窗。"),
                         580,316,20,skin::kTextDim,680,28,4);
        }

        // Full Wrapped Host Rules Panel (never truncated at 64 chars!)
        skin::PanelSolid(&b.quads,geo::kRulesCard);
        if(d.panel){
            b.Say(d.panel->rulesHead,580,770,22,skin::kText,Align::left,true,680);
            b.SayWrapped(d.panel->rules,580,804,19,skin::kText,680,25,5);
            b.SayWrapped(d.panel->rulesNote,580,938,17,skin::kTextDim,680,22,2);
        }

        // ---- Right column: Start Gate + Room Preset Share + Native Chat & Leave ----
        skin::PanelSolid(&b.quads,geo::kStartCard);
        if(d.panel){
            b.Say(d.panel->startHead,1320,122,22,skin::kText,Align::left,true,530);
            b.SayWrapped(d.panel->startRule,1320,152,17,skin::kTextDim,530,22,2);
            float y=200;
            for(int i=0;i<d.panel->needs && y<344;++i){
                const std::uint32_t col=d.panel->go && i==0 ? rv::kDotReady : d.panel->needWarn[i] ? kStatusWarn : skin::kText;
                const int emitted=b.SayWrapped(d.panel->need[i],1320,y,18,col,530,24,2,d.panel->go && i==0);
                y+=24.f*static_cast<float>(emitted>0 ? emitted : 1)+6.f;
            }
        }

        skin::PanelSolid(&b.quads,geo::kShareCard);
        b.Say(EDF_TR(L"房间方案互传"),1320,388,22,skin::kText,Align::left,true,530);
        if(d.hasRoomOffer){
            wchar_t offerLine[kTextMost]{};
            _snwprintf_s(offerLine,_TRUNCATE,EDF_TR(L"队友分享了方案：%ls"),d.roomOfferName[0] ? d.roomOfferName : EDF_TR(L"（未命名）"));
            b.Say(offerLine,1320,418,18,rv::kDotReady,Align::left,true,530);
            skin::Pill(&b.quads,geo::kBtnAcceptOffer,uiskin::State::focus,true);
            b.Say(EDF_TR(L"收下并新增到我的方案"),(geo::kBtnAcceptOffer.x0+geo::kBtnAcceptOffer.x1)/2,geo::kBtnAcceptOffer.y0+7,18,skin::kText,Align::centre,true,500);
        }else{
            b.Say(EDF_TR(L"暂无队友分享新方案"),1320,432,18,skin::kTextDim,Align::left,false,530);
        }
        skin::Pill(&b.quads,geo::kBtnSharePreset,uiskin::State::normal);
        b.Say(EDF_TR(L"分享当前方案给全房队友"),(geo::kBtnSharePreset.x0+geo::kBtnSharePreset.x1)/2,geo::kBtnSharePreset.y0+6,18,skin::kText,Align::centre,false,500);

        // Native Room Chat + Leave Room
        skin::PanelSolid(&b.quads,geo::kChatCard);
        b.Say(EDF_TR(L"房间聊天（原生同步）"),1320,564,22,skin::kText,Align::left,true,380);
        if(d.leaveReady){
            skin::Pill(&b.quads,geo::kBtnLeave,uiskin::State::normal);
            b.Say(EDF_TR(L"退出房间"),(geo::kBtnLeave.x0+geo::kBtnLeave.x1)/2,geo::kBtnLeave.y0+5,18,kStatusWarn,Align::centre,true,110);
        }
        float cy=604;
        if(d.chatCount<=0){
            b.Say(EDF_TR(L"暂无聊天消息 · 点击下方输入框直接发言"),1320,cy,18,skin::kTextDim,Align::left,false,530);
        }else{
            const int start=d.chatCount>kChatShown ? (d.chatCount-kChatShown-chatTop_) : 0;
            const int first=start<0 ? 0 : start;
            for(int i=first;i<d.chatCount && cy<916;++i){
                wchar_t msg[kTextMost]{};
                if(d.chat[i].sender[0])_snwprintf_s(msg,_TRUNCATE,L"%ls: %ls",d.chat[i].sender,d.chat[i].text);
                else CopyText(msg,kTextMost,d.chat[i].text);
                const int rows=b.SayWrapped(msg,1320,cy,18,skin::kText,530,22,2);
                cy+=22.f*static_cast<float>(rows>0 ? rows : 1)+6.f;
            }
        }
        skin::Cell(&b.quads,geo::kChatInput);
        if(typingChat_)skin::Cursor(&b.quads,geo::kChatInput);
        wchar_t chatShown[kTextMost]{};
        if(chatBuf_[0] || typingChat_){
            CopyText(chatShown,kTextMost-1,chatBuf_);
            if(typingChat_)armory::detail::AppendChar(chatShown,L'_');
            b.Say(chatShown,geo::kChatInput.x0+12,geo::kChatInput.y0+10,19,skin::kText,Align::left,false,geo::kChatInput.W()-24);
        }else{
            b.Say(d.chatReady ? EDF_TR(L"点击输入聊天内容，回车直接发送…") : EDF_TR(L"聊天接口未就绪"),
                  geo::kChatInput.x0+12,geo::kChatInput.y0+10,18,skin::kTextDim,Align::left,false,geo::kChatInput.W()-24);
        }
        skin::Pill(&b.quads,geo::kBtnSendChat,typingChat_ ? uiskin::State::focus : uiskin::State::normal,typingChat_);
        b.Say(EDF_TR(L"发送"),(geo::kBtnSendChat.x0+geo::kBtnSendChat.x1)/2,geo::kBtnSendChat.y0+9,19,skin::kText,Align::centre,true,76);
    }

private:
    const Data* data_=nullptr;
    int memTop_=0, chatTop_=0;
    bool typingChat_=false;
    wchar_t chatBuf_[kTextMost]{};
    Action pending_{};
};

}  // namespace crew::armory::roomws
