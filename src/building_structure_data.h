#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <iterator>
#include <utility>
#include <vector>

namespace buildingdata {
struct Part { float lo[3],hi[3],centre[3],mass; std::uint32_t anchored; };
struct Point { float x,z; };
// DSTR v10 contact kinds (docs/destruct-format.md). A bearing contact carries the upper part's weight down to the
// lower one; a side contact only touches. An attachment hangs a visual part without a solid contact on the nearest
// solid part not above it: no support polygon (first=count=0) and no area.
enum ContactKind : std::uint32_t { kSideContact=0,kACarriesB=1,kBCarriesA=2,kAttached=3 };
struct Contact { std::uint32_t a,b; float spot[3]; std::uint32_t first,count,kind; float area; };
struct Anchor { std::uint32_t part; float spot[3]; };
struct Model {
    std::vector<Part> parts;
    std::vector<Contact> links;
    std::vector<Point> supports;
    std::vector<Anchor> anchors;
    std::vector<std::uint16_t> sourceModes;   // MAPO [type,subtype], before native physics registration
    std::vector<std::uint8_t> visualOnly;
    bool VisualOnly(std::size_t k) const noexcept { return k<visualOnly.size() && visualOnly[k]!=0; }
};
inline bool Independent(std::uint16_t mode) noexcept {
    const unsigned type=mode&255u,subtype=mode>>8u;
    return type==3 || (type>1 && (subtype==1 || subtype==2));
}
inline std::uint16_t BodyMode(std::uint16_t authored,bool enabled) noexcept {
    return enabled && !Independent(authored) ? std::uint16_t{0x0102} : authored;
}
struct Placement { std::uint32_t record,model; float pos[3],rot[3]; }; // MAPB world position and Euler degrees
static_assert(sizeof(Part)==44 && sizeof(Contact)==36 && sizeof(Point)==8 && sizeof(Anchor)==16 &&
              sizeof(Placement)==32,"DSTR building layout");

struct Catalog {
    std::vector<Model> models;
    std::vector<Placement> placements;
    const Model* Find(std::uint32_t record) const noexcept {
        const auto it=std::lower_bound(placements.begin(),placements.end(),record,
            [](const Placement& p,std::uint32_t key){return p.record<key;});
        return it!=placements.end() && it->record==record ? &models[it->model] : nullptr;
    }
};

class Reader {
    const unsigned char* cursor;
    std::size_t left;
public:
    Reader(const unsigned char* p,std::size_t n) : cursor(p),left(n) {}
    bool Number(std::uint32_t& x) {
        if(left<4)return false;
        std::memcpy(&x,cursor,4);cursor+=4;left-=4;return true;
    }
    template<class T> bool Array(std::vector<T>& out,std::uint32_t n) {
        if(n>left/sizeof(T))return false;
        const auto bytes=n*sizeof(T);
        out.resize(n);
        if(bytes)std::memcpy(out.data(),cursor,bytes);
        cursor+=bytes;left-=bytes;return true;
    }
    std::size_t Remaining() const noexcept {return left;}
};

inline bool Parse(const unsigned char* data,std::size_t bytes,Catalog& out) {
    Reader r(data,bytes);
    Catalog parsed;
    std::uint32_t records=0,models=0;
    if(!r.Number(records) || !r.Number(models) || !models || models>records ||
       !r.Array(parsed.placements,records) || models>r.Remaining()/8)return false;
    std::uint32_t previous=0;
    for(std::size_t i=0;i<records;++i) {
        const auto& p=parsed.placements[i];
        if(p.model>=models || (i && previous>=p.record))return false;
        for(float v:p.pos)if(!std::isfinite(v))return false;
        for(float v:p.rot)if(!std::isfinite(v))return false;
        previous=p.record;
    }
    parsed.models.resize(models);
    for(auto& m:parsed.models) {
        std::uint32_t np=0,nc=0,ns=0,na=0;
        if(!r.Number(np) || !r.Number(nc) || !r.Number(ns) || !r.Number(na) || np<2 || np>4096 ||
           nc>np*(np-1)/2 || na>81*np || !r.Array(m.parts,np) || !r.Array(m.links,nc) ||
           !r.Array(m.supports,ns) || !r.Array(m.anchors,na))return false;
        m.sourceModes.reserve(np);
        m.visualOnly.reserve(np);
        for(auto& p:m.parts) {
            const bool visual=(p.anchored&2u)!=0;
            if(!std::isfinite(p.mass) || (visual ? p.mass!=0 : p.mass<=0) ||
               (p.anchored&0xff0000fcu) || (p.anchored&3u)==3u)return false;
            const auto mode=static_cast<std::uint16_t>(p.anchored>>8);
            if((mode&255u)>3)return false;
            m.sourceModes.push_back(mode);
            m.visualOnly.push_back(static_cast<std::uint8_t>(visual));
            p.anchored&=1u;
            for(int k=0;k<3;++k)
                if(!std::isfinite(p.lo[k]) || !std::isfinite(p.hi[k]) || !std::isfinite(p.centre[k]) ||
                   p.centre[k]<p.lo[k] || p.centre[k]>p.hi[k])return false;
        }
        for(const auto& l:m.links) {
            if(l.a>=l.b || l.b>=np || l.kind>kAttached || !std::isfinite(l.area))return false;
            for(float v:l.spot)if(!std::isfinite(v))return false;
            if(l.kind==kAttached) {
                if(l.first || l.count || l.area!=0 || m.visualOnly[l.a]==m.visualOnly[l.b])return false;
            } else if(l.count<3 || l.first>ns || l.count>ns-l.first || !(l.area>=0))return false;
        }
        for(const Point p:m.supports)if(!std::isfinite(p.x) || !std::isfinite(p.z))return false;
        std::uint32_t lastAnchorPart=0;
        for(const auto& anchor:m.anchors){
            if(anchor.part>=np || !m.parts[anchor.part].anchored || anchor.part<lastAnchorPart)return false;
            lastAnchorPart=anchor.part;
            for(int k=0;k<3;++k)
                if(!std::isfinite(anchor.spot[k]) || anchor.spot[k]<m.parts[anchor.part].lo[k] ||
                   anchor.spot[k]>m.parts[anchor.part].hi[k])return false;
        }
    }
    if(r.Remaining())return false;
    out=std::move(parsed);
    return true;
}

struct Fragment {
    std::vector<std::uint32_t> parts;
    float centre[3]{},pivot[3]{};
    bool tips=false;
};

inline double Turn(Point a,Point b,Point c) {
    return static_cast<double>(b.x-a.x)*(c.z-a.z)-static_cast<double>(b.z-a.z)*(c.x-a.x);
}

inline bool OutsideSupport(std::vector<Point>& points,Point centre,Point& pivot) {
    std::sort(points.begin(),points.end(),[](Point a,Point b){return a.x==b.x ? a.z<b.z : a.x<b.x;});
    points.erase(std::unique(points.begin(),points.end(),[](Point a,Point b){return a.x==b.x && a.z==b.z;}),points.end());
    if(points.empty())return false;
    std::vector<Point> hull;
    auto append=[&](Point p,std::size_t floor){
        while(hull.size()>=floor+2 && Turn(hull[hull.size()-2],hull.back(),p)<=0)hull.pop_back();
        hull.push_back(p);
    };
    for(Point p:points)append(p,0);
    const auto boundary=hull.size()-1;
    for(auto it=std::next(points.rbegin());it!=points.rend();++it)append(*it,boundary);
    if(hull.size()>1)hull.pop_back();
    bool inside=hull.size()>=3;
    double nearest=std::numeric_limits<double>::max();
    for(std::size_t i=0;i<hull.size();++i) {
        const Point a=hull[i],b=hull[(i+1)%hull.size()];
        inside=inside && Turn(a,b,centre)>=-1e-6;
        const double x=b.x-a.x,z=b.z-a.z,den=x*x+z*z;
        const double t=den ? std::clamp(((centre.x-a.x)*x+(centre.z-a.z)*z)/den,0.,1.) : 0.;
        const double px=a.x+t*x,pz=a.z+t*z,dx=px-centre.x,dz=pz-centre.z;
        if(dx*dx+dz*dz<nearest){nearest=dx*dx+dz*dz;pivot={static_cast<float>(px),static_cast<float>(pz)};}
    }
    return !inside && nearest>1e-8;
}

// An edit to the terrain can remove support without touching a building part. Compare before and after
// on the same surviving component: a change under one wing must not release a different suspended prop.
inline std::vector<Fragment> AnchorFractures(const Model& model,const std::vector<std::uint8_t>& active,
        const std::vector<std::uint8_t>& previousSupport,const std::vector<std::uint8_t>& currentSupport) {
    const auto n=model.parts.size();
    if(active.size()!=n || previousSupport.size()!=model.anchors.size() ||
       currentSupport.size()!=previousSupport.size())return {};
    std::vector<std::vector<std::uint32_t>> adjacent(n),anchors(n);
    for(const auto& e:model.links)if(!model.VisualOnly(e.a) && !model.VisualOnly(e.b)){
        adjacent[e.a].push_back(e.b);adjacent[e.b].push_back(e.a);
    }
    for(std::uint32_t i=0;i<model.anchors.size();++i)anchors[model.anchors[i].part].push_back(i);
    std::vector<std::uint8_t> visited(n);
    std::vector<Fragment> released;
    for(std::uint32_t start=0;start<n;++start){
        if(!active[start] || visited[start] || model.VisualOnly(start))continue;
        Fragment group;group.parts.push_back(start);visited[start]=1;
        std::vector<Point> before,after;
        bool lost=false;
        float mass=0,groundY=-std::numeric_limits<float>::max();
        for(std::size_t at=0;at<group.parts.size();++at){
            const auto id=group.parts[at];const auto& part=model.parts[id];
            mass+=part.mass;
            for(int k=0;k<3;++k)group.centre[k]+=part.centre[k]*part.mass;
            for(auto j:anchors[id]){
                const float* p=model.anchors[j].spot;
                if(previousSupport[j])before.push_back({p[0],p[2]});
                if(currentSupport[j]){after.push_back({p[0],p[2]});groundY=std::max(groundY,p[1]);}
                lost=lost || (previousSupport[j] && !currentSupport[j]);
            }
            for(auto next:adjacent[id])if(active[next] && !visited[next]){
                group.parts.push_back(next);visited[next]=1;
            }
        }
        if(!lost)continue;
        for(float& v:group.centre)v/=mass;
        std::copy_n(group.centre,3,group.pivot);
        if(!after.empty()){
            Point centre{group.centre[0],group.centre[2]},pivot{};
            if(OutsideSupport(before,centre,pivot) || !OutsideSupport(after,centre,pivot))continue;
            group.pivot[0]=pivot.x;group.pivot[1]=groundY;group.pivot[2]=pivot.z;
            group.tips=true;
        }
        released.push_back(std::move(group));
    }
    return released;
}

// An intact decorative group can be suspended above the occupied grid. Only a group
// which has just lost contact with the damaged part or its released load is detached.
// Lower pieces remain in place while an overhanging upper group pivots off them.
inline std::vector<Fragment> Fracture(const Model& model,const std::vector<std::uint8_t>& active,
                                      std::uint32_t removed) {
    const auto n=model.parts.size();
    if(removed>=n || active.size()!=n || model.VisualOnly(removed))return {};
    std::vector<std::vector<std::size_t>> edges(n);
    for(std::size_t k=0;k<model.links.size();++k){
        const auto& link=model.links[k];
        if(!model.VisualOnly(link.a) && !model.VisualOnly(link.b)){
            edges[link.a].push_back(k);edges[link.b].push_back(k);
        }
    }
    std::vector<std::uint8_t> assigned(n),visited(n);
    std::vector<Fragment> out;
    const float cut=model.parts[removed].centre[1];
    // pass 0: completely unanchored disconnected components;
    // pass 1: unanchored overhanging upper components above `cut` (anchored parts such as tall staircases act as
    //         lower support contacts rather than aborting the tipping check);
    // pass 2: any remaining unanchored component whose COM lies outside its remaining anchored supports (prevents
    //         a single staircase or narrow column from holding up an entire building).
    for(int pass=0;pass<3;++pass) {
        std::fill(visited.begin(),visited.end(),std::uint8_t{0});
        const auto eligible=[&](std::uint32_t i) {
            if(i==removed || !active[i] || assigned[i] || model.VisualOnly(i))return false;
            if(pass==0)return true;
            if(model.parts[i].anchored!=0)return false;
            return pass==2 || model.parts[i].centre[1]>cut;
        };
        for(std::uint32_t start=0;start<n;++start) {
            if(!eligible(start) || visited[start])continue;
            Fragment group;group.parts.push_back(start);visited[start]=1;
            bool anchored=false,affected=false,contact=false;
            float mass=0,pivotY=0;
            std::vector<Point> supports;
            for(std::size_t at=0;at<group.parts.size();++at) {
                const auto i=group.parts[at];const auto& p=model.parts[i];
                anchored=anchored || p.anchored!=0;mass+=p.mass;
                for(int d=0;d<3;++d)group.centre[d]+=p.mass*p.centre[d];
                for(auto k:edges[i]) {
                    const auto& l=model.links[k];const auto j=l.a==i ? l.b : l.a;
                    if(j==removed || assigned[j]){affected=true;continue;}
                    if(!active[j])continue;
                    if(eligible(j)) {
                        if(!visited[j]){visited[j]=1;group.parts.push_back(j);}
                    } else if(pass) {
                        pivotY=contact ? (std::max)(pivotY,l.spot[1]) : l.spot[1];
                        contact=true;
                        supports.insert(supports.end(),model.supports.begin()+l.first,
                                        model.supports.begin()+l.first+l.count);
                    }
                }
            }
            if(anchored || !affected)continue;
            for(int d=0;d<3;++d)group.centre[d]/=mass;
            std::copy_n(group.centre,3,group.pivot);
            if(contact){
                Point pivot{};
                group.tips=OutsideSupport(supports,{group.centre[0],group.centre[2]},pivot);
                if(!group.tips)continue;
                group.pivot[0]=pivot.x;group.pivot[1]=pivotY;group.pivot[2]=pivot.z;
            }
            for(auto i:group.parts)assigned[i]=1;
            out.push_back(std::move(group));
        }
    }
    return out;
}
} // namespace buildingdata
