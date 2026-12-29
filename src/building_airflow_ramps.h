// A ramp is evidence of a connection, never of an airtight storey.
// Require a real inclined ceiling, a continuous run of inclined floor
// panels, and four independent horizontal landing edges. All endpoints
// are exact model vertices. Do not infer a route from a sloping AABB.
#pragma once
#include "gpufx/gpufx_world_mesh.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <vector>

namespace crew::buildingair::geometry {
struct Face {gpufx::worldgeo::Vec3 a,b,c;};
struct Ramp {
    bool acrossX=false;
    float u0=0,u1=0,v0=0,v1=0; // transverse and longitudinal extents
    float floor0=0,floor1=0,roof0=0,roof1=0;
    double depth=0; // minimum vertical headroom times horizontal run
    using Point3=gpufx::worldgeo::Vec3;
    float U(Point3 p) const noexcept {return acrossX ? p.x : p.z;}
    float V(Point3 p) const noexcept {return acrossX ? p.z : p.x;}
    double Below(float v,float y) const noexcept {
        return (double(v1)-v0)*(double(roof0)-y)+(double(roof1)-roof0)*(double(v)-v0);
    }
    // Conservative rejection in the inclined prism. Only the transverse
    // projection of a possibly occluding triangle is withdrawn.
    bool Interferes(const Face& f) const noexcept {
        const auto a=Below(V(f.a),f.a.y),b=Below(V(f.b),f.b.y),c=Below(V(f.c),f.c.y);
        const auto low=(std::min)({V(f.a),V(f.b),V(f.c)}),high=(std::max)({V(f.a),V(f.b),V(f.c)});
        // A vertical door on the exact end plane seals the route. A
        // landing which merely touches that edge does not.
        const bool terminal=low==high && (low==v0 || low==v1);
        return (std::max)({a,b,c})>0 && (std::min)({a,b,c})<depth &&
               ((high>v0 && low<v1) || terminal) &&
               (std::max)({U(f.a),U(f.b),U(f.c)})>u0 && (std::min)({U(f.a),U(f.b),U(f.c)})<u1;
    }
};

namespace ramps {
using Point3=gpufx::worldgeo::Vec3;
struct Panel {
    bool acrossX,up;
    float u0,u1,v0,v1,y0,y1;
};
using Span=std::pair<float,float>;
inline std::vector<Panel> Panels(const std::vector<Face>& faces) {
    // Each triangle must occupy three corners of one planar sloped
    // rectangle. Only complementary halves sharing a diagonal count.
    std::map<std::array<float,8>,unsigned> pending;
    for(const auto& f:faces) {
        if(f.a.y==f.b.y && f.a.y==f.c.y)continue;
        const auto n=gpufx::worldgeo::Cross(f.b-f.a,f.c-f.a);
        if(!n.y || (n.x!=0)==(n.z!=0))continue;
        const bool acrossX=n.x==0;
        const auto u=[&](Point3 p){return acrossX ? p.x : p.z;};
        const auto v=[&](Point3 p){return acrossX ? p.z : p.x;};
        const auto u0=(std::min)({u(f.a),u(f.b),u(f.c)}),u1=(std::max)({u(f.a),u(f.b),u(f.c)});
        const auto v0=(std::min)({v(f.a),v(f.b),v(f.c)}),v1=(std::max)({v(f.a),v(f.b),v(f.c)});
        if(!(u1-u0>=.26f && v0<v1))continue;
        float y[2]{};unsigned vertices=0;
        for(auto p:{f.a,f.b,f.c}) {
            if((u(p)!=u0 && u(p)!=u1) || (v(p)!=v0 && v(p)!=v1)){vertices=0;break;}
            const unsigned row=v(p)==v1;
            if((vertices&(3u<<(2*row))) && y[row]!=p.y){vertices=0;break;}
            y[row]=p.y;vertices|=1u<<(2*row+(u(p)==u1));
        }
        if(!vertices || y[0]==y[1])continue;
        pending[{float(acrossX),float(n.y>0),u0,u1,v0,v1,y[0],y[1]}]|=15u^vertices;
    }
    std::vector<Panel> out;
    for(const auto& entry:pending) {
        const auto& k=entry.first;const auto m=entry.second;
        if((m&9u)==9u || (m&6u)==6u)out.push_back({bool(k[0]),bool(k[1]),k[2],k[3],k[4],k[5],k[6],k[7]});
    }
    return out;
}
inline bool Landing(const std::vector<Face>& faces,const Ramp& path,bool end,bool roof) {
    const float station=end ? path.v1 : path.v0;
    const float y=roof ? (end ? path.roof1:path.roof0) : (end ? path.floor1:path.floor0);
    std::vector<Span> edges;
    for(const auto& f:faces) {
        if(f.a.y!=y || f.b.y!=y || f.c.y!=y)continue;
        const auto normal=gpufx::worldgeo::Cross(f.b-f.a,f.c-f.a).y;
        if(roof ? normal>=0 : normal<=0)continue;
        const auto edge=[&](Point3 a,Point3 b,Point3 c) {
            if(path.V(a)!=station || path.V(b)!=station || (end ? path.V(c)<=station : path.V(c)>=station))return;
            const auto lo=(std::min)(path.U(a),path.U(b)),hi=(std::max)(path.U(a),path.U(b));
            if(lo<path.u1 && hi>path.u0)edges.emplace_back(lo,hi);
        };
        edge(f.a,f.b,f.c);edge(f.b,f.c,f.a);edge(f.c,f.a,f.b);
    }
    std::sort(edges.begin(),edges.end());
    float cursor=path.u0;
    for(const auto& edge:edges) {
        if(edge.first>cursor)return false;
        cursor=(std::max)(cursor,edge.second);
    }
    return cursor>=path.u1;
}
inline void ClearWidths(const std::vector<Face>& faces,Ramp path,std::vector<Ramp>& out) {
    std::vector<Span> blocked;
    for(const auto& f:faces)if(path.Interferes(f)) {
        const auto a=path.U(f.a),b=path.U(f.b),c=path.U(f.c);
        blocked.emplace_back((std::min)({a,b,c}),(std::max)({a,b,c}));
    }
    std::sort(blocked.begin(),blocked.end());
    const float last=path.u1;
    const auto keep=[&](float stop) {
        path.u1=(std::min)(last,stop);
        if(path.u1-path.u0>=.26f)out.push_back(path);
    };
    for(const auto& b:blocked) {
        keep(b.first);
        path.u0=(std::max)(path.u0,b.second);
    }
    keep(last);
}
inline void Measure(const std::vector<Face>& faces,std::vector<Ramp>& out) {
    const auto sections=Panels(faces);
    for(const auto& roof:sections) {
        if(roof.up || std::abs(roof.y1-roof.y0)<.9f || roof.v1-roof.v0<.9f)continue;
        const auto fits=[&](const Panel& f) {
            return f.up && f.acrossX==roof.acrossX && f.u0==roof.u0 && f.u1==roof.u1 &&
                   f.v0>=roof.v0 && f.v1<=roof.v1 && (f.y1>f.y0)==(roof.y1>roof.y0);
        };
        for(const auto& begin:sections) {
            if(!fits(begin) || begin.v0!=roof.v0 || begin.y0>=roof.y0)continue;
            Ramp path{roof.acrossX,roof.u0,roof.u1,roof.v0,roof.v1,begin.y0,begin.y1,roof.y0,roof.y1};
            path.depth=path.Below(begin.v0,begin.y0);
            const auto* current=&begin;
            for(;;) {
                path.depth=(std::min)(path.depth,path.Below(current->v1,current->y1));
                if(path.depth<.24*(double(path.v1)-path.v0))break;
                if(current->v1==roof.v1) {
                    path.floor1=current->y1;
                    if(std::abs(path.floor1-path.floor0)>=.9f &&
                       (std::min)(path.roof0,path.roof1)<=(std::max)(path.floor0,path.floor1) &&
                       Landing(faces,path,false,false) && Landing(faces,path,true,false) &&
                       Landing(faces,path,false,true) && Landing(faces,path,true,true))
                        ClearWidths(faces,path,out);
                    break;
                }
                const Panel* next=nullptr;
                for(const auto& f:sections)if(fits(f) && f.v0==current->v1 && f.y0==current->y1) {
                    if(next){next=nullptr;break;} // ambiguous fork
                    next=&f;
                }
                if(!next)break;
                current=next;
            }
        }
    }
}
} // namespace ramps
} // namespace crew::buildingair::geometry
