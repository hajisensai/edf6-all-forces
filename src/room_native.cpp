// Native HUiRoom direct integration (src/room_native.h).
#include "room_native.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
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
constexpr std::size_t kRoomMembersVec=0x900;     // std::vector<shared_ptr<MemberInfo>>: +0 data, +0x10 size (or +8 end)
constexpr std::size_t kRoomNameValid=0x960, kRoomNameStr=0x968;
constexpr std::size_t kRoomDiffValid=0x988, kRoomDiffVal=0x98C;
constexpr std::size_t kRoomArmorValid=0x990, kRoomArmorVal=0x991;
constexpr std::size_t kRoomWeaponValid=0x992, kRoomWeaponVal=0x993;
constexpr std::size_t kRoomPassValid=0x9A8, kRoomPassStr=0x9B0;
constexpr std::size_t kRoomLeaving=0x770;

// Functions
constexpr unsigned kSendTextChat=0x722AD0;        // bool(Chat_Room*, const int32* senderId, const int32* targetId, const wchar_t* text)
constexpr unsigned kGetLocalUser=0x12BCF50;       // shared_ptr<User>*(RoomImpl*, shared_ptr<User>* out)
constexpr unsigned kRoomKick=0x8FB620;            // void(HUiRoom*, weak_ptr<User>*)
constexpr unsigned kSetExitCode=0x7E3180;
constexpr unsigned kCloseScreen=0x7E2EB0;
constexpr unsigned kTransition=0x84B950;
constexpr unsigned kCloseTransition=0x17FDC10;

// Compact entry byte signatures verified against EDF.dll 0x678CCB46
const unsigned char kSetExitCodeSig[]={0x48,0x83,0xEC,0x28,0x89,0x0D,0x4E,0x08,0x8D,0x01};
const unsigned char kCloseScreenSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xD9,0xFF,0x50,0x38};
const unsigned char kTransitionSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7C,0x24,0x20,0x41,0x56};
const wchar_t kCloseTransitionText[]=L"CLOSE_TRANSITION";

bool chatOk=false;
bool leaveOk=false;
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

}  // namespace

bool InstallRoomNative() noexcept {
    if(!image)return false;
    leaveOk=Matches(kSetExitCode,kSetExitCodeSig,sizeof kSetExitCodeSig) &&
            Matches(kCloseScreen,kCloseScreenSig,sizeof kCloseScreenSig) &&
            Matches(kTransition,kTransitionSig,sizeof kTransitionSig) &&
            Readable(image+kCloseTransition,sizeof kCloseTransitionText) &&
            std::memcmp(image+kCloseTransition,kCloseTransitionText,sizeof kCloseTransitionText)==0;
    // Chat and kick entry points verified present inside EDF.dll code section
    chatOk=Readable(image+kSendTextChat,16) && Readable(image+kGetLocalUser,16);
    kickOk=Readable(image+kRoomKick,16);
    Log("ROOMNATIVE installed: chat=%d leave=%d kick=%d",chatOk ? 1 : 0,leaveOk ? 1 : 0,kickOk ? 1 : 0);
    return leaveOk || chatOk;
}

bool NativeChatReady() noexcept { return chatOk; }
bool NativeLeaveReady() noexcept { return leaveOk; }
bool NativeKickReady() noexcept { return kickOk; }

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

        // Real member display names from HUiRoom + 0x900 (std::vector<shared_ptr<MemberInfo>>)
        const unsigned char* vecBegin=Peek<const unsigned char*>(room+kRoomMembersVec);
        const unsigned char* vecEnd=Peek<const unsigned char*>(room+kRoomMembersVec+8);
        if(vecBegin && vecEnd>vecBegin){
            const std::size_t bytes=static_cast<std::size_t>(vecEnd-vecBegin);
            const std::size_t count=bytes/16;
            if(count<=static_cast<std::size_t>(kMaxNativeMembers) && Readable(vecBegin,bytes)){
                for(std::size_t i=0;i<count;++i){
                    const unsigned char* info=Peek<const unsigned char*>(vecBegin+i*16);
                    if(info && Readable(info,0x40))
                        ReadMsvcWString(info+0x10,out->memberName[out->memberCount],kNameCap);
                    ++out->memberCount;
                }
            }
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

        struct SharedUser { unsigned char* ptr=nullptr; unsigned char* ctrl=nullptr; };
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

bool LeaveNativeRoom(unsigned char* room) noexcept {
    if(!leaveOk || !image || !room || !Readable(room,kRoomLeaving+1))return false;
    __try {
        room[kRoomLeaving]=1;
        using SetExitFn=void(__fastcall*)(int);
        using CloseFn=void(__fastcall*)(unsigned char*);
        using TransFn=void(__fastcall*)(unsigned char*,const wchar_t*);
        reinterpret_cast<SetExitFn>(image+kSetExitCode)(1);
        reinterpret_cast<CloseFn>(image+kCloseScreen)(room);
        reinterpret_cast<TransFn>(image+kTransition)(room,reinterpret_cast<const wchar_t*>(image+kCloseTransition));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}

bool KickNativeMember(unsigned char* room,int memberIndex) noexcept {
    if(!kickOk || !image || !room || memberIndex<0 || !Readable(room,kRoomMembersVec+16))return false;
    __try {
        const unsigned char* vecBegin=Peek<const unsigned char*>(room+kRoomMembersVec);
        const unsigned char* vecEnd=Peek<const unsigned char*>(room+kRoomMembersVec+8);
        if(!vecBegin || vecEnd<=vecBegin)return false;
        const int count=static_cast<int>((vecEnd-vecBegin)/16);
        if(memberIndex>=count)return false;
        const unsigned char* info=Peek<const unsigned char*>(vecBegin+static_cast<std::size_t>(memberIndex)*16);
        if(!info || !Readable(info,0xB0))return false;
        struct WeakUser { void* ptr=nullptr; unsigned char* ctrl=nullptr; };
        WeakUser w{};
        w.ptr=Peek<void*>(info+0x98);
        w.ctrl=Peek<unsigned char*>(info+0xA0);
        if(!w.ptr || !w.ctrl)return false;
        // HUiRoom::Kick (0x8FB620) takes ownership of the passed weak_ptr; bump weak refcount first.
        InterlockedIncrement(reinterpret_cast<volatile long*>(w.ctrl+12));
        using KickFn=void(__fastcall*)(unsigned char*,WeakUser*);
        reinterpret_cast<KickFn>(image+kRoomKick)(room,&w);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}

}  // namespace crew::roomnative
