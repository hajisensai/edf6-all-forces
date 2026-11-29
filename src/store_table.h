// The generated store table (src/stores.inc, tools/gen_stores.py from pylib/vcobjects.py STORES / JET_MASSES), one copy
// for everything that weighs or names a store: stores.cpp (the jets' and stock helicopters' stores in flight: SpecOf,
// BurdenOf), support_loadout.h (what a configured loadout weighs before the battle: LoadoutMassKg, the same holders'
// HolderLoad, store_burden.h) and the tests. Pure data, no EDF.dll.
#pragma once
#include "stores.h"

namespace crew {
#include "stores.inc"

namespace store_table_detail {
// Whether `prefix` is exactly L"EDF6VC_" + `kind` + L"_" (vcobjects.store_file: EDF6VC_<KIND>_<rounds>.SGO).
constexpr bool PrefixOfKind(const wchar_t* prefix,const wchar_t* kind) noexcept {
    constexpr const wchar_t* kHead=L"EDF6VC_";
    std::size_t at=0;
    for(std::size_t i=0;kHead[i];++i,++at)if(prefix[at]!=kHead[i])return false;
    for(std::size_t i=0;kind[i];++i,++at)if(prefix[at]!=kind[i])return false;
    return prefix[at]==L'_' && prefix[at+1]==0;
}
}  // namespace store_table_detail

// The store whose weapon files are EDF6VC_<kind>_<rounds>.SGO (`kind` upper case, as vcobjects.STORES names it), else
// nullptr. At compile time where `kind` is a constant.
constexpr const StoreSpec* StoreSpecOfKind(const wchar_t* kind) noexcept {
    if(!kind)return nullptr;
    for(const StoreSpec& s:kStores)
        if(store_table_detail::PrefixOfKind(s.prefix,kind))return &s;
    return nullptr;
}
}  // namespace crew
