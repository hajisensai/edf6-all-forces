// The soldiers' navmesh walk decisions (src/npc_navmesh_logic.h; docs/re/npc-navmesh-re.md §5): the stairs, the narrow
// door, the floors, a goal off the navmesh, a moving goal (on and off the navmesh), a stall, a vehicle on the path.
#include "../src/npc_navmesh_logic.h"
#include <cmath>
#include <cstdio>
#include <iterator>
#include <vector>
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
    const float farStep[3]={112,0,0};
    Check(GoalMoved(true,farSent,farStep,pos),"...moved 12 m: given again");
    const float upstairs[3]={10,1.2f,0};
    Check(GoalMoved(true,sent,upstairs,pos),"the same spot a floor up: given at once");
}

void Classifies() {
    const float goal[3]={10,0,0},none[3]={0,0,0};
    const Corner reach[]={{0,0,0,0},{5,0,2,0},{10,0,0.5f,0}};
    Check(Classify(reach,3,goal,none,false,0)==Path::reach,"a path ending at the goal: reach");
    Check(Classify(reach,0,goal,none,false,100)==Path::pending,"no corners 100 ms into the wait: pending");
    Check(Classify(reach,1,goal,none,false,kPendingMs)==Path::none,"no path past the pending time: none (the grid router walks)");
    const Corner old[]={{0,0,0,0},{-8,0,0,0}};
    Check(Classify(old,2,goal,none,false,200)==Path::pending,"an older goal's path just after a new one was given: pending");
    Check(Classify(old,2,goal,none,false,kPendingMs+1)==Path::partial,"...still so past the pending time: it ends short (partial)");
    const float before[3]={-8.5f,0,0.4f};
    Check(Classify(old,2,goal,before,true,kPendingMs+1)==Path::reach,
          "a path to the goal given just before (a goal that moves, searched a step behind): reach");
    const Corner floorBelow[]={{0,0,0,0},{10,-3.2f,0,0}};
    Check(Classify(floorBelow,2,goal,none,false,kPendingMs)==Path::partial,
          "a path ending under the goal, a storey down: not the goal (the multi-level fault of the grid's floor rays)");
}

// A goal that keeps moving (a player followed, given again every few metres): its wait is not restarted by each new goal.
void MovingGoals() {
    const int agent=0;
    const float pos[3]={0,0,0};
    // Off the navmesh: the player on a roof walking along it, the agent's path ending at the roof's foot each time.
    {
        Track t{};
        const Corner edge[]={{0,0,0,0},{20,0,0,0}};
        Path last=Path::pending;
        std::uint64_t partialAt=0;
        int freshPartial=0,retargets=0;
        for(std::uint64_t ms=1000;ms<=4000;ms+=50) {
            const float x=static_cast<float>(ms-1000)*0.008f;   // 8 m/s along the roof, 6 m over the foot
            const float on[3]={20.0f+x,6,12},floor[3]={20.0f+x,6,12};
            if(GoalMoved(t.hasSent,t.asked,on,pos)){Retarget(t,&agent,on,floor,ms);++retargets;}
            last=Judge(t,edge,2,ms);
            if(last==Path::partial && !partialAt)partialAt=ms;
            if(last==Path::partial && ms-t.sentMs<kPendingMs)++freshPartial;
        }
        Check(retargets>6,"the goal was given again and again (every few hundred ms)");
        Check(last==Path::partial,"a goal moving off the navmesh: partial (it was pending for as long as it moved)");
        Check(partialAt==1000+kPendingMs,"...kPendingMs after it was first given");
        Check(freshPartial>0,"...also inside kPendingMs of a goal given again (the old clock restarted with each)");
    }
    // No navmesh under anyone: no corners ever, the goal moving: none kPendingMs in.
    {
        Track t{};
        Path last=Path::pending;
        for(std::uint64_t ms=1000;ms<=3000;ms+=100) {
            const float g[3]={10.0f+static_cast<float>(ms-1000)*0.004f,0,0};
            if(GoalMoved(t.hasSent,t.asked,g,pos))Retarget(t,&agent,g,g,ms);
            last=Judge(t,nullptr,0,ms);
            if(ms==1000+kPendingMs-100)Check(last==Path::pending,"no path yet inside the wait: pending");
        }
        Check(last==Path::none,"a moving goal with no path at all: none past kPendingMs (the grid router walks)");
    }
    // On the navmesh: each new goal's path found a frame or two later; meanwhile the path is the last goal's.
    {
        Track t{};
        Path last=Path::none;
        bool everPartial=false;
        float found[3]={0,0,0};   // the goal the agent's corners lead to (a search behind)
        bool any=false;
        for(std::uint64_t ms=1000;ms<=5000;ms+=50) {
            const float g[3]={10.0f+static_cast<float>(ms-1000)*0.006f,0,0};   // 6 m/s
            if(GoalMoved(t.hasSent,t.asked,g,pos)) {
                Retarget(t,&agent,g,g,ms);
            } else if(t.hasSent && (ms-t.sentMs)>=50) {
                found[0]=t.sent[0];found[1]=t.sent[1];found[2]=t.sent[2];any=true;   // searched 50 ms after it was given
            }
            const Corner path[]={{0,0,0,0},{found[0],found[1],found[2],0}};
            last=Judge(t,path,any ? 2 : 0,ms);
            everPartial=everPartial || last==Path::partial || last==Path::none;
        }
        Check(!everPartial,"a goal moving on the navmesh, searched a step behind: never partial or none");
        Check(last==Path::reach || last==Path::pending,"...reach (or pending a moment after each new goal)");
    }
    // Every goal answered at once: each new one's wait starts afresh (the next goal off the navmesh waits its own time).
    {
        Track t{};
        const float a[3]={10,0,0},b[3]={30,0,0};
        Retarget(t,&agent,a,a,1000);
        const Corner toA[]={{0,0,0,0},{10,0,0,0}};
        Check(Judge(t,toA,2,1100)==Path::reach && t.answered,"answered");
        Retarget(t,&agent,b,b,5000);
        Check(t.waitSince==5000 && t.hasPrior && t.prior[0]==10.0f,"the next goal after an answered one: its wait starts then");
        const Corner toEdge[]={{0,0,0,0},{20,0,0,0}};
        Check(Judge(t,toEdge,2,5000+kPendingMs-1)==Path::pending,"...pending inside it");
        Check(Judge(t,toEdge,2,5000+kPendingMs)==Path::partial,"...partial once it runs out");
        int other=0;
        Retarget(t,&other,a,a,9000);
        Check(t.waitSince==9000 && !t.hasPrior,"another agent: no goal before, the wait afresh");
    }
}

