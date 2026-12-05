#pragma once
#include <algorithm>
#include <cmath>

namespace crew::wequip {
struct DropBand { float low, high, starBonus; };

// 0xD7C40 interpolates the current mode's [first, last, width] at the mission
// index. 0xD95C0 passes the bonus for starred weapon rows separately to 0xD81E0.
inline bool PreviousDropBand(int row,int count,const float (&curve)[3],DropBand& out) noexcept {
    if(row<0 || row>=count || !std::isfinite(curve[0]) || !std::isfinite(curve[1]) ||
       !std::isfinite(curve[2]) || curve[2]<0.0f)return false;
    const float progress=row>0 ? static_cast<float>(row-1)/static_cast<float>(count-1) : 0.0f;
    const float span=curve[1]-curve[0];
    out.high=span*progress+curve[0];
    out.low=(std::max)(0.0f,out.high-curve[2]);
    out.starBonus=(std::max)(0.05f,span*0.05f);
    return std::isfinite(out.high) && out.high>=out.low && std::isfinite(out.starBonus);
}
}  // namespace crew::wequip
