#pragma once
#include "coop_extension_api.h"
#include <cstdint>
namespace crew {
// What enemy control's paced reliable actions and pose states need of EDF6Coop: a reliable inbox and per-peer backlog
// this large (enemy_control_net.cpp paces its actions under kEnemyControlPendingBytes with send's own limits).
constexpr unsigned kEnemyControlInboxMessages=4096,kEnemyControlPendingBytes=1024*1024;
// Extension ABI 3 (EDF6Coop 2.11.0) fixes both in its header: the version is the proof. Until 2026-12-15 a separate
// capacity export (ABI 2's EDF6CoopGetExtensionCapacity) was read and an older, smaller one refused; ABI 3 has no
// smaller variant, and a member without ABI 3 is refused by the room itself (mod_room.cpp CoopDependencyProblem).
static_assert(EDF6COOP_EXTENSION_INBOX_MESSAGES>=kEnemyControlInboxMessages &&
              EDF6COOP_EXTENSION_MAX_PENDING_BYTES>=kEnemyControlPendingBytes && EDF6COOP_EXTENSION_MAX_PEERS>=32,
              "extension ABI 3 carries enemy control's backlog");
inline bool ValidEnemyControlApi(const EDF6CoopExtensionApi& api) noexcept {
    return api.size==sizeof(api) && api.version==EDF6COOP_EXTENSION_VERSION && api.send && api.sendState && api.poll;
}
// Reads the local EDF6Coop's exported ABI, never a player's payload or a guessed DLL version number.
bool EnemyControlLocalCapacityReady() noexcept;
}
