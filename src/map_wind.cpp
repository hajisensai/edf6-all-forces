// Mission-scale finite-volume air. The three sets of face fluxes and
// pressure live off the game and render threads. Only a completed immutable
// grid is published. All internal metres are relative to the mission origin.
#include "map_wind.h"
#include "wind_vents.h"
#include "wind_spatial.h"
#include "atmosphere.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <map>
#include <utility>
#if defined(_M_X64) || defined(__SSE2__)
#include <xmmintrin.h>
#endif

namespace crew::windflow {
namespace {
constexpr float kMaxVelocity=70.f;
// Maximum horizontal support includes the ray length AND the
// half-width expanded by the aperture plume. hypot(16,1.2*(16+.12*16)).
constexpr float kJetRadius=27.f;
constexpr float kVerticalReach=4.f;
inline float Sat(float v) noexcept {return std::clamp(v,0.f,1.f);}
inline float Square(float x) noexcept {return x*x;}
inline float Safe(float v,float lo,float hi) noexcept {return std::isfinite(v) ? std::clamp(v,lo,hi) : 0.f;}
inline float Mix(float a,float b,float t) noexcept {return a+(b-a)*t;}
inline Value Mix(Value a,Value b,float t) noexcept {
    return {Mix(a.x,b.x,t),Mix(a.y,b.y,t),Mix(a.z,b.z,t),Mix(a.heat,b.heat,t)};
}
inline Value Limit(Value v) noexcept {
    if(!std::isfinite(v.x+v.y+v.z+v.heat))return {};
    const float s2=v.x*v.x+v.y*v.y+v.z*v.z;
    if(s2>kMaxVelocity*kMaxVelocity) {
        const float f=kMaxVelocity/std::sqrt(s2);
        v.x*=f;v.y*=f;v.z*=f;
    }
    v.heat=std::clamp(v.heat,-30.f,60.f);return v;
}
struct Span {
    unsigned a,b;
    float u;
    Span(float x,unsigned n) noexcept {
        const float q=std::clamp(x,0.f,float(n-1));
        a=static_cast<unsigned>(q);b=(std::min)(n-1,a+1);u=q-float(a);
    }
};
struct SquareSample {
    unsigned a,b,c,d;
    float x,z;
    SquareSample(const Span& sx,const Span& sz,unsigned nx) noexcept :
        a(sz.a*nx+sx.a),b(sz.a*nx+sx.b),c(sz.b*nx+sx.a),d(sz.b*nx+sx.b),x(sx.u),z(sz.u) {}
    Value Interpolate(const Value* v) const noexcept {
        return Mix(Mix(v[a],v[b],x),Mix(v[c],v[d],x),z);
    }
    float Floor(const Value* v) const noexcept {
        return Mix(Mix(v[a].x,v[b].x,x),Mix(v[c].x,v[d].x,x),z);
    }
};
inline unsigned Cell(float x,unsigned n) noexcept {
    return unsigned(std::clamp(x,0.f,float(n-1)));
}
// Several finite plumes can meet outside a window. Only instantiate
// the aggregate on the second actual hit. A single jet keeps its exact
// scalar update, and empty cells do not evaluate a mixing matrix.
struct JetMix {
    const Jet* first=nullptr;
    float peak=0,firstNormal=0,firstHeat=0;
    struct Sum {
        double dx=0,dz=0,total=0,heat=0,xx=0,xz=0,zz=0;
        void Include(const Jet& j,float normal,float weight,float temperature,const Value& base) noexcept {
            const float nx=j.normal[0],nz=j.normal[2];
            const float change=normal-(base.x*nx+base.z*nz)*weight;
            dx+=change*nx;dz+=change*nz;
            total+=weight;heat+=temperature;
            xx+=double(weight)*nx*nx;xz+=double(weight)*nx*nz;zz+=double(weight)*nz*nz;
        }
    };
    std::optional<Sum> inputs;
    void Add(const Jet& j,const Value& p,const Value& base) noexcept {
        const float d=p.x*j.normal[0]+p.z*j.normal[2];
        const float weight=Sat(std::fabs(d)/std::fabs(j.speed));
        if(!(weight>0))return;
        if(!first){first=&j;firstNormal=d;firstHeat=p.heat;peak=weight;return;}
        if(!inputs)inputs.emplace().Include(*first,firstNormal,peak,firstHeat,base);
        inputs->Include(j,d,weight,p.heat,base);
        peak=(std::max)(peak,weight);
    }
    void Apply(Value& flow,bool distributed) const noexcept {
        if(!first)return;
        if(!inputs) {
            if(!distributed) {
                const auto& n=first->normal;
                const float ambient=flow.x*n[0]+flow.z*n[2];
                const float change=firstNormal-ambient*peak;
                flow.x+=change*n[0];flow.z+=change*n[2];
            }
            flow.heat=flow.heat*(1.f-peak)+firstHeat;
            return;
        }
        const auto& sum=*inputs;
        if(!distributed) {
            // Largest eigenvalue of sum(coverage * n n^T). Parallel
            // streams share one normal, independent axes retain their
            // strengths. Never invert a weak transverse eigenvalue.
            const double skew=sum.xx-sum.zz;
            const double norm=.5*(sum.xx+sum.zz+std::sqrt(skew*skew+4*sum.xz*sum.xz));
            const double blend=peak/(std::max)(double(peak),norm);
            flow.x=float(flow.x+blend*sum.dx);flow.z=float(flow.z+blend*sum.dz);
        }
        flow.heat=float(flow.heat*(1.f-peak)+peak*sum.heat/sum.total);
    }
};
template<class F> void Visit(const Snapshot& s,float x,float z,float distance,F visitor) noexcept {
    if(s.vents.empty() || !s.grid || !s.grid->Valid())return;
    if(s.ventCells && s.ventCells->Visit(s.vents.size(),x,z,distance,
       [&](unsigned i){visitor(s.vents[i]);}))return;
    const auto& g=*s.grid;
    if(s.starts.size()!=g.nx*g.nz+1)return;
    const unsigned x0=Cell((x-distance-g.minX)/g.dx,g.nx),x1=Cell((x+distance-g.minX)/g.dx,g.nx);
    const unsigned z0=Cell((z-distance-g.minZ)/g.dz,g.nz),z1=Cell((z+distance-g.minZ)/g.dz,g.nz);
    for(unsigned j=z0;j<=z1;++j) {
        const unsigned end=s.starts[j*g.nx+x1+1];
        for(unsigned i=s.starts[j*g.nx+x0];i<end;++i)visitor(s.vents[i]);
    }
}
void IndexVents(Snapshot& s) {
    if(s.vents.empty())return;
    const auto& g=*s.grid;
    const auto key=[&g](const Released& r){
        return Cell((r.jet.center[2]-g.minZ)/g.dz,g.nz)*g.nx+Cell((r.jet.center[0]-g.minX)/g.dx,g.nx);
    };
    // Stable counting sort. Within a cell equal-distance ties are resolved
    // in the original building/portal order for a stationary camera.
    s.starts.assign(g.nx*g.nz+1,0u);
    for(const auto& r:s.vents)++s.starts[key(r)+1];
    for(std::size_t i=1;i<s.starts.size();++i)s.starts[i]+=s.starts[i-1];
    auto head=s.starts;
    std::vector<Released> ordered(s.vents.size());
    for(const auto& r:s.vents)ordered[head[key(r)]++]=r;
    s.vents.swap(ordered);
    if(s.vents.size()>=64 && (g.dx>32.f || g.dz>32.f)) {
        auto index=std::make_shared<LocalIndex>();
        index->Build(s.vents.size(),[&](std::size_t i){return s.vents[i].jet.center;});
        s.ventCells=std::move(index);
    }
}
} // namespace

void SourceBatch::Add(const float* at,const float* moved,float radius,const float* dir,
                      float push,float kelvin,float pulse) noexcept {
    if(!at || !moved || !(radius>0.f) || !std::isfinite(radius+push+kelvin+pulse))return;
    Force f{};
    for(unsigned j=0;j<3;++j) {
        f.point[j]=at[j]-moved[j];
        if(!(std::fabs(f.point[j])<=1.e8f))return;
    }
    f.radius=radius;f.impulse.heat=kelvin;f.expansion=pulse;
    if(dir) {
        f.impulse.x=dir[0]*push;f.impulse.y=dir[1]*push;f.impulse.z=dir[2]*push;
        if(!std::isfinite(f.impulse.x+f.impulse.y+f.impulse.z))return;
    }
    try {data.push_back(f);} catch(...) {++skipped;}
}
bool Area::Valid() const noexcept {
    return nx>=2 && nx<=kMaxX && nz>=2 && nz<=kMaxZ &&
        std::isfinite(minX+minZ+width+depth+ground) && width>=nx && depth>=nz;
}
bool Area::SameDomain(const Area& b) const noexcept {
    return nx==b.nx && nz==b.nz && minX==b.minX && minZ==b.minZ && width==b.width && depth==b.depth;
}
bool Area::Expands(const Area& old) const noexcept {
    return Valid() && old.Valid() && nx==old.nx && nz==old.nz && ground==old.ground &&
           (width>old.width || depth>old.depth) && minX<=old.minX && minZ<=old.minZ &&
           double(minX)+width>=double(old.minX)+old.width && double(minZ)+depth>=double(old.minZ)+old.depth;
}
float AltitudeAboveGround(float layer) noexcept {
    return 6.f*std::exp2(layer)-4.f;
}
Value SampleGrid(const Grid& g,float x,float y,float z) noexcept {
    if(!g.Valid() || !std::isfinite(x+y+z))return {};
    const SquareSample q(Span((x-g.minX)/g.dx-.5f,g.nx),Span((z-g.minZ)/g.dz-.5f,g.nz),g.nx);
    const auto* data=g.values.data();
    const float above=(std::max)(2.f,y-q.Floor(data));
    const Span layer(std::log2((above+4.f)/6.f),kLevels);
    const unsigned n=g.nx*g.nz;
    return Mix(q.Interpolate(data+(layer.a+1)*n),q.Interpolate(data+(layer.b+1)*n),layer.u);
}
Sample WindowFlow(const Jet& jet,float x,float y,float z) noexcept {
    Sample s{};
    if(!(jet.reach>.05f && jet.halfWidth>0 && jet.halfHeight>0) || std::fabs(jet.speed)<.005f)return s;
    const float a=x-jet.center[0],b=y-jet.center[1],c=z-jet.center[2];
    const float signedRun=(a*jet.normal[0]+c*jet.normal[2])*(jet.speed>0 ? 1.f : -1.f);
    if(signedRun< -1.2f || signedRun>=jet.reach)return s;
    const float run=(std::max)(0.f,signedRun);
    const float across=a*jet.normal[2]-c*jet.normal[0];
    const float spread=run*.12f;
    const float lateral=std::fabs(across)/(jet.halfWidth+spread);
    const float vertical=std::fabs(b)/(jet.halfHeight+spread);
    if(!(lateral<1.2f && vertical<1.2f))return s;
    const float falloff=Sat((1.2f-lateral)*2.5f)*Sat((1.2f-vertical)*2.5f)*
        (signedRun<0.f ? Sat(1.f+signedRun/1.2f) : Sat(1.f-run/jet.reach));
    const float speed=jet.speed*falloff;
    s.flow={jet.normal[0]*speed,0,jet.normal[2]*speed,jet.heat*falloff};
    s.whistle=Sat(std::fabs(speed)*.16f)*Sat(1.f/(.55f+jet.halfWidth));
    return s;
}
unsigned Snapshot::ChamberAt(float x,float y,float z) const noexcept {
    unsigned chamber=0;
    if(chambers && chamberIndex && roomAir.size()==chambers->size()) {
        // Only confirmed partitions can replace ambient conditions.
        // Even with every opening closed, the air retains its own heat.
        float volume=(std::numeric_limits<float>::max)();
        chamberIndex->Visit(chambers->size(),x,z,[&](std::size_t i) {
            const auto& r=(*chambers)[i];
            if((r.volume<volume || (r.volume==volume && i+1<chamber)) && r.Contains(x,y,z)) {
                volume=r.volume;chamber=static_cast<unsigned>(i+1);
            }
        });
    }
    return chamber;
}
// A ray can enter and leave a closed hall with both endpoints outside.
// Only the fully certified six-face shells participate. Pressure zones,
// through windows and ramps are not evidence of a sealed obstruction.
bool Snapshot::BlockedByHall(const float* a,const float* b) const noexcept {
    if(!a || !b || !std::isfinite(a[0]+a[1]+a[2]) || !std::isfinite(b[0]+b[1]+b[2]))return true;
    if(!stats.sealedHalls || !chambers || !chamberIndex || stats.sealedHalls>chambers->size())return false;
    const auto first=chambers->size()-stats.sealedHalls;
    const auto blocks=[&](const Chamber& r) {
        if((a[1]<r.bottom && b[1]<r.bottom) || (a[1]>r.top && b[1]>r.top))return false;
        const float u=r.ax*a[0]+r.az*a[2],x=r.ax*b[0]+r.az*b[2];
        if((u<r.x0 && x<r.x0) || (u>r.x1 && x>r.x1))return false;
        const float v=r.ax*a[2]-r.az*a[0],z=r.ax*b[2]-r.az*b[0];
        if((v<r.z0 && z<r.z0) || (v>r.z1 && z>r.z1))return false;
        const auto inside=[&](float i,float j,float y) {
            return i>=r.x0 && i<=r.x1 && j>=r.z0 && j<=r.z1 && y>=r.bottom && y<=r.top;
        };
        const bool local=inside(u,v,a[1]),source=inside(x,z,b[1]);
        if(local || source)return local!=source;
        // Require positive length inside. Touching a corner or sliding
        // exactly along an exterior plane alone is not an obstruction.
        double low=0,high=1;
        const auto clip=[&](double p,double q,double lo,double hi) {
            if(p==q)return p>lo && p<hi;
            if(q<p)std::swap(lo,hi);
            low=(std::max)(low,(lo-p)/(q-p));high=(std::min)(high,(hi-p)/(q-p));
            return low<high;
        };
        return clip(u,x,r.x0,r.x1) && clip(v,z,r.z0,r.z1) && clip(a[1],b[1],r.bottom,r.top);
    };
    if(stats.sealedHalls<64) {
        for(auto i=first;i<chambers->size();++i)if(blocks((*chambers)[i]))return true;
        return false;
    }
    const float x=.5f*a[0]+.5f*b[0],z=.5f*a[2]+.5f*b[2];
    const float reach=.5f*(std::max)(std::abs(a[0]-b[0]),std::abs(a[2]-b[2]));
    bool blocked=false;
    chamberIndex->Visit(chambers->size(),x,z,[&](std::size_t i) {
        if(!blocked && i>=first)blocked=blocks((*chambers)[i]);
    },reach);
    return blocked;
}
// Return normalized transverse, vertical and longitudinal coordinates
// in the certified clear prism. The positive run points uphill. Half
// width, half height and either landing correspond to an absolute 1.
const RampFlow* Snapshot::RampAt(float x,float y,float z,double (&q)[3]) const noexcept {
    if(!rampIndex || !std::isfinite(x+y+z))return nullptr;
    const RampFlow* hit=nullptr;
    rampIndex->Visit(ramps.size(),x,z,[&](std::size_t i) {
        const auto& r=ramps[i];
        if(y<=r.low || y>=r.highRoof || hit)return;
        const double dx=double(x)-r.x,dz=double(z)-r.z;
        const double u=dx*r.ux+dz*r.uz;
        if(!(2*std::abs(u)<r.width))return;
        const double v=(dz*r.ux-dx*r.uz)*r.ascending;
        if(!(2*std::abs(v)<r.run))return;
        const double roof=r.lowRoof+(.5+v/r.run)*(double(r.highRoof)-r.lowRoof);
        const double depth=roof-y;
        if(!(depth>0 && depth<r.height))return;
        q[0]=2*u/r.width;q[1]=1-2*depth/r.height;q[2]=2*v/r.run;
        hit=&r;
    });
    return hit;
}
Sample Snapshot::At(float x,float y,float z,bool windows) const noexcept {
    auto value=BaseAt(x,y,z,windows);
    if(!windows || !rampIndex || value.isolated || !grid)return value;
    double q[3]{};
    const auto* route=RampAt(x,y,z,q);
    if(!route)return value;
    const auto& r=*route;
    const double rise=double(r.highRoof)-r.lowRoof;
    const double length=std::hypot(r.run,rise);
    const double horizontal=r.ascending*r.run/length;
    const double u=q[0],h=q[1];
    const auto smooth=[](double t){return t*t*(3.-2.*t);};
    // Approach the surrounding open-deck field smoothly over half a
    // channel height at each end. Never extend a jet past a landing.
    const double gate=smooth((std::min)(1.,(1.-std::abs(q[2]))*length/r.height));
    const double a=r.speed[0],b=r.speed[1];
    const double centre=a*b>0 ? 3.*a*b/(a+b) : 0.;
    const double t=1.-std::abs(h),mean=h<0 ? a:b;
    // Each quadratic has its measured signed mean, vanishes at its
    // wall and joins at the same central value. Opposing flows meet
    // at zero. The quartic transverse profile has unit mean.
    const double axial=t*(2*(1.-t)*(3*mean-centre)+t*centre);
    const double profile=1.25*(1.-u*u*u*u)*axial;
    // Replace the background flux, including a spatially varying one,
    // without introducing a step at either side wall. w maps each half
    // of [-1,1] onto itself, fixing -1, 0, 1. By substitution the integral
    // of w'(u)w'(h) B(w(u),w(h)) is exactly the original integral of B.
    // Its correction vanishes at every outer edge and fixes the centre.
    const auto offset=[](double s){return .5*s*s*s*(1.-s*s);};
    const auto jac=[](double s){return (1.-s*s)*(1.+2.5*s*s);};
    const double delta=.5*r.width*offset(u);
    const double scale=jac(u)*jac(h);
    const auto other=BaseAt(float(x+r.ux*delta),float(y+.5*r.height*offset(h)),
                            float(z+r.uz*delta),true).flow;
    auto& v=value.flow;
    v.x=float(v.x+gate*(-r.uz*horizontal*profile-scale*other.x));
    v.y=float(v.y+gate*(rise/length*profile-scale*other.y));
    v.z=float(v.z+gate*(r.ux*horizontal*profile-scale*other.z));
    // Smooth temperature only for local sampling. The pressure network
    // retains the two distinct donor enthalpies for its energy balance.
    const double temp=r.heat[0]+smooth(.5*(h+1.))*(r.heat[1]-r.heat[0]);
    v.heat=float(v.heat+gate*(1.-u*u)*(1.-h*h)*(temp-v.heat));
    return value;
}
Sample Snapshot::BaseAt(float x,float y,float z,bool windows) const noexcept {
    if(!grid || !std::isfinite(x+y+z))return {};
    Sample s{SampleGrid(*grid,x,y,z),0};
    // All interior tile seams are ordinary adjacent cells. At just the
    // outside of a refined region blend into the continuing parent field.
    if(detail[0] || stats.tileRegions) {
        const auto owner=[&](float px,float pz) -> const Grid* {
            const auto inside=[&](const Grid& g) {
                return px>=g.minX && px<g.minX+g.dx*g.nx && pz>=g.minZ && pz<g.minZ+g.dz*g.nz;
            };
            for(const auto& patch:detail)if(patch && inside(*patch))return patch.get();
            for(const auto& patch:overflow)if(inside(*patch))return patch.get();
            return nullptr;
        };
        if(const auto* patch=owner(x,z)) {
            const float a=(x-patch->minX)/patch->dx,b=(z-patch->minZ)/patch->dz;
            float edge=(std::min)((std::min)(a,float(patch->nx)-a),(std::min)(b,float(patch->nz)-b));
            auto sample=SampleGrid(*patch,x,y,z);
            if(edge<2.f && stats.seamColumns) {
                // A neighbour across a refinement edge is still fine
                // air. Only a true outside boundary blends to the parent.
                const auto outside=[&](float distance,float px,float pz) {
                    return distance<2.f && owner(px,pz) ? 2.f : distance;
                };
                edge=(std::min)({outside(a,patch->minX-.5f*patch->dx,z),
                    outside(patch->nx-a,patch->minX+(patch->nx+.5f)*patch->dx,z),
                    outside(b,x,patch->minZ-.5f*patch->dz),
                    outside(patch->nz-b,x,patch->minZ+(patch->nz+.5f)*patch->dz)});
                bool joined=false;
                const float i=std::floor(a-.5f),j=std::floor(b-.5f);
                const auto at=[&](float xx,float zz) {
                    const float px=patch->minX+(i+.5f+xx)*patch->dx;
                    const float pz=patch->minZ+(j+.5f+zz)*patch->dz;
                    const auto* g=owner(px,pz);
                    if(g && g!=patch)joined=true;
                    return g ? SampleGrid(*g,px,y,pz) : s.flow;
                };
                const float u=a-.5f-i,v=b-.5f-j;
                const auto stitched=Mix(Mix(at(0,0),at(1,0),u),Mix(at(0,1),at(1,1),u),v);
                if(joined)sample=stitched;
            }
            const float w=Sat(edge*.5f);
            s.flow=Mix(s.flow,sample,w*w*(3.f-2.f*w));
        }
    }
    if(!windows)return s;
    const auto chamber=ChamberAt(x,y,z);
    if(chamber) {
        s.flow=Limit(roomAir[chamber-1]);
        if(chamber+stats.sealedHalls>roomAir.size()){s.isolated=true;return s;}
    }
    if(vents.empty())return s;
    const bool linked=!chamber && through && ThroughVelocity(*this,x,y,z,s.flow);
    const bool distributed=linked || (chamber && RoomVelocity(*this,chamber,x,y,z,s.flow));
    // Indoor velocity already includes every signed face. The short
    // jets still provide a local sound and temperature profile. Outside
    // a measured room, preserve the ambient tangential velocity.
    JetMix mix;
    Visit(*this,x,z,kJetRadius,[&](const Released& source){
        if(chamber && chamber!=source.negative && chamber!=source.positive)return;
        const auto& jet=source.jet;
        const auto p=WindowFlow(jet,x,y,z);
        if(!p.whistle)return;
        if(chambers && (source.negative || source.positive)) {
            // A free plume is truncated by the next wall, floor or
            // ceiling. A verified downstream door emits its own jet.
            const float side=(x-jet.center[0])*jet.normal[0]+(z-jet.center[2])*jet.normal[2];
            const auto inside=[&](unsigned room) {
                return room && room<=chambers->size() && (*chambers)[room-1].Contains(x,y,z);
            };
            // The verified throat can be on a face of a thick slab,
            // offset from the plane that separates its two room volumes.
            if(source.internal) {
                if(!inside(source.negative) && !inside(source.positive))return;
            } else if(side<0 && !inside(source.negative))return;
        }
        if(stats.sealedHalls) {
            // Backtrack to the nearest point of the actual rectangular
            // half-opening. A wide window can straddle a hall corner.
            const auto* c=jet.center;const auto* n=jet.normal;
            const float t=std::clamp((x-c[0])*n[2]-(z-c[2])*n[0],-jet.halfWidth,jet.halfWidth);
            const float start[]{c[0]+t*n[2],std::clamp(y,c[1]-jet.halfHeight,c[1]+jet.halfHeight),c[2]-t*n[0]};
            const float end[]{x,y,z};
            if(BlockedByHall(start,end))return;
        }
        s.whistle=(std::max)(s.whistle,p.whistle);
        if(!linked)mix.Add(jet,p.flow,s.flow);
    });
    mix.Apply(s.flow,distributed);
    return s;
}
void Snapshot::Nearby(const float* local,const float* moved,Ventilation& out) const noexcept {
    out.jets.clear();
    if(!local || !moved || vents.empty())return;
    const float x=local[0]-moved[0],y=local[1]-moved[1],z=local[2]-moved[2];
    if(!std::isfinite(x+y+z))return;
    // Count first so the noexcept visitor never allocates. Keep the original
    // ordering for equal distances even in a crowded tower block.
    const auto inside=[&](const Jet& j) {
        const auto reach=20.f+(std::max)(j.reach,j.halfWidth);
        return std::fabs(x-j.center[0])<=reach && std::fabs(z-j.center[2])<=reach &&
               std::fabs(y-j.center[1])<=11.f+j.halfHeight;
    };
    std::size_t n=0;
    Visit(*this,x,z,36.f,[&](const Released& v){if(inside(v.jet))++n;});
    try {
        out.jets.reserve(n);
        Visit(*this,x,z,36.f,[&](const Released& v){if(inside(v.jet))out.jets.push_back(v.jet);});
        const auto distance=[&](const Jet& j) {
            const float dx=x-j.center[0],dy=y-j.center[1],dz=z-j.center[2];
            return dx*dx+dz*dz+3.f*dy*dy;
        };
        std::stable_sort(out.jets.begin(),out.jets.end(),[&](const Jet& a,const Jet& b){return distance(a)<distance(b);});
        out.MoveOrigin(moved);
    } catch(...) {out.jets.clear();}
}

namespace {
struct BoundaryCell {
    float ground=0,rough=0,slopeX=0,slopeZ=0;
};
struct Face {float u=0,v=0,w=0;};
struct Layer {
    float h=0,dy=0,vertical=0,below=0,invY=0;
    float steering=0,loss=0,shear=0,skin=0;
};
// The air ten metres above a mountain is not the same layer as air
// ten metres above sea level. Interpolate the same ISA used by aircraft
// at each cell's absolute altitude. A shared table avoids a power/exp
// evaluation per cell per step and stores no per-mission state.
struct Atmosphere {
    static constexpr float low=atmo::kAirBottom,high=atmo::kAirTop,step=8.f;
    static constexpr unsigned count=unsigned((high-low)/step);
    atmo::AirLayer levels[count+1];
    Atmosphere() noexcept {
        for(unsigned i=0;i<=count;++i)levels[i]=atmo::LayerAt(low+step*i);
    }
    atmo::AirLayer At(float altitude) const noexcept {
        const auto index=std::clamp((altitude-low)/step,0.f,float(count));
        const auto i=(std::min)(unsigned(index),count-1);
        const auto& a=levels[i];const auto& b=levels[i+1];
        const float t=index-float(i);
        return {Mix(a.kelvin,b.kelvin,t),Mix(a.rho,b.rho,t),Mix(a.g,b.g,t),0};
    }
};
const Atmosphere& AirTable() noexcept {
    static const Atmosphere& air=*new Atmosphere;   // on first use, not in the image (plugin_image_size_guard)
    return air;
}
struct Obstacle {
    float roof=0,base=0,left=0,right=0,front=0,back=0;
    std::uint64_t key=0;
};
struct Stencil {
    float linear[6]{}; // four lateral weights and two factored column coefficients
    float rhs=0;
};
// Keep adjacent column coefficients contiguous even at obstructions.
struct alignas(16) StencilPack {
    float linear[6][4]{},rhs[4]{};
    void Set(unsigned lane,const Stencil& t) noexcept {
        for(unsigned d=0;d<6;++d)linear[d][lane]=t.linear[d];
        rhs[lane]=t.rhs;
    }
};
inline Value SamplePlane(const Value* p,unsigned i,unsigned sx,float x,float z) noexcept {
    return Mix(Mix(p[i],p[i+1],x),Mix(p[i+sx],p[i+sx+1],x),z);
}
inline Value Backtrace(const Value* p,unsigned row,unsigned plane,unsigned i,float x,float y,float z) noexcept {
    // The interpolation can reach a one-cell halo in any direction.
    if (x<0) {--i;x+=1.f;}
    if (z<0) {i-=row;z+=1.f;}
    if (y<0) {i-=plane;y+=1.f;}
    const auto a=SamplePlane(p,i,row,x,z);
    if (y==0.f)return a;
    return Mix(a,SamplePlane(p,i+plane,row,x,z),y);
}
inline float AreaOverlap(float a,float b,float c,float d) noexcept {
    return (std::max)(0.f,(std::min)(b,d)-(std::max)(a,c));
}
} // namespace

struct Solver::State {
    Area domain{};
    unsigned row=0,plane=0,surface=0,total=0;
    std::uint64_t mission=0,revision=0,stamp=0,terrainRevision=0;
    float dx=1,dz=1,ix=1,iz=1,datum=0;
    std::vector<BoundaryCell> floor;
    std::vector<float> pore,pressure,nextPressure,exterior;
    std::vector<Value> fluid,transport;
    std::vector<Face> tentative;
    std::array<Stencil,kLevels> open{};
    std::array<unsigned,kMaxZ> variable{};
    unsigned varyingRows=0;
    unsigned groups=0;
    std::vector<StencilPack> stencils;
    std::array<Layer,kLevels> strata{};
    std::array<Value,kLevels> ambient{};
    std::vector<Obstacle> boxes;
    unsigned known=0,solid=0;
    bool prepared=false,streamed=false,thermal=false;
    VentSolver vents;
    std::shared_ptr<const Snapshot> last;
    unsigned At(unsigned x,unsigned y,unsigned z) const noexcept {
        return (y+1)*plane+(z+1)*row+x+1;
    }
    // A growing streamed domain keeps the same point count. Map each
    // target cell back to its true interval in units of OLD cells. Shared
    // interval endpoints are identical even at negative world positions.
    struct Interval {
        double low=0,high=0;
        unsigned begin=0,end=0;
        double Fraction(unsigned i) const noexcept {
            return (std::min)(high,double(i)+1.)-(std::max)(low,double(i));
        }
    };
    template<std::size_t N>
    static void Overlap(std::array<Interval,N>& out,unsigned count,float oldCorner,float oldSize,
                        float corner,float size) noexcept {
        const double ratio=double(size)/oldSize;
        const double offset=(double(corner)-oldCorner)*count/oldSize;
        double lo=0.;
        for(unsigned i=0;i<count;++i) {
            const double hi=i+1==count ? double(count) : std::clamp(offset+(i+1)*ratio,0.,double(count));
            out[i]={lo,hi,unsigned(std::floor(lo)),unsigned(std::ceil(hi))};
            lo=hi;
        }
    }
    void Carry(const Input& in,Diagnostics& stats) noexcept {
        const auto& next=in.bounds;
        std::array<Interval,kMaxX> xspan{};
        std::array<Interval,kMaxZ> zspan{};
        const auto nx=domain.nx,nz=domain.nz;
        Overlap(xspan,nx,domain.minX,domain.width,next.minX,next.width);
        Overlap(zspan,nz,domain.minZ,domain.depth,next.minZ,next.depth);
        stats.grewFromWidth=domain.width;stats.grewFromDepth=domain.depth;
        const double area=double(dx)*dz;
        const double ratio=area/(double(next.width/nx)*(next.depth/nz));
        constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.);
        const Value drive=Limit(in.inflow);
        for(unsigned k=0;k<kLevels;++k) {
            const auto& layer=strata[k];
            const Value background{drive.x*layer.shear,drive.y,drive.z*layer.shear,drive.heat};
            // Pressure is spent. Use it for the old air mass per unit
            // volume, and use transport for the remapped anomalies. Both
            // arrays are already owned by this solver, not a new volume.
            for(unsigned z=0;z<nz;++z)for(unsigned i=At(0,k,z),end=i+nx;i<end;++i) {
                const auto base=floor[i-(k+1)*plane].ground;
                pressure[i]=pore[i]*AirTable().At(datum+base+layer.h).rho;
                const double energy=cp*pressure[i]*area*layer.dy*(double(fluid[i].heat)-background.heat);
                stats.carryInJ+=energy;stats.carryAbsoluteJ+=std::abs(energy);
            }
            for(unsigned z=0;z<nz;++z)for(unsigned x=0;x<nx;++x) {
                const auto& a=xspan[x];const auto& b=zspan[z];
                double u=0,v=0,w=0,heat=0;
                for(unsigned j=b.begin;j<b.end;++j) {
                    const auto f=b.Fraction(j);
                    for(unsigned i=a.begin;i<a.end;++i) {
                        const auto p=At(i,k,j);
                        const auto& old=fluid[p];
                        const double mass=pressure[p]*f*a.Fraction(i);
                        u+=mass*(double(old.x)-background.x);
                        v+=mass*(double(old.y)-background.y);
                        w+=mass*(double(old.z)-background.z);
                        heat+=mass*(double(old.heat)-background.heat);
                    }
                }
                transport[At(x,k,z)]={float(u*ratio),float(v*ratio),float(w*ratio),float(heat*ratio)};
            }
        }
    }
    void Restore(Diagnostics& stats) noexcept {
        constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.);
        for(unsigned k=0;k<kLevels;++k) {
            const auto& l=strata[k];
            const auto& wind=ambient[k];
            const double scale=cp*dx*dz*l.dy;
            for(unsigned z=0;z<domain.nz;++z)for(unsigned i=At(0,k,z),end=i+domain.nx;i<end;++i) {
                const auto& d=transport[i];
                if(!d.x && !d.y && !d.z && !d.heat)continue; // new exterior
                const auto base=floor[i-(k+1)*plane].ground;
                const double mass=double(pore[i])*AirTable().At(datum+base+l.h).rho;
                if(!(mass>0 && pore[i]>.00001f)){stats.carryLimitedJ+=scale*d.heat;continue;}
                const double requested=wind.heat+d.heat/mass;
                const double allowed=std::clamp(requested,-30.,60.);
                auto& v=fluid[i];
                v=Limit({float(wind.x+d.x/mass),float(wind.y+d.y/mass),float(wind.z+d.z/mass),float(allowed)});
                stats.carryLimitedJ+=scale*mass*(requested-allowed);
                stats.carryOutJ+=scale*mass*(double(v.heat)-wind.heat);
            }
        }
        // Ground reflection reads the restored bottom layer.
        std::copy_n(fluid.data()+plane,plane,fluid.data());
    }
    void Init(const Input& in,bool growing) {
        mission=in.mission;domain=in.bounds;datum=in.datum;
        row=domain.nx+2;plane=row*(domain.nz+2);surface=domain.nx*domain.nz;
        total=plane*(kLevels+2);
        dx=domain.width/domain.nx;dz=domain.depth/domain.nz;ix=1.f/dx;iz=1.f/dz;
        fluid.assign(total,{});
        // Growth is allowed only at the same grid dimensions. Preserve
        // the temporary remap until the new terrain is ready.
        if(!growing)transport.resize(total);
        floor.assign(plane,{});pore.assign(total,1.f);
        pressure.assign(total,0.f);nextPressure.assign(total,0.f);
        tentative.assign(total,{});
        prepared=false;
        if(!growing)vents=VentSolver{};
        for(unsigned k=0;k<kLevels;++k) {
            Layer& m=strata[k];
            m.h=AltitudeAboveGround(float(k));
            m.dy=4.f*float(1u<<k);
            m.invY=1.f/m.dy;
            m.vertical=k+1==kLevels ? m.invY : 1.f/(1.5f*m.dy);
            m.below=k ? 1.f/(m.dy*.75f) : 0.f;
            m.shear=1.f+.115f*std::log((m.h+8.f)/10.f);
            m.skin=1.f/(1.f+.065f*m.h);
        }
    }
    void Terrain(const Input& in) {
        known=0;
        const auto& ground=in.ground;
        const bool valid=ground && ground->nx==domain.nx && ground->nz==domain.nz && ground->cells.size()==surface;
        terrainRevision=valid ? ground->revision : 0;
        const unsigned nx=domain.nx,nz=domain.nz;
        // The nearest surveyed sample fills an unsurveyed cell until its
        // real data arrives. Do not manufacture walls at survey frontiers.
        std::vector<unsigned> filled;filled.reserve(surface);
        for(unsigned z=0;z<nz;++z)for(unsigned x=0;x<nx;++x) {
            const unsigned i=(z+1)*row+x+1;
            auto& f=floor[i];f={};f.rough=-1;
            if(!valid)continue;
            const auto& c=ground->cells[z*nx+x];
            if(!c.known || !std::isfinite(c.y) || std::fabs(c.y)>1.e5f)continue;
            f.ground=c.y;f.rough=Safe(c.roughness,0.f,1.f);filled.push_back(i);
        }
        known=static_cast<unsigned>(filled.size());
        if(!known) {
            for(auto& f:floor)f={domain.ground,0,0,0};
            return;
        }
        for(unsigned p=0;p<filled.size();++p) {
            const unsigned i=filled[p];
            for(const unsigned j:{i-1,i+1,i-row,i+row})if(floor[j].rough<0.f) {
                floor[j]=floor[i];filled.push_back(j);
            }
        }
        for(unsigned z=1;z<=nz;++z) {
            floor[z*row]=floor[z*row+1];floor[z*row+nx+1]=floor[z*row+nx];
        }
        for(unsigned x=1;x<=nx;++x) {
            floor[x]=floor[row+x];floor[(nz+1)*row+x]=floor[nz*row+x];
        }
        for(unsigned z=1;z<=nz;++z)for(unsigned x=1;x<=nx;++x) {
            const unsigned i=z*row+x;
            floor[i].slopeX=Safe(.5f*ix*(floor[i+1].ground-floor[i-1].ground),-.82f,.82f);
            floor[i].slopeZ=Safe(.5f*iz*(floor[i+row].ground-floor[i-row].ground),-.82f,.82f);
        }
    }

    // A provisional ground estimate can change to a measured elevation
    // without an air step or a new heat source. Keep the existing
    // sensible anomaly in that column, accounting for the mass change
    // of its actual open volume. New emitters are still tested against
    // the new ground at their unchanged world position.
    float CorrectHeat(float excess,float reference,float oldLevel,float newLevel,
                      double oldPore,unsigned i,unsigned k) const noexcept {
        const auto& l=strata[k];
        const double mass0=oldPore*AirTable().At(datum+oldLevel+l.h).rho;
        const double mass1=double(pore[i])*AirTable().At(datum+newLevel+l.h).rho;
        if(!(mass1>0 && pore[i]>.00001f))return 0;
        if(mass0==mass1)return excess;
        return Safe(float(reference+(double(excess)-reference)*mass0/mass1),-30.f,60.f);
    }
    void CorrectTerrainHeat(bool oldPores) noexcept {
        const auto& previous=last->grid->values;
        const unsigned nx=domain.nx,nz=domain.nz;
        for(unsigned z=0;z<nz;++z)for(unsigned x=0;x<nx;++x) {
            const float oldLevel=previous[z*nx+x].x,newLevel=floor[(z+1)*row+x+1].ground;
            if(oldLevel==newLevel)continue;
            for(unsigned k=0;k<kLevels;++k) {
                const auto i=At(x,k,z);
                auto& excess=fluid[i].heat;
                const auto reference=ambient[k].heat;
                if(excess==reference)continue;
                excess=CorrectHeat(excess,reference,oldLevel,newLevel,oldPores ? pressure[i] : 1.,i,k);
            }
        }
    }
    void Buildings(const buildingair::Scene* scene) {
        boxes.clear();
        stamp=scene ? scene->stamp : 0;revision=scene ? scene->GeometryVersion() : 0;
        if(!scene)return;
        // Bound each structure once, not once per overlapping wall and roof.
        // Small ducts are handled by the coupled opening network below.
        for(const auto& part:scene->blocks) {
            const float x=part.center[0]-scene->origin[0],y=part.center[1]-scene->origin[1],z=part.center[2]-scene->origin[2];
            const float ex=std::fabs(part.axisX[0])*part.half[0]+std::fabs(part.axisZ[0])*part.half[2];
            const float ez=std::fabs(part.axisX[2])*part.half[0]+std::fabs(part.axisZ[2])*part.half[2];
            const float ey=part.half[1];
            if(!(ex>0.f && ez>0.f && ey>0.f && ex<1000 && ez<1000 && ey<3000 && std::isfinite(x+y+z)))continue;
            if(x+ex<domain.minX || z+ez<domain.minZ || x-ex>domain.minX+domain.width || z-ez>domain.minZ+domain.depth)continue;
            boxes.push_back({y+ey,y-ey,x-ex,x+ex,z-ez,z+ez,part.building});
        }
        std::sort(boxes.begin(),boxes.end(),[](const Obstacle& a,const Obstacle& b){return a.key<b.key;});
        std::size_t kept=0;
        for(const auto& b:boxes) {
            if(kept && boxes[kept-1].key==b.key) {
                auto& a=boxes[kept-1];
                a.left=(std::min)(a.left,b.left);a.right=(std::max)(a.right,b.right);
                a.front=(std::min)(a.front,b.front);a.back=(std::max)(a.back,b.back);
                a.base=(std::min)(a.base,b.base);a.roof=(std::max)(a.roof,b.roof);
            } else boxes[kept++]=b;
        }
        boxes.resize(kept);
    }
    void Geometry() {
        std::fill(pore.begin(),pore.end(),1.f);
        solid=0;variable.fill(0);
        const unsigned nx=domain.nx,nz=domain.nz;
        const auto vary=[&](unsigned z) {
            variable[z]=1;
            if(z)variable[z-1]=1;
            if(z+1<nz)variable[z+1]=1;
        };
        // No receiving mass at or above the atmospheric cutoff. Close
        // the face on both sides before pressure and heat transport, so
        // the last air cell cannot lose energy into a zero-capacity cell.
        for(unsigned z=0;z<nz;++z)for(unsigned x=0;x<nx;++x) {
            const float base=datum+floor[(z+1)*row+x+1].ground;
            if(base+strata.back().h<atmo::kAirTop)continue;
            for(unsigned k=kLevels;k-->0 && base+strata[k].h>=atmo::kAirTop;)pore[At(x,k,z)]=0;
            vary(z);
        }
        for(const auto& b:boxes) {
            const auto xl=Cell((b.left-domain.minX)*ix,nx),xr=Cell((b.right-domain.minX)*ix,nx);
            const auto zl=Cell((b.front-domain.minZ)*iz,nz),zr=Cell((b.back-domain.minZ)*iz,nz);
            for(unsigned z=zl;z<=zr;++z)for(unsigned x=xl;x<=xr;++x) {
                const float xx=domain.minX+float(x)*dx,zz=domain.minZ+float(z)*dz;
                const float cover=AreaOverlap(xx,xx+dx,b.left,b.right)*ix*AreaOverlap(zz,zz+dz,b.front,b.back)*iz;
                const float base=floor[(z+1)*row+x+1].ground;
                for(unsigned k=0;k<kLevels;++k) {
                    const float lower=base+strata[k].dy-4.f;
                    if(lower>b.roof)break;
                    const float block=cover*AreaOverlap(lower,lower+strata[k].dy,b.base,b.roof)*strata[k].invY;
                    if(block>0.f) {
                        auto& cell=pore[At(x,k,z)];
                        cell*=1.f-Sat(block);
                        // Do not use the diagnostic 0.9999 threshold:
                        // even partial coverage in a 1 km cell is real.
                        if(cell!=1.f)vary(z);
                    }
                }
            }
        }
        // Terrain follows the same vertical metric in every column.
        // Without a changed pore on this row or a lateral neighbour its
        // entire Thomas factorisation is identical to the open column.
        // Keep all levels together because elimination propagates changes
        // upward, even past the highest physical obstruction.
        unsigned rows=0;
        for(unsigned z=0;z<nz;++z)if(variable[z])variable[z]=++rows;
        varyingRows=rows;
        groups=(nx+3)/4;
        if(!rows)std::vector<StencilPack>().swap(stencils);
        else stencils.resize(std::size_t(rows)*groups*kLevels);
        for(unsigned k=0;k<kLevels;++k) {
            const auto& l=strata[k];
            const float lower=k ? strata[k-1].vertical : 0.f;
            open[k]={{ix*ix,ix*ix,lower*l.invY,l.vertical*l.invY,iz*iz,iz*iz},0};
            Factor(open[k],k ? open[k-1].linear[3] : 0.f);
            for(unsigned z=0;z<nz;++z)if(auto* line=Factors(k,z)) {
                for(unsigned x=0;x<nx;++x) {
                    const unsigned i=At(x,k,z);
                    if(pore[i]<.9999f)++solid;
                    const auto beta=[&](unsigned j){return (std::min)(pore[i],pore[j]);};
                    Stencil t{};
                    t.linear[0]=beta(i-1)*ix*ix;t.linear[1]=beta(i+1)*ix*ix;
                    t.linear[2]=beta(i-plane)*lower*l.invY;t.linear[3]=beta(i+plane)*l.vertical*l.invY;
                    t.linear[4]=beta(i-row)*iz*iz;t.linear[5]=beta(i+row)*iz*iz;
                    Factor(t,k ? (line-varyingRows*groups)[x/4].linear[3][x%4] : 0.f);
                    line[x/4].Set(x%4,t);
                }
            }
        }
    }
    static void Factor(Stencil& s,float below) noexcept {
        // Eliminate the row immediately below. For long maps the
        // ground cells can be 340 times wider than high. A point
        // iteration then leaves nearly the entire column coupled.
        // Write the pivot as a sum of non-negative terms so a nearly
        // sealed column does not lose its small horizontal aperture.
        const float side=(s.linear[0]+s.linear[1])+(s.linear[4]+s.linear[5]);
        const float pivot=side+s.linear[3]+s.linear[2]*(1.f-below);
        // A fully isolated segment has an arbitrary pressure datum.
        // Fix its top value at zero, retaining no flux to a solid.
        s.rhs=pivot>1.e-15f ? 1.f/pivot : 0.f;
        for(auto& w:s.linear)w*=s.rhs;
        s.linear[3]=Sat(s.linear[3]);
    }
    StencilPack* Factors(unsigned k,unsigned z) noexcept {
        const auto n=variable[z];
        return n ? stencils.data()+(k*varyingRows+n-1)*groups : nullptr;
    }
    template<bool back,bool varying> void PressureRow(unsigned k,unsigned z,const StencilPack* line) noexcept {
        constexpr float relax=.78f;
        const auto start=At(0,k,z),end=start+domain.nx;
        const float* p=pressure.data();
        float* next=nextPressure.data();
        unsigned i=start;
#if defined(_M_X64) || defined(__SSE2__)
        // Preserve the scalar product and relaxation order across four
        // independent columns. Neighbours can be in the one-cell halo.
        const auto weights=[&](unsigned d) {
            if constexpr(varying)return _mm_load_ps(line[(i-start)/4].linear[d]);
            else return _mm_set1_ps(open[k].linear[d]);
        };
        if constexpr(back) {
            const auto r=_mm_set1_ps(relax),old=_mm_set1_ps(1.f-relax);
            for(;i+4<=end;i+=4) {
                const auto prior=_mm_loadu_ps(p+i);
                const auto upper=_mm_sub_ps(_mm_loadu_ps(next+i+plane),_mm_mul_ps(old,_mm_loadu_ps(p+i+plane)));
                const auto shift=_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(next+i),prior),r);
                _mm_storeu_ps(next+i,_mm_add_ps(_mm_add_ps(prior,shift),_mm_mul_ps(weights(3),upper)));
            }
        } else {
            for(;i+4<=end;i+=4) {
                const auto x=_mm_add_ps(_mm_mul_ps(weights(0),_mm_loadu_ps(p+i-1)),_mm_mul_ps(weights(1),_mm_loadu_ps(p+i+1)));
                const auto zpair=_mm_add_ps(_mm_mul_ps(weights(4),_mm_loadu_ps(p+i-row)),_mm_mul_ps(weights(5),_mm_loadu_ps(p+i+row)));
                const auto rhs=_mm_set_ps(fluid[i+3].x,fluid[i+2].x,fluid[i+1].x,fluid[i].x);
                const auto side=_mm_sub_ps(_mm_add_ps(x,zpair),rhs);
                _mm_storeu_ps(next+i,_mm_add_ps(side,_mm_mul_ps(weights(2),_mm_loadu_ps(next+i-plane))));
            }
        }
