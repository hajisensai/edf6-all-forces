// The soldiers' walk along the stock navmesh (docs/re/npc-navmesh-re.md §5): the decisions the native glue
// (src/npc_navmesh.cpp) takes each frame, pure so they are tested offline (tests/npc_navmesh_logic_test.cpp).
// The corners are the agent's own (ai::Character +0x290 / +0x2A0, 16 bytes each: world x y z w); corner[0] is where the
// path starts, the last where it ends (at the goal, or at the navmesh's edge when the goal is off it).
#pragma once
#include <cmath>
#include <cstdint>

namespace npc::navmesh {
struct Corner { float x,y,z,w; };
static_assert(sizeof(Corner)==16,"the agent's corner layout");

constexpr int kMaxCorners=64;                 // corners read a frame (a longer path is followed as far as these go)
constexpr float kRetargetLeast=0.5f;          // m the goal moves (horizontally) before the agent is given it again...
constexpr float kRetargetShare=0.1f;          // ...or this share of the way to it, whichever is more (a far goal jitters)
constexpr float kRetargetRise=1.0f;           // m up or down: another floor's goal is given at once
constexpr float kReachFlat=1.5f;              // the path ends at the goal: within this horizontally...
constexpr float kReachRise=2.0f;              // ...and this vertically (a storey is ~3 m: the path's end on another floor is not the goal)
constexpr std::uint64_t kPendingMs=500;       // ms the agent may go without a path answering a goal given (Judge)
constexpr float kCornerPass=0.45f;            // m short of a corner the walk heads for the next one
constexpr float kRiseWeight=2.0f;             // vertical distance's weight picking the path's segment (floors stay apart)
constexpr float kSteerLeast=0.05f;            // m/s of the agent's steering (+0x150) taken as a heading
constexpr float kSteerAgree=0.0f;             // the steering against the next corner (cosine under this): the corner's way
constexpr std::uint64_t kClaimFrames=2;       // frames an agent stays the plugin's after the last walk on it
constexpr float kHandoff=1.5f;                // m short of a partial path's end the grid router walks the rest
constexpr float kStallGain=1.0f;              // m the walker must get from where it was...
constexpr std::uint64_t kStallMs=6000;        // ...within this, or the navmesh route is taken as not walkable...
constexpr std::uint64_t kGridMs=10000;        // ...and the grid router walks this goal this long
constexpr std::uint64_t kHullEveryMs=100;     // the path ahead checked against the vehicles' bodies this often...
constexpr float kHullAhead=12.0f;             // ...this many m of it (a vehicle further on is met when nearer)...
constexpr int kHullLegs=4;                    // ...over at most this many legs...
constexpr float kHullUp=0.9f;                 // ...this far above the corners (on the floor): a walker's waist
constexpr std::uint64_t kDetourHold=1000;     // ms the path ahead stays clear before the navmesh walks it again

inline bool Finite3(const float* p) noexcept { return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]); }
inline bool Finite(const Corner& c) noexcept { return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z); }
inline float Flat(float ax,float az,float bx,float bz) noexcept { return std::sqrt((ax-bx)*(ax-bx)+(az-bz)*(az-bz)); }
inline float Flat(const float* a,const Corner& b) noexcept { return Flat(a[0],a[2],b.x,b.z); }
inline float Span(const Corner& a,const Corner& b) noexcept {
    return std::sqrt((a.x-b.x)*(a.x-b.x)+(a.y-b.y)*(a.y-b.y)+(a.z-b.z)*(a.z-b.z));
}

// The corners as read: up to the first unusable one (not finite), at most kMaxCorners. A count the vector cannot have
// (negative, over its capacity) is none.
inline int Usable(const Corner* c,std::int64_t count,std::int64_t capacity) noexcept {
    if(!c || count<=0 || capacity<count)return 0;
    const int n=count<kMaxCorners ? static_cast<int>(count) : kMaxCorners;
    for(int i=0;i<n;++i)if(!Finite(c[i]))return i;
    return n;
}

