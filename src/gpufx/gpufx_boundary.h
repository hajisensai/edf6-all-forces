// Collision samples shared by local air, shelter acoustics and the DXR
// off-camera mesh. The renderer receives only a mask and owned triangles.
// Static collision only: never query the game from a GPU callback.
#pragma once
#include "gpufx_rays.h"
#include "../wind_grid.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace crew::gpufx::boundary {
inline constexpr unsigned kWidth=32,kHeight=16,kDepth=32;
inline constexpr int kViews=2;

// Horizontal support in a one-metre cell, integrated along the actual
// finite opening. Used by the CPU audit of the GPU readback. Along the
// major tangent axis, blend box and tent kernels with the absolute slope.
// Both translate to a partition of unity on the cell lattice. The minor
// axis uses a tent. Thus the sum over unoccluded cells is the true width,
// even on a diagonal, and an axial window retains the original box rule.
inline float WindowWidth(float x,float z,float nx,float nz,float halfWidth) noexcept {
    const float length2=nx*nx+nz*nz;
    if(!(halfWidth>0 && length2>.99f && length2<1.01f) || !std::isfinite(x+z+nx+nz+halfWidth))return 0;
    if(nx==0 || nz==0) {
        const float across=std::abs(x*nz-z*nx);
        const float span=std::clamp((std::min)(2.f*halfWidth,halfWidth+.5f-across),0.f,1.f);
        return span*std::clamp(1.f-std::abs(x*nx+z*nz),0.f,1.f);
    }
    const bool alongX=std::abs(nz)>std::abs(nx);
    const float q=alongX ? x : z,p=alongX ? z : x;
    const float major=std::abs(alongX ? nz : nx);
    const float slope=alongX ? -nx/nz : -nz/nx;
    const float r=std::abs(slope),a=(slope<0 ? -1.f : 1.f)*(p-slope*q);
    const float lo=(std::max)({-1.f,q-halfWidth*major,(-1.f-a)/r});
    const float hi=(std::min)({ 1.f,q+halfWidth*major,( 1.f-a)/r});
    if(!(hi>lo))return 0;
    // Zeroth and first moments of the mixed major-axis weight. Split
    // at the apex so the minor weight is linear on either side.
    const auto moments=[&](float u) {
        const float c=std::clamp(u,-.5f,.5f),v=std::abs(u);
        return std::array<float,2>{
            (1.f-r)*c+r*u*(1.f-.5f*v),
            (1.f-r)*.5f*c*c+r*u*u*(.5f-v/3.f)};
    };
    const auto start=moments(lo),mid=moments(std::clamp(-a/r,lo,hi)),end=moments(hi);
    const float lower=(1.f+a)*(mid[0]-start[0])+r*(mid[1]-start[1]);
    const float upper=(1.f-a)*(end[0]-mid[0])-r*(end[1]-mid[1]);
    return std::clamp((lower+upper)/major,0.f,1.f);
}
struct Mask {
    float base[3]{}; // cell-centre coordinates in the current local world
    unsigned count=0;
    std::uint32_t bits[kWidth*kHeight*kDepth/32]{};
    static constexpr bool Inside(int x,int y,int z) noexcept {
        return x>=0 && x<int(kWidth) && y>=0 && y<int(kHeight) && z>=0 && z<int(kDepth);
    }
    bool Solid(int x,int y,int z) const noexcept {
        return Inside(x,y,z) && (bits[y+z*kHeight]&(1u<<x))!=0;
    }
    void Mark(int x,int y,int z) noexcept {
        if(!Inside(x,y,z))return;
        auto& word=bits[y+z*kHeight];
        const auto bit=1u<<x;
        if(!(word&bit)){word|=bit;++count;}
    }
    // A coarse collision patch may cover a sub-cell passage. Only the
    // physically verified throat of an opening overrides that patch. A jet
    // behind it must still encounter the next wall normally.
    unsigned Open(const windflow::Ventilation& vents) noexcept {
        const unsigned before=count;
        for(const auto& j:vents.jets) {
            if(!count)break;
            const double x=double(j.center[0])-base[0],y=double(j.center[1])-base[1],z=double(j.center[2])-base[2];
            const double a=j.normal[0],b=j.normal[2];
            if(!std::isfinite(x+y+z+a+b+j.halfWidth+j.halfHeight) ||
               !(a*a+b*b>.96 && a*a+b*b<1.04 && j.halfWidth>0.f && j.halfHeight>0.f))continue;
            // Exact separating axes for a finite horizontal segment and
            // a one-metre square: X, Z and the aperture normal. An end
            // point or corner alone has zero area. A plane lying exactly
            // on an axial cell face spans both adjacent voxels.
            const auto first=[](double p,int n,bool strict) {
                return int(std::clamp(strict ? std::floor(p)+1 : std::ceil(p),0.,double(n)));
            };
            const auto last=[](double p,int n,bool strict) {
                return int(std::clamp(strict ? std::ceil(p)-1 : std::floor(p),-1.,double(n-1)));
            };
            const double ex=.5+std::abs(b)*j.halfWidth,ez=.5+std::abs(a)*j.halfWidth;
            const double ey=.5+j.halfHeight,normal=.5*(std::abs(a)+std::abs(b));
            const int x0=first(x-ex,kWidth,b!=0),x1=last(x+ex,kWidth,b!=0);
            const int y0=first(y-ey,kHeight,true),y1=last(y+ey,kHeight,true);
            const int z0=first(z-ez,kDepth,a!=0),z1=last(z+ez,kDepth,a!=0);
            if(y0>y1)continue;
            for(int iz=z0;iz<=z1;++iz)for(int ix=x0;ix<=x1;++ix) {
                if(a && b && std::abs((ix-x)*a+(iz-z)*b)>=normal)continue;
                for(int iy=y0;iy<=y1;++iy) {
                    auto& w=bits[iy+iz*kHeight];
                    const auto bit=1u<<ix;
                    if(w&bit){w&=~bit;--count;}
                }
            }
        }
        return before-count;
    }
    void MoveOrigin(const float* off) noexcept {for(int j=0;j<3;++j)base[j]+=off[j];}
    // A delayed air reading is useful only if its source cell is still
    // in sight of this ear. Walk the existing mask after verified windows
    // were opened. Positions are arbitrary, not necessarily cell centres.
    bool ClearSegment(const float* a,const float* b) const noexcept {
        if(!a || !b)return false;
        if(!count)return true;
        constexpr int extent[3]{int(kWidth),int(kHeight),int(kDepth)};
        constexpr auto inf=std::numeric_limits<double>::infinity();
        int q[3]{},end[3]{},side[3]{};
        double next[3]{},step[3]{};
        for(int i=0;i<3;++i) {
            const double u=double(a[i])-base[i]+.5,v=double(b[i])-base[i]+.5;
            if(!(u>=0 && u<extent[i] && v>=0 && v<extent[i]))return false;
            q[i]=int(u);end[i]=int(v);
            if(q[i]==end[i]){next[i]=inf;continue;}
            side[i]=v>u ? 1 : -1;
            step[i]=1./std::abs(v-u);
            next[i]=(side[i]>0 ? q[i]+1.-u : u-q[i])*step[i];
        }
        if(Solid(q[0],q[1],q[2]))return false;
        for(;;) {
            const double t=(std::min)({next[0],next[1],next[2]});
            if(t==inf)return true;
            unsigned hit=0;
            for(unsigned k=0;k<3;++k)if(next[k]<=t+1.e-12)hit|=1u<<k;
            // A corner contact must not tunnel through either side.
            for(auto mask=hit;mask;mask=(mask-1)&hit) {
                if(Solid(q[0]+((mask&1) ? side[0] : 0),q[1]+((mask&2) ? side[1] : 0),
                         q[2]+((mask&4) ? side[2] : 0)))return false;
            }
            for(unsigned k=0;k<3;++k)if(hit&(1u<<k)) {
                q[k]+=side[k];next[k]=q[k]==end[k] ? inf : next[k]+step[k];
            }
        }
    }
    bool Contains(const float* p) const noexcept {
        int cell[3];
        for(int j=0;j<3;++j) {
            const float n=p[j]-base[j]+.5f;
            if(!(n>=0 && n<32))return false;
            cell[j]=static_cast<int>(n);
        }
        return Solid(cell[0],cell[1],cell[2]);
    }
};
static_assert(sizeof(Mask)==2064);
inline bool Observable(const Mask& mask,const float* normal,int x,int y,int z) noexcept {
    return Mask::Inside(x,y,z) && !mask.Solid(x,y,z) &&
           !(normal[0] && mask.Solid(x+1,y,z)) && !(normal[2] && mask.Solid(x,y,z+1));
}
inline float WindowFactor(const Mask& cells,const windflow::Jet& j,int i,int k,int l) noexcept {
    if(!(std::abs(j.speed)>.0001f && j.reach>=1.f && j.halfHeight>0.f))return 0;
    const float x=cells.base[0]+i,y=cells.base[1]+k,z=cells.base[2]+l;
    const float vertical=std::clamp((std::min)(2.f*j.halfHeight,j.halfHeight+.5f-std::abs(y-j.center[1])),0.f,1.f);
    if(!vertical)return 0;
    const auto* n=j.normal;
    const float dx=x-j.center[0],dz=z-j.center[2];
    const float along=dx*n[0]+dz*n[2];
    if(std::abs(along)>std::abs(n[0])+std::abs(n[2]))return 0;
    const float plane[]={x-along*n[0],y,z-along*n[2]};
    if(cells.Contains(plane))return 0;
    return WindowWidth(dx,dz,n[0],n[2],j.halfWidth)*vertical;
}
struct WindowChoice {
    const windflow::Jet* jet=nullptr; // borrowed during this survey only
    int cell[3]{};
};
// A diagnostic on the real primary grid needs a supported, unmasked
// receiving cell, not just an opening intersecting a workgroup bound.
// Rotate the observation, never the uploaded list. A persistent strong
// jet must not hide every weaker window in the primary field. Use the
// best receiving cell of each jet, skipping masked or distant jets.
inline WindowChoice PlayerWindow(const Mask& mask,const windflow::Ventilation& vents,
                                 std::size_t* cursor=nullptr) noexcept {
    WindowChoice choice{};
    float best=0;
    const auto count=vents.jets.size();
    const auto first=cursor && *cursor<count ? *cursor : 0;
    for(std::size_t n=0;n<count;++n) {
        const auto index=(first+n)%count;
        const auto& j=vents.jets[index];
        const float nx=j.normal[0],nz=j.normal[2];
        if(!(j.halfWidth>0 && j.halfHeight>0 && j.reach>=1.f && std::abs(j.speed)>.0001f) ||
           !std::isfinite(j.center[0]+j.center[1]+j.center[2]+j.halfWidth+j.halfHeight+nx+nz+j.speed))continue;
        const float half[]={std::abs(nz)*j.halfWidth+1.f,j.halfHeight+.5f,std::abs(nx)*j.halfWidth+1.f};
        const int size[]={int(kWidth),int(kHeight),int(kDepth)};
        int lo[3],hi[3];
        for(unsigned d=0;d<3;++d) {
            const float c=j.center[d]-mask.base[d];
            lo[d]=int(std::ceil(std::clamp(c-half[d],0.f,float(size[d]))));
            hi[d]=int(std::floor(std::clamp(c+half[d],-1.f,float(size[d]-1))));
        }
        for(int z=lo[2];z<=hi[2];++z)for(int y=lo[1];y<=hi[1];++y)for(int x=lo[0];x<=hi[0];++x) {
            if(!Observable(mask,j.normal,x,y,z))continue;
            const float score=std::abs(j.speed)*WindowFactor(mask,j,x,y,z);
            if(score>best){best=score;choice={&j,{x,y,z}};}
        }
        if(cursor && choice.jet){*cursor=(index+1)%count;return choice;}
    }
    return choice;
}
// Only a probe uses this independent CPU evaluation. If all contributing
// normals are parallel, a control sample's scalar projection is sufficient
// to predict the live velocity shift, including the two window halves.
// The regular player grid can carry previous residual velocity. Its
// blocked components stay unauditable. Only a clean, reset diagnostic
// grid may use the blocked components of its measured GPU residual.
struct WindowResponse {
    float gain=0,target=0;
    unsigned contributing=0,closedAxes=0;
    bool auditable=false;
};
inline WindowResponse Response(const windflow::WindowProbe& probe,bool isolated=false) noexcept {
    WindowResponse out{};
    if(!probe.walls)return out;
    const auto& cells=*probe.walls;
    const auto& n=probe.target.normal;
    const auto* q=probe.cell;
    if(!Mask::Inside(q[0],q[1],q[2]) || cells.Solid(q[0],q[1],q[2]))return out;
    const bool closedX=cells.Solid(q[0]+1,q[1],q[2]),closedZ=cells.Solid(q[0],q[1],q[2]+1);
    out.closedAxes=(closedX ? 1u:0u)|(closedZ ? 2u:0u);
    if((probe.player || !isolated) && ((n[0] && closedX) || (n[2] && closedZ)))return out;
    const float visible=(closedX ? 0.f : n[0]*n[0])+(closedZ ? 0.f : n[2]*n[2]);
    if(!(visible>0.f))return out;
    double weight=0,sum=0;
    for(const auto& j:probe.local.jets) {
        const float factor=WindowFactor(cells,j,q[0],q[1],q[2]);
        if(!(factor>0))continue;
        const auto* m=j.normal;
        const bool same=m[0]==n[0] && m[2]==n[2];
        if(!same && (m[0]!=-n[0] || m[2]!=-n[2]))return out;
        sum+=double(factor)*(same ? j.speed : -j.speed);
        weight+=factor;++out.contributing;
    }
    if(weight>0) {
        out.gain=float((std::min)(1.,weight)*visible);
        out.target=float(sum/weight);out.auditable=true;
    }
    return out;
}
struct Sample {
    float hit[3]{},normal[3]{},at=-100.f;
    bool valid=false;
};
struct Environment {
    float roof=0,windBreak=0;
    bool ready=false;
};
inline void Panel(const Sample& s,int axis,std::vector<rays::Triangle>& out) {
    // One tangent patch per hit. Never connect unrelated depths across
    // a doorway. Grazing surfaces are sampled by the other two scans.
    if(std::fabs(s.normal[axis])<.62f || out.size()+2>rays::kMaxExtra)return;
    const int a=(axis+1)%3,b=(axis+2)%3;
    float v[4][3]{};
    for(int corner=0;corner<4;++corner) {
        const float u=(corner&1) ? 1.f : -1.f,w=(corner&2) ? 1.f : -1.f;
        v[corner][a]=s.hit[a]+u;v[corner][b]=s.hit[b]+w;
        v[corner][axis]=s.hit[axis]-(u*s.normal[a]+w*s.normal[b])/s.normal[axis];
    }
    for(int i=0;i<2;++i) {
        rays::Triangle triangle{};
        for(int j=0;j<3;++j) {
            triangle.a[j]=v[0][j];triangle.b[j]=v[i ? 3 : 1][j];triangle.c[j]=v[i ? 2 : 3][j];
            triangle.albedo[j]=axis==1 ? .23f-.04f*j : .32f;
        }
        out.push_back(triangle);
    }
}
class Survey {
    static constexpr unsigned kSamples=1024;
    std::array<Sample,kSamples> samples_{};
    unsigned cursor_=0;
    float previous_[3]{};
    bool initialized_=false;
    static int Axis(unsigned i) noexcept {return i<256 ? 0 : i<768 ? 1 : 2;}
    static void Segment(unsigned index,const float* eye,float* start,float* end) noexcept {
        const int axis=Axis(index),a=(axis+1)%3,b=(axis+2)%3;
        const unsigned k=(index-(axis==0 ? 0u : axis==1 ? 256u : 768u))/2;
        const unsigned stride=a==1 ? 8u : 16u;
        for(int j=0;j<3;++j)start[j]=std::floor(eye[j]/2.f)*2.f;
        start[a]+=2.f*float(k%stride)-(a==1 ? 5.f : 15.f);
        start[b]+=2.f*float(k/stride)-(b==1 ? 5.f : 15.f);
        if(axis==1)start[axis]+=1.5f;
        for(int j=0;j<3;++j)end[j]=start[j];
        end[axis]+=(index&1u) ? (axis==1 ? 48.f : 17.f) : (axis==1 ? -9.f : -17.f);
    }
public:
    void Clear() noexcept {
        for(auto& s:samples_)s.valid=false;
        cursor_=0;initialized_=false;
    }
    void MoveOrigin(const float* off) noexcept {
        for(int j=0;j<3;++j)previous_[j]+=off[j];
        for(auto& s:samples_)if(s.valid)for(int j=0;j<3;++j)s.hit[j]+=off[j];
    }
    void Invalidate(const float* at,float radius) noexcept {
        for(auto& s:samples_)if(s.valid) {
            const float dx=s.hit[0]-at[0],dz=s.hit[2]-at[2];
            if(dx*dx+dz*dz<=radius*radius)s.valid=false;
        }
    }
    template<class Ray>
    void SampleRays(const float* eye,float now,unsigned budget,Ray ray) noexcept {
        for(int j=0;j<3;++j) {
            if(!std::isfinite(eye[j])){Clear();return;}
            if(initialized_ && std::fabs(eye[j]-previous_[j])>18.f)Clear();
            previous_[j]=eye[j];
        }
        initialized_=true;
        for(unsigned i=0;i<budget;++i) {
            // Odd stride permutes every direction over each refresh cycle.
            const unsigned index=(cursor_++*269u)&(kSamples-1);
            float a[3]{},b[3]{};Segment(index,eye,a,b);
            auto& s=samples_[index];s.valid=false;s.at=now;
            if(!ray(a,b,s.hit,s.normal))continue;
            const int axis=Axis(index);
            float n=0;bool good=true;
            for(int j=0;j<3;++j) {
                n+=s.normal[j]*s.normal[j];
                if(!(s.hit[j]>=(std::min)(a[j],b[j])-.2f && s.hit[j]<=(std::max)(a[j],b[j])+.2f))good=false;
            }
            if(!good || !(n>.25f && n<4.f))continue;
            const float sign=s.normal[axis]*(b[axis]-a[axis])>0 ? -1.f : 1.f;
            for(auto& v:s.normal)v*=sign/std::sqrt(n);
            s.valid=true;
        }
    }
    Environment Build(const float* eye,float now,const float* wind,Mask& out,std::vector<rays::Triangle>* mesh,
                      bool centerProbe=false) const {
        out={};
        for(int j=0;j<3;++j)out.base[j]=centerProbe ? eye[j]-(j==1 ? 7.f : 16.f)
                                                    : std::floor(eye[j])-(j==1 ? 6.f : 16.f);
        Environment environment{};
        if(!initialized_)return environment;
        if(mesh)mesh->clear();
        unsigned ceilings=0,obstacles=0;
        const float speed=std::sqrt(wind[0]*wind[0]+wind[2]*wind[2]);
        for(unsigned i=0;i<kSamples;++i) {
            const auto& s=samples_[i];
            if(!s.valid || now<s.at || now-s.at>2.5f)continue;
            const int axis=Axis(i);
            if(std::fabs(s.normal[axis])<.46f)continue;
            const float x=s.hit[0]-eye[0],y=s.hit[1]-eye[1],z=s.hit[2]-eye[2];
            if(std::fabs(x)>18.f || std::fabs(z)>18.f || std::fabs(y)>50.f)continue;
            if(axis==1 && y>1.65f && x*x+z*z<14.f)++ceilings;
            if(axis!=1 && std::fabs(y)<3.5f && x*x+z*z<81.f && x*wind[0]+z*wind[2]<-speed)++obstacles;
            if(mesh)Panel(s,axis,*mesh);
            if(y>11.f || y<-8.f)continue;
            const int a=(axis+1)%3,b=(axis+2)%3;
            for(int k=0;k<4;++k) {
                int q[3]{};
                q[a]=int(std::floor(s.hit[a]-out.base[a]))-(k&1);
                q[b]=int(std::floor(s.hit[b]-out.base[b]))-((k>>1)&1);
                const float u=out.base[a]+q[a]-s.hit[a],v=out.base[b]+q[b]-s.hit[b];
                const float plane=s.hit[axis]-(u*s.normal[a]+v*s.normal[b])/s.normal[axis];
                q[axis]=int(std::floor(plane-out.base[axis]+(s.normal[axis]>0 ? .01f : .99f)));
                out.Mark(q[0],q[1],q[2]);
            }
        }
        environment.roof=std::clamp(float(ceilings)/7.f,0.f,1.f);
        environment.windBreak=std::clamp(float(obstacles)/10.f,0.f,1.f);
        environment.ready=cursor_>=128;
        return environment;
    }
};
} // namespace crew::gpufx::boundary
