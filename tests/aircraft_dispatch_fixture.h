// Native dispatch fixtures own a small image but have no object factory.
// Give the two player aircraft a distinct table, leaving all other 506
// bodies alone. The production registry has separate factory tests.
#pragma once
#include "../src/aircraft_class.h"
#include "../src/edf_layout.h"
#include "../src/layout.h"

namespace crew::aircraft {
inline const void* fixtureTable[80]{};
inline bool OwnTable(const void* table) noexcept {return table==fixtureTable;}
inline bool Dedicated(const void* object) noexcept {
    if(!object)return false;
    const auto* table=At<const void*>(object,0);
    return OwnTable(table) || (image && table==image+kVt506 && PlayerMark(At<float>(object,0x162C)));
}
}
