// The Cling controller's ground hits (src/cling_hit.cpp; tests/cling_hit_test.cpp): which Havok hit the controller may
// take as its ground. No game access.
//  - CharacterControl_Cling::Update 0x6DB200 asks the world for the nearest surface around the body (0x11AA560, the
//    world's closest-point query) through its FitTargetCollector (vtable 0x17E74C8, built only at 0x6DB3AA). The
//    collector's add-hit (slot 4, 0x6DBC90) runs the controller's surface filter (ctrl+0xC0, a Function<bool(Body*,
//    const Vector&)>: it only reads the normal) and keeps the nearest hit (0xD93980: point hit+0x00 -> collector+0x30,
//    normal hit+0x10 -> +0x40, fraction hit+0x20 -> +0x10 / +0x50).
//  - Update then copies the kept normal to ctrl+0x50, normalises it only when its squared length is not 0 (0x6DB434:
//    ucomiss / jp lets a NaN through to the divide) and writes the body's place = point + normal * radius
//    (0x6DB51C -> 0x11B1A00). A non-finite normal or point there is a NaN body place: #148 (GiantSpider and GiantAnt on
//    edf41mp02, NANWRITE site 0x6DB51C with ctrl+0x50 NaN).
//  - A hit whose point or normal is not finite says nothing about a surface, so it is not a hit: the collector refuses it
//    the way its own nearest test refuses a NaN fraction, and the next hit of the same query (or none: Update's stock
//    "no ground" branch 0x6DB527) is what the controller gets. A zero normal is finite and keeps the stock handling
//    (no normalise, place = point).
#pragma once
#include <cmath>

namespace crew::clinghit {
constexpr unsigned kCollectorVtable=0x17E74C8;   // FitTargetCollector@CharacterControl_Cling
constexpr unsigned kAddHitSlot=kCollectorVtable+4*8;
constexpr unsigned kAddHit=0x6DBC90;
constexpr unsigned kKeepNearest=0xD93980;
constexpr unsigned kCollectorBuild=0x6DB3AA;     // lea rax, [vtable]: the one place the collector is built
constexpr unsigned kHitPoint=0x00,kHitNormal=0x10,kHitFraction=0x20,kHitBody=0x48;

inline bool Finite3(const float* v) noexcept { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

// `hit`: the hknpCollisionResult the query hands the collector, as floats.
inline bool HitUsable(const float* hit) noexcept {
    return Finite3(hit+kHitPoint/4) && Finite3(hit+kHitNormal/4);
}

constexpr unsigned kMostReports=12;
inline bool TakeReport(unsigned& used) noexcept {
    if(used>=kMostReports)return false;
    ++used;
    return true;
}
}  // namespace crew::clinghit
