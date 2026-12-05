#pragma once
#include "building_voxel_motion.h"
#include <cstdint>
#include <vector>

namespace crew::buildingnet {
using buildingmotion::Vec3;
struct Group {
    std::uint32_t record=0;
    std::vector<std::uint32_t> parts;
    Vec3 origin{},centre{},angles{};
    float yaw=0;
    bool sleeping=false;
};
// Only value fields of GameDamageInfo used by the native CrashModel constructor.
// References, hit arrays and native shape IDs belong to the machine that created them.
struct Break {
    std::uint32_t record=0,part=0,type=0,flags=0,seed=0;
    Vec3 centre{},direction{},contact{};
    float radius=0;
};
constexpr std::uint32_t kMaxParts=4096,kFoundation=kMaxParts;
void Broken(const Break& part) noexcept;
void Moved(const Group& group) noexcept;
bool Authoritative() noexcept;
void Clear() noexcept;
void Suspend() noexcept;
void Tick(std::uint64_t data,std::uint32_t run) noexcept;
}
