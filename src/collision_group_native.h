#pragma once
// The game's own calls on a body's collision filter info (collision_group_logic.h; docs/re/havok-group-filter-re.md §1).
// Game thread, or where the game itself calls them.
#include "collision_group_logic.h"
#include "edf_layout.h"
#include "memory.h"
#include <cstdint>

namespace crew {
namespace collisiongroup {

constexpr unsigned kNewGroup=0x1061C0,kFilterInfo=0x11B1240,kSetFilterInfo=0x11B1840,kGroupFilterWrapper=0x20B2970;

inline bool NativeMatches() noexcept {
    static constexpr unsigned char newGroup[]={0x48,0x8B,0x41,0x08,0xFF,0x40,0x20,0x0F,0xB7,0x40,0x20,0xC3};
    static constexpr unsigned char filterInfo[]={
        0x48,0x83,0xEC,0x28,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x8B,0x91,0xF0,0x00,0x00,0x00,0x48,
        0x8B,0x48,0x58,0x48,0x8B,0x41,0x20,0x48,0x83,0xC1,0x20,0xFF,0x90,0x80,0x00,0x00,0x00,0x8B,
        0x80,0x8C,0x00,0x00,0x00};
    static constexpr unsigned char setFilterInfo[]={
        0x48,0x83,0xEC,0x38,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x45,0x33,0xC9,0x4C,0x8B,0x58,0x58,
        0x41,0x0F,0xB6,0xC0,0x44,0x8B,0xC2,0x8B,0x91,0xF0,0x00,0x00,0x00};
    return Matches(kNewGroup,newGroup,sizeof newGroup) && Matches(kFilterInfo,filterInfo,sizeof filterInfo) &&
           Matches(kSetFilterInfo,setFilterInfo,sizeof setFilterInfo);
}
// The group filter of the physics world in play (null: none). Groups are numbers of its counter: another filter, other groups.
inline const void* Filter() noexcept {
    void* const wrapper=*reinterpret_cast<void**>(image+kGroupFilterWrapper);
    return wrapper && Readable(wrapper,16) ? *reinterpret_cast<const void* const*>(static_cast<unsigned char*>(wrapper)+8) : nullptr;
}
// The next free group of that filter (Filter() is not null).
inline std::uint32_t NewGroup() noexcept {
    return reinterpret_cast<std::uint16_t(__fastcall*)(void*)>(image+kNewGroup)(*reinterpret_cast<void**>(image+kGroupFilterWrapper));
}
// A body's filter info, by its wrapper; written with the contacts it has refiltered, as the game itself always does.
inline std::uint32_t Info(const void* body) noexcept {
    return reinterpret_cast<std::uint32_t(__fastcall*)(const void*)>(image+kFilterInfo)(body);
}
inline void SetInfo(void* body,std::uint32_t info) noexcept {
    reinterpret_cast<void(__fastcall*)(void*,std::uint32_t,bool)>(image+kSetFilterInfo)(body,info,true);
}
// The body put in the family `group` (FamilyInfo); one of another system's group is left as it is.
inline void Join(void* body,std::uint32_t group) noexcept {
    if(const std::uint32_t want=FamilyInfo(Info(body),group))SetInfo(body,want);
}

}  // namespace collisiongroup
}  // namespace crew
