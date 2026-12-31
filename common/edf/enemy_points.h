// The enemy lock points of a side (heli.cpp ForEachEnemyOf, VisitEnemies): the lock registry walk and its filter, and
// the frame's copy of its result that the NPC gunner seats share (heli.cpp NearestEnemyThisStep). Pure logic over the
// registry's memory; tools/enemy_points_check.cpp proves the copy's visits equal the live walk's.
// Both plugins walk the registry through here: EDF6AutoTurret's world snapshot (autoturret/src/plugin.cpp RefreshWorld)
// is Collect with no side (every team's points, each with its team). The registry's head and count, and a side's
// relation row, are read by edf/world_tables.h.
//
// Until 2026-11-07 every AI gunner seat of every vehicle walked the whole registry each frame (stress:100: 3.7 ms a
// frame in the walk alone, one cache miss per node and per target). The walk is the same for every seat of a side but
// for the seat's own vehicle, so it is done once per side per frame and each seat visits the copy minus itself.
#pragma once
#include "edf/layout.h"
#include "edf/npc_grid.h"
#include "edf/walk_trail.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>
#include <limits>
#include <type_traits>
#include <vector>

namespace enemypoints {
// Registry node: next at +0, its target at +0x10. Target: kind byte +0 (0: an object's), object +0x8, aim point +0x10,
// valid +0x29, lockable +0x2A (autoturret/docs/re-notes.md). Team relations: 2 = enemy (edf/world_tables.h).
constexpr std::size_t kNodeTarget=0x10,kTargetObject=0x8,kTargetAim=0x10,kTargetValid=0x29,kTargetLockable=0x2A;
constexpr std::int32_t kEnemyRelation=2,kMaxTeam=64;

struct Point { const void* object; std::int32_t team; float aim[3]; };

// The registry's nodes with their targets and objects as the last walk met them (edf/walk_trail.h): one for all of the
// game thread's walks, which follow the same list.
using Trail=edf::WalkTrail<3>;
// What the walks below read of the element some way on: the node, the target's bytes, the object's death and side.
inline void FetchAhead(const Trail& trail,std::uint64_t n) noexcept {
    trail.Ahead(static_cast<std::size_t>(n),[](const Trail::Row& row) noexcept {
        edf::Fetch(row.link[0]);
        edf::Fetch(row.link[1]);edf::Fetch(row.link[1],kTargetLockable);
        edf::Fetch(row.link[2],edf::kDead);edf::Fetch(row.link[2],edf::kTeam);
    });
}

// f(object, team, aim) for each valid, lockable lock point on the circular list at `head` whose object is alive, is not
// `self`, and whose team is in the table and, with a `relation` (the side's row of the team table), an enemy of the
// side (null: any team), its aim finite; in list order. At most `nodes` nodes: the registry's own count (its +0x10), so
// a list that does not close on its head still ends. The returned count includes the node where the visitor sets *stop.
// `trail`: the game thread's walks only.
template<class F> inline std::uint64_t WalkTeams(const unsigned char* head,const std::int32_t* relation,const void* self,F&& f,
                                                 std::uint64_t nodes=~0ull,const bool* stop=nullptr,Trail* trail=nullptr) noexcept {
    using edf::At;
    std::uint64_t n=0;
    for(auto node=At<const unsigned char*>(head,0);node!=head && n<nodes;node=At<const unsigned char*>(node,0),++n) {
        if(trail)FetchAhead(*trail,n);
        const auto target=At<const unsigned char*>(node,kNodeTarget);
        const auto object=target && target[0]==0 ? At<const unsigned char*>(target,kTargetObject) : nullptr;
        if(trail)trail->Met(static_cast<std::size_t>(n),{{node,target,object}});
        if(!object || !target[kTargetValid] || !target[kTargetLockable])continue;
        if(object==self || object[edf::kDead])continue;
        const auto other=At<std::int32_t>(object,edf::kTeam);
        if(other<0 || other>=kMaxTeam || (relation && relation[other]!=kEnemyRelation))continue;
        const float* a=reinterpret_cast<const float*>(target+kTargetAim);
        if(!std::isfinite(a[0]) || !std::isfinite(a[1]) || !std::isfinite(a[2]))continue;
        f(static_cast<const void*>(object),other,a);
        if(stop && *stop)return n+1;
    }
    return n;
}
// The walk of a side (`relation` its row): f(object, aim).
template<class F> inline std::uint64_t Walk(const unsigned char* head,const std::int32_t* relation,const void* self,F&& f,
                                            std::uint64_t nodes=~0ull,const bool* stop=nullptr) noexcept {
    return WalkTeams(head,relation,self,[&](const void* object,std::int32_t,const float* aim) noexcept { f(object,aim); },nodes,stop);
}

// The walk with no `self`, copied: what every seat of the side starts from this frame (with no `relation`: every
// team's points). Returns the nodes walked.
inline std::uint64_t Collect(const unsigned char* head,const std::int32_t* relation,std::vector<Point>& out,
                             std::uint64_t nodes=~0ull,Trail* trail=nullptr) {
    out.clear();
    return WalkTeams(head,relation,nullptr,[&](const void* object,std::int32_t team,const float* aim) {
        Point p{object,team,{}};std::memcpy(p.aim,aim,12);out.push_back(p);
    },nodes,nullptr,trail);
}

// The copy as `self`'s walk would give it: without `self`, and without one that has died since the copy was taken.
template<class F> inline void Visit(const std::vector<Point>& points,const void* self,F&& f) noexcept {
    for(const Point& p:points) {
        if(p.object==self || static_cast<const unsigned char*>(p.object)[edf::kDead])continue;
        f(p.object,p.aim);
    }
}

// The pick a nearest-within-reach visitor makes over Visit (npcai.cpp's gunner seats: d <= reach, d < the best so far,
// then usable): the same object and distance, `usable` asked of the same points in the same order. Only a would-be best
// is tested for self and death, so the copy is read for its aim points alone, not each object's memory.
struct Pick { const void* object; float dist; };
template<class Dist,class Usable>
inline Pick Nearest(const std::vector<Point>& points,const void* self,const float* from,float reach,Dist&& dist,
                    Usable&& usable) noexcept {
    Pick best{nullptr,1e30f};
    for(const Point& p:points) {
        const float d=dist(from,p.aim);
        if(!(d<=reach && d<best.dist))continue;
        if(p.object==self || static_cast<const unsigned char*>(p.object)[edf::kDead] || !usable(p.object))continue;
        best={p.object,d};
    }
    return best;
}

// The position copy is shared by all vehicles on one side. Four points
// at a time, packed once when the list changes. The cheap pass reads
// neither the live objects nor the damage/physics state.
struct alignas(16) Four {
    float x[4],y[4],z[4];
    int tag[4];
    static int Tag(const void* object) noexcept {
        return static_cast<int>(reinterpret_cast<std::uintptr_t>(object)>>4);
    }
    __m128 Distance2(const float* from) const noexcept {
        const auto dx=_mm_sub_ps(_mm_load_ps(x),_mm_set1_ps(from[0]));
        const auto dy=_mm_sub_ps(_mm_load_ps(y),_mm_set1_ps(from[1]));
        const auto dz=_mm_sub_ps(_mm_load_ps(z),_mm_set1_ps(from[2]));
        return _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx,dx),_mm_mul_ps(dy,dy)),_mm_mul_ps(dz,dz));
    }
};
inline void Pack(const std::vector<Point>& points,std::vector<Four>& blocks) {
    blocks.resize(points.size()/4);
    for(std::size_t i=0;i<blocks.size();++i) {
        auto& b=blocks[i];
        for(unsigned j=0;j<4;++j) {
            const auto& p=points[i*4+j];
            b.x[j]=p.aim[0];b.y[j]=p.aim[1];b.z[j]=p.aim[2];b.tag[j]=Four::Tag(p.object);
        }
    }
}

