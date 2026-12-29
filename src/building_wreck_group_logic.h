#pragma once
// One collision group for all a building split into bodies leaves when it goes whole (pure: tests/building_wreck_group_test.cpp).
//
// The native gives every MapObject_CrashModel a group of its own (its ctor 0x12C2C0 calls 0x1061C0 at 0x12C737 and keeps
// it at +0x2B8), so the pieces of ONE model never meet: they are made touching each other, as they stood. A building that goes as
// the one body it was (building_split_whole.h) leaves a model a part instead: with a group each they meet by the layer table
// (24 against 24) and are pushed out of each other, tens of metres up.
//
// So every CrashModel of one such going joins one group as a family (collision_group_logic.h FamilyInfo: sub 1, "don't" 1, which is
// also what 0x13A520 gives linked pieces). The ground, vehicles, soldiers and other wrecks meet them by the layer table. Every
// machine its own numbers: nothing of it goes online.
#include "collision_group_logic.h"
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace crew {
namespace wreckgroup {

class Wrecks {
    const void* filter=nullptr;                              // the group filter the numbers below are of
    std::unordered_set<std::uint32_t> mine;                  // every number given out: pieces outlive their building
    std::unordered_map<const void*,std::uint32_t> queued;    // a CrashModel's queued init -> group, until it is built
public:
    // A group for what is about to go; `take` gives the filter's next free number (0, the number of no group, after 65535 of them:
    // the one after it).
    template<class Take>
    std::uint32_t New(const void* now,Take take) {
        if(!now)return 0;
        if(now!=filter){Clear();filter=now;}
        std::uint32_t group=take();
        if(!group)group=take();
        if(group)mine.insert(group);
        return group;
    }
    bool Owns(std::uint32_t group) const { return group && mine.count(group)!=0; }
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
    void Clear() {filter=nullptr;mine.clear();queued.clear();}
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

}  // namespace wreckgroup
}  // namespace crew
