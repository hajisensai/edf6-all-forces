#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace crew::scenedraw::occlusion {
constexpr unsigned kMostWide=256,kMostHigh=256,kLevels=9;
constexpr float kSky=std::numeric_limits<float>::infinity();
struct Camera { float view[16],proj[16]; };
struct Pyramid {
    Camera camera{};
    unsigned wide=0,high=0;
    float tileX=0,tileY=0,nearLimit=1;
    bool valid=false;
    std::vector<float> level[kLevels];
};

inline bool Perspective(const Camera& c) noexcept {
    if(std::abs(c.proj[11])!=1 || c.proj[15]!=0)return false;
    for(float f:c.view)if(!std::isfinite(f))return false;
    for(float f:c.proj)if(!std::isfinite(f))return false;
    return true;
}

inline float Distance(float depth,const Camera& c) noexcept {
    const float divisor=depth-c.proj[10]*c.proj[11];
    if(!divisor)return kSky;
    const float d=c.proj[14]/divisor;
    return d>0 && std::isfinite(d) ? d : kSky;
}

inline void Build(Pyramid& p,const float* depths,unsigned rowPitchBytes) noexcept {
    p.valid=false;
    unsigned w=p.wide,h=p.high;
    if(!depths || !w || !h || w>kMostWide || h>kMostHigh || rowPitchBytes<w*sizeof(float) ||
       rowPitchBytes%sizeof(float) || !Perspective(p.camera) || !(p.tileX>0 && p.tileX<=w && p.tileY>0 && p.tileY<=h))return;
    p.level[0].resize(w*h);
    // Even a finite far plane leaves its clear pixels without an occluder.
    const float clear=p.camera.proj[14]<0 ? 1.f : 0.f;
    // D3D near depth is the endpoint opposite the clear value, including reversed Z.
    p.nearLimit=(std::max)(1.f,Distance(1.f-clear,p.camera));
    for(unsigned y=0;y<h;++y) {
        const auto* row=depths+y*(rowPitchBytes/sizeof(float));
        for(unsigned x=0;x<w;++x) {
            const float z=row[x];
            p.level[0][y*w+x]=z>=0 && z<=1 && z!=clear ? Distance(z,p.camera) : kSky;
        }
    }
    for(unsigned l=1;l<kLevels;++l) {
        const unsigned cols=(w+1)/2,rows=(h+1)/2;
        const auto& src=p.level[l-1];
        auto& dst=p.level[l];
        dst.resize(cols*rows);
        for(unsigned y=0;y<h;y+=2) {
            const float* a=src.data()+y*w;
            const float* b=y+1<h ? a+w : a;
            for(unsigned x=0;x<w;x+=2) {
                const unsigned next=x+1<w ? x+1 : x;
                dst[(y/2)*cols+x/2]=(std::max)((std::max)(a[x],a[next]),(std::max)(b[x],b[next]));
            }
        }
        w=cols;
        h=rows;
    }
    p.valid=true;
}

inline float Eye(const float* v,unsigned j) noexcept {
    return -(v[12]*v[j*4]+v[13]*v[j*4+1]+v[14]*v[j*4+2]);
}

struct Translation {
    float delta[3]{};
    bool moved=false;
};

inline bool Usable(const Pyramid& p,const Camera& now,unsigned age,Translation& translation) noexcept {
    if(!p.valid || age>3 || !Perspective(p.camera) || !Perspective(now))return false;
    for(unsigned i:{0u,5u}) {
        const float before=p.camera.proj[i];
        if(!before || std::abs(now.proj[i]-before)>0.02f*std::abs(before))return false;
    }
    float squared=0;
    for(unsigned j=0;j<3;++j) {
        const float d=Eye(p.camera.view,j)-Eye(now.view,j);
        translation.delta[j]=d;
        squared+=d*d;
    }
    translation.moved=squared>0;
    return squared<=25;
}

inline float Transform(const float* v,const float* c) noexcept {
    return c[0]*v[0]+c[1]*v[4]+c[2]*v[8]+v[12];
}

struct Range { float lo,hi; };
inline Range Project(float centre,float r,float scale,float shift,float front,float back) noexcept {
    // For each positive W the two endpoints along this axis cover both choices of the other axis.
    const float a=(centre-r)*scale,b=(centre+r)*scale;
    const float lo=(std::min)(a,b),hi=(std::max)(a,b);
    return {(std::min)((lo+front*shift)/front,(lo+back*shift)/back),
            (std::max)((hi+front*shift)/front,(hi+back*shift)/back)};
}

struct Bounds { Range x,y; float front; };
inline bool ProjectBounds(const Pyramid& p,const float centre[3],float r,Bounds& bounds) noexcept {
    const float* v=p.camera.view;
    const float* proj=p.camera.proj;
    const float sign=proj[11],w=sign*Transform(v+2,centre);
    const float front=w-r,back=w+r;
    if(!(front>p.nearLimit && std::isfinite(back)))return false;
    const auto x=Project(Transform(v,centre),r,proj[0],sign*proj[8],front,back);
    const auto y=Project(Transform(v+1,centre),r,proj[5],sign*proj[9],front,back);
    if(!(x.lo>=-1 && x.hi<=1 && y.lo>=-1 && y.hi<=1))return false;
    bounds={x,y,front};
    return true;
}

inline bool Hidden(const Pyramid& p,const float centre[3],float radius,const Translation& translation={}) noexcept {
    if(!p.valid || !(radius>0 && radius<=1000) || !std::isfinite(centre[0]) ||
       !std::isfinite(centre[1]) || !std::isfinite(centre[2]))return false;
    const float r=radius*1.10f+1;
    Bounds bounds;
    if(!ProjectBounds(p,centre,r,bounds))return false;
    auto& [x,y,front]=bounds;
    // Cover both stationary occluders and those translating with the eye in the historical projection.
    if(translation.moved) {
        float shifted[3];
        for(unsigned i=0;i<3;++i)shifted[i]=centre[i]+translation.delta[i];
        Bounds other;
        if(!ProjectBounds(p,shifted,r,other))return false;
        x={(std::min)(x.lo,other.x.lo),(std::max)(x.hi,other.x.hi)};
        y={(std::min)(y.lo,other.y.lo),(std::max)(y.hi,other.y.hi)};
        front=(std::min)(front,other.front);
    }
    unsigned x0=(std::min)(static_cast<unsigned>((1+x.lo)*p.tileX),p.wide-1);
    unsigned x1=(std::min)(static_cast<unsigned>((1+x.hi)*p.tileX),p.wide-1);
    unsigned y0=(std::min)(static_cast<unsigned>((1-y.hi)*p.tileY),p.high-1);
    unsigned y1=(std::min)(static_cast<unsigned>((1-y.lo)*p.tileY),p.high-1);
    unsigned l=0,cols=p.wide;
    while(x1-x0>1 || y1-y0>1) {
        x0>>=1;x1>>=1;y0>>=1;y1>>=1;
        cols=(cols+1)/2;
        ++l;
    }
    const auto* a=p.level[l].data()+y0*cols;
    const auto* b=p.level[l].data()+y1*cols;
    const float m=(std::max)((std::max)(a[x0],a[x1]),(std::max)(b[x0],b[x1]));
    return m*1.002f+0.5f<front;
}
}  // namespace crew::scenedraw::occlusion
