// ModelDebrisManager supplies real rigid transforms through vertex stream 1.
// Map instances use a different input ABI and must never share its receipt.
#pragma once
#include <cstdint>
#include <limits>

namespace crew::extra_instances12 {
inline constexpr unsigned manager=0x2FC8A0,table=0x17A8BC0;
inline constexpr unsigned producer=0x2FCB4F,drawList=0x1104020;
inline constexpr unsigned drawMaterial=0x10FF980,materialCall=0x11040D4;
inline constexpr unsigned cached=0x10FF9EC,uncached=0x10FFA6C;
inline constexpr unsigned stride=32,forwardStage=5;
inline constexpr unsigned invalid=(std::numeric_limits<unsigned>::max)();
constexpr bool Terminal(unsigned site) noexcept {return site==cached || site==uncached;}
constexpr unsigned Stage(unsigned pass) noexcept {
    // 0x1110490 resolves 3 to a Z technique and 2 to the forward list.
    return pass==2 ? forwardStage : pass<=3 ? pass : invalid;
}
constexpr bool Copies(unsigned n,unsigned step,unsigned bytes) noexcept {
    return n && step==stride && std::uint64_t(n)*step==bytes;
}
// A variable number of fragments does not change the verified geometry.
// The manager supplies a new IA stream every upload. A changing copy
// count is legal only within that same stream and a complete frozen span.
constexpr bool Reusable(unsigned site,unsigned upload,bool sameSource,unsigned oldCount,unsigned oldBytes,
                        unsigned newCount,unsigned newBytes,unsigned step,unsigned offset) noexcept {
    return Terminal(site) && upload && sameSource && !offset &&
           Copies(oldCount,step,oldBytes) && Copies(newCount,step,newBytes);
}
constexpr bool Shape(unsigned count,unsigned copies,unsigned first,int base,unsigned start,
                     unsigned expected) noexcept {
    return count && !(count%3) && copies && copies==expected && !first && !base && !start;
}
constexpr bool Targets(unsigned mask) noexcept {return mask==0x1F || mask==0x7F;}

// One manager call can cross many DISCARD/NO_OVERWRITE boundaries. The
// serial is per upload, not per mesh. Only adjacent draws in the same
// producer call may reuse the frozen byte range.
struct Range {
    const void* context=nullptr;
    unsigned pass=invalid,copies=0,upload=0;
    bool inside=false;
    bool Start(const void* dc,unsigned stage) noexcept {
        if(context || !dc || Stage(stage)==invalid)return false;
        context=dc;pass=stage;return true;
    }
    bool Enter(const void* dc,unsigned stage,unsigned n) noexcept {
        if(!context || context!=dc || pass!=stage || !n || n>invalid/stride || inside || upload==invalid)return false;
        inside=true;copies=n;++upload;
        return true;
    }
    bool Allows(const void* dc,unsigned site,unsigned count,unsigned n,unsigned first,int base,unsigned start) const noexcept {
        return context && context==dc && inside && Terminal(site) && Shape(count,n,first,base,start,copies);
    }
    void Leave() noexcept {inside=false;copies=0;}
};
} // namespace crew::extra_instances12
