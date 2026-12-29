#pragma once
#include <cstdint>

namespace crew::ui12 {
enum class TrailLighting : unsigned { None,Pixel,Vertex };
namespace trails {
// Fixed windows for camera/object, PS material, VS particle data, PS
// camera and the lit stage's shadow data. Structured SRV offsets are
// multiples of their element sizes, including the 65-DWORD cluster row.
// Copy only the ranges visible through the actual views in this frame.
struct Inputs {
    struct Span {unsigned src=0,bytes=0;};
    struct Streams {
        unsigned count[4]{};
        unsigned shadowWidth=0,shadowHeight=0,first=0,layers=0,format=0;
    };
    static constexpr unsigned side=128,tile=side*side*4,tiles=4;
    static constexpr unsigned constant[6]={0,768,1024,1280,1536,2304};
    static constexpr unsigned storage[]={3072,135200,168480,201760};
    static constexpr unsigned stride[]={64,260,260,260};
    static constexpr unsigned elements[]={2048,128,128,128};
    Span cb[6]{},buffer[4]{};
    unsigned used=0;
    bool Constant(unsigned index,unsigned bytes,unsigned first,unsigned visible,unsigned rows) noexcept {
        if(index>=6 || cb[index].bytes || !rows || bytes%16 || !bytes ||
           rows>visible || first>=bytes/16 || bytes/16-first<rows)return false;
        const unsigned dst=constant[index],end=index<5 ? constant[index+1] : storage[0];
        if(rows>(end-dst)/16)return false;
        cb[index]={first*16,rows*16};
        if(used<dst+rows*16)used=dst+rows*16;
        return true;
    }
    bool Structured(unsigned i,unsigned bytes,unsigned first,unsigned count,unsigned element) noexcept {
        if(i>=4 || buffer[i].bytes || element!=stride[i] || !count || count>elements[i] ||
           bytes%element || first>=bytes/element || count>bytes/element-first)return false;
        buffer[i]={first*element,count*element};
        const auto end=storage[i]+count*element;
        if(used<end)used=end;
        return true;
    }
    constexpr unsigned Tiles() const noexcept {return (used+tile-1)/tile;}
    static constexpr bool Ranges() noexcept {
        for(unsigned i=0;i<6;++i)if(constant[i]%256)return false;
        for(unsigned i=0;i<4;++i)
            if(storage[i]%stride[i] || storage[i]%16 ||
               storage[i]+stride[i]*elements[i]>(i<3 ? storage[i+1] : tile*tiles))return false;
        return true;
    }
};
static_assert(Inputs::Ranges() && Inputs::tile==65536 && Inputs::tiles==4);
}
}
