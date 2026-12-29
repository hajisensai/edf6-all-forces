#pragma once
#include <cstdint>
#include <limits>

namespace crew::instance12::forward {
// EDF's Forward variant shares pass 1 with the deferred materials. The
// actual variant value 5 selects its own list and single HDR destination.
constexpr unsigned stage=5,call=0x170F34;
constexpr unsigned lightSlots=4,materialSlots=3,images=5,filters=4;
constexpr unsigned lightingBytes=400,lightingView=512;
// Limit the *actual* staging by its packed footprint. An array can
// contain more than three cubes even if the view references only one.
constexpr unsigned maxSlices=2046; // largest complete cube array in 2048 array slices
constexpr unsigned Stride(unsigned i) noexcept {return !i?64:i<lightSlots?260:0;}
constexpr unsigned Elements(unsigned i) noexcept {return !i?2048:i<lightSlots?128:0;}
constexpr unsigned Bytes(unsigned i) noexcept {return Stride(i)*Elements(i);}
static_assert(Bytes(0)==131072 && Bytes(1)==33280 && Bytes(2)==33280 && Bytes(3)==33280);
constexpr bool Structured(unsigned index,unsigned stride,unsigned first,unsigned count,
                          unsigned size) noexcept {
    return index<lightSlots && stride==Stride(index) && count==Elements(index) &&
           (std::uint64_t(first)+count)*stride<=size;
}
constexpr bool Region(unsigned start,unsigned count,unsigned available) noexcept {
    return start<available && count && count<=available-start;
}
constexpr bool Cube(unsigned first,unsigned cubes,unsigned slices,unsigned mip,unsigned levels,unsigned total) noexcept {
    return slices && slices<=maxSlices && !(slices%6) && !(first%6) &&
           Region(first/6,cubes,slices/6) && total<=15 && Region(mip,levels,total);
}
constexpr bool Shadow(unsigned first,unsigned slices,unsigned total) noexcept {
    return total==2 && Region(first,slices,total);
}
constexpr unsigned Place(unsigned cursor,unsigned stride,unsigned bytes,unsigned capacity) noexcept {
    constexpr unsigned none=(std::numeric_limits<unsigned>::max)();
    if(!stride || !bytes || bytes%stride)return none;
    const auto p=(std::uint64_t(cursor)+stride-1)/stride*stride;
    return p+bytes<=capacity?unsigned(p):none;
}
constexpr bool Accept(unsigned selected,unsigned pass,unsigned variant,unsigned flags) noexcept {
    if(selected==stage)return pass==1 && variant==stage && flags==1;
    return (pass==0 || pass==1 || pass==3) && !flags && selected==pass && pass==variant;
}
} // namespace crew::instance12::forward
