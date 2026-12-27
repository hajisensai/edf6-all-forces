// Each pressure zone mixes air and exchanges mass through its verified
// apertures. Use the actual facade normals, area and height of each opening.
// External loading comes from the mission solver, never the listener.
#include "wind_vents.h"
#include "atmosphere.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <utility>

namespace crew::windflow {
namespace {
using buildingair::Block;
using buildingair::Opening;
using buildingair::Scene;
constexpr float kMaxSpeed=36.f;
constexpr float kInitialMin=std::numeric_limits<float>::max();
constexpr float kKernelVolume=1.6755161f; // integral of max(0,1-r^2) over the unit sphere

bool Finite(const float* v) noexcept {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}
bool Valid(const Opening& o) noexcept {
    if(!Finite(o.center) || !Finite(o.normal) || std::fabs(o.normal[1])>.01f ||
       !(o.width>=.05f && o.width<=32.f && o.height>=.05f && o.height<=16.f))return false;
    const float a=o.normal[0],b=o.normal[2];
    return std::fabs(a*a+b*b-1.f)<.012f;
}
bool Valid(const Block& b) noexcept {
    return Finite(b.center) && Finite(b.axisX) && Finite(b.axisZ) && Finite(b.half) &&
           b.half[0]>0.f && b.half[1]>0.f && b.half[2]>0.f &&
           b.half[0]<2000.f && b.half[1]<2000.f && b.half[2]<2000.f;
}
float Mix(float a,float b,float t) noexcept {return a+(b-a)*t;}
float ExternalPressure(const Grid& g,const std::vector<float>& p,float x,float y,float z) noexcept {
    const unsigned plane=g.nx*g.nz;
    if(p.size()!=kLevels*plane)return 0;
    const float u=std::clamp((x-g.minX)/g.dx-.5f,0.f,float(g.nx-1));
    const float v=std::clamp((z-g.minZ)/g.dz-.5f,0.f,float(g.nz-1));
    const unsigned a=unsigned(u),b=unsigned(v);
    const unsigned i=b*g.nx+a,j=i+(a+1<g.nx ? 1u : 0u);
    const unsigned dz=(b+1<g.nz ? g.nx : 0u);
    const float fu=u-float(a),fv=v-float(b);
    const float ground=Mix(Mix(g.values[i].x,g.values[j].x,fu),
                           Mix(g.values[i+dz].x,g.values[j+dz].x,fu),fv);
    const float height=(std::max)(y-ground,2.f);
    if(!std::isfinite(height))return 0;
    const float level=(std::min)(float(kLevels-1),std::log2((height+4.f)/6.f));
    const unsigned k=unsigned(level);
    const auto at=[&](unsigned n) {
        const auto* t=p.data()+plane*n;
        return Mix(Mix(t[i],t[j],fu),Mix(t[i+dz],t[j+dz],fu),fv);
    };
    const float value=Mix(at(k),at((std::min)(k+1,kLevels-1)),level-float(k));
    return std::isfinite(value) ? std::clamp(value,-3000.f,3000.f) : 0.f;
}

// A compact orifice law. Integrate the top and bottom independently so a
// single tall opening permits simultaneous warm outflow and cold inflow.
struct Face {
    double neutral=0; // room reference pressure that equalises this face (Pa)
    float rho=0,heat=0;
};
struct Port {
    Jet shape{};
    std::uint32_t part=0;
    double area=0,cd=0;
    Face halves[2];
};
struct Zone {
    float bottom=0,top=0,volume=0;
    float x0=0,x1=0,z0=0,z1=0;
    float heat=0;             // K relative to the outdoor ISA base state
    double compression=0;    // kg of transient excess gas from a blast
    atmo::AirLayer layer{};
    std::vector<Port> ports;
};
struct Extent {
    float x0=kInitialMin,x1=-kInitialMin,z0=kInitialMin,z1=-kInitialMin;
    float low=kInitialMin,high=-kInitialMin;
    float Area() const noexcept {return (std::max)(1.f,(x1-x0)*(z1-z0));}
    void Grow(float x,float y,float z,float hx,float hy,float hz) noexcept {
        x0=(std::min)(x0,x-hx);x1=(std::max)(x1,x+hx);
        z0=(std::min)(z0,z-hz);z1=(std::max)(z1,z+hz);
        low=(std::min)(low,y-hy);high=(std::max)(high,y+hy);
    }
};
struct Building {
    std::uint64_t id=0;
    float ax=1,az=0; // world unit X axis. The local Z axis is (-az,ax).
    Extent box;
    std::vector<float> floors;
    struct Wall {float x,z,y,hx,hz,hy;};
    std::vector<Wall> walls;
    void Partition(const Block& b,const float* origin) {
        if(!measured || b.half[1]<.45f || (b.half[0]>.55f && b.half[2]>.55f))return;
        const float along=std::abs(X(b.axisX[0],b.axisX[2]));
        if(along>.001f && along<.999f)return;
        const float x=b.center[0]-origin[0],z=b.center[2]-origin[2];
        walls.push_back({X(x,z),Z(x,z),b.center[1]-origin[1],
                         b.half[along>.5f ? 0 : 2],b.half[along>.5f ? 2 : 0],b.half[1]});
    }
    std::vector<Zone> zones;
    bool measured=false;
    float X(float x,float z) const noexcept {return ax*x+az*z;}
    float Z(float x,float z) const noexcept {return ax*z-az*x;}
    void Extend(const Block& block,const float* origin) {
        if(!measured) {
            const float dx=block.axisX[0],dz=block.axisX[2];
            const float length=std::sqrt(dx*dx+dz*dz);
            if(!(length>.99f && length<1.01f))return;
            box=Extent{};ax=dx/length;az=dz/length;measured=true;
        }
        const float x=block.center[0]-origin[0],z=block.center[2]-origin[2];
        const auto* u=block.axisX;
        const auto* v=block.axisZ;
        const auto* h=block.half;
        const float hx=h[0]*std::fabs(X(u[0],u[2]))+h[2]*std::fabs(X(v[0],v[2]));
        const float hz=h[0]*std::fabs(Z(u[0],u[2]))+h[2]*std::fabs(Z(v[0],v[2]));
        box.Grow(X(x,z),block.center[1]-origin[1],Z(x,z),hx,h[1],hz);
    }
    void Floor(const Block& block,const float* origin) {
        // A complete surviving horizontal slab separates air volumes. Avoid
        // inventing storeys in halls, atria, stairwells or a broken slab.
        const float level=block.center[1]-origin[1];
        const auto* h=block.half;
        if(!measured || h[1]>.55f || h[0]<.9f || h[2]<.9f ||
           level<box.low+1.f || level>box.high-1.f)return;
        const float overlap=4.f*h[0]*h[2]/box.Area();
        if(overlap<.9f || std::fabs(X(block.axisX[0],block.axisX[2]))<.999f)return;
        const float x=block.center[0]-origin[0],z=block.center[2]-origin[2];
        const float marginX=.05f*(box.x1-box.x0),marginZ=.05f*(box.z1-box.z0);
        if(X(x,z)-h[0]>box.x0+marginX || X(x,z)+h[0]<box.x1-marginX ||
           Z(x,z)-h[2]>box.z0+marginZ || Z(x,z)+h[2]<box.z1-marginZ)return;
        floors.push_back(level);
    }
    void Enclose(const Opening& o,const float* origin) {
        if(measured)return;
        const float x=o.center[0]-origin[0],z=o.center[2]-origin[2];
        const float y=o.center[1]-origin[1];
        const float nx=o.normal[0],nz=o.normal[2];
        // Openings without a surviving hull are enough to estimate a
        // mixing volume but never enough to infer an internal separator.
        box.Grow(x,y,z,std::fabs(nz)*o.width*.5f,o.height*.5f+.5f,std::fabs(nx)*o.width*.5f);
        box.Grow(x-3.f*nx,y,z,0,.5f,0);
    }
    void Divide(const Building* old) {
        if(!(box.low<box.high))return;
        std::sort(floors.begin(),floors.end());
        float bottom=box.low;
        const bool samePlace=old && std::fabs(ax-old->ax)<.02f && std::fabs(az-old->az)<.02f &&
            old->box.x0<box.x1 && box.x0<old->box.x1 && old->box.z0<box.z1 && box.z0<old->box.z1;
        auto split=[&](float top) {
            Zone r{};
            r.bottom=bottom;r.top=top;
            r.layer=atmo::LayerAt(atmo::Altitude((bottom+top)*.5f));
            r.x0=box.x0;r.x1=box.x1;r.z0=box.z0;r.z1=box.z1;
            zones.push_back(std::move(r));bottom=top;
        };
        for(const float level:floors)if(level-bottom>=.9f)split(level);
        if(box.high>bottom)split(box.high);
        // A short partition or an open doorway is not an airtight wall.
        // Split only if one intact slab spans the entire current room.
        // Revisit T junctions after their supporting wall is accepted.
        bool changed=true;
        while(changed) {
            changed=false;
            for(const auto& w:walls)for(std::size_t i=0,n=zones.size();i<n;++i) {
                auto& room=zones[i];
                if(w.y-w.hy>room.bottom+.05f || w.y+w.hy<room.top-.05f)continue;
                const bool cutX=w.hx<=.55f && w.x>room.x0+.8f && w.x<room.x1-.8f &&
                    w.z-w.hz<=room.z0+.05f && w.z+w.hz>=room.z1-.05f;
                const bool cutZ=w.hz<=.55f && w.z>room.z0+.8f && w.z<room.z1-.8f &&
                    w.x-w.hx<=room.x0+.05f && w.x+w.hx>=room.x1-.05f;
                if(!cutX && !cutZ)continue;
                auto other=room;
                if(cutX)room.x1=other.x0=w.x;
                else room.z1=other.z0=w.z;
                zones.push_back(std::move(other));changed=true;
            }
        }
        for(auto& r:zones) {
            r.volume=(std::max)(1.f,(r.top-r.bottom)*(r.x1-r.x0)*(r.z1-r.z0));
            if(!samePlace)continue;
            // Preserve energy and excess mass by actual overlapping volume
            // when a wall disappears or a floor collapses.
            const auto overlap=[](float a,float b,float c,float d){
                return (std::max)(0.f,(std::min)(b,d)-(std::max)(a,c));
            };
            for(const auto& prev:old->zones) {
                const float v=overlap(r.bottom,r.top,prev.bottom,prev.top)*
                    overlap(r.x0,r.x1,prev.x0,prev.x1)*overlap(r.z0,r.z1,prev.z0,prev.z1);
                r.heat+=prev.heat*(v/r.volume);
                r.compression+=prev.compression*(v/prev.volume);
            }
        }
    }
    Zone* Find(float x,float y,float z) noexcept {
        const float u=X(x,z),v=Z(x,z);
        Zone* best=nullptr;
        float nearest=kInitialMin;
        for(auto& r:zones) {
            const float d=std::abs(u-std::clamp(u,r.x0,r.x1))+std::abs(v-std::clamp(v,r.z0,r.z1))+
                          std::abs(y-std::clamp(y,r.bottom,r.top));
            if(d==0)return &r;
            if(d<nearest){best=&r;nearest=d;}
        }
        return best;
    }
    bool Contains(float x,float y,float z) const noexcept {
        return box.low<=y && y<=box.high && X(x,z)>=box.x0 && X(x,z)<=box.x1 &&
               Z(x,z)>=box.z0 && Z(x,z)<=box.z1;
    }
};

void Prepare(Port& w,const Zone& room,const Grid& g,const std::vector<float>& pressure,
             float inside) noexcept {
    const auto& j=w.shape;
    const float nx=j.normal[0],nz=j.normal[2];
    const float x=j.center[0]+nx*.65f,z=j.center[2]+nz*.65f;
    const float center=.5f*(room.bottom+room.top);
    for(int k=0;k<2;++k) {
        auto& f=w.halves[k];
        const float y=j.center[1]+(k ? j.halfHeight : -j.halfHeight);
        const auto sample=SampleGrid(g,x,y,z);
        f.heat=std::isfinite(sample.heat) ? std::clamp(sample.heat,-30.f,60.f) : 0.f;
        f.rho=room.layer.DensityAt(f.heat);
        const float n=sample.x*nx+sample.z*nz;
        const float tangent=sample.x*nz-sample.z*nx;
        // Normal stagnation pressure on the windward face, suction in
        // the lee. The map solver supplies the static pressure component.
        const float load=(n<=0.f ? .72f : -.35f)*n*n-.10f*tangent*tangent;
        const float dynamic=std::isfinite(load) ? .5f*f.rho*std::clamp(load,-4900.f,4900.f) : 0.f;
        const float stat=ExternalPressure(g,pressure,x,y,z);
        const float buoyancy=(f.rho-inside)*room.layer.g*(y-center);
        f.neutral=double(stat)+dynamic-buoyancy;
    }
}

constexpr double kLaminar=.002; // regularise the square root at equal pressure
double Velocity(const Face& f,double delta,double inside,double cd) noexcept {
    const double rho=delta>0 ? inside : f.rho;
    const double v=delta*cd*std::sqrt(2.0/(rho*(std::max)(std::fabs(delta),kLaminar)));
    return std::clamp(v,-double(kMaxSpeed),double(kMaxSpeed));
}
double Reference(const Zone& room,double inside,double lower,double upper,double storage,
                 double target) noexcept {
    // Monotone, bracketed solve. Newton often takes only three or four
    // evaluations. At a saturated opening, near a kink, or if an estimate
    // escapes the bracket, bisection still guarantees convergence.
    double p=.5*(lower+upper);
    for(unsigned k=0;k<54 && upper>lower;++k) {
        double sum=storage*p-target,slope=storage;
        for(const auto& w:room.ports)for(const auto& f:w.halves) {
            const double delta=p-f.neutral;
            const double rho=delta>0 ? inside : f.rho;
            const double d=std::fabs(delta);
            const double coeff=w.cd*std::sqrt(2.0/(rho*(std::max)(d,kLaminar)));
            const double v=delta*coeff;
            const double scale=w.area*rho;
            sum+=scale*std::clamp(v,-double(kMaxSpeed),double(kMaxSpeed));
            if(std::fabs(v)<kMaxSpeed)slope+=scale*coeff*(d>kLaminar ? .5 : 1.);
        }
        if(std::fabs(sum)<1.e-8)return p;
        if(sum>0)upper=p;else lower=p;
        const double next=k<12 && slope>0 ? p-sum/slope : lower;
        p=next>lower && next<upper ? next : .5*(lower+upper);
    }
    return p;
}
void Exchange(Zone& room,std::uint64_t id,const Grid& g,const std::vector<float>& pressure,
              float dt,Snapshot& out) {
    if(room.ports.empty() || !(room.layer.rho>.001f))return;
    const float inside=room.layer.DensityAt(room.heat);
    double low=1.e10,high=-1.e10;
    for(auto& w:room.ports) {
        Prepare(w,room,g,pressure,inside);
        for(const auto& f:w.halves) {
            low=(std::min)(low,f.neutral);high=(std::max)(high,f.neutral);
        }
    }
    double p=Reference(room,inside,low,high,0,0);
    double released=0;
    if(room.compression>0 && dt>0.f) {
        // Linearised adiabatic storage V/(gamma*R*T) in kg/Pa above the
        // neutral pressure. The implicit solve cannot draw out more mass
        // than an impulse put into this air volume.
        const double compliance=room.volume/(atmo::kGamma*atmo::kRAir*(room.layer.kelvin+room.heat));
        const double loaded=p+room.compression/compliance;
        const double actual=Reference(room,inside,p,loaded,compliance/dt,loaded*compliance/dt);
        const double after=(std::max)(0.,(actual-p)*compliance);
        released=(room.compression-after)/dt;
        room.compression=after<1.e-9 ? 0. : after;
        p=actual;
    }
    double incoming=0,energy=0,mass=0;
    auto& stats=out.stats;
    for(const auto& w:room.ports) {
        bool moving=false;
        for(int k=0;k<2;++k) {
            const auto& f=w.halves[k];
            const double dp=p-f.neutral;
            auto jet=w.shape;
            jet.center[1]+=k ? jet.halfHeight : -jet.halfHeight;
            jet.speed=static_cast<float>(Velocity(f,dp,inside,w.cd));
            jet.heat=jet.speed>0.f ? room.heat : f.heat;
            jet.reach=std::clamp(1.f+2.f*(std::min)(jet.halfWidth,2.f*jet.halfHeight)+1.55f*std::fabs(jet.speed),1.f,16.f);
            out.vents.push_back({id,w.part,jet});
            const double flux=w.area*jet.speed*(jet.speed>0.f ? inside : f.rho);
            mass+=flux;
            if(flux<0) {incoming-=flux;energy-=flux*f.heat;}
            moving=moving || std::fabs(jet.speed)>.005f;
            stats.maxWindowSpeed=(std::max)(stats.maxWindowSpeed,std::fabs(jet.speed));
        }
        if(moving)++stats.flowing;
    }
    stats.maxImbalance=(std::max)(stats.maxImbalance,static_cast<float>(std::fabs(mass-released)));
    if(incoming>0 && dt>0) {
        const float blend=static_cast<float>(-std::expm1(-incoming*dt/(inside*room.volume)));
        room.heat+=(static_cast<float>(energy/incoming)-room.heat)*blend;
    }
}
} // namespace

struct VentSolver::State {
    std::uint64_t mission=0,stamp=0,revision=0;
    double time=0;
    std::shared_ptr<const Scene> source;
    unsigned apertures=0,open=0;
    std::vector<Building> buildings;
    std::unordered_map<std::uint64_t,std::size_t> index;
    Building* Lookup(std::uint64_t id) noexcept {
        auto it=index.find(id);
        return it==index.end() ? nullptr : &buildings[it->second];
    }
    void Build(const Input& in,State* old) {
        source=in.buildings;
        mission=in.mission;stamp=source->stamp;revision=source->revision;
        const auto* origin=source->origin;
        if(!Finite(origin))return;
        for(const auto& o:source->openings)if(Valid(o)) {
            ++apertures;
            const auto entry=index.emplace(o.building,buildings.size());
            if(entry.second) {
                buildings.emplace_back();
                buildings.back().id=o.building;
            }
            buildings[entry.first->second].Enclose(o,origin);
        }
        if(buildings.empty())return;
        // Use surviving geometry whenever available. The estimates for
        // opening-only geometry above are discarded on the first block.
        for(const auto& b:source->blocks)if(Valid(b))if(auto* p=Lookup(b.building)) {
            p->Extend(b,origin);p->Partition(b,origin);
        }
        for(const auto& b:source->blocks)if(b.half[1]<=.55f && Valid(b))
            if(auto* p=Lookup(b.building))p->Floor(b,origin);
        for(auto& b:buildings)b.Divide(old ? old->Lookup(b.id) : nullptr);
        for(const auto& o:source->openings)if(o.open && Valid(o)) {
            auto* b=Lookup(o.building);
            Zone* room=b ? b->Find(o.center[0]-origin[0],o.center[1]-origin[1],o.center[2]-origin[2]) : nullptr;
            if(!room)continue;
            Port w{};w.part=o.part;w.cd=o.broken ? .57 : .62;
            w.area=double(o.width)*o.height*.5;
            auto& j=w.shape;
            for(unsigned i=0;i<3;++i)j.center[i]=o.center[i]-origin[i];
            const float norm=std::sqrt(o.normal[0]*o.normal[0]+o.normal[2]*o.normal[2]);
            j.normal[0]=o.normal[0]/norm;j.normal[2]=o.normal[2]/norm;
            j.halfWidth=o.width*.5f;j.halfHeight=o.height*.25f;
            room->ports.push_back(w);++open;
        }
    }
    void Inject(const Force& f) noexcept {
        if(!Finite(f.point) || !std::isfinite(f.radius+f.impulse.x+f.impulse.y+f.impulse.z+f.impulse.heat+f.expansion) || !(f.radius>0.f))return;
        if(f.impulse.heat==0.f && f.expansion<=0.f)return;
        const auto* q=f.point;
        // A pulse belongs to one room only. Other buildings feel it via
        // the outdoor velocity and pressure field, never a duplicate source.
        Zone* best=nullptr;
        for(auto& b:buildings)if(b.Contains(q[0],q[1],q[2])) {
            Zone* const r=b.Find(q[0],q[1],q[2]);
            if(r && (!best || r->volume<best->volume))best=r;
        }
        if(!best)return;
        const float r=(std::min)(f.radius,100.f);
        const float size=(std::min)(1.f,(best->top-best->bottom)/r);
        const float fill=(std::min)(1.f,kKernelVolume*r*r*r*size/best->volume);
        best->heat=std::clamp(best->heat+fill*f.impulse.heat,-30.f,60.f);
        if(f.expansion>0.f && best->layer.rho>.001f) {
            const double volume=best->volume;
            const double speed=(std::min)(f.expansion,70.f);
            const double compliance=volume/(atmo::kGamma*atmo::kRAir*(best->layer.kelvin+best->heat));
            const double excess=.5*best->layer.rho*speed*speed*fill;
            best->compression=(std::min)(best->compression+excess*compliance,3000.*compliance);
        }
    }
};
VentSolver::VentSolver()=default;
VentSolver::~VentSolver()=default;
VentSolver::VentSolver(VentSolver&&) noexcept=default;
VentSolver& VentSolver::operator=(VentSolver&&) noexcept=default;
void VentSolver::Step(const Input& input,const std::vector<float>& pressure,Snapshot& output) {
    output.vents.clear();
    auto& stats=output.stats;
    stats.apertures=stats.open=stats.flowing=0;
    stats.maxWindowSpeed=stats.maxImbalance=0.f;
    const auto& scene=input.buildings;
    if(!scene || scene->openings.empty() || !output.grid || !output.grid->Valid() ||
       !std::isfinite(output.grid->minX+output.grid->minZ+output.grid->dx+output.grid->dz)) {
        state_.reset();return;
    }
    const bool same=state_ && input.mission==state_->mission && scene->stamp==state_->stamp &&
                    input.seconds>=state_->time;
    if(!same || state_->source!=scene || state_->revision!=scene->revision) {
        auto current=std::make_unique<State>();
        current->Build(input,same ? state_.get() : nullptr);
        state_=std::move(current);
    }
    auto& s=*state_;
    s.time=input.seconds;
    stats.apertures=s.apertures;stats.open=s.open;
    output.vents.reserve(2ull*s.open);
    const float dt=std::isfinite(input.dt) ? std::clamp(input.dt,0.f,2.f) : 0.f;
    if(dt>0) {
        // Building fabric slowly cools the air; ventilation below removes
        // a separate, measured amount of heat determined by intake mass.
        const float decay=std::exp(-dt/45.f),relax=std::exp(-dt/.55f);
        for(auto& b:s.buildings)for(auto& room:b.zones) {
            room.heat*=decay;room.compression*=relax;
        }
        for(const auto& f:input.forces)s.Inject(f);
    }
    for(auto& b:s.buildings)for(auto& room:b.zones)Exchange(room,b.id,*output.grid,pressure,dt,output);
}
} // namespace crew::windflow