struct FlightFilter {
    const float* pos;
    const float* anchor; // null on a sweep, whose acceptance region differs
    float rangeSquared;
    const void* current;
    const void* focus;
    const void* const* best;
    const float* score;
};

// A pilot also checks a horizontal cylinder around the player before
// landing. A door gun uses the rounded distance itself as its limit.
// Neither test changes the scoring of a candidate in the scalar visitor.
struct HelicopterFilter : FlightFilter {
    const float* landing=nullptr;
    float landingSquared=0.0f;
    const bool* nearby=nullptr;
    float gunReach=0.0f;
};

// Only the current and focus objects can beat their raw distance. A
// tag collision merely lets one more point through the scalar visitor.
// Eligibility, stateful queries and all ties stay in registry order.
template<class Query,class F> inline void FlightCandidates(const std::vector<Point>& points,const std::vector<Four>& blocks,
                                    const void* self,const Query& q,F&& visit) noexcept {
    const auto keep=_mm_set1_epi32(Four::Tag(q.current));
    const auto focus=_mm_set1_epi32(Four::Tag(q.focus));
    const auto radius=_mm_set1_ps(q.rangeSquared);
    std::size_t at=0;
    auto live=[&](const Point& p) {
        if(p.object!=self && !static_cast<const unsigned char*>(p.object)[edf::kDead])visit(p.object,p.aim);
    };
    for(const auto& b:blocks) {
        const auto tags=_mm_load_si128(reinterpret_cast<const __m128i*>(b.tag));
        const auto special=_mm_or_si128(_mm_cmpeq_epi32(tags,keep),_mm_cmpeq_epi32(tags,focus));
        int mask=15;
        if(q.anchor)mask=_mm_movemask_ps(_mm_cmpngt_ps(b.Distance2(q.anchor),radius));
        if constexpr(std::is_same_v<Query,HelicopterFilter>) {
            if(mask && (q.gunReach>0.0f || *q.best)) {
                const auto distance=_mm_sqrt_ps(b.Distance2(q.pos));
                if(q.gunReach>0.0f)mask&=_mm_movemask_ps(_mm_cmpngt_ps(distance,_mm_set1_ps(q.gunReach)));
                if(*q.best)mask&=_mm_movemask_ps(_mm_cmpnge_ps(distance,_mm_set1_ps(*q.score)));
            }
            // Even after a focus order wins, an enemy outside the order
            // radius or too high above the player can prevent landing.
            if(q.nearby && !*q.nearby) {
                const auto x=_mm_sub_ps(_mm_load_ps(b.x),_mm_set1_ps(q.landing[0]));
                const auto z=_mm_sub_ps(_mm_load_ps(b.z),_mm_set1_ps(q.landing[2]));
                const auto d=_mm_add_ps(_mm_mul_ps(x,x),_mm_mul_ps(z,z));
                mask|=_mm_movemask_ps(_mm_cmplt_ps(d,_mm_set1_ps(q.landingSquared)));
            }
        } else if(mask && *q.best)mask&=_mm_movemask_ps(_mm_cmpnge_ps(_mm_sqrt_ps(b.Distance2(q.pos)),_mm_set1_ps(*q.score)));
        mask|=_mm_movemask_ps(_mm_castsi128_ps(special));
        if(mask&1)live(points[at]);
        if(mask&2)live(points[at+1]);
        if(mask&4)live(points[at+2]);
        if(mask&8)live(points[at+3]);
        at+=4;
    }
    for(;at<points.size();++at)live(points[at]);
}
template<class F> inline void Flight(const std::vector<Point>& points,const std::vector<Four>& blocks,
                                    const void* self,const FlightFilter& q,F&& visit) noexcept {
    FlightCandidates(points,blocks,self,q,static_cast<F&&>(visit));
}

