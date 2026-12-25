// EDF4.1's maps draw their leaves matte (src/edf41leaf.cpp hooks nothing: it reloads one of the game's own programs; checked
// on the real EDF.dll by tests/edf41_leaf_native_test.cpp). No game state, no Windows. docs/notes/edf41-leaf-shade.md.
//
// EDF.dll keeps the map's leaf / particle programs as SGOs in its image, listed by a table of four {name, input elements,
// count, SGO} (0x178BAA0). map::LeafRenderer's leaves draw with the first, "particle_lighting", its billboards with the
// third, "yaxis_lighting". Their Deferred pixel shaders are the same code but for one instruction, the material output:
// particle_lighting writes metallic 0, roughness 0, yaxis_lighting roughness 1. EDF4.1's leaf shader writes no reflection and no
// highlight, which EDF6's own rule for old materials turns into roughness 1. So a 4.1 map's leaves take the first program with
// the third's Deferred pixel shader: both the game's, nothing of either game is in this repository.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::edf41leaf {
inline constexpr std::size_t kLeafSgo=0x176C240,kLeafSgoSize=0x8560,kLeafPsIn=0x150;   // "particle_lighting", its Deferred PS
inline constexpr std::size_t kBillboardPs=0x17747A0+0xE0;                              // "yaxis_lighting"'s Deferred PS
inline constexpr std::size_t kPsSize=0xFE0;

// The 4.1 maps this mod installs: MAPS of tools/edf41_maps.py (selftest edf41_maps_cover_the_scripts compares them).
inline constexpr const wchar_t* kMaps[]={
    L"IG_CAVE01",L"IG_HORNETCAVE01",L"NW_UNDERGROUND01",L"IG_WRECKTOWN01",L"NW_HILLYCITY_LIGHT",L"NW_KASENJIKI01",
    L"NW_KOUSOUBLD01",L"NW_SINSUIKOUEN",L"NW_SOUKOGAI01",L"SK_HEIGEN02",L"SK_VALLEY01",L"SK_KAIGAN01",L"SK_SANGAKU01",
    L"SK_SANGAKU02",L"SK_STEPMOUNTAIN01",L"SK_CRATER01",
};
// `name` upper case, without folder and extension.
inline bool Is41Map(const wchar_t* name) noexcept {
    if(!name)return false;
    for(const wchar_t* m:kMaps) {
        std::size_t i=0;
        while(m[i] && m[i]==name[i])++i;
        if(!m[i] && !name[i])return true;
    }
    return false;
}

inline bool IsDxbc(const unsigned char* p,std::size_t size) noexcept {
    std::uint32_t total=0;
    std::memcpy(&total,p+0x18,4);
    return !std::memcmp(p,"DXBC",4) && total==size;
}
// The matte leaf program: the game's own SGO with its Deferred pixel shader replaced by the billboards' of the same size.
// False (out untouched): not the code this was read in.
inline bool BuildMatte(const unsigned char* image,unsigned char (&out)[kLeafSgoSize]) noexcept {
    const unsigned char* sgo=image+kLeafSgo;
    if(std::memcmp(sgo,"SGO\0",4) || !IsDxbc(sgo+kLeafPsIn,kPsSize) || !IsDxbc(image+kBillboardPs,kPsSize))return false;
    std::memcpy(out,sgo,kLeafSgoSize);
    std::memcpy(out+kLeafPsIn,image+kBillboardPs,kPsSize);
    return true;
}
}  // namespace crew::edf41leaf