// Whether `goal` is far enough from the one the agent has (`sent`) to be given again: a goal that moves a little every
// frame (a player followed) would make the agent search again every frame (E65A0 sets the repath flag on any change).
// `sent` is the goal as the caller asked for it (Track::asked), not as given (on its floor): a goal in the air (a flying
// Wing Diver followed) is as far above its floor every frame, and would be given again every frame.
inline bool GoalMoved(bool hasSent,const float* sent,const float* goal,const float* pos) noexcept {
    if(!hasSent)return true;
    const float moved=Flat(sent[0],sent[2],goal[0],goal[2]);
    const float away=Flat(pos[0],pos[2],goal[0],goal[2]);
    const float least=away*kRetargetShare>kRetargetLeast ? away*kRetargetShare : kRetargetLeast;
    return moved>least || std::fabs(sent[1]-goal[1])>kRetargetRise;
}

inline bool Near(const Corner& c,const float* goal) noexcept {
    return Flat(goal,c)<=kReachFlat && std::fabs(c.y-goal[1])<=kReachRise;
}

// What the agent's path is for the goal it was last given (`sent`; `prior` the one given before it, if `hasPrior`),
// the agent having gone `waited` ms without a path answering a goal (Track::waitSince):
//  - reach: it ends at the goal, or at the one given before it (a goal that moves on is searched for a step behind it:
//    the way to where it just was is the way to it);
//  - pending: a path to a goal given not found yet (the corners, if any, are an older goal's: still the way, it was near);
//  - partial: it ends short of the goal, at the navmesh's edge (the goal is off the navmesh: a roof, a vehicle's deck);
//  - none: no path at all, past kPendingMs (no navmesh there, the agent not stepped).
// `waited` is not the time since the goal was given: a goal that moves on (a player followed, given again every few
// metres) would never be kPendingMs old, and one off the navmesh would stay pending as long as it moved.
enum class Path : std::uint8_t { pending, reach, partial, none };
inline Path Classify(const Corner* c,int n,const float* sent,const float* prior,bool hasPrior,
                     std::uint64_t waited) noexcept {
    if(n<2)return waited<kPendingMs ? Path::pending : Path::none;
    if(Near(c[n-1],sent) || (hasPrior && Near(c[n-1],prior)))return Path::reach;
    return waited<kPendingMs ? Path::pending : Path::partial;
}

// The distance from `p` to the segment a-b, its vertical part weighted (kRiseWeight), squared.
inline float SegmentDistance2(const float* p,const Corner& a,const Corner& b) noexcept {
    const float dx=b.x-a.x,dy=(b.y-a.y)*kRiseWeight,dz=b.z-a.z;
    const float px=p[0]-a.x,py=(p[1]-a.y)*kRiseWeight,pz=p[2]-a.z;
    const float len2=dx*dx+dy*dy+dz*dz;
    float t=len2>1e-6f ? (px*dx+py*dy+pz*dz)/len2 : 0.0f;
    t=t<0.0f ? 0.0f : (t>1.0f ? 1.0f : t);
    const float ex=px-dx*t,ey=py-dy*t,ez=pz-dz*t;
    return ex*ex+ey*ey+ez*ez;
}

// The corner to head for: the far end of the segment nearest the walker (in 3D, so the stair's upper flight is not
// taken for the lower one it stands over), on past any it is within kCornerPass of. n>=2; returns 1..n-1.
inline int NextCorner(const Corner* c,int n,const float* pos) noexcept {
    int best=0;
    float bestD=SegmentDistance2(pos,c[0],c[1]);
    for(int i=1;i+1<n;++i) {
        const float d=SegmentDistance2(pos,c[i],c[i+1]);
        if(d<bestD){bestD=d;best=i;}
    }
    int k=best+1;
    while(k<n-1 && Flat(pos,c[k])<kCornerPass && std::fabs(pos[1]-c[k].y)<kReachRise)++k;
    return k;
}

