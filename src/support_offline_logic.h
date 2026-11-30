// An offline support request's deadline (support_dispatch.cpp SupportDispatchTick): pure, no game (tests/support_offline_test.cpp).
// Offline a request waits in this machine's own pending plan (offlinePending) while its plan comes (the play area measured,
// an entry found) and its soldiers' player weapons load (npc_arms.h NpcArmsLoaded: each file asked for, read from the
// resource manager; a load that never completes, a file the game failed to load, keeps it pending). Online the host's transaction gives planning 120 s and then fails it
// (support_protocol.cpp Session::Tick); offline nothing did, so a wait that never ended held the support bar for the rest
// of the mission (every later call: 「上一项支援仍在核实入场路线」). The same 120 s here: then it is called off, its pt back.
#pragma once
#include <cstdint>

namespace support_offline {
constexpr std::uint64_t kPlanLimitMs=120000;   // support_protocol.cpp: a transaction's planning phase
// A request accepted at `since` (game ms; 0: none) has run out at `now`.
constexpr bool Expired(std::uint64_t since,std::uint64_t now) noexcept {
    return since!=0 && now>=since && now-since>=kPlanLimitMs;
}
}  // namespace support_offline