// The vehicles' bodies on the path ahead (BlockedCorner, HullChecked, GridUntil).
struct Box { float x0,x1,z0,z1; };   // a vehicle's body, horizontally (any height)
bool Crosses(const Box& v,const float* a,const float* b) {
    for(int i=0;i<=64;++i) {
        const float t=static_cast<float>(i)/64.0f;
        const float x=a[0]+(b[0]-a[0])*t,z=a[2]+(b[2]-a[2])*t;
        if(x>=v.x0 && x<=v.x1 && z>=v.z0 && z<=v.z1)return true;
    }
    return false;
}
void Vehicles() {
    const float pos[3]={0,0,0};
    // An L-shaped path: 6 m along x, then 20 m along z.
    const Corner path[]={{0,0,0,0},{6,0,0,0},{6,0,20,0}};
    int calls=0;
    float lastUp=0.0f;
    auto none=[&](const float* a,const float* b) noexcept { ++calls;lastUp=a[1];(void)b;return true; };
    Check(BlockedCorner(path,3,pos,1,none)==-1 && calls==2,"nothing in the way: clear, both legs checked");
    Check(Close(lastUp,kHullUp),"the legs checked a walker's waist above the floor");
    const Box onSecond{4,8,3,6};
    auto second=[&](const float* a,const float* b) noexcept { return !Crosses(onSecond,a,b); };
    Check(BlockedCorner(path,3,pos,1,second)==2,
          "a tank on the leg after the next corner: found before the walker gets there (only the next leg was checked)");
    const Box far{4,8,14,16};
    auto beyond=[&](const float* a,const float* b) noexcept { return !Crosses(far,a,b); };
    Check(BlockedCorner(path,3,pos,1,beyond)==-1,"a vehicle further on than kHullAhead: met when nearer");
    const float later[3]={6,0,6};
    Check(BlockedCorner(path,3,later,2,beyond)==2,"...nearer: the leg it is on");
    const Box onFirst{2,3,-1,1};
    auto first=[&](const float* a,const float* b) noexcept { return !Crosses(onFirst,a,b); };
    Check(BlockedCorner(path,3,pos,1,first)==1,"one on the next leg: that leg");
    Check(BlockedCorner(path,3,pos,0,first)==-1 && BlockedCorner(nullptr,0,pos,1,first)==-1,"no leg: clear");
    Corner many[12];
    for(int i=0;i<12;++i)many[i]={0.0f,0.0f,static_cast<float>(i)*0.5f,0.0f};
    calls=0;
    BlockedCorner(many,12,pos,1,none);
    Check(calls==kHullLegs,"at most kHullLegs legs a check");

    // The detour: grid while blocked and kDetourHold after, the navmesh again; not a set time.
    Track t{};
    Check(GridUntil(t)==0,"never blocked: no detour");
    HullChecked(t,true,1000);
    Check(Choose(Path::reach,30,GridUntil(t),1000)==Router::grid,"blocked: the grid router walks round");
    for(std::uint64_t ms=1100;ms<=9000;ms+=100)HullChecked(t,true,ms);
    Check(Choose(Path::reach,30,GridUntil(t),9050)==Router::grid,
          "a vehicle still in the way 8 s on: still walked round (the 3 s spell went back into it)");
    HullChecked(t,false,9100);
    Check(Choose(Path::reach,30,GridUntil(t),9100+kDetourHold-200)==Router::grid,"clear a moment: still round it");
    Check(Choose(Path::reach,30,GridUntil(t),9000+kDetourHold)==Router::navmesh,"clear kDetourHold: the navmesh again");
    t.gridUntil=20000;
    Check(GridUntil(t)==20000,"a stall's spell later than the detour: the stall's");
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
    // A valid upstairs destination is not an arrival downstairs. The
    // agent can report a reachable path but provide no lateral direction.
    const Corner upstairs[]={{0,0,0,0},{0,8,0,0}};
    const float goal[]={0.f,8.f,0.f};
    Progress stopped{};
    for(std::uint64_t ms=1000;ms<=1000+kStallMs;ms+=100) {
        float direction[3]{};
        Check(Classify(upstairs,2,goal,nullptr,false,ms)==Path::reach,"vertical route remains a reach");
        Check(!Heading(a,upstairs,2,1,a,direction),"same XZ on separate floors has no horizontal steer");
        Check(Stalled(stopped,a,ms)==(ms==1000+kStallMs),"no heading still counts toward a stalled route");
    }
    Progress q{};
    Stalled(q,a,1000);
    const float c[3]={1.2f,0,0};
    Check(!Stalled(q,c,1000+kStallMs) && Close(q.at[0],1.2f),"a metre and more: the stretch starts again from there");
    Progress r{};
    Stalled(r,a,1000);
    const float up[3]={0,1.1f,0};
    Check(!Stalled(r,up,1000+kStallMs),"climbing a stair in place horizontally (a spiral): progress");
}

