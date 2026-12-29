// The X-Morph APC's troops (docs/plans/feature-apc-troops.md): once a container has made an APC (airdrop.cpp VehicleStep: the
// stock call's and the plugin's airdrops alike), the room's authority (offline: this machine; online: the host) lets a
// support squad of four X-Morph soldiers off at its rear door. They are an ordinary support squad (the infantry catalog's
// plan, support_dispatch.cpp), so they walk out, hold, and are in the map's squad list (npcai.cpp SquadCommandUnits) for
// the M map's orders on every machine; online every peer validates and spawns the same plan (support_protocol.cpp
// PreparedKind::troops).
// Game thread only.
#pragma once
#include "support_net.h"
#include "objref.h"

namespace crew {
// A container's vehicle just made (`vehicle` null when CreateObject failed) from SGO `sgo`, by a container configured with
// `requester` (its weak reference as the container holds it, +0xB70: the player whose request it brings; empty for none).
// In a session the squad is that player's (support_net::Plan requester: PvpRefreshSupportOwner gives it their team).
void ApcTroopsVehicleMade(const unsigned char* vehicle,const wchar_t* sgo,const ObjRef& requester) noexcept;
void ApcTroopsTick() noexcept;      // the frame (AirdropTick)
void ResetApcTroops() noexcept;     // mission start (ResetAirdrops)
// support_dispatch.cpp: a host-built foot squad (independent support soldiers at their spots, its catalog and target set)
// owned (PvpRefreshSupportOwner), validated and made: offline at once, online through the room's transaction. False when
// refused; it says why in the log.
bool DeployPreparedSquad(SupportPlan& plan) noexcept;
}  // namespace crew
