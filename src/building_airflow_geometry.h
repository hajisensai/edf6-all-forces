// Model-space apertures. Consume every indexed triangle, including the
// low-area and transparent faces the rendering LOD is allowed to drop.
#pragma once
#include "building_airflow.h"
#include "gpufx/gpufx_world_mesh.h"
#include <map>
#include <string_view>

namespace crew::buildingair::geometry {
namespace geo=gpufx::worldgeo;
using geo::Vec3;
using geo::Point;
using geo::Store;
using geo::Finite;
using geo::Dot;
using geo::Cross;
using geo::Distance2;
inline Vec3 Across(Vec3 n) noexcept {return {n.z,0,-n.x};}
inline Vec3 Up(float y) noexcept {return {0,y,0};}
struct Gap {
    Vec3 center,normal;
    float width=0,height=0;
};
struct Profile {
    geo::Bounds bounds;
    std::vector<Gap> holes;
    // A separate mesh used for a door or window is a measured fitting.
    // It can report a closed window, never create a passage on its own.
    bool panel=false;
    Gap fitting{};
};
using Library=std::map<std::wstring,Profile,std::less<>>;
struct Face { Vec3 a,b,c; };
struct Edge {float at,low,high;};
struct Plane {
    Vec3 normal{};
    float depth=0;
    std::vector<Edge> left,right,top,bottom;
    void Side(Vec3 a,Vec3 b,Vec3 third) {
        const auto u=Across(normal);
        const float x=Dot(u,a),y=Dot(u,b),w=Dot(u,third);
        if(std::fabs(x-y)<.012f && std::fabs(a.y-b.y)>.12f && std::fabs(w-x)>.025f)
            (w<x ? left : right).push_back({(x+y)*.5f,(std::min)(a.y,b.y),(std::max)(a.y,b.y)});
        if(std::fabs(a.y-b.y)<.012f && std::fabs(x-y)>.07f && std::fabs(third.y-a.y)>.025f)
            (third.y>a.y ? top : bottom).push_back({(a.y+b.y)*.5f,(std::min)(x,y),(std::max)(x,y)});
    }
};
// Reject even partial glazing: a single narrow pane can miss a ray
// through the centre. A conservative triangle interval test can close
// a slanted corner but can never see through an opaque panel.
inline bool Intersects(const Gap& g,const Face& f) noexcept {
    const auto outside=[&](Vec3 axis,float extent) {
        const float c=Dot(g.center,axis);
        const float a=Dot(f.a,axis),b=Dot(f.b,axis),d=Dot(f.c,axis);
        return (std::min)({a,b,d})>=c+extent || (std::max)({a,b,d})<=c-extent;
    };
    return !outside(g.normal,1.05f) && !outside(Up(1),g.height*.5f-.015f) &&
           !outside(Across(g.normal),g.width*.5f-.015f);
}
inline bool Spans(const std::vector<Edge>& edges,float y,float left,float right) noexcept {
    for(const auto& e:edges) {
        if(std::fabs(y-e.at)>.025f || e.high<=left)continue;
        if(e.low>left+.025f)return false;
        left=e.high;
        if(left>=right-.025f)return true;
    }
    return false;
}
inline bool PanelName(std::wstring_view key) noexcept {
    for(const auto word:{L"window",L"mado",L"genkan",L"shutter",L"door"})
        if(key.find(word)!=std::wstring_view::npos)return true;
    if(const auto at=key.find(L"win");at!=std::wstring_view::npos)
        return at+3==key.size() || (key[at+3]>=L'0' && key[at+3]<=L'9');
    return false;
}
inline bool Walk(const geo::PhysicalModel& model,geo::Bounds& bounds,std::vector<Face>& faces) {
    for(const auto& p:model) {
        if(p.indices.size()<3 || (!p.strip && p.indices.size()%3!=0))return false;
        for(std::size_t i=2;i<p.indices.size();i+=p.strip ? 1 : 3) {
            const unsigned a=p.indices[i-2],b=p.indices[i-1],c=p.indices[i];
            if(p.strip && (a==65535 || b==65535 || c==65535))continue;
            if(a>=p.vertices.size() || b>=p.vertices.size() || c>=p.vertices.size())return false;
            if(a==b || a==c || b==c)continue;
            const Face f{p.vertices[a],p.vertices[b],p.vertices[c]};
            for(Vec3 v:{f.a,f.b,f.c}) {
                if(!Finite(v) || !(Dot(v,v)<1.e8f))return false;
                bounds.Add(v);
            }
            faces.push_back(f);
        }
    }
    return bounds.set;
}
inline Profile Inspect(std::wstring_view key,const geo::PhysicalModel& model) {
    Profile result;
    std::vector<Face> faces;
    if(!Walk(model,result.bounds,faces))return {};
    const auto middle=(result.bounds.low+result.bounds.high)*.5f;
    const auto size=result.bounds.high-result.bounds.low;
    if(size.y<.24f || (size.x<.26f && size.z<.26f))return result;
    if(PanelName(key) && (std::min)(size.x,size.z)<.95f && (std::max)(size.x,size.z)<12.f && size.y<8.f) {
        result.panel=true;
        result.fitting={middle,size.x>size.z ? Vec3{0,0,1} : Vec3{1,0,0},(std::max)(size.x,size.z),size.y};
    }
    // A vertical wall has two jambs and a lintel. A sill is also
    // required unless both jambs terminate at the building part's base.
    std::map<std::pair<int,int>,Plane> planes;
    for(const auto& f:faces) {
        Vec3 n=Cross(f.b-f.a,f.c-f.a);
        const float h2=n.x*n.x+n.z*n.z;
        if(!(h2>1.e-6f) || n.y*n.y>.0001f*h2)continue;
        n=n*(1.f/std::sqrt(h2));n.y=0;
        if(std::fabs(n.x)>.7071f ? n.x<0 : n.z<0)n=n*(-1.f);
        const float depth=Dot(n,f.a);
        const int turn=static_cast<int>(std::lround(std::atan2(n.x,n.z)*1000.f));
        auto& wall=planes[{turn,static_cast<int>(std::lround(depth*100.f))}];
        if(wall.left.empty() && wall.right.empty() && wall.top.empty() && wall.bottom.empty()) {
            wall.normal=n;wall.depth=depth;
        }
        wall.Side(f.a,f.b,f.c);wall.Side(f.b,f.c,f.a);wall.Side(f.c,f.a,f.b);
    }
    // Keep hostile dense assets bounded. Never infer uninspected holes.
    std::size_t comparisons=0,tests=0;
    for(auto& pair:planes) {
        auto& wall=pair.second;
        if(wall.left.empty() || wall.right.empty() || wall.top.empty())continue;
        const auto byLow=[](const Edge& a,const Edge& b){return a.low<b.low;};
        std::sort(wall.top.begin(),wall.top.end(),byLow);
        std::sort(wall.bottom.begin(),wall.bottom.end(),byLow);
        const Vec3 n=wall.normal,u=Across(n);
        for(const auto& l:wall.left)for(const auto& r:wall.right) {
            if(++comparisons>100000 || result.holes.size()>=256)return result;
            const float x=r.at-l.at;
            const float start=(std::max)(l.low,r.low),end=(std::min)(l.high,r.high);
            if(!(x>=.26f && x<=12.f && end-start>=.24f))continue;
            // The jamb mesh can span several storeys. A lintel or sill
            // need not split its vertical edge at exactly the same vertex.
            for(const auto& upper:wall.top) {
                if(++comparisons>100000 || result.holes.size()>=256)return result;
                const float high=upper.at;
                if(high>end+.025f || high<start+.24f || upper.low>l.at+.025f || upper.high<=l.at+.025f ||
                   !Spans(wall.top,high,l.at,r.at))continue;
                float low=start;
                bool sill=false;
                for(const auto& lower:wall.bottom) {
                    if(++comparisons>100000)return result;
                    if(lower.at<low-.025f || lower.at>high-.24f || lower.low>l.at+.025f || lower.high<=l.at+.025f ||
                       !Spans(wall.bottom,lower.at,l.at,r.at))continue;
                    low=lower.at;sill=true;
                }
                const float y=high-low;
                const bool toFloor=y>=1.62f && low-result.bounds.low.y<.12f && std::fabs(l.low-r.low)<.03f;
                if(!(y>=.24f && y<=8.f) || (!toFloor && !sill))continue;
                Gap g{u*((l.at+r.at)*.5f)+n*wall.depth+Up((low+high)*.5f),n,x,y};
                if(Dot(g.center-middle,n)<-.015f)g.normal=n*(-1.f);
                bool stop=false;
                for(const auto& f:faces) {
                    if(++tests>3000000)return result;
                    if(Intersects(g,f)){stop=true;break;}
                }
                if(stop)continue;
                // The inner and outer edge of a thick wall are one inlet.
                for(const auto& old:result.holes) {
                    const auto d=old.center-g.center;
                    if(std::fabs(Dot(old.normal,n))>.997f && std::fabs(Dot(d,n))<.95f &&
                       std::fabs(Dot(d,u))<.08f && std::fabs(d.y)<.08f) {stop=true;break;}
                }
                if(!stop)result.holes.push_back(g);
            }
        }
    }
    return result;
}
}  // namespace crew::buildingair::geometry
