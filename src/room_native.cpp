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

// A member's own menu: HUiRoom::OnRequest_Profile (0x8FC790, only its `this` read) opens it for the panel the cursor is on.
// It finds L"PlayersGroup" (0x839600 the first index of that name, 0x89FB80 the list at it), takes the list's current child
// (0x7F0010 on list+0x228: +8 the weak_ptr<Component> array, +0x18 its count, int +0x20 the cursor) and casts the child's
// user payload (+0x200) to MemberInfo (__RTDynamicCast, 0x8FC901).
constexpr unsigned kProfile=0x8FC790,kFindIndex=0x839600,kListAt=0x89FB80,kDynamicCast=0x12DA7AA;
constexpr unsigned kPayloadType=0x206F960,kMemberType=0x206F990;   // TypeDescriptors: Component::UserPayload, HUiRoom::MemberInfo
constexpr std::size_t kListChildren=0x228,kChildData=8,kChildCount=0x18,kChildCursor=0x20,kPayload=0x200;
struct Sig { unsigned rva; unsigned char bytes[24]; std::size_t size; };
constexpr Sig kMemberSigs[]={
    {kProfile,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x54,0x41,0x56,0x41,0x57},18},
    {0x8FC807,{0x49,0x8B,0xCF,0xE8,0xF1,0xCD,0xF3,0xFF,0x44,0x8B,0xC0,0x48,0x8D,0x55,0x50,0x49,0x8B,0xCF,0xE8,0x62,0x33,0xFA,0xFF},23},
    {0x8FC882,{0x48,0x8B,0x4D,0x50,0x48,0x81,0xC1,0x28,0x02,0x00,0x00,0x48,0x8D,0x95,0xF0,0x00,0x00,0x00,0xE8,0x77,0x37,0xEF,0xFF},23},
    {0x8FC901,{0x4C,0x8D,0x0D,0x88,0x30,0x77,0x01,0x4C,0x8D,0x05,0x51,0x30,0x77,0x01,0x33,0xD2,0x48,0x8B,0x8B,0x00,0x02,0x00,0x00},23},
    {0x8FC918,{0xE8,0x8D,0xDE,0x9D,0x00},5},
    {kFindIndex,{0x40,0x53,0x48,0x83,0xEC,0x40,0x4C,0x8B,0xC2,0x48,0x8D,0x54,0x24,0x20,0xE8,0x1D},16},
    {kListAt,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x30,0x48,0x8B,0xF2,0x4C,0x8B,0xC9},21},
    {0x7F0016,{0x48,0x63,0x41,0x20,0x48,0x8B,0xFA,0x85,0xC0,0x0F,0x88,0xDE,0x00,0x00,0x00,0x48,0x3B,0x41,0x18},19},
    {0x7F002F,{0x48,0xC1,0xE0,0x04,0x48,0x03,0x41,0x08},8},
    {kPayloadType+0x10,{'.','?','A','V','U','s','e','r','P','a','y','l','o','a','d','@'},16},
    {kMemberType+0x10,{'.','?','A','V','M','e','m','b','e','r','I','n','f','o','@','H','U','i','R','o','o','m','@'},23},
};

bool memberOk=false;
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
// A shared_ptr's use given back (ctrl's vtable: _Destroy, then _Delete_this with the last weak reference).
void Release(SharedUser& s) noexcept {
    unsigned char* const ctrl=s.ctrl;
    s=SharedUser{};
    if(!ctrl || !Readable(ctrl,16) || InterlockedDecrement(reinterpret_cast<volatile long*>(ctrl+8))!=0)return;
    void** const vt=Peek<void**>(ctrl);
    if(!vt || !Readable(vt,16))return;
    using DestroyFn=void(__fastcall*)(void*);
    reinterpret_cast<DestroyFn>(vt[0])(ctrl);
    if(InterlockedDecrement(reinterpret_cast<volatile long*>(ctrl+12))==0)reinterpret_cast<DestroyFn>(vt[1])(ctrl);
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
    memberOk=true;
    for(const Sig& sig:kMemberSigs)
        if(!Matches(sig.rva,sig.bytes,sig.size)){
            memberOk=false;
            Log("ROOMNATIVE REFUSED: a member's own menu: the code at EDF+0x%X is not as expected",sig.rva);
            break;
        }
    Log("ROOMNATIVE installed: chat=%d kick=%d member menu=%d",chatOk ? 1 : 0,kickOk ? 1 : 0,memberOk ? 1 : 0);
    return chatOk;
}

bool NativeChatReady() noexcept { return chatOk; }
bool NativeKickReady() noexcept { return kickOk; }
bool NativeMemberReady() noexcept { return memberOk; }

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
        Release(local);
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

bool OpenNativeMember(unsigned char* room,const char* id) noexcept {
    if(!memberOk || !room || !id || !*id)return false;
    SharedUser list{};
    bool opened=false;
    __try {
        struct { const wchar_t* text; std::uint64_t unused,size,capacity; } name{L"PlayersGroup",0,12,12};   // std::wstring past 7
        using FindFn=int(__fastcall*)(unsigned char*,const void*);
        using AtFn=SharedUser*(__fastcall*)(unsigned char*,SharedUser*,int);
        using CastFn=unsigned char*(__cdecl*)(void*,long,void*,void*,int);
        const int at=reinterpret_cast<FindFn>(image+kFindIndex)(room,&name);
        if(at>=0)reinterpret_cast<AtFn>(image+kListAt)(room,&list,at);
        unsigned char* const children=list.ptr ? list.ptr+kListChildren : nullptr;
        const unsigned char* const data=children ? Peek<const unsigned char*>(children+kChildData) : nullptr;
        const std::size_t count=children ? Peek<std::size_t>(children+kChildCount) : 0;
        for(int i=0;data && count<=256 && i<static_cast<int>(count) && !opened;++i){
            const unsigned char* const weak=data+static_cast<std::size_t>(i)*16;
            const unsigned char* const child=Peek<const unsigned char*>(weak);
            const unsigned char* const ctrl=Peek<const unsigned char*>(weak+8);
            if(!child || !ctrl || Peek<long>(ctrl+8)<=0)continue;
            void* const payload=Peek<void*>(child+kPayload);
            const unsigned char* const info=payload ? reinterpret_cast<CastFn>(image+kDynamicCast)(payload,0,image+kPayloadType,image+kMemberType,0) : nullptr;
            char his[kIdCap];
            if(!info || !PuidText(UserPuid(info),his) || std::strcmp(his,id))continue;
            auto* const cursor=reinterpret_cast<std::int32_t*>(children+kChildCursor);
            const std::int32_t was=*cursor;
            *cursor=i;
            __try { reinterpret_cast<void(__fastcall*)(unsigned char*,void*)>(image+kProfile)(room,nullptr);opened=true; }
            __finally { *cursor=was; }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){ opened=false; }
    Release(list);
    Log("ROOMNATIVE a member's own menu %s",opened ? "opened" : "not opened (no panel of his)");
    return opened;
}

}  // namespace crew::roomnative
