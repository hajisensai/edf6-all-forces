#pragma once
// One building, one collision group for everything of it that comes down (pure: tests/building_wreck_group_test.cpp).
//
// The native gives every MapObject_CrashModel a group of its own (its ctor 0x12C2C0 calls 0x1061C0 at 0x12C737 and keeps
// it at +0x2B8), so the pieces of ONE model never meet: they are made touching each other, as they stood. The storeys of a
// building we bring down go to the native one after another, a model each: with a group each they met by the layer table
// (24 against 24), and a storey broken 0.35 s into its fall, already most of a metre deep in the wreck of the one below it,
// was pushed out of it, storey after storey, tens of metres up. The same for a falling part's own bodies (layers 15..17
// against 24), moved by us as fixed bodies: nothing can push back.
//
// So the first thing of a building to come down takes one group, and every CrashModel and every loose part of that
// building joins it as a family (collision_group_logic.h FamilyInfo: sub 1, "don't" 1, which is also what 0x13A520 gives
// linked pieces). What still stands stays in group 0 and, as the ground, vehicles, soldiers and other buildings' wrecks,
// meets them by the layer table. Every machine its own numbers: nothing of it goes online.
#include "collision_group_logic.h"
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace crew {
namespace wreckgroup {

class Wrecks {
    const void* filter=nullptr;                              // the group filter the numbers below are of
    std::unordered_map<std::uint32_t,std::uint32_t> groups;  // building (its map record) -> group
    std::unordered_set<std::uint32_t> mine;                  // every number given out: pieces outlive their building's record
    std::unordered_map<const void*,std::uint32_t> queued;    // a CrashModel's queued init -> group, until it is built
public:
    // The group of building `record`; `take` gives the filter's next free number the first time (0, the number of no
    // group, after 65535 of them: the one after it).
    template<class Take>
    std::uint32_t Of(const void* now,std::uint32_t record,Take take) {
        if(!now)return 0;
        if(now!=filter){Clear();filter=now;}
        std::uint32_t& group=groups[record];
        if(!group)group=take();
        if(!group)group=take();
        if(group)mine.insert(group);
        return group;
    }
    bool Owns(std::uint32_t group) const { return group && mine.count(group)!=0; }
    // The record is no building's any more (another may get it): the next under it is a building of its own.
    void Gone(std::uint32_t record) { groups.erase(record); }
    // A queued init's address is reused: every copy says anew whose it is (0: none of ours).
    void Queue(const void* init,std::uint32_t group) {
        if(group)queued[init]=group;
        else queued.erase(init);
    }
    std::uint32_t Take(const void* init) {
        const auto it=queued.find(init);
        if(it==queued.end())return 0;
        const std::uint32_t group=it->second;
        queued.erase(it);
        return group;
    }
    void Clear() {filter=nullptr;groups.clear();mine.clear();queued.clear();}
};

// The filter info of a CrashModel's piece, `stock` as the native composes it (0x1060B0: layer 24, the model's group, 0, 0).
inline std::uint32_t PieceInfo(const Wrecks& wrecks,std::uint32_t stock) {
    const std::uint32_t group=collisiongroup::Group(stock);
    const std::uint32_t family=wrecks.Owns(group) ? collisiongroup::FamilyInfo(stock,group) : 0u;
    return family ? family : stock;
}
// The native regroups a model's own pieces later: 0x13A520 links neighbours (sub 1, "don't" 1), 0x137360 cuts one loose
// again as (1, 2) (0x13763E), which meets every other (1, 2) of the group. In a model's own group those are its own few
// neighbours; in a building's they are every storey's pieces, one inside the other: a building's stay the family.
inline std::uint32_t Regrouped(const Wrecks& wrecks,std::uint32_t now,std::uint32_t stock) {
    return wrecks.Owns(collisiongroup::Group(now)) ?
        collisiongroup::Compose(collisiongroup::Layer(now),collisiongroup::Group(now),collisiongroup::kFamilySub,collisiongroup::kFamilyDont) : stock;
}
// A building's own fixed body as it was placed (0x1060C0 and its like: a layer, no group), from its info now.
inline std::uint32_t PlacedInfo(const Wrecks& wrecks,std::uint32_t now) {
    return wrecks.Owns(collisiongroup::Group(now)) ? collisiongroup::Compose(collisiongroup::Layer(now),0,0,0) : now;
}

}  // namespace wreckgroup
}  // namespace crew
