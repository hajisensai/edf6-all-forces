// The room pre-sync (src/room_sync.h; the logic and the wire: src/room_sync_logic.h). This file only wires the game's
// side into it: EDF6Coop's member attribute table (resolved from the loaded EDF6Coop.dll; none, or an older Coop
// without the export: SyncState::unavailable and nothing else changes, the pending list does the work as before), the
// files in Mods/OBJECT, the pending list (support_variants.h NoteMissingVariant), the background generator
// (loadout_store.h), this machine's configuration (support_variants.h ForEachConfiguredVariant) and the members' lines
// (member_config.h). UI thread only, but RoomMemberConfig / ForEachRoomVariant / ForEachRoomPlayerVehicle (copies).
#include "room_sync.h"
#include "room_sync_logic.h"
#include "coop_attr.h"
#include "plugin_log.h"
#include "loadout_store.h"
#include "member_config.h"
#include "preset_share_room.h"
#include "room_pack.h"
#include "support_config.h"
#include "support_variants.h"
#include <Windows.h>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace crew::roomsync {
namespace {
Engine engine;   // the UI thread's (room_sync.h)
// The engine's RoomList() copied for other threads (ForEachRoomVariant), under its lock, when its hash changes.
SRWLOCK roomLock=SRWLOCK_INIT;
VariantSet roomCopy;
std::uint64_t roomCopyHash=0;
void PublishRoomList() noexcept {
    const std::uint64_t hash=engine.RoomListHash();
    if(hash==roomCopyHash)return;
    AcquireSRWLockExclusive(&roomLock);
    roomCopy=engine.RoomList();
    if(!hash)roomCopy.count=0;
    roomCopyHash=hash;
    ReleaseSRWLockExclusive(&roomLock);
}
// The members' lines (Engine::MemberLines), copied for the host's plans (another thread) when they change.
SRWLOCK membersLock=SRWLOCK_INIT;
MemberLine membersCopy[kMembersMost];
std::uint64_t membersCopyVersion=0;
void PublishMembers() noexcept {
    const std::uint64_t version=engine.MembersVersion();
    if(version==membersCopyVersion)return;
    AcquireSRWLockExclusive(&membersLock);
    engine.CopyMembers(membersCopy,kMembersMost);
    membersCopyVersion=version;
    ReleaseSRWLockExclusive(&membersLock);
}
// The other members' player loadouts the last room published (MemberPlayerVehicles), for the mission's start.
SRWLOCK playersLock=SRWLOCK_INIT;
VariantSet playersCopy;
std::uint64_t playersCopyVersion=0;   // the engine's MemberPlayersVersion() copied: the set only changes on its tick
void PublishPlayers() noexcept {
    const std::uint64_t version=engine.MemberPlayersVersion();
    if(version==playersCopyVersion)return;
    AcquireSRWLockExclusive(&playersLock);
    playersCopy=engine.MemberPlayerVehicles();
    playersCopyVersion=version;
    ReleaseSRWLockExclusive(&playersLock);
}
bool apiLogged=false;

// coop_attr.h: v1's functions up to snapshot required; lastError (appended within v1) optional (room_sync_logic.h asks
// EDF6COOP_MA_HAS before calling it).
const EDF6CoopMemberAttributeApi* Api() noexcept {
    const EDF6CoopMemberAttributeApi* table=coopattr::Api();
    if(!apiLogged) {
        apiLogged=true;
        Log("ROOMSYNC EDF6Coop member attributes %s",table ? "found: room pre-sync on" :
            "missing (older EDF6Coop or no EDF6Coop.dll): room pre-sync off, the pending list as before");
    }
    return table;
}

// Mods/OBJECT beside EDF6.exe (support_variants.cpp ModsPath). The directory is worked out once (the exe's path does
// not change while it runs; FileThere asks for every variant every tick), only the file appended each time.
wchar_t objectDir[MAX_PATH]{};
bool ObjectPath(const wchar_t* file,wchar_t* out,std::size_t capacity) noexcept {
    if(!objectDir[0]) {
        const DWORD n=GetModuleFileNameW(nullptr,out,static_cast<DWORD>(capacity));
        wchar_t* slash=n && n<capacity ? wcsrchr(out,L'\\') : nullptr;
        if(!slash)return false;
        slash[1]=0;
        if(wcscat_s(out,capacity,L"Mods\\OBJECT\\")!=0)return false;
        wcscpy_s(objectDir,out);
    }
    return wcscpy_s(out,capacity,objectDir)==0 && wcscat_s(out,capacity,file)==0;
}
bool FileThere(void*,const wchar_t* file) noexcept {
    wchar_t path[MAX_PATH];
    if(!ObjectPath(file,path,std::size(path)))return false;
    const DWORD a=GetFileAttributesW(path);
    return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY);
}
void NoteMissing(void*,const wchar_t* file) noexcept { NoteMissingVariant(file,"the room host's list"); }
bool StartGeneration(void*) noexcept {
    wchar_t why[160]{};
    return StartVariantGeneration(why,std::size(why));
}
GenStatus Generation(void*) noexcept {
    const GenerateStatus s=VariantGenerationStatus();
    GenStatus g;
    switch(s.state) {
        case GenerateState::running:g.state=Gen::running;break;
        case GenerateState::ok:g.state=Gen::ok;break;
        case GenerateState::failed:g.state=Gen::failed;break;
        case GenerateState::missing:g.state=Gen::missing;break;
        default:g.state=Gen::idle;break;
    }
    wcsncpy_s(g.message,s.message,_TRUNCATE);
    return g;
}
void Configured(void*,void (*each)(void*,const wchar_t*),void* set) noexcept { ForEachConfiguredVariant(each,set); }
int Units() noexcept { return SupportCallCount()<kSupportConfigUnits ? SupportCallCount() : kSupportConfigUnits; }
std::size_t OwnConfig(void*,char* out,std::size_t capacity,int* leftOut) noexcept {
    return memberconfig::Encode(SupportCfg(),Units(),out,capacity,leftOut);
}
bool MemberVariants(void*,const char* line,void (*each)(void*,const wchar_t*),void* set) noexcept {
    static SupportConfig config;   // UI thread only; ~13 KB off the stack
    if(!memberconfig::Decode(line,Units(),&SupportCallSeats,&config))return false;
    if(each)ForEachConfiguredVariant(config,each,set);
    return true;
}
void LogLine(void*,const char* text) noexcept { Log("%s",text); }
bool OwnPlayer(void*,char* value,std::size_t capacity) noexcept {
    return playerveh::OwnValue(SupportCfg().playerVehicle,kPlayerVehicleCount,value,capacity);
}

