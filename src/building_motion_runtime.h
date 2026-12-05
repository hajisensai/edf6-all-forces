#pragma once
#include <cstdint>
#include <vector>
namespace buildingdata { struct Fragment;struct Model; }
namespace crew {
namespace buildingnet { struct Group; }
bool InstallBuildingMotion() noexcept;
bool DetachBuildingGroup(unsigned char* object,const buildingdata::Model& model,const buildingdata::Fragment& fragment,
                         const std::vector<unsigned char*>& native,const std::vector<std::uint8_t>& present) noexcept;
void UpdateBuildingVisualParts(unsigned char* object,const buildingdata::Model& model,
                               const std::vector<unsigned char*>& native,const std::vector<std::uint8_t>& present) noexcept;
bool BuildingPartMoving(const unsigned char* object,std::uint32_t part) noexcept;
void ForgetBuildingPart(const unsigned char* object,std::uint32_t part) noexcept;
void BuildingMotionTick() noexcept;
void WakeBuildingFloor(float x0,float z0,float x1,float z1) noexcept;
void ResetBuildingMotion(bool restore) noexcept;
bool ApplyBuildingPose(const buildingnet::Group&,unsigned char* object,const buildingdata::Model&) noexcept;
}
