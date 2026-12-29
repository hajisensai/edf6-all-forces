#pragma once
// The Rune Blade's R4 Ether Barrage Beacon (ZW_EtherBeacon01, tools/zw_weapons.py; docs/re/airstrike-re.md 「以太炮击信标」):
// the signal gun's beacon (SmokeCandleBullet01, mark runeblade::Mark::beacon) lands, a rune circle opens there and a row of
// light pillars falls from the sky along the way it flew: the barrage kind ether (barrage_plan.h), started through
// BarrageStart on the caller's machine and told to the peers over BRGS as every barrage is; the stock barrage the
// beacon would call is put out on every machine. The pillars' light is this file's (gpufx shapes), on every machine
// from the barrage it plays (barrage.cpp Start).
#include "barrage_plan.h"

namespace crew {
// Hooks the beacon's landing (SmokeCandleBullet01's IFC_Start call 0x2A9B62). False: unexpected EDF.dll code, logged
// once (the version check refuses such an EDF.dll first).
bool InstallRuneBeacon() noexcept;
// An ether barrage played here (barrage.cpp Start, every machine): its rune circle at `at`, its pillars' light from its
// rounds (in launch order) as they fall, from this game frame on.
void RuneBeaconShow(const float* at,const barrage::Round* rounds,int n) noexcept;
void RuneBeaconTick() noexcept;    // barrage.cpp BarrageTick
void ResetRuneBeacon() noexcept;   // barrage.cpp ResetBarrages
}  // namespace crew
