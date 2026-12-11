#include "scene.h"
#include "ground_navigation.h"
#include "nav_changes.h"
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
        state.initialized=state.checked=state.searchingAhead=false;
        state.length=state.cursor=0;
        areas.Clear();
        return true;
    }
    return false;
}
template<class State>
npc::navigation::Result Navigate(State& state,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,npc::navigation::Profile profile,Hull hull) noexcept {
    using namespace npc::navigation;
    RefreshGround(state);
    if(Deferred(&state)) {
        waypoint[0]=from[0];waypoint[1]=from[1];waypoint[2]=from[2];return Result::pending;
    }
    waiting=false;
    if(!hull.clear)hull.object=nullptr;
    // A route searched round another body (or round none) is not this one's: search again (Begin).
    if(state.hull!=hull.object){state.hull=hull.object;state.initialized=false;}
    auto edge=[&](Point a,Point b,Point& out) noexcept {
        const float distance=Horizontal(a,b);
        if(distance>profile.cell*3.0f)return Edge::blocked;
        const int steps=(std::max)(1,static_cast<int>(std::ceil(distance/0.5f)));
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
    const Result result=npc::navigation::Navigate(state,{from[0],from[1],from[2]},{to[0],to[1],to[2]},stop,ms,next,edge,profile);
    // A physics commit during a sweep must not publish a waypoint from mixed floors.
    if(result!=Result::pending && RefreshGround(state)) {
        waypoint[0]=from[0];waypoint[1]=from[1];waypoint[2]=from[2];return Result::pending;
    }
    waypoint[0]=next.x;waypoint[1]=next.y;waypoint[2]=next.z;return result;
}
}  // namespace
bool GroundNavigateDeferred(const npc::navigation::State& state) noexcept { return Deferred(&state); }
npc::navigation::Result GroundNavigate(npc::navigation::State& state,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,npc::navigation::Profile profile,Hull hull) noexcept {
    return Navigate(state,from,to,stop,ms,waypoint,profile,hull);
}
npc::navigation::Result GroundCoast(npc::navigation::State& state,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,Hull hull) noexcept {
    RefreshGround(state);
    npc::navigation::Point next{};
    const auto result=npc::navigation::Coast(state,{from[0],from[1],from[2]},{to[0],to[1],to[2]},stop,
        hull.clear ? hull.object : nullptr,ms,next);
    waypoint[0]=next.x;waypoint[1]=next.y;waypoint[2]=next.z;return result;
}
npc::navigation::Result GroundNavigate(npc::navigation::RouteState& state,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,npc::navigation::Profile profile) noexcept {
    return Navigate(state,from,to,stop,ms,waypoint,profile,Hull{});
}
}
