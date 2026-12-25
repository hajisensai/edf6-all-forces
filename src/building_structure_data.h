#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <iterator>
#include <utility>
#include <vector>

namespace buildingdata {
struct Part { float lo[3],hi[3],centre[3],mass; std::uint32_t anchored; };
struct Point { float x,z; };
// DSTR v10 contact kinds (docs/notes/destruct-format.md). A bearing contact carries the upper part's weight down to the
// lower one; a side contact only touches. An attachment hangs a visual part without a solid contact on the nearest
// solid part not above it: no support polygon (first=count=0) and no area.
enum ContactKind : std::uint32_t { kSideContact=0,kACarriesB=1,kBCarriesA=2,kAttached=3 };
// Runtime only. Two loose fittings can fall together, but cannot prop one another up.
constexpr std::uint32_t kFixtureBond=4;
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
// Preload_Structure (ctor 0x157580) keeps three draw groups: +0x240 for MAPO type 1, +0x180 for type 3, +0xC0 for the
// rest. 0x158D40 files each record's mesh in the group its descriptor's byte 0 names while 0x156E40 builds the records
// (the record keeps only an index into that group, rec+0x118), and every later lookup, 0x1594E0 (the body hit 0x142E70,
// the release 0x1432E0, the wreck pieces 0x1422C0, CrashModel 0x141AB0), picks the group from the byte as it reads
// then. docs/re/building-collapse-re.md §1.1.
enum class DrawGroup { kRest, kType3, kType1 };
inline DrawGroup DrawGroupOf(std::uint16_t mode) noexcept {
    const unsigned type=mode&255u;
    return type==1 ? DrawGroup::kType1 : type==3 ? DrawGroup::kType3 : DrawGroup::kRest;
}
// What the shared MAPO descriptor holds while one placement's Preload_Structure is built, and after:
//  kRecords  0x157686..0x15797A: the records are partitioned (and their draw slots filed) in the body mode;
//  kLayers   0x15797A..0x158797: 0x157B70 picks each body's collision layer from the byte (type 2/3: layer 20,
//            which insects' Cling layers do not touch, #113), so the authored mode;
//  kBuilt    from 0x158797 on (the groups are registered): the body mode again, the one the records were filed under,
//            for every lookup for the rest of the placement's life. A record filed in +0xC0 but looked up in +0x240
//            reads an empty group: EDF.dll+0x170B62 (rec+0x118 into a null group+0x78).
enum class PreloadPhase { kRecords, kLayers, kBuilt };
inline std::uint16_t PreloadMode(std::uint16_t authored,bool separate,PreloadPhase phase) noexcept {
    return phase==PreloadPhase::kLayers ? authored : BodyMode(authored,separate);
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

// A shared-body MAPO 2/0 fitting can have its own HKT. On the Kasenjiki apartments the 1 m cells connect
// upper windows to pipes and doors on the ground floor (#123). They are fixtures of the original type-0
// shell, not piers. Keep their mass, collision, part ids and native shatter, with load flowing to that shell.
// Do this once per validated template, before the ground index and the per-placement state are built.
inline void BindMountedFixtures(Model& m) {
    const auto n=m.parts.size();
    const auto shell=[&](std::uint32_t i){return !m.VisualOnly(i) && (m.sourceModes[i]&255u)==0;};
    std::vector<std::uint8_t> mounted(n);
    for(const auto& l:m.links) {
        if(m.VisualOnly(l.a) || m.VisualOnly(l.b))continue;
        if(shell(l.a) && m.sourceModes[l.b]==2)mounted[l.b]=1;
        if(shell(l.b) && m.sourceModes[l.a]==2)mounted[l.a]=1;
    }
    if(std::find(mounted.begin(),mounted.end(),1)==mounted.end())return;

    // A type 2/0 body can also be a real structural member. Require an intact bearing path for every other
    // solid without using any proposed fixture, so this change cannot detach part of an undamaged building.
    std::vector<std::vector<std::uint32_t>> up(n);
    for(const auto& l:m.links) {
        if(mounted[l.a] || mounted[l.b] || m.VisualOnly(l.a) || m.VisualOnly(l.b))continue;
        if(l.kind==kACarriesB)up[l.a].push_back(l.b);
        if(l.kind==kBCarriesA)up[l.b].push_back(l.a);
    }
    std::vector<std::uint8_t> reached(n);
    std::vector<std::uint32_t> queue;
    for(std::uint32_t i=0;i<n;++i)if(m.parts[i].anchored && !mounted[i]){reached[i]=1;queue.push_back(i);}
    for(std::size_t j=0;j<queue.size();++j)for(auto i:up[queue[j]])if(!reached[i]) {
        reached[i]=1;queue.push_back(i);
    }
    for(std::size_t i=0;i<n;++i)if(!mounted[i] && !m.VisualOnly(i) && !reached[i])return;

    for(std::size_t i=0;i<n;++i)if(mounted[i])m.parts[i].anchored=0;
    m.anchors.erase(std::remove_if(m.anchors.begin(),m.anchors.end(),
        [&](const Anchor& a){return mounted[a.part]!=0;}),m.anchors.end());
    for(auto& l:m.links) {
        if((!mounted[l.a] && !mounted[l.b]) || m.VisualOnly(l.a) || m.VisualOnly(l.b))continue;
        if(shell(l.a))l.kind=kACarriesB;
        else if(shell(l.b))l.kind=kBCarriesA;
        else l.kind=kFixtureBond;
    }
}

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

// One model as DSTR v10 stores it (docs/notes/destruct-format.md): u32 parts, contacts, support points, anchors, then
// the four arrays. Also the streamed props' structure (streamworld_props_logic.h: a template's own model).
inline bool ParseModel(Reader& r,Model& m) {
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
    BindMountedFixtures(m);
    return true;
}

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
    for(auto& m:parsed.models)if(!ParseModel(r,m))return false;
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
    double nearest=(std::numeric_limits<double>::max)();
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
    for(const auto& e:model.links)if(e.kind!=kFixtureBond && !model.VisualOnly(e.a) && !model.VisualOnly(e.b)){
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
        float mass=0,groundY=-(std::numeric_limits<float>::max)();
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

// ---- Global support (DSTR v10 contact kinds) ----
// Whether a building still stands is decided for the whole building at once, never only next to the part just
// removed: every removal path ends in one call of Unsupported, so a missed check cannot leave a floating storey.
//  - A part stands when it is reached from a part on the ground along bearing contacts, carrier to carried.
//  - A component that is not reached may hang on standing parts by side contacts: they resist a bending moment of
//    weight x (horizontal lever + 1 m) up to sideStrength per m^2 of their area (the +1 m is the shear the contact
//    carries when the lever is nil). Weights are the DSTR part weights (occupied voxel volume, m^3).
//  - A reached cluster that is carried only by ground parts (everything standing above the ground floor) tips when
//    its mass centre leaves the polygon of the bearing contacts it still has, unless the intact building already
//    had it there (an authored overhang) or its side contacts hold the moment.
//  - A part on the ground stands on it while any of its ground samples is still there (`ground`, per model anchor;
//    empty: all of them); a dug out part with nothing carrying it falls like any other.
//  - `broken` (per model link, empty: none) are bearing contacts crushed by an impact (ImpactLoad).
// Visual parts follow their solid supports elsewhere (building_visual_contacts.h); they never carry or hold.
struct SupportRules { float sideStrength=8.f; };

inline bool Bearing(const Contact& l) noexcept { return l.kind==kACarriesB || l.kind==kBCarriesA; }
inline std::uint32_t Carrier(const Contact& l) noexcept { return l.kind==kACarriesB ? l.a : l.b; }
inline std::uint32_t Carried(const Contact& l) noexcept { return l.kind==kACarriesB ? l.b : l.a; }

// Solid parts that rest on the ground now.
inline std::vector<std::uint8_t> Grounded(const Model& model,const std::vector<std::uint8_t>& ground) {
    const auto n=model.parts.size();
    std::vector<std::uint8_t> out(n);
    for(std::size_t i=0;i<n;++i)out[i]=static_cast<std::uint8_t>(model.parts[i].anchored!=0 && !model.VisualOnly(i));
    if(ground.size()!=model.anchors.size())return out;
    std::vector<std::uint8_t> listed(n),kept(n);
    for(std::size_t j=0;j<model.anchors.size();++j) {
        listed[model.anchors[j].part]=1;
        if(ground[j])kept[model.anchors[j].part]=1;
    }
    for(std::size_t i=0;i<n;++i)if(listed[i] && !kept[i])out[i]=0;
    return out;
}

namespace detail {
struct SolidGraph {
    std::vector<std::vector<std::uint32_t>> edges;   // link indices between two solid parts, per part
    std::vector<std::uint8_t> solid;                 // active and not visual
    SolidGraph(const Model& model,const std::vector<std::uint8_t>& active,const std::vector<std::uint8_t>& broken)
        : edges(model.parts.size()),solid(model.parts.size()) {
        for(std::size_t i=0;i<solid.size();++i)solid[i]=static_cast<std::uint8_t>(active[i] && !model.VisualOnly(i));
        const bool cut=broken.size()==model.links.size();
        for(std::uint32_t k=0;k<model.links.size();++k) {
            const auto& l=model.links[k];
            if(l.kind==kAttached || model.VisualOnly(l.a) || model.VisualOnly(l.b) || (cut && broken[k]))continue;
            edges[l.a].push_back(k);edges[l.b].push_back(k);
        }
    }
};
inline void AddPatch(const Model& model,const Contact& l,std::vector<Point>& out) {
    if(l.first<=model.supports.size() && l.count<=model.supports.size()-l.first)
        out.insert(out.end(),model.supports.begin()+l.first,model.supports.begin()+l.first+l.count);
}
// Side contacts between a component and standing parts: total area and its area-weighted centre.
struct SideHold {
    double area=0,x=0,z=0;
    void Add(const Contact& l) {
        const double a=(std::max)(0.f,l.area);
        area+=a;x+=a*l.spot[0];z+=a*l.spot[2];
    }
    bool Holds(double weight,const float (&centre)[3],float strength) const {
        if(!(area>0) || !(strength>0))return false;
        const double dx=x/area-centre[0],dz=z/area-centre[2];
        return weight*(std::sqrt(dx*dx+dz*dz)+1.0)<=static_cast<double>(strength)*area;
    }
};
} // namespace detail

inline std::vector<Fragment> Unsupported(const Model& model,const std::vector<std::uint8_t>& active,const SupportRules& rules,
                                         const std::vector<std::uint8_t>& broken={},
                                         const std::vector<std::uint8_t>& ground={}) {
    const auto n=model.parts.size();
    if(active.size()!=n)return {};
    const detail::SolidGraph g(model,active,broken);
    const auto grounded=Grounded(model,ground);
    std::vector<std::uint8_t> standing(n);
    std::vector<std::uint32_t> queue;
    for(std::uint32_t i=0;i<n;++i)if(g.solid[i] && grounded[i]){standing[i]=1;queue.push_back(i);}
    for(std::size_t q=0;q<queue.size();++q) {
        const auto i=queue[q];
        for(auto k:g.edges[i]) {
            const auto& l=model.links[k];
            if(!Bearing(l) || Carrier(l)!=i)continue;
            const auto j=Carried(l);
            if(g.solid[j] && !standing[j]){standing[j]=1;queue.push_back(j);}
        }
    }
    std::vector<Fragment> out;
    // Components nothing carries: held by side contacts or released.
    std::vector<std::uint8_t> seen(n);
    for(std::uint32_t start=0;start<n;++start) {
        if(!g.solid[start] || standing[start] || seen[start])continue;
        Fragment group;group.parts.push_back(start);seen[start]=1;
        double weight=0;
        detail::SideHold hold;
        std::vector<Point> contacts;
        float contactY=-(std::numeric_limits<float>::max)();
        for(std::size_t at=0;at<group.parts.size();++at) {
            const auto i=group.parts[at];const auto& p=model.parts[i];
            weight+=p.mass;
            for(int d=0;d<3;++d)group.centre[d]+=p.mass*p.centre[d];
            for(auto k:g.edges[i]) {
                const auto& l=model.links[k];const auto j=l.a==i ? l.b : l.a;
                if(!g.solid[j])continue;
                if(!standing[j]){if(!seen[j]){seen[j]=1;group.parts.push_back(j);}continue;}
                if(l.kind!=kSideContact)continue;   // only structural side contacts can hold the group
                hold.Add(l);
                detail::AddPatch(model,l,contacts);
                contactY=(std::max)(contactY,l.spot[1]);
            }
        }
        for(float& v:group.centre)v=static_cast<float>(v/weight);
        if(hold.Holds(weight,group.centre,rules.sideStrength))continue;
        std::copy_n(group.centre,3,group.pivot);
        Point pivot{};
        if(!contacts.empty() && OutsideSupport(contacts,{group.centre[0],group.centre[2]},pivot)) {
            group.tips=true;group.pivot[0]=pivot.x;group.pivot[1]=contactY;group.pivot[2]=pivot.z;
        }
        std::sort(group.parts.begin(),group.parts.end());
        out.push_back(std::move(group));
    }
    // Clusters carried by the ground parts alone: their balance on what still carries them.
    std::fill(seen.begin(),seen.end(),std::uint8_t{0});
    const auto intactGround=Grounded(model,{});
    for(std::uint32_t start=0;start<n;++start) {
        if(!standing[start] || grounded[start] || seen[start])continue;
        Fragment group;group.parts.push_back(start);seen[start]=1;
        double weight=0;
        detail::SideHold hold;
        std::vector<Point> now,intact;
        float contactY=-(std::numeric_limits<float>::max)();
        for(std::size_t at=0;at<group.parts.size();++at) {
            const auto i=group.parts[at];const auto& p=model.parts[i];
            weight+=p.mass;
            for(int d=0;d<3;++d)group.centre[d]+=p.mass*p.centre[d];
            for(auto k:g.edges[i]) {
                const auto& l=model.links[k];const auto j=l.a==i ? l.b : l.a;
                if(l.kind==kFixtureBond || !g.solid[j] || !standing[j])continue;
                if(!grounded[j]){if(!seen[j]){seen[j]=1;group.parts.push_back(j);}continue;}
                if(!Bearing(l)){hold.Add(l);continue;}
                if(Carrier(l)!=j)continue;
                detail::AddPatch(model,l,now);
                contactY=(std::max)(contactY,l.spot[1]);
            }
        }
        for(float& v:group.centre)v=static_cast<float>(v/weight);
        const Point centre{group.centre[0],group.centre[2]};
        Point pivot{};
        if(now.empty() || !OutsideSupport(now,centre,pivot))continue;
        // The same parts in the intact building: an authored overhang is not a lost support.
        std::vector<std::uint8_t> member(n);
        for(auto i:group.parts)member[i]=1;
        for(const auto& l:model.links)
            if(Bearing(l) && member[Carried(l)] && !member[Carrier(l)] && intactGround[Carrier(l)])detail::AddPatch(model,l,intact);
        Point unused{};
        if(intact.empty() || OutsideSupport(intact,centre,unused))continue;
        if(hold.Holds(weight,group.centre,rules.sideStrength))continue;
        group.tips=true;group.pivot[0]=pivot.x;group.pivot[1]=contactY;group.pivot[2]=pivot.z;
        std::sort(group.parts.begin(),group.parts.end());
        out.push_back(std::move(group));
    }
    return out;
}

// A falling fragment in storeys, lowest first: each goes on its own after the one below, so a collapsing block comes down
// floor by floor instead of in one piece. Parts within `band` metres by centre height share one, unless a part stands on
// all of it and the two together would be higher than `band`: two whole storeys never go as one (a generated building's
// part is a storey of 2.8 m and more: by the centres alone the second was still within 4 m of the first).
inline std::vector<Fragment> SplitByHeight(const Model& model,const Fragment& fragment,float band) {
    if(fragment.parts.empty() || !(band>0))return {fragment};
    constexpr float kTouch=0.01f;   // m: faces that meet
    std::vector<std::pair<float,std::uint32_t>> order;
    for(auto i:fragment.parts)if(i<model.parts.size())order.emplace_back(model.parts[i].centre[1],i);
    std::sort(order.begin(),order.end());
    std::vector<Fragment> out;
    for(std::size_t at=0;at<order.size();) {
        Fragment f;double weight=0;
        const float from=order[at].first;
        float lo=model.parts[order[at].second].lo[1],hi=model.parts[order[at].second].hi[1];
        for(;at<order.size() && order[at].first-from<band;++at) {
            const auto i=order[at].second;const auto& p=model.parts[i];
            if(p.lo[1]>=hi-kTouch && p.hi[1]-lo>band+kTouch && !f.parts.empty())break;
            lo=(std::min)(lo,p.lo[1]);hi=(std::max)(hi,p.hi[1]);
            f.parts.push_back(i);weight+=p.mass;
            for(int d=0;d<3;++d)f.centre[d]+=p.mass*p.centre[d];
        }
        if(weight>0)for(float& v:f.centre)v=static_cast<float>(v/weight);
        std::copy_n(f.centre,3,f.pivot);
        std::sort(f.parts.begin(),f.parts.end());
        out.push_back(std::move(f));
    }
    return out;
}

// How long after the lowest band band `b` of `bands` comes loose: 150 ms apart; more than 5, closer, all of them within
// 600 ms (what is left of a tall block does not hang longer), but never under kBandFrameMs, a frame at 60 fps: from 37
// bands on the last comes after them (64 bands: 1.07 s). A longer frame finds several due: ReleaseBands takes them in turn.
constexpr std::uint64_t kBandFrameMs=17;
constexpr std::uint64_t BandDelayMs(std::size_t b,std::size_t bands) noexcept {
    return bands<=5 ? 150u*std::uint64_t{b} :
        (std::max)(600u*std::uint64_t{b}/(std::uint64_t{bands}-1),kBandFrameMs*std::uint64_t{b});
}
// The queued bands that come loose in this frame, into `out` (their places in `queued`): of each fall the lowest one still
// queued, once it is due. So a fall lets go of one band a frame, lowest first, whatever the frame's length, and one that had
// to wait (no room for its debris) keeps those above it waiting.
struct QueuedBand { std::uint64_t fall=0,dueMs=0; std::size_t band=0; };
inline void ReleaseBands(const std::vector<QueuedBand>& queued,std::uint64_t now,std::vector<std::size_t>& out) {
    out.clear();
    std::unordered_map<std::uint64_t,std::size_t> lowest;
    for(std::size_t k=0;k<queued.size();++k) {
        const auto [it,first]=lowest.emplace(queued[k].fall,k);
        if(!first && queued[k].band<queued[it->second].band)it->second=k;
    }
    for(std::size_t k=0;k<queued.size();++k)if(lowest[queued[k].fall]==k && queued[k].dueMs<=now)out.push_back(k);
}

// ---- Impact load ----
// The weight each standing solid part carries (its own and what rests on it), passed down the bearing contacts in
// proportion to their area; a part on the ground hands its load to the ground.
inline std::vector<double> CarriedWeight(const Model& model,const std::vector<std::uint8_t>& active,
                                         const std::vector<std::uint8_t>& broken={},const std::vector<std::uint8_t>& ground={}) {
    const auto n=model.parts.size();
    std::vector<double> load(n);
    if(active.size()!=n)return load;
    const detail::SolidGraph g(model,active,broken);
    const auto grounded=Grounded(model,ground);
    std::vector<unsigned> above(n);   // bearing contacts with a part resting on it, not yet passed down
    for(std::uint32_t i=0;i<n;++i)if(g.solid[i]) {
        load[i]=model.parts[i].mass;
        for(auto k:g.edges[i]){const auto& l=model.links[k];if(Bearing(l) && Carrier(l)==i && g.solid[Carried(l)])++above[i];}
    }
    std::vector<std::uint8_t> done(n);
    std::vector<std::uint32_t> ready;
    for(std::uint32_t i=0;i<n;++i)if(g.solid[i] && !above[i])ready.push_back(i);
    std::size_t finished=0;
    const auto total=static_cast<std::size_t>(std::count(g.solid.begin(),g.solid.end(),std::uint8_t{1}));
    while(finished<total) {
        if(ready.empty()) {   // a cycle in inconsistent data: continue from the highest part left
            std::uint32_t best=0;bool found=false;
            for(std::uint32_t i=0;i<n;++i)if(g.solid[i] && !done[i] && (!found || model.parts[i].centre[1]>model.parts[best].centre[1])){best=i;found=true;}
            ready.push_back(best);
        }
        const auto i=ready.back();ready.pop_back();
        if(done[i])continue;
        done[i]=1;++finished;
        if(grounded[i])continue;
        double area=0;unsigned count=0;
        for(auto k:g.edges[i]){const auto& l=model.links[k];if(Bearing(l) && Carried(l)==i && g.solid[Carrier(l)]){area+=(std::max)(0.f,l.area);++count;}}
        for(auto k:g.edges[i]) {
            const auto& l=model.links[k];
            if(!Bearing(l) || Carried(l)!=i || !g.solid[Carrier(l)])continue;
            const auto j=Carrier(l);
            load[j]+=load[i]*(area>0 ? (std::max)(0.f,l.area)/area : 1.0/count);
            if(above[j] && --above[j]==0 && !done[j])ready.push_back(j);
        }
    }
    return load;
}

// A falling group strikes a standing part: the impact adds impactWeight (m*g + J/tau, as a weight) to what the struck
// part already carries. When that exceeds bearingStrength per m^2 of the bearing contacts carrying it, those
// contacts break (Unsupported then releases the part and whatever it carried). A part on the ground is held by the
// ground; only an impact beyond crushRatio times its capacity crushes the struck part itself.
struct Overload { std::vector<std::uint32_t> broken;bool crush=false; };
inline Overload ImpactLoad(const Model& model,const std::vector<std::uint8_t>& active,const std::vector<std::uint8_t>& broken,
                           const std::vector<std::uint8_t>& ground,std::uint32_t struck,double impactWeight,
                           float bearingStrength,float crushRatio) {
    Overload out;
    const auto n=model.parts.size();
    if(struck>=n || active.size()!=n || !active[struck] || model.VisualOnly(struck) || !(impactWeight>0) ||
       !(bearingStrength>0))return out;
    const auto& p=model.parts[struck];
    if(Grounded(model,ground)[struck]) {
        const double footprint=(std::max)(1.0,static_cast<double>(p.hi[0]-p.lo[0])*(p.hi[2]-p.lo[2]));
        out.crush=impactWeight>crushRatio*bearingStrength*footprint;
        return out;
    }
    const detail::SolidGraph g(model,active,broken);
    double area=0;
    for(auto k:g.edges[struck]) {
        const auto& l=model.links[k];
        if(!Bearing(l) || Carried(l)!=struck || !g.solid[Carrier(l)])continue;
        area+=(std::max)(0.f,l.area);
        out.broken.push_back(k);
    }
    if(out.broken.empty())return out;   // nothing carries it: Unsupported already released it
    const double capacity=bearingStrength*(std::max)(area,0.25);
    const double carried=CarriedWeight(model,active,broken,ground)[struck];
    out.crush=impactWeight>crushRatio*capacity;
    if(carried+impactWeight<=capacity)out.broken.clear();
    return out;
}
} // namespace buildingdata
