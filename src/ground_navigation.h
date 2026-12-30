// Bounded ground routing, independent of EDF object layouts. All moves are checked
// against floor support and body clearance by the supplied edge query.
#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
namespace npc::navigation {
struct Point { float x{},y{},z{}; };
inline float Horizontal(Point a,Point b) noexcept {return std::hypot(a.x-b.x,a.z-b.z);}
inline bool Finite(Point p) noexcept {return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
// The search's estimate: the shortest 8-way grid walk (straight cells and diagonals) from a cell to `b`, the goal's
// own cell (State::aim), so that every step along an unobstructed route keeps the estimate exact. The Euclidean
// distance to the goal it replaced undercounts every route off the grid's axes and diagonals (650 m at 22.5 deg by
// 8 %): the search opened every cell of the ellipse whose estimate was under the true cost before it got anywhere,
// thousands of cells against kNodes even on open ground, and support entries 650-950 m out were all refused after
// ~40 s each (2026-10-09 17:00, the user's tank "dispatching" forever). Aimed at the goal point itself (off the grid)
// it rose a fraction over the last cells, and the search then had to exhaust the whole band of equally short walks.
inline float GridEstimate(Point a,Point b) noexcept {
    const float dx=std::fabs(a.x-b.x),dz=std::fabs(a.z-b.z);
    return (std::max)(dx,dz)+0.41421356f*(std::min)(dx,dz);
}
constexpr float kWaypointReach=0.45f;
struct Profile {
    float radius=0.65f,height=1.8f,step=0.55f,cell=2.0f;
    float maxWaterDepth=0.35f; // conservative wading allowance, not swimming/amphibious navigation
    float waypointRadius=kWaypointReach; // intermediate corners; final arrival still uses the caller's stop
    float sampleStep=0.5f; // WalkEdge floor/clearance sample spacing (m); vehicles use 1.0 m for their 7 m footprint
    // >1: the estimate weighs this much (weighted A*): routes at most `greed` times the shortest, found opening far
    // fewer cells round obstacles in the way. 1: the shortest route.
    float greed=1.0f;
    // 0: a route is a whole one to the goal or none (the support planner proves an entry reaches its target). > 0 (the
    // NPCs' map orders): a rolling horizon -- the search ends at the first node it would expand this far (m) from where it
    // began, and the actor walks that prefix (every edge of it checked as any) and searches again from its end. Searching
    // a whole 200 m route at a few edges a frame under the shared per-frame budget left a soldier standing for most of a
    // minute (the user, 2026-10-09: "移动攻击…不能让他边走边打吗"; the log: `move order` and the same position for 40 s).
    // When the bounded search runs out of nodes (or of ground) before the horizon, it walks to the node nearest the
    // goal if that is nearer than where it stands; else blocked as before. Never a straight-line fallback.
    float horizon=0.0f;
    // With a horizon: the next leg (and a route to a goal that moved) is searched from the end of the path being walked
    // while the actor walks it, instead of the actor standing at each leg's end and at each move of its goal until a new
    // search from where it stands is done. Testhub #41 / #47 (2026-11-21): soldiers following the player stood every
    // kRouteHorizon m and whenever the point they followed moved 16 m, for as long as a search under the budget all of
    // them share took -- "经常完全停住", "地下关卡几乎跟不上". The path ahead was already checked edge by edge; a leg searched
    // ahead starts at its end, so the walk goes on without a gap. Off for the routes that must be whole (support entries).
    bool ahead=false;
};
enum class Edge { blocked,open,pending };
enum class Result { pending,moving,arrived,blocked };
// The search keeps every cell it has reached (open and closed): each step along a route reaches 5-7 new ones, so a
// state of N nodes plans routes of some N/7 cells. kNodes is a soldier's own (256 of them): orders across a fight.
// kRouteNodes is a support route's (support_dispatch.cpp, a few dozen): entries stand 650-950 m out on 4 m cells,
// up to ~240 cells, which kNodes could not hold even on open ground with a perfect estimate (2026-10-09).
constexpr int kNodes=1536,kRouteNodes=4096,kPath=512;
// A support route's greed (Profile::greed): it must find a way in, not the shortest; with it a route of RouteState gets
// round a wall 400 m long across its middle, where the shortest-route search runs out of nodes (ground_navigation_test).
constexpr float kRouteGreed=2.0f;
// Keep a bounded description of the collision queries behind this search, including
// closed edges. A demolished wall can reopen a failed search as well as a detour.
// Consecutive boxes keep a diagonal route from depending on its entire enclosing
// rectangle. Coalesce on overflow; no edge is dropped, even for a 900 m route.
struct RouteAreas {
    struct Box {
        float x0,z0,x1,z1;
        Box With(Box b) const noexcept {
            return {(std::min)(x0,b.x0),(std::min)(z0,b.z0),(std::max)(x1,b.x1),(std::max)(z1,b.z1)};
        }
    };
    static constexpr int kBoxes=8;
    Box boxes[kBoxes]{};
    int used{};
    float span=24.0f;
    std::uint64_t seen{};
    void Clear() noexcept {used=0;span=24.0f;}
    void Include(Point a,Point b,float radius) noexcept {
        const Box edge{(std::min)(a.x,b.x)-radius,(std::min)(a.z,b.z)-radius,
                       (std::max)(a.x,b.x)+radius,(std::max)(a.z,b.z)+radius};
        if(used) {
            const Box both=boxes[used-1].With(edge);
            if(both.x1-both.x0<=span && both.z1-both.z0<=span){boxes[used-1]=both;return;}
        }
        if(used==kBoxes) {
            used=kBoxes/2;
            for(int i=0;i<used;++i)boxes[i]=boxes[2*i].With(boxes[2*i+1]);
            span*=2.0f;
        }
        boxes[used++]=edge;
    }
};
// A bucket stores one-based node indices; the link fits in Node's trailing padding.
struct Node { Point at;float g{},f{};int x{},z{},parent=-1;bool closed{};std::uint16_t nextInBucket{}; };
static_assert(sizeof(Node)==36);
template<int N>
struct BasicState {
    static constexpr int kCapacity=N;
    Node nodes[N]{};Point path[kPath]{};
    static_assert(N<=65535);
    static constexpr unsigned kBuckets=N<=kNodes ? 512 : 1024;
    std::uint16_t cells[kBuckets]{};
    static constexpr int kIndexedFrontier=768;
    static constexpr int kFrontierWords=(N+63)/64;
    std::uint64_t open[kFrontierWords]{};

    void SetClosed(int index,bool closed) noexcept {
        nodes[index].closed=closed;
        if(count<kIndexedFrontier)return;
        auto& word=open[index/64];
        const auto bit=std::uint64_t{1}<<(index%64);
        if(closed)word&=~bit;
        else word|=bit;
    }

    template<class Visit>
    void VisitOpen(Visit visit) const noexcept {
        if(count<kIndexedFrontier) {
            for(int index=0;index<count;++index)if(!nodes[index].closed)visit(index);
            return;
        }
        // Preserve insertion order because the floating tie rule depends on that order.
        for(int i=0;i<(count+63)/64;++i) {
            for(auto bits=open[i];bits;bits&=bits-1) {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
                unsigned long offset;
                _BitScanForward64(&offset,bits);
#elif defined(_MSC_VER)
                unsigned long offset;
                const auto lower=static_cast<unsigned long>(bits);
                _BitScanForward(&offset,lower ? lower : static_cast<unsigned long>(bits>>32));
                if(!lower)offset+=32;
#else
                const auto offset=__builtin_ctzll(bits);
#endif
                visit(i*64+static_cast<int>(offset));
            }
        }
    }


    static unsigned Bucket(int x,int z) noexcept {
        const std::uint32_t hash=std::uint32_t(x)*0x8da6b343u ^ std::uint32_t(z)*0xd8163841u;
        return (hash^(hash>>16))&(kBuckets-1);
    }
    int FindCell(int x,int z,float y) const noexcept {
        int found=-1;
        // Traverse newest first, retaining the earliest compatible floor as the original search did.
        for(auto link=cells[Bucket(x,z)];link;link=nodes[link-1].nextInBucket) {
            const auto& n=nodes[link-1];
            if(n.x==x && n.z==z && std::fabs(n.at.y-y)<0.25f)found=link-1;
        }
        return found;
    }
    void AddNode(Node node) noexcept {
        auto& head=cells[Bucket(node.x,node.z)];
        node.nextInBucket=head;
        nodes[count++]=node;
        head=static_cast<std::uint16_t>(count);
        if(count==kIndexedFrontier) {
            std::fill_n(open,kFrontierWords,std::uint64_t{0});
            for(int i=0;i<count;++i)if(!nodes[i].closed)open[i/64]|=std::uint64_t{1}<<(i%64);
        } else if(count>kIndexedFrontier && !node.closed) {
            const int i=count-1;
            open[i/64]|=std::uint64_t{1}<<(i%64);
        }
    }
    void ResetNodes(Node start) noexcept {
        std::fill_n(cells,kBuckets,std::uint16_t{0});
        count=0;
        AddNode(start);
    }
    Point origin{},goal{},aim{},progress{};Profile profile{};   // aim: the grid cell nearest the goal (GridEstimate)
    int count{},active=-1,direction{},length{},cursor{};
    std::uint64_t retryAt{},progressAt{},checkedAt{},lastAt{};
    bool initialized{},failed{},checked{};
    bool partial{};   // the path ends short of the goal (Profile::horizon): its end is a corner, not the arrival
    // Profile::horizon's legs to this goal: the nearest to it a leg has ended, and the legs since one ended nearer. A
    // goal the ground does not reach (a sealed wall) would otherwise send leg after leg along the wall for ever.
    // legWalked: the last leg was walked to its end (only such a leg counts as one more no nearer: a search again from
    // where the actor was held, blocked by a friend or a closed edge, ends where the last one did and is no leg walked).
    float legBest=1e30f;int legStale=0;bool legWalked=false;
    // crew::GroundNavigate's Hull::object this route was searched for (the vehicle boarded; none: nullptr). Another one
    // is another search: a route whose room by the seat is another vehicle's is not walked when the soldier boards this one.
    const void* hull{};
    // Profile::ahead: the search in `nodes` runs from path[length-1] (`origin`) while the path is walked; what it finds
    // is appended to the rest of the path (Path). aheadFailed: it found nothing; none again until this path is replaced.
    bool searchingAhead{},aheadFailed{};
    // The goal and stop of the last Navigate call (Coast walks on only for the same ones).
    Point target{};float stop{};
    // Cached stationary arrival support check so parked vehicles do not fire 15 Havok rays at 60 Hz.
    // Cleared on any terrain mutation (RefreshGround), hull change, movement > 0.25 m, or every 250 ms.
    Point arrivedFrom{};std::uint64_t arrivedAt{};bool arrivedChecked{};
    RouteAreas areas{};
};
using State=BasicState<kNodes>;
using RouteState=BasicState<kRouteNodes>;
template<class State>
inline void Begin(State& s,Point from,Point goal,Profile p,std::uint64_t ms) noexcept {
    s.areas.Clear();
    s.active=-1;s.direction=0;s.length=s.cursor=0;s.partial=false;
    s.origin=from;s.goal=goal;s.profile=p;s.failed=false;s.initialized=true;
    s.progress=from;s.progressAt=ms;s.lastAt=ms;s.checked=false;s.arrivedChecked=false;
    s.searchingAhead=s.aheadFailed=false;
    // The cells are placed as the search places them (origin + index * cell), so a cell's estimate is whole steps.
    s.aim={from.x+std::round((goal.x-from.x)/p.cell)*p.cell,goal.y,from.z+std::round((goal.z-from.z)/p.cell)*p.cell};
    s.ResetNodes({from,0.0f,p.greed*GridEstimate(from,s.aim),0,0,-1,false});
}
// Profile::ahead: a search to `goal` from the end of the path being walked, the path kept (its end now a corner). The
// actor's progress clock is the walk's, untouched; the leg it walks meanwhile is one walked (Partial's legStale).
template<class State>
inline void BeginAhead(State& s,Point goal,Profile p,Point actor) noexcept {
    const Point from=s.path[s.length-1];
    // The search behind us can be forgotten, but not the path still being walked.
    s.areas.Clear();
    for(int i=s.cursor;i<s.length;++i){s.areas.Include(actor,s.path[i],p.radius);actor=s.path[i];}
    s.active=-1;s.direction=0;s.partial=true;
    s.origin=from;s.goal=goal;s.profile=p;s.failed=false;
    s.searchingAhead=true;s.aheadFailed=false;s.legWalked=true;
    s.aim={from.x+std::round((goal.x-from.x)/p.cell)*p.cell,goal.y,from.z+std::round((goal.z-from.z)/p.cell)*p.cell};
    s.ResetNodes({from,0.0f,p.greed*GridEstimate(from,s.aim),0,0,-1,false});
}
// The search ahead found nothing (or no room): the path being walked stays, and at its end the search begins again from
// there as without Profile::ahead.
template<class State>
inline void AheadFailed(State& s) noexcept {s.searchingAhead=false;s.aheadFailed=true;}
template<class State>
inline void Fail(State& s,std::uint64_t ms) noexcept {s.failed=true;s.retryAt=ms+1000;s.length=0;s.searchingAhead=false;}
// The route to node `end`, then `goal`. Searching ahead: appended to the rest of the path being walked (whose last point
// is the search's origin, node 0, so the walk goes on from it without a gap).
template<class State>
inline bool Path(State& s,int end,Point goal) noexcept {
    int ids[kPath],n=0;
    for(int i=end;i>=0;i=s.nodes[i].parent) {if(n==kPath-1)return false;ids[n++]=i;}
    int keep=0;
    if(s.searchingAhead) {
        keep=s.length-s.cursor;
        if(keep<1 || keep+n>kPath)return false;
        for(int i=0;i<keep;++i)s.path[i]=s.path[s.cursor+i];
    }
    s.length=keep;
    for(int i=n-2;i>=0;--i)s.path[s.length++]=s.nodes[ids[i]].at;
    // Appended: the waypoint walked to is the same one (path[0] now), its edge's check still the actor's (Fresh); a
    // check dropped here stood every soldier whose search ahead ended on a frame the shared budget had none left.
    s.path[s.length++]=goal;s.cursor=0;if(!keep)s.checked=false;
    if(!s.searchingAhead) {
        // Narrow watched areas from the full A* explored frontier to the chosen route itself so
        // distant shell craters on discarded search branches do not invalidate a valid route.
        s.areas.Clear();
        Point prev=s.origin;
        for(int i=0;i<s.length;++i){s.areas.Include(prev,s.path[i],s.profile.radius);prev=s.path[i];}
    }
    s.partial=false;s.searchingAhead=s.aheadFailed=false;return true;
}
// Profile::horizon: the route's prefix up to node `end` (never the start) to walk now, the search resumed from its end.
constexpr int kLegsStale=3;   // legs in a row that end no nearer the goal: the goal is not reached this way
template<class State>
inline bool Partial(State& s,int end,Point from,std::uint64_t ms) noexcept {
    if(end<=0 || end>=s.count)return false;
    const float left=Horizontal(s.nodes[end].at,s.goal);
    const bool walked=s.legWalked;s.legWalked=false;
    if(left<s.legBest-s.profile.cell){s.legBest=left;s.legStale=0;}
    else if(s.legStale>=kLegsStale)return false;
    else if(walked)++s.legStale;
    const bool ahead=s.searchingAhead;
    if(!Path(s,s.nodes[end].parent,s.nodes[end].at))return false;
    s.partial=true;
    if(!ahead){s.progress=from;s.progressAt=ms;}   // a leg found ahead: the actor has been walking all along
    return true;
}
// The node the search reached nearest the goal, when it is nearer it than the start by more than a cell; else -1.
template<class State>
inline int NearestGoal(const State& s) noexcept {
    int best=-1;
    float bestD=Horizontal(s.origin,s.goal)-s.profile.cell;
    for(int i=1;i<s.count;++i){const float d=Horizontal(s.nodes[i].at,s.goal);if(d<bestD){bestD=d;best=i;}}
    return best;
}
// The search cannot go on (no open node, no room for one): with a horizon, the prefix to the nearest node it found.
template<class State>
inline bool PartialOrFail(State& s,Point from,std::uint64_t ms) noexcept {
    if(s.profile.horizon>0.0f && Partial(s,NearestGoal(s),from,ms))return true;
    if(s.searchingAhead){AheadFailed(s);return true;}
    Fail(s,ms);return false;
}
// Profile::ahead: whether the path being walked wants a search ahead from its end: a leg's end is near (half the horizon
// left to walk), or a whole route's end is off where the goal is now (it moved since the route was found, by up to 8
// cells or a step's height, which Navigate does not take as another goal) and still nearer it than the actor at `from`
// (a goal moved back behind the actor is searched for from its end as before, once it is there).
// A whole route searched on once its end is off by a cell (or the stop), not by more: review 2026-11-21 took the
// searches every 2 m the player goes for ones that run the shared budget out; measured (ground_navigation_runtime_test
// SquadAhead, 32 soldiers following on open ground), searching on only once the end is off by a quarter of the path still
// to walk (a cell .. 8 cells) stood them 486 frames in all and cost 2.08 M world queries, by a cell 43 frames and 1.25 M:
// a search from the end to a point a cell off is one node's edges, one further off is more of them per metre, and the
// squad's goals all move together, so its bigger searches come at once.
template<class State>
inline bool WantsAhead(const State& s,Point from,Point goal,float stop) noexcept {
    const Profile& p=s.profile;
    if(!p.ahead || !(p.horizon>0.0f) || s.searchingAhead || s.aheadFailed || s.cursor>=s.length)return false;
    const Point end=s.path[s.length-1];
    if(!s.partial)return (Horizontal(end,goal)>(std::max)(stop,p.cell) || std::fabs(end.y-goal.y)>p.step) &&
                         Horizontal(end,goal)<Horizontal(from,goal);
    float left=0.0f;
    for(int i=s.cursor+1;i<s.length;++i){left+=Horizontal(s.path[i-1],s.path[i]);if(left>p.horizon*0.5f)return false;}
    return true;
}
// The rest of the path while the actor walks its last edge to the goal (no leg to follow, none searched ahead): the
// distance to ease the walk over; else -1 (the walk need not ease: there is more path, round whatever the goal is behind).
template<class State>
inline float FinalLeft(const State& s,Point from) noexcept {
    if(!s.initialized || s.failed || s.partial || s.searchingAhead || s.length<1 || s.cursor!=s.length-1)return -1.0f;
    return Horizontal(from,s.path[s.cursor]);
}
// The search's part of Navigate: up to `budget` edges. Searching ahead (Profile::ahead) what it finds is appended to
// the path being walked; a search ahead that finds nothing leaves that path alone (AheadFailed).
template<class State,class Query>
Result Search(State& s,Point from,std::uint64_t ms,Query& edge,const Profile& p,int budget) noexcept {
    constexpr int dx[8]={1,1,0,-1,-1,-1,0,1},dz[8]={0,1,1,1,0,-1,-1,-1};
    while(budget>0) {
        if(s.active<0) {
            // Lowest estimate first; among equal ones the farthest along (most cost behind it): on open ground every
            // cell of the band of equally short grid walks ties, and this follows one of them instead of filling the band.
            // "Equal" allows the float sums' drift over a long route (g adds hundreds of hypot steps): kTie per metre.
            constexpr float kTie=1e-5f;
            float best=1e30f,deepest=-1.0f;
            s.VisitOpen([&](int i) noexcept {
                const Node& n=s.nodes[i];
                const float tie=1e-3f+kTie*n.f;
                if(n.f>best+tie || (n.f>=best-tie && n.g<=deepest))return;
                best=n.f;deepest=n.g;s.active=i;
            });
            if(s.active<0)return PartialOrFail(s,from,ms) ? Result::pending : Result::blocked;
            // The horizon reached: the best node there is as far as this search goes (its prefix is walked first).
            if(p.horizon>0.0f && Horizontal(s.nodes[s.active].at,s.origin)>=p.horizon && Partial(s,s.active,from,ms))
                return Result::pending;
            s.direction=-1;
        }
        const Node current=s.nodes[s.active];
        if(s.direction<0) {
            if(Horizontal(current.at,s.goal)<=p.cell*1.5f && std::fabs(current.at.y-s.goal.y)<=p.step*2) {
                Point projected{};const Edge e=edge(current.at,s.goal,projected);
                if(e==Edge::pending)return Result::pending;
                --budget;
                if(e==Edge::open && std::fabs(projected.y-s.goal.y)<=p.step) {
                    const bool ahead=s.searchingAhead;
                    if(!Path(s,s.active,projected)) {
                        if(ahead){AheadFailed(s);return Result::pending;}
                        Fail(s,ms);return Result::blocked;
                    }
                    // Planning is not failed movement. A long bounded search may itself take over
                    // the stuck interval; start that clock only once there is a route to follow
                    // (searched ahead: the actor has been walking meanwhile, its clock is the walk's).
                    if(!ahead){s.progress=from;s.progressAt=ms;}
                    // First path edge is checked from the actor's CURRENT position on
                    // the next call, since it may have moved while search was pending.
                    return Result::pending;
                }
            }
            s.direction=0;
            if(!budget)break;
        }
        const int d=s.direction;
        const int x=current.x+dx[d],z=current.z+dz[d];
        Point to{s.origin.x+static_cast<float>(x)*p.cell,current.at.y,s.origin.z+static_cast<float>(z)*p.cell},at{};
        // Local search is bounded spatially as well as in node count. Long orders
        // remain explicitly blocked if no complete route fits; never invent a path.
        const Edge e=(std::abs(x)>256 || std::abs(z)>256) ? Edge::blocked : edge(current.at,to,at);
        if(e==Edge::pending)return Result::pending;
        --budget;++s.direction;
        if(e==Edge::open) {
            const int found=s.FindCell(x,z,at.y);
            const float g=current.g+Horizontal(current.at,at)+std::fabs(current.at.y-at.y);
            if(found<0) {
                if(s.count==State::kCapacity)return PartialOrFail(s,from,ms) ? Result::pending : Result::blocked;
                s.AddNode({at,g,g+p.greed*GridEstimate(at,s.aim),x,z,s.active,false});
            } else if(g<s.nodes[found].g) {
                auto& n=s.nodes[found];n.g=g;n.f=g+p.greed*GridEstimate(at,s.aim);n.parent=s.active;s.SetClosed(found,false);
            }
        }
        if(s.direction==8){s.SetClosed(s.active,true);s.active=-1;}
    }
    return Result::pending;
}
// The edge to the path's waypoint found open from where the actor stood at most this long ago is walked on without a
// query when the shared budget has none for it this frame (Navigate's check of it deferred; Coast).
constexpr std::uint64_t kCheckedFresh=500;
// Only for Profile::ahead (the soldiers' routes): the support, vehicle and transport routes wait for every check as
// before.
template<class State>
inline bool Fresh(const State& s,std::uint64_t ms) noexcept {
    return s.profile.ahead && s.checked && s.cursor<s.length && ms>=s.checkedAt && ms-s.checkedAt<kCheckedFresh;
}
// Its turn under the shared budget is behind another caller's (crew::GroundCoast after GroundNavigateDeferred): the
// path already found is walked on, without a query, towards a waypoint whose edge is Fresh and not yet reached; else
// pending (it stands). Nothing is searched, and it walks on only for what the last Navigate call was for: the same
// `hull` (crew::Hull::object, none nullptr: another one is another route, crew::GroundNavigate), the same stop, a goal
// within a cell of that call's (not a new order, a reversed one; height by a step: `goal` here is the caller's, not
// projected to its floor, so a goal in the air waits too) and as Navigate would take it, the same goal as the route's
// (Navigate's 8 cells / a step); and not already where it would stop (an attack-move's stand: MoveTo(h, pos, pos, 1e9f)).
template<class State>
inline Result Coast(State& s,Point from,Point goal,float stop,const void* hull,std::uint64_t ms,Point& next) noexcept {
    next=from;
    if(!s.initialized || s.failed || !Finite(from) || !Finite(goal) || !Fresh(s,ms) || ms<s.lastAt)return Result::pending;
    const Profile& p=s.profile;
    if(hull!=s.hull || !(stop==s.stop) || Horizontal(goal,s.target)>p.cell || std::fabs(goal.y-s.target.y)>p.step ||
       Horizontal(goal,s.goal)>p.cell*8.0f || std::fabs(goal.y-s.goal.y)>p.step || Horizontal(from,goal)<=stop)
        return Result::pending;
    if(Horizontal(from,s.path[s.cursor])<=p.waypointRadius)return Result::pending;
    s.lastAt=ms;next=s.path[s.cursor];return Result::moving;
}
// edge(from,to,projected) must check the entire segment and project its endpoint
// to connected ground. pending consumes no search state: work resumes next call.
// The caller supplies a per-call edge budget AND a shared world-query budget.
template<class State,class Query>
Result Navigate(State& s,Point from,Point goal,float stop,std::uint64_t ms,Point& next,Query edge,
                Profile p={},int budget=4) noexcept {
    next=from;
    if(!Finite(from)||!Finite(goal)||!std::isfinite(stop)||!(p.cell>0.0f && p.cell<=8.0f)||
       !(p.step>0.0f && p.step<=1.0f)||!(p.radius>0.0f && p.radius<=10.0f)||
       !(p.height>p.step && p.height<=20.0f)||!(p.maxWaterDepth>=0.0f && p.maxWaterDepth<=2.0f)||
       !(p.waypointRadius>0.0f && p.waypointRadius<=p.cell)||!(p.sampleStep>=0.25f && p.sampleStep<=2.0f)||
       !(p.greed>=1.0f && p.greed<=4.0f))return Result::blocked;
    s.target=goal;s.stop=stop;
    if(Horizontal(from,goal)<=stop && std::fabs(from.y-goal.y)<=p.step) {
        if(s.arrivedChecked && ms>=s.arrivedAt && ms-s.arrivedAt<250 &&
           Horizontal(from,s.arrivedFrom)<=0.25f && std::fabs(from.y-s.arrivedFrom.y)<=0.15f &&
           p.radius==s.profile.radius && p.height==s.profile.height && p.step==s.profile.step &&
           p.maxWaterDepth==s.profile.maxWaterDepth && p.sampleStep==s.profile.sampleStep) {
            s.lastAt=ms;
            return Result::arrived;
        }
        Point supported{};const Edge e=edge(from,from,supported);
        if(e==Edge::open) {
            s.areas.Include(from,from,p.radius);
            s.arrivedChecked=true;s.arrivedAt=ms;s.arrivedFrom=from;
            s.profile=p;s.lastAt=ms;
            return Result::arrived;
        }
        s.arrivedChecked=false;
        return e==Edge::pending ? Result::pending : Result::blocked;
    }
    s.arrivedChecked=false;
    const bool moved=!s.initialized||Horizontal(goal,s.goal)>p.cell*8.0f||std::fabs(goal.y-s.goal.y)>p.step;
    const bool other=!s.initialized||
        p.radius!=s.profile.radius||p.height!=s.profile.height||p.step!=s.profile.step||p.cell!=s.profile.cell||
        p.maxWaterDepth!=s.profile.maxWaterDepth||p.waypointRadius!=s.profile.waypointRadius||
        p.sampleStep!=s.profile.sampleStep||p.greed!=s.profile.greed||
        p.horizon!=s.profile.horizon||p.ahead!=s.profile.ahead||
        ms<s.lastAt||ms-s.lastAt>2000;
    if(moved){s.legBest=1e30f;s.legStale=0;s.legWalked=false;}
    // Another goal: searched from here, the actor standing until the search is done; with Profile::ahead, while the
    // path it walks still ends nearer the new goal than it stands, it walks on and the route on is searched from there.
    if(other || (moved && !(p.ahead && p.horizon>0.0f && !s.failed && s.cursor<s.length &&
                            Horizontal(s.path[s.length-1],goal)<Horizontal(from,goal))))Begin(s,from,goal,p,ms);
    else if(moved)BeginAhead(s,goal,p,from);
    s.lastAt=ms;
    if(s.failed) {if(ms<s.retryAt)return Result::blocked;Begin(s,from,goal,p,ms);}
    if(Horizontal(from,s.progress)>0.3f) {s.progress=from;s.progressAt=ms;}
    else if(s.length && ms-s.progressAt>=1500)Begin(s,from,goal,p,ms);
    if(s.length) {
        while(s.cursor<s.length && Horizontal(from,s.path[s.cursor])<=(s.cursor+1==s.length && !s.partial ? stop : p.waypointRadius) &&
              std::fabs(from.y-s.path[s.cursor].y)<=p.step){++s.cursor;s.checked=false;}
        if(s.cursor==s.length) {
            // The end of the path reached while its search ahead goes on: that search's origin is here, it goes on
            // with the actor standing (its leg walked, the stuck clock started afresh as any search's).
            if(s.searchingAhead){s.searchingAhead=false;s.length=s.cursor=0;s.legWalked=true;s.progress=from;s.progressAt=ms;}
            else {s.legWalked=s.partial;Begin(s,from,goal,p,ms);}
        }
        else {
            // Validate the next edge repeatedly: destroyed/new obstacles invalidate
            // cached routes. No straight-line fallback on a blocked or deferred query.
            Point projected{};
            if(!s.checked || ms-s.checkedAt>=100 || Horizontal(from,s.path[s.cursor])>p.cell*2) {
                const Edge e=edge(from,s.path[s.cursor],projected);
                if(e==Edge::pending) {
                    // No query this frame (the shared budget): with Profile::ahead the edge found open from here
                    // kCheckedFresh ago at most is walked on (Fresh); one never checked from here, or any other route's, waits.
                    if(!Fresh(s,ms))return Result::pending;
                    next=s.path[s.cursor];return Result::moving;
                }
                if(e==Edge::blocked || std::fabs(projected.y-s.path[s.cursor].y)>p.step)Begin(s,from,goal,p,ms);
                else {s.checked=true;s.checkedAt=ms;}
            }
            if(s.length) {
                if(WantsAhead(s,from,goal,stop))BeginAhead(s,goal,p,from);
                if(s.searchingAhead)Search(s,from,ms,edge,p,budget);
                next=s.path[s.cursor];return Result::moving;
            }
        }
    }
    return Search(s,from,ms,edge,p,budget);
}
// Ground/clear are real scene queries in production, deterministic geometry in
// tests. Sample each half metre at both footprint sides and the centre; sweep
// ankles/waist/head plus vertical headroom, so corners cannot be cut diagonally.
// `hull(a, b)`: whether the segment misses a body `clear` (the map's) does not see -- the vehicles (crew::Hull). Swept on the centre line only (the floor-up headroom and the three heights): the actor's
// centre is never inside such a body, so each of these segments starts outside it, while a side sample of an actor
// pressed against it may start inside, where a ray finds no surface to tell, and every edge from there would read as
// open or as shut. A route that passes a corner of it nearer than p.radius slides along it in the game's own collision.
template<class Ground,class Clear,class Hull>
bool WalkEdge(Point a,Point b,Point& out,Profile p,Ground ground,Clear clear,Hull hull) noexcept {
    const float distance=Horizontal(a,b);
    if(!Finite(a)||!Finite(b)||distance>p.cell*3.0f)return false;
    const float spacing=p.sampleStep>=0.25f && p.sampleStep<=2.0f ? p.sampleStep : 0.5f;
    const int steps=(std::max)(1,static_cast<int>(std::ceil(distance/spacing)));
    const float rx=distance>0.001f ? -(b.z-a.z)/distance*p.radius : p.radius;
    const float rz=distance>0.001f ? (b.x-a.x)/distance*p.radius : 0.0f;
    // Fast exact path for all bounded edges (distance <= cell*3 <= 24m => steps <= 48):
    // 1. Skip the duplicate side==0 ground() query (foot == at, already probed on the center line).
    // 2. Coalesce collinear consecutive horizontal clear()/hull() sub-segments along flat/constant-slope
    //    runs into a single raycast, reducing 72-108 horizontal Havok rays per vehicle edge to ~9.
    if(steps<=64) {
        Point pts[65];
        pts[0]=a;
        Point previous=a;
        for(int i=1;i<=steps;++i) {
            const float t=static_cast<float>(i)/static_cast<float>(steps);
            Point at{a.x+(b.x-a.x)*t,previous.y,a.z+(b.z-a.z)*t};
            if(!ground(at,p.step,at.y)||std::fabs(at.y-previous.y)>p.step)return false;
            for(int side=-1;side<=1;++side) {
                const float offset=static_cast<float>(side);
                Point foot{at.x+rx*offset,at.y,at.z+rz*offset};
                float floor=at.y;
                if(side!=0 && (!ground(foot,p.step,floor)||std::fabs(floor-at.y)>p.step))return false;
                Point low{foot.x,floor+0.08f,foot.z},high{foot.x,floor+p.height,foot.z};
                if(!clear(low,high) || (side==0 && !hull(low,high)))return false;
            }
            pts[i]=at;
            previous=at;
        }
        const float levels[3]={p.step+0.08f,p.height*0.65f,p.height};
        for(int side=-1;side<=1;++side) {
            const float ox=rx*static_cast<float>(side),oz=rz*static_cast<float>(side);
            for(int k0=0;k0<steps;) {
                const float dy=pts[k0+1].y-pts[k0].y;
                int k1=k0+1;
                while(k1<steps && std::fabs((pts[k1+1].y-pts[k1].y)-dy)<=1e-4f)++k1;
                for(int level=0;level<3;++level) {
                    const float h=levels[level];
                    const Point start{pts[k0].x+ox,pts[k0].y+h,pts[k0].z+oz};
                    const Point end{pts[k1].x+ox,pts[k1].y+h,pts[k1].z+oz};
                    if(!clear(start,end) || (side==0 && !hull(start,end)))return false;
                }
                k0=k1;
            }
        }
        out=previous;return true;
    }
    Point previous=a;
    for(int i=1;i<=steps;++i) {
        const float t=static_cast<float>(i)/static_cast<float>(steps);
        Point at{a.x+(b.x-a.x)*t,previous.y,a.z+(b.z-a.z)*t};
        if(!ground(at,p.step,at.y)||std::fabs(at.y-previous.y)>p.step)return false;
        for(int side=-1;side<=1;++side) {
            const float offset=static_cast<float>(side);
            Point foot{at.x+rx*offset,at.y,at.z+rz*offset};
            float floor=at.y;
            if(side!=0 && (!ground(foot,p.step,floor)||std::fabs(floor-at.y)>p.step))return false;
            Point low{foot.x,floor+0.08f,foot.z},high{foot.x,floor+p.height,foot.z};
            if(!clear(low,high) || (side==0 && !hull(low,high)))return false;
            for(int level=0;level<3;++level) {
                const float h=level==0 ? p.step+0.08f : level==1 ? p.height*0.65f : p.height;
                Point start{previous.x+rx*offset,previous.y+h,previous.z+rz*offset};
                Point end{foot.x,at.y+h,foot.z};
                if(!clear(start,end) || (side==0 && !hull(start,end)))return false;
            }
        }
        previous=at;
    }
    out=previous;return true;
}
template<class Ground,class Clear>
bool WalkEdge(Point a,Point b,Point& out,Profile p,Ground ground,Clear clear) noexcept {
    return WalkEdge(a,b,out,p,ground,clear,[](Point,Point) noexcept {return true;});
}
// The rays crew::Hull::clear casts at most for one segment (the nearest hit each, past the bodies of other objects).
constexpr int kHullHits=4;
// The pieces of a-b horizontally outside the circle of `r` round `c` (none, one or two), each given to `piece(from, to)`
// (y interpolated along a-b); true when every piece is. r <= 0: the whole segment.
template<class Piece>
bool OutsideCircle(Point a,Point b,Point c,float r,Piece piece) noexcept {
    if(!(r>0.0f))return piece(a,b);
    const float dx=b.x-a.x,dz=b.z-a.z,fx=a.x-c.x,fz=a.z-c.z;
    const float qa=dx*dx+dz*dz,qb=2.0f*(fx*dx+fz*dz),qc=fx*fx+fz*fz-r*r;
    const float disc=qb*qb-4.0f*qa*qc;
    if(!(qa>1e-8f) || !(disc>0.0f))return qc<0.0f || piece(a,b);   // vertical, or a line that misses the circle
    const float root=std::sqrt(disc),t0=(-qb-root)/(2.0f*qa),t1=(-qb+root)/(2.0f*qa);
    auto at=[&](float t){return Point{a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t};};
    if(t0>0.0f && !piece(a,at((std::min)(t0,1.0f))))return false;
    if(t1<1.0f && !piece(at((std::max)(t1,0.0f)),b))return false;
    return true;
}
} // namespace npc::navigation
namespace crew {
inline npc::navigation::Profile GroundVehicleProfile() noexcept {
    npc::navigation::Profile profile;
    profile.radius=3.5f;profile.height=3.0f;profile.cell=4.0f;profile.waypointRadius=1.5f;
    profile.sampleStep=1.0f;profile.greed=1.75f;profile.horizon=120.0f;
    return profile;
}
// Whether GroundNavigate(state, ...) this frame would return pending at once, its waypoint its `from`, without a
// query: it waits its turn behind the caller the shared budget denied last frame. Asked before the call, it begins the
// frame's turn as the call would (the same order after it); a caller that gets true may skip the call and its own
// work for it (npcai.cpp MoveTo: the two floor rays of its ends) and take the pending.
bool GroundNavigateDeferred(const npc::navigation::State& state) noexcept;
// The bodies the route must go round that the map ray (layer 22: terrain and buildings, no units or vehicles;
// docs/re/raycast-re.md §3) does not see: the vehicles' (npcai.cpp HullClear, every soldier's route through MoveTo). Blind
// to them, a route ran straight into a parked or driven vehicle in its way and the soldier stood pressed against its hull
// (2026-11-21: 「npc 寻路好像不会绕开载具」), the vehicle it walked to board included (its seat's riding point often on
// the far side: testhub #31, docs/feedback/feedback-2026-11-08-board-path.md). `clear(object, a, b)`: whether the segment a-b
// misses every vehicle's bodies (at most npc::navigation::kHullHits rays). No clear: the map ray alone.
// `object`: the vehicle boarded (none: nullptr), the route's identity (BasicState::hull): one searched with another
// is searched again. `inside`, `room`: a circle (horizontal metres round `inside`) where the route need not miss the
// bodies: a boarding soldier's seat takes it as it steps in there (npc_logic.h BoardRoom), and the riding point is often
// against the hull or in it.
struct Hull {
    bool (*clear)(const void* object,const float* a,const float* b) noexcept=nullptr;
    const void* object=nullptr;
    float inside[3]{};float room=0.0f;
};
npc::navigation::Result GroundNavigate(npc::navigation::State&,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,npc::navigation::Profile profile={},Hull hull={}) noexcept;
npc::navigation::Result GroundNavigate(npc::navigation::RouteState&,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,npc::navigation::Profile profile={},int budget=4) noexcept;
// A caller GroundNavigateDeferred keeps waiting this frame: npc::navigation::Coast with the arguments it would have
// called GroundNavigate with (`to` its own, not projected to its floor; `hull` normalised as GroundNavigate does).
npc::navigation::Result GroundCoast(npc::navigation::State&,const float* from,const float* to,float stop,
    std::uint64_t ms,float* waypoint,Hull hull={}) noexcept;
}
