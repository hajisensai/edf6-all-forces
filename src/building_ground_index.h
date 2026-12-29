#pragma once
#include "terrain_destruct_logic.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

namespace buildingground {
struct Heights {float original,current;};

// Read the same three quantized Havok vertices, on the native quad diagonal.
// Outside the field no height is known. Do not extrapolate edge samples onto an adjoining layer.
template<class Sample>
bool FieldHeights(const terraindig::Grid& g,float x,float z,Sample sample,Heights& out) {
    if(g.nx<2 || g.nz<2 || !(g.sx>0 && g.sz>0))return false;
    const float fx=(x-g.x0)/g.sx,fz=(z-g.z0)/g.sz;
    if(!(fx>=0 && fx<=g.nx-1 && fz>=0 && fz<=g.nz-1))return false;
    const int i=(std::min)(static_cast<int>(fx),g.nx-2),j=(std::min)(static_cast<int>(fz),g.nz-2);
    const float u=fx-i,v=fz-j;
    const auto a=sample(i,j),b=sample(i+1,j+1),c=u>=v ? sample(i+1,j) : sample(i,j+1);
    const float wa=1-(std::max)(u,v),wb=(std::min)(u,v),wc=std::fabs(u-v);
    out={wa*a.original+wb*b.original+wc*c.original,wa*a.current+wb*b.current+wc*c.current};
    return std::isfinite(out.original) && std::isfinite(out.current);
}

// What there is to stand on over a point of a piece whose lowest mesh there is at `mesh`. Its height field lies close under its meshes
// where the ground may be dug, and metres under them where a building may have a cellar (pylib/map_underlay.py CITY_CLEAR: half of
// what lies round a city's building): there the meshes are the ground, till the piece of them is `closed` over a crater. False: the
// field is not this mesh's.
inline bool Standing(float mesh,Heights field,float mismatch,bool closed,Heights& out) {
    const float gap=mesh-field.original;
    if(!(gap>=-mismatch) || !std::isfinite(gap))return false;
    if(gap<=mismatch)out=field;
    else out={mesh,closed && gap<=terraindig::kGapMost ? field.current : mesh};
    return true;
}
// The highest layer whose ground, as the map has it, is within `reach` of a level, and where that ground is now: however
// deep it is dug it is still that layer. A bridge or a storey's floor farther off is another ground.
inline bool Layer(float about,float reach,Heights h,bool any,float& now) {
    if(std::fabs(h.original-about)>reach || (any && h.current<=now))return false;
    now=h.current;
    return true;
}
// The placed ground pieces over a point, anywhere on the map.
class Pieces {
    static constexpr float kBin=64;
    std::map<std::pair<int,int>,std::vector<unsigned>> bins;
    static int Bin(float v) {return static_cast<int>(std::clamp(std::floor(v/kBin),-100000.f,100000.f));}
public:
    explicit Pieces(const terraindig::Destruct& d) {
        for(unsigned i=0;i<d.instances.size();++i) {
            const auto& in=d.instances[i];
            if(!d.pieces[in.piece].field.resX || (in.flags&terraindig::kInstanceTilted) || !(in.whi[0]-in.wlo[0]<1e5f && in.whi[2]-in.wlo[2]<1e5f))continue;
            for(int x=Bin(in.wlo[0]);x<=Bin(in.whi[0]);++x)for(int z=Bin(in.wlo[2]);z<=Bin(in.whi[2]);++z)bins[{x,z}].push_back(i);
        }
    }
    const std::vector<unsigned>* At(float x,float z) const {
        const auto b=bins.find({Bin(x),Bin(z)});
        return b==bins.end() ? nullptr : &b->second;
    }
};
}  // namespace buildingground
