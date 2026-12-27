// Coverage follows the exact terrain block lattice. No camera-space
// address is retained here and no map handles are passed to the worker.
#include "wind_tiles.h"
#include "streamworld_logic.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <utility>

namespace crew::windflow {
namespace {
namespace sw=streamworld;
using Key=sw::BlockKey;
using Clock=std::chrono::steady_clock;
constexpr unsigned side=kWindTileSide,cells=side*side;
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
    unsigned count=0;
    bool operator==(const Layout& o) const noexcept {
        return count==o.count && regions==o.regions;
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
struct Land {
    std::array<windground::Cell,cells> samples{};
    unsigned cursor=0;
    bool filled=false,changed=false;
    // First visit samples the centre of each tile. Then visit all
    // quadrants, recursively, never sweeping one edge before the rest.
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
    std::array<std::shared_ptr<const windground::Map>,kWindRegions> ground;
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
    std::size_t next=0,unfinished=0;
    bool dirty=false;
    void Move(const Layout& plan) {
        std::map<Key,Land> incoming;
        // Complete every allocation before extracting the old nodes.
        // If a memory-constrained frame cannot grow its survey, the
        // previous order must still point to valid terrain on retry.
        std::size_t total=0;
        for(const auto& region:plan.regions)region.Each([&](Key key,unsigned,unsigned) {
            if(!terrain.count(key))incoming.try_emplace(key);
            ++total;
        });
        order.reserve(total);
        order.clear();next=unfinished=0;
        for(const auto& region:plan.regions)region.Each([&](Key key,unsigned,unsigned) {
            if(auto old=terrain.extract(key);!old.empty())incoming.insert(std::move(old));
            auto& land=incoming.at(key);
            order.push_back({key,&land});
            if(!land.filled)++unfinished;
        });
        terrain.swap(incoming);
        layout=plan;dirty=true;
    }
    bool ReadOne(Key key,Land& land) {
        const unsigned at=land.Index();
        const double x=sw::BlockOriginX(key)+(at%side+.5)*spacing;
        const double z=sw::BlockOriginZ(key)+(at/side+.5)*spacing;
        windground::Cell sample;
        const auto r=probe(x,z,sample);
        if(r==windground::Result::busy)return false;
        if(r==windground::Result::found && std::fabs(sample.y)<=1.e5f && std::isfinite(sample.roughness)) {
            sample.known=true;
            sample.roughness=std::clamp(sample.roughness,0.f,1.f);
        } else sample={};
        auto& old=land.samples[at];
        if(old.known!=sample.known || old.y!=sample.y || old.roughness!=sample.roughness) {
            old=sample;land.changed=dirty=true;
        }
        if(++land.cursor==cells) {
            land.cursor=0;
            if(!land.filled){land.filled=true;--unfinished;}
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
        if(plan==layout){activity=nextActivity;return;}
        Move(plan);
        activity=nextActivity;
        if(probe) {
            bool available=true;
            for(unsigned i=2;i<kWindRegions;++i)plan.regions[i].Each([&](Key key,unsigned,unsigned) {
                auto& land=terrain.at(key);
                if(available && !land.cursor && !land.filled)available=ReadOne(key,land);
            });
        }
    }
    void Publish() {
        if(!dirty)return;
        auto request=std::make_shared<TileRequest>();
        request->layout=layout;
        for(unsigned i=0;i<layout.regions.size();++i) {
            const auto& r=layout.regions[i];
            if(!r.cols)continue;
            if(latest && r==latest->layout.regions[i]) {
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
void TileSurvey::Update(const float* first,const float* second,const float* moved,TileProbe probe) {
    const auto deadline=Clock::now()+std::chrono::microseconds{40};
    Layout plan;
    plan.Eye(first,moved);plan.Eye(second,moved);plan.Resolve();
    // During a transient loss of the player or the camera, the cells
    // still advance. Only a genuine mission end resets this survey.
    if(!plan.count) {
        if(state_)state_->probe=probe;
        return;
    }
    if(!state_)state_=std::make_unique<State>();
    state_->probe=probe;
    for(unsigned i=2;i<kWindRegions;++i) {
        const auto& hot=state_->layout.regions[i];
        if(!plan.Occupied(hot))plan.regions[i]=hot;
    }
    if(!(state_->layout==plan))state_->Move(plan);
    state_->Read(deadline);
}
void TileSurvey::Prepare(Input& frame) {
    if(state_) {state_->Activity(frame);state_->Publish();}
    frame.tiles=state_ ? state_->latest : nullptr;
}
void TileSurvey::Reset() noexcept {state_.reset();}

namespace {
struct Sleeping {
    std::array<Value,cells*kLevels> fluid;
    double when=0;
};
} // namespace
struct TileSolver::State {
    Solver outer;
    std::array<std::unique_ptr<Solver>,kWindRegions> patches;
    std::map<Key,Sleeping> stored;
    std::shared_ptr<const Snapshot> last;
    Layout layout;
    // Reused across region changes, not allocated on stationary steps.
    std::vector<Value> seed;
    std::vector<float> age;
    void Clear() {
        patches={};stored.clear();layout={};last.reset();
    }
    void Save(const Layout& next) {
        for(unsigned n=0;n<patches.size();++n) {
            if(!patches[n] || layout.regions[n]==next.regions[n])continue;
            layout.regions[n].Each([&](Key key,unsigned x,unsigned z) {
                auto& block=stored[key];
                if(patches[n]->CopyFlow(x,z,side,block.fluid.data()))block.when=last->seconds;
                else stored.erase(key);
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
    void Resume(const Region& r,Solver::Refinement& detail,Diagnostics& stats,double since) {
        const unsigned nx=r.cols*side,surface=nx*r.rows*side;
        seed.resize(surface*kLevels);
        age.assign(surface,-1.f);
        r.Each([&](Key key,unsigned x,unsigned z) {
            auto it=stored.find(key);
            if(it==stored.end())return;
            const auto& block=it->second;
            float elapsed=float(since-block.when);
            if(elapsed>sleepSeconds)return;
            if(elapsed>.00001f)++stats.tileRestored;else {elapsed=0.f;++stats.tileRetained;}
            for(unsigned j=0;j<side;++j) {
                const unsigned offset=(z+j)*nx+x;
                std::fill_n(age.data()+offset,side,elapsed);
                for(unsigned k=0;k<kLevels;++k)
                    std::copy_n(block.fluid.data()+(k*side+j)*side,side,seed.data()+k*surface+offset);
            }
            stored.erase(it);
        });
        detail.initial=&seed;detail.timeAway=&age;
    }
    void Refine(const Input& in,Snapshot& publication) {
        const auto& request=*in.tiles;
        const bool move=!(layout==request.layout);
        auto& stats=publication.stats;
        if(move && last)Save(request.layout);
        const auto previous=layout;
        layout=request.layout;
        for(unsigned n=0;n<patches.size();++n) {
            const auto& r=layout.regions[n];
            if(!r.cols){patches[n].reset();continue;}
            ++stats.tileRegions;
            stats.tileActive+=r.cols*r.rows;
            Input child;
            child.bounds=r.Bounds(in.bounds.ground);
            child.mission=in.mission;child.serial=in.serial;child.seconds=in.seconds;
            child.dt=in.dt;child.inflow=in.inflow;child.rain=in.rain;child.datum=in.datum;
            child.buildings=in.buildings;child.ground=request.ground[n];
            Solver::Refinement detail;
            detail.forces=&in.forces;
            // Import the PREVIOUS exterior. This step's local sources
            // must not be replayed on top of themselves after a move.
            detail.exterior=last ? last->grid.get() : nullptr;
            detail.vents=&publication.vents;
            if(!(r==previous.regions[n]))
                Resume(r,detail,stats,in.seconds-(std::min)(in.dt,.35f));
            if(!patches[n])patches[n]=std::make_unique<Solver>();
            auto fine=patches[n]->Step(child,&detail);
            if(fine) {
                publication.detail[n]=fine->grid;
                stats.tileSurveyed+=fine->stats.known;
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
        if(s.layout.count)s.Clear();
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
