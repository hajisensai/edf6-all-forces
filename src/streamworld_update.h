// A publication still binds one complete block, with one fresh splat.
// The footprint decides which parts of the existing immutable geometry
// it may reuse. Physics compares the actual height storage independently.
#pragma once
#include "streamworld_logic.h"
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace crew::streamworld::update {
using Leaves=std::uint64_t;
static_assert(kLeaves==64);
constexpr Leaves kAll=~Leaves{};
constexpr Leaves Leaf(int index) noexcept {return Leaves{1}<<index;}

// The derivatives for every vertex read one more sample on all sides.
// Fragments of roads use those vertices and the coastal water mask reads
// the same ground nodes. Both neighbours own a vertex exactly on a seam.
inline Leaves Affected(BlockKey key,const Event& e) noexcept {
    constexpr double span=kLeafCells*kCell;
    const double x0=BlockOriginX(key),z0=BlockOriginZ(key);
    const auto touches=[&](double x,double z,double width) noexcept {
        return e.x+e.radius>=x-kCell && e.x-e.radius<=x+width+kCell &&
               e.z+e.radius>=z-kCell && e.z-e.radius<=z+width+kCell;
    };
    if(!touches(x0,z0,kBlock))return 0;
    Leaves out=0;
    for(int row=0;row<kLeavesPerSide;++row)for(int col=0;col<kLeavesPerSide;++col)
        if(touches(x0+col*span,z0+row*span,span))out|=Leaf(row*kLeavesPerSide+col);
    return out;
}

// Union all edits since the last successful publication. Replacing the
// ledger or assigning a new key forces a full build. A superseded worker
// must never clear an edit waiting on the next publication.
struct Pending {
    Leaves mask=kAll;
    void Add(bool same,Leaves touched) noexcept {mask=same ? mask|touched : kAll;}
    void Published() noexcept {mask=0;}
};
struct Source {
    Leaves mask=kAll;
    std::uint32_t generation=0;
    bool Valid(bool same,std::uint32_t current) const noexcept {return mask==kAll || (same && generation==current);}
};

// Bounds are inclusive. Refresh the cells sharing changed vertices with
// the exact one-sample halo used by terrain_destruct, clamped to storage.
struct Region {
    int x0=kSamples,z0=kSamples,x1=-1,z1=-1;
    bool Any() const noexcept {return x1>=0;}
    unsigned Samples() const noexcept {return Any() ? static_cast<unsigned>((x1-x0+1)*(z1-z0+1)) : 0u;}
    void Write(std::uint16_t* dst,const std::uint16_t* src) const noexcept {
        if(!Any())return;
        if(x0==0 && x1==kCells) {
            const auto at=z0*kSamples;
            std::memcpy(dst+at,src+at,Samples()*sizeof(*src));
            return;
        }
        const auto n=static_cast<std::size_t>(x1-x0+1)*sizeof(*src);
        for(int z=z0;z<=z1;++z) {
            const auto at=z*kSamples+x0;
            std::memcpy(dst+at,src+at,n);
        }
    }
};
inline Region Changed(const std::uint16_t* dst,const std::uint16_t* src,bool same) noexcept {
    if(!same)return {0,0,kCells,kCells};
    Region box;
    for(int z=0;z<kSamples;++z,dst+=kSamples,src+=kSamples) {
        if(std::memcmp(dst,src,kSamples*sizeof(*src))==0)continue;
        int l=0,r=kCells;
        while(l<r && dst[l]==src[l])++l;
        while(l<r && dst[r]==src[r])--r;
        box.x0=(std::min)(box.x0,(std::max)(0,l-1));
        box.x1=(std::max)(box.x1,(std::min)(kCells,r+1));
        box.z0=(std::min)(box.z0,(std::max)(0,z-1));
        box.z1=(std::min)(kCells,z+1);
    }
    return box;
}
}  // namespace crew::streamworld::update
