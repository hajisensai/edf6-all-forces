#pragma once
// The Rune Blade's R4 Ether Barrage Beacon's pillars, frame by frame (pure: tests/runeblade_beacon_test.cpp). Each pillar is
// one round of the barrage kind ether (barrage_plan.h Plan: straight down kEtherDrop from over its spot, a row along the
// beacon's heading); src/runeblade_beacon.cpp draws what PillarAt says of it on every machine (gpufx shapes), the
// round itself flies and hits as every barrage round does (barrage.cpp).
//  - wait: nothing yet (the beacon's rune circle alone);
//  - aim:  kAimLead frames before it strikes, a thin beam from its spot up into the sky (where it will fall);
//  - fall: the pillar's head comes down with its round (PathAt), the beam from the head up into the sky;
//  - burn: kBurn frames after the strike, the whole pillar from the ground into the sky;
//  - done.
#include "barrage_plan.h"

namespace crew::runeblade::beacon {

enum class Phase : unsigned char { wait, aim, fall, burn, done };

constexpr int kAimLead=90;         // frames: the aim beam before the strike (1.5 s)
constexpr int kBurn=48;            // frames: the pillar standing after its strike (0.8 s)
constexpr float kCircle=30.0f;     // m: the beacon's rune circle (its inner one kInner, counter-turning)
constexpr float kInner=14.0f;
constexpr float kSky=900.0f;       // m over its spot: where every beam's top is (over the round's own drop)
static_assert(kSky>barrage::kEtherDrop,"the beam's top is over where its round leaves");

struct Pillar {
    Phase phase=Phase::wait;
    float head[3]{};               // the beam's lower end (aim, burn: the spot; fall: the round)
    float top[3]{};                // its upper end, kSky over the spot
};

constexpr int Impact(const barrage::Round& r) noexcept { return r.launch+r.flight; }

inline Pillar PillarAt(const barrage::Round& r,int frame) noexcept {
    Pillar p;
    p.top[0]=r.to[0];p.top[1]=r.to[1]+kSky;p.top[2]=r.to[2];
    const int hit=Impact(r);
    if(frame<hit-kAimLead)return p;
    if(frame>=hit+kBurn){p.phase=Phase::done;return p;}
    if(frame<r.launch || frame>=hit) {
        p.phase=frame<r.launch ? Phase::aim : Phase::burn;
        for(int i=0;i<3;++i)p.head[i]=r.to[i];
        return p;
    }
    p.phase=Phase::fall;
    barrage::PathAt(r,static_cast<float>(frame-r.launch),p.head);
    return p;
}

// The frame the show is over: its last pillar's burn done.
inline int ShowEnd(const barrage::Round* r,int n) noexcept {
    int end=0;
    for(int i=0;i<n;++i)if(Impact(r[i])+kBurn>end)end=Impact(r[i])+kBurn;
    return end;
}

}  // namespace crew::runeblade::beacon
