// A blast still on its way when the room's origin moves (origin_shift.h; blast_wave.cpp's hook, tests/origin_shift_test.cpp):
// its centre, the point it reaches each target at and the places in the damage it will hand over all go with the world.
// Directions, ranges and pushes are the same under any origin. What was worked out for it from the old places (its trace) is
// blast_wave.cpp's to drop and begin again.
#pragma once
#include "origin_shift.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::blastshift {
// The GDI (0x90 bytes, docs/re/explosion-re.md §1): the blast's centre, and its hit records (0x30 each, the place first).
constexpr std::size_t kCentre=0x30,kHitData=0x78,kHitCount=0x88,kHitSize=0x30;
inline void MoveBytes(unsigned char* at,const float* off) noexcept {
    float p[3];
    std::memcpy(p,at,sizeof(p));
    AddOffset(p,off);
    std::memcpy(at,p,sizeof(p));
}
inline void MoveGdi(unsigned char* gdi,const float* off) noexcept {
    if(!gdi)return;
    MoveBytes(gdi+kCentre,off);
    unsigned char* data;std::uint64_t count;
    std::memcpy(&data,gdi+kHitData,sizeof(data));
    std::memcpy(&count,gdi+kHitCount,sizeof(count));
    for(std::uint64_t i=0;data && i<count;++i)MoveBytes(data+i*kHitSize,off);
}
// A wave (blast_wave.cpp Wave): {centre, groups{point, mover.lastAt, gdis{p}}}.
template<class Wave> void MoveWave(Wave& w,const float* off) noexcept {
    AddOffset(w.centre,off);
    for(auto& g:w.groups) {
        AddOffset(g.point,off);
        AddOffset(g.mover.lastAt,off);   // an ownerless body's place when last updated (gravity.h)
        for(auto& c:g.gdis)MoveGdi(c.p,off);
    }
}
}  // namespace crew::blastshift
