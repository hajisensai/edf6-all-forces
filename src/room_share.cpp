// One-key room sharing, the game side (room_share.h; docs/notes/room-share.md). The game keeps a Steam lobby beside the EOS
// room (the host's 0x7435C0 creates it, a guest joins it before the EOS lobby: 0x743740): its id is the Steam session's
// +0x1580 (*(EDF+0x20B2AC8), read by the game through 0x784D60). A join is handed to the game's own
// GameLobbyJoinRequested_t handler (0x7C5DD0, registered by steam_Invitation's ctor 0x7C5640: callback 333, its Run
// slot `lea rax,[rip+0x710]` at 0x7C56B9): from there the game does what it does for an invite accepted in Steam (the
// invitation 0x20B3758 takes the lobby, Invitation::Search 0x709420 finds its EOS room, mod_room.cpp JoinRoom checks
// it). The game has no +connect_lobby of its own (no such string in EDF.dll): that is read here.
#include "room_share.h"
#include "room_share_logic.h"
#include "mod_room.h"
#include "room_dialog.h"
#include "map.h"
#include "hudtext.h"
#include "edf/input_source.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace crew::roomshare {
namespace {

constexpr unsigned kSessionGlobal=0x20B2AC8;     // the Steam session (Network's)
constexpr unsigned kSessionLobby=0x1580;         // its current Steam lobby (CSteamID)
constexpr unsigned kInvitationGlobal=0x20B3758;  // steam_Invitation (singleton; null before its ctor)
constexpr unsigned kJoinRequested=0x7C5DD0;      // its GameLobbyJoinRequested_t handler (CCallback::Run)
constexpr unsigned kInvitationPending=0x8;       // byte: an invitation is being looked up (a second one is dropped)

// 0x784D60: the session's lobby getter, `mov rax,[rcx+0x1580]; mov [rdx],rax; mov rax,rdx; ret`.
constexpr unsigned char kLobbyGetter[]={0x48,0x8B,0x81,0x80,0x15,0x00,0x00,0x48,0x89,0x02,0x48,0x8B,0xC2,0xC3};
// 0x742D24: the host's room creation reading the lobby: `mov rcx,[rip→0x20B2AC8]; call 0x784D60`.
constexpr unsigned char kLobbyRead[]={0x48,0x8B,0x0D,0x9D,0xFD,0x96,0x01,0xE8,0x30,0x20,0x04,0x00};
// 0x7C5DD0: `mov r10,[rip→0x20B3758]; mov r9,rdx; test r10,r10; je ret` (the singleton, the parameter in rdx).
constexpr unsigned char kHandlerHead[]={0x4C,0x8B,0x15,0x81,0xD9,0x8E,0x01,0x4C,0x8B,0xCA,0x4D,0x85,0xD2,0x0F,0x84,0x20,0x01,0x00,0x00};
// 0x7C56B9 in steam_Invitation's ctor: the callback's handler is 0x7C5DD0 (`lea rax,[rip+0x710]`).
constexpr unsigned char kHandlerTaken[]={0x48,0x8D,0x05,0x10,0x07,0x00,0x00};

struct Sig { unsigned rva; const unsigned char* bytes; std::size_t size; };
constexpr Sig kSigs[]={
    {0x784D60,kLobbyGetter,sizeof(kLobbyGetter)},
    {0x742D24,kLobbyRead,sizeof(kLobbyRead)},
    {kJoinRequested,kHandlerHead,sizeof(kHandlerHead)},
    {0x7C56B9,kHandlerTaken,sizeof(kHandlerTaken)},
};

// GameLobbyJoinRequested_t as Steam hands it to the handler.
struct JoinRequest { std::uint64_t lobby; std::uint64_t friendId; };
using JoinHandlerFn=void(__fastcall*)(void* callback,JoinRequest* request);

// EDF6Coop's direct-link invite exports (its eos_hooks.cpp): the addresses an invite to the current room names,
// and the invite's addresses handed to its AutoJoin, dialled first in the room the game enters next.
using ShareAddressesFn=std::uint32_t(__cdecl*)(char* out,std::uint32_t size);
using JoinAddressesFn=std::uint32_t(__cdecl*)(const char* addresses);

bool ready=false;
bool held=false;            // Ctrl+Shift+C / V down last frame (one action per press)
bool commandLineDone=false; // +connect_lobby looked at (once a run)
nativedialog::Handle dialog{};
std::uint64_t pendingLobby=0;   // the lobby the open 加入 dialog asks about
char pendingDirect[kDirectSize]{};   // and the host addresses its invite named ("" none)
wchar_t dialogTitle[320]{};

struct Text { const wchar_t* t[4]; };
const wchar_t* Say(const Text& x) noexcept {
    const int l=static_cast<int>(hudtext::InUse());
    return x.t[l>=0 && l<4 ? l : 0];
}
constexpr Text kCopied{{L"Room invite copied (%ls). Send it; they press Ctrl+Shift+V to join.",
    L"房间邀请已复制（%ls）。发给朋友，对方按 Ctrl+Shift+V 加入。",
    L"房間邀請已複製（%ls）。發給朋友，對方按 Ctrl+Shift+V 加入。",
    L"ルーム招待をコピーしました（%ls）。相手は Ctrl+Shift+V で参加。"}};
constexpr Text kNoRoom{{L"Not in an online room: no invite to copy.",L"不在联机房间里，没有可复制的邀请。",
    L"不在連線房間裡，沒有可複製的邀請。",L"オンラインルームにいないため、招待をコピーできません。"}};
constexpr Text kNoSteamId{{L"Your Steam ID could not be read: the invite was not copied.",L"读不到本机的 Steam ID，邀请未复制。",
    L"讀不到本機的 Steam ID，邀請未複製。",L"Steam ID を読めないため、招待をコピーできませんでした。"}};
constexpr Text kNoClipboard{{L"The clipboard could not be used.",L"无法使用剪贴板。",L"無法使用剪貼簿。",L"クリップボードを使えません。"}};
constexpr Text kCopiedDirect{{L"Room invite copied (%ls, direct link %hs). Send it; they press Ctrl+Shift+V to join.",
    L"房间邀请已复制（%ls，直连 %hs）。发给朋友，对方按 Ctrl+Shift+V 加入。",
    L"房間邀請已複製（%ls，直連 %hs）。發給朋友，對方按 Ctrl+Shift+V 加入。",
    L"ルーム招待をコピーしました（%ls、直結 %hs）。相手は Ctrl+Shift+V で参加。"}};
constexpr Text kAskJoin{{L"Join room %ls?",L"加入房间 %ls？",L"加入房間 %ls？",L"ルーム %ls に参加しますか？"}};
constexpr Text kAskJoinDirect{{L"Join room %ls (direct link to %hs first)?",L"加入房间 %ls（先直连 %hs）？",
    L"加入房間 %ls（先直連 %hs）？",L"ルーム %ls に参加しますか（まず %hs に直結）？"}};
constexpr Text kAddressOnly{{L"Host addresses but no room code: a direct link joins through the room. Paste the whole invite (Ctrl+Shift+C in the host's room).",
    L"只有房主地址、没有房间码：直连也要先进房间。请粘贴完整的邀请（在房主的房间里按 Ctrl+Shift+C）。",
    L"只有房主位址、沒有房間碼：直連也要先進房間。請貼上完整的邀請（在房主的房間裡按 Ctrl+Shift+C）。",
    L"ホストのアドレスだけでルームコードがありません。直結も入室が先です。招待全体を貼り付けてください（ホストの部屋で Ctrl+Shift+C）。"}};
constexpr Text kNothing{{L"No room code or Steam room link on the clipboard.",L"剪贴板里没有房间码或 Steam 房间链接。",
    L"剪貼簿裡沒有房間碼或 Steam 房間連結。",L"クリップボードにルームコードも Steam ルームリンクもありません。"}};
constexpr Text kOtherProtocol{{L"This room needs All Forces room protocol %d; this game has %d. Install the host's version.",
    L"这个房间需要全军出击房间协议 %d，本机是 %d：请装与房主相同的版本。",
    L"這個房間需要全軍出擊房間協定 %d，本機是 %d：請裝與房主相同的版本。",
    L"このルームには All Forces ルームプロトコル %d が必要です（本機は %d）。ホストと同じ版を入れてください。"}};
constexpr Text kOtherApp{{L"That Steam room link is for another game.",L"这是别的游戏的 Steam 房间链接。",
    L"這是別的遊戲的 Steam 房間連結。",L"別のゲームの Steam ルームリンクです。"}};
constexpr Text kBadCheck{{L"The room code does not check out (mistyped?).",L"房间码校验不对（可能抄错了）。",
    L"房間碼校驗不對（可能抄錯了）。",L"ルームコードが正しくありません（入力ミス？）。"}};
constexpr Text kSameRoom{{L"You are already in this room.",L"已经在这个房间里了。",L"已經在這個房間裡了。",L"すでにこのルームにいます。"}};
constexpr Text kNotReady{{L"The game's Steam invites are not ready: not joined.",L"游戏的 Steam 邀请还没就绪，未加入。",
    L"遊戲的 Steam 邀請還沒就緒，未加入。",L"ゲームの Steam 招待が準備できていないため、参加しませんでした。"}};
constexpr Text kJoin{{L"Join",L"加入",L"加入",L"参加"}};
constexpr Text kCancel{{L"Cancel",L"取消",L"取消",L"キャンセル"}};
constexpr Text kOk{{L"OK",L"确定",L"確定",L"OK"}};

constexpr std::uint64_t kIdJoin=1,kIdClose=2;

bool KeyDown(int vk) noexcept { return !MapHoldsKeys() && (edf::AsyncKey(vk)&0x8000)!=0; }  // gives way to the map

std::uint64_t CurrentLobby() noexcept {
    std::uint64_t lobby=0;
    __try {
        const unsigned char* session=*reinterpret_cast<unsigned char* const*>(image+kSessionGlobal);
        if(session)lobby=*reinterpret_cast<const std::uint64_t*>(session+kSessionLobby);
    } __except(EXCEPTION_EXECUTE_HANDLER){lobby=0;}
    return IsLobby(lobby) ? lobby : 0;
}

// This player's SteamID through steam_api64's flat interface (as EDF6Coop's identity.cpp reads it); 0 unknown.
std::uint64_t MySteamId() noexcept {
    const HMODULE steam=GetModuleHandleW(L"steam_api64.dll");
    if(!steam)return 0;
    using UserFn=std::int32_t(__cdecl*)();
    using FindFn=void*(__cdecl*)(std::int32_t,const char*);
    using IdFn=std::uint64_t(__cdecl*)(void*);
    const auto user=reinterpret_cast<UserFn>(GetProcAddress(steam,"SteamAPI_GetHSteamUser"));
    const auto find=reinterpret_cast<FindFn>(GetProcAddress(steam,"SteamInternal_FindOrCreateUserInterface"));
    const auto id=reinterpret_cast<IdFn>(GetProcAddress(steam,"SteamAPI_ISteamUser_GetSteamID"));
    if(!user || !find || !id)return 0;
    std::uint64_t me=0;
    __try {
        const std::int32_t h=user();
        void* const iface=h ? find(h,"SteamUser023") : nullptr;
        if(iface)me=id(iface);
    } __except(EXCEPTION_EXECUTE_HANDLER){me=0;}
    return IsPlayer(me) ? me : 0;
}

FARPROC CoopExport(const char* name) noexcept {
    const HMODULE coop=GetModuleHandleW(L"EDF6Coop.dll");
    return coop ? GetProcAddress(coop,name) : nullptr;
}

// The direct-link addresses an invite to the room we are in names (EDF6Coop_DirectShareAddresses) into `out`
// (kDirectSize); false when there are none (no direct link in this room) or EDF6Coop has no such export.
bool ShareAddresses(char* out) noexcept {
    out[0]=0;
    const auto share=reinterpret_cast<ShareAddressesFn>(CoopExport("EDF6Coop_DirectShareAddresses"));
    if(!share) {
        static bool told=false;
        if(!told){told=true;Log("ROOMSHARE EDF6Coop has no EDF6Coop_DirectShareAddresses (not loaded or older than the direct-link invite): invites carry no direct addresses");}
        return false;
    }
    return share(out,static_cast<std::uint32_t>(kDirectSize))>0;
}

bool PutClipboard(const wchar_t* text) noexcept {
    const std::size_t bytes=(std::wcslen(text)+1)*sizeof(wchar_t);
    if(!OpenClipboard(edf::ForegroundWindow()))return false;
    bool ok=false;
    if(EmptyClipboard()) {
        if(HGLOBAL g=GlobalAlloc(GMEM_MOVEABLE,bytes)) {
            if(void* p=GlobalLock(g)) {
                std::memcpy(p,text,bytes);
                GlobalUnlock(g);
                ok=SetClipboardData(CF_UNICODETEXT,g)!=nullptr;
            }
            if(!ok)GlobalFree(g);   // the clipboard owns it only once SetClipboardData took it
        }
    }
    CloseClipboard();
    return ok;
}

// The clipboard's text (at most size-1 characters); false when it has none.
bool ReadClipboard(wchar_t* out,std::size_t size) noexcept {
    out[0]=0;
    if(!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(edf::ForegroundWindow()))return false;
    bool ok=false;
    if(HANDLE g=GetClipboardData(CF_UNICODETEXT)) {
        if(const auto* p=static_cast<const wchar_t*>(GlobalLock(g))) {
            const std::size_t most=GlobalSize(g)/sizeof(wchar_t);
            std::size_t n=0;
            while(n+1<size && n<most && p[n]){out[n]=p[n];++n;}
            out[n]=0;
            GlobalUnlock(g);
            ok=n>0;
        }
    }
    CloseClipboard();
    return ok;
}

void Show(const wchar_t* title,bool ask) noexcept {
    if(dialog.object){nativedialog::CloseDialog(dialog);}
    wcsncpy_s(dialogTitle,title,_TRUNCATE);
    nativedialog::Button buttons[2];
    int n=0;
    if(ask){buttons[n++]={Say(kJoin),kIdJoin};buttons[n++]={Say(kCancel),kIdClose};}
    else buttons[n++]={Say(kOk),kIdClose};
    if(!nativedialog::NativeDialogReady() || !nativedialog::OpenDialog(dialogTitle,buttons,n,0,&dialog)) {
        dialog=nativedialog::Handle{};
        if(ask)pendingLobby=0;
        Log("ROOMSHARE the game's dialog did not open (ready=%d): %ls",nativedialog::NativeDialogReady(),title);
    }
}

// The game's own GameLobbyJoinRequested_t handler, as Steam calls it for an invite accepted in its overlay / friends
// list; once it took the lobby, the invite's host addresses `direct` ("" none) go to EDF6Coop's AutoJoin, dialled
// first in the room the game enters next (EDF6Coop_DirectJoinAddresses; it checks who answers as for any address).
bool Join(std::uint64_t lobby,const char* from,const char* direct="") noexcept {
    const std::uint64_t me=MySteamId();
    bool done=false;
    int pending=-1;
    __try {
        const unsigned char* invitation=*reinterpret_cast<unsigned char* const*>(image+kInvitationGlobal);
        if(invitation && me) {
            pending=invitation[kInvitationPending];
            JoinRequest request{lobby,me};
            reinterpret_cast<JoinHandlerFn>(image+kJoinRequested)(nullptr,&request);
            done=true;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){done=false;}
    Log("ROOMSHARE join lobby %llu (%s): handed to the game's invitation=%d (steam id %s, an invitation already pending=%d)",
        static_cast<unsigned long long>(lobby),from,done,me ? "read" : "unreadable",pending);
    if(done && direct && *direct) {
        const auto join=reinterpret_cast<JoinAddressesFn>(CoopExport("EDF6Coop_DirectJoinAddresses"));
        const std::uint32_t kept=join ? join(direct) : 0;
        Log("ROOMSHARE the invite's direct addresses %s: %s",direct,
            !join ? "EDF6Coop has no EDF6Coop_DirectJoinAddresses (not loaded or older): joining over Epic only"
            : kept ? "handed to EDF6Coop, dialled first in the room" : "EDF6Coop did not keep them (its log says why)");
    }
    return done;
}

void Copy(bool room) noexcept {
    const std::uint64_t lobby=room ? CurrentLobby() : 0;
    if(!lobby){Log("ROOMSHARE copy: no Steam lobby (room screen=%d)",room);Show(Say(kNoRoom),false);return;}
    const std::uint64_t me=MySteamId();
    if(!me){Log("ROOMSHARE copy: this player's SteamID unreadable");Show(Say(kNoSteamId),false);return;}
    wchar_t text[2048],code[32];
    char direct[kDirectSize];
    ShareAddresses(direct);
    const int protocol=static_cast<int>(kAllForcesRoomProtocol);
    if(!FormatInvite(static_cast<int>(hudtext::InUse()),protocol,lobby,me,direct,text,std::size(text)) ||
       !FormatCode(protocol,lobby,code,std::size(code)))
        return;
    if(!PutClipboard(text)){Log("ROOMSHARE copy: the clipboard refused (%lu)",GetLastError());Show(Say(kNoClipboard),false);return;}
    Log("ROOMSHARE copied the invitation of lobby %llu as %ls (direct addresses: %s)",static_cast<unsigned long long>(lobby),
        code,direct[0] ? direct : "none");
    wchar_t title[320];
    if(direct[0]) {
        char first[80]{};
        for(std::size_t i=0;i+1<sizeof(first) && direct[i] && direct[i]!=' ';++i)first[i]=direct[i];
        std::swprintf(title,std::size(title),Say(kCopiedDirect),code,first);
    } else std::swprintf(title,std::size(title),Say(kCopied),code);
    Show(title,false);
}

void Paste() noexcept {
    wchar_t text[2048];
    ReadClipboard(text,std::size(text));
    const int ours=static_cast<int>(kAllForcesRoomProtocol);
    const Parsed p=ParseInvite(text,ours);
    Log("ROOMSHARE paste: found %d (lobby %llu, protocol %d, direct addresses: %s)",static_cast<int>(p.found),
        static_cast<unsigned long long>(p.lobby),p.protocol,p.direct[0] ? p.direct : "none");
    wchar_t title[320];
    switch(p.found) {
    case Found::otherProtocol: std::swprintf(title,std::size(title),Say(kOtherProtocol),p.protocol,ours);Show(title,false);return;
    case Found::otherApp: Show(Say(kOtherApp),false);return;
    case Found::badCheck: Show(Say(kBadCheck),false);return;
    case Found::addressOnly: Show(Say(kAddressOnly),false);return;
    case Found::none: Show(Say(kNothing),false);return;
    default: break;
    }
    if(p.lobby==CurrentLobby()){Show(Say(kSameRoom),false);return;}
    wchar_t name[32];
    if(!FormatCode(ours,p.lobby,name,std::size(name)))return;
    if(p.direct[0]) {
        char first[80]{};
        for(std::size_t i=0;i+1<sizeof(first) && p.direct[i] && p.direct[i]!=' ';++i)first[i]=p.direct[i];
        std::swprintf(title,std::size(title),Say(kAskJoinDirect),name,first);
    } else std::swprintf(title,std::size(title),Say(kAskJoin),name);
    pendingLobby=p.lobby;
    std::memcpy(pendingDirect,p.direct,sizeof(pendingDirect));
    Show(title,true);
}

void DriveDialog() noexcept {
    if(!dialog.object)return;
    std::uint64_t id=0;
    if(nativedialog::TakePicked(dialog,&id) && id==kIdJoin && pendingLobby) {
        const std::uint64_t lobby=pendingLobby;
        char direct[kDirectSize];
        std::memcpy(direct,pendingDirect,sizeof(direct));
        pendingLobby=0;
        pendingDirect[0]=0;
        nativedialog::CloseDialog(dialog);
        if(!Join(lobby,"pasted",direct))Show(Say(kNotReady),false);
        return;
    }
    if(nativedialog::DialogAlive(dialog))return;
    nativedialog::ForgetDialog(dialog);
    pendingLobby=0;
}
}  // namespace

bool InstallRoomShare() noexcept {
    for(const Sig& s:kSigs)
        if(!Matches(s.rva,s.bytes,s.size)) {
            Log("HOOK roomshare REFUSED: EDF+0x%X differs from the Steam session / invitation this was written for: "
                "Ctrl+Shift+C / V and +connect_lobby do nothing",s.rva);
            return false;
        }
    ready=true;
    Log("HOOK roomshare ready: Ctrl+Shift+C copies the room's invitation, Ctrl+Shift+V joins a pasted one, +connect_lobby joins at the HQ");
    return true;
}

void RoomShareTick(bool idle,bool room) noexcept {
    if(!ready)return;
    DriveDialog();
    if(!idle){held=true;return;}   // keys down while something was over the screen do not act once it goes
    if(!commandLineDone) {
        commandLineDone=true;
        if(const std::uint64_t lobby=ConnectLobby(GetCommandLineW())) {
            Log("ROOMSHARE +connect_lobby %llu on the command line (Steam started the game to join it)",static_cast<unsigned long long>(lobby));
            if(lobby!=CurrentLobby() && !Join(lobby,"+connect_lobby"))Show(Say(kNotReady),false);
        }
    }
    const bool ctrlShift=KeyDown(VK_CONTROL) && KeyDown(VK_SHIFT);
    const bool copy=ctrlShift && KeyDown('C'),paste=ctrlShift && KeyDown('V');
    const bool was=held;
    held=copy || paste;
    if(was || dialog.object)return;
    if(copy)Copy(room);
    else if(paste)Paste();
}

bool CopyInviteDirect(bool room,wchar_t* noteOut,std::size_t noteCap) noexcept {
    if(noteOut && noteCap)noteOut[0]=0;
    if(!ready)return false;
    const std::uint64_t lobby=room ? CurrentLobby() : 0;
    if(!lobby){if(noteOut && noteCap)wcsncpy_s(noteOut,noteCap,Say(kNoRoom),_TRUNCATE);return false;}
    const std::uint64_t me=MySteamId();
    if(!me){if(noteOut && noteCap)wcsncpy_s(noteOut,noteCap,Say(kNoSteamId),_TRUNCATE);return false;}
    wchar_t text[2048],code[32];
    char direct[kDirectSize];
    ShareAddresses(direct);
    const int protocol=static_cast<int>(kAllForcesRoomProtocol);
    if(!FormatInvite(static_cast<int>(hudtext::InUse()),protocol,lobby,me,direct,text,std::size(text)) ||
       !FormatCode(protocol,lobby,code,std::size(code)))
        return false;
    if(!PutClipboard(text)){if(noteOut && noteCap)wcsncpy_s(noteOut,noteCap,Say(kNoClipboard),_TRUNCATE);return false;}
    Log("ROOMSHARE copied the invitation of lobby %llu as %ls (direct addresses: %s)",static_cast<unsigned long long>(lobby),
        code,direct[0] ? direct : "none");
    if(noteOut && noteCap) {
        if(direct[0]) {
            char first[80]{};
            for(std::size_t i=0;i+1<sizeof(first) && direct[i] && direct[i]!=' ';++i)first[i]=direct[i];
            std::swprintf(noteOut,noteCap,Say(kCopiedDirect),code,first);
        } else std::swprintf(noteOut,noteCap,Say(kCopied),code);
    }
    return true;
}

bool PasteInviteDirect(wchar_t* noteOut,std::size_t noteCap) noexcept {
    if(noteOut && noteCap)noteOut[0]=0;
    auto say=[&](const wchar_t* s) noexcept {
        if(noteOut && noteCap && s)wcsncpy_s(noteOut,noteCap,s,_TRUNCATE);
    };
    if(!ready){say(Say(kNotReady));return false;}
    wchar_t text[2048];
    ReadClipboard(text,std::size(text));
    const int ours=static_cast<int>(kAllForcesRoomProtocol);
    const Parsed p=ParseInvite(text,ours);
    Log("ROOMSHARE paste (direct): found %d (lobby %llu, protocol %d, direct addresses: %s)",static_cast<int>(p.found),
        static_cast<unsigned long long>(p.lobby),p.protocol,p.direct[0] ? p.direct : "none");
    wchar_t title[320];
    switch(p.found) {
    case Found::otherProtocol: std::swprintf(title,std::size(title),Say(kOtherProtocol),p.protocol,ours);say(title);return false;
    case Found::otherApp: say(Say(kOtherApp));return false;
    case Found::badCheck: say(Say(kBadCheck));return false;
    case Found::addressOnly: say(Say(kAddressOnly));return false;
    case Found::none: say(Say(kNothing));return false;
    default: break;
    }
    if(p.lobby==CurrentLobby()){say(Say(kSameRoom));return false;}
    if(!Join(p.lobby,"pasted",p.direct)){say(Say(kNotReady));return false;}
    wchar_t name[32];
    if(FormatCode(ours,p.lobby,name,std::size(name))) {
        if(p.direct[0]) {
            char first[80]{};
            for(std::size_t i=0;i+1<sizeof(first) && p.direct[i] && p.direct[i]!=' ';++i)first[i]=p.direct[i];
            std::swprintf(title,std::size(title),Say(kAskJoinDirect),name,first);
        } else std::swprintf(title,std::size(title),Say(kAskJoin),name);
        say(title);
    }
    return true;
}

}  // namespace crew::roomshare
