#pragma once
// An EOS_ProductUserId handle as its text: how EDF6Coop names a member (coop_member_attribute_api.h memberId).
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew {
template<std::size_t N> bool PuidText(void* puid,char (&out)[N]) noexcept {
    std::memset(out,0,N);
    const HMODULE eos=GetModuleHandleW(L"EOSSDK-Win64-Shipping.dll");
    if(!puid || !eos)return false;
    using Convert=int(__cdecl*)(void*,char*,std::int32_t*);
    const auto convert=reinterpret_cast<Convert>(GetProcAddress(eos,"EOS_ProductUserId_ToString"));
    if(!convert)return false;
    std::int32_t length=static_cast<std::int32_t>(N);
    __try {
        if(convert(puid,out,&length)==0 && length>1 && length<=static_cast<std::int32_t>(N) && out[0] && std::memchr(out,0,N))return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    std::memset(out,0,N);
    return false;
}
}  // namespace crew
