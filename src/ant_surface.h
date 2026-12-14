#pragma once
#include "ant_burrow_logic.h"
#include "terrain_scars.h"
#include <array>

namespace crew::burrow {
// Shards use the terrain pass with scene-depth occlusion. Angular speed,
// slab thickness and rebound depend on the exposed material.
struct Fragment {
    Point p{},velocity{};
    float ground=0,yaw=0,spin=0,angle=0,extent=0,age=0;
    bool slab=false;
    unsigned bounces=0;
};
struct Debris {
    std::array<Fragment,768> pool{};
    unsigned next=0,live=0;
    void Spray(Point at,float radius,bool slab,unsigned seed,bool breach) noexcept {
        auto random=[&]() {
            seed=seed*1664525u+1013904223u;
            return static_cast<float>(seed>>8)*(1.f/16777216.f);
        };
        const unsigned n=breach ? (slab ? 26 : 38) : 6;
        for(unsigned i=0;i<n;++i) {
            auto& f=pool[next++%pool.size()];
            if(!f.extent)++live;
            const float yaw=(i+random())*6.2831853f/n;
            const float x=std::cos(yaw),z=std::sin(yaw);
            const float d=radius*(.28f+.55f*random()),speed=1.2f+random()*3.8f;
            const float size=(slab ? .19f+.37f*random() : .055f+.17f*random())*(breach ? 1.f : .56f);
            const float rise=(breach ? 4.5f : 1.9f)+(breach ? 5.5f : 1.2f)*random();
            f={{at.x+x*d,at.y+.15f,at.z+z*d},{x*speed,rise,z*speed},at.y,yaw,4.f+random()*9.f,
               random(),size,0,slab,0};
        }
    }
    void Step(scars::Patch& batch) {
        constexpr float dt=1.f/60.f;
        if(!live)return;
        for(auto& f:pool) {
            if(!f.extent)continue;
            f.age+=dt;
            f.velocity.y-=9.81f*dt;
            f.p.x+=dt*f.velocity.x;f.p.z+=dt*f.velocity.z;f.p.y+=dt*f.velocity.y;
            f.angle+=dt*f.spin;
            if(f.p.y<=f.ground && f.velocity.y<0.f) {
                f.p.y=f.ground;
                f.velocity.y*=-.24f;f.velocity.x*=.46f;f.velocity.z*=.46f;f.spin*=.45f;
                ++f.bounces;
            }
            if(f.bounces>2 || f.age>3.f){f.extent=0;--live;continue;}
            const float size=f.extent,thickness=f.slab ? .15f : .68f;
            const float ca=std::cos(f.angle),sa=std::sin(f.angle),cy=std::cos(f.yaw),sy=std::sin(f.yaw);
            Point corners[8]{};
            for(unsigned i=0;i<8;++i) {
                // Independent corner radii give the soil an uneven broken
                // silhouette. Paired corners keep concrete in flat sheets.
                const unsigned corner=f.slab ? i&5u : i;
                const float chip=.5f+.5f*std::sin(f.yaw*(3.f+corner)+corner*4.17f);
                const float taper=f.slab ? .7f+.5f*chip : .36f+.9f*chip;
                const float u=(i&1 ? .84f : -1.f)*size*taper;
                const float v=(i&2 ? 1.f : -1.f)*size*thickness*(f.slab ? 1.f : 1.4f-chip);
                const float w=(i&4 ? .77f : -.65f)*size*(i&1 ? .65f : 1.f)*(.5f+chip);
                const float x=u*ca-v*sa;
                corners[i]={f.p.x+cy*x-sy*w,f.p.y+u*sa+v*ca,f.p.z+sy*x+cy*w};
            }
            constexpr unsigned faces[][4]={{0,1,5,4},{2,6,7,3},{0,4,6,2},{1,3,7,5},{0,2,3,1},{4,5,7,6}};
            const float ny[]={-ca,ca,-sa,sa,0,0};
            for(unsigned k=0;k<6;++k) {
                const float light=(f.slab ? scars::kSlab : scars::kEarth)+.55f+.4f*ny[k];
                constexpr unsigned tris[]={0,1,2,0,2,3};
                for(unsigned j:tris) {
                    const auto& p=corners[faces[k][j]];
                    batch.Add({{p.x,p.y,p.z},light});
                }
            }
        }
    }
};
static_assert(768*36<=scars::kMovingVertices,"single soil stream");
} // namespace crew::burrow
