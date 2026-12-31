#pragma once
#include <cstdint>
#include <cstring>

namespace crew::crowdpose {
struct StepArg { float dt; std::int32_t remaining,count; std::uint32_t step; };
static_assert(sizeof(StepArg)==16);
constexpr unsigned kMaxObjects=16384,kGrain=16,kFewest=64;
constexpr unsigned kContainer=0xB10,kModel=0x6D0,kTransform=0x1020,kDeath=0x2E8;
enum class State : unsigned char { stock,ready };

template<class T> inline T Read(const unsigned char* p,unsigned offset) noexcept {
    T value;
    std::memcpy(&value,p+offset,sizeof value);
    return value;
}
inline bool Plain(const unsigned char* ant,const void* antTable) noexcept {
    if(!ant || Read<const void*>(ant,0)!=antTable || Read<std::uint64_t>(ant,0x38) ||
       (ant[0x18]&4) || ant[kDeath] || Read<std::uint64_t>(ant,kContainer+0xF0))return false;
    const auto count=Read<std::uint64_t>(ant,kContainer+0x88);
    if(count>256)return false;
    const auto* parts=Read<const unsigned char*>(ant,kContainer+0x78);
    if(count && !parts)return false;
    for(unsigned i=0;i<count;++i)if(Read<int>(parts,i*0xC0+0x9C)==4)return false;
    return true;
}
inline int Seek(void* const* list,unsigned count,unsigned& cursor,const void* object) noexcept {
    for(unsigned i=cursor;i<count && i-cursor<64;++i)if(list[i]==object) {
        cursor=i+1;
        return static_cast<int>(i);
    }
    return -1;
}
}
