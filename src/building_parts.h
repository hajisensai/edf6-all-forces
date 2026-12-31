#pragma once
// The modes of a placed building's parts (its MAPO descriptors' [type,subtype]) round its Preload_Structure's ctor.
#include <cstdint>

namespace buildingdata {
// Whether the map itself has the part break off by its own.
inline bool Independent(std::uint16_t mode) noexcept {
    const unsigned type=mode&255u,subtype=mode>>8u;
    return type==3 || (type>1 && (subtype==1 || subtype==2));
}
inline std::uint16_t BodyMode(std::uint16_t authored,bool enabled) noexcept {
    return enabled && !Independent(authored) ? std::uint16_t{0x0102} : authored;
}
// Preload_Structure (ctor 0x157580) keeps three draw groups: +0x240 for MAPO type 1, +0x180 for type 3, +0xC0 for the
// rest. 0x158D40 files each record's mesh in the group its descriptor's byte 0 names while 0x156E40 builds the records
// (the record keeps only an index into that group, rec+0x118), and every later lookup, 0x1594E0 (the body hit 0x142E70,
// the release 0x1432E0, the wreck pieces 0x1422C0, CrashModel 0x141AB0), picks the group from the byte as it reads
// then. docs/re/building-collapse-re.md §1.1.
// What the shared MAPO descriptor holds while one placement's Preload_Structure is built, and after:
//  kRecords  0x157686..0x15797A: the records are partitioned (and their draw slots filed) in the body mode;
//  kLayers   0x15797A..0x158797: 0x157B70 picks each body's collision layer from the byte (type 2/3: layer 20,
//            which insects' Cling layers do not touch, #113), so the authored mode;
//  kBuilt    from 0x158797 on (the groups are registered): the body mode again, the one the records were filed under,
//            for every lookup for the rest of the placement's life. A record filed in +0xC0 but looked up in +0x240
//            reads an empty group: EDF.dll+0x170B62 (rec+0x118 into a null group+0x78).
enum class PreloadPhase { kRecords, kLayers, kBuilt };
inline std::uint16_t PreloadMode(std::uint16_t authored,bool separate,PreloadPhase phase) noexcept {
    return phase==PreloadPhase::kLayers ? authored : BodyMode(authored,separate);
}
}  // namespace buildingdata
