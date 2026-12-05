#pragma once
#include <cmath>

namespace crew::missionarmor {
// The room cap and the sortie record are pickup counts. The actual HP of one
// count depends on the class (EDF.dll 0xDE250). Search in count space so the
// HP in the existing integer network field rounds to at least the displayed floor.
inline unsigned EffectivePoints(unsigned selected,int cap,float base,float gain) noexcept {
    if(cap<0 || !std::isfinite(base) || !std::isfinite(gain) || gain<=0.0f)return selected;
    const auto maxPoints=static_cast<unsigned>(cap);
    if(selected>=maxPoints)return maxPoints;
    const auto hp=[=](unsigned points){return base+static_cast<float>(points)*gain;};
    const double maximum=hp(maxPoints);
    if(!std::isfinite(maximum))return selected;
    const double floorHP=std::ceil(std::floor(maximum)/5.0);
    if(hp(selected)>=floorHP)return selected;
    unsigned low=selected,high=maxPoints;
    while(low<high) {
        const unsigned mid=low+(high-low)/2;
        if(hp(mid)>=floorHP)high=mid;
        else low=mid+1;
    }
    return low;
}

bool Install() noexcept;
}  // namespace crew::missionarmor
