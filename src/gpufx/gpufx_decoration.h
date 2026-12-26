// Distance thinning for secondary, purely cosmetic births. Never applied
// to a generic particle queue: descriptors and textures are also shared
// by real projectile trails, warning flashes and ballistic fragments.
#pragma once
#include "gpufx_sim.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace crew::gpufx::decor {

struct Tally { unsigned candidates=0,skipped=0; };
struct Stats { Tally grit{},chips{},spray{},scales{}; };

// The first element survives even at maximum distance. The other
// elements have a fixed priority independent of world origin and frame
// number. More distant views choose nested subsets of the same cloud.
struct Filter {
    unsigned keep=65536;
    Tally* tally=nullptr;
    bool Omit(unsigned index) const noexcept {
        const bool skip=keep<65536 && ((index*0x9E3779B9u)>>16)>=keep;
        if(tally){++tally->candidates;tally->skipped+=skip ? 1u : 0u;}
        return skip;
    }
};

// Stack snapshot for this simulation step. The nearer of each body and
// its real camera protects a remote gunner, cinematic view or split player.
// Absent or malformed view data must not reduce quality.
struct Cameras {
    float eye[4][3]{};
    unsigned count=0;
    void Add(const float* p) noexcept {
        if(!p || count>=4 || !std::isfinite(p[0]+p[1]+p[2]))return;
        for(unsigned i=0;i<3;++i)eye[count][i]=p[i];
        ++count;
    }
};
struct Views {
    // Resolve on the first decorative birth. No rays, locks or scene
    // queries on the common step with nothing eligible.
    mutable Cameras cameras{};
    mutable void (*gather)(Cameras&) noexcept=nullptr;
    Stats* stats=nullptr;
    Filter At(const float* position,float reach,Tally Stats::*layer) const noexcept {
        Filter result{65536,stats ? &(stats->*layer) : nullptr};
        if(gather){gather(cameras);gather=nullptr;}
        if(!cameras.count || !position || !std::isfinite(position[0]+position[1]+position[2]+reach))return result;
        const bool spray=layer==&Stats::spray;
        const float nearRange=(spray ? 72.f : 110.f)+(std::max)(0.f,reach);
        const float farRange=nearRange+(spray ? 100.f : 250.f);
        float best=farRange*farRange;
        for(unsigned i=0;i<cameras.count;++i) {
            const float* eye=cameras.eye[i];
            const float x=eye[0]-position[0],y=eye[1]-position[1],z=eye[2]-position[2];
            best=(std::min)(best,x*x+y*y+z*z);
            if(best<=nearRange*nearRange)return result;
        }
        const float t=std::clamp((std::sqrt(best)-nearRange)/(farRange-nearRange),0.f,1.f);
        const float maxDrop=spray ? .45f : .75f;
        result.keep=static_cast<unsigned>((1.f-maxDrop*t*t*(3.f-2.f*t))*65536.f+.5f);
        return result;
    }
};

// Keep native/test particle interfaces usable even in small fixtures which
// implement only Spawn. The two actual pools preserve both random sequence
// and the serial used for stable fill-budget selection of later particles.
template<class P,class=void> struct HasSkip:std::false_type {};
template<class P> struct HasSkip<P,std::void_t<decltype(std::declval<P&>().SkipDecoration(std::declval<Rng&>()))>>
    :std::true_type {};
template<class P>
inline void Skip(P& pool,Rng& rng) noexcept {
    if constexpr(HasSkip<P>::value)pool.SkipDecoration(rng);
    else rng.SkipBirth();
}
} // namespace crew::gpufx::decor
