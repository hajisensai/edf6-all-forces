// Coverage follows the exact terrain block lattice. No camera-space
// address is retained here and no map handles are passed to the worker.
#include "wind_tiles.h"
#include "atmosphere.h"
#include "streamworld_logic.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace crew::windflow {
namespace {
namespace sw=streamworld;
using Key=sw::BlockKey;
using Clock=std::chrono::steady_clock;
constexpr unsigned side=kWindTileSide,cells=side*side;
static_assert(side==Solver::ThermalTile::side);
constexpr double spacing=sw::kBlock/side;
constexpr double sleepSeconds=90.;
constexpr unsigned ring=3;
static_assert(side==16 && 2*ring*side<=kMaxX && 2*ring*side<=kMaxZ);
struct Region {
    Key start{};
    unsigned cols=0,rows=0;
    bool operator==(const Region& o) const noexcept {
        return start==o.start && cols==o.cols && rows==o.rows;
    }
    bool Overlaps(const Region& r) const noexcept {
        return cols && r.cols && start.x<r.start.x+int(r.cols) && start.x+int(cols)>r.start.x &&
               start.z<r.start.z+int(r.rows) && start.z+int(rows)>r.start.z;
    }
    bool Touches(const Region& other) const noexcept {
        if(!cols || !other.cols)return false;
        const auto x0=(std::max)(start.x,other.start.x),z0=(std::max)(start.z,other.start.z);
        const auto x1=(std::min)(start.x+int(cols),other.start.x+int(other.cols));
        const auto z1=(std::min)(start.z+int(rows),other.start.z+int(other.rows));
        return (x1==x0 && z1>z0) || (z1==z0 && x1>x0);
    }
    bool Contains(const Key& k) const noexcept {
        return k.x>=start.x && k.z>=start.z && k.x<start.x+int(cols) && k.z<start.z+int(rows);
    }
    Area Bounds(float ground) const noexcept {
        return {float(sw::BlockOriginX(start)),float(sw::BlockOriginZ(start)),
            float(cols*sw::kBlock),float(rows*sw::kBlock),ground,cols*side,rows*side};
    }
    template<class F> void Each(F f) const {
        for(unsigned j=0;j<rows;++j)for(unsigned i=0;i<cols;++i)
            f(Key{start.x+int(i),start.z+int(j)},i*side,j*side);
    }
};
struct Layout {
    std::array<Region,kWindRegions> regions{};
    std::vector<Region> extra; // CPU-owned spill patches, disjoint from every primary region
    unsigned count=0;
    std::size_t Size() const noexcept {return regions.size()+extra.size();}
    const Region& At(std::size_t i) const noexcept {
        return i<regions.size() ? regions[i] : extra[i-regions.size()];
    }
    bool Primary(Key key) const noexcept {
        for(const auto& r:regions)if(r.Contains(key))return true;
        return false;
    }
    bool operator==(const Layout& o) const noexcept {
        return count==o.count && regions==o.regions && extra==o.extra;
    }
    bool Occupied(const Region& r) const noexcept {
        return r.Overlaps(regions[0]) || r.Overlaps(regions[1]);
    }
    void Eye(const float* eye,const float* moved) noexcept {
        if(!eye || !moved)return;
        const double x=double(eye[0])-moved[0],z=double(eye[2])-moved[2];
        if(!(std::fabs(x)<1.e8 && std::fabs(z)<1.e8))return;
        const auto block=sw::BlockOf(x,z);
        regions[count++]={{block.x-1,block.z-1},ring,ring};
    }
    void Resolve() noexcept {
        if(count<2)return;
        auto& a=regions[0];auto& b=regions[1];
        if(b.start<a.start)std::swap(a,b);
        // Touching or overlapping regions form one pressure problem,
        // including the entire corridor between the players.
        const auto dx=unsigned(std::abs(a.start.x-b.start.x));
        const auto dz=unsigned(std::abs(a.start.z-b.start.z));
        if(dx>ring || dz>ring)return;
        a.start.z=(std::min)(a.start.z,b.start.z);
        a.cols+=dx;a.rows+=dz;b={};count=1;
    }
};
// The source kernel has at least one cell of horizontal support, even
// for a 2 m jet. Include every block containing a cell centre with
// positive weight, including diagonal neighbours and negative origins.
template<class F> bool SourceTiles(const Force& f,const buildingair::Scene* scene,F visit) {
    const auto& p=f.point;
    if(!(std::abs(p[0])<=1.e8f && std::abs(p[2])<=1.e8f && f.radius>.01f &&
         std::isfinite(p[1]+f.radius+f.impulse.x+f.impulse.y+f.impulse.z+f.impulse.heat+f.expansion)))return false;
    if(!f.impulse.heat && !f.impulse.x && !f.impulse.y && !f.impulse.z && !f.expansion)return false;
    if(scene)for(const auto& room:scene->enclosures)if(room.Contains(p[0],p[1],p[2]))return false;
    const double radius=std::clamp(double(f.radius),spacing,512.);
    const auto low=[&](double x){return (std::floor((x-radius)/spacing-.5)+1.5)*spacing;};
    const auto high=[&](double x){return (std::ceil((x+radius)/spacing-.5)-.5)*spacing;};
    const auto a=sw::BlockOf(low(p[0]),low(p[2])),b=sw::BlockOf(high(p[0]),high(p[2]));
    for(int x=a.x;x<=b.x;++x)for(int z=a.z;z<=b.z;++z)visit(Key{x,z});
    return true;
}
// The same compact support as Solver::Sources. Seed at least one
// receiving column per touched block before the wider neighbourhood.
unsigned NearestColumn(const Force& f,Key key) noexcept {
    const auto axis=[](double x) {
        return unsigned(std::clamp(std::floor(x/spacing),0.,double(side-1)));
    };
    return axis(f.point[0]-sw::BlockOriginX(key))+side*axis(f.point[2]-sw::BlockOriginZ(key));
}
template<class F> void SourceColumns(const Force& f,Key key,F visit) {
    const double r=std::clamp(double(f.radius),spacing,512.)/spacing;
    const auto first=[&](double x) {
        return unsigned(std::clamp(std::floor(x/spacing-r-.5)+1,0.,double(side)));
    };
    const auto end=[&](double x) {
        return unsigned(std::clamp(std::ceil(x/spacing+r-.5),0.,double(side)));
    };
    const double x=f.point[0]-sw::BlockOriginX(key),z=f.point[2]-sw::BlockOriginZ(key);
    const unsigned x0=first(x),z0=first(z),x1=end(x),z1=end(z);
    for(unsigned j=z0;j<z1;++j)for(unsigned i=x0;i<x1;++i)visit(j*side+i);
}
struct Land {
    std::array<windground::Cell,cells> samples{};
    std::array<std::uint64_t,cells/64> seen{};
    unsigned cursor=0,read=0;
    bool filled=false,changed=false;
    bool Sampled(unsigned at) const noexcept {
        return filled || (seen[at/64]&(std::uint64_t{1}<<(at%64)))!=0;
    }
    // The ordinary scan visits all quadrants recursively. Skip only
    // columns which already consumed one of this scan's terrain reads.
    unsigned Index() const noexcept {
        unsigned x=side/2,z=side/2;
        for(unsigned i=cursor,b=side/2;b;i>>=2,b>>=1) {
            if(i&1u)x^=b;
            if(i&2u)z^=b;
        }
        return z*side+x;
    }
};
} // namespace

