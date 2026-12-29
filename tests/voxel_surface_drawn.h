// What a Surface draws, read back from a device as triangles, and rays at them: for the tests that hold the picture against the
// matter (voxel_surface_test.cpp, voxel_yard_test.cpp).
#pragma once
#include "voxel_surface_scene.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace drawn {
using Microsoft::WRL::ComPtr;
using namespace crew::voxel;

struct V3 { double x=0,y=0,z=0; };
inline V3 operator+(V3 a,V3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
inline V3 operator-(V3 a,V3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
inline V3 operator*(V3 a,double s) { return {a.x*s,a.y*s,a.z*s}; }
inline double Dot(V3 a,V3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline V3 Cross(V3 a,V3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
inline double Length(V3 a) { return std::sqrt(Dot(a,a)); }

struct Seen { V3 at,normal,tangent,binormal;double u=0,v=0;float weight=0; };
struct Quad4 { Seen v[4];bool wide=false; };
struct Triangle { V3 p[3]; };

inline ComPtr<ID3D11Device> g_device;
inline ComPtr<ID3D11DeviceContext> g_context;

inline std::vector<unsigned char> ReadBack(ID3D11Buffer* b) {
    D3D11_BUFFER_DESC d{};b->GetDesc(&d);
    d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> s;
    std::vector<unsigned char> out;
    if(FAILED(g_device->CreateBuffer(&d,nullptr,&s)))return out;
    g_context->CopyResource(s.Get(),b);
    D3D11_MAPPED_SUBRESOURCE m{};
    if(FAILED(g_context->Map(s.Get(),0,D3D11_MAP_READ,0,&m)))return out;
    out.assign(static_cast<const unsigned char*>(m.pData),static_cast<const unsigned char*>(m.pData)+d.ByteWidth);
    g_context->Unmap(s.Get(),0);
    return out;
}
inline float FromHalf(std::uint16_t h) {
    const int e=(h>>10)&31,f=h&1023;
    const double v=e ? std::ldexp(1024+f,e-25) : std::ldexp(f,-24);
    return static_cast<float>((h&0x8000) ? -v : v);
}
inline void Element(const unsigned char* v,std::int32_t at,int format,float (&out)[4]) {
    for(float& f:out)f=0;
    if(at<0)return;
    for(int k=0;k<4;++k) {
        if(format==7){std::uint16_t h;std::memcpy(&h,v+at+k*2,2);out[k]=FromHalf(h);}
        else if((format==4 && k<3) || (format==12 && k<2) || format==1)std::memcpy(&out[k],v+at+k*4,4);
    }
}
inline Seen Vertex(const unsigned char* v,const VertexLayout& l) {
    Seen s;float f[4];
    Element(v,l.position,l.positionFormat,f);s.at={f[0],f[1],f[2]};
    Element(v,l.normal,l.normalFormat,f);s.normal={f[0],f[1],f[2]};
    Element(v,l.tangent,l.tangentFormat,f);s.tangent={f[0],f[1],f[2]};
    Element(v,l.binormal,l.binormalFormat,f);s.binormal={f[0],f[1],f[2]};
    Element(v,l.uv,l.uvFormat,f);s.u=f[0];s.v=f[1];
    Element(v,l.weight,l.weightFormat,f);s.weight=f[0];
    return s;
}
// What a surface shows: the quads (or pieces) of one mesh, the whole triangles.
struct Drawn { std::vector<Quad4> quads;std::vector<std::array<Seen,3>> whole; };
inline Drawn Read(const SurfaceDraws* s,std::uint32_t mesh,const VertexLayout& l,std::size_t stock=0) {
    Drawn d;
    std::vector<DrawRange> r;
    if(s)for(const DrawRange& one:s->Ranges())if(one.mesh==mesh)r.push_back(one);
    for(std::size_t i=0;i<r.size();++i) {
        const auto vertices=ReadBack(r[i].vertices),indices=ReadBack(r[i].indices);
        if(r[i].stride!=static_cast<std::uint32_t>(l.stride)){std::puts("FAIL: a range of another stride");std::abort();}
        const auto at=[&](std::uint32_t k) {
            std::uint32_t v=0;std::memcpy(&v,indices.data()+(r[i].firstIndex+k)*std::size_t{4},4);
            return static_cast<std::size_t>(static_cast<std::int64_t>(v)+r[i].baseVertex)*r[i].stride;
        };
        const bool quads=vertices.size()!=stock;             // the whole triangles come from a copy of the stock's vertices
        if(quads) {
            for(std::uint32_t k=0;k+6<=r[i].indexCount;k+=6) {
                const std::uint32_t order[4]={0,1,2,5};
                Quad4 q;bool any=false;
                for(int c=0;c<4;++c) {
                    const std::size_t o=at(k+order[c]);
                    for(std::uint32_t b=0;b<r[i].stride;++b)any=any || vertices[o+b];
                    q.v[c]=Vertex(vertices.data()+o,l);
                }
                if(any)d.quads.push_back(q);
            }
        } else {
            for(std::uint32_t k=0;k+3<=r[i].indexCount;k+=3)
                d.whole.push_back({Vertex(vertices.data()+at(k),l),Vertex(vertices.data()+at(k+1),l),Vertex(vertices.data()+at(k+2),l)});
        }
    }
    return d;
}

inline bool IsBar(const Quad4& q) {       // the steel's tile of the atlas
    const double u=q.v[0].u*kAtlasColumns,v=q.v[0].v*kAtlasRows;
    return static_cast<int>(u)+static_cast<int>(v)*kAtlasColumns==static_cast<int>(Tile::steel);
}
inline V3 InCells(const Grid& g,V3 p) {
    return {(p.x*kUnit-g.origin.x)/g.cell.x,(p.y*kUnit-g.origin.y)/g.cell.y,(p.z*kUnit-g.origin.z)/g.cell.z};
}
inline double ToTriangle(V3 p,const Triangle& t) {
    // The closest point by the regions of the triangle (Ericson).
    const V3 a=t.p[0],b=t.p[1],c=t.p[2],ab=b-a,ac=c-a,ap=p-a;
    const double d1=Dot(ab,ap),d2=Dot(ac,ap);
    if(d1<=0 && d2<=0)return Length(ap);
    const V3 bp=p-b;const double d3=Dot(ab,bp),d4=Dot(ac,bp);
    if(d3>=0 && d4<=d3)return Length(bp);
    const double vc=d1*d4-d3*d2;
    if(vc<=0 && d1>=0 && d3<=0)return Length(ap-ab*(d1/(d1-d3)));
    const V3 cp=p-c;const double d5=Dot(ab,cp),d6=Dot(ac,cp);
    if(d6>=0 && d5<=d6)return Length(cp);
    const double vb=d5*d2-d1*d6;
    if(vb<=0 && d2>=0 && d6<=0)return Length(ap-ac*(d2/(d2-d6)));
    const double va=d3*d6-d5*d4;
    if(va<=0 && d4-d3>=0 && d5-d6>=0)return Length(p-(b+(c-b)*((d4-d3)/((d4-d3)+(d5-d6)))));
    const double s=1/(va+vb+vc);
    return Length(p-(a+ab*(vb*s)+ac*(vc*s)));
}

struct Bins {                       // the triangles by the lines of cells along each axis: a ray looks at those its boxes cover
    std::map<std::array<int,3>,std::vector<const Triangle*>> at;
    explicit Bins(const std::vector<Triangle>& all) {
        for(const Triangle& t:all) {
            int l[3],h[3];
            for(int a=0;a<3;++a) {
                double v[3];for(int i=0;i<3;++i)v[i]=a==0 ? t.p[i].x : a==1 ? t.p[i].y : t.p[i].z;
                l[a]=static_cast<int>(std::floor((std::min)({v[0],v[1],v[2]})/8-1e-6));h[a]=static_cast<int>(std::floor((std::max)({v[0],v[1],v[2]})/8+1e-6));
            }
            for(int x=l[0];x<=h[0];++x)for(int y=l[1];y<=h[1];++y)for(int z=l[2];z<=h[2];++z)at[{x,y,z}].push_back(&t);
        }
    }
};
struct Sight { bool hit=false,front=false;double at=1e9; };
inline Sight First(const Bins& bins,V3 from,V3 way,double reach) {
    Sight s;
    std::set<std::array<int,3>> boxes;
    int was[6]{};
    for(double d=0;d<=reach;d+=1.0) {           // each box within 1 of the line, looked for once
        const V3 p=from+way*d;
        int box[6];
        for(int a=0;a<3;++a){const double v=a==0 ? p.x : a==1 ? p.y : p.z;box[a]=static_cast<int>(std::floor((v-1)/8));box[3+a]=static_cast<int>(std::floor((v+1)/8));}
        if(d>0 && std::equal(box,box+6,was))continue;
        std::copy(box,box+6,was);
        for(int x=box[0];x<=box[3];++x)for(int y=box[1];y<=box[4];++y)for(int z=box[2];z<=box[5];++z)boxes.insert({x,y,z});
    }
    for(const auto& b:boxes) {
        const auto found=bins.at.find(b);
        if(found==bins.at.end())continue;
        for(const Triangle* t:found->second) {
            const V3 e1=t->p[1]-t->p[0],e2=t->p[2]-t->p[0],h=Cross(way,e2);
            const double det=Dot(e1,h);
            if(std::fabs(det)<1e-14)continue;
            const V3 o=from-t->p[0],q=Cross(o,e1);
            const double u=Dot(o,h)/det,v=Dot(way,q)/det,d=Dot(e2,q)/det;
            if(u<0 || v<0 || u+v>1 || d<0 || d>=s.at)continue;
            s.hit=true;s.at=d;s.front=det>0;
        }
    }
    return s;
}
}  // namespace drawn
