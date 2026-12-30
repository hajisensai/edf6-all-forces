#include "scene.h"
#include "ground_navigation.h"
#include "nav_changes.h"
#include "stream_navigation.h"
#include "heli.h"
namespace crew {
namespace {
// Shared budget caps collision work across the entire NPC population and the support routes alike (one budget for
// both state sizes: never a static per instantiation). Each caller also yields after four edges, so one long route
// cannot consume it all.
std::uint64_t frame=~std::uint64_t{0};int queries=0;
const void* start=nullptr;const void* nextStart=nullptr;bool waiting=false;
// The frame's turn: whether `state`'s call waits for the first caller the last frame denied (the call then returns
// pending at once, its waypoint its `from`). The frame's budget is begun here, by whichever asks first: the call or
// GroundNavigateDeferred, so the order of the turn is the same whether a caller asked before calling or not.
bool Deferred(const void* state) noexcept {
    const auto now=GameFrame();
    if(frame!=now) {
        // Start the next frame at the first caller denied by the shared budget,
        // instead of starving the tail of the NPC update list. A vanished caller
        // can defer others for at most one frame; pointers are compared, never read.
        frame=now;queries=0;start=waiting ? nullptr : nextStart;nextStart=nullptr;waiting=start!=nullptr;
    }
    return waiting && start!=state;
}
// Check before both the 100 ms shortcut and the 500 ms budget-deferred coast.
// A changed search is restarted through Begin under the usual shared ray budget.
// Never clear another actor's search or spend a ray in the deferred path.
template<class State>
bool RefreshGround(State& state) noexcept {
    auto& areas=state.areas;
    const auto latest=navchanges::Latest();
    if(latest==areas.seen)return false;
    const auto previous=areas.seen;
    areas.seen=latest;
    for(int i=0;i<areas.used;++i) {
        const auto& b=areas.boxes[i];
        if(navchanges::Version(b.x0,b.z0,b.x1,b.z1)<=previous)continue;
        state.initialized=state.checked=state.searchingAhead=state.arrivedChecked=false;
        state.length=state.cursor=0;
        areas.Clear();
        return true;
    }
    return false;
}
template<class State>
bool PendingFloor(State& state,const float* from,npc::navigation::Point to,float radius,std::uint64_t ms,
                  streamnav::Resident& available) noexcept {
    if(!streamnav::access.ready)return false;
    const float target[3]={to.x,to.y,to.z};
    // Validate delayed coasting as well as a newly computed path. Losing a
    // block is not a wall, and a previously cached edge is not proof that
    // its physics is still installed.
    if(streamnav::Segment(from,target,radius,ms,available))return false;
    state.checked=false;
    return true;
}
template<class State>
npc::navigation::Point PursuitGoal(const State& state,npc::navigation::Point from,npc::navigation::Point goal,
    float stop,npc::navigation::Profile p) noexcept {
    // A moving vehicle on rolling terrain can change its height every
    // step. Do not throw away a partially searched, distant leg if both
    // destinations still require the same heading to within a cell.
    // Near the target, on a turn or a new order the exact goal wins.
    if(!state.initialized || state.failed || !p.ahead || !(p.horizon>0.f) ||
       (state.length && !state.searchingAhead) || state.stop!=stop)return goal;
    const auto old=state.goal;
    const float x=old.x-from.x,z=old.z-from.z,dx=goal.x-from.x,dz=goal.z-from.z;
    const float range=2.f*p.horizon+(std::max)(0.f,stop);
    if(!(x*x+z*z>range*range && dx*dx+dz*dz>range*range))return goal;
    if((x*dx+z*dz)*p.cell<=std::fabs(x*dz-z*dx)*p.horizon)return goal;
    return old;
}
template<class State>
npc::navigation::Result Navigate(State& state,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,npc::navigation::Profile profile,Hull hull,int budget=4) noexcept {
    using namespace npc::navigation;
    RefreshGround(state);
    if(Deferred(&state)) {
        waypoint[0]=from[0];waypoint[1]=from[1];waypoint[2]=from[2];return Result::pending;
    }
    waiting=false;
    if(!hull.clear)hull.object=nullptr;
    // A route searched round another body (or round none) is not this one's: search again (Begin).
    if(state.hull!=hull.object){state.hull=hull.object;state.initialized=false;state.arrivedChecked=false;}
    const Point here{from[0],from[1],from[2]},destination{to[0],to[1],to[2]};
    Point goal=destination;
    const bool onGraph=streamnav::Native(from);
    const bool exiting=onGraph && !streamnav::Native(to);
    // On Steel Tide the original graph itself spans several kilometres.
    // A vehicle's bounded grid cannot cover even the original apron in
    // one route. Keep short entries and ordinary static maps unchanged.
    const float dx=destination.x-here.x,dz=destination.z-here.z;
    const bool onward=!profile.ahead && (!profile.horizon || profile.horizon>2.f*profile.cell) &&
                      dx*dx+dz*dz>128.f*128.f;
    const bool longOrder=onGraph && !exiting && onward && streamnav::access.active && streamnav::access.active();
    const bool outdoor=!onGraph || exiting || longOrder;
    if(outdoor && Finite(here) && Finite(destination)) {
        streamnav::Scout(from,to,192.f,ms,exiting);
        // Admission has its own short proof. Onward routes that would
        // otherwise run out of the finite grid continue in checked legs.
        if(onward) {
            if(!profile.horizon)profile.horizon=64.f;
            profile.ahead=true;
        }
        goal=PursuitGoal(state,here,destination,stop,profile);
    }
    streamnav::Resident available;
    auto edge=[&](Point a,Point b,Point& out) noexcept {
        const float distance=Horizontal(a,b);
        if(distance>profile.cell*3.0f)return Edge::blocked;
        if(streamnav::access.ready) {
            const float first[3]={a.x,a.y,a.z},second[3]={b.x,b.y,b.z};
            if(!streamnav::Segment(first,second,profile.radius,ms,available))return Edge::pending;
        }
        const float spacing=profile.sampleStep>=0.25f && profile.sampleStep<=2.0f ? profile.sampleStep : 0.5f;
        const int steps=(std::max)(1,static_cast<int>(std::ceil(distance/spacing)));
        // 16 floor/clearance queries plus four water queries; with the vehicles' bodies (Hull), its four centre-line
        // sweeps (WalkEdge), each in up to two pieces (OutsideCircle) of up to kHullHits rays. The worst is what the edge
        // must find room for; what it did not cast (an edge blocked early, a sweep whose first ray met nothing) is given
        // back after it: every soldier's route sweeps the vehicles, and charging each the worst would cut the edges the
        // population searches a frame to some 2/5 for rays that are never cast.
        const int worst=steps*(20+(hull.clear ? 8*kHullHits : 0));
        if(queries+worst>4096){if(!nextStart)nextStart=&state;return Edge::pending;}
        int cast=0;
        bool waterUnknown=false;
        auto ground=[&](Point at,float step,float& y) noexcept {
            cast+=2;
            const float top[3]={at.x,at.y+step,at.z},bottom[3]={at.x,at.y-step,at.z};float hit[3];
            if(MapFloorRay(top,bottom,hit)<0.0f || !std::isfinite(hit[1]))return false;
            float surface=0.0f;
            const Sea sea=SeaAt(at.x,at.z,&surface);
            // A valid empty water-area list yields land, including dry caves.
            // unknown means the native probe is unavailable, not "underground".
            if(sea==Sea::unknown || (sea==Sea::water && !std::isfinite(surface))) {
                waterUnknown=true;return false;
            }
            if(sea==Sea::water && surface-hit[1]>profile.maxWaterDepth)return false;
            y=hit[1];return true;
        };
        auto clear=[&](Point a0,Point b0) noexcept {
            ++cast;
            const float a1[3]={a0.x,a0.y,a0.z},b1[3]={b0.x,b0.y,b0.z};float hit[3];
            return MapRay(a1,b1,hit)<0.0f;
        };
        auto body=[&](Point a0,Point b0) noexcept {
            if(!hull.clear)return true;
            return OutsideCircle(a0,b0,{hull.inside[0],hull.inside[1],hull.inside[2]},hull.room,[&](Point p,Point q) noexcept {
                if(Horizontal(p,q)+std::fabs(p.y-q.y)<1e-3f)return true;
                const float a1[3]={p.x,p.y,p.z},b1[3]={q.x,q.y,q.z};
                cast+=kHullHits;   // its rays are the query's own (at most kHullHits)
                return hull.clear(hull.object,a1,b1);
            });
        };
        state.areas.Include(a,b,profile.radius);
        const bool walkable=WalkEdge(a,b,out,profile,ground,clear,body);
        queries+=(std::min)(cast,worst);
        return walkable ? Edge::open : waterUnknown ? Edge::pending : Edge::blocked;
    };
    Point next{};
    const Result result=npc::navigation::Navigate(state,here,goal,stop,ms,next,edge,profile,budget);
    if(outdoor)state.target=destination;
    // A physics commit during a sweep must not publish a waypoint from mixed floors.
    if(result!=Result::pending && (RefreshGround(state) ||
       ((result==Result::moving || result==Result::arrived) && PendingFloor(state,from,next,profile.radius,ms,available)))) {
        state.arrivedChecked=false;
        waypoint[0]=from[0];waypoint[1]=from[1];waypoint[2]=from[2];return Result::pending;
    }
    waypoint[0]=next.x;waypoint[1]=next.y;waypoint[2]=next.z;return result;
}
}  // namespace
bool GroundNavigateDeferred(const npc::navigation::State& state) noexcept { return Deferred(&state); }
npc::navigation::Result GroundNavigate(npc::navigation::State& state,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,npc::navigation::Profile profile,Hull hull) noexcept {
    return Navigate(state,from,to,stop,ms,waypoint,profile,hull,4);
}
npc::navigation::Result GroundCoast(npc::navigation::State& state,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,Hull hull) noexcept {
    RefreshGround(state);
    npc::navigation::Point next{};
    const auto result=npc::navigation::Coast(state,{from[0],from[1],from[2]},{to[0],to[1],to[2]},stop,
        hull.clear ? hull.object : nullptr,ms,next);
    streamnav::Resident available;
    if(result==npc::navigation::Result::moving && PendingFloor(state,from,next,state.profile.radius,ms,available)) {
        waypoint[0]=from[0];waypoint[1]=from[1];waypoint[2]=from[2];
        return npc::navigation::Result::pending;
    }
    waypoint[0]=next.x;waypoint[1]=next.y;waypoint[2]=next.z;return result;
}
npc::navigation::Result GroundNavigate(npc::navigation::RouteState& state,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,npc::navigation::Profile profile,int budget) noexcept {
    return Navigate(state,from,to,stop,ms,waypoint,profile,Hull{},budget);
}
}
