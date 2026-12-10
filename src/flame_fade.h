// The rounds' flames fade out as one when the round dies (flame_fade.cpp; tests/flame_fade_test.cpp): the pure half.
//
// RocketBullet01 (and its _LowLight twin) and MissileBullet01 / 02 draw their flame as a strip (the round's +0xF60,
// the missiles' +0xF50; their smoke the next strip, +0x1150 / +0x1140): a ring of nodes the round drops one by one
// while it flies, each fading on its own clock. The stock strip (all one code: emit 0x2F4C10, age 0x2F6110, vertices
// 0x2F5AC0, draw 0x2F5940):
//   strip +0x128 the ring (nodes of 0x70), +0x138 its capacity, +0x140 the live count, +0x148 the head (all 64-bit);
//   node  +0x10 colour rgba (the vertex's colour as is: 0x2F5AC0 copies +0..+0x27), +0x24 width, +0x40 width step,
//         +0x50 colour step rgba ((end - start) / life at emission), +0x60 frames left (int).
// Each age step (0x2F6110, the round's update queues it, 0x2883B0 for RocketBullet01) drops nodes from the head while
// their frames left are <= 0 (it stops at the first one still alive), then for every live node: colour += step, each
// part clamped to >= 0; width += its step, clamped to >= 0; frames left -= 1. Once the round is dead (+0xC34 bit 0)
// its update stops the emission and deletes the round as soon as both rings are empty. With nothing new dropped, the
// flame shrank from its tail, the oldest nodes first, in about 15 frames: under the blast it read as the whole beam
// gone at once.
//
// Here, once, on the first update that sees the round dead: every live node gets the same frames left, kFadeFrames,
// and a colour step that takes its colour (rgb and alpha) to 0 in as many steps, its width held: the flame, as it is,
// fades as one, linearly, and is gone (and then dropped by the stock) kFadeFrames steps later. Nothing else is touched:
// not the smoke, not the round's own life (its deletion waits on both rings, at most kFadeFrames later than stock).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::flame_fade {

constexpr int kFadeFrames=36;   // 0.6 s at 60 frames

// The strip's ring and node layout (above).
constexpr std::size_t kRing=0x128,kCapacity=0x138,kCount=0x140,kHead=0x148;
constexpr std::size_t kNodeBytes=0x70;
constexpr std::size_t kColor=0x10,kWidthStep=0x40,kColorStep=0x50,kLife=0x60;
constexpr std::uint64_t kMostNodes=1u<<16;   // a ring bigger than this is not a strip's: left alone

// One node's fade: frames left and steps so that kFadeFrames stock age steps take its colour to 0 (to rounding; the
// stock clamps at 0) with its width held. A node already spent (frames left <= 0, waiting behind a live one to be
// dropped: its colour is already its end colour) is left as it is.
inline void FadeNode(unsigned char* node,int frames=kFadeFrames) noexcept {
    int life;
    std::memcpy(&life,node+kLife,sizeof life);
    if(life<=0 || frames<=0)return;
    float color[4],step[4];
    std::memcpy(color,node+kColor,sizeof color);
    for(int i=0;i<4;++i)step[i]=color[i]>0.0f ? -color[i]/static_cast<float>(frames) : 0.0f;
    std::memcpy(node+kColorStep,step,sizeof step);
    const float still=0.0f;
    std::memcpy(node+kWidthStep,&still,sizeof still);
    std::memcpy(node+kLife,&frames,sizeof frames);
}

// Every live node of the strip at `strip` (the ring from its head, wrapping at its capacity). False when the ring is not
// one a strip would hold (no buffer, more live nodes than room): nothing written.
inline bool FadeStrip(unsigned char* strip,int frames=kFadeFrames) noexcept {
    unsigned char* ring;
    std::uint64_t capacity,count,head;
    std::memcpy(&ring,strip+kRing,sizeof ring);
    std::memcpy(&capacity,strip+kCapacity,sizeof capacity);
    std::memcpy(&count,strip+kCount,sizeof count);
    std::memcpy(&head,strip+kHead,sizeof head);
    if(count==0)return true;
    if(!ring || capacity==0 || capacity>kMostNodes || count>capacity || head>=capacity)return false;
    for(std::uint64_t i=0;i<count;++i)FadeNode(ring+((head+i)%capacity)*kNodeBytes,frames);
    return true;
}

// The rounds already faded, by address: a round is faded once, on the first update that sees it dead, and forgotten on
// the update that will delete it (both rings empty) or on one that sees it alive (its address taken by a new round). A
// round met dead while the table is full is not faded at all (stock), so no round is faded twice.
template<std::size_t N> struct Faded {
    std::uintptr_t rounds[N]{};
    std::size_t held=0;
    // Whether to fade the round at `round` now (a live round with none held costs no scan: every live round, each frame).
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

}  // namespace crew::flame_fade
