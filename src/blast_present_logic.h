// What the explosion model shows and lets hear of a burst's travel (docs/plans/plan-2026-12-16-explosion-model.md §8), the
// pure half (no game, no Windows; tests/blast_present_logic_test.cpp):
//   - the front's radius at a time since the burst (the free-field arrival table inverted), for the picture's ring;
//   - the ring's steps: which radii get a ring of puffs between two frames, and each ring's puff scale and count;
//   - the camera shake's strength from the wave at the player (peak overpressure and positive impulse);
//   - how a wave that came round cover (a PropagationSample's pressure scale under 1) sounds: quieter and duller;
//   - the stock shake's strength read back as a charge size (the shake call sites do not hand over the radius).
#pragma once
#include "blast_physics_logic.h"
#include <algorithm>
#include <cmath>

namespace crew::blast::present {

// ---- the front ----
// The farthest range a front is followed to (m): past it a charge's wave is too weak to see.
constexpr double kMostRange=3000.0;
// The range (m) at which the free-field wave of a charge of stock radius `stockRadius` reaches t seconds after the
// burst: the arrival table's inverse (bisected: ta rises with range). 0 before the burst, kMostRange past the table.
inline double FrontRadius(double t,double stockRadius) noexcept {
    if(!(t>0.0) || !(stockRadius>0.0))return 0.0;
    if(FreeField(kMostRange,stockRadius).ta<=t)return kMostRange;
    double lo=0.0,hi=kMostRange;
    for(int i=0;i<48;++i) {
        const double mid=0.5*(lo+hi);
        if(FreeField(mid,stockRadius).ta<t)lo=mid; else hi=mid;
    }
    return 0.5*(lo+hi);
}
// How fast the front goes there (m/s): the shock speed of the overpressure at that range.
inline double FrontSpeed(double range,double stockRadius) noexcept {
    return ShockSpeed(FreeField(range,stockRadius).ps);
}

// ---- the ring ----
// A ring is drawn for a charge of at least this stock radius (m: about 5 kg of TNT; a grenade's is not a picture).
constexpr double kRingLeastRadius=8.0;
// ...followed out to this many stock radii (and at most kRingMostRange m): Z 21.6, a few kPa, past it nothing to see.
constexpr double kRingReachRadii=6.0,kRingMostRange=600.0;
inline bool RingWanted(double stockRadius) noexcept { return stockRadius>=kRingLeastRadius && std::isfinite(stockRadius); }
inline double RingReach(double stockRadius) noexcept { return (std::min)(kRingMostRange,kRingReachRadii*stockRadius); }
// A puff's scale at the ring radius r (the layer's unit size times it): wider rings are made of bigger puffs.
inline float PuffScale(double r) noexcept { return static_cast<float>(std::clamp(1.0+0.06*r,1.0,14.0)); }
// Puffs round a ring at radius r: about one per two puff-widths of circumference.
inline int PuffCount(double r) noexcept {
    const double n=6.283185307179586*r/(2.0*PuffScale(r));
    return static_cast<int>(std::clamp(n,10.0,64.0));
}
// The gap between one ring's radius and the next's (m).
inline double RingStep(double r) noexcept { return (std::max)(3.0,1.2*PuffScale(r)); }
// The radii that get a ring when the front goes from `from` to `to` (m, `from` being the last ring's), at most `most`
// of them (the rest dropped: a frame that jumps far shows the latest). Returns how many were written to `out`.
inline int RingRadii(double from,double to,double reach,double* out,int most) noexcept {
    int n=0;
    if(!(to>from) || most<=0)return 0;
    double r=from+RingStep(from);
    while(r<=to && r<=reach) {
        if(n==most){for(int i=1;i<most;++i)out[i-1]=out[i];n=most-1;}
        out[n++]=r;
        r+=RingStep(r);
    }
    return n;
}
// Whether the burst is low enough for its ring to be a dust ring too (m above the ground): within the larger of 4 m
// and half the stock radius.
inline bool NearGround(double heightAbove,double stockRadius) noexcept {
    return heightAbove<=(std::max)(4.0,0.5*stockRadius);
}

// ---- the camera shake ----
// The free-field wave at a range, kept falling past the table's last Z (FreeField holds Ps there: right for its damage
// users, who are never that far, wrong for a shake at a kilometre): peak and impulse fall off as 1/Z beyond it.
inline Wave FieldAt(double range,double stockRadius) noexcept {
    Wave w=FreeField(range,stockRadius);
    const double s=CubeRootYield(stockRadius);
    if(!(w) || !(s>0.0))return w;
    const double z=range/s;
    if(z>kMostZ){const double k=kMostZ/z;w.ps*=k;w.impulse*=k;}
    return w;
}
// The strength (the stock call's own unit: its intensity at the camera, 0..~2; 0.3 is a 10 m shell's at the point) the
// wave at the player shakes the camera with: grows with the root of overpressure times impulse (so a bigger charge shakes
// harder than a smaller one's equal peak), none under kShakeLeast.
constexpr double kShakeGain=1.1e-4,kShakeLeast=0.01,kShakeMost=2.0;
inline float ShakeStrength(const Wave& w) noexcept {
    if(!w || !(w.impulse>0.0))return 0.0f;
    const double s=kShakeGain*std::sqrt(w.ps*w.impulse);
    return s<kShakeLeast ? 0.0f : static_cast<float>((std::min)(s,kShakeMost));
}
// The stock shake call's (EffectGenUtil::Explosion 0x2E5ED0: strength = size 0.15 shake; Explosion_Big 0x2E7A30: size
// shake with size = radius / 70; the shake the callers pass being about 1) charge, as a stock radius (m).
inline double StockRadiusOfShake(double strength,bool big) noexcept {
    if(!(strength>0.0) || !std::isfinite(strength))return 0.0;
    return big ? 70.0*strength : 5.0*strength/0.15;
}

// ---- the sound of a wave that came round cover ----
// pressure_scale 1: the open air's sound. Under it the wave lost to the cover (a shadow's 0.3): the gain falls with its
// 0.6 power, the low-pass with its square (24 kHz open; 0.3 -> 2.2 kHz), never under kMuffledLeastHz.
constexpr float kOpenHz=24000.0f,kMuffledLeastHz=400.0f;
struct Muffle { float gain=1.0f,cutoffHz=kOpenHz; };
inline Muffle MuffleOf(float pressureScale) noexcept {
    Muffle m;
    if(!std::isfinite(pressureScale) || pressureScale>=1.0f)return m;
    const float s=(std::max)(pressureScale,0.0f);
    m.gain=std::pow(s,0.6f);
    m.cutoffHz=(std::max)(kMuffledLeastHz,kOpenHz*s*s);
    return m;
}

// ---- the bursts kept (blast_present.cpp's slots) ----
// Bursts of one moment at one place (a salvo, a cluster's bomblets, the stock effect called twice for one blast) are
// kept as one, the stronger: within kMergeMs of each other, their centres within kMergeReachRadii of the larger stock
// radius (at least kMergeLeast m).
constexpr double kMergeMs=100.0,kMergeReachRadii=0.5,kMergeLeast=2.0;
inline bool SameBurst(double apartM,double apartMs,double radiusA,double radiusB) noexcept {
    if(!(apartM>=0.0) || !(apartMs>=0.0))return false;
    return apartMs<=kMergeMs && apartM<=(std::max)(kMergeLeast,kMergeReachRadii*(std::max)(radiusA,radiusB));
}
// What a kept burst is worth to the camera when every slot is taken: one still to shake over one whose shake is done (a
// ring left to draw), then the one felt more (its stock radius over its distance, the scaled distance's inverse: a
// grenade at 10 m over a bomb at 2 km). The least worth is let go; a new burst worth less than every kept one is not kept.
inline double KeepPriority(double stockRadius,double range,bool shaken) noexcept {
    const double felt=(std::max)(0.0,stockRadius)/(std::max)(1.0,range);
    return shaken ? felt*1.0e-6 : felt;
}

}  // namespace crew::blast::present