// m along the path from the walker to its end: to corner k, then the corners on.
inline float PathLeft(const Corner* c,int n,const float* pos,int k) noexcept {
    if(k<0 || k>=n)return 0.0f;
    const Corner here{pos[0],pos[1],pos[2],0.0f};
    float left=Span(here,c[k]);
    for(int i=k;i+1<n;++i)left+=Span(c[i],c[i+1]);
    return left;
}

// The heading (horizontal unit vector) the walker takes: the agent's steering (`steer`, +0x150, the navigator's way with
// its local avoidance) unless it is still or against the way to the next corner, then that corner's way. False: none
// (the walker is on its corner, no steering).
inline bool Heading(const float* steer,const Corner* c,int n,int k,const float* pos,float* dir) noexcept {
    float cx=0.0f,cz=0.0f;
    bool corner=false;
    if(c && k>0 && k<n) {
        cx=c[k].x-pos[0];cz=c[k].z-pos[2];
        const float len=std::sqrt(cx*cx+cz*cz);
        if(len>1e-3f && std::isfinite(len)){cx/=len;cz/=len;corner=true;}
    }
    if(steer && std::isfinite(steer[0]) && std::isfinite(steer[2])) {
        const float len=std::sqrt(steer[0]*steer[0]+steer[2]*steer[2]);
        if(len>=kSteerLeast) {
            const float sx=steer[0]/len,sz=steer[2]/len;
            if(!corner || sx*cx+sz*cz>=kSteerAgree){dir[0]=sx;dir[1]=0.0f;dir[2]=sz;return true;}
        }
    }
    if(!corner)return false;
    dir[0]=cx;dir[1]=0.0f;dir[2]=cz;
    return true;
}

// Whether the agent is the plugin's this frame: walked on within kClaimFrames (`claimed` the frame + 1; 0 never).
inline bool ClaimFresh(std::uint64_t claimed,std::uint64_t now) noexcept {
    if(!claimed)return false;
    const std::uint64_t at=claimed-1;
    return now>=at && now-at<=kClaimFrames;
}

// The walk's progress: where the walker was when this stretch began, and since when. By its own movement, not by the
// path left: a player followed walks away as fast as the follower, the path left stays the same and the walk is fine.
struct Progress { float at[3]; std::uint64_t since; };
inline void Restart(Progress& p) noexcept { p.at[0]=p.at[1]=p.at[2]=0.0f;p.since=0; }
// True once the walker has not got kStallGain away from where it was for kStallMs while walking the navmesh: something
// the navmesh does not know of (a crowd, a wreck) holds it, and the wall slide (0x58F7E0) has not got it past.
inline bool Stalled(Progress& p,const float* pos,std::uint64_t ms) noexcept {
    const float moved=Flat(p.at[0],p.at[2],pos[0],pos[2]);
    if(!p.since || ms<p.since || moved>=kStallGain || std::fabs(pos[1]-p.at[1])>=kStallGain) {
        p.at[0]=pos[0];p.at[1]=pos[1];p.at[2]=pos[2];p.since=ms ? ms : 1;
        return false;
    }
    return ms-p.since>=kStallMs;
}

// The vehicles' bodies are not in the navmesh (docs/re/npc-navmesh-re.md §5): the path ahead checked against them, leg by
// leg from the walker (`pos`, heading for corner k), kHullAhead m of it over kHullLegs legs at most, kHullUp above the
// legs' ends; `clear(a,b)` whether the segment a-b misses every vehicle's bodies (npcai.cpp HullClear). The first leg a
// body blocks: the corner it ends at (k..n-1); -1 the path ahead is clear.
template<class Clear>
inline int BlockedCorner(const Corner* c,int n,const float* pos,int k,Clear&& clear) noexcept {
    if(!c || k<1 || k>=n)return -1;
    float from[3]={pos[0],pos[1],pos[2]};
    float budget=kHullAhead;
    for(int i=k,legs=0;i<n && legs<kHullLegs && budget>0.0f;++i,++legs) {
        const float to[3]={c[i].x,c[i].y,c[i].z};
        const float d[3]={to[0]-from[0],to[1]-from[1],to[2]-from[2]};
        const float len=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        const float t=len>budget ? budget/len : 1.0f;   // the part of a long leg within kHullAhead
        const float a[3]={from[0],from[1]+kHullUp,from[2]};
        const float b[3]={from[0]+d[0]*t,from[1]+d[1]*t+kHullUp,from[2]+d[2]*t};
        if(!clear(a,b))return i;
        budget-=len;
        from[0]=to[0];from[1]=to[1];from[2]=to[2];
    }
    return -1;
}

