// Voxel buildings: a grid's bytes and its hash (voxel_core.h Encode, Decode, HashOf).
//
//   u32 magic 'VXG2' | i32 size x y z | i32 cell x y z | i32 origin x y z | u32 version | u64 the forms' hash | i32 formsAt x y z
//   | runs
//   a run: u8 cell, u8 health, its length as a LEB128 number (7 bits a byte, the lowest first, bit 7: more follow)
//
// One grid, one string of bytes: Decode takes nothing Encode would not have written (a run of no cells, two runs that are
// one, a number longer than it need be), so bytes that decode encode to themselves.
#include "voxel_core.h"
#include "voxel_core_detail.h"
#include <cstdint>
#include <cstring>
#include <utility>

namespace crew::voxel {
namespace {

constexpr std::uint32_t kMagic=0x32475856u;     // 'VXG2'
constexpr std::size_t kWords=16,kHeader=4*kWords;
// A building's own measure: a cell from an eighth of a metre (a low storey's height split) to 4 m, an origin within 64 km.
constexpr std::int32_t kThinnest=kUnit/8,kThickest=kUnit*4,kFarthest=kUnit*65536;

struct Header { unsigned char bytes[kHeader]; };
Header HeaderOf(const Grid& g) noexcept {
    const std::uint32_t words[kWords]{kMagic,
        static_cast<std::uint32_t>(g.size.x),static_cast<std::uint32_t>(g.size.y),static_cast<std::uint32_t>(g.size.z),
        static_cast<std::uint32_t>(g.cell.x),static_cast<std::uint32_t>(g.cell.y),static_cast<std::uint32_t>(g.cell.z),
        static_cast<std::uint32_t>(g.origin.x),static_cast<std::uint32_t>(g.origin.y),static_cast<std::uint32_t>(g.origin.z),
        g.version,static_cast<std::uint32_t>(g.formsHash),static_cast<std::uint32_t>(g.formsHash>>32),
        static_cast<std::uint32_t>(g.formsAt.x),static_cast<std::uint32_t>(g.formsAt.y),static_cast<std::uint32_t>(g.formsAt.z)};
    Header h{};
    for(std::size_t w=0;w<kWords;++w)for(std::size_t b=0;b<4;++b)h.bytes[w*4+b]=static_cast<unsigned char>(words[w]>>(8*b));
    return h;
}
std::uint32_t Word(const unsigned char* p) noexcept {
    return static_cast<std::uint32_t>(p[0])|static_cast<std::uint32_t>(p[1])<<8|static_cast<std::uint32_t>(p[2])<<16|
           static_cast<std::uint32_t>(p[3])<<24;
}
Int3 Words(const unsigned char* p) noexcept {
    return {static_cast<std::int32_t>(Word(p)),static_cast<std::int32_t>(Word(p+4)),static_cast<std::int32_t>(Word(p+8))};
}

bool CellOk(Cell c,std::uint8_t health) noexcept {
    if(VoidOf(c)>Void::carved)return false;
    if(!IsSolid(c))return (c&(kAnchored|kShell))==0 && health==0;
    return (c&kMaterialBits)<kMaterials && (MaterialOf(c)==Material::rubble || (c&kVoidBits)==0) && health!=0;
}

}  // namespace

std::vector<unsigned char> Encode(const Grid& grid) {
    std::vector<unsigned char> out;
    if(!detail::Usable(grid))return out;
    const Header h=HeaderOf(grid);
    out.reserve(kHeader+grid.cells.size()/8);
    out.insert(out.end(),h.bytes,h.bytes+kHeader);
    const std::size_t count=grid.cells.size();
    for(std::size_t i=0;i<count;) {
        const Cell c=grid.cells[i];
        const std::uint8_t health=grid.health[i];
        std::size_t end=i+1;
        while(end<count && grid.cells[end]==c && grid.health[end]==health)++end;
        out.push_back(c);
        out.push_back(health);
        std::size_t n=end-i;
        for(;n>=0x80;n>>=7)out.push_back(static_cast<unsigned char>(n|0x80));
        out.push_back(static_cast<unsigned char>(n));
        i=end;
    }
    return out;
}

bool Decode(const unsigned char* bytes,std::size_t size,Grid* out) {
    if(bytes==nullptr || out==nullptr || size<kHeader || Word(bytes)!=kMagic)return false;
    Grid g;
    g.size=Words(bytes+4);
    g.cell=Words(bytes+16);
    g.origin=Words(bytes+28);
    g.version=Word(bytes+40);
    g.formsHash=static_cast<std::uint64_t>(Word(bytes+48))<<32|Word(bytes+44);
    g.formsAt=Words(bytes+52);
    if(g.formsHash==0 && g.formsAt!=Int3{})return false;
    for(const std::int32_t a:{g.formsAt.x,g.formsAt.y,g.formsAt.z})if(a<-1 || a>4096)return false;     // Extract's margin
    const std::size_t count=CellCount(g.size);
    if(count==0)return false;
    for(const std::int32_t c:{g.cell.x,g.cell.y,g.cell.z})if(c<kThinnest || c>kThickest)return false;
    for(const std::int32_t o:{g.origin.x,g.origin.y,g.origin.z})if(o<-kFarthest || o>kFarthest)return false;
    // Checked before anything is allocated: the bytes may be a stranger's.
    std::size_t cells=0;
    int last=-1;
    for(std::size_t at=kHeader;at<size;) {
        if(size-at<3)return false;
        const Cell c=bytes[at];
        const std::uint8_t health=bytes[at+1];
        const int run=c<<8|health;
        if(!CellOk(c,health) || run==last)return false;
        last=run;
        at+=2;
        std::size_t n=0;
        for(unsigned shift=0;;shift+=7) {
            if(at==size || shift>14)return false;       // 21 bits hold kMostCells
            const unsigned char b=bytes[at++];
            n|=static_cast<std::size_t>(b&0x7Fu)<<shift;
            if((b&0x80u)==0) {
                if(b==0)return false;                   // nothing, or a longer way to write a number
                break;
            }
        }
        cells+=n;
    }
    if(cells!=count)return false;
    g.cells.resize(count);
    g.health.resize(count);
    std::size_t to=0;
    for(std::size_t at=kHeader;at<size;) {
        const Cell c=bytes[at];
        const std::uint8_t health=bytes[at+1];
        at+=2;
        std::size_t n=0;
        for(unsigned shift=0;;shift+=7) {
            const unsigned char b=bytes[at++];
            n|=static_cast<std::size_t>(b&0x7Fu)<<shift;
            if((b&0x80u)==0)break;
        }
        std::memset(g.cells.data()+to,c,n);
        std::memset(g.health.data()+to,health,n);
        to+=n;
    }
    *out=std::move(g);
    return true;
}

std::uint64_t HashOf(const Grid& grid,const std::vector<std::uint32_t>& lostGround) noexcept {
    std::uint64_t h=0xCBF29CE484222325ull;
    const auto add=[&h](const unsigned char* p,std::size_t n) noexcept {
        std::uint64_t v=h;
        for(std::size_t i=0;i<n;++i)v=(v^p[i])*0x100000001B3ull;
        h=v;
    };
    const Header header=HeaderOf(grid);
    add(header.bytes,kHeader);
    add(grid.cells.data(),grid.cells.size());
    add(grid.health.data(),grid.health.size());
    for(const std::uint32_t c:lostGround) {
        const unsigned char bytes[4]{static_cast<unsigned char>(c),static_cast<unsigned char>(c>>8),static_cast<unsigned char>(c>>16),static_cast<unsigned char>(c>>24)};
        add(bytes,4);
    }
    return h;
}

}  // namespace crew::voxel
