// A dead round's flame shrinks from its tail as in stock, only TrailShrinkScale times slower (trail_shrink.cpp;
// tests/trail_shrink_test.cpp): the pure half.
//
// RocketBullet01 (and its _LowLight twin) and MissileBullet01 / 02 draw their flame as a strip (the round's +0xF60,
// the missiles' +0xF50; their smoke the next strip, +0x1150 / +0x1140); GrenadeBullet01 (and _MapNoDamage) has the one
// strip, +0xF50. A strip is a ring of nodes the round drops one by one while it flies, each fading on its own clock.
// The stock strip (all one code: emit 0x2F4C10, age 0x2F6110, vertices 0x2F5AC0, draw 0x2F5940):
//   strip +0x128 the ring (nodes of 0x70), +0x138 its capacity, +0x140 the live count, +0x148 the head (all 64-bit);
//   node  +0x10 colour rgba (the vertex's colour as is: 0x2F5AC0 copies +0..+0x27), +0x24 width, +0x40 width step,
//         +0x50 colour step rgba ((end - start) / life at emission), +0x60 frames left (int).
// Each age step (0x2F6110, the round's update queues it) drops nodes from the head while their frames left are <= 0 (it
// stops at the first one still alive), then for every live node: colour += step, each part clamped to >= 0; width +=
// its step, clamped to >= 0; frames left -= 1. Once the round is dead (+0xC34 bit 0) its update stops the emission and
// deletes the round as soon as its rings are empty. With nothing new dropped the flame shrinks from its tail, the oldest
// node (the head, fewest frames left) first: the rocket's beam, about 20 frames of nodes, is gone in about 0.4 s, under
// the blast all at once to the eye.
//
// Here, once, on the first update that sees the round dead: every live node's frames left times the scale, its colour
// and width steps divided by it. Each node then ends where it would have (same end colour and width), the scale times
// later; the order of the nodes' deaths is kept (the tail first), so the flame still shrinks from its tail, the scale
// times slower. Scale 1: stock. Nothing else is touched: not the smoke, not the round's own life (its deletion waits on
// its rings, the flame's now up to the scale times its stock length).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::trail_shrink {

constexpr int kMostScale=16;   // TrailShrinkScale's ceiling (tools/config_keys.py)

// The strip's ring and node layout (above).
constexpr std::size_t kRing=0x128,kCapacity=0x138,kCount=0x140,kHead=0x148;
constexpr std::size_t kNodeBytes=0x70;
constexpr std::size_t kColor=0x10,kWidth=0x24,kWidthStep=0x40,kColorStep=0x50,kLife=0x60;
constexpr std::uint64_t kMostNodes=1u<<16;   // a ring bigger than this is not a strip's: left alone

// One node stretched: frames left times `scale`, its steps divided by it. A node already spent (frames left <= 0,
// waiting behind a live one to be dropped) keeps aging in stock too (its steps go on until the clamps at 0): stretched
// the same, so it stays spent and goes on as slowly as the rest.
inline void StretchNode(unsigned char* node,int scale) noexcept {
    int life;
    std::memcpy(&life,node+kLife,sizeof life);
    if(scale<=1)return;
    float step[4],width;
    std::memcpy(step,node+kColorStep,sizeof step);
    std::memcpy(&width,node+kWidthStep,sizeof width);
    const float k=1.0f/static_cast<float>(scale);
    for(float& s:step)s*=k;
    width*=k;
    life*=scale;   // stock lives are a few hundred frames at most (spent ones a few below 0), scale <= kMostScale
    std::memcpy(node+kColorStep,step,sizeof step);
    std::memcpy(node+kWidthStep,&width,sizeof width);
    std::memcpy(node+kLife,&life,sizeof life);
}

// Every live node of the strip at `strip` (the ring from its head, wrapping at its capacity). False when the ring is not
// one a strip would hold (no buffer, more live nodes than room): nothing written.
inline bool StretchStrip(unsigned char* strip,int scale) noexcept {
    unsigned char* ring;
    std::uint64_t capacity,count,head;
    std::memcpy(&ring,strip+kRing,sizeof ring);
    std::memcpy(&capacity,strip+kCapacity,sizeof capacity);
    std::memcpy(&count,strip+kCount,sizeof count);
    std::memcpy(&head,strip+kHead,sizeof head);
    if(count==0 || scale<=1)return true;
    if(!ring || capacity==0 || capacity>kMostNodes || count>capacity || head>=capacity || scale>kMostScale)return false;
    for(std::uint64_t i=0;i<count;++i)StretchNode(ring+((head+i)%capacity)*kNodeBytes,scale);
    return true;
}

// The rounds already stretched, by address: a round is stretched once, on the first update that sees it dead, and
// forgotten on the update that will delete it (its rings empty) or on one that sees it alive (its address taken by a
// new round). A round met dead while the table is full is not stretched at all (stock), so no round is stretched twice.
template<std::size_t N> struct Stretched {
    std::uintptr_t rounds[N]{};
    std::size_t held=0;
    // Whether to stretch the round at `round` now (a live round with none held costs no scan: every live round, each frame).
    bool Due(std::uintptr_t round,bool dead,bool ringsEmpty) noexcept {
        if(!dead && held==0)return false;
        std::size_t at=N,room=N;
        for(std::size_t i=0;i<N;++i){
            if(rounds[i]==round){at=i;break;}
            if(rounds[i]==0 && room==N)room=i;
        }
        if(!dead || ringsEmpty){if(at!=N){rounds[at]=0;--held;}return false;}
        if(at!=N || room==N)return false;
        rounds[room]=round;++held;
        return true;
    }
    void Reset() noexcept { for(auto& r:rounds)r=0;held=0; }
};

}  // namespace crew::trail_shrink
