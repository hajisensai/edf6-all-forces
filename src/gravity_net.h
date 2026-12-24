// The gravity operations online (gravity_net.cpp; the wire and why in gravity_net_protocol.h): what this machine's player
// holds and throws, every other machine's copy of it held and thrown the same way.
// A carrier (the gravity gun) does its own moves through gravity.h as offline and tells this layer each frame:
//  - Hold every frame it carries `t` to `goal` (moving at `goalVel`): the grab's state goes to every peer (kHoldGapFrames).
//    False: not this machine's to hold (a peer holds it already, or both grabbed it at once and the peer outranks this
//    one: the host's grab over a guest's, else the lower PUID's): the carrier lets go;
//  - Thrown with the velocity Throw gave it, or LetGo: once, the grab ended. A thrown thing with no ID (debris, a
//    container) has its flight's states sent after it (kFlightGapFrames, up to kFlightMostMs or its rest) and every copy is
//    steered onto them;
//  - Radial instead of gravity::Radial: every machine moves its copies the same way.
// A carrier that stops calling Hold without either (put away, the mission over) lets go here after a few frames.
// Each peer's grab is carried on this machine's copy by Frame (gravity::HoldAt), and thrown with the same velocity; its
// damage is dealt on the grabber's machine only (its own Track), never here. Offline every call is the local one alone.
// Every peer of the room is sent them (plugin_net.h). Game thread only.
#pragma once
#include "command_net.h"
#include "plugin_net_logic.h"
#include "gravity.h"
#include <cstdint>

namespace crew::gravity::net {
// `hit` where the grab's ray `a`->`b` met it (its first frame's; kept for the grab's later frames).
bool Hold(const Target& t,const unsigned char* by,const float* hit,const float* a,const float* b,const float* goal,
          const float* goalVel) noexcept;
void Thrown(const Target& t,const unsigned char* by,const float* vel) noexcept;
void LetGo(const Target& t,const unsigned char* by) noexcept;
// gravity::Radial here (tracked for `by`: its damage dealt here) and on every peer's copies (moved, followed by nobody),
// `mask` (gravity_logic.h kRadial*) what it moves on every machine alike.
int Radial(const float* centre,float radius,float speed,const unsigned char* by,float scale=1.0f,
           unsigned char mask=::gravmath::kRadialEnemies) noexcept;
// Whether another machine's player holds `object`, or a throw of theirs with no ID is being steered here (gravity::Holding knows this one's).
bool Held(const void* object) noexcept;
void Frame() noexcept;   // the shared tick, after gravity::Frame: the peers' grabs carried here
void Reset() noexcept;   // a new mission
}  // namespace crew::gravity::net

namespace crew {
// support_net.cpp's transport (CommandContext and its one poll).
void UpdateGravityNetwork(const CommandNetworkContext& context,std::uint64_t now) noexcept;
bool ReceiveGravityNetwork(std::uint32_t peer,const char* authenticatedPuid,const void* bytes,std::size_t size,
                           std::uint64_t now) noexcept;
void ResetGravityNetwork() noexcept;
// Its plugin_net.h channel (support_net.cpp registers it): GRVT.
plugin_net::Channel GravityNetChannel() noexcept;
}  // namespace crew
