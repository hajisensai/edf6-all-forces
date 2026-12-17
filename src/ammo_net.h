// Online sync of a vehicle weapon's fuze / ammo mode over object_net (tag 15, room protocol 58): mirrors andryusha_net.h.
// Each machine runs its own copy of the vehicle and weapon; the rider (or authority when unmanned) sends 'AMFZ' on change
// and periodically every kRefreshMs so late joiners and recreated copies converge. Pure: tests/ammo_logic_test.cpp.
#pragma once
#include "ammo_logic.h"
#include "object_net.h"
#include "seat_net.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::ammo_net {
constexpr std::uint32_t kMagic=0x5A464D41u;   // 'AMFZ'
constexpr std::uint32_t kVersion=1;
constexpr unsigned long long kRefreshMs=1000;

struct State {
    object_net::Head head{kMagic,kVersion,0,0,-1};
    std::int32_t holder=-1;
    std::uint8_t fuze=0;      // ammo::Fuze 0..3
    std::uint8_t seat=0;      // seat index 0..kMostSeats-1
    std::uint8_t pad[2]{};
};
static_assert(sizeof(State)==32 && offsetof(State,holder)==24 && offsetof(State,fuze)==28,"explicit wire layout");

constexpr bool Valid(const State& s) noexcept {
    return object_net::HeadValid(s.head,kMagic,kVersion) &&
           s.holder>=0 && s.holder<static_cast<std::int32_t>(seat_net::kMostHolders) &&
           s.fuze<=static_cast<std::uint8_t>(ammo::Fuze::delay) &&
           s.seat<seat_net::kMostSeats && !s.pad[0] && !s.pad[1];
}
inline bool Decode(const void* bytes,std::size_t size,State& out) noexcept {
    if(!bytes || size!=sizeof(State))return false;
    State s;
    std::memcpy(&s,bytes,sizeof(s));
    if(!Valid(s))return false;
    out=s;
    return true;
}
constexpr bool Due(std::uint8_t fuze,bool hasSent,std::uint8_t sent,unsigned long long now,unsigned long long at) noexcept {
    return !hasSent || fuze!=sent || now-at>=kRefreshMs;
}
}  // namespace crew::ammo_net
