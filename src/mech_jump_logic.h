// The walking mechs' jump (docs/re/mech-jump-re.md), its pure part: the press's source, the NPC driver's decision to jump
// and the object message that carries a press to the other machines. No game access: mech_jump.cpp applies it,
// tests/mech_jump_test.cpp checks it.
//
// The stock jump (H, docs/re/mech-jump-re.md §1): the Begaruta family (504, Begaruta, 612 Nix, Proteus) has a jump state
// (0x639280) the idle and walk states enter on a rising edge of bit 0 of the body input history (veh+0x153C; bit 1 is
// the last frame's bit 0). The stock fills bit 0 from seat 0's buttons masked with A|B|L3 (0x6472C0, only with a living
// rider in seat 0 and the controller enabled), which collides with the plugin's seat switch (B) and free look (L3), and
// a copy on another machine without a rider never jumps. The plugin takes the press over: the mask is patched out and
// the history's shift (controller slot 1) sets bit 0 from the press this file picks.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "object_net.h"

namespace crew::mech_jump {

// The history word after the stock shift (slot 1: bit 0 moved to bit 1, bit 0 cleared), with this frame's press.
constexpr std::uint32_t WithPress(std::uint32_t history,bool press) noexcept {
    return press ? (history|1u) : (history&~1u);
}

// Who presses for a mech this frame. A local player in seat 0 presses with the configured key / button; on the
// machine that runs it (IsOnlineAuthority) an NPC driver presses by NpcStep; any other copy replays the presses the
// running machine sent (a guest's copy of the host's NPC mech, the host's copy of a guest's mech).
enum class Source : std::uint8_t { none, player, npc, remote };
constexpr Source SourceOf(bool localPlayer,bool npcDriver,bool authority,bool session) noexcept {
    if(localPlayer)return Source::player;
    if(authority)return npcDriver ? Source::npc : Source::none;
    return session ? Source::remote : Source::none;
}
// Whether this machine tells the others about its presses (it is the one pressing for the mech).
constexpr bool Sends(Source s) noexcept { return s==Source::player || s==Source::npc; }

// The stock keyboard combat row (0x7A552) translates action 0x3E to seat bit 0x01
// (0x57340F). Read the routed action, including a wheel pulse. Never OR in a second
// binding: on a different row the same bit can be e.g. the handbrake.
template<class ReadKey>
inline bool PlayerPress(bool pad,int row,std::uint16_t buttons,std::uint16_t padMask,ReadKey readKey) noexcept {
    if(pad)return (buttons&padMask)!=0;
    if(row==2)return (buttons&0x01)!=0;
    return readKey();
}

// A level that only counts its rising edges (a held key jumps once; the stock edge test is the same).
struct Edge {
    bool last=false;
    bool Rise(bool now) noexcept { const bool r=now && !last;last=now;return r; }
};

// --- The NPC driver's jump (the user's board item: 「遇到落差或障碍时跳」)
struct NpcParams {
    float throttle=0.5f;        // the forward stick at least this: it means to go somewhere
    float stallSpeed=1.5f;      // m/s: slower than this while it means to go is held up
    std::uint32_t stallMs=900;  // held up this long: something it walks into (a wall, a car, a ledge too high to step)
    float rise=2.5f;            // m: its next waypoint this much above its feet (a ledge up)...
    float drop=4.0f;            // ...or this much below (a drop it would fall down rather than walk)
    float reach=14.0f;          // ...within this (m, level): close enough that the jump carries it there
    std::uint32_t cooldownMs=2500;   // between two jumps (a jump and its landing take about 2 s, 50 frames + recovery)
};
// What the drive knows this frame.
struct NpcSample {
    float pos[3]{};
    float goal[3]{};      // where the drive is walking it now (a route waypoint, a post)
    bool hasGoal=false;
    float throttle=0;     // the forward stick the drive wrote (seat 0 +0x2C4)
    bool grounded=false;  // veh+0x19A0 >= 10, the stock's own test (0x645895)
    std::uint64_t ms=0;
};
struct NpcState {
    float last[3]{};
    std::uint64_t lastMs=0,stallSince=0,jumpedAt=0;
    bool have=false,jumped=false;
};
enum class Why : std::uint8_t { none, stalled, rise, drop };

inline float Level(const float* a,const float* b) noexcept {
    const float dx=a[0]-b[0],dz=a[2]-b[2];
    return std::sqrt(dx*dx+dz*dz);
}
// One frame of the decision: why it jumps now (none: it does not). A jump restarts the stall clock and the cooldown;
// in the air (not grounded) nothing is decided and the stall clock waits.
inline Why NpcStep(NpcState& s,const NpcSample& in,const NpcParams& p) noexcept {
    for(float v:in.pos)if(!std::isfinite(v)){s=NpcState{};return Why::none;}
    const bool moved=s.have && in.ms>s.lastMs;
    const float speed=moved ? Level(in.pos,s.last)*1000.0f/static_cast<float>(in.ms-s.lastMs) : 0.0f;
    if(!s.have || in.ms>s.lastMs){std::memcpy(s.last,in.pos,sizeof(s.last));s.lastMs=in.ms;s.have=true;}
    const bool going=in.throttle>=p.throttle;
    if(!in.grounded || !going){s.stallSince=0;return Why::none;}
    if(s.jumped && in.ms-s.jumpedAt<p.cooldownMs){s.stallSince=0;return Why::none;}
    Why why=Why::none;
    if(in.hasGoal && std::isfinite(in.goal[0]+in.goal[1]+in.goal[2]) && Level(in.pos,in.goal)<=p.reach) {
        const float dy=in.goal[1]-in.pos[1];
        if(dy>=p.rise)why=Why::rise;
        else if(dy<=-p.drop)why=Why::drop;
    }
    if(why==Why::none && moved) {
        if(speed>=p.stallSpeed)s.stallSince=0;
        else if(!s.stallSince)s.stallSince=in.ms;
        else if(in.ms-s.stallSince>=p.stallMs)why=Why::stalled;
    }
    if(why!=Why::none){s.jumped=true;s.jumpedAt=in.ms;s.stallSince=0;}
    return why;
}

// --- The press on the wire: an object message (object_net.h, tag 15) for the mech it names by its NetworkObject. The
// sender is the machine that presses (Sends); every other copy replays it once. One press, one message (reliable: a
// start, never a state that a later one replaces).
constexpr std::uint32_t kMagic=0x504A434D,kVersion=1;   // "MCJP"
struct Press {
    object_net::Head head{kMagic,kVersion,0,0,-1};
    std::uint32_t reason=0;     // Why (0 for a player's press): the log's
    std::uint32_t reserved=0;   // explicit tail: no uninitialized padding on the wire
};
static_assert(sizeof(Press)==32 && offsetof(Press,reason)==24,"fixed little-endian x64 wire layout");
constexpr bool Valid(const Press& m) noexcept {
    return object_net::HeadValid(m.head,kMagic,kVersion) && m.reason<=static_cast<std::uint32_t>(Why::drop) && !m.reserved;
}
inline bool Decode(const void* bytes,std::size_t size,Press& out) noexcept {
    if(!bytes || size!=sizeof(Press))return false;
    Press m;std::memcpy(&m,bytes,sizeof(m));
    if(!Valid(m))return false;
    out=m;return true;
}
}  // namespace crew::mech_jump
