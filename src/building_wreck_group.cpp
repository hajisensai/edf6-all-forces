#include "building_wreck_group.h"
#include "building_wreck_group_logic.h"
#include "collision_group_native.h"
#include "edf/patch.h"
#include <mutex>

namespace crew {
namespace {
std::mutex wreckLock;
wreckgroup::Wrecks wrecks;
thread_local std::uint32_t building=0;

// 0x12C737, in the CrashModel ctor: the group all its pieces get (+0x2B8).
std::uint32_t __fastcall ModelGroup(void* filter) {
    if(building)return building;
    return reinterpret_cast<std::uint16_t(__fastcall*)(void*)>(image+collisiongroup::kNewGroup)(filter);
}
// 0x131475, a piece's body made: its filter info from the model's group.
constexpr unsigned kPieceInfo=0x1060B0;
std::uint32_t __fastcall ModelPieceInfo(void* filter,std::uint32_t group,std::uint32_t sub,std::uint32_t dont) {
    const auto stock=reinterpret_cast<std::uint32_t(__fastcall*)(void*,std::uint32_t,std::uint32_t,std::uint32_t)>(image+kPieceInfo)(
        filter,group,sub,dont);
    std::lock_guard<std::mutex> lock(wreckLock);
    return wreckgroup::PieceInfo(wrecks,stock);
}
// A piece's info made anew from the one it has (`now`): linked 0x13AA4D (its own body) / 0x13AB00 (its neighbours'), cut
// loose 0x13763E.
constexpr unsigned kRegroup=0x1061A0,kRegroupCalls[]={0x13763E,0x13AA4D,0x13AB00};
std::uint32_t __fastcall ModelRegroup(void* filter,std::uint32_t sub,std::uint32_t dont,std::uint32_t now) {
    const auto stock=reinterpret_cast<std::uint32_t(__fastcall*)(void*,std::uint32_t,std::uint32_t,std::uint32_t)>(image+kRegroup)(
        filter,sub,dont,now);
    std::lock_guard<std::mutex> lock(wreckLock);
    return wreckgroup::Regrouped(wrecks,now,stock);
}
}

bool InstallBuildingWreckGroups() noexcept {
    if(!collisiongroup::NativeMatches())return false;
    bool changed=false;
    for(const unsigned call:kRegroupCalls)
        if(!edf::RedirectCall(image+call,image+kRegroup,reinterpret_cast<void*>(&ModelRegroup),changed))return false;
    return edf::RedirectCall(image+0x12C737,image+collisiongroup::kNewGroup,reinterpret_cast<void*>(&ModelGroup),changed) &&
           edf::RedirectCall(image+0x131475,image+kPieceInfo,reinterpret_cast<void*>(&ModelPieceInfo),changed);
}
std::uint32_t NewBuildingWreck() noexcept {
    const void* const filter=collisiongroup::Filter();
    std::lock_guard<std::mutex> lock(wreckLock);
    return wrecks.New(filter,&collisiongroup::NewGroup);
}
void BuildingWreckQueue(const void* init,std::uint32_t group) noexcept {
    std::lock_guard<std::mutex> lock(wreckLock);
    wrecks.Queue(init,group);
}
std::uint32_t BuildingWreckTake(const void* init) noexcept {
    std::lock_guard<std::mutex> lock(wreckLock);
    return wrecks.Take(init);
}
void ResetBuildingWrecks() noexcept {
    std::lock_guard<std::mutex> lock(wreckLock);
    wrecks.Clear();
}
BuildingWreckScope::BuildingWreckScope(std::uint32_t group) noexcept : saved(building) { building=group; }
BuildingWreckScope::~BuildingWreckScope() noexcept { building=saved; }
}
