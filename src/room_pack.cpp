// The online room's mission pack switch at run time: room_pack.h (the pure half: room_pack_logic.h).
#include "room_pack.h"
#include "room_pack_logic.h"
#include "host_settings_logic.h"
#include "coop_attr.h"
#include "edf_layout.h"
#include "memory.h"
#include "pack_notice.h"
#include "plugin_log.h"
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace crew::roompack {
namespace {
// --- EDF.dll (TimeDateStamp 0x678CCB46; docs/pack-switch-re.md §4) ---
// The room's pack list's mode filter: std::function<bool(const GameDataMgr::Mode*, bool& current, bool&)>'s _Do_call,
// slot 2 of the lambda's _Func_impl vtable. Its capture +8 is the room's content id; it sets `current` to that id ==
// the mode's (mode +0x10, its virtual base's +0x74) and answers whether the mode is an online one (+0x68 != 0): the
// list shows the modes it answers true for. HUiRoom::OnRequest_DLCSelect's (the room's 任务包 button) and
// HUiRoomSetting::OnRequest_DLC's (the room settings) are the same code; HUiRoomCreate's (0x180E8E0) has no room yet.
constexpr std::size_t kRoomFilterSlot=0x180BAC0+2*8,kSettingFilterSlot=0x180E2F8+2*8;
constexpr unsigned kRoomFilter=0x904870,kSettingFilter=0x9259C0;
const unsigned char kFilterSig[]={0x4C,0x8B,0x0A,0x49,0x8B,0x51,0x10,0x48,0x63,0x42,0x08,0x8B,0x54,0x10,0x74,0x39,0x51,0x08,
                                  0x0F,0x94,0xC0,0x41,0x88,0x00,0x49,0x8B,0x49,0x10,0x48,0x63,0x41,0x08,0x83,0x7C,0x08,0x68,
                                  0x00,0x0F,0x95,0xC0,0xC3};
constexpr std::size_t kModeObject=0x10,kModeBase=0x8,kModeContent=0x74;
// The guest's follow (HUiRoom::OnUpdate 0x8FE38D..0x8FE4AF): +0x948 set once the lobby's DLC was read (0x9017A6..),
// +0x94C that content id; when it differs from the current mode's (GameStatus 0x20B2890 +0x148, the mode's +0x74) and
// the screen has input (GetInput 0x8DAD00), 0x9542B0(+0x778, 1, id) + 0x9002D0 switch this machine's mode to it.
constexpr std::size_t kGameStatus=0x20B2890,kCurrentMode=0x148,kLobbyRead=0x948,kLobbyContent=0x94C;
const unsigned char kFollowSig[]={0x80,0xBF,0x48,0x09,0x00,0x00,0x00,0x0F,0x84,0x1A,0x01,0x00,0x00,0x48,0x8B,0x05,0xEF,0x44,
                                  0x7B,0x01,0x48,0x8B,0x88,0x48,0x01,0x00,0x00,0x48,0x63,0x41,0x08,0x8B,0x4C,0x08,0x74};
constexpr unsigned kFollow=0x8FE38D;
const unsigned char kFollowCallSig[]={0x44,0x8B,0x87,0x4C,0x09,0x00,0x00,0xBA,0x01,0x00,0x00,0x00,0xE8};
constexpr unsigned kFollowCall=0x8FE48B;
// The room left the stock way: HUiRoom::OnRequest_Exit's Yes (0x9049B0): +0x770 = 1, 0x7E3180(1) (the script's Room()
// takes its exit code 1: save, Network_LeaveRoom, the lobby), 0x7E2EB0(room) (its slots 7 and 8), then
// 0x84B950(room, L"CLOSE_TRANSITION") (0x17FDC10).
constexpr std::size_t kLeaving=0x770;
constexpr unsigned kExitYes=0x9049B0,kSetExitCode=0x7E3180,kCloseScreen=0x7E2EB0,kTransition=0x84B950,kCloseTransition=0x17FDC10;
const unsigned char kExitYesSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x83,0x3A,0x00,0x48,0x8B,0xD9,0x75,0x33,0x48,0x8B,0x41,0x08,
                                   0xB9,0x01,0x00,0x00,0x00,0xC6,0x80,0x70,0x07,0x00,0x00,0x01,0xE8,0xAD,0xE7,0xED,0xFF,0x48,
                                   0x8B,0x4B,0x08,0xE8,0xD4,0xE4,0xED,0xFF,0x48,0x8B,0x4B,0x08,0x48,0x8D,0x15,0x29,0x92,0xEF,
                                   0x00};
const unsigned char kSetExitCodeSig[]={0x48,0x83,0xEC,0x28,0x89,0x0D,0x4E,0x08,0x8D,0x01};
const unsigned char kCloseScreenSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xD9,0xFF,0x50,0x38};
const unsigned char kTransitionSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7C,0x24,0x20,0x41,0x56};
const wchar_t kCloseTransitionText[]=L"CLOSE_TRANSITION";