// Local avoidance can point sideways even on a straight baked leg. Check one
// short stride corridor on the actual heading, including any later wall slide.
constexpr float kSteerAhead=4.0f;
template<class Affected>
inline bool ChangedHeading(const float* pos,const float* dir,Affected&& affected) noexcept {
    return affected(pos[0],pos[2],pos[0]+dir[0]*kSteerAhead,pos[2]+dir[2]*kSteerAhead);
}
template<class Affected>
inline void ApplySlide(const float* pos,const float* turned,bool wantsJump,float* dir,bool* jump,Affected&& affected) noexcept {
    *jump=false;
    const float len=std::sqrt(turned[0]*turned[0]+turned[2]*turned[2]);
    if(len>1e-3f && std::isfinite(len)) {
        const float candidate[3]={turned[0]/len,0.0f,turned[2]/len};
        if(ChangedHeading(pos,candidate,affected))return; // keep the grid edge or the already checked heading
        dir[0]=candidate[0];dir[1]=0.0f;dir[2]=candidate[2];
    } else if(!wantsJump || ChangedHeading(pos,dir,affected))return;
    *jump=wantsJump;
}

// Walk the actual bend ahead, not a chord to the destination. While the agent
// is still computing corners, check the projected steering (or the goal if still).
// The live grid owns the walk until there is a clean, answered path out of the area.
template<class Affected>
inline bool ChangedAhead(const Corner* c,int n,int k,const float* pos,const float* steer,const float* goal,
                         Path path,bool wasChanged,Affected&& affected) noexcept {
    if(wasChanged && (path==Path::pending || path==Path::none))return true;
    float dir[3]{};
    const bool moving=Heading(steer,c,n,k,pos,dir);
    if(c && k>0 && k<n) {
        if(moving && ChangedHeading(pos,dir,affected))return true;
        return BlockedCorner(c,n,pos,k,[&](const float* a,const float* b) noexcept {
            return !affected(a[0],a[2],b[0],b[2]);
        })>=0;
    }
    if(moving)
        return affected(pos[0],pos[2],pos[0]+dir[0]*kHullAhead,pos[2]+dir[2]*kHullAhead);
    const float d=Flat(pos[0],pos[2],goal[0],goal[2]);
    const float t=d>kHullAhead ? kHullAhead/d : 1.0f;
    return affected(pos[0],pos[2],pos[0]+t*(goal[0]-pos[0]),pos[2]+t*(goal[2]-pos[2]));
}

// Which router walks this frame.
enum class Router : std::uint8_t { navmesh, grid };
// `path`: Classify's; `left`: m of the path left (PathLeft); `gridUntil` the ms the grid router has this goal until
// (a stall's spell, a vehicle on the path ahead: GridUntil); `ms` now.
inline Router Choose(Path path,float left,std::uint64_t gridUntil,std::uint64_t ms) noexcept {
    if(ms<gridUntil)return Router::grid;
    switch(path) {
    case Path::reach: case Path::pending: return Router::navmesh;
    case Path::partial: return left>kHandoff ? Router::navmesh : Router::grid;
    case Path::none: break;
    }
    return Router::grid;
}

// #128: after a breakdown on a partial path, the end of the grid interval
// alone does not mean the same corner through the same wall can now be used.
// A different leg, a complete path, another floor or actual progress releases it.
struct BlockedLeg { bool active; float at[3]; Corner corner; };
inline bool StillBlocked(BlockedLeg& leg,Path path,const float* pos,const Corner* next) noexcept {
    if(!leg.active)return false;
    if(path==Path::reach || std::fabs(pos[1]-leg.at[1])>=kReachRise ||
       Flat(leg.at[0],leg.at[2],pos[0],pos[2])>=2.0f*kHandoff ||
       (next && (Flat(next->x,next->z,leg.corner.x,leg.corner.z)>kHandoff ||
                 std::fabs(next->y-leg.corner.y)>=kReachRise)))leg.active=false;
    return leg.active;
}

