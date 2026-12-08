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
// Host: a falling group (weight: DSTR weight, speed m/s) struck a standing part of the same building. The impact is a
// load on the part (building_structure_data.h ImpactLoad): it crushes the bearing contacts under it, or the part itself.
bool BuildingStruck(unsigned char* object,std::uint32_t ordinal,buildingmotion::Vec3 point,buildingmotion::Vec3 direction,
                    float weight,float speed) noexcept;
// Moving parts of a building handed to the native CrashModel where they are now (their island's pose). Host and
// guest alike (a guest's replay of the host's shatter, ReplayBuildingShatter).
bool ShatterBuildingParts(unsigned char* object,const std::vector<std::uint32_t>& parts,float weight,float speed) noexcept;
bool ReplayBuildingShatter(std::uint32_t record,const std::vector<std::uint32_t>& parts) noexcept;
// Whether the native debris has room for `parts` more parts this frame (docs/building-collapse-re.md §2.5).
bool BuildingDebrisRoom(std::size_t parts) noexcept;
// ini BuildingCollapseMode: shatter (the native pre-broken pieces) or rigid (whole parts fall).
bool BuildingShatterMode() noexcept;
// One stage of a collapse for the effects (gpufx collapse layers, the screen shake): kind 0 crack, 1 release,
// 2 impact, 3 settle; world position, DSTR weight, footprint (m), speed (m/s), building yaw (rad). Rate-limited per building.
void BuildingCollapseFx(std::uint32_t record,int kind,buildingmotion::Vec3 pos,float weight,float footX,float footZ,
                        float speed,float yaw) noexcept;
// Host: the collapse queue (crack -> sag -> release), once a frame before the motion step.
void BuildingCollapseTick() noexcept;
void ResetBuildingCollapse() noexcept;
plugin_net::Channel BuildingNetChannel() noexcept;
bool ApplyBuildingGroundChange(std::uint32_t record,const std::vector<std::uint8_t>& before,
                              const std::vector<std::uint8_t>& after) noexcept;
void FinishMovingBuilding(unsigned char* object,unsigned char* gdi) noexcept;
}
