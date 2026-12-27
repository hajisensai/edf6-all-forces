#pragma once
#include "building_airflow_geometry.h"
#include "wind_spatial.h"
#include <atomic>

namespace crew::buildingair::geometry {
constexpr unsigned char drawn=1,body=2;
struct Part {
    buildingdata::Part bounds{};
    geo::PartFrame frame{};
    std::wstring name;
};
struct Observation {
    std::uint64_t id=0;
    geo::Placement world{}; // stable room coordinates
    std::shared_ptr<const std::vector<Part>> parts;
    std::vector<unsigned char> present;
    bool streamed=false;
    std::shared_ptr<const geo::Shapes> shapes; // this block's own archive, never another map's
};
// A probe is private to one generation of one building. Only the game
// thread updates its collision result. Replacement starts closed again.
enum class Passage : unsigned char { pending, invalid, jambMissing, jambFar, center, corner, clear, count };
struct Probe {
    Passage last=Passage::pending; // classification of the latest game-thread query
    std::atomic<bool> clear{false};
    std::uint64_t checked=0;
};
struct Ref {
    std::size_t index=0;
    std::shared_ptr<Probe> check;
};
struct Parcel {
    std::shared_ptr<const Observation> source;
    std::size_t measured=0;
    std::vector<Block> blocks;
    std::vector<Opening> openings;
    std::vector<Ref> probes;
};
struct Published {
    std::uint64_t epoch=0;
    std::shared_ptr<const Scene> scene;
    std::vector<Ref> probes;
    std::size_t streams=0,parts=0,measured=0;
    windflow::LocalIndex bins;
    const Ref* Closest(const float* a,const float* b,Vec3 delta,std::uint64_t now,std::size_t cursor) const noexcept {
        if(!scene || probes.empty())return nullptr;
        cursor%=probes.size();
        const Ref* next=nullptr;
        std::size_t first=probes.size();
        float best=100.f*100.f;
        for(const float* eye:{a,b})if(eye && Finite(Point(eye))) {
            const auto consider=[&](std::size_t i) {
                const auto& r=probes[i];
                const auto last=r.check->checked;
                if(last && now>=last && now-last<500)return;
                const auto center=Point(scene->openings[r.index].center)+delta;
                const auto d=Distance2(Point(eye),center);
                const auto order=(i+probes.size()-cursor)%probes.size();
                if(d<best || (next && d==best && order<first)){best=d;first=order;next=&r;}
            };
            const Vec3 local=Point(eye)-delta;
            // A 1 m guard covers float rounding under ordinary rebases.
            // With very large displacements, keep the exact scalar test.
            if(std::abs(delta.x)>4.e6f || std::abs(delta.z)>4.e6f ||
               !bins.Visit(probes.size(),local.x,local.z,101.f,consider))
                for(std::size_t i=0;i<probes.size();++i)consider(i);
        }
        return next;
    }
};
// Simulation-thread cursor. Alternating turns reserve a complete sweep
// and a nearby check. If neither listener has a due aperture, spend that
// unused turn on one never-tested opening. Once initial coverage completes,
// the original full-map recheck rate and deadline are unchanged.
class ProbeSweep {
    std::size_t cursor=0,unseen=0,remaining=0,count=0;
    std::uint64_t revision=0,exhaustedAt=0,nextSweep=0;
    bool closeTurn=false;
public:
    const Ref* Next(const Published& view,const float* a,const float* b,Vec3 delta,std::uint64_t now) noexcept {
        if(!view.scene || view.probes.empty())return nullptr;
        if(count!=view.probes.size() || revision!=view.scene->revision) {
            count=view.probes.size();revision=view.scene->revision;
            cursor%=count;unseen=cursor;remaining=count;nextSweep=0;
        }
        const bool local=closeTurn;closeTurn=!closeTurn;
        if(local) {
            if(const auto* close=view.Closest(a,b,delta,now,cursor))return close;
            // Keep a separate cursor. Repeated nearby checks must never
            // starve the round-robin survey, even across scene rebuilds.
            while(remaining) {
                const auto& r=view.probes[unseen];
                unseen=(unseen+1)%count;--remaining;
                if(r.check->last==Passage::pending)return &r;
            }
            return nullptr;
        }
        if(now>=exhaustedAt && now<nextSweep)return nullptr;
        auto due=now+5000;
        for(std::size_t i=0;i<count;++i) {
            const auto& r=view.probes[(cursor+i)%count];
            const auto last=r.check->checked;
            if(!last || now<last || now-last>=5000) {
                cursor=(cursor+i+1)%count;
                return &r;
            }
            due=(std::min)(due,last+5000);
        }
        // A local check can only postpone the next due time.
        exhaustedAt=now;nextSweep=due;
        return nullptr;
    }
};
inline Vec3 Rotate(const geo::Placement& tr,Vec3 v) noexcept {
    return tr.axes.x*v.x+tr.axes.y*v.y+tr.axes.z*v.z;
}
inline bool Place(const Gap& local,const geo::PartFrame& frame,Gap& out) noexcept {
    const auto n=buildingmotion::Turn(frame.attitude,local.normal);
    const auto up=buildingmotion::Turn(frame.attitude,Up(1));
    if(std::fabs(n.y)>.01f || up.y<.999f)return false;
    out={frame.Place(local.center),{n.x,0,n.z},local.width,local.height};
    return Finite(out.center) && Finite(n);
}
inline bool Covers(const Gap& g,const buildingdata::Part& p,float depth=1.05f) noexcept {
    const auto center=(Point(p.lo)+Point(p.hi))*.5f;
    const auto half=(Point(p.hi)-Point(p.lo))*.5f,delta=center-g.center;
    const auto span=[&](Vec3 axis){return std::fabs(axis.x)*half.x+std::fabs(axis.z)*half.z;};
    const auto u=Across(g.normal);
    return std::fabs(delta.y)<half.y+g.height*.5f-.035f &&
           std::fabs(Dot(delta,u))<span(u)+g.width*.5f-.035f &&
           std::fabs(Dot(delta,g.normal))<span(g.normal)+depth;
}
// DSTR boxes are a broad phase. A gate frame, railing, or L-shaped
// building can overlap the entire opening in its box and leave all the
// space inside clear. The original triangles decide that narrow phase.
inline bool SealedBy(const Gap& gap,const Part& p,const geo::PhysicalModel& mesh,float depth=1.05f) noexcept {
    if(mesh.empty())return true;
    const auto& q=p.frame.attitude;
    const buildingmotion::Quaternion inv{-q.x,-q.y,-q.z,q.w};
    const auto n=buildingmotion::Turn(inv,gap.normal);
    if(std::fabs(n.y)>.01f || buildingmotion::Turn(inv,Up(1)).y<.999f)return true;
    const Gap local{buildingmotion::Turn(inv,gap.center-p.frame.local),n,gap.width,gap.height};
    for(const auto& piece:mesh) {
        const auto& v=piece.vertices;
        const auto& index=piece.indices;
        for(std::size_t i=2;i<index.size();i+=piece.strip ? 1 : 3) {
            const auto a=index[i-2],b=index[i-1],c=index[i];
            if(piece.strip && (a==65535 || b==65535 || c==65535))continue;
            if(a==b || a==c || b==c)continue;
            if(a>=v.size() || b>=v.size() || c>=v.size())return true;
            if(Intersects(local,{v[a],v[b],v[c]},depth))return true;
        }
    }
    return false;
}
inline Opening Placed(const Gap& g,const Observation& b,unsigned part) noexcept {
    Opening o{};o.building=b.id;o.part=part;
    Store(o.center,b.world.World(g.center));Store(o.normal,Rotate(b.world,g.normal));
    o.width=g.width;o.height=g.height;
    return o;
}
// Account for *all* neighbours, including a drawn pane without a physical
// body and a body whose draw slot has just been switched off.
template<class Lookup,class Original>
inline Parcel Assemble(const std::shared_ptr<const Observation>& owner,Lookup lookup,Original original) {
    Parcel result;result.source=owner;
    if(!owner || !owner->parts || owner->parts->size()!=owner->present.size())return result;
    const auto& b=*owner;
    const auto& parts=*b.parts;
    std::vector<std::pair<unsigned,Gap>> fittings;
    geo::Bounds standing;
    for(unsigned k=0;k<parts.size();++k) {
        const auto& p=parts[k];
        const auto lo=Point(p.bounds.lo),hi=Point(p.bounds.hi);
        if(!Finite(lo) || !Finite(hi))return {};
        if(b.present[k]&body) {
            Block block{};
            block.building=b.id;block.part=k;
            Store(block.center,b.world.World((lo+hi)*.5f));
            Store(block.half,(hi-lo)*.5f);
            Store(block.axisX,b.world.axes.x);Store(block.axisZ,b.world.axes.z);
            result.blocks.push_back(block);
            standing.Add(lo);standing.Add(hi);
        }
        if(p.name.empty())continue;
        const Profile* profile=lookup(p.name);
        if(!profile || !geo::Fits(profile->bounds,p.frame,b.shapes ?
                geo::MeshEnvelope(*b.shapes,p.name.c_str(),p.frame,p.bounds) : p.bounds))continue;
        ++result.measured;
        Gap g{};
        if(profile->panel && Place(profile->fitting,p.frame,g))fittings.emplace_back(k,g);
        if(b.present[k]!=(drawn|body))continue;
        std::vector<std::size_t> placed;
        if(!profile->opposed.empty())placed.resize(profile->holes.size());
        for(std::size_t i=0;i<profile->holes.size();++i) {
            if(!Place(profile->holes[i],p.frame,g))continue;
            auto opening=Placed(g,b,k);
            bool blocked=false;
            for(unsigned j=0;j<parts.size();++j) {
                if(k==j || !Covers(g,parts[j].bounds))continue;
                const auto& neighbor=parts[j];
                const auto model=original(neighbor.name);
                if(model) {
                    const Profile* other=lookup(neighbor.name);
                    if(other && geo::Fits(other->bounds,neighbor.frame,b.shapes ?
                           geo::MeshEnvelope(*b.shapes,neighbor.name.c_str(),neighbor.frame,neighbor.bounds) : neighbor.bounds) &&
                       !SealedBy(g,neighbor,*model))continue;
                }
                if(b.present[j])blocked=true;
                else opening.broken=true;
                if(blocked)break;
            }
            if(!blocked) {
                result.probes.push_back({result.openings.size(),std::make_shared<Probe>()});
                if(!placed.empty())placed[i]=result.openings.size()+1;
            }
            result.openings.push_back(opening);
        }
        for(const auto& pair:profile->opposed) {
            const auto ia=placed[pair.first],ib=placed[pair.second];
            if(!ia || !ib)continue;
            auto& a=result.openings[ia-1];auto& other=result.openings[ib-1];
            if(a.opposite || other.opposite)continue;
            Gap volume{},space{};
            const auto depth=Through(profile->holes[pair.first],profile->holes[pair.second],volume);
            if(!(depth>0) || !Place(volume,p.frame,space))continue;
            bool clear=true;
            for(unsigned j=0;j<parts.size();++j) {
                if(j==k || !b.present[j] || !Covers(space,parts[j].bounds,depth))continue;
                const auto& neighbor=parts[j];
                const auto model=original(neighbor.name);
                const auto* fitted=model ? lookup(neighbor.name) : nullptr;
                if(!fitted || !geo::Fits(fitted->bounds,neighbor.frame,b.shapes ?
                   geo::MeshEnvelope(*b.shapes,neighbor.name.c_str(),neighbor.frame,neighbor.bounds) : neighbor.bounds) ||
                   SealedBy(space,neighbor,*model,depth)) {clear=false;break;}
            }
            if(clear){a.opposite=ib;other.opposite=ia;}
        }
    }
    if(!standing.set)return {};
    // An independently drawn window over a solid wall stays sealed even
    // after its own part shatters. Record the measured panel, never drill
    // a new window into the backing geometry.
    const auto holes=result.openings.size();
    for(const auto& fit:fittings) {
        const auto k=fit.first;
        auto g=fit.second;
        if(Dot(g.center-(standing.low+standing.high)*.5f,g.normal)<0)g.normal=g.normal*(-1.f);
        auto o=Placed(g,b,k);
        bool duplicate=false;
        for(std::size_t j=0;j<holes;++j) {
            const auto& h=result.openings[j];
            if(std::fabs(Dot(Point(o.normal),Point(h.normal)))>.99f &&
               Distance2(Point(o.center),Point(h.center))<.65f*.65f){duplicate=true;break;}
        }
        if(duplicate)continue;
        o.broken=!b.present[k];
        result.openings.push_back(o);
    }
    return result;
}
// The measured jambs must actually stop a short ray. Otherwise a missing
// physics layer would make every negative result look like clear air.
// Two centre directions and all four aperture quadrants must be clear.
template<class Ray>
inline Passage InspectPassage(const Opening& o,Vec3 shift,Ray ray) noexcept {
    const Vec3 c=Point(o.center)+shift,n=Point(o.normal),u=Across(n);
    if(!(o.width>=.26f && o.height>=.24f && o.width<=12.f && o.height<=8.f) ||
       !Finite(c) || !(std::fabs(Dot(n,n)-1.f)<.01f) || std::fabs(n.y)>.01f)return Passage::invalid;
    const auto cast=[&](Vec3 point,float reach,Vec3& hit){
        return ray(point+n*reach,point-n*reach,hit);
    };
    Vec3 hit{};
    for(float side:{-1.f,1.f}) {
        const auto rim=c+u*(side*(o.width*.5f+.07f));
        if(!cast(rim,.8f,hit) || !Finite(hit))return Passage::jambMissing;
        if(std::fabs(Dot(hit-rim,n))>.50f)return Passage::jambFar;
    }
    if(cast(c,1.35f,hit) || cast(c,-1.35f,hit))return Passage::center;
    for(float side:{-.36f,.36f})for(float above:{-.36f,.36f})
        if(cast(c+u*(side*o.width)+Up(above*o.height),1.35f,hit))return Passage::corner;
    return Passage::clear;
}
template<class Ray>
inline bool Verify(const Opening& o,Vec3 shift,Ray ray) noexcept {
    return InspectPassage(o,shift,ray)==Passage::clear;
}
// Flatten on the worker. Stored parcels never change origin. The two
// output arrays use one and the same displacement even during a rebase.
inline void Append(const Parcel& p,Scene& out,std::vector<Ref>& probes) {
    const auto shift=Point(out.origin);
    const auto base=out.openings.size();
    for(auto b:p.blocks) {
        Store(b.center,Point(b.center)+shift);out.blocks.push_back(b);
    }
    for(auto w:p.openings) {
        if(w.opposite)w.opposite+=base;
        Store(w.center,Point(w.center)+shift);out.openings.push_back(w);
    }
    for(const auto& r:p.probes) {
        out.openings[base+r.index].open=r.check->clear.load(std::memory_order_relaxed);
        probes.push_back({base+r.index,r.check});
    }
}
}  // namespace crew::buildingair::geometry