using FilterFn=bool(__fastcall*)(void*,unsigned char* const*,bool*,bool*);
using SetExitCodeFn=void(__fastcall*)(int);
using CloseScreenFn=void(__fastcall*)(unsigned char*);
using TransitionFn=void(__fastcall*)(unsigned char*,const wchar_t*);
void* nextRoomFilter=nullptr;
void* nextSettingFilter=nullptr;
bool guestOk=false;   // the follow's and the exit's code checked out (InstallRoomPack)

// A pointer read with SEH: 0 when unreadable.
template<class T> T Peek(const unsigned char* at) noexcept {
    T v{};
    __try { std::memcpy(&v,at,sizeof(T)); } __except(EXCEPTION_EXECUTE_HANDLER){ v=T{}; }
    return v;
}
bool ModeContent(const unsigned char* mode,std::int32_t& out) noexcept {
    const auto* obj=mode ? Peek<const unsigned char*>(mode+kModeObject) : nullptr;
    if(!obj || !Readable(obj,kModeBase+4))return false;
    const std::int32_t base=Peek<std::int32_t>(obj+kModeBase);
    if(!Readable(obj+base+kModeContent,4))return false;
    out=Peek<std::int32_t>(obj+base+kModeContent);
    return true;
}
bool CurrentContent(std::int32_t& out) noexcept {
    const auto* gs=Peek<const unsigned char*>(image+kGameStatus);
    const auto* mode=gs ? Peek<const unsigned char*>(gs+kCurrentMode) : nullptr;
    if(!mode || !Readable(mode,kModeBase+4))return false;
    const std::int32_t base=Peek<std::int32_t>(mode+kModeBase);
    if(!Readable(mode+base+kModeContent,4))return false;
    out=Peek<std::int32_t>(mode+base+kModeContent);
    return true;
}

// --- The host: does every member take the pack ---
struct Survey {
    const packs::Pack* host;
    std::uint32_t members=0,failing=0;
    char first[EDF6COOP_MEMBER_ID_SIZE]{};
    const char* why="";
};
// The host's own word too: a guest follows only once it read the host's (GuestHold), so a pack is offered only while
// the room has it (none out: room_ui.cpp publishes it from the room's frame, which RoomLoadout=0 does not hook).
void EDF6COOP_MA_CALL CheckMember(void* context,const EDF6CoopMemberValue* m) {
    auto* s=static_cast<Survey*>(context);
    if(!m || !m->memberId)return;
    if(!m->isSelf)++s->members;
    hostcfg::Word w;
    const char* why=nullptr;
    if(!m->hasValue || !m->value)why=m->isSelf ? "this machine's own word is not out yet" : "its word is not read yet";
    else if(!hostcfg::ParseWord(m->value,w))why="its word does not read (another build)";
    else if(!Takes(*s->host,w.packs))why="it does not take this pack (not installed, another version, or rows missing)";
    if(!why)return;
    if(!s->failing++){strncpy_s(s->first,m->memberId,_TRUNCATE);s->why=why;}
}
// The filter's answer for a pack of ours other than the room's own, in a room this machine hosts.
bool Filter(void* next,void* self,unsigned char* const* mode,bool* current,bool* b,const char* list) noexcept {
    const bool shown=reinterpret_cast<FilterFn>(next)(self,mode,current,b);
    if(!shown || !current || *current || !mode)return shown;
    std::int32_t content=0;
    if(!ModeContent(*mode,content) || !packs::Reserved(content))return shown;
    const EDF6CoopRoomState room=coopattr::Room();
    if(!room.inRoom || !room.isHost)return shown;
    const packs::Pack* const local=InstalledMissionPack(content);
    if(!local)return shown;   // not installed here: the stock list greys it (edf5campaign.cpp OwnedHook)
    const coopattr::Table* const t=coopattr::Usable(coopattr::Api());
    Survey s{local};
    bool read=false;
    if(t) {
        __try { read=t->snapshot(hostcfg::kKey,&CheckMember,&s,nullptr)!=0; } __except(EXCEPTION_EXECUTE_HANDLER){ read=false; }
    }
    if(read && !s.failing)return shown;
    if(!read)Log("ROOMPACK %s: pack %d (%s) not offered: the room's members could not be read",list,content,local->tag);
    else Log("ROOMPACK %s: pack %d (%s) not offered: %u of %u guests do not take it (first %s: %s)",list,content,local->tag,
             s.failing,s.members,s.first,s.why);
    return false;
}
bool __fastcall RoomFilter(void* self,unsigned char* const* mode,bool* current,bool* b) {
    return Filter(nextRoomFilter,self,mode,current,b,"the room's pack list");
}
bool __fastcall SettingFilter(void* self,unsigned char* const* mode,bool* current,bool* b) {
    return Filter(nextSettingFilter,self,mode,current,b,"the room settings' pack list");
}

