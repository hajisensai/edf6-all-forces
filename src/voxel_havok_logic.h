// Voxel buildings: the sums between voxel_collision.h's Port and what Havok wants to be told (voxel_havok.cpp;
// tests/voxel_motion_test.cpp). Pure.
#pragma once
#include "voxel_collision.h"
#include "finite.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::voxel::havok {

// Whether every number of it is one (finite.h). A turn of no length is none either: it has no columns.
inline bool Sound(const Pose& p) noexcept {
    const float* const q=p.rotation;
    return Finite(p.position,3) && Finite(q,4) && q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]>0.25f;
}
inline bool Sound(const Motion& m) noexcept { return Finite(m.linear,3) && Finite(m.angular,3); }
inline bool Sound(const Mass& m) noexcept { return EachFinite(m.kg) && m.kg>0 && Finite(m.centre,3) && Finite(m.inertia,6); }
inline bool Sound(const Block& b) noexcept {
    if(!Finite(b.low,3) || !Finite(b.high,3) || !Finite(b.at,3))return false;
    return b.high[0]>b.low[0] && b.high[1]>b.low[1] && b.high[2]>b.low[2];
}

// The radius to give the box maker (0xE0EDB0) for a box whose shortest side is `side`. It takes sqrt(3) times the radius off every
// face and rounds that much back on; for a box thinner than that takes, it leaves the low face and pushes the high one out (4 cm on
// a sheet of 1 cm). A quarter of the side: half of the box is left, and all six faces are where they are to be.
inline float RadiusOf(float side) noexcept { return std::min(kBoxRadius,side/(4*1.7320508f)); }

// A symmetric matrix (xx yy zz xy xz yz) as three moments about axes of their own: `rotation` turns those axes into the
// body's (a unit quaternion). Havok has no room for the other three numbers.
struct Principal { double moment[3]{};float rotation[4]{0,0,0,1}; };
inline Principal PrincipalOf(const double inertia[6]) noexcept {
    double m[3][3]{{inertia[0],inertia[3],inertia[4]},{inertia[3],inertia[1],inertia[5]},{inertia[4],inertia[5],inertia[2]}};
    double v[3][3]{{1,0,0},{0,1,0},{0,0,1}};    // columns: the axes
    for(int sweep=0;sweep<24;++sweep) {
        const double off=m[0][1]*m[0][1]+m[0][2]*m[0][2]+m[1][2]*m[1][2],on=m[0][0]*m[0][0]+m[1][1]*m[1][1]+m[2][2]*m[2][2];
        if(off<=on*1e-20)break;
        for(int p=0;p<2;++p)for(int q=p+1;q<3;++q) {
            if(m[p][q]==0)continue;
            const double t0=(m[q][q]-m[p][p])/(2*m[p][q]),t=(t0<0 ? -1 : 1)/(std::abs(t0)+std::sqrt(t0*t0+1)),c=1/std::sqrt(t*t+1),s=t*c;
            for(int k=0;k<3;++k){const double a=m[k][p],b=m[k][q];m[k][p]=c*a-s*b;m[k][q]=s*a+c*b;}
            for(int k=0;k<3;++k){const double a=m[p][k],b=m[q][k];m[p][k]=c*a-s*b;m[q][k]=s*a+c*b;}
            for(int k=0;k<3;++k){const double a=v[k][p],b=v[k][q];v[k][p]=c*a-s*b;v[k][q]=s*a+c*b;}
        }
    }
    Principal out;                              // every step a turn, so `v` stays one: no mirror
    for(int k=0;k<3;++k)out.moment[k]=m[k][k];
    const double trace=v[0][0]+v[1][1]+v[2][2];
    double q[4];
    if(trace>0) {
        const double s=std::sqrt(trace+1)*2;
        q[3]=s/4;q[0]=(v[2][1]-v[1][2])/s;q[1]=(v[0][2]-v[2][0])/s;q[2]=(v[1][0]-v[0][1])/s;
    } else {
        const int i=v[0][0]>=v[1][1] && v[0][0]>=v[2][2] ? 0 : v[1][1]>=v[2][2] ? 1 : 2,j=(i+1)%3,k=(i+2)%3;
        const double s=std::sqrt(std::max(v[i][i]-v[j][j]-v[k][k]+1,0.0))*2;
        q[i]=s/4;q[3]=(v[k][j]-v[j][k])/s;q[j]=(v[j][i]+v[i][j])/s;q[k]=(v[k][i]+v[i][k])/s;
    }
    const double length=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    for(int k=0;k<4;++k)out.rotation[k]=static_cast<float>(q[k]/length);
    return out;
}

