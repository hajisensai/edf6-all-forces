// Who of Havok's world must not be closed in by a wall, by the world's own memory (docs/voxel-havok-re.md). No game needed: the tests
// give it a world of theirs.
#pragma once
#include "streamworld_shift_logic.h"
#include "voxel_motion.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::voxel::movers {
constexpr std::size_t kBodies=0x38,kBodyCount=0x40,kBodyStride=0xB0;    // of the world
constexpr std::size_t kId=0x50,kFlags=0x54,kAabb=0x60,kMotion=0x80,kNext=0x84,kInBroadphase=0x88,kFilter=0x8C;     // of a body
// Of the world: its motions, room for how many, the highest one ever given out (0xE481E0, 0xE48090). Of a motion: the first body on it, whether
// it is in use. The bodies on one motion are a ring by kNext (0xDA5920); motion 0 is that of all that is fixed.
constexpr std::size_t kMotions=0x178,kMotionRoom=0x180,kMotionPeak=0x19C,kMotionStride=0x80,kFirstBody=0x48,kInUse=0x5F;
constexpr std::uint32_t kNoBody=0xFFFFFF;
constexpr std::size_t kWaiting=0x138,kQueue=0x128,kQueueStride=0xC,kQueueWhat=4;      // those on their way in

template<class T> T Of(const void* p,std::size_t at) noexcept { T v;std::memcpy(&v,static_cast<const unsigned char*>(p)+at,sizeof v);return v; }

// In the world, or on its way in by the next step: as the stock asks (0x17E720). One that was taken out keeps its place, its bounds, its
// layer and its flags for as long as it lives. Every soldier has eighteen such: his ragdoll's, taken out (0x6ED480, mode 0 and 1)
// wherever he last got up.
inline bool InWorld(const void* world,const unsigned char* body,std::uint32_t i) noexcept {
    if(body[kInBroadphase]!=0)return true;
    const auto* const waiting=Of<const unsigned char*>(world,kWaiting);
    const auto* const queue=Of<const unsigned char*>(world,kQueue);
    if(waiting==nullptr || queue==nullptr)return false;
    const auto n=Of<std::int32_t>(waiting,std::size_t{i}*4);
    return n!=-1 && Of<std::int32_t>(queue,static_cast<std::size_t>(n)*kQueueStride+kQueueWhat)!=-1;
}
// Whatever moves and is on a layer a wall stops (`stopped`: a bit a layer).
inline bool MoverOf(const void* world,std::uint32_t i,std::uint32_t stopped,Somebody* out) noexcept {
    const unsigned char* const b=Of<const unsigned char*>(world,kBodies)+std::size_t{i}*kBodyStride;
    const auto id=Of<std::uint32_t>(b,kId);
    if((Of<std::uint32_t>(b,kFlags)&3u)==0 || (id&0xFFFFFFu)!=i || Of<std::uint32_t>(b,kMotion)==0)return false;       // gone, or fixed
    if((stopped>>(Of<std::uint32_t>(b,kFilter)&31u)&1u)==0 || !InWorld(world,b,i))return false;
    float raw[6];
    std::memcpy(raw,b+kAabb,sizeof raw);
    swshift::AabbOf(raw,out->low,out->high);
    out->body=id;
    return !swshift::Empty(out->low,out->high);
}
// All of them, `seen` with each. By the motions, not by the bodies: a big mission's world has room for 131072 of those, 23 MB, nearly all
// fixed or empty, and going through them took 1 ms of the tick in which anybody first asked who is near.
template<class F> void Gather(const void* world,std::uint32_t stopped,F&& seen) {
    const auto* const bodies=Of<const unsigned char*>(world,kBodies);
    const auto* const motions=Of<const unsigned char*>(world,kMotions);
    const auto room=Of<std::uint32_t>(world,kBodyCount),end=(std::min)(Of<std::uint32_t>(world,kMotionRoom),Of<std::uint32_t>(world,kMotionPeak)+1);
    if(bodies==nullptr || motions==nullptr)return;
    for(std::uint32_t m=1;m<end;++m) {
        const unsigned char* const motion=motions+std::size_t{m}*kMotionStride;
        const auto first=Of<std::uint32_t>(motion,kFirstBody)&0xFFFFFFu;
        if(motion[kInUse]==0 || first==kNoBody)continue;
        std::uint32_t i=first,left=room;
        do {
            if(i>=room)break;
            Somebody s;
            if(MoverOf(world,i,stopped,&s))seen(s);
            i=Of<std::uint32_t>(bodies+std::size_t{i}*kBodyStride,kNext)&0xFFFFFFu;
        } while(i!=first && --left!=0);
    }
}
}  // namespace crew::voxel::movers
