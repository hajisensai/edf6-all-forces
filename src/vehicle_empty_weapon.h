// VehicleBase::slot 5 chooses one callback for each weapon on an unoccupied seat.
// The Proteus can lend a mount to a different seat; the M101's guns can be operated by its carrier.
#pragma once
#include "edf_layout.h"
#include "memory.h"
#include <Windows.h>
#include <cstring>

namespace crew::emptyweapon {
using Callback=void(__fastcall*)(void*);
using Operator=const void*(*)(const void*) noexcept;
inline Callback otherwise=nullptr;
inline Operator droneOperator=nullptr;
constexpr unsigned kActive=0x68F8E0,kEmpty=0x690230;

inline void __fastcall Dispatch(void* weapon) {
    if(droneOperator && droneOperator(weapon))reinterpret_cast<Callback>(image+kActive)(weapon);
    else otherwise(weapon);
}

inline bool Install() noexcept {
    if(otherwise)return true;
    constexpr unsigned site=0x6302B0;
    constexpr unsigned char lea[]={0x48,0x8D,0x05,0x79,0xFF,0x05,0x00};
    constexpr unsigned char active[]={0x40,0x57,0x48,0x83,0xEC,0x50,0x80,0xB9,0x3E,0x01,0,0,0};
    if(!Matches(site,lea,sizeof(lea)) || !Matches(kActive,active,sizeof(active)))return false;
    auto* thunk=static_cast<unsigned char*>(AllocateNearThunk(image+site,reinterpret_cast<void*>(&Dispatch)));
    if(!thunk)return false;
    const auto delta=thunk-(image+site+sizeof(lea));
    if(delta>=INT32_MIN && delta<=INT32_MAX){
        unsigned char patched[sizeof(lea)];
        std::memcpy(patched,lea,sizeof(lea));
        const auto rel=static_cast<std::int32_t>(delta);
        std::memcpy(patched+3,&rel,sizeof(rel));
        otherwise=reinterpret_cast<Callback>(image+kEmpty);
        if(edf::PatchCode(image+site,lea,patched,sizeof(lea)))return true;
        otherwise=nullptr;
    }
    VirtualFree(thunk,0,MEM_RELEASE);
    return false;
}
}