struct TileRequest {
    Layout layout;
    std::vector<std::shared_ptr<const windground::Map>> ground;
};

struct TileSurvey::State {
    Layout layout;
    struct Entry {Key key;Land* data;};
    std::vector<Entry> order;
    std::map<Key,Land> terrain;
    std::shared_ptr<const TileRequest> latest;
    std::uint64_t revision=0;
    TileProbe probe=nullptr;
    struct ActivityState {double hotAt=0.,chosenAt=0.;float strength=0;};
    std::array<ActivityState,kActivityPatches> activity{};
    std::map<Key,double> lastHeating;
    struct Waiting {Force force;double when;};
    std::vector<Waiting> waiting;
    std::uint64_t mission=0;
    float datum=0;
    double previous=0;
    std::size_t next=0,unfinished=0;
    bool dirty=false,readAtPrepare=false;
    unsigned available=0;
    void Move(Layout plan) {
        std::map<Key,Land> incoming;
        // Complete every allocation before extracting the old nodes.
        // If a memory-constrained frame cannot grow its survey, the
        // previous order must still point to valid terrain on retry.
        std::size_t total=0;
        for(std::size_t i=0;i<plan.Size();++i)plan.At(i).Each([&](Key key,unsigned,unsigned) {
            if(!terrain.count(key))incoming.try_emplace(key);
            ++total;
        });
        order.reserve(total);
        order.clear();next=unfinished=0;
        for(std::size_t i=0;i<plan.Size();++i)plan.At(i).Each([&](Key key,unsigned,unsigned) {
            if(auto old=terrain.extract(key);!old.empty())incoming.insert(std::move(old));
            auto& land=incoming.at(key);
            order.push_back({key,&land});
            if(!land.filled)++unfinished;
        });
        terrain.swap(incoming);
        layout=std::move(plan);dirty=true;
    }
    bool ReadOne(Key key,Land& land,unsigned requested=cells) {
        if(!available)return false;
        const bool ordinary=requested==cells;
        if(ordinary) {
            while(!land.filled && land.Sampled(land.Index()))land.cursor=(land.cursor+1)%cells;
        } else if(land.Sampled(requested))return true;
        --available;
        const unsigned at=ordinary ? land.Index() : requested;
        const double x=sw::BlockOriginX(key)+(at%side+.5)*spacing;
        const double z=sw::BlockOriginZ(key)+(at/side+.5)*spacing;
        windground::Cell sample;
        const auto r=probe(x,z,sample);
        if(r==windground::Result::busy){available=0;return false;}
        if(r==windground::Result::found && std::fabs(sample.y)<=1.e5f && std::isfinite(sample.roughness)) {
            sample.known=true;
            sample.roughness=std::clamp(sample.roughness,0.f,1.f);
        } else sample={};
        auto& old=land.samples[at];
        if(old.known!=sample.known || old.y!=sample.y || old.roughness!=sample.roughness) {
            old=sample;land.changed=dirty=true;
        }
        if(ordinary)land.cursor=(land.cursor+1)%cells;
        if(!land.filled) {
            land.seen[at/64]|=std::uint64_t{1}<<(at%64);
            if(++land.read==cells){land.filled=true;--unfinished;}
        }
        return true;
    }
    void Read(Clock::time_point deadline) {
        if(!probe || order.empty())return;
        const unsigned budget=unfinished ? 44u : 3u;
        for(unsigned i=0;i<budget;++i) {
            if(i && Clock::now()>=deadline)break;
            auto& entry=order[next];next=(next+1)%order.size();
            auto& land=*entry.data;
            if(land.filled && unfinished)continue;
            if(!ReadOne(entry.key,land))break;
        }
    }
    void Overflow(const Input& frame,Layout& plan) {
        // Keep exactly the blocks reached by the original impulses.
        // Ranking controls GPU residency only. It cannot reject a force.
        const auto now=frame.seconds;
        for(const auto& f:frame.forces)
            SourceTiles(f,frame.buildings.get(),[&](Key k) {
                if(!plan.regions[0].Contains(k) && !plan.regions[1].Contains(k))lastHeating[k]=now;
                else lastHeating.erase(k);
            });
        std::set<Key> pending;
        for(auto it=lastHeating.begin();it!=lastHeating.end();) {
            if(now<it->second || now-it->second>4.){it=lastHeating.erase(it);continue;}
            if(!plan.Primary(it->first))pending.insert(it->first);
            ++it;
        }
        plan.extra.clear();
        // Merge only full, unused rectangles. A hole between two groups
        // is never simulated twice and no region spans a vacant corridor.
        while(!pending.empty()) {
            const auto start=*pending.begin();
            unsigned cols=1,rows=1;
            while(cols<kMaxX/side && pending.count({start.x+int(cols),start.z}))++cols;
            while(rows<kMaxZ/side) {
                unsigned x=0;
                while(x<cols && pending.count({start.x+int(x),start.z+int(rows)}))++x;
                if(x!=cols)break;
                ++rows;
            }
            const Region r{start,cols,rows};
            r.Each([&](Key k,unsigned,unsigned){pending.erase(k);});
            plan.extra.push_back(r);
        }
    }
    // Cover independent distant sources. A new region cannot overlap
    // either view or another region. Match existing footprints before
    // ranking new ones, so a salvo cannot consume all slots at one point.
    void Activity(const Input& frame) {
        if(!std::isfinite(frame.seconds) || !(frame.dt>0))return;
        auto plan=layout;
        auto nextActivity=activity;
        const auto now=frame.seconds;
        struct Source {Key key;Region patch;float power;};
        std::vector<Source> sources;
        for(unsigned i=0;i<kActivityPatches;++i) {
            auto& r=plan.regions[i+2];
            auto& a=nextActivity[i];
            if(!r.cols || now<a.hotAt || now-a.hotAt>4.){r={};a={};}
        }
        for(const auto& f:frame.forces) {
            const float x=f.point[0],z=f.point[2];
            if(!(std::fabs(x)<1.e8f && std::fabs(z)<1.e8f && std::isfinite(f.point[1]+f.radius) && f.radius>0.f))continue;
            const auto key=sw::BlockOf(x,z);
            if(plan.regions[0].Contains(key) || plan.regions[1].Contains(key))continue;
            const auto& v=f.impulse;
            const float momentum=std::fabs(v.x)+std::fabs(v.y)+std::fabs(v.z)+std::fabs(f.expansion);
            const float r=(std::min)(512.f,f.radius);
            const float power=(std::fabs(v.heat)+.3f*momentum)*r*r;
            if(!(power>0.f) || !std::isfinite(power))continue;
            const auto corner=sw::BlockOf(x-sw::kBlock*.5,z-sw::kBlock*.5);
            sources.push_back({key,{corner,2,2},power});
        }
        // A burst of weak shots can justify a distant pressure patch.
        // Combine only the ranking weights per terrain block. Every
        // source retains its original pressure, radius and location.
        std::sort(sources.begin(),sources.end(),[](const Source& a,const Source& b){
            if(!(a.key==b.key))return a.key<b.key;
            if(a.power!=b.power)return a.power>b.power;
            return a.patch.start<b.patch.start;
        });
        std::size_t n=0;
        for(const auto& f:sources) {
            if(n && sources[n-1].key==f.key)sources[n-1].power+=f.power;
            else sources[n++]=f;
        }
        sources.resize(n);
        std::sort(sources.begin(),sources.end(),[](const Source& a,const Source& b){
            if(a.power!=b.power)return a.power>b.power;
            if(a.key==b.key)return a.patch.start<b.patch.start;
            return a.key<b.key;
        });
        while(!sources.empty() && sources.back().power<4.f)sources.pop_back();
        for(const auto& f:sources)for(unsigned i=0;i<kActivityPatches;++i)
            if(plan.regions[i+2].Contains(f.key)) {
                auto& a=nextActivity[i];
                a.strength=(std::max)(f.power,a.strength*float(std::exp(-(now-a.hotAt))));
                a.hotAt=now;
            }
        for(const auto& f:sources) {
            unsigned slot=kActivityPatches;
            float weakest=f.power/1.5f;
            bool covered=false;
            for(unsigned i=0;i<kActivityPatches;++i) {
                const auto& r=plan.regions[i+2];
                if(r.Contains(f.key)){covered=true;break;}
                if(!r.cols){if(weakest>0){slot=i;weakest=0;}continue;}
                const auto& a=nextActivity[i];
                const float rank=a.strength*float(std::exp(-(now-a.hotAt)));
                if(now-a.chosenAt>=.7 && rank<weakest){slot=i;weakest=rank;}
            }
            if(covered || slot==kActivityPatches)continue;
            auto patch=f.patch;
            for(unsigned j=0;j<kWindRegions;++j)if(j!=slot+2 && patch.Overlaps(plan.regions[j]))patch={f.key,1,1};
            plan.regions[slot+2]=patch;nextActivity[slot]={now,now,f.power};
        }
        Overflow(frame,plan);
        if(plan==layout){activity=nextActivity;return;}
        Move(std::move(plan));
        activity=nextActivity;
    }
    void Prime(const Input& frame) {
        if(!probe || !available || !unfinished)return;
        // A remote hilltop at the centre of a kilometre block cannot
        // stand in for a newly lit valley. First cover every source
        // block fairly, then fill the remaining kernel columns. The
        // regular scan and both passes share the same 48-read budget.
        for(int pass=0;pass<2 && available && unfinished;++pass)for(const auto& source:frame.forces) {
            if(!available || !unfinished)break;
            SourceTiles(source,frame.buildings.get(),[&](Key key) {
                auto it=terrain.find(key);
                if(it==terrain.end() || it->second.filled || !available)return;
                if(!pass)ReadOne(key,it->second,NearestColumn(source,key));
                else SourceColumns(source,key,[&](unsigned at){if(available)ReadOne(key,it->second,at);});
            });
        }
        for(unsigned i=2;i<kWindRegions && available;++i)layout.regions[i].Each([&](Key key,unsigned,unsigned) {
            auto& land=terrain.at(key);
            if(available && !land.read)ReadOne(key,land);
        });
    }
    void Collect(Input& frame) {
        if(mission!=frame.mission || datum!=frame.datum || frame.seconds<previous) {
            waiting.clear();lastHeating.clear();activity={};
        }
        mission=frame.mission;datum=frame.datum;previous=frame.seconds;
        if(!waiting.empty()) {
            std::vector<Force> merged;
            merged.reserve(waiting.size()+frame.forces.size());
            for(const auto& old:waiting)merged.push_back(old.force);
            merged.insert(merged.end(),frame.forces.begin(),frame.forces.end());
            frame.forces.swap(merged);
        }
    }
    void DeferCold(Input& frame) {
        // If the emitter would be outside the vertical solver solely
        // because its terrain has not been read, retain the whole pulse.
        // Never apply part of it now and all of it again on the next step.
        std::vector<Waiting> nextBatch;
        frame.replayed=frame.expired=0;
        std::size_t kept=0;
        for(std::size_t i=0;i<frame.forces.size();++i) {
            const auto& f=frame.forces[i];
            const double born=i<waiting.size() ? waiting[i].when : frame.seconds;
            const float h=f.point[1]-frame.bounds.ground;
            const float radius=(std::min)(f.radius,512.f);
            bool cold=false;
            if(probe && (h<=-2.f-radius || h>=AltitudeAboveGround(float(kLevels-1))+float(4u<<(kLevels-1))+radius)) {
                SourceTiles(f,frame.buildings.get(),[&](Key key) {
                    const auto it=terrain.find(key);
                    if(it!=terrain.end() && !it->second.Sampled(NearestColumn(f,key)))cold=true;
                });
            }
            if(cold && frame.seconds-born<=4.){nextBatch.push_back({f,born});continue;}
            if(cold)++frame.expired;
            else if(i<waiting.size())++frame.replayed;
            if(i!=kept)frame.forces[kept]=f;
            ++kept;
        }
        frame.forces.resize(kept);frame.deferred=nextBatch.size();
        waiting.swap(nextBatch);
    }
    void Publish() {
        if(!dirty)return;
        auto request=std::make_shared<TileRequest>();
        request->layout=layout;
        request->ground.resize(layout.Size());
        for(std::size_t i=0;i<layout.Size();++i) {
            const auto& r=layout.At(i);
            if(!r.cols)continue;
            if(latest && i<latest->layout.Size() && r==latest->layout.At(i)) {
                bool changed=false;
                r.Each([&](Key key,unsigned,unsigned){changed=changed || terrain.at(key).changed;});
                if(!changed) {
                    request->ground[i]=latest->ground[i];
                    continue;
                }
            }
            auto map=std::make_shared<windground::Map>();
            map->revision=++revision;map->nx=r.cols*side;map->nz=r.rows*side;
            map->cells.resize(map->nx*map->nz);
            r.Each([&](Key key,unsigned x,unsigned z) {
                const auto& samples=terrain.at(key).samples;
                for(unsigned j=0;j<side;++j)
                    std::copy_n(samples.data()+j*side,side,map->cells.data()+(z+j)*map->nx+x);
            });
            request->ground[i]=std::move(map);
        }
        latest=std::move(request);dirty=false;
        for(auto& entry:order)entry.data->changed=false;
    }
};
TileSurvey::TileSurvey()=default;
TileSurvey::~TileSurvey()=default;
void TileSurvey::Update(const float* first,const float* second,const float* moved,TileProbe probe,bool preparing) {
    const auto deadline=Clock::now()+std::chrono::microseconds{40};
    Layout plan;
    plan.Eye(first,moved);plan.Eye(second,moved);plan.Resolve();
    // During a transient loss of the player or the camera, the cells
    // still advance. Only a genuine mission end resets this survey.
    if(!state_)state_=std::make_unique<State>();
    state_->probe=probe;state_->available=48;
    state_->readAtPrepare=preparing || !state_->latest;
    if(!plan.count){if(!state_->readAtPrepare)state_->Read(deadline);return;}
    for(unsigned i=2;i<kWindRegions;++i) {
        const auto& hot=state_->layout.regions[i];
        if(!plan.Occupied(hot))plan.regions[i]=hot;
    }
    if(plan.regions!=state_->layout.regions || plan.count!=state_->layout.count) {
        for(const auto& old:state_->layout.extra)if(!plan.Occupied(old))plan.extra.push_back(old);
        state_->Move(std::move(plan));
    }
    if(!state_->readAtPrepare)state_->Read(deadline);
}
void TileSurvey::Prepare(Input& frame) {
    if(state_) {
        state_->Collect(frame);
        state_->Activity(frame);
        state_->Prime(frame);
        if(state_->readAtPrepare)state_->Read(Clock::now()+std::chrono::microseconds{40});
        state_->readAtPrepare=false;
        state_->Publish();
        state_->DeferCold(frame);
    }
    frame.tiles=state_ ? state_->latest : nullptr;
}
void TileSurvey::Reset() noexcept {state_.reset();}