// Same xyz addition order, rounded sqrt and strict comparison as
// npc::Dist. A winner in an earlier lane can lower the bound mid-block.
template<class Usable> inline Pick NearestPacked(const std::vector<Point>& points,const std::vector<Four>& blocks,
                                               const void* self,const float* from,float reach,Usable&& usable) noexcept {
    Pick best{nullptr,1e30f};
    const auto limit=_mm_set1_ps(reach);
    auto take=[&](const Point& p,float d) {
        if(d<=reach && d<best.dist && p.object!=self &&
           !static_cast<const unsigned char*>(p.object)[edf::kDead] && usable(p.object))best={p.object,d};
    };
    std::size_t at=0;
    for(const auto& b:blocks) {
        const auto d=_mm_sqrt_ps(b.Distance2(from));
        const int mask=_mm_movemask_ps(_mm_and_ps(_mm_cmple_ps(d,limit),_mm_cmplt_ps(d,_mm_set1_ps(best.dist))));
        if(mask) {
            alignas(16) float v[4];
            _mm_store_ps(v,d);
            for(unsigned i=0;i<4;++i)if(mask&(1<<i))take(points[at+i],v[i]);
        }
        at+=4;
    }
    for(;at<points.size();++at) {
        const auto& p=points[at];
        const float x=p.aim[0]-from[0],y=p.aim[1]-from[1],z=p.aim[2]-from[2];
        take(p,std::sqrt(x*x+y*y+z*z));
    }
    return best;
}
// One instance per side, used on the simulation thread. A failed registry read
// must never publish the last step's points or suppress the next attempt.
struct StepPoints {
    static constexpr float kGridCell=16.0f,kMaxRootOffset=8.0f;
    const void* scene=nullptr;
    std::uint32_t count=0,mission=0;
    bool ok=false,packed=false,watched=false,gridded=false;
    float gridPad=0.0f;
    std::vector<Point> points;
    std::vector<Four> blocks;
    std::vector<float> gridCoords;
    npc::grid::Grid grid;

