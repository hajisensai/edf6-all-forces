// Pump-action shotgun single-shell reload runtime (pump_reload.cpp; pure logic in pump_reload_logic.h).
#pragma once
#include <cstddef>

namespace crew {
bool InstallPumpReload() noexcept;
void ResetPumpReload() noexcept;
// Used by src/pvp_controlled_npc.cpp TypeReady() to allow our Weapon_BasicShoot vtable hooks.
bool PumpReloadOwnsVtableSlot(const void* nativeTable,std::size_t slot,const void* fn) noexcept;
}  // namespace crew