namespace {
struct Sleeping {
    std::array<Value,cells*kLevels> fluid;
    double when=0;
    Solver::ThermalTile heat;
    // Check after shared faces have settled. A previously cold block
    // may have received heat from a neighbouring domain in this step.
    void Finish(const Grid& grid,unsigned x,unsigned z) {
        heat.remainder.clear();
        for(const auto& r:grid.remainder)if(r.savedJ) {
            const auto column=r.slot/kLevels,px=column%grid.nx,pz=column/grid.nx;
            if(px<x || px>=x+side || pz<z || pz>=z+side)continue;
            heat.remainder.push_back({((pz-z)*side+px-x)*kLevels+r.slot%kLevels,r.savedJ});
        }
        if(heat.remainder.empty() && std::none_of(fluid.begin(),fluid.end(),[&](Value v){return v.heat!=heat.reference;})) {
            heat={};return;
        }
        heat.levels.resize(cells);
        for(unsigned j=0;j<side;++j)for(unsigned i=0;i<side;++i)
            heat.levels[j*side+i]=grid.values[(z+j)*grid.nx+x+i].x;
    }
};
// Match only true neighbours in different solves. Internal tile faces
// of a single solve already exchange one finite-volume flux.
class Interfaces {
    struct Tile {std::size_t region;unsigned x,z;};
    struct Pair {std::size_t a,ia,b,ib;};
    std::vector<std::vector<Solver::BoundaryColumn>> edges;
    std::vector<Pair> pairs;
public:
    explicit Interfaces(const Layout& layout) {
        if(layout.extra.empty()) {
            // Two ranked hot patches or a camera and a hot patch may
            // share a face even without a single spill block.
            bool touching=false;
            for(std::size_t i=1;i<layout.regions.size() && !touching;++i)
                for(std::size_t j=0;j<i && !touching;++j)
                    touching=layout.regions[i].Touches(layout.regions[j]);
            if(!touching)return;
        }
        std::map<Key,Tile> owners;
        edges.resize(layout.Size());
        for(std::size_t n=0;n<layout.Size();++n)layout.At(n).Each([&](Key key,unsigned x,unsigned z) {
            owners.emplace(key,Tile{n,x,z});
        });
        for(const auto& item:owners)for(int axis:{1,2}) {
            const auto& a=item.second;
            const auto next=owners.find({item.first.x+(axis==1),item.first.z+(axis==2)});
            if(next==owners.end() || next->second.region==a.region)continue;
            const auto& b=next->second;
            auto& low=edges[a.region];auto& high=edges[b.region];
            for(unsigned c=0;c<side;++c) {
                pairs.push_back({a.region,low.size(),b.region,high.size()});
                low.push_back({a.x+(axis==1 ? side-1:c),a.z+(axis==2 ? side-1:c),axis});
                high.push_back({b.x+(axis==1 ? 0:c),b.z+(axis==2 ? 0:c),-axis});
            }
        }
    }
    std::vector<Solver::BoundaryColumn>* For(std::size_t n) noexcept {
        return edges.empty() || edges[n].empty() ? nullptr : &edges[n];
    }
    void Rebind(std::size_t n,const Region& r,std::map<Key,Sleeping>& spill) noexcept {
        if(auto* columns=For(n))for(auto& e:*columns) {
            const auto block=spill.find({r.start.x+int(e.x/side),r.start.z+int(e.z/side)});
            for(unsigned k=0;k<kLevels;++k)e.layer[k].saved=block==spill.end() ? nullptr :
                &block->second.fluid[k*cells+e.z%side*side+e.x%side].heat;
        }
    }
    // Different grids share a face. The state of a warm boundary cell
    // is the float sent to the GPU plus a sparse low word measured in
    // joules. A corner has one account, even if two faces exchange heat.
    static HeatRemainder& Low(Solver::BoundaryColumn& edge,unsigned k) {
        auto& grid=*edge.grid;
        auto& tails=grid.remainder;
        const unsigned slot=(edge.z*grid.nx+edge.x)*kLevels+k;
        if(tails.empty() || tails.back().slot<slot) {
            tails.push_back({slot});return tails.back();
        }
        auto it=std::lower_bound(tails.begin(),tails.end(),slot,
            [](const HeatRemainder& c,unsigned target){return c.slot<target;});
        if(it==tails.end() || it->slot!=slot)it=tails.insert(it,HeatRemainder{slot});
        return *it;
    }
    struct Change {double high,low,full;};
    static Change Transfer(float& temperature,double& low,double capacity,double q) noexcept {
        const double before=temperature,prior=low;
        const double next=before+(prior+q)/capacity;
        temperature=float(next);
        low=(next-temperature)*capacity;
        const double high=(temperature-before)*capacity;
        return {high,low-prior,high+(low-prior)};
    }
    void Apply(Diagnostics& stats) {
        stats.seamColumns=pairs.size();
        for(const auto& p:pairs)for(unsigned k=0;k<kLevels;++k) {
            auto& left=edges[p.a][p.ia];auto& right=edges[p.b][p.ib];
            const auto& a=left.layer[k];const auto& b=right.layer[k];
            const double proposed=a.joules-b.joules;
            if(!proposed || !a.saved || !b.saved || !(a.capacity>0 && b.capacity>0))continue;
            auto& x=Low(left,k);auto& y=Low(right,k);
            // Work in joules throughout the limiter. In particular the
            // low words are energies, not another temperature increment.
            const auto lo=(std::max)({(*a.sample-60.)*a.capacity+x.sampleJ,(*a.saved-60.)*a.capacity+x.savedJ,
                                      (-30.-*b.sample)*b.capacity-y.sampleJ,(-30.-*b.saved)*b.capacity-y.savedJ});
            const auto hi=(std::min)({(*a.sample+30.)*a.capacity+x.sampleJ,(*a.saved+30.)*a.capacity+x.savedJ,
                                      (60.-*b.sample)*b.capacity-y.sampleJ,(60.-*b.saved)*b.capacity-y.savedJ});
            if(lo>hi)continue;
            const double q=std::clamp(proposed,lo,hi);
            if(!q)continue;
            const auto A=Transfer(*a.sample,x.sampleJ,a.capacity,-q);
            const auto B=Transfer(*b.sample,y.sampleJ,b.capacity,q);
            const auto C=Transfer(*a.saved,x.savedJ,a.capacity,-q);
            const auto D=Transfer(*b.saved,y.savedJ,b.capacity,q);
            ++stats.transferCount;
            stats.exchangedJ+=std::abs(q);
            if(q>0)stats.forwardJ-=C.full;
            else stats.reverseJ-=D.full;
            // Verify both independently reconstructed state changes and
            // both legs against the requested debit and credit. Keep the
            // raw display-only imbalance visible as a separate measure.
            stats.debitedJ-=q>0 ? C.full : D.full;
            stats.creditedJ+=q>0 ? D.full : C.full;
            stats.projectionErrorJ+=std::abs(A.high+B.high);
            stats.lowChangeJ+=std::abs(A.low+B.low);
            stats.exchangeErrorJ+=(std::max)(std::abs(A.full+B.full),std::abs(C.full+D.full));
            stats.chargeErrorJ+=(std::max)({std::abs(A.full+q),std::abs(B.full-q),
                                           std::abs(C.full+q),std::abs(D.full-q)});
        }
    }
};
} // namespace
struct TileSolver::State {
    Solver outer;
    std::array<std::unique_ptr<Solver>,kWindRegions> patches;
    std::map<Key,Sleeping> stored,spill;
    std::unique_ptr<Solver> scratch;
    std::vector<unsigned char> received;
    std::shared_ptr<const Snapshot> last;
    Layout layout;
    // Reused across region changes, not allocated on stationary steps.
    std::vector<Value> seed;
    std::vector<float> age;
    void Clear() {
        patches={};stored.clear();spill.clear();scratch.reset();layout={};last.reset();
    }
    void Save(const Layout& next) {
        for(unsigned n=0;n<patches.size();++n) {
            if(!patches[n] || layout.regions[n]==next.regions[n])continue;
            layout.regions[n].Each([&](Key key,unsigned x,unsigned z) {
                auto& block=stored[key];
                if(patches[n]->CopyFlow(x,z,side,block.fluid.data()) && last->detail[n]) {
                    block.when=last->seconds;
                    patches[n]->CopyPores(x,z,block.heat);
                    block.Finish(*last->detail[n],x,z);
                } else stored.erase(key);
            });
        }
    }
    void Prune(double now) {
        for(auto i=stored.begin();i!=stored.end();) {
            if(now-i->second.when>sleepSeconds)i=stored.erase(i);
            else ++i;
        }
        while(stored.size()>kWindSleepLimit) {
            const auto oldest=std::min_element(stored.begin(),stored.end(),[](const auto& a,const auto& b) {
                return a.second.when<b.second.when;
            });
            stored.erase(oldest);
        }
    }
    void Resume(const Region& r,Solver::Refinement& detail,Diagnostics& stats,double since,bool extra,bool changed,
                Solver::ThermalPatch& previous) {
        const unsigned nx=r.cols*side,surface=nx*r.rows*side;
        seed.resize(surface*kLevels);
        age.assign(surface,-1.f);
        r.Each([&](Key key,unsigned x,unsigned z) {
            auto it=stored.find(key);
            if(it==stored.end())return;
            auto& block=it->second;
            float elapsed=float(since-block.when);
            if(elapsed>sleepSeconds)return;
            if(elapsed>.00001f)++stats.tileRestored;
            else {elapsed=0.f;if(changed)++stats.tileRetained;}
            for(unsigned j=0;j<side;++j) {
                const unsigned offset=(z+j)*nx+x;
                std::fill_n(age.data()+offset,side,elapsed);
                for(unsigned k=0;k<kLevels;++k)
                    std::copy_n(block.fluid.data()+(k*side+j)*side,side,seed.data()+k*surface+offset);
            }
            if(!block.heat.levels.empty()) {
                previous[(z/side)*r.cols+x/side]=std::move(block.heat);
                detail.history=&previous;
            }
            if(extra)spill.insert(stored.extract(it));
            else stored.erase(it);
        });
        detail.initial=&seed;detail.timeAway=&age;
    }
    void Diagnose(const Input& in,const Force& f,bool extra,Snapshot& publication) const {
        auto& m=publication.stats.rejected;
        if(m.serial)return;
        m.serial=in.serial;m.pulse=f;m.overflow=extra;
        const auto radius=(std::min)(f.radius,512.f);
        // This path runs only for an unreceived event. Inspect the
        // published terrain actually used by the solve, not newly loaded
        // map data or a substitute altitude at the emitter.
        SourceTiles(f,in.buildings.get(),[&](Key key) {
            for(std::size_t n=0;n<layout.Size();++n) {
                const auto& r=layout.At(n);
                if(!r.Contains(key))continue;
                if(n>=publication.detail.size()+publication.overflow.size())return;
                const auto& g=n<publication.detail.size() ? publication.detail[n] :
                              publication.overflow[n-publication.detail.size()];
                const auto& survey=in.tiles->ground[n];
                if(!g || !survey)return;
                SourceColumns(f,key,[&](unsigned at) {
                    const auto x=unsigned(key.x-r.start.x)*side+at%side;
                    const auto z=unsigned(key.z-r.start.z)*side+at/side;
                    const auto slot=z*g->nx+x;
                    const float floor=g->values[slot].x;
                    if(!m.columns)m.minimum=m.maximum=floor;
                    m.minimum=(std::min)(m.minimum,floor);m.maximum=(std::max)(m.maximum,floor);
                    ++m.columns;m.known+=survey->cells[slot].known;
                    const float height=f.point[1]-floor;
                    bool intersects=false;
                    for(unsigned k=0;k<kLevels;++k) {
                        const float level=AltitudeAboveGround(float(k));
                        if(!(std::abs(level-height)<radius+float(4u<<k)))continue;
                        intersects=true;
                        if(in.datum+floor+level<atmo::kAirTop){++m.noOpenVolume;return;}
                    }
                    if(intersects)++m.vacuum;
                    else if(height<0)++m.below;
                    else ++m.above;
                });
                return;
            }
        });
    }
    void Refine(const Input& in,Snapshot& publication) {
        const auto& request=*in.tiles;
        const bool move=!(layout==request.layout);
        auto& stats=publication.stats;
        stats.deferred=in.deferred;stats.replayed=in.replayed;stats.expired=in.expired;
        received.assign(in.forces.size(),0);
        // A spill block keeps only compact fluid, sharing one solver's
        // pressure workspace across all transient regions.
        stored.merge(spill);
        if(move && last)Save(request.layout);
        const auto previous=layout.regions;
        if(move)layout=request.layout;
        Interfaces seams(layout);
        publication.overflow.reserve(layout.extra.size());
        for(std::size_t n=0;n<layout.Size();++n) {
            const auto& r=layout.At(n);
            const bool extra=n>=patches.size();
            auto& solver=extra ? scratch : patches[n];
            if(!r.cols){solver.reset();continue;}
            ++stats.tileRegions;
            stats.tileActive+=r.cols*r.rows;
            Input child;
            child.bounds=r.Bounds(in.bounds.ground);
            child.mission=in.mission;child.serial=in.serial;child.seconds=in.seconds;
            child.dt=in.dt;child.inflow=in.inflow;child.rain=in.rain;child.datum=in.datum;
            child.buildings=in.buildings;child.ground=request.ground[n];
            Solver::Refinement detail;
            detail.forces=&in.forces;detail.received=&received;
            detail.neighbours=seams.For(n);
            // Import the PREVIOUS exterior. This step's local sources
            // must not be replayed on top of themselves after a move.
            detail.exterior=last ? last->grid.get() : nullptr;
            detail.vents=&publication.vents;
            std::optional<Solver::ThermalPatch> previousHeat;
            if(extra || !(r==previous[n]))
                Resume(r,detail,stats,in.seconds-(std::min)(in.dt,.35f),extra,move,previousHeat.emplace());
            if(!solver)solver=std::make_unique<Solver>();
            auto fine=solver->Step(child,&detail);
            if(fine) {
                if(extra) {
                    publication.overflow.push_back(fine->grid);
                    r.Each([&](Key key,unsigned x,unsigned z) {
                        auto& block=spill[key];
                        if(solver->CopyFlow(x,z,side,block.fluid.data())) {
                            block.when=in.seconds;
                            if(detail.history)block.heat=std::move((*previousHeat)[(z/side)*r.cols+x/side]);
                            solver->CopyPores(x,z,block.heat);
                        } else spill.erase(key);
                    });
                    seams.Rebind(n,r,spill);
                } else publication.detail[n]=fine->grid;
                stats.tileSurveyed+=fine->stats.known;
                stats.sourceJ+=fine->stats.sourceJ;stats.appliedJ+=fine->stats.appliedJ;
                stats.limitedJ+=fine->stats.limitedJ;
                stats.returnedJ+=fine->stats.returnedJ;
                stats.lowLimitJ+=fine->stats.lowLimitJ;
                stats.recoveryErrorJ+=fine->stats.recoveryErrorJ;
            }
        }
        seams.Apply(stats);
        stats.extraBlocks=spill.size();
        stats.extraStateBytes=spill.size()*(sizeof(Sleeping)+cells*(kLevels+1)*sizeof(Value));
        const auto account=[&](const Grid& grid) {
            for(const auto& r:grid.remainder)stats.storedJ+=std::abs(r.savedJ);
        };
        for(const auto& g:publication.detail)if(g)account(*g);
        for(const auto& g:publication.overflow) {
            account(*g);
            stats.extraStateBytes+=g->remainder.capacity()*sizeof(HeatRemainder);
        }
        for(std::size_t i=0;i<layout.extra.size() && i<publication.overflow.size();++i)
            layout.extra[i].Each([&](Key key,unsigned x,unsigned z) {
                auto& block=spill.at(key);
                block.Finish(*publication.overflow[i],x,z);
                stats.extraStateBytes+=block.heat.Bytes();
            });
        if(layout.extra.empty())scratch.reset();
        for(std::size_t i=0;i<in.forces.size();++i) {
            bool extra=false,missing=false;
            if(!SourceTiles(in.forces[i],in.buildings.get(),[&](Key k) {
                if(!layout.Primary(k)) {
                    extra=true;
                    if(!spill.count(k))missing=true;
                }
            }))continue;
            ++stats.eligible;
            if(extra)++stats.extraSources;
            if(missing)++stats.uncovered;
            if(!received[i]) {
                ++stats.noReceiver;
                Diagnose(in,in.forces[i],extra,publication);
            }
        }
        Prune(in.seconds);
        stats.tileAsleep=static_cast<unsigned>(stored.size());
    }
};
TileSolver::TileSolver():state_(std::make_unique<State>()) {}
TileSolver::~TileSolver()=default;
std::shared_ptr<const Snapshot> TileSolver::Step(const Input& in) {
    auto& s=*state_;
    const auto coarse=s.outer.Step(in);
    if(!coarse)return {};
    if(!in.tiles) {
        if(s.layout.count || !s.layout.extra.empty() || (s.last && s.last->stats.tileRegions))s.Clear();
        // A camera can join a battle already in progress. Keep its
        // previous coarse state as a physically meaningful initial field.
        s.last=coarse;
        return coarse;
    }
    if(s.last && (s.last->mission!=in.mission || s.last->grid->datum!=in.datum))s.Clear();
    if(s.last && s.last->grid==coarse->grid)return s.last;
    const auto start=Clock::now();
    auto frame=std::make_shared<Snapshot>(*coarse);
    s.Refine(in,*frame);
    frame->stats.tileMs=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    frame->stats.costMs+=frame->stats.tileMs;
    s.last=frame;
    return frame;
}
std::shared_ptr<const Grid> ViewGrid(const Snapshot& frame) noexcept {
    return frame.detail[0] && !frame.detail[1] ? frame.detail[0] : frame.grid;
}
} // namespace crew::windflow
