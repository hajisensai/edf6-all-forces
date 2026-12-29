// What the streamed props (streamworld_props.cpp) decide by the voxel buildings (voxel_runtime.h), without the game: what their buildings are
// made of, whom one that comes up shuts in, which far models may stand. tests/streamworld_props_voxel_test.cpp.
#pragma once
#include "streamworld_props_logic.h"
#include "voxel_runtime.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace crew::swprops {

// By template: what its buildings are made of, one for all of them. Null: they stay the stock's (a tree, a far model, the test's own rows).
using Origins=std::vector<std::shared_ptr<const voxel::Origin>>;
// Every recipe of the table read. `whole`: a real place's, whose every building the installer gave one. False: `bad` is the template that has
// none, or one that does not read; the table is not as it was installed.
inline bool OriginsOf(const Table& table,bool whole,Origins* out,std::string* bad) {
    out->assign(table.Templates(),nullptr);
    std::vector<char> stands(table.Templates(),0);
    if(whole)for(std::size_t i=0;i<table.Props();++i)stands[table.PropAt(i).tpl]=1;
    for(std::size_t i=0;i<table.Templates();++i) {
        const TemplateView& t=table.Template(i);
        if(t.recipeBytes)(*out)[i]=voxel::OriginOf(t.Recipe(),t.recipeBytes);
        if((*out)[i]==nullptr && (t.recipeBytes || (stands[i] && Hollow(t)))){*bad=t.Name();return false;}
    }
    return true;
}

// Whether the building coming up at `base` shuts in one with his feet there (world). Broken by voxels it is only what still stands of it that
// does, by the voxels' own account (`room` of a place local to `origin`); whole, its hull.
template<class RoomOf> bool Shuts(const TemplateView& t,const Prop& p,double base,const double origin[3],double x,double y,double z,RoomOf&& room) {
    if(!ShutsIn(t,p,base,x,y,z))return false;
    const float at[3]={static_cast<float>(x-origin[0]),static_cast<float>(y-origin[1]),static_cast<float>(z-origin[2])};
    return room(at)!=voxel::Room::open;
}

// What a block's marks (Marked) were last worked out of: the room's states, and which buildings are broken by voxels (voxel::VoxelMarks).
class MarksOf {
public:
    bool Old(std::uint32_t states,std::uint64_t voxels) noexcept {     // true: to be worked out, now
        if(known_ && states==states_ && voxels==voxels_)return false;
        known_=true;states_=states;voxels_=voxels;
        return true;
    }
    void Forget() noexcept { known_=false; }
private:
    std::uint64_t voxels_=0;
    std::uint32_t states_=0;
    bool known_=false;
};

}  // namespace crew::swprops
