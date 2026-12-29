// The online room's mission pack switch at run time: room_pack.h (the pure half: room_pack_logic.h).
#include "room_pack.h"
#include "room_pack_logic.h"
#include "host_settings_logic.h"
#include "coop_attr.h"
#include "edf_layout.h"
#include "memory.h"
#include "pack_notice.h"
#include "plugin_log.h"
#include "room_ui.h"
#include "terrain_destruct.h"
#include "building_structure_runtime.h"
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>
#include "mission_packs_text.h"
#include "i18n.h"

namespace crew::roompack {
namespace {
// --- EDF.dll (TimeDateStamp 0x678CCB46; docs/re/pack-switch-re.md §7) ---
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
// The guest's follow (HUiRoom::OnUpdate 0x8FE38D..0x8FE4AF): +0x948 set once the lobby's DLC was read, +0x94C that
// content id (0x901100, called by the same OnUpdate at 0x8FE240 before the follow, reads the lobby again each frame
// and writes both: clearing +0x948 around the update would not hold anything); when it differs from the current mode's
// (GameStatus 0x20B2890 +0x148, the mode's +0x74) and the screen has input (the call 0x8FE47A: GetInput 0x8DAD00),
// 0x9542B0(+0x778, 1, id) + 0x9002D0 switch this machine's mode to it. That call is the follow's alone (the equal
// branch's own GetInput is 0x8FE43B): redirected, a null answer skips the switch and nothing else of the frame.
constexpr std::size_t kGameStatus=0x20B2890,kCurrentMode=0x148,kLobbyRead=0x948,kLobbyContent=0x94C;
const unsigned char kFollowSig[]={0x80,0xBF,0x48,0x09,0x00,0x00,0x00,0x0F,0x84,0x1A,0x01,0x00,0x00,0x48,0x8B,0x05,0xEF,0x44,
                                  0x7B,0x01,0x48,0x8B,0x88,0x48,0x01,0x00,0x00,0x48,0x63,0x41,0x08,0x8B,0x4C,0x08,0x74};
constexpr unsigned kFollow=0x8FE38D;
const unsigned char kFollowCallSig[]={0x44,0x8B,0x87,0x4C,0x09,0x00,0x00,0xBA,0x01,0x00,0x00,0x00,0xE8};
constexpr unsigned kFollowCall=0x8FE48B;
const unsigned char kFollowInputSig[]={0x49,0x8B,0xD6,0x48,0x8B,0xCF,0xE8,0x81,0xC8,0xFD,0xFF,0x48,0x85,0xC0,0x74,0x30};
constexpr unsigned kFollowInput=0x8FE474,kFollowInputCall=0x8FE47A,kGetInput=0x8DAD00;
// HUiRoom's OnUpdate and deleting destructor (vtable 0x180AC40 slots 1 and 5), chained over whatever they hold now
// (room_ui.cpp and EDF6Coop chain them too): after a frame that refused the pack the room is left (GuestAfter), the
// room's state forgotten with the screen. Its ctx +8 is the frame's UiInput* (room_ui.cpp kCtxInput).
constexpr std::size_t kRoomUpdateSlot=0x180AC48,kRoomGoneSlot=0x180AC68;
constexpr unsigned kRoomUpdate=0x8FDFE0;
constexpr std::size_t kCtxSize=0x18,kCtxInput=0x8;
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
using GetInputFn=void*(__fastcall*)(unsigned char*,void*);
using UpdateFn=std::uint64_t(__fastcall*)(unsigned char*,void*);
using GoneFn=void*(__fastcall*)(unsigned char*,unsigned);
void* nextRoomFilter=nullptr;
void* nextSettingFilter=nullptr;
void* nextUpdate=nullptr;
void* nextGone=nullptr;
// Every hook in place (InstallRoomPack): until then, and for good when one could not be, each hook passes straight on,
// the filters offer the stock list and this machine's k= is empty (no host offers a pack of ours to a room with it).
bool installed=false;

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
// the room has it (host_settings.h HostSettingsRoomTick publishes it from the room's frame, room_ui.cpp, and from the
// room's 3D view, outfit41.cpp MessageHook; none out while neither ran or EDF6Coop refused it).
void EDF6COOP_MA_CALL CheckMember(void* context,const EDF6CoopMemberValue* m) {
    auto* s=static_cast<Survey*>(context);
    if(!m || !m->memberId)return;
    ++s->members;   // this machine too: its own word counts among the failing ones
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
    if(!installed || !shown || !current || *current || !mode)return shown;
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
    else Log("ROOMPACK %s: pack %d (%s) not offered: %u of %u members (this machine included) do not take it (first %s: %s)",list,content,local->tag,
             s.failing,s.members,s.first,s.why);
    return false;
}
bool __fastcall RoomFilter(void* self,unsigned char* const* mode,bool* current,bool* b) {
    return Filter(nextRoomFilter,self,mode,current,b,"the room's pack list");
}
bool __fastcall SettingFilter(void* self,unsigned char* const* mode,bool* current,bool* b) {
    return Filter(nextSettingFilter,self,mode,current,b,"the room settings' pack list");
}

// --- The host: does every guest dig by this host's events ---
// A guest without its room pack hooks digs nothing with its room, one with other dig data would dig other craters, and
// one whose word is not read yet is neither known: the host digging then leaves some member's ground unlike its own. So
// the host digs only while every other member's word says it follows (host_settings_logic.h TerrainMemberRefusal).
struct TerrainSurvey {
    std::uint64_t mine=0;
    std::uint32_t members=0,failing=0;
    char first[EDF6COOP_MEMBER_ID_SIZE]{};
    const char* why=nullptr;
    std::uint64_t firstTerrain=0;
    std::uint32_t firstFeatures=0;
};
void EDF6COOP_MA_CALL CheckTerrainMember(void* context,const EDF6CoopMemberValue* m) {
    auto* s=static_cast<TerrainSurvey*>(context);
    if(!m || !m->memberId || m->isSelf)return;   // the host's own state is its own (TerrainDestructRefusal's first test)
    ++s->members;
    hostcfg::Word w;
    const bool has=m->hasValue && m->value;
    const bool parsed=has && hostcfg::ParseWord(m->value,w);
    const char* const why=hostcfg::TerrainMemberRefusal(has,parsed ? &w : nullptr,s->mine);
    if(!why || s->failing++)return;
    strncpy_s(s->first,m->memberId,_TRUNCATE);
    s->why=why;
    s->firstTerrain=parsed ? w.terrain : 0;
    s->firstFeatures=parsed ? w.features : 0;
}
constexpr char kTerrainUnread[]="the room's members could not be read (their terrain dig data unchecked)";
constexpr char kTerrainUnsurveyed[]="the room's members not surveyed yet (their terrain dig data unchecked)";
SRWLOCK hostTerrainLock=SRWLOCK_INIT;
std::atomic<const char*> hostTerrainWhy{kTerrainUnsurveyed};
std::uint64_t hostTerrainAt=0;   // hostTerrainLock: the last survey's tick (0 none)
char hostTerrainLogged[EDF6COOP_MEMBER_ID_SIZE+160]{};   // hostTerrainLock: the verdict last logged
// The host's verdict: surveyed at most every 250 ms by whichever thread asks first (the others read the last one).
const char* HostTerrainRefusal() noexcept {
    if(!TryAcquireSRWLockExclusive(&hostTerrainLock))return hostTerrainWhy.load();
    const std::uint64_t now=GetTickCount64();
    if(hostTerrainAt && now-hostTerrainAt<250) {
        ReleaseSRWLockExclusive(&hostTerrainLock);
        return hostTerrainWhy.load();
    }
    hostTerrainAt=now;
    TerrainSurvey s;
    s.mine=TerrainDestructFingerprint();
    const coopattr::Table* const t=coopattr::Usable(coopattr::Api());
    bool read=false;
    if(t) {
        __try { read=t->snapshot(hostcfg::kKey,&CheckTerrainMember,&s,nullptr)!=0; } __except(EXCEPTION_EXECUTE_HANDLER){ read=false; }
    }
    const char* const why=!read ? kTerrainUnread : s.why;
    hostTerrainWhy=why;
    char line[sizeof(hostTerrainLogged)]{};
    if(!read)std::snprintf(line,sizeof(line),"unread");
    else if(why)std::snprintf(line,sizeof(line),"%s|%s",s.first,why);
    else std::snprintf(line,sizeof(line),"ok|%u",s.members);
    if(std::strcmp(line,hostTerrainLogged)!=0) {
        strcpy_s(hostTerrainLogged,line);
        if(!read)Log("ROOMPACK host: terrain destruction off for the whole room: %s",kTerrainUnread);
        else if(why)
            Log("ROOMPACK host: terrain destruction off for the whole room: %u of %u other members do not dig by this host's events "
                "(first %s: %s; its g=%016llX state bit %d, the host's g=%016llX)",s.failing,s.members,s.first,why,
                static_cast<unsigned long long>(s.firstTerrain),(s.firstFeatures&hostcfg::kStateRoomDig) ? 1 : 0,
                static_cast<unsigned long long>(s.mine));
        else Log("ROOMPACK host: every other member (%u) digs by this host's events (g=%016llX): terrain destruction on for the room",
                 s.members,static_cast<unsigned long long>(s.mine));
    }
    ReleaseSRWLockExclusive(&hostTerrainLock);
    return why;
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
    // The terrain dig data (host_settings_logic.h g=) found not this machine's: the room left after the frame.
    bool terrainRefused=false;
    std::uint64_t terrainHost=0;
    coopattr::Beat terrainBeat;
};
GuestState guest;

// The room's terrain dig data verdict (a guest's: the host's word's g= against this machine's): pending from each room
// screen's first frame until the host's word reads, then ok or refused. Kept past the screen into the room's missions:
// TerrainDestructRefusal reads it from the game thread, SetRoomArmed (GuestTerrainArmable) from the UI thread.
enum TerrainVerdict : int { kTerrainPending, kTerrainOk, kTerrainRefused };
std::atomic<int> terrainVerdict{kTerrainPending};
const unsigned char* terrainRoom=nullptr;   // the room screen the verdict is for (UI thread)

// A guest digs by its host's dig events on its own copy of the map's data (terrain_destruct_net.h): other data here
// would dig other craters, so the room is left with the reason said.
void ExplainTerrain(std::uint64_t host,std::uint64_t mine) noexcept {
    wchar_t text[1024]{};
    swprintf_s(text,EDF_TR(L"本机的地形破坏数据（Mods\\MAP\\*.DESTRUCT、VOXEL_STOCK.VXST）与开房者的不一致"
                      L"（开房者 %016llX，本机 %016llX%ls），联机时双方炸出的弹坑会不同，已退出房间。\n\n"
                      L"请双方安装同一版本的全军出击安装包后再联机。"),
               static_cast<unsigned long long>(host),static_cast<unsigned long long>(mine),mine==0 ? EDF_TR(L"：本机没有装") : L"");
    char key[96]{};
    std::snprintf(key,sizeof(key),"room-terrain-data;%016llX;%016llX",static_cast<unsigned long long>(host),
                  static_cast<unsigned long long>(mine));
    if(!notice::Post(key,EDF_TR(L"全军出击：已退出联机房间"),text,0))Log("ROOMPACK the dialog for %s is already shown (not again)",key);
}
// The verdict decided once the host's word reads (a guest in a room, UI thread): its g= this machine's, or not (the room
// left after its frame, GuestAfter). Nothing while the word is not read yet (still pending).
void DecideTerrain() noexcept {
    const coopattr::Table* const t=coopattr::Usable(coopattr::Api());
    coopattr::Value v;
    bool got=false;
    if(t) {
        __try { got=coopattr::HostValue(t,hostcfg::kKey,v); } __except(EXCEPTION_EXECUTE_HANDLER){ got=false; }
    }
    hostcfg::Word host;
    if(!got || !v.found || !v.has || !hostcfg::ParseWord(v.text,host))return;
    const std::uint64_t mine=TerrainDestructFingerprint();
    const bool missingVoxels=(host.features&hostcfg::kStateVoxelBuildings) && !BuildingHooksReady();
    if(host.terrain==mine && !missingVoxels) {
        terrainVerdict=kTerrainOk;
        Log("ROOMPACK the host's terrain dig data is this machine's (%016llX)",static_cast<unsigned long long>(mine));
        return;
    }
    guest.terrainRefused=true;
    if(missingVoxels) {
        terrainVerdict=kTerrainRefused;
        guest.terrainHost=host.terrain;
        Log("ROOMPACK guest has not the hooks the host's voxel buildings need: leaving the room");
        return;
    }
    guest.terrainHost=host.terrain;
    terrainVerdict=kTerrainRefused;
    Log("ROOMPACK the host's terrain dig data %016llX is not this machine's %016llX: leaving the room",
        static_cast<unsigned long long>(host.terrain),static_cast<unsigned long long>(mine));
}
// A guest, each room frame until decided (a new room screen starts pending again). Nothing decided while the host's
// word is not read yet: the room stays as it is, its 准备 refused meanwhile (GuestTerrainArmable).
void GuestTerrain(unsigned char* room) noexcept {
    if(!installed || !room)return;
    if(guest.room!=room)guest=GuestState{room};
    if(terrainRoom!=room){terrainRoom=room;terrainVerdict=kTerrainPending;}
    if(guest.left || terrainVerdict!=kTerrainPending)return;
    const EDF6CoopRoomState state=coopattr::Room();
    if(!state.inRoom || state.isHost)return;
    if(!guest.terrainBeat.Due(GetTickCount64(),250))return;
    DecideTerrain();
}

void Explain(std::int32_t id,const packs::Admission& a,const packs::Pack* local) noexcept {
    wchar_t why[1024]{},text[1536]{};
    if(a.verdict==packs::Verdict::kNoIdentity)
        swprintf_s(why,EDF_TR(L"开房者的任务包列表里没有「%ls」的身份（超出了长度上限），无法确认两边的关卡列表一致。"),packs::Name(id));
    else if(!packs::Explain(id,a,local,why,std::size(why)))
        swprintf_s(why,EDF_TR(L"无法核对「%ls」。"),packs::Name(id));
    swprintf_s(text,EDF_TR(L"开房者把房间的任务包换成了「%ls」，本机不能跟随，已退出房间。\n\n%ls"),packs::Name(id),why);
    char key[96]{};
    std::snprintf(key,sizeof(key),"room-pack-follow;%d;%s",static_cast<int>(id),packs::Reason(a.verdict));
    if(!notice::Post(key,EDF_TR(L"全军出击：已退出联机房间"),text,0))Log("ROOMPACK the dialog for %s is already shown (not again)",key);
}
// The follow's input check (FollowInput): true while the stock follow must not run (a pack not admitted, or not decided
// yet, pending; the room being left). Only that call is answered null: every other input of the frame is the room's.
bool GuestHold(unsigned char* room) noexcept {
    if(!installed || !room)return false;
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

// After the room's frame: the room left once for a refused pack or other terrain dig data (the stock exit and the
// dialog).
void GuestAfter(unsigned char* room) noexcept {
    if(!installed || guest.room!=room || (guest.follow!=Follow::refused && !guest.terrainRefused) || guest.left)return;
    guest.left=true;
    bool done=true;
    __try {
        room[kLeaving]=1;
        reinterpret_cast<SetExitCodeFn>(image+kSetExitCode)(1);
        reinterpret_cast<CloseScreenFn>(image+kCloseScreen)(room);
        reinterpret_cast<TransitionFn>(image+kTransition)(room,reinterpret_cast<const wchar_t*>(image+kCloseTransition));
    } __except(EXCEPTION_EXECUTE_HANDLER){ done=false; }
    Log("ROOMPACK the room left the stock way (OnRequest_Exit's Yes)%s",done ? "" : ": FAULTED");
    if(guest.follow==Follow::refused)Explain(guest.target,guest.admission,InstalledMissionPack(guest.target));
    else if(guest.terrainHost==TerrainDestructFingerprint() && !BuildingHooksReady())
        notice::Post("room-building-physics",EDF_TR(L"全军出击：已退出联机房间"),
                     EDF_TR(L"开房者启用了建筑物理，本机未能加载对应功能。请核对游戏版本和插件后再联机。"),0);
    else ExplainTerrain(guest.terrainHost,TerrainDestructFingerprint());
}

// The room screen destroyed: nothing of it kept (a new screen at its address starts afresh) but the terrain verdict,
// which its missions still read (TerrainDestructRefusal); the next room screen decides it again.
void RoomGone(const unsigned char* room) noexcept {
    if(guest.room==room)guest=GuestState{};
    if(terrainRoom==room)terrainRoom=nullptr;
}

// --- The hooks ---
// 0x8FE47A's GetInput(room, ctx): null while the follow is held, the stock answer otherwise.
void* __fastcall FollowInput(unsigned char* room,void* ctx) {
    if(GuestHold(room))return nullptr;
    return reinterpret_cast<GetInputFn>(image+kGetInput)(room,ctx);
}
// HUiRoom::OnUpdate: the frame as it is (its input untouched while the follow waits), the exit after a frame that
// refused the pack; once left, the room's frames see no input (the stock exit's transition runs).
std::uint64_t __fastcall RoomUpdate(unsigned char* self,void* ctx) {
    const auto next=reinterpret_cast<UpdateFn>(nextUpdate);
    if(!installed || !ctx || guest.room!=self || !guest.left) {
        const std::uint64_t result=next(self,ctx);
        GuestTerrain(self);
        GuestAfter(self);
        return result;
    }
    alignas(16) unsigned char copy[kCtxSize];
    std::memcpy(copy,ctx,kCtxSize);
    std::memset(copy+kCtxInput,0,sizeof(void*));
    return next(self,copy);
}
void* __fastcall RoomGoneHook(unsigned char* self,unsigned flags) {
    RoomGone(self);
    return reinterpret_cast<GoneFn>(nextGone)(self,flags);
}
}  // namespace

bool InstallRoomPack() noexcept {
    struct Sig { unsigned rva; const unsigned char* bytes; std::size_t size; };
    const Sig sigs[]={{kRoomFilter,kFilterSig,sizeof(kFilterSig)},{kSettingFilter,kFilterSig,sizeof(kFilterSig)},
                      {kFollow,kFollowSig,sizeof(kFollowSig)},{kFollowCall,kFollowCallSig,sizeof(kFollowCallSig)},
                      {kFollowInput,kFollowInputSig,sizeof(kFollowInputSig)},
                      {kExitYes,kExitYesSig,sizeof(kExitYesSig)},{kSetExitCode,kSetExitCodeSig,sizeof(kSetExitCodeSig)},
                      {kCloseScreen,kCloseScreenSig,sizeof(kCloseScreenSig)},{kTransition,kTransitionSig,sizeof(kTransitionSig)}};
    // Whole or nothing: a host offering packs while this machine, as a guest, would follow one blindly (or the other way
    // round) is the half state this refuses. Hooks written before a later step fails stay inert (`installed` false).
    for(const Sig& s:sigs)
        if(!Matches(s.rva,s.bytes,s.size)) {
            Log("HOOK room pack REFUSED: the code at EDF+0x%X is not as expected (the room's pack list stays stock, k= empty)",s.rva);
            return false;
        }
    if(std::wcscmp(reinterpret_cast<const wchar_t*>(image+kCloseTransition),kCloseTransitionText)!=0) {
        Log("HOOK room pack REFUSED: EDF+0x%X is not L\"CLOSE_TRANSITION\" (the room's pack list stays stock, k= empty)",kCloseTransition);
        return false;
    }
    void** const update=reinterpret_cast<void**>(image+kRoomUpdateSlot);
    void** const gone=reinterpret_cast<void**>(image+kRoomGoneSlot);
    if(!Readable(update,8) || !Readable(gone,8)) {
        Log("HOOK room pack REFUSED: the room's OnUpdate / destructor slot is not readable");
        return false;
    }
    if(*update==image+kRoomUpdate && RoomSlotCoopStillToLoad()) {
        Log("HOOK room pack REFUSED: an older EDF6Coop.dll is beside us but not loaded yet (it would refuse a chained room slot)");
        return false;
    }
    bool redirected=false;
    if(!edf::ChainVtableSlot(gone,reinterpret_cast<void*>(&RoomGoneHook),&nextGone) ||
       !edf::ChainVtableSlot(update,reinterpret_cast<void*>(&RoomUpdate),&nextUpdate) ||
       !RedirectCall(image+kFollowInputCall,image+kGetInput,reinterpret_cast<void*>(&FollowInput),redirected) ||
       !edf::ChainVtableSlot(reinterpret_cast<void**>(image+kRoomFilterSlot),reinterpret_cast<void*>(&RoomFilter),&nextRoomFilter) ||
       !edf::ChainVtableSlot(reinterpret_cast<void**>(image+kSettingFilterSlot),reinterpret_cast<void*>(&SettingFilter),&nextSettingFilter)) {
        Log("HOOK room pack REFUSED: a slot or the follow's call could not be chained (the room's pack list stays stock, k= empty)");
        return false;
    }
    installed=true;
    Log("HOOK room pack=1 (the room's pack list: only packs every member takes; a guest leaves rather than follow one it does not)");
    return true;
}

bool GuestTerrainArmable() noexcept {
    if(!installed) {
        static bool logged=false;
        if(!logged) {
            logged=true;
            Log("ROOMPACK the room pack hooks are not installed: the host's terrain dig data is never checked here, so terrain "
                "destruction stays off online on this machine (TerrainDestructRefusal); 准备 is not held for it");
        }
        return true;
    }
    const EDF6CoopRoomState state=coopattr::Room();
    if(!state.inRoom || state.isHost)return true;
    if(terrainVerdict==kTerrainPending)DecideTerrain();
    switch(terrainVerdict.load()) {
    case kTerrainOk: return true;
    case kTerrainRefused: Log("ROOMPACK 准备 refused: the host's terrain dig data is not this machine's (the room is being left)");return false;
    default: Log("ROOMPACK 准备 refused: the host's word (its terrain dig data) is not read yet");return false;
    }
}

bool ChecksRoomTerrain() noexcept { return installed; }

const char* TerrainDestructRefusal(bool host) noexcept {
    if(!installed)return "the room pack hooks are not installed (the room's terrain dig data is never checked)";
    if(host)return HostTerrainRefusal();
    switch(terrainVerdict.load()) {
    case kTerrainOk: return nullptr;
    case kTerrainRefused: return "the host's terrain dig data is not this machine's";
    default: return "the host's terrain dig data was not checked against this machine's (its word not read in the room)";
    }
}

void FormatMine(char* out,std::size_t size) noexcept {
    if(!installed) {   // refused whole: this machine takes no pack of ours in a room (no host offers one to it)
        if(out && size)out[0]=0;
        return;
    }
    int left=0;
    FormatInstalled([](int id) noexcept { return InstalledMissionPack(id); },out,size,&left);
    static int loggedLeft=-1;
    if(left!=loggedLeft) {
        loggedLeft=left;
        if(left)Log("ROOMPACK %d installed pack(s) left out of this machine's word (past %zu bytes): this machine does not take them in a room",
                    left,kTextSize);
    }
}

}  // namespace crew::roompack
