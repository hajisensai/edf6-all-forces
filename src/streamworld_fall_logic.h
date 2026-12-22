// Where the props probe sets off its burst at a building of storeys (`probe swprops storeys=1`, docs/streamworld-props.md
// §7), pure part: in front of a wall the map's ray found, never on it nor under the middle of the outline. A building's
// collision is its walls, a shell with no floor: a point under the middle of a wide one is further from all of them than the
// burst reaches, and one on the wall's own triangle has no distance to it. tools/streamworld_props_check.cpp checks it.
#pragma once
#include "streamworld_walk_logic.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace crew::swfall {
constexpr double kStandOff=1.0;   // m from the wall: as far as the sample building's walls are from its burst
constexpr double kFrom=3.0;       // m outside the outline the ray at a wall starts
struct Shot { swwalk::Point at{};double wall=0.0;std::size_t side=0;bool found=false; };   // wall: m the outline's side is outside it

// The burst before a wall of the building: the outline's sides tried from the one nearest `player` on, all but `skip`'s,
// each looked at square on from outside. `ray(from, to)`: how far along from -> to the first wall is (m), < 0 none.
template<class Ray> Shot Before(const swwalk::Outline& o,swwalk::Point player,std::size_t skip,Ray&& ray) {
    const std::size_t n=o.hull.size();
    struct Side { double away;std::size_t k; };
    std::vector<Side> sides;
    const auto mid=[&](std::size_t k) {
        const auto a=o.hull[k],b=o.hull[(k+1)%n];
        return swwalk::Point{(a.x+b.x)*0.5,(a.z+b.z)*0.5};
    };
    for(std::size_t k=0;k<n;++k)if(k!=skip)sides.push_back({std::hypot(mid(k).x-player.x,mid(k).z-player.z),k});
    std::sort(sides.begin(),sides.end(),[](const Side& a,const Side& b){return a.away<b.away || (a.away==b.away && a.k<b.k);});
    for(const Side& s:sides) {
        const auto a=o.hull[s.k],b=o.hull[(s.k+1)%n],m=mid(s.k);
        const double len=std::hypot(b.x-a.x,b.z-a.z);
        if(!(len>1.0e-3))continue;
        const swwalk::Point out{(b.z-a.z)/len,-(b.x-a.x)/len};   // the hull is counter-clockwise: its right side is outside
        const swwalk::Point from{m.x+out.x*kFrom,m.z+out.z*kFrom};
        double depth=0.0;   // as far as the outline goes behind this side
        for(const auto& p:o.hull)depth=(std::max)(depth,(m.x-p.x)*out.x+(m.z-p.z)*out.z);
        const double d=ray(from,swwalk::Point{m.x-out.x*depth,m.z-out.z*depth});
        if(!(d>=0.0))continue;   // no wall behind the outline's middle here (an L's open corner)
        Shot shot;
        shot.at={from.x-out.x*(d-kStandOff),from.z-out.z*(d-kStandOff)};
        shot.wall=d-kFrom;shot.side=s.k;shot.found=true;
        return shot;
    }
    return {};
}
}  // namespace crew::swfall
