// A pool body owns a shape tree. Resolve remembers the actual field
// leaf and storage, which need not be the root stored at body+0x78.
// Pure identity check on the current publication. Never modifies Havok.
#pragma once
#include "streamworld_logic.h"

namespace crew::streamworld::islands {
// Cold pool slots are already present in Havok before publication.
// Their flat underground geometry may be offered by a conservative
// broadphase box. Validate the exact parking pose and all samples, keep
// that candidate in the physical query, and never claim its future tile.
inline bool Parked(const float* now,const float* park,double east,double north,
                   const std::uint16_t* field,std::uint16_t flat) noexcept {
    if(!now || !park || !field || !(park[1]<kSpawnRayEnd) || now[1]!=park[1])return false;
    const bool local=now[0]==park[0] && now[2]==park[2];
    const bool moved=double(now[0])+east==park[0] && double(now[2])+north==park[2];
    return (local || moved) && std::all_of(field,field+kSamples*kSamples,[flat](auto q){return q==flat;});
}
enum class Floor {Valid,Generation,Root,Origin,Leaf,Storage,Transform};
template<class Read>
Floor CheckFloor(const unsigned char* body,std::uint32_t id,const unsigned char* root,
                 const unsigned char* leaf,const void* samples,const void* geometryTable,
                 const float* location,const Read& readable) {
    namespace h=terraindig::hk;
    if(!body || !readable(body,h::kBodySize) || !h::SameBody(body,id) || !body[0x88] ||
       !(h::Rd<std::uint32_t>(body,h::kBodyFlags)&1u))return Floor::Generation;
    if(!root || !readable(root,h::kCompoundHead) || h::Rd<const void*>(body,h::kBodyShape)!=root)return Floor::Root;
    for(unsigned i=0;i<3;++i) {
        const double actual=double(h::Rd<float>(body,0x30+4*i))+h::Rd<float>(body,0x40+4*i);
        if(!(std::abs(actual-location[i])<.05))return Floor::Origin;
    }
    if(!leaf || !readable(leaf,0xC0))return Floor::Leaf;
    // FindLeaves excludes disabled and free instances. Its pose is
    // relative to the root, so an origin shift cannot hide a changed
    // instance translation by rounding it at a large world position.
    unsigned found=0;
    bool unchanged=true;
    const h::Pose identity{};
    h::FindLeaves(root,identity,readable,[&](const unsigned char* shape,const h::Pose& local) {
        if(shape!=leaf)return;
        ++found;
        unchanged&=!local.scaled;
        for(unsigned i=0;i<3;++i)unchanged&=std::abs(local.t[i])<.05f;
        for(unsigned i=0;i<12;++i)unchanged&=std::abs(local.r[i]-identity.r[i])<1.e-4f;
    });
    if(found!=1)return Floor::Leaf;
    if(!unchanged)return Floor::Transform;
    const auto* geom=h::Rd<const unsigned char*>(leaf,0x48);
    if(!geom || !samples || !geometryTable || !readable(geom,0x50) ||
       h::Rd<const void*>(geom,0)!=geometryTable || h::Rd<const void*>(geom,0x18)!=samples)return Floor::Storage;
    if(!h::SameBody(body,id,root) || !body[0x88])return Floor::Generation;
    return Floor::Valid;
}
} // namespace crew::streamworld::islands
