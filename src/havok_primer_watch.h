#pragma once
#include <cstdint>

// Diagnostic values only. A body address is never kept across steps.
namespace crew::perfprobe {
namespace primerwatch {
constexpr unsigned kBodies=8,kLastStep=1200;
struct Track {
    unsigned owner=0,ids[kBodies]{},age=0,reported=0;
    float mark=0;
    // Always retain initial handoff, both native death-effect stages,
    // airborne descent and settling. Record the first fast translation
    // and rotation even if they occur between those checkpoints.
    bool Observe(float speed2,float angular2,unsigned& events) noexcept {
        const unsigned current=(speed2>80.f*80.f ? 1u : 0u)|(angular2>40.f*40.f ? 2u : 0u);
        events=current&~reported;
        reported|=current;
        if(events)return true;
        switch(age) {
        case 0: case 1: case 6: case 12: case 24: case 30: case 36: case 40:
        case 60: case 90: case 120: case 150: case 180: case 240: case 360:
        case 600: case 900: case kLastStep:
            return true;
        default:return false;
        }
    }
};
} // namespace primerwatch
void FollowPrimerDeath(unsigned owner,float mark,const unsigned (&ids)[primerwatch::kBodies]) noexcept;
} // namespace crew::perfprobe
