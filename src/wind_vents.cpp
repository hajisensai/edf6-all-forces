// Each pressure zone mixes air and exchanges mass through its verified
// apertures. Use the actual facade normals, area and height of each opening.
// External loading comes from the mission solver, never the listener.
#include "wind_vents.h"
#include "wind_spatial.h"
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
using buildingair::RampLink;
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
    if(!Finite(b.center) || !Finite(b.axisX) || !Finite(b.axisZ) || !Finite(b.half))return false;
    // Coplanar collision meshes have zero extent on one axis. A wall
    // or a floor still separates rooms. Lines and points do not.
    unsigned axes=0;
    for(float h:b.half) {
        if(h<0.f || h>=2000.f)return false;
        if(h>0.f)++axes;
    }
    return axes>=2;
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
    std::size_t opening=0,offset=(std::numeric_limits<std::size_t>::max)();
};
struct Passage {
    Port port;
    std::size_t a,b; // positive velocity is from a toward b
    double conductance=0,flux[2]{};
    const RampLink* ramp=nullptr; // stable until a geometry rebuild
};
struct Zone {
    float bottom=0,top=0,volume=0;
    float x0=0,x1=0,z0=0,z1=0;
    float heat=0;             // K relative to the outdoor ISA base state
    double compression=0;    // kg of transient excess gas from a blast
    atmo::AirLayer layer{};
    unsigned chamber=0;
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
    Extent box,estimate;
    std::vector<float> floors;
    struct Wall {float x,z,y,hx,hz,hy;std::uint32_t part;};
    std::vector<Wall> walls;
    void Partition(const Block& b,const float* origin) {
        if(!measured || b.half[1]<.45f || (b.half[0]>.55f && b.half[2]>.55f))return;
        const float along=std::abs(X(b.axisX[0],b.axisX[2]));
        if(along>.001f && along<.999f)return;
        const float x=b.center[0]-origin[0],z=b.center[2]-origin[2];
        walls.push_back({X(x,z),Z(x,z),b.center[1]-origin[1],
                         b.half[along>.5f ? 0 : 2],b.half[along>.5f ? 2 : 0],b.half[1],b.part});
    }
    // One measured storey need not have a second room. Four complete
    // surviving walls also establish an interior. Do not turn a bounding
    // box alone or a partial facade into certified indoor space.
    bool Enclosed() const noexcept {
        unsigned sides=0;
        for(const auto& w:walls) {
            if(w.y-w.hy>box.low+.05f || w.y+w.hy<box.high-.05f)continue;
            if(w.hx<=.55f && w.z-w.hz<=box.z0+.05f && w.z+w.hz>=box.z1-.05f) {
                if(w.x-w.hx<=box.x0+.05f)sides|=1;
                if(w.x+w.hx>=box.x1-.05f)sides|=2;
            }
            if(w.hz<=.55f && w.x-w.hx<=box.x0+.05f && w.x+w.hx>=box.x1-.05f) {
                if(w.z-w.hz<=box.z0+.05f)sides|=4;
                if(w.z+w.hz>=box.z1-.05f)sides|=8;
            }
        }
        return sides==15;
    }
    std::vector<Zone> zones;
    std::vector<Passage> passages;
    std::vector<RampLink> ramps;
    // A verified open deck is a mixing volume, not a closed room. Only
    // divide the former estimate if the whole set of measured deck
    // intervals is unambiguous and every adjacent pair has a real route.
    bool Decks(float datum) {
        if(ramps.empty() || zones.size()!=1 || Enclosed())return false;
        std::vector<std::pair<float,float>> levels;
        for(const auto& r:ramps) {
            if(r.part!=ramps.front().part || !(r.lower<r.lowerRoof && r.lowerRoof<=r.upper &&
               r.upper<r.upperRoof && r.height>0 && r.width>0 && r.run>0) ||
               !std::isfinite(r.lower+r.lowerRoof+r.upper+r.upperRoof+r.width+r.height+r.run))return false;
            levels.emplace_back(r.lower,r.lowerRoof);levels.emplace_back(r.upper,r.upperRoof);
        }
        std::sort(levels.begin(),levels.end());
        levels.erase(std::unique(levels.begin(),levels.end()),levels.end());
        for(std::size_t i=1;i<levels.size();++i) {
            if(levels[i-1].second>levels[i].first)return false;
            if(std::none_of(ramps.begin(),ramps.end(),[&](const RampLink& r) {
                return r.lower==levels[i-1].first && r.upper==levels[i].first;
            }))return false;
        }
        zones.clear();
        for(const auto& level:levels) {
            auto& z=zones.emplace_back();
            z.bottom=level.first;z.top=level.second;
            z.layer=atmo::LayerAt(.5f*(z.bottom+z.top)+datum);
            z.x0=box.x0;z.x1=box.x1;z.z0=box.z0;z.z1=box.z1;
        }
        return true;
    }
    void ConnectDecks() {
        for(const auto& r:ramps) {
            const auto find=[&](float floor) {
                return std::size_t(std::find_if(zones.begin(),zones.end(),
                    [&](const Zone& zone){return zone.bottom==floor;})-zones.begin());
            };
            const auto a=find(r.lower),b=find(r.upper);
            if(a>=zones.size() || b>=zones.size() || a==b)continue;
            // The geometric throat is perpendicular to the incline. Two
            // equal-area samples at their actual vertical centroids allow
            // counterflow. The same orifice coefficient is used as for
            // intact doors. This is not a horizontal GPU window jet.
            const double cosine=r.run/std::hypot(double(r.run),double(r.upperRoof)-r.lowerRoof);
            Port p{};p.part=r.part;p.cd=.62;p.area=.5*r.width*r.height*cosine;
            p.shape.center[0]=r.x;p.shape.center[2]=r.z;
            p.shape.center[1]=.5f*(r.lowerRoof+r.upperRoof-r.height);
            p.shape.halfHeight=float(.25*r.height*cosine*cosine);
            passages.push_back({p,a,b});passages.back().ramp=&r;
        }
    }
    // A verified aperture through the slab that actually split the room
    // connects its two neighbours. Do not classify a recessed facade or
    // an unrelated thin fitting as an indoor connection.
    bool Link(const Port& port) {
        const auto& j=port.shape;
        const float u=X(j.center[0],j.center[2]),v=Z(j.center[0],j.center[2]);
        const float nu=X(j.normal[0],j.normal[2]),nv=Z(j.normal[0],j.normal[2]);
        for(const auto& w:walls) {
            if(w.part!=port.part || std::abs(j.center[1]-w.y)+2.f*j.halfHeight>w.hy+.08f)continue;
            const bool xWall=std::abs(nu)>.999f && w.hx<=.55f && std::abs(u-w.x)<=w.hx+.08f &&
                             std::abs(v-w.z)+j.halfWidth<=w.hz+.08f;
            const bool zWall=std::abs(nv)>.999f && w.hz<=.55f && std::abs(v-w.z)<=w.hz+.08f &&
                             std::abs(u-w.x)+j.halfWidth<=w.hx+.08f;
            if(!xWall && !zWall)continue;
            const float centre=xWall ? w.x : w.z;
            const float tangent=xWall ? v : u;
            std::size_t low=zones.size(),high=zones.size();
            for(std::size_t i=0;i<zones.size();++i) {
                const auto& r=zones[i];
                if(j.center[1]<r.bottom || j.center[1]>r.top ||
                   tangent<(xWall ? r.z0 : r.x0) || tangent>(xWall ? r.z1 : r.x1))continue;
                if((xWall ? r.x1 : r.z1)==centre)low=i;
                if((xWall ? r.x0 : r.z0)==centre)high=i;
            }
            if(low==zones.size() || high==zones.size() || low==high)continue;
            if((xWall ? nu : nv)<0)std::swap(low,high);
            passages.push_back({port,low,high});
            return true;
        }
        return false;
    }
    bool measured=false;
    float X(float x,float z) const noexcept {return ax*x+az*z;}
    float Z(float x,float z) const noexcept {return ax*z-az*x;}
    void Extend(const Block& block,const float* origin) {
        if(!measured) {
            const float dx=block.axisX[0],dz=block.axisX[2];
            const float length=std::sqrt(dx*dx+dz*dz);
            if(!(length>.99f && length<1.01f))return;
            estimate=box;box=Extent{};ax=dx/length;az=dz/length;measured=true;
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
    void Divide(const Building* old,float datum) {
        if(measured && (!(box.low<box.high) || !(box.x0<box.x1) || !(box.z0<box.z1))) {
            // A surviving facade by itself supplies no enclosed volume.
            box=estimate;ax=1;az=0;measured=false;floors.clear();walls.clear();
        }
        if(!(box.low<box.high))return;
        std::sort(floors.begin(),floors.end());
        float bottom=box.low;
        const bool samePlace=old && std::fabs(ax-old->ax)<.02f && std::fabs(az-old->az)<.02f &&
            old->box.x0<box.x1 && box.x0<old->box.x1 && old->box.z0<box.z1 && box.z0<old->box.z1;
        auto split=[&](float top) {
            Zone r{};
            r.bottom=bottom;r.top=top;
            r.layer=atmo::LayerAt((bottom+top)*.5f+datum);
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
        if(!ramps.empty() && !Decks(datum))ramps.clear();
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
Jet Stream(const Port& w,int half,double delta,double rho,float heat) noexcept {
    const auto& face=w.halves[half];
    auto jet=w.shape;
    jet.center[1]+=half ? jet.halfHeight : -jet.halfHeight;
    jet.speed=float(Velocity(face,delta,rho,w.cd));
    jet.heat=jet.speed>0.f ? heat : face.heat;
    jet.reach=std::clamp(1.f+2.f*(std::min)(jet.halfWidth,2.f*jet.halfHeight)+1.55f*std::abs(jet.speed),1.f,16.f);
    return jet;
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
    for(auto& w:room.ports) {
        w.offset=out.vents.size();
        bool moving=false;
        for(int k=0;k<2;++k) {
            const auto& f=w.halves[k];
            const double dp=p-f.neutral;
            const auto jet=Stream(w,k,dp,inside,room.heat);
            out.vents.push_back({id,w.part,jet,false,room.chamber,0});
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
// Buildings without an inter-room link keep the scalar orifice solve.
// For a connected floor each half-opening is a single signed mass flux.
// The Newton system is a graph Laplacian plus the exterior/storage
// diagonal. Matrix-free conjugate gradients cost O(rooms + doors) per
// iteration and require no dense per-building matrix.
struct Network {
    struct Node {
        double rho=0,storage=0,target=0,p=0,reference=0;
        double balance=0,diagonal=0,base=0,step=0,gradient=0,direction=0,product=0;
        double incoming=0,ambient=0,energy=0,temperature=0;
    };
    std::vector<Node> nodes;

    static double Flux(const Face& face,double delta,double rho,const Port& port,double& derivative) noexcept {
        const double upstream=delta>0 ? rho : face.rho;
        const double d=std::fabs(delta);
        const double v=Velocity(face,delta,rho,port.cd);
        const double scale=upstream*port.area;
        // Secant through a capped jet keeps the descent direction
        // defined even when all doors start out choked.
        derivative+=scale*(d>kLaminar ? .5*std::abs(v)/d :
                            port.cd*std::sqrt(2.0/(upstream*kLaminar)));
        return v*scale;
    }
    double Evaluate(Building& b) noexcept {
        for(std::size_t i=0;i<nodes.size();++i) {
            Node& n=nodes[i];
            n.balance=n.storage*n.p-n.target;
            n.diagonal=n.storage;
            for(const auto& w:b.zones[i].ports)for(const auto& f:w.halves)
                n.balance+=Flux(f,n.p-f.neutral,n.rho,w,n.diagonal);
        }
        for(auto& d:b.passages) {
            auto& a=nodes[d.a];
            auto& c=nodes[d.b];
            d.conductance=0;
            for(const auto& f:d.port.halves) {
                const double mass=Flux(f,a.p-c.p-f.neutral,a.rho,d.port,d.conductance);
                a.balance+=mass;c.balance-=mass;
            }
            a.diagonal+=d.conductance;c.diagonal+=d.conductance;
        }
        double norm=0;
        for(const auto& n:nodes)norm+=n.balance*n.balance;
        return norm;
    }
    void Solve(Building& b) noexcept {
        double norm=Evaluate(b);
        for(unsigned iteration=0;iteration<48 && norm>1.e-16;++iteration) {
            double residual=0;
            for(auto& n:nodes) {
                n.base=n.p;n.step=0;n.gradient=-n.balance;
                // A sealed component has an arbitrary pressure datum.
                // The tiny regularizer fixes its null mode only in the
                // Newton update. It is not a leak in the mass residual.
                n.diagonal+=1.e-12;
                n.direction=n.gradient/n.diagonal;
                residual+=n.gradient*n.direction;
            }
            const double stop=residual*1.e-20;
            for(std::size_t k=0;k<nodes.size() && residual>stop;++k) {
                for(auto& n:nodes)n.product=n.direction*n.diagonal;
                for(const auto& d:b.passages) {
                    auto& a=nodes[d.a];auto& c=nodes[d.b];
                    a.product-=d.conductance*c.direction;
                    c.product-=d.conductance*a.direction;
                }
                double denom=0;
                for(const auto& n:nodes)denom+=n.direction*n.product;
                if(!(denom>0))break;
                const double alpha=residual/denom;
                double remaining=0;
                for(auto& n:nodes) {
                    n.step+=alpha*n.direction;n.gradient-=alpha*n.product;
                    remaining+=n.gradient*n.gradient/n.diagonal;
                }
                const double ratio=remaining/residual;
                for(auto& n:nodes)n.direction=n.gradient/n.diagonal+n.direction*ratio;
                residual=remaining;
            }
            // The signed flux is monotone even when a door chokes.
            // A residual-only line search can get stuck on that plateau.
            // Along the Newton direction, balance dot step is the
            // derivative of convex flow work. Bracket its zero instead.
            double slope=0.;
            for(const auto& n:nodes)slope+=n.balance*n.step;
            if(!(slope<0))break;
            double next=norm,scale=1.,lo=0.,hi=0.;
            for(unsigned sample=0;sample<32;++sample) {
                for(auto& n:nodes)n.p=n.base+scale*n.step;
                next=Evaluate(b);
                double tangent=0.;
                for(const auto& n:nodes)tangent+=n.balance*n.step;
                if(next<1.e-16 || std::abs(tangent)<=-.05*slope ||
                   (next<norm*.1 && std::abs(tangent)<=-.45*slope))break;
                if(tangent>0.)hi=scale;else lo=scale;
                scale=hi>0. ? .5*(lo+hi) : 2.*lo;
            }
            norm=next;
        }
    }

    void Step(Building& b,const Grid& grid,const std::vector<float>& pressure,float dt,Snapshot& out) {
        nodes.assign(b.zones.size(),{});
        bool impulse=false;
        for(std::size_t i=0;i<nodes.size();++i) {
            auto& room=b.zones[i];auto& n=nodes[i];
            n.temperature=room.heat;
            n.rho=room.layer.DensityAt(room.heat);
            if(!(n.rho>.001))return;
            for(auto& w:room.ports)Prepare(w,room,grid,pressure,float(n.rho));
            impulse|=room.compression>0 && dt>0.f;
        }
        for(auto& d:b.passages) {
            const auto& room=b.zones[d.a];
            const auto& j=d.port.shape;
            const auto& a=nodes[d.a];const auto& c=nodes[d.b];
            for(int i=0;i<2;++i) {
                auto& face=d.port.halves[i];
                face.rho=float(c.rho);
                face.heat=float(c.temperature);
                const double z=j.center[1]+(i ? j.halfHeight : -j.halfHeight);
                if(d.ramp) {
                    // Pressures refer to different elevations. Subtract
                    // each deck's own hydrostatic reference so resting
                    // ISA air cannot drive a spurious chimney current.
                    const auto& other=b.zones[d.b];
                    face.neutral=(a.rho-room.layer.rho)*room.layer.g*(z-.5*(room.bottom+room.top))-
                                 (c.rho-other.layer.rho)*other.layer.g*(z-.5*(other.bottom+other.top));
                } else face.neutral=(a.rho-c.rho)*room.layer.g*(z-.5*(room.bottom+room.top));
            }
        }
        Solve(b);
        if(impulse) {
            for(std::size_t i=0;i<nodes.size();++i) {
                auto& n=nodes[i];const auto& room=b.zones[i];
                n.reference=n.p;
                n.storage=room.volume/(atmo::kGamma*atmo::kRAir*(room.layer.kelvin+room.heat)*dt);
                n.target=n.storage*n.reference+room.compression/dt;
            }
            Solve(b);
            for(std::size_t i=0;i<nodes.size();++i) {
                const auto& n=nodes[i];
                const double mass=(n.p-n.reference)*n.storage*dt;
                b.zones[i].compression=mass>1.e-9 ? mass : 0.;
            }
        }
        // Recheck the published single-precision jets, including the
        // opposite sign of every internal edge, against actual storage.
        for(auto& n:nodes)n.balance=n.storage*n.p-n.target;
        auto& stats=out.stats;
        auto emit=[&](const Port& w,std::size_t from,Passage* door) {
            bool moving=false;
            const auto* ramp=door ? door->ramp : nullptr;
            if(ramp) {
                ++stats.rampLinks;stats.rampArea+=2*w.area;
                const auto& low=b.zones[from];const auto& high=b.zones[door->b];
                out.ramps.push_back({b.id,w.part,w.shape.center[0],w.shape.center[2],low.bottom,low.top,
                    high.bottom,high.top,low.ports.size(),high.ports.size(),2*w.area,0,0,
                    ramp->ux,ramp->uz,ramp->ascending,ramp->width,ramp->height,ramp->run});
            }
            else if(door)++stats.indoorLinks;
            auto& a=nodes[from];
            for(int k=0;k<2;++k) {
                const auto& f=w.halves[k];
                const double delta=a.p-(door ? nodes[door->b].p : 0.)-f.neutral;
                const auto jet=Stream(w,k,delta,a.rho,float(a.temperature));
                if(!ramp)out.vents.push_back({b.id,w.part,jet,door!=nullptr,b.zones[from].chamber,
                                     door ? b.zones[door->b].chamber : 0u});
                const double amount=w.area*jet.speed*(jet.speed>0 ? a.rho : f.rho);
                a.balance+=amount;
                if(door) {
                    nodes[door->b].balance-=amount;
                    door->flux[k]=amount;
                    if(ramp) {
                        stats.rampMass+=std::abs(amount)*dt;
                        auto& path=out.ramps.back();
                        path.speed[k]=jet.speed;path.heat[k]=jet.heat;
                        if(amount>0)path.up+=amount*dt;
                        else path.down-=amount*dt;
                    } else stats.interRoomMass+=std::abs(amount)*dt;
                    if(amount>0)nodes[door->b].incoming+=amount;
                } else if(amount<0)a.ambient-=amount*f.heat;
                if(amount<0)a.incoming-=amount;
                if(!ramp) {
                    moving|=std::abs(jet.speed)>.005f;
                    stats.maxWindowSpeed=(std::max)(stats.maxWindowSpeed,std::abs(jet.speed));
                }
            }
            if(moving)++stats.flowing;
        };
        for(std::size_t i=0;i<nodes.size();++i)
            for(const auto& w:b.zones[i].ports)emit(w,i,nullptr);
        for(auto& d:b.passages)emit(d.port,d.a,&d);
        for(const auto& n:nodes)stats.maxImbalance=(std::max)(stats.maxImbalance,float(std::abs(n.balance)));
        if(!(dt>0))return;
        // Implicit upwind mixing. Each room retains m/(m+dt*in)
        // of its initial air. The infinity norm of the iteration matrix
        // is at most one minus the smallest retained fraction, even in
        // a closed cycle. Bound the error of the new iterate by both the
        // propagated input range and the measured change divided by that
        // fraction. A long passage cannot stop at a fixed room count.
        constexpr double precision=1.e-7;
        double bound=90.,retained=1.; // all initial anomalies lie in [-30,60] K
        for(std::size_t i=0;i<nodes.size();++i) {
            auto& n=nodes[i];
            // The pressure workspaces are no longer live. The diagonal
            // and RHS below both refer to the same implicit exchange.
            const double mass=n.rho*b.zones[i].volume;
            n.diagonal=mass+dt*n.incoming;
            n.base=mass*b.zones[i].heat;
            retained=(std::min)(retained,mass/n.diagonal);
        }
        for(;;) {
            for(auto& n:nodes)n.energy=n.ambient;
            for(const auto& d:b.passages) {
                auto& a=nodes[d.a];auto& c=nodes[d.b];
                for(double flux:d.flux) {
                    if(flux>0)c.energy+=flux*a.temperature;
                    else a.energy-=flux*c.temperature;
                }
            }
            double error=0;
            for(auto& n:nodes)if(n.incoming>0) {
                const double computed=(n.base+dt*n.energy)/n.diagonal;
                error=(std::max)(error,std::abs(n.temperature-computed));n.temperature=computed;
            }
            bound-=bound*retained;
            if(error<=precision*retained || bound<=precision)break;
        }
        for(std::size_t i=0;i<nodes.size();++i)b.zones[i].heat=float(nodes[i].temperature);
    }
};
} // namespace

// Reconstruct a field directly from the signed boundary fluxes. There
// is no extra grid per building, and no limit on apertures in a room.
// Faces are grouped by chamber before the exterior jet index is sorted.
class RoomDistribution {
    struct Band {
        float start=0,length=0;
        bool Place(float center,float half,float size) noexcept {
            length=2.f*half;
            if(!(length>0 && length<=size && center-half>=-.08f && center+half<=size+.08f))return false;
            start=std::clamp(center-half,0.f,size-length);
            return true;
        }
        // b is the indicator of the measured opening. A is the integral
        // of b minus its mean. It vanishes at both ends of this axis.
        struct Section {double b,mean,A;};
        Section At(double t,double size) const noexcept {
            const double u=t-start,m=length/size;
            const double b=u>0 && u<length ? 1. : (u==0 || u==length ? .5 : 0.);
            return {b,m,t<=0 || t>=size ? 0. : std::clamp(u,0.,double(length))-m*t};
        }
        // Exact sum of the same band translated by a constant pitch.
        // Count the whole openings to the left and evaluate the one
        // interval (or common boundary) containing the sample.
        Section Row(double t,double size,float next,unsigned repeats) const noexcept {
            const double step=double(next)-start,pitch=std::abs(step);
            const double origin=step<0 ? start+step*(repeats-1) : start;
            const double count=std::clamp(std::floor((t-origin)/pitch),0.,double(repeats-1));
            const double u=t-(origin+count*pitch);
            const double mean=double(length)*repeats/size;
            const bool shared=pitch==length && ((u==0 && count>0) || (u==length && count+1<repeats));
            const double b=(u>0 && u<length) || shared ? 1. : (u==0 || u==length) ? .5 : 0.;
            const double filled=count*length+std::clamp(u,0.,double(length));
            return {b,mean,t<=0 || t>=size ? 0. : filled-mean*t};
        }
    };
    struct Profile {
        Band horizontal,vertical;
        float outward=0,speed=0,invReach2=0;
        bool alongX=false;
        bool Project(const Chamber& r,const Jet& j,float orientation) noexcept {
            const float nx=orientation*(r.ax*j.normal[0]+r.az*j.normal[2]);
            const float nz=orientation*(r.ax*j.normal[2]-r.az*j.normal[0]);
            alongX=std::abs(nx)>.999f;
            if(!alongX && !(std::abs(nz)>.999f))return false;
            outward=(alongX ? nx : nz)>0 ? 1.f : -1.f;
            const float x=r.ax*j.center[0]+r.az*j.center[2]-r.x0;
            const float z=r.ax*j.center[2]-r.az*j.center[0]-r.z0;
            const float dx=r.x1-r.x0,dz=r.z1-r.z0;
            const float edge=outward>0 ? (alongX ? dx : dz) : 0.f;
            // The aperture can be cut into either skin of a slab.
            // An off-axis or recessed opening retains the general jet
            // sampler. Do not silently drop it from an otherwise fitted room.
            if(!(dx>0 && dz>0 && std::abs((alongX ? x : z)-edge)<=.63f &&
                 horizontal.Place(alongX ? z : x,j.halfWidth,alongX ? dz : dx) &&
                 vertical.Place(j.center[1]-r.bottom,j.halfHeight,r.top-r.bottom)))return false;
            speed=orientation*j.speed;
            invReach2=1.f/(j.reach*j.reach);
            return true;
        }
    };
    struct Range {std::size_t first=0,end=0;bool regular=true;unsigned repeats=1;};
    static_assert(sizeof(std::size_t)<8 || sizeof(Range)==24,"repeat count fits the existing room stride");
    std::vector<Profile> faces;
    std::vector<Range> rooms;
    // Compress only a provably identical repeated sequence of signed
    // profiles. Check every face, including the last. Any unequal speed,
    // stagger, overlap or missing opening keeps the direct evaluation.
    unsigned Repeats(const Range& r) const noexcept {
        const auto count=r.end-r.first;
        if(count<64 || count>(std::numeric_limits<unsigned>::max)())return 1;
        const auto* p=faces.data()+r.first;
        const auto same=[](const Profile& a,const Profile& b) {
            return a.alongX==b.alongX && a.outward==b.outward && a.speed==b.speed &&
                   a.invReach2==b.invReach2 && a.horizontal.length==b.horizontal.length &&
                   a.vertical.start==b.vertical.start && a.vertical.length==b.vertical.length;
        };
        std::size_t stride=1;
        while(stride<=count/4 && !same(p[0],p[stride]))++stride;
        if(stride>count/4 || count%stride)return 1;
        for(std::size_t i=0;i<stride;++i) {
            const auto& seed=p[i];
            const double start=seed.horizontal.start;
            const double step=double(p[i+stride].horizontal.start)-start;
            if(std::abs(step)<seed.horizontal.length)return 1;
            for(std::size_t j=i+stride,k=1;j<count;j+=stride,++k)
                if(!same(seed,p[j]) || p[j].horizontal.start!=start+step*double(k))return 1;
        }
        return static_cast<unsigned>(count/stride);
    }
public:
    explicit RoomDistribution(Snapshot& snapshot) {
        const auto& bounds=*snapshot.chambers;
        rooms.resize(bounds.size());
        for(const auto& v:snapshot.vents) {
            if(v.negative)++rooms[v.negative-1].end;
            if(v.positive)++rooms[v.positive-1].end;
        }
        std::size_t total=0;
        for(auto& r:rooms) {
            const auto count=r.end;
            r.first=r.end=total;total+=count;
        }
        faces.resize(total);
        const auto project=[&](unsigned id,const Jet& jet,float sign) {
            if(!id)return;
            auto& room=rooms[id-1];
            if(!faces[room.end++].Project(bounds[id-1],jet,sign))room.regular=false;
        };
        for(const auto& v:snapshot.vents) {
            project(v.negative,v.jet,1.f);
            project(v.positive,v.jet,-1.f);
        }
        for(auto& room:rooms)if(room.end!=room.first) {
            if(!room.regular){++snapshot.stats.irregularRooms;continue;}
            room.repeats=Repeats(room);
            ++snapshot.stats.spatialRooms;
            snapshot.stats.spatialFaces+=room.end-room.first;
        }
    }

    bool Evaluate(std::size_t index,const Chamber& r,float px,float py,float pz,Value& result) const noexcept {
        const auto& range=rooms[index];
        if(!range.regular || range.end==range.first)return false;
        const double x=r.ax*px+r.az*pz-r.x0,z=r.ax*pz-r.az*px-r.z0,y=py-r.bottom;
        const double dx=r.x1-r.x0,dz=r.z1-r.z0,dy=r.top-r.bottom;
        double vx=0,vy=0,vz=0;
        const auto count=range.end-range.first;
        const auto stride=range.repeats==1 ? count : count/range.repeats;
        for(auto i=range.first;i<range.first+stride;++i) {
            const auto& face=faces[i];
            if(!face.speed)continue;
            const double depth=face.alongX ? dx : dz;
            const double pos=face.alongX ? x : z;
            const double d=std::clamp(face.outward>0 ? depth-pos : pos,0.,depth);
            const auto tangent=face.alongX ? z : x,span=face.alongX ? dz : dx;
            const auto a=range.repeats==1 ? face.horizontal.At(tangent,span) :
                         face.horizontal.Row(tangent,span,faces[i+stride].horizontal.start,range.repeats);
            const auto b=face.vertical.At(y,dy);
            // d increases inward. g decays on the jet's throw length
            // and reaches zero on the opposite wall. The normal velocity
            // is exact at the opening and zero elsewhere on that wall.
            const double t=1.-d/depth,q=1./(1.+d*d*face.invReach2);
            const double g=t*q,dg=-q/depth-2.*d*face.invReach2*q*g;
            const double mean=a.mean*b.mean;
            const double normal=face.speed*(t*mean+g*(a.b*b.b-mean));
            // Transverse divergence is speed*g'*(a.b*b.b-mean), exactly
            // cancelling the varying part of the normal derivative. Each
            // face contributes the uniform divergence Q / room volume.
            const double scale=.5*face.speed*dg;
            const double across=scale*a.A*(b.b+b.mean);
            vy+=scale*b.A*(a.b+a.mean);
            if(face.alongX){vx+=face.outward*normal;vz+=across;}
            else {vz+=face.outward*normal;vx+=across;}
        }
        if(!std::isfinite(vx+vy+vz))return false;
        result.x=float(r.ax*vx-r.az*vz);result.z=float(r.az*vx+r.ax*vz);
        result.y=float(vy);
        return true;
    }
};

bool RoomVelocity(const Snapshot& snapshot,unsigned chamber,float x,float y,float z,Value& air) noexcept {
    return snapshot.indoor && snapshot.chambers && chamber && chamber<=snapshot.chambers->size() &&
           snapshot.indoor->Evaluate(chamber-1,(*snapshot.chambers)[chamber-1],x,y,z,air);
}

// Some stock models combine several storeys or even an entire station
// in one part. Two facing apertures with a verified clear prism support
// a local through-flow, but are not proof of a complete enclosed room.
class ThroughField {
    struct Half {
        float first=0,last=0,entry=0,exit=0;
    };
    struct Route {
        float start[3]{},nx=0,nz=0,depth=0,halfWidth=0,halfHeight=0,kelvin=0;
        Half section[2]{};
        int SectionAt(float x,float y,float z,double& along,double& across) const noexcept {
            const double dx=x-start[0],dz=z-start[2],dy=y-start[1];
            along=dx*nx+dz*nz;across=dz*nx-dx*nz;
            if(along<0 || along>depth || std::fabs(across)>=halfWidth || std::fabs(dy)>=halfHeight)return -1;
            return dy>=0 ? 1 : 0;
        }
    };
    std::vector<Route> paths;
    FootprintIndex index;
public:
    void Add(const Released* from,const Released* to,const atmo::AirLayer& layer,Diagnostics& stats) {
        const float kelvin=layer.kelvin;
        const auto& a=from->jet;const auto& b=to->jet;
        const float nx=-a.normal[0],nz=-a.normal[2];
        const float dx=b.center[0]-a.center[0],dz=b.center[2]-a.center[2];
        const float depth=nx*dx+nz*dz,side=nx*dz-nz*dx;
        const float dy=b.center[1]-a.center[1];
        if(!(depth>.95f && b.normal[0]*nx+b.normal[2]*nz>.99999f && std::abs(side)<.03f &&
             std::abs(dy)<.03f && std::abs(a.halfWidth-b.halfWidth)<.01f &&
             std::abs(a.halfHeight-b.halfHeight)<.01f && kelvin>60.f))return;
        Route r{};
        r.halfWidth=(std::min)(a.halfWidth,b.halfWidth)-std::abs(side)*.5f;
        r.halfHeight=2.f*(std::min)(a.halfHeight,b.halfHeight)-std::abs(dy)*.5f;
        if(!(r.halfWidth>0 && r.halfHeight>0))return;
        r.start[0]=a.center[0]-.5f*side*nz;r.start[2]=a.center[2]+.5f*side*nx;
        r.start[1]=.5f*(a.center[1]+a.halfHeight+b.center[1]+b.halfHeight);
        r.nx=nx;r.nz=nz;r.depth=depth;r.kelvin=kelvin;
        double rate=0;
        for(unsigned i=0;i<2;++i) {
            const auto& low=from[i].jet;const auto& high=to[i].jet;
            auto& h=r.section[i];h={-low.speed,high.speed,low.heat,high.heat};
            // A pair of open mouths can both be inlets or both outlets.
            // Count only the common part that continues in one direction.
            if(h.first*h.last>0 && std::abs(h.first)>.005f && std::abs(h.last)>.005f) {
                const auto first=std::abs(h.first)*layer.DensityAt(h.entry);
                const auto last=std::abs(h.last)*layer.DensityAt(h.exit);
                rate+=2.*r.halfWidth*r.halfHeight*(std::min)(first,last);
            }
        }
        if(rate>0){++stats.throughPairs;stats.throughMassRate+=rate;}
        paths.push_back(r);
    }
    std::size_t Finish() {
        index.Build(paths.size(),[&](std::size_t i) {
            const auto& r=paths[i];
            const float u=r.start[0]*r.nx+r.start[2]*r.nz;
            const float v=r.start[2]*r.nx-r.start[0]*r.nz;
            return FootprintIndex::Bounds{r.nx,r.nz,u,u+r.depth,v-r.halfWidth,v+r.halfWidth};
        });
        return paths.size();
    }
    bool SameSection(const float* a,const float* b) const noexcept {
        // A mouth can carry a cold intake and warm exhaust at the
        // same time. Both positions must belong to the same half of
        // every intersecting route, irrespective of candidate order.
        bool same=true;
        for(const auto* point:{a,b}) {
            index.Visit(paths.size(),point[0],point[2],[&](std::size_t i) {
                if(!same)return;
                double along=0,across=0;
                const auto u=paths[i].SectionAt(a[0],a[1],a[2],along,across);
                const auto v=paths[i].SectionAt(b[0],b[1],b[2],along,across);
                if(u!=v)same=false;
            });
            if(!same)break;
        }
        return same;
    }
    bool Evaluate(float x,float y,float z,Value& out) const noexcept {
        double vx=0,vz=0,energy=0,weight=0;
        index.Visit(paths.size(),x,z,[&](std::size_t i) {
            const auto& r=paths[i];
            double along=0,across=0;
            const auto half=r.SectionAt(x,y,z,along,across);
            if(half<0)return;
            const auto& h=r.section[half];
            if(!h.first && !h.last)return;
            // At a common elevation and pressure, rho is proportional to
            // 1/T. Interpolate mass flux and temperature independently.
            // Side exchange balances any difference of the two end fluxes:
            // dF/ds + d(-cross*dF/ds)/dcross = 0. The end profile has
            // zero slope, so it reproduces each orifice velocity exactly.
            const double u=along/r.depth,t=u*u*(3.-2.*u),dt=6.*u*(1.-u)/r.depth;
            const double first=h.first/(double(r.kelvin)+h.entry);
            const double last=h.last/(double(r.kelvin)+h.exit);
            const double heat=h.entry+t*(h.exit-h.entry),temp=r.kelvin+heat;
            const double axial=(first+t*(last-first))*temp;
            const double lateral=-across*dt*(last-first)*temp;
            vx+=r.nx*axial-r.nz*lateral;
            vz+=r.nz*axial+r.nx*lateral;
            const double passing=std::abs(first)+std::abs(last);
            energy+=passing*heat;weight+=passing;
        });
        if(!(weight>0) || !std::isfinite(vx+vz+energy))return false;
        out={float(vx),0.f,float(vz),float(energy/weight)};
        return true;
    }
};

bool Snapshot::SharesAir(const float* listener,const float* cell) const noexcept {
    if(!listener || !cell || !Finite(listener) || !Finite(cell))return false;
    const auto room=ChamberAt(listener[0],listener[1],listener[2]);
    if(room!=ChamberAt(cell[0],cell[1],cell[2]))return false;
    if(room)return true;
    if(stats.sealedHalls && BlockedByHall(listener,cell))return false;
    if(rampIndex) {
        double a[3]{},b[3]{};
        const auto* from=RampAt(listener[0],listener[1],listener[2],a);
        const auto* to=RampAt(cell[0],cell[1],cell[2],b);
        if(from!=to || (from && (a[1]<0)!=(b[1]<0)))return false;
    }
    return !through || through->SameSection(listener,cell);
}

bool ThroughVelocity(const Snapshot& snapshot,float x,float y,float z,Value& air) noexcept {
    return snapshot.through && snapshot.through->Evaluate(x,y,z,air);
}

struct VentSolver::State {
    Network network;
    std::uint64_t mission=0,stamp=0,revision=0;
    double time=0;
    float datum=0;
    std::shared_ptr<const Scene> source;
    std::shared_ptr<const std::vector<Chamber>> chambers;
    unsigned apertures=0,open=0;
    std::vector<Building> buildings;
    std::unordered_map<std::uint64_t,std::size_t> index;
    FootprintIndex blocks;
    std::shared_ptr<const FootprintIndex> chamberIndex,rampIndex;
    struct Pair {const Port* a;const Port* b;atmo::AirLayer layer;};
    std::vector<Pair> pairs;
    std::size_t aligned=0;
    std::vector<Zone> sealed;
    void Enclose(std::vector<Chamber>& planes,State* old) {
        // The measured volume is independent of the facade pressure
        // estimate. It contains no admitted open passage. Cache only its
        // thermodynamic state when placements survive structural changes.
        sealed.reserve(source->enclosures.size());
        for(const auto& r:source->enclosures) {
            Zone cell{};
            cell.bottom=r.bottom;cell.top=r.top;
            cell.volume=(r.x1-r.x0)*(r.z1-r.z0)*(r.top-r.bottom);
            cell.layer=atmo::LayerAt(datum+.5f*(r.bottom+r.top));
            if(old)for(std::size_t i=0;i<old->sealed.size();++i) {
                const auto& q=old->source->enclosures[i];
                if(q.building!=r.building || q.ax!=r.ax || q.az!=r.az || q.x0!=r.x0 || q.x1!=r.x1 ||
                   q.z0!=r.z0 || q.z1!=r.z1 || q.bottom!=r.bottom || q.top!=r.top)continue;
                cell.heat=old->sealed[i].heat;cell.compression=old->sealed[i].compression;
                break;
            }
            planes.push_back({r.ax,r.az,r.x0,r.x1,r.z0,r.z1,r.bottom,r.top,cell.volume});
            cell.chamber=static_cast<unsigned>(planes.size());
            sealed.push_back(std::move(cell));
        }
    }
    Building* Lookup(std::uint64_t id) noexcept {
        auto it=index.find(id);
        return it==index.end() ? nullptr : &buildings[it->second];
    }
    void Build(const Input& in,State* old) {
        source=in.buildings;
        mission=in.mission;stamp=source->stamp;revision=source->revision;datum=in.datum;
        const auto* origin=source->origin;
        if(!Finite(origin))return;
        for(const auto& o:source->openings)if(Valid(o)) {
            ++apertures;
            const auto ordinal=std::size_t(&o-source->openings.data())+1;
            if(o.opposite>ordinal && o.opposite<=source->openings.size()) {
                const auto& peer=source->openings[o.opposite-1];
                if(peer.opposite==ordinal && peer.building==o.building && peer.part==o.part && Valid(peer))++aligned;
            }
            const auto entry=index.emplace(o.building,buildings.size());
            if(entry.second) {
                buildings.emplace_back();
                buildings.back().id=o.building;
            }
            buildings[entry.first->second].Enclose(o,origin);
        }
        if(buildings.empty() && source->enclosures.empty())return;
        // Use surviving geometry whenever available. The estimates for
        // opening-only geometry above are discarded on the first block.
        for(const auto& b:source->blocks)if(Valid(b))if(auto* p=Lookup(b.building)) {
            p->Extend(b,origin);p->Partition(b,origin);
        }
        for(const auto& b:source->blocks)if(b.half[1]<=.55f && Valid(b))
            if(auto* p=Lookup(b.building))p->Floor(b,origin);
        for(const auto& r:source->ramps)if(auto* b=Lookup(r.building)) {
            // Exclude an intruding, separately placed object even if the
            // original mesh and its own movable neighbours were clear.
            bool clear=true;
            for(const auto& p:source->blocks) {
                if(p.building==r.building)continue;
                const float y=p.center[1]-origin[1];
                if(y+p.half[1]<=r.lower || y-p.half[1]>=r.upperRoof)continue;
                const float x=p.center[0]-origin[0]-r.x,z=p.center[2]-origin[2]-r.z;
                const float a=std::abs(r.ux*p.axisX[0]+r.uz*p.axisX[2]);
                const float c=std::abs(r.ux*p.axisX[2]-r.uz*p.axisX[0]);
                if(std::abs(r.ux*x+r.uz*z)<.5f*r.width+a*p.half[0]+c*p.half[2] &&
                   std::abs(r.ux*z-r.uz*x)<.5f*r.run+c*p.half[0]+a*p.half[2]){clear=false;break;}
            }
            if(clear && b->measured)b->ramps.push_back(r);
        }
        // A parallel route can replace a blocked one. Losing the only
        // link to a storey must not silently attach its exterior windows
        // to whichever surviving deck happens to be nearest.
        for(const auto& r:source->ramps)if(auto* b=Lookup(r.building)) {
            if(!b->ramps.empty() && std::none_of(b->ramps.begin(),b->ramps.end(),[&](const RampLink& live) {
                return live.lower==r.lower && live.upper==r.upper && live.lowerRoof==r.lowerRoof &&
                       live.upperRoof==r.upperRoof && live.part==r.part;
            }))b->ramps.clear();
        }
        std::shared_ptr<std::vector<Chamber>> planes;
        for(auto& b:buildings) {
            b.Divide(old ? old->Lookup(b.id) : nullptr,datum);
            // Opening-only volume estimates cannot prove a solid wall.
            if(!b.measured || !b.ramps.empty() || (b.zones.size()<2 && !b.Enclosed()))continue;
            if(!planes)planes=std::make_shared<std::vector<Chamber>>();
            for(auto& r:b.zones) {
                planes->push_back({b.ax,b.az,r.x0,r.x1,r.z0,r.z1,r.bottom,r.top,r.volume});
                r.chamber=static_cast<unsigned>(planes->size());
            }
        }
        if(!source->enclosures.empty()) {
            if(!planes)planes=std::make_shared<std::vector<Chamber>>();
            Enclose(*planes,old);
        }
        if(planes) {
            auto cells=std::make_shared<FootprintIndex>();
            cells->Build(planes->size(),[&](std::size_t i) {
                const auto& r=(*planes)[i];
                return FootprintIndex::Bounds{r.ax,r.az,r.x0,r.x1,r.z0,r.z1};
            });
            chamberIndex=std::move(cells);chambers=std::move(planes);
        }
        blocks.Build(buildings.size(),[&](std::size_t i) {
            const auto& b=buildings[i];const auto& e=b.box;
            return FootprintIndex::Bounds{b.ax,b.az,e.x0,e.x1,e.z0,e.z1};
        });
        Openings(*source);
    }
    void Openings(const Scene& scene) {
        const auto* origin=scene.origin;
        for(const auto& o:scene.openings)if(o.open && Valid(o)) {
            auto* b=Lookup(o.building);
            Zone* room=b ? b->Find(o.center[0]-origin[0],o.center[1]-origin[1],o.center[2]-origin[2]) : nullptr;
            if(!room)continue;
            Port w{};w.part=o.part;w.cd=o.broken ? .57 : .62;
            if(!room->chamber && o.opposite && o.opposite<=scene.openings.size())
                w.opening=std::size_t(&o-scene.openings.data())+1;
            w.area=double(o.width)*o.height*.5;
            auto& j=w.shape;
            for(unsigned i=0;i<3;++i)j.center[i]=o.center[i]-origin[i];
            const float norm=std::sqrt(o.normal[0]*o.normal[0]+o.normal[2]*o.normal[2]);
            j.normal[0]=o.normal[0]/norm;j.normal[2]=o.normal[2]/norm;
            j.halfWidth=o.width*.5f;j.halfHeight=o.height*.25f;
            if(!b->Link(w))room->ports.push_back(w);
            ++open;
        }
        for(auto& b:buildings)if(!b.ramps.empty())b.ConnectDecks();
        // Both mouths must be live in this exact publication. The port
        // vectors are now fixed until the next opening refresh.
        if(!aligned || !open)return;
        std::vector<const Port*> active(scene.openings.size());
        for(const auto& b:buildings)if(b.zones.size()==1) {
            const auto& r=b.zones.front();
            for(const auto& port:r.ports)if(port.opening) {
                const auto& w=scene.openings[port.opening-1];
                const auto& peer=scene.openings[w.opposite-1];
                if(peer.opposite!=port.opening || peer.building!=b.id || peer.part!=w.part)continue;
                if(const auto* other=active[w.opposite-1])pairs.push_back({other,&port,r.layer});
                active[port.opening-1]=&port;
            }
        }
    }
    void Refresh(const std::shared_ptr<const Scene>& scene) {
        // The collision mask changed while the measured geometry was
        // identical. Keep the exact thermodynamic state and room indices.
        pairs.clear();
        for(auto& b:buildings) {
            b.passages.clear();
            for(auto& room:b.zones)room.ports.clear();
        }
        open=0;
        Openings(*scene);
        source=scene;revision=scene->revision;
    }
    void Inject(const Force& f) noexcept {
        if(!Finite(f.point) || !std::isfinite(f.radius+f.impulse.x+f.impulse.y+f.impulse.z+f.impulse.heat+f.expansion) || !(f.radius>0.f))return;
        if(f.impulse.heat==0.f && f.expansion<=0.f)return;
        const auto* q=f.point;
        // A pulse belongs to one room only. Other buildings feel it via
        // the outdoor velocity and pressure field, never a duplicate source.
        Zone* best=nullptr;
        if(!sealed.empty()) {
            const auto first=chambers->size()-sealed.size();
            chamberIndex->Visit(chambers->size(),q[0],q[2],[&](std::size_t i) {
                if(i>=first && source->enclosures[i-first].Contains(q[0],q[1],q[2]))best=&sealed[i-first];
            });
        }
        auto ordinal=buildings.size();
        const auto consider=[&](std::size_t i) {
            auto& b=buildings[i];
            if(!b.Contains(q[0],q[1],q[2]))return;
            Zone* const r=b.Find(q[0],q[1],q[2]);
            if(r && !b.ramps.empty() && (q[1]<r->bottom || q[1]>r->top))return;
            if(r && (!best || r->volume<best->volume || (r->volume==best->volume && i<ordinal))) {
                best=r;ordinal=i;
            }
        };
        if(!best)blocks.Visit(buildings.size(),q[0],q[2],consider);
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
float VentSolver::Interval(float elapsed) noexcept {
    return std::isfinite(elapsed) ? std::clamp(elapsed,0.f,2.f) : 0.f;
}
VentSolver::VentSolver()=default;
VentSolver::~VentSolver()=default;
VentSolver::VentSolver(VentSolver&&) noexcept=default;
VentSolver& VentSolver::operator=(VentSolver&&) noexcept=default;
void VentSolver::Step(const Input& input,const std::vector<float>& pressure,Snapshot& output) {
    output.vents.clear();output.chambers.reset();output.chamberIndex.reset();output.roomAir.clear();output.indoor.reset();
    output.through.reset();output.ramps.clear();output.rampIndex.reset();
    auto& stats=output.stats;
    stats.apertures=stats.open=stats.flowing=0;
    stats.maxWindowSpeed=stats.maxImbalance=0.f;
    stats.indoorLinks=stats.pressureRooms=0;stats.interRoomMass=0;
    stats.deckZones=stats.rampLinks=0;stats.rampArea=stats.rampMass=0;
    stats.spatialRooms=stats.spatialFaces=stats.irregularRooms=0;
    stats.alignedPairs=stats.clearPairs=stats.throughPairs=0;stats.throughMassRate=0;
    stats.sealedHalls=stats.sealedPanes=0;stats.sealedVolume=0;
    const auto& scene=input.buildings;
    if(!scene || (scene->openings.empty() && scene->enclosures.empty()) || !output.grid || !output.grid->Valid() || !std::isfinite(input.datum) ||
       !std::isfinite(output.grid->minX+output.grid->minZ+output.grid->dx+output.grid->dz)) {
        state_.reset();return;
    }
    const bool same=state_ && input.mission==state_->mission && input.datum==state_->datum && scene->stamp==state_->stamp &&
                    input.seconds>=state_->time;
    if(!same || state_->source!=scene || state_->revision!=scene->revision) {
        if(same && scene->geometryRevision && scene->geometryRevision==state_->source->geometryRevision) {
            state_->Refresh(scene);
        } else {
            auto current=std::make_unique<State>();
            current->Build(input,same ? state_.get() : nullptr);
            state_=std::move(current);
        }
    }
    auto& s=*state_;
    s.time=input.seconds;output.chambers=s.chambers;output.chamberIndex=s.chamberIndex;
    if(s.chambers)output.roomAir.resize(s.chambers->size());
    stats.apertures=s.apertures;stats.open=s.open;
    output.vents.reserve(2ull*s.open);
    const float dt=Interval(input.dt);
    if(dt>0) {
        // Building fabric slowly cools the air; ventilation below removes
        // a separate, measured amount of heat determined by intake mass.
        const float decay=std::exp(-dt/45.f),relax=std::exp(-dt/.55f);
        for(auto& b:s.buildings)for(auto& room:b.zones) {
            room.heat*=decay;room.compression*=relax;
        }
        for(auto& room:s.sealed){room.heat*=decay;room.compression*=relax;}
        for(const auto& f:input.forces)s.Inject(f);
    }
    for(auto& b:s.buildings) {
        stats.pressureRooms+=static_cast<unsigned>(b.zones.size());
        if(!b.ramps.empty())stats.deckZones+=static_cast<unsigned>(b.zones.size());
        if(b.passages.empty()) {
            for(auto& room:b.zones)Exchange(room,b.id,*output.grid,pressure,dt,output);
        } else s.network.Step(b,*output.grid,pressure,dt,output);
        if(s.chambers)for(const auto& r:b.zones)if(r.chamber)
            output.roomAir[r.chamber-1].heat=r.heat;
    }
    if(!output.ramps.empty()) {
        if(!s.rampIndex) {
            auto cells=std::make_shared<FootprintIndex>();
            cells->Build(output.ramps.size(),[&](std::size_t i) {
                const auto& path=output.ramps[i];
                const float u=path.ux*path.x+path.uz*path.z,v=path.ux*path.z-path.uz*path.x;
                const float w=.5f*path.width,d=.5f*path.run;
                return FootprintIndex::Bounds{path.ux,path.uz,u-w,u+w,v-d,v+d};
            });
            s.rampIndex=std::move(cells);
        }
        output.rampIndex=s.rampIndex;
    }
    stats.sealedHalls=s.sealed.size();
    stats.pressureRooms+=static_cast<unsigned>(s.sealed.size());
    for(std::size_t i=0;i<s.sealed.size();++i) {
        const auto& room=s.sealed[i];
        stats.sealedPanes+=scene->enclosures[i].panes;
        stats.sealedVolume+=room.volume;
        output.roomAir[room.chamber-1].heat=room.heat;
    }
    stats.alignedPairs=s.aligned;
    if(!s.pairs.empty()) {
        auto field=std::make_shared<ThroughField>();
        for(const auto& pair:s.pairs) {
            if(pair.a->offset>=output.vents.size() || pair.b->offset>=output.vents.size())continue;
            field->Add(output.vents.data()+pair.a->offset,output.vents.data()+pair.b->offset,pair.layer,stats);
        }
        stats.clearPairs=field->Finish();output.through=std::move(field);
    }
    if(!s.chambers)return;
    // Volume mean of velocity from the divergence theorem. For a mixed
    // room the uniform expansion term has zero moment about the centroid.
    // An interior door transfers one signed volume between its two rooms.
    const auto accumulate=[&](unsigned slot,const Jet& jet,float sign) {
        if(!slot)return;
        const auto& r=(*s.chambers)[slot-1];auto& air=output.roomAir[slot-1];
        const float u=.5f*(r.x0+r.x1),v=.5f*(r.z0+r.z1);
        const float rate=sign*jet.speed*4.f*jet.halfWidth*jet.halfHeight/r.volume;
        air.x+=rate*(jet.center[0]-(r.ax*u-r.az*v));
        air.y+=rate*(jet.center[1]-.5f*(r.bottom+r.top));
        air.z+=rate*(jet.center[2]-(r.az*u+r.ax*v));
    };
    for(const auto& vent:output.vents) {
        accumulate(vent.negative,vent.jet,1.f);
        accumulate(vent.positive,vent.jet,-1.f);
    }
    if(!output.vents.empty())output.indoor=std::make_shared<RoomDistribution>(output);
}
} // namespace crew::windflow
