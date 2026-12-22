#pragma once
#include "npc_command.h"
#include <cstddef>
#include <cstdint>
namespace crew {
struct ObjRef;
using NpcCommandExecutor=NpcCommandResult(*)(const ObjRef&,const mapcmd::Command&,const ObjRef&,const ObjRef&) noexcept;
void ConfigureNpcCommandNetwork(NpcCommandExecutor executor) noexcept;
constexpr unsigned kCommandNetUnits=16;
enum class CommandNetworkState : std::uint32_t { idle,pending,completed,unavailable,timedOut,interrupted,invalid,rateLimited,stale };
struct CommandNetworkResult {
    std::uint32_t request=0;
    CommandNetworkState state=CommandNetworkState::idle;
    std::uint32_t count=0;
    NpcCommandResult units[kCommandNetUnits]{};
};
// Nonzero means queued, never that the native order executed. Read the correlated
// result below. More than 16 units is rejected, never silently truncated.
// `queued` (Shift): after the points each unit is on its way to, kept by its authority (command protocol v7).
std::uint32_t SubmitMapCommand(const ObjRef& requester,const ObjRef* units,unsigned count,
    const mapcmd::Command& command,const ObjRef& focus,wchar_t* note,std::size_t noteSize,
    const std::uint32_t* formationSlots=nullptr,std::uint32_t formationTotal=0,bool queued=false) noexcept;
bool ReadMapCommandNetworkResult(CommandNetworkResult* out) noexcept;
bool MapCommandNetworkReady() noexcept;
// The Shift queues for the clients' maps (command protocol v7 Kind::ways). Host: the queues of this machine's units now
// (mapcmd.cpp MapCommandQueueTick, once a frame); each one changed is sent, one gone is cleared, a member saying hello
// is sent them all. Client / offline: nothing. Game thread.
// obj/ctrl: the unit's ObjRef; current: the order it carries out now (a point order); at: the n points after it.
struct MapCommandWays { const void* obj; const void* ctrl; mapcmd::Command current; unsigned n; float at[8][3]; };
void SyncMapCommandWays(const MapCommandWays* list,unsigned count) noexcept;
// Client: the order the host's `unit` carries out now (`current`) and the points it keeps after it (at most `most`); 0 none.
unsigned ReadMapCommandWays(const ObjRef& unit,mapcmd::Command* current,float (*at)[3],unsigned most) noexcept;
// The units' own goals for the clients' maps (command protocol v13 Kind::goal; npc_goal_logic.h): host, this machine's
// units' goals now (mapcmd.cpp MapCommandQueueTick), each one changed sent, one gone cleared; client: the host's goal of
// `unit` (false: none). `kind` npcgoal::Kind (1..7), `drives` it drives the unit now (no order of the player's on it).
// `number` its squad's (v14; mapcmd.h CommandUnit::squadNumber), published with or without a goal.
struct MapCommandGoal { const void* obj; const void* ctrl; std::uint8_t kind; bool drives; float at[3]; std::uint32_t number; };
void SyncMapCommandGoals(const MapCommandGoal* list,unsigned count) noexcept;
bool ReadMapCommandGoal(const ObjRef& unit,std::uint8_t* kind,bool* drives,float* at) noexcept;
std::uint32_t ReadMapCommandSquadNumber(const ObjRef& unit) noexcept;   // client: the host's number for the squad `unit` leads (0: none yet)
// The map's pings (F1-F4, command protocol v11 Kind::ping): `requester`'s ping of `kind` at `at` out to the room (false:
// not online, or too soon after the last). The ones heard from the other machines go to map_signal.h as they come in
// (ReceiveCommandNetwork).
bool SendMapPing(const ObjRef& requester,const float* at,unsigned kind) noexcept;

// Single consumer: support_net owns the only extension poll. All callbacks run
// synchronously on the game thread and identity strings come from that poll.
struct CommandNetworkContext {
    bool ready=false,host=false;
    std::uint64_t epoch=0;
    std::uint32_t hostPeer=0,peerCount=0;
    const char* localPuid=nullptr;
    bool (*send)(std::uint32_t,const void*,std::size_t) noexcept=nullptr;
    // A bounded send: EDF6Coop ABI 3 send's own result (EDF6COOP_EXTENSION_SEND_*) under the caller's pending-byte /
    // packet ceilings (support_net.cpp TrySendCommand; enemy control paces on WOULD_BLOCK).
    std::uint32_t (*trySend)(std::uint32_t,const void*,std::size_t,std::uint32_t,std::uint32_t) noexcept=nullptr;
    // The transport alone is up (the support handshake may still be pending): what the Q marks need, peer to peer
    // with no host step (qmark.cpp). `ready` implies it.
    bool linked=false;
    // EDF6Coop sendState (coop_extension_api.h: unreliable, the latest per (sender, key)); key from plugin_net_logic.h
    // StateKey. True: taken by the transport (which may still drop it).
    bool (*sendState)(std::uint32_t peer,std::uint32_t key,const void*,std::size_t) noexcept=nullptr;
};
void UpdateCommandNetwork(const CommandNetworkContext&,std::uint64_t now) noexcept;
bool ReceiveCommandNetwork(std::uint32_t senderPeer,const char* authenticatedPuid,
    const void* data,std::size_t size,std::uint64_t now) noexcept;
void ResetCommandNetwork() noexcept;
} // namespace crew
