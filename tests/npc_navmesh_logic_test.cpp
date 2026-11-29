// The soldiers' navmesh walk decisions (src/npc_navmesh_logic.h; docs/npc-navmesh-re.md §5): the stairs, the narrow
// door, the floors, a goal off the navmesh, a moving goal, a stall.
#include "../src/npc_navmesh_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;if(!ok){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(1);}
}
using namespace npc::navmesh;
bool Close(float a,float b,float eps=1e-3f) { return std::fabs(a-b)<=eps; }

void Retargets() {
    const float pos[3]={0,0,0};
    float sent[3]={10,0,0};
    Check(GoalMoved(false,sent,sent,pos),"the first goal is always given");
    const float jitter[3]={10.3f,0,0.2f};
    Check(!GoalMoved(true,sent,jitter,pos),"a goal 10 m off moved 0.36 m: not given again (the agent would search every frame)");
    const float step[3]={11.2f,0,0};
    Check(GoalMoved(true,sent,step,pos),"...moved 1.2 m: given again");
    float farSent[3]={100,0,0};
    const float farJitter[3]={104,0,0};
    Check(!GoalMoved(true,farSent,farJitter,pos),"a goal 100 m off moved 4 m: under a tenth of the way, not given again");
    const float farStep[3]={111,0,0};
    Check(GoalMoved(true,farSent,farStep,pos),"...moved 11 m: given again");
    const float upstairs[3]={10,1.2f,0};
    Check(GoalMoved(true,sent,upstairs,pos),"the same spot a floor up: given at once");
}

void Classifies() {
    const float goal[3]={10,0,0};
    const Corner reach[]={{0,0,0,0},{5,0,2,0},{10,0,0.5f,0}};
    Check(Classify(reach,3,goal,0)==Path::reach,"a path ending at the goal: reach");
    Check(Classify(reach,0,goal,100)==Path::pending,"no corners 100 ms after the goal was given: pending");
    Check(Classify(reach,1,goal,kPendingMs)==Path::none,"no path past the pending time: none (the grid router walks)");
    const Corner old[]={{0,0,0,0},{-8,0,0,0}};
    Check(Classify(old,2,goal,200)==Path::pending,"the last goal's path just after a new one was given: pending");
    Check(Classify(old,2,goal,kPendingMs+1)==Path::partial,"...still so past the pending time: it ends short (partial)");
    const Corner floorBelow[]={{0,0,0,0},{10,-3.2f,0,0}};
    Check(Classify(floorBelow,2,goal,kPendingMs)==Path::partial,
          "a path ending under the goal, a storey down: not the goal (the multi-level fault of the grid's floor rays)");
}

void Corners() {
    // A stair: up along x to a landing at 3 m, back along x over the lower flight to the upper floor at 6 m.
    const Corner stair[]={{0,0,0,0},{6,3,0,0},{6,3,2,0},{0,6,2,0}};
    const float onLower[3]={3,1.5f,0.2f};
    Check(NextCorner(stair,4,onLower)==1,"on the lower flight: head for the landing");
    const float onUpper[3]={3,4.5f,1.8f};
    Check(NextCorner(stair,4,onUpper)==3,"on the upper flight right over the lower one: the top, not the landing");
    const float atLanding[3]={5.8f,3,0.1f};
    Check(NextCorner(stair,4,atLanding)==2,"at the landing's corner: on to the next");
    // A narrow door: the path's corners either side of it, 0.9 m wide.
    const Corner door[]={{0,0,0,0},{4,0,0.1f,0},{4.6f,0,0.1f,0},{8,0,3,0}};
    const float before[3]={1,0,0};
    Check(NextCorner(door,4,before)==1,"before the door: its near corner, the way straight through");
    const float inDoor[3]={4.1f,0,0.1f};
    Check(NextCorner(door,4,inDoor)==2,"in the doorway: its far side");
    const float pos[3]={0,0,0};
    Check(Close(PathLeft(door,4,pos,1),std::sqrt(16.0f+0.01f)+0.6f+std::sqrt(3.4f*3.4f+2.9f*2.9f)),"the path left, corner by corner");
    Check(Close(PathLeft(door,4,before,3),std::sqrt(49.0f+9.0f)),"from the walker to the last corner");
}

