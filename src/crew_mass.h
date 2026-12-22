// What a soldier aboard weighs: the person and the kit worn, kg (stores.cpp SeatedCrewMass adds it to the craft's load;
// the user: 「应该按实际重量算」). By class, from comparable real kit. The game has no such figure: its SGO's
// human_character_control_mass is a collision setting (how hard the walking body is to shove: Ranger and Air Raider 5000,
// Wing Diver 1000, Fencer 500000, AISECURITYGUARD 1e8), dozens of times a 5.5 t helicopter for a single Fencer.
// Every human SGO of the game that can ride, a player's or an AI's, is made by one of the four stock classes (EDF.dll's
// RTTI: SoldierBase has no other subclass), so the class's vtable names the kit. Pure (stores.cpp, tests).
#pragma once
#include <cstddef>
#include <cstdint>
#include <iterator>
#include "soldier_identity_logic.h"

namespace crew::crewmass {
constexpr float kPersonKg=75.0f;                  // an adult soldier without kit
constexpr float kRangerKg=kPersonKg+25.0f;        // helmet, body armour, rifle and magazines: an infantryman's fighting load
constexpr float kWingDiverKg=kPersonKg+20.0f;     // the flight unit with its energy core (a light jet pack's) and a weapon, no body armour
constexpr float kFencerKg=kPersonKg+275.0f;       // the powered exoskeleton (~150), the shield (~50), two heavy weapons with ammunition (~75)
constexpr float kAirRaiderKg=kPersonKg+35.0f;     // a Ranger's kit and the radio / designator backpack (~10)
constexpr float kVehiclerKg=kPersonKg+15.0f;      // a vehicle crewman's: helmet, light vest, pistol
constexpr float kRuneBladeKg=kPersonKg+20.0f;     // an officer's uniform and cape, a blade, a carbine; it flies by its runes, no pack
constexpr float kUnknownKg=kRangerKg;             // a soldier of no class known here

// In the order of soldier_identity::kStockVtables.
constexpr float kStockKg[]={kRangerKg,kWingDiverKg,kFencerKg,kAirRaiderKg};
static_assert(std::size(kStockKg)==std::size(soldier_identity::kStockVtables));

// `vtable`: the soldier's vptr as an EDF.dll RVA (anything else for the plugin's own); `newClass`: 4 / 5 for the
// plugin's classes (soldier_factory.h ZwTypeSelf), else -1.
constexpr float SoldierKg(std::uintptr_t vtable,int newClass) noexcept {
    if(newClass==4)return kVehiclerKg;
    if(newClass==5)return kRuneBladeKg;
    for(std::size_t i=0;i<std::size(kStockKg);++i)if(vtable==soldier_identity::kStockVtables[i])return kStockKg[i];
    return kUnknownKg;
}
}  // namespace crew::crewmass