inline void Turned(const float q[4],const float v[3],float out[3]) noexcept {
    const float t[3]{2*(q[1]*v[2]-q[2]*v[1]),2*(q[2]*v[0]-q[0]*v[2]),2*(q[0]*v[1]-q[1]*v[0])};
    out[0]=v[0]+q[3]*t[0]+q[1]*t[2]-q[2]*t[1];
    out[1]=v[1]+q[3]*t[1]+q[2]*t[0]-q[0]*t[2];
    out[2]=v[2]+q[3]*t[2]+q[0]*t[1]-q[1]*t[0];
}
// The motion that has a body at `target` after `seconds`: of its centre of mass (`centre`, the body's frame), and the short way round.
inline Motion Towards(const Pose& now,const Pose& target,const float centre[3],float seconds) noexcept {
    Motion out;
    float from[3],to[3];
    Turned(now.rotation,centre,from);
    Turned(target.rotation,centre,to);
    for(int a=0;a<3;++a)out.linear[a]=(target.position[a]+to[a]-now.position[a]-from[a])/seconds;
    const float* const b=target.rotation;
    const float a[4]{-now.rotation[0],-now.rotation[1],-now.rotation[2],now.rotation[3]};
    float q[4]{b[3]*a[0]+b[0]*a[3]+b[1]*a[2]-b[2]*a[1],b[3]*a[1]+b[1]*a[3]+b[2]*a[0]-b[0]*a[2],
               b[3]*a[2]+b[2]*a[3]+b[0]*a[1]-b[1]*a[0],b[3]*a[3]-b[0]*a[0]-b[1]*a[1]-b[2]*a[2]};
    if(q[3]<0)for(float& v:q)v=-v;
    const float s=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]);
    if(s>1e-7f) {
        const float rate=2*std::atan2(s,q[3])/s/seconds;
        for(int k=0;k<3;++k)out.angular[k]=q[k]*rate;
    }
    return out;
}
// The three columns of a turn as a unit quaternion, and back.
inline void Columns(const float q[4],float out[3][4]) noexcept {
    for(int k=0;k<3;++k) {
        const float unit[3]{k==0 ? 1.0f : 0.0f,k==1 ? 1.0f : 0.0f,k==2 ? 1.0f : 0.0f};
        Turned(q,unit,out[k]);
        out[k][3]=0;
    }
}
inline void FromColumns(const float c[3][4],float q[4]) noexcept {
    const float trace=c[0][0]+c[1][1]+c[2][2];
    if(trace>0) {
        const float s=std::sqrt(trace+1)*2;
        q[3]=s/4;q[0]=(c[1][2]-c[2][1])/s;q[1]=(c[2][0]-c[0][2])/s;q[2]=(c[0][1]-c[1][0])/s;
    } else {
        const int i=c[0][0]>=c[1][1] && c[0][0]>=c[2][2] ? 0 : c[1][1]>=c[2][2] ? 1 : 2,j=(i+1)%3,k=(i+2)%3;
        const float s=std::sqrt(std::max(c[i][i]-c[j][j]-c[k][k]+1,1e-12f))*2;
        q[i]=s/4;q[3]=(c[j][k]-c[k][j])/s;q[j]=(c[i][j]+c[j][i])/s;q[k]=(c[i][k]+c[k][i])/s;
    }
    const float length=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    for(int a=0;a<4;++a)q[a]/=length;
}

}  // namespace crew::voxel::havok
