#pragma once
// A vehicle's autocannons as one gun to the ear (docs/plans/feature-wt-sound.md 「机炮」): the barrels that fire together are
// one report, a barrel fired in between shortens the next round's sound to the time there is for it, and a burst that
// stops leaves one echo. Whatever the barrels do, a vehicle's voices and its level stay bounded. Pure: vehsound.cpp
// steps it once a frame, tools/autocannon_render.cpp and tests/autocannon_sound_test.cpp offline.
#include <cmath>

namespace crew::autocannon {
constexpr float kMergeFrames=2.0f;    // a barrel firing this soon after the last report is part of it
constexpr float kHoldFrames=3.0f;     // the burst is over this long past its cadence (vehmix.h kBurstHold's)
constexpr float kTailApart=30.0f;     // frames: an echo no sooner after the last (single shots tapped out)
constexpr float kFullRounds=5.0f;     // an echo is at its full from a burst this long
constexpr float kLongest=30.0f;       // frames: a round's sound is no longer than this, however slow the gun

struct Burst {
    float since=1e9f;       // frames since the last report
    float cadence=0.0f;     // frames between the reports
    float sinceTail=1e9f;   // ...since the last echo
    int rounds=0;           // reports in this burst, 0: silent
};
struct Step {
    bool round=false,tail=false;
    float frames=0.0f;      // the time the round has: to the next one
    float db=0.0f;          // the round's level for its barrels / the echo's for its burst
};
// `dt` frames on, `barrels` of the vehicle's fired in this one, each every `interval` frames.
inline Step Next(Burst& b,float dt,int barrels,float interval) noexcept {
    Step s{};
    b.since+=dt;b.sinceTail+=dt;
    const float own=interval>1.0f ? (interval<kLongest ? interval : kLongest) : 1.0f;
    if(barrels>0) {
        if(b.rounds && b.since<=kMergeFrames)return s;
        b.cadence=b.rounds && b.since<own ? b.since : own;
        ++b.rounds;b.since=0.0f;
        s.round=true;s.frames=b.cadence;
        s.db=10.0f*std::log10(static_cast<float>(barrels));   // together, not one on another: their powers add
    } else if(b.rounds && b.since>b.cadence+kHoldFrames) {
        const float n=static_cast<float>(b.rounds)<kFullRounds ? static_cast<float>(b.rounds) : kFullRounds;
        b.rounds=0;
        if(b.sinceTail<kTailApart)return s;   // the last echo still rings
        b.sinceTail=0.0f;
        s.tail=true;s.db=10.0f*std::log10(n/kFullRounds);
    }
    return s;
}
}  // namespace crew::autocannon
