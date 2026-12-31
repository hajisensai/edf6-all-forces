#pragma once
#include <cstdint>
#include <cstring>

namespace crew::pacing {
inline const unsigned char* MaterialThunk(const unsigned char* call) noexcept {
    if(!call || call[0]!=0xE8)return nullptr;
    std::int32_t offset=0;
    std::memcpy(&offset,call+1,sizeof(offset));
    return reinterpret_cast<const unsigned char*>(reinterpret_cast<std::uintptr_t>(call+5)+
                                                  static_cast<std::uintptr_t>(offset));
}
} // namespace crew::pacing