void ChangedCorridors() {
    const float pos[3]{},goal[3]={6,0,20},steer[3]={1,0,0};
    const Corner bends[]={{0,0,0,0},{6,0,0,0},{6,0,20,0}};
    Box area{5,7,3,5};
    auto hit=[&](float x,float z,float endX,float endZ) noexcept {
        const float a[3]={x,0,z},b[3]={endX,0,endZ};
        return Crosses(area,a,b);
    };
    Check(ChangedAhead(bends,3,1,pos,steer,goal,Path::reach,false,hit),"destruction after a bend selects the live grid");
    area={-1,1,3.9f,4.1f};
    const float sideways[3]={0,0,5},backward[3]={-0.01f,0,1};
    Check(ChangedAhead(bends,3,1,pos,sideways,goal,Path::reach,false,hit),"sideways avoidance enters a changed cell off the path");
    Check(!ChangedAhead(bends,3,1,pos,backward,goal,Path::reach,false,hit),"rejected steering leaves the intact leg eligible");
    float dir[3]={1,0,0};
    bool jump=true;
    ApplySlide(pos,sideways,true,dir,&jump,hit);
    Check(!jump && Close(dir[0],1) && Close(dir[2],0),"unsafe wall slide keeps the validated grid direction and cancels the jump");
    float alongZ[3]={0,0,1};
    const float zero[3]={};
    ApplySlide(pos,zero,true,alongZ,&jump,hit);
    Check(!jump && Close(alongZ[2],1),"a jump with no turn still checks the existing heading");
    area={2,4,3,5};
    ApplySlide(pos,sideways,true,dir,&jump,hit);
    Check(jump && Close(dir[0],0) && Close(dir[2],1),"intact wall slide retains the original jump");
    Check(!ChangedAhead(bends,3,1,pos,steer,goal,Path::reach,true,hit),"an intact route past adjacent rubble resumes");
    Check(ChangedAhead(nullptr,0,0,pos,steer,goal,Path::pending,true,hit),"pending corners do not interrupt the live search");
    area={5,7,13,14};
    Check(!ChangedAhead(bends,3,1,pos,steer,goal,Path::reach,false,hit),"a distant change waits until it is nearby");
    area={3,5,-1,1};
    Check(ChangedAhead(nullptr,0,0,pos,steer,goal,Path::pending,false,hit),"steering is checked before corners arrive");
}