#endif
        for(;i<end;++i) {
            const unsigned x=i-start;
            const auto w=[&](unsigned d) {
                return varying ? line[x/4].linear[d][x%4] : open[k].linear[d];
            };
            if constexpr(back) {
                // Recover the upper pressure before back substitution.
                const float upper=next[i+plane]-(1.f-relax)*p[i+plane];
                next[i]=Mix(p[i],next[i],relax)+w(3)*upper;
            } else {
                const float a=(w(0)*p[i-1]+w(1)*p[i+1])+(w(4)*p[i-row]+w(5)*p[i+row]);
                next[i]=a-fluid[i].x+w(2)*next[i-plane];
            }
        }
    }
    template<bool back> void PressureRow(unsigned k,unsigned z) noexcept {
        if(const auto* line=Factors(k,z))PressureRow<back,true>(k,z,line);
        else PressureRow<back,false>(k,z,nullptr);
    }

    void Weather(const Input& in,float dt,bool first) {
        const unsigned nx=domain.nx,nz=domain.nz;
        const float rain=Safe(in.rain,0.f,1.f);
        const Value drive=Limit(in.inflow);
        for(unsigned k=0;k<kLevels;++k) {
            auto& l=strata[k];
            // Exterior weather prescribes lateral inflow and a weak pressure
            // gradient in the bulk. Neither resets the interior state.
            l.steering=1.f-std::exp(-dt/(6.f+l.skin*4.f));
            l.loss=std::exp(-dt*(.041f+.21f*rain));
            const Value w=ambient[k]={drive.x*l.shear,drive.y,drive.z*l.shear,drive.heat};
            const unsigned base=(k+1)*plane;
            if(first)std::fill_n(fluid.data()+base,plane,w);
            for(unsigned z=1;z<=nz;++z) {
                const unsigned i=base+z*row;
                fluid[i]=w;fluid[i+nx+1]=w;
            }
            std::fill_n(fluid.data()+base,row,w);
            std::fill_n(fluid.data()+base+(nz+1)*row,row,w);
        }
        std::copy_n(fluid.data()+plane,plane,fluid.data());
        std::fill_n(fluid.data()+(kLevels+1)*plane,plane,ambient[kLevels-1]);
    }
    void Refine(const Refinement& detail,const Input& in,bool first) noexcept {
        const Grid* g=detail.exterior && detail.exterior->Valid() ? detail.exterior : nullptr;
        const bool resume=detail.initial && detail.initial->size()==surface*kLevels &&
                          detail.timeAway && detail.timeAway->size()==surface;
        const float rain=Safe(in.rain,0.f,1.f);
        // Import one cell of the coarse field all around the child.
        // Return to terrain coordinates before advection. Copying world
        // lift as a second vertical wind would make a slope pump heat.
        const auto outside=[&](unsigned x,unsigned z,unsigned k) {
            if(!g)return ambient[k];
            const float wx=domain.minX+(float(x)-.5f)*dx,wz=domain.minZ+(float(z)-.5f)*dz;
            const float u=(wx-g->minX)/g->dx,v=(wz-g->minZ)/g->dz;
            if(u<0 || u>g->nx || v<0 || v>g->nz)return ambient[k];
            const SquareSample q(Span(u-.5f,g->nx),Span(v-.5f,g->nz),g->nx);
            const auto* data=g->values.data();
            Value wind=q.Interpolate(data+(k+1)*g->nx*g->nz);
            const float sx=Mix(data[q.b].x-data[q.a].x,data[q.d].x-data[q.c].x,q.z)/g->dx;
            const float sz=Mix(data[q.c].x-data[q.a].x,data[q.d].x-data[q.b].x,q.x)/g->dz;
            wind.y-=strata[k].skin*(wind.x*Safe(sx,-.82f,.82f)+wind.z*Safe(sz,-.82f,.82f));
            return Limit(wind);
        };
        const unsigned nx=domain.nx,nz=domain.nz;
        for(unsigned k=0;k<kLevels;++k) {
            const unsigned base=(k+1)*plane;
            if(g) {
                for(unsigned z=1;z<=nz;++z) {
                    fluid[base+z*row]=outside(0,z,k);
                    fluid[base+z*row+nx+1]=outside(nx+1,z,k);
                }
                for(unsigned x=0;x<=nx+1;++x) {
                    fluid[base+x]=outside(x,0,k);
                    fluid[base+(nz+1)*row+x]=outside(x,nz+1,k);
                }
            }
            if(!first)continue;
            const auto& l=strata[k];
            for(unsigned z=0;z<nz;++z)for(unsigned x=0;x<nx;++x) {
                const unsigned slot=z*nx+x;
                const float age=resume ? (*detail.timeAway)[slot] : -1.f;
                if(age<0.f) {fluid[At(x,k,z)]=outside(x+1,z+1,k);continue;}
                Value old=(*detail.initial)[k*surface+slot];
                if(detail.history) {
                    constexpr unsigned side=ThermalTile::side;
                    const auto& tile=(*detail.history)[(z/side)*(nx/side)+x/side];
                    if(!tile.levels.empty() && old.heat!=tile.reference) {
                        const auto column=(z%side)*side+x%side;
                        const float level=floor[(z+1)*row+x+1].ground;
                        if(level!=tile.levels[column]) {
                            const unsigned cell=k*ThermalTile::cells+column;
                            const auto cut=std::lower_bound(tile.cuts.begin(),tile.cuts.end(),cell,
                                [](const ThermalTile::Cut& c,unsigned key){return c.slot<key;});
                            const double was=cut!=tile.cuts.end() && cut->slot==cell ? cut->pore : 1.;
                            old.heat=CorrectHeat(old.heat,tile.reference,tile.levels[column],level,was,At(x,k,z),k);
                        }
                    }
                }
                if(age==0.f) {fluid[At(x,k,z)]=old;continue;}
                const Value env=outside(x+1,z+1,k);
                const float drag=l.skin*(.012f+.14f*floor[(z+1)*row+x+1].rough);
                const float speed=std::exp(-age*(1.f/(6.f+l.skin*4.f)+drag));
                Value a=Mix(env,old,speed);
                a.heat=Mix(env.heat,old.heat,std::exp(-age*(.041f+.21f*rain)));
                fluid[At(x,k,z)]=Limit(a);
            }
        }
        std::copy_n(fluid.data()+plane,plane,fluid.data());
    }
    void Advect(const Input& in,float dt,bool conservative) {
        const float rain=Safe(in.rain,0.f,1.f);
        for(unsigned k=0;k<kLevels;++k) {
            const Layer& l=strata[k];
            const Value w=ambient[k];
            for(unsigned z=0;z<domain.nz;++z) {
                unsigned i=At(0,k,z);
                unsigned cell=(z+1)*row+1;
                for(unsigned x=0;x<domain.nx;++x,++i,++cell) {
                    const float path=pore[i];
                    if(path<=.00001f){transport[i]={};continue;}
                    const Value old=fluid[i];
                    const float vx=std::clamp(-old.x*dt*ix,-1.f,1.f);
                    const float vz=std::clamp(-old.z*dt*iz,-1.f,1.f);
                    const float vy=std::clamp(-old.y*dt*(old.y>0.f ? l.below : l.vertical),-1.f,1.f);
                    Value a=Backtrace(fluid.data(),row,plane,i,vx,vy,vz);
                    const auto& ground=floor[cell];
                    // Surface drag and partial volume from real buildings.
                    // The open top and sides exchange heat with the exterior.
                    const float drag=(l.skin*(.012f+.14f*ground.rough)+1.35f*(1.f-path))*dt;
                    const float keep=1.f/(1.f+drag);
                    a.x=Mix(a.x,w.x,l.steering)*keep;
                    a.z=Mix(a.z,w.z,l.steering)*keep;
                    a.y=Mix(a.y,w.y,l.steering)*keep;
                    // Detail transports heat once through the projected
                    // faces below, after the new sources have contributed.
                    a.heat=Mix(w.heat,conservative ? old.heat : a.heat,l.loss);
                    if(!k) {
                        // Wet ground cools the lowest layer by evaporation.
                        a.heat-=dt*rain*.065f;
                    }
                    transport[i]=a;
                }
            }
        }
    }
    void Sources(const std::vector<Force>& sources,const buildingair::Scene* scene,
                 std::vector<unsigned char>* received,Diagnostics& stats,std::map<unsigned,double>& injected) {
        for(std::size_t index=0;index<sources.size();++index) {
            const auto& f=sources[index];
            const float x=f.point[0]-domain.minX,z=f.point[2]-domain.minZ,h=f.point[1];
            const float r=Safe(f.radius,0.f,512.f);
            if(!(r>.01f) || !std::isfinite(x+z+h+f.expansion+f.impulse.x+f.impulse.y+f.impulse.z+f.impulse.heat) ||
                x< -(std::max)(r,dx) || z< -(std::max)(r,dz) ||
                x>domain.width+(std::max)(r,dx) || z>domain.depth+(std::max)(r,dz))continue;
            // A directly enclosed impulse belongs to the independent
            // indoor volume. Do not also heat the overlying outside cell.
            if(scene && !scene->enclosures.empty() && std::any_of(scene->enclosures.begin(),scene->enclosures.end(),
               [&](const auto& room){return room.Contains(f.point[0],h,f.point[2]);}))continue;
            // Integrate a compact source into the cells it can touch.
            // Bilinear sub-cell coverage keeps a moving source continuous.
            const float rx=(std::max)(dx,r),rz=(std::max)(dz,r);
            const unsigned x0=Cell((x-rx)*ix,domain.nx),x1=Cell((x+rx)*ix,domain.nx);
            const unsigned z0=Cell((z-rz)*iz,domain.nz),z1=Cell((z+rz)*iz,domain.nz);
            const float cover=(std::min)(1.f,3.14159265f*r*r*ix*iz);
            for(unsigned j=z0;j<=z1;++j)for(unsigned i=x0;i<=x1;++i) {
                const float du=(float(i)+.5f)*dx-x,dv=(float(j)+.5f)*dz-z;
                const float horizontal=Sat(1.f-std::fabs(du)/rx)*Sat(1.f-std::fabs(dv)/rz);
                if(!(horizontal>0.f))continue;
                const float above=h-floor[(j+1)*row+i+1].ground;
                if(above< -r-4.f)continue;
                for(unsigned k=0;k<kLevels;++k) {
                    const auto& layer=strata[k];
                    const float dy=layer.h-above;
                    const float vertical=Sat(1.f-std::fabs(dy)/(r+layer.dy));
                    const unsigned at=At(i,k,j);
                    const float factor=horizontal*vertical*cover*pore[at];
                    if(!(factor>0.f))continue;
                    const float radial=f.expansion/std::sqrt(du*du+dv*dv+dy*dy+1.f);
                    auto& a=transport[at];
                    a.x+=factor*(f.impulse.x+du*radial);
                    a.y+=factor*(f.impulse.y+dy*radial);
                    a.z+=factor*(f.impulse.z+dv*radial);
                    const float before=a.heat;
                    a.heat+=factor*f.impulse.heat;
                    a=Limit(a);
                    if(received && index<received->size()) {
                        (*received)[index]=1;
                        if(f.impulse.heat!=0.f) {
                            constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.);
                            const auto rho=AirTable().At(datum+floor[(j+1)*row+i+1].ground+layer.h).rho;
                            const double capacity=cp*rho*dx*dz*layer.dy*pore[at];
                            const double imposed=std::abs(double(factor)*f.impulse.heat)*capacity;
                            if(capacity>0.) {
                                // Store the real signed energy below one float step. Another
                                // source in this cell must see it before applying the clamp.
                                const auto slot=(j*domain.nx+i)*kLevels+k;
                                double& low=injected[slot];
                                const double previous=low;
                                const double raw=previous+double(factor)*f.impulse.heat*capacity;
                                const double add=std::clamp(raw,(-30.-before)*capacity,(60.-before)*capacity);
                                a.heat=float(before+add/capacity);
                                const double high=(double(a.heat)-before)*capacity;
                                low=add-high;
                                stats.sourceJ+=imposed;
                                stats.appliedJ+=std::abs(high+(low-previous));
                                stats.limitedJ+=std::abs(raw-add);
                            }
                        }
                    }
                }
            }
        }
    }
    float Divergence(unsigned i,const Layer& l) const noexcept {
        const auto& f=tentative[i];
        return (f.u-tentative[i-1].u)*ix+(f.w-tentative[i-row].w)*iz+(f.v-tentative[i-plane].v)*l.invY;
    }
    void Flux(float dt,Diagnostics& stats) {
        const auto nx=domain.nx,nz=domain.nz;
        for(unsigned k=0;k<kLevels;++k) {
            const auto& layer=strata[k];
            for(unsigned z=0;z<nz;++z)for(unsigned i=At(0,k,z),x=0;x<nx;++i,++x) {
                auto& v=transport[i];
                if(v.heat==0.f)continue;
                const auto air=AirTable().At(datum+floor[(z+1)*row+x+1].ground+layer.h);
                // The advected temperature now lives in transport. Pass
                // the same density to the heat flux without a new volume.
                fluid[i].heat=air.rho;
                // Reduced gravity from the isobaric density deficit. Heat
                // is transported separately from visible particles.
                if(air.rho>0)v.y+=dt*air.g*v.heat/(air.kelvin+v.heat);
            }
        }
        for(unsigned k=0;k<kLevels;++k) {
            const auto& layer=strata[k];
            for(unsigned z=0;z<nz;++z)for(unsigned i=At(0,k,z),x=0;x<nx;++x,++i) {
                const auto& a=transport[i];
                auto& face=tentative[i];
                if(!x)tentative[i-1].u=fluid[i-1].x*pore[i];
                if(!z)tentative[i-row].w=fluid[i-row].z*pore[i];
                face.u=x+1==nx ? fluid[i+1].x*pore[i] : .5f*(a.x+transport[i+1].x)*(std::min)(pore[i],pore[i+1]);
                face.w=z+1==nz ? fluid[i+row].z*pore[i] : .5f*(a.z+transport[i+row].z)*(std::min)(pore[i],pore[i+row]);
                face.v=k+1==kLevels ? a.y*pore[i] : .5f*(a.y+transport[i+plane].y)*(std::min)(pore[i],pore[i+plane]);
                // The last use of this vertical velocity was the face
                // above. Projection restores the new temperature to fluid.
                if(a.heat!=0)transport[i].y=fluid[i].heat;
                const float div=Divergence(i,layer);
                stats.divergenceBefore+=div*div;
                // Reuse the divergence workspace in fluid until projection.
                fluid[i].x=div*(variable[z] ? Factors(k,z)[x/4].rhs[x%4] : open[k].rhs);
            }
        }
    }
    void Project(float dt,Diagnostics& stats,bool needPressure) {
        // Only the parent room network reads the Pascal representation.
        // Always project all cells, including the nested tile domains.
        if(needPressure)exterior.resize(surface*kLevels);
        const auto nx=domain.nx,nz=domain.nz;
        std::fill(pressure.begin(),pressure.end(),0.f);
        // Block Jacobi across columns, exact vertical Thomas solve within
        // each one. Factorisation is shared until the terrain/structure changes.
        // Keep the open side/top boundary and the closed floor in the halo.
        constexpr unsigned iterations=8;
        for(unsigned iter=0;iter<iterations;++iter) {
            for(unsigned k=0;k<kLevels;++k)for(unsigned z=0;z<nz;++z)PressureRow<false>(k,z);
            for(unsigned k=kLevels;k-->0;)for(unsigned z=0;z<nz;++z)PressureRow<true>(k,z);
            pressure.swap(nextPressure);
        }
        for(unsigned k=0;k<kLevels;++k) {
            const Layer& l=strata[k];
            for(unsigned z=0;z<nz;++z)for(unsigned i=At(0,k,z),x=0;x<nx;++x,++i) {
                auto& f=tentative[i];
                Face w{ix,l.vertical,iz};
                if(variable[z]) {
                    w.u*=(std::min)(pore[i],pore[i+1]);
                    w.v*=(std::min)(pore[i],pore[i+plane]);
                    w.w*=(std::min)(pore[i],pore[i+row]);
                }
                const float p=pressure[i];
                if(!x)tentative[i-1].u-=pore[i]*ix*p;
                if(!z)tentative[i-row].w-=pore[i]*iz*p;
                f.u-=w.u*(pressure[i+1]-p);
                f.w-=w.w*(pressure[i+row]-p);
                f.v-=w.v*(pressure[i+plane]-p);
                Value a{.5f*(f.u+tentative[i-1].u),.5f*(f.v+tentative[i-plane].v),
                        .5f*(f.w+tentative[i-row].w),transport[i].heat};
                fluid[i]=Limit(a);
                if(needPressure) {
                    const auto air=AirTable().At(datum+floor[(z+1)*row+x+1].ground+l.h);
                    exterior[k*surface+z*nx+x]=Safe(p*air.rho/dt,-320.f,320.f);
                }
                const float divergence=Divergence(i,l);
                stats.divergenceAfter+=divergence*divergence;
            }
        }
        stats.cells=surface*kLevels;
        stats.varyingRows=varyingRows;
        stats.coefficientBytes=sizeof(open)+sizeof(variable)+stencils.capacity()*sizeof(StencilPack);
        stats.divergenceBefore=std::sqrt(stats.divergenceBefore/stats.cells);
        stats.divergenceAfter=std::sqrt(stats.divergenceAfter/stats.cells);
    }
    // A source can fill a cell right up to the temperature bound. In
    // that case even a CFL-safe transfer into thinner air can overflow a
    // receiver. Use one symmetric face limiter, never independent clipping
    // at the two ends. Pressure has already been projected. Its two spent
    // buffers now hold the fractions rejected for warming and cooling;
    // zero in the open halos means the exterior can exchange freely.
    void LimitHeatFlux(float dt,const std::array<bool,kLevels>& moving) noexcept {
        std::fill(pressure.begin(),pressure.end(),0.f);
        std::fill(nextPressure.begin(),nextPressure.end(),0.f);
        const auto visit=[&](unsigned i,unsigned k,auto pass) {
            const auto rate=[&](float f,unsigned a,unsigned b) {
                return f*(f>=0.f ? transport[a].x : transport[b].x);
            };
            const auto& v=tentative[i];
            const auto h=strata[k].invY;
            pass(i-1,rate(tentative[i-1].u,i-1,i)*ix);
            pass(i+1,-rate(v.u,i,i+1)*ix);
            pass(i-row,rate(tentative[i-row].w,i-row,i)*iz);
            pass(i+row,-rate(v.w,i,i+row)*iz);
            pass(i-plane,rate(tentative[i-plane].v,i-plane,i)*h);
            pass(i+plane,-rate(v.v,i,i+plane)*h);
        };
        const auto cells=[&](auto pass) {
            for(unsigned k=0;k<kLevels;++k)if(moving[k]) {
                for(unsigned z=0;z<domain.nz;++z)for(unsigned i=At(0,k,z),end=i+domain.nx;i<end;++i)
                    if(pore[i]>.00001f)pass(i,k);
            }
        };
        cells([&](unsigned i,unsigned k) {
            double positive=0,negative=0;
            visit(i,k,[&](unsigned,float q) {
                if(q>0)positive+=q;
                else negative-=q;
            });
            if(!(positive || negative))return;
            auto& v=transport[i];
            if(v.y<0.f)v.y=AirTable().At(datum+floor[i-(k+1)*plane].ground+strata[k].h).rho;
            const double capacity=double(v.y)*pore[i]/dt;
            const auto reject=[](double rate,double room) {
                return rate>room && rate>0 ? float(std::clamp(1.-room/rate,0.,1.)) : 0.f;
            };
            pressure[i]=reject(positive,(60.-v.heat)*capacity);
            nextPressure[i]=reject(negative,(v.heat+30.)*capacity);
        });
        cells([&](unsigned i,unsigned k) {
            const auto& v=transport[i];
            if(!(v.y>0.f))return;
            double net=0;
            visit(i,k,[&](unsigned neighbour,float q) {
                const float denied=q>0.f ? (std::max)(pressure[i],nextPressure[neighbour]) :
                                           (std::max)(nextPressure[i],pressure[neighbour]);
                net+=q*(1.-denied);
            });
            fluid[i].heat=Safe(float(v.heat+dt*net/(double(v.y)*pore[i])),-30.f,60.f);
        });
    }
    void TransportHeat(float dt,std::vector<BoundaryColumn>* neighbours) noexcept {
        // Upwind finite-volume transport. The two cells sharing a face
        // see precisely the same rate in opposite directions, even at
        // 1024 m block boundaries and between unequal vertical layers.
        // Bound the donor's total outflow to its accessible volume.
        const unsigned nx=domain.nx,nz=domain.nz;
        const auto pos=[](float v){return (std::max)(0.f,v);};
        // Temperature is intensive. A cubic metre of hot air leaving
        // a valley carries more sensible energy than the same volume at
        // altitude. Flux cached each donor density in the spent velocity
        // workspace. A zero-anomaly receiver only needs its density if
        // an actual flux arrives. The common heat capacity cancels.
        const auto density=[&](unsigned i,unsigned k) {
            return AirTable().At(datum+floor[i-(k+1)*plane].ground+strata[k].h).rho;
        };
        std::array<bool,kLevels+2> active{};
        std::array<bool,kLevels> moving{};
        bool overflow=false;
        for(unsigned k=0;k<kLevels;++k) {
            const auto& l=strata[k];
            for(unsigned z=0;z<nz;++z)for(unsigned i=At(0,k,z),end=i+nx;i<end;++i) {
                if(!transport[i].heat){transport[i].x=0;transport[i].y=-1;continue;}
                active[k+1]=true;
                const auto& f=tentative[i];
                const float loss=dt*((pos(f.u)+pos(-tentative[i-1].u))*ix+
                                     (pos(f.w)+pos(-tentative[i-row].w))*iz+
                                     (pos(f.v)+pos(-tentative[i-plane].v))*l.invY);
                // Keep signed rho * deltaT at the upwind cell until all
                // six faces have been evaluated, even after it receives heat.
                transport[i].x=transport[i].heat*(loss>pore[i] ? pore[i]/loss : 1.f)*transport[i].y;
            }
        }
        for(unsigned k=0;k<kLevels;++k) {
            const float h=strata[k].invY;
            // The exterior grid supplies an inflow temperature at this
            // layer. Without an adjacent solved cell use local density,
            // as before. Shared region faces exchange explicit joules.
            bool changing=active[k] || active[k+1] || active[k+2];
            const auto halo=[&](unsigned i,unsigned receiver) {
                transport[i].x=fluid[i].heat;
                if(transport[i].x!=0) {
                    changing=true;
                    transport[i].x*=density(receiver,k);
                }
            };
            for(unsigned z=0;z<nz;++z) {
                const unsigned first=At(0,k,z);
                halo(first-1,first);halo(first+nx,first+nx-1);
            }
            for(unsigned x=0;x<nx;++x) {
                const auto first=At(x,k,0),back=At(x,k,nz-1);
                halo(first-row,first);halo(back+row,back);
            }
            if(k+1u==kLevels)changing=changing || ambient[k].heat!=0;
            if(neighbours)for(auto& edge:*neighbours) {
                const auto i=At(edge.x,k,edge.z);
                const int face=edge.direction;
                auto& velocity=face==1 ? tentative[i].u : face==-1 ? tentative[i-1].u :
                               face==2 ? tentative[i].w : tentative[i-row].w;
                const double outward=face>0 ? velocity : -velocity;
                // Pressure has already been projected into fluid. Exclude
                // this internal seam from the open-halo transport step.
                // The donor CFL bound above still includes the face.
                velocity=0;
                auto& transfer=edge.layer[k];
                if(pore[i]<=.00001f)continue;
                const auto rho=transport[i].y>=0 ? transport[i].y : density(i,k);
                constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.);
                const double area=(std::abs(face)==1 ? dz : dx)*strata[k].dy;
                transfer.capacity=cp*rho*dx*dz*strata[k].dy*pore[i];
                transfer.joules=cp*area*dt*(std::max)(0.,outward)*transport[i].x;
            }
            if(!changing)continue; // Project already stored the zero anomaly.
            moving[k]=true;
            for(unsigned z=0;z<nz;++z)for(unsigned i=At(0,k,z),end=i+nx;i<end;++i) {
                if(pore[i]<=.00001f)continue;
                if(k+1u==kLevels)halo(i+plane,i);
                const auto rate=[&](float flux,unsigned a,unsigned b) {
                    return flux*(flux>=0.f ? transport[a].x : transport[b].x);
                };
                const auto& f=tentative[i];
                const float hOut=(rate(f.u,i,i+1)-rate(tentative[i-1].u,i-1,i))*ix+
                                 (rate(f.w,i,i+row)-rate(tentative[i-row].w,i-row,i))*iz+
                                 (rate(f.v,i,i+plane)-rate(tentative[i-plane].v,i-plane,i))*h;
                if(hOut==0)continue;
                const auto rho=transport[i].y>=0 ? transport[i].y : density(i,k);
                const float next=rho>0.f ? transport[i].heat-dt*hOut/(pore[i]*rho) : 0.f;
                fluid[i].heat=Safe(next,-30.f,60.f);
                if(fluid[i].heat!=next)overflow=true;
            }
        }
        if(overflow)LimitHeatFlux(dt,moving);
    }
    // Bring a previous step's below-ULP energy back into the actual
    // solver state. A change of terrain/pore uses the current mass. A
    // parked block cools for its time away in addition to this step.
    // Remainders can accumulate to a visible increment on a later tick
    // even when each pulse in isolation would round to zero.
    void RecoverHeat(const Refinement& detail,bool first,float rain,Grid& grid,Diagnostics& stats) {
        constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.);
        const auto restore=[&](unsigned x,unsigned z,unsigned k,double energy,double age) {
            if(energy==0.)return;
            const auto i=At(x,k,z);
            const auto& l=strata[k];
            double q=energy*l.loss;
            if(age>0)q*=std::exp(-age*(.041+.21*Safe(rain,0.f,1.f)));
            const auto rho=AirTable().At(datum+floor[(z+1)*row+x+1].ground+l.h).rho;
            const double capacity=cp*rho*dx*dz*l.dy*pore[i];
            if(!(capacity>0 && pore[i]>.00001f)){stats.lowLimitJ+=std::abs(q);return;}
            auto& temperature=fluid[i].heat;
            const double start=temperature;
            const double allowed=std::clamp(q,(-30.-start)*capacity,(60.-start)*capacity);
            const double next=start+allowed/capacity;
            temperature=float(next);
            // Compare actual state before and after, independently of
            // the nominal exchange. The low word is never a source.
            const double low=(next-temperature)*capacity;
            const double converted=(temperature-start)*capacity;
            stats.returnedJ+=std::abs(converted);
            stats.recoveryErrorJ+=std::abs(converted+low-allowed);
            stats.lowLimitJ+=std::abs(q-allowed);
            if(low)grid.remainder.push_back({(z*domain.nx+x)*kLevels+k,low,low});
        };
        if(!first) {
            for(const auto& c:last->grid->remainder) {
                const auto column=c.slot/kLevels;
                restore(column%domain.nx,column/domain.nx,c.slot%kLevels,c.savedJ,0.);
            }
        } else if(detail.history && detail.timeAway) {
            constexpr unsigned side=ThermalTile::side;
            const auto cols=domain.nx/side,rows=domain.nz/side;
            for(unsigned j=0;j<rows;++j)for(unsigned i=0;i<cols;++i)
                for(const auto& c:(*detail.history)[j*cols+i].remainder) {
                    const auto column=c.slot/kLevels;
                    const auto x=i*side+column%side,z=j*side+column/side;
                    const auto age=(*detail.timeAway)[z*domain.nx+x];
                    if(age>=0)restore(x,z,c.slot%kLevels,c.savedJ,age);
                }
            std::sort(grid.remainder.begin(),grid.remainder.end(),[](const auto& a,const auto& b){return a.slot<b.slot;});
        }
    }
    // Couple a room back to the surrounding atmosphere. The current
    // publication is already projected. Mix into persistent state for the
    // *next* advection and pressure solve, never into the read-only grid.
    // These are aperture fluxes and scale with air volume, not another
    // copy of the high-speed plume sampled by a listener near the sill.
    void MixVents(float elapsed,Diagnostics& stats,const std::vector<Released>& openings,Grid* pending=nullptr) noexcept {
        if(openings.empty())return;
        const float dt=VentSolver::Interval(elapsed);
        for(const auto& r:openings) {
            if(r.internal)continue;
            const auto& j=r.jet;
            if(!(std::fabs(j.speed)>.00001f))continue;
            const float nx=j.normal[0],nz=j.normal[2];
            const float x=j.center[0]+.65f*nx-domain.minX,z=j.center[2]+.65f*nz-domain.minZ;
            if(!(x>=0.f && x<domain.width && z>=0.f && z<domain.depth))continue;
            const auto col=Cell(x*ix,domain.nx),rowZ=Cell(z*iz,domain.nz);
            const float base=floor[(rowZ+1)*row+col+1].ground;
            const float low=j.center[1]-base-j.halfHeight,high=low+2.f*j.halfHeight;
            const float swept=2.f*j.halfWidth*std::fabs(j.speed)*dt;
            for(unsigned k=0;k<kLevels;++k) {
                const Layer& l=strata[k];
                const float bottom=l.dy-4.f;
                if(bottom>=high)break;
                const float height=AreaOverlap(bottom,bottom+l.dy,low,high);
                const auto i=At(col,k,rowZ);
                if(!(height>0.f && pore[i]>.00001f))continue;
                auto& a=fluid[i];
                const float volume=swept*height;
                const float ratio=volume*ix*iz*l.invY/pore[i];
                const float temp=AirTable().At(datum+base+l.h).kelvin;
                const float massRatio=j.speed>0.f ? ratio*(temp+a.heat)/(temp+j.heat) : ratio;
                const float mix=-std::expm1(-massRatio);
                const float normal=a.x*nx+a.z*nz;
                const float change=mix*(j.speed-normal);
                a.x+=nx*change;a.z+=nz*change;
                if(j.speed>0.f) {
                    a.heat=Mix(a.heat,j.heat,mix);
                    if(pending && !pending->remainder.empty()) {
                        // Ventilation replaces this share of the saved
                        // state's air. The published sample is unchanged.
                        const auto key=(rowZ*domain.nx+col)*kLevels+k;
                        auto& v=pending->remainder;
                        auto it=std::lower_bound(v.begin(),v.end(),key,[](const auto& tail,unsigned id){return tail.slot<id;});
                        if(it!=v.end() && it->slot==key) {
                            it->savedJ*=1.-mix;
                            if((a.heat>=60 && it->savedJ>0) || (a.heat<=-30 && it->savedJ<0)) {
                                stats.lowLimitJ+=std::abs(it->savedJ);it->savedJ=0;
                            }
                        }
                    }
                    stats.outflow+=volume;
                } else stats.intake+=volume;
                a=Limit(a);
            }
        }
    }
    void Store(Grid& out,Diagnostics& stats) const {
        out.minX=domain.minX;out.minZ=domain.minZ;out.nx=domain.nx;out.nz=domain.nz;
        out.dx=dx;out.dz=dz;
        out.values.resize((kLevels+1)*surface);
        float maxSpeed2=0;
        for(unsigned z=0;z<domain.nz;++z)for(unsigned x=0;x<domain.nx;++x) {
            const auto j=z*domain.nx+x;
            const auto& f=floor[(z+1)*row+x+1];
            out.values[j].x=f.ground;
            for(unsigned k=0;k<kLevels;++k) {
                Value b=fluid[At(x,k,z)];
                // Convert the vertical component from terrain-following
                // metres to world metres. Ridge lift falls off aloft.
                b.y+=strata[k].skin*(b.x*f.slopeX+b.z*f.slopeZ);
                out.values[(k+1)*surface+j]=b;
                maxSpeed2=(std::max)(maxSpeed2,Square(b.x)+Square(b.y)+Square(b.z));
                stats.maxHeat=(std::max)(stats.maxHeat,std::fabs(b.heat));
                if(std::fabs(b.heat)>.02f)++stats.hot;
            }
        }
        stats.peakSpeed=std::sqrt(maxSpeed2);
        stats.known=known;stats.obstructed=solid;stats.buildings=static_cast<unsigned>(boxes.size());
    }
};

