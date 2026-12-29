#pragma once
// The Havok group filter's 32-bit collision filter info as EDF.dll composes and tests it (pure: tests/collision_group_test.cpp).
//
// Reverse-engineered (docs/re/havok-group-filter-re.md):
//   compose 0xD929F0(layer, group, sub, dont) = ((group<<5 | dont)<<5 | sub)<<5 | layer:
//     bits 0-4 the layer, 5-9 the subsystem id, 10-14 the subsystem it does not collide with, 15-30 the system group.
//   isCollisionEnabled 0xD93700(a, b): both in the same non-zero group: no contact when a's "don't" is b's sub or a's sub
//     is b's "don't" (and the layers are never asked); otherwise (different groups, or group 0) the layer table at
//     filter+0x24: bit (layer a) of row (layer b).
//   a new group 0x1061C0(the CollisionFilter wrapper *(image+0x20B2970)) = ++filter->nextFreeSystemGroup (the ragdoll's
//     0x6E69A0 and MapObject_CrashModel 0x12C2C0 take theirs there; a vehicle's flight body stays in group 0).
#include <cstdint>

namespace crew {
namespace collisiongroup {

constexpr std::uint32_t Compose(std::uint32_t layer,std::uint32_t group,std::uint32_t sub,std::uint32_t dont) noexcept {
    return ((((group<<5)|dont)<<5|sub)<<5)|layer;
}
constexpr std::uint32_t Layer(std::uint32_t info) noexcept { return info&0x1Fu; }
constexpr std::uint32_t Sub(std::uint32_t info) noexcept { return (info>>5)&0x1Fu; }
constexpr std::uint32_t Dont(std::uint32_t info) noexcept { return (info>>10)&0x1Fu; }
constexpr std::uint32_t Group(std::uint32_t info) noexcept { return (info>>15)&0xFFFFu; }

enum class Verdict { apart, contact, layers };   // kept apart by the group, in contact by it, or left to the layer table
constexpr Verdict ByGroup(std::uint32_t a,std::uint32_t b) noexcept {
    if(((a^b)&0x7FFF8000u)!=0u || (a&0x7FFF8000u)==0u)return Verdict::layers;
    if(Dont(b)==Sub(a))return Verdict::apart;
    return Sub(b)!=Dont(a) ? Verdict::contact : Verdict::apart;
}

// The Arsenal Bird's family (the mother and its M101s): every flight body of it in one group, each sub 1 and "don't" 1,
// so no two of them ever touch (the mother and a child, two children) while every other contact still goes by its own
// layer. A body already in another group (some other system took it) is left as it is: 0 = leave it.
constexpr std::uint32_t kFamilySub=1u,kFamilyDont=1u;
constexpr std::uint32_t FamilyInfo(std::uint32_t current,std::uint32_t group) noexcept {
    if(group==0u || group>0xFFFFu)return 0u;
    if(Group(current)!=0u && Group(current)!=group)return 0u;
    const std::uint32_t want=Compose(Layer(current),group,kFamilySub,kFamilyDont);
    return want==current ? 0u : want;
}

}  // namespace collisiongroup
}  // namespace crew
