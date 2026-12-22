// Native HUiRoom direct integration (src/room_native.h).
#include "room_native.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "puid_text.h"
#include <Windows.h>
#include <cstring>
#include <cwchar>
#include <string>

namespace crew::roomnative {
namespace {

// Verified EDF.dll (0x678CCB46) RVAs & offsets
constexpr std::size_t kEosCoreGlobal=0x20B2AC0;
constexpr std::size_t kEosCoreOffset=0x98;
constexpr std::size_t kEosRoomImpl=0xC0;
constexpr std::size_t kEosChatRoom=0xE0;

constexpr std::size_t kRoomChatLog=0x788;
constexpr std::size_t kRoomReady=0x9D0;          // int, not 0: this member is ready (Request_ReadyWait 0x8FD8F0 reads it at 0x8FD923)
constexpr std::size_t kRoomKickOpen=0x9D4;        // byte: the sortie is not locked in yet (cleared at 0x73E828, 0x73DD6F; guests have it too); the game's own kick asks it (0x8F6C23)
constexpr std::size_t kRoomMembers=0x900;        // the member list: +0 data (shared_ptr<MemberInfo>, 16 bytes each), +8 capacity, +0x10 count
constexpr std::size_t kRoomLock=0xA88;           // CRITICAL_SECTION
constexpr std::size_t kMemberNameValid=0x10,kMemberName=0x18,kMemberUser=0x98;   // std::optional<std::wstring>; weak_ptr<User>
constexpr std::size_t kUserPuid=0x18;            // EOS_ProductUserId
constexpr std::size_t kRoomNameValid=0x960, kRoomNameStr=0x968;
constexpr std::size_t kRoomDiffValid=0x988, kRoomDiffVal=0x98C;
constexpr std::size_t kRoomArmorValid=0x990, kRoomArmorVal=0x991;
constexpr std::size_t kRoomWeaponValid=0x992, kRoomWeaponVal=0x993;
constexpr std::size_t kRoomPassValid=0x9A8, kRoomPassStr=0x9B0;

// Functions
constexpr unsigned kSendTextChat=0x722AD0;        // bool(Chat_Room*, const int32* senderId, const int32* targetId, const wchar_t* text)
constexpr unsigned kGetLocalUser=0x12BCF50;       // shared_ptr<User>*(RoomImpl*, shared_ptr<User>* out)
constexpr unsigned kKick=0x12BE770;               // void(RoomImpl*, shared_ptr<User>* taken over, 0): EOS_Lobby_KickMember, what the game's
                                                  // own kick (0x8FB620, which asks with its Room_KickAsk) does once answered (0x8F6B60)

bool chatOk=false;
bool kickOk=false;

template<class T> T Peek(const unsigned char* at) noexcept {
    T v{};
    __try { std::memcpy(&v,at,sizeof(T)); } __except(EXCEPTION_EXECUTE_HANDLER){ v=T{}; }
    return v;
}

// Read MSVC x64 std::wstring (SSO buffer 8 wchar_t, +0x10 size, +0x18 res) safely into a fixed buffer.
void ReadMsvcWString(const unsigned char* ws,wchar_t* out,std::size_t cap) noexcept {
    if(!out || !cap)return;
    out[0]=0;
    if(!ws || !Readable(ws,0x20))return;
    __try {
        const std::size_t len=Peek<std::size_t>(ws+0x10);
        const std::size_t res=Peek<std::size_t>(ws+0x18);
        if(len==0 || len>4096 || res<len)return;
        const wchar_t* src=res>=8 ? Peek<const wchar_t*>(ws) : reinterpret_cast<const wchar_t*>(ws);
        if(!src || !Readable(src,len*sizeof(wchar_t)))return;
        const std::size_t n=len<cap-1 ? len : cap-1;
        std::wmemcpy(out,src,n);
        out[n]=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){ out[0]=0; }
}

bool HasMsvcString(const unsigned char* s) noexcept {
    if(!s || !Readable(s,0x20))return false;
    const std::size_t len=Peek<std::size_t>(s+0x10);
    return len>0 && len<256;
}

struct SharedUser { unsigned char* ptr=nullptr; unsigned char* ctrl=nullptr; };
// The members (0 when the list does not read).
int MemberList(const unsigned char* room,const unsigned char** list) noexcept {
    *list=Peek<const unsigned char*>(room+kRoomMembers);
    const std::size_t capacity=Peek<std::size_t>(room+kRoomMembers+8),count=Peek<std::size_t>(room+kRoomMembers+0x10);
    if(!*list || count>capacity || count>static_cast<std::size_t>(kMaxNativeMembers) || !Readable(*list,count*16))return 0;
    return static_cast<int>(count);
}
const unsigned char* MemberAt(const unsigned char* list,int i) noexcept {
    const unsigned char* info=Peek<const unsigned char*>(list+static_cast<std::size_t>(i)*16);
    return info && Readable(info,kMemberUser+16) ? info : nullptr;
}
void* UserPuid(const unsigned char* info) noexcept {
    const unsigned char* user=Peek<const unsigned char*>(info+kMemberUser);
    const unsigned char* ctrl=Peek<const unsigned char*>(info+kMemberUser+8);
    if(!user || !ctrl || !Readable(ctrl,16) || Peek<long>(ctrl+8)<=0 || !Readable(user,kUserPuid+8))return nullptr;
    return Peek<void*>(user+kUserPuid);
}
// weak_ptr::lock (the count goes up only while it is not 0).
SharedUser LockUser(const unsigned char* info) noexcept {
    SharedUser s{Peek<unsigned char*>(info+kMemberUser),Peek<unsigned char*>(info+kMemberUser+8)};
    if(!s.ptr || !s.ctrl || !Readable(s.ctrl,16))return SharedUser{};
    auto* const uses=reinterpret_cast<volatile long*>(s.ctrl+8);
    for(long n=*uses;n!=0;){
        const long was=InterlockedCompareExchange(uses,n+1,n);
        if(was==n)return s;
        n=was;
    }
    return SharedUser{};
}

}  // namespace

bool InstallRoomNative() noexcept {
    if(!image)return false;
    // Chat and kick entry points verified present inside EDF.dll code section
    chatOk=Readable(image+kSendTextChat,16) && Readable(image+kGetLocalUser,16);
    kickOk=Readable(image+kKick,16);
    Log("ROOMNATIVE installed: chat=%d kick=%d",chatOk ? 1 : 0,kickOk ? 1 : 0);
    return chatOk;
}

bool NativeChatReady() noexcept { return chatOk; }
bool NativeKickReady() noexcept { return kickOk; }

bool NativeReady(const unsigned char* room) noexcept {
    if(!room || !Readable(room,0x9E0))return false;
    __try { return Peek<std::uint32_t>(room+kRoomReady)!=0; } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}
void ReadNativeRoom(unsigned char* room,NativeRoomState* out) noexcept {
    if(!out)return;
    *out=NativeRoomState{};
    if(!room || !Readable(room,0x9E0))return;
    __try {
        out->valid=true;
        if(Peek<unsigned char>(room+kRoomNameValid))ReadMsvcWString(room+kRoomNameStr,out->roomName,sizeof(out->roomName)/sizeof(wchar_t));
        if(Peek<unsigned char>(room+kRoomDiffValid))out->difficulty=Peek<std::int32_t>(room+kRoomDiffVal);
        if(Peek<unsigned char>(room+kRoomArmorValid))out->armorLimit=Peek<unsigned char>(room+kRoomArmorVal)!=0;
        if(Peek<unsigned char>(room+kRoomWeaponValid))out->weaponLimit=Peek<unsigned char>(room+kRoomWeaponVal)!=0;
        if(Peek<unsigned char>(room+kRoomPassValid))out->hasPassword=HasMsvcString(room+kRoomPassStr);

        out->ready=Peek<std::uint32_t>(room+kRoomReady)!=0;

        const unsigned char* list=nullptr;
        const int count=MemberList(room,&list);
        for(int i=0;i<count;++i){
            const unsigned char* info=MemberAt(list,i);
            char id[kIdCap];
            if(!info || !PuidText(UserPuid(info),id))continue;   // a member nobody can name by its id: not shown by its name
            NativeMember& m=out->member[out->memberCount++];
            std::memcpy(m.id,id,sizeof(m.id));
            if(Peek<unsigned char>(info+kMemberNameValid))ReadMsvcWString(info+kMemberName,m.name,kNameCap);
        }

        // Formatted recent chat lines from [room + 0x788] (std::deque<ChatLogEntry>, entry size 0x70, max 20)
        const unsigned char* logObj=Peek<const unsigned char*>(room+kRoomChatLog);
        if(logObj && Readable(logObj,0x40)){
            const unsigned char* const* map=Peek<const unsigned char* const*>(logObj+0x18);
            const std::size_t mapSize=Peek<std::size_t>(logObj+0x20);
            const std::size_t myOff=Peek<std::size_t>(logObj+0x28);
            const std::size_t mySize=Peek<std::size_t>(logObj+0x30);
            if(map && mapSize>0 && (mapSize&(mapSize-1))==0 && mySize>0 && mySize<=64 &&
               Readable(map,mapSize*sizeof(void*))){
                const std::size_t start=mySize>static_cast<std::size_t>(kMaxChatLines) ? mySize-kMaxChatLines : 0;
                for(std::size_t k=start;k<mySize && out->chatCount<kMaxChatLines;++k){
                    const std::size_t idx=(myOff+k)&(mapSize-1);
                    const unsigned char* entry=map[idx];
                    if(!entry || !Readable(entry,0x70))continue;
                    ChatLine& cl=out->chat[out->chatCount];
                    ReadMsvcWString(entry+0x00,cl.sender,kNameCap);
                    ReadMsvcWString(entry+0x40,cl.text,kChatTextCap);
                    if(cl.text[0] || cl.sender[0])++out->chatCount;
                }
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){ out->valid=false; }
}

bool SendNativeChat(const wchar_t* text) noexcept {
    if(!chatOk || !image || !text || !*text)return false;
    __try {
        const std::uintptr_t anchor=Peek<std::uintptr_t>(image+kEosCoreGlobal);
        if(anchor<kEosCoreOffset)return false;
        const unsigned char* eosCore=reinterpret_cast<const unsigned char*>(anchor-kEosCoreOffset);
        if(!Readable(eosCore,0xF0))return false;
        unsigned char* roomImpl=Peek<unsigned char*>(eosCore+kEosRoomImpl);
        unsigned char* chatRoom=Peek<unsigned char*>(eosCore+kEosChatRoom);
        if(!roomImpl || !chatRoom)return false;

        SharedUser local{};
        using GetLocalFn=SharedUser*(__fastcall*)(unsigned char*,SharedUser*);
        reinterpret_cast<GetLocalFn>(image+kGetLocalUser)(roomImpl,&local);
        if(!local.ptr || !Readable(local.ptr,0x48))return false;
        const std::int32_t senderId=Peek<std::int32_t>(local.ptr+0x40);
        const std::int32_t targetAll=-1;
        using SendFn=bool(__fastcall*)(unsigned char*,const std::int32_t*,const std::int32_t*,const wchar_t*);
        const bool ok=reinterpret_cast<SendFn>(image+kSendTextChat)(chatRoom,&senderId,&targetAll,text);
        // Release local user shared_ptr refcount cleanly via virtual _Decref (ctrl->vt[0] destroys when 0)
        if(local.ctrl && Readable(local.ctrl,16)){
            auto* uses=reinterpret_cast<volatile long*>(local.ctrl+8);
            if(InterlockedDecrement(uses)==0){
                void** vt=Peek<void**>(local.ctrl);
                if(vt && Readable(vt,16)){
                    using DestroyFn=void(__fastcall*)(void*);
                    reinterpret_cast<DestroyFn>(vt[0])(local.ctrl);
                    auto* weaks=reinterpret_cast<volatile long*>(local.ctrl+12);
                    if(InterlockedDecrement(weaks)==0)reinterpret_cast<DestroyFn>(vt[1])(local.ctrl);
                }
            }
        }
        return ok;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}

bool KickNativeMember(unsigned char* room,const char* id) noexcept {
    if(!kickOk || !image || !room || !id || !*id || !Readable(room,kRoomLock+sizeof(CRITICAL_SECTION)))return false;
    __try {
        const std::uintptr_t anchor=Peek<std::uintptr_t>(image+kEosCoreGlobal);
        if(anchor<kEosCoreOffset || !Peek<unsigned char>(room+kRoomKickOpen))return false;
        unsigned char* const roomImpl=Peek<unsigned char*>(reinterpret_cast<const unsigned char*>(anchor-kEosCoreOffset)+kEosRoomImpl);
        if(!roomImpl)return false;
        SharedUser user{};
        const auto lock=reinterpret_cast<CRITICAL_SECTION*>(room+kRoomLock);
        EnterCriticalSection(lock);
        __try {
            const unsigned char* list=nullptr;
            const int count=MemberList(room,&list);
            for(int i=0;i<count && !user.ptr;++i){
                const unsigned char* info=MemberAt(list,i);
                char his[kIdCap];
                if(info && PuidText(UserPuid(info),his) && !std::strcmp(his,id))user=LockUser(info);
            }
        } __finally { LeaveCriticalSection(lock); }
        if(!user.ptr)return false;
        using KickFn=void(__fastcall*)(unsigned char*,SharedUser*,unsigned char);
        reinterpret_cast<KickFn>(image+kKick)(roomImpl,&user,0);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}

}  // namespace crew::roomnative
