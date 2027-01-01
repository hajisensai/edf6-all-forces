// Independent check of the two native AABB-world / explicit-body
// nearest ray paths. Pixel tolerances do not enter this comparison.
// The wider branch only covers rigid static surfaces; the stock
// hit body, face, material and directed normal must all be identical.
#pragma once
#include "streamworld_island_cast.h"
#include <cmath>
#include <cstring>
#include <limits>

namespace crew::streamworld::islands::cast {
struct Precision {
    double error=0.,limit=0.,fractionGap=0.;
    bool legacy=false,identity=false,adjacent=false,clear=false,accepted=false;
};
inline Id Word(float value) noexcept {
    Id bits=0;std::memcpy(&bits,&value,sizeof bits);return bits;
}
inline double Ulp(double value) noexcept {
    const auto x=static_cast<float>(std::abs(value));
    return double(std::nextafter(x,INFINITY))-x;
}
inline bool SameFace(const Hit& a,const Hit& b) noexcept {
    return a.id!=kNoBodyId && (a.id&0xFFFFFFu)!=0xFFFFFFu && a.id==b.id && a.key==b.key &&
           a.material==b.material && a.tag==b.tag && a.flags==b.flags &&
           std::equal(std::begin(a.normal),std::end(a.normal),std::begin(b.normal));
}
// 0x160293A and 0x99104F form (start - body origin). Both pass
// the float32 delta from the original ray through the local frame.
// The plane/direction error is bounded in each axis at the *actual*
// subtraction, product, local addition and world addition scales.
inline double Rounding(float start,float base,float delta,float fraction,float position) noexcept {
    const double local=double(start)-base;
    const double increment=double(delta)*fraction;
    const double sum=double(static_cast<float>(local))+static_cast<float>(increment);
    const double projected=double(base)+static_cast<float>(sum);
    return .5*(Ulp(local)+Ulp(increment)+Ulp(sum)+(std::max)(Ulp(projected),Ulp(position)));
}
inline bool Rigid(const float* r) noexcept {
    if(!r)return true; // identity in the pure axis-only fixture
    for(int a=0;a<3;++a)for(int b=0;b<=a;++b) {
        double dot=0.;
        for(int i=0;i<3;++i)dot+=double(r[a*4+i])*r[b*4+i];
        if(!(std::abs(dot-(a==b ? 1. : 0.))<1.e-5))return false;
    }
    const double cross=(double(r[0])*r[5]-double(r[1])*r[4])*r[10]+
        (double(r[1])*r[6]-double(r[2])*r[5])*r[8]+(double(r[2])*r[4]-double(r[0])*r[6])*r[9];
    return cross>0.;
}
struct Term {double ideal=0.,error=0.;};
inline Term Sum(Term a,Term b) noexcept {
    const auto value=a.ideal+b.ideal,error=a.error+b.error;
    if(!a.ideal && !a.error)return b;
    if(!b.ideal && !b.error)return a;
    return {value,error+.5*Ulp(std::abs(value)+error)};
}
inline Term Scale(Term a,float b) noexcept {
    if(b==0.f)return {};
    if(b==1.f || b==-1.f)return {a.ideal*b,a.error};
    const auto value=a.ideal*b,error=a.error*std::abs(b);
    return {value,error+.5*Ulp(std::abs(value)+error)};
}
// 0x991030 and 0x990E20 use the transpose of the three body columns.
// 0x160293A..0x16029CD uses the same order inline. Include the actual
// non-identity components rather than assuming a distant X error can
// only appear on the X axis, e.g. on a rotated building.
inline void Bounds(const Request& ray,const Hit& hit,const float* base,const float* rotation,double* limits) noexcept {
    Term local[3]{};
    bool aligned=true;
    for(int i=0;i<3;++i) {
        Term position,direction;
        for(int k=0;k<3;++k) {
            const float unit=i==k ? 1.f : 0.f;
            const float value=rotation ? rotation[i*4+k] : unit;
            aligned&=value==unit;
            position=Sum(position,Scale(Sum({ray.start[k]},{-base[k]}),value));
            direction=Sum(direction,Scale({ray.finish[k]-ray.start[k]},value));
        }
        local[i]=Sum(position,Scale(direction,hit.fraction));
    }
    for(int k=0;k<3;++k) {
        const float delta=ray.finish[k]-ray.start[k];
        if(aligned) {
            limits[k]=Rounding(ray.start[k],base[k],delta,hit.fraction,hit.point[k]);
            continue;
        }
        Term mapped;
        for(int i=0;i<3;++i)mapped=Sum(mapped,Scale(local[i],rotation[i*4+k]));
        mapped=Sum(mapped,{base[k]});
        const auto direct=ray.start[k]+double(delta)*hit.fraction;
        limits[k]=mapped.error+std::abs(mapped.ideal-direct);
    }
}
inline Precision CompareRay(const Request& ray,const Hit& full,const Hit& grouped,const float* base,
                            bool fixed,const Hit& competing,const float* rotation=nullptr) noexcept {
    Precision result;
    if(!(full.fraction>=0.f && full.fraction<=1.f && grouped.fraction>=0.f && grouped.fraction<=1.f))return result;
    result.identity=SameFace(full,grouped);
    result.adjacent=full.fraction==grouped.fraction || std::nextafter(full.fraction,grouped.fraction)==grouped.fraction;
    result.fractionGap=std::abs(double(full.fraction)-grouped.fraction);
    const bool axes=Rigid(rotation);
    double low[3]{},high[3]{};
    if(axes){Bounds(ray,full,base,rotation,low);Bounds(ray,grouped,base,rotation,high);}
    bool projects=axes;
    double length2=0.,normal2=0.,error2=0.,limit2=0.,facing=0.;
    for(unsigned i=0;i<3;++i) {
        const float a=ray.start[i],delta=ray.finish[i]-a;
        const float x=full.point[i],y=grouped.point[i];
        if(!std::isfinite(a+delta+x+y+base[i]+full.normal[i]+grouped.normal[i]))return result;
        const double l=(std::min)(low[i],.05),r=(std::min)(high[i],.05);
        const double difference=double(x)-y;
        const double limit=l+r+std::abs(delta)*result.fractionGap;
        if(!(std::abs(double(a)+double(delta)*full.fraction-x)<=l &&
             std::abs(double(a)+double(delta)*grouped.fraction-y)<=r && std::abs(difference)<=limit))projects=false;
        error2+=difference*difference;limit2+=limit*limit;length2+=double(delta)*delta;
        normal2+=double(full.normal[i])*full.normal[i];
        facing+=double(full.normal[i])*delta;
    }
    result.error=std::sqrt(error2);result.limit=std::sqrt(limit2);
    result.legacy=result.error<=.002 && full.fraction==grouped.fraction;
    if(!(length2>0. && normal2>=.98 && normal2<=1.02 && std::isfinite(result.limit)))return result;
    // A different shape key on the same rigid body is another face.
    // For a rounded result, any other body in the uncertainty interval
    // is a conflict even if it was visited in a different layer.
    const auto last=(std::max)(full.fraction,grouped.fraction);
    result.clear=competing.id==kNoBodyId || (competing.id!=full.id && competing.fraction<=1.f &&
        (double(competing.fraction)-last)*std::sqrt(length2)>result.limit);
    // On a long cast the fractions can straddle a rounding boundary
    // even at the very same representable impact. Require identical world
    // coordinates, no more than two ticks and <2 mm along the entire ray.
    // Neither a distinct coordinate nor a competing face gets this path.
    const bool samePoint=result.error==0. && result.fractionGap*std::sqrt(length2)<.002 &&
        std::nextafter(std::nextafter(full.fraction,grouped.fraction),grouped.fraction)==grouped.fraction;
    result.accepted=result.identity && result.clear && (result.legacy ||
        (fixed && !ray.radius && full.key!=0xFFFFFFFFu && facing!=0. &&
         (result.adjacent || samePoint) && projects && result.error<=result.limit));
    return result;
}
} // namespace crew::streamworld::islands::cast
