// The ground under a prop in the AI's baked navigation graph (pylib/placenav.py makes a place's; the stock maps' are the same):
// each object's outline is cut out of the mesh as faces of a group of its own, and a path pays the group's toll to enter them
// (0xF1440) until the object's destruction opens the group (0xEC160 -> 0xF39A0). Pure: tools/streamworld_props_check.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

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
// Which of the graphs (one an agent size: a small prop, or one off the big agents' mesh, is in one only) have the prop's group.
// Opening it opens each graph that has it, the others left as they are (0xF39A0); it is trusted only where all have it.
struct Baked { bool any=false,all=false; };
inline Baked BakedIn(const unsigned char* const* nvmd,int n,std::uint32_t record) noexcept {
    int in=0;
    for(int i=0;i<n;++i)in+=Links(nvmd[i],record) ? 1 : 0;
    return {in>0,in>0 && in==n};
}
// `up`: the map's graphs are there to ask. Not yet, a standing one says nothing (a mark of nav_changes.h stays for the mission):
// asked again once they are (streamworld_props.cpp GroundStep).
inline constexpr Change ChangeOf(const Baked& baked,bool standing,bool up=true) noexcept {
    return {baked.any && !standing,(up && !baked.all) || !standing};
}
// Whether the game's code is the one a call was written for: looked at once, said once when it is not, off from then on.
class Print {
public:
    template<class Match,class Say>
    bool Ok(Match&& match,Say&& say) noexcept {
        if(!state_){state_=match() ? 1 : 2;if(state_==2)say();}
        return state_==1;
    }
private:
    int state_=0;
};
// The graphs last told, by their metadata and the run they were told in: true when they are not those (a map's own come up, or
// replaced under the same props). A new map's or mission's may lie at the last one's address with every group shut: the run tells
// them apart. Gone in between is told again even within a run.
template<int kMost> class Told {
public:
    bool Fresh(const unsigned char* const* meta,int n,std::uint32_t run) noexcept {
        bool same=n==n_ && run==run_;
        for(int i=0;same && i<n;++i)same=meta_[i]==meta[i];
        if(same)return false;
        n_=n;run_=run;
        for(int i=0;i<n;++i)meta_[i]=meta[i];
        return n>0;
    }
private:
    const unsigned char* meta_[kMost]{};
    int n_=0;
    std::uint32_t run_=0;
};
// The records whose ground is opened, for the whole table: a prop felled where no block is loaded here (the host runs the
// soldiers' AI, the building fell beside a guest far away) is opened by its record too, and all of the room's once a map's
// graphs are up; a new run's empty states close them again.
class Ledger {
public:
    void Reset(std::size_t records) { open_.assign(records,0); }   // another table's records
    std::size_t Records() const noexcept { return open_.size(); }
    bool IsOpen(std::uint32_t record) const noexcept { return record<open_.size() && open_[record]; }
    enum class Said : std::uint8_t { nothing, told, failed };
    // `tell(record,open)` where it is not so yet (`again`: an open one all the same), noted only once it took: a failed one is
    // still owed.
    template<class Tell>
    Said Set(std::uint32_t record,bool open,bool again,Tell&& tell) noexcept {
        if(record>=open_.size() || ((open_[record]!=0)==open && !(open && again)))return Said::nothing;
        if(!tell(record,open))return Said::failed;
        open_[record]=open ? 1 : 0;
        return Said::told;
    }
private:
    std::vector<std::uint8_t> open_;
};
}  // namespace crew::aiground
