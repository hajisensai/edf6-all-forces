#pragma once
#include "building_airflow_geometry.h"
#include "wind_spatial.h"
#include <atomic>
#include <chrono>
#include <unordered_map>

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
// This slot belongs to the simulation thread only. Its binding never
// accompanies an immutable Observation into the geometry worker.
template<class Identity>
struct ObservationSlot {
    using Binding=Identity;
    Binding binding{};
    std::shared_ptr<const Observation> data;
    bool Matches(const Binding& current,std::uint64_t id,std::size_t built,
                 const std::shared_ptr<const geo::Shapes>& models) const noexcept {
        return data && current==binding && data->id==id && data->present.size()==built && data->shapes==models;
    }
    bool Forget() noexcept {
        if(!data)return false;
        data.reset();binding={};return true;
    }
};
// A pending notification asks the simulation thread to read the
// latest state of a record. Repeated IDs can share that read. The sparse
// index is optional and only built for bursts, never on ordinary steps.
class PendingRecords {
    using Page=std::array<std::uint64_t,4>;
    using Pages=std::unordered_map<unsigned,Page>;
    std::unique_ptr<Pages> index;
    std::vector<unsigned> pending;
    bool indexed=false,linear=false;
    static std::uint64_t& Word(Pages& table,unsigned record) {
        return table[record>>8][(record>>6)&3u];
    }
    static std::uint64_t Bit(unsigned record) noexcept {return std::uint64_t{1}<<(record&63u);}
    bool Append(unsigned record) {
        if(!pending.empty() && pending.back()==record)return false;
        if(linear || pending.size()<16) {
            if(std::find(pending.begin(),pending.end(),record)!=pending.end())return false;
            pending.push_back(record);return true;
        }
        if(!indexed) {
            if(!index)index=std::make_unique<Pages>();
            for(auto r:pending)Word(*index,r)|=Bit(r);
            indexed=true;
        }
        auto& word=Word(*index,record);
        if(word&Bit(record))return false;
        pending.push_back(record);word|=Bit(record);return true;
    }
public:
    struct Counts {std::size_t peak=0,combined=0,fallback=0,lost=0;} counts;
    void Push(unsigned record) noexcept {
        bool added=false;
        try {added=Append(record);}
        catch(...) {
            // Free the optional fast index before retrying. The ordered
            // list is the authority even if a page could not be created.
            index.reset();linear=true;indexed=false;++counts.fallback;
            try {added=Append(record);}catch(...){++counts.lost;return;}
        }
        if(!added)++counts.combined;
        counts.peak=(std::max)(counts.peak,pending.size());
    }
    void Take(std::vector<unsigned>& destination) noexcept {
        if(pending.empty() || !destination.empty())return;
        destination.swap(pending);
        if(indexed)index->clear();
        indexed=linear=false;
    }
    void Reset() noexcept {
        counts={};indexed=linear=false;
        index.reset();std::vector<unsigned>().swap(pending);
    }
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
    std::vector<Enclosure> enclosures;
    std::vector<RampLink> ramps;
    std::vector<Ref> probes;
};
struct Published {
    std::uint64_t epoch=0;
    Vec3 requestedShift{}; // the job frame, before choosing lossless axes
    std::shared_ptr<const Scene> scene;
    std::vector<Ref> probes;
    std::size_t streams=0,parts=0,measured=0;
    windflow::LocalIndex bins;
    const Ref* Closest(const float* a,const float* b,Vec3 delta,std::uint64_t now,std::size_t cursor,
                       bool pendingOnly=false) const noexcept {
        if(!scene || probes.empty())return nullptr;
        cursor%=probes.size();
        const Ref* next=nullptr;
        std::size_t first=probes.size();
        float best=100.f*100.f;
        for(const float* eye:{a,b})if(eye && Finite(Point(eye))) {
            const auto consider=[&](std::size_t i) {
                const auto& r=probes[i];
                if(pendingOnly && r.check->last!=Passage::pending)return;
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
    std::uint64_t epoch=0,revision=0,exhaustedAt=0,nextSweep=0;
    bool closeTurn=false;
    void Track(const Published& view) noexcept {
        // A collision-only publication shares the same list and Probe
        // handles. Do not restart the first sweep each time a pane opens.
        const auto geometry=view.scene->GeometryVersion();
        if(count==view.probes.size() && epoch==view.epoch && revision==geometry)return;
        count=view.probes.size();epoch=view.epoch;revision=geometry;
        cursor%=count;unseen=cursor;remaining=count;nextSweep=0;
    }
    const Ref* Pending(const Published& view) noexcept {
        while(remaining) {
            const auto& r=view.probes[unseen];
            unseen=(unseen+1)%count;--remaining;
            if(r.check->last==Passage::pending)return &r;
        }
        return nullptr;
    }
    const Ref* Scheduled(const Published& view,const float* a,const float* b,Vec3 delta,std::uint64_t now) noexcept {
        const bool local=closeTurn;closeTurn=!closeTurn;
        if(local) {
            if(const auto* close=view.Closest(a,b,delta,now,cursor))return close;
            return Pending(view);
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
public:
    static constexpr std::uint64_t budgetUs=40;
    struct Counts {
        std::size_t regular=0,extra=0,initial=0,warm=0;
        double elapsedUs=0,peakUs=0;
    } counts;
    const Ref* Next(const Published& view,const float* a,const float* b,Vec3 delta,std::uint64_t now) noexcept {
        if(!view.scene || view.probes.empty())return nullptr;
        Track(view);
        return Scheduled(view,a,b,delta,now);
    }
    template<class Inspect,class Timer>
    void Step(const Published& view,const float* a,const float* b,Vec3 delta,std::uint64_t now,
              Inspect inspect,Timer clock) {
        if(!view.scene || view.probes.empty())return;
        Track(view);
        // Always honour the ordinary local/round-robin turn, including
        // a slow ray. No timer once every candidate has been visited.
        if(!remaining) {
            if(const auto* normal=Scheduled(view,a,b,delta,now)){inspect(*normal);++counts.regular;}
            return;
        }
        const auto start=clock();
        const auto elapsed=[&] {return std::chrono::duration<double,std::micro>(clock()-start).count();};
        const bool nearAlready=closeTurn;
        if(const auto* normal=Scheduled(view,a,b,delta,now)) {
            counts.initial+=normal->check->last==Passage::pending;
            inspect(*normal);++counts.regular;
        }
        // A slow ray can use the entire allowance every tick. Retire a
        // checked prefix entry even then, so the ordinary sweep alone
        // can put the warm-up clock to sleep in a dense neighbourhood.
        if(remaining && view.probes[unseen].check->last!=Passage::pending) {
            unseen=(unseen+1)%count;--remaining;
        }
        // Only warm up genuinely unseen openings in time left after
        // the scheduled query. Keep a separate cursor. One complete
        // aperture is indivisible, including both jambs and all corners.
        if(!nearAlready && remaining && elapsed()<budgetUs) {
            if(const auto* nearest=view.Closest(a,b,delta,now,cursor,true);nearest && elapsed()<budgetUs) {
                inspect(*nearest);++counts.extra;++counts.initial;
            }
        }
        while(remaining && elapsed()<budgetUs) {
            const auto* next=Pending(view);
            if(!next)break;
            if(elapsed()>=budgetUs) {
                // Searching a long run of already checked cells may
                // spend the remainder. Retry this exact candidate.
                unseen=(unseen+count-1)%count;++remaining;break;
            }
            inspect(*next);++counts.extra;++counts.initial;
        }
        const double cost=elapsed();
        ++counts.warm;counts.elapsedUs+=cost;counts.peakUs=(std::max)(counts.peakUs,cost);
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
// A wall course is not a room on its own. Join only touching or
// overlapping courses of the exact same footprint, and require real
// inward-facing caps from two distinct physical parts.
class Envelopes {
    struct Deck {Slab panel;unsigned part;};
    std::vector<Deck> decks;
    std::vector<Course> courses;
    template<class Lookup,class Original>
    static bool Empty(const Observation& b,const Rectangle& r,float floor,float ceiling,Lookup lookup,Original original) {
        const auto& parts=*b.parts;
        for(std::size_t k=0;k<parts.size();++k) {
            if(!b.present[k])continue;
            const auto& p=parts[k];
            const auto& low=p.bounds.lo;const auto& high=p.bounds.hi;
            // DSTR coordinates are quantized. Retain every part that
            // might cross a plane, and use only exact mesh positions below.
            if(high[0]+geo::kTolerance<r.u0 || low[0]-geo::kTolerance>r.u1 ||
               high[2]+geo::kTolerance<r.v0 || low[2]-geo::kTolerance>r.v1 ||
               high[1]+geo::kTolerance<floor || low[1]-geo::kTolerance>ceiling)continue;
            const auto* mesh=original(p.name);
            const auto* fitted=mesh ? lookup(p.name) : nullptr;
            if(!fitted || !geo::Fits(fitted->bounds,p.frame,b.shapes ?
               geo::MeshEnvelope(*b.shapes,p.name.c_str(),p.frame,p.bounds) : p.bounds))return false;
            bool clear=true;
            const auto tri=[&](Vec3 a,Vec3 c,Vec3 d) {
                a=p.frame.Place(a);c=p.frame.Place(c);d=p.frame.Place(d);
                const auto outside=[](float x,float y,float z,float lo,float hi) {
                    return (std::max)({x,y,z})<=lo || (std::min)({x,y,z})>=hi;
                };
                clear=outside(a.x,c.x,d.x,r.u0,r.u1) || outside(a.z,c.z,d.z,r.v0,r.v1) ||
                      outside(a.y,c.y,d.y,floor,ceiling);
                return clear;
            };
            for(const auto& m:*mesh)
                if(!geo::WalkFaces(m.vertices,m.indices.data(),m.indices.size(),m.strip,tri) || !clear)return false;
        }
        return true;
    }
public:
    void Include(const Profile& profile,const geo::PartFrame& frame,unsigned part) {
        // Preserve exact endpoints, including seams only millimetres
        // apart. The whole building may be rotated arbitrarily in yaw.
        const auto& q=frame.attitude;
        if(q.x!=0 || q.y!=0 || q.z!=0 || std::abs(q.w)!=1.f)return;
        const auto place=[&](Rectangle& r) {
            r.u0+=frame.local.x;r.u1+=frame.local.x;r.v0+=frame.local.z;r.v1+=frame.local.z;
        };
        for(auto s:profile.slabs) {
            place(s.footprint);s.height+=frame.local.y;decks.push_back({s,part});
        }
        for(auto c:profile.courses) {
            place(c.footprint);c.base+=frame.local.y;c.top+=frame.local.y;courses.push_back(c);
        }
    }
    template<class Lookup,class Original>
    void Finish(const Observation& b,Parcel& result,Lookup lookup,Original original) {
        if(courses.empty() || decks.size()<2)return;
        std::sort(courses.begin(),courses.end(),[](const Course& a,const Course& c) {
            const auto& r=a.footprint;const auto& s=c.footprint;
            return std::array<float,5>{r.u0,r.v0,r.u1,r.v1,a.base}<std::array<float,5>{s.u0,s.v0,s.u1,s.v1,c.base};
        });
        const auto& x=b.world.axes.x;const auto& pos=b.world.offset;
        const float ux=x.x*pos.x+x.z*pos.z,uz=x.x*pos.z-x.z*pos.x;
        for(std::size_t i=0;i<courses.size();) {
            auto stack=courses[i++];
            while(i<courses.size() && stack.footprint.Same(courses[i].footprint) && courses[i].base<=stack.top) {
                stack.top=(std::max)(stack.top,courses[i].top);
                stack.panes+=courses[i++].panes;
            }
            const auto& r=stack.footprint;
            for(const auto& lo:decks) {
                const auto y=lo.panel.height;
                if(!lo.panel.up || y<stack.base || y>=stack.top || !lo.panel.footprint.Covers(r))continue;
                for(const auto& hi:decks) {
                    const auto top=hi.panel.height;
                    if(hi.panel.up || hi.part==lo.part || top>stack.top || top-y<.9f ||
                       !hi.panel.footprint.Covers(r) || !Empty(b,r,y,top,lookup,original))continue;
                    result.enclosures.push_back({b.id,x.x,x.z,ux+r.u0,ux+r.u1,uz+r.v0,uz+r.v1,
                                                 pos.y+y,pos.y+top,stack.panes});
                }
            }
        }
    }
};

// A route measured on the main mesh may still contain another
// independently destructible part. Ask its own fitted triangles. A
// missing shape never authorizes a passage through its occupied bounds.
template<class Lookup,class Original>
inline void AddRamps(const Observation& b,unsigned part,const Profile& profile,
                     Parcel& out,Lookup lookup,Original original) {
    if(profile.ramps.empty())return;
    const auto& parts=*b.parts;
    const auto& frame=parts[part].frame;
    const auto& q=frame.attitude;
    if(q.x!=0 || q.y!=0 || q.z!=0 || std::abs(q.w)!=1.f || b.world.axes.y.y!=1.f)return;
    const auto at=frame.local;
    const float ground=b.world.offset.y+at.y;
    const auto vented=[&](float low,float high) {
        for(const auto& p:out.probes) {
            const auto& w=out.openings[p.index];
            if(w.part==part && w.center[1]-.5f*w.height>=ground+low &&
               w.center[1]+.5f*w.height<=ground+high)return true;
        }
        return false;
    };
    for(const auto& r:profile.ramps) {
        if(!vented(r.floor0,r.roof0) || !vented(r.floor1,r.roof1))continue;
        bool clear=true;
        for(std::size_t i=0;i<parts.size() && clear;++i) {
            if(i==part || !b.present[i])continue;
            const auto& p=parts[i];
            const auto lo=Point(p.bounds.lo)-at,hi=Point(p.bounds.hi)-at;
            if(r.U(hi)+geo::kTolerance<r.u0 || r.U(lo)-geo::kTolerance>r.u1 ||
               r.V(hi)+geo::kTolerance<r.v0 || r.V(lo)-geo::kTolerance>r.v1 ||
               hi.y+geo::kTolerance<(std::min)(r.floor0,r.floor1) ||
               lo.y-geo::kTolerance>(std::max)(r.roof0,r.roof1))continue;
            const auto* mesh=original(p.name);
            const auto* fitted=mesh ? lookup(p.name) : nullptr;
            if(!fitted || !geo::Fits(fitted->bounds,p.frame,b.shapes ?
                geo::MeshEnvelope(*b.shapes,p.name.c_str(),p.frame,p.bounds) : p.bounds)) {clear=false;break;}
            const auto tri=[&](Vec3 a,Vec3 c,Vec3 d) {
                clear=!r.Interferes({p.frame.Place(a)-at,p.frame.Place(c)-at,p.frame.Place(d)-at});
                return clear;
            };
            for(const auto& m:*mesh)if(!geo::WalkFaces(m.vertices,m.indices.data(),m.indices.size(),m.strip,tri) || !clear) {
                clear=false;break;
            }
        }
        if(!clear)continue;
        const float u=.5f*(r.u0+r.u1),v=.5f*(r.v0+r.v1),run=r.v1-r.v0;
        const auto center=b.world.World(at+(r.acrossX ? Vec3{u,0,v} : Vec3{v,0,u}));
        const auto axis=r.acrossX ? b.world.axes.x : b.world.axes.z;
        out.ramps.push_back({b.id,part,ground+(std::min)(r.floor0,r.floor1),ground+(std::min)(r.roof0,r.roof1),
            ground+(std::max)(r.floor0,r.floor1),ground+(std::max)(r.roof0,r.roof1),
            r.u1-r.u0,float(r.depth/run),run,center.x,center.z,axis.x,axis.z,
            (r.roof1>r.roof0)==r.acrossX ? 1.f : -1.f});
    }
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
    Envelopes envelope;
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
        envelope.Include(*profile,p.frame,k);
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
        AddRamps(b,k,*profile,result,lookup,original);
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
    envelope.Finish(b,result,lookup,original);
    // Do not remap another storey, a separate structure or a verified
    // cross-facade corridor into this partial pressure model.
    if(!result.ramps.empty())for(const auto& ref:result.probes) {
        const auto& o=result.openings[ref.index];
        const float low=o.center[1]-.5f*o.height,high=o.center[1]+.5f*o.height;
        if(o.opposite || std::none_of(result.ramps.begin(),result.ramps.end(),[&](const RampLink& r) {
            return o.part==r.part && ((low>=r.lower && high<=r.lowerRoof) || (low>=r.upper && high<=r.upperRoof));
        })) {result.ramps.clear();break;}
    }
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
// A large shift can erase the millimetres between two panel edges.
// Keep the requested local frame on each axis only if every original
// centre round-trips through it exactly. Otherwise leave that whole
// axis in mission coordinates. The native ray path already converts
// from the chosen snapshot frame to the current local one.
inline void PreserveCentres(float (&offset)[3],const Parcel& source) noexcept {
    const auto test=[&](const float* p) {
        for(unsigned d=0;d<3;++d)if(offset[d]!=0.f) {
            const float shifted=p[d]+offset[d];
            if(double(shifted)-double(offset[d])!=double(p[d]) ||
               double(shifted)-double(p[d])!=double(offset[d]))offset[d]=0.f;
        }
        return offset[0]!=0 || offset[1]!=0 || offset[2]!=0;
    };
    for(const auto& b:source.blocks)if(!test(b.center))return;
    for(const auto& o:source.openings)if(!test(o.center))return;
}
// A native actor can survive an origin shift and lose a wall in the
// same tick. Reuse its unrounded pose only after the caller validates
// object identity and generation and both position and axes still agree.
inline bool SamePose(const geo::Placement& previous,const geo::Placement& now,Vec3 local,Vec3 shift) noexcept {
    const auto equal=[](Vec3 a,Vec3 b){return a.x==b.x && a.y==b.y && a.z==b.z;};
    return (equal(previous.offset,now.offset) || equal(previous.offset+shift,local)) &&
           equal(previous.axes.x,now.axes.x) && equal(previous.axes.y,now.axes.y) &&
           equal(previous.axes.z,now.axes.z);
}
// Flatten on the worker. Stored parcels never change origin. The two
// output arrays use one and the same displacement even during a rebase.
inline void Append(const Parcel& p,Scene& out,std::vector<Ref>& probes) {
    const auto shift=Point(out.origin);
    const auto base=out.openings.size();
    out.enclosures.insert(out.enclosures.end(),p.enclosures.begin(),p.enclosures.end());
    out.ramps.insert(out.ramps.end(),p.ramps.begin(),p.ramps.end());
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
