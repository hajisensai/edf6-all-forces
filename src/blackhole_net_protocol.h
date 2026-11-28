// The black hole call online (src/blackhole.cpp; every feature online, the user 2026-10-20): pure, no game, no transport
// (tests/blackhole_plan_test.cpp runs it).
// As the ultimate strike's (ultimate_net_protocol.h): the show is a function of its frame, centre and seed
// (blackhole_plan.h), so one message carries those and every machine plays the whole show itself (the core, the disc, the
// circle, the streaks, the sounds, the burst's flash). What moves and hurts is the caller's machine's: its pulls go to the
// peers' copies through gravity::net::Radial (GRVT radial), its crushes and the burst's blast are its own rounds (their
// damage and kills the caller's); a peer draws the burst's explosion for its looks alone.
// The caller's machine sends `start` when the show begins, `keep` every kKeepMs while it plays (a member who joins late or
// lost the start picks the show up there; a newly joined peer is sent one at once) and `end` when it is over or stopped.
// Wire: fixed size, little-endian (wire.h), plugin_net.h channel BHOL, sent to every peer; another version dropped by the
// registry.
//   magic, version, kind (byte 8), origin @12, serial @16, frame @20, seed @24 (two words, low first), damage @32,
//   at[3] @36, caller[32] @48; zero to kWire.
#pragma once
#include "blackhole_plan.h"
#include "wire.h"
#include <cstddef>
#include <cstdint>

namespace crew::blackhole_net {
constexpr std::uint32_t kMagic=0x4C4F4842u;   // "BHOL"
constexpr std::uint32_t kVersion=1;
constexpr std::size_t kWire=96;
constexpr std::uint64_t kKeepMs=1000;
constexpr float kMostDamage=1.0e9f;

enum class Kind : std::uint8_t { start=1, keep=2, end=3 };
struct Msg {
    Kind kind=Kind::start;
    std::uint32_t origin=0;          // the caller's machine's run (plugin_net::NewOrigin)
    std::uint32_t serial=0;          // the show's in that run (never 0)
    std::int32_t frame=0;            // the frame the caller had played when it sent this
    std::uint64_t seed=0;
    float damage=0.0f;               // the call's (dealt on the caller's machine only)
    float at[3]{};                   // the target on the ground (the core hovers blackhole::kHover over it)
    unsigned char caller[32]{};      // the calling player's reference (net_object_ref.h), taken when its show started
};

namespace detail {
constexpr std::size_t kKindAt=8,kOrigin=12,kSerial=16,kFrame=20,kSeed=24,kDamage=32,kAt=36,kCaller=48,kUsed=80;
static_assert(kSerial==kOrigin+4 && kFrame==kSerial+4 && kSeed==kFrame+4 && kDamage==kSeed+8 && kAt==kDamage+4 &&
              kCaller==kAt+12 && kUsed==kCaller+32 && kUsed<=kWire,"the layout");
inline bool KindOk(Kind k) noexcept { return k==Kind::start || k==Kind::keep || k==Kind::end; }
constexpr float kMostCoord=1.0e6f;
inline bool Valid(const Msg& m) noexcept {
    if(!KindOk(m.kind) || !m.origin || !m.serial || m.frame<0 || m.frame>blackhole::kAfterEnd)return false;
    if(!(m.damage>=0.0f) || m.damage>kMostDamage || !netref::IsPlayer(m.caller))return false;
    for(float c:m.at)if(!(c>=-kMostCoord) || !(c<=kMostCoord))return false;
    return true;
}
}  // namespace detail

inline bool Owned(const void* bytes,std::size_t size) noexcept { return wire::HeadWord(bytes,size,0)==kMagic; }
// A keep goes as an EDF6Coop state message (plugin_net.h SendState: unreliable, the newest of the show's slot kept); a
// start and an end reliable. A keep may overtake its start (it begins the show: blackhole::Table) or come after its end
// (ended: nothing).
inline bool KeepState(const void* bytes,std::size_t size) noexcept {
    return Owned(bytes,size) && size==kWire && static_cast<const unsigned char*>(bytes)[detail::kKindAt]==static_cast<unsigned char>(Kind::keep);
}

inline bool Encode(const Msg& m,void* bytes,std::size_t size) noexcept {
    if(!bytes || size!=kWire || !detail::Valid(m))return false;
    wire::Writer w(bytes,size);
    w.U32(kMagic).U32(kVersion).U8(static_cast<std::uint8_t>(m.kind)).Seek(detail::kOrigin).U32(m.origin).U32(m.serial)
     .U32(static_cast<std::uint32_t>(m.frame)).U32(static_cast<std::uint32_t>(m.seed)).U32(static_cast<std::uint32_t>(m.seed>>32))
     .F(m.damage).V3(m.at);
    w.Ref(m.caller,false,true);
    return w.Ok() && w.Used()==detail::kUsed;
}

// False: not BHOL, the wrong size, another version, an unknown kind, a number not finite or out of its bounds, a frame
// outside the show, a caller that is no player's reference, no origin or serial.
inline bool Decode(const void* bytes,std::size_t size,Msg& out) noexcept {
    if(!Owned(bytes,size) || size!=kWire)return false;
    wire::Reader r(bytes,size);
    Msg m{};
    r.Skip(4);
    if(r.U32()!=kVersion)return false;
    m.kind=static_cast<Kind>(r.U8());
    r.Seek(detail::kOrigin);
    m.origin=r.U32();m.serial=r.U32();
    m.frame=static_cast<std::int32_t>(r.U32());
    const std::uint64_t lo=r.U32(),hi=r.U32();
    m.seed=lo|(hi<<32);
    m.damage=r.F(kMostDamage);
    r.V3(m.at);
    r.Ref(m.caller,false,true);
    if(!r.Ok() || !detail::Valid(m))return false;
    out=m;
    return true;
}
}  // namespace crew::blackhole_net
