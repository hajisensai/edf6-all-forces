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
    // The host's motion at this pose, for the guests' extrapolation (building_sync_logic.h Predict): velocity (m/s),
    // Euler angle rates (rad/s, the integrator's spin), acceleration (m/s^2: gravity in free fall, else none), and how
    // far the group can still drop before its lowest point meets the floor under it (m; 0 while it rests on something).
    Vec3 velocity{},spin{},accel{};
    float clearance=0;
};
// Only value fields of GameDamageInfo used by the native CrashModel constructor.
// References, hit arrays and native shape IDs belong to the machine that created them.
struct Break {
    std::uint32_t record=0,part=0,type=0,flags=0,seed=0;
    Vec3 centre{},direction{},contact{};
    float radius=0;
};
// One stage of a collapse for the effects (building_structure_runtime.h BuildingCollapseFx): kind 0 crack, 1 release,
// 2 impact, 3 settle; ground: the height its dust spreads on.
struct Fx {
    std::uint32_t record=0,kind=0;
    Vec3 pos{};
    float ground=0,weight=0,footX=0,footZ=0,speed=0,yaw=0;
};
// A guest's view of a building it could not replay a row on (BuildingReplayStatus).
enum class Replay : std::uint32_t {
    waiting,    // its object is not there yet (the map still streams it): try again later
    live,       // there and managed: the row itself failed
    finished,   // already destroyed whole: nothing left to replay
    unmanaged   // there, but this machine does not split it (its model refused here)
};
constexpr std::uint32_t kMaxParts=4096,kFoundation=kMaxParts;
// Host: the journal's state (a guest pulls it, a joining guest too).
void Broken(const Break& part) noexcept;
void Moved(const Group& group) noexcept;
// Host: pushed to every guest at once and never kept (a guest that joins later does not see them).
void Effect(const Fx& fx) noexcept;
// The group's parts the host handed to the native CrashModel at this pose (seed: the building's +0x1f0 then).
void Shattered(const Group& pose,std::uint32_t seed) noexcept;
bool Authoritative() noexcept;
void Clear() noexcept;
void Suspend() noexcept;
void Tick(std::uint64_t data,std::uint32_t run) noexcept;
}
