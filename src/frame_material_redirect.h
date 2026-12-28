#pragma once
#include <cstdint>
#include <cstring>

// Read-only inspection of this module's five-byte material calls. Keep
// the exact installed thunk identity: a matching callback at some other
// allocation is insufficient, as is a claim made by a refused write.
namespace crew::pacing {
inline const unsigned char* MaterialThunk(const unsigned char* call) noexcept {
    if(!call || call[0]!=0xE8)return nullptr;
    std::int32_t offset=0;
    std::memcpy(&offset,call+1,sizeof(offset));
    return reinterpret_cast<const unsigned char*>(reinterpret_cast<std::uintptr_t>(call+5)+
                                                  static_cast<std::uintptr_t>(offset));
}
template<class Owner,class Readable,class Sealed>
bool IsMaterialRedirect(const unsigned char* call,const unsigned char* registered,std::uintptr_t callback,
                        Owner owner,Readable readable,Sealed sealed) noexcept {
    if(!registered || !callback || !readable(call,5) || MaterialThunk(call)!=registered)return false;
    for(unsigned i=0;i<5;++i) {
        const char* name=owner(call+i);
        if(!name || std::strcmp(name,"frame_pacing.cpp"))return false;
    }
    if(!sealed(registered) || !readable(registered,12) || registered[0]!=0x48 || registered[1]!=0xB8 ||
       registered[10]!=0xFF || registered[11]!=0xE0)return false;
    std::uintptr_t target=0;
    static_assert(sizeof(target)==8);
    std::memcpy(&target,registered+2,sizeof(target));
    return target==callback;
}
} // namespace crew::pacing
