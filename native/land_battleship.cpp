// The moving fortress normally assigns all live batteries to team 1 on update.
// Only our marked support ship owns allied batteries. Keep EDF's registration
// decision intact so that parts are not counted as separate mission units.
#pragma warning(push)
#pragma warning(disable:4201)
#include "PluginAPI.h"
#pragma warning(pop)
#include "edf/host.h"
#include "edf/layout.h"
#include "edf/memory.h"
#include <cstring>

namespace {
unsigned char* image=nullptr;
constexpr std::size_t kPartAssignment=0x4C75FB;
constexpr std::size_t kSetTeam=0x54EE70;
constexpr std::size_t kPartOwner=0x5C8;
constexpr std::size_t kMovingFortress=0x17C6900;
constexpr std::size_t kFindKey=0x528A0;
constexpr int kFriendly=2;
using SetTeamFn=bool(__fastcall*)(void*,int,bool);
using KeyFn=const void*(__fastcall*)(void*,const wchar_t*);

bool __fastcall AssignBattery(unsigned char* part,int team,bool registered) {
    // EDF has a strong reference to this part and is updating its parent here.
    auto* parent=edf::At<unsigned char*>(part,kPartOwner);
    if(parent && edf::At<void*>(parent,0)==image+kMovingFortress &&
       edf::At<int>(parent,edf::kTeam)==kFriendly &&
       reinterpret_cast<KeyFn>(image+kFindKey)(parent+0xA0,L"edf6vc_land_battleship")) {
        team=kFriendly;
    }
    return reinterpret_cast<SetTeamFn>(image+kSetTeam)(part,team,registered);
}
} // namespace

extern "C" __declspec(dllexport) bool EDFMLAPI EML6_Load(PluginInfo* info) {
    if(!info)return false;
    info->infoVersion=PluginInfo::MaxInfoVer;
    info->name="EDF6 Land Battleship Support";
    info->version=PLUG_VER(1,0,0,0);
    image=edf::IdentifyImage(GetModuleHandleW(L"EDF.dll"));
    constexpr unsigned char assignment[]={0xBA,0x01,0x00,0x00,0x00,0x48,0x8B,0xCE};
    if(!image || std::memcmp(image+kPartAssignment-sizeof(assignment),assignment,sizeof(assignment)))return false;
    bool changed=false;
    return edf::RedirectCall(image+kPartAssignment,image+kSetTeam,reinterpret_cast<void*>(&AssignBattery),changed)
        || changed;
}