// Searches for a goal no path answered (SearchAgain): kSearchFirstMs after the first came back without one, twice that after each
// that fails in a row, kSearchMostMs at most; each soldier up to kSearchSpreadMs later (SearchPhase: a squad ordered at once does
// not search at once for ever). The graph changed: straight away, kSearchOpenedMs after its last at the least.
constexpr std::uint64_t kSearchFirstMs=2000,kSearchMostMs=16000,kSearchSpreadMs=1000,kSearchOpenedMs=500;
inline constexpr std::uint64_t SearchWait(int misses) noexcept { return misses>=3 ? kSearchMostMs : kSearchFirstMs<<(misses<0 ? 0 : misses); }
inline constexpr std::uint64_t SearchPhase(std::uint64_t who) noexcept { return (((who>>4)*0x9E3779B97F4A7C15ull)>>32)%kSearchSpreadMs; }

// One soldier's navmesh walk (kept in its entry, value-initialised).
struct Track {
    float asked[3];           // the goal the caller asked for when the agent was last given one (GoalMoved)
    float sent[3];            // ...as given to the agent: on its floor
    bool hasSent;
    std::uint64_t sentMs;     // when
    const void* agent;        // the agent `sent` went to (another agent: given again)
    float prior[3];           // the goal given before `sent` (Classify: the path a step behind a goal that moves)
    bool hasPrior;
    std::uint64_t waitSince;  // ms since which no path has answered a goal given (Classify's `waited`)
    bool answered;            // a path answered the goal given (reach): the next goal's wait starts afresh
    Progress progress;
    BlockedLeg blockedLeg;
    std::uint64_t gridUntil;  // ms: the grid router walks until then: a stall's spell (GridUntil)
    std::uint64_t hullAt;     // ms of the last vehicle check of the path ahead
    std::uint64_t blockedAt;  // ms a vehicle's body last blocked the path ahead (0 never): GridUntil
    std::uint64_t searchedAt; // ms the agent was last made to search again for the same goal (SearchAgain)
    int searches;             // ...how often
    int misses;               // ...in a row with no path that answers (SearchWait)
    std::uint64_t searchDue;  // ms the next is due (0: not set, the last one still under way or not judged)
    std::uint64_t searchGraph;   // the graph the last search was on (navchanges::Graph)
    bool searchNew;           // a goal just given: its own search is on the graph there is now
    std::uint64_t logAt;      // ms of its last debug line
    bool changedGround;       // a damaged corridor is being walked on the live grid
    bool usedLast;            // the navmesh walked it last time: a switch to the grid starts its route afresh
    Path path;
};
// A goal given to the agent. The wait for a path answering it starts now if the last goal's was answered (or there was
// none, or another agent had it); a goal given again before any path answered the last keeps the wait it had: a goal
// that moves off the navmesh (a player followed onto a roof) is partial kPendingMs after it was first given, not pending
// for as long as it moves. A stall's grid spell and a vehicle's detour run by their own clocks: a goal that moves is
// given again every few metres, and would end them at once.
inline void Retarget(Track& t,const void* agent,const float* asked,const float* goal,std::uint64_t ms) noexcept {
    const bool same=t.hasSent && t.agent==agent;
    if(!same || t.answered)t.waitSince=ms;
    t.hasPrior=same;
    if(same){t.prior[0]=t.sent[0];t.prior[1]=t.sent[1];t.prior[2]=t.sent[2];}
    t.answered=false;
    t.asked[0]=asked[0];t.asked[1]=asked[1];t.asked[2]=asked[2];
    t.sent[0]=goal[0];t.sent[1]=goal[1];t.sent[2]=goal[2];
    t.hasSent=true;t.sentMs=ms;t.agent=agent;t.searchNew=true;
}
// The agent's path this frame for the goal given (Classify), the wait kept: a path that answers ends it.
inline Path Judge(Track& t,const Corner* c,int n,std::uint64_t ms) noexcept {
    const std::uint64_t waited=ms>=t.waitSince ? ms-t.waitSince : 0;
    const Path p=Classify(c,n,t.sent,t.prior,t.hasPrior,waited);
    if(p==Path::reach)t.answered=true;
    return p;
}
// Whether the agent is to search again for the goal it has. It searches once for a goal (0xE65A0 marks it only when the goal
// changes): one that failed, or came short because the walker stood somewhere else then, stays its answer for as long as the
// goal stands, and the grid router has the walk for good. `underWay`: its search is asked for or not back yet, and asking again
// would throw it away (0xE7C80 lets the request go, 0xB7DE10 cancels the navigator's). `graph`: the baked graph's changes so far,
// ground opened under a fallen building or another graph: what failed before may do now, and the count starts over. Else only
// while the grid walks (a navmesh walk is not disturbed), by SearchWait from when the last came back; `phase` SearchPhase.
inline bool SearchAgain(Track& t,Path path,bool onGrid,bool underWay,std::uint64_t graph,std::uint64_t phase,std::uint64_t ms) noexcept {
    if(t.searchNew){t.searchNew=false;t.searchGraph=graph;t.searchDue=0;}
    if(path==Path::reach){t.misses=0;t.searchDue=0;return false;}
    if(underWay){t.searchDue=0;return false;}
    if(path==Path::pending)return false;
    if(graph!=t.searchGraph) {
        const std::uint64_t last=t.searchedAt>t.sentMs ? t.searchedAt : t.sentMs;
        if(ms<last+kSearchOpenedMs)return false;
        t.misses=0;
    } else {
        if(!t.searchDue)t.searchDue=ms+SearchWait(t.misses)+phase;
        if(!onGrid || ms<t.searchDue)return false;
        ++t.misses;
    }
    t.searchGraph=graph;t.searchDue=0;t.searchedAt=ms;++t.searches;
    return true;
}
// The path ahead checked (BlockedCorner >= 0: `blocked`): the grid router walks round while a vehicle's body blocks it
// and until it has been clear kDetourHold, the navmesh again after. By what the check sees, not a set time: a vehicle
// passed is left to the navmesh a moment later, one still in the way is walked round however long that takes.
inline void HullChecked(Track& t,bool blocked,std::uint64_t ms) noexcept {
    if(blocked)t.blockedAt=ms ? ms : 1;
}
// The ms the grid router has the walk until: a stall's spell or a vehicle's detour, whichever is later.
inline std::uint64_t GridUntil(const Track& t) noexcept {
    const std::uint64_t detour=t.blockedAt ? t.blockedAt+kDetourHold : 0;
    return detour>t.gridUntil ? detour : t.gridUntil;
}

// Stock SoldierBase creates its ai::Character with m_goalReachedRadius = 2.0 m (0x56E0A0 -> 0xEBA20 -> 0xE7170 ->
// 0xB7EF80), so Havok's hkaiSingleCharacterBehavior fires ReachedGoal (+0x242 = 1) and zeroes steering (+0x150) 2.0 m
// short of a waypoint. Whenever a map has a navmesh at the waypoint and a mission script requires closer arrival than
// 2.0 m (e.g. EDF6 M000B corridor waypoint (-60.1, 0, -29.9) once IG_EDFBASEMENT01's basement has a navmesh), the
// soldier stalls forever waiting for the route to advance. Clamp SoldierBase's goal-reached radius to kSoldierGoalRadius
// (larger than one ~0.1 m walking tick so Havok settles cleanly, smaller than script arrival tolerances).
constexpr float kSoldierGoalRadius=0.35f;
inline float SoldierGoalRadius(float stockRadius) noexcept {
    if(!std::isfinite(stockRadius) || stockRadius<=0.0f)return kSoldierGoalRadius;
    return stockRadius>kSoldierGoalRadius ? kSoldierGoalRadius : stockRadius;
}
}  // namespace npc::navmesh
