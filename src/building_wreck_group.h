#pragma once
// building_wreck_group_logic.h on the game's own filter. Any thread, except where said.
#include <cstdint>

namespace crew {
bool InstallBuildingWreckGroups() noexcept;                    // false: not this EDF.dll
std::uint32_t BuildingWreckGroup(std::uint32_t record) noexcept;   // game thread; 0: no world
void BuildingWreckJoin(void* body,std::uint32_t record) noexcept;  // game thread: a part that came loose, one body of it
void BuildingWreckLeave(void* body) noexcept; // game thread: that body stands as placed again
void BuildingWreckQueue(const void* init,std::uint32_t group) noexcept;
std::uint32_t BuildingWreckTake(const void* init) noexcept;
void BuildingWreckGone(std::uint32_t record) noexcept;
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