Env TheEnv() noexcept {
    Env env;
    env.fileThere=FileThere;env.noteMissing=NoteMissing;env.startGeneration=StartGeneration;env.generation=Generation;
    env.configured=Configured;env.ownConfig=OwnConfig;env.memberVariants=MemberVariants;env.log=LogLine;env.ownPlayer=OwnPlayer;
    return env;
}
}  // namespace

void TickRoomSync() noexcept { engine.Tick(Api(),GetTickCount64(),TheEnv());PublishRoomList();PublishPlayers();PublishMembers(); }
void LeaveRoomSync() noexcept {
    engine.Leave(Api());
    presetshare::LeaveRoom();   // this machine's preset share withdrawn with the room's other keys
}
void ForgetRoomList() noexcept { engine.ForgetRoomList();PublishRoomList();PublishMembers(); }
int ForEachRoomVariant(void (*each)(void* context,const wchar_t* file),void* context) noexcept {
    if(!each)return 0;
    int given=0;
    AcquireSRWLockShared(&roomLock);
    for(int i=0;i<roomCopy.count;++i) {
        wchar_t file[96];
        if(VariantFileOf(roomCopy.ref[i],file,96)){each(context,file);++given;}
    }
    ReleaseSRWLockShared(&roomLock);
    return given;
}
bool RoomMemberConfig(const char* puid,SupportConfig* out) noexcept {
    if(!puid || !*puid || !out)return false;
    static thread_local char line[kConfigLineMost+1];
    bool found=false;
    AcquireSRWLockShared(&membersLock);
    for(const auto& m:membersCopy)
        if(m.id[0] && m.ok && !std::strcmp(m.id,puid)){std::memcpy(line,m.line,sizeof(line));found=true;break;}
    ReleaseSRWLockShared(&membersLock);
    return found && memberconfig::Decode(line,Units(),&SupportCallSeats,out);
}
int ForEachRoomPlayerVehicle(void (*each)(void* context,VehicleBody body,std::uint64_t bits),void* context) noexcept {
    if(!each)return 0;
    int given=0;
    AcquireSRWLockShared(&playersLock);
    for(int i=0;i<playersCopy.count;++i)
        if(playersCopy.ref[i].vehicle){each(context,static_cast<VehicleBody>(playersCopy.ref[i].sub),playersCopy.ref[i].bits);++given;}
    ReleaseSRWLockShared(&playersLock);
    return given;
}
SyncState RoomSyncState() noexcept { return engine.State(); }
namespace {
StartHold lastHold=StartHold::go;
std::uint64_t heldAt=0;
constexpr std::uint64_t kHeldShownMs=1500;   // the gate is asked each frame a start is pending
}  // namespace
bool RoomSyncAllowsStart() noexcept {
    const StartHold h=engine.Hold();
    if(h==StartHold::go) {
        if(lastHold!=StartHold::go)Log("ROOMSYNC the room's files are ready: the held start goes on");
        lastHold=StartHold::go;
        return true;
    }
    if(h!=lastHold)Log("ROOMSYNC the start is held: %s",h==StartHold::waiting ? "the room's files are on their way" :
                       "a member's files failed (the room's lines say whose)");
    lastHold=h;heldAt=GetTickCount64();
    return false;
}
bool RoomSyncStartHeldLine(wchar_t* out,std::size_t n) noexcept {
    if(!out || !n)return false;
    out[0]=0;
    if(lastHold==StartHold::go || GetTickCount64()-heldAt>kHeldShownMs)return false;
    _snwprintf_s(out,n,_TRUNCATE,L"%ls",hudtext::Tr(lastHold==StartHold::waiting ? hudtext::Tx::roomSyncStartHeld :
                                                                                 hudtext::Tx::roomSyncStartFailed));
    return true;
}
void RoomSyncNudge() noexcept { engine.Nudge(); }
void SetRoomArmed(bool armed) noexcept {
    if(armed==engine.Armed())return;
    // Not before the host's terrain dig data was read and found this machine's (room_pack.h; logged there): a host
    // cannot start a room whose guest would dig other craters, or whose dig data is not known yet.
    if(armed && !roompack::GuestTerrainArmable())return;
    engine.SetArmed(armed);
    engine.Nudge();   // published on the next frame's tick, not up to a second later
    Log("ROOMSYNC 准备 %s",armed ? "on" : "off");
}
bool RoomArmed() noexcept { return engine.Armed(); }
void SetRoomClass(int cls) noexcept { engine.SetClass(cls); }
int RoomMembers(RoomMember* out,int capacity,bool* go) noexcept {
    if(go)*go=engine.Hold()==StartHold::go;
    return engine.Members(out,capacity);
}
int RoomSyncLines(SyncLine* out,int capacity) noexcept { return engine.Lines(out,capacity,hudtext::InUse()); }
}  // namespace crew::roomsync
