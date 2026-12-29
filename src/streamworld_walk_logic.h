// The props probe's walk (`probe swprops walk=N`, docs/notes/streamworld-props.md §7), pure part: which outlined props the
// soldiers are sent across, where they start and end, and how deep a point of a path is in an outline. Horizontal
// (x, z), scene metres. tools/streamworld_props_check.cpp checks it off the game.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace crew::swwalk {
struct Point { double x=0.0,z=0.0; };
// A prop's outline seen from above: its convex hull, counter-clockwise (x right, z up), its box.
struct Outline { std::vector<Point> hull; double box[4]{}; };   // box: x0, z0, x1, z1

// The path is judged against the outline drawn in by this much: the outline is the box of all a template shows, its
// eaves and signs over the pavement with it, and the grid router goes by the walls (the map's ray).
constexpr double kInset=1.0;
constexpr double kShortest=6.0,kLongest=60.0;   // m: the footprints crossed (a trunk is no detour, a mall no short one)
constexpr double kRoom=5.0;                     // m of open ground asked all round it (else it is a row of houses)
constexpr double kStandOff=3.0;                 // m past the order's reach (NpcOrderReach) from the outline to where a walker starts
                                                // and ends: one that stopped in front of the prop has not arrived
constexpr double kEndRoom=1.0;                  // m such an end keeps from every other prop
constexpr double kPlayerRoom=15.0;              // m: nearer the player a soldier joins their squad

inline double Cross(Point o,Point a,Point b) noexcept { return (a.x-o.x)*(b.z-o.z)-(a.z-o.z)*(b.x-o.x); }
inline Outline OutlineOf(std::vector<Point> p) {
    Outline out;
    if(p.empty())return out;
    out.box[0]=out.box[2]=p[0].x;out.box[1]=out.box[3]=p[0].z;
    for(const Point& q:p) {
        out.box[0]=(std::min)(out.box[0],q.x);out.box[1]=(std::min)(out.box[1],q.z);
        out.box[2]=(std::max)(out.box[2],q.x);out.box[3]=(std::max)(out.box[3],q.z);
    }
    std::sort(p.begin(),p.end(),[](Point a,Point b){return a.x<b.x || (a.x==b.x && a.z<b.z);});
    std::vector<Point> h(2*p.size()+1);
    std::size_t k=0;
    for(std::size_t i=0;i<p.size();++i){while(k>=2 && Cross(h[k-2],h[k-1],p[i])<=0.0)--k;h[k++]=p[i];}
    for(std::size_t i=p.size()-1,t=k+1;i-->0;){while(k>=t && Cross(h[k-2],h[k-1],p[i])<=0.0)--k;h[k++]=p[i];}
    h.resize(k>1 ? k-1 : 0);
    if(h.size()>=3)out.hull=std::move(h);
    return out;
}
// How far inside the outline a point is (m to its nearest side); negative outside.
inline double Depth(const Outline& o,Point p) noexcept {
    if(o.hull.size()<3)return -1e30;
    double least=1e30;
    for(std::size_t i=0;i<o.hull.size();++i) {
        const Point a=o.hull[i],b=o.hull[(i+1)%o.hull.size()];
        const double len=std::hypot(b.x-a.x,b.z-a.z);
        if(len>1e-6)least=(std::min)(least,Cross(a,b,p)/len);
    }
    return least;
}
// The deepest point of the leg a-b (every half metre of it at most apart, both ends) with some of the prop over it: `over(p, u)`
// is asked, u of the way along the leg, only of a point past kInset. The outline is convex: the yard of an L is in it, open.
template<class Over> double LegDepth(const Outline& o,Point a,Point b,Over&& over) {
    const double len=std::hypot(b.x-a.x,b.z-a.z);
    const int n=(std::min)(4096,(std::max)(1,static_cast<int>(std::ceil(len*2.0))));
    double most=-1e30;
    for(int i=0;i<=n;++i) {
        const double u=static_cast<double>(i)/n;
        const Point p{a.x+(b.x-a.x)*u,a.z+(b.z-a.z)*u};
        const double d=Depth(o,p);
        if(d>most && (d<=kInset || over(p,u)))most=d;
    }
    return most;
}
struct Crossing { std::size_t prop=0; Point a,b; };
// Up to `most` props to cross, the nearest to the player first, their two ends on either side of the outline's middle
// across its shorter way, `reach` m and kStandOff off it. None beside another prop: there the way round is another prop's too.
inline std::vector<Crossing> Plan(const std::vector<Outline>& all,Point from,int most,double reach) {
    const double off=reach+kStandOff;
    const auto clear=[&all](Point p) {
        for(const Outline& o:all)
            if(o.hull.size()>=3 && p.x>o.box[0]-kEndRoom && p.x<o.box[2]+kEndRoom && p.z>o.box[1]-kEndRoom && p.z<o.box[3]+kEndRoom)
                return false;
        return true;
    };
    std::vector<std::pair<double,Crossing>> found;
    for(std::size_t i=0;i<all.size();++i) {
        const Outline& o=all[i];
        if(o.hull.size()<3)continue;
        const double w=o.box[2]-o.box[0],d=o.box[3]-o.box[1];
        if((std::min)(w,d)<kShortest || (std::max)(w,d)>kLongest)continue;
        bool open=true;
        for(std::size_t j=0;j<all.size() && open;++j)
            open=j==i || all[j].hull.size()<3 || all[j].box[0]>o.box[2]+kRoom || all[j].box[2]<o.box[0]-kRoom ||
                 all[j].box[1]>o.box[3]+kRoom || all[j].box[3]<o.box[1]-kRoom;
        if(!open)continue;
        const Point m{(o.box[0]+o.box[2])*0.5,(o.box[1]+o.box[3])*0.5};
        Crossing c;
        c.prop=i;
        if(w<=d){c.a={o.box[0]-off,m.z};c.b={o.box[2]+off,m.z};}
        else {c.a={m.x,o.box[1]-off};c.b={m.x,o.box[3]+off};}
        if(!clear(c.a) || !clear(c.b))continue;
        const auto away=[&from](Point p){return std::hypot(p.x-from.x,p.z-from.z);};
        if(away(c.a)<kPlayerRoom || away(c.b)<kPlayerRoom)continue;
        found.push_back({away(m),c});
    }
    std::sort(found.begin(),found.end(),[](const auto& x,const auto& y){return x.first<y.first;});
    std::vector<Crossing> out;
    for(const auto& f:found)if(static_cast<int>(out.size())<most)out.push_back(f.second);
    return out;
}
}  // namespace crew::swwalk
