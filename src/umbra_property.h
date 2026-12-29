// A visibility-property work item may outlive its model registration.
// Only a live object has an internal property pointer. The two original
// publishers both obtain it from node+0x10 at dispatch time.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::visibility {
constexpr unsigned kProperty=0x17567E0;
constexpr char kPropertyName[]="?set@Object@Umbra@@QEAAXW4Property@12@_N@Z";
constexpr unsigned char kQueued[]={0x48,0x8B,0x49,0x10,0x66,0x0F,0x7E,0xC2,0x48,0x83,0xC4,0x30,0x5B,0xE9,0xA8,0x39,0x12,0x00};
constexpr unsigned char kDirect[]={0x48,0x8B,0x49,0x10,0xE9,0x2D,0x2C,0x12,0x00};
constexpr unsigned char kImport[]={0xFF,0x25,0x24,0x07,0x48,0x00};

template<class Check>
bool Known(Check matches) noexcept {
    return matches(0x11B26FC,kQueued,sizeof kQueued) && matches(0x11B3480,kDirect,sizeof kDirect)
        && matches(0x12D60B6,kImport,sizeof kImport);
}
template<class Forward>
bool Set(void* object,int property,bool enabled,Forward forward) noexcept {
    if(!object)return false;
    forward(object,property,enabled);
    return true;
}
} // namespace crew::visibility
