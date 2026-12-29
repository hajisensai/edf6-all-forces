#include "mission_armor_floor.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "weapon_equip.h"
#include "level_cap_logic.h"
#include <atomic>
#include <cstdint>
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

// 线下护甲上限（docs/re/weapon-level-cap-re.md §4c）：原版护甲上限 0xD8130 只有联机代码在用（会话 0x7865A0、出击发送
// 0x78EA9C、房间界面 0x902783；0xAC1A0 是丢弃结果的脚本绑定），线下模式的成员 7 元素 7 又是整数 0，线下没有可挂的原版
// 读取点。所以线下在本文件已有的 HP 换算点（玩家建造 0x5A40CB 与三处装备状态）按同一上限换算：上限取同内容号联机模式
// 的成员 7 元素 7，由原版 0xE06B0 按本关难度与进度插值（0xE06B0 只读 cfg+0x18 的模式节点，给它一个只有 +0x18 的 cfg），
// 再走与联机房间相同的五分之一保底（EffectivePoints）。
constexpr std::size_t kGsModes=0x20,kGsModeCount=0x30,kGsModeNode=0x148,kModeNode=0x10,kGsDifficulty=0x4C;
constexpr std::size_t kMemberOnline=0x68,kMemberContent=0x74,kMemberType=0x80;
constexpr unsigned kStockArmorCap=0xE06B0,kProgress=0xD7B60;
constexpr std::uint32_t kModesMost=256;
using StockCapFn=int(__fastcall*)(void*,int,float);
using ProgressFn=float(__fastcall*)(void*);
struct NodeCfg { unsigned char before[0x18]; const unsigned char* node; };   // 0xE06B0 的 cfg：只读 +0x18

bool Member(const unsigned char* node,std::size_t member,int* out) noexcept {
    if(!node || !Readable(node+8,4))return false;
    const auto at=At<std::int32_t>(node,8);
    if(!Readable(node+at+member,4))return false;
    *out=At<std::int32_t>(node+at,member);
    return true;
}
const unsigned char* ModeNode(unsigned char* const* modes,std::uint32_t i) noexcept {
    unsigned char* mode=Readable(modes+i,8) ? modes[i] : nullptr;
    return mode && Readable(mode+kModeNode,8) ? At<const unsigned char*>(mode,kModeNode) : nullptr;
}
int OfflineArmorCapRaw(unsigned char* gs) noexcept {
    static int loggedContent=-1;
    __try {
        int content=-1;
        if(!gs || !Readable(gs+kGsModeNode,8) || !Member(At<const unsigned char*>(gs,kGsModeNode),kMemberContent,&content))return -1;
        const auto count=At<std::uint32_t>(gs,kGsModeCount);
        unsigned char* const* modes=At<unsigned char* const*>(gs,kGsModes);
        if(!modes || count>kModesMost)return -1;
        levelcap::ModeFacts facts[kModesMost];
        for(std::uint32_t i=0;i<count;++i) {
            const unsigned char* node=ModeNode(modes,i);
            levelcap::ModeFacts& f=facts[i];
            f={-1,-1,-1};
            if(node){Member(node,kMemberOnline,&f.online);Member(node,kMemberContent,&f.content);Member(node,kMemberType,&f.type);}
        }
        const int twin=levelcap::OnlineTwin(facts,count,content);
        if(twin<0) {
            if(loggedContent!=content)Log("ARMORCAP offline content %d has no online mode: no armor cap",content);
            loggedContent=content;
            return -1;
        }
        const int difficulty=At<int>(gs,kGsDifficulty);
        if(difficulty<0 || difficulty>=5)return -1;
        NodeCfg cfg{};
        cfg.node=ModeNode(modes,static_cast<std::uint32_t>(twin));
        const float progress=reinterpret_cast<ProgressFn>(image+kProgress)(gs);
        return reinterpret_cast<StockCapFn>(image+kStockArmorCap)(&cfg,difficulty,progress);
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}

int ActiveCap(unsigned char* gs) noexcept {
    if(!installed.load(std::memory_order_acquire) || !gs)return -1;
    const bool offline=wequip::OfflineMode();
    const bool offlineOn=offline && wequip::OfflineCapInForce();
    const int roomSwitch=offline ? 0 : At<int>(gs,kRoomArmorSwitch);
    return levelcap::ArmorCap(offline,offlineOn,roomSwitch,roomSwitch>0 ? reinterpret_cast<CapFn>(image+kCap)(gs) : -1,
                              offlineOn ? OfflineArmorCapRaw(gs) : -1);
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
