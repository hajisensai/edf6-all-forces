#pragma once
// What a blast that breaks a part off a building gives it (pure: tests/building_collapse_motion_test.cpp).
//
// The native's own start for a CrashModel's pieces is not a push: 0x13B490 sends every piece of an area hit away from
// the blast's centre at 20 m/s x a factor of the distance alone, up to 30 m/s (docs/re/building-collapse-re.md §1.4), be it
// a brick or a whole storey. A generated building's part is one storey, one piece: a rocket at its foot sent hundreds of
// tonnes up at 24 m/s. Here the part takes what the explosion model says its faces take (blast_physics_logic.h
// PushImpulse per m^2 at each spot of a face, the face's own range and slant), summed over the faces turned to the
// blast, as a rigid body of its solid mass: the sum over the mass its velocity, their moments its turn.
#include "blast_effects_logic.h"
#include "building_voxel_motion.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace crew::buildingblast {
using buildingmotion::Vec3;

struct Box { Vec3 lo,hi,centre;float volume=0; };   // a DSTR part in its building's frame: bounds, mass centre, solid m^3

// The impulse per m^2 a face `size` across takes at a range, on a log grid between two ranges (a part is many spots, the
// integral behind each value is not cheap).
class FaceLoad {
    static constexpr int kRows=16;
    std::array<double,kRows> rows{};
    double from=0,step=1;
public:
    FaceLoad(double nearest,double furthest,double radius,double size) noexcept {
        const double least=blast::kLeastZ*blast::CubeRootYield(radius);
        nearest=(std::max)(nearest,least);furthest=(std::max)(furthest,nearest*1.01);
        from=std::log(nearest);step=(std::log(furthest)-from)/(kRows-1);
        blast::Body face;face.area=1.f;face.cd=1.05f;face.depth=static_cast<float>(size*0.5);
        for(int i=0;i<kRows;++i) {
            const auto wave=blast::FreeField(std::exp(from+step*i),radius);
            rows[i]=blast::PushImpulse(wave,face,0.0,blast::TailEnd(wave));
        }
    }
    double At(double range) const noexcept {
        const double f=std::clamp((std::log((std::max)(range,1e-6))-from)/step,0.0,kRows-1.0);
        const int i=(std::min)(static_cast<int>(f),kRows-2);
        return rows[i]+(rows[i+1]-rows[i])*(f-i);
    }
};

struct Push { Vec3 velocity{},omega{}; };   // of the mass centre, about it (the building's frame)
// `burst`: the blast's centre in the building's frame; `radius`: the stock radius of what its air blast has left.
// A burst inside the part's box pushes no face of it outwards: nothing.
inline Push PushOf(const Box& part,Vec3 burst,float radius) noexcept {
    Push out;
    const double kg=part.volume*blastfx::kPartDensity;
    if(!(kg>0) || !(radius>0) || !buildingmotion::Finite(burst) || !buildingmotion::Finite(part.lo) || !buildingmotion::Finite(part.hi))return out;
    const float lo[]={part.lo.x,part.lo.y,part.lo.z},hi[]={part.hi.x,part.hi.y,part.hi.z},c[]={burst.x,burst.y,burst.z};
    const float m[]={part.centre.x,part.centre.y,part.centre.z};
    const double size[]={hi[0]-lo[0],hi[1]-lo[1],hi[2]-lo[2]};
    if(!(size[0]>0 && size[1]>0 && size[2]>0))return out;
    double least=0,most=0;
    for(int k=0;k<3;++k) {
        const double gap=c[k]-std::clamp(c[k],lo[k],hi[k]),reach=(std::max)(std::fabs(c[k]-lo[k]),std::fabs(hi[k]-c[k]));
        least+=gap*gap;most+=reach*reach;
    }
    double sum[3]{},turn[3]{};
    for(int k=0;k<3;++k) {
        const bool below=c[k]<lo[k];
        if(!below && !(c[k]>hi[k]))continue;
        const int a=(k+1)%3,b=(k+2)%3;
        const FaceLoad load(std::sqrt(least),std::sqrt(most),radius,(std::min)(size[a],size[b]));
        const double plane=below ? lo[k] : hi[k],away=std::fabs(plane-c[k]);
        // Even steps of the angle seen from the blast: fine where the face is close to it.
        constexpr int kCells=24;
        const auto spots=[&](int axis,std::array<double,kCells>& at,std::array<double,kCells>& width) {
            const double scale=(std::max)(away,0.25),u0=std::asinh((lo[axis]-c[axis])/scale),u1=std::asinh((hi[axis]-c[axis])/scale);
            double last=lo[axis];
            for(int i=0;i<kCells;++i) {
                const double next=i==kCells-1 ? hi[axis] : c[axis]+scale*std::sinh(u0+(u1-u0)*(i+1)/kCells);
                at[i]=0.5*(last+next);width[i]=next-last;last=next;
            }
        };
        std::array<double,kCells> pa{},wa{},pb{},wb{};
        spots(a,pa,wa);spots(b,pb,wb);
        for(int i=0;i<kCells;++i)for(int j=0;j<kCells;++j) {
            const double da=pa[i]-c[a],db=pb[j]-c[b],range=std::sqrt(away*away+da*da+db*db);
            const double push=load.At(range)*wa[i]*wb[j]*(away/range)*(below ? 1.0 : -1.0);
            sum[k]+=push;
            // r x (push on axis k)
            turn[a]+=(pb[j]-m[b])*push;
            turn[b]-=(pa[i]-m[a])*push;
        }
    }
    const auto axis=[&](const double (&v)[3],int k,double over) {return static_cast<float>(over>0 ? v[k]/over : 0.0);};
    out.velocity={axis(sum,0,kg),axis(sum,1,kg),axis(sum,2,kg)};
    const auto inertia=[&](int k){const double p=size[(k+1)%3],q=size[(k+2)%3];return kg*(p*p+q*q)/12.0;};
    out.omega={axis(turn,0,inertia(0)),axis(turn,1,inertia(1)),axis(turn,2,inertia(2))};
    if(!buildingmotion::Finite(out.velocity) || !buildingmotion::Finite(out.omega))return {};
    return out;
}

// How a part the native takes over moves on: `carried` (a loose part's own motion; at rest for a standing one) plus the
// push of the blast that broke it off (`radius` 0: no blast). `matrix`: the building's world matrix moved with the part.
inline buildingmotion::DebrisMotion MotionOf(const Box& part,const float* matrix,buildingmotion::DebrisMotion carried,
                                             Vec3 burst,float radius) noexcept {
    const auto row=[&](int r){return Vec3{matrix[4*r],matrix[4*r+1],matrix[4*r+2]};};
    const Vec3 x=row(0),y=row(1),z=row(2),pos=row(3);
    const auto world=[&](Vec3 v){return x*v.x+y*v.y+z*v.z;};
    const Vec3 centre=pos+world(part.centre);
    const Vec3 rel=burst-pos;
    const Push push=radius>0 ? PushOf(part,{Dot(rel,x),Dot(rel,y),Dot(rel,z)},radius) : Push{};
    buildingmotion::DebrisMotion out;
    out.centre=centre;out.owned=true;
    out.velocity=(carried.owned ? carried.VelocityAt(centre) : Vec3{})+world(push.velocity);
    out.omega=(carried.owned ? carried.omega : Vec3{})+world(push.omega);
    return out;
}
}  // namespace crew::buildingblast
