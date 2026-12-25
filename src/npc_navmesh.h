// The soldiers walk the stock navmesh through their own navigation agent (h+0x850, ai::Character): the plugin gives it
// the goal, follows its steering and corners, and owns the wall slide / jump (0x58F7E0). docs/re/npc-navmesh-re.md;
// the decisions are src/npc_navmesh_logic.h's.
#pragma once
#include <Windows.h>
#include "npc_navmesh_logic.h"
#include "ground_navigation.h"

namespace crew::navmesh {
// At load (InstallNpcAi): the agent's API and the three stock call sites checked, all redirected or none.
bool Install() noexcept;
bool Ready() noexcept;
// Before a scripted soldier's native Think: the first route goal and wall slide belong to the game immediately.
void ReleaseGoal(const unsigned char* h) noexcept;

// What the walk does this frame.
enum class Outcome : std::uint8_t {
    grid,    // the grid router walks (no agent, off, boarding, no navmesh path, a stall's or a vehicle's spell)
    walk,    // walk Step::dir
    stand,   // on the goal, or a new goal's path not found yet and no way to go meanwhile
};
struct Step {
    float dir[3];                          // horizontal unit heading
    float left;                            // m of the path left to its end
    float way[3];                          // the corner headed for
    const npc::navmesh::Corner* corners;   // the path from that corner on (valid until the next Walk)
    int count;
    npc::navmesh::Path path;
};
// `pos` the walker's, `to` the goal asked (as MoveTo has it), `stop` m short of it the walk ends; `floor` puts a point on
// the floor under it (MoveTo's RouteStart); `hull` the route's (RouteHull): its clear check sees the vehicles' bodies the
// navmesh does not, its object (a boarding) leaves the walk to the grid router.
using FloorFn=void(*)(const float* point,float* floor) noexcept;
Outcome Walk(unsigned char* h,npc::navmesh::Track& t,const float* pos,const float* to,float stop,ULONGLONG ms,
             const Hull& hull,FloorFn floor,Step& out) noexcept;
// The wall slide / jump (0x58F7E0) on the heading the walk takes this frame, once a frame for a soldier whose agent the
// plugin holds (Walk claimed it, so the stock's own call was skipped): `dir` turned along the wall while it slides,
// `jump` true the frame it jumps a low wall or a step. False: not the plugin's (nothing done).
bool Slide(unsigned char* h,const float* pos,float* dir,bool* jump) noexcept;
// The corners of the path the soldier's agent has now, from the one `pos` heads for on: at most `most` (x, y, z) into
// `out`, how many; 0 with none. Read only (the props probe's walk, streamworld_walk.cpp). Game thread.
int PathAhead(const unsigned char* h,const float* pos,float* out,int most) noexcept;
const char* PathName(npc::navmesh::Path p) noexcept;   // for the logs
}  // namespace crew::navmesh
