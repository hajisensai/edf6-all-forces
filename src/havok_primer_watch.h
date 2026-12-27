#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>

// Diagnostic values only. A body address is never kept across steps.
namespace crew::perfprobe {
namespace primerwatch {
constexpr unsigned kBodies=8,kLastStep=1200;
// 0xEC2B55 leaves the loop before the counter increment on a complete
// sweep. Only an unfinished sweep increments it (0xEC4C4F). Reaching the
// configured limit is distinct from completing on the last allowed pass.
struct Pass {
    unsigned iterations=0,limit=0;
    float fraction=-1.f;
    bool exhausted=false;
};
inline Pass DecodePass(unsigned counter,unsigned limit,float elapsed,float requested) noexcept {
    if(!limit || limit>65535u || counter>limit || !(elapsed>=0.f) || !(requested>0.f) ||
       !std::isfinite(requested) || !std::isfinite(elapsed))return {};
    const bool exhausted=counter==limit;
    if(exhausted!=(elapsed<requested))return {};
    return {exhausted ? counter : counter+1,limit,elapsed/requested,exhausted};
}

// Each slot belongs to one watched primary body. A worker publishes only
// when the loop exhausted its budget. No game pointers cross threads.
struct LimitSlot {
    std::atomic<std::uint64_t> value{0};
    void Set(unsigned id) noexcept {value.store(std::uint64_t{id}<<32,std::memory_order_relaxed);}
    bool Note(unsigned id,const Pass& pass) noexcept {
        auto v=value.load(std::memory_order_relaxed);
        if(!v)return false;
        if(v>>32==id && pass.exhausted) {
            const auto bits=(pass.limit<<16)|static_cast<unsigned>(pass.fraction*65535.f+.5f);
            value.compare_exchange_strong(v,(std::uint64_t{id}<<32)|bits,std::memory_order_relaxed);
            return false;
        }
        return true;
    }
    Pass Take(unsigned id) noexcept {
        const auto v=value.load(std::memory_order_relaxed);
        if(v>>32!=id || !(v&0xFFFFFFFFu))return {};
        Set(id);
        const auto limit=static_cast<unsigned>(v>>16)&0xffffu;
        return {limit,limit,static_cast<float>(v&0xffffu)/65535.f,true};
    }
};
// The local pivot of each V506 child is its origin. The six hinges
// allow rotation but no translation. Measure blades in the hub frame
// and allow the rear wheel to travel along its slanted suspension.
inline float HingeGap(const float* local,float x,float y,float z) noexcept {
    const float dx=local[0]-x,dy=local[1]-y,dz=local[2]-z;
    return std::sqrt(dx*dx+dy*dy+dz*dz);
}
inline float WheelGap(const float* local,float& travel) noexcept {
    const float dx=local[0]+.000543804f,dy=local[1]+1.34695625f,dz=local[2]+7.24678326f;
    travel=dy*.94874078f+dz*.31605533f;
    const float side=dy*.31605533f-dz*.94874078f;
    return std::sqrt(dx*dx+side*side);
}
struct Track {
    unsigned owner=0,ids[kBodies]{},age=0,reported=0,limits=0;
    float mark=0;
    // Always retain initial handoff, both native death-effect stages,
    // airborne descent and settling. Record the first fast translation
    // and rotation even if they occur between those checkpoints.
    bool Observe(float speed2,float angular2,unsigned& events,bool limit=false,bool gap=false) noexcept {
        const unsigned current=(speed2>80.f*80.f ? 1u : 0u)|(angular2>40.f*40.f ? 2u : 0u)|
                               (limit ? 4u : 0u)|(gap ? 8u : 0u);
        limits+=limit ? 1u : 0u;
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
