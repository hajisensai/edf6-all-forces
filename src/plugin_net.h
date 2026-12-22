// The plugin's online message channels (the registry and its rules: plugin_net_logic.h). Game thread only.
// A feature that shares state between the room's machines:
//  1. picks a magic (and a version): the room protocol (mod_room.h kAllForcesRoomProtocol) is what keeps every other
//     build out of the room, so a wire change takes the next room protocol, never a per-feature bit;
//  2. registers a plugin_net::Channel (support_net.cpp RegisterPluginChannels lists them, in that order of precedence);
//  3. writes its messages with wire.h and sends them with Broadcast / SendHost / Send (every peer of the room reads them);
//     a state only its latest value of matters (a pose, a hold, a keep-alive: each one replaces the last whole) with
//     BroadcastState / SendState under its StateKey (plugin_net_logic.h), and says which kinds come so (takesState). What
//     a later message does not replace whole (a start, an end, a throw, a request) stays reliable;
//  4. in its receive, checks a message that names a player against its sender with SenderIsPlayer (command_identity.h),
//     tells a new run of its sender's by an origin (NewOrigin), and in `joined` sends a newly joined peer its whole state.
// Offline (no session) every call is nothing and every send false.
#pragma once
#include "plugin_net_logic.h"

namespace crew::plugin_net {
bool RegisterChannel(const Channel& channel) noexcept;

// The game's one Stack (plugin_net_logic.h): every call below is its.
// support_net.cpp's: each frame and before each message (the channels' update, the joins).
void Update(const Room& room,std::uint64_t now) noexcept;
// True: a channel's message (delivered or dropped, never the support parser's); false: none of theirs.
// state: an EDF6Coop state message (any of a channel's not in its takesState, and any not a channel's, is dropped: true).
bool Receive(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t now,bool state=false) noexcept;
// Every channel's reset (the room gone, a new mission's transport).
void Reset() noexcept;
// The room's origin (plugin_net_logic.h OriginTag): this machine's now; a message framed for the transport; what was dropped.
void SetOrigin(const OriginTag& origin) noexcept;
const OriginTag& CurrentOrigin() noexcept;
std::size_t Frame(const void* bytes,std::size_t size,unsigned char (&out)[kMaxPayload],bool* fits) noexcept;
std::uint64_t StaleOrigin() noexcept;

// For the channels.
bool Ready() noexcept;                    // the room is up and its peers' indexes are the current ones
bool Host() noexcept;
std::uint32_t HostPeer() noexcept;        // a guest's host (0: this machine hosts, or offline)
std::uint32_t PeerCount() noexcept;
// The EDF6Coop lane a message goes on: its channel's (Channel::lane), the support protocol's (laneSupport) for none.
std::uint8_t LaneOf(const void* bytes,std::size_t size) noexcept;
bool Send(std::uint32_t peer,const void* bytes,std::size_t size) noexcept;
// To every peer; the number sent.
std::uint32_t Broadcast(const void* bytes,std::size_t size) noexcept;
// A guest to its host (false on the host itself).
bool SendHost(const void* bytes,std::size_t size) noexcept;
// A state message under `key` (StateKey; 0 is refused): unreliable, the receiver keeps only the newest of this machine's
// key and drops an older one (coop_extension_api.h sendState). True: taken by the transport.
bool SendState(std::uint32_t peer,std::uint32_t key,const void* bytes,std::size_t size) noexcept;
// To every peer; the number taken.
std::uint32_t BroadcastState(std::uint32_t key,const void* bytes,std::size_t size) noexcept;
// The room's changes so far (RoomWatch: another epoch, roster, host, local PUID; and the whole Reset): state keyed by
// the room's members outside a channel (payload.cpp's pick gates) is dropped when it moves. Game thread.
std::uint32_t RoomGeneration() noexcept;
// A new run's origin (rand_s; never zero).
std::uint32_t NewOrigin() noexcept;
}  // namespace crew::plugin_net