    void Invalidate() noexcept { ok=packed=watched=gridded=false; }
    void EnsurePacked() {
        if(!packed && ok){Pack(points,blocks);packed=true;}
    }
    // Lazy xz spatial index built on the first local-box query of a step.
    // Objects whose root is non-finite or farther than kMaxRootOffset horizontally from their aim point
    // are mapped to NaN so npc::grid::Grid keeps them in `apart` (visited by every box query).
    template<class RootOf> void EnsureGrid(RootOf&& rootOf) {
        if(gridded || !ok)return;
        float maxOff=0.0f;
        const int n=static_cast<int>(points.size());
        gridCoords.resize(static_cast<std::size_t>(n)*3);
        const float qnan=std::numeric_limits<float>::quiet_NaN();
        for(int i=0;i<n;++i) {
            const Point& p=points[static_cast<std::size_t>(i)];
            float root[3]{};
            const bool okRoot=rootOf(p.object,root) && std::isfinite(root[0]+root[1]+root[2]);
            const float ox=okRoot ? std::fabs(root[0]-p.aim[0]) : kMaxRootOffset+1.0f;
            const float oz=okRoot ? std::fabs(root[2]-p.aim[2]) : kMaxRootOffset+1.0f;
            const float off=ox>oz ? ox : oz;
            float* const dst=gridCoords.data()+static_cast<std::size_t>(i)*3;
            if(okRoot && off<=kMaxRootOffset) {
                if(off>maxOff)maxOff=off;
                dst[0]=p.aim[0];dst[1]=p.aim[1];dst[2]=p.aim[2];
            } else {
                dst[0]=qnan;dst[1]=0.0f;dst[2]=qnan;
            }
        }
        grid.Build(n,[this](int i) noexcept { return gridCoords.data()+static_cast<std::size_t>(i)*3; },kGridCell);
        gridPad=maxOff+1.0f;   // +1m safety margin for intra-step movement
        gridded=true;
    }
    // Visits every point whose root-to-aim segment can overlap [x0, x1] x [z0, z1], in exact registry order.
    template<class RootOf,class F>
    void VisitBox(const void* self,float x0,float z0,float x1,float z1,RootOf&& rootOf,F&& f,const bool* stop=nullptr) {
        if(points.size()<32) {
            for(const Point& p:points) {
                if(stop && *stop)break;
                if(p.object==self || static_cast<const unsigned char*>(p.object)[edf::kDead])continue;
                f(p.object,p.aim);
            }
            return;
        }
        EnsureGrid(static_cast<RootOf&&>(rootOf));
        int smallBuf[128];
        int smallN=0;
        std::vector<int> overflow;
        const float pad=gridPad;
        grid.Box(x0-pad,z0-pad,x1+pad,z1+pad,[&](int i) {
            if(overflow.empty() && smallN<128)smallBuf[smallN++]=i;
            else {
                if(overflow.empty())overflow.assign(smallBuf,smallBuf+smallN);
                overflow.push_back(i);
            }
        });
        int* const begin=overflow.empty() ? smallBuf : overflow.data();
        const int total=overflow.empty() ? smallN : static_cast<int>(overflow.size());
        std::sort(begin,begin+total);
        for(int k=0;k<total;++k) {
            if(stop && *stop)break;
            const Point& p=points[static_cast<std::size_t>(begin[k])];
            if(p.object==self || static_cast<const unsigned char*>(p.object)[edf::kDead])continue;
            f(p.object,p.aim);
        }
    }
    template<class Read> void Refresh(const void* world,std::uint32_t step,std::uint32_t epoch,Read&& read) noexcept {
        if(ok && scene==world && count==step && mission==epoch)return;
        Invalidate();
        gridPad=0.0f;
        points.clear();
        if(!world || !read(points)){points.clear();return;}
        scene=world;count=step;mission=epoch;ok=true;
    }
};
}  // namespace enemypoints
