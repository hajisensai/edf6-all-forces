#pragma once
#include <memory>
#include <vector>
#include <cstdint>
#include "plugin_net_logic.h"
#include "building_voxel_motion.h"
namespace terraindig { struct Destruct; }
namespace crew {
namespace buildingnet { struct Group; struct Break; }
using BuildingMap = std::shared_ptr<const terraindig::Destruct>(*)() noexcept;
bool InstallBuildingStructure(BuildingMap map) noexcept;
bool BuildingHooksReady() noexcept;
bool BuildingModeInEffect() noexcept;
std::size_t BuildingModelParts(std::uint32_t record) noexcept;
bool ReplayBuildingGroup(const buildingnet::Group&) noexcept;
bool ReplayBuildingBreak(const buildingnet::Break&) noexcept;
bool BreakBuildingOnContact(unsigned char* object,std::uint32_t ordinal,buildingmotion::Vec3 point,
                            buildingmotion::Vec3 direction) noexcept;
plugin_net::Channel BuildingNetChannel() noexcept;
bool ApplyBuildingGroundChange(std::uint32_t record,const std::vector<std::uint8_t>& before,
                              const std::vector<std::uint8_t>& after) noexcept;
void FinishMovingBuilding(unsigned char* object,unsigned char* gdi) noexcept;
}
