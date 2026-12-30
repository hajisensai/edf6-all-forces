#pragma once
#include <cstdint>
#include <limits>

namespace crew::ui12::trails {
// Both wrappers flush pending state and call the same stream-tail helper.
// Its only persistent side effects are the host IA ring offsets, buffer
// bindings and their mirrors. On a proven direct submission all three
// remain at their *previous* values and the host buffers are untouched.
struct StreamProfile {
    static constexpr unsigned strip=0x113D4D0,indexed=0x113D470,upload=0x113EB50;
    static constexpr unsigned flush=0x11597E0,formats=0x1A3C5B0;
    static constexpr unsigned flushSize=0x678,flushHash=0x3C8F4D24;
    static constexpr unsigned shortIndexHash=0x4C255F9E;
    static constexpr unsigned dirty=0x78,vb=0x378,ib=0x388,end=0x398;
    struct Ring {
        std::uint32_t cursor,capacity;
        bool Allows(unsigned count,unsigned stride,unsigned align) const noexcept {
            if(!count || !stride || cursor>capacity || !align || (align&(align-1)))return false;
            const auto bytes=std::uint64_t(count)*stride;
            const auto rounded=(bytes+(align-1))&~std::uint64_t(align-1);
            return bytes<=capacity && rounded<=capacity && !(cursor&(align-1)) &&
                cursor+rounded<=(std::numeric_limits<std::uint32_t>::max)();
        }
    };
    static bool Allows(Ring vertices,Ring indices,unsigned count,unsigned stride,unsigned elements) noexcept {
        if((stride!=40 && stride!=52) || count<3 || count>4096 ||
           !vertices.Allows(count,stride,16))return false;
        if(!elements)return stride==52;
        return elements>=3 && elements<=8192 && indices.Allows(elements,2,4);
    }
};
}
