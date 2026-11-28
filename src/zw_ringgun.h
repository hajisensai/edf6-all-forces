// V9 VZ-9 Avrocar's 360-degree gun ring at run time (the pure part and the ZWRG wire src/zw_ringgun_logic.h;
// docs/newclass-re/vehicler-v4v9-plan.md): on every machine the stock nose pair of a player-driven V9 held; on the
// driver's machine its rounds fired from the rim toward the camera's aim, their damage dealt there and each shot told to
// every peer through plugin_net channel "zw ring gun" (ZWRG), fired there again with damage 0.
// The tick is zw_vehicle_gear.cpp's (every frame, the game thread), reset with it.
#pragma once
#include "plugin_net.h"

namespace crew {
void ZwRingGunTick() noexcept;
void ResetZwRingGun() noexcept;
plugin_net::Channel ZwRingGunNetChannel() noexcept;   // support_net.cpp RegisterPluginChannels
}  // namespace crew