Solver::Solver():state_(std::make_unique<State>()) {}
Solver::~Solver()=default;
bool Solver::CopyFlow(unsigned x,unsigned z,unsigned side,Value* out) const noexcept {
    const auto& s=*state_;
    if(!out || !s.prepared || !side || side>s.domain.nx || side>s.domain.nz ||
       x>s.domain.nx-side || z>s.domain.nz-side)return false;
    for(unsigned k=0;k<kLevels;++k)for(unsigned j=0;j<side;++j)
        std::copy_n(s.fluid.data()+s.At(x,k,z+j),side,out+(k*side+j)*side);
    return true;
}
void Solver::CopyPores(unsigned x,unsigned z,ThermalTile& tile) const {
    constexpr unsigned side=ThermalTile::side;
    const auto& s=*state_;
    tile.cuts.clear();
    tile.reference=s.ambient[0].heat;
    if(!s.thermal || !s.varyingRows || x+side>s.domain.nx || z+side>s.domain.nz)return;
    // Before reusing the scratch solver, retain only genuinely partial
    // air volumes. A zero-volume cell cannot send or receive heat.
    for(unsigned k=0;k<kLevels;++k)for(unsigned j=0;j<side;++j)for(unsigned i=0;i<side;++i) {
        const float fraction=s.pore[s.At(x+i,k,z+j)];
        if(fraction>.00001f && fraction<1.f)tile.cuts.push_back({(k*side+j)*side+i,fraction});
    }
}
std::shared_ptr<const Snapshot> Solver::Step(const Input& in,const Refinement* detail) {
    if(!in.bounds.Valid() || !in.serial || !std::isfinite(in.seconds) || !std::isfinite(in.dt) || !std::isfinite(in.datum))return {};
    auto& s=*state_;
    const bool first=(detail && detail->initial) || !in.bounds.SameDomain(s.domain) || in.mission!=s.mission || in.datum!=s.datum || !s.prepared;
    if(!(in.dt>0.f) || (!first && in.seconds<=s.last->seconds))return first ? nullptr : s.last;
    const auto begin=std::chrono::steady_clock::now();
    auto result=std::make_shared<Snapshot>();
    const bool streamed=!detail && (in.streamed || in.tiles);
    const bool growing=first && s.prepared && streamed && s.streamed && in.mission==s.mission &&
                       in.datum==s.datum && in.seconds>s.last->seconds && in.bounds.Expands(s.domain);
    if(growing)s.Carry(in,result->stats);
    if(first)s.Init(in,growing);
    s.streamed=streamed;
    const bool terrain=first || s.terrainRevision!=(in.ground ? in.ground->revision : 0);
    const bool shape=first || s.stamp!=(in.buildings ? in.buildings->stamp : 0) ||
        s.revision!=(in.buildings ? in.buildings->GeometryVersion() : 0);
    const bool correcting=!first && terrain && (streamed || detail) && s.thermal;
    const bool oldPores=correcting && s.varyingRows;
    // Pressure is reinitialized before projection. Use it only when the
    // previous geometry really did contain partially occupied cells.
    if(oldPores)std::copy(s.pore.begin(),s.pore.end(),s.pressure.begin());
    if(terrain)s.Terrain(in);
    if(shape)s.Buildings(in.buildings.get());
    if(terrain || shape)s.Geometry();
    if(correcting)s.CorrectTerrainHeat(oldPores);
    const float dt=std::clamp(in.dt,.001f,.35f);
    result->mission=in.mission;result->seconds=in.seconds;
    result->structureStamp=s.stamp;result->structureRevision=in.buildings ? in.buildings->revision : 0;
    auto grid=std::make_shared<Grid>();grid->serial=in.serial;grid->datum=in.datum;
    s.Weather(in,dt,first);
    if(growing)s.Restore(result->stats);
    if(detail)s.Refine(*detail,in,first);
    s.Advect(in,dt,detail!=nullptr);
    std::map<unsigned,double> injected;
    s.Sources(detail && detail->forces ? *detail->forces : in.forces,in.buildings.get(),
              detail ? detail->received : nullptr,result->stats,injected);
    s.Flux(dt,result->stats);
    s.Project(dt,result->stats,!detail && in.buildings && !in.buildings->openings.empty());
    if(detail) {
        s.TransportHeat(dt,detail->neighbours);
        if(first ? detail->history!=nullptr : !s.last->grid->remainder.empty())
            s.RecoverHeat(*detail,first,in.rain,*grid,result->stats);
        // This tick's new low words have not aged. Merge only after the old
        // ones have cooled, before publication, ventilation or seam exchange.
        if(!injected.empty()) {
            auto& tails=grid->remainder;
            const auto original=tails.size();
            std::size_t at=0;
            for(const auto& [slot,energy]:injected) {
                if(!energy)continue;
                while(at<original && tails[at].slot<slot)++at;
                if(at<original && tails[at].slot==slot) {
                    tails[at].sampleJ+=energy;tails[at].savedJ+=energy;
                } else tails.push_back({slot,energy,energy});
            }
            if(original && tails.size()>original)
                std::inplace_merge(tails.begin(),tails.begin()+static_cast<std::ptrdiff_t>(original),tails.end(),
                                   [](const auto& a,const auto& b){return a.slot<b.slot;});
        }
    }
    s.Store(*grid,result->stats);
    if(detail && detail->neighbours)for(auto& edge:*detail->neighbours)for(unsigned k=0;k<kLevels;++k) {
        edge.grid=grid.get();
        auto& flux=edge.layer[k];
        flux.sample=&grid->values[(k+1)*s.surface+edge.z*s.domain.nx+edge.x].heat;
        flux.saved=&s.fluid[s.At(edge.x,k,edge.z)].heat;
    }
    if(detail && detail->vents)s.MixVents(in.dt,result->stats,*detail->vents,grid.get());
    result->grid=std::move(grid);
    if(!detail) {
        s.vents.Step(in,s.exterior,*result);
        s.MixVents(in.dt,result->stats,result->vents);
        IndexVents(*result);
    }
    result->stats.costMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    // A room or a neighbouring tile can change the saved temperature
    // after publication, even if every published anomaly was zero.
    s.thermal=result->stats.maxHeat>0 || result->stats.outflow>0 ||
              !result->grid->remainder.empty() || (detail && detail->neighbours);
    s.prepared=true;s.last=result;
    return result;
}

} // namespace crew::windflow
