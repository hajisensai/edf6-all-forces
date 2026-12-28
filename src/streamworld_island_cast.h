// Directed casts across a directory of occupied islands. This code
// neither creates collisions nor applies damage. Each surviving segment
// is evaluated by the caller's native query on that precise set of IDs.
// A bad generation, expired publication or failed cast is not a miss.
#pragma once
#include "streamworld_island_plan.h"
#include <cmath>

namespace crew::streamworld::islands {
namespace cast {
struct Path {
    double start[3]{},finish[3]{};
    Id filter=0;
    double radius=0.;
};
struct Interval {double first=0.,last=1.;};
inline bool Clip(const Path& path,const Extent& area,Interval& span) noexcept {
    // Expand by the actual projectile radius and a metre of slack so
    // the native solver can distinguish a face hit from an initial
    // overlap, including a tangential pass along a cell boundary.
    const double padding=1.+path.radius;
    for(unsigned i=0;i<2;++i) {
        const unsigned axis=i*2;
        const double p=path.start[axis],delta=path.finish[axis]-p;
        const double low=area.lo[i]-padding,high=area.hi[i]+padding;
        if(!delta){if(p<low || p>high)return false;continue;}
        const double a=(low-p)/delta,b=(high-p)/delta;
        span.first=(std::max)(span.first,(std::min)(a,b));
        span.last=(std::min)(span.last,(std::max)(a,b));
        if(span.first>span.last)return false;
    }
    return true;
}
struct Chart {
    double east=0.,north=0.;
    bool clip=true;
};
struct Request {
    float start[3]{},finish[3]{};
    Id filter=0;
    double radius=0.;
    unsigned group=0;
};
struct Hit {
    Id id=kNoBodyId;
    float fraction=2.f;
    float point[3]{},normal[3]{};
    Id key=0xFFFFFFFFu,material=0xFFFFu,tag=0,flags=0;
};
struct Result {
    Id id=kNoBodyId;
    double fraction=2.,point[3]{};
    float normal[3]{};
    unsigned searched=0,offered=0,hits=0,group=kLimit;
    bool complete=false;
};
struct Scratch {std::array<std::vector<Id>,kLimit> ids;};
template<class Project,class Native>
Result Nearest(const Directory& dir,Frame at,const Body* roster,std::size_t size,
               const Path& ray,Scratch& scratch,Project project,Native native) {
    Result out;
    if(!roster || !size || size!=dir.entries.size() || !(at==dir.frame) || !dir.count || dir.count>kLimit ||
       !(ray.radius>=0. && ray.radius+1.<=kShiftRoom))return out;
    for(unsigned i=0;i<3;++i)
        if(!(std::abs(ray.start[i])<1.e9 && std::abs(ray.finish[i])<1.e9))return out;
    if(ray.start[0]==ray.finish[0] && ray.start[1]==ray.finish[1] && ray.start[2]==ray.finish[2])return out;
    for(auto& set:scratch.ids)set.clear();
    std::array<Interval,kLimit> spans{};
    unsigned seen[kLimit]{};
    for(std::size_t i=0;i<size;++i) {
        const auto& row=dir.entries[i];
        const auto& b=roster[i];
        if(row.island>=kLimit || row.id!=b.id || row.layer!=b.layer || !detail::Valid(b.bounds))return out;
        const auto& area=dir.areas[row.island];
        for(unsigned j=0;j<2;++j)
            if(b.bounds.lo[j]<area.bounds.lo[j] || b.bounds.hi[j]>area.bounds.hi[j])return out;
        ++seen[row.island];
        Interval span;
        if(Clip(ray,b.bounds,span))scratch.ids[row.island].push_back(b.id);
    }
    unsigned count=0;
    for(unsigned g=0;g<kLimit;++g) {
        const auto& area=dir.areas[g];
        if(seen[g]!=area.size || (area.size && !detail::Valid(area.bounds)))return out;
        count+=area.size!=0;
        if(!scratch.ids[g].empty() && !Clip(ray,area.bounds,spans[g]))return out;
    }
    if(count!=dir.count)return out;
    for(unsigned g=0;g<kLimit;++g) {
        const auto& ids=scratch.ids[g];
        if(ids.empty())continue;
        Chart basis;
        if(!project(g,dir.areas[g],basis))return out;
        const auto span=basis.clip ? spans[g] : Interval{};
        const double offset[]={basis.east,0.,basis.north};
        Request request;
        request.group=g;request.filter=ray.filter;request.radius=ray.radius;
        bool extent=false;
        for(unsigned i=0;i<3;++i) {
            const double p=ray.start[i]-offset[i],delta=ray.finish[i]-ray.start[i];
            const double a=p+span.first*delta,b=p+span.last*delta;
            if(!(std::abs(a)<kHalf && std::abs(b)<kHalf))return out;
            request.start[i]=static_cast<float>(a);
            request.finish[i]=static_cast<float>(b);
            extent|=request.start[i]!=request.finish[i];
        }
        if(!extent)return out;
        Hit hit;
        const auto n=static_cast<unsigned>(ids.size());
        if(!native(request,ids.data(),n,hit))return out;
        ++out.searched;out.offered+=n;
        if(hit.id==kNoBodyId)continue;
        if(!(hit.fraction>=0.f && hit.fraction<=1.f) ||
           std::find(ids.begin(),ids.end(),hit.id)==ids.end())return out;
        const double t=span.first+hit.fraction*(span.last-span.first);
        double norm=0.;
        for(unsigned i=0;i<3;++i) {
            const double position=ray.start[i]+(ray.finish[i]-ray.start[i])*t;
            const double centre=offset[i]+hit.point[i]+ray.radius*hit.normal[i];
            if(!(std::abs(position-centre)<=.05))return out;
            norm+=double(hit.normal[i])*hit.normal[i];
        }
        if(!(norm>=.98 && norm<=1.02))return out;
        ++out.hits;
        // Distinct accepted areas have a separation > 2*kShiftRoom.
        // Their finite-radius contacts cannot have identical times.
        if(t==out.fraction)return out;
        if(t<out.fraction) {
            out.fraction=t;out.id=hit.id;out.group=g;
            for(unsigned i=0;i<3;++i){out.point[i]=offset[i]+hit.point[i];out.normal[i]=hit.normal[i];}
        }
    }
    out.complete=true;
    return out;
}
} // namespace cast
} // namespace crew::streamworld::islands
