// shield.cpp: the vehicles' shields.
#pragma once
#include <Windows.h>
#include <cstddef>
#include <cstdint>

namespace crew {
inline constexpr int kMaxLayerIds=64;   // two layers a shield, shield.cpp kMaxShields
// Unknown layers need a full check for every body.
struct ShieldRules { bool all=true,nativeBarriers=false; int count=0; std::uint32_t ids[kMaxLayerIds]{}; };
void TakeShieldRules(ShieldRules& rules) noexcept;
inline bool MayBeLayer(const ShieldRules& r,std::uint32_t body) noexcept {
    if(r.all)return true;
    for(int k=0;k<r.count;++k)if(r.ids[k]==body)return true;
    return false;
}

void ResetShields() noexcept;     // shield.cpp
bool InstallShields() noexcept;                    // shield.cpp: the Shield Bearer's shield lets slow things through
// True skips a layer in the native collector. EDF4.1 packs never skip it, other packs skip slow rounds.
bool ShieldLetsThrough(void* collector,std::uint32_t body) noexcept;
// shield.cpp: a fast vehicle's velocity (m/s) kept from crossing a hostile shield's face; the speed it lost
float ShieldBlock(const unsigned char* vehicle,float* vel) noexcept;
void ShieldVehicle(unsigned char* vehicle) noexcept;   // shield.cpp: the same for a vehicle with no plugin body
}  // namespace crew
