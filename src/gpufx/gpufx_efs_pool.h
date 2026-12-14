#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::gpufx::efspool {
// Three EFS inputs and a distinct native compute input. Match exact
// capacities so the shader sees the original element count and there is
// never a stale tail. The small hot sizes have reserved slots. Limit the
// worst-case payload footprint to four large buffers per stride.
constexpr unsigned kStride[]={64,48,16,32};
constexpr unsigned kInputs=sizeof(kStride)/sizeof(kStride[0]);
constexpr unsigned kSmall=16,kWays=4,kMaxCount=16384;
constexpr unsigned kSlots=kSmall+kWays;

constexpr bool Eligible(unsigned input,unsigned stride,unsigned count,const void* data) noexcept {
    return input<kInputs && stride==kStride[input] && count && count<=kMaxCount && data;
}
// The compute pass binds its stack temporary read-only at CS t5,
// then unbinds it before returning. Keep a separate row per exact
// element count. Never compare input pointers or inferred identities.
constexpr unsigned kVariants=16,kComputeInput=3;
struct Contents {
    unsigned char data[kVariants][kSmall*kStride[kComputeInput]];
    unsigned used=0,next=0;
    int Find(unsigned count,const void* src) const noexcept {
        if(!src || !count || count>kSmall)return -1;
        for(unsigned i=0;i<used;++i)
            if(!std::memcmp(data[i],src,count*kStride[kComputeInput]))return static_cast<int>(i);
        return -1;
    }
    // Commit a miss only after its corresponding native buffer is valid.
    void Store(unsigned count,const void* src) noexcept {
        std::memcpy(data[next],src,count*kStride[kComputeInput]);
        if(used<kVariants)++used;
        next=(next+1)%kVariants;
    }
    void Clear() noexcept {used=next=0;}
};
struct Key { unsigned count=0;std::uint64_t last=0; };
struct Choice { unsigned slot;bool hit; };
inline Choice Pick(const Key (&row)[kSlots],unsigned count) noexcept {
    if(count<=kSmall)return {count-1,row[count-1].count==count};
    unsigned oldest=kSmall;
    for(unsigned i=kSmall;i<kSlots;++i) {
        if(row[i].count==count)return {i,true};
        if(!row[i].count || row[i].last<row[oldest].last)oldest=i;
    }
    return {oldest,false};
}
} // namespace crew::gpufx::efspool
