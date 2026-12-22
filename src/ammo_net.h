// Online sync of a vehicle weapon's fuze / ammo mode over object_net (tag 15, room protocol 58): mirrors andryusha_net.h.
// Each machine runs its own copy of the vehicle and weapon; the rider (or authority when unmanned) sends 'AMFZ' on change
// and periodically every kRefreshMs so late joiners and recreated copies converge. Pure: tests/ammo_logic_test.cpp.
#pragma once
#include "ammo_logic.h"
#include "net_object_ref.h"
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
// One reliable snapshot per player, not a delta: missing weapons keep their slot empty.
constexpr std::uint32_t kFootMagic=0x5A464649u; // IFFZ
struct Foot {
    std::uint32_t magic=kFootMagic,version=1,origin=0,sequence=0;
    unsigned char player[32]{};
    std::uint32_t weapon[4]{};
    std::uint8_t mode[4]{};
};
static_assert(sizeof(Foot)==68 && offsetof(Foot,weapon)==48);
inline bool DecodeFoot(const void* data,std::size_t size,Foot& out) noexcept {
    if(!data || size!=sizeof(Foot))return false;
    Foot m;
    std::memcpy(&m,data,size);
    if(m.magic!=kFootMagic || m.version!=1 || !m.origin || !m.sequence || !netref::IsPlayer(m.player))return false;
    bool any=false;
    for(int i=0;i<4;++i) {
        if(m.mode[i]>static_cast<std::uint8_t>(ammo::Fuze::delay) || (!m.weapon[i] && m.mode[i]))return false;
        if(m.weapon[i])any=true;
    }
    if(!any)return false;
    out=m;
    return true;
}
inline std::uint32_t WeaponKey(const wchar_t* file,std::size_t length) noexcept {
    if(!file || !length || length>512)return 0;
    std::uint32_t key=2166136261u;
    for(std::size_t i=0;i<length;++i)key=(key^static_cast<std::uint32_t>(file[i]))*16777619u;
    return key ? key : 1;
}
}  // namespace crew::ammo_net
