// The shared disc's messages (channel AFCD, disc.cpp), pure.
//   offer / accept  44 bytes: magic, version, kind, 0, the sender's object reference. Every 500 ms, the lease is 1.5 s.
//   sound           12 bytes: magic, version, kind, sequence, then one AAC packet (disc_codec.h). No reference: a
//                   listener takes sound only from a peer whose offer it checked and accepted (disc.cpp Link).
#pragma once
#include <cstddef>
#include <cstdint>

namespace disc_wire {
constexpr std::uint32_t kMagic=0x44434641u;   // AFCD
constexpr std::uint32_t kVersion=2;           // 2: 48 kHz stereo AAC (room protocol 62). 1: 16 kHz mono, 8-bit samples.
constexpr unsigned kOffer=1,kAccept=2,kSound=3;
constexpr std::size_t kHeader=44,kSoundHeader=12;
constexpr unsigned kSoundKeys=8;              // sound packets under one state key each, so none replaces the one before it
constexpr int kBudget=364*50;                 // bytes/s a listener, version 1's: never over it

constexpr bool SizeFits(unsigned kind,std::size_t size) noexcept {
    return kind==kSound ? size>kSoundHeader : (kind==kOffer || kind==kAccept) && size==kHeader;
}
}  // namespace disc_wire
