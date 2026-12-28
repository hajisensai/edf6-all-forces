// A ray can skip a registered terrain leaf only after proving every
// projected facet is below the ray. Unknown, marginal and cross-tile
// cases keep the stock list. This is not an impact approximation.
#pragma once
#include "streamworld_logic.h"
#include <cmath>

namespace crew::streamworld::dispatch {
inline bool Above(const std::uint16_t* field,float base,const float* start,const float* finish) noexcept {
    if(!field || !start || !finish || !std::isfinite(base))return false;
    int low[2]{},high[2]{};
    for(int dim=0;dim<2;++dim) {
        const float a=start[dim*2],b=finish[dim*2];
        // One complete ring on every side. This also covers a ray
        // lying exactly on a grid edge and the two triangle diagonals.
        if(!(a>=kCell && a<kBlock-kCell && b>=kCell && b<kBlock-kCell))return false;
        low[dim]=static_cast<int>((std::min)(a,b)/kCell)-1;
        high[dim]=static_cast<int>((std::max)(a,b)/kCell)+2;
    }
    if(!std::isfinite(start[1]+finish[1]))return false;
    const double bottom=(std::min)(start[1],finish[1]);
    for(int j=low[1];j<=high[1];++j)
        for(int i=low[0];i<=high[0];++i)
            if(!(bottom>double(base)+Dequantize(field[j*kSamples+i])+1.))return false;
    return true;
}
inline bool Ordered(const std::uint32_t* source,unsigned n,const std::uint32_t* next,unsigned m) noexcept {
    if(!source || !next || !m || m>n)return false;
    unsigned j=0;
    for(unsigned i=0;i<n && j<m;++i)if(source[i]==next[j])++j;
    return j==m;
}
} // namespace crew::streamworld::dispatch
