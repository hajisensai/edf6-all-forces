// Vehicle shields (vehicle_shield.cpp; the rules src/vehicle_shield_logic.h; the table pylib/vehicle_shields.py;
// docs/plans/feature-vehicle-shield.md): a shielded vehicle's hits spend its shield before its hull, inside the stock damage sum.
#pragma once

namespace crew {
bool InstallVehicleShield() noexcept;                  // at load: the damage sum patched (off when its bytes are not stock)
void VehicleShieldFrame(unsigned char* vehicle) noexcept;   // each vehicle's frame: seen, its shield regenerated, sent
void ResetVehicleShield() noexcept;                    // a new mission
// The shield of `vehicle` now (game thread; the HUD's readout): false for a vehicle without one.
bool VehicleShieldOf(const void* vehicle,float* now,float* full) noexcept;
}  // namespace crew
