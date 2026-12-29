// Model-space apertures. Consume every indexed triangle, including the
// low-area and transparent faces the rendering LOD is allowed to drop.
#pragma once
#include "building_airflow.h"
#include "building_airflow_ramps.h"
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
// A rectangle in a local coordinate plane. Dropping X, Y or Z leaves
// the other two coordinates in their original order.
struct Rectangle {
    float u0,v0,u1,v1;
    bool Covers(const Rectangle& r) const noexcept {
        return u0<=r.u0 && v0<=r.v0 && u1>=r.u1 && v1>=r.v1;
    }
    bool Same(const Rectangle& r) const noexcept {return Covers(r) && r.Covers(*this);}
};
struct Slab {Rectangle footprint;float height;bool up;};
struct Course {Rectangle footprint;float base,top;unsigned panes;};
struct Profile {
    geo::Bounds bounds;
    std::vector<Gap> holes;
    std::vector<Slab> slabs;       // one continuous floor or ceiling
    std::vector<Course> courses;   // four continuous walls, no assumed floor
    std::vector<Ramp> ramps;       // geometric connections, not sealed chambers
    std::vector<std::pair<std::size_t,std::size_t>> opposed;
    // A separate mesh used for a door or window is a measured fitting.
    // It can report a closed window, never create a passage on its own.
    bool panel=false;
    Gap fitting{};
};
using Library=std::map<std::wstring,Profile,std::less<>>;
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
inline bool Intersects(const Gap& g,const Face& f,float depth=1.05f) noexcept {
    const auto outside=[&](Vec3 axis,float extent) {
        const float c=Dot(g.center,axis);
        const float a=Dot(f.a,axis),b=Dot(f.b,axis),d=Dot(f.c,axis);
        return (std::min)({a,b,d})>=c+extent || (std::max)({a,b,d})<=c-extent;
    };
    return !outside(g.normal,depth) && !outside(Up(1),g.height*.5f-.015f) &&
           !outside(Across(g.normal),g.width*.5f-.015f);
}
// A model can contain many storeys. Test its immutable triangles in
// spatial order. A rejected subtree must be outside on one of the same
// three axes used by Intersects, including for oblique panes.
class FaceIndex {
    struct Node {
        geo::Bounds bounds;
        std::size_t begin=0,end=0,left=0,right=0;
    };
    std::vector<Face>& faces;
    std::vector<Node> nodes;
    std::size_t Build(std::size_t begin,std::size_t end) {
        Node n{};n.begin=begin;n.end=end;
        for(auto i=begin;i<end;++i) {
            const auto& f=faces[i];n.bounds.Add(f.a);n.bounds.Add(f.b);n.bounds.Add(f.c);
        }
        const auto slot=nodes.size();nodes.emplace_back();
        if(end-begin>16) {
            const auto size=n.bounds.high-n.bounds.low;
            const int axis=size.y>size.x && size.y>size.z ? 1 : size.x>size.z ? 0 : 2;
            const auto center=[&](const Face& f) {
                const auto c=f.a+f.b+f.c;
                return axis==0 ? c.x : axis==1 ? c.y : c.z;
            };
            const auto mid=begin+(end-begin)/2;
            std::nth_element(faces.begin()+begin,faces.begin()+mid,faces.begin()+end,
                             [&](const Face& a,const Face& b){return center(a)<center(b);});
            n.left=Build(begin,mid);n.right=Build(mid,end);
        }
        nodes[slot]=n;
        return slot;
    }
    bool Hit(std::size_t slot,const Gap& gap,float depth) const noexcept {
        const auto& n=nodes[slot];
        const auto& low=n.bounds.low;const auto& high=n.bounds.high;
        const auto outside=[&](Vec3 axis,float radius) {
            const auto c=Dot(gap.center,axis);
            const Vec3 lo{axis.x<0 ? high.x:low.x,axis.y<0 ? high.y:low.y,axis.z<0 ? high.z:low.z};
            const Vec3 hi{axis.x<0 ? low.x:high.x,axis.y<0 ? low.y:high.y,axis.z<0 ? low.z:high.z};
            return Dot(lo,axis)>=c+radius || Dot(hi,axis)<=c-radius;
        };
        const float h=gap.height*.5f-.015f;
        if(low.y>=gap.center.y+h || high.y<=gap.center.y-h ||
           outside(gap.normal,depth) || outside(Across(gap.normal),gap.width*.5f-.015f))return false;
        if(n.left)return Hit(n.left,gap,depth) || Hit(n.right,gap,depth);
        for(auto i=n.begin;i<n.end;++i)if(Intersects(gap,faces[i],depth))return true;
        return false;
    }
public:
    explicit FaceIndex(std::vector<Face>& input) : faces(input) {}
    bool Blocked(const Gap& gap,float depth=1.05f) {
        // Most mesh parts have no candidate, so build lazily.
        if(faces.size()<64) {
            for(const auto& f:faces)if(Intersects(gap,f,depth))return true;
            return false;
        }
        if(nodes.empty())Build(0,faces.size());
        return Hit(0,gap,depth);
    }
};
// Only identical, facing jambs in the same elevation band are eligible.
// Verify the entire intervening prism against the actual model, not a
// centre ray and not the building's outer bounding box.
inline float Through(const Gap& a,const Gap& b,Gap& volume) noexcept {
    const auto d=b.center-a.center;
    const float depth=-.5f*Dot(d,a.normal);
    if(depth<=.475f || Dot(a.normal,b.normal)>-.999999f || std::abs(d.y)>.01f ||
       std::abs(Dot(Across(a.normal),d))>.01f || std::abs(a.height-b.height)>.01f ||
       std::abs(a.width-b.width)>.01f)return 0;
    volume={(a.center+b.center)*.5f,a.normal,(std::max)(a.width,b.width),(std::max)(a.height,b.height)};
    return depth;
}
inline void Connect(Profile& result,FaceIndex& spatial) {
    const auto& holes=result.holes;
    if(holes.size()<2)return;
    std::vector<std::size_t> order(holes.size());
    for(std::size_t i=0;i<order.size();++i)order[i]=i;
    std::sort(order.begin(),order.end(),[&](std::size_t a,std::size_t b){
        return holes[a].center.y<holes[b].center.y;
    });
    for(std::size_t i=0;i<order.size();++i) {
        const auto& a=holes[order[i]];
        for(auto j=i+1;j<order.size();++j) {
            const auto& b=holes[order[j]];
            if(b.center.y-a.center.y>.01f)break;
            Gap volume{};
            const float depth=Through(a,b,volume);
            if(depth>0.f && !spatial.Blocked(volume,depth))result.opposed.emplace_back(order[i],order[j]);
        }
    }
    // If several jambs project onto the same axis, join nearest first.
    std::sort(result.opposed.begin(),result.opposed.end(),[&](const auto& a,const auto& b) {
        const auto length=[&](const auto& p){return Distance2(holes[p.first].center,holes[p.second].center);};
        const auto x=length(a),y=length(b);
        return x==y ? a<b : x<y;
    });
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
// Exact certificate for axis-aligned surfaces within a single real
// mesh. An area ratio cannot prove coverage: overlapping triangles can
// otherwise obscure a hole. Normalize triangle winding, cancel interior
// diagonals and sweep the remaining signed edges. Unmatched oblique
// edges leave this optional proof unavailable. No coordinates are snapped.
class SurfaceProof {
    struct Line {float at,low,high;int sign;};
    struct PlaneData {
        std::map<std::array<float,4>,int> diagonal;
        std::vector<Line> edges;
        Rectangle box{};
        int normal=0;
        bool set=false;
        struct Polygon {const Face* face;int winding;};
        std::vector<Polygon> input;
        unsigned dimension=0;
        std::pair<float,float> Project(Vec3 p) const noexcept {
            return {dimension==0 ? p.y : p.x,dimension==2 ? p.y : p.z};
        }
        void Add(const Face& f,unsigned axis) {
            dimension=axis;
            const auto p=Project(f.a),q=Project(f.b),r=Project(f.c);
            const double area=(double(q.first)-p.first)*(double(r.second)-p.second)-
                              (double(q.second)-p.second)*(double(r.first)-p.first);
            if(!area)return;
            const int winding=area>0 ? 1 : -1;
            const int side=axis==1 ? -winding : winding;
            if(!set){box={p.first,p.second,p.first,p.second};normal=side;set=true;}
            if(normal!=side)normal=0;
            for(const auto& v:{p,q,r}) {
                box.u0=(std::min)(box.u0,v.first);box.v0=(std::min)(box.v0,v.second);
                box.u1=(std::max)(box.u1,v.first);box.v1=(std::max)(box.v1,v.second);
            }
            input.push_back({&f,winding});
        }
        void Trace() {
            if(input.empty())return;
            const auto edge=[&](auto s,auto t,int winding) {
                if(s.second==t.second)return;
                int sign=winding;
                if(t<s){std::swap(s,t);sign=-sign;}
                if(s.first==t.first)edges.push_back({s.first,s.second,t.second,sign});
                else {
                    const std::array<float,4> key{s.first,s.second,t.first,t.second};
                    if(!(diagonal[key]+=sign))diagonal.erase(key);
                }
            };
            for(const auto& item:input) {
                const auto p=Project(item.face->a),q=Project(item.face->b),r=Project(item.face->c);
                edge(p,q,item.winding);edge(q,r,item.winding);edge(r,p,item.winding);
            }
            input.clear();
            std::sort(edges.begin(),edges.end(),[](const Line& a,const Line& b){return a.at<b.at;});
        }
        bool Complete(const Rectangle& target,std::vector<Rectangle>* gaps=nullptr) {
            if(!set || !box.Covers(target))return false;
            Trace();
            if(!diagonal.empty() || edges.empty())return false;
            std::vector<float> cuts{target.v0,target.v1};
            for(const auto& e:edges)for(float y:{e.low,e.high})
                if(target.v0<y && y<target.v1)cuts.push_back(y);
            std::sort(cuts.begin(),cuts.end());
            cuts.erase(std::unique(cuts.begin(),cuts.end()),cuts.end());
            for(std::size_t i=1;i<cuts.size();++i) {
                const auto bottom=cuts[i-1],top=cuts[i];
                const auto hole=[&](float lo,float hi) {
                    if(!gaps)return false;
                    for(auto& r:*gaps)if(r.u0==lo && r.u1==hi && r.v1==bottom){r.v1=top;return true;}
                    gaps->push_back({lo,bottom,hi,top});return true;
                };
                float last=target.u0;int winding=0;
                for(const auto& e:edges) {
                    if(e.at>target.u1)break;
                    if(e.low>bottom || e.high<top)continue;
                    if(e.at>last && !winding && !hole(last,e.at))return false;
                    last=(std::max)(last,e.at);winding-=e.sign;
                }
                if(last<target.u1 && !winding && !hole(last,target.u1))return false;
            }
            return true;
        }
    };
    using Key=std::pair<unsigned,float>;
    std::map<Key,PlaneData> planes;
    bool Rim(unsigned axis,float a,float b,const Rectangle& r) {
        const float lo=(std::min)(a,b),hi=(std::max)(a,b);
        const unsigned first=axis==0 ? 1u : 0u,second=axis==2 ? 1u : 2u;
        const auto strip=[&](unsigned wall,unsigned other,float at,float bottom,float top) {
            const auto it=planes.find({wall,at});
            const Rectangle patch=axis<other ? Rectangle{lo,bottom,hi,top} : Rectangle{bottom,lo,top,hi};
            return it!=planes.end() && it->second.Complete(patch);
        };
        return strip(first,second,r.u0,r.v0,r.v1) && strip(first,second,r.u1,r.v0,r.v1) &&
               strip(second,first,r.v0,r.u0,r.u1) && strip(second,first,r.v1,r.u0,r.u1);
    }
    bool Closed(unsigned axis,float depth,const Rectangle& cut) {
        // A pane projected over a hole is insufficient. Require a real
        // sill, lintel and both jambs reaching the pane. An inset pane
        // within another frame recurses only on strictly smaller holes.
        for(auto it=planes.lower_bound({axis,depth-1.05f});it!=planes.end();++it) {
            const auto& key=it->first;
            if(key.first!=axis || key.second>depth+1.05f)break;
            if(key.second==depth)continue;
            std::vector<Rectangle> holes;
            if(!it->second.Complete(cut,&holes) || (holes.size()==1 && holes.front().Same(cut)))continue;
            if(!Rim(axis,depth,key.second,cut))continue;
            if(std::all_of(holes.begin(),holes.end(),[&](const Rectangle& r){return Closed(axis,key.second,r);}))return true;
        }
        return false;
    }
public:
    void Measure(const std::vector<Face>& faces,Profile& output) {
        for(const auto& f:faces) {
            const auto& a=f.a;const auto& b=f.b;const auto& c=f.c;
            if(a.x==b.x && a.x==c.x)planes[{0,a.x}].Add(f,0);
            else if(a.y==b.y && a.y==c.y)planes[{1,a.y}].Add(f,1);
            else if(a.z==b.z && a.z==c.z)planes[{2,a.z}].Add(f,2);
        }
        const auto candidate=[](const PlaneData& p) {
            return p.normal && p.box.u1-p.box.u0>=.9f && p.box.v1-p.box.v0>=.9f;
        };
        for(auto& item:planes) {
            const auto axis=item.first.first;const auto h=item.first.second;
            auto& a=item.second;
            if(!candidate(a))continue;
            if(axis==1) {
                if(a.Complete(a.box))output.slabs.push_back({a.box,h,a.normal>0});
                continue;
            }
            if(axis!=0 || a.normal>=0)continue;
            // Most planes belong to isolated details. Only build signed
            // edges after all four wall extents can geometrically meet.
            auto start=planes.find({2,a.box.v0}),end=planes.find({2,a.box.v1});
            if(start==planes.end() || end==planes.end())continue;
            auto& c=start->second;auto& d=end->second;
            if(!candidate(c) || !candidate(d) || c.normal>=0 || d.normal<=0 ||
               c.box.u0!=h || d.box.u0!=h || c.box.u1!=d.box.u1)continue;
            auto opposite=planes.find({0,c.box.u1});
            if(opposite==planes.end())continue;
            auto& b=opposite->second;
            if(!candidate(b) || b.normal<=0 || a.box.v0!=b.box.v0 || a.box.v1!=b.box.v1)continue;
            const auto low=(std::max)({a.box.u0,b.box.u0,c.box.v0,d.box.v0});
            const auto high=(std::min)({a.box.u1,b.box.u1,c.box.v1,d.box.v1});
            unsigned panes=0;
            const auto intact=[&](auto& wall) {
                auto& p=wall.second;
                std::vector<Rectangle> gaps;
                if(!p.Complete(p.box,&gaps))return false;
                for(const auto& r:gaps)if(!Closed(wall.first.first,wall.first.second,r))return false;
                panes+=static_cast<unsigned>(gaps.size());
                return true;
            };
            if(!intact(item) || !intact(*opposite) || !intact(*start) || !intact(*end))continue;
            // A closed solid box, pillar or stack is not evidence of a
            // room. Require fitted wall openings and independent caps.
            if(panes && high>low)
                output.courses.push_back({{h,a.box.v0,c.box.u1,a.box.v1},low,high,panes});
        }
    }
};

inline Profile Inspect(std::wstring_view key,const geo::PhysicalModel& model) {
    Profile result;
    std::vector<Face> faces;
    if(!Walk(model,result.bounds,faces))return {};
    const auto middle=(result.bounds.low+result.bounds.high)*.5f;
    const auto size=result.bounds.high-result.bounds.low;
    if(size.x>=1.6f && size.z>=1.6f)SurfaceProof{}.Measure(faces,result);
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
    FaceIndex spatial(faces);
    const auto byLow=[](const Edge& a,const Edge& b){return a.low<b.low;};
    const auto byAxis=[](const Edge& a,const Edge& b){return a.at<b.at;};
    const auto after=[](const std::vector<Edge>& edges,float position) {
        return std::lower_bound(edges.begin(),edges.end(),position,
                                [](const Edge& e,float p){return e.at<p;});
    };
    for(auto& pair:planes) {
        auto& wall=pair.second;
        if(wall.left.empty() || wall.right.empty() || wall.top.empty())continue;
        std::sort(wall.right.begin(),wall.right.end(),byAxis);
        std::sort(wall.top.begin(),wall.top.end(),byLow);
        std::sort(wall.bottom.begin(),wall.bottom.end(),byLow);
        auto lintels=wall.top,sills=wall.bottom;
        std::sort(lintels.begin(),lintels.end(),byAxis);
        std::sort(sills.begin(),sills.end(),byAxis);
        const Vec3 n=wall.normal,u=Across(n);
        // Restrict by the physical width and height of a testable opening,
        // never by the number or position of an earlier candidate.
        for(const auto& l:wall.left)for(auto it=after(wall.right,l.at+.25f);it!=wall.right.end();++it) {
            const auto& r=*it;
            const float x=r.at-l.at;
            if(x>12.f)break;
            const float start=(std::max)(l.low,r.low),end=(std::min)(l.high,r.high);
            if(x<.26f || end-start<.24f)continue;
            for(auto cap=after(lintels,start+.23f);cap!=lintels.end();++cap) {
                const float high=cap->at;
                if(high>end+.025f)break;
                if(high<start+.24f || cap->low>l.at+.025f || cap->high<=l.at+.025f ||
                   (cap->high<r.at-.025f && !Spans(wall.top,high,l.at,r.at)))continue;
                float low=start;
                bool sill=false;
                for(auto base=after(sills,(std::max)(start-.025f,high-8.01f));base!=sills.end();++base) {
                    if(base->at>high-.24f)break;
                    if(base->low>l.at+.025f || base->high<=l.at+.025f ||
                       (base->high<r.at-.025f && !Spans(wall.bottom,base->at,l.at,r.at)))continue;
                    low=base->at;sill=true;
                }
                const float y=high-low;
                const bool toFloor=y>=1.62f && low-result.bounds.low.y<.12f && std::fabs(l.low-r.low)<.03f;
                if(!(y>=.24f && y<=8.f) || (!toFloor && !sill))continue;
                Gap g{u*((l.at+r.at)*.5f)+n*wall.depth+Up((low+high)*.5f),n,x,y};
                if(Dot(g.center-middle,n)<-.015f)g.normal=n*(-1.f);
                if(spatial.Blocked(g))continue;
                // The inner and outer edge of a thick wall are one inlet.
                bool duplicate=false;
                for(const auto& old:result.holes) {
                    const auto d=old.center-g.center;
                    if(std::fabs(Dot(old.normal,n))>.997f && std::fabs(Dot(d,n))<.95f &&
                       std::fabs(Dot(d,u))<.08f && std::fabs(d.y)<.08f) {duplicate=true;break;}
                }
                if(!duplicate)result.holes.push_back(g);
            }
        }
    }
    Connect(result,spatial);
    if(result.holes.size()>1) {
        const auto limits=std::minmax_element(result.holes.begin(),result.holes.end(),[](const Gap& a,const Gap& b) {
            return a.center.y<b.center.y;
        });
        if(limits.second->center.y-limits.first->center.y>=.9f)ramps::Measure(faces,result.ramps);
    }
    return result;
}
}  // namespace crew::buildingair::geometry
