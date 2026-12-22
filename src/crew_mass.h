// A soldier's weight, one figure for everything: the collision mass its body has in the physics, the kit included, and
// the kilograms read off it (soldier_mass.cpp writes the one and reads the other; docs/stores-re.md §12). The user:
// 「原版碰撞质量 也要加上武器之类的重量。可以重写原版逻辑」.
//
//   effective mass  m' = m0 + kit kg / c        (m0: the SGO's human_character_control_mass, as the game made the body)
//   kilograms       kg = c x m'                 (= the person c x m0, plus the kit)
//
// The game's masses are per class and orders of magnitude apart (how hard the body is to shove), so c is the class's: it
// is set by what the person with all that is worn, but no weapon, weighs. A class is known by m0 itself: the body is made
// and the weapons are loaded inside the soldier's constructor, before the object has its class's vtable. Ranger and Air
// Raider share a mass and so a row; so do the plugin's classes (made on the Ranger's constructor and SGO data).
// Pure (soldier_mass.cpp, tests/soldier_mass_test.cpp).
#pragma once
#include <cmath>

namespace crew::crewmass {
struct Row {
    const char* name;
    float stock;        // the game's own mass of the class (Root.cpk OBJECT/*.SGO, all 126 human files)
    float below;        // m0 under this is this row's (a mod's own value goes to the nearest class by order of magnitude)
    float bodyKg;       // the person and what is worn, at `stock`
    float kitScale;     // KitKg's factor: how heavily the class's weapons are built
    constexpr float C() const noexcept { return bodyKg/stock; }
};
constexpr Row kRows[]={
    // no value in the SGO: the constructor's own 100 (EDF.dll+0x56AD8F). A civilian carries nothing.
    {"civilian",100.0f,400.0f,75.0f,0.8f},
    // light build, no body armour, and the flight unit (it holds the plasma core)
    {"Wing Diver",1000.0f,3000.0f,70.0f,0.5f},
    // 70 kg and helmet, clothes, body armour (~10 kg)
    {"Ranger / Air Raider / Vehicler / Rune Blade",5000.0f,50000.0f,80.0f,0.8f},
    // the person and the powered exoskeleton (~175 kg); weapons no man without one could lift
    {"Fencer",500000.0f,1.0e7f,250.0f,3.0f},
    // AISECURITYGUARD: a Ranger the game made immovable (1e8), in heavier armour
    {"security guard",1.0e8f,INFINITY,100.0f,0.8f},
};
constexpr const Row& RowOf(float stock) noexcept {
    for(const Row& r:kRows)if(stock<r.below)return r;
    return kRows[sizeof(kRows)/sizeof(*kRows)-1];
}

// One carried weapon with its ammunition, from its own data as loaded: `rounds` its magazine (AmmoCount, +0x248), `damage`
// one round's (AmmoDamage, +0x89C; both with the stars applied, without the difficulty's factor). A weapon weighs with
// what it can deliver in a magazine, but far less than in proportion: the fourth root brings the game's 1e1 .. 1e7 to
// about 2 .. 60 before the class's factor. A weapon whose rounds do no damage (a shield: AmmoCount is what it can take) goes by the count alone;
// no magazine at all (the accessories) weighs nothing. The full magazine, not what is left in it: reloads are endless,
// so firing takes nothing off the soldier, and every machine of a room reads the same number.
constexpr float kBackpackShare=0.35f;   // a backpack item: a handful of grenades, drones or a kit, no gun round it
inline float KitKg(const Row& row,int rounds,float damage,bool backpack) noexcept {
    if(rounds<=0 || !std::isfinite(damage))return 0.0f;
    const float each=damage!=0.0f ? std::fabs(damage) : 1.0f;
    return row.kitScale*std::sqrt(std::sqrt(static_cast<float>(rounds)*each))*(backpack ? kBackpackShare : 1.0f);
}
inline float EffectiveMass(float stock,float kitKg) noexcept { return stock+kitKg/RowOf(stock).C(); }
inline float Kilograms(float stock,float effective) noexcept { return RowOf(stock).C()*effective; }
}  // namespace crew::crewmass
