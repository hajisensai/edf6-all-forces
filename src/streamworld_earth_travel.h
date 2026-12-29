// Crossing between installed geographic surveys. Resource ownership
// changes once the old native bodies, render fences and jobs have gone.
// The projection can revisit a survey one full circumference away.
#pragma once
#include "streamworld_logic.h"
#include <array>

namespace crew::streamworld::site {
constexpr double kEarthPropsReach=4096.;
struct SurveySpot {
    unsigned key=0; // EDWH ordinal + 1; zero denotes no coverage
    double x=0,z=0;
    explicit operator bool() const noexcept {return key!=0;}
    double Distance(double wx,double wz) const noexcept {
        return (std::max)(std::abs(x-wx),std::abs(z-wz));
    }
    bool Same(const SurveySpot& other) const noexcept {
        return key==other.key && (!key || Distance(other.x,other.z)<1.);
    }
};
inline SurveySpot DesiredSurvey(const SurveySpot& old,const SurveySpot& nearest,double x,double z) noexcept {
    if(!old)return nearest;
    const double distance=old.Distance(x,z);
    // Keep the current buildings and their surrounding woods visible.
    // Do not churn two nearby catalogues at a shared boundary.
    if(distance<3072. || nearest.Same(old))return old;
    if(!nearest)return distance<6144. ? old : SurveySpot{};
    return distance<nearest.Distance(x,z)+512. ? old : nearest;
}
struct SurveyBlocks {
    std::array<BlockKey,kFleetPoolSlots> keys{};
    std::size_t count=0;
    void Observe(BlockKey key,bool live) noexcept {
        for(std::size_t i=0;i<count;++i)if(keys[i]==key) {
            if(!live)keys[i]=keys[--count];
            return;
        }
        if(live && count<keys.size())keys[count++]=key;
    }
};
inline bool CanRebind(std::size_t blocks,std::size_t jobs,std::size_t expiring,std::size_t fences) noexcept {
    return !blocks && !jobs && !expiring && !fences;
}
} // namespace crew::streamworld::site
