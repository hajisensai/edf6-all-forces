// Named RMPA points used by script creation in EDF.dll 0x678CCB46.
// Both functions load the original point via 0x6F7FE0 and compute the
// orientation from its two world-space positions. The first fifteen bytes
// end immediately before that relative call. The caller owns the matrix.
#pragma once
#include "streamworld_origin.h"
#include <cstdint>
#include <cstring>

namespace crew::streamworld::point {
inline constexpr unsigned kEntry[2]={0x6F8280,0x6F83B0};
inline constexpr unsigned kCopy=15;
inline constexpr unsigned char kHead[2][20]={
    {0x40,0x53,0x48,0x81,0xEC,0xC0,0,0,0,0x48,0x8B,0xDA,0x49,0x8B,0xD0,0xE8,0x4C,0xFD,0xFF,0xFF},
    {0x40,0x53,0x48,0x81,0xEC,0x80,0,0,0,0x48,0x8B,0xDA,0x49,0x8B,0xD0,0xE8,0x1C,0xFC,0xFF,0xFF}
};
// EventFactor_TargetDistance::slot 2. Factor_PlayerPointDistance and
// Factor_PointDistance copy the original point directly at registration,
// possibly many epochs before evaluation. Both select mode 0. The two
// object-to-object registrations select mode 1 and read the target actor.
inline constexpr unsigned kDistanceTable=0x1791358,kDistanceEntry=0x1FE080;
inline constexpr unsigned char kDistanceHead[]={
    0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,
    0x41,0x56,0x41,0x57,0x48,0x83,0xEC,0x50,0x83,0x79,0x10,0x01
};
// Publish both signed block offsets together. A loader seeing zero need
// not read the mission manager, even if a map change is in progress.
inline std::uint64_t Origin(double x,double z) noexcept {
    if(!ValidOrigin({1,x,z}))return 0;
    const std::int32_t cells[2]={static_cast<std::int32_t>(x/kBlock),static_cast<std::int32_t>(z/kBlock)};
    std::uint64_t value;
    std::memcpy(&value,cells,sizeof value);
    return value;
}
inline void Local(std::uint64_t origin,const void* mission,const void* list,float* matrix) noexcept {
    if(!origin || !mission || mission!=list || !matrix)return;
    std::int32_t cells[2];
    std::memcpy(cells,&origin,sizeof origin);
    matrix[12]=static_cast<float>(double(matrix[12])-cells[0]*kBlock);
    matrix[14]=static_cast<float>(double(matrix[14])-cells[1]*kBlock);
}
template<class Evaluate>
inline unsigned Distance(std::uint64_t origin,const unsigned char* factor,Evaluate evaluate) {
    if(!origin)return evaluate(factor);
    unsigned mode;
    std::memcpy(&mode,factor+0x10,sizeof mode);
    if(mode!=0)return evaluate(factor);
    // The native evaluator borrows the vector of weak references for this
    // call only. Keep that ownership, the comparison and its return codes.
    // Serialisation always sees the unmodified mission coordinates.
    alignas(16) unsigned char local[0x70];
    std::memcpy(local,factor,sizeof local);
    std::int32_t cells[2];
    std::memcpy(cells,&origin,sizeof origin);
    for(unsigned i=0;i<2;++i) {
        float v;
        std::memcpy(&v,local+0x50+i*8,sizeof v);
        v=static_cast<float>(double(v)-cells[i]*kBlock);
        std::memcpy(local+0x50+i*8,&v,sizeof v);
    }
    return evaluate(local);
}
} // namespace crew::streamworld::point