void Headings() {
    const Corner c[]={{0,0,0,0},{0,0,10,0}};
    const float pos[3]={0,0,0};
    float dir[3];
    const float steer[3]={0.5f,0,4};
    Check(Heading(steer,c,2,1,pos,dir) && Close(dir[0],0.5f/std::sqrt(16.25f)),"the agent's steering, its local avoidance kept");
    const float still[3]={0.01f,0,0.01f};
    Check(Heading(still,c,2,1,pos,dir) && Close(dir[2],1.0f),"no steering: the next corner's way");
    const float back[3]={0,0,-4};
    Check(Heading(back,c,2,1,pos,dir) && Close(dir[2],1.0f),"steering against the next corner (a stale path): the corner's way");
    Check(Heading(steer,nullptr,0,0,pos,dir) && dir[2]>0.9f,"steering with no corners yet (pending): taken");
    Check(!Heading(still,nullptr,0,0,pos,dir),"no steering, no corners: none (the walker stands)");
    const float nan[3]={std::numeric_limits<float>::quiet_NaN(),0,1};
    Check(Heading(nan,c,2,1,pos,dir) && Close(dir[2],1.0f),"steering not finite: the corner's way");
}

void Reads() {
    Corner c[4]={{0,0,0,0},{1,0,0,0},{std::numeric_limits<float>::infinity(),0,0,0},{3,0,0,0}};
    Check(Usable(c,4,4)==2,"the corners up to the first not finite");
    Check(Usable(c,5,4)==0,"a count over the capacity: none (the vector read mid-change)");
    Check(Usable(c,-1,4)==0 && Usable(nullptr,2,2)==0,"no corners");
    Corner many[kMaxCorners+8]{};
    Check(Usable(many,kMaxCorners+8,kMaxCorners+8)==kMaxCorners,"at most kMaxCorners");
}

void Claims() {
    Check(!ClaimFresh(0,5),"never claimed");
    Check(ClaimFresh(101,100) && ClaimFresh(101,102),"claimed at frame 100: still the plugin's at 102");
    Check(!ClaimFresh(101,103),"...not at 103 (its MoveTo stopped: the stock owns the goal again)");
    Check(!ClaimFresh(101,99),"a frame before the claim: not");
}

void Stalls() {
    Progress p{};
    const float a[3]={0,0,0};
    Check(!Stalled(p,a,1000),"the first look starts the stretch");
    const float b[3]={0.4f,0,0.3f};
    Check(!Stalled(p,b,1000+kStallMs-1),"half a metre in under the stall time: not yet");
    Check(Stalled(p,b,1000+kStallMs),"under a metre in the stall time: stalled");
    Progress q{};
    Stalled(q,a,1000);
    const float c[3]={1.2f,0,0};
    Check(!Stalled(q,c,1000+kStallMs) && Close(q.at[0],1.2f),"a metre and more: the stretch starts again from there");
    Progress r{};
    Stalled(r,a,1000);
    const float up[3]={0,1.1f,0};
    Check(!Stalled(r,up,1000+kStallMs),"climbing a stair in place horizontally (a spiral): progress");
}

void Routers() {
    Check(Choose(Path::reach,30,0,100)==Router::navmesh,"a path to the goal: the navmesh");
    Check(Choose(Path::pending,0,0,100)==Router::navmesh,"pending: the navmesh (the old path or the steering, else stand)");
    Check(Choose(Path::partial,10,0,100)==Router::navmesh,"a partial path far from its end: the navmesh");
    Check(Choose(Path::partial,kHandoff,0,100)==Router::grid,"...at its end: the grid router walks the rest off the navmesh");
    Check(Choose(Path::none,0,0,100)==Router::grid,"no navmesh path: the grid router");
    Check(Choose(Path::reach,30,200,100)==Router::grid,"a stall's or a vehicle's spell: the grid router");
    Check(Choose(Path::reach,30,200,200)==Router::navmesh,"...over: the navmesh again");
    Track t{};
    const float g[3]={1,2,3},air[3]={1,9,3};
    t.gridUntil=500;
    Retarget(t,&t,air,g,100);
    Check(t.hasSent && t.sentMs==100 && t.agent==&t && t.sent[1]==2.0f && t.asked[1]==9.0f,
          "the goal given on its floor, as asked kept, to that agent, then");
    const float pos[3]={0,0,0};
    Check(!GoalMoved(t.hasSent,t.asked,air,pos),"a goal in the air asked again: not given again (its floor is 7 m under it)");
    Check(t.gridUntil==500,"a new goal does not end the grid spell (a followed player is given again every few metres)");
}
}  // namespace

int main() {
    Retargets();
    Classifies();
    Corners();
    Headings();
    Reads();
    Claims();
    Stalls();
    Routers();
    std::printf("npc_navmesh_logic: %d checks passed\n",checks);
    return 0;
}
