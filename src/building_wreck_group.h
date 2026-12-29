#pragma once
// building_wreck_group_logic.h on the game's own filter. Any thread, except where said.
#include <cstdint>

namespace crew {
bool InstallBuildingWreckGroups() noexcept;                    // false: not this EDF.dll
std::uint32_t NewBuildingWreck() noexcept;                     // a group for a building that goes now; 0: no world
void BuildingWreckQueue(const void* init,std::uint32_t group) noexcept;
std::uint32_t BuildingWreckTake(const void* init) noexcept;
void ResetBuildingWrecks() noexcept;
// Around the native's build of one CrashModel on this thread: the group its ctor gets (0: one of its own, as stock).
struct BuildingWreckScope {
    explicit BuildingWreckScope(std::uint32_t group) noexcept;
    ~BuildingWreckScope() noexcept;
    BuildingWreckScope(const BuildingWreckScope&)=delete;
    BuildingWreckScope& operator=(const BuildingWreckScope&)=delete;
private:
    std::uint32_t saved;
};
}