void BlockedLegs() {
    const float here[3]={0,0,0},nearby[3]={0.4f,0,0},past[3]={4,0,0};
    const Corner wall{8,0,0,0},jitter{8.3f,0,0,0},turn{0,0,7,0};
    const BlockedLeg stuck{true,{0,0,0},wall};
    auto leg=stuck;
    Check(StillBlocked(leg,Path::partial,nearby,&jitter),"a partial path through the same wall stays on the grid");
    Check(StillBlocked(leg,Path::pending,here,nullptr),"waiting for new corners does not clear a blocked leg");
    Check(!StillBlocked(leg,Path::partial,here,&turn),"the new route turns around the wall");
    leg=stuck;
    Check(!StillBlocked(leg,Path::partial,past,&wall),"a detour past the stuck spot releases the leg");
    leg=stuck;
    Check(!StillBlocked(leg,Path::reach,here,&wall),"a complete path releases the leg");
}

void Routers() {
    Check(Choose(Path::reach,30,0,100)==Router::navmesh,"a path to the goal: the navmesh");
    Check(Choose(Path::pending,0,0,100)==Router::navmesh,"pending: the navmesh (the old path or the steering, else stand)");
    Check(Choose(Path::partial,10,0,100)==Router::navmesh,"a partial path far from its end: the navmesh");
    Check(Choose(Path::partial,kHandoff,0,100)==Router::grid,"...at its end: the grid router walks the rest off the navmesh");
    Check(Choose(Path::none,0,0,100)==Router::grid,"no navmesh path: the grid router");
    Check(Choose(Path::reach,30,200,100)==Router::grid,"a stall's spell or a vehicle's detour: the grid router");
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

// An agent as the stock one searches: a search given takes `takes` ms, and finds a way once the graph is `openAt`'s or later.
// Stepped every 16 ms with its walker, which the grid walks while no path answers; `asked` the ms of each search asked again.
struct Searcher {
    Track t{};
    std::uint64_t phase=0,takes=0,openAt=~0ull;
    std::uint64_t began=0;
    std::uint64_t searchedOn=0;
    bool out=false,found=false;
    std::vector<std::uint64_t> asked;
    int thrown=0;   // searches asked while the last was still out: the answer thrown away
    void Order(std::uint64_t ms,std::uint64_t graph) {
        const float g[3]={40,0,0};
        Retarget(t,this,g,g,ms);
        out=true;found=false;began=ms;searchedOn=graph;
    }
    void Step(std::uint64_t ms,std::uint64_t graph) {
        if(out && ms-began>=takes){out=false;found=searchedOn>=openAt;}
        const Path path=found ? Path::reach : ms-t.sentMs<kPendingMs ? Path::pending : Path::none;
        if(!SearchAgain(t,path,path==Path::none,out,graph,phase,ms))return;
        thrown+=out ? 1 : 0;
        asked.push_back(ms);
        out=true;began=ms;searchedOn=graph;
    }
};
void SearchesAgain() {
    constexpr std::uint64_t t0=1000,frame=16;
    Check(SearchWait(0)==2000 && SearchWait(1)==4000 && SearchWait(2)==8000 && SearchWait(3)==16000 && SearchWait(1000)==16000,
          "searched again after 2, 4, 8, then every 16 s");
    {   // the goal never to be reached
        Searcher s;
        s.Order(t0,1);
        for(std::uint64_t ms=t0;ms<t0+90000;ms+=frame)s.Step(ms,1);
        Check(s.asked.size()==7,"a goal never reached: 2, 4, 8, 16, 16, 16, 16 s, seven searches in 90 s");
        const std::uint64_t want[]={2000,4000,8000,16000,16000,16000,16000};
        bool spaced=true;
        for(std::size_t i=0;i<s.asked.size() && i<std::size(want);++i) {
            const std::uint64_t gap=s.asked[i]-(i ? s.asked[i-1] : t0+kPendingMs);
            spaced=spaced && gap>=want[i] && gap<want[i]+4*frame;
        }
        Check(spaced,"...each that long after the one before failed");
    }
    {   // twenty ordered at once
        std::vector<Searcher> squad(20);
        std::uint64_t who=0x1F4A2B00000ull;
        for(auto& s:squad){s.phase=SearchPhase(who);who+=0x2300;s.Order(t0,1);}
        std::size_t most=0;
        for(std::uint64_t ms=t0;ms<t0+60000;ms+=frame) {
            std::size_t now=0;
            for(auto& s:squad){const auto before=s.asked.size();s.Step(ms,1);now+=s.asked.size()-before;}
            most=now>most ? now : most;
        }
        Check(most>=1 && most<=3,"twenty ordered at once: three at most search again in one frame");
        for(const auto& s:squad)Check(s.phase<kSearchSpreadMs && s.asked.size()>=5 && s.asked.size()<=6,"...every one of them by the same waits");
    }
    {   // the answer five seconds on its way, every time
        Searcher s;
        s.takes=5000;
        s.Order(t0,1);
        for(std::uint64_t ms=t0;ms<t0+20000;ms+=frame)s.Step(ms,1);
        Check(!s.thrown && s.asked.size()==2 && s.asked[0]>=t0+7000 && s.asked[0]<t0+7100 && s.asked[1]>=s.asked[0]+9000,
              "a search that takes 5 s is waited for, the wait counted from its answer");
        Searcher ok;
        ok.takes=5000;ok.openAt=1;
        ok.Order(t0,1);
        for(std::uint64_t ms=t0;ms<t0+20000;ms+=frame)ok.Step(ms,1);
        Check(ok.found && ok.asked.empty(),"...and one that finds the way is never asked again");
    }
    {   // the building in the way falls
        Searcher s;
        s.openAt=2;
        s.Order(t0,1);
        std::uint64_t ms=t0;
        for(;ms<t0+34000;ms+=frame)s.Step(ms,1);
        const auto before=s.asked.size();
        Check(before==4 && s.t.misses==4,"four searches failed: the next 16 s off");
        for(;ms<t0+34100;ms+=frame)s.Step(ms,2);
        Check(s.asked.size()==before+1 && s.asked.back()<t0+34000+2*frame && s.found,"the ground opened under it: searched at once, the way found");
        Check(s.t.misses==0,"...and the count starts over");
        for(;ms<t0+80000;ms+=frame)s.Step(ms,2);
        Check(s.asked.size()==before+1,"...once");
    }
    {   // it falls while a search is out: that one's answer is the old graph's
        Searcher s;
        s.openAt=2;s.takes=3000;
        s.Order(t0,1);
        for(std::uint64_t ms=t0;ms<t0+10000;ms+=frame)s.Step(ms,ms<t0+1000 ? 1 : 2);
        Check(s.found && !s.thrown && s.asked.size()==1 && s.asked[0]>=t0+3000 && s.asked[0]<t0+3100,
              "opened while a search was out: searched again as soon as that one is back");
    }
    Track t{};
    const float g[3]={40,0,0};
    Retarget(t,&t,g,g,t0);
    Check(!SearchAgain(t,Path::partial,false,false,1,0,t0+600) && !SearchAgain(t,Path::partial,false,false,1,0,t0+90000),
          "a partial path being walked is left alone");
    Check(SearchAgain(t,Path::partial,false,false,2,0,t0+90016),"...but searched anew on a graph that changed");
    Check(!SearchAgain(t,Path::none,true,false,3,0,t0+90032),"changes one after another: not a search a frame");
    Retarget(t,&t,g,g,t0+91000);
    Check(!SearchAgain(t,Path::pending,true,false,3,0,t0+91016) && !SearchAgain(t,Path::none,true,false,3,0,t0+92000) && t.misses==0,
          "a new goal has its own search first, on the graph there is");
}

void SoldierGoalRadii() {
    Check(Close(SoldierGoalRadius(2.0f),kSoldierGoalRadius),
          "stock 2.0 m goal-reached radius is clamped so scripted waypoints advance");
    Check(Close(SoldierGoalRadius(0.2f),0.2f),"smaller radius is preserved");
    Check(Close(SoldierGoalRadius(0.0f),kSoldierGoalRadius),"non-positive radius falls back to kSoldierGoalRadius");
    Check(Close(SoldierGoalRadius(std::numeric_limits<float>::quiet_NaN()),kSoldierGoalRadius),
          "non-finite radius falls back to kSoldierGoalRadius");
}
}  // namespace

int main() {
    Retargets();
    Classifies();
    MovingGoals();
    Vehicles();
    Corners();
    Headings();
    Reads();
    Claims();
    Stalls();
    ChangedCorridors();
    BlockedLegs();
    Routers();
    SearchesAgain();
    SoldierGoalRadii();
    std::printf("npc_navmesh_logic: %d checks passed\n",checks);
    return 0;
}
