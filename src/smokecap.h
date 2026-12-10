// Development probe (SmokeProbe=1 with SmokeProbeCapture=1, src/smokecap.cpp): pictures around a RocketBullet01's
// death, to measure on them how its flame and smoke strips go out.
// For each step of (SmokeProbeHide, TrailShrinkScale) -- (0,1) (0,4) (4,1) (4,4), switched by the probe itself in that
// order -- the probe makes the stock DemoIndirectFireE50, RM034A's artillery (barrage.cpp ProbeAuto, jet_bay.cpp
// StockStrike), and takes the first of its rounds that dies with its
// smoke strip on the screen: the 5 Presents before its first dead frame and 120 from
// it (the first 30 each, then every third), cropped to the strip's box at
// its death, as PNGs in the game's Captures\smokeprobe_<date>_<time>\step<S>_hide<H>_scale<T>_<rel>.png, and meta.txt
// with each picture's Present, game frame, crop offset and the smoke strip's points on the screen
// (tests/autopilot/smokecap_analyze.py reads them). Once every step is done and the writer has written them all it logs
// "SMOKECAP all pictures written" (tests/autopilot/smokecap_run.py quits the game on it).
#pragma once

namespace crew::smokecap {
// At load (SmokeProbeCapture set): the Present's probe callback. False (logged): no pictures.
bool Install() noexcept;
// From the strip submit (barrage.cpp ProbeSubmit, under its __try): RocketBullet01 `rocket`'s strip (0 smoke, 1 flame)
// handing `n` 0x30-byte vertices; `dead` its death bit.
void Strip(const unsigned char* rocket,int strip,const void* verts,unsigned long long n,bool dead) noexcept;
// From the game thread once a frame (barrage.cpp ProbeAuto): whether the probe's next round is to be fired now (its
// hide step settled, no shot of it in flight, the earlier shots' rounds gone); a step whose kMaxShots shots all missed is
// given up here (logged FAILED) for the next one.
bool ShotDue() noexcept;
// The shot ShotDue asked for: `fired` whether the round was made, leaving from `from`. Only the round whose first smoke
// strip starts there is taken for the pictures, no other round on the field. `from` null: a round whose start is its
// own (the stock DemoIndirectFireE50's sky point, after its wait): the first round whose smoke starts within
// kClaimAnywhere game frames of the shot is taken, wherever it is; `aim` (may be null) the point it was made on, its
// start less that kept for SkyOffset.
void Fired(bool fired,const float* from,const float* aim) noexcept;
// The stock round's sky start less the point it was made on, learnt from the first shot claimed; false: none yet.
bool SkyOffset(float* out) noexcept;
// Whether a round made at `aim` and starting at aim + `offset` (null: `aim` alone) flies inside the last view's screen,
// a margin clear around it (the straight line between its ends sampled); false with no view or screen size yet.
bool ShotFits(const float* aim,const float* offset) noexcept;
// The SmokeProbeHide bits in force: the probe's own step while it captures, else `configured`.
int Hide(int configured) noexcept;
// The TrailShrinkScale in force (trail_shrink.cpp): the probe's own step while it captures, else `configured`.
int ShrinkScale(int configured) noexcept;
}  // namespace crew::smokecap
