#pragma once
#include "gpufx_compute12.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

// Acceptance of the independently executed candidate. No transformation,
// clamping, normalization or write to either solver's output occurs here.
namespace crew::gpufx::compute12::quality {
using Byte=unsigned char;
constexpr double eps=std::numeric_limits<float>::epsilon();
// Wind uses 1 m cells and a 12 m/s component clamp before projection.
// Reserve 128 binary32 epsilons in m/s (16 ULPs at 12 m/s); this is
// under 2 micrometres of travel even at the 0.1 s maximum fluid step.
// 150 K is the largest absolute residual possible after background
// subtraction. Four ULPs at that scale bound temperature comparisons.
constexpr double wind=128*eps,temperature=512*eps;
constexpr double potential=4*wind,divergence=6*wind;
// The collision sweep advances at most half a metre per sample.
// Neither the 1/1000-sample allowance nor a small velocity error may
// change which domain/cell the particle actually occupies.
constexpr double position=.5/1000.0,velocity=4*eps*disturb::kMostAir;
constexpr double angle=64*eps,stir=8*eps*kStirMost;
constexpr double cp=atmo::kGamma*atmo::kRAir/(atmo::kGamma-1.0);
struct Drift {double axis[2][3]{};};
struct Input {
    const Plan* plan=nullptr;
    const GpuDesc* descs=nullptr;
    unsigned count=0;
    Drift* drift=nullptr;
};
inline void Max(double& current,double next) noexcept {if(next>current)current=next;}
inline void Accumulate(Physics& w,const Physics& a) noexcept {
    Max(w.position,a.position);Max(w.velocity,a.velocity);Max(w.temperature,a.temperature);
    Max(w.potential,a.potential);Max(w.divergence,a.divergence);
    Max(w.massKg,a.massKg);Max(w.heatJ,a.heatJ);Max(w.kineticJ,a.kineticJ);
    Max(w.massRatio,a.massRatio);Max(w.heatRatio,a.heatRatio);Max(w.kineticRatio,a.kineticRatio);
    Max(w.bias,a.bias);Max(w.drift,a.drift);Max(w.ratio,a.ratio);
    w.invalid+=a.invalid;w.discrete+=a.discrete;
    if(a.refused)w.refused=a.refused;
}
inline void Refuse(Physics& q,const char* reason) noexcept {
    if(!q.refused)q.refused=reason;
}
inline void Exact(Physics& q,bool ok,const char* reason) noexcept {
    if(!ok){++q.discrete;Refuse(q,reason);}
}
inline void Limit(Physics& q,double error,double bound,const char* reason,double* worst=nullptr) noexcept {
    if(!std::isfinite(error)||!std::isfinite(bound)||!(bound>0)){++q.invalid;Refuse(q,"nonfinite metric");return;}
    if(worst)Max(*worst,error);
    Max(q.ratio,error/bound);
    if(error>bound)Refuse(q,reason);
}
template<class T> inline T Load(const Byte* data) noexcept {
    T result{};
    std::memcpy(&result,data,sizeof(T));
    return result;
}
inline bool Finite(Physics& q,const Byte* a,const Byte* b,unsigned count) noexcept {
    bool ok=true;
    for(unsigned j=0;j<count;++j) {
        const auto x=Load<unsigned>(a+4*j),y=Load<unsigned>(b+4*j);
        if((x&0x7f800000u)==0x7f800000u || (y&0x7f800000u)==0x7f800000u) {
            ++q.invalid;Refuse(q,"nonfinite output");ok=false;
        }
    }
    return ok;
}
inline double Delta(float x,float y) noexcept {return std::abs(static_cast<double>(x)-y);}
inline double Norm(const double v[3]) noexcept {return std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);}
inline double Displacement(const float* a,const float* b) noexcept {
    const double v[]{Delta(a[0],b[0]),Delta(a[1],b[1]),Delta(a[2],b[2])};
    return Norm(v);
}
inline unsigned Cell(const Input& in,const GpuParticle& p) noexcept {
    if(!in.plan||!in.plan->sim||!in.descs||p.desc>=in.count)return 0;
    const auto& sim=*in.plan->sim;
    const auto& desc=in.descs[p.desc];
    if(!(sim.flowDt>0 && desc.windFollow>0))return 0;
    float x[3]{p.pos[0],p.pos[1],p.pos[2]};
    if(desc.emissive<0){x[0]+=sim.travel.x;x[2]+=sim.travel.z;}
    const auto distance=[&](const float* o) {
        const float a=x[0]-o[0]-16,b=x[1]-o[1]-6,c=x[2]-o[2]-16;
        return a*a+b*b+c*c;
    };
    const bool right=sim.domains==2 && distance(sim.second)<distance(sim.origin);
    const auto* origin=right?sim.second:sim.origin;
    const float ix=std::floor(x[0]-origin[0]+.5f),iy=std::floor(x[1]-origin[1]+.5f),
                iz=std::floor(x[2]-origin[2]+.5f);
    if(!(ix>=0&&ix<32&&iy>=0&&iy<16&&iz>=0&&iz<32))return 0;
    return 1u+unsigned(right)*kCells+unsigned(ix)+32*(unsigned(iy)+16*unsigned(iz));
}
inline void Particles(Physics& q,const Input& in,const Byte* a,const Byte* b,unsigned bytes) noexcept {
    if(!bytes||bytes%sizeof(GpuParticle)||bytes>kGpuParticles*sizeof(GpuParticle)) {
        Refuse(q,"particle range");return;
    }
    const bool run=in.plan&&in.plan->stage==Stage::Advance;
    for(unsigned j=0;j<bytes;j+=sizeof(GpuParticle)) {
        const auto* x=a+j;const auto* y=b+j;
        if(!Finite(q,x,y,18))continue;
        const auto p=Load<GpuParticle>(x),r=Load<GpuParticle>(y);
        // No descriptor, serial, schedule, spawn parameter or kill
        // field may drift. Live status must agree in the actual clock.
        const bool valid=p.desc==kNoDesc || (p.desc<in.count&&p.life>0);
        if(!valid || p.desc!=r.desc || p.serial!=r.serial ||
           std::memcmp(x+12,y+12,4) || std::memcmp(x+28,y+28,16) ||
           std::memcmp(x+48,y+48,4) || std::memcmp(x+56,y+56,16) ||
           (in.plan&&in.plan->sim&&Alive(p,in.plan->sim->now)!=Alive(r,in.plan->sim->now))) {
            Exact(q,false,"particle identity");continue;
        }
        if(r.stir<0 || r.stir>kStirMost || p.stir<0 || p.stir>kStirMost)Refuse(q,"stir range");
        if(!std::memcmp(x,y,sizeof(GpuParticle)))continue;
        if(p.desc==kNoDesc){Exact(q,false,"empty slot");continue;}
        Limit(q,Displacement(p.pos,r.pos),position,"position",&q.position);
        Limit(q,Displacement(p.vel,r.vel),velocity,"particle velocity",&q.velocity);
        Limit(q,Delta(p.rot,r.rot),angle,"rotation");
        Limit(q,Delta(p.stir,r.stir),stir,"stir");
        if(run)Exact(q,Cell(in,p)==Cell(in,r),"particle cell");
    }
}
struct Flux {
    double air=0,mass[2]{},heat[2]{},energy[2]{},absoluteHeat=0,momentum[3]{},speed=0;
    void Add(const atmo::AirLayer& layer,const float x[4],const float y[4]) noexcept {
        // Each cell is one cubic metre. This is an ISA-relative
        // inventory of the local anomaly and its kinetic energy, not a
        // claim that an open, externally heated box conserves its total
        // inventory between steps. Compare the two solutions at equal time.
        const double rho=layer.rho;
        air+=rho;
        for(unsigned side=0;side<2;++side) {
            const auto* v=side?y:x;
            const double density=rho*layer.kelvin/(static_cast<double>(layer.kelvin)+v[3]);
            mass[side]+=density;
            heat[side]+=rho*cp*v[3];
            double square=0;
            for(unsigned k=0;k<3;++k)square+=static_cast<double>(v[k])*v[k];
            energy[side]+=.5*density*square;
        }
        for(unsigned k=0;k<3;++k)momentum[k]+=rho*(static_cast<double>(y[k])-x[k]);
        absoluteHeat+=rho*cp*std::abs(x[3]);
        speed+=rho*std::sqrt(static_cast<double>(x[0])*x[0]+static_cast<double>(x[1])*x[1]+static_cast<double>(x[2])*x[2]);
    }
    void Check(Physics& q,const Input& in,unsigned domain) const noexcept {
        if(!air)return;
        // Relative round-off budgets for the domain sums, plus one
        // microkelvin and one micrometre/s of mean error at rest.
        const double dm=std::abs(mass[1]-mass[0]),dh=std::abs(heat[1]-heat[0]),de=std::abs(energy[1]-energy[0]);
        const double mb=4*eps*mass[0],hb=air*cp*1e-6+8*eps*absoluteHeat,eb=air*5e-13+32*eps*energy[0];
        Limit(q,dm,mb,"air mass",&q.massKg);Limit(q,dh,hb,"thermal energy",&q.heatJ);
        Limit(q,de,eb,"kinetic energy",&q.kineticJ);
        Max(q.massRatio,dm/mb);Max(q.heatRatio,dh/hb);Max(q.kineticRatio,de/eb);
        Limit(q,Norm(momentum)/air,1e-6+8*eps*speed/air,"velocity bias",&q.bias);
        if(in.drift&&in.plan&&in.plan->sim) {
            auto& drift=in.drift->axis[domain];
            const auto dt=in.plan->sim->flowDt;
            const auto* shift=domain?in.plan->sim->shift2:in.plan->sim->offset;
            if(std::abs(shift[0])>=32||std::abs(shift[1])>=16||std::abs(shift[2])>=32)
                for(auto& x:drift)x=0;
            for(unsigned j=0;j<3;++j)drift[j]+=dt*momentum[j]/air;
            Limit(q,Norm(drift),position,"integrated drift",&q.drift);
        }
    }
};
inline void Air(Physics& q,const Input& in,unsigned key,unsigned i,const Byte* a,const Byte* b,unsigned bytes) noexcept {
    const bool control=(key&4096u)&&!i;
    const unsigned slot=control?1u:i-unsigned((key&4096u)!=0);
    const unsigned domains=(key&128)?2:1;
    const unsigned stride=slot<2?16:8;
    if(slot>3 || bytes!=(control?16:domains*kCells*stride) || !in.plan || !in.plan->walls ||
       !in.plan->sim || in.plan->sim->domains!=domains || !(in.plan->sim->flowDt>0 && in.plan->sim->flowDt<=.1f)) {
        Refuse(q,"volume range");return;
    }
    Flux flux[2]{};
    for(unsigned j=0;j<bytes;j+=stride) {
        const auto* left=a+j;const auto* right=b+j;
        if(!Finite(q,left,right,stride/4))continue;
        float x[4]{},y[4]{};
        std::memcpy(x,left,stride);std::memcpy(y,right,stride);
        if(slot>=2) {
            Limit(q,Delta(x[0],y[0]),potential,"pressure correction",&q.potential);
            Limit(q,Delta(x[1],y[1]),divergence,"divergence",&q.divergence);
            continue;
        }
        for(unsigned k=0;k<3;++k)Limit(q,Delta(x[k],y[k]),wind,"air velocity",&q.velocity);
        Limit(q,Delta(x[3],y[3]),temperature,"temperature",&q.temperature);
        if(x[3]<-150||x[3]>60||y[3]<-150||y[3]>60)Refuse(q,"temperature range");
        if((x[3]<0&&y[3]>0)||(x[3]>0&&y[3]<0))Refuse(q,"heat direction");
        if(control)continue;
        const unsigned cell=j/stride,domain=cell/kCells,index=cell%kCells,row=(index/32)%16;
        const auto& wall=in.plan->walls->grids[domain];
        if(wall.count && wall.Solid(int(index%32),int(row),int(index/512))) {
            for(unsigned k=0;k<4;++k)if(x[k]!=0||y[k]!=0)Refuse(q,"flow through solid");
            continue;
        }
        if(!slot) {
            const auto& layer=in.plan->walls->layers[domain][row];
            if(!std::isfinite(layer.kelvin)||!std::isfinite(layer.rho)||layer.rho<0||
               !(layer.kelvin+x[3]>0&&layer.kelvin+y[3]>0)){Refuse(q,"atmosphere range");continue;}
            flux[domain].Add(layer,x,y);
        }
    }
    if(!slot)for(unsigned domain=0;domain<domains;++domain)flux[domain].Check(q,in,domain);
}
inline void View(Physics& q,const Input& in,unsigned i,const Byte* a,const Byte* b,unsigned bytes) noexcept {
    if(!in.plan||!in.plan->view||!in.plan->view->n||in.plan->view->n>kGpuParticles) {
        Refuse(q,"view range");return;
    }
    const auto n=in.plan->view->n;
    if(i!=1&&i!=3) {
        Exact(q,!std::memcmp(a,b,bytes),"draw metadata");
        switch(i) {
        case 0:
            if(bytes!=16||Load<unsigned>(a)!=4||Load<unsigned>(a+4)>in.plan->view->live||
               Load<unsigned>(a+8)||Load<unsigned>(a+12))Refuse(q,"argument range");
            return;
        case 2:
            if(bytes!=8*n){Refuse(q,"key range");return;}
            for(unsigned j=4;j<bytes;j+=8)if(Load<unsigned>(a+j)>=n)Refuse(q,"key index");
            return;
        case 4:
            if(bytes!=4*kCoverBuckets){Refuse(q,"histogram range");return;}
            for(unsigned j=0;j<bytes;j+=4)if(Load<unsigned>(a+j)>n)Refuse(q,"histogram count");
            return;
        case 5:
            if(bytes!=8||Load<unsigned>(a+4)>n){Refuse(q,"cap count");return;}
            Finite(q,a,b,1);return;
        default:Refuse(q,"unknown draw target");return;
        }
    }
    if(bytes%4 || !Finite(q,a,b,bytes/4))return;
    if(i==3) {
        if(bytes!=4*n){Refuse(q,"coverage range");return;}
        for(unsigned j=0;j<bytes;j+=4) {
            const auto x=Load<float>(a+j),y=Load<float>(b+j);
            if(x<0||x>1||y<0||y>1)Refuse(q,"coverage range");
            // Below one pixel of projected area on a 4096-wide square.
            Limit(q,Delta(x,y),1.0/(4096*4096),"projected area");
        }
        return;
    }
    if(bytes%sizeof(Instance)||bytes>n*sizeof(Instance)){Refuse(q,"instance range");return;}
    for(unsigned j=0;j<bytes;j+=sizeof(Instance)) {
        const auto x=Load<Instance>(a+j),y=Load<Instance>(b+j);
        if(!(x.size>0&&y.size>0&&x.color[3]>=0&&x.color[3]<=1&&y.color[3]>=0&&y.color[3]<=1))
            Refuse(q,"instance bounds");
        Limit(q,Displacement(x.pos,y.pos),position,"display position",&q.position);
        Limit(q,Delta(x.size,y.size),position,"radius");
        Limit(q,Delta(x.rot,y.rot),angle,"display rotation");
        for(unsigned k=0;k<4;++k)Limit(q,Delta(x.color[k],y.color[k]),8*eps,"colour");
        // The frame controls animation; soft and emissive are also
        // material selectors. They do not belong to the physical solve.
        Exact(q,!std::memcmp(a+j+36,b+j+36,12),"animation or material");
    }
}
inline void Check(Physics& q,const Input& in,Stage stage,unsigned key,unsigned i,
                  const Byte* a,const Byte* b,unsigned bytes) noexcept {
    if(!a||!b||bytes%4){Refuse(q,"comparison range");return;}
    switch(stage) {
    case Stage::Slots:case Stage::Advance:
        Particles(q,in,a,b,bytes);
        if(stage==Stage::Slots && (key&1))Exact(q,!std::memcmp(a,b,bytes),"clear and spawn");
        break;
    case Stage::Air:Air(q,in,key,i,a,b,bytes);break;
    case Stage::View:View(q,in,i,a,b,bytes);break;
    default:
        // A recovery imports immutable bytes, never the result of a
        // numerical calculation. Even a single altered bit is a fault.
        Exact(q,!std::memcmp(a,b,bytes),"transfer bytes");
        if(key)Finite(q,a,b,bytes/4);
        else Particles(q,in,a,b,bytes);
        break;
    }
}
} // namespace crew::gpufx::compute12::quality
