// The character controller may teleport while its hair/skirt bodies are
// still in the old space. A draw is not a simulation step at high FPS.
#pragma once
#include <cmath>
#include <cstdint>

namespace crew::outfit {
inline bool Jump(const float* was,const float* to) noexcept {
    if(!was || !to)return false;
    const float x=to[0]-was[0],y=to[1]-was[1],z=to[2]-was[2];
    return std::isfinite(x+y+z) && x*x+y*y+z*z>36.f;
}
struct Detach {
    const void* owner=nullptr;
    const void* parts=nullptr;
    std::uint64_t at=0,first=0;
};
class Pending {
public:
    // At low frame rates as many as three game steps may precede the
    // first draw. Start the hold on the first real controller callback.
    static constexpr std::uint64_t kExpiry=12;
    void Moved(const void* owner,const void* parts,std::uint64_t now) noexcept {
        if(!owner || !parts || !now)return;
        Detach* oldest=&rows_[0];
        for(auto& d:rows_) {
            if(d.owner==owner) {oldest=&d;break;}
            if(d.at<oldest->at)oldest=&d;
        }
        *oldest={owner,parts,now,0};
    }
    bool Awaiting(const void* owner,const void* parts,std::uint64_t now) const noexcept {
        for(const auto& d:rows_)if(d.owner==owner)
            return d.parts==parts && now>=d.at && now-d.at<=kExpiry && (!d.first || now-d.first<2);
        return false;
    }
    bool Hold(const void* owner,const void* parts,std::uint64_t now) noexcept {
        if(!owner || !parts)return false;
        for(auto& d:rows_)if(d.owner==owner) {
            if(d.parts==parts && now>=d.at && now-d.at<=kExpiry) {
                if(!d.first)d.first=now;
                if(now-d.first<2)return true;
            }
            d={};
        }
        return false;
    }
private:
    Detach rows_[64]{};
};
} // namespace crew::outfit
