// Execute the actual GroundNavigate world adapter. Only EDF scene boundaries are
// fixtures; water policy, budget, A*, cache and waypoint advancement are production.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../src/stream_navigation.inc"
#include "../src/scene.h"
#include "../src/heli.h"
#include "../src/ground_navigation.h"
#include "../src/nav_changes.h"
#include <cstdio>
#include <array>
#include <cmath>
#include <memory>
#include <vector>
namespace {
ULONGLONG frame=100;int queries=0,floors=0,waters=0,walls=0,cases=0,failures=0;
float floorHeight=0,surface=0;crew::Sea sea=crew::Sea::land;bool cornerWall=false;
bool crater=false,enclosed=false;
void Check(bool yes,const char* what){++cases;if(!yes){++failures;std::printf("FAIL %s\n",what);}}
void Scene(float floor,crew::Sea water,float waterAt=0){++frame;queries=floors=waters=walls=0;floorHeight=floor;sea=water;surface=waterAt;cornerWall=false;}
void Next(){++frame;queries=0;}
}
namespace crew {
namespace plugin_net {
OriginTag testOrigin{};
const OriginTag& CurrentOrigin() noexcept {return testOrigin;}
}
bool outsideReady=true;
bool StreamWorldStreams() noexcept {return true;}
bool StreamWorldPropsOpenGround(double x,double z,double& outX,double& outZ) noexcept {
    if(x!=3272. || z!=-4096.)return false;
    outX=x+15.;outZ=z-5.;return true;
}
bool StreamWorldNativeRoute(const float* point) noexcept {
    return !plugin_net::testOrigin.epoch && std::fabs(point[0])<=500.f && std::fabs(point[2])<=500.f;
}
unsigned readyCalls=0;
bool StreamWorldRouteReady(const float* point,bool* whole) noexcept {
    ++readyCalls;
    if(whole)*whole=outsideReady;
    return outsideReady || (std::fabs(point[0])<1024.f && std::fabs(point[2])<1024.f);
}
ULONGLONG GameFrame() noexcept{return frame;}
float MapFloorRay(const float* a,const float* b,float* hit) noexcept {
    ++queries;++floors;
    const float r2=a[0]*a[0]+a[2]*a[2];
    const float y=crater && r2>0.04f && r2<2.25f ? -6.0f : floorHeight;
    if(a[1]<y || b[1]>y)return -1;
    hit[0]=a[0];hit[1]=y;hit[2]=a[2];return a[1]-y;
}
float MapRay(const float* a,const float* b,float*) noexcept {
    ++queries;
    if(enclosed){++walls;return 0.1f;}
    if(cornerWall)for(int i=0;i<=32;++i){
        const float t=static_cast<float>(i)/32.0f,x=a[0]+(b[0]-a[0])*t,z=a[2]+(b[2]-a[2])*t;
        if(x>3.3f && x<3.9f && z>1.0f && z<2.0f){++walls;return 0.5f;}
    }
    return -1;
}
Sea SeaAt(float,float,float* y) noexcept{++queries;++waters;*y=surface;return sea;}
}
using namespace npc::navigation;
namespace {
Result Advance(State& s,const float* from,const float* to,float* next,Profile p={},int most=200) {
    Result r=Result::pending;
    for(int i=0;i<most && r==Result::pending;++i){Next();r=crew::GroundNavigate(s,from,to,0.1f,frame*16,next,p);Check(queries<=4096,"shared world query budget");}
    return r;
}
void Water() {
    auto s=std::make_unique<State>();float from[3]={0,0,0},to[3]={2,0,0},next[3]{};
    Scene(0,crew::Sea::land);
    Check(Advance(*s,from,to,next)==Result::moving && floors>0 && waters>0,"production adapter queries dry ground and native water boundary");
    *s={};Scene(-5,crew::Sea::water,0);from[1]=to[1]=-5;
    Check(Advance(*s,from,to,next)==Result::blocked,"seabed is not accepted as dry terrain");
    *s={};Scene(0,crew::Sea::water,0.3f);from[1]=to[1]=0;
    Check(Advance(*s,from,to,next)==Result::moving,"shallow wading accepted by default profile");
    *s={};Profile vehicle{};vehicle.maxWaterDepth=0.1f;
    Check(Advance(*s,from,to,next,vehicle)==Result::blocked,"vehicle depth limit applies to same shallow water");
    *s={};Scene(-30,crew::Sea::land);from[1]=to[1]=-30;
    Check(Advance(*s,from,to,next)==Result::moving,"real dry underground result remains reachable below sea level");
    *s={};Scene(-30,crew::Sea::unknown);
    Check(Advance(*s,from,to,next,{},2)==Result::pending && s->count==1,"unknown water probe is deferred, not guessed dry underground");
    sea=crew::Sea::land;
    Check(Advance(*s,from,to,next)==Result::moving,"deferred water probe recovers without dropping route");
    Scene(-30,crew::Sea::water,0);*s={};
    Check(Advance(*s,from,from,next)==Result::blocked,"arrival check cannot certify a deep-water spawn point");
}
void Corners() {
    auto s=std::make_unique<State>();Profile vehicle{};vehicle.cell=4;vehicle.waypointRadius=1.5f;
    float from[3]={3.1f,0,0},to[3]={4,0,4},next[3]{};
    Scene(0,crew::Sea::land);Begin(*s,{0,0,0},{4,0,4},vehicle,frame*16);
    s->path[0]={4,0,0};s->path[1]={4,0,4};s->length=2;s->checked=true;s->checkedAt=frame*16;
    Check(crew::GroundNavigate(*s,from,to,0.1f,frame*16,next,vehicle)==Result::moving && next[2]==4,
        "vehicle inside 1.5m waypoint radius advances to next waypoint");
    *s={};Begin(*s,{0,0,0},{4,0,4},vehicle,frame*16);
    s->path[0]={4,0,0};s->path[1]={4,0,4};s->length=2;s->checked=true;s->checkedAt=frame*16;cornerWall=true;Next();
    Check(crew::GroundNavigate(*s,from,to,0.1f,frame*16,next,vehicle)!=Result::moving && walls>0,
        "advancing waypoint rechecks current position diagonal instead of cutting wall corner");
}
void Fairness() {
    auto states=std::make_unique<State[]>(32);Scene(0,crew::Sea::land);
    float from[3]={0,0,0},to[3]={100,0,0},next[3]{};
    for(int f=0;f<16;++f){Next();for(int i=0;i<32;++i)crew::GroundNavigate(states[i],from,to,0.1f,frame*16,next);Check(queries<=4096,"population query budget");}
    bool every=true;for(int i=0;i<32;++i)every &= states[i].count>1;
    Check(every,"budget rotation eventually serves every actor, including update-list tail");
}
void LongSearch() {
    auto s=std::make_unique<State>();Scene(0,crew::Sea::land);Profile profile;profile.cell=4;
    const float from[3]={0,0,0},to[3]={900,0,0};float next[3]{};
    const auto began=frame*16;
    Check(Advance(*s,from,to,next,profile,2000)==Result::moving && frame*16-began>1500,
        "900m complete route survives planning longer than the movement-stall interval");
    const int plannedNodes=s->count;frame+=100;queries=0;
    Check(crew::GroundNavigate(*s,from,to,0.1f,frame*16,next,profile)!=Result::moving && s->count<plannedNodes,
        "an actor actually stuck after route creation still replans");
}
void SupportBeforeNpcs() {
    auto npcs=std::make_unique<State[]>(32);
    auto route=std::make_unique<RouteState>();Scene(0,crew::Sea::land);
    const float from[3]={0,0,0},goal[3]={100,0,0},npcGoal[3]={1000,0,0};float next[3]{};
    Profile profile;profile.cell=4;profile.greed=kRouteGreed;profile.horizon=2*profile.cell;
    // Establish a selected NPC budget turn before the early support caller begins.
    Next();for(int i=0;i<32;++i)crew::GroundNavigate(npcs[i],from,npcGoal,0.1f,frame*16,next);
    Result result=Result::pending;
    for(int f=0;f<100 && result==Result::pending;++f) {
        Next();
        for(int call=0;call<3 && result==Result::pending;++call)
            result=crew::GroundNavigate(*route,from,goal,0.1f,frame*16,next,profile);
        for(int i=0;i<32;++i)crew::GroundNavigate(npcs[i],from,npcGoal,0.1f,frame*16,next);
        Check(queries<=4096,"support and NPC population retain one bounded query budget");
    }
    Check(result==Result::moving && route->partial,"safe admission prefix completes under NPC load without solving the entire route");
}
// GroundNavigateDeferred asked before each call, and the call skipped when it says the caller waits (npcai.cpp MoveTo:
// its ends' floor rays then not cast), = every caller calling: the same results, waypoints, routes and queries, frame by
// frame, under a budget the population runs out of, with callers that miss frames (the one the turn waits for among
// them: "a vanished caller").
struct Step { Result result; float next[3]; int count,length,cursor,queries; bool skipped; };
void Settle() {   // the shared turn left by an earlier test let go: two frames with a caller arriving where it stands
    auto s=std::make_unique<State>();const float at[3]={0,0,0};float next[3]{};
    for(int i=0;i<3;++i){Next();crew::GroundNavigate(*s,at,at,0.1f,frame*16,next);}
}
std::vector<Step> Population(bool ask) {
    constexpr int kActors=24,kFrames=150;
    Settle();Scene(0,crew::Sea::land);
    auto states=std::make_unique<State[]>(kActors);
    std::vector<std::array<float,3>> at(kActors);   // each walks a metre a frame toward its waypoint while moving
    for(int i=0;i<kActors;++i)at[static_cast<std::size_t>(i)]={static_cast<float>(i)*3.0f,0,0};
    std::vector<Step> steps;
    for(int f=0;f<kFrames;++f) {
        Next();
        for(int i=0;i<kActors;++i) {
            if((f*7+i*3)%11==0)continue;   // not called this frame (dead, riding, ordered to stand)
            float* const from=at[static_cast<std::size_t>(i)].data();
            const float to[3]={static_cast<float>(i)*3.0f+12.0f+static_cast<float>(i%4)*6.0f,0,static_cast<float>(i%5)*7.0f};
            Step st{};
            st.skipped=ask && crew::GroundNavigateDeferred(states[i]);
            if(st.skipped){st.result=Result::pending;st.next[0]=from[0];st.next[1]=from[1];st.next[2]=from[2];}
            else st.result=crew::GroundNavigate(states[i],from,to,0.1f,frame*16,st.next);
            st.count=states[i].count;st.length=states[i].length;st.cursor=states[i].cursor;st.queries=queries;
            steps.push_back(st);
            if(st.result==Result::moving) {
                const float dx=st.next[0]-from[0],dz=st.next[2]-from[2],d=std::sqrt(dx*dx+dz*dz);
                const float k=d>1.0f ? 1.0f/d : 1.0f;
                from[0]+=dx*k;from[2]+=dz*k;
            }
        }
    }
    return steps;
}
void DeferredTurn() {
    const std::vector<Step> called=Population(false),asked=Population(true);
    bool same=called.size()==asked.size();
    int skipped=0,moving=0;
    for(std::size_t i=0;same && i<called.size();++i) {
        const Step &a=called[i],&b=asked[i];
        same=a.result==b.result && a.next[0]==b.next[0] && a.next[1]==b.next[1] && a.next[2]==b.next[2] && a.count==b.count &&
             a.length==b.length && a.cursor==b.cursor && a.queries==b.queries;
        skipped+=b.skipped;moving+=b.result==Result::moving;
    }
    std::printf("deferred turn: %zu calls, %d skipped, %d moving\n",called.size(),skipped,moving);
    Check(same,"callers asking GroundNavigateDeferred first and skipping the call = every caller calling");
    Check(skipped>100 && moving>300,"the population waited its turn and walked (the skip was taken and routes followed)");
}
// Testhub #31: the boarding soldier's route goes round its vehicle (crew::Hull), which the map ray does not see. The
// production adapter asks the hull's query on the route's centre line, not within the boarding circle, inside the
// shared budget; a route found blind to the hull (a move order's, the same goal) is searched again once it is given.
struct Box { float x,z,half; };
int hullRays=0;
bool HullMiss(const void* object,const float* a,const float* b) noexcept {
    ++queries;++hullRays;
    const Box& box=*static_cast<const Box*>(object);
    for(int i=0;i<=40;++i) {
        const float t=static_cast<float>(i)/40.0f,x=a[0]+(b[0]-a[0])*t,z=a[2]+(b[2]-a[2])*t,y=a[1]+(b[1]-a[1])*t;
        if(std::fabs(x-box.x)<box.half && std::fabs(z-box.z)<box.half && y<2.4f)return false;
    }
    return true;
}
void HullRoute() {
    Settle();Scene(0,crew::Sea::land);
    static const Box vehicle{0,0,1.6f};
    const float from[3]={-2.6f,0,1.0f},seat[3]={2.6f,0,-0.6f};float next[3]{};
    auto through=[&](const State& s){
        Point at{from[0],from[1],from[2]};
        for(int i=0;i<s.length;++i) {
            const float a[3]={at.x,0.5f,at.z},b[3]={s.path[i].x,0.5f,s.path[i].z};
            const int keep=queries;const bool miss=HullMiss(&vehicle,a,b);queries=keep;--hullRays;
            if(!miss)return true;
            at=s.path[i];
        }
        return false;
    };
    auto s=std::make_unique<State>();
    Check(Advance(*s,from,seat,next)==Result::moving && through(*s),"negative control: the map ray alone routes through the hull");
    crew::Hull hull{&HullMiss,&vehicle};
    hull.inside[0]=seat[0];hull.inside[1]=seat[1];hull.inside[2]=seat[2];hull.room=0.8f;
    hullRays=0;Result r=Result::pending;
    for(int i=0;i<400 && r==Result::pending;++i) {
        Next();r=crew::GroundNavigate(*s,from,seat,0.1f,frame*16,next,{},hull);
        Check(queries<=4096,"the hull's rays inside the shared world query budget");
    }
    Check(r==Result::moving && s->hull==&vehicle && !through(*s),"given the hull, the same order's route is searched again round it");
    Check(hullRays>0,"the production adapter asks the hull's query");
    Next();crew::GroundNavigate(*s,from,seat,0.1f,frame*16,next);
    Check(s->hull==nullptr,"without it again: the route is no longer the hull's");
}
// Review 2026-11-21 (testhub #41 / #47): Profile::ahead under the budget all soldiers share. A squad of 32 following the
// player (their slots 30 m ahead, moving on at a soldier's pace, then stopping), each as npcai.cpp MoveTo calls: its turn
// first (GroundNavigateDeferred), then GroundCoast or GroundNavigate with the soldiers' profile (SoldierRoute: a 48 m
// horizon) with Profile::ahead on or off. The frames a soldier stood, short of its slot, once it had first moved.
struct SquadRun { int stood=0,moving=0,arrived=0;long long queries=0;float behind=0.0f; };
SquadRun Squad(bool ahead) {
    constexpr int kSoldiers=32,kFrames=1600,kWalk=1200;
    Settle();Scene(0,crew::Sea::land);
    Profile p;p.horizon=48.0f;p.ahead=ahead;
    auto states=std::make_unique<State[]>(kSoldiers);
    std::vector<std::array<float,3>> at(kSoldiers);
    std::vector<bool> started(kSoldiers,false);
    auto slot=[](int i,int f,float* to){
        const float lead=30.0f+0.1f*static_cast<float>(f<kWalk ? f : kWalk);
        to[0]=lead-static_cast<float>(i%8)*2.0f;to[1]=0;to[2]=static_cast<float>(i/8)*3.0f;
    };
    for(int i=0;i<kSoldiers;++i)at[static_cast<std::size_t>(i)]={-static_cast<float>(i%8)*2.0f,0,static_cast<float>(i/8)*3.0f};
    SquadRun run;bool budget=true;
    for(int f=0;f<kFrames;++f) {
        Next();
        for(int i=0;i<kSoldiers;++i) {
            float* const from=at[static_cast<std::size_t>(i)].data();
            float to[3],next[3];slot(i,f,to);
            const Result r=crew::GroundNavigateDeferred(states[i]) ? crew::GroundCoast(states[i],from,to,1.0f,frame*16,next)
                                                                    : crew::GroundNavigate(states[i],from,to,1.0f,frame*16,next,p);
            budget=budget && queries<=4096;
            if(r==Result::moving) {
                started[static_cast<std::size_t>(i)]=true;++run.moving;
                const float dx=next[0]-from[0],dz=next[2]-from[2],d=std::sqrt(dx*dx+dz*dz);
                const float k=d>0.1f ? 0.1f/d : 1.0f;
                from[0]+=dx*k;from[2]+=dz*k;
            } else if(r==Result::arrived)++run.arrived;
            else if(started[static_cast<std::size_t>(i)])++run.stood;
        }
        run.queries+=queries;
    }
    Check(budget,"the squad inside the shared world query budget");
    for(int i=0;i<kSoldiers;++i) {
        float to[3];slot(i,kFrames,to);const float* const a=at[static_cast<std::size_t>(i)].data();
        run.behind+=std::sqrt((to[0]-a[0])*(to[0]-a[0])+(to[2]-a[2])*(to[2]-a[2]))/static_cast<float>(kSoldiers);
    }
    return run;
}
void SquadAhead() {
    const SquadRun off=Squad(false),on=Squad(true);
    std::printf("squad of 32 under the shared budget: stood %d frames without searching ahead, %d with (moving %d / %d, "
                "%.1f / %.1f m behind at the end, %lld / %lld world queries)\n",off.stood,on.stood,off.moving,on.moving,
                off.behind,on.behind,off.queries,on.queries);
    Check(off.stood>0,"negative control: without searching ahead the squad stands under the shared budget");
    Check(on.stood<off.stood && on.moving>off.moving,"searching ahead, the squad stands fewer frames in all and walks more");
    Check(on.behind<=off.behind+0.5f,"...and ends no further behind its slots");
    Check(on.queries<off.queries,"...for fewer world queries in all (its searches ahead are short: from its path's end)");
}
// GroundCoast: Coast for a caller kept waiting, given GroundNavigate's own arguments; another hull (normalised as
// GroundNavigate does: no query, no body) is another route, which it does not walk on.
void CoastHull() {
    Settle();Scene(0,crew::Sea::land);
    Profile p;p.horizon=48.0f;p.ahead=true;
    auto s=std::make_unique<State>();const float from[3]={0,0,0},to[3]={12,0,0};float next[3]{};
    Check(Advance(*s,from,to,next,p)==Result::moving,"a soldier's route");
    Next();Check(crew::GroundNavigate(*s,from,to,0.1f,frame*16,next,p)==Result::moving && s->checked,"its first edge checked");
    const auto at=frame*16;
    static const Box vehicle{6,6,1.0f};
    crew::Hull hull{&HullMiss,&vehicle};
    Check(crew::GroundCoast(*s,from,to,0.1f,at+16,next,hull)==Result::pending,"GroundCoast: not round a hull the route was not searched round");
    crew::Hull blind{};blind.object=&vehicle;   // no query: no body, as GroundNavigate takes it
    Check(crew::GroundCoast(*s,from,to,0.1f,at+32,next,blind)==Result::moving && next[0]==s->path[s->cursor].x,
        "GroundCoast: a hull without its query is none (GroundNavigate's), walked on");
}
void ChangedGround() {
    Settle();Scene(0,crew::Sea::land);crew::navchanges::Reset();
    Profile p;p.horizon=48.0f;p.ahead=true;
    const float from[3]={0,0,0},to[3]={12,0,0};float next[3]{};
    auto a=std::make_unique<State>(),b=std::make_unique<State>();
    Check(Advance(*a,from,to,next,p)==Result::moving,"prepare a budget-deferred route");
    Check(Advance(*b,from,to,next,p)==Result::moving,"prepare a checked route");
    Next();
    Check(crew::GroundNavigate(*a,from,to,0.1f,frame*16,next,p)==Result::moving && a->checked,"refresh first edge");
    crew::navchanges::Changed(-302,-302,-300,-300);
    Next();
    Check(crew::GroundCoast(*a,from,to,0.1f,frame*16,next)==Result::moving && queries==0,
          "unrelated damage retains the coast and consumes no world queries");
    crater=true;crew::navchanges::Changed(-1.5f,-1.5f,1.5f,1.5f);
    Check(crew::GroundCoast(*a,from,to,0.1f,frame*16,next)==Result::pending && queries==0 && !a->initialized && next[0]==0,
          "a newly unsupported coast stops without taking the next caller's budget");
    Check(crew::GroundNavigate(*b,from,to,0.1f,frame*16,next,p)!=Result::moving && queries>0 && queries<=4096,
          "a fresh check cannot hide a new hole even inside 100 ms");
    Check(Advance(*a,from,to,next,p,8)==Result::blocked,"the new floor six metres down is not a connected step");
    crater=false;enclosed=true;crew::navchanges::Changed(-2,-2,2,2);
    Check(Advance(*a,from,to,next,p,8)==Result::blocked && walls>0,"solid collision still closes the route");
    const auto retry=a->retryAt;
    enclosed=false;crew::navchanges::Changed(-2,-2,2,2);
    Check(Advance(*a,from,to,next,p)==Result::moving && frame*16<retry,
          "demolition reopens a blocked search without waiting for its one-second retry");
    auto support=std::make_unique<RouteState>();Next();
    Check(crew::GroundNavigate(*support,from,to,0.1f,frame*16,next)==Result::pending && support->count>1,
          "support search retains a partial frontier");
    crater=true;crew::navchanges::Changed(-2,-2,2,2);Next();
    Check(crew::GroundNavigate(*support,from,to,0.1f,frame*16,next)!=Result::moving && support->count==1 && queries<=4096,
          "new hole drops the support search's obsolete frontier");
    // Stationary arrival check is cached within 250 ms, but invalidated immediately by local terrain damage.
    crater=false;crew::navchanges::Reset();
    auto parked=std::make_unique<RouteState>();
    const auto veh=crew::GroundVehicleProfile();
    const float parkedAt[3]={0.5f,0,0};
    Next();
    Check(crew::GroundNavigate(*parked,parkedAt,parkedAt,1.0f,frame*16,next,veh)==Result::arrived && queries>0,
          "initial stationary vehicle arrival queries ground support");
    Next();
    Check(crew::GroundNavigate(*parked,parkedAt,parkedAt,1.0f,frame*16,next,veh)==Result::arrived && queries==0,
          "stationary arrival reuses cached support within 250 ms");
    crater=true;crew::navchanges::Changed(-2,-2,2,2);Next();
    Check(crew::GroundNavigate(*parked,parkedAt,parkedAt,1.0f,frame*16,next,veh)==Result::blocked && queries>0,
          "terrain damage under parked vehicle invalidates cached arrival immediately");
    crater=false;crew::navchanges::Reset();
}
// 2026-11-21 (「npc 寻路好像不会绕开载具」): every soldier's route (npcai.cpp MoveTo: RouteHull) goes round the vehicles'
// bodies, not only the one it boards -- a move order's, no vehicle boarded (Hull::object none). Two parked vehicles side by
// side, touching, across the straight line to the goal: the map ray alone routes
// through them; with the vehicles' query the route goes round their boxes, its every segment clear of both.
const Box parked[2]={{4.0f,-1.4f,1.6f},{4.0f,1.6f,1.6f}};
int vehicleRays=0;
bool VehiclesMiss(const void* object,const float* a,const float* b) noexcept {
    bool miss=true;
    for(const Box& box:parked)miss=HullMiss(&box,a,b) && miss;
    queries-=1;hullRays-=2;++vehicleRays;   // one query of the adapter's (HullMiss counted each box)
    return object==nullptr && miss;
}
bool ThroughParked(const State& s,const float* from) {
    Point at{from[0],from[1],from[2]};
    for(int i=0;i<s.length;++i) {
        for(float h:{0.3f,1.2f,1.8f}) {
            const float a[3]={at.x,h,at.z},b[3]={s.path[i].x,h,s.path[i].z};
            const int keep=queries,rays=hullRays;
            for(const Box& box:parked)if(!HullMiss(&box,a,b)){queries=keep;hullRays=rays;return true;}
            queries=keep;hullRays=rays;
        }
        at=s.path[i];
    }
    return false;
}
void VehicleRoute() {
    Settle();Scene(0,crew::Sea::land);
    const float from[3]={-1.0f,0,0.1f},goal[3]={9.0f,0,0.1f};float next[3]{};
    auto s=std::make_unique<State>();
    Check(Advance(*s,from,goal,next)==Result::moving && ThroughParked(*s,from),
          "negative control: the map ray alone routes a move order through the parked vehicles");
    const crew::Hull vehicles{&VehiclesMiss,nullptr};
    *s={};vehicleRays=0;Result r=Result::pending;
    for(int i=0;i<400 && r==Result::pending;++i) {
        Next();r=crew::GroundNavigate(*s,from,goal,0.1f,frame*16,next,{},vehicles);
        Check(queries<=4096,"the vehicles' rays inside the shared world query budget");
    }
    Check(r==Result::moving && s->hull==nullptr && !ThroughParked(*s,from),
          "with the vehicles' query, a move order's route goes round the parked vehicles' boxes");
    Check(vehicleRays>0,"the production adapter asks the vehicles' query without a vehicle boarded");
    // Walking it: each waypoint's leg from where the walker stands is still clear (the edge rechecked as it goes).
    float at[3]={from[0],from[1],from[2]};bool clear=true,arrived=false;
    for(int f=0;f<600 && !arrived;++f) {
        Next();const Result w=crew::GroundNavigate(*s,at,goal,0.3f,frame*16,next,{},vehicles);
        if(w==Result::arrived){arrived=true;break;}
        if(w!=Result::moving)continue;
        const float dx=next[0]-at[0],dz=next[2]-at[2],d=std::sqrt(dx*dx+dz*dz),k=d>0.25f ? 0.25f/d : 1.0f;
        const float to[3]={at[0]+dx*k,0.5f,at[2]+dz*k},a[3]={at[0],0.5f,at[2]};
        const int keep=queries,rays=hullRays;
        for(const Box& box:parked)clear=HullMiss(&box,a,to) && clear;
        queries=keep;hullRays=rays;
        at[0]=to[0];at[2]=to[2];
    }
    Check(arrived && clear,"the walker following the route arrives without entering a vehicle's box");
    // The worst of the vehicles' rays is room asked for, the unspent given back: a population with the query is still
    // served within the frames Fairness gives one without it.
    auto states=std::make_unique<State[]>(32);
    const float distant[3]={100,0,40};
    for(int f=0;f<16;++f){Next();for(int i=0;i<32;++i)crew::GroundNavigate(states[i],from,distant,0.1f,frame*16,next,{},vehicles);Check(queries<=4096,"population with the vehicles' query: budget");}
    bool every=true;for(int i=0;i<32;++i)every &= states[i].count>1;
    Check(every,"the vehicles' query's unspent rays given back: every actor of the population served");
    // One frame of the shared budget on open ground: an edge of 4 half-metre steps casts 20 map queries a step and,
    // with the vehicles' query, 4 of its calls (kHullHits rays each) -- 36, where its worst is 52. Charged what it
    // cast, a population searches over 20/36 of the edges it does without the query; charged the worst, 20/52.
    auto nodes=[&](bool query) {
        Settle();Scene(0,crew::Sea::land);
        auto population=std::make_unique<State[]>(64);
        Next();int total=0;
        for(int i=0;i<64;++i) {
            crew::GroundNavigate(population[i],from,distant,0.1f,frame*16,next,{},query ? vehicles : crew::Hull{});
            total+=population[i].count-1;
        }
        return total;
    };
    const int blind=nodes(false),seeing=nodes(true);
    std::printf("one frame's budget: %d nodes without the vehicles' query, %d with it\n",blind,seeing);
    Check(blind>0 && seeing*100>=blind*50,"the vehicles' unspent rays given back to the frame's shared budget");
}
void GraphDomain() {
    namespace nav=crew::streamnav;
    using Bytes=std::vector<unsigned char>;
    const auto put=[](Bytes& dst,std::size_t index,auto value) {std::memcpy(dst.data()+index,&value,sizeof value);};
    const auto chunk=[](const char* tag,const Bytes& bytes) {
        Bytes block(8);
        const auto n=static_cast<unsigned>(8+bytes.size());
        for(unsigned i=0;i<4;++i)block[i]=static_cast<unsigned char>(n>>(24-8*i));
        std::memcpy(block.data()+4,tag,4);
        block.insert(block.end(),bytes.begin(),bytes.end());return block;
    };
    // A single triangular walkable face in an otherwise much larger
    // square. There are no files, installed game or native calls involved.
    Bytes meta(48),data(288),items(96);
    std::memcpy(meta.data(),"DMVN",4);
    put(meta,4,0x130u);put(meta,36,44u);put(meta,40,1u);
    const auto item=[&](unsigned id,unsigned where,unsigned length) {
        put(items,12*id+4,where);put(items,12*id+8,length);
    };
    item(1,0,1);item(2,4,3);item(3,40,1);item(4,152,9);
    item(5,164,1);item(6,180,3);item(7,240,3);
    put(data,0,2u);put(data,4,4u);put(data,12,3u);
    put(data,40,5u);put(data,44,6u);put(data,48,7u);
    std::memcpy(data.data()+152,"NavMesh0",9);
    put(data,172,3u);
    for(unsigned i=0;i<3;++i) {
        put(data,180+i*20,i);put(data,184+i*20,(i+1)%3);
        put(data,240+i*16,i==1 ? 96.f : 0.f);
        put(data,248+i*16,i==2 ? 96.f : 0.f);
    }
    const auto read=[&](const std::wstring& file,std::size_t) {
        if(file.find(L".NVMD")!=std::wstring::npos)return meta;
        auto contents=chunk("DATA",data);
        const auto index=chunk("INDX",chunk("ITEM",items));
        contents.insert(contents.end(),index.begin(),index.end());
        return chunk("TAG0",contents);
    };
    nav::SetDomain(nav::LoadDomain(L"test",L"small",read));
    Check(nav::BakedAt(20,30) && !nav::BakedAt(80,80) && !nav::BakedAt(97,0) && !nav::BakedAt(-.01,0),
          "the graph's projected faces, not the larger terrain bounds, choose the router");
    put(meta,44,1024u);
    nav::SetDomain(nav::LoadDomain(L"test",L"other",read));
    Check(!nav::BakedAt(20,30),"an incompatible section map never inherits the previous graph");
    put(meta,44,0u);
    nav::SetDomain(nav::LoadDomain(L"test",L"small",read));
    Check(nav::BakedAt(20,30),"a later compatible map re-enables its own native paths");
    nav::SetDomain({});
    Check(!nav::BakedAt(20,30),"missing graph hands a streamed route to the checked physical grid");
}
void StreamRoutes() {
    namespace nav=crew::streamnav;
    namespace sw=crew::streamworld;
    Settle();Scene(0,crew::Sea::land);
    auto& origin=crew::plugin_net::testOrigin;
    origin={37,0,0,0};
    nav::Install();
    const float center[3]={0,-30,0},cave[3]={31,-27,0},edge[3]={489,0,0},outside[3]={5200,0,0};
    float goal[3]{};
    Check(nav::BakedGoal(center,cave,1,goal) && goal[0]==31 && goal[1]==-27,"authored floors retain the exact native goal");
    Check(nav::BakedGoal(center,outside,1,goal) && goal[0]>492 && goal[0]<496,
          "a goal past the district first uses its authored exit streets");
    Check(!nav::BakedGoal(edge,outside,1,goal) && !nav::BakedGoal(outside,cave,1,goal),
          "both directions hand the seam over to the rolling physical grid");
    {
        const float a[3]={1022,0,1022},b[3]={1026,0,1026};
        nav::Resident live;
        crew::readyCalls=0;
        for(int pass=0;pass<8;++pass)
            Check(nav::Segment(a,b,.65f,frame*16,live),"an installed diagonal is usable");
        Check(crew::readyCalls==4,"the four corner blocks are each consulted once per search call");
        nav::Resident fresh;
        nav::access.ready=[](const float* p,bool* whole) noexcept {
            if(whole)*whole=false;
            return (p[0]<1024.f)==(p[2]<1024.f);
        };
        Check(!nav::Segment(a,b,.65f,frame*16,fresh),"unloaded sides of a diagonal prevent cutting the corner");
        const float inside[3]={501,0,25},beyond[3]={502,0,25};
        nav::access.ready=[](const float* p,bool* whole) noexcept {
            if(whole)*whole=false;
            return p[0]<501.5f;
        };
        Check(nav::Ready(inside,frame*16,&fresh) && !nav::Ready(beyond,frame*16,&fresh),
              "one ready native point is never mistaken for an entire resident block");
        nav::Install();nav::requests={};
    }
    origin={37,1,3,-4};
    Check(!nav::BakedGoal(center,cave,1,goal),"never sample an unmoved graph after the room moves");
    {
        crew::PlayArea bounds{};
        bounds.ground=true;
        for(int i=0;i<2;++i){bounds.lo[i]=-500;bounds.hi[i]=500;}
        float entrance[3]={200,7,0};
        Check(nav::ClearEntry(entrance,center,bounds,30,100) && entrance[0]==215.f && entrance[1]==7.f && entrance[2]==-5.f,
              "deferred reinforcement avoids future solid geometry in the correct world frame");
        entrance[0]=200.f;entrance[2]=0.f;bounds.hi[0]=240.f;
        Check(!nav::ClearEntry(entrance,center,bounds,30,100) && entrance[0]==200.f,
              "a replacement outside the safe field inset is rejected");
        const float targetNear[3]={308.f,0,0};bounds.hi[0]=500.f;
        Check(!nav::ClearEntry(entrance,targetNear,bounds,30,100) && entrance[2]==0.f,
              "avoiding a tree cannot shorten the journey below its original minimum");
    }
    crew::outsideReady=false;
    const float entry[3]={1023,0,-1023},target[3]={1010,0,-1010};
    Check(!nav::Admission(entry,target,frame*16),"an arrival straddling a corner waits for all adjacent ground");
    // Change the local origin between a route request and its streaming
    // pass. All requested absolute tiles must stay put.
    origin={37,2,-2,5};
    sw::Occupancy occupied{};
    std::vector<sw::Focus> foci;
    const sw::Window window{{-2048,0,5120},65636.,150.};
    nav::Approaches({},window,occupied,foci,frame*16);
    const auto contains=[&](int col,int row){
        for(const auto& f:foci)if(f.priority==sw::kLive && sw::BlockOf(f.x,f.z)==sw::BlockKey{col,row})return true;
        return false;
    };
    Check(foci.size()==3 && contains(4,-5) && contains(4,-6) && contains(3,-6),
          "all missing footprint blocks requested exactly once in persistent room coordinates");
    foci.clear();nav::Approaches({},window,occupied,foci,frame*16+nav::kKeepMs);
    Check(foci.empty(),"old route requests expire");
    Check(!nav::Landing(entry,16.f,frame*16+nav::kKeepMs+10),"landing reissues a request after expiry");
    origin={38,0,0,0};
    nav::Approaches({},window,occupied,foci,frame*16+nav::kKeepMs+11);
    Check(foci.empty(),"no request crosses a mission change");
    std::vector<crew::StreamBody> swarm(1500,{1020.,1.,1020.,nullptr,false});
    occupied.Add(window,1020,1020,false);
    nav::Approaches(swarm,window,occupied,foci,frame*16);
    Check(foci.size()==3 && contains(1,0) && contains(0,1) && contains(1,1),
          "a swarm requests the next three native movement blocks once at a corner");
    foci.clear();swarm[0]={-1022.,1.,-1022.,nullptr,false};swarm.resize(1);
    nav::Approaches(swarm,window,occupied,foci,frame*16);
    Check(foci.size()==3 && contains(-2,-2) && contains(-1,-2) && contains(-2,-1),
          "negative seams use floor rather than truncation");
    auto foot=std::make_unique<State>();float at[3]={1023.8f,0,10},next[3]{},here[3]={1025.8f,0,10};
    Profile walking{};walking.horizon=48;walking.ahead=true;
    const auto r=Advance(*foot,at,here,next,walking,8);
    Check(r==Result::pending && !foot->failed && floors==0,"an unlaid first edge cannot be labelled impassable or raycast");
    crew::outsideReady=true;
    Check(Advance(*foot,at,here,next,walking)==Result::moving && foot->checked,"the pending edge resumes when the block arrives");
    crew::outsideReady=false;
    Check(crew::GroundCoast(*foot,at,here,.1f,frame*16+8,next)==Result::pending && !foot->checked,
          "a cached edge cannot coast onto recycled terrain");
    crew::outsideReady=true;
    auto route=std::make_unique<RouteState>();
    Profile driving{};driving.cell=4;driving.greed=kRouteGreed;driving.waypointRadius=1.f;
    bool arrived=false,progress=false,good=true;
    float vehicle[3]={2,0,120},to[3]={5150,0,120};
    nav::access.native=[](const float*) noexcept {return true;};
    Next();crew::GroundNavigate(*route,vehicle,to,.5f,frame*16,next,driving);
    Check(route->profile.horizon>0 && route->profile.ahead,
          "even within the original multi-kilometre apron a vehicle does not need one unbounded search");
    const auto command=crew::GroundVehicleProfile();
    Next();crew::GroundNavigate(*route,vehicle,to,.5f,frame*16,next,command);
    Check(route->profile.horizon==command.horizon && route->profile.ahead,
          "long driver orders retain their existing horizon and preplan the next leg");
    auto admission=driving;admission.horizon=2.f*admission.cell;
    Next();crew::GroundNavigate(*route,vehicle,to,.5f,frame*16,next,admission);
    Check(route->profile.horizon==admission.horizon && !route->profile.ahead,
          "the short admission proof keeps its original search policy");
    nav::Install();
    // Use the actual block planner with only three slots, one new
    // publication every eight steps. A long route cannot be resident
    // all at once. Advance the world's foci only after the actor asks.
    static std::vector<sw::Slot> road;
    road={{true,{0,0}},{},{}};
    nav::requests={};
    nav::access.ready=[](const float* point,bool* whole) noexcept {
        const auto key=sw::BlockOf(point[0],point[2]);
        for(const auto& tile:road)if(tile.used && tile.key==key) {
            if(whole)*whole=true;
            return true;
        }
        return false;
    };
    const sw::Window field{{},65636.,150.};
    int loaded=0,recycled=0;
    bool allSupported=true;
    for(int tick=0;tick<12000;++tick) {
        Next();
        // A distant moving quarry bobs up and down. A search restarted
        // for every such change would never finish a leg.
        to[1]=vehicle[0]<4500.f && (tick&1) ? 2.f : 0.f;
        const auto result=crew::GroundNavigate(*route,vehicle,to,.5f,frame*16,next,driving);
        if(result==Result::arrived){arrived=true;break;}
        if(result==Result::blocked || queries>4096){good=false;break;}
        if(result==Result::moving) {
            const float dx=next[0]-vehicle[0],dz=next[2]-vehicle[2];
            const float len=std::hypot(dx,dz);
            if(len>0.f) {
                const float scale=(std::min)(1.f,1.5f/len);
                vehicle[0]+=dx*scale;vehicle[2]+=dz*scale;
            }
            if(vehicle[0]>1024.f && route->partial)progress=true;
        }
        if(!nav::access.ready(vehicle,nullptr))allSupported=false;
        if(tick%8==0) {
            sw::Occupancy hereNow{};
            hereNow.Add(field,vehicle[0],vehicle[2],false);
            std::set<sw::BlockKey> held;
            std::vector<sw::BlockKey> standing;
            foci.clear();
            hereNow.Append(foci,held,standing);
            nav::Approaches({{vehicle[0],0,vehicle[2],nullptr,false}},field,hereNow,foci,frame*16);
            const auto plan=sw::Plan(foci,road,held,sw::PlanParams{1,512.},&field);
            for(const auto& op:plan.ops){++loaded;if(op.hadOld)++recycled;}
            sw::ApplyOps(road,plan.ops);
        }
    }
    Check(good && arrived && progress && vehicle[0]>5149.f,
          "a live vehicle follows a moving goal over five outdoor blocks with the same query budget");
    Check(allSupported && loaded>=5 && recycled>=3,
          "forward streaming and recycling never unload the pursuing vehicle's floor");
    road.clear();
    nav::access={};nav::requests={};
}
}
int main(){Water();Corners();LongSearch();Fairness();SupportBeforeNpcs();DeferredTurn();HullRoute();VehicleRoute();SquadAhead();CoastHull();ChangedGround();GraphDomain();StreamRoutes();std::printf("ground navigation runtime: %d checks, %d failures\n",cases,failures);return failures ? 1 : 0;}