// --- A guest: the follow ---
enum class Follow : std::uint8_t { none, waiting, admitted, refused };
struct GuestState {
    const unsigned char* room=nullptr;
    std::int32_t target=-1;
    Follow follow=Follow::none;
    bool left=false;              // the stock exit run for this room
    packs::Admission admission{};
    coopattr::Beat beat;
};
GuestState guest;

void Explain(std::int32_t id,const packs::Admission& a,const packs::Pack* local) noexcept {
    wchar_t why[512]{},text[768]{};
    if(a.verdict==packs::Verdict::kNoIdentity)
        swprintf_s(why,L"开房者的任务包列表里没有「%ls」的身份（超出了长度上限），无法确认两边的关卡列表一致。",packs::Name(id));
    else if(!packs::Explain(id,a,local,why,std::size(why)))
        swprintf_s(why,L"无法核对「%ls」。",packs::Name(id));
    swprintf_s(text,L"开房者把房间的任务包换成了「%ls」，本机不能跟随，已退出房间。\n\n%ls",packs::Name(id),why);
    char key[96]{};
    std::snprintf(key,sizeof(key),"room-pack-follow;%d;%s",static_cast<int>(id),packs::Reason(a.verdict));
    if(!notice::Post(key,L"全军出击：已退出联机房间",text,0))Log("ROOMPACK the dialog for %s is already shown (not again)",key);
}
}  // namespace

bool InstallRoomPack() noexcept {
    struct Sig { unsigned rva; const unsigned char* bytes; std::size_t size; };
    const Sig filters[]={{kRoomFilter,kFilterSig,sizeof(kFilterSig)},{kSettingFilter,kFilterSig,sizeof(kFilterSig)}};
    for(const Sig& s:filters)
        if(!Matches(s.rva,s.bytes,s.size)) {
            Log("HOOK room pack REFUSED: the pack list's filter at EDF+0x%X is not as expected (the room's pack list stays stock, "
                "a guest does not follow a pack it lacks)",s.rva);
            return false;
        }
    const Sig guestSigs[]={{kFollow,kFollowSig,sizeof(kFollowSig)},{kFollowCall,kFollowCallSig,sizeof(kFollowCallSig)},
                           {kExitYes,kExitYesSig,sizeof(kExitYesSig)},{kSetExitCode,kSetExitCodeSig,sizeof(kSetExitCodeSig)},
                           {kCloseScreen,kCloseScreenSig,sizeof(kCloseScreenSig)},{kTransition,kTransitionSig,sizeof(kTransitionSig)}};
    guestOk=true;
    for(const Sig& s:guestSigs)
        if(!Matches(s.rva,s.bytes,s.size)){Log("HOOK room pack: the room's follow / exit at EDF+0x%X is not as expected",s.rva);guestOk=false;}
    if(guestOk && std::wcscmp(reinterpret_cast<const wchar_t*>(image+kCloseTransition),kCloseTransitionText)!=0) {
        Log("HOOK room pack: EDF+0x%X is not L\"CLOSE_TRANSITION\"",kCloseTransition);
        guestOk=false;
    }
    if(!guestOk) {
        // Without the guest's half a host could still switch to a pack a late member's word has not said: refused whole.
        Log("HOOK room pack REFUSED: the room's pack list stays stock");
        return false;
    }
    if(!edf::ChainVtableSlot(reinterpret_cast<void**>(image+kRoomFilterSlot),reinterpret_cast<void*>(&RoomFilter),&nextRoomFilter) ||
       !edf::ChainVtableSlot(reinterpret_cast<void**>(image+kSettingFilterSlot),reinterpret_cast<void*>(&SettingFilter),&nextSettingFilter)) {
        Log("HOOK room pack REFUSED: a pack list's filter slot could not be chained");
        guestOk=false;
        return false;
    }
    Log("HOOK room pack=1 (the room's pack list: only packs every member takes; a guest leaves rather than follow one it does not)");
    return true;
}

