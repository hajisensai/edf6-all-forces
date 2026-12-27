// Extra DXR ground from the actual resident height fields. All offsets
// are local. No pointer to the game or the terrain pool enters a snapshot.
#pragma once
#include "gpufx_world_geometry.h"
#include "../streamworld_logic.h"

namespace crew::gpufx::worldgeo {
inline void GroundPatch(Vec3 eye,Mesh& mesh,const std::uint16_t* samples,
                        float left,float top,float lift) {
    namespace sw=streamworld;
    static_assert(sw::kCell==4 && sw::kCells==256);
    constexpr int stride=8;
    constexpr float span=1024.f;
    // The same snapped centre on either side of a block boundary.
    const float cx=std::floor(eye.x/stride)*stride,cz=std::floor(eye.z/stride)*stride;
    if(!samples || std::abs(cx-left-span*.5f)>span*.5f+416.f ||
       std::abs(cz-top-span*.5f)>span*.5f+416.f)return;
    const auto point=[&](int x,int z) {
        const auto q=samples[(z/4)*sw::kSamples+x/4];
        return Vec3{left+float(x),float(sw::StoredLocal(q))+lift,top+float(z)};
    };
    constexpr Vec3 soil{.23f,.21f,.16f};
    const auto cell=[&](int x,int z,int d) {
        const auto a=point(x,z),b=point(x+d,z),c=point(x,z+d),e=point(x+d,z+d);
        Triangle(mesh,a,c,b,soil);Triangle(mesh,e,b,c,soil);
    };
    const int ox=int(cx-left),oz=int(cz-top);
    const auto fine=[](int x,int z) {return x>=-64 && x<64 && z>=-64 && z<64;};
    for(int z=(std::max)(0,oz-416);z<(std::min)(1024,oz+416);z+=stride)
        for(int x=(std::max)(0,ox-416);x<(std::min)(1024,ox+416);x+=stride) {
            const int a=x-ox,b=z-oz;
            if((a+4)*(a+4)+(b+4)*(b+4)>416*416)continue;
            if(fine(a,b)) {
                for(int j=0;j<8;j+=4)for(int i=0;i<8;i+=4)cell(x+i,z+j,4);
                continue;
            }
            // Split only the transition edge. Its midpoint must have
            // exactly the height of the matching fine vertex.
            if(fine(a-8,b) || fine(a+8,b) || fine(a,b-8) || fine(a,b+8)) {
                const auto m=point(x+4,z+4);
                const auto edge=[&](int x0,int z0,int x1,int z1,bool split) {
                    const auto p=point(x0,z0),q=point(x1,z1);
                    if(!split){Triangle(mesh,m,p,q,soil);return;}
                    const auto h=point((x0+x1)/2,(z0+z1)/2);
                    Triangle(mesh,m,p,h,soil);Triangle(mesh,m,h,q,soil);
                };
                edge(x,z,x,z+8,fine(a-8,b));edge(x,z+8,x+8,z+8,fine(a,b+8));
                edge(x+8,z+8,x+8,z,fine(a+8,b));edge(x+8,z,x,z,fine(a,b-8));
            } else {
                // Merge a row only when *every* underlying 4 m collision
                // sample is exactly the same. No slope threshold, no
                // straightening a crater. Keep all transition edges above.
                const auto q=samples[(z/4)*sw::kSamples+x/4];
                const auto flat=[&](int i) {
                    for(int j=0;j<3;++j) {
                        const auto* p=samples+(z/4+j)*sw::kSamples+i/4;
                        if(p[0]!=q || p[1]!=q || p[2]!=q)return false;
                    }
                    return true;
                };
                int end=x+stride;
                if(flat(x))while(end<(std::min)(1024,ox+416)) {
                    const int next=end-ox;
                    if((next+4)*(next+4)+(b+4)*(b+4)>416*416 || fine(next,b) ||
                       fine(next-8,b) || fine(next+8,b) || fine(next,b-8) || fine(next,b+8) || !flat(end))break;
                    end+=stride;
                }
                const auto p=point(x,z),q1=point(x,z+stride),q2=point(end,z),q3=point(end,z+stride);
                Triangle(mesh,p,q1,q2,soil);Triangle(mesh,q3,q2,q1,soil);
                x=end-stride;
            }
        }
}
} // namespace crew::gpufx::worldgeo
