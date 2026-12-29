// airdrop.cpp: a support vehicle delivered by the plugin's transport helicopter in the game's own container (the stock Air
// Raider request's: docs/re/airdrop-vehicle-re.md). The user, 2026-10-09: "运输机还要能空投载具". One helicopter, one
// container, one vehicle: it flies to the point and hovers over it (heli.cpp HeliFerry), lets the container go and
// leaves; the container falls, settles and makes the vehicle, empty (team 5: anyone may board it), with its own mission
// setup applied.
// Online as the stock chain is (airdrop_protocol.h, docs/re/airdrop-vehicle-re.md section 2.4): every machine makes the
// container under its copy of the registered helicopter and registers it by the identity derived from the helicopter's;
// the container then makes and registers the vehicle alike on every machine. The host flies the helicopter and tells the
// guests where it lets go (channel AFAD).
#pragma once
#include "support_spawn.h"
#include "plugin_net_logic.h"

namespace crew {
// mission.cpp: the container's SGO preloaded with the mission's own resources (the vehicles': PreloadSupportVehicles).
void PreloadAirdrop() noexcept;
// Whether a container drop of `kind` can be made now (the profile, the container and the vehicle preloaded).
bool AirdropReady(SupportVehicleKind kind) noexcept;
// support_dispatch.cpp, on every machine that made the helicopter (its transaction's Assign): a container for `kind` made
// under `carrier` at once (in a session registered by the identity derived from the helicopter's). `flown` (offline, the
// host): the helicopter flies to hover over `target` and this machine lets the container go; else (a guest) it is let go
// where the host says (or where this machine sees it if the host's word never comes: its helicopter lost, kCarryMs).
// False: nothing made, the helicopter's ferry let go (the caller rolls the transaction back).
bool AirdropBegin(const void* carrier,SupportVehicleKind kind,const float* target,bool flown) noexcept;
// support_dispatch.cpp Destroy: a container still carried by `carrier` deleted with it (a rolled back transaction).
void AirdropAbandon(const void* carrier) noexcept;
// support_net.cpp RegisterPluginChannels: the host's releases to its guests (airdrop_protocol.h).
plugin_net::Channel AirdropNetChannel() noexcept;
// Once a frame (map.cpp, with TransportTick): the carried containers held under their carriers, let go over their points.
void AirdropTick() noexcept;
void ResetAirdrops() noexcept;   // mission.cpp: a new mission (the last one's containers went with its objects)
bool InstallAirdrop() noexcept;  // plugin.cpp: the profile checked, the container's vehicle step watched
// The container's vehicle step (0x5E8FDC) watched: player_vehicle.cpp swaps a requested jet's path there.
bool AirdropWatching() noexcept;
}  // namespace crew