void FormatMine(char* out,std::size_t size) noexcept {
    int left=0;
    FormatInstalled([](int id) noexcept { return InstalledMissionPack(id); },out,size,&left);
    static int loggedLeft=-1;
    if(left!=loggedLeft) {
        loggedLeft=left;
        if(left)Log("ROOMPACK %d installed pack(s) left out of this machine's word (past %zu bytes): this machine does not take them in a room",
                    left,kTextSize);
    }
}

bool GuestHold(unsigned char* room) noexcept {
    if(!guestOk || !room)return false;
    if(guest.room!=room)guest=GuestState{room};
    if(guest.left)return true;   // leaving: nothing of the room's own any more
    std::int32_t target=-1,current=-1;
    const bool read=Peek<std::uint8_t>(room+kLobbyRead)!=0;
    if(read)target=Peek<std::int32_t>(room+kLobbyContent);
    if(!read || !packs::Reserved(target) || !CurrentContent(current) || target==current) {
        guest.follow=Follow::none;
        guest.target=-1;
        return false;
    }
    const EDF6CoopRoomState state=coopattr::Room();
    if(!state.inRoom || state.isHost)return false;
    if(guest.target!=target){guest.target=target;guest.follow=Follow::waiting;guest.beat=coopattr::Beat{};}
    if(guest.follow==Follow::admitted)return false;
    if(guest.follow==Follow::refused)return true;
    if(!guest.beat.Due(GetTickCount64(),250))return true;
    const coopattr::Table* const t=coopattr::Usable(coopattr::Api());
    coopattr::Value v;
    bool got=false;
    if(t) {
        __try { got=coopattr::HostValue(t,hostcfg::kKey,v); } __except(EXCEPTION_EXECUTE_HANDLER){ got=false; }
    }
    hostcfg::Word host;
    if(!got || !v.found || !v.has || !hostcfg::ParseWord(v.text,host)) {
        static std::int32_t loggedWait=-1;
        if(loggedWait!=target){loggedWait=target;Log("ROOMPACK the host switched the room to pack %d: waiting for the host's word before following",target);}
        return true;
    }
    const packs::Pack* const local=InstalledMissionPack(target);
    guest.admission=GuestAdmit(target,host.packs,local);
    if(guest.admission.verdict==packs::Verdict::kOk) {
        guest.follow=Follow::admitted;
        Log("ROOMPACK the host switched the room to pack %d (%s): followed",target,local ? local->tag : "-");
        return false;
    }
    guest.follow=Follow::refused;
    Log("ROOMPACK the host switched the room to pack %d: not followed (%s; host %s/%d, here %s/%d, rows missing here %d first %d): leaving the room",
        target,packs::Reason(guest.admission.verdict),guest.admission.host.id ? guest.admission.host.digest : "-",guest.admission.host.rows,
        local ? local->digest : "-",local ? local->rows : 0,guest.admission.missingHere,guest.admission.firstMissingHere);
    return true;
}

void GuestAfter(unsigned char* room) noexcept {
    if(!guestOk || guest.room!=room || guest.follow!=Follow::refused || guest.left)return;
    guest.left=true;
    bool done=true;
    __try {
        room[kLeaving]=1;
        reinterpret_cast<SetExitCodeFn>(image+kSetExitCode)(1);
        reinterpret_cast<CloseScreenFn>(image+kCloseScreen)(room);
        reinterpret_cast<TransitionFn>(image+kTransition)(room,reinterpret_cast<const wchar_t*>(image+kCloseTransition));
    } __except(EXCEPTION_EXECUTE_HANDLER){ done=false; }
    Log("ROOMPACK the room left the stock way (OnRequest_Exit's Yes)%s",done ? "" : ": FAULTED");
    Explain(guest.target,guest.admission,InstalledMissionPack(guest.target));
}

void RoomGone(const unsigned char* room) noexcept {
    if(guest.room==room)guest=GuestState{};
}

}  // namespace crew::roompack
