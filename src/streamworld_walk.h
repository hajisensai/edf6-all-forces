// The props probe's walk (`probe swprops walk=N`): a soldier made on each side of N outlined props and ordered to the
// other side; the points of the path it follows (the stock navmesh's corners or the plugin's grid route, whichever
// walks it) and where it stands are judged against the outline every frame (SWPTEST path). streamworld_props.cpp runs
// it. Game thread, offline only.
#pragma once
#include "streamworld_walk_logic.h"
#include <cstdint>
#include <vector>

namespace crew::swwalk {
struct Prop { std::uint64_t id=0; Outline outline; double top=0.0,foot=0.0; bool cut=false; };   // top, foot: the hull's
    // heights; cut: every graph of the stock paths has its ground as its own
// The prop whose collision body that is, 0: another's (the terrain, a unit).
using OwnerFn=std::uint64_t(*)(std::uint32_t body);
// The walkers made and sent. False: no prop to cross or none made (its SWPTEST path row says why).
bool Start(std::vector<Prop> props,int crossings,OwnerFn owner) noexcept;
// A frame of it; true once it is over (the walkers taken away, SWPTEST path written).
bool Tick() noexcept;
void Reset() noexcept;   // the mission ended: its soldiers are the ended mission's
}  // namespace crew::swwalk
