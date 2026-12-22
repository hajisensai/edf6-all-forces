// The ground under a prop in the AI's baked navigation graph (pylib/placenav.py makes a place's; the stock maps' are the same):
// each object's outline is cut out of the mesh as faces of a group of its own, and a path pays the group's toll to enter them
// (0xF1440) until the object's destruction opens the group (0xEC160 -> 0xF39A0). Pure: tools/streamworld_props_check.cpp.
#pragma once
#include <cstdint>
#include <cstring>

namespace crew::aiground {
constexpr std::uint32_t kMagic=0x4E564D44,kVersion=0x130;   // "DMVN"
// Whether the graph's metadata (an ai::World's +0x28) gives `record` a group: 0xF39A0's own reading of the links table
// (+8 entries, +0x10 the table's offset, u16 each, 0xFFFF none).
inline bool Links(const unsigned char* nvmd,std::uint32_t record) noexcept {
    if(!nvmd)return false;
    std::uint32_t head[5];
    std::memcpy(head,nvmd,sizeof head);
    if(head[0]!=kMagic || head[1]!=kVersion || record>=head[2])return false;
    std::uint16_t group;
    std::memcpy(&group,nvmd+static_cast<std::int32_t>(head[4])+static_cast<std::size_t>(record)*2,sizeof group);
    return group!=0xFFFF;
}
// What a prop's coming, going or falling does to the ground under it. `baked`: the graph knows the prop; `standing`: it is
// not destroyed (whether its model is attached is all one: a block's unloading fells nothing).
struct Change {
    bool open=false;      // its group opened: the graph's paths may cross
    bool recheck=false;   // the graph is not to be trusted there: the plugin's walkers take the grid router (nav_changes.h)
};
inline constexpr Change ChangeOf(bool baked,bool standing) noexcept {
    return {baked && !standing,!baked || !standing};
}
}  // namespace crew::aiground
