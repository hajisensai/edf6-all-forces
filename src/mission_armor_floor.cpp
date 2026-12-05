#include "mission_armor_floor.h"
#include "edf_layout.h"
#include "memory.h"
#include "weapon_equip.h"
#include <atomic>
#include <cstring>

namespace crew::missionarmor {
namespace {
constexpr unsigned kGameStatus=0x20B2890,kRoomArmorSwitch=0x14C50,kConfig=0x130;
constexpr unsigned kCap=0xD8130,kBase=0xE3470,kGain=0xE34A0,kConvert=0xDE250,kSelectedHp=0xD7BD0;
constexpr unsigned kArmorWriteSite=0x77387D,kWriteInteger=0x12B5580;
using CapFn=int(__fastcall*)(void*);
using ClassValue=float(__fastcall*)(void*,int);
using Convert=float(__fastcall*)(void*,int,unsigned);
using SelectedHp=float(__fastcall*)(void*,int,int);
using WriteInteger=void(__fastcall*)(void*,unsigned);
std::atomic<bool> installed{false};

int ActiveCap(unsigned char* gs) noexcept {
    return installed.load(std::memory_order_acquire) && gs && At<int>(gs,kRoomArmorSwitch)>0 ?
           reinterpret_cast<CapFn>(image+kCap)(gs) : -1;
}
unsigned Points(unsigned char* gs,int cls,unsigned selected,int cap) noexcept {
    if(cap<0 || !gs || cls<0 || cls>=wequip::ClassCount())return selected;
    const float base=reinterpret_cast<ClassValue>(image+kBase)(gs+kConfig,cls);
    const float gain=reinterpret_cast<ClassValue>(image+kGain)(gs+kConfig,cls);
    return EffectivePoints(selected,cap,base,gain);
}

// The player constructor uses the result for both +0x2F4 (maximum) and +0x2F8
// (initial HP). The three soldier status display paths use the same conversion.
float __fastcall EffectiveHp(unsigned char* gs,int cls,unsigned points) noexcept {
    return reinterpret_cast<Convert>(image+kConvert)(gs,cls,Points(gs,cls,points,ActiveCap(gs)));
}

float __fastcall RoomMemberHp(unsigned char* gs,int player,int cls) noexcept {
    const int cap=ActiveCap(gs);
    if(cap<0 || player<0 || player>=wequip::kPlayers || cls<0 || cls>=wequip::ClassCount())
        return reinterpret_cast<SelectedHp>(image+kSelectedHp)(gs,player,cls);
    const unsigned selected=At<unsigned>(gs,0x6F88+static_cast<unsigned>(player)*0x3E60+static_cast<unsigned>(cls)*4);
    return reinterpret_cast<Convert>(image+kConvert)(gs,cls,Points(gs,cls,selected,cap));
}

// The stock sender and Coop's batched relay both use this field in the same
// serializer. EDX already contains the stock upper clamp. The record stays read-only.
void __fastcall WriteArmor(void* stream,unsigned points,const unsigned char* record,int cap) noexcept {
    if(cap>=0 && installed.load(std::memory_order_acquire))
        points=Points(At<unsigned char*>(image,kGameStatus),At<int>(record,4),points,cap);
    reinterpret_cast<WriteInteger>(image+kWriteInteger)(stream,points);
}

bool InstallArmorWrite() noexcept {
    unsigned char* site=image+kArmorWriteSite;
    unsigned char expected[5];
    if(!edf::BuildRedirect(site,sizeof(expected),image+kWriteInteger,edf::Branch::kCall,expected))return false;
    unsigned char adapter[]={
        0x4D,0x89,0xF0,              // mov r8,r14: record
        0x41,0x89,0xD9,              // mov r9d,ebx: session's armor cap
        0x48,0xB8,0,0,0,0,0,0,0,0,  // mov rax,WriteArmor
        0xFF,0xE0                    // jmp rax (keep original RCX, EDX and return address)
    };
    const auto write=&WriteArmor;
    std::memcpy(adapter+8,&write,sizeof(write));
    return edf::RedirectToCode(site,expected,sizeof(expected),adapter,sizeof(adapter))!=nullptr;
}
}

bool Install() noexcept {
    struct Site { unsigned rva,target; void* hook; };
    const Site sites[]={
        {0x5A40CB,kConvert,reinterpret_cast<void*>(&EffectiveHp)},
        {0x883D1E,kConvert,reinterpret_cast<void*>(&EffectiveHp)},
        {0x88437D,kConvert,reinterpret_cast<void*>(&EffectiveHp)},
        {0x884820,kConvert,reinterpret_cast<void*>(&EffectiveHp)},
        {0x7480AC,kSelectedHp,reinterpret_cast<void*>(&RoomMemberHp)},
    };
    for(const Site& site:sites) {
        bool changed=false;
        if(!RedirectCall(image+site.rva,image+site.target,site.hook,changed) && !changed)return false;
    }
    if(!InstallArmorWrite())return false;
    installed.store(true,std::memory_order_release);
    return true;
}
}  // namespace crew::missionarmor
