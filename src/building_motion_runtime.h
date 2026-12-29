#pragma once
#include <cstdint>
#include <vector>
#include "building_voxel_motion.h"
namespace buildingdata { struct Fragment;struct Model;struct Part; }
namespace crew {
namespace buildingnet { struct Group; }
// How a group comes loose: its first velocity (world, m/s), and whether it is handed to the native CrashModel
// (shatterSeconds >= 0: after that long, or at once on a hard landing) or falls as one rigid piece (< 0).
struct DetachOptions {
    buildingmotion::Vec3 velocity{};
    float shatterSeconds=-1.f;
};
bool InstallBuildingMotion() noexcept;
// Read-only identity of this module's verified, installed Unit pose writer.
bool BuildingInstanceWriter(const void* table,const void* method) noexcept;
// Queue a removed part at the transform passed to the native wreck builder.
void BuildingCollisionRemoved(std::uint32_t record,const buildingdata::Part& part,const float* matrix) noexcept;
bool DetachBuildingGroup(unsigned char* object,const buildingdata::Model& model,const buildingdata::Fragment& fragment,
                         const std::vector<unsigned char*>& native,const std::vector<std::uint8_t>& present,
                         const DetachOptions& options={}) noexcept;
void UpdateBuildingVisualParts(unsigned char* object,const buildingdata::Model& model,
                               const std::vector<unsigned char*>& native,const std::vector<std::uint8_t>& present) noexcept;
// Which parts move, for all of a building's at once: the moving parts of `object` cleared from `parts` (a byte an ordinal).
void ExcludeMovingBuildingParts(const unsigned char* object,std::vector<std::uint8_t>& parts) noexcept;
// Where a moving part is now: the rigid move of its island from the part's placed pose.
bool BuildingPartPose(const unsigned char* object,std::uint32_t part,buildingmotion::RigidMove& out) noexcept;
void ForgetBuildingPart(const unsigned char* object,std::uint32_t part) noexcept;
// A physical group still needs to shatter or finish sinking. The building
// is not finished (destroyed whole) before (buildingmotion::BuildingKept).
bool BuildingReleasePending(const unsigned char* object) noexcept;
void BuildingMotionTick() noexcept;
void WakeBuildingFloor(float x0,float z0,float x1,float z1) noexcept;
void ResetBuildingMotion(bool restore) noexcept;
// Guest: the host's sample of a group. The guest eases from what it shows into the sample's extrapolation
// (building_sync_logic.h Follow) each BuildingMotionTick; snap: show the sample as it is (a shatter's pose).
// `built`: the model's parts laid out (all but a streamed prop's fallen storeys); the group's parts are below it.
bool ApplyBuildingPose(const buildingnet::Group&,unsigned char* object,const buildingdata::Model&,std::size_t built,bool snap=false) noexcept;
// Host: the published state of the moving group `part` belongs to (as Moved sends it). False: it is not moving.
bool BuildingGroupState(const unsigned char* object,std::uint32_t part,buildingnet::Group& out) noexcept;
}
