#pragma once
#include <memory>
#include <vector>
#include <cstdint>
#include "plugin_net_logic.h"
#include "building_voxel_motion.h"
#include "building_sync.h"
namespace terraindig { struct Destruct; }
namespace crew {
using BuildingMap = std::shared_ptr<const terraindig::Destruct>(*)() noexcept;
bool InstallBuildingStructure(BuildingMap map) noexcept;
bool BuildingHooksReady() noexcept;
bool BuildingModeInEffect() noexcept;
// The room's building ids (building_sync.h; never 0): a map record as record + 1, a streamed prop (its Preload's record is this
// machine's slot, streamworld_props.h) as kStreamedBuilding | its prop id.
constexpr std::uint64_t kStreamedBuilding=std::uint64_t{1}<<63;
std::uint64_t BuildingId(std::uint32_t record) noexcept;
bool BuildingRecord(std::uint64_t id,std::uint32_t& record) noexcept;   // false: not here now
// The model's part count of the building the id names (0: none known).
std::size_t BuildingModelParts(std::uint64_t id) noexcept;
// streamworld_props.cpp: the record's object went (its prop let go, or made again): its collapse state goes with it.
void BuildingRecordGone(std::uint32_t record) noexcept;
// The collapses' rows (BUILDING CRACK / RELEASE / FX / DEBRIS spawn) logged without ini Debug too: the probe's fall.
void TraceBuildingCollapse(bool on) noexcept;
bool BuildingCollapseTraced() noexcept;   // on: the falling groups log each step as well (building_motion_runtime.cpp)
// The records with a collapse state now (game thread; streamworld_props.cpp's summary: its registrations' states go with them).
std::size_t BuildingCollapseStates() noexcept;
bool ReplayBuildingGroup(const buildingnet::Group&) noexcept;
bool ReplayBuildingBreak(const buildingnet::Break&) noexcept;
// Guest: where its rows of `record` stand when one could not be replayed (building_sync.cpp Tick).
buildingnet::Replay BuildingReplayStatus(std::uint32_t record) noexcept;
// Guest: a row of the host's does not fit this machine's building: the native destroys it whole here (once).
void AbandonBuildingReplay(std::uint32_t record) noexcept;
// Host: a falling group (weight: DSTR weight, speed m/s) struck a standing part of the same building. The impact is a
// load on the part (building_structure_data.h ImpactLoad): it crushes the bearing contacts under it, or the part itself.
bool BuildingStruck(unsigned char* object,std::uint32_t ordinal,buildingmotion::Vec3 point,buildingmotion::Vec3 direction,
                    float weight,float speed) noexcept;
// Host (and offline): moving parts of a building handed to the native CrashModel where they are now (their island's
// pose). Online the host pushes the group's pose with them (buildingnet::Shattered).
// ground: the floor under the group (its dust spreads there). False: nothing went (the group goes on rigid); either way
// the building is finished if nothing of it stands and none of its groups is still to shatter.
bool ShatterBuildingParts(unsigned char* object,const std::vector<std::uint32_t>& parts,float weight,float speed,
                          float ground,bool retired=false) noexcept;
// Guest: the host's shatter. The group is put at the host's pose first (no easing), then its parts go to the native
// CrashModel there (seed: the host's +0x1f0); `removed`: the parts that went. False: nothing went (not there yet).
bool ReplayBuildingShatter(const buildingnet::Group& pose,std::uint32_t seed,std::vector<std::uint32_t>& removed) noexcept;
// Whether the native debris has room for `parts` more parts this frame (docs/re/building-collapse-re.md §2.5).
bool BuildingDebrisRoom(std::size_t parts) noexcept;
// ini BuildingCollapseMode: shatter (the native pre-broken pieces) or rigid (whole parts fall).
bool BuildingShatterMode() noexcept;
// One stage of a collapse for the effects (gpufx collapse layers, the screen shake): kind 0 crack, 1 release,
// 2 impact, 3 settle; world position (crack / release: where the group parts; impact: the contact; settle: the face it
// rests on), the height of the ground or support its dust and plume spread on (gpufx CollapseEvent::ground), DSTR weight,
// footprint (m), speed (m/s), building yaw (rad). Rate-limited per building.
// The host pushes each one it plays to its guests (buildingnet::Effect); a guest plays only those (its own collapse
// never runs), through the same rate limit.
void BuildingCollapseFx(std::uint32_t record,int kind,buildingmotion::Vec3 pos,float ground,float weight,float footX,
                        float footZ,float speed,float yaw) noexcept;
void ReplayBuildingCollapseFx(const buildingnet::Fx& fx) noexcept;
// Host: the collapse queue (crack -> sag -> release), once a frame before the motion step.
void BuildingCollapseTick() noexcept;
void ResetBuildingCollapse() noexcept;
plugin_net::Channel BuildingNetChannel() noexcept;
bool ApplyBuildingGroundChange(std::uint32_t record,const std::vector<std::uint8_t>& before,
                              const std::vector<std::uint8_t>& after) noexcept;
void FinishMovingBuilding(unsigned char* object,unsigned char* gdi) noexcept;
}
