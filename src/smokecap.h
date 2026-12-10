// Development probe (SmokeProbe=1 with SmokeProbeCapture=1, src/smokecap.cpp): whole-frame pictures around a
// RocketBullet01's death, to measure on them whether its smoke strip goes out in one frame or ages away.
// For each of SmokeProbeHide 0, 4, 1 (switched by the probe itself, in that order) the first round that dies with its
// smoke strip on the screen: the 5 Presents before its first dead frame and the 30 from it, as PNGs in the game's
// Captures\smokeprobe_<date>_<time>\hide<H>_<rel>.png, and meta.txt with each picture's Present, game frame and the
// smoke strip's points on the screen (tests/autopilot/smokecap_analyze.py reads them).
#pragma once

namespace crew::smokecap {
// At load (SmokeProbeCapture set): the Present's probe callback. False (logged): no pictures.
bool Install() noexcept;
// From the strip submit (barrage.cpp ProbeSubmit, under its __try): RocketBullet01 `rocket`'s strip (0 smoke, 1 flame)
// handing `n` 0x30-byte vertices; `dead` its death bit.
void Strip(const unsigned char* rocket,int strip,const void* verts,unsigned long long n,bool dead) noexcept;
// The SmokeProbeHide bits in force: the probe's own step while it captures, else `configured`.
int Hide(int configured) noexcept;
}  // namespace crew::smokecap
